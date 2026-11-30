"""Almost Dark: a low-light "cine" look by Almost Dark Studio. Part of Film Drawer (MIT licence).

Usage: python -I almostdark.py <vision500t.lut> <almostdark.lut>
(writes the look before its grade: assemble.py applies grade() after tweaks.txt, see grade_built)

Derived from the Vision3 500T look (EmulsionPresets by peva3, MIT). It is not an emulation of a stock.
Vision3 500T's tones are kept (its shadows already fall to black like the photographer's own edits), with
  - a soft floor (~7) instead of pure black, like the photographer's film scans and edits;
  - brighter upper mids (lit surfaces stand out from the dark), shadows unchanged;
  - denser colour, warm hues most (lamplight on brick), easing off for already strong colours and, for
    warm hues, in brighter tones so skin does not go orange;
  - near-neutral cream whites.
Then (0.73) the grade: 500T is the ungraded negative, Almost Dark what it becomes graded for a film. Measured against
the photographer's own edits of an ECN-2 roll (Italy, night frames: 41-67% of the frame below 25, median 20-38, lamplit
stone saturation 0.38-0.65, blacks ~14 and neutral):
  - punch: the low mids (L ~0.1-0.45) fall into the dark; the floor, faces and lights barely move;
  - lamplight: warm lit surfaces much richer and toward gold, not orange; skin hues (below ~25 degrees) left out;
  - neutral deep shadows (no colour wash, no teal);
  - whites back toward neutral (cream read as Portra rather than cinema).
And a mild halation (25, app-looks.txt): the edits show a thin warm rim and a soft amber bloom on lamps, not 800T's halo.
"""
import sys

import numpy as np

W = np.array([.2126, .7152, .0722])


def almostdark(c):
    L = (c @ W)[..., None]
    u = np.clip((L - .18) / .82, 0, 1)
    k = (L + .062 * 6.75 * u ** 2 * (1 - u)) / np.maximum(L, 1e-4)    # upper mids up by at most ~16/255
    c = np.clip(c * k, 0, 1)
    L = (c @ W)[..., None]
    mx, mn = c.max(-1), c.min(-1)
    sat = ((mx - mn) / np.maximum(mx, 1e-3))[..., None]
    r, g, b = c[..., 0], c[..., 1], c[..., 2]
    d = np.maximum(mx - mn, 1e-6)
    h = np.where(mx == r, ((g - b) / d) % 6, np.where(mx == g, (b - r) / d + 2, (r - g) / d + 4)) * 60

    def band(lo, hi, soft):
        return np.clip((h - lo + soft) / soft, 0, 1) * np.clip((hi + soft - h) / soft, 0, 1)

    warm = np.maximum(band(8, 55, 18), band(352, 360, 18))[..., None]
    skin = np.clip((L - .30) / .25, 0, 1) * warm                    # brighter warm tones: ease off
    mid = np.clip((L - .04) / .12, 0, 1) * np.clip((1 - L) / .12, 0, 1)
    out = L + (c - L) * (1 + mid * (0.80 + 0.60 * warm) * (1 - .75 * sat) * (1 - .80 * skin))
    out *= 1 - 0.08 * mid * sat                                     # dense colours print darker
    out *= 1 + mid * sat * warm * (1 - .8 * skin) * np.array([.03, 0, -.10])
    hi = np.clip((L - .6) / .4, 0, 1) ** 1.5
    out *= 1 + hi * np.array([-.014, -.016, -.045])
    out = np.clip(out, 0, 1)
    fl = 7 / 255.
    L2 = (out @ W)[..., None]
    return np.clip(out + (np.sqrt(L2 ** 2 + fl ** 2) - L2), 0, 1)


def smoothstep(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0, 1)
    return t * t * (3 - 2 * t)


def grade(c):
    """0.73: the graded-for-film step (see the top). c: RGB 0..1, the look before it."""
    L = (c @ W)[..., None]
    fl = .05
    x = np.clip((L - fl) / (1 - fl), 0, 1)
    # low mids down, most at L ~0.2 (-14/255); eased near the floor, so very dark frames keep their toe (review: an
    # underexposed night frame went almost all black, hedge and branches lost)
    L2 = np.clip(L - .82 * x * (1 - x) ** 5 * smoothstep(.04, .17, L), 0, 1)
    c = np.clip(c * np.where(L > 1e-4, L2 / np.maximum(L, 1e-4), 1), 0, 1)
    L = (c @ W)[..., None]
    mx, mn = c.max(-1), c.min(-1)
    d = np.maximum(mx - mn, 1e-6)
    r, g, b = c[..., 0], c[..., 1], c[..., 2]
    h = np.where(mx == r, ((g - b) / d) % 6, np.where(mx == g, (b - r) / d + 2, (r - g) / d + 4)) * 60
    sat = ((mx - mn) / np.maximum(mx, 1e-3))[..., None]
    # orange to gold. Skin (hue ~6-34, most below 30) overlaps lamplit stone (~25-45): the boost starts higher, and
    # the shift toward gold only from 30 (on skin it read yellow: daylight skin hue 26 -> 34, the user)
    warm = (smoothstep(20, 38, h) * (1 - smoothstep(55, 88, h)))[..., None]
    gold = (smoothstep(30, 42, h) * (1 - smoothstep(55, 88, h)))[..., None]
    # very saturated oranges (sodium-lit branches) toward amber as well, so the night set sits together (review:
    # the bird table "near-orange ... at the edge of the range"); skin is never this saturated, tail lights are redder
    gold = np.maximum(gold, (smoothstep(.45, .75, sat[..., 0]) * smoothstep(12, 24, h) * (1 - smoothstep(55, 88, h)))[..., None])
    # lit surfaces, not near-whites (cream would turn yellow) nor the brightest tones; only clear colours (in pale
    # ones the hue swings between neighbouring LUT entries, and the hue bands drew steps)
    lit = smoothstep(.10, .30, L) * (1 - .7 * smoothstep(.45, .85, L)) * smoothstep(.06, .24, sat)  # less on bright (daylight) skin
    # richer lamplight, easing off for colours already strong, and never past the point where the weakest channel
    # falls below 40% of where it was (clipping there drew steps between neighbouring LUT entries)
    s = 1 + 1.5 * warm * lit * (1 - sat) ** 1.5
    s_max = (L - .4 * mn[..., None]) / np.maximum(L - mn[..., None], 1e-4)
    c = L + (c - L) * np.minimum(s, np.maximum(s_max, 1))
    c = c * (1 + 2.0 * gold * lit * sat * np.array([-.02, .06, -.09]))          # toward gold
    c = L + (c - L) * (1 - .6 * (1 - smoothstep(.03, .14, L)))                  # neutral deep shadows
    # Strong greens (sunlit foliage) a little quieter, so daylight keeps some of the night look's restraint (review:
    # by day "punchy colour film ... slightly less saturated greens"); night greens are weak and barely move
    gr = (smoothstep(65, 85, h) * (1 - smoothstep(160, 185, h)) * smoothstep(.35, .70, sat[..., 0]))[..., None]
    c = L + (c - L) * (1 - .18 * gr)
    c = c * (1 + smoothstep(.6, 1, L) ** 1.5 * np.array([.002, .008, .021]))    # whites toward neutral
    # Bright skin in sun went pink-magenta (review: "a slightly hot, pink-magenta cast on the cheeks"; camera hue 22,
    # the look's base 2 to 338 in the brightest skin): pale warm colours in the lights get green back toward hue ~20
    c = np.clip(c, 0, 1)
    r, g, b = c[..., 0], c[..., 1], c[..., 2]
    mx, mn = c.max(-1), c.min(-1)
    s2 = (mx - mn) / np.maximum(mx, 1e-3)
    L = c @ W
    # (ramps wide against the 33-point grid: neighbours differ by ~0.03 per channel, a narrower ramp drew steps)
    k = smoothstep(.35, .60, L) * (1 - smoothstep(.25, .50, s2)) * smoothstep(-.02, .10, r - np.maximum(g, b))
    tgt = b + .36 * (r - b)
    c[..., 1] = g + k * np.maximum(tgt - g, 0)
    return np.clip(c, 0, 1)


def main(src, dst):
    raw = open(src, "rb").read()
    n = raw[4]
    cube = np.frombuffer(raw[5:], np.uint8).reshape(n, n, n, 3).astype(np.float64) / 255
    data = np.clip(np.rint(almostdark(cube) * 255), 0, 255).astype(np.uint8)
    with open(dst, "wb") as f:
        f.write(raw[:5] + data.tobytes())
    step = max(int(np.abs(np.diff(data.astype(int), axis=a)).max()) for a in range(3))
    print(f"wrote {dst} (max grid step {step})")


def grade_built(cube):
    """The 0.73 grade on the look as built (uint8 cube, after tweaks.txt; called by assemble.py). The grade comes last,
    after the floor tweak, as the shipped 0.73 asset was made; run once only (a second pass grades it twice)."""
    out = np.clip(np.rint(grade(cube.astype(np.float64) / 255) * 255), 0, 255).astype(np.uint8)
    step = max(int(np.abs(np.diff(out.astype(int), axis=a)).max()) for a in range(3))
    print(f"almostdark: graded (max grid step {step})")
    return out


if __name__ == "__main__":
    if len(sys.argv) != 3:
        raise SystemExit(__doc__.split("\n\n")[1])
    main(*sys.argv[1:3])
