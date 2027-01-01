"""Generate the glyph dataset and train the digit CNN (0-9 + none)."""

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
NCLS = 11  # 0..9, 10 = none


def build(path, n, seed, hard=False, start=None):
    rng = random.Random(seed)
    if start is not None:
        rng.setstate(start)
    X = np.zeros((n, 24, 24), np.uint8)
    y = np.zeros(n, np.int64)
    i = 0
    t0 = time.time()
    tries = 0
    while i < n:
        tries += 1
        # hard split: more heavy degradation, the kind a phone photo produces
        p, lab = synth.digit_sample(rng, force_none=False)
        if p is None or lab < 0:
            continue
        if hard and rng.random() < 0.5:
            # re-degrade the normalised crop a second time
            import cv2
            q = (p * 255).astype(np.uint8)
            q = synth.degrade(cv2.cvtColor(q, cv2.COLOR_GRAY2BGR), rng, strength=rng.uniform(0.6, 1.0))
            p = cv2.cvtColor(q, cv2.COLOR_BGR2GRAY).astype(np.float32) / 255.0
        X[i] = np.clip(p * 255, 0, 255).astype(np.uint8)
        y[i] = lab
        i += 1
        if i % 2000 == 0:
            print("  %s %d/%d  %.1fs" % (os.path.basename(path), i, n, time.time() - t0))
    np.savez_compressed(path, X=X, y=y)
    print("%s: %d samples, %d tries, %.1fs" % (path, n, tries, time.time() - t0))
    return rng.getstate()


def make_net():
    r = np.random.default_rng(1234)
    return nn.Net([
        nn.Conv(1, 16, 3, 1, rng=r),
        nn.ReLU(),
        nn.MaxPool(2),          # 12x12
        nn.Conv(16, 32, 3, 1, rng=r),
        nn.ReLU(),
        nn.MaxPool(2),          # 6x6
        nn.Conv(32, 48, 3, 1, rng=r),
        nn.ReLU(),
        nn.MaxPool(2),          # 3x3
        nn.Flatten(),
        nn.Dense(3 * 3 * 48, 64, rng=r),
        nn.ReLU(),
        nn.Dense(64, NCLS, rng=r),
    ])


def augment(x, rng):
    """Tiny shift/scale jitter; the generator already covers fonts and noise."""
    n, h, w = x.shape
    out = np.zeros_like(x)
    dx = rng.integers(-1, 2, n)
    dy = rng.integers(-1, 2, n)
    for i in range(n):
        a, b = int(dy[i]), int(dx[i])
        ys0, ys1 = max(0, a), min(h, h + a)
        xs0, xs1 = max(0, b), min(w, w + b)
        out[i, ys0:ys1, xs0:xs1] = x[i, ys0 - a:ys1 - a, xs0 - b:xs1 - b]
    gain = rng.uniform(0.85, 1.15, (n, 1, 1))
    return np.clip(out * gain, 0, 1)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--n", type=int, default=40000)
    ap.add_argument("--val", type=int, default=4000)
    ap.add_argument("--epochs", type=int, default=14)
    ap.add_argument("--gen-only", action="store_true")
    ap.add_argument("--train-only", action="store_true")
    args = ap.parse_args()
    os.makedirs(DATA, exist_ok=True)

    tr = os.path.join(DATA, "digit_train.npz")
    va = os.path.join(DATA, "digit_val.npz")
    ha = os.path.join(DATA, "digit_hard.npz")
    if not args.train_only:
        if not os.path.exists(tr) or args.gen_only:
            build(tr, args.n, 20261209)
        if not os.path.exists(va) or args.gen_only:
            build(va, args.val, 777001)
        if not os.path.exists(ha) or args.gen_only:
            build(ha, 2500, 424242, hard=True)
    if args.gen_only:
        return

    z = np.load(tr)
    X = z["X"].astype(np.float32) / 255.0
    y = z["y"].astype(np.int64)
    zv = np.load(va)
    Xv = zv["X"].astype(np.float32) / 255.0
    yv = zv["y"].astype(np.int64)
    hard = os.path.exists(ha)
    if hard:
        zh = np.load(ha)
        Xh = zh["X"].astype(np.float32) / 255.0
        yh = zh["y"].astype(np.int64)
    print("train", X.shape, "val", Xv.shape, "hard", (Xh.shape if hard else None))
    print("class counts", np.bincount(y, minlength=NCLS).tolist())

    net = make_net()
    opt = nn.Adam(net, lr=1.2e-3, wd=2e-4)
    rng = np.random.default_rng(5)
    bs = 128
    best = -1.0
    steps = args.epochs * (len(X) + bs - 1) // bs
    s = 0
    for ep in range(args.epochs):
        idx = rng.permutation(len(X))
        tot = 0.0
        for i in range(0, len(X), bs):
            sel = idx[i:i + bs]
            xb = augment(X[sel], rng)[:, None, :, :]
            yb = y[sel]
            out = net.forward(xb)
            loss, d = nn.softmax_xent(out, yb)
            net.backward(d)
            # cosine decay
            opt.lr = 1.2e-3 * (0.5 * (1 + np.cos(np.pi * s / max(1, steps))))
            opt.step()
            tot += loss * len(sel)
            s += 1
        va_acc = nn.accuracy(net, Xv[:, None], yv)
        msg = "ep %2d  loss %.4f  val %.4f" % (ep + 1, tot / len(X), va_acc)
        if hard:
            msg += "  hard %.4f" % nn.accuracy(net, Xh[:, None], yh)
        print(msg, flush=True)
        if va_acc > best:
            best = va_acc
            net.save(os.path.join(HERE, "digit.npz"))
    print("best val", best)

    net.load(os.path.join(HERE, "digit.npz"))
    out = net.forward(Xv[:, None])
    pred = out.argmax(1)
    cm = np.zeros((NCLS, NCLS), np.int32)
    for t, p in zip(yv, pred):
        cm[t, p] += 1
    print("confusion (rows=true, cols=pred):")
    for r in range(NCLS):
        print("%2s " % ("none" if r == 10 else r), " ".join("%5d" % v for v in cm[r]))
    print("per-class recall", ["%.3f" % (cm[r, r] / max(1, cm[r].sum())) for r in range(NCLS)])


if __name__ == "__main__":
    main()
