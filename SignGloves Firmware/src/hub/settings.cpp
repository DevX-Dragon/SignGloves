#include "settings.h"
#include "config.h"
#include <Preferences.h>

Settings gCfg;
Calib gCal;

void settingsLoad() {
  Preferences p;
  p.begin("sg", true);
  gCfg.wifiSsid  = p.getString("ssid", SECRET_WIFI_SSID);
  gCfg.wifiPass  = p.getString("pass", SECRET_WIFI_PASS);
  gCfg.apiKey    = p.getString("key", SECRET_HC_KEY);
  gCfg.voice     = p.getString("voice", HC_DEFAULT_VOICE);
  gCfg.speakMode = p.getUChar("mode", 0);
  gCfg.volume    = p.getUChar("vol", 70);
  gCfg.minConf   = p.getFloat("conf", 0.75f);
  gCfg.phraseMs  = p.getUShort("phrase", 2200);
  gCfg.ttsOn     = p.getBool("tts", true);
  gCfg.sampleRate = p.getUShort("rate", 16000);
  gCfg.speed     = p.getFloat("speed", 1.0f);
  p.end();
}

void settingsSave() {
  Preferences p;
  p.begin("sg", false);
  p.putString("ssid", gCfg.wifiSsid);
  p.putString("pass", gCfg.wifiPass);
  p.putString("key", gCfg.apiKey);
  p.putString("voice", gCfg.voice);
  p.putUChar("mode", gCfg.speakMode);
  p.putUChar("vol", gCfg.volume);
  p.putFloat("conf", gCfg.minConf);
  p.putUShort("phrase", gCfg.phraseMs);
  p.putBool("tts", gCfg.ttsOn);
  p.putUShort("rate", gCfg.sampleRate);
  p.putFloat("speed", gCfg.speed);
  p.end();
}

void calibLoad() {
  for (int i = 0; i < 10; i++) { gCal.lo[i] = 0; gCal.hi[i] = 4092; }
  gCal.valid = false;
  Preferences p;
  p.begin("sg", true);
  if (p.getBytesLength("cal") == sizeof(float) * 20) {
    float buf[20];
    p.getBytes("cal", buf, sizeof buf);
    memcpy(gCal.lo, buf, sizeof(float) * 10);
    memcpy(gCal.hi, buf + 10, sizeof(float) * 10);
    gCal.valid = true;
  }
  p.end();
}

void calibSave() {
  float buf[20];
  memcpy(buf, gCal.lo, sizeof(float) * 10);
  memcpy(buf + 10, gCal.hi, sizeof(float) * 10);
  Preferences p;
  p.begin("sg", false);
  p.putBytes("cal", buf, sizeof buf);
  p.end();
  gCal.valid = true;
}
