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


def grade(c, src=None):
    """0.73: the graded-for-film step (see the top). c: RGB 0..1, the look before it; src: the camera colours (the LUT's
    input grid, RGB 0..1), used by the violet guard (0.98) to tell a dusk cast from a real purple."""
    L = (c @ W)[..., None]
    # 0.74: the shadows fall off into black; the subject keeps its light. A toe from the floor (fl) to k: slope s0 at
    # the floor rising to 1 at k (cubic Hermite), nothing above k. Camera grey 16 / 32 / 48 / 64 / 96 -> 14 / 23 / 39 /
    # 59 / 104 (0.72 19 / 35 / 51 / 69 / 105). 0.73 pulled the low mids down instead, most at L ~0.2 and still -7 at
    # camera grey 96, and eased it near the floor: "the darkness is a little linear ... digital you see down dark
    # tunnels as grey ... but a dark image doesn't preserve enough of the core subject" (the user).
    fl, k, s0 = .05, .45, .15
    u = np.clip((L - fl) / (k - fl), 0, 1)
    h = s0 * u + (2 - 2 * s0) * u ** 2 + (s0 - 1) * u ** 3
    toe = np.where(L < fl, L, np.where(L < k, fl + (k - fl) * h, L))
    # "it seems to be reducing the pop" (the user, of the toe alone): the surroundings of a lit subject (camera grey
    # 48-80) came back up, so the subject stood out less, and the falling shadows lost their colour. So the darker of
    # the toe and 0.73's low-mid pull, the pull eased off from L 0.30 to 0.42 (camera grey ~80-100: faces keep their
    # light): grey 16 / 32 / 48 / 64 / 80 / 96 -> 14 / 23 / 38 / 56 / 79 / 103; and the colour kept as they fall
    # (chroma by the square root of the darkening, not all of it).
    x = np.clip((L - fl) / (1 - fl), 0, 1)
    pull = L - .82 * x * (1 - x) ** 5 * smoothstep(.04, .17, L) * (1 - smoothstep(.30, .42, L))
    L2 = np.minimum(toe, pull)
    f = np.where(L > 1e-4, L2 / np.maximum(L, 1e-4), 1)
    c = np.clip(L2 + (c - L) * np.sqrt(f), 0, 1)
    L = (c @ W)[..., None]
    mx, mn = c.max(-1), c.min(-1)
    d = np.maximum(mx - mn, 1e-6)
    r, g, b = c[..., 0], c[..., 1], c[..., 2]
    h = np.where(mx == r, ((g - b) / d) % 6, np.where(mx == g, (b - r) / d + 2, (r - g) / d + 4)) * 60
    sat = ((mx - mn) / np.maximum(mx, 1e-3))[..., None]
    # orange to gold. Skin (hue ~6-34, most below 30) overlaps lamplit stone (~25-45): the boost starts higher, and
    # the shift toward gold only from 30 (on skin it read yellow: daylight skin hue 26 -> 34, the user)
    warm = (smoothstep(20, 38, h) * (1 - smoothstep(55, 88, h)))[..., None]
    # 0.85: the shift toward gold (G up, B down) ran on to hue 88, so already-yellow light (a yellow sign, a sodium-lit
    # road, hue ~50-60) was pushed on toward lime/olive (review: "leans olive or lime instead of amber"). Now it
    # stops at amber: full to 44, none from 54.
    gold = (smoothstep(26, 34, h) * (1 - smoothstep(38, 46, h)))[..., None]
    # very saturated oranges (sodium-lit branches) toward amber as well, so the night set sits together (review:
    # the bird table "near-orange ... at the edge of the range"); skin is never this saturated, tail lights are redder
    gold = np.maximum(gold, (smoothstep(.45, .75, sat[..., 0]) * smoothstep(12, 24, h) * (1 - smoothstep(38, 46, h)))[..., None])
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
    # 0.74: portraits "don't look cinematic as such, the night scenes fare better" (the user). By day the look ran
    # nearly straight up to white (hard, blown backgrounds) with bright, saturated skin, like a camera's vivid mode.
    # Bright skin (hue ~0-40, not near-white nor strongly coloured, L 0.40-0.60 up): 6% denser, 15% less chroma.
    # Night lamplit stone is darker than this and barely moves.
    c = np.clip(c, 0, 1)
    r, g, b = c[..., 0], c[..., 1], c[..., 2]
    mx, mn = c.max(-1), c.min(-1)
    d = np.maximum(mx - mn, 1e-6)
    h = np.where(mx == r, ((g - b) / d) % 6, np.where(mx == g, (b - r) / d + 2, (r - g) / d + 4)) * 60
    h = np.where(h > 180, h - 360, h)
    s2 = (mx - mn) / np.maximum(mx, 1e-3)
    L = (c @ W)[..., None]
    sk = (smoothstep(-15, 0, h) * (1 - smoothstep(38, 55, h)) * smoothstep(.08, .18, s2) * (1 - smoothstep(.55, .80, s2))
          * smoothstep(.40, .60, L[..., 0]))[..., None]
    c = (L + (c - L) * (1 - .15 * sk)) * (1 - .06 * sk)
    # A print's shoulder: from L 0.70 (camera grey ~180) the tones roll off, white to ~240 instead of 251, colour with
    # them, so skies and sunlit skin no longer run hard into white.
    L = (c @ W)[..., None]
    s, a = .70, .20
    t = np.clip((L - s) / (1 - s), 0, 1)
    L2 = np.where(L > s, s + (1 - s) * t * (1 - a * t), L)
    c = c * np.where(L > 1e-4, L2 / np.maximum(L, 1e-4), 1)
    # 0.85: amber, not olive. The base look (warm blue cut) and the richer lamplight carried sodium-lit roads and warm
    # walls from hue ~41 (camera) to ~48 at saturation 0.7: a dark, dense yellow reads olive or lime (review: crosswalk
    # road, shower wall, lit windows; Portra and 500T hold ~40). Dark-to-mid saturated yellows (hue 42-62, L below
    # ~0.6) turn back toward hue 40 by pulling green down; bright yellows (a lit sign) keep their hue.
    c = np.clip(c, 0, 1)
    r, g, b = c[..., 0], c[..., 1], c[..., 2]
    mx, mn = c.max(-1), c.min(-1)
    d = np.maximum(mx - mn, 1e-6)
    h = np.where(mx == r, ((g - b) / d) % 6, np.where(mx == g, (b - r) / d + 2, (r - g) / d + 4)) * 60
    s2 = (mx - mn) / np.maximum(mx, 1e-3)
    L = c @ W
    amb = (smoothstep(40, 46, h) * (1 - smoothstep(58, 66, h)) * smoothstep(.25, .45, s2)
           * (1 - smoothstep(.50, .70, L)) * (mx == r))
    g_t = b + (40 / 60) * (r - b)                                          # the green that gives hue 40
    c[..., 1] = g - AMBER * amb * np.maximum(g - g_t, 0)
    # 0.85: the cinema split (the user, from a colourist's walkthrough: "cooler and greener shadows ... makes the skin
    # tone stand out"; the look "has Almost Dark vibes"). A faint teal-green in the LOW MIDS of neutral and cool tones
    # (L ~0.06-0.35, peak ~0.15), nothing at black (night blacks stay neutral: review) and nothing on warm colours (skin,
    # lamplight, wood keep their amber, and stand out against it).
    c = np.clip(c, 0, 1)
    r, g, b = c[..., 0], c[..., 1], c[..., 2]
    mx, mn = c.max(-1), c.min(-1)
    d = np.maximum(mx - mn, 1e-6)
    h = np.where(mx == r, ((g - b) / d) % 6, np.where(mx == g, (b - r) / d + 2, (r - g) / d + 4)) * 60
    s2 = (mx - mn) / np.maximum(mx, 1e-3)
    L = c @ W
    # 0.98: dusk stone went purple (review of the engine house at last light: "the violet has spread into the stonework
    # and the spoil heap ... keep the lavender in the sky, pull the magenta out of the midtones"). The camera already
    # records dusk stone a little violet (Lab hue ~298); the darkening keeps its colour (chroma by the square root) and
    # the split below adds blue, so it read stronger (chroma 10.9 -> 14.7). Pale-to-moderate blue-violets (hue ~240-320)
    # in the dark and mid tones lose part of their colour first. Not pure blues (night skies ~215-232), not strong
    # violets (purple lights), not bright tones (the lavender sky). Judged on the CAMERA's colour (src): the grade has
    # already strengthened the cast by here, into the range of real purples. A dusk cast on stone comes in at
    # saturation 0.18-0.30; real purple things (a painted wall, fabric) at 0.28-0.56 and keep their colour (test set).
    s_in = s2
    if src is not None:
        smx, smn = src.max(-1), src.min(-1)
        s_in = (smx - smn) / np.maximum(smx, 1e-3)
    vio = (smoothstep(232, 250, h) * (1 - smoothstep(320, 340, h)) * (1 - smoothstep(.22, .32, s_in))
           * smoothstep(.02, .08, L) * (1 - smoothstep(.30, .45, L)))
    Lv = L[..., None]
    c = Lv + (c - Lv) * (1 - VIOLET * vio)[..., None]
    r, g, b = c[..., 0], c[..., 1], c[..., 2]
    hh = np.where(h > 180, h - 360, h)                                     # reds either side of 0
    warmish = smoothstep(.06, .20, s2) * smoothstep(-35, -15, hh) * (1 - smoothstep(65, 85, hh))
    band = smoothstep(.03, .12, L) * (1 - smoothstep(.20, .38, L))
    c = c + (band * (1 - warmish))[..., None] * SPLIT
    return np.clip(c, 0, 1)


AMBER = 0.7                             # how far dark yellows turn back to amber
SPLIT = np.array([-.014, .004, .012])   # teal-green in the low mids (x255: R -3.6, G +1, B +3)
VIOLET = 1.0                            # how much colour dark-to-mid blue-violets lose (0.98)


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
    n = cube.shape[0]
    g = np.linspace(0, 1, n)
    b_, g_, r_ = np.meshgrid(g, g, g, indexing="ij")                 # the cube is indexed [b][g][r] (assemble.py)
    src = np.stack([r_, g_, b_], -1)
    out = np.clip(np.rint(grade(cube.astype(np.float64) / 255, src) * 255), 0, 255).astype(np.uint8)
    step = max(int(np.abs(np.diff(out.astype(int), axis=a)).max()) for a in range(3))
    print(f"almostdark: graded (max grid step {step})")
    return out


if __name__ == "__main__":
    if len(sys.argv) != 3:
        raise SystemExit(__doc__.split("\n\n")[1])
    main(*sys.argv[1:3])
