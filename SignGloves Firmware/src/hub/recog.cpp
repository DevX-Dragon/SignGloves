#include "recog.h"
#include "settings.h"
#include "store.h"
#include "link.h"
#include "audio.h"
#include "mlp.h"
#include "stabilizer.h"
#include <esp_heap_caps.h>

static SemaphoreHandle_t gMu = nullptr;          // guards model, snapshot fields, sentence
static sg::Model gModel;
static bool gHaveModel = false;
static sg::FeatureWindow gWin;                   // recog task only
static sg::Stabilizer gStab;                     // recog task only
static volatile bool gStabReset = false;

static RecogSnap gSnap;
static String gSentence, gSpoken;
static uint32_t gLastSignMs = 0;

static volatile uint8_t  gRecState = 0;          // 0 idle 1 countdown 2 recording
static volatile bool     gRecStopReq = false;
static char     gRecLabel[MAX_LABEL_LEN + 1];
static float    gRecSecs = 3.5f;
static uint32_t gRecT0 = 0;
static int      gRecFrames = 0, gRecGot = 0, gRecTick = 0;
static std::vector<int16_t> gRecBuf;

static volatile bool gCalReq = false;
static float    gCalSecs = 6;
static bool     gCalActive = false;
static uint32_t gCalT0 = 0;
static float    gCalLo[10], gCalHi[10];

static sg::TrainProgress gProg;
static volatile uint8_t gTrainState = 0;
static char gTrainMsg[72] = "";
static volatile bool gTrainBusy = false;
static int gTrainHidden = 24, gTrainEpochs = 120;

struct Lock { Lock() { xSemaphoreTake(gMu, portMAX_DELAY); } ~Lock() { xSemaphoreGive(gMu); } };

static bool loadModelFile() {
  File f = fsData().open("/model.bin", "r");
  if (!f) return false;
  std::vector<uint8_t> buf(f.size());
  if (f.read(buf.data(), buf.size()) != (int)buf.size()) { f.close(); return false; }
  f.close();
  sg::Model m; std::string err;
  if (!sg::modelParse(buf.data(), buf.size(), m, &err) || m.nIn != sg::N_FEAT) return false;
  Lock l; gModel = std::move(m); gHaveModel = true; gStabReset = true;
  return true;
}

bool recogInstallModel(const uint8_t* data, size_t len, String& err) {
  sg::Model m; std::string e;
  if (!sg::modelParse(data, len, m, &e)) { err = e.c_str(); return false; }
  if (m.nIn != sg::N_FEAT) { err = "model expects " + String(m.nIn) + " features, firmware uses " + String(sg::N_FEAT); return false; }
  File f = fsData().open("/model.bin", "w");
  if (!f) { err = "cannot write model file"; return false; }
  f.write(data, len); f.close();
  Lock l; gModel = std::move(m); gHaveModel = true; gStabReset = true;
  return true;
}

void recogClearModel() {
  fsData().remove("/model.bin");
  Lock l; gModel = sg::Model(); gHaveModel = false; gStabReset = true;
}

std::vector<String> recogModelLabels() {
  std::vector<String> v;
  Lock l;
  if (gHaveModel) for (auto& s : gModel.labels) v.push_back(s.c_str());
  return v;
}

static void makeFrame(const sg::Data d[2], const bool alive[2], sg::Frame& f) {
  for (int h = 0; h < 2; h++) {
    float* o = &f.v[h * sg::CH_PER_HAND];
    if (!alive[h]) { for (int k = 0; k < sg::CH_PER_HAND; k++) o[k] = 0; continue; }
    for (int i = 0; i < 5; i++) {
      float lo = gCal.lo[h * 5 + i], span = max(gCal.hi[h * 5 + i] - lo, 200.0f);
      o[i] = constrain((d[h].flex[i] - lo) / span, 0.0f, 1.0f);
    }
    for (int i = 0; i < 3; i++) o[5 + i] = d[h].grav[i] / 10000.0f;
    for (int i = 0; i < 3; i++) o[8 + i] = constrain(d[h].gyro[i] / 10.0f / 500.0f, -2.0f, 2.0f);
  }
}

static void onSign(const char* label) {
  if (label[0] == '_') return;                       // rest / idle pose: never spoken
  {
    Lock l;
    gLastSignMs = millis();
    strlcpy(gSnap.lastSign, label, sizeof gSnap.lastSign);
    gSnap.lastSignMs = gLastSignMs;
    if (gSentence.length() + strlen(label) > 100) gSentence = "";
    if (gSentence.length()) gSentence += ' ';
    gSentence += label;
  }
  if (gCfg.speakMode == 0) audioSpeak(label); else audioChime(CHIME_SIGN);
}

void recogSpeakSentenceNow() {
  String s;
  { Lock l; s = gSentence; gSentence = ""; if (s.length()) gSpoken = s; }
  if (s.length()) audioSpeak(s);
}

void recogTick() {
  if (gRecState || gCalActive) return;
  uint32_t idle;
  bool has;
  { Lock l; has = gSentence.length() > 0; idle = millis() - gLastSignMs; }
  if (!has) return;
  if (gCfg.speakMode == 1 && idle > gCfg.phraseMs) recogSpeakSentenceNow();
  else if (gCfg.speakMode == 0 && idle > 10000) { Lock l; gSpoken = gSentence; gSentence = ""; }
}

String recogSentence() { Lock l; return gSentence; }
String recogLastSpoken() { Lock l; return gSpoken; }
void recogClearSentence() { Lock l; gSentence = ""; }

static void finishRecording(bool aborted) {
  int n = gRecBuf.size() / sg::N_FEAT;
  gRecGot = 0;
  if (!aborted && n > 0) {
    int st = dsAppend(String(gRecLabel), gRecBuf.data(), n);
    if (st > 0) { gRecGot = st; audioChime(CHIME_REC_END); }
    else audioChime(CHIME_ERR);
  } else audioChime(CHIME_ERR);
  gRecBuf.clear(); gRecBuf.shrink_to_fit();
  gRecState = 0;
  gStabReset = true;
  gWin.clear();
}

static void step(uint32_t& frameNo, uint8_t& lastMask) {
  uint32_t now = millis();
  sg::Data d[2]; bool alive[2] = {false, false};
  for (int h = 0; h < 2; h++) {
    uint32_t age = 0xFFFFFFFF;
    if (linkLatest(h, d[h], age)) alive[h] = age < 300;
  }
  uint8_t mask = (alive[0] ? 1 : 0) | (alive[1] ? 2 : 0);
  if (mask != lastMask) { lastMask = mask; gWin.clear(); gStabReset = true; }
  { Lock l; gSnap.alive[0] = alive[0]; gSnap.alive[1] = alive[1]; }

  if (gCalReq) {
    gCalReq = false; gCalActive = true; gCalT0 = now;
    for (int i = 0; i < 10; i++) { gCalLo[i] = 1e9f; gCalHi[i] = -1e9f; }
    audioChime(CHIME_REC_START);
  }
  if (gCalActive) {
    for (int h = 0; h < 2; h++) if (alive[h]) for (int i = 0; i < 5; i++) {
      gCalLo[h * 5 + i] = min(gCalLo[h * 5 + i], (float)d[h].flex[i]);
      gCalHi[h * 5 + i] = max(gCalHi[h * 5 + i], (float)d[h].flex[i]);
    }
    if (now - gCalT0 >= gCalSecs * 1000) {
      int updated = 0;
      for (int i = 0; i < 10; i++) {
        bool handAlive = alive[i / 5];
        if (handAlive && gCalHi[i] - gCalLo[i] > 150) { gCal.lo[i] = gCalLo[i]; gCal.hi[i] = gCalHi[i]; updated++; }
      }
      if (updated) { calibSave(); audioChime(CHIME_OK); } else audioChime(CHIME_ERR);
      gCalActive = false; gWin.clear();
    }
  }

  if (!mask) { frameNo = 0; return; }
  sg::Frame fr;
  makeFrame(d, alive, fr);
  gWin.push(fr);
  { Lock l; memcpy(gSnap.ch, fr.v, sizeof fr.v); }
  frameNo++;

  if (gRecStopReq) { gRecStopReq = false; if (gRecState) finishRecording(true); }
  if (gRecState == 1) {
    uint32_t el = now - gRecT0;
    int sec = el / 1000;
    if (sec != gRecTick && el < 3000) { gRecTick = sec; audioChime(CHIME_TICK); }
    if (el >= 3000) { gRecState = 2; gRecT0 = now; gRecFrames = 0; gRecBuf.clear(); gRecBuf.reserve(60 * sg::N_FEAT); audioChime(CHIME_REC_START); }
  } else if (gRecState == 2) {
    gRecFrames++;
  }

  if (frameNo % 5 != 0 || !gWin.full()) {
    if (gRecState == 2 && now - gRecT0 >= gRecSecs * 1000) finishRecording(false);
    return;
  }

  float feat[sg::N_FEAT];
  gWin.compute(feat);

  if (gRecState == 2 && gRecFrames >= sg::WINDOW && gRecBuf.size() < 60 * (size_t)sg::N_FEAT) {
    for (int k = 0; k < sg::N_FEAT; k++) gRecBuf.push_back(sg::quantizeFeat(feat[k]));
  }
  if (gRecState == 2 && now - gRecT0 >= gRecSecs * 1000) finishRecording(false);

  int best = -1; float conf = 0;
  char topL[3][MAX_LABEL_LEN + 1] = {"", "", ""}; float topP[3] = {0, 0, 0};
  char bestLabel[MAX_LABEL_LEN + 1] = "";
  {
    Lock l;
    gSnap.modelLoaded = gHaveModel;
    gSnap.modelLabels = gHaveModel ? gModel.nOut : 0;
    if (gHaveModel) {
      float probs[256];
      best = sg::modelPredict(gModel, feat, probs);
      if (best >= 0) {
        conf = probs[best];
        strlcpy(bestLabel, gModel.labels[best].c_str(), sizeof bestLabel);
        bool used[256] = {false};
        for (int t = 0; t < 3 && t < gModel.nOut; t++) {
          int bi = -1;
          for (int c = 0; c < gModel.nOut; c++) if (!used[c] && (bi < 0 || probs[c] > probs[bi])) bi = c;
          used[bi] = true; topP[t] = probs[bi];
          strlcpy(topL[t], gModel.labels[bi].c_str(), sizeof topL[t]);
        }
      }
    }
    strlcpy(gSnap.label, bestLabel, sizeof gSnap.label);
    gSnap.conf = conf;
    for (int t = 0; t < 3; t++) { strlcpy(gSnap.topLabel[t], topL[t], sizeof gSnap.topLabel[t]); gSnap.topP[t] = topP[t]; }
  }
  if (gStabReset) { gStab.reset(); gStabReset = false; }
  gStab.configure(gCfg.minConf, 4);
  if (best >= 0 && !gRecState && !gCalActive) {
    int out;
    if (gStab.update(best, conf, out)) {
      char lab[MAX_LABEL_LEN + 1];
      { Lock l; strlcpy(lab, gModel.labels[out].c_str(), sizeof lab); }
      onSign(lab);
    }
  }
}

static void recogTask(void*) {
  TickType_t last = xTaskGetTickCount();
  uint32_t frameNo = 0; uint8_t mask = 0xFF;
  for (;;) {
    vTaskDelayUntil(&last, pdMS_TO_TICKS(20));
    step(frameNo, mask);
  }
}

void recogBegin() {
  gMu = xSemaphoreCreateMutex();
  calibLoad();
  loadModelFile();
  xTaskCreatePinnedToCore(recogTask, "recog", 8192, nullptr, 3, nullptr, 1);
}

void recogGetSnap(RecogSnap& s) {
  Lock l;
  s = gSnap;
  s.recState = gRecState;
  s.recGot = gRecGot;
  strlcpy(s.recLabel, gRecLabel, sizeof s.recLabel);
  uint32_t el = millis() - gRecT0;
  s.recLeft = gRecState == 1 ? max(0.0f, 3.0f - el / 1000.0f) : gRecState == 2 ? max(0.0f, gRecSecs - el / 1000.0f) : 0;
  s.trainState = gTrainState;
  s.tEpoch = gProg.epoch; s.tEpochs = gProg.epochs; s.tLoss = gProg.loss; s.tAcc = gProg.trainAcc; s.tVal = gProg.valAcc;
  s.tSamples = gProg.samples; s.tClasses = gProg.classes;
  strlcpy(s.tMsg, gTrainMsg, sizeof s.tMsg);
  s.calActive = gCalActive;
  s.calLeft = gCalActive ? max(0.0f, gCalSecs - (millis() - gCalT0) / 1000.0f) : 0;
}

bool recogRecordStart(const String& labelIn, float secs, String& err) {
  String label = dsSanitize(labelIn);
  if (!label.length()) { err = "label is empty"; return false; }
  if (gRecState || gCalActive) { err = "already recording/calibrating"; return false; }
  if ((size_t)dsTotal() >= MAX_SAMPLES) { err = "dataset full"; return false; }
  gRecSecs = constrain(secs, 2.0f, 6.0f);
  strlcpy(gRecLabel, label.c_str(), sizeof gRecLabel);
  gRecGot = 0; gRecTick = -1; gRecT0 = millis();
  gRecState = 1;
  return true;
}
void recogRecordStop() { gRecStopReq = true; }
void recogCalibStart(float secs) { gCalSecs = constrain(secs, 3.0f, 15.0f); gCalReq = true; }

static void yieldFn() { vTaskDelay(1); }

static void trainTask(void*) {
  gProg.cancel = false; gProg.finished = false; gProg.epoch = 0; gProg.valAcc = -1; gProg.trainAcc = 0; gProg.loss = 0;
  gTrainState = 1;
  snprintf(gTrainMsg, sizeof gTrainMsg, "loading dataset");
  std::vector<int16_t> X; std::vector<uint8_t> y; std::vector<std::string> labels;
  dsLoad(X, y, labels, TRAIN_MAX_SAMPLES);
  sg::TrainOptions o;
  o.hidden = gTrainHidden; o.epochs = gTrainEpochs;
  sg::Model m; std::string err;
  snprintf(gTrainMsg, sizeof gTrainMsg, "training");
  bool ok = sg::trainMLP(X.data(), y.data(), (int)y.size(), sg::N_FEAT, labels, o, gProg, m, &err, yieldFn);
  X.clear(); X.shrink_to_fit();
  if (ok) {
    std::vector<uint8_t> blob;
    sg::modelSerialize(m, blob);
    String e;
    if (recogInstallModel(blob.data(), blob.size(), e)) {
      snprintf(gTrainMsg, sizeof gTrainMsg, "done: %d signs", m.nOut);
      gTrainState = 2;
      audioChime(CHIME_OK);
    } else { snprintf(gTrainMsg, sizeof gTrainMsg, "%s", e.c_str()); gTrainState = 3; audioChime(CHIME_ERR); }
  } else {
    snprintf(gTrainMsg, sizeof gTrainMsg, "%s", err.c_str());
    gTrainState = 3;
    audioChime(CHIME_ERR);
  }
  gTrainBusy = false;
  vTaskDelete(nullptr);
}

bool recogTrainStart(int hidden, int epochs, String& err) {
  if (gTrainBusy) { err = "training already running"; return false; }
  int n = dsTotal();
  if (n < 10) { err = "record some samples first"; return false; }
  size_t use = min((size_t)n, TRAIN_MAX_SAMPLES);
  size_t need = use * (sg::N_FEAT * 2 + 1) + 60000;
  if (heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) < need) {
    err = "not enough free RAM on the hub for on-device training — use tools/signgloves.py on a PC instead";
    return false;
  }
  gTrainHidden = constrain(hidden, 8, 48);
  gTrainEpochs = constrain(epochs, 20, 300);
  gTrainBusy = true;
  gTrainState = 1;
  gProg.finished = false;
  xTaskCreatePinnedToCore(trainTask, "train", 8192, nullptr, 1, nullptr, 0);
  return true;
}
void recogTrainCancel() { gProg.cancel = true; }
