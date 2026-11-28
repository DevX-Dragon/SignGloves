#include "web.h"
#include "webpage.h"
#include "config.h"
#include "settings.h"
#include "store.h"
#include "recog.h"
#include "link.h"
#include "audio.h"
#include <WebServer.h>
#include <WiFi.h>
#include <ArduinoJson.h>

static WebServer server(80);
static std::vector<uint8_t> gUpload;
static bool gUploadTooBig = false;
static bool gRebootPending = false;
static uint32_t gRebootAt = 0;

static void sendJson(JsonDocument& d, int code = 200) {
  String s; serializeJson(d, s);
  server.send(code, "application/json", s);
}
static void ok(const char* msg = "ok") { server.send(200, "text/plain", msg); }
static void fail(int code, const String& m) { server.send(code, "text/plain", m); }

static void handleState() {
  RecogSnap s; recogGetSnap(s);
  JsonDocument d;
  d["uptime"] = millis() / 1000;
  d["heap"] = ESP.getFreeHeap();
  d["maxblk"] = ESP.getMaxAllocHeap();
  JsonObject net = d["net"].to<JsonObject>();
  net["sta"] = linkStaConnected(); net["ip"] = linkStaConnected() ? linkStaIp().c_str() : "";
  net["apIp"] = linkApIp().c_str(); net["ch"] = linkChannel(); net["rssi"] = linkRssi();
  d["sd"] = sdOk(); d["flashFree"] = dataFree();
  JsonArray gl = d["gloves"].to<JsonArray>();
  for (int h = 0; h < 2; h++) {
    GloveInfo gi; linkInfo(h, gi);
    JsonObject g = gl.add<JsonObject>();
    g["alive"] = gi.alive; g["hz"] = gi.rateHz; g["lost"] = gi.lost; g["flags"] = gi.flags;
    JsonArray fr = g["flexRaw"].to<JsonArray>(), fn = g["flex"].to<JsonArray>(), gv = g["grav"].to<JsonArray>(), gy = g["gyro"].to<JsonArray>();
    for (int i = 0; i < 5; i++) { fr.add(gi.last.flex[i]); fn.add(serialized(String(s.ch[h * sg::CH_PER_HAND + i], 2))); }
    for (int i = 0; i < 3; i++) { gv.add(gi.last.grav[i] / 10000.0f); gy.add(gi.last.gyro[i] / 10.0f); }
  }
  JsonObject p = d["pred"].to<JsonObject>();
  p["model"] = s.modelLoaded; p["nLabels"] = s.modelLabels; p["label"] = s.label; p["conf"] = s.conf;
  p["last"] = s.lastSign; p["lastAgo"] = s.lastSign[0] ? (millis() - s.lastSignMs) : 0;
  JsonArray top = p["top"].to<JsonArray>();
  for (int t = 0; t < 3; t++) if (s.topLabel[t][0]) { JsonObject o = top.add<JsonObject>(); o["l"] = s.topLabel[t]; o["p"] = s.topP[t]; }
  d["sentence"] = recogSentence().c_str(); d["spoken"] = recogLastSpoken().c_str();
  JsonObject r = d["rec"].to<JsonObject>();
  r["state"] = s.recState; r["label"] = s.recLabel; r["got"] = s.recGot; r["left"] = s.recLeft;
  JsonObject t = d["train"].to<JsonObject>();
  t["state"] = s.trainState; t["epoch"] = s.tEpoch; t["epochs"] = s.tEpochs; t["loss"] = s.tLoss;
  t["acc"] = s.tAcc; t["val"] = s.tVal; t["samples"] = s.tSamples; t["classes"] = s.tClasses; t["msg"] = s.tMsg;
  JsonObject c = d["calib"].to<JsonObject>();
  c["active"] = s.calActive; c["left"] = s.calLeft; c["valid"] = gCal.valid;
  JsonObject ds = d["data"].to<JsonObject>();
  ds["total"] = dsTotal(); ds["max"] = (int)MAX_SAMPLES; ds["trainMax"] = (int)TRAIN_MAX_SAMPLES;
  JsonArray labs = ds["labels"].to<JsonArray>();
  for (int i = 0; i < dsLabelCount(); i++) { JsonObject o = labs.add<JsonObject>(); o["n"] = dsLabelName(i).c_str(); o["c"] = dsCountOf(i); o["tts"] = audioIsCached(dsLabelName(i)); }
  JsonObject tt = d["tts"].to<JsonObject>();
  tt["status"] = audioStatus().c_str(); tt["err"] = audioLastError().c_str(); tt["busy"] = audioBusy();
  JsonObject cf = d["cfg"].to<JsonObject>();
  cf["ssid"] = gCfg.wifiSsid.c_str(); cf["keySet"] = gCfg.apiKey.length() > 0; cf["voice"] = gCfg.voice.c_str();
  cf["speakMode"] = gCfg.speakMode; cf["volume"] = gCfg.volume; cf["minConf"] = gCfg.minConf;
  cf["phraseMs"] = gCfg.phraseMs; cf["ttsOn"] = gCfg.ttsOn; cf["rate"] = gCfg.sampleRate; cf["speed"] = gCfg.speed;
  sendJson(d);
}

static void handleConfig() {
  JsonDocument d;
  if (deserializeJson(d, server.arg("plain"))) { fail(400, "bad json"); return; }
  bool wifiChanged = false;
  if (d["ssid"].is<const char*>()) { String v = d["ssid"].as<const char*>(); if (v != gCfg.wifiSsid) wifiChanged = true; gCfg.wifiSsid = v; }
  if (d["pass"].is<const char*>() && strlen(d["pass"]) > 0) { gCfg.wifiPass = d["pass"].as<const char*>(); wifiChanged = true; }
  if (d["key"].is<const char*>() && strlen(d["key"]) > 0) gCfg.apiKey = d["key"].as<const char*>();
  if (d["voice"].is<const char*>()) gCfg.voice = d["voice"].as<const char*>();
  if (!d["speakMode"].isNull()) gCfg.speakMode = constrain((int)d["speakMode"], 0, 1);
  if (!d["volume"].isNull()) gCfg.volume = constrain((int)d["volume"], 0, 100);
  if (!d["minConf"].isNull()) gCfg.minConf = constrain((float)d["minConf"], 0.3f, 0.99f);
  if (!d["phraseMs"].isNull()) gCfg.phraseMs = constrain((int)d["phraseMs"], 800, 10000);
  if (!d["ttsOn"].isNull()) gCfg.ttsOn = d["ttsOn"];
  if (!d["rate"].isNull()) gCfg.sampleRate = constrain((int)d["rate"], 8000, 32000);
  if (!d["speed"].isNull()) gCfg.speed = constrain((float)d["speed"], 0.5f, 2.0f);
  settingsSave();
  if (wifiChanged) { gRebootPending = true; gRebootAt = millis() + 1500; ok("saved; rebooting to join Wi-Fi"); }
  else ok("saved");
}

static void handleDatasetCsv() {
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.sendHeader("Content-Disposition", "attachment; filename=dataset.csv");
  server.send(200, "text/csv", "");
  dsExportCsv([](const char* b, size_t n) { server.sendContent(b, n); });
  server.sendContent("");
}

static void handleModelUploadDone() {
  if (gUploadTooBig) { fail(413, "model too large"); return; }
  String err;
  if (recogInstallModel(gUpload.data(), gUpload.size(), err)) { audioChime(CHIME_OK); ok("model installed"); }
  else fail(400, err);
  gUpload.clear(); gUpload.shrink_to_fit();
}
static void handleModelUpload() {
  HTTPUpload& u = server.upload();
  if (u.status == UPLOAD_FILE_START) { gUpload.clear(); gUploadTooBig = false; }
  else if (u.status == UPLOAD_FILE_WRITE) {
    if (gUpload.size() + u.currentSize > 100000) gUploadTooBig = true;
    else gUpload.insert(gUpload.end(), u.buf, u.buf + u.currentSize);
  }
}

void webBegin() {
  server.on("/", HTTP_GET, []() { server.send_P(200, "text/html", INDEX_HTML); });
  server.on("/api/state", HTTP_GET, handleState);
  server.on("/api/config", HTTP_POST, handleConfig);
  server.on("/api/record", HTTP_POST, []() {
    String err;
    if (recogRecordStart(server.arg("label"), server.arg("secs").toFloat() > 0 ? server.arg("secs").toFloat() : 3.5f, err)) ok(); else fail(400, err);
  });
  server.on("/api/record/stop", HTTP_POST, []() { recogRecordStop(); ok(); });
  server.on("/api/train", HTTP_POST, []() {
    String err;
    if (recogTrainStart(server.arg("hidden").toInt() ? server.arg("hidden").toInt() : 24,
                        server.arg("epochs").toInt() ? server.arg("epochs").toInt() : 120, err)) ok(); else fail(400, err);
  });
  server.on("/api/train/cancel", HTTP_POST, []() { recogTrainCancel(); ok(); });
  server.on("/api/label/delete", HTTP_POST, []() { dsDeleteLabel(server.arg("label")) ? ok() : fail(404, "no such label"); });
  server.on("/api/dataset/clear", HTTP_POST, []() { dsClear(); ok(); });
  server.on("/api/dataset.csv", HTTP_GET, handleDatasetCsv);
  server.on("/api/model.bin", HTTP_GET, []() {
    File f = fsData().open("/model.bin", "r");
    if (!f) { fail(404, "no model"); return; }
    server.streamFile(f, "application/octet-stream"); f.close();
  });
  server.on("/api/model", HTTP_POST, handleModelUploadDone, handleModelUpload);
  server.on("/api/model/clear", HTTP_POST, []() { recogClearModel(); ok(); });
  server.on("/api/calib/start", HTTP_POST, []() { recogCalibStart(server.arg("secs").toFloat() > 0 ? server.arg("secs").toFloat() : 6); ok(); });
  server.on("/api/gyro/zero", HTTP_POST, []() { linkSendCmd(sg::HAND_HUB, sg::CMD_CALIB_GYRO, 0); ok(); });
  server.on("/api/identify", HTTP_POST, []() { linkSendCmd(server.arg("hand").toInt() == 1 ? 1 : 0, sg::CMD_IDENTIFY, 0); ok(); });
  server.on("/api/speak", HTTP_POST, []() { audioSpeak(server.arg("text")); ok(); });
  server.on("/api/sentence/speak", HTTP_POST, []() { recogSpeakSentenceNow(); ok(); });
  server.on("/api/sentence/clear", HTTP_POST, []() { recogClearSentence(); ok(); });
  server.on("/api/precache", HTTP_POST, []() {
    int n = 0;
    std::vector<String> labs = recogModelLabels();
    if (labs.empty()) for (int i = 0; i < dsLabelCount(); i++) labs.push_back(dsLabelName(i));
    for (auto& l : labs) if (l.length() && l[0] != '_' && !audioIsCached(l)) { audioCacheOnly(l); if (++n >= 7) break; }
    server.send(200, "text/plain", String(n) + " queued");
  });
  server.on("/api/reboot", HTTP_POST, []() { ok("rebooting"); gRebootPending = true; gRebootAt = millis() + 500; });
  server.onNotFound([]() { fail(404, "not found"); });
  server.begin();
}

void webLoop() {
  server.handleClient();
  if (gRebootPending && millis() > gRebootAt) ESP.restart();
}
