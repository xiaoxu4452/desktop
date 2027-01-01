"""Synthetic board / stone / digit renderer for the Gomoku vision trainer.

The sampler is built to match the *inference* transform in gbsync.cpp:
  stone disc -> local Otsu ink mask -> connected component -> bbox crop ->
  aspect-preserving resize into 24x24 -> ink always bright.

Everything here is deterministic given a seed so train/val splits can be rebuilt.
"""

import math
import os
import random

import cv2
import numpy as np
from PIL import Image, ImageDraw, ImageFont

FONT_DIR = r"C:\Windows\Fonts"

# Fonts that actually appear on go/gomoku diagrams and in the app UI.
FONT_FILES = [
    "arial.ttf", "arialbd.ttf", "segoeui.ttf", "segoeuib.ttf", "seguisb.ttf",
    "calibri.ttf", "calibrib.ttf", "tahoma.ttf", "tahomabd.ttf",
    "verdana.ttf", "verdanab.ttf", "trebuc.ttf", "trebucbd.ttf",
    "times.ttf", "timesbd.ttf", "georgia.ttf", "georgiab.ttf",
    "consola.ttf", "consolab.ttf", "cambria.ttc", "constan.ttf", "corbel.ttf",
    "candara.ttf", "framd.ttf", "pala.ttf", "palab.ttf", "micross.ttf",
    "comic.ttf", "comicbd.ttf", "impact.ttf", "gabriola.ttf", "lucon.ttf",
    "msyh.ttc", "msyhbd.ttc", "simsun.ttc", "simhei.ttf", "deng.ttf", "dengb.ttf",
]


def available_fonts():
    out = []
    for f in FONT_FILES:
        p = os.path.join(FONT_DIR, f)
        if os.path.exists(p):
            out.append(p)
    if not out:
        out = [os.path.join(FONT_DIR, "arial.ttf")]
    return out


FONTS = available_fonts()


# --------------------------------------------------------------------------- themes
# (bg, line, black_stone, white_stone, black_ink, white_ink)
THEMES = [
    # warm wood boards (most common)
    dict(bg=(214, 178, 124), line=(96, 72, 44), bs=(28, 28, 30), ws=(246, 246, 242),
         bi=(238, 238, 232), wi=(26, 26, 28), kind="wood"),
    dict(bg=(198, 158, 104), line=(84, 62, 38), bs=(22, 22, 24), ws=(240, 238, 233),
         bi=(240, 240, 234), wi=(22, 22, 24), kind="wood"),
    dict(bg=(232, 204, 158), line=(110, 86, 56), bs=(34, 34, 36), ws=(250, 250, 246),
         bi=(244, 244, 238), wi=(30, 30, 32), kind="wood"),
    # flat / paper boards
    dict(bg=(238, 226, 198), line=(120, 104, 78), bs=(26, 26, 28), ws=(250, 250, 246),
         bi=(245, 245, 240), wi=(28, 28, 30), kind="paper"),
    dict(bg=(250, 248, 242), line=(150, 146, 138), bs=(30, 30, 32), ws=(255, 255, 255),
         bi=(248, 248, 244), wi=(24, 24, 26), kind="paper"),
    # white board, white stones with outline (the case that used to read as all black)
    dict(bg=(252, 252, 250), line=(168, 168, 164), bs=(46, 46, 48), ws=(255, 255, 255),
         bi=(240, 240, 236), wi=(48, 48, 50), kind="white"),
    dict(bg=(255, 255, 255), line=(190, 190, 190), bs=(60, 60, 62), ws=(253, 253, 253),
         bi=(236, 236, 232), wi=(40, 40, 42), kind="white"),
    # dark / night themes
    dict(bg=(38, 40, 46), line=(96, 100, 110), bs=(16, 16, 18), ws=(226, 226, 222),
         bi=(240, 240, 236), wi=(24, 24, 26), kind="dark"),
    dict(bg=(24, 26, 32), line=(78, 84, 96), bs=(10, 10, 12), ws=(238, 238, 234),
         bi=(250, 250, 246), wi=(18, 18, 20), kind="dark"),
    # tinted boards (green / blue teaching boards)
    dict(bg=(96, 138, 104), line=(56, 92, 62), bs=(22, 24, 22), ws=(240, 242, 238),
         bi=(240, 244, 238), wi=(26, 30, 26), kind="plain"),
    dict(bg=(86, 116, 150), line=(52, 76, 104), bs=(20, 24, 30), ws=(238, 242, 246),
         bi=(240, 244, 248), wi=(24, 28, 34), kind="plain"),
    # newsprint / low quality scan
    dict(bg=(224, 220, 210), line=(110, 108, 104), bs=(40, 40, 42), ws=(244, 244, 240),
         bi=(238, 238, 232), wi=(36, 36, 38), kind="paper"),
]


def pick_theme(rng):
    t = dict(rng.choice(THEMES))
    j = rng.uniform(-16, 16)
    t["bg"] = tuple(int(max(0, min(255, c + j))) for c in t["bg"])
    t["kind"] = t["kind"]
    return t


def _nrand(rng, sigma, shape):
    return np.random.default_rng(rng.getrandbits(32)).normal(0, sigma, shape).astype(np.float32)


def _tex(kind, size, rng):
    """Return float32 texture in [0,1] multiplied onto the base colour."""
    s = size
    if kind == "wood":
        base = np.array([[rng.gauss(0, 1) for _ in range(s)] for _ in range(max(1, s // 8))],
                        np.float32)
        base = cv2.resize(base.astype(np.float32), (s, s), interpolation=cv2.INTER_CUBIC)
        yy = np.linspace(0, 1, s, dtype=np.float32)[:, None]
        grain = 0.5 + 0.5 * np.sin(yy * rng.uniform(10, 26) * math.pi + base * 3.0)
        tex = 1.0 - 0.07 * grain + 0.05 * base
    elif kind == "paper":
        tex = 1.0 + _nrand(rng, 0.012, (s, s))
    elif kind == "dark":
        tex = 1.0 + _nrand(rng, 0.010, (s, s))
    else:
        tex = 1.0 + _nrand(rng, 0.008, (s, s))
    return tex


def background(size, theme, rng, grad=True, lines=None):
    bg = np.array(theme["bg"], np.float32).reshape(1, 1, 3)
    tex = _tex(theme["kind"], size, rng)[:, :, None]
    img = np.clip(bg * tex, 0, 255)
    if grad:
        # soft lighting falloff, direction random: photos are rarely evenly lit
        yy, xx = np.mgrid[0:size, 0:size].astype(np.float32) / max(1, size - 1)
        ang = rng.uniform(0, 2 * math.pi)
        t = xx * math.cos(ang) + yy * math.sin(ang)
        t = (t - t.min()) / (t.max() - t.min() + 1e-6)
        amp = rng.uniform(0.03, 0.22)
        img *= (1.0 - amp + 2 * amp * t)[:, :, None]
    if lines:
        for (x0, y0, x1, y1, wdt) in lines:
            cv2.line(img, (int(x0), int(y0)), (int(x1), int(y1)),
                     tuple(float(c) for c in theme["line"]), max(1, int(wdt)), cv2.LINE_AA)
    return img


def _shade_stone(size, color, rng, outline=None, gloss=0.55):
    """Round stone with radial shading + rim + drop shadow, as float BGR."""
    R = size / 2.0
    yy, xx = np.mgrid[0:size, 0:size].astype(np.float32)
    dx = (xx - R + 0.5) / R
    dy = (yy - R + 0.5) / R
    rr = np.sqrt(dx * dx + dy * dy)
    mask = np.clip((1.02 - rr) / 0.06, 0, 1)  # 1 px feather

    col = np.array(color, np.float32)
    # light from upper-left
    lx, ly = rng.uniform(-0.7, -0.25), rng.uniform(-0.75, -0.3)
    lam = np.clip(0.55 - 0.45 * (dx * lx + dy * ly), 0.15, 1.25)
    shade = (col[None, None, :] * lam[:, :, None])

    # specular highlight for glossy stones
    hx, hy = rng.uniform(-0.45, -0.1), rng.uniform(-0.5, -0.15)
    spec = np.exp(-((dx - hx) ** 2 + (dy - hy) ** 2) / (2 * rng.uniform(0.03, 0.09) ** 2))
    shade += spec[:, :, None] * 255.0 * gloss * rng.uniform(0.35, 0.85)

    if outline is not None:
        ring = np.clip((rr - 0.80) / 0.12, 0, 1) * np.clip((1.02 - rr) / 0.05, 0, 1)
        shade = shade * (1 - ring[:, :, None]) + np.array(outline, np.float32) * ring[:, :, None]

    out = np.zeros((size, size, 3), np.float32)
    out[:] = shade
    return out, mask


def stone_patch(size, theme, kind, rng, with_digit=None, num=None, digit_scale=1.0):
    """Render one stone centred in a `size` patch on a themed background."""
    img = background(size, theme, rng)
    R = size * rng.uniform(0.30, 0.40)
    cx = size / 2.0 + rng.uniform(-0.03, 0.03) * size
    cy = size / 2.0 + rng.uniform(-0.03, 0.03) * size

    if kind == "black":
        base, outline = theme["bs"], None
    else:
        base, outline = theme["ws"], (max(0, theme["ws"][0] - 26),) * 3

    sp = int(R * 2 + 6)
    stone, mask = _shade_stone(sp, base, rng, outline=outline,
                              gloss=0.65 if kind == "black" else 0.30)
    # drop shadow
    sh = int(R * 2 + 10)
    shadow = np.zeros((sh, sh), np.float32)
    cv2.circle(shadow, (sh // 2, sh // 2), int(R * 1.02), 1.0, -1, cv2.LINE_AA)
    shadow = cv2.GaussianBlur(shadow, (0, 0), max(0.6, R * 0.12))
    ox = int(cx - sh / 2 + R * 0.06)
    oy = int(cy - sh / 2 + R * 0.10)
    _blend(img, shadow * rng.uniform(0.10, 0.34), (0, 0, 0), ox, oy)

    m3 = mask[:, :, None]
    ox = int(cx - sp / 2)
    oy = int(cy - sp / 2)
    _blend(img, m3[:, :, 0], stone, ox, oy)

    digit_info = None
    if with_digit:
        digit_info = draw_digit(img, cx, cy, R, kind, theme, rng, num, scale=digit_scale)
    return img, dict(cx=cx, cy=cy, r=R, digit=digit_info)


def _blend(img, alpha, color, ox, oy):
    h, w = alpha.shape[:2]
    H, W = img.shape[:2]
    x0, y0 = max(0, ox), max(0, oy)
    x1, y1 = min(W, ox + w), min(H, oy + h)
    if x1 <= x0 or y1 <= y0:
        return
    a = alpha[y0 - oy:y1 - oy, x0 - ox:x1 - ox]
    if a.ndim == 2:
        a = a[:, :, None]
    col = np.asarray(color, np.float32)
    if col.ndim == 3:
        col = col[y0 - oy:y1 - oy, x0 - ox:x1 - ox]
    else:
        col = col.reshape(1, 1, 3)
    reg = img[y0:y1, x0:x1]
    img[y0:y1, x0:x1] = reg * (1 - a) + col * a


def _font(px, rng, style=None):
    path = rng.choice(FONTS)
    bold = rng.random() < 0.35
    if bold and path.endswith(".ttf") and "bd" not in os.path.basename(path).lower():
        cand = path[:-4] + "bd.ttf"
        if os.path.exists(cand):
            path = cand
    try:
        return ImageFont.truetype(path, max(6, int(px)))
    except Exception:
        return ImageFont.load_default()


def draw_digit(img, cx, cy, R, kind, theme, rng, num=None, scale=1.0):
    """Draw a move number (1..225) on the stone; returns metadata."""
    if num is None:
        num = rng.choice(list(range(1, 10)) * 4 + list(range(10, 100)) * 3 +
                         list(range(100, 226)))
    text = str(num)
    ink = theme["bi"] if kind == "black" else theme["wi"]
    # a few boards use red/blue numbering
    if rng.random() < 0.05:
        ink = (200, 60, 60) if rng.random() < 0.5 else (60, 80, 200)

    size_px = R * rng.uniform(0.78, 1.22) * scale * (1.0 if len(text) == 1 else
                                                      (1.12 if len(text) == 2 else 1.22))
    font = _font(size_px * 1.35, rng)
    pad = int(size_px * 2)
    layer = Image.new("RGBA", (pad * 2, pad * 2), (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    # centre by measured bbox so the glyph really sits in the middle
    bb = d.textbbox((0, 0), text, font=font)
    tw, th = bb[2] - bb[0], bb[3] - bb[1]
    tx = pad - tw / 2 - bb[0]
    ty = pad - th / 2 - bb[1]
    alpha = int(255 * rng.uniform(0.55, 1.0))
    fill = (ink[0], ink[1], ink[2], alpha)
    d.text((tx, ty), text, font=font, fill=fill)
    ang = rng.uniform(-9, 9)
    if abs(ang) > 1.0:
        layer = layer.rotate(ang, resample=Image.BICUBIC, center=(pad, pad))

    arr = np.array(layer, np.float32) / 255.0
    ox = int(cx - pad + rng.uniform(-0.05, 0.05) * R)
    oy = int(cy - pad + rng.uniform(-0.05, 0.05) * R)
    _blend(img, arr[:, :, 3], arr[:, :, :3] * 255.0, ox, oy)
    return dict(text=text, size=size_px, angle=ang)


# ----------------------------------------------------------------- degradation
def _motion_kernel(n, angle):
    k = np.zeros((n, n), np.float32)
    k[n // 2, :] = 1.0
    m = cv2.getRotationMatrix2D((n / 2 - 0.5, n / 2 - 0.5), angle, 1.0)
    k = cv2.warpAffine(k, m, (n, n))
    s = k.sum()
    return k / s if s > 0 else k


def pick_strength(rng):
    """Degradation-strength sampler; the training set must include a meaningful
    fraction of clean samples.

    Previously stone_sample used strength=u(0.35,0.9) and digit_sample used
    strength=u(0.5,1.15), leaving no sharp samples. The model then learned only
    blurry inputs and became conservative on clean screenshots (white-stone recall
    dropped to 33%, confusing white with empty/black). Real inputs contain both
    phone captures (heavy degradation) and direct screenshots (clean), so both
    domains must be covered.
    """
    return rng.choices([0.0, 0.12, 0.25, 0.45, 0.7, 1.0],
                       weights=[30, 24, 20, 13, 8, 5])[0]


def degrade(img, rng, strength=1.0):
    h, w = img.shape[:2]
    # slight perspective (hand-held phone shot)
    if rng.random() < 0.55 * strength:
        d = 0.035 * strength
        src = np.float32([[0, 0], [w, 0], [w, h], [0, h]])
        dst = src + np.float32([[rng.uniform(-d, d) * w, rng.uniform(-d, d) * h] for _ in range(4)])
        M = cv2.getPerspectiveTransform(src, dst)
        img = cv2.warpPerspective(img, M, (w, h), flags=cv2.INTER_LINEAR,
                                  borderMode=cv2.BORDER_REPLICATE)
    if rng.random() < 0.5 * strength:
        ang = rng.uniform(-12, 12) * strength
        M = cv2.getRotationMatrix2D((w / 2, h / 2), ang, rng.uniform(0.96, 1.04))
        img = cv2.warpAffine(img, M, (w, h), flags=cv2.INTER_LINEAR,
                             borderMode=cv2.BORDER_REPLICATE)
    if rng.random() < 0.30 * strength:
        img = cv2.filter2D(img, -1, _motion_kernel(rng.choice([3, 5, 7]), rng.uniform(0, 180)))
    if rng.random() < 0.55 * strength:
        img = cv2.GaussianBlur(img, (0, 0), rng.uniform(0.25, 1.1) * strength)
    if rng.random() < 0.35 * strength:  # screen photo: moire-ish ripple
        yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
        f = rng.uniform(0.10, 0.30)
        pat = 1.0 + 0.02 * strength * np.sin(xx * f + rng.uniform(0, 6)) * \
            np.sin(yy * f * rng.uniform(0.7, 1.3))
        img = img * pat[:, :, None]
    if rng.random() < 0.8 * strength:
        a = rng.uniform(0.72, 1.22)
        b = rng.uniform(-24, 24)
        img = img * a + b
    if rng.random() < 0.7 * strength:
        img = img + _nrand(rng, rng.uniform(1.0, 6.0) * strength, img.shape)
    if rng.random() < 0.35 * strength:  # specular glare
        gx, gy = rng.uniform(0, w), rng.uniform(0, h)
        yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
        g = np.exp(-((xx - gx) ** 2 + (yy - gy) ** 2) / (2 * (w * rng.uniform(0.12, 0.3)) ** 2))
        img = img + g[:, :, None] * rng.uniform(20, 70)
    img = np.clip(img, 0, 255)
    if rng.random() < 0.5 * strength:
        q = int(rng.uniform(42, 92))
        ok, enc = cv2.imencode(".jpg", np.clip(img, 0, 255).astype(np.uint8),
                              [int(cv2.IMWRITE_JPEG_QUALITY), q])
        if ok:
            img = cv2.imdecode(enc, cv2.IMREAD_COLOR).astype(np.float32)
    return np.clip(img, 0, 255).astype(np.uint8)


# ------------------------------------------------------------ inference-shaped crop
def extract_glyph(gray, cx, cy, r, ink_bright, out=24, fit=18):
    """Same transform as gbsync: disc Otsu -> ink mask -> component -> 24x24."""
    h, w = gray.shape[:2]
    x0, y0 = max(0, int(cx - r)), max(0, int(cy - r))
    x1, y1 = min(w, int(cx + r) + 1), min(h, int(cy + r) + 1)
    if x1 - x0 < 6 or y1 - y0 < 6:
        return None, 0.0
    roi = gray[y0:y1, x0:x1]
    lx, ly = cx - x0, cy - y0
    rr = r

    yy, xx = np.mgrid[0:roi.shape[0], 0:roi.shape[1]].astype(np.float32)
    dist = np.sqrt((xx - lx) ** 2 + (yy - ly) ** 2)
    disc = dist <= rr * 0.82

    vals = roi[disc]
    if vals.size < 40:
        return None, 0.0
    p30, p70 = np.percentile(vals, 30), np.percentile(vals, 70)
    if p70 - p30 < 8:
        return None, 0.0
    # Otsu on the disc only
    hist = np.bincount(vals.astype(np.uint8), minlength=256).astype(np.float64)
    total = hist.sum()
    pts = np.arange(256)
    w0 = np.cumsum(hist)
    w1 = total - w0
    m0 = np.cumsum(hist * pts)
    mt = m0[-1]
    with np.errstate(divide="ignore", invalid="ignore"):
        mu0 = m0 / w0
        mu1 = (mt - m0) / w1
    var = w0 * w1 * (mu0 - mu1) ** 2
    otsu = float(np.nanargmax(var))

    med = float(np.median(vals))
    if ink_bright:
        thr = max(otsu, med + 10)
        ink = (roi > thr) & disc
    else:
        thr = min(otsu, med - 10)
        ink = (roi < thr) & disc
    ink = (ink.astype(np.uint8)) * 255
    if ink.sum() == 0:
        return None, 0.0

    n, lab, stats, cents = cv2.connectedComponentsWithStats(ink, 8)
    best, best_area = None, 0
    for k in range(1, n):
        area = int(stats[k, cv2.CC_STAT_AREA])
        bw = int(stats[k, cv2.CC_STAT_WIDTH])
        bh = int(stats[k, cv2.CC_STAT_HEIGHT])
        ccx, ccy = cents[k]
        if area < max(4, int(0.0035 * math.pi * rr * rr)):
            continue
        if bw > rr * 1.15 or bh > rr * 1.35:
            continue
        if abs(ccx - lx) > rr * 0.5 or abs(ccy - ly) > rr * 0.5:
            continue
        if area > best_area:
            best, best_area = k, area
    if best is None:
        return None, 0.0

    x, y = int(stats[best, cv2.CC_STAT_LEFT]), int(stats[best, cv2.CC_STAT_TOP])
    bw, bh = int(stats[best, cv2.CC_STAT_WIDTH]), int(stats[best, cv2.CC_STAT_HEIGHT])
    m = 1
    gx0, gy0 = max(0, x - m), max(0, y - m)
    gx1, gy1 = min(roi.shape[1], x + bw + m), min(roi.shape[0], y + bh + m)
    g = roi[gy0:gy1, gx0:gx1].astype(np.float32)
    if g.size == 0:
        return None, 0.0
    lo, hi = float(g.min()), float(g.max())
    if hi - lo < 6:
        return None, 0.0
    g = (g - lo) / (hi - lo)
    if not ink_bright:
        g = 1.0 - g

    gh, gw = g.shape
    sc = fit / max(gh, gw)
    nw, nh = max(1, int(round(gw * sc))), max(1, int(round(gh * sc)))
    interp = cv2.INTER_AREA if sc < 1 else cv2.INTER_LINEAR
    g = cv2.resize(g, (nw, nh), interpolation=interp)
    canvas = np.zeros((out, out), np.float32)
    ox, oy = (out - nw) // 2, (out - nh) // 2
    canvas[oy:oy + nh, ox:ox + nw] = g
    # soft border so the network sees where the glyph ends
    edge = cv2.copyMakeBorder(canvas, 1, 1, 1, 1, cv2.BORDER_REPLICATE)
    canvas = canvas * 0.85 + 0.15 * cv2.GaussianBlur(canvas, (0, 0), 1.2)
    return np.clip(canvas, 0, 1), min(1.0, (hi - lo) / 90.0)


def digit_sample(rng, force_none=False):
    """One training sample for the glyph CNN: a single digit, or 'none'."""
    size = rng.choice([96, 112, 128])
    theme = pick_theme(rng)
    kind = rng.choice(["black", "white"])
    use_digit = (not force_none) and rng.random() < 0.90
    # include 0: a two-digit number like 10/20 puts a 0 glyph in the units place
    num = rng.randint(0, 9)
    # digits of a two-digit number are drawn smaller; mimic that glyph size
    gscale = rng.choice([1.0, 1.0, 1.0, 0.78, 0.64])
    img, meta = stone_patch(size, theme, kind, rng,
                            with_digit=use_digit, num=num if use_digit else None,
                            digit_scale=gscale)
    # simulate the resolution the real screenshot / photo gives us
    target = rng.uniform(0.18, 0.62)
    small = cv2.resize(img, (max(24, int(size * target)),) * 2, interpolation=cv2.INTER_AREA)
    small = degrade(small, rng, strength=pick_strength(rng))
    gray = cv2.cvtColor(np.clip(small, 0, 255).astype(np.uint8), cv2.COLOR_BGR2GRAY)
    cx, cy, r = meta["cx"] * target, meta["cy"] * target, meta["r"] * target
    g, q = extract_glyph(gray, cx, cy, r, ink_bright=(kind == "black"))

    if force_none or not use_digit:
        if g is None:
            # blank / texture only: label as "none"
            if rng.random() < 0.5 and gray.shape[0] > 26:
                ph, pw = gray.shape
                s = int(min(ph, pw) * rng.uniform(0.25, 0.4))
                ox = rng.randint(0, pw - s)
                oy = rng.randint(0, ph - s)
                patch = gray[oy:oy + s, ox:ox + s].astype(np.float32)
                patch = cv2.resize(patch, (24, 24), interpolation=cv2.INTER_AREA)
                lo, hi = patch.min(), patch.max()
                patch = (patch - lo) / max(1.0, hi - lo)
                return patch, 10
            return np.zeros((24, 24), np.float32), 10
        # a component was found but it is not the digit (rim arc, grid, glare)
        return g, 10
    if g is None:
        # digit was drawn but extraction lost it: strong degradation, no label
        return None, -1
    return g, int(num)


def stone_sample(rng):
    """24x24 patch centred on one intersection: 0 empty, 1 black, 2 white."""
    spacing = rng.uniform(26, 64)
    size = int(spacing * 2.2)
    theme = pick_theme(rng)
    img = background(size, theme, rng)

    # board grid: two lines crossing at the centre, plus neighbours for context
    lw = max(1.0, spacing * rng.uniform(0.022, 0.045))
    c = size / 2.0
    for k in (-1, 0, 1):
        y = c + k * spacing
        x = c + k * spacing
        cv2.line(img, (0, int(y)), (size, int(y)),
                 tuple(float(v) for v in theme["line"]), int(round(lw)), cv2.LINE_AA)
        cv2.line(img, (int(x), 0), (int(x), size),
                 tuple(float(v) for v in theme["line"]), int(round(lw)), cv2.LINE_AA)
    if rng.random() < 0.10:  # star point
        cv2.circle(img, (int(c), int(c)), max(1, int(spacing * 0.06)),
                   tuple(float(v) for v in theme["line"]), -1, cv2.LINE_AA)

    kind = rng.choices(["empty", "black", "white"], weights=[34, 33, 33])[0]
    if kind != "empty":
        R = spacing * rng.uniform(0.34, 0.46)
        base = theme["bs"] if kind == "black" else theme["ws"]
        outline = None if kind == "black" else (max(0, theme["ws"][0] - 26),) * 3
        sp = int(R * 2 + 6)
        stone, mask = _shade_stone(sp, base, rng, outline=outline,
                                  gloss=0.6 if kind == "black" else 0.3)
        sh = int(R * 2 + 10)
        shadow = np.zeros((sh, sh), np.float32)
        cv2.circle(shadow, (sh // 2, sh // 2), int(R * 1.02), 1.0, -1, cv2.LINE_AA)
        shadow = cv2.GaussianBlur(shadow, (0, 0), max(0.6, R * 0.12))
        _blend(img, shadow * rng.uniform(0.10, 0.32), (0, 0, 0),
               int(c - sh / 2 + R * 0.06), int(c - sh / 2 + R * 0.10))
        _blend(img, mask, stone, int(c - sp / 2), int(c - sp / 2))
        # printing / numbering on the stone is noise for this classifier
        if rng.random() < 0.45:
            draw_digit(img, c, c, R, kind, theme, rng)
        if rng.random() < 0.10:  # analysis overlay: translucent colour ring/square
            ov = img.copy()
            col = rng.choice([(60, 60, 220), (60, 200, 60), (220, 120, 40)])
            if rng.random() < 0.5:
                cv2.circle(ov, (int(c), int(c)), int(R * 1.05), col, -1, cv2.LINE_AA)
            else:
                cv2.rectangle(ov, (int(c - R), int(c - R)), (int(c + R), int(c + R)), col, -1)
            img = img * 0.72 + ov * 0.28

    # crop one cell, then apply degradation, then normalise to 24x24
    half = spacing * rng.uniform(0.46, 0.56)
    x0, y0 = int(c - half), int(c - half)
    x1, y1 = int(c + half), int(c + half)
    patch = img[max(0, y0):y1, max(0, x0):x1]
    patch = cv2.resize(patch, (24, 24), interpolation=cv2.INTER_AREA)
    patch = degrade(patch, rng, strength=pick_strength(rng))
    patch = np.clip(patch, 0, 255).astype(np.float32) / 255.0
    label = 0 if kind == "empty" else (1 if kind == "black" else 2)
    return patch, label
