"""Nineteen more characters, for both Kongs (see roster_more.py for how an entry works)."""
import numpy as np
from roster_diddy import figure, _head
from roster_more import limbs_at, beyond, shifted, extremities

PARTS = ("upper_arm", "forearm", "hand", "thigh", "shin", "foot")


def bones(rules, points):
    """Like roster_more.skel, but a bone no rule speaks about moves with its parent."""
    def rename(raw):
        def ours(n):
            while n is not None:
                hit = next((b for start, b in rules if n.startswith(start)), None)
                if hit:
                    return hit
                n = raw[n][0] if n in raw else None
            return "hips"
        return {n: ours(n) for n in raw}

    def places(at):
        j = {}
        for joint, src in points.items():
            j[joint] = src(j) if callable(src) else at[next(n for n in at if n.startswith(src))].copy()
        return j
    return dict(names=rename, places=places)


def limbs(pattern, theirs, sides=("L", "R")):
    """pattern "Bip001_{s}_{n}" and their names for PARTS -> rules and joint points."""
    text = lambda n, k: pattern.format(s=sides[k], n=n)
    rules = [(text(n, k), f"{ours}.{'LR'[k]}") for k in (0, 1) for ours, n in zip(PARTS, theirs)]
    joints = dict(zip(("shoulder", "elbow", "wrist", "hip", "knee", "ankle"), theirs))
    return rules, limbs_at(**{j: (text(n, 0), text(n, 1)) for j, n in joints.items()})


def biped(pattern, theirs, spine, head, pelvis, fingers=.45, toe=(0, -.03, .12), top=.2, extra=(), sides=("L", "R")):
    rules, points = limbs(pattern, theirs, sides)
    return bones(list(extra) + rules + [(head, "spine.005"), (spine, "spine.001"), (pelvis, "hips")],
                 {"pelvis": pelvis, "waist": spine, "neck": head, "top": shifted("neck", y=top), **points,
                  **extremities(fingers=fingers, toe=toe)})


BIP = ("UpperArm", "Forearm", "Hand", "Thigh", "Calf", "Foot")
SEGA = ("UpperArm", "ForeArm", "Hand", "Thigh", "Calf", "Foot")
MIXAMO = ("Arm", "ForeArm", "Hand", "UpLeg", "Leg", "Foot")
# helper bones at the joints, fingers and toes hang from the bones above; the tail stays with the hips
SEGA_EXTRA = [(f"{t}_{s}", f"{o}.{s}") for s in "LR" for t, o in
              (("Elbow", "forearm"), ("Wrist", "hand"), ("Knee", "shin"), ("Socks", "shin"), ("Ankle", "foot"), ("HandCover", "forearm"))]


def tail(pivot, up, scale, below=2.0, start=.12):
    """Raise and shorten a long tail behind the body; pivot = (y, z) where it leaves the body."""
    a = np.radians(up)
    R = np.array([[1, 0, 0], [0, np.cos(a), -np.sin(a)], [0, np.sin(a), np.cos(a)]])
    pivot = np.array([0, *pivot], float)

    def make(P):
        far = np.clip((pivot[2] - P[:, 2]) / start, 0, 1)[:, None] * (P[:, 1:2] < below)
        return P + ((P - pivot) * scale @ R.T + pivot - P) * far
    return make


def pigtails(P):
    """Tiny's stick straight out to the sides in the file. Let them fall in a soft curve instead."""
    out = P.copy()
    root, y0, z0, long = .205, .83, -.01, .60
    side = np.sign(P[:, 0])
    s = np.clip((np.abs(P[:, 0]) - root) / long, 0, 1)
    m = (np.abs(P[:, 0]) > root) & (P[:, 1] > .66)
    # walk along the curve: it starts outwards and bends down, a little backwards
    steps = np.linspace(0, 1, 101)
    turn = np.radians(12 + 80 * np.clip(steps / .38, 0, 1) ** .8 - 14 * np.clip((steps - .6) / .4, 0, 1))
    size = .60 * long / 100
    cx = np.r_[0, np.cumsum(np.cos(turn) * size)][:101]
    cy = np.r_[0, np.cumsum(-np.sin(turn) * size)][:101]
    at = lambda table: np.interp(s, steps, table)
    a, across, depth = at(turn), (P[:, 1] - y0) * .85, (P[:, 2] - z0) * .85
    x = root + at(cx) + across * np.sin(a)
    y = y0 + at(cy) + across * np.cos(a)
    out[m] = np.stack([side * x, y, z0 + depth - .05 * s], 1)[m]
    return out


def _vector(P):
    """Vectorman: the feet are stretched in the file, and the arms are spaced for the original's long reach."""
    out = P.copy()
    low = P[:, 1] < .115
    out[low, 2] = P[low, 2] * .42 + .05
    return out


def lamp(t):                         # plain colours in a .glb are in linear light
    c = np.clip(t / 255, 0, 1)
    return 255 * np.where(c < .0031308, c * 12.92, 1.055 * c ** (1 / 2.4) - .055)


def lift(gamma):
    return lambda t: 255 * (t / 255) ** gamma


def vivid(gamma, saturation, tint=(1, 1, 1)):
    """Lighter and stronger colours: a sprite only has 15 of them, and dull ones run together."""
    def make(t):
        c = 255 * (t / 255) ** gamma
        grey = c.mean(-1, keepdims=True)
        return np.clip((grey + (c - grey) * saturation) * np.array(tint, float), 0, 255)
    return make


def big_head(neck, by):
    """A slightly larger head, for figures whose face would be a few pixels wide."""
    def make(P):
        far = np.clip((P[:, 1:2] - neck) / .02, 0, 1)
        c = np.array([0, neck, 0])
        return P + (P - c) * (by - 1) * far
    return make


def _stare(P):
    """Baldi's eyes are his whole look, and a pixel each at this size: larger eyes in a larger head."""
    out = P.copy()
    for x in (-.026, .039):
        c = np.array([x, .926, .0635])
        m = np.linalg.norm(P - c, axis=1) < .0195
        out[m] = c + (P[m] - c) * 1.75 + [0, 0, .006]
    return big_head(.812, 1.45)(out)


def fair(t):                         # blond hair, which comes out grey-brown under the sprite lighting
    grey = (t.mean(-1, keepdims=True) / 255) ** .3
    return np.clip(grey * [285, 225, 105], 0, 255)


def _rayman(c, lo, hi):
    if abs(c[0]) > .2:
        return "hand.L" if c[0] > 0 else "hand.R"
    if c[1] < .2:
        return "foot.L" if c[0] > 0 else "foot.R"
    return "spine.005" if c[1] > .62 else "spine.001"


CHEESE = bones(
    [(f"{t}_{s}", f"{o}.{s}") for s in "LR" for t, o in
     (("UpperArm", "upper_arm"), ("ForeArm", "forearm"), ("Hand", "hand"), ("Foot", "thigh"), ("Toe", "thigh"))]
    + [("Head", "spine.001"), ("Spine", "spine.001"), ("Hips", "spine.001")],
    {"pelvis": "Hips", "waist": shifted("pelvis", y=.06), "neck": "Head", "top": shifted("neck", y=.4),
     **limbs_at(shoulder=("UpperArm_L", "UpperArm_R"), elbow=("ForeArm_L", "ForeArm_R"), wrist=("Hand_L", "Hand_R"),
                ankle=("Foot_L", "Foot_R"), hip=("Foot_L", "Foot_R")),
     **{f"hip.{s}": (lambda k: lambda j: j[f"ankle.{k}"] + [0, .09, 0])(s) for s in "LR"},
     **{f"knee.{s}": (lambda k: lambda j: j[f"ankle.{k}"] + [0, .045, 0])(s) for s in "LR"},
     **extremities(fingers=.6, toe=(0, -.03, .12))})

ULTRA = ("ZYOUWAN", "UDE", "TE", "MOMO", "SUNE", "ASHI")

DK = [
    dict(id="po", name="Po", zip="Playable_Characters_-_Po.zip", file="Po.obj", kit="mesh", height=58, yaw=48, longest=.09, hang=38,
         textures={"*": lift(.8)}, cart=8,
         joints=figure(pelvis=.22, waist=.38, neck=.74, top=.96, shoulder=(.21, .64), elbow=(.42, .60), wrist=(.60, .57),
                       fingers=(.71, .55), hip=(.12, .21), knee=(.13, .13), ankle=(.13, .06), toe=(.14, .015, .1)),
         radii={"upper_arm": .085, "forearm": .08, "hand": .06, "thigh": .09, "shin": .07, "foot": .06, "hips": .25,
                "spine.001": .25, "head": .16},
         rules=[_head(.76, .18), (dict(y=(.68, 1), x=(0, .15), z=(.05, 1)), "spine.005")]),
    dict(id="haaland", must=[(236, 190, 74), (184, 134, 44)], name="Haaland", file="erling_haaland.glb", kit="skinned", height=63, yaw=50, turn=0, hang=16,
         drop=("ball", "eyelashes"), textures={"face": vivid(.45, 1.25), "material": vivid(.5, 1.2), "legs": vivid(.5, 1.2), "hair*": fair, "uniform": vivid(.9, 1.2), "boots": lift(.8)},
         shape=big_head(.885, 1.18),
         neutral={"thigh.L": (.09, -1, 0), "shin.L": (.03, -1, -.03), "thigh.R": (-.09, -1, 0), "shin.R": (-.03, -1, -.03)},
         **biped("rig:{s}{n}_", MIXAMO, "rig:Spine", "rig:Neck", "rig:Hips", sides=("Left", "Right"))),
    dict(id="sceptile", name="Sceptile", zip="0254_Sceptile.zip", file="model.dae", kit="skinned", up="y", height=62, yaw=52, turn=0,
         hang=30, shape=tail((.33, -.02), 18, .62, below=.5), cart=9, keep=.55,
         **biped("{s}{n}", ("Arm", "ForeArm", "Hand", "Thigh", "Leg", "Foot"), "Spine1", "Neck2", "Hips",
                 extra=[("Tail", "hips"), ("Spine2", "spine.001"), ("Neck1", "spine.001")])),
    dict(id="chunky", name="Chunky Kong", zip="Chunky_Kong.zip", file="chunky.obj", kit="mesh", height=58, yaw=50, longest=.09, hang=22,
         zc=-.06, unfuse=True,
         joints={**figure(z=-.03, pelvis=.28, waist=.42, neck=.70, top=.95, shoulder=(.27, .70), elbow=(.40, .48),
                          wrist=(.47, .32), fingers=(.545, .18), hip=(.11, .28), knee=(.13, .17), ankle=(.14, .06),
                          toe=(.14, .015, .1))},
         radii={"upper_arm": .085, "forearm": .08, "hand": .06, "thigh": .08, "shin": .07, "foot": .06, "hips": .17,
                "spine.001": .19, "head": .12},
         rules=[_head(.81, .14), (dict(y=(.60, 1), x=(0, .17), z=(.06, 1)), "spine.005")]),
    dict(id="espio", name="Espio", zip="Espio_the_Chameleon.zip", file="Espio_OpenCollada.DAE", kit="skinned", up="z", height=57, yaw=52,
         turn=0, hang=26, hide=("EyeLid", "Eyelid"), glint=(58, 50, 72), cart=8, shape=tail((.42, -.06), 0, .8, below=.45),
         **biped("{n}_{s}", SEGA, "Spine", "Head", "Hips", extra=SEGA_EXTRA)),
    dict(id="vectorman", name="Vectorman", file="vectorman_2023_walkcycle.glb", kit="skinned", height=61, yaw=48, turn=0, hang=20,
         drop=("Material",), textures={"*": lamp}, glint=(12, 12, 14), shape=_vector,
         **biped("{n}_{s}_", ("arm", "forearm", "hand1", "thigh", "calf", "ankle"), "torso", "head", "pelvis", toe=(0, -.03, .1),
                 extra=[(f"{t}_{s}", f"{o}.{s}") for s in "LR" for t, o in
                        (("foot", "foot"), ("heel", "foot"), ("longf", "hand"), ("pointer", "hand"), ("thumb", "hand"))]
                 + [(f"{t}{n}_{s}", f"hand.{s}") for s in "LR" for t in ("longf", "pointer", "thumb") for n in "123"])),
    dict(id="ultraman", name="Ultraman", zip="Ultraman.zip", file="MAN_MDL.dae", kit="skinned", up="y", height=63, yaw=50, turn=0, hang=18,
         **biped("{s}_{n}", ULTRA, "HARA", "KUBI", "KOSHI")),
    dict(id="rayman", name="Rayman", zip="Rayman.zip", file="rayman.obj", kit="mesh", turn=180, height=58, yaw=50, hang=26,
         blobs=_rayman,
         joints=figure(pelvis=.32, waist=.38, neck=.60, top=.95, shoulder=(.09, .53), elbow=(.18, .53), wrist=(.28, .53),
                       fingers=(.5, .53), hip=(.075, .32), knee=(.09, .2), ankle=(.105, .09), toe=(.105, .02, .1))),
    dict(id="tom", name="Tom", zip="Characters_-_Tom.zip", file="TOM.PSDout.obj", kit="mesh", height=62, yaw=50, zc=.07, longest=.09,
         hang=22, shape=tail((.24, -.0), 25, .8, below=.4),
         joints={**figure(pelvis=.28, waist=.42, neck=.70, top=.95, shoulder=(.10, .66), elbow=(.22, .65), wrist=(.33, .645),
                          fingers=(.47, .64), hip=(.08, .26), knee=(.09, .17), ankle=(.10, .08), toe=(.11, .02, .12)),
                 **{f"{j}.{s}": (k * x, y, z) for s, k in (("L", 1), ("R", -1)) for j, x, y, z in
                    (("elbow", .22, .65, .05), ("wrist", .33, .645, .09), ("fingers", .47, .64, .11))}},
         radii={"upper_arm": .045, "forearm": .04, "hand": .06, "thigh": .07, "shin": .055, "foot": .06},
         rules=[_head(.715, .2), (dict(y=(0, .5), z=(-1, -.14)), "hips")]),
]

DIDDY = [
    dict(id="baldi", must=[(238, 238, 238), (176, 28, 24)], name="Baldi", zip="Baldi.zip", file="baldi.dae", kit="mesh", height=47, yaw=32, longest=.08, hang=16, shape=_stare,
         joints=figure(pelvis=.45, waist=.52, neck=.81, top=.96, shoulder=(.075, .785), elbow=(.235, .785), wrist=(.385, .785),
                       fingers=(.47, .785), hip=(.052, .44), knee=(.053, .22), ankle=(.053, .04), toe=(.053, .01, .07)),
         radii={"upper_arm": .03, "forearm": .03, "hand": .04, "thigh": .035, "shin": .035, "foot": .04},
         rules=[_head(.815, .1), (dict(y=(.45, .81), x=(0, .098)), "spine.001")],
         unfuse=True),
    dict(id="flik", name="Flik", zip="Flik.zip", file="Flik.obj", kit="mesh", height=45, yaw=50, longest=.08, hang=16, zc=.0,
         joints=figure(pelvis=.42, waist=.50, neck=.70, top=.82, shoulder=(.045, .63), elbow=(.085, .47), wrist=(.115, .34),
                       fingers=(.125, .28), hip=(.04, .42), knee=(.045, .24), ankle=(.05, .04), toe=(.055, .01, .08)),
         radii={"upper_arm": .02, "forearm": .02, "hand": .025, "thigh": .025, "shin": .025, "foot": .035, "hips": .06, "spine.001": .05},
         rules=[_head(.695), (dict(y=(.3, .6), z=(-1, -.05), x=(0, .08)), "hips")]),
    dict(id="miguel", name="Miguel", zip="Miguel_Rivera.zip", file="miguel_costume_basic.dae", kit="skinned", up="z", height=44, yaw=48,
         turn=0, hang=20, textures={"*": vivid(.65, 1.2)}, glint=(44, 38, 46),
         **biped("Bip001_{s}_{n}", BIP, "Bip001_Spine", "Bip001_Neck", "Bip001_Pelvis", extra=[("Bip001_hood", "spine.001")])),
    dict(id="coco", must=[(40, 150, 70)], name="Coco", zip="Coco_Bandicoot.zip", file="Coco.obj", kit="mesh", height=44, yaw=50, zc=.06, longest=.08, hang=22,
         shape=tail((.75, -.10), 8, .72),
         joints=figure(pelvis=.37, waist=.44, neck=.59, top=.92, shoulder=(.085, .545), elbow=(.19, .54), wrist=(.275, .535),
                       fingers=(.32, .535), hip=(.055, .35), knee=(.07, .2), ankle=(.08, .06), toe=(.08, .015, .1)),
         radii={"upper_arm": .035, "forearm": .03, "hand": .035, "thigh": .06, "shin": .055, "foot": .05},
         rules=[_head(.60), (dict(y=(.3, 1), z=(-1, -.10)), "spine.005")]),
    dict(id="messi", name="Messi", file="lionel_messi_2014_barcelona_3d_model.glb", kit="skinned", height=46, yaw=48, turn=0, hang=16,
         drop=("AvatarEyelashes", "AvatarLeftCornea", "AvatarRightCornea"), textures={"AvatarHead": vivid(.6, 1.35), "AvatarBody": vivid(.7, 1.35), "outfit_*": vivid(.75, 1.7)}, shape=big_head(.85, 1.25),
         **biped("{s}{n}_", MIXAMO, "Spine", "Neck", "Hips", sides=("Left", "Right"))),
    dict(id="blaze", must=[(226, 178, 40)], name="Blaze", zip="Blaze_the_Cat.zip", file="Blaze_ColladaMax.DAE", kit="skinned", up="z", height=46, yaw=50, turn=0,
         hang=24, hide=("EyeLid", "Eyelid", "Eyelash"), drop=tuple(f"Material__{k}" for k in range(72, 82)),
         shape=tail((.39, .02), -22, .8, below=.5),
         **biped("{n}_{s}", SEGA, "Spine", "Neck", "Hips", extra=SEGA_EXTRA)),
    dict(id="cheese", must=[(236, 240, 244), (16, 40, 60)], name="Cheese", zip="Cheese.zip", file="Cheese_ColladaMax.DAE", kit="skinned", up="z", height=35, yaw=42, turn=0,
         hang=48, sits=True, keep=.78, cart=20, hide=("Eyelid",), drop=("Material__189", "Material__90", 7, 8, 9, 10, 11, 16),
         behind=(92, 200, 205), **CHEESE),
    dict(id="tails", must=[(56, 120, 216)], name="Tails", zip="Miles__Tails__Prower.zip", file="Tails_OpenCollada.DAE", kit="skinned", up="z", height=43, yaw=40,
         turn=0, hang=26, hide=("Eyelid",), shape=tail((.42, -.08), 22, .6, below=.62),
         **biped("{n}_{s}", SEGA, "Spine", "Head", "Hips", extra=SEGA_EXTRA)),
    dict(id="dexter", name="Dexter", file="dexter.glb", kit="skinned", height=39, yaw=42, turn=0, hang=48, sits=True, cart=16, keep=.72, glint=(40, 38, 48), textures={"*": vivid(.9, 1.6)},
         **biped("Bip001 {s} {n}_", BIP, "Bip001 Spine", "Bip001 Neck", "Bip001 Pelvis", toe=(0, -.02, .12))),
    dict(id="tiny", name="Tiny Kong", zip="Tiny_Kong.zip", file="tiny.obj", kit="mesh", height=44, yaw=48, longest=.08, hang=20,
         shape=pigtails,
         joints={**figure(z=-.04, pelvis=.30, waist=.42, neck=.61, top=.95, shoulder=(.10, .56), elbow=(.18, .45), wrist=(.26, .36),
                       fingers=(.32, .28), hip=(.065, .28), knee=(.075, .17), ankle=(.08, .06), toe=(.09, .015, .14)),
                 **{f"{j}.{s}": (k * x, y, z) for s, k in (("L", 1), ("R", -1)) for j, x, y, z in
                    (("shoulder", .11, .56, -.07), ("elbow", .175, .45, -.10), ("wrist", .25, .36, -.09), ("fingers", .32, .28, -.08))}},
         radii={"upper_arm": .04, "forearm": .035, "hand": .045, "thigh": .065, "shin": .055, "foot": .055, "hips": .10,
                "spine.001": .09},
         rules=[_head(.61, .20), (dict(y=(.47, 1), x=(.17, 1)), "spine.005"),
                (dict(y=(.2, .385), x=(.185, 1), side=1), "hand.L"), (dict(y=(.2, .385), x=(.185, 1), side=-1), "hand.R")]),
]

for _e in DK + DIDDY:
    _e.setdefault("cart_width", 21 if _e in DK else 18)
