#!/usr/bin/env python3
"""Host tests for the portable core: C++ <-> Python parity for features, model file, inference, trainers.
   python3 test/run_tests.py"""
import os, subprocess, sys, tempfile, csv
import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import signgloves as sgt

tmp = tempfile.mkdtemp(prefix="sgtest_")
exe = os.path.join(tmp, "host_test")
subprocess.check_call(["g++", "-O2", "-std=c++17", "-Wall", "-Wextra", "-I", f"{ROOT}/lib/sgcore",
                       f"{ROOT}/test/host_test.cpp", f"{ROOT}/lib/sgcore/mlp.cpp", "-o", exe])
fails = 0
def check(name, ok, info=""):
    global fails
    print(("PASS " if ok else "FAIL ") + name + (f"  {info}" if info else ""))
    if not ok: fails += 1

rng = np.random.default_rng(7)
classes = ["_rest", "hello", "yes", "no", "thanks", "A", "B", "water"]
proto = rng.uniform(0, 1, (len(classes), 66)) * np.r_[np.ones(22), 0.3 * np.ones(22), 0.2 * np.ones(22)]
rows = []
for take in range(4):
    for ci, c in enumerate(classes):
        for _ in range(12):
            rows.append((c, proto[ci] + rng.normal(0, 0.06, 66)))
csv_path = os.path.join(tmp, "data.csv")
with open(csv_path, "w", newline="") as f:
    w = csv.writer(f); w.writerow(["label"] + [f"f{i}" for i in range(66)])
    for c, v in rows: w.writerow([c] + [f"{x:.6f}" for x in v])

frames = rng.uniform(-1, 1, (57, 22))     # 57 frames pushed => ring keeps the newest 50
inp = "\n".join(" ".join(f"{x:.7f}" for x in r) for r in frames)
out = subprocess.run([exe, "window"], input=inp, capture_output=True, text=True).stdout.split()
got = np.array(out, dtype=float)
win = np.float32(frames[-50:])
ref = np.r_[win.mean(0), win.std(0), win[-10:].mean(0) - win[:10].mean(0)]
check("feature window == numpy reference", np.allclose(got, ref, atol=2e-5), f"max err {np.abs(got-ref).max():.2e}")

r = subprocess.run([exe, "stabilizer"], capture_output=True, text=True)
check("stabilizer behaviour", r.returncode == 0, r.stdout.strip() + r.stderr.strip())

mbin = os.path.join(tmp, "cpp_model.bin")
r = subprocess.run([exe, "train", csv_path, mbin], capture_output=True, text=True)
print("     ", r.stdout.strip().replace("\n", "\n      "))
check("C++ trainer runs", r.returncode == 0, r.stderr)
acc_line = [l for l in r.stdout.splitlines() if l.startswith("trained")][0]
valAcc = float(acc_line.split("valAcc=")[1].split()[0])
check("C++ trainer validation accuracy >= 0.95", valAcc >= 0.95, f"val={valAcc}")
m = sgt.read_model(mbin)
check("Python parses C++ model (CRC ok)", True, f"labels={m['labels']}")
cpp_pred = subprocess.run([exe, "predict", mbin, csv_path], capture_output=True, text=True).stdout.strip().splitlines()
X = np.array([v for _, v in rows[:25]]); P = sgt.predict(m, X.astype(np.float32).astype(np.float64))
errs = []
for i, line in enumerate(cpp_pred):
    t = line.split(); errs.append(np.abs(np.array(t[1:], float) - P[i]).max()); assert int(t[0]) == P[i].argmax()
check("inference parity C++ vs numpy (C++-trained model)", max(errs) < 1e-4, f"max prob diff {max(errs):.1e}")

y, Xall = sgt.load_csv(csv_path)
cl = np.unique(y)
tr, va = sgt.split_chrono(y)
pm = sgt.fit(Xall[tr], y[tr], cl, 48)
pacc = (np.array(pm["labels"])[sgt.predict(pm, Xall[va]).argmax(1)] == y[va]).mean()
check("Python trainer validation accuracy >= 0.95", pacc >= 0.95, f"val={pacc:.3f}")
pbin = os.path.join(tmp, "py_model.bin")
sgt.write_model(pbin, pm["mean"], pm["std"], pm["W1"], pm["b1"], pm["W2"], pm["b2"], pm["labels"])
cpp_pred = subprocess.run([exe, "predict", pbin, csv_path], capture_output=True, text=True).stdout.strip().splitlines()
pm2 = sgt.read_model(pbin); P = sgt.predict(pm2, np.array([v for _, v in rows[:25]], dtype=np.float32).astype(np.float64))
errs = [np.abs(np.array(l.split()[1:], float) - P[i]).max() for i, l in enumerate(cpp_pred)]
check("inference parity C++ vs numpy (Python-trained model)", max(errs) < 1e-4, f"max prob diff {max(errs):.1e}")

two = [(c, v) for c, v in rows if c in ("hello", "yes")]
y2 = np.array([c for c, _ in two]); X2 = np.array([v for _, v in two])
bm = sgt.fit(X2, y2, np.unique(y2), 16)
bbin = os.path.join(tmp, "bin_model.bin")
sgt.write_model(bbin, bm["mean"], bm["std"], bm["W1"], bm["b1"], bm["W2"], bm["b2"], bm["labels"])
Pb = sgt.predict(sgt.read_model(bbin), X2)
check("binary model expands to 2-way softmax & classifies", (np.array(bm["labels"])[Pb.argmax(1)] == y2).mean() > 0.98 and bm["W2"].shape[0] == 2)

raw = bytearray(open(mbin, "rb").read()); raw[100] ^= 0xFF
bad = os.path.join(tmp, "bad.bin"); open(bad, "wb").write(raw)
r = subprocess.run([exe, "predict", bad, csv_path], capture_output=True, text=True)
check("firmware parser rejects corrupted model", "PARSE FAIL" in r.stdout, r.stdout.strip())

print("\nALL PASSED" if not fails else f"\n{fails} FAILED"); sys.exit(1 if fails else 0)
