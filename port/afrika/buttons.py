#!/usr/bin/env python3
"""Draws the button pictures of our own for an Xbox controller and for the keyboard in the places Afrika keeps its own (16 cells of 32 x 32 in the
top left of data/lang/*/dds/help_button.dds): circle cross triangle square / up down left right / L1 L2 R1 R2 / select start.
    python3 buttons.py [preview.png]      -> buttons_art.h (DXT5 blocks, 128 x 128 each)"""
import math
import sys

import cairocffi as cairo
import numpy as np

S = 32
FONT = "DejaVu Sans"


def text(c, s, x, y, size, col=(1, 1, 1), bold=True):
    c.select_font_face(FONT, cairo.FONT_SLANT_NORMAL, cairo.FONT_WEIGHT_BOLD if bold else cairo.FONT_WEIGHT_NORMAL)
    c.set_font_size(size)
    bx, by, w, h, _, _ = c.text_extents(s)
    c.move_to(x - bx - w / 2, y - by - h / 2)
    c.set_source_rgb(*col)
    c.show_text(s)


def box(c, x, y, w, h, r):
    c.new_sub_path()
    c.arc(x + w - r, y + r, r, -math.pi / 2, 0); c.arc(x + w - r, y + h - r, r, 0, math.pi / 2)
    c.arc(x + r, y + h - r, r, math.pi / 2, math.pi); c.arc(x + r, y + r, r, math.pi, 1.5 * math.pi)
    c.close_path()


def shade(c, y0, y1, a=0.30, b=0.10):
    g = cairo.LinearGradient(0, y0, 0, y1); g.add_color_stop_rgb(0, a, a, a); g.add_color_stop_rgb(1, b, b, b)
    c.set_source(g)


def letter(c, x, y, s, col):
    c.new_path(); c.arc(x + 16, y + 16, 11.5, 0, 2 * math.pi); shade(c, y + 4, y + 28, .26, .06); c.fill_preserve()
    c.set_source_rgb(*[v * .75 for v in col]); c.set_line_width(1.4); c.stroke()
    text(c, s, x + 16, y + 16, 15, col)


def key(c, x, y, s, size=14, w=22):
    box(c, x + 16 - w / 2, y + 5, w, 22, 4); shade(c, y + 5, y + 27, .92, .70); c.fill_preserve()
    c.set_source_rgb(.18, .18, .18); c.set_line_width(1.4); c.stroke()
    if s: text(c, s, x + 16, y + 15.5, size, (.08, .08, .08))


def arrow(c, x, y, d, r, col):
    c.save(); c.translate(x, y); c.rotate({"u": 0, "r": math.pi / 2, "d": math.pi, "l": -math.pi / 2}[d])
    c.move_to(0, -r); c.line_to(r * .95, r * .7); c.line_to(-r * .95, r * .7); c.close_path(); c.set_source_rgb(*col); c.fill(); c.restore()


def shoulder(c, x, y, s):
    box(c, x + 4, y + 7, 24, 18, 5); shade(c, y + 7, y + 25, .42, .16); c.fill_preserve(); c.set_source_rgb(.62, .62, .62); c.set_line_width(1.1); c.stroke()
    text(c, s, x + 16, y + 16, 11.5)


def xbox(c):
    for i, (s, col) in enumerate((("B", (1, .36, .30)), ("A", (.45, .86, .30)), ("Y", (1, .80, .22)), ("X", (.36, .66, 1)))): letter(c, i * S, 0, s, col)
    for i, d in enumerate("udlr"):
        x, y = i * S + 16, S + 16
        c.set_source_rgb(.30, .30, .30); box(c, x - 4, y - 12, 8, 24, 2); c.fill(); box(c, x - 12, y - 4, 24, 8, 2); c.fill()
        dx, dy = {"u": (0, -8), "d": (0, 8), "l": (-8, 0), "r": (8, 0)}[d]
        c.set_source_rgb(1, .52, .10); box(c, x + dx - 4, y + dy - 4, 8, 8, 2); c.fill()
    for i, s in enumerate(("LB", "LT", "RB", "RT")): shoulder(c, i * S, 2 * S, s)
    for i in (0, 1):                                      # the two small round ones: two windows, three lines
        x, y = i * S + 16, 3 * S + 16
        c.new_path(); c.arc(x, y, 10.5, 0, 2 * math.pi); shade(c, y - 11, y + 11, .30, .08); c.fill_preserve(); c.set_source_rgb(.62, .62, .62); c.set_line_width(1.1); c.stroke()
        c.set_source_rgb(1, 1, 1); c.set_line_width(1.5)
        if i: [(c.move_to(x - 5, y + k), c.line_to(x + 5, y + k), c.stroke()) for k in (-4, 0, 4)]
        else: c.rectangle(x - 5, y - 5, 7, 6); c.stroke(); c.rectangle(x - 1.5, y - 1.5, 7, 6); c.set_source_rgb(.15, .15, .15); c.fill_preserve(); c.set_source_rgb(1, 1, 1); c.stroke()


def keyboard(c):                                          # as cellPad's keys: Z X S A, arrows, Q 1 W 2, Tab Enter
    for i, s in enumerate("XZSA"): key(c, i * S, 0, s)
    for i, d in enumerate("udlr"): key(c, i * S, S, ""); arrow(c, i * S + 16, S + 16, d, 6, (.08, .08, .08))
    for i, s in enumerate("Q1W2"): key(c, i * S, 2 * S, s)
    key(c, 0, 3 * S, "Tab", 11, 28); key(c, S, 3 * S, "", 11, 28)
    x, y = S + 16, 3 * S + 16                             # Enter: the bent arrow
    c.set_source_rgb(.08, .08, .08); c.set_line_width(2); c.move_to(x + 7, y - 6); c.line_to(x + 7, y + 1); c.line_to(x - 3, y + 1); c.stroke(); arrow(c, x - 5, y + 1, "l", 4.2, (.08, .08, .08))


def dxt5(a):
    """128 x 128 x 4 straight alpha -> blocks. The two ends of the widest line through each block's colours; alpha in 8 steps."""
    out = bytearray()
    pal = lambda c: np.array([(c >> 11 & 31) * 255 / 31, (c >> 5 & 63) * 255 / 63, (c & 31) * 255 / 31])
    q = lambda v: int(round(v[0] * 31 / 255)) << 11 | int(round(v[1] * 63 / 255)) << 5 | int(round(v[2] * 31 / 255))
    for y in range(0, 128, 4):
        for x in range(0, 128, 4):
            b = a[y:y + 4, x:x + 4].reshape(16, 4).astype(float); al, rgb = b[:, 3], b[:, :3]
            a0, a1 = int(al.max()), int(al.min())
            if a0 == a1: ai = [0] * 16
            else:
                lv = np.array([a0, a1] + [((7 - i) * a0 + i * a1) / 7 for i in range(1, 7)]); ai = [int(np.argmin(abs(lv - v))) for v in al]
            out += bytes((a0, a1)) + sum(v << 3 * i for i, v in enumerate(ai)).to_bytes(6, "little")
            use = rgb[al > 8] if (al > 8).any() else rgb
            m = use.mean(0); ax = np.linalg.svd(use - m, full_matrices=False)[2][0] if len(use) > 1 else np.array([1., 0, 0])
            t = (use - m) @ ax; c0, c1 = q(np.clip(m + ax * t.max(), 0, 255)), q(np.clip(m + ax * t.min(), 0, 255))
            if c0 < c1: c0, c1 = c1, c0
            p, r = pal(c0), pal(c1); lv = np.array([p, r, (2 * p + r) / 3, (p + 2 * r) / 3])
            ci = [0 if c0 == c1 else int(np.argmin(((lv - v) ** 2).sum(1))) for v in rgb]
            out += c0.to_bytes(2, "little") + c1.to_bytes(2, "little") + sum(v << 2 * i for i, v in enumerate(ci)).to_bytes(4, "little")
    return bytes(out)


def draw(f):
    s = cairo.ImageSurface(cairo.FORMAT_ARGB32, 128, 128); f(cairo.Context(s))
    a = np.frombuffer(s.get_data(), np.uint8).reshape(128, 128, 4)[:, :, [2, 1, 0, 3]].astype(float)
    k = a[:, :, 3:]; a[:, :, :3] = np.where(k > 0, a[:, :, :3] * 255 / np.maximum(k, 1), 0)
    a = np.clip(a, 0, 255)
    for _ in range(3):                                    # colour under the see-through edge, or the filter pulls black in
        e = a[:, :, 3] == 0; n = np.zeros((128, 128, 3)); w = np.zeros((128, 128, 1))
        for dy, dx in ((0, 1), (1, 0), (0, -1), (-1, 0)):
            r = np.roll(a, (dy, dx), (0, 1)); g = (r[:, :, 3:] > 0) | (r[:, :, :3].sum(2, keepdims=True) > 0); n += r[:, :, :3] * g; w += g
        a[:, :, :3] = np.where(e[:, :, None] & (w > 0) & (a[:, :, :3].sum(2, keepdims=True) == 0), n / np.maximum(w, 1), a[:, :, :3])
    return a.round().astype(np.uint8)


if __name__ == "__main__":
    A = [draw(xbox), draw(keyboard)]
    with open("buttons_art.h", "w") as h:
        h.write("// Made by buttons.py: our own pictures, DXT5, 128 x 128 (32 blocks a line).\n#pragma once\n#include <cstdint>\n")
        for n, a in zip(("kXbox", "kKeyboard"), A):
            d = np.frombuffer(dxt5(a), "<u8")
            h.write(f"static const std::uint64_t {n}[{len(d)}] = {{\n" + "\n".join(",".join("0x%X" % v for v in d[i:i + 12]) + "," for i in range(0, len(d), 12)) + "\n};\n")
    if len(sys.argv) > 1:
        from PIL import Image
        import io, struct
        s = Image.new("RGB", (1040, 520), (60, 60, 90))
        for i, a in enumerate(A):
            b = dxt5(a); dds = b"DDS " + struct.pack("<7I", 124, 0x81007, 128, 128, len(b), 0, 0) + bytes(44) + struct.pack("<2I4s5I", 32, 4, b"DXT5", 0, 0, 0, 0, 0) + struct.pack("<5I", 0x1000, 0, 0, 0, 0) + b
            im = Image.open(io.BytesIO(dds)).convert("RGBA").resize((512, 512), Image.BICUBIC); s.paste(im, (i * 520, 0), im)
        s.save(sys.argv[1])
