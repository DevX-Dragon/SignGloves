#include "link.h"
#include "config.h"
#include "settings.h"
#include <WiFi.h>
#include <ESPmDNS.h>
#include <esp_now.h>
#include <esp_wifi.h>

#if ESP_ARDUINO_VERSION_MAJOR != 2
#error "This firmware is pinned to Arduino-ESP32 2.x (platformio.ini: espressif32@6.9.0)"
#endif

static const uint8_t BCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

struct HandState {
  sg::Data d;
  bool     have = false;
  uint32_t lastRx = 0;
  uint16_t lastSeq = 0;
  uint32_t frames = 0, lost = 0;
  uint32_t winFrames = 0, winStart = 0;
  float    rate = 0;
  uint8_t  mac[6] = {0};
  bool     needPeer = false;
};
static HandState gH[2];
static portMUX_TYPE gMux = portMUX_INITIALIZER_UNLOCKED;
static volatile bool gHelloPending = false;
static uint8_t gChannel = 1;

static void onRecv(const uint8_t* mac, const uint8_t* data, int len) {
  if (sg::headerOk(data, len, sg::PKT_DATA) && len == (int)sizeof(sg::Data)) {
    const sg::Data* d = reinterpret_cast<const sg::Data*>(data);
    int h = d->h.hand;
    if (h < 0 || h > 1) return;
    portENTER_CRITICAL(&gMux);
    HandState& s = gH[h];
    if (s.have) {
      uint16_t gap = (uint16_t)(d->seq - s.lastSeq);
      if (gap > 1 && gap < 1000) s.lost += gap - 1;
    }
    s.d = *d;
    s.have = true;
    s.lastSeq = d->seq;
    s.lastRx = millis();
    s.frames++; s.winFrames++;
    if (memcmp(s.mac, mac, 6) != 0) { memcpy(s.mac, mac, 6); s.needPeer = true; }
    portEXIT_CRITICAL(&gMux);
  } else if (sg::headerOk(data, len, sg::PKT_HELLO)) {
    gHelloPending = true;
  }
}

static void sendBeacon() {
  uint8_t ch; wifi_second_chan_t sc;
  esp_wifi_get_channel(&ch, &sc);
  gChannel = ch;
  sg::Beacon b;
  sg::fillHeader(b.h, sg::PKT_BEACON, sg::HAND_HUB);
  b.channel = ch;
  b.ver = sg::PROTO_VER;
  esp_now_send(BCAST, reinterpret_cast<uint8_t*>(&b), sizeof b);
}

static void addPeer(const uint8_t* mac) {
  if (esp_now_is_peer_exist(mac)) return;
  esp_now_peer_info_t p;
  memset(&p, 0, sizeof p);
  memcpy(p.peer_addr, mac, 6);
  p.channel = 0;
  p.ifidx = WIFI_IF_STA;
  p.encrypt = false;
  esp_now_add_peer(&p);
}

static void linkTask(void*) {
  uint32_t lastBeacon = 0;
  for (;;) {
    uint32_t now = millis();
    if (gHelloPending || now - lastBeacon >= 500) {
      gHelloPending = false;
      sendBeacon();
      lastBeacon = now;
    }
    for (int h = 0; h < 2; h++) {
      uint8_t mac[6]; bool need = false;
      portENTER_CRITICAL(&gMux);
      if (gH[h].needPeer) { memcpy(mac, gH[h].mac, 6); gH[h].needPeer = false; need = true; }
      if (now - gH[h].winStart >= 1000) {
        gH[h].rate = gH[h].winFrames * 1000.0f / (now - gH[h].winStart + 1);
        gH[h].winFrames = 0; gH[h].winStart = now;
      }
      portEXIT_CRITICAL(&gMux);
      if (need) addPeer(mac);
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

void linkBegin(void (*progress)(const char*)) {
  auto say = [&](const char* m) { if (progress) progress(m); Serial.printf("[wifi] %s\n", m); };
  WiFi.persistent(false);
  WiFi.mode(WIFI_AP_STA);
  WiFi.setHostname(SG_HOSTNAME);
  WiFi.setSleep(false);
  WiFi.softAP(SG_AP_SSID, SG_AP_PASS, 1, 0, 4);
  if (gCfg.wifiSsid.length()) {
    say("Joining WiFi...");
    WiFi.setAutoReconnect(true);
    WiFi.begin(gCfg.wifiSsid.c_str(), gCfg.wifiPass.c_str());
    uint32_t t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < 15000) delay(100);
    if (WiFi.status() == WL_CONNECTED) {
      say("WiFi connected");
      MDNS.begin(SG_HOSTNAME);
    } else {
      // Stop the STA from scanning/hopping channels — that would knock the gloves off the link.
      say("WiFi failed: AP only");
      WiFi.setAutoReconnect(false);
      WiFi.disconnect(false, false);
      delay(200);
      esp_wifi_set_channel(1, WIFI_SECOND_CHAN_NONE);
    }
  }
  esp_wifi_set_ps(WIFI_PS_NONE);
  if (esp_now_init() != ESP_OK) { say("ESP-NOW init failed"); return; }
  esp_now_register_recv_cb(onRecv);
  addPeer(BCAST);
  for (int h = 0; h < 2; h++) gH[h].winStart = millis();
  xTaskCreatePinnedToCore(linkTask, "link", 3072, nullptr, 3, nullptr, 1);
  say("ESP-NOW ready");
}

bool linkLatest(int hand, sg::Data& out, uint32_t& ageMs) {
  bool have;
  portENTER_CRITICAL(&gMux);
  have = gH[hand].have;
  if (have) { out = gH[hand].d; ageMs = millis() - gH[hand].lastRx; }
  portEXIT_CRITICAL(&gMux);
  return have;
}

void linkInfo(int hand, GloveInfo& o) {
  portENTER_CRITICAL(&gMux);
  const HandState& s = gH[hand];
  o.ageMs = s.have ? millis() - s.lastRx : 0xFFFFFFFF;
  o.alive = s.have && o.ageMs < 300;
  o.rateHz = o.alive ? s.rate : 0;
  o.frames = s.frames; o.lost = s.lost;
  o.flags = s.d.flags;
  memcpy(o.mac, s.mac, 6);
  o.last = s.d;
  portEXIT_CRITICAL(&gMux);
}

void linkSendCmd(int hand, uint8_t cmd, uint8_t arg) {
  sg::Cmd c;
  sg::fillHeader(c.h, sg::PKT_CMD, (uint8_t)hand);
  c.cmd = cmd; c.arg = arg;
  for (int h = 0; h < 2; h++) {
    if (hand != sg::HAND_HUB && hand != h) continue;
    // unicast to a known glove; broadcast as a fallback (glove filters by hand id)
    const uint8_t* dst = BCAST;
    uint8_t mac[6];
    portENTER_CRITICAL(&gMux);
    bool known = gH[h].have;
    memcpy(mac, gH[h].mac, 6);
    portEXIT_CRITICAL(&gMux);
    if (known && esp_now_is_peer_exist(mac)) dst = mac;
    sg::Cmd cc = c; cc.h.hand = h;
    esp_now_send(dst, reinterpret_cast<uint8_t*>(&cc), sizeof cc);
  }
}

bool   linkStaConnected() { return WiFi.status() == WL_CONNECTED; }
String linkStaIp() { return WiFi.localIP().toString(); }
String linkApIp() { return WiFi.softAPIP().toString(); }
int    linkChannel() { return gChannel; }
int    linkRssi() { return WiFi.status() == WL_CONNECTED ? WiFi.RSSI() : 0; }
