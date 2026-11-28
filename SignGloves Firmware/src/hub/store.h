// Storage: LittleFS (dataset + model, always) and optional microSD (TTS audio cache).
#pragma once
#include <Arduino.h>
#include <FS.h>
#include <vector>
#include <string>
#include <functional>
#include "sg_features.h"

bool    storeBegin();
fs::FS& fsData();          // LittleFS
fs::FS& fsCache();         // SD when present, else LittleFS
bool    sdOk();
size_t  dataFree();        // free bytes on LittleFS
size_t  cacheFree();       // free bytes where TTS audio is cached

// /dataset.bin : records of [u8 labelIndex][int16 feat[N_FEAT]] in recording order (oldest first)
// /labels.txt  : one label per line, index = line number
constexpr size_t DS_REC_BYTES = 1 + sg::N_FEAT * 2;

void   dsInit();
int    dsLabelCount();
String dsLabelName(int i);
int    dsCountOf(int i);
int    dsTotal();
String dsSanitize(const String& raw);                   // trims, strips , " and control chars, limits length
int    dsAppend(const String& label, const int16_t* feats, int n);   // samples stored, or <0: -1 bad/full label table, -2 dataset full
bool   dsDeleteLabel(const String& label);
bool   dsClear();
// Loads the dataset into RAM. If it holds more than maxN samples, an evenly-spaced per-label subsample is returned.
bool   dsLoad(std::vector<int16_t>& X, std::vector<uint8_t>& y, std::vector<std::string>& labels, size_t maxN);
void   dsExportCsv(const std::function<void(const char*, size_t)>& sink);
