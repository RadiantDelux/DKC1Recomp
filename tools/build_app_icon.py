#!/usr/bin/env python3
"""Build the app icon from the player's own ROM: Donkey Kong beating his chest
on the Jungle Hijinxs path.

    python3 -I tools/build_app_icon.py --rom "Donkey Kong Country (USA).sfc" \
        --headless build/linux/dkc1_snesrecomp_headless --out build/app-icon/AppIcon.png

Both pictures are the game's own, so the result is never committed (build/ is
git-ignored) and no image of them ships in the repository:

* the background is frame 7500 of recipes/route_jungle.dks, rendered by the
  headless runner (deterministic: same ROM and route, same frame), cropped to
  around the path with jungle plants behind it and no other sprites (64x64
  for the square icon, 96x96 for Android's adaptive layer);
* Donkey Kong is pose $023C (chest beat, facing front), decoded from the
  ROM's sprite tables the way runner/dkc1_ghost.c does, with his palette at
  $F9:B785, drawn at the background's pixel scale.

Exit status 0 writes --out (1024x1024 RGB PNG); anything else leaves it
untouched, and the build scripts then use the committed fallback icon.
"""
import argparse
import hashlib
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROM_SHA256 = "fa8cacf5bbfc39ee6bbaa557adf89133d60d42f6cf9e1db30d5a36a469f74d15"
POSE_TABLE = 0x3BCC9C  # $BB:CC9C
DK_PALETTE = 0x39B785  # $F9:B785
DK_POSE = 0x023C
FRAME = 7500
CENTER = (178, 152)    # the icon's middle in the frame, SNES pixels
FEET = 178             # the frame row his soles stand on
ICON = 64              # SNES pixels across the square icon
ADAPTIVE = 96          # across Android's 108 dp adaptive layer (its 72 dp safe
                       # zone then shows the same 64 as the square icon)
SIZE = 1024


def tile_pixel(t, x, y):
    sh = 7 - x
    return (((t[y * 2] >> sh) & 1) | (((t[y * 2 + 1] >> sh) & 1) << 1) |
            (((t[16 + y * 2] >> sh) & 1) << 2) | (((t[17 + y * 2] >> sh) & 1) << 3))


def decode_pose(rom, pose):
    """Pose -> rows of colour indices (0 clear). Mirrors DecodeAt in dkc1_ghost.c."""
    t = POSE_TABLE + pose
    bank = rom[t + 2]
    if bank < 0xC0:
        raise ValueError("pose %#x is not in a HiROM bank" % pose)
    st = ((bank & 0x3F) << 16) | rom[t] | rom[t + 1] << 8
    large, small, small_start, extra, extra_start, dma1, dma2_start, dma2 = rom[st:st + 8]
    pieces = large + small + extra
    if not pieces or pieces > 64 or large * 4 + small + extra != dma1 + dma2:
        raise ValueError("pose %#x has a bad header" % pose)
    gfx = st + 8 + pieces * 2
    pos = [(rom[st + 8 + i * 2] - 0x80, rom[st + 9 + i * 2] - 0x80) for i in range(pieces)]
    sizes = [16 if i < large else 8 for i in range(pieces)]
    x0 = min(p[0] for p in pos)
    y0 = min(p[1] for p in pos)
    x1 = max(p[0] + s for p, s in zip(pos, sizes))
    y1 = max(p[1] + s for p, s in zip(pos, sizes))
    px = [[0] * (x1 - x0) for _ in range(y1 - y0)]
    for i, (x, y) in enumerate(pos):
        for k in range(4 if i < large else 1):
            if i < large:
                v = (i // 8) * 32 + (i % 8) * 2 + (k >> 1) * 16 + (k & 1)
            elif i < large + small:
                v = small_start + i - large
            else:
                v = extra_start + i - large - small
            if v < dma1:
                src = v
            elif dma2_start <= v < dma2_start + dma2:
                src = dma1 + v - dma2_start
            else:
                raise ValueError("pose %#x names a tile it does not upload" % pose)
            tile = rom[gfx + src * 32:gfx + src * 32 + 32]
            tx, ty = x + (k & 1) * 8 - x0, y + (k >> 1) * 8 - y0
            for yy in range(8):
                for xx in range(8):
                    c = tile_pixel(tile, xx, yy)
                    if c:
                        px[ty + yy][tx + xx] = c
    return px


def palette(rom, at):
    out = [(0, 0, 0, 0)]
    for i in range(15):
        c = rom[at + i * 2] | rom[at + i * 2 + 1] << 8
        r, g, b = c & 31, (c >> 5) & 31, (c >> 10) & 31
        out.append((r << 3 | r >> 2, g << 3 | g >> 2, b << 3 | b >> 2, 255))
    return out


def render_background(rom_path, headless, route):
    with tempfile.TemporaryDirectory(prefix="dkc1-icon-") as work:
        env = dict(os.environ, DKC1_USER_DIR=work, DKC1_SCRIPT=str(route),
                   DKC1_FRAME_PPM_PREFIX=os.path.join(work, "f"),
                   DKC1_FRAME_PPM_START=str(FRAME), DKC1_FRAME_PPM_END=str(FRAME),
                   DKC1_FRAME_PPM_STEP="1", SDL_VIDEODRIVER="offscreen",
                   SDL_AUDIODRIVER="disk", SDL_DISKAUDIOFILE=os.devnull)
        subprocess.run([str(headless), str(rom_path), str(FRAME + 1)], cwd=work, env=env,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                       check=True, timeout=600)
        from PIL import Image
        frame = Image.open(os.path.join(work, "f_%06d.ppm" % FRAME))
        frame.load()
        return frame.convert("RGBA")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--rom", required=True)
    ap.add_argument("--headless", required=True, help="dkc1_snesrecomp_headless for this machine")
    ap.add_argument("--out", required=True)
    ap.add_argument("--adaptive", help="also write the wider Android adaptive layer here")
    args = ap.parse_args()
    args.rom = os.path.abspath(args.rom)
    args.headless = os.path.abspath(args.headless)
    repo = Path(__file__).resolve().parent.parent
    rom = Path(args.rom).read_bytes()
    if hashlib.sha256(rom).hexdigest() != ROM_SHA256:
        sys.exit("build_app_icon: not the supported ROM (headerless USA v1.0)")
    from PIL import Image

    frame = render_background(args.rom, args.headless, repo / "recipes" / "route_jungle.dks")
    if frame.size != (256, 224) or len(frame.getcolors(1 << 16) or ()) < 64:
        sys.exit("build_app_icon: the background frame looks wrong")
    rows = decode_pose(rom, DK_POSE)
    pal = palette(rom, DK_PALETTE)
    dk = Image.new("RGBA", (len(rows[0]), len(rows)))
    dk.putdata([pal[c] for row in rows for c in row])
    dk = dk.crop(dk.getbbox())
    # Composed in SNES pixels, then scaled once: every pixel stays square.
    frame.alpha_composite(dk, (CENTER[0] - dk.width // 2, FEET - dk.height))

    def write(path, across):
        x, y = CENTER[0] - across // 2, CENTER[1] - across // 2
        icon = frame.crop((x, y, x + across, y + across)).resize((SIZE, SIZE), Image.NEAREST)
        out = Path(path)
        out.parent.mkdir(parents=True, exist_ok=True)
        tmp = out.with_suffix(".tmp.png")
        icon.convert("RGB").save(tmp)
        tmp.replace(out)

    write(args.out, ICON)
    if args.adaptive:
        write(args.adaptive, ADAPTIVE)
    print("build_app_icon: %s" % args.out)


if __name__ == "__main__":
    main()
