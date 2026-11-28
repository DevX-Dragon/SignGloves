#include "audio.h"
#include "config.h"
#include "settings.h"
#include "store.h"
#include "link.h"
#include <driver/i2s.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <math.h>
#include <algorithm>
#include <vector>

static const i2s_port_t I2S_PORT = I2S_NUM_0;
static uint32_t gRate = 0;
static QueueHandle_t gQ = nullptr;
static SemaphoreHandle_t gMu = nullptr;
static volatile uint8_t gState = 0;     // 0 idle, 1 synthesising, 2 downloading/playing
static String gErr;

struct Item { uint8_t kind; uint16_t a, b; char text[104]; };
enum { K_TONE = 0, K_SPEAK = 1, K_CACHE = 2, K_CHIME = 3 };

static void setErr(const String& e) {
  xSemaphoreTake(gMu, portMAX_DELAY); gErr = e; xSemaphoreGive(gMu);
  if (e.length()) Serial.printf("[tts] %s\n", e.c_str());
}
String audioLastError() { xSemaphoreTake(gMu, portMAX_DELAY); String e = gErr; xSemaphoreGive(gMu); return e; }
String audioStatus() { return gState == 0 ? "idle" : gState == 1 ? "synthesising" : "downloading"; }
bool audioBusy() { return gState != 0 || (gQ && uxQueueMessagesWaiting(gQ) > 0); }

static void i2sInit() {
  i2s_config_t cfg;
  memset(&cfg, 0, sizeof cfg);
  cfg.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX);
  cfg.sample_rate = 16000;
  cfg.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
  cfg.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;      // we duplicate mono to both slots: MAX98357A mixes (L+R)/2
  cfg.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  cfg.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
  cfg.dma_buf_count = 8;
  cfg.dma_buf_len = 256;
  cfg.use_apll = false;
  cfg.tx_desc_auto_clear = true;                        // underrun => silence, not a stuck buzz
  i2s_driver_install(I2S_PORT, &cfg, 0, nullptr);
  i2s_pin_config_t pins;
  memset(&pins, 0, sizeof pins);
  pins.mck_io_num = I2S_PIN_NO_CHANGE;
  pins.bck_io_num = PIN_I2S_BCLK;
  pins.ws_io_num = PIN_I2S_LRC;
  pins.data_out_num = PIN_I2S_DIN;
  pins.data_in_num = I2S_PIN_NO_CHANGE;
  i2s_set_pin(I2S_PORT, &pins);
  gRate = 16000;
}

static void setRate(uint32_t r) {
  if (r < 4000 || r > 48000 || r == gRate) return;
  i2s_set_sample_rates(I2S_PORT, r);
  gRate = r;
}

static float volGain() { float v = gCfg.volume / 100.0f; return v * v; }

static void playTone(uint16_t freq, uint16_t ms) {
  setRate(16000);
  const int total = 16 * ms;
  const float amp = 9000.0f * volGain();
  const float w = 2.0f * (float)M_PI * freq / 16000.0f;
  int16_t buf[512];
  static float phase = 0;
  for (int n = 0; n < total;) {
    int chunk = min(256, total - n);
    for (int i = 0; i < chunk; i++) {
      float env = min(1.0f, min(n + i, total - n - i) / 160.0f);     // 10 ms fade in/out: no clicks
      int16_t s = freq ? (int16_t)(sinf(phase) * amp * env) : 0;
      phase += w; if (phase > 6.2831853f) phase -= 6.2831853f;
      buf[2 * i] = s; buf[2 * i + 1] = s;
    }
    size_t wr;
    i2s_write(I2S_PORT, buf, chunk * 4, &wr, portMAX_DELAY);
    n += chunk;
  }
}

static void playChime(int c) {
  switch (c) {
    case CHIME_BOOT:      playTone(660, 80); playTone(880, 80); playTone(1320, 140); break;
    case CHIME_OK:        playTone(880, 70); playTone(1320, 110); break;
    case CHIME_ERR:       playTone(300, 160); playTone(220, 220); break;
    case CHIME_REC_START: playTone(1000, 200); break;
    case CHIME_REC_END:   playTone(1200, 80); playTone(0, 40); playTone(1200, 80); break;
    case CHIME_TICK:      playTone(700, 40); break;
    case CHIME_SIGN:      playTone(1046, 50); break;
  }
}

class WavSink : public Stream {
 public:
  WavSink(bool play, File* cache) : play_(play), cache_(cache), gain_(volGain()) {}
  size_t write(uint8_t b) override { return write(&b, 1); }
  size_t write(const uint8_t* b, size_t n) override {
    if (cache_ && *cache_) cache_->write(b, n);
    total_ += n;
    if (failed_) return n;
    if (!started_) {
      size_t take = min(n, sizeof(hdr_) - hdrLen_);
      memcpy(hdr_ + hdrLen_, b, take);
      hdrLen_ += take;
      if (!tryParse()) {
        if (hdrLen_ >= sizeof(hdr_)) failed_ = true;
        return n;
      }
      started_ = true;
      if (play_) setRate(rate_);
      feed(hdr_ + dataOff_, hdrLen_ - dataOff_);
      if (take < n) feed(b + take, n - take);
      return n;
    }
    feed(b, n);
    return n;
  }
  int available() override { return 0; }
  int read() override { return -1; }
  int peek() override { return -1; }
  void flush() override {}

  void finish() {
    if (play_ && started_) {
      flushOut();
      static int16_t sil[512];
      memset(sil, 0, sizeof sil);
      for (uint32_t left = rate_ / 8; left > 0;) {          // ~125 ms of silence lets the DMA queue drain
        size_t c = min<uint32_t>(left, 256), wr;
        i2s_write(I2S_PORT, sil, c * 4, &wr, portMAX_DELAY);
        left -= c;
      }
    }
  }
  bool ok() const { return started_ && !failed_ && pcmBytes_ > 0; }
  uint32_t total() const { return total_; }

 private:
  bool play_;
  File* cache_;
  float gain_;
  bool started_ = false, failed_ = false;
  uint8_t hdr_[512];
  size_t hdrLen_ = 0, dataOff_ = 0;
  uint32_t rate_ = 16000, dataLen_ = 0, remaining_ = 0, total_ = 0, pcmBytes_ = 0;
  uint16_t ch_ = 1;
  bool boundedLen_ = false;
  uint8_t acc_[4];
  uint8_t accN_ = 0;
  int16_t out_[512];
  size_t outN_ = 0;

  static uint32_t rd32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
  static uint16_t rd16(const uint8_t* p) { return p[0] | (p[1] << 8); }

  bool tryParse() {
    if (hdrLen_ < 12) return false;
    if (memcmp(hdr_, "RIFF", 4) != 0 || memcmp(hdr_ + 8, "WAVE", 4) != 0) { failed_ = true; return false; }
    size_t pos = 12;
    bool haveFmt = false;
    while (pos + 8 <= hdrLen_) {
      uint32_t sz = rd32(hdr_ + pos + 4);
      if (!memcmp(hdr_ + pos, "fmt ", 4)) {
        if (pos + 8 + 16 > hdrLen_) return false;
        uint16_t tag = rd16(hdr_ + pos + 8);
        ch_ = rd16(hdr_ + pos + 10);
        rate_ = rd32(hdr_ + pos + 12);
        uint16_t bits = rd16(hdr_ + pos + 22);
        if ((tag != 1 && tag != 0xFFFE) || bits != 16 || ch_ < 1 || ch_ > 2) { failed_ = true; setErr("unsupported WAV format (need 16-bit PCM)"); return false; }
        haveFmt = true;
      } else if (!memcmp(hdr_ + pos, "data", 4)) {
        if (!haveFmt) { failed_ = true; return false; }
        dataOff_ = pos + 8;
        dataLen_ = sz;
        boundedLen_ = (sz != 0 && sz != 0xFFFFFFFFu);
        remaining_ = sz;
        return true;
      } else if (sz > 4096) { failed_ = true; return false; }
      pos += 8 + sz + (sz & 1);
    }
    return false;
  }

  void feed(const uint8_t* b, size_t n) {
    if (boundedLen_) { if (n > remaining_) n = remaining_; remaining_ -= n; }
    pcmBytes_ += n;
    if (!play_) return;
    const uint8_t fb = ch_ * 2;
    for (size_t i = 0; i < n; i++) {
      acc_[accN_++] = b[i];
      if (accN_ == fb) {
        accN_ = 0;
        int16_t l = (int16_t)(acc_[0] | (acc_[1] << 8));
        int16_t r = (ch_ == 2) ? (int16_t)(acc_[2] | (acc_[3] << 8)) : l;
        out_[outN_++] = scale(l);
        out_[outN_++] = scale(r);
        if (outN_ >= 512) flushOut();
      }
    }
  }
  int16_t scale(int16_t s) const {
    int32_t v = (int32_t)(s * gain_);
    return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
  }
  void flushOut() {
    if (!outN_) return;
    size_t wr;
    i2s_write(I2S_PORT, out_, outN_ * 2, &wr, portMAX_DELAY);
    outN_ = 0;
  }
};

static uint32_t cacheHash(const String& text) {
  String key = gCfg.voice + "|" + String(gCfg.sampleRate) + "|" + String(gCfg.speed, 2) + "|" + text;
  key.toLowerCase();
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < key.length(); i++) { h ^= (uint8_t)key[i]; h *= 16777619u; }
  return h;
}
static String cachePath(const String& text) {
  char p[32];
  snprintf(p, sizeof p, "/tts/%08x.wav", (unsigned)cacheHash(text));
  return String(p);
}
// Remembered positives, so the web UI can poll this without touching the SD card while the audio task uses it.
static std::vector<uint32_t> gKnown;
static void rememberCached(const String& text) {
  uint32_t h = cacheHash(text);
  xSemaphoreTake(gMu, portMAX_DELAY);
  if (std::find(gKnown.begin(), gKnown.end(), h) == gKnown.end()) gKnown.push_back(h);
  xSemaphoreGive(gMu);
}
bool audioIsCached(const String& text) {
  uint32_t h = cacheHash(text);
  xSemaphoreTake(gMu, portMAX_DELAY);
  bool known = std::find(gKnown.begin(), gKnown.end(), h) != gKnown.end();
  xSemaphoreGive(gMu);
  if (known) return true;
  if (audioBusy()) return false;                         // do not touch the card while the audio task may be using it
  if (fsCache().exists(cachePath(text))) { rememberCached(text); return true; }
  return false;
}

static bool playFromCache(const String& path) {
  File f = fsCache().open(path, "r");
  if (!f) return false;
  WavSink sink(true, nullptr);
  uint8_t buf[1024];
  while (f.available()) { int n = f.read(buf, sizeof buf); if (n <= 0) break; sink.write(buf, n); }
  f.close();
  sink.finish();
  if (!sink.ok()) { fsCache().remove(path); return false; }
  return true;
}

struct Pred { String id, status, output, error; };

static bool parsePrediction(const String& resp, Pred& p) {
  JsonDocument filter;
  filter["id"] = true; filter["status"] = true; filter["output"] = true; filter["error"] = true;
  JsonDocument doc;
  if (deserializeJson(doc, resp, DeserializationOption::Filter(filter))) return false;
  p.id = doc["id"] | "";
  p.status = doc["status"] | "";
  p.error = doc["error"] | "";
  JsonVariant o = doc["output"];
  if (o.is<const char*>()) p.output = o.as<const char*>();
  else if (o.is<JsonArray>() && o.size() > 0) p.output = o[0] | "";
  return true;
}

static bool ttsSynthesise(const String& text, String& url, String& err) {
  Pred p;
  {
    WiFiClientSecure cli;
    cli.setInsecure();      // see README: pin the CA bundle if you need server authentication
    HTTPClient http;
    String ep = String(HC_REPLICATE_BASE) + "/models/" + HC_TTS_MODEL + "/predictions";
    if (!http.begin(cli, ep)) { err = "cannot open connection"; return false; }
    http.setTimeout(65000);
    http.addHeader("Authorization", "Bearer " + gCfg.apiKey);
    http.addHeader("Content-Type", "application/json");
    http.addHeader("Prefer", "wait");                    // ask the proxy to hold the request until the audio is ready
    JsonDocument doc;
    JsonObject in = doc["input"].to<JsonObject>();
    in["text"] = text.c_str();
    in["voice_id"] = gCfg.voice.c_str();
    in["audio_format"] = "wav";
    in["sample_rate"] = gCfg.sampleRate;
    in["channel"] = "mono";
    in["speed"] = gCfg.speed;
    in["english_normalization"] = true;
    String body;
    serializeJson(doc, body);
    int code = http.POST(body);
    String resp = code > 0 ? http.getString() : String();
    http.end();
    if (code <= 0) { err = "network: " + HTTPClient::errorToString(code); return false; }
    if (code == 401 || code == 403) { err = "API key rejected (" + String(code) + ")"; return false; }
    if (code == 429) { err = "rate limited (429)"; return false; }
    if (code >= 300) { err = "HTTP " + String(code) + " " + resp.substring(0, 100); return false; }
    if (!parsePrediction(resp, p)) { err = "bad JSON from API"; return false; }
  }
  // Prefer: wait normally returns a finished prediction. If not, poll it.
  for (int i = 0; i < 40 && p.status != "succeeded"; i++) {
    if (p.status == "failed" || p.status == "canceled") { err = "synthesis " + p.status + ": " + p.error; return false; }
    if (!p.id.length()) { err = "no prediction id"; return false; }
    delay(1000);
    WiFiClientSecure cli;
    cli.setInsecure();
    HTTPClient http;
    if (!http.begin(cli, String(HC_REPLICATE_BASE) + "/predictions/" + p.id)) { err = "poll connect"; return false; }
    http.addHeader("Authorization", "Bearer " + gCfg.apiKey);
    int code = http.GET();
    String resp = code > 0 ? http.getString() : String();
    http.end();
    if (code != 200 || !parsePrediction(resp, p)) { err = "poll failed (" + String(code) + ")"; return false; }
  }
  if (p.status != "succeeded" || !p.output.length()) { err = "synthesis timed out"; return false; }
  url = p.output;
  return true;
}

static bool ttsDownload(const String& url, Stream* sink, String& err) {
  WiFiClientSecure cli;
  cli.setInsecure();
  HTTPClient http;
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  http.setReuse(false);
  if (!http.begin(cli, url)) { err = "download: cannot connect"; return false; }
  http.setTimeout(20000);
  if (url.indexOf("hackclub.com") >= 0) http.addHeader("Authorization", "Bearer " + gCfg.apiKey);
  int code = http.GET();
  if (code != 200) { err = "download HTTP " + String(code); http.end(); return false; }
  int n = http.writeToStream(sink);
  http.end();
  if (n <= 0) { err = "download empty/aborted"; return false; }
  return true;
}

static void fallbackBeeps(const String& text) {
  // No network and no cache: at least make a sound so the user knows a sign was recognised.
  playChime(CHIME_SIGN);
}

static void doSpeak(const String& textIn, bool play) {
  String text = textIn;
  text.trim();
  if (!text.length()) return;
  String path = cachePath(text);
  fs::FS& fs = fsCache();
  if (fs.exists(path)) {
    if (play) { gState = 2; bool ok = playFromCache(path); gState = 0; if (ok) return; }
    else return;
  }
  if (!gCfg.ttsOn) { if (play) fallbackBeeps(text); return; }
  if (!gCfg.apiKey.length()) { setErr("no Hack Club AI key set (web UI > Settings)"); if (play) fallbackBeeps(text); return; }
  if (!linkStaConnected()) { setErr("not connected to Wi-Fi: no internet for TTS"); if (play) fallbackBeeps(text); return; }
  if (ESP.getMaxAllocHeap() < 45000) { setErr("low memory for TLS"); if (play) fallbackBeeps(text); return; }

  gState = 1;
  String url, err;
  if (!ttsSynthesise(text, url, err)) { gState = 0; setErr(err); if (play) playChime(CHIME_ERR); return; }
  gState = 2;
  bool canCache = cacheFree() > 250000;
  String tmp = path + ".part";
  File cf;
  if (canCache) { fs.mkdir("/tts"); cf = fs.open(tmp, FILE_WRITE); }
  WavSink sink(play, cf ? &cf : nullptr);
  bool ok = ttsDownload(url, &sink, err);
  sink.finish();
  if (cf) cf.close();
  if (ok && sink.ok()) {
    if (canCache) { fs.remove(path); fs.rename(tmp, path); rememberCached(text); }
    setErr("");
  } else {
    if (canCache) fs.remove(tmp);
    setErr(err.length() ? err : String("audio stream not playable"));
    if (play) playChime(CHIME_ERR);
  }
  gState = 0;
}

static void audioTask(void*) {
  Item it;
  for (;;) {
    if (xQueueReceive(gQ, &it, portMAX_DELAY) != pdTRUE) continue;
    switch (it.kind) {
      case K_TONE:  playTone(it.a, it.b); break;
      case K_CHIME: playChime(it.a); break;
      case K_SPEAK: doSpeak(String(it.text), true); break;
      case K_CACHE: doSpeak(String(it.text), false); break;
    }
  }
}

void audioBegin() {
  gMu = xSemaphoreCreateMutex();
  gQ = xQueueCreate(8, sizeof(Item));
  i2sInit();
  fsCache().mkdir("/tts");
  xTaskCreatePinnedToCore(audioTask, "audio", 12288, nullptr, 2, nullptr, 1);
}

static void enqueue(const Item& it, bool dropOldest = false) {
  if (!gQ) return;
  if (xQueueSend(gQ, &it, 0) != pdTRUE && dropOldest) {
    Item junk;
    xQueueReceive(gQ, &junk, 0);
    xQueueSend(gQ, &it, 0);
  }
}
void audioTone(uint16_t f, uint16_t ms) { Item it{}; it.kind = K_TONE; it.a = f; it.b = ms; enqueue(it); }
void audioChime(Chime c) { Item it{}; it.kind = K_CHIME; it.a = c; enqueue(it); }
void audioSpeak(const String& t) { Item it{}; it.kind = K_SPEAK; strlcpy(it.text, t.c_str(), sizeof it.text); enqueue(it, true); }
void audioCacheOnly(const String& t) { Item it{}; it.kind = K_CACHE; strlcpy(it.text, t.c_str(), sizeof it.text); enqueue(it); }
