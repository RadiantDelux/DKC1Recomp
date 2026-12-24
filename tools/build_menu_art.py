#!/usr/bin/env python3
"""Build runner/dkc1_menu_art_data.h: the free menu art used without DK64.

The start menu and menu headings use Donkey Kong 64's font and textures when
the user's own DK64 ROM is found. Without it they use this free set, made to
match: a 16-bit glyph strip (RGBA5551 colours, 1-bit alpha, no smoothing,
24 pixels tall like DK64's strips) and, when given, free wood textures.

- Font: drawn from Freckle Face (Astigmatic, SIL OFL 1.1, Reserved Font
  Name "Freckle Face", third_party/fonts/freckle-face/). The baked strip is
  a Modified Version under the OFL and is called the "Slamma menu font".
  Each letter gets DK64's orange-yellow-lime gradient and a 2-pixel dark
  outline.
- Textures (optional): any PNG given with --texture NAME=PATH is resized,
  quantised to RGBA5551 and stored. Only use art whose licence allows it
  (CC0 or similar) and record its source in docs/DK64_MENUS.md. Names the
  runtime knows: Wood (backdrop), Plank (panel tile). An arrow pointer is
  always drawn.

Everything is stored as PNG bytes; the runtime decodes them with stb_image.

Usage: build_menu_art.py OUT.h [--font TTF] [--texture NAME=PATH:WxH[:opts]]...
(no --texture: the CC0 set in third_party/menu-art/)
"""
import argparse
import io
import math
import os
import sys

from PIL import Image, ImageDraw, ImageFilter, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_FONT = os.path.join(ROOT, "third_party", "fonts", "freckle-face",
                            "FreckleFace-Regular.ttf")
ART = os.path.join(ROOT, "third_party", "menu-art")
DEFAULT_TEXTURES = [  # CC0, see third_party/menu-art/README.md
    "Wood=" + os.path.join(ART, "Planks019_1K-JPG_Color.jpg")
    + ":320x240:rot:zoom=0.55:gain=1.3:tint=1.35,0.95,0.55:straps=4",
    "Plank=" + os.path.join(ART, "WoodFloor043_1K-JPG_Color.jpg")
    + ":32x64:rot:zoom=0.2:gain=1.4:tint=1.2,1.0,0.7",
]
CHARS = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789,.:!-'?%&/()+"
TEX = 24        # strip height, as DK64's font strips
CAP = 18        # capital height inside the strip
OUTLINE = 2
GAP = 2         # transparent columns between glyphs in the strip
# DK64's title colours, top to bottom (sampled from the DK64 menu font).
STOPS = [(0.0, (232, 110, 10)), (0.14, (255, 238, 0)), (0.45, (255, 255, 24)),
         (0.62, (180, 255, 0)), (0.82, (124, 236, 0)), (1.0, (100, 190, 0))]
OUTLINE_RGB = (48, 22, 8)


def rgb555(c):
    """Quantise to 5 bits a channel and expand back, as RGBA5551 shows it."""
    return tuple(((v >> 3) << 3) | (v >> 5) for v in c)


def gradient(t):
    t = min(1.0, max(0.0, t))
    for (a, ca), (b, cb) in zip(STOPS, STOPS[1:]):
        if t <= b:
            u = (t - a) / (b - a)
            return tuple(int(ca[k] + (cb[k] - ca[k]) * u) for k in range(3))
    return STOPS[-1][1]


def bake_font(path):
    probe = ImageFont.truetype(path, 100)
    box = probe.getbbox("H")
    font = ImageFont.truetype(path, round(100 * CAP / (box[3] - box[1])))
    cap_top = font.getbbox("H")[1]
    top = (TEX - CAP) // 2
    glyphs, x = [], 0
    for ch in CHARS:
        bb = font.getbbox(ch)
        w = bb[2] - bb[0] + 2 * OUTLINE
        mask = Image.new("L", (w, TEX), 0)
        ImageDraw.Draw(mask).text((OUTLINE - bb[0], top - cap_top), ch,
                                  font=font, fill=255)
        mask = mask.point(lambda v: 255 if v >= 128 else 0)  # 1-bit alpha
        glyphs.append((ch, x, w, mask))
        x += w + GAP
    strip = Image.new("RGBA", (x, TEX), (0, 0, 0, 0))
    px = strip.load()
    for ch, gx, w, mask in glyphs:
        ring = mask.filter(ImageFilter.MaxFilter(2 * OUTLINE + 1))
        mp, rp = mask.load(), ring.load()
        for yy in range(TEX):
            fill = rgb555(gradient((yy - top) / CAP)) + (255,)
            for xx in range(w):
                if mp[xx, yy]:
                    px[gx + xx, yy] = fill
                elif rp[xx, yy]:
                    px[gx + xx, yy] = rgb555(OUTLINE_RGB) + (255,)
    return strip, [(ch, gx, w) for ch, gx, w, _ in glyphs]


def bake_arrow():
    """A 32x16 pointer pointing left (the menu mirrors it), in the font's
    gradient and outline, like DK64's menu arrow."""
    w, h = 32, 16
    mask = Image.new("L", (w, h), 0)
    ImageDraw.Draw(mask).polygon(
        [(3, 8), (14, 2), (14, 5), (28, 5), (28, 11), (14, 11), (14, 14)],
        fill=255)
    ring = mask.filter(ImageFilter.MaxFilter(3))
    out = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    px, mp, rp = out.load(), mask.load(), ring.load()
    for y in range(h):
        fill = rgb555(gradient((y - 2) / 12)) + (255,)
        for x in range(w):
            if mp[x, y]:
                px[x, y] = fill
            elif rp[x, y]:
                px[x, y] = rgb555(OUTLINE_RGB) + (255,)
    return out


def draw_straps(img, count):
    """Horizontal metal straps with rivets across the planks (our own
    drawing): a grey-green band with a light top edge and a dark bottom."""
    w, h = img.size
    d = ImageDraw.Draw(img)
    band = max(6, h // 14)
    for i in range(count):
        y0 = (h * (2 * i + 1)) // (2 * count) - band // 2
        for y in range(band):
            t = y / (band - 1)
            shade = 1.0 - 0.45 * t if y else 1.25
            c = tuple(min(255, int(v * shade)) for v in (168, 200, 170))
            d.line([(0, y0 + y), (w, y0 + y)], fill=c)
        d.line([(0, y0 + band), (w, y0 + band)], fill=(30, 26, 20))
        d.line([(0, y0 + band + 1), (w, y0 + band + 1)], fill=(60, 40, 24))
        for x in range(band, w, 4 * band):
            cy = y0 + band // 2
            d.ellipse([x - 2, cy - 2, x + 2, cy + 2], fill=(90, 96, 92))
            d.point([(x - 1, cy - 1)], fill=(220, 228, 220))


def bake_texture(spec):
    """NAME=PATH:WxH[:rot][:zoom=F][:gain=G][:tint=R,G,B][:straps=N].
    rot turns the source a quarter (planks upright); zoom keeps that fraction
    of the source before scaling, so planks are not squeezed; gain and tint
    scale the colours (DK64's menu wood is bright, warm orange); straps draws
    N metal bands with rivets."""
    name, rest = spec.split("=", 1)
    parts = rest.split(":")
    path, size, opts = parts[0], parts[1], parts[2:]
    w, h = (int(v) for v in size.lower().split("x"))
    img = Image.open(path).convert("RGB")
    zoom, gain, tint, straps = 1.0, 1.0, (1.0, 1.0, 1.0), 0
    for o in opts:
        if o == "rot":
            img = img.transpose(Image.ROTATE_90)
        elif o.startswith("zoom="):
            zoom = float(o[5:])
        elif o.startswith("gain="):
            gain = float(o[5:])
        elif o.startswith("tint="):
            tint = tuple(float(v) for v in o[5:].split(","))
        elif o.startswith("straps="):
            straps = int(o[7:])
    # Cover crop to the target's proportions, then keep `zoom` of it.
    sw, sh = img.size
    cw, ch = (sw, sw * h // w) if sw * h // w <= sh else (sh * w // h, sh)
    cw, ch = int(cw * zoom), int(ch * zoom)
    img = img.crop((0, 0, cw, ch)).resize((w, h), Image.LANCZOS)
    if gain != 1.0 or tint != (1.0, 1.0, 1.0):
        bands = img.split()
        img = Image.merge("RGB", [
            band.point(lambda v, k=k: min(255, int(v * gain * tint[k])))
            for k, band in enumerate(bands)])
    if straps:
        draw_straps(img, straps)
    out = Image.new("RGBA", (w, h))
    src, dst = img.load(), out.load()
    for y in range(h):
        for x in range(w):
            dst[x, y] = rgb555(src[x, y]) + (255,)
    return name, out


def png_bytes(img):
    buf = io.BytesIO()
    img.save(buf, "PNG", optimize=True)
    return buf.getvalue()


def c_bytes(name, data):
    rows = [", ".join(f"0x{b:02x}" for b in data[i:i + 16])
            for i in range(0, len(data), 16)]
    return (f"static const unsigned char {name}[{len(data)}] = {{\n    "
            + ",\n    ".join(rows) + "\n};\n")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("--font", default=DEFAULT_FONT)
    ap.add_argument("--texture", action="append", default=None)
    args = ap.parse_args()
    if args.texture is None:
        args.texture = DEFAULT_TEXTURES
    strip, glyphs = bake_font(args.font)
    textures = [bake_texture(t) for t in args.texture] + [("Arrow", bake_arrow())]
    lines = [
        "/* Generated by tools/build_menu_art.py; do not edit. */",
        "/* Font: the Slamma menu font, a Modified Version of Freckle Face",
        " * (c) 2012 Brian J. Bonislawsky DBA Astigmatic, SIL Open Font License",
        " * 1.1 (third_party/fonts/freckle-face/OFL.txt). */",
        "#pragma once",
        "",
        f"enum {{ kMenuArtFontHeight = {TEX} }};",
        "",
        c_bytes("kMenuArtFontPng", png_bytes(strip)),
        "static const struct { char c; short x, w; } kMenuArtGlyphs[] = {",
    ]
    for ch, x, w in glyphs:
        lit = "'\\''" if ch == "'" else f"'{ch}'"
        lines.append(f"    {{{lit}, {x}, {w}}},")
    lines += ["};", ""]
    for name, img in textures:
        lines.append(c_bytes(f"kMenuArt{name}Png", png_bytes(img)))
    lines.append("#define MENU_ART_TEXTURES \\")
    for name, _ in textures:
        lines.append(f"    MENU_ART_TEXTURE({name}) \\")
    lines.append("")
    with open(args.out, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    print(f"{args.out}: {len(glyphs)} glyphs, strip {strip.width}x{TEX}, "
          f"{len(textures)} textures")


if __name__ == "__main__":
    sys.exit(main())
