#!/usr/bin/env python3
"""Draws the PlayStation button icons (assets/icons/playstation.rgba).

Our own drawings, in the sizes of the game's Xbox icons in data/frontend/fecmn.tex; nothing is
taken from any game. The lettering is Barlow Condensed (assets/fonts, SIL OFL 1.1).

  tools/gen_button_icons.py [preview.png]

The file is the images one after the other, RGBA, 8 bits, straight alpha, in the order of ICONS.
src/button_icons.cpp embeds it and has the same list: change both together.
Needs PIL and numpy.
"""
import math
import os
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
FONT = os.path.join(ROOT, "assets/fonts/BarlowCondensed-SemiBold.ttf")
S = 1024  # everything is drawn at this size, in 0..1 coordinates, then scaled down

BLUE, RED, PINK, GREEN = (124, 160, 255), (255, 92, 96), (240, 130, 214), (64, 214, 170)
LIGHT = (226, 230, 238)


def mask(draw_it):
    m = Image.new("L", (S, S), 0)
    draw_it(ImageDraw.Draw(m))
    return m


def px(*v):
    return [x * S for x in v]


def gradient(top, bottom):
    t = np.linspace(0, 1, S)[:, None, None]
    a = np.array(top)[None, None] * (1 - t) + np.array(bottom)[None, None] * t
    return Image.fromarray(np.broadcast_to(a, (S, S, 3)).astype(np.uint8))


def paint(im, m, fill):
    im.paste(fill if isinstance(fill, Image.Image) else Image.new("RGB", (S, S), fill), (0, 0), m)


class Icon:
    """Colour and coverage, kept apart so the edges never pick up a fringe."""

    def __init__(self, back=(8, 9, 12)):
        self.rgb = Image.new("RGB", (S, S), back)
        self.a = Image.new("L", (S, S), 0)

    def add(self, m, fill, cover=True):
        paint(self.rgb, m, fill)
        if cover:
            self.a.paste(255, (0, 0), m)

    def shrunk(self, k):
        """Smaller, the way the controls page wants the controller: its d-pad, sticks and buttons end
        up under the icons the page puts there."""
        # Output (x, y) reads from: x about the middle, y about the d-pad (0.405 -> 0.394).
        m = (1 / k, 0, S * (0.5 - 0.5 / k), 0, 1 / k, S * (0.405 - 0.394 / k))
        self.rgb = self.rgb.transform((S, S), Image.AFFINE, m, Image.BICUBIC, fillcolor=self.rgb.getpixel((2, 2)))
        self.a = self.a.transform((S, S), Image.AFFINE, m, Image.BICUBIC)
        return self

    def scaled(self, size):
        rgb = self.rgb.resize((size, size), Image.LANCZOS)
        rgb.putalpha(self.a.resize((size, size), Image.LANCZOS))
        return rgb


def key(icon, shape, inset=0.045):
    """A dark key: black rim, grey body lit from above. shape(d, inset, fill) draws it."""
    icon.add(mask(lambda d: shape(d, 0)), (8, 9, 12))
    icon.add(mask(lambda d: shape(d, inset)), gradient((104, 109, 120), (30, 32, 38)))
    icon.add(mask(lambda d: shape(d, inset * 1.7)), gradient((66, 70, 79), (40, 42, 49)))


def text(icon, s, center, height, fill=LIGHT, rim=0.0, max_width=0.9):
    font = ImageFont.truetype(FONT, int(height * S * 1.4))
    width = font.getlength(s) / S
    if width > max_width:
        font = ImageFont.truetype(FONT, int(height * S * 1.4 * max_width / width))
    at = px(*center)
    if rim:
        icon.add(mask(lambda d: d.text(at, s, 255, font, "mm", stroke_width=int(rim * S))), (8, 9, 12))
    icon.add(mask(lambda d: d.text(at, s, 255, font, "mm", stroke_width=int(0.006 * S))), fill)


def ring(points, width):
    """A closed outline with sharp, mitred corners: outer polygon minus inner one."""
    cx = sum(p[0] for p in points) / len(points)
    cy = sum(p[1] for p in points) / len(points)
    apothem = min(
        abs((b[0] - a[0]) * (a[1] - cy) - (a[0] - cx) * (b[1] - a[1])) / math.dist(a, b)
        for a, b in zip(points, points[1:] + points[:1]))
    k = 1 - width / apothem

    def draw(d):
        d.polygon([(x * S, y * S) for x, y in points], 255)
        d.polygon([((cx + (x - cx) * k) * S, (cy + (y - cy) * k) * S) for x, y in points], 0)
    return draw


def symbol(which, scale=1.0, width=0.066):
    c, r = 0.5, 0.215 * scale
    w = width * scale
    if which == "cross":
        def draw(d):
            q, h = r * 0.95, w / 2 / math.sqrt(2)
            for s in (1, -1):
                d.polygon([(S * (c + x), S * (c + s * y)) for x, y in
                           ((-q - h, -q + h), (-q + h, -q - h), (q + h, q - h), (q - h, q + h))], 255)
        return draw, BLUE
    if which == "circle":
        return (lambda d: d.ellipse(px(c - r * 1.1, c - r * 1.1, c + r * 1.1, c + r * 1.1),
                                    outline=255, width=int(w * S))), RED
    if which == "square":
        q = r * 0.96
        return ring([(c - q, c - q), (c + q, c - q), (c + q, c + q), (c - q, c + q)], w), PINK
    q = r * 1.28
    return ring([(c, c - q * 1.02), (c + q * 0.9, c + q * 0.54), (c - q * 0.9, c + q * 0.54)], w), GREEN


def face(which):
    icon = Icon()
    disc = lambda r: mask(lambda d: d.ellipse(px(0.5 - r, 0.5 - r, 0.5 + r, 0.5 + r), 255))
    icon.add(disc(0.485), (8, 9, 12))
    icon.add(disc(0.435), gradient((88, 92, 102), (26, 28, 34)))
    icon.add(disc(0.405), gradient((52, 55, 63), (22, 23, 28)))
    # A soft light on the upper half.
    shine = mask(lambda d: d.ellipse(px(0.2, 0.115, 0.8, 0.47), 70)).filter(ImageFilter.GaussianBlur(S * 0.03))
    paint(icon.rgb, shine, (190, 196, 210))
    draw, color = symbol(which, 1.12, 0.082)
    glow = mask(draw).filter(ImageFilter.GaussianBlur(S * 0.022)).point(lambda v: v * 0.45)
    paint(icon.rgb, glow, color)
    icon.add(mask(draw), color)
    return icon


def shoulder(label):
    """L1 / R1: a flat bar. L2 / R2: a taller trigger, narrower at the top."""
    icon = Icon()
    if label[1] == "1":
        key(icon, lambda d, i: d.rounded_rectangle(px(0.02 + i, 0.24 + i, 0.98 - i, 0.76 - i),
                                                   S * max(0.12 - i, 0.02), 255), 0.05)
        text(icon, label, (0.5, 0.5), 0.36)
    else:
        def shape(d, i):
            r = max(0.13 - i, 0.02)
            corners = [(0.15 + r + i, 0.06 + r + i), (0.85 - r - i, 0.06 + r + i),
                       (0.96 - r - i, 0.94 - r - i), (0.04 + r + i, 0.94 - r - i)]
            d.polygon([(x * S, y * S) for x, y in corners], 255)
            for a, b in zip(corners, corners[1:] + corners[:1]):
                d.line([a[0] * S, a[1] * S, b[0] * S, b[1] * S], 255, int(2 * r * S))
            for x, y in corners:
                d.ellipse(px(x - r, y - r, x + r, y + r), 255)
        key(icon, shape, 0.05)
        text(icon, label, (0.5, 0.53), 0.42)
    return icon


def small_key(label, draw_mark):
    """Create / Options: a tall small key with its name above."""
    icon = Icon()
    text(icon, label, (0.5, 0.17), 0.2, rim=0.045, max_width=0.9)
    key(icon, lambda d, i: d.rounded_rectangle(px(0.2 + i, 0.37 + i, 0.8 - i, 0.97 - i),
                                               S * max(0.28 - i, 0.02), 255), 0.045)
    icon.add(mask(draw_mark), LIGHT)
    return icon


def create_mark(d):
    for x, y0, y1 in ((0.38, 0.6, 0.76), (0.5, 0.54, 0.76), (0.62, 0.6, 0.76)):
        d.rounded_rectangle(px(x - 0.024, y0, x + 0.024, y1), S * 0.02, 255)


def options_mark(d):
    for y in (0.58, 0.67, 0.76):
        d.rounded_rectangle(px(0.36, y - 0.022, 0.64, y + 0.022), S * 0.02, 255)


def dpad_arm(turn, cx=0.5, cy=0.5, k=1.0):
    def shape(d, i):
        w, tip, end = 0.155 - i, 0.045 + i * 1.35, 0.485 - i
        p = [(-w, -end), (w, -end), (w, -tip - w), (0, -tip), (-w, -tip - w)]
        c, s = math.cos(turn), math.sin(turn)
        d.polygon([((cx + k * (x * c - y * s)) * S, (cy + k * (x * s + y * c)) * S) for x, y in p], 255)
    return shape


def dpad():
    icon = Icon()
    for n in range(4):
        key(icon, dpad_arm(n * math.pi / 2), 0.035)
    return icon


def stick():
    icon = Icon()
    disc = lambda r: mask(lambda d: d.ellipse(px(0.5 - r, 0.5 - r, 0.5 + r, 0.5 + r), 255))
    icon.add(disc(0.49), (8, 9, 12))
    icon.add(disc(0.45), gradient((92, 96, 106), (30, 32, 38)))
    icon.add(disc(0.37), gradient((38, 40, 47), (64, 68, 77)))
    return icon


# The controller, seen from the front. The pause menu's controls page puts the button icons on
# top of it (positions: src/button_icons.cpp), so its own sticks and keys sit under them.
def body(d, grow=0.0, y=0.0):
    g = grow
    pts = [(0.235, 0.275), (0.335, 0.262), (0.665, 0.262), (0.765, 0.275), (0.85, 0.33), (0.90, 0.47),
           (0.945, 0.64), (0.94, 0.735), (0.885, 0.765), (0.825, 0.72), (0.735, 0.63), (0.66, 0.622),
           (0.34, 0.622), (0.265, 0.63), (0.175, 0.72), (0.115, 0.765), (0.06, 0.735), (0.055, 0.64),
           (0.10, 0.47), (0.15, 0.33)]
    # Closed Catmull-Rom curve through the points.
    n, out = len(pts), []
    for k in range(n):
        a, b, c, e = (pts[(k + j) % n] for j in (-1, 0, 1, 2))
        for t in np.linspace(0, 1, 24, endpoint=False):
            out.append([0.5 * (2 * b[q] + (c[q] - a[q]) * t + (2 * a[q] - 5 * b[q] + 4 * c[q] - e[q]) * t * t
                               + (3 * b[q] - a[q] - 3 * c[q] + e[q]) * t ** 3) for q in (0, 1)])
    p = [(x * S, (v + y) * S) for x, v in out]
    d.polygon(p, 255)
    if g:
        d.line(p + p[:2], 255, int(2 * g * S), "curve")


def controller():
    icon = Icon((30, 32, 38))
    for x in (0.235, 0.765):  # shoulders behind the body
        icon.add(mask(lambda d: d.rounded_rectangle(px(x - 0.075, 0.225, x + 0.075, 0.33), S * 0.03, 255)),
                 (20, 21, 26))
    icon.add(mask(lambda d: body(d, 0.008)), (10, 11, 14))
    icon.add(mask(lambda d: body(d)), gradient((246, 247, 250), (176, 181, 192)))
    # The dark middle: a band under the touchpad down between the grips.
    band = mask(lambda d: d.polygon([(x * S, y * S) for x, y in (
        (0.335, 0.44), (0.665, 0.44), (0.735, 0.51), (0.71, 0.65), (0.29, 0.65), (0.265, 0.51))], 255))
    inside = mask(lambda d: body(d))
    icon.add(Image.fromarray(np.minimum(np.asarray(band), np.asarray(inside))), gradient((44, 47, 54), (28, 30, 36)))
    icon.add(mask(lambda d: d.rounded_rectangle(px(0.36, 0.272, 0.64, 0.435), S * 0.025, 255)), (150, 155, 167))
    icon.add(mask(lambda d: d.rounded_rectangle(px(0.365, 0.274, 0.635, 0.429), S * 0.022, 255)),
             gradient((252, 253, 255), (214, 218, 226)))
    for x in (0.325, 0.675):
        icon.add(mask(lambda d: d.rounded_rectangle(px(x - 0.009, 0.30, x + 0.009, 0.345), S * 0.009, 255)),
                 (70, 74, 84))
    for x in (0.370, 0.620):
        for r, c in ((0.066, (12, 13, 16)), (0.058, (84, 88, 98)), (0.046, (44, 47, 54))):
            icon.add(mask(lambda d: d.ellipse(px(x - r, 0.562 - r, x + r, 0.562 + r), 255)), c)
    for n in range(4):
        icon.add(mask(lambda d: dpad_arm(n * math.pi / 2, 0.252, 0.405, 0.135)(d, 0)), (52, 55, 63))
    for (dx, dy), which in (((0, 1), "cross"), ((1, 0), "circle"), ((-1, 0), "square"), ((0, -1), "triangle")):
        x, y, r = 0.760 + dx * 0.062, 0.411 + dy * 0.066, 0.028
        icon.add(mask(lambda d: d.ellipse(px(x - r, y - r, x + r, y + r), 255)), (52, 55, 63))
        small = mask(symbol(which, 1.3, 0.1)[0]).resize((int(2 * r * S),) * 2, Image.LANCZOS)
        at = Image.new("L", (S, S), 0)
        at.paste(small, (int((x - r) * S), int((y - r) * S)))
        icon.add(at, symbol(which)[1])
    return icon


def silhouette(kind):
    """The player markers of the team screens: white for tinting, or an outline (1 empty, 2 dimmed)."""
    icon = Icon((255, 255, 255) if kind == "high" else (190, 195, 204))
    y = 0.0
    if kind == "high":
        icon.a = mask(lambda d: body(d, 0.022, y)).filter(ImageFilter.GaussianBlur(S * 0.008))
        return icon
    outer = np.asarray(mask(lambda d: body(d, 0.020, y))).astype(int)
    inner = np.asarray(mask(lambda d: body(d, 0.0, y))).astype(int)
    line = np.clip(outer - inner, 0, 255)
    fill = inner // 255 * (0 if kind == "out1" else 130)
    icon.a = Image.fromarray(np.clip(line * 0.95 + fill, 0, 255).astype(np.uint8))
    if kind == "out2":
        rgb = np.where(inner[:, :, None] > 127, 70, 190).astype(np.uint8)
        icon.rgb = Image.fromarray(np.repeat(rgb, 3, axis=2))
    return icon


A, B, X, Y = (lambda: face("cross")), (lambda: face("circle")), (lambda: face("square")), (lambda: face("triangle"))
PAD = 0.78
ICONS = [  # texture in fecmn.tex, size, drawing. LT is L2: the button under the finger, not the PS3 game's L1
    ("a_button", 32, A), ("b_button", 32, B), ("x_button", 32, X), ("y_button", 32, Y),
    ("LBbutton", 32, lambda: shoulder("L1")), ("RBbutton", 32, lambda: shoulder("R1")),
    ("LTbutton", 32, lambda: shoulder("L2")), ("RTbutton", 32, lambda: shoulder("R2")),
    ("a_button_ig", 64, A), ("b_button_ig", 64, B), ("x_button_ig", 64, X), ("y_button_ig", 64, Y),
    ("LBbutton_ig", 64, lambda: shoulder("L1")), ("RBbutton_ig", 64, lambda: shoulder("R1")),
    ("LTbutton_ig", 64, lambda: shoulder("L2")), ("RTbutton_ig", 64, lambda: shoulder("R2")),
    ("butback", 64, lambda: small_key("CREATE", create_mark)),
    ("butstart", 64, lambda: small_key("OPTIONS", options_mark)),
    ("dpad", 64, dpad), ("analog", 64, stick),
    ("controller", 256, lambda: controller().shrunk(PAD)),
    ("controllerhigh", 128, lambda: silhouette("high").shrunk(PAD)),
    ("controllerout1", 128, lambda: silhouette("out1").shrunk(PAD)),
    ("controllerout2", 128, lambda: silhouette("out2").shrunk(PAD)),
]


def main():
    images = [(name, make().scaled(size)) for name, size, make in ICONS]
    path = os.path.join(ROOT, "assets/icons/playstation.rgba")
    with open(path, "wb") as f:
        for _, im in images:
            f.write(im.tobytes())
    print(path, os.path.getsize(path), "bytes")
    if len(sys.argv) > 1:
        sheet = Image.new("RGB", (8 * 160, 3 * 160), (70, 90, 70))
        for i, (name, im) in enumerate(images):
            big = im.resize((144, 144), Image.BICUBIC)
            sheet.paste(big, (i % 8 * 160 + 8, i // 8 * 160 + 14), big)
            ImageDraw.Draw(sheet).text((i % 8 * 160 + 8, i // 8 * 160), name, "white")
        sheet.save(sys.argv[1])


if __name__ == "__main__":
    main()
