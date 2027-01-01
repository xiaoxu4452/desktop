"""Minimal numpy CNN (conv/pool/dense + Adam).

Only the pieces this trainer needs: 3x3 conv with pad, 2x2 max pool, ReLU,
dense, softmax cross-entropy. Gradients are checked numerically in selftest().
"""

import numpy as np


def _im2col(x, k, pad):
    n, c, h, w = x.shape
    xp = np.pad(x, ((0, 0), (0, 0), (pad, pad), (pad, pad))) if pad else x
    oh, ow = h + 2 * pad - k + 1, w + 2 * pad - k + 1
    win = np.lib.stride_tricks.sliding_window_view(xp, (k, k), axis=(2, 3))
    # (n, c, oh, ow, k, k) -> (n, oh, ow, c, k, k)
    win = win.transpose(0, 2, 3, 1, 4, 5)
    return win.reshape(n * oh * ow, c * k * k), (n, c, h, w, oh, ow, xp.shape)


def _col2im(dcol, shape, k, pad):
    n, c, h, w, oh, ow, pshape = shape
    dxp = np.zeros(pshape, np.float32)
    d = dcol.reshape(n, oh, ow, c, k, k).transpose(0, 3, 1, 2, 4, 5)
    for i in range(k):
        for j in range(k):
            dxp[:, :, i:i + oh, j:j + ow] += d[:, :, :, :, i, j]
    if pad:
        return dxp[:, :, pad:pad + h, pad:pad + w]
    return dxp


class Conv:
    def __init__(self, cin, cout, k=3, pad=1, stride=1, rng=None, scale=None):
        self.cin, self.cout, self.k, self.pad, self.stride = cin, cout, k, pad, stride
        rng = rng or np.random.default_rng(0)
        s = scale or np.sqrt(2.0 / (cin * k * k))
        self.W = (rng.standard_normal((cout, cin * k * k)) * s).astype(np.float32)
        self.b = np.zeros(cout, np.float32)
        self.dW = np.zeros_like(self.W)
        self.db = np.zeros_like(self.b)

    def forward(self, x):
        n, c, h, w = x.shape
        if self.stride != 1:
            raise NotImplementedError
        col, shape = _im2col(x, self.k, self.pad)
        self._col, self._shape, self._xshape = col, shape, (n, h, w)
        out = col @ self.W.T + self.b
        oh, ow = shape[4], shape[5]
        return out.reshape(n, oh, ow, self.cout).transpose(0, 3, 1, 2)

    def backward(self, dout):
        n, c, oh, ow = dout.shape
        d = dout.transpose(0, 2, 3, 1).reshape(-1, self.cout)
        self.dW = d.T @ self._col
        self.db = d.sum(axis=0)
        dcol = d @ self.W
        return _col2im(dcol, self._shape, self.k, self.pad)


class MaxPool:
    def __init__(self, k=2):
        self.k = k

    def forward(self, x):
        n, c, h, w = x.shape
        k = self.k
        h2, w2 = h // k, w // k
        xr = x[:, :, :h2 * k, :w2 * k].reshape(n, c, h2, k, w2, k)
        out = xr.max(axis=(3, 5))
        mask = (xr == out[:, :, :, None, :, None])
        self._mask, self._shape = mask, (n, c, h, w, h2, w2)
        return out

    def backward(self, dout):
        n, c, h, w, h2, w2 = self._shape
        k = self.k
        d = dout[:, :, :, None, :, None] * self._mask
        d = d.reshape(n, c, h2, k, w2, k)
        dx = np.zeros((n, c, h2 * k, w2 * k), np.float32)
        for i in range(k):
            for j in range(k):
                dx[:, :, i::k, j::k] += d[:, :, :, i, :, j]
        if h2 * k != h or w2 * k != w:
            pad = np.zeros((n, c, h, w), np.float32)
            pad[:, :, :h2 * k, :w2 * k] = dx
            return pad
        return dx


class ReLU:
    def forward(self, x):
        self._m = x > 0
        return x * self._m

    def backward(self, d):
        return d * self._m


class Flatten:
    def forward(self, x):
        self._s = x.shape
        return x.reshape(x.shape[0], -1)

    def backward(self, d):
        return d.reshape(self._s)


class Dense:
    def __init__(self, nin, nout, rng=None):
        rng = rng or np.random.default_rng(0)
        self.W = (rng.standard_normal((nin, nout)) * np.sqrt(2.0 / nin)).astype(np.float32)
        self.b = np.zeros(nout, np.float32)
        self.dW = np.zeros_like(self.W)
        self.db = np.zeros_like(self.b)

    def forward(self, x):
        self._x = x
        return x @ self.W + self.b

    def backward(self, d):
        self.dW = self._x.T @ d
        self.db = d.sum(axis=0)
        return d @ self.W.T


class Net:
    """Sequential net with a fixed layout, enough for these two models."""

    def __init__(self, layers):
        self.layers = layers

    def forward(self, x, train=True):
        for l in self.layers:
            x = l.forward(x)
        return x

    def backward(self, d):
        for l in reversed(self.layers):
            d = l.backward(d)
        return d

    def params(self):
        out = []
        for l in self.layers:
            if isinstance(l, (Conv, Dense)):
                out.append((l, "W"))
                out.append((l, "b"))
        return out

    def save(self, path):
        d = {}
        for i, (l, name) in enumerate(self.params()):
            d[f"p{i}"] = getattr(l, name)
        np.savez(path, **d)

    def load(self, path):
        z = np.load(path)
        for i, (l, name) in enumerate(self.params()):
            setattr(l, name, z[f"p{i}"].astype(np.float32))


class Adam:
    def __init__(self, net, lr=1e-3, wd=1e-4):
        self.net, self.lr, self.wd = net, lr, wd
        self.m = {}
        self.v = {}
        self.t = 0

    def step(self, grads_scale=1.0):
        self.t += 1
        b1, b2, eps = 0.9, 0.999, 1e-8
        for i, (l, name) in enumerate(self.net.params()):
            g = getattr(l, "d" + name) * grads_scale
            if name == "W":
                g = g + self.wd * getattr(l, name)
            if i not in self.m:
                self.m[i] = np.zeros_like(g)
                self.v[i] = np.zeros_like(g)
            self.m[i] = b1 * self.m[i] + (1 - b1) * g
            self.v[i] = b2 * self.v[i] + (1 - b2) * (g * g)
            mh = self.m[i] / (1 - b1 ** self.t)
            vh = self.v[i] / (1 - b2 ** self.t)
            setattr(l, name, (getattr(l, name) - self.lr * mh / (np.sqrt(vh) + eps)).astype(np.float32))

    def zero(self):
        for l, name in self.net.params():
            setattr(l, "d" + name, np.zeros_like(getattr(l, name)))


def softmax_xent(logits, y):
    z = logits - logits.max(axis=1, keepdims=True)
    e = np.exp(z)
    p = e / e.sum(axis=1, keepdims=True)
    n = len(y)
    loss = -np.log(np.maximum(p[np.arange(n), y], 1e-9)).mean()
    d = p.copy()
    d[np.arange(n), y] -= 1.0
    return loss, (d / n).astype(np.float32)


def accuracy(net, X, y, bs=512):
    hit = 0
    for i in range(0, len(X), bs):
        out = net.forward(X[i:i + bs], train=False)
        hit += int((out.argmax(1) == y[i:i + bs]).sum())
    return hit / max(1, len(X))


def selftest(seed=0):
    rng = np.random.default_rng(seed)
    net = Net([Conv(1, 4, 3, 1, rng=rng), ReLU(), MaxPool(2),
               Conv(4, 6, 3, 1, rng=rng), ReLU(), MaxPool(2),
               Flatten(), Dense(6 * 6 * 6, 5, rng=rng)])
    x = rng.standard_normal((3, 1, 24, 24)).astype(np.float32)
    y = np.array([0, 2, 4])
    loss, d = softmax_xent(net.forward(x), y)
    net.backward(d)
    # numerical check on one conv weight and one dense weight
    checks = []
    for l, name in [(net.layers[0], "W"), (net.layers[7], "W")]:
        arr = getattr(l, name)
        idx = tuple(rng.integers(0, s) for s in arr.shape)
        old = arr[idx]
        eps = 1e-3
        arr[idx] = old + eps
        lp, _ = softmax_xent(net.forward(x), y)
        arr[idx] = old - eps
        lm, _ = softmax_xent(net.forward(x), y)
        arr[idx] = old
        num = (lp - lm) / (2 * eps)
        ana = getattr(l, "d" + name)[idx]
        checks.append(abs(num - ana) / max(1e-6, abs(num) + abs(ana)))
    return checks


if __name__ == "__main__":
    print("gradient rel-err:", ["%.4f" % c for c in selftest()])
