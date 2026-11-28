#pragma once
#include <Arduino.h>
void uiBegin();
void uiMessage(const char* line1, const char* line2 = "");   // boot / status splash
void uiTick();                                                // call often; redraws at ~8 Hz
