// Hub radio: Wi-Fi (AP always on + optional STA to your router) and ESP-NOW reception from the two gloves.
#pragma once
#include <Arduino.h>
#include "protocol.h"

struct GloveInfo {
  bool     alive = false;     // frame received within the last 300 ms
  uint32_t ageMs = 0;
  float    rateHz = 0;
  uint32_t frames = 0, lost = 0;
  uint8_t  flags = 0;
  uint8_t  mac[6] = {0};
  sg::Data last;
};

// progress(msg) is called with short status strings while connecting (for the OLED).
void linkBegin(void (*progress)(const char*));
// Newest frame of a hand. Returns false if no frame has ever arrived. seq lets the caller detect new frames.
bool linkLatest(int hand, sg::Data& out, uint32_t& ageMs);
void linkInfo(int hand, GloveInfo& out);
void linkSendCmd(int hand, uint8_t cmd, uint8_t arg);    // hand = 0, 1 or sg::HAND_HUB (both)

bool   linkStaConnected();
String linkStaIp();
String linkApIp();
int    linkChannel();
int    linkRssi();
