"""Colour Ortho: orthochromatic tones on colour film. Part of Film Drawer.

Usage: python -I colourortho.py <out-cand/ortho25.lut> <tweaks.txt> <out-original/colourortho.lut>

Derived from Rollei Ortho 25 (RawTherapee Film Simulation Collection, CC BY-SA 4.0), so shared under CC BY-SA 4.0
like that look, not the app's MIT licence. An impression of a recent way of shooting period horror: colour 35 mm
given an orthochromatic treatment in the grade, with black-and-white grain on top. As its cinematographer describes
it: the green-to-blue spectrum emphasized, reds and oranges recorded darker, red-heavy skin coming out saturated and
rough, blue eyes pale; inky shadows; "a color movie, technically". Not an emulation of any film stock.

  - lightness: Rollei Ortho 25 as the app ships it (its tweaks.txt entry: the long highlight roll-off, orange_dark),
    so reds, skin, brick and sodium lamps go dark and skies go pale, exactly as on the black-and-white look;
  - inky shadows: the lower half of the range pressed down (at most ~35% near black), meeting the ortho curve by mid grey;
  - muted whites: the upper half eased down so white is 225, not 255 (the film's own whites stay dim);
  - colour: a fraction of the photo's own colour put back at that lightness, hue kept, chroma scaled with the
    lightness (a darkened red stays a dark, dull red instead of glowing) but never raised with it, under a soft ceiling
    (first try: blue stage light, made bright by ortho, kept lavender colour); warm hues keep a little more, which is
    what makes ruddy skin look rough rather than grey. Luminance is unchanged by the colour (chroma has zero luma);
  - a faint cool green-grey cast in the mids, as in the film's official stills (measured on five; one behind-the-scenes
    photo left out). Its firelit scenes are amber-sepia: a whole-frame cast from the light that one look can't tell
    from a warm subject in daylight, so the look stays neutral there.
"""
import importlib.util
import sys
from pathlib import Path

import numpy as np

W = np.array([.2126, .7152, .0722], np.float32)
CHROMA = 0.20          # share of the photo's own colour kept
CHROMA_WARM = 0.24     # for warm hues (red to amber: skin, lips, brick, firelight)
INK = 0.35             # shadow press near black
WHITE = 0.88           # muted white point (225): the film's whites stay dim (official stills: brightest 1% at 45-175)
WHITE_FROM = 0.5       # where the roll-off toward it starts
# warm light (the film's firelit scenes stay readable, near-neutral or amber; ortho alone turned an orange-lit frame black):
LIT_FLOOR = 0.5        # bright strong orange keeps at least half its brightness
LIT_CHROMA = 0.45      # and more of its colour (amber, not grey)
LIT_CMAX = 0.16
CMAX = 0.09            # soft ceiling on the colour any tone keeps (0..1 of full scale per channel)
# the film's own faint cool green-grey in mid and light tones (official stills, daylight and interior: mid-tone colour
# spread 6-9 of 255, red ~ -2..-6 and green ~ +1..+2 against luma); zero luma, so lightness is not changed
CAST = np.array([-4.0, (4.0 * .2126 + 1.0 * .0722) / .7152, -1.0], np.float32) / 255


def assemble_module():
    spec = importlib.util.spec_from_file_location("assemble", Path(__file__).with_name("assemble.py"))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def colour_ortho(ortho):
    """ortho: uint8 (n, n, n, 3) cube indexed [b, g, r], every entry neutral. Returns the colour look's cube."""
    n = ortho.shape[0]
    g = np.linspace(0, 1, n, dtype=np.float32)
    b, gg, r = np.meshgrid(g, g, g, indexing="ij")
    c = np.stack([r, gg, b], -1)                                   # the input colour at each grid point
    Y = ortho[..., 1].astype(np.float32) / 255                      # ortho lightness
    Y = Y - INK * Y * np.clip(1 - 2 * Y, 0, 1) ** 2                 # inky lows, slope >= 1 - INK, joins by 0.5
    t = np.clip((Y - WHITE_FROM) / (1 - WHITE_FROM), 0, 1)
    Y = Y - (1 - WHITE) * t * t * (3 - 2 * t)                       # muted whites: 1 -> WHITE, slope >= 0.64, mids unchanged
    L = c @ W
    mx, mn = c.max(-1), c.min(-1)
    d = np.maximum(mx - mn, 1e-6)
    h = np.where(mx == r, ((gg - b) / d) % 6, np.where(mx == gg, (b - r) / d + 2, (r - gg) / d + 4)) * 60
    warm = np.where(h > 180, np.clip((h - 330) / 30, 0, 1), np.clip((60 - h) / 20, 0, 1))
    sat = (mx - mn) / np.maximum(mx, 1e-6)
    ss = lambda x, a, b_: np.clip((x - a) / (b_ - a), 0, 1) ** 2 * (3 - 2 * np.clip((x - a) / (b_ - a), 0, 1))
    # warm light: bright, strongly orange-to-amber colour (firelight, tungsten, sodium; hue ~15-55, not red lips or brick)
    lit = np.clip((h - 10) / 10, 0, 1) * np.clip((60 - h) / 10, 0, 1) * (h < 180) * ss(sat, 0.45, 0.85) * ss(mx, 0.45, 0.9)
    Y = Y + lit * np.maximum(LIT_FLOOR * L - Y, 0)                  # ... keeps at least LIT_FLOOR of its brightness
    k = CHROMA + (CHROMA_WARM - CHROMA) * warm + (LIT_CHROMA - CHROMA_WARM) * lit
    ratio = np.clip(Y / np.maximum(L, 1e-3), 0, 1)                 # chroma follows the new lightness, never grows with it
    C = (k * ratio)[..., None] * (c - L[..., None])
    m = np.abs(C).max(-1, keepdims=True)                            # soft ceiling: blue and violet light, which ortho makes
    cm = (CMAX + (LIT_CMAX - CMAX) * lit)[..., None]                # bright, stays a tint instead of glowing lavender
    C = C * (cm * np.tanh(m / cm) / np.maximum(m, 1e-6))
    out = Y[..., None] + C + CAST * (4 * Y * (1 - Y))[..., None]  # cast: full at mid grey, none at black or white
    return np.clip(np.rint(out * 255), 0, 255).astype(np.uint8)


def main(src, tweaks, dst):
    raw = Path(src).read_bytes()
    n = raw[4]
    A = assemble_module()
    cube = np.frombuffer(raw[5:], np.uint8).reshape(n, n, n, 3)
    cube = A.apply_tweaks(cube, A.read_tweaks(tweaks)["ortho25"])   # Rollei Ortho 25 as shipped
    out = colour_ortho(cube)
    Path(dst).parent.mkdir(parents=True, exist_ok=True)
    Path(dst).write_bytes(raw[:5] + out.tobytes())
    print(f"colourortho: {dst} (from {Path(src).name} + its tweaks)")


if __name__ == "__main__":
    main(*sys.argv[1:4])
