"""Train the 3-class stone/empty patch CNN (24x24 BGR)."""

import argparse
import os
import random
import sys
import time

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import nn
import synth

HERE = os.path.dirname(os.path.abspath(__file__))
DATA = os.path.join(HERE, "data")
NCLS = 3  # 0 empty, 1 black, 2 white


def build(path, n, seed, hard=False):
    rng = random.Random(seed)
    X = np.zeros((n, 24, 24, 3), np.uint8)
    y = np.zeros(n, np.int64)
    t0 = time.time()
    for i in range(n):
        p, lab = synth.stone_sample(rng)
        if hard and rng.random() < 0.45:
            import cv2
            q = (p * 255).astype(np.uint8)
            q = synth.degrade(q, rng, strength=1.0)
            p = cv2.resize(q, (24, 24), interpolation=cv2.INTER_AREA).astype(np.float32) / 255.0
        X[i] = np.clip(p * 255, 0, 255).astype(np.uint8)
        y[i] = lab
        if (i + 1) % 10000 == 0:
            print("  %d/%d %.1fs" % (i + 1, n, time.time() - t0), flush=True)
    np.savez_compressed(path, X=X, y=y)
    print("%s: %d, %.1fs" % (path, n, time.time() - t0))


def make_net():
    r = np.random.default_rng(99)
    return nn.Net([
        nn.Conv(3, 16, 3, 1, rng=r),
        nn.ReLU(),
        nn.MaxPool(2),          # 12
        nn.Conv(16, 32, 3, 1, rng=r),
        nn.ReLU(),
        nn.MaxPool(2),          # 6
        nn.Conv(32, 48, 3, 1, rng=r),
        nn.ReLU(),
        nn.MaxPool(2),          # 3
        nn.Flatten(),
        nn.Dense(3 * 3 * 48, 64, rng=r),
        nn.ReLU(),
        nn.Dense(64, NCLS, rng=r),
    ])


def augment(x, rng):
    n, h, w, c = x.shape
    out = np.zeros_like(x)
    dx = rng.integers(-1, 2, n)
    dy = rng.integers(-1, 2, n)
    for i in range(n):
        a, b = int(dy[i]), int(dx[i])
        ys0, ys1 = max(0, a), min(h, h + a)
        xs0, xs1 = max(0, b), min(w, w + b)
        out[i, ys0:ys1, xs0:xs1] = x[i, ys0 - a:ys1 - a, xs0 - b:xs1 - b]
    gain = rng.uniform(0.88, 1.12, (n, 1, 1, 1))
    return np.clip(out * gain, 0, 1)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--n", type=int, default=60000)
    ap.add_argument("--val", type=int, default=6000)
    ap.add_argument("--epochs", type=int, default=12)
    ap.add_argument("--gen-only", action="store_true")
    ap.add_argument("--train-only", action="store_true")
    args = ap.parse_args()
    os.makedirs(DATA, exist_ok=True)

    tr = os.path.join(DATA, "stone_train.npz")
    va = os.path.join(DATA, "stone_val.npz")
    ha = os.path.join(DATA, "stone_hard.npz")
    if not args.train_only:
        if not os.path.exists(tr) or args.gen_only:
            build(tr, args.n, 31415926)
        if not os.path.exists(va) or args.gen_only:
            build(va, args.val, 27182818)
        if not os.path.exists(ha) or args.gen_only:
            build(ha, 4000, 16180339, hard=True)
    if args.gen_only:
        return

    z = np.load(tr)
    X = z["X"].astype(np.float32) / 255.0
    y = z["y"].astype(np.int64)
    zv = np.load(va)
    Xv = zv["X"].astype(np.float32) / 255.0
    yv = zv["y"].astype(np.int64)
    Xh = yh = None
    if os.path.exists(ha):
        zh = np.load(ha)
        Xh = zh["X"].astype(np.float32) / 255.0
        yh = zh["y"].astype(np.int64)
    print("train", X.shape, "val", Xv.shape, "counts", np.bincount(y, minlength=NCLS).tolist())

    net = make_net()
    opt = nn.Adam(net, lr=1.2e-3, wd=2e-4)
    rng = np.random.default_rng(17)
    bs = 128
    best = -1.0
    steps = args.epochs * (len(X) + bs - 1) // bs
    s = 0
    for ep in range(args.epochs):
        idx = rng.permutation(len(X))
        tot = 0.0
        for i in range(0, len(X), bs):
            sel = idx[i:i + bs]
            xb = augment(X[sel], rng).transpose(0, 3, 1, 2)
            yb = y[sel]
            loss, d = nn.softmax_xent(net.forward(xb), yb)
            net.backward(d)
            opt.lr = 1.2e-3 * (0.5 * (1 + np.cos(np.pi * s / max(1, steps))))
            opt.step()
            tot += loss * len(sel)
            s += 1
        acc = nn.accuracy(net, Xv.transpose(0, 3, 1, 2), yv)
        msg = "ep %2d loss %.4f val %.4f" % (ep + 1, tot / len(X), acc)
        if Xh is not None:
            msg += " hard %.4f" % nn.accuracy(net, Xh.transpose(0, 3, 1, 2), yh)
        print(msg, flush=True)
        if acc > best:
            best = acc
            net.save(os.path.join(HERE, "stone.npz"))
    print("best val", best)

    net.load(os.path.join(HERE, "stone.npz"))
    pred = net.forward(Xv.transpose(0, 3, 1, 2)).argmax(1)
    cm = np.zeros((NCLS, NCLS), np.int32)
    for t, p in zip(yv, pred):
        cm[t, p] += 1
    print("confusion rows=true empty/black/white")
    for r in range(NCLS):
        print(" ", " ".join("%6d" % v for v in cm[r]),
              "recall %.4f" % (cm[r, r] / max(1, cm[r].sum())))


if __name__ == "__main__":
    main()
