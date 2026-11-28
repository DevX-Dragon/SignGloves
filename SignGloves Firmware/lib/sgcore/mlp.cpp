#include "mlp.h"
#include "sg_features.h"
#include <math.h>
#include <string.h>
#include <algorithm>

namespace sg {

static const int MAX_IN = 128, MAX_HID = 128, MAX_OUT = 255;

uint32_t crc32(const uint8_t* d, size_t n, uint32_t crc) {
  crc = ~crc;
  for (size_t i = 0; i < n; i++) {
    crc ^= d[i];
    for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1)));
  }
  return ~crc;
}

namespace {
struct Reader {
  const uint8_t* p; size_t n, o = 0; bool ok = true;
  bool take(void* dst, size_t k) {
    if (!ok || o + k > n) { ok = false; return false; }
    memcpy(dst, p + o, k); o += k; return true;
  }
  void floats(std::vector<float>& v, size_t cnt) {
    if (!ok || cnt > (n - o) / 4) { ok = false; return; }
    v.resize(cnt); memcpy(v.data(), p + o, cnt * 4); o += cnt * 4;
  }
};
void putU16(std::vector<uint8_t>& o, uint16_t v) { o.push_back(v & 0xFF); o.push_back(v >> 8); }
void putF(std::vector<uint8_t>& o, const std::vector<float>& v) {
  size_t s = o.size(); o.resize(s + v.size() * 4);
  if (!v.empty()) memcpy(o.data() + s, v.data(), v.size() * 4);
}
}  // namespace

bool modelParse(const uint8_t* buf, size_t len, Model& m, std::string* err) {
  auto fail = [&](const char* e) { if (err) *err = e; return false; };
  if (len < 14 || memcmp(buf, "SGM1", 4) != 0) return fail("bad magic");
  uint32_t want; memcpy(&want, buf + len - 4, 4);
  if (crc32(buf, len - 4) != want) return fail("crc mismatch");
  Reader r{buf, len - 4};
  r.o = 4;
  uint16_t nIn, nHid, nOut;
  r.take(&nIn, 2); r.take(&nHid, 2); r.take(&nOut, 2);
  if (!r.ok || nIn == 0 || nIn > MAX_IN || nHid == 0 || nHid > MAX_HID || nOut < 2 || nOut > MAX_OUT) return fail("bad dims");
  Model t;
  t.nIn = nIn; t.nHid = nHid; t.nOut = nOut;
  r.floats(t.mean, nIn); r.floats(t.stdev, nIn);
  r.floats(t.W1, (size_t)nHid * nIn); r.floats(t.b1, nHid);
  r.floats(t.W2, (size_t)nOut * nHid); r.floats(t.b2, nOut);
  for (int i = 0; i < nOut && r.ok; i++) {
    uint8_t l = 0; r.take(&l, 1);
    std::string s(l, '\0');
    if (l) r.take(&s[0], l);
    t.labels.push_back(s);
  }
  if (!r.ok) return fail("truncated");
  for (float s : t.stdev) if (!(s > 0)) return fail("bad std");
  m = std::move(t);
  return true;
}

void modelSerialize(const Model& m, std::vector<uint8_t>& out) {
  out.clear();
  out.insert(out.end(), {'S', 'G', 'M', '1'});
  putU16(out, m.nIn); putU16(out, m.nHid); putU16(out, m.nOut);
  putF(out, m.mean); putF(out, m.stdev); putF(out, m.W1); putF(out, m.b1); putF(out, m.W2); putF(out, m.b2);
  for (const auto& s : m.labels) {
    uint8_t l = (uint8_t)std::min<size_t>(s.size(), 255);
    out.push_back(l);
    out.insert(out.end(), s.begin(), s.begin() + l);
  }
  uint32_t c = crc32(out.data(), out.size());
  for (int i = 0; i < 4; i++) out.push_back((c >> (8 * i)) & 0xFF);
}

int modelPredict(const Model& m, const float* feat, float* probs) {
  if (!m.valid() || m.nIn > MAX_IN || m.nHid > MAX_HID) return -1;
  float x[MAX_IN], h[MAX_HID];
  for (int i = 0; i < m.nIn; i++) x[i] = (feat[i] - m.mean[i]) / m.stdev[i];
  for (int j = 0; j < m.nHid; j++) {
    const float* w = &m.W1[(size_t)j * m.nIn];
    float s = m.b1[j];
    for (int i = 0; i < m.nIn; i++) s += w[i] * x[i];
    h[j] = s > 0 ? s : 0;
  }
  float mx = -1e30f;
  for (int c = 0; c < m.nOut; c++) {
    const float* w = &m.W2[(size_t)c * m.nHid];
    float s = m.b2[c];
    for (int j = 0; j < m.nHid; j++) s += w[j] * h[j];
    probs[c] = s;
    if (s > mx) mx = s;
  }
  float sum = 0;
  for (int c = 0; c < m.nOut; c++) { probs[c] = expf(probs[c] - mx); sum += probs[c]; }
  int best = 0;
  for (int c = 0; c < m.nOut; c++) { probs[c] /= sum; if (probs[c] > probs[best]) best = c; }
  return best;
}

namespace {
struct Rng {
  uint32_t s;
  uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
  float uni() { return (next() >> 8) * (1.0f / 16777216.0f); }
  float gauss() {
    float u1 = uni(); if (u1 < 1e-7f) u1 = 1e-7f;
    float u2 = uni();
    return sqrtf(-2.0f * logf(u1)) * cosf(6.2831853f * u2);
  }
};
}  // namespace

bool trainMLP(const int16_t* Xq, const uint8_t* y, int n, int dim, const std::vector<std::string>& labels,
              const TrainOptions& opt, TrainProgress& prog, Model& out, std::string* err, void (*yieldFn)()) {
  auto fail = [&](const char* e) { if (err) *err = e; prog.finished = true; return false; };
  if (dim <= 0 || dim > MAX_IN) return fail("bad feature dim");
  const int nl = (int)labels.size();
  std::vector<int> cnt(nl, 0);
  for (int i = 0; i < n; i++) { if (y[i] >= nl) return fail("label index out of range"); cnt[y[i]]++; }
  std::vector<int> remap(nl, -1);
  std::vector<std::string> usedLabels;
  int C = 0;
  for (int l = 0; l < nl; l++) if (cnt[l] > 0) { remap[l] = C++; usedLabels.push_back(labels[l]); }
  if (C < 2) return fail("need at least 2 labels with samples");
  if (C > MAX_OUT) return fail("too many labels");
  prog.classes = C; prog.samples = n;

  // chronological hold-out: newest samples of each class form the validation set
  std::vector<std::vector<int>> byClass(C);
  for (int i = 0; i < n; i++) byClass[remap[y[i]]].push_back(i);
  std::vector<int> tr, va;
  for (int c = 0; c < C; c++) {
    int k = (int)byClass[c].size();
    int nv = (k >= 8) ? std::max(1, (int)ceilf(opt.valFrac * k)) : 0;
    for (int i = 0; i < k - nv; i++) tr.push_back(byClass[c][i]);
    for (int i = k - nv; i < k; i++) va.push_back(byClass[c][i]);
  }
  const int trN = (int)tr.size();
  std::vector<int> trCnt(C, 0);
  for (int i : tr) trCnt[remap[y[i]]]++;

  // z-score statistics from the training part only
  Model m;
  m.nIn = dim; m.nOut = C;
  m.nHid = std::max(4, std::min(opt.hidden, MAX_HID));
  m.labels = usedLabels;
  m.mean.assign(dim, 0); m.stdev.assign(dim, 1);
  {
    std::vector<double> s(dim, 0), s2(dim, 0);
    for (int i : tr) for (int k = 0; k < dim; k++) { double v = Xq[(size_t)i * dim + k] / QSCALE; s[k] += v; s2[k] += v * v; }
    for (int k = 0; k < dim; k++) {
      double mu = s[k] / trN, var = s2[k] / trN - mu * mu;
      if (var < 0) var = 0;
      m.mean[k] = (float)mu;
      m.stdev[k] = (float)std::max(sqrt(var), 0.02);       // floor: do not amplify sensor noise
    }
  }
  const int H = m.nHid;
  const size_t oW1 = 0, oB1 = (size_t)H * dim, oW2 = oB1 + H, oB2 = oW2 + (size_t)C * H, NP = oB2 + C;
  std::vector<float> P(NP), G(NP), M1(NP, 0), M2(NP, 0), best;
  Rng rng{opt.seed ? opt.seed : 1u};
  for (size_t i = 0; i < oB1; i++) P[oW1 + i] = rng.gauss() * sqrtf(2.0f / dim);
  for (size_t i = 0; i < (size_t)H; i++) P[oB1 + i] = 0;
  for (size_t i = 0; i < (size_t)C * H; i++) P[oW2 + i] = rng.gauss() * sqrtf(1.0f / H);
  for (int i = 0; i < C; i++) P[oB2 + i] = 0;

  std::vector<float> cw(C);
  for (int c = 0; c < C; c++) cw[c] = std::min(5.0f, std::max(0.5f, (float)trN / (C * (float)std::max(1, trCnt[c]))));

  std::vector<float> x(dim), h(H), pr(C), dz(C), dh(H);
  auto loadX = [&](int idx, float noise) {
    const int16_t* q = &Xq[(size_t)idx * dim];
    for (int k = 0; k < dim; k++) {
      float v = ((q[k] / QSCALE) - m.mean[k]) / m.stdev[k];
      x[k] = noise > 0 ? v + noise * rng.gauss() : v;
    }
  };
  auto forward = [&]() {
    for (int j = 0; j < H; j++) {
      const float* w = &P[oW1 + (size_t)j * dim];
      float s = P[oB1 + j];
      for (int k = 0; k < dim; k++) s += w[k] * x[k];
      h[j] = s > 0 ? s : 0;
    }
    float mx = -1e30f;
    for (int c = 0; c < C; c++) {
      const float* w = &P[oW2 + (size_t)c * H];
      float s = P[oB2 + c];
      for (int j = 0; j < H; j++) s += w[j] * h[j];
      pr[c] = s; if (s > mx) mx = s;
    }
    float sum = 0;
    for (int c = 0; c < C; c++) { pr[c] = expf(pr[c] - mx); sum += pr[c]; }
    for (int c = 0; c < C; c++) pr[c] /= sum;
  };
  auto accuracy = [&](const std::vector<int>& idx) {
    if (idx.empty()) return -1.0f;
    int ok = 0;
    for (int i : idx) {
      loadX(i, 0); forward();
      int b = 0; for (int c = 1; c < C; c++) if (pr[c] > pr[b]) b = c;
      if (b == remap[y[i]]) ok++;
    }
    return (float)ok / idx.size();
  };

  prog.epochs = opt.epochs;
  const float B1 = 0.9f, B2 = 0.999f, EPS = 1e-8f;
  float b1t = 1, b2t = 1, bestScore = -1, bestStrict = -1;
  int bestStrictEpoch = 0;
  std::vector<int> order = tr;
  const int bs0 = std::max(1, opt.batch);

  for (int ep = 1; ep <= opt.epochs; ep++) {
    for (int i = trN - 1; i > 0; i--) std::swap(order[i], order[rng.next() % (i + 1)]);
    float lr = opt.lr * (0.1f + 0.9f * 0.5f * (1.0f + cosf(3.14159265f * (ep - 1) / opt.epochs)));
    double epochLoss = 0;
    for (int b = 0; b < trN; b += bs0) {
      int bs = std::min(bs0, trN - b);
      std::fill(G.begin(), G.end(), 0.0f);
      for (int k = b; k < b + bs; k++) {
        int i = order[k], t = remap[y[i]];
        loadX(i, opt.noise); forward();
        float w = cw[t];
        epochLoss += -logf(std::max(pr[t], 1e-7f)) * w;
        for (int c = 0; c < C; c++) dz[c] = (pr[c] - (c == t ? 1.0f : 0.0f)) * w;
        for (int j = 0; j < H; j++) dh[j] = 0;
        for (int c = 0; c < C; c++) {
          float* gw = &G[oW2 + (size_t)c * H];
          const float* pw = &P[oW2 + (size_t)c * H];
          for (int j = 0; j < H; j++) { gw[j] += dz[c] * h[j]; dh[j] += pw[j] * dz[c]; }
          G[oB2 + c] += dz[c];
        }
        for (int j = 0; j < H; j++) {
          if (h[j] <= 0) continue;
          float* gw = &G[oW1 + (size_t)j * dim];
          for (int kk = 0; kk < dim; kk++) gw[kk] += dh[j] * x[kk];
          G[oB1 + j] += dh[j];
        }
      }
      b1t *= B1; b2t *= B2;
      const float inv = 1.0f / bs;
      for (size_t p = 0; p < NP; p++) {
        bool isW = (p < oB1) || (p >= oW2 && p < oB2);
        float g = G[p] * inv + (isW ? opt.l2 * P[p] : 0.0f);
        M1[p] = B1 * M1[p] + (1 - B1) * g;
        M2[p] = B2 * M2[p] + (1 - B2) * g * g;
        P[p] -= lr * (M1[p] / (1 - b1t)) / (sqrtf(M2[p] / (1 - b2t)) + EPS);
      }
      if (yieldFn) yieldFn();
      if (prog.cancel) return fail("cancelled");
    }
    float avgLoss = (float)(epochLoss / std::max(1, trN));
    prog.epoch = ep; prog.loss = avgLoss;

    if (ep % 5 == 0 || ep == opt.epochs) {
      float ta = accuracy(tr), vaAcc = accuracy(va);
      prog.trainAcc = ta; prog.valAcc = vaAcc;
      float score = (vaAcc >= 0) ? vaAcc * 0.7f + ta * 0.3f : ta;     // prefer generalisation, tie-break on fit
      if (score >= bestScore) { bestScore = score; best = P; }
      if (score > bestStrict + 1e-6f) { bestStrict = score; bestStrictEpoch = ep; }
      bool perfect = (vaAcc >= 0 ? vaAcc >= 0.999f : true) && ta >= 0.999f && avgLoss < 0.1f;
      if ((perfect && ep >= 15) || ep - bestStrictEpoch >= 40) break;
    }
  }
  if (!best.empty()) P = best;

  m.W1.assign(P.begin() + oW1, P.begin() + oB1);
  m.b1.assign(P.begin() + oB1, P.begin() + oW2);
  m.W2.assign(P.begin() + oW2, P.begin() + oB2);
  m.b2.assign(P.begin() + oB2, P.end());
  // final metrics for the model that is actually returned (computed before `m` is moved out)
  prog.trainAcc = accuracy(tr);
  prog.valAcc = accuracy(va);
  out = std::move(m);
  prog.finished = true;
  return true;
}

}  // namespace sg
