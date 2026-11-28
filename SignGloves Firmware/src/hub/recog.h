#pragma once
#include <Arduino.h>
#include <vector>
#include "config.h"
#include "sg_features.h"

struct RecogSnap {
  bool  modelLoaded = false;
  int   modelLabels = 0;
  char  label[MAX_LABEL_LEN + 1] = "";            // current prediction (may be below threshold)
  float conf = 0;
  char  topLabel[3][MAX_LABEL_LEN + 1] = {"", "", ""};
  float topP[3] = {0, 0, 0};
  char  lastSign[MAX_LABEL_LEN + 1] = "";         // last *accepted* sign
  uint32_t lastSignMs = 0;
  bool  alive[2] = {false, false};
  float ch[sg::N_CH] = {0};                       // latest normalised frame
  uint8_t recState = 0;                           // 0 idle, 1 countdown, 2 recording
  int   recGot = 0;
  float recLeft = 0;                              // seconds left in current phase
  char  recLabel[MAX_LABEL_LEN + 1] = "";
  uint8_t trainState = 0;                         // 0 idle, 1 running, 2 done, 3 error
  int   tEpoch = 0, tEpochs = 0, tSamples = 0, tClasses = 0;
  float tLoss = 0, tAcc = 0, tVal = -1;
  char  tMsg[72] = "";
  bool  calActive = false;
  float calLeft = 0;
};

void   recogBegin();
void   recogTick();                                  // call from loop(): phrase timing
void   recogGetSnap(RecogSnap& s);
String recogSentence();
String recogLastSpoken();
void   recogClearSentence();
void   recogSpeakSentenceNow();

bool   recogRecordStart(const String& label, float secs, String& err);
void   recogRecordStop();

bool   recogTrainStart(int hidden, int epochs, String& err);
void   recogTrainCancel();

bool   recogInstallModel(const uint8_t* data, size_t len, String& err);   // validate + persist + activate
void   recogClearModel();
std::vector<String> recogModelLabels();

void   recogCalibStart(float secs);
