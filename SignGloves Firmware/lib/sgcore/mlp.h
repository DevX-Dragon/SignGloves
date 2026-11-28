// SignGloves — tiny MLP classifier: inference + on-device trainer (portable C++).
//   features(66) -> z-score -> Dense(H)+ReLU -> Dense(C) -> softmax
// The same SGM1 model file is produced by the on-device trainer and by tools/signgloves.py (PC trainer).
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string>
#include <vector>

namespace sg {

struct Model {
  int nIn = 0, nHid = 0, nOut = 0;
  std::vector<float> mean, stdev;       // [nIn]
  std::vector<float> W1, b1, W2, b2;    // W1[nHid][nIn], W2[nOut][nHid] (row-major)
  std::vector<std::string> labels;      // [nOut]
  bool valid() const { return nIn > 0 && nHid > 0 && nOut > 1 && (int)labels.size() == nOut; }
};

//  "SGM1" | u16 nIn | u16 nHid | u16 nOut | f32 mean[nIn] | f32 std[nIn] | f32 W1[nHid*nIn] | f32 b1[nHid]
//  | f32 W2[nOut*nHid] | f32 b2[nOut] | nOut x (u8 len, bytes) | u32 crc32(of everything before)
uint32_t crc32(const uint8_t* d, size_t n, uint32_t crc = 0);
bool     modelParse(const uint8_t* buf, size_t len, Model& m, std::string* err = nullptr);
void     modelSerialize(const Model& m, std::vector<uint8_t>& out);

// feat: raw (un-normalised) N features. probs: nOut floats. Returns argmax.
int modelPredict(const Model& m, const float* feat, float* probs);

struct TrainOptions {
  int   hidden = 32;
  int   epochs = 120;
  int   batch  = 16;
  float lr     = 0.01f;
  float l2     = 1e-4f;
  float noise  = 0.05f;    // gaussian noise (in z-score units) added to inputs while training — regulariser
  float valFrac = 0.15f;   // newest 15 % of each class (if >= 8 samples) is held out for honest validation
  uint32_t seed = 1234;
};

struct TrainProgress {
  volatile int   epoch = 0, epochs = 0;
  volatile float loss = 0, trainAcc = 0, valAcc = -1;   // valAcc < 0 => no validation set
  volatile bool  cancel = false;
  volatile bool  finished = false;
  volatile int   classes = 0, samples = 0;
};

// Xq: n x dim int16 (quantised features, see sg_features.h), y: class index per sample into `labels`.
// Classes without samples are dropped. Returns false (with err) if training is impossible or cancelled.
// yieldFn (optional) is called once per mini-batch so an RTOS can schedule other tasks.
bool trainMLP(const int16_t* Xq, const uint8_t* y, int n, int dim, const std::vector<std::string>& labels,
              const TrainOptions& opt, TrainProgress& prog, Model& out, std::string* err = nullptr,
              void (*yieldFn)() = nullptr);

}  // namespace sg
