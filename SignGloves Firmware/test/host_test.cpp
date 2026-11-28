// Host-side unit tests for lib/sgcore (build with g++, see test/run_tests.py).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <chrono>
#include <fstream>
#include <sstream>
#include <map>
#include "sg_features.h"
#include "mlp.h"
#include "stabilizer.h"

using namespace sg;

static bool readCsv(const char* path, std::vector<std::string>& labels, std::vector<uint8_t>& y,
                    std::vector<int16_t>& Xq, std::vector<float>& Xf) {
  std::ifstream f(path);
  if (!f) return false;
  std::string line; std::getline(f, line);
  std::map<std::string, int> idx;
  while (std::getline(f, line)) {
    std::stringstream ss(line); std::string tok; std::getline(ss, tok, ',');
    if (!idx.count(tok)) { idx[tok] = (int)labels.size(); labels.push_back(tok); }
    y.push_back((uint8_t)idx[tok]);
    for (int k = 0; k < N_FEAT; k++) { std::getline(ss, tok, ','); float v = (float)atof(tok.c_str()); Xf.push_back(v); Xq.push_back(quantizeFeat(v)); }
  }
  return true;
}

int main(int argc, char** argv) {
  if (argc >= 4 && !strcmp(argv[1], "train")) {
    std::vector<std::string> labels; std::vector<uint8_t> y; std::vector<int16_t> Xq; std::vector<float> Xf;
    if (!readCsv(argv[2], labels, y, Xq, Xf)) { puts("cannot read csv"); return 2; }
    TrainOptions o; TrainProgress p; Model m; std::string err;
    auto t0 = std::chrono::steady_clock::now();
    bool ok = trainMLP(Xq.data(), y.data(), (int)y.size(), N_FEAT, labels, o, p, m, &err);
    double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (!ok) { printf("TRAIN FAIL: %s\n", err.c_str()); return 1; }
    printf("trained: samples=%d classes=%d epochs=%d trainAcc=%.3f valAcc=%.3f loss=%.3f (%.2fs host)\n",
           (int)p.samples, (int)p.classes, (int)p.epoch, (float)p.trainAcc, (float)p.valAcc, (float)p.loss, s);
    std::vector<uint8_t> blob; modelSerialize(m, blob);
    std::ofstream(argv[3], std::ios::binary).write((const char*)blob.data(), blob.size());
    Model back; if (!modelParse(blob.data(), blob.size(), back, &err)) { printf("REPARSE FAIL %s\n", err.c_str()); return 1; }
    printf("model bytes=%zu\n", blob.size());
    return 0;
  }
  if (argc >= 4 && !strcmp(argv[1], "predict")) {     // predict <model> <csv> : prints probs of first 25 rows
    std::ifstream mf(argv[2], std::ios::binary); std::vector<uint8_t> blob((std::istreambuf_iterator<char>(mf)), {});
    Model m; std::string err;
    if (!modelParse(blob.data(), blob.size(), m, &err)) { printf("PARSE FAIL %s\n", err.c_str()); return 1; }
    std::vector<std::string> labels; std::vector<uint8_t> y; std::vector<int16_t> Xq; std::vector<float> Xf;
    readCsv(argv[3], labels, y, Xq, Xf);
    std::vector<float> pr(m.nOut);
    for (int i = 0; i < 25 && i < (int)y.size(); i++) {
      int b = modelPredict(m, &Xf[(size_t)i * N_FEAT], pr.data());
      printf("%d", b); for (float v : pr) printf(" %.6f", v); printf("\n");
    }
    return 0;
  }
  if (argc >= 2 && !strcmp(argv[1], "window")) {       // reads WINDOW frames of N_CH floats from stdin, prints features
    FeatureWindow w; Frame f;
    for (int i = 0; i < WINDOW + 7; i++) { for (int c = 0; c < N_CH; c++) if (scanf("%f", &f.v[c]) != 1) return 1; w.push(f); }
    float out[N_FEAT]; w.compute(out);
    for (int k = 0; k < N_FEAT; k++) printf("%.6f\n", out[k]);
    return 0;
  }
  if (argc >= 2 && !strcmp(argv[1], "stabilizer")) {
    Stabilizer s; s.configure(0.7f, 4); int out = -1, fails = 0;
    auto feed = [&](int l, float c) { return s.update(l, c, out); };
    int seq[] = {1,1,1,1,1, 2,2,2,2,2,2, 1,1,1,1,1, 2,2,2,2,2};
    int events = 0, evs[8];
    for (int l : seq) if (feed(l, 0.9f)) evs[events++] = out;
    if (events != 4 || evs[0] != 1 || evs[1] != 2 || evs[2] != 1 || evs[3] != 2) { printf("stab FAIL1 events=%d\n", events); fails++; }
    Stabilizer t; t.configure(0.7f, 4); int o2; int e2 = 0;
    for (int i = 0; i < 20; i++) if (t.update(3, 0.5f, o2)) e2++;          // low confidence: never emits
    if (e2) { puts("stab FAIL2"); fails++; }
    Stabilizer u; u.configure(0.7f, 4); int e3 = 0;
    int flick[] = {4,5,4,5,4,5,4,5,4,5};                                    // flicker: never stable
    for (int l : flick) if (u.update(l, 0.95f, o2)) e3++;
    if (e3) { puts("stab FAIL3"); fails++; }
    Stabilizer v; v.configure(0.7f, 4); int e4 = 0;
    int held[] = {6,6,6,6,6,6,6,6,6,6};                                     // held sign: exactly one event
    for (int l : held) if (v.update(l, 0.95f, o2)) e4++;
    if (e4 != 1) { printf("stab FAIL4 %d\n", e4); fails++; }
    printf(fails ? "stabilizer: FAILED\n" : "stabilizer: ok\n");
    return fails;
  }
  puts("usage"); return 2;
}
