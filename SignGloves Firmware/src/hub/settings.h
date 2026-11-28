#pragma once
#include <Arduino.h>

struct Settings {
  String   wifiSsid, wifiPass, apiKey, voice;
  uint8_t  speakMode = 0;      // 0 = speak every recognised sign immediately, 1 = collect a phrase, speak after a pause
  uint8_t  volume = 70;        // 0..100
  float    minConf = 0.75f;    // minimum mean confidence for a sign to count
  uint16_t phraseMs = 2200;    // pause that ends a phrase (speakMode 1)
  bool     ttsOn = true;
  uint16_t sampleRate = 16000; // requested from the TTS API (WAV, mono)
  float    speed = 1.0f;       // TTS speaking rate 0.5..2
};
extern Settings gCfg;
void settingsLoad();
void settingsSave();

// Flex calibration: per hand, per finger raw range (sum-of-4 ADC counts, 0..4092)
struct Calib {
  float lo[10], hi[10];
  bool  valid = false;
};
extern Calib gCal;
void calibLoad();
void calibSave();
