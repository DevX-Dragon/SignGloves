#pragma once
#include <Arduino.h>

constexpr int PIN_SPI_SCK  = 18;   // microSD (VSPI)
constexpr int PIN_SPI_MISO = 19;
constexpr int PIN_SPI_MOSI = 23;
constexpr int PIN_SD_CS    = 4;
constexpr int PIN_SDA      = 21;   // OLED 128x64 I2C
constexpr int PIN_SCL      = 22;
constexpr uint8_t OLED_I2C_ADDR = 0x3C;
constexpr int PIN_I2S_BCLK = 26;   // MAX98357A
constexpr int PIN_I2S_LRC  = 25;
constexpr int PIN_I2S_DIN  = 33;
constexpr int PIN_LED      = 2;    // DevKit on-board LED

#define SG_AP_SSID "SignGloves"
#define SG_AP_PASS "signgloves"          // >= 8 chars (WPA2). Change it if others are around.
#define SG_HOSTNAME "signgloves"          // http://signgloves.local when on your router

// Docs: https://docs.ai.hackclub.com/guide/replicate.html
constexpr const char* HC_REPLICATE_BASE = "https://ai.hackclub.com/proxy/v1/replicate";
constexpr const char* HC_TTS_MODEL      = "minimax/speech-02-turbo";
constexpr const char* HC_DEFAULT_VOICE  = "Wise_Woman";

#if __has_include("secrets.h")
#include "secrets.h"
#endif
#ifndef SECRET_WIFI_SSID
#define SECRET_WIFI_SSID ""
#endif
#ifndef SECRET_WIFI_PASS
#define SECRET_WIFI_PASS ""
#endif
#ifndef SECRET_HC_KEY
#define SECRET_HC_KEY ""
#endif

constexpr int MAX_LABELS = 48;
constexpr int MAX_LABEL_LEN = 24;
constexpr size_t MAX_SAMPLES = 3000;       // dataset kept on flash (LittleFS): ~400 KB
constexpr size_t TRAIN_MAX_SAMPLES = 450;  // on-device trainer works on a balanced subsample of at most this many (RAM)
