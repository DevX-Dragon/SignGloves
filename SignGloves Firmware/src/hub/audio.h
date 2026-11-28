// Speaker output (MAX98357A over I2S) and text-to-speech through Hack Club AI.
//
// TTS flow: text -> POST {HC}/models/minimax/speech-02-turbo/predictions (WAV, mono, 16 kHz)
//           -> output URL -> HTTPS download streamed straight into I2S AND into a cache file.
// Next time the same word is needed it plays from the cache instantly and works offline.
#pragma once
#include <Arduino.h>

enum Chime { CHIME_BOOT, CHIME_OK, CHIME_ERR, CHIME_REC_START, CHIME_REC_END, CHIME_TICK, CHIME_SIGN };

void   audioBegin();
void   audioTone(uint16_t freqHz, uint16_t ms);     // freq 0 = silence
void   audioChime(Chime c);
void   audioSpeak(const String& text);              // queue: cached -> play, else fetch+play(+cache), else beep
void   audioCacheOnly(const String& text);          // queue: fetch + cache without playing
bool   audioIsCached(const String& text);
bool   audioBusy();
String audioStatus();                               // idle | synthesising | downloading
String audioLastError();
