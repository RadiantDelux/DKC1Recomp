#!/usr/bin/env python3
"""Build the DKC1Recomp skin pack: one mod, one data file per character, switched with L / L1.

  python build_pack.py --game "C:\\path\\DKC1Recomp-windows-test"

Needs build_skin.py, loaders.py, roster.py, pack_main.lua and the models (file names as in roster.py) in the same
folder. Add a character in roster.py.
"""
import argparse, sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import build_skin as B
from roster import SKINS, model_for
from roster_diddy import SKINS as DIDDY_SKINS
import roster_more, roster_19, roster_7
SKINS = SKINS + roster_more.DK + roster_19.DK + roster_7.DK
DIDDY_SKINS = DIDDY_SKINS + roster_more.DIDDY + roster_19.DIDDY + roster_7.DIDDY

def snes(c):
    return "0x%04x" % (c[0] >> 3 | (c[1] >> 3) << 5 | (c[2] >> 3) << 10)


def kit_model(skin, folder):
    import kit
    return kit.build(kit.find(folder, skin), skin)


def skin_lua(skin, models, out, diddy=False):
    model = kit_model(skin, models) if "kit" in skin else model_for(skin, models)
    # Diddy is smaller and has half the sprite memory Donkey Kong has
    extra = dict(moves=B.diddy_animations, room=B.RIDER_TILES) if diddy else {}
    info = model.j.get("asset", {}).get("extras", {})
    credit = " | ".join(str(info[k]) for k in ("title", "author", "license", "source") if k in info) or "supplied model"
    name, cart_lift = skin["name"], skin.get("cart", 16 if diddy else 0)
    table, packed, palette = B.render_sheets(model, out, skin["height"], skin["yaw"], 14,
                                             skin.get("seat", 12 if diddy else B.SEAT), **extra)
    anims = "".join(f"    {n} = {{ {s}, {c} }},\n" for n, (s, c) in table.items())
    pictures = "".join(
        '    { parts = {%s},\n      tiles = "%s" },\n' % (
            ",".join(map(str, parts)),
            "".join("%02x" % t + "".join("%04x" % w for w in words) for t, words in sorted(tiles.items())))
        for parts, tiles in packed)
    colours = [snes(c) for c in palette] + ["0"] * (15 - len(palette))
    return (f"-- {name}. Model: {' '.join(credit.split())}\n"
            f"return {{\n  name = \"{name}\",\n  cart_lift = {cart_lift},\n  colours = {{ {', '.join(colours)} }},\n"
            f"  anims = {{\n{anims}  }},\n  pictures = {{\n{pictures}  }},\n}}\n")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--game", required=True, help="folder that contains DKC1Recomp.exe")
    ap.add_argument("--models", default=str(HERE), help="folder with the .glb files")
    ap.add_argument("--only", help="render just these skin ids (comma separated); the others are left as they are")
    a = ap.parse_args()
    game = Path(a.game)
    if not (game / "DKC1Recomp.exe").exists():
        raise SystemExit(f"DKC1Recomp.exe not found in {game}")
    out = game / "mods" / "skin-pack"
    out.mkdir(parents=True, exist_ok=True)
    only = set(a.only.split(",")) if a.only else None
    for diddy, skins in ((False, SKINS), (True, DIDDY_SKINS)):
        for skin in skins:
            if only and skin["id"] not in only:
                continue
            print("Rendering", skin["name"], flush=True)
            (out / f"skin_{skin['id']}.lua").write_text(
                skin_lua(skin, a.models, out / "preview" / skin["id"], diddy), encoding="utf-8")
    main_lua = (HERE / "pack_main.lua").read_text(encoding="utf-8")
    for mark, skins in (("--[[SKINS]]", SKINS), ("--[[DIDDY_SKINS]]", DIDDY_SKINS)):
        main_lua = main_lua.replace(mark, ", ".join(f'"{s["id"]}"' for s in skins))
    (out / "main.lua").write_text(main_lua, encoding="utf-8")
    old = [p.parent.name for p in (game / "mods").glob("*-skin/main.lua")]      # single-skin mods would fight this
    if B.enable("skin-pack", old):
        print("Installed and turned on. Start the game (or press F5).")
    else:
        print("Installed. Turn on 'Skin pack' in the game's Mods menu.")


if __name__ == "__main__":
    main()
