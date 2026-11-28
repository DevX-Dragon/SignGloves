#!/usr/bin/env python3
"""SignGloves PC tool — talk to the hub, train a model on your computer, push it back.

    python signgloves.py status  --host 192.168.4.1
    python signgloves.py pull    --host 192.168.4.1 -o dataset.csv
    python signgloves.py train   dataset.csv -o model.bin [--hidden 48]
    python signgloves.py push    --host 192.168.4.1 model.bin
    python signgloves.py sync    --host 192.168.4.1        # pull + train + push in one go
    python signgloves.py inspect model.bin

Needs: numpy, scikit-learn  (pip install -r requirements.txt).  The hub is reachable at 192.168.4.1 when you
join its "SignGloves" Wi-Fi, or at the IP shown on its OLED when it is on your router.

Model format (SGM1) is shared with the on-device trainer — see lib/sgcore/mlp.h.
"""
import argparse
import csv
import io
import json
import struct
import sys
import urllib.request
import uuid
import zlib

import numpy as np

N_CH = 22
N_FEAT = 66
STD_FLOOR = 0.02          # must match lib/sgcore/mlp.cpp
VAL_FRAC = 0.15           # newest 15 % per label (>= 8 samples) is held out, same rule as the device


def write_model(path, mean, std, W1, b1, W2, b2, labels):
    """W1 [H, nIn], W2 [C, H] (row-major) — exactly what the firmware expects."""
    H, nIn = W1.shape
    C = W2.shape[0]
    out = bytearray(b"SGM1")
    out += struct.pack("<HHH", nIn, H, C)
    for a in (mean, std, W1, b1, W2, b2):
        out += np.ascontiguousarray(a, dtype="<f4").tobytes()
    for s in labels:
        e = s.encode("utf-8")[:255]
        out += bytes([len(e)]) + e
    out += struct.pack("<I", zlib.crc32(bytes(out)) & 0xFFFFFFFF)
    with open(path, "wb") as f:
        f.write(out)
    return len(out)


def read_model(path):
    raw = open(path, "rb").read()
    if raw[:4] != b"SGM1":
        raise ValueError("not an SGM1 model")
    if zlib.crc32(raw[:-4]) & 0xFFFFFFFF != struct.unpack("<I", raw[-4:])[0]:
        raise ValueError("CRC mismatch")
    nIn, H, C = struct.unpack("<HHH", raw[4:10])
    o = 10

    def take(n):
        nonlocal o
        a = np.frombuffer(raw, dtype="<f4", count=n, offset=o).astype(np.float64)
        o += 4 * n
        return a

    mean, std = take(nIn), take(nIn)
    W1 = take(H * nIn).reshape(H, nIn)
    b1 = take(H)
    W2 = take(C * H).reshape(C, H)
    b2 = take(C)
    labels = []
    for _ in range(C):
        l = raw[o]
        labels.append(raw[o + 1:o + 1 + l].decode("utf-8"))
        o += 1 + l
    return dict(mean=mean, std=std, W1=W1, b1=b1, W2=W2, b2=b2, labels=labels)


def predict(model, X):
    Z = (X - model["mean"]) / model["std"]
    Hh = np.maximum(Z @ model["W1"].T + model["b1"], 0)
    L = Hh @ model["W2"].T + model["b2"]
    L -= L.max(axis=1, keepdims=True)
    P = np.exp(L)
    return P / P.sum(axis=1, keepdims=True)


def load_csv(path):
    labels, rows = [], []
    with open(path, newline="") as f:
        rd = csv.reader(f)
        header = next(rd)
        if header[0] != "label" or len(header) != N_FEAT + 1:
            raise ValueError(f"unexpected CSV header ({len(header)} columns, expected {N_FEAT + 1})")
        for r in rd:
            if len(r) != N_FEAT + 1:
                continue
            labels.append(r[0])
            rows.append([float(v) for v in r[1:]])
    return np.array(labels), np.array(rows, dtype=np.float64)


def split_chrono(y, frac=VAL_FRAC):
    """Per label: newest `frac` of samples (file order == recording order) -> validation, if >= 8 samples."""
    tr, va = [], []
    for lab in np.unique(y):
        idx = np.where(y == lab)[0]
        nv = max(1, int(np.ceil(frac * len(idx)))) if len(idx) >= 8 else 0
        tr += list(idx[:len(idx) - nv])
        va += list(idx[len(idx) - nv:])
    return np.array(tr, dtype=int), np.array(va, dtype=int)


def fit(X, y, classes, hidden, seed=1, noise=0.05, copies=4, max_iter=400, alpha=1e-3):
    """Standardise, balance, augment with noise, fit an sklearn MLP. Returns exported-weights dict."""
    from sklearn.neural_network import MLPClassifier

    mean = X.mean(axis=0)
    std = np.maximum(X.std(axis=0), STD_FLOOR)
    Z = (X - mean) / std
    yi = np.searchsorted(classes, y)
    # class balance: oversample small classes up to the largest (max 5x)
    rng = np.random.default_rng(seed)
    counts = np.bincount(yi, minlength=len(classes))
    idx = []
    for c, n in enumerate(counts):
        pool = np.where(yi == c)[0]
        extra = min(counts.max(), 5 * n) - n
        idx += list(pool) + (list(rng.choice(pool, extra)) if extra > 0 else [])
    idx = np.array(idx)
    Zb, yb = Z[idx], yi[idx]
    Za = np.concatenate([Zb] + [Zb + noise * rng.standard_normal(Zb.shape) for _ in range(copies - 1)])
    ya = np.tile(yb, copies)
    clf = MLPClassifier(hidden_layer_sizes=(hidden,), activation="relu", alpha=alpha, max_iter=max_iter,
                        random_state=seed, early_stopping=False, learning_rate_init=3e-3)
    import warnings
    from sklearn.exceptions import ConvergenceWarning
    with warnings.catch_warnings():
        warnings.simplefilter("ignore", ConvergenceWarning)
        clf.fit(Za, ya)
    W1 = clf.coefs_[0].T
    b1 = clf.intercepts_[0]
    W2 = clf.coefs_[1].T
    b2 = clf.intercepts_[1]
    if W2.shape[0] == 1:    # binary problem: sklearn uses one logistic unit -> expand to a 2-way softmax
        W2 = np.vstack([-W2[0] / 2, W2[0] / 2])
        b2 = np.array([-b2[0] / 2, b2[0] / 2])
    return dict(mean=mean, std=std, W1=W1, b1=b1, W2=W2, b2=b2, labels=list(classes))


def cmd_train(a):
    y, X = load_csv(a.dataset)
    classes = np.unique(y)
    if len(classes) < 2:
        sys.exit("need at least 2 labels in the dataset")
    print(f"{len(y)} samples, {len(classes)} labels: " + ", ".join(f"{c}({(y == c).sum()})" for c in classes))
    tr, va = split_chrono(y)
    if len(va):
        m = fit(X[tr], y[tr], classes, a.hidden, a.seed)
        P = predict(m, X[va])
        pred = np.array(m["labels"])[P.argmax(axis=1)]
        acc = (pred == y[va]).mean()
        print(f"hold-out accuracy (newest samples of each label): {acc * 100:.1f}%  ({len(va)} samples)")
        bad = {}
        for t, p in zip(y[va], pred):
            if t != p:
                bad[(t, p)] = bad.get((t, p), 0) + 1
        for (t, p), n in sorted(bad.items(), key=lambda kv: -kv[1])[:8]:
            print(f"   confused: {t} -> {p}  x{n}")
    else:
        print("(not enough samples per label for a hold-out set — record >= 8 per label for a validation score)")
    m = fit(X, y, classes, a.hidden, a.seed)       # final model uses ALL data
    P = predict(m, X)
    print(f"training accuracy of final model: {(np.array(m['labels'])[P.argmax(1)] == y).mean() * 100:.1f}%")
    n = write_model(a.output, m["mean"], m["std"], m["W1"], m["b1"], m["W2"], m["b2"], m["labels"])
    print(f"wrote {a.output} ({n} bytes)")


def cmd_inspect(a):
    m = read_model(a.model)
    print(f"inputs={len(m['mean'])} hidden={m['W1'].shape[0]} outputs={len(m['labels'])}")
    print("labels:", ", ".join(m["labels"]))


def http(host, path, data=None, headers=None, timeout=30):
    req = urllib.request.Request(f"http://{host}{path}", data=data, headers=headers or {})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return r.read()


def cmd_status(a):
    s = json.loads(http(a.host, "/api/state"))
    print(json.dumps(s, indent=2))


def cmd_pull(a):
    raw = http(a.host, "/api/dataset.csv", timeout=120)
    with open(a.output, "wb") as f:
        f.write(raw)
    n = raw.count(b"\n") - 1
    print(f"saved {a.output} ({n} samples)")


def cmd_push(a):
    blob = open(a.model, "rb").read()
    read_model(a.model)  # validate before sending
    b = uuid.uuid4().hex
    body = (f"--{b}\r\nContent-Disposition: form-data; name=\"model\"; filename=\"model.bin\"\r\n"
            f"Content-Type: application/octet-stream\r\n\r\n").encode() + blob + f"\r\n--{b}--\r\n".encode()
    r = http(a.host, "/api/model", body, {"Content-Type": f"multipart/form-data; boundary={b}"}, 60)
    print("hub says:", r.decode(errors="replace"))


def cmd_sync(a):
    a.output = "dataset.csv"
    cmd_pull(a)
    a.dataset, a.output = "dataset.csv", "model.bin"
    cmd_train(a)
    a.model = "model.bin"
    cmd_push(a)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)

    def host(sp):
        sp.add_argument("--host", default="192.168.4.1", help="hub IP (default: its own access point)")

    sp = sub.add_parser("status"); host(sp); sp.set_defaults(f=cmd_status)
    sp = sub.add_parser("pull"); host(sp); sp.add_argument("-o", "--output", default="dataset.csv"); sp.set_defaults(f=cmd_pull)
    sp = sub.add_parser("push"); host(sp); sp.add_argument("model"); sp.set_defaults(f=cmd_push)
    sp = sub.add_parser("train"); sp.add_argument("dataset"); sp.add_argument("-o", "--output", default="model.bin")
    sp.add_argument("--hidden", type=int, default=48); sp.add_argument("--seed", type=int, default=1); sp.set_defaults(f=cmd_train)
    sp = sub.add_parser("sync"); host(sp); sp.add_argument("--hidden", type=int, default=48); sp.add_argument("--seed", type=int, default=1)
    sp.set_defaults(f=cmd_sync)
    sp = sub.add_parser("inspect"); sp.add_argument("model"); sp.set_defaults(f=cmd_inspect)
    a = p.parse_args()
    a.f(a)


if __name__ == "__main__":
    main()
