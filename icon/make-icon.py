"""Draws the Film Drawer icon (film rolls standing in an open drawer, one lifted). Part of Film Drawer (MIT licence).

Usage: python -I make-icon.py <launcher 96x96 png> [<large 240x240 png>]
"""
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

N, K = 240, 4                # laid out on a 240 grid, drawn at 4x; the launcher is 96x96 (as Sony's own icons)
Z = N * K
yy, xx = np.mgrid[:Z, :Z] / K

TEAL, AMBER, CORAL, CREAM = (64, 176, 166), (240, 168, 64), (224, 92, 64), (232, 224, 206)
CAP, CAP_LIGHT, INK = (52, 54, 62), (104, 107, 118), (10, 10, 13)
LIFTED = 2                   # the roll being picked


def shade(colour, f):
    return tuple(max(0, min(255, int(v * f))) for v in colour)


def background(top, bottom, vignette=0.35):
    t = (yy / N)[..., None]
    a = np.array(top) * (1 - t) + np.array(bottom) * t
    a = a * (1 - vignette * (np.hypot(xx - 120, yy - 120) / 170)[..., None] ** 2)
    return Image.fromarray(np.clip(a, 0, 255).astype(np.uint8), "RGB").convert("RGBA")


def mask(draw, blur=0):
    m = Image.new("L", (Z, Z), 0)
    draw(ImageDraw.Draw(m))
    return m.filter(ImageFilter.GaussianBlur(blur * K)) if blur else m


def fill(im, colour, draw, blur=0, alpha=255):
    m = mask(draw, blur)
    if alpha < 255:
        m = m.point(lambda v: v * alpha // 255)
    im.paste(Image.new("RGBA", im.size, tuple(colour) + (255,)), (0, 0), m)


def rounded(d, x0, y0, x1, y1, r):
    d.rounded_rectangle([x0 * K, y0 * K, x1 * K - 1, y1 * K - 1], r * K, fill=255)


def roll(im, cx, top, colour, w=32, h=104):
    x0, x1 = cx - w / 2, cx + w / 2
    fill(im, CAP_LIGHT, lambda d: rounded(d, cx - 5, top - 9, cx + 5, top + 3, 2))                  # spool end
    fill(im, shade(CAP_LIGHT, 0.75), lambda d: rounded(d, cx + 1, top - 9, cx + 5, top + 3, 2))
    fill(im, colour, lambda d: rounded(d, x0, top + 8, x1, top + h - 8, 2))
    fill(im, shade(colour, 0.80), lambda d: rounded(d, x1 - w * 0.26, top + 8, x1, top + h - 8, 2))  # shaded side
    fill(im, shade(colour, 1.14), lambda d: rounded(d, x0 + w * 0.12, top + 16, x0 + w * 0.21, top + h - 16, 1))
    fill(im, shade(colour, 0.62), lambda d: rounded(d, x0, top + 24, x1, top + 29, 0))               # label band
    for y in (top, top + h - 12):                                                                    # caps, lighter rim
        fill(im, CAP, lambda d, y=y: rounded(d, x0 - 2.5, y, x1 + 2.5, y + 12, 3))
        fill(im, CAP_LIGHT, lambda d, y=y: rounded(d, x0 - 2.5, y, x1 + 2.5, y + 2.5, 1))


def draw_icon():
    im = background((36, 37, 46), (20, 20, 26))
    fill(im, INK, lambda d: rounded(d, 30, 74, 210, 170, 12))                    # inside of the open drawer
    fill(im, (26, 26, 32), lambda d: rounded(d, 30, 74, 210, 84, 12))            # its back edge
    for i, (cx, colour) in enumerate(((66, TEAL), (102, AMBER), (138, CORAL), (174, CREAM))):
        roll(im, cx, 58 - (16 if i == LIFTED else 0), colour)
    fill(im, (0, 0, 0), lambda d: rounded(d, 22, 134, 218, 150, 4), blur=6, alpha=190)   # the front's shadow on the rolls
    fill(im, shade(CREAM, 0.78), lambda d: rounded(d, 22, 144, 218, 206, 13))    # drawer front: underside
    fill(im, CREAM, lambda d: rounded(d, 22, 142, 218, 200, 13))
    fill(im, shade(CREAM, 1.08), lambda d: rounded(d, 26, 144, 214, 149, 3))     # top bevel
    fill(im, shade(CREAM, 0.30), lambda d: rounded(d, 94, 163, 146, 179, 8))     # finger slot
    fill(im, shade(CREAM, 0.52), lambda d: rounded(d, 96, 172, 144, 179, 6))
    out = Image.new("RGBA", (Z, Z), (0, 0, 0, 0))
    out.paste(im, (0, 0), mask(lambda d: rounded(d, 6, 6, N - 6, N - 6, 44)))
    return out


if __name__ == "__main__":
    icon = draw_icon()
    icon.resize((96, 96), Image.LANCZOS).save(sys.argv[1], optimize=True)
    if len(sys.argv) > 2:
        icon.resize((240, 240), Image.LANCZOS).save(sys.argv[2], optimize=True)
