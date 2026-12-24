"""More characters, for both Kongs. Imported by roster.py (Donkey Kong) and roster_diddy.py (Diddy).

"joints" are read off a front and side view of each model stood up at height 1 (see roster_diddy.figure).
"""
import numpy as np
from roster_diddy import figure, _head


def skel(rules, points):
    """For a model with a skeleton of its own. rules = [(start of a source bone's name, our bone)], first match wins;
    points = {our joint: start of a source bone's name, or a function of the joints found so far}."""
    def rename(raw):
        return {n: next((ours for start, ours in rules if n.startswith(start)), "hips") for n in raw}

    def places(at):
        j = {}
        for joint, src in points.items():
            j[joint] = src(j) if callable(src) else at[next(n for n in at if n.startswith(src))].copy()
        return j
    return dict(names=rename, places=places)


def limbs_at(**patterns):
    """{joint: "name with {s}"} for both sides; patterns give the text for L and for R."""
    out = {}
    for joint, (left, right) in patterns.items():
        out[f"{joint}.L"], out[f"{joint}.R"] = left, right
    return out


def beyond(a, b, by):          # a joint past b, on the line from a
    return lambda j: j[b] + (j[b] - j[a]) * by


def shifted(a, x=0, y=0, z=0):
    return lambda j: j[a] + np.array([x, y, z])


def extremities(wrist=None, fingers=0.4, toe=(0, -.01, .1)):
    out = {}
    for s in "LR":
        if wrist is not None:
            out[f"wrist.{s}"] = beyond(f"shoulder.{s}", f"elbow.{s}", wrist)
        out[f"fingers.{s}"] = beyond(f"elbow.{s}", f"wrist.{s}", fingers)
        out[f"toe.{s}"] = shifted(f"ankle.{s}", *toe)
    return out


def sides(a, b):
    return ((a.format("L"), a.format("R")) if b is None else (a, b))


PINGU = skel(
    [("spine.001", "hips"), ("spine.006", "spine.005"), ("spine", "spine.001"), ("shoulder", "spine.001"),
     *[(f"{t}.{s}", f"{o}.{s}") for s in "LR" for t, o in
       (("upper_arm", "upper_arm"), ("forearm", "forearm"), ("thigh", "thigh"), ("shin", "shin"), ("foot", "foot"),
        ("toe", "foot"))]],
    {"pelvis": "spine.001", "waist": "spine.002", "neck": "spine.006", "top": shifted("neck", y=.18),
     **limbs_at(shoulder=sides("upper_arm.{}", None), elbow=sides("forearm.{}", None), hip=sides("thigh.{}", None),
                knee=sides("shin.{}", None), ankle=sides("foot.{}", None)),
     **extremities(wrist=.7, fingers=.5, toe=(0, -.01, .12))})

RABBID = skel(
    [("Hips", "hips"), ("Root", "hips"), ("Torso", "spine.001"), ("Chest", "spine.001"), ("Neck", "spine.001"),
     ("Shoulder", "spine.001"), ("Head", "spine.005"), ("Ear", "spine.005"),
     *[(f"{t}.{s}", f"{o}.{s}") for s in "LR" for t, o in
       (("ArmUpper", "upper_arm"), ("ArmLower", "forearm"), ("LegUpper", "thigh"), ("LegLower", "shin"), ("Foot", "foot"))],
     *[(f"{t}.{s}", f"hand.{s}") for s in "LR" for t in ("Paw", "Thumb")],
     *[(f"{t}.{s}", f"hand.{s}") for s in "LR" for t in
       ("PawUpper", "PawLower_Mid", "PawLower_Left", "PawLower_Right", "PawTip_Mid", "PawTip_Left", "PawTip_Right",
        "ThumbUpper", "ThumbLower")]],
    {"pelvis": "Hips", "waist": "Torso", "neck": "Neck", "top": shifted("neck", y=.5),
     **limbs_at(shoulder=sides("ArmUpper.{}", None), elbow=sides("ArmLower.{}", None), wrist=sides("PawUpper.{}", None),
                hip=sides("LegUpper.{}", None), knee=sides("LegLower.{}", None), ankle=sides("Foot.{}", None)),
     **extremities(fingers=.8, toe=(0, 0, .12))})
# names like "PawUpper.L_016": the side is after the first dot
EARL = skel(
    [("Spine", "spine.001"), ("Head", "spine.005"), ("AT", "spine.005"), ("Shades", "spine.005"),
     ("Upper", "spine.005"), ("Lower", "spine.005"),
     *[(f"{t}.{c}", f"{o}.{s}") for s, c in (("L", "l"), ("R", "r")) for t, o in
       (("Tricep", "upper_arm"), ("Arm", "forearm"), ("Hand", "hand"), ("Thigh", "thigh"), ("Leg", "shin"), ("Foot", "foot"))]],
    {"waist": "Spine", "pelvis": shifted("waist", y=-.08), "neck": "Head", "top": shifted("neck", y=.18),
     **limbs_at(shoulder=("Tricep.l", "Tricep.r"), elbow=("Arm.l", "Arm.r"), wrist=("Hand.l", "Hand.r"),
                hip=("Thigh.l", "Thigh.r"), knee=("Leg.l", "Leg.r"), ankle=("Foot.l", "Foot.r")),
     **extremities(fingers=.5, toe=(0, -.03, .14))})

MIKU = skel(
    [*[(f"Bip01 {s} {t}", f"{o}.{s}") for s in "LR" for t, o in
       (("Arm1", "upper_arm"), ("Arm2", "forearm"), ("Hand", "hand"), ("Finger", "hand"), ("Leg1", "shin"),
        ("Leg_", "thigh"), ("Foot", "foot"), ("Toe", "foot"))],
     ("Bip01 L Arm_", "spine.001"), ("Bip01 R Arm_", "spine.001"), ("Bip01 Spine", "spine.001"),
     ("Bip01 Neck", "spine.005"), ("Bip01 Head", "spine.005"), ("hair", "spine.005"), ("eyes", "spine.005"),
     ("Mouth", "spine.005")],
    {"pelvis": "Bip01 Pelvis", "waist": "Bip01 Spine1", "neck": "Bip01 Neck", "top": shifted("neck", y=.16),
     **limbs_at(shoulder=("Bip01 L Arm1", "Bip01 R Arm1"), elbow=("Bip01 L Arm2", "Bip01 R Arm2"),
                wrist=("Bip01 L Hand", "Bip01 R Hand"), hip=("Bip01 L Leg_", "Bip01 R Leg_"),
                knee=("Bip01 L Leg1", "Bip01 R Leg1"), ankle=("Bip01 L Foot", "Bip01 R Foot")),
     **extremities(fingers=.45)})

def _bat(x, y, z):
    """Tung's bat: what lies close to the line from the end of its handle to its tip, apart from the fist around it."""
    a, b = np.array((-.10, .47, -.19)), np.array((-.28, .07, .36))
    P = np.stack([x, y, z], 1)
    t = np.clip((P - a) @ (b - a) / ((b - a) @ (b - a)), 0, 1)
    near = np.linalg.norm(P - (a + t[:, None] * (b - a)), axis=1) < .022 + .055 * t ** 1.5
    return near & (np.linalg.norm(P - (-.155, .39, 0), axis=1) > .042)


# ---------------------------------------------------------------- take Donkey Kong's place
DK = [
    dict(id="spiderman", unfuse=True, name="Spider-Man", zip="Spider-Man.zip", file="Spider-Man.obj", kit="mesh", height=61, yaw=52,
         longest=.08, hang=20,
         joints=figure(pelvis=.50, waist=.58, neck=.84, top=.97, shoulder=(.12, .79), elbow=(.135, .63),
                       wrist=(.14, .50), fingers=(.14, .41), hip=(.055, .50), knee=(.058, .29), ankle=(.056, .065),
                       toe=(.06, .015, .09)),
         radii={"upper_arm": .033, "forearm": .03, "hand": .035, "thigh": .055, "shin": .045, "foot": .04},
         rules=[_head(.85, .1)]),
    dict(id="venom", unfuse=True, name="Venom", zip="Venom.zip", file="Venon.obj", kit="mesh", height=63, yaw=52, longest=.08, hang=28,
         joints=figure(z=-.02, pelvis=.50, waist=.58, neck=.85, top=.97, shoulder=(.16, .79), elbow=(.19, .62),
                       wrist=(.18, .48), fingers=(.18, .37), hip=(.07, .50), knee=(.08, .29), ankle=(.072, .07),
                       toe=(.075, .015, .11)),
         radii={"upper_arm": .06, "forearm": .05, "hand": .045, "thigh": .07, "shin": .05, "foot": .045},
         rules=[_head(.87, .08)]),
    dict(id="tung", unfuse=True, name="Tung Tung Sahur", file="tung_tung_tung_sahur.glb", kit="mesh", height=62, yaw=48,
         xc=.054, zc=-.08, hang=20,
         joints=figure(pelvis=.39, waist=.48, neck=.70, top=.97, shoulder=(.125, .67), elbow=(.157, .545),
                       wrist=(.158, .41), fingers=(.158, .33), hip=(.062, .39), knee=(.062, .27), ankle=(.062, .065),
                       toe=(.085, .015, .13)),
         radii={"upper_arm": .025, "forearm": .025, "hand": .035, "thigh": .03, "shin": .03, "foot": .045},
         # the log is head and chest in one, so it never bends
         rules=[(dict(y=(.375, 1.1), x=(0, .112)), "spine.001")],
         # the bat: carried pointing forward and up, so that it never reaches below his feet
         held=dict(bone="hand.R", pivot=(-.155, .39, 0.0), turn=-75, scale=.85, where=_bat)),
    dict(id="kong", name="King Kong", zip="guardian-gorilla-3d-model-free.zip", file="_texture.glb", kit="mesh",
         reduce=24000, height=58, yaw=50, hang=20,
         joints={"pelvis": (0, .40, -.22), "waist": (0, .54, -.14), "neck": (-.02, .80, -.02), "top": (-.05, .97, .10),
                 "shoulder.L": (.20, .72, -.08), "elbow.L": (.33, .53, .10), "wrist.L": (.27, .64, .26),
                 "fingers.L": (.31, .75, .33), "shoulder.R": (-.27, .72, -.08), "elbow.R": (-.34, .45, -.04),
                 "wrist.R": (-.28, .29, .20), "fingers.R": (-.23, .17, .30),
                 "hip.L": (.11, .40, -.22), "knee.L": (.21, .28, -.07), "ankle.L": (.23, .09, -.18), "toe.L": (.29, .02, -.03),
                 "hip.R": (-.11, .40, -.22), "knee.R": (-.20, .28, -.07), "ankle.R": (-.21, .09, -.18), "toe.R": (-.26, .02, -.03)},
         radii={"upper_arm": .085, "forearm": .075, "hand": .07, "thigh": .10, "shin": .08, "foot": .065, "hips": .17,
                "spine.001": .19, "head": .11},
         rules=[(dict(y=(.80, 1.1), x=(0, .14), z=(-.07, 1)), "spine.005")],
         neutral={"upper_arm.L": (.45, -.89, .05), "forearm.L": (.2, -.95, .25), "hand.L": (.1, -.9, .4),
                  "upper_arm.R": (-.45, -.89, .05), "forearm.R": (-.2, -.95, .25), "hand.R": (-.1, -.9, .4)}),
    dict(id="condorito", name="Condorito", zip="Condorito.zip", file="codpers_condorito.dae", kit="mesh", up="y",
         turn=90, height=61, yaw=50, longest=.08, hang=24,
         joints=figure(pelvis=.42, waist=.50, neck=.69, top=.95, shoulder=(.055, .63), elbow=(.19, .63),
                       wrist=(.33, .63), fingers=(.45, .625), hip=(.042, .40), knee=(.045, .245), ankle=(.047, .11),
                       toe=(.055, .02, .09)),
         radii={"upper_arm": .025, "forearm": .022, "hand": .035, "thigh": .035, "shin": .03, "foot": .055},
         rules=[_head(.685, .15)]),
    dict(id="tourist", unfuse=True, name="Fat Tourist", zip="Fat_Tourist.zip", file="fat.dae", kit="mesh", height=59, yaw=50,
         longest=.09, hang=30,
         joints={**figure(pelvis=.30, waist=.45, neck=.82, top=.97, shoulder=(.19, .73), elbow=(.25, .55),
                          wrist=(.255, .40), fingers=(.26, .32), hip=(.11, .30), knee=(.12, .19), ankle=(.12, .065),
                          toe=(.13, .015, .11)),
                 "shoulder.R": (-.18, .73, -.04), "elbow.R": (-.255, .54, .06), "wrist.R": (-.06, .63, .19),
                 "fingers.R": (.0, .69, .21)},
         radii={"upper_arm": .05, "forearm": .045, "hand": .055, "thigh": .09, "shin": .06, "foot": .06, "hips": .24,
                "spine.001": .24},
         rules=[_head(.84, .12)]),
    dict(id="lilo", name="Lilo", zip="Lilo.zip", file="lilo.dae", kit="mesh", waddle=True, height=54, yaw=45, zc=-.04,
         longest=.09, hang=24,
         joints=figure(pelvis=.28, waist=.42, neck=.65, top=.97, shoulder=(.11, .565), elbow=(.24, .55),
                       wrist=(.36, .54), fingers=(.47, .52), hip=(.07, .27), knee=(.072, .16), ankle=(.075, .05),
                       toe=(.08, .015, .1)),
         radii={"upper_arm": .045, "forearm": .04, "hand": .05, "thigh": .05, "shin": .04, "foot": .05, "hips": .2,
                "spine.001": .18},
         rules=[_head(.655), (dict(y=(.38, 1), z=(-1, -.07), x=(0, .2)), "spine.005"),
                (dict(y=(.30, .66), x=(.37, 1), side=-1), "hand.R")]),        # her doll stays in her hand
    dict(id="miku", name="Miku", file="miku_half_life_mod.glb", kit="skinned", height=62, yaw=52, turn=0, hang=30, **MIKU),
    dict(id="pomni", name="Pomni", zip="pomni-t-pose-clown-girl-digital-circus.zip", file="pomni shorts.glb",
         kit="mesh", reduce=24000, height=59, yaw=50, zc=.04, hang=32,
         joints=figure(pelvis=.47, waist=.55, neck=.72, top=.97, shoulder=(.10, .70), elbow=(.185, .695),
                       wrist=(.265, .695), fingers=(.34, .69), hip=(.06, .45), knee=(.062, .27), ankle=(.062, .09),
                       toe=(.066, .015, .09)),
         radii={"upper_arm": .03, "forearm": .028, "hand": .035, "thigh": .065, "shin": .045, "foot": .045},
         rules=[_head(.735, .2)]),
    dict(id="gm08", glint=(92, 70, 150), name="GM08", zip="gm08-cartoon-version.zip", file="source/model.glb", kit="mesh", height=62, yaw=50,
         hang=24, textures={"*": lambda t: 255 * (t / 255) ** .7},
         joints=figure(pelvis=.53, waist=.62, neck=.85, top=.97, shoulder=(.135, .79), elbow=(.24, .67),
                       wrist=(.31, .59), fingers=(.35, .52), hip=(.062, .52), knee=(.072, .30), ankle=(.085, .07),
                       toe=(.095, .015, .09)),
         radii={"upper_arm": .045, "forearm": .04, "hand": .04, "thigh": .06, "shin": .045, "foot": .05},
         rules=[_head(.865, .12)]),
]


def _kirby(c, lo, hi):
    if abs(c[0]) > .34 and c[1] > .3:
        return "upper_arm.L" if c[0] > 0 else "upper_arm.R"
    if c[1] < .16 and abs(c[0]) > .08:
        return "thigh.L" if c[0] > 0 else "thigh.R"
    return "spine.001"


# ---------------------------------------------------------------- take Diddy's place
DIDDY = [
    dict(id="pingu", name="Pingu", file="pingu.glb", kit="skinned", height=41, yaw=45, turn=0, hang=42, sits=True, **PINGU),
    dict(id="kirby", keep=.78, cart=20, name="Kirby", zip="Kirby.zip", file="Kirby/kirby.obj", kit="mesh", height=34, yaw=42, hang=75,
         sits=True, blobs=_kirby,
         joints=figure(pelvis=.20, waist=.36, neck=.58, top=.95, shoulder=(.36, .56), elbow=(.45, .53),
                       wrist=(.52, .50), fingers=(.60, .47), hip=(.19, .18), knee=(.20, .12), ankle=(.21, .07),
                       toe=(.22, .03, .16))),
    dict(id="jerry", name="Jerry", file="jerry_-_tom_and_jerry.glb", kit="mesh", height=41, yaw=50, zc=.06, hang=34,
         longest=.1,
         joints=figure(pelvis=.21, waist=.32, neck=.52, top=.92, shoulder=(.09, .515), elbow=(.21, .515),
                       wrist=(.32, .515), fingers=(.43, .515), hip=(.07, .21), knee=(.078, .13), ankle=(.085, .06),
                       toe=(.09, .015, .13)),
         radii={"upper_arm": .04, "forearm": .035, "hand": .045, "thigh": .065, "shin": .045, "foot": .05},
         rules=[_head(.57), (dict(y=(.49, .58), x=(0, .11), z=(.02, 1)), "spine.005"),
                (dict(y=(0, .3), z=(-1, -.13)), "hips")]),
    dict(id="croc", name="Croc", zip="Croc.zip", file="Croc.obj", kit="mesh", height=42, yaw=52, zc=.06, hang=34,
         longest=.1,
         joints=figure(pelvis=.27, waist=.40, neck=.66, top=.92, shoulder=(.07, .59), elbow=(.21, .59),
                       wrist=(.33, .59), fingers=(.43, .59), hip=(.11, .25), knee=(.15, .16), ankle=(.14, .07),
                       toe=(.15, .02, .14)),
         radii={"upper_arm": .025, "forearm": .025, "hand": .055, "thigh": .085, "shin": .055, "foot": .065},
         rules=[_head(.69), (dict(y=(.15, .68), z=(-1, -.08), x=(0, .17)), "spine.001")]),
    dict(id="bubsy", name="Bubsy", zip="Bubsy.zip", file="bubsy.obj", kit="mesh", height=43, yaw=50, longest=.08, hang=22,
         joints=figure(pelvis=.26, waist=.34, neck=.50, top=.90, shoulder=(.065, .45), elbow=(.10, .36),
                       wrist=(.108, .25), fingers=(.11, .185), hip=(.04, .245), knee=(.042, .15), ankle=(.046, .05),
                       toe=(.06, .012, .11)),
         radii={"upper_arm": .025, "forearm": .025, "hand": .035, "thigh": .03, "shin": .028, "foot": .045},
         rules=[_head(.515)]),
    dict(id="stitch", name="Stitch", zip="Stitch.zip", file="stitch.dae", kit="mesh", height=41, yaw=48, zc=-.03,
         longest=.1, hang=34, lose=lambda lo, hi: hi[0] < -.34 and hi[1] < .445,  # without the bottle
         joints=figure(pelvis=.18, waist=.30, neck=.53, top=.90, shoulder=(.12, .49), elbow=(.27, .46),
                       wrist=(.38, .45), fingers=(.50, .44), hip=(.10, .19), knee=(.17, .11), ankle=(.145, .05),
                       toe=(.15, .015, .09)),
         radii={"upper_arm": .045, "forearm": .04, "hand": .045, "thigh": .08, "shin": .055, "foot": .055},
         rules=[_head(.575), (dict(y=(.50, .58), x=(0, .22), z=(.0, 1)), "spine.005")]),
    dict(id="earl", name="Earl", file="earl_-_toejamearl.glb", kit="skinned", height=43, yaw=50, turn=180, hang=30, **EARL),
    dict(id="rabbid", name="Rabbid", file="rayman_raving_rabbids_custom_rigged_v2.0.glb", kit="skinned", height=43, yaw=45,
         turn=0, loose="Head_08", hang=34, sits=True, **RABBID),
    dict(id="hollow", name="Hollow Knight", file="hollow_knight.glb", kit="mesh", posed=True, loose="Bone_18",
         drop=("Outline", "Cell"), height=42, yaw=40, hang=30, sits=True,
         joints=figure(pelvis=.14, waist=.24, neck=.40, top=.95, shoulder=(.09, .34), elbow=(.14, .26),
                       wrist=(.17, .18), fingers=(.19, .12), hip=(.05, .14), knee=(.055, .09), ankle=(.06, .05),
                       toe=(.065, .012, .06)),
         radii={"upper_arm": .03, "forearm": .03, "hand": .03},
         rules=[(dict(y=(0, .40)), "spine.001"), _head(.40), (dict(y=(0, .11), x=(.015, .12), side=1), "thigh.L"),
                (dict(y=(0, .11), x=(.015, .12), side=-1), "thigh.R")],
         parts={0: ["spine.001"]}),                        # the nail on its back
]
