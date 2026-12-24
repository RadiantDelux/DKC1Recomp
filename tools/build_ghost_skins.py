#!/usr/bin/env python3
"""Write ghosts.bin for the skin mods, so other players' ghosts can wear them.

    python tools/build_ghost_skins.py [mods folder]

Reads the pictures the mods themselves draw with: skin_<id>.lua in skin-pack
and frames.lua/moves.lua in dixie-kong. Run it again after changing them. The
file format is described in runner/dkc1_ghost.c.
"""
import re
import struct
import sys
from pathlib import Path


def pixels(parts, tiles, word_order):
    """Sprite pieces to {(x, y): colour}; the first piece is in front."""
    out = {}
    for i in range(0, len(parts), 4):
        x, y, size, first = parts[i:i + 4]
        for k in (0, 1, 16, 17) if size == 16 else (0,):
            tile = tiles.get(first + k)
            if tile is None:
                continue
            for row in range(8):
                if word_order == "big":      # 16-bit words written high byte first
                    p1, p0, p3, p2 = tile[2 * row], tile[2 * row + 1], tile[16 + 2 * row], tile[17 + 2 * row]
                else:
                    p0, p1, p2, p3 = tile[2 * row], tile[2 * row + 1], tile[16 + 2 * row], tile[17 + 2 * row]
                for col in range(8):
                    b = 7 - col
                    c = (p0 >> b & 1) | (p1 >> b & 1) << 1 | (p2 >> b & 1) << 2 | (p3 >> b & 1) << 3
                    if c:
                        out.setdefault((x + (k & 1) * 8 + col, y + (k >> 4) * 8 + row), c)
    return out


def split_tiles(text):
    return {int(text[i:i + 2], 16): bytes.fromhex(text[i + 2:i + 66]) for i in range(0, len(text), 66)}


def numbers(text):
    return [int(v, 0) for v in re.findall(r"-?(?:0x[0-9a-fA-F]+|\d+)", text)]


def pack_picture(number, px):
    if not px:
        return struct.pack("<HhhBB", number, 0, 0, 0, 0)
    x0, y0 = min(x for x, _ in px), min(y for _, y in px)
    w, h = max(x for x, _ in px) - x0 + 1, max(y for _, y in px) - y0 + 1
    if w > 255 or h > 255:
        raise ValueError(f"picture {number} is too large: {w}x{h}")
    flat = [px.get((x0 + i % w, y0 + i // w), 0) for i in range(w * h)] + [0]
    body = bytes(flat[i] | flat[i + 1] << 4 for i in range(0, w * h, 2))
    return struct.pack("<HhhBB", number, x0, y0, w, h) + body


def pack_skin(name, colours, pictures):
    if len(colours) != 15:
        raise ValueError(f"{name}: expected 15 colours, found {len(colours)}")
    head = bytes([len(name)]) + name.encode("ascii") + struct.pack("<15H", *colours)
    return head + struct.pack("<H", len(pictures)) + b"".join(
        pack_picture(n, px) for n, px in sorted(pictures.items()))


def skin_pack(folder):
    for path in sorted(folder.glob("skin_*.lua")):
        text = path.read_text(encoding="utf-8")
        colours = numbers(re.search(r"colours\s*=\s*{([^}]*)}", text).group(1))
        found = re.findall(r'parts\s*=\s*{([^}]*)}\s*,\s*tiles\s*=\s*"([0-9a-fA-F]*)"', text)
        yield pack_skin(path.stem[5:], colours,
                        {n: pixels(numbers(p), split_tiles(t), "big") for n, (p, t) in enumerate(found)})


def dixie(folder):
    colours = numbers(re.search(r"colours={([^}]*)}", (folder / "moves.lua").read_text()).group(1))
    found = re.findall(r'F\[(\d+)\]={{([^}]*)},"([0-9a-f]*)"}', (folder / "frames.lua").read_text())
    yield pack_skin("dixie", colours,
                    {int(n): pixels(numbers(p), split_tiles(t), "little") for n, p, t in found})


def main():
    mods = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parents[1] / "mods"
    for name, read in (("skin-pack", skin_pack), ("dixie-kong", dixie)):
        if not (mods / name).is_dir():
            continue
        skins = list(read(mods / name))
        data = b"DKGS" + struct.pack("<BBH", 1, 0, len(skins)) + b"".join(skins)
        (mods / name / "ghosts.bin").write_bytes(data)
        print(f"{name}: {len(skins)} skins, {len(data)} bytes")


if __name__ == "__main__":
    main()
