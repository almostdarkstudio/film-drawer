"""Assemble the app's assets/luts from both LUT sources, in the order given by app-looks.txt.

Usage: python -I assemble.py <luts_dir> <app_assets_luts_dir>
Sources: looks.txt -> out/ (RawTherapee HaldCLUTs), emulsion-trial.txt -> out-emulsion/ (EmulsionPresets).
"""
import sys
from pathlib import Path

import os
import numpy as np


def almostdark_grade(cube):
    """almostdark.py's grade_built (loaded by path: python -I does not put this folder on sys.path)."""
    import importlib.util
    spec = importlib.util.spec_from_file_location("almostdark", Path(__file__).with_name("almostdark.py"))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod.grade_built(cube)


def table(path):
    rows = {}
    for line in Path(path).read_text(encoding="utf-8").splitlines():
        if line.strip() and not line.lstrip().startswith("#"):
            lid, tag, name, _src = [p.strip() for p in line.split("|")]
            rows[lid] = (tag, name)
    return rows


def read_tweaks(path):
    out = {}
    if Path(path).exists():
        for line in Path(path).read_text(encoding="utf-8").splitlines():
            if line.strip() and not line.lstrip().startswith("#"):
                parts = line.split()
                out[parts[0]] = {k: float(v) for k, v in (p.split("=") for p in parts[1:])}
    return out


def hue_sat_tweak(cube, yellow=1.0, green=1.0):
    """Hue-selective saturation on LUT outputs (uint8 cube): scales chroma around luma for yellows
    (~35-75 deg) and greens (~75-160 deg) with smooth edges. Factors < 1 mute those hues."""
    c = cube.astype(np.float32) / 255
    r, g, b = c[..., 0], c[..., 1], c[..., 2]
    mx, mn = c.max(-1), c.min(-1)
    d = np.where(mx - mn < 1e-6, 1e-6, mx - mn)
    h = np.where(mx == r, ((g - b) / d) % 6, np.where(mx == g, (b - r) / d + 2, (r - g) / d + 4)) * 60
    sat = (mx - mn) / np.maximum(mx, 1e-6)

    def band(lo, hi, soft):
        return np.clip((h - lo + soft) / soft, 0, 1) * np.clip((hi + soft - h) / soft, 0, 1)

    w_y, w_g = band(40, 70, 12), band(80, 155, 15)
    f = 1 - (1 - yellow) * w_y - (1 - green) * w_g
    f = 1 - (1 - f) * np.clip(sat * 3, 0, 1)               # leave near-greys alone
    luma = (0.299 * r + 0.587 * g + 0.114 * b)[..., None]
    out = luma + (c - luma) * f[..., None]
    return np.clip(np.rint(out * 255), 0, 255).astype(np.uint8)


def toe(cube, toe_r=0.0, toe_g=0.0, toe_b=0.0, toe_p=2.5):
    """Deepens lifted blacks on LUT outputs (uint8 cube): lowers each channel by its toe amount at the
    look's own black, fading out towards its white ((white - x) / (white - black)) ** toe_p, so mids are
    barely touched and highlights not at all."""
    c = cube.astype(np.float32)
    blk, wht = c[0, 0, 0], c[-1, -1, -1]
    f = np.clip((wht - c) / np.maximum(wht - blk, 1), 0, 1) ** toe_p
    out = c - np.array([toe_r, toe_g, toe_b], np.float32) * f
    return np.clip(np.rint(out), 0, 255).astype(np.uint8)


def keep_hue(cube, amount):
    """Looks with a capped red channel push bright oranges toward yellow. Turns warm inputs (hue ~5-50)
    back toward their own hue, keeping the look's luma and (up to 1.15x the input's) chroma strength; fades in with brightness."""
    n = cube.shape[0]
    g = np.linspace(0, 1, n, dtype=np.float32)
    b_, g_, r_ = np.meshgrid(g, g, g, indexing="ij")
    src = np.stack([r_, g_, b_], -1)
    c = cube.astype(np.float32) / 255
    w = np.array([0.299, 0.587, 0.114], np.float32)
    ys, y = (src @ w)[..., None], (c @ w)[..., None]
    ds, dc = src - ys, c - y
    ms, mc = np.linalg.norm(ds, axis=-1, keepdims=True), np.linalg.norm(dc, axis=-1, keepdims=True)
    mx, mn = src.max(-1), src.min(-1)
    d = np.maximum(mx - mn, 1e-6)
    h = np.where(mx == r_, (g_ - b_) / d, np.where(mx == g_, (b_ - r_) / d + 2, 9)) * 60
    band = np.clip((h + 8) / 20, 0, 1) * np.clip((90 - h) / 32, 0, 1)
    k = amount * band[..., None] * np.clip((y - 0.30) / 0.30, 0, 1) * np.clip(ms / 0.08, 0, 1)
    mt = np.minimum(mc, 1.15 * ms)                                # no more than a little over the original
    d_new = dc * (1 - k) + ds / np.maximum(ms, 1e-6) * mt * k
    out = y + d_new
    # Stay under the look's own white (pull chroma in rather than clip one channel and shift hue again).
    cap = float(cube[-1, -1, -1].max()) / 255
    over = np.max(np.where(d_new > 1e-6, (out - cap) / np.maximum(d_new, 1e-6), 0), axis=-1, keepdims=True)
    out = y + d_new * np.where(k > 0, 1 - np.clip(over, 0, 1), 1)
    return np.clip(np.rint(out * 255), 0, 255).astype(np.uint8)


def mid_pull(cube, mid):
    """Darkens the upper mids of a look that renders bright: up to about `mid` (0..255) around 3/4 of its
    range, nothing at its black and white."""
    c = cube.astype(np.float32)
    blk, wht = c[0, 0, 0], c[-1, -1, -1]
    u = np.clip((c - blk) / np.maximum(wht - blk, 1), 0, 1)
    out = c - mid * u ** 3 * (1 - u) / (0.75 ** 3 * 0.25)
    return np.clip(np.rint(out), 0, 255).astype(np.uint8)


def mute(cube, warm=1.0, blue=1.0, leaf=1.0):
    """Less (or more) saturation by the hue of the INPUT colour, luma kept: warm (skin, orange, yellow), leaf (greens),
    blue. Factors from measurements against real scans (0.53)."""
    n = cube.shape[0]
    c = cube.astype(np.float64) / 255
    g = np.linspace(0, 1, n)
    b_, g_, r_ = np.meshgrid(g, g, g, indexing="ij")
    mx, mn = np.maximum(np.maximum(r_, g_), b_), np.minimum(np.minimum(r_, g_), b_)
    d = np.maximum(mx - mn, 1e-9)
    h = np.where(mx == r_, ((g_ - b_) / d) % 6, np.where(mx == g_, (b_ - r_) / d + 2, (r_ - g_) / d + 4)) * 60

    def band(a0, a1, b0, b1):
        x = (h - a0) % 360
        w1, w2, w3 = (a1 - a0) % 360, (b0 - a0) % 360, (b1 - a0) % 360
        return np.where(x < w1, x / w1, np.where(x < w2, 1, np.where(x < w3, 1 - (x - w2) / (w3 - w2), 0)))

    def ss(x, a, z):
        u = np.clip((x - a) / (z - a), 0, 1)
        return u * u * (3 - 2 * u)

    cx, cn = c.max(-1), c.min(-1)
    s = np.where(cx > 0, (cx - cn) / np.maximum(cx, 1e-9), 0)
    guard = (1 - ss(s, 0.42, 0.75)) * (1 - ss(cx, 0.80, 0.97))   # gains stop at strong or very bright colours
    k = 1
    for f, w in ((warm, band(340, 5, 62, 80)), (leaf, band(65, 90, 150, 175)), (blue, band(175, 200, 260, 290))):
        k = k + (f - 1) * w * (guard if f > 1 else 1)
    y = (c @ np.array([0.299, 0.587, 0.114]))[..., None]
    return np.clip(np.rint((y + (c - y) * k[..., None]) * 255), 0, 255).astype(np.uint8)


def scan800t(cube):
    """CineStill 800T (0.52): measured against 64 real scans and checked on 584 photos not used for tuning. On the
    tweaked cube: warm colours less saturated and no longer pushed to red, greens to teal, light blues to cyan, cooler
    shadows and mids, white up to ~245 (the bake caps it at 225)."""
    n = cube.shape[0]
    c = cube.astype(np.float64) / 255
    g = np.linspace(0, 1, n)
    b_, g_, r_ = np.meshgrid(g, g, g, indexing="ij")
    src = np.stack([r_, g_, b_], -1)
    w = np.array([0.299, 0.587, 0.114])

    def hsv(a):
        mx, mn = a.max(-1), a.min(-1)
        d = np.maximum(mx - mn, 1e-9)
        r, gg, bb = a[..., 0], a[..., 1], a[..., 2]
        h = np.where(mx == r, ((gg - bb) / d) % 6, np.where(mx == gg, (bb - r) / d + 2, (r - gg) / d + 4)) * 60
        return h, np.where(mx > 0, (mx - mn) / np.maximum(mx, 1e-9), 0), mx

    def rgb(h, s, v):
        h = (h % 360) / 60
        i = np.floor(h)
        f = h - i
        p, q, t = v * (1 - s), v * (1 - s * f), v * (1 - s * (1 - f))
        i = i.astype(int) % 6
        return np.stack([np.choose(i, [v, q, p, p, t, v]), np.choose(i, [t, v, v, q, p, p]), np.choose(i, [p, p, t, v, v, q])], -1)

    def ss(x, a, z):
        t = np.clip((x - a) / (z - a), 0, 1)
        return t * t * (3 - 2 * t)

    def band(h, a0, a1, b0, b1):                     # 1 between a1 and b0, fading to 0 at a0 and b1 (may cross 0)
        x = (h - a0) % 360
        w1, w2, w3 = (a1 - a0) % 360, (b0 - a0) % 360, (b1 - a0) % 360
        return np.where(x < w1, x / w1, np.where(x < w2, 1, np.where(x < w3, 1 - (x - w2) / (w3 - w2), 0)))

    hs, ssat, vs = hsv(src)
    h, s, v = hsv(c)
    y0 = c @ w
    chroma = np.clip(ssat * 4, 0, 1)                 # near-greys are left to the neutral curve
    warm = band(hs, 345, 8, 48, 70) * chroma
    lit = ss(v, .33, .55) * band(hs, 12, 22, 46, 60)  # lit brick, wood: real scans keep more (0.50 against 0.44)
    s = s - (.42 - .12 * lit) * np.maximum(s - .26, 0) * warm * ss(v, .2, .5) * (1 - .45 * ss(v, .8, 1))
    dh = ((hs - h + 180) % 360) - 180
    h = h + np.clip(dh + 1, -10, 10) * band(hs, 6, 14, 48, 62) * chroma
    green = band(hs, 62, 95, 150, 178) * chroma
    h = h + 38 * green * band(hs, 62, 100, 130, 178)
    s, v = s * (1 - .10 * green), v * (1 - .05 * green)
    blue = band(hs, 195, 208, 232, 248) * chroma
    h = h - 7 * blue * ss(v, .45, .8)
    purple = band(hs, 205, 222, 300, 325) * chroma   # deep blue, purple: nearer the input's saturation
    s = np.where(s > ssat, s - .55 * (s - ssat) * purple, s)
    out = rgb(h, np.clip(s, 0, 1), np.clip(v, 0, 1))
    out = out + ((y0 - out @ w) * np.clip(warm + blue + purple, 0, 1))[..., None]
    y = np.clip(out @ w, 0, 1)
    yy = [0, .06, .2, .4, .6, .8, .92, 1]
    off = ([0, 0, -3, -6, -5, -2, 0, 1], [0, 0, 0, 0, 0, 0, -1, -1], [2, 3, 5, 4, 3, 1, 1, 1])
    out = out + np.stack([np.interp(y, yy, o) for o in off], -1) / 255
    out = out * (1 + .095 * ss(out @ w, .62, .88))[..., None]
    # Sun, lampshades, fire: bright warm inputs keep their own hue and brightness (the bake's capped red left them a dull
    # yellow-green).
    h2, s2, v2 = hsv(np.clip(out, 0, 1))
    glow = rgb(hs - 2, np.maximum(s2, .60 * ssat), np.maximum(v2, .96 * vs))
    k = .85 * band(hs, 8, 20, 50, 66) * ss(vs, .74, .97) * ss(ssat, .2, .45)
    out = out + (glow - out) * k[..., None]
    return np.clip(np.rint(out * 255), 0, 255).astype(np.uint8)


def floor(cube, floor_r=0.0, floor_g=0.0, floor_b=0.0, floor_p=4.0):
    """Lifts the look's black by floor_* per channel, fading out towards its white ((white - x) / (white - black))
    ** floor_p: a scan's floor rather than pure black, mids barely touched. Applied last, on the finished cube (0.59,
    CineStill 800T: a slightly lifted blue-green floor, as real scans keep in deep shadows; outside review)."""
    c = cube.astype(np.float32)
    blk, wht = c[0, 0, 0], c[-1, -1, -1]
    f = np.clip((wht - c) / np.maximum(wht - blk, 1), 0, 1) ** floor_p
    out = c + np.array([floor_r, floor_g, floor_b], np.float32) * f
    return np.clip(np.rint(out), 0, 255).astype(np.uint8)


def warm_tones(cube, skin_shift=0.0, warm_sat=1.0, blue_sat=1.0, green_sat=1.0, sat=1.0):
    """Hue and chroma on the chroma plane (YCbCr, luma kept): rotates red-magenta to orange hues (skin, shaded
    skin) skin_shift degrees towards yellow, then scales orange to yellow chroma by warm_sat and blue chroma (sky,
    ~300-30 deg) by blue_sat. Near-greys untouched; green_sat scales
    foliage greens (~188-235 deg, yellow-green to green), e.g. Portra's muted greens. sat scales all
    chroma (Pro 160NS: pastel, calm). Applied near the end, on the finished cube (0.59, Kodak Gold 200: shaded skin went
    red-magenta, warm tones a little flat; outside review)."""
    c = cube.astype(np.float32) / 255
    y = c @ np.array([0.299, 0.587, 0.114], np.float32)
    cb = (c[..., 2] - y) * 0.564
    cr = (c[..., 0] - y) * 0.713
    ang = np.degrees(np.arctan2(cr, cb)) % 360         # red ~109, orange/skin ~125-140, yellow ~171, magenta ~52
    chroma = np.hypot(cb, cr)
    near = np.clip(chroma * 10, 0, 1)                  # leave near-greys alone

    def band(lo, top0, top1, hi):
        return np.clip((ang - lo) / (top0 - lo), 0, 1) * np.clip((hi - ang) / (hi - top1), 0, 1)

    a = np.radians(ang + skin_shift * band(45, 85, 135, 165) * near)
    k = 1 + (warm_sat - 1) * band(110, 130, 170, 190) * near
    blue = np.clip(1 - (np.abs((ang - 345 + 180) % 360 - 180) - 25) / 30, 0, 1)   # full within 25 deg of 345, none past 55
    k = k * (1 + (blue_sat - 1) * blue * near)
    k = k * (1 + (green_sat - 1) * band(172, 188, 235, 255) * near) * sat   # yellow-green foliage to green
    cb, cr = chroma * k * np.cos(a), chroma * k * np.sin(a)
    out = np.stack([y + cr / 0.713, y - (0.299 * (cr / 0.713) + 0.114 * (cb / 0.564)) / 0.587, y + cb / 0.564], -1)
    return np.clip(np.rint(out * 255), 0, 255).astype(np.uint8)


_M = np.array([[0.4124, 0.3576, 0.1805], [0.2126, 0.7152, 0.0722], [0.0193, 0.1192, 0.9505]])
_WP = np.array([0.95047, 1.0, 1.08883])


def _to_lab(c):
    c = np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)
    xyz = c @ _M.T / _WP
    f = np.where(xyz > 0.008856, np.cbrt(xyz), 7.787 * xyz + 16 / 116)
    return np.stack([116 * f[..., 1] - 16, 500 * (f[..., 0] - f[..., 1]), 200 * (f[..., 1] - f[..., 2])], -1)


def _from_lab(lab):
    fy = (lab[..., 0] + 16) / 116
    f = np.stack([fy + lab[..., 1] / 500, fy, fy - lab[..., 2] / 200], -1)
    xyz = np.where(f ** 3 > 0.008856, f ** 3, (f - 16 / 116) / 7.787) * _WP
    c = xyz @ np.linalg.inv(_M).T
    return np.where(c <= 0.0031308, 12.92 * c, 1.055 * np.clip(c, 0, None) ** (1 / 2.4) - 0.055)


def green_hue(cube, green_hue=0.0):
    """Rotates foliage greens (Lab hue ~105-165) by green_hue degrees, + towards cyan; yellows (~95 and below) and
    near-greys stay. In Lab, where yellow-green foliage and yellow separate (on the YCbCr wheel they sit side by side).
    0.59, Fujicolor C200: foliage at Lab hue 114 like the Kodak looks; real C200 scans 132, Kodak scans 100-115."""
    c = cube.astype(np.float64) / 255
    lab = _to_lab(c)
    C = np.hypot(lab[..., 1], lab[..., 2]); H = np.degrees(np.arctan2(lab[..., 2], lab[..., 1])) % 360
    w = np.clip((H - 98) / 14, 0, 1) * np.clip((185 - H) / 20, 0, 1) * np.clip(C / 10, 0, 1)
    Hn = np.radians(H + green_hue * w)
    out = _from_lab(np.stack([lab[..., 0], C * np.cos(Hn), C * np.sin(Hn)], -1))
    changed = w > 0
    res = np.where(changed[..., None], np.clip(np.rint(out * 255), 0, 255), cube)
    return res.astype(np.uint8)


def blue_hue(cube, blue_hue=0.0, hi=1.0):
    """Rotates blues (skies, water: Lab hue ~215-300) by blue_hue degrees, + towards ultramarine/violet, - towards cyan;
    near-greys, cyans and purples stay. 0.86, the Ektachromes: real E100 / 100VS scans put blues 10 / 20 HSV degrees
    further toward blue-violet than the average film; ours only 4 / 5 (a tester: 100VS "looks more like the real
    stuff than Ektachrome 100")."""
    c = cube.astype(np.float64) / 255
    lab = _to_lab(c)
    C = np.hypot(lab[..., 1], lab[..., 2]); H = np.degrees(np.arctan2(lab[..., 2], lab[..., 1])) % 360
    w = np.clip((H - 205) / 20, 0, 1) * np.clip((310 - H) / 20, 0, 1) * np.clip(C / 10, 0, 1)
    if hi != 1.0:   # 0.93 (blue_hue_hi): full turn up to Lab chroma 20 (most skies; test-set p90 ~23), easing to hi of
        # it by 40. Near the blue primary a turn toward cyan at fixed Lab chroma lifts saturation fast: Ektar's church sky
        # went to HSV 199 at saturation 0.99, real Ektar's deepest skies sit at 206 (an outside reviewer: "toward
        # turquoise"). Ektar hi=0.2: that sky 204 / 0.82, ordinary skies unchanged, held-out score unchanged.
        w = w * (1 - (1 - hi) * np.clip((C - 20) / 20, 0, 1))
    Hn = np.radians(H + blue_hue * w)
    out = _from_lab(np.stack([lab[..., 0], C * np.cos(Hn), C * np.sin(Hn)], -1))
    res = np.where((w > 0)[..., None], np.clip(np.rint(out * 255), 0, 255), cube)
    return res.astype(np.uint8)


def blue_deep(cube, blue_deep=0.0, deep_from=0.42):
    """Deeper blues without purple: in blue-dominant colours (sky, water) green is pulled toward red by blue_deep of
    the gap, so cyan-blue (HSV ~200) turns toward pure blue (240) and can never pass it (no red is added: blue_hue's
    Lab turn added red and the test set's skies went lavender). Weighted to clear blues (saturation 0.25 -> 0.50: pale hazy skies went periwinkle),
    fading out for cyans (HSV hue < 185) and near-greys. 0.86, the Ektachromes: real scans' blues sit 10 (E100) / 20
    (100VS) degrees further toward blue than the average film's."""
    c = cube.astype(np.float64)
    r, g, b = c[..., 0], c[..., 1], c[..., 2]
    mx, mn = c.max(-1), c.min(-1)
    d = np.maximum(mx - mn, 1e-6)
    h = np.where(mx == r, ((g - b) / d) % 6, np.where(mx == g, (b - r) / d + 2, (r - g) / d + 4)) * 60
    s = (mx - mn) / np.maximum(mx, 1e-6)
    # Outside review of the first try (gate 0.25 -> 0.50, no cap): a hazy sky (saturation 0.32-0.42 in these looks), a
    # dark sea and shadowed faces (0.44-0.57 but dark) still moved 8-11 degrees and read lavender / violet on 100VS.
    # Now only BRIGHT, CLEAR blues (clear skies): saturation 0.42 -> 0.60, value 0.52 -> 0.65 (second review: distant
    # mountains, mid-blue haze at value 0.50, still leaned violet at 0.40); and a hue cap at 228,
    # short of where a blue with some red in it reads periwinkle.
    v = mx / 255
    w = (np.clip((h - 175) / 15, 0, 1) * np.clip((250 - h) / 10, 0, 1) * np.clip((s - deep_from) / .18, 0, 1)
         * np.clip((v - .52) / .13, 0, 1) * (b >= np.maximum(r, g)))
    g_cap = r + (b - r) * (240 - 228) / 60                     # green at hue 228 (no lower)
    g2 = np.maximum(g - blue_deep * w * np.maximum(g - r, 0), np.minimum(g, g_cap))
    out = np.stack([r, g2, b], -1)
    return np.clip(np.rint(out), 0, 255).astype(np.uint8)


def green_back(cube, f=0.5):
    """Turns saturated greens part of the way back to the camera's own hue: the OUTPUT hue moves by f of the way to the
    INPUT hue (the cube's grid position), for strongly coloured green inputs only (input Lab hue ~110-170, chroma
    30 -> 60), so foliage, skin and greys are untouched. 0.82, CineStill 800T: green neon and lit canopies went from
    vivid green to aqua (input Lab hue ~140 -> ~190); "take the green hue about halfway back, to a teal-green rather
    than turquoise" (outside review). Lightness and chroma of the output are kept."""
    n = cube.shape[0]
    v = np.linspace(0, 1, n)
    bb, gg, rr = np.meshgrid(v, v, v, indexing="ij")              # the cube is [b, g, r], red fastest
    lab_in = _to_lab(np.stack([rr, gg, bb], -1))
    Cin = np.hypot(lab_in[..., 1], lab_in[..., 2]); Hin = np.degrees(np.arctan2(lab_in[..., 2], lab_in[..., 1])) % 360
    w = np.clip((Hin - 105) / 15, 0, 1) * np.clip((175 - Hin) / 15, 0, 1) * np.clip((Cin - 30) / 30, 0, 1)
    c = cube.astype(np.float64) / 255
    lab = _to_lab(c)
    C = np.hypot(lab[..., 1], lab[..., 2]); H = np.degrees(np.arctan2(lab[..., 2], lab[..., 1])) % 360
    d = (Hin - H + 180) % 360 - 180                                 # shortest way back to the input hue
    Hn = np.radians(H + f * w * d)
    out = _from_lab(np.stack([lab[..., 0], C * np.cos(Hn), C * np.sin(Hn)], -1))
    res = np.where((w > 0)[..., None], np.clip(np.rint(out * 255), 0, 255), cube)
    return res.astype(np.uint8)


def balance(cube, bal_r=0.0, bal_g=0.0, bal_b=0.0):
    """A colour balance in the mids: adds bal_* levels at mid grey, fading to nothing at the look's own black and white
    (4x(1-x) of each channel's position between them), so blacks and whites keep their colour. 0.59, Fujicolor C200:
    cooler overall than the Kodak looks (outside review)."""
    c = cube.astype(np.float32)
    blk, wht = c[0, 0, 0], c[-1, -1, -1]
    x = np.clip((c - blk) / np.maximum(wht - blk, 1), 0, 1)
    out = c + np.array([bal_r, bal_g, bal_b], np.float32) * 4 * x * (1 - x)
    return np.clip(np.rint(out), 0, 255).astype(np.uint8)


def hilite(cube, hi_r=0.0, hi_g=0.0, hi_b=0.0, hi_neutral=0.0):
    """A tint in the upper mids and highlights: adds hi_* levels at 3/4 of each channel's way from the look's black to its
    white (x^3 (1-x), peak 0.75), nothing at black and white. 0.72, Gold 200: a winter-sun garden "still reads fairly
    neutral" after a mid-tone warm balance; "pushing yellow into the highlights and upper midtones ... golden-cream"
    (outside review)."""
    c = cube.astype(np.float32)
    blk, wht = c[0, 0, 0], c[-1, -1, -1]
    x = np.clip((c - blk) / np.maximum(wht - blk, 1), 0, 1)
    k = (x ** 3 * (1 - x)) / 0.10546875
    if hi_neutral:   # 0.86, Superia 400: only near-neutral tones (clouds, walls, overcast): skies keep their cyan-leaning blue
        sat = (c.max(-1) - c.min(-1)) / np.maximum(c.max(-1), 1)
        k = k * (1 - np.clip((sat - .08) / .17, 0, 1))[..., None]
    out = c + np.array([hi_r, hi_g, hi_b], np.float32) * k
    return np.clip(np.rint(out), 0, 255).astype(np.uint8)


def shoulder(cube, shoulder=0.0, shoulder_from=0.55):
    """A longer highlight roll-off: lowers the tones above shoulder_from (of the look's own white, per channel) by up to
    shoulder * (white - x), easing in with a smoothstep, so white stays white and the top of the range is spread out
    instead of crowded against it. Mids barely move (0.59, Tri-X: sunlit fur at 206-238 in the camera's JPEG was
    squeezed into 232-250; outside review: "clipped highlights ... the main thing that reads as digital")."""
    c = cube.astype(np.float32)
    wht = c[-1, -1, -1]
    x = c / np.maximum(wht, 1)
    t = np.clip((x - shoulder_from) / (1 - shoulder_from), 0, 1)
    out = (x - shoulder * (1 - x) * t * t * (3 - 2 * t)) * wht
    return np.clip(np.rint(out), 0, 255).astype(np.uint8)


TOE_KEYS = ("toe_r", "toe_g", "toe_b", "toe_p")
FLOOR_KEYS = ("floor_r", "floor_g", "floor_b", "floor_p")


def apply_tweaks(cube, t):
    tk = {k: v for k, v in t.items() if k in TOE_KEYS}
    hs = {k: v for k, v in t.items() if k in ("yellow", "green")}
    if "keep_hue" in t:
        cube = keep_hue(cube, t["keep_hue"])
    if hs:
        cube = hue_sat_tweak(cube, **hs)
    if "slide" in t:
        cube = slide(cube, t["slide"], t.get("slide_pivot", 0.5))
    if tk:
        cube = toe(cube, **tk)
    if "mid" in t:
        cube = mid_pull(cube, t["mid"])
    if t.get("scan800t"):
        cube = scan800t(cube)
    mu = {k: v for k, v in t.items() if k in ("warm", "blue", "leaf")}
    if mu:
        cube = mute(cube, **mu)
    wt = {k: v for k, v in t.items() if k in ("skin_shift", "warm_sat", "blue_sat", "green_sat", "sat")}
    if wt:
        cube = warm_tones(cube, **wt)
    if "green_hue" in t:
        cube = green_hue(cube, t["green_hue"])
    if "green_back" in t:
        cube = green_back(cube, t["green_back"])
    if "blue_hue" in t:
        cube = blue_hue(cube, t["blue_hue"], t.get("blue_hue_hi", 1.0))
    if "blue_deep" in t:   # deep_from: saturation where it starts (100VS 0.50: its own boost lifts haze and water to 0.43)
        cube = blue_deep(cube, t["blue_deep"], t.get("deep_from", 0.42))
    bk = {k: v for k, v in t.items() if k in ("bal_r", "bal_g", "bal_b")}
    if bk:
        cube = balance(cube, **bk)
    hk = {k: v for k, v in t.items() if k in ("hi_r", "hi_g", "hi_b", "hi_neutral")}
    if hk:
        cube = hilite(cube, **hk)
    sk = {k: v for k, v in t.items() if k in ("shoulder", "shoulder_from")}
    if sk:
        cube = shoulder(cube, **sk)
    if "shoulder2" in t:   # a second, steeper roll-off in the very top (Tri-X: the top of its curve stayed nearly flat)
        cube = shoulder(cube, t["shoulder2"], t.get("shoulder2_from", 0.88))
    fk = {k: v for k, v in t.items() if k in FLOOR_KEYS}
    if fk:
        cube = floor(cube, **fk)
    bk = {k: v for k, v in t.items() if k in BAND_KEYS}
    if bk:
        cube = band(cube, **bk)
    if "red_pure" in t:
        cube = red_pure(cube, t["red_pure"])
    if "orange_dark" in t:
        cube = orange_dark(cube, t["orange_dark"], t.get("orange_sat_from", 0.35), t.get("orange_sat_to", 0.75))
    if "white_roll" in t:
        cube = white_roll(cube, t["white_roll"], t.get("white_from", 200), t.get("white_to", 240))
    if t.get("violet_keep"):
        cube = violet_keep(cube, t["violet_keep"])
    if t.get("edge_light"):
        cube = edge_light(cube, t["edge_light"], t.get("light_from", 0.60), t.get("light_hue_ramp", 20.0),
                          t.get("light_width"), "y" if t.get("light_y") else "v")
    if t.get("edge"):
        cube = edge_roll(cube, t["edge"], t.get("edge_from", 0.70))
    return cube


def edge_roll(cube, amount, lo=0.70):
    """Colours already near the edge of the gamut (input HSV saturation above `lo`) may not gain much more saturation:
    the gain a look adds there (output minus input saturation) is cut by up to `amount` at full input saturation
    (smoothstep from `lo`), hue and the brightest channel kept. Without it, stage and club light (LED blue, purple,
    magenta, camera saturation ~0.9) was pushed to ~0.97 and its shading went flat. Looks that lower saturation there are
    untouched. 0.93 (outside review of 0.92 sheets: "club and stage frames go to solid, saturated blue or magenta")."""
    n = cube.shape[0]
    g = np.linspace(0, 1, n, dtype=np.float32)
    b_, g_, r_ = np.meshgrid(g, g, g, indexing="ij")
    i = np.stack([r_, g_, b_], -1)
    si = (i.max(-1) - i.min(-1)) / np.maximum(i.max(-1), 1e-6)
    c = cube.astype(np.float32) / 255
    v = c.max(-1)
    so = (v - c.min(-1)) / np.maximum(v, 1e-6)
    u = np.clip((si - lo) / (1 - lo), 0, 1)
    k = amount * u * u * (3 - 2 * u)
    st = np.where(so > si, so - k * (so - si), so)
    f = np.where(so > 1e-6, st / np.maximum(so, 1e-6), 1)[..., None]
    out = v[..., None] - (v[..., None] - c) * f
    return np.clip(np.rint(out * 255), 0, 255).astype(np.uint8)


def violet_keep(cube, amount):
    """Blue-violet to magenta inputs (HSV hue ~235-325, saturation over ~0.25) keep more of their own hue: the output hue
    turns back toward the input's by `amount` (shortest way round), the look's brightness and saturation kept. 0.93,
    Reala 100 (outside review: "Reala's fourth layer was famous for accurate colour under difficult artificial light"):
    its table turned violet stage light toward magenta (camera 289 -> 311, 258 -> 275)."""
    n = cube.shape[0]
    g = np.linspace(0, 1, n, dtype=np.float32)
    b_, g_, r_ = np.meshgrid(g, g, g, indexing="ij")
    hsv_h = lambda r, gg, bb: np.degrees(np.arctan2(np.sqrt(3) * (gg - bb), 2 * r - gg - bb)) % 360
    hi = hsv_h(r_, g_, b_)
    vi, si = np.maximum(np.maximum(r_, g_), b_), np.minimum(np.minimum(r_, g_), b_)
    si = (vi - si) / np.maximum(vi, 1e-6)
    c = cube.astype(np.float32) / 255
    ho = hsv_h(c[..., 0], c[..., 1], c[..., 2])
    w = np.clip((hi - 235) / 15, 0, 1) * np.clip((325 - hi) / 15, 0, 1) * np.clip((si - 0.15) / 0.15, 0, 1)
    dh = ((hi - ho + 180) % 360) - 180
    hn = np.radians(ho + amount * w * dh)
    # rebuild with the same mean and chroma (the hexagonal-plane radius of the output colour)
    m = c.mean(-1)
    a_ = c[..., 0] - (c[..., 1] + c[..., 2]) / 2
    b2 = np.sqrt(3) / 2 * (c[..., 1] - c[..., 2])
    ch = np.hypot(a_, b2)
    an, bn = ch * np.cos(hn), ch * np.sin(hn)
    r = m + 2 / 3 * an
    gg = m - an / 3 + bn / np.sqrt(3)
    bb = m - an / 3 - bn / np.sqrt(3)
    out = np.stack([r, gg, bb], -1)
    return np.clip(np.rint(out * 255), 0, 255).astype(np.uint8)


def edge_light(cube, amount, lo=0.60, hue_ramp=20.0, width=None, target="v"):
    """Saturated blue to magenta light keeps its brightness: where the input colour is saturated (HSV saturation above `lo`, smoothstep
    to full at 1) and the look darkens it (output brightest channel below the input's), up to `amount` of the drop is
    given back, all channels scaled together (hue and saturation kept). Many looks deepen saturated blues and purples;
    on LED stage and club light (camera saturation ~0.9) that squeezed the light's shading into a dark, flat band
    (Vista 200: brightness 54 -> 32, its spread 24 -> 13). 0.93 (outside review of 0.92 sheets: "club and stage frames
    go to solid, saturated blue or magenta")."""
    n = cube.shape[0]
    g = np.linspace(0, 1, n, dtype=np.float32)
    b_, g_, r_ = np.meshgrid(g, g, g, indexing="ij")
    i = np.stack([r_, g_, b_], -1)
    vi = i.max(-1)
    si = (vi - i.min(-1)) / np.maximum(vi, 1e-6)
    c = cube.astype(np.float32) / 255
    vo = c.max(-1)
    u = np.clip((si - lo) / ((1 - lo) if width is None else width), 0, 1)
    # input hue (HSV degrees): blue to magenta only, 200-330 with 20-degree ramps (tungsten and sodium oranges, reds,
    # greens untouched: their density is the looks' character, and the review was about blue and magenta light)
    r, gg, bb = i[..., 0], i[..., 1], i[..., 2]
    hue = np.degrees(np.arctan2(np.sqrt(3) * (gg - bb), 2 * r - gg - bb)) % 360
    hw = np.clip((hue - 220 + hue_ramp) / hue_ramp, 0, 1) * np.clip((310 + hue_ramp - hue) / hue_ramp, 0, 1)
    hw = hw * hw * (3 - 2 * hw)
    k = amount * u * u * (3 - 2 * u) * hw
    # 0.93 second review: restore toward the input's LUMINANCE, not its brightest channel. The brightest channel is the
    # same at every saturation, so giving it back lifted the most saturated colours past their neighbours (lightness
    # reversals on a hue x saturation sweep, ridges at 280-300); input luminance falls steadily with saturation, as the
    # camera's does, so the order holds. Scaled all channels together, capped so no channel clips (hue kept).
    w3 = np.array([0.2126, 0.7152, 0.0722], np.float32)
    if target == "Y":
        # 0.93 third check: luma of the encoded values is not lightness. On magenta (high R and B, low G) a luma that
        # fell with saturation still gave an L* that rose again part-way (Vista 200, V .8: 53 -> 59 -> 44, a hot pink
        # patch on a continuous sweep). Measure and restore true luminance in linear light instead; scaling the encoded
        # channels by f scales linear light by about f^2.2.
        lin = lambda a: np.where(a > 0.04045, ((a + 0.055) / 1.055) ** 2.4, a / 12.92)
        yi, yo = lin(i) @ w3, lin(c) @ w3
        yt = np.where(yo < yi, yo + k * (yi - yo), yo)
        f = np.minimum((yt / np.maximum(yo, 1e-6)) ** (1 / 2.2), 1 / np.maximum(vo, 1e-6))
        out = c * f[..., None]
        return np.clip(np.rint(out * 255), 0, 255).astype(np.uint8)
    yi, yo = i @ w3, c @ w3
    if target == "y":
        yt = np.where(yo < yi, yo + k * (yi - yo), yo)
        f = np.minimum(yt / np.maximum(yo, 1e-6), 1 / np.maximum(vo, 1e-6))
    else:
        f = np.where(vo < vi, vo + k * (vi - vo), vo) / np.maximum(vo, 1e-6)
    out = c * f[..., None]
    return np.clip(np.rint(out * 255), 0, 255).astype(np.uint8)


def white_roll(cube, amount, lo=200.0, hi=240.0):
    """Slide film's top end: overexposed areas go towards clear base, near-white on a lightbox. Above output luminance
    `lo` each colour moves towards neutral at its own brightest channel, by up to `amount` at `hi` (smoothstep), so a
    lamp-lit curtain rolls off from orange to cream-white instead of staying saturated yellow to the clip. Skies and skin
    sit well below `lo`. Only saturated colours (saturation 0.15 -> 0.40, smoothstep): a pale cream sunset sky keeps its
    warmth. 0.63, E100 (outside review: "the deep orange should ... desaturate towards white at the very top, not stay
    saturated yellow all the way to clipping")."""
    c = cube.astype(np.float32)
    L = c @ np.array([0.2126, 0.7152, 0.0722], np.float32)
    u = np.clip((L - lo) / (hi - lo), 0, 1)
    mx = c.max(-1, keepdims=True)
    s = np.clip(((mx[..., 0] - c.min(-1)) / np.maximum(mx[..., 0], 1) - 0.15) / 0.25, 0, 1)
    k = amount * u * u * (3 - 2 * u) * s * s * (3 - 2 * s)
    out = c + k[..., None] * (mx - c)
    return np.clip(np.rint(out), 0, 255).astype(np.uint8)


def slide(cube, amount, pivot=0.5):
    """A reversal-film (slide) S-curve per channel between the look's own black and white: y = x + amount * (S(x) - x),
    S a smoothstep bent so its steepest point sits at `pivot` (below 0.5: the shadows fall off sooner). Steeper mids, a
    harder toe and shoulder, black and white fixed. 0.62, Ektachrome E100 (outside review: "reads as camera with more
    contrast ... the tonal curve isn't slide film yet"); amount 0.3-0.5 read as Velvia, so it is kept small."""
    c = cube.astype(np.float32)
    blk, wht = c[0, 0, 0], c[-1, -1, -1]
    x = np.clip((c - blk) / np.maximum(wht - blk, 1), 0, 1)
    u = x ** (np.log(0.5) / np.log(pivot))
    y = x + amount * (u * u * (3 - 2 * u) - x)
    return np.clip(np.rint(blk + y * (wht - blk)), 0, 255).astype(np.uint8)


def red_pure(cube, red):
    """Chroma of pure reds and crimsons only (YCbCr angle ~55-122; skin and orange at 125-140 untouched), luma kept.
    0.62, E100: Ektachrome's rich reds (brick, awnings) without warming skin or whites."""
    c = cube.astype(np.float32) / 255
    y = c @ np.array([0.299, 0.587, 0.114], np.float32)
    cb, cr = (c[..., 2] - y) * 0.564, (c[..., 0] - y) * 0.713
    ang = np.degrees(np.arctan2(cr, cb)) % 360
    near = np.clip(np.hypot(cb, cr) * 10, 0, 1)
    k = 1 + (red - 1) * np.clip((ang - 55) / 20, 0, 1) * np.clip((122 - ang) / 8, 0, 1) * near
    cb, cr = cb * k, cr * k
    o = np.stack([y + cr / 0.713, y - (0.299 * (cr / 0.713) + 0.114 * (cb / 0.564)) / 0.587, y + cb / 0.564], -1)
    return np.clip(np.rint(o * 255), 0, 255).astype(np.uint8)


def orange_dark(cube, amount, sat_from=0.35, sat_to=0.75):
    """1.05, black and white orthochromatic looks: darkens the output for saturated red-to-amber INPUTS (HSV hue 0-45,
    fading out by 60 and from 340), toward the look's own black, by up to `amount`. Ortho film is blind past ~600 nm, but
    the camera's green channel still holds an orange's 570-600 nm light, so through the HaldCLUT alone an orange acer and a
    sodium lamp stayed about as light as the foliage. Saturation ramps sat_from..sat_to, so skin (~0.3-0.45) moves little."""
    n = cube.shape[0]
    g = np.linspace(0, 1, n, dtype=np.float32)
    b, gg, r = np.meshgrid(g, g, g, indexing="ij")
    mx, mn = np.maximum(np.maximum(r, gg), b), np.minimum(np.minimum(r, gg), b)
    d = np.maximum(mx - mn, 1e-6)
    h = np.where(mx == r, ((gg - b) / d) % 6, np.where(mx == gg, (b - r) / d + 2, (r - gg) / d + 4)) * 60
    sat = (mx - mn) / np.maximum(mx, 1e-6)
    hw = np.where(h > 180, np.clip((h - 340) / 20, 0, 1), np.clip((60 - h) / 15, 0, 1))
    t = np.clip((sat - sat_from) / (sat_to - sat_from), 0, 1)
    w = amount * hw * t * t * (3 - 2 * t)
    c = cube.astype(np.float32)
    blk = c[0, 0, 0]
    out = c - (c - blk) * w[..., None]
    return np.clip(np.rint(out), 0, 255).astype(np.uint8)


BAND_KEYS = ("band_r", "band_g", "band_b", "band_at")


def band(cube, band_r=0.0, band_g=0.0, band_b=0.0, band_at=0.25):
    """A tint in the lower mids only: adds band_* levels at band_at of the look's own luminance range (black to white),
    nothing at black, fading out above (u e^(1-u), u = x / band_at, times a ramp to zero at white). Applied after the
    floor (0.61, Fuji 400H: its teal floor tinted night shadows rather than leaving them dark; outside review: "scale
    the green-cyan shift by luminance so it's strongest in the lower midtones and fades towards true black")."""
    c = cube.astype(np.float32)
    w3 = np.array([0.2126, 0.7152, 0.0722], np.float32)
    L = c @ w3
    blk, wht = float(c[0, 0, 0] @ w3), float(c[-1, -1, -1] @ w3)
    x = np.clip((L - blk) / max(wht - blk, 1), 0, 1)
    u = x / band_at
    w = u * np.exp(1 - u) * np.clip((1 - x) / (1 - band_at), 0, 1)
    out = c + np.array([band_r, band_g, band_b], np.float32) * w[..., None]
    return np.clip(np.rint(out), 0, 255).astype(np.uint8)


def main(luts, dest):
    luts, dest = Path(luts).resolve(), Path(dest)
    sources = [(table(luts / "looks.txt"), luts / "out", "rt"), (table(luts / "emulsion-trial.txt"), luts / "out-emulsion", "ep"),
               (table(luts / "candidates-rt.txt"), luts / "out-cand", "rt"),
               (table(luts / "original.txt"), luts / "out-original", "own")]   # our own looks (MIT, like the app)
    order, grain, strength, halation, group, sharp, wb, gtop, gsize, gbw = [], {}, {}, {}, {}, {}, {}, {}, {}, {}
    cur_group = ""
    for l in (luts / "app-looks.txt").read_text(encoding="utf-8").splitlines():
        if l.startswith("## "):
            full, _, short = l[3:].partition("|")
            full = full.strip().replace(";", ",")
            cur_group = full + ";" + (short.strip() or full.split()[0])   # "Full name;Short" in looks.txt
        elif l.strip() and not l.lstrip().startswith("#"):
            group[l.split()[0]] = cur_group
            # named options (0.62): wb=<full>:<film>, kelvin for Controls > White balance: Film (full) and Film
            opts = dict(p.split("=", 1) for p in l.split() if "=" in p)
            gsize[l.split()[0]] = opts.get("gsize", "0")      # 0.72: grain size %, 0 = 100 (1.05: up to 300)
            gbw[l.split()[0]] = opts.get("grain") == "bw"     # 1.05: black-and-white grain on a colour look (field 12)
            gtop[l.split()[0]] = opts.get("gtop", "0")        # 0.70: colour grain kept in light tones, 0..100
            wb[l.split()[0]] = opts.get("wb", "0")            # "<full>:<film>" kelvin
            parts = [p for p in l.split() if "=" not in p]
            order.append(parts[0])
            grain[parts[0]] = max(0, min(100, int(parts[1]))) if len(parts) > 1 else 0
            strength[parts[0]] = max(0, min(100, int(parts[2]))) if len(parts) > 2 else 100
            halation[parts[0]] = max(0, min(100, int(parts[3]))) if len(parts) > 3 else 0
            sharp[parts[0]] = max(-3, min(3, int(parts[4]))) if len(parts) > 4 else 0
    tweaks = read_tweaks(luts / "tweaks.txt")
    helper = {}   # 0.93: one line of character per look (helpers.txt), field 11 of looks.txt
    for l in (luts / "helpers.txt").read_text(encoding="utf-8").splitlines():
        if "|" in l and not l.lstrip().startswith("#"):
            k, _, v = l.partition("|"); helper[k.strip()] = v.strip().replace("|", "/")
    if dest.exists():
        for f in dest.glob("*"):
            f.unlink()
    dest.mkdir(parents=True, exist_ok=True)
    lines, used, tags, ep_names = [], set(), set(), []
    for lid in order:
        for tab, folder, kind in sources:
            if lid in tab:
                tag, name = tab[lid]
                break
        else:
            raise SystemExit(f"unknown look id: {lid}")
        if tag in tags:
            raise SystemExit(f"duplicate tag {tag}")
        tags.add(tag)
        raw = (folder / f"{lid}.lut").read_bytes()
        s = strength[lid] / 100
        if s < 1:
            # Strength: blend the LUT part-way back to identity (keeps the look's character, less of it).
            n = raw[4]
            cube = np.frombuffer(raw[5:], np.uint8).reshape(n, n, n, 3).astype(np.float32)
            g = np.linspace(0, 255, n, dtype=np.float32)
            b_, g_, r_ = np.meshgrid(g, g, g, indexing="ij")
            ident = np.stack([r_, g_, b_], -1)
            cube = np.clip(np.rint(ident + s * (cube - ident)), 0, 255).astype(np.uint8)
            raw = raw[:5] + cube.tobytes()
        if lid in tweaks:
            n = raw[4]
            cube = np.frombuffer(raw[5:], np.uint8).reshape(n, n, n, 3)
            raw = raw[:5] + apply_tweaks(cube, tweaks[lid]).tobytes()
        if lid not in ("aerochrome", "infrared") and not group[lid].startswith("Black") and not os.environ.get("ASSEMBLE_NO_EDGE"):
            # 0.93: every colour look keeps the brightness of saturated light (LED stage and club light, ~0.9 saturation
            # in the camera's JPEG), unless its tweaks set their own edge_light (0 = off). Against real daylight scans
            # the score moved under 1% (Vista, Velvia, Kodachrome, Portra 400, E100). 0.75 of the drop back (a second review:
            # "real film generally does not render violets that bright"; the first called it fixed): Vista 124 -> ~145-170.
            # Third review (continuous hue x saturation sweeps): that version gave back the brightest channel over a narrow
            # 0.85-1.0 ramp, which lifted the most saturated violets past their neighbours (lightness reversals in 2-9% of
            # steps, ridges at 280-300), and Vista's dark blues (V 0.55, hue 220-260) crushed into one navy (10% of steps
            # flat). Now luminance, 35% of the drop, ramping in over saturation 0.30-0.60, hue edges 30 degrees: reversals
            # 0-2.5%, flat steps ~1%, stage light the same (Vista luminance 37/24/36 on the three stage frames); daylight
            # scans: Vista 0.350 -> 0.356, Velvia 0.392 -> 0.394, the rest unchanged or better.
            # Fourth check (continuous sweep pictures): that luminance was luma of the encoded values, and on magenta L*
            # still rose part-way up the saturation ramp (Vista 7 L*, Provia 7, Velvia 4; a hot pink patch). Now true
            # luminance in linear light ("Y"), 50% of the drop: rises gone (no more than without the roll-off), stage
            # light kept (high-saturation L*: Vista 29.6 vs 29.7, Velvia 32.0 vs 33.1, camera 35.2).
            t = tweaks.get(lid, {})
            if "edge_light" not in t:
                n = raw[4]
                cube = np.frombuffer(raw[5:], np.uint8).reshape(n, n, n, 3)
                raw = raw[:5] + edge_light(cube, 0.5, 0.30, 30.0, 0.30, "Y").tobytes()
        if lid == "colourortho" and kind == "own":
            used.add("rt")                 # 1.05: derived from a RawTherapee look, so its CC BY-SA notice applies
        if lid == "almostdark":
            # 0.73: its grade comes after the tweaks (the floor), as the shipped asset was made
            n = raw[4]
            raw = raw[:5] + almostdark_grade(np.frombuffer(raw[5:], np.uint8).reshape(n, n, n, 3)).tobytes()
        (dest / f"{lid}.lut").write_bytes(raw)
        # looks.txt: id|TAG|Name|grain|halation|group|sharpness (camera sharpness -3..3 while shooting)|white balance K (0: camera)
        lines.append(f"{lid}|{tag}|{name}|{grain[lid]}|{halation[lid]}|{group[lid]}|{sharp[lid]}|{wb[lid]}|{gtop[lid]}|{gsize[lid]}|{helper.get(lid, '')}"
                     + ("|grain=bw" if gbw[lid] else ""))
        used.add(kind)
        if kind == "ep":
            ep_names.append(name)
        elif lid == "almostdark":          # derived from an EmulsionPresets look: keep its notice
            ep_names.append(name + " (modified from Vision3 500T)")
    (dest / "looks.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")
    lic = []
    if "rt" in used:
        lic.append((luts / "out" / "LICENSE.txt").read_text(encoding="utf-8").strip())
        names = {l.split("|")[0]: l.split("|")[2] for l in lines}
        if "colourortho" in names:     # 1.05: CC BY-SA asks that changes are indicated, and the same licence
            lic.append(f"{names['colourortho']} is modified from Rollei Ortho 25 (above): its tones, with deeper shadows and\n"
                       "part of the photo's own colour kept (colourortho.py). Shared under the same CC BY-SA 4.0 licence.")
    if "ep" in used:
        mit = (luts.parent / "vendor" / "EmulsionPresets" / "LICENSE").read_text(encoding="utf-8").strip()
        lic.append(
            ", ".join(ep_names) + "\n"
            "are approximations baked from Lightroom presets in EmulsionPresets by peva3\n"
            "(https://github.com/peva3/EmulsionPresets), used under the MIT License:\n\n" + mit)
    if "own" in used:
        own = [n for l, n in zip(lines, [x.split("|")[2] for x in lines])
               if l.split("|")[0] in table(luts / "original.txt") and l.split("|")[0] != "colourortho"]
        lic.append(", ".join(own) + " " + ("was" if len(own) == 1 else "were") +
                   " made for Film Drawer and " + ("is" if len(own) == 1 else "are") +
                   " covered by the app's MIT licence (see LICENSE.txt).")
    (dest / "LICENSE.txt").write_text("\n\n".join(lic) + "\n", encoding="utf-8")
    print(f"{len(lines)} looks -> {dest}")


if __name__ == "__main__":
    main(*sys.argv[1:3])
