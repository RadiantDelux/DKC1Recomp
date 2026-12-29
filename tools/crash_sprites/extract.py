#!/usr/bin/env python3
"""Read Crash's sprites out of your own Crash Bandicoot: The Huge Adventure (USA) ROM.

    python tools/crash_sprites/extract.py "Crash Bandicoot - The Huge Adventure (USA).gba" [--sheet sheet.png]

Writes frames.lua and ghosts.bin into mods/crash-bandicoot. Both hold art from
that game, so they are git-ignored; share the mod without them.

How the game stores a picture (found by comparing the ROM with sprite memory
while the game ran): three words {piece positions, piece shapes, count << 24 |
graphics offset}. Positions are signed 16-bit x, y pairs from the actor's
middle; a shape's low four bits are the GBA's shape and size; the graphics are
plain 4-bit tiles from GFX onwards. The palette is 15 BGR555 colours, the same
format the SNES uses, so nothing is recoloured or resized.
"""
import argparse
import hashlib
import struct
import sys
from pathlib import Path

SHA1 = "5a2651c78bb8a1d707e3c3af1f46fb64e2104198"
TABLE, TABLE_END, PICTURES = 0x4A4A24, 0x4A7600, 435
GFX, PALETTE = 0x2BD144, 0x4A26A6
SHAPES = ((8, 8), (16, 16), (32, 32), (64, 64), (16, 8), (32, 8), (32, 16), (64, 32),
          (8, 16), (8, 32), (16, 32), (32, 64))
FEET = 13                 # his soles are this far below the point the game places him by
KEEP = [n for n in range(386) if not 274 <= n <= 281 and not 327 <= n <= 345]   # the rest use other palettes
MAP_KEEP = list(range(102, 122)) + list(range(171, 181))                        # also at half size, for the map
MAP_FIRST = 1000
ROOM, MAP_ROOM = 64, 32   # tiles of sprite memory the SNES game keeps for its hero


def find_pictures(rom):
    word = lambda o: struct.unpack_from("<I", rom, o)[0]
    out = []
    for o in range(TABLE, TABLE_END, 4):
        places, shapes, last = word(o), word(o + 4), word(o + 8)
        n = last >> 24
        if (0x084A0000 <= places < shapes < 0x084C0000 and 0 < n <= 40
                and all(rom[shapes - 0x08000000 + i] & 15 < 12 for i in range(n))):
            out.append((places - 0x08000000, shapes - 0x08000000, n, GFX + (last & 0xFFFFFF)))
    return out


def pixels(rom, picture):
    places, shapes, n, at = picture
    px = {}
    for i in range(n):                       # the first piece is in front
        x, y = struct.unpack_from("<2h", rom, places + 4 * i)
        w, h = SHAPES[rom[shapes + i] & 15]
        for ty in range(0, h, 8):
            for tx in range(0, w, 8):
                for row in range(8):
                    for col in range(8):
                        c = rom[at + row * 4 + col // 2] >> (4 * (col & 1)) & 15
                        if c:
                            px.setdefault((x + tx + col, y + ty + row - FEET), c)
                at += 32
    return px


def half(px):
    blocks = {}
    for (x, y), c in px.items():
        blocks.setdefault((x // 2, y // 2), []).append(c)
    return {p: max(sorted(set(b)), key=b.count) for p, b in blocks.items() if len(b) >= 2}


def cut(px, room):
    """Pieces of 16x16 and 8x8 for the SNES: [x, y, size, tile, ...] and {tile: 32 bytes}."""
    best = None
    for oy in range(8):
        for ox in range(8):
            cells = {((x + ox) >> 3, (y + oy) >> 3) for x, y in px}
            big, left = [], set(cells)
            for want in (4, 3):
                for cx, cy in sorted(cells, key=lambda c: (c[1], c[0])):
                    for ax, ay in ((cx, cy), (cx - 1, cy)):
                        four = {(ax, ay), (ax + 1, ay), (ax, ay + 1), (ax + 1, ay + 1)}
                        if len(big) < room // 32 * 8 and len(four & left) == want and not (four - left) & cells:
                            big.append((ax, ay))
                            left -= four
            tiles = len(big) * 4 + len(left)
            if tiles <= room and (best is None or (len(big) + len(left), tiles) < best[0]):
                best = ((len(big) + len(left), tiles), ox, oy, big, sorted(left))
    if best is None:
        raise ValueError("picture does not fit")
    _, ox, oy, big, small = best

    def tile(cx, cy):
        planes = bytearray(32)
        for row in range(8):
            for col in range(8):
                c = px.get((cx * 8 + col - ox, cy * 8 + row - oy), 0)
                for bit in range(4):
                    planes[(bit >> 1) * 16 + row * 2 + (bit & 1)] |= (c >> bit & 1) << (7 - col)
        return bytes(planes)

    parts, tiles = [], {}
    for i, (cx, cy) in enumerate(big):
        t = i // 8 * 32 + i % 8 * 2
        parts += [cx * 8 - ox, cy * 8 - oy, 16, t]
        for k in range(4):
            tiles[t + (k & 1) + (k >> 1) * 16] = tile(cx + (k & 1), cy + (k >> 1))
    free = (t for t in range(room) if t not in tiles)
    for cx, cy in small:
        t = next(free)
        parts += [cx * 8 - ox, cy * 8 - oy, 8, t]
        tiles[t] = tile(cx, cy)
    return parts, tiles


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("rom", type=Path)
    ap.add_argument("--out", type=Path, default=Path(__file__).resolve().parents[2] / "mods" / "crash-bandicoot")
    ap.add_argument("--sheet", type=Path, help="also save every picture as a PNG (needs Pillow)")
    args = ap.parse_args()
    rom = args.rom.read_bytes()
    if hashlib.sha1(rom).hexdigest() != SHA1:
        sys.exit("This is not the USA ROM of Crash Bandicoot: The Huge Adventure (sha1 " + SHA1 + ").")
    found = find_pictures(rom)
    if len(found) != PICTURES:
        sys.exit(f"Expected {PICTURES} pictures, found {len(found)}.")
    colours = struct.unpack_from("<15H", rom, PALETTE)
    full = {n: pixels(rom, found[n]) for n in KEEP}
    small = {MAP_FIRST + n: half(full[n]) for n in MAP_KEEP}

    lines = ["-- Written by tools/crash_sprites/extract.py from the player's own ROM. Do not share this file.",
             "-- F[picture] = { {x, y, size, tile, ...}, tiles as hex }, measured from the point between his feet",
             "local F = { colours = { " + ", ".join(map(str, colours)) + " } }"]
    for n, px in {**full, **small}.items():
        parts, tiles = cut(px, MAP_ROOM if n >= MAP_FIRST else ROOM)
        text = "".join(f"{t:02x}{d.hex()}" for t, d in sorted(tiles.items()))
        lines.append(f'F[{n}]={{{{{",".join(map(str, parts))}}},"{text}"}}')
    args.out.mkdir(parents=True, exist_ok=True)
    (args.out / "frames.lua").write_text("\n".join(lines) + "\nreturn F\n", encoding="ascii")

    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
    from build_ghost_skins import pack_skin
    skin = pack_skin("crash-gba", colours, full)
    (args.out / "ghosts.bin").write_bytes(b"DKGS" + struct.pack("<BBH", 1, 0, 1) + skin)
    print(f"{len(full)} pictures (and {len(small)} for the map) written to {args.out}")

    if args.sheet:
        from PIL import Image
        im = Image.new("RGBA", (24 * 80, (len(full) + 23) // 24 * 96))
        for i, px in enumerate(full.values()):
            for (x, y), c in px.items():
                v = colours[c - 1]
                X, Y = i % 24 * 80 + 40 + x, i // 24 * 96 + 72 + y
                if 0 <= X < im.width and 0 <= Y < im.height:
                    im.putpixel((X, Y), tuple((v >> s & 31) * 255 // 31 for s in (0, 5, 10)) + (255,))
        im.save(args.sheet)


if __name__ == "__main__":
    main()
