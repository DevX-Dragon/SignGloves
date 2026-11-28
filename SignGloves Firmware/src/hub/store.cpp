#include "store.h"
#include "config.h"
#include <LittleFS.h>
#include <SD.h>
#include <SPI.h>

static bool gSd = false;
static String gLabels[MAX_LABELS];
static int gCounts[MAX_LABELS];
static int gNLabels = 0;
static SemaphoreHandle_t gDsMu = nullptr;

static const char* DS_FILE = "/dataset.bin";
static const char* LB_FILE = "/labels.txt";

struct Lock {
  Lock() { xSemaphoreTake(gDsMu, portMAX_DELAY); }
  ~Lock() { xSemaphoreGive(gDsMu); }
};

bool storeBegin() {
  gDsMu = xSemaphoreCreateMutex();
  bool ok = LittleFS.begin(true);
  SPI.begin(PIN_SPI_SCK, PIN_SPI_MISO, PIN_SPI_MOSI, PIN_SD_CS);
  gSd = SD.begin(PIN_SD_CS, SPI, 16000000);
  if (gSd && SD.cardType() == CARD_NONE) gSd = false;
  return ok;
}
fs::FS& fsData()  { return LittleFS; }
fs::FS& fsCache() { return gSd ? (fs::FS&)SD : (fs::FS&)LittleFS; }
bool sdOk() { return gSd; }
size_t dataFree()  { return LittleFS.totalBytes() - LittleFS.usedBytes(); }
size_t cacheFree() { return gSd ? (size_t)min<uint64_t>(SD.totalBytes() - SD.usedBytes(), 0x7FFFFFFF) : dataFree(); }

static void saveLabels() {
  File f = LittleFS.open(LB_FILE, "w");
  if (!f) return;
  for (int i = 0; i < gNLabels; i++) f.println(gLabels[i]);
  f.close();
}

void dsInit() {
  Lock l;
  gNLabels = 0;
  memset(gCounts, 0, sizeof gCounts);
  File f = LittleFS.open(LB_FILE, "r");
  if (f) {
    while (f.available() && gNLabels < MAX_LABELS) {
      String s = f.readStringUntil('\n'); s.trim();
      if (s.length()) gLabels[gNLabels++] = s;
    }
    f.close();
  }
  File d = LittleFS.open(DS_FILE, "r");
  if (d) {
    uint8_t rec[DS_REC_BYTES];
    while (d.read(rec, DS_REC_BYTES) == (int)DS_REC_BYTES) if (rec[0] < gNLabels) gCounts[rec[0]]++;
    d.close();
  }
}

int dsLabelCount() { return gNLabels; }
String dsLabelName(int i) { return (i >= 0 && i < gNLabels) ? gLabels[i] : String(); }
int dsCountOf(int i) { return (i >= 0 && i < gNLabels) ? gCounts[i] : 0; }
int dsTotal() { int t = 0; for (int i = 0; i < gNLabels; i++) t += gCounts[i]; return t; }

String dsSanitize(const String& raw) {
  String s;
  for (unsigned i = 0; i < raw.length() && (int)s.length() < MAX_LABEL_LEN; i++) {
    char c = raw[i];
    if (c < 32 || c > 126 || c == ',' || c == '"' || c == '\\' || c == '<' || c == '>' || c == '&') continue;
    s += c;
  }
  s.trim();
  return s;
}

int dsAppend(const String& labelIn, const int16_t* feats, int n) {
  String label = dsSanitize(labelIn);
  if (!label.length()) return -1;
  Lock l;
  int idx = -1;
  for (int i = 0; i < gNLabels; i++) if (gLabels[i] == label) { idx = i; break; }
  if (idx < 0) {
    if (gNLabels >= MAX_LABELS) return -1;
    idx = gNLabels++;
    gLabels[idx] = label; gCounts[idx] = 0;
    saveLabels();
  }
  int total = 0;
  for (int i = 0; i < gNLabels; i++) total += gCounts[i];
  int room = (int)MAX_SAMPLES - total;
  if (room <= 0) return -2;
  if (n > room) n = room;
  File f = LittleFS.open(DS_FILE, "a");
  if (!f) return -1;
  uint8_t lb = (uint8_t)idx;
  int stored = 0;
  for (int i = 0; i < n; i++) {
    if (f.write(&lb, 1) != 1) break;
    if (f.write((const uint8_t*)(feats + (size_t)i * sg::N_FEAT), sg::N_FEAT * 2) != sg::N_FEAT * 2) break;
    stored++;
  }
  f.close();
  gCounts[idx] += stored;
  return stored;
}

bool dsDeleteLabel(const String& labelIn) {
  String label = dsSanitize(labelIn);
  Lock l;
  int idx = -1;
  for (int i = 0; i < gNLabels; i++) if (gLabels[i] == label) idx = i;
  if (idx < 0) return false;
  File src = LittleFS.open(DS_FILE, "r");
  if (src) {
    File dst = LittleFS.open("/dataset.tmp", "w");
    if (!dst) { src.close(); return false; }
    uint8_t rec[DS_REC_BYTES];
    while (src.read(rec, DS_REC_BYTES) == (int)DS_REC_BYTES) {
      if (rec[0] == idx) continue;
      if (rec[0] > idx) rec[0]--;
      dst.write(rec, DS_REC_BYTES);
    }
    src.close(); dst.close();
    LittleFS.remove(DS_FILE);
    LittleFS.rename("/dataset.tmp", DS_FILE);
  }
  for (int i = idx; i < gNLabels - 1; i++) { gLabels[i] = gLabels[i + 1]; gCounts[i] = gCounts[i + 1]; }
  gNLabels--;
  saveLabels();
  return true;
}

bool dsClear() {
  Lock l;
  LittleFS.remove(DS_FILE);
  LittleFS.remove(LB_FILE);
  gNLabels = 0;
  memset(gCounts, 0, sizeof gCounts);
  return true;
}

bool dsLoad(std::vector<int16_t>& X, std::vector<uint8_t>& y, std::vector<std::string>& labels, size_t maxN) {
  Lock l;
  labels.clear();
  for (int i = 0; i < gNLabels; i++) labels.push_back(gLabels[i].c_str());
  File d = LittleFS.open(DS_FILE, "r");
  if (!d) return false;
  int total = 0;
  for (int i = 0; i < gNLabels; i++) total += gCounts[i];
  // keepN[c] of cnt[c] records are kept, evenly spaced, preserving recording order
  int keepN[MAX_LABELS], seen[MAX_LABELS];
  for (int i = 0; i < gNLabels; i++) {
    keepN[i] = (size_t)total <= maxN ? gCounts[i] : (gCounts[i] ? max(1, (int)((float)gCounts[i] * maxN / total)) : 0);
    seen[i] = 0;
  }
  size_t kept = 0;
  for (int i = 0; i < gNLabels; i++) kept += keepN[i];
  X.reserve(kept * sg::N_FEAT);
  y.reserve(kept);
  uint8_t rec[DS_REC_BYTES];
  while (d.read(rec, DS_REC_BYTES) == (int)DS_REC_BYTES) {
    uint8_t c = rec[0];
    if (c >= gNLabels || gCounts[c] == 0) continue;
    int j = seen[c]++;
    bool keep = ((int64_t)(j + 1) * keepN[c] / gCounts[c]) > ((int64_t)j * keepN[c] / gCounts[c]);
    if (!keep) continue;
    int16_t tmp[sg::N_FEAT];
    memcpy(tmp, rec + 1, sizeof tmp);        // rec+1 is odd-aligned: copy instead of casting
    y.push_back(c);
    X.insert(X.end(), tmp, tmp + sg::N_FEAT);
  }
  d.close();
  return true;
}

void dsExportCsv(const std::function<void(const char*, size_t)>& sink) {
  Lock l;
  String hdr = "label";
  for (int k = 0; k < sg::N_FEAT; k++) { hdr += ",f"; hdr += k; }
  hdr += "\n";
  sink(hdr.c_str(), hdr.length());
  File d = LittleFS.open(DS_FILE, "r");
  if (!d) return;
  uint8_t rec[DS_REC_BYTES];
  char buf[1600];
  size_t fill = 0;
  while (d.read(rec, DS_REC_BYTES) == (int)DS_REC_BYTES) {
    if (rec[0] >= gNLabels) continue;
    int16_t q[sg::N_FEAT];
    memcpy(q, rec + 1, sizeof q);
    if (fill > sizeof buf - 900) { sink(buf, fill); fill = 0; }
    fill += snprintf(buf + fill, sizeof buf - fill, "%s", gLabels[rec[0]].c_str());
    for (int k = 0; k < sg::N_FEAT; k++) fill += snprintf(buf + fill, sizeof buf - fill, ",%.5f", sg::dequantFeat(q[k]));
    buf[fill++] = '\n';
  }
  if (fill) sink(buf, fill);
  d.close();
}
