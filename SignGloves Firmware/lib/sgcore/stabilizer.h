#pragma once

namespace sg {

class Stabilizer {
 public:
  static constexpr int RING = 5;

  void configure(float minConf, int need = 4) { minConf_ = minConf; need_ = need; }
  void reset() { n_ = 0; head_ = 0; lastStable_ = -2; }

  // Feed one prediction (label index, confidence 0..1; label<0 = no model / invalid).
  // Returns true when a NEW stable label has been reached; the label is written to `out`.
  // A label is "stable" when it fills >= `need` of the last RING predictions with mean confidence >= minConf.
  // The same label is not reported twice in a row — the user has to pass through another stable label
  // (e.g. the "_rest" pose) first, which is what makes repeated words work.
  bool update(int label, float conf, int& out) {
    lab_[head_] = label; cf_[head_] = conf;
    head_ = (head_ + 1) % RING;
    if (n_ < RING) n_++;
    if (n_ < need_) return false;
    int bestLab = -1, bestCnt = 0; float bestConf = 0;
    for (int i = 0; i < n_; i++) {
      int l = lab_[i];
      if (l < 0) continue;
      int cnt = 0; float cs = 0;
      for (int j = 0; j < n_; j++) if (lab_[j] == l) { cnt++; cs += cf_[j]; }
      if (cnt > bestCnt) { bestCnt = cnt; bestLab = l; bestConf = cs / cnt; }
    }
    if (bestLab < 0 || bestCnt < need_ || bestConf < minConf_) return false;
    if (bestLab == lastStable_) return false;
    lastStable_ = bestLab;
    out = bestLab;
    return true;
  }

  int lastStable() const { return lastStable_; }

 private:
  int   lab_[RING] = {0};
  float cf_[RING]  = {0};
  int   n_ = 0, head_ = 0, need_ = 4, lastStable_ = -2;
  float minConf_ = 0.75f;
};

}  // namespace sg
