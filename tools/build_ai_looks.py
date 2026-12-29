#!/usr/bin/env python3
"""Write mods/ai-players/looks.lua: what the AI players must know of the skin pack's skins to wear them.

    python tools/build_ai_looks.py [mods folder]

For each skin: its animations (first picture, how many), how high it sits in a mine cart, and the middle of each
picture. No pictures: the games that look at the AI players have those. Run it again when the skin pack changes.
"""
import re
import sys
from pathlib import Path

mods = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parent.parent / "mods"
main = (mods / "skin-pack" / "main.lua").read_text(encoding="utf-8")
out = ["-- Written by tools/build_ai_looks.py from the skin pack. Do not edit.", "return {"]
for kong, name in ((1, "SKIN_IDS"), (2, "DIDDY_IDS")):
    ids = re.findall(r'"([^"]+)"', re.search(r"local %s = \{([^}]*)\}" % name, main).group(1))
    out.append("  [%d] = {" % kong)
    for skin in ids:
        text = (mods / "skin-pack" / ("skin_%s.lua" % skin)).read_text(encoding="utf-8")
        lift = re.search(r"cart_lift\s*=\s*(-?\d+)", text)
        anims = re.findall(r"(\w+)\s*=\s*\{\s*(\d+),\s*(\d+)\s*\}", text[:text.index("pictures")])
        middles = []
        for parts in re.findall(r"parts\s*=\s*\{([^}]*)\}", text):
            n = [int(v) for v in re.findall(r"-?\d+", parts)]
            boxes = [n[i:i + 3] for i in range(0, len(n), 4)]
            if not boxes:
                middles.append("0,0")
                continue
            middles.append("%d,%d" % ((min(b[0] for b in boxes) + max(b[0] + b[2] for b in boxes)) // 2,
                                      (min(b[1] for b in boxes) + max(b[1] + b[2] for b in boxes)) // 2))
        out.append('    { id = "%s", lift = %s, anims = { %s },\n      middle = "%s" },' % (
            skin, lift.group(1) if lift else 0, ", ".join("%s = { %s, %s }" % a for a in anims), " ".join(middles)))
    out.append("  },")
out.append("}")
target = mods / "ai-players" / "looks.lua"
target.write_text("\n".join(out) + "\n", encoding="utf-8")
print("%s: %d KB" % (target, target.stat().st_size // 1024))
