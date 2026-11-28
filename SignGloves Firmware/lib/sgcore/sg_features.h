// SignGloves — feature extraction (portable C++, no Arduino deps so it can be unit-tested on a PC).
//
// The hub fuses both gloves into one 22-channel frame at 50 Hz:
//   per hand (11):  flex0..flex4 (0..1 after calibration) | gravity x,y,z (unit vector) | gyro x,y,z (deg/s / 500)
//   channel index = hand*11 + k   (hand 0 = left, 1 = right)
// A 1 s sliding window (50 frames) is reduced to 66 features:
//   [0..21]  mean of each channel       -> hand SHAPE and ORIENTATION (static signs, e.g. letters)
//   [22..43] std  of each channel       -> how much it moved
//   [44..65] end-minus-start (last 10 vs first 10 frames) -> DIRECTION of motion (dynamic signs, e.g. J, Z, "thank you")
#pragma once
#include <stdint.h>
#include <math.h>
#include <string.h>

namespace sg {

constexpr int CH_PER_HAND = 11;
constexpr int N_CH        = 2 * CH_PER_HAND;     // 22
constexpr int WINDOW      = 50;                  // frames (1 s at 50 Hz)
constexpr int EDGE        = 10;                  // frames averaged at each end for the delta feature
constexpr int N_FEAT      = N_CH * 3;            // 66
constexpr float QSCALE    = 8192.0f;             // int16 storage scale for features (range +-4)

inline int16_t quantizeFeat(float f) {
  float q = f * QSCALE;
  if (q > 32767.f) q = 32767.f;
  if (q < -32768.f) q = -32768.f;
  return (int16_t)lroundf(q);
}
inline float dequantFeat(int16_t q) { return q / QSCALE; }

struct Frame { float v[N_CH]; };

class FeatureWindow {
 public:
  void clear() { head_ = 0; n_ = 0; }
  void push(const Frame& f) {
    buf_[head_] = f;
    head_ = (head_ + 1) % WINDOW;
    if (n_ < WINDOW) n_++;
  }
  bool full() const { return n_ == WINDOW; }
  int  count() const { return n_; }

  // Writes N_FEAT floats. Only meaningful when full().
  void compute(float* out) const {
    const int oldest = (n_ == WINDOW) ? head_ : 0;
    for (int c = 0; c < N_CH; c++) {
      float sum = 0, sum2 = 0, first = 0, last = 0;
      for (int i = 0; i < n_; i++) {
        float v = buf_[(oldest + i) % WINDOW].v[c];
        sum += v; sum2 += v * v;
        if (i < EDGE) first += v;
        if (i >= n_ - EDGE) last += v;
      }
      float mean = sum / n_;
      float var = sum2 / n_ - mean * mean;
      if (var < 0) var = 0;
      out[c]             = mean;
      out[N_CH + c]      = sqrtf(var);
      out[2 * N_CH + c]  = (last - first) / EDGE;
    }
  }

 private:
  Frame buf_[WINDOW];
  int head_ = 0, n_ = 0;
};

}  // namespace sg
