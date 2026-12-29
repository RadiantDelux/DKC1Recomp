#!/usr/bin/env python3
"""Build runner/dkc1_touch_art_data.h and runner/dkc1_touch_art_layout.h:
the SNES touch controls' pictures and their sizes.

The pieces are cut from PocketArch's SNES phone overlay (MIT, stunrelay,
third_party/touch-art/): the black cross, the grey well with the purple
X/Y/A/B buttons, the L and R tabs, and the SELECT, START and MENU buttons.
The overlay draws everything on a flat light grey body (217, 217, 217):

- body pixels connected to a piece's border become transparent;
- the soft drop shadow (lighter pixels connected to the body) becomes a
  translucent black shadow, so no grey halo shows over the game;
- the L/R tabs, cut square by the overlay's screen, get rounded corners;
- the SELECT/START/MENU labels turn white, to read over dark scenery.

The centre and radius of each face button are measured from its purple
disc and stored, as fractions of the well picture, for hit testing.

Everything is stored as PNG bytes; the runtime decodes them with stb_image.

Usage: build_touch_art.py DATA.h LAYOUT.h [--source PNG] [--dump DIR]
"""
import argparse
import io
import os

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SOURCE = os.path.join(ROOT, "third_party", "touch-art", "snes_phone_portrait_purple.png")
BODY = 217.0

# Boxes in the overlay (x0, y0, x1, y1), and how light a pixel may be and
# still be the piece rather than its shadow.
PIECES = [
    ("Dpad", (20, 1470, 476, 1918), 110),
    ("Buttons", (483, 1410, 1063, 1966), 190),
    ("L", (0, 1300, 326, 1393), 110),
    ("R", (754, 1300, 1080, 1393), 110),
    ("Select", (380, 1960, 520, 2085), 110),
    ("Start", (560, 1960, 695, 2085), 110),
    ("Menu", (15, 1960, 112, 2085), 110),
]
LABELLED = {"Select", "Start", "Menu"}
TABS = {"L", "R"}


def grow(seed, allowed):
    """Pixels of `allowed` connected to `seed` (repeated 3x3 dilation)."""
    allowed_img = np.asarray(Image.fromarray((allowed * 255).astype(np.uint8)))
    m = Image.fromarray((seed & allowed).astype(np.uint8) * 255)
    prev = None
    while True:
        g = np.asarray(m.filter(ImageFilter.MaxFilter(3))) & allowed_img
        if prev is not None and np.array_equal(g, prev):
            return g > 0
        prev = g
        m = Image.fromarray(g)


def cut(port, box, shadow_above):
    x0, y0, x1, y1 = box
    rgb = port[y0:y1, x0:x1]
    lum = rgb.mean(axis=2)
    near = np.abs(rgb - BODY).max(axis=2) <= 6
    edge = np.zeros_like(near)
    edge[0, :] = edge[-1, :] = True
    edge[:, 0] = edge[:, -1] = True
    body = grow(edge, near)
    shadow = grow(body, lum > shadow_above) & ~body
    a = np.ones(lum.shape)
    a[shadow] = np.clip((BODY - lum[shadow]) / BODY, 0.0, 1.0)
    a[body] = 0.0
    out = rgb.copy()
    out[shadow] = 0.0
    im = Image.fromarray(np.dstack([out, a * 255]).round().astype(np.uint8), "RGBA")
    return im.crop(im.getchannel("A").getbbox())


def rounded(im, r):
    k = 4
    m = Image.new("L", (im.width * k, im.height * k), 0)
    ImageDraw.Draw(m).rounded_rectangle([0, 0, m.width - 1, m.height - 1], r * k, fill=255)
    m = m.resize(im.size, Image.LANCZOS)
    im = im.copy()
    im.putalpha(Image.fromarray(np.minimum(np.asarray(im.getchannel("A")), np.asarray(m))))
    return im


def white_label(im):
    a = np.array(im).astype(np.float64)
    top = int(a.shape[0] * 0.66)
    lab = a[top:]
    dark = lab[..., :3].mean(axis=2) < 110
    lab[dark, :3] = 255
    a[top:] = lab
    return Image.fromarray(a.astype(np.uint8), "RGBA")


def face_buttons(im):
    """Centre and radius of the four purple discs, as fractions of the picture."""
    a = np.asarray(im).astype(np.int32)
    purple = (a[..., 2] > a[..., 0] + 40) & (a[..., 2] > a[..., 1] + 80) & (a[..., 3] > 200)
    labels = np.zeros(purple.shape, np.int32)
    blobs = []
    for y, x in zip(*np.nonzero(purple)):
        if labels[y, x]:
            continue
        seed = np.zeros_like(purple)
        seed[y, x] = True
        region = grow(seed, purple)
        labels[region] = len(blobs) + 1
        ys, xs = np.nonzero(region)
        blobs.append((xs.mean(), ys.mean(), np.sqrt(len(xs) / np.pi)))
    blobs = [b for b in blobs if b[2] > 20]
    if len(blobs) != 4:
        raise SystemExit(f"expected 4 face buttons, found {len(blobs)}")
    by_y = sorted(blobs, key=lambda b: b[1])
    top, bottom = by_y[0], by_y[-1]
    middle = sorted(by_y[1:3], key=lambda b: b[0])
    order = {"B": bottom, "Y": middle[0], "A": middle[1], "X": top}
    w, h = im.size
    return {k: (cx / w, cy / h, r / w) for k, (cx, cy, r) in order.items()}


def png_bytes(im):
    buf = io.BytesIO()
    im.save(buf, "PNG", optimize=True)
    return buf.getvalue()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("layout")
    ap.add_argument("--source", default=SOURCE)
    ap.add_argument("--dump", help="also write each piece here as PNG")
    args = ap.parse_args()
    port = np.asarray(Image.open(args.source).convert("RGB"), dtype=np.float64)
    pieces = []
    for name, box, shadow in PIECES:
        im = cut(port, box, shadow)
        if name in TABS:
            im = rounded(im, 36)
        if name in LABELLED:
            im = white_label(im)
        pieces.append((name, im))
    faces = face_buttons(dict(pieces)["Buttons"])
    lines = [
        "/* Generated by tools/build_touch_art.py; do not edit. */",
        "/* Pictures: cut from PocketArch's SNES phone overlay, (c) 2025 stunrelay,",
        " * MIT License (third_party/touch-art/LICENSE). */",
        "#pragma once",
        "",
        "enum { " + ", ".join(f"kTouchArt{n}" for n, _ in pieces) + ", kTouchArtCount };",
        "",
    ]
    for name, im in pieces:
        data = png_bytes(im)
        if args.dump:
            os.makedirs(args.dump, exist_ok=True)
            im.save(os.path.join(args.dump, name.lower() + ".png"))
        lines.append(f"static const unsigned char kTouchArt{name}Png[{len(data)}] = {{")
        for i in range(0, len(data), 16):
            lines.append("    " + ", ".join(f"0x{b:02x}" for b in data[i:i + 16]) + ",")
        lines.append("};")
    lines.append("")
    lines.append("static const struct { const unsigned char *png; unsigned size; }")
    lines.append("    kTouchArt[kTouchArtCount] = {")
    for name, im in pieces:
        lines.append(f"    {{kTouchArt{name}Png, sizeof kTouchArt{name}Png}},")
    lines.append("};")
    layout = [
        "/* Generated by tools/build_touch_art.py; do not edit. */",
        "#pragma once",
        "",
        "/* Picture sizes in pixels, in dkc1_touch.h's kDkc1TouchImage* order. */",
        "static const int kTouchArtSize[][2] = {",
    ]
    for name, im in pieces:
        layout.append(f"    {{{im.width}, {im.height}}}, /* {name} */")
    layout += [
        "};",
        "",
        "/* Face buttons in the Buttons picture: centre x, y (fractions of its",
        " * width and height) and radius (fraction of its width). */",
        "enum { kTouchFaceB, kTouchFaceY, kTouchFaceA, kTouchFaceX, kTouchFaceCount };",
        "static const float kTouchArtFace[kTouchFaceCount][3] = {",
    ]
    for k in "BYAX":
        cx, cy, r = faces[k]
        layout.append(f"    {{{cx:.4f}f, {cy:.4f}f, {r:.4f}f}}, /* {k} */")
    layout.append("};")
    with open(args.layout, "w", encoding="utf-8") as f:
        f.write("\n".join(layout) + "\n")
    with open(args.out, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")


if __name__ == "__main__":
    main()
