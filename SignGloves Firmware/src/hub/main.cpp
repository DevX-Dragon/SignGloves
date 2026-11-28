#include <Arduino.h>
#include "config.h"
#include "settings.h"
#include "store.h"
#include "link.h"
#include "audio.h"
#include "recog.h"
#include "ui.h"
#include "web.h"

void setup() {
  Serial.begin(115200);
  pinMode(PIN_LED, OUTPUT);
  Serial.println("\nSignGloves hub firmware");
  settingsLoad();
  uiBegin();
  uiMessage("Starting...");
  bool fsOk = storeBegin();
  dsInit();
  audioBegin();
  uiMessage(fsOk ? "Storage ready" : "Storage FAILED", sdOk() ? "SD card found" : "no SD card");
  linkBegin([](const char* m) { uiMessage(m); });
  recogBegin();
  webBegin();
  String ip = linkStaConnected() ? linkStaIp() : linkApIp();
  Serial.printf("Web UI: http://%s  (AP: %s / %s)\n", ip.c_str(), SG_AP_SSID, SG_AP_PASS);
  uiMessage(("http://" + ip).c_str(), linkStaConnected() ? "(your router)" : "WiFi: " SG_AP_SSID);
  audioChime(CHIME_BOOT);
  delay(1500);
}

void loop() {
  webLoop();
  recogTick();
  uiTick();
  digitalWrite(PIN_LED, (millis() % 1500) < 60);
  delay(2);
}
