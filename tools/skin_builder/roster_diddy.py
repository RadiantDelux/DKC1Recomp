"""The characters who replace Diddy Kong. Heights are in game pixels (Diddy stands about 38).

"joints" are read off a front and side view of each model stood up at height 1: x = its left, y = up, z = forward.
"""
import numpy as np


def figure(z=0.0, *, pelvis, waist, neck, top=0.95, shoulder, elbow, wrist, fingers, hip, knee, ankle, toe):
    """A symmetrical set of joints. shoulder..fingers = (x, y); hip..ankle = (x, y); toe = (x, y, z)."""
    j = {"pelvis": (0, pelvis, z), "waist": (0, waist, z), "neck": (0, neck, z), "top": (0, top, z)}
    for s, k in (("L", 1), ("R", -1)):
        for name, (x, y) in (("shoulder", shoulder), ("elbow", elbow), ("wrist", wrist), ("fingers", fingers),
                             ("hip", hip), ("knee", knee), ("ankle", ankle)):
            j[f"{name}.{s}"] = (k * x, y, z)
        j[f"toe.{s}"] = (k * toe[0], toe[1], z + toe[2])
    return j


ARMS = ("upper_arm", "forearm", "hand")


def parappa_names(raw):
    left = "arm1.001_072" if raw["arm1.001_072"][1][0] > raw["arm1_059"][1][0] else "arm1_059"
    leg = "leg1.001_088" if raw["leg1.001_088"][1][0] > raw["leg1_084"][1][0] else "leg1_084"

    def under(n, top):
        while n is not None:
            if n == top:
                return True
            n = raw[n][0] if n in raw else None
        return False
    out = {}
    for n in raw:
        arm_side = next((s for s, top in (("L", "arm1.001_072"), ("R", "arm1_059")) if under(n, top)), None)
        leg_side = next((s for s, top in (("L", "leg1.001_088"), ("R", "leg1_084")) if under(n, top)), None)
        if arm_side:
            if left == "arm1_059":
                arm_side = "R" if arm_side == "L" else "L"
            part = "upper_arm" if n.startswith("arm1") else "forearm" if n.startswith("arm2") else "hand"
            out[n] = f"{part}.{arm_side}"
        elif leg_side:
            if leg == "leg1_084":
                leg_side = "R" if leg_side == "L" else "L"
            part = "thigh" if n.startswith("leg1") else "shin" if n.startswith("leg2") else "foot"
            out[n] = f"{part}.{leg_side}"
        elif under(n, "head_03"):
            out[n] = "spine.005"
        elif under(n, "body_02"):
            out[n] = "spine.001"
        else:
            out[n] = "hips"
    return out


def parappa_places(at):
    j = {"pelvis": at["hip_083"], "waist": at["body_02"] + [0, .02, 0], "neck": at["head_03"],
         "top": at["head_03"] + [0, .3, 0]}
    arms = [("arm1_059", "arm2_060", "hand1_061", "finger1.002_066"),
            ("arm1.001_072", "arm2.001_073", "hand1.001_074", "finger1.007_00")]
    legs = [("leg1_084", "leg2_085", "foot_086", "toe_087"), ("leg1.001_088", "leg2.001_089", "foot.001_090", "toe.001_091")]
    for chains, keys in ((arms, ("shoulder", "elbow", "wrist", "fingers")), (legs, ("hip", "knee", "ankle", "toe"))):
        for s, chain in zip("LR", sorted(chains, key=lambda c: -at[c[0]][0])):
            for k, n in zip(keys, chain):
                j[f"{k}.{s}"] = at[n]
    return j


def pikachu_names(raw):
    out = {}
    for n in raw:
        side = "L" if ".L" in n else "R" if ".R" in n else None
        if n.startswith(("shoulder", "front_thigh")):
            out[n] = f"upper_arm.{side}"
        elif n.startswith("front_shin"):
            out[n] = f"forearm.{side}"
        elif n.startswith(("front_foot", "front_toe")):
            out[n] = f"hand.{side}"
        elif n.startswith("thigh"):
            out[n] = f"thigh.{side}"
        elif n.startswith("shin"):
            out[n] = f"shin.{side}"
        elif n.startswith(("foot", "toe")):
            out[n] = f"foot.{side}"
        elif n.startswith(("spine.006", "spine.007", "spine.008")):
            out[n] = "spine.001"
        elif n.startswith(("spine.009", "telinga", "mulut", "mata")):
            out[n] = "spine.005"
        elif n.startswith(("spine.005", "_root")):
            out[n] = "hips"
        else:
            out[n] = "tail"
    return out


def pikachu_places(at):
    j = {"pelvis": at["spine.005_01"], "waist": at["spine.007_03"], "neck": at["spine.009_05"]}
    j["top"] = j["neck"] + [0, .3, 0]
    # turned to face forward, the model's ".R" bones are on whichever side has the larger x
    flip = at["front_shin.L_019"][0] < at["front_shin.R_024"][0]
    for s, src in (("L", "R" if flip else "L"), ("R", "L" if flip else "R")):
        find = lambda start: next(v for n, v in at.items() if n.startswith(f"{start}.{src}_"))
        j[f"shoulder.{s}"], j[f"elbow.{s}"] = find("front_thigh"), find("front_shin")
        j[f"wrist.{s}"], j[f"fingers.{s}"] = find("front_foot"), find("front_toe")
        j[f"hip.{s}"], j[f"knee.{s}"] = find("thigh"), find("shin")
        j[f"ankle.{s}"], j[f"toe.{s}"] = find("foot"), find("toe")
    return j


def pikachu_fix(names):
    def make(raw):
        out = names(raw)
        if raw["front_shin.L_019"][1][0] > raw["front_shin.R_024"][1][0]:      # before turning round
            out = {n: b[:-2] + (".R" if b.endswith(".L") else ".L") if b[-2:] in (".L", ".R") else b
                   for n, b in out.items()}
        return out
    return make


# the body tipped up onto its back legs; None keeps a part pointing the way it did
PIKACHU_STAND = {"hips": (0, .8, .6), "spine.001": (0, 1, .35), "spine.005": None,
                 "upper_arm.L": (.7, -.6, .35), "forearm.L": (.4, -.6, .7), "hand.L": (.2, -.5, .8),
                 "upper_arm.R": (-.7, -.6, .35), "forearm.R": (-.4, -.6, .7), "hand.R": (-.2, -.5, .8),
                 **{f"{p}.{s}": None for s in "LR" for p in ("thigh", "shin", "foot")}}


def _head(y, x=2.0, **more):
    return (dict(y=(y, 2), x=(0, x), **more), "spine.005")


SKINS = [
    dict(id="prince", name="The Prince", file="Prince.obj", kit="mesh", height=40, yaw=38, longest=.1, hang=30,
         joints=figure(pelvis=.30, waist=.42, neck=.60, top=.9, shoulder=(.11, .585), elbow=(.23, .585), wrist=(.34, .585),
                       fingers=(.41, .585), hip=(.065, .28), knee=(.065, .16), ankle=(.065, .05), toe=(.065, .01, .06)),
         radii={"upper_arm": .02, "forearm": .02, "hand": .02, "thigh": .03, "shin": .03, "foot": .03},
         rules=[_head(.615), (dict(y=(.28, .57), x=(0, .17)), "spine.001")]),
    dict(id="parappa", name="PaRappa", file="parappa_the_rapper_-_parappa.glb", kit="skinned", height=42, yaw=8,
         turn=-90, oversize=50, shrink=311.0, front=(1, 2, 3, 4, 10, 14, 16), names=parappa_names, places=parappa_places, cutout=True, hang=52),
    dict(id="sonic", name="Sonic", file="amiga.obj", kit="mesh", height=42, yaw=55, zc=.02, longest=.1, hang=32,
         joints=figure(pelvis=.38, waist=.45, neck=.60, top=.9, shoulder=(.09, .545), elbow=(.19, .545), wrist=(.31, .545),
                       fingers=(.43, .545), hip=(.07, .37), knee=(.072, .27), ankle=(.074, .17), toe=(.078, .05, .18)),
         radii={"upper_arm": .025, "forearm": .025, "hand": .07, "thigh": .035, "shin": .035, "foot": .09},
         rules=[_head(.60, .27), (dict(y=(.33, 1), z=(-1, -.09)), "spine.005"),
                (dict(y=(0, .235)), "foot.L")]),          # the shoes are split by side below
    dict(id="lockstep", name="Lockstep", file="ds_lockstep_stepswitcher.glb", kit="mesh", height=42, yaw=48, turn=90,
         drop=("Material.015", "OH_Outline_Material"), longest=.1, hang=18,
         joints=dict(figure(pelvis=.40, waist=.50, neck=.66, top=.92, shoulder=(.065, .625), elbow=(.195, .52),
                            wrist=(.180, .68), fingers=(.19, .75), hip=(.06, .40), knee=(.062, .23), ankle=(.085, .06),
                            toe=(.10, .02, .06))),
         radii={"upper_arm": .025, "forearm": .025, "hand": .06, "thigh": .025, "shin": .025, "foot": .05},
         # its pieces, in file order
         parts={0: ["foot.L"], 1: ["thigh.L", "shin.L"], 2: ["spine.005"], 3: ["hand.L"],
                4: ["upper_arm.L", "forearm.L"], 5: ["hand.R"], 6: ["upper_arm.R", "forearm.R"], 7: ["foot.R"],
                8: ["spine.005"], 9: ["spine.005"], 10: ["thigh.R", "shin.R"], 11: ["spine.001", "hips"],
                12: ["spine.005"]},
         smooth=0,
         # its hands rest on the headphones; bring the arms down like everyone else's
         neutral={"upper_arm.L": (.55, -.83, 0), "forearm.L": (.4, -.92, .1), "hand.L": (.3, -.95, .1),
                  "upper_arm.R": (-.55, -.83, 0), "forearm.R": (-.4, -.92, .1), "hand.R": (-.3, -.95, .1)}),
    dict(id="rigby", name="Rigby", file="Rigby_Gameplay.dae", kit="dae", height=40, yaw=55, hang=20, tail=dict(pivot=(0, .2, -.14), up=38, scale=.7, below=.7),
         joint_fix=100 * np.array([[1, 0, 0], [0, 0, 1], [0, -1, 0]]),
         bones={"Bip001 Spine1": "spine.001", "Bip001 Head": "spine.005",
                **{f"Bip001 {s} {a}": f"{b}.{s}" for s in "LR" for a, b in
                   (("UpperArm", "upper_arm"), ("Forearm", "forearm"), ("Hand", "hand"), ("Thigh", "thigh"),
                    ("Calf", "shin"), ("Foot", "foot"))}}),
    dict(id="bart", name="Bart", file="bart.obj", kit="mesh", height=43, yaw=55, zc=-.03, longest=.1, hang=28,
         joints=figure(pelvis=.29, waist=.38, neck=.53, top=.95, shoulder=(.115, .49), elbow=(.23, .49), wrist=(.33, .49),
                       fingers=(.41, .49), hip=(.07, .27), knee=(.072, .17), ankle=(.072, .07), toe=(.075, .02, .14)),
         radii={"upper_arm": .035, "forearm": .03, "hand": .035, "thigh": .06, "shin": .04, "foot": .05},
         rules=[_head(.555, .2)]),
    dict(id="pikachu", name="Pikachu", file="0025_pikachu_3d.glb", kit="skinned", height=40, yaw=50, turn=180,
         names=pikachu_fix(pikachu_names), places=pikachu_places, neutral=PIKACHU_STAND, hang=40),
    dict(id="yoda", name="Baby Yoda", file="baby_yoda_toy.glb", kit="mesh", waddle=True, height=36, yaw=35, turn=145, zc=-.05, hang=50,
         textures=None,
         joints=figure(pelvis=.22, waist=.36, neck=.62, top=.95, shoulder=(.20, .52), elbow=(.32, .40), wrist=(.38, .32),
                       fingers=(.45, .27), hip=(.14, .22), knee=(.15, .12), ankle=(.16, .05), toe=(.17, .02, .2)),
         radii={"upper_arm": .07, "forearm": .07, "hand": .07, "thigh": .09, "shin": .08, "foot": .08, "hips": .22,
                "spine.001": .22},
         rules=[_head(.62), (dict(hue="teal"), "spine.001")], smooth=6),
    dict(id="pipsy", name="Pipsy", file="ObjectMouseSelect.obj", kit="mesh", height=40, yaw=50, zc=.07, longest=.1,
         hang=36,
         joints=figure(pelvis=.17, waist=.25, neck=.40, top=.9, shoulder=(.16, .32), elbow=(.25, .315), wrist=(.34, .31),
                       fingers=(.47, .30), hip=(.09, .17), knee=(.10, .11), ankle=(.11, .05), toe=(.12, .01, .2)),
         radii={"upper_arm": .035, "forearm": .03, "hand": .06, "thigh": .05, "shin": .045, "foot": .06},
         rules=[_head(.415), (dict(y=(0, .3), z=(-1, -.2)), "hips")]),
    dict(id="conker", name="Conker", file="ObjectConkSelect.obj", kit="mesh", height=42, yaw=55, zc=.42, longest=.1,
         hang=34, tail=dict(pivot=(0, .27, -.14), up=52, scale=.72, below=.65),
         joints=figure(pelvis=.22, waist=.31, neck=.49, top=.9, shoulder=(.13, .47), elbow=(.23, .47), wrist=(.33, .47),
                       fingers=(.43, .47), hip=(.09, .21), knee=(.11, .13), ankle=(.12, .06), toe=(.12, .01, .18)),
         radii={"upper_arm": .035, "forearm": .03, "hand": .055, "thigh": .07, "shin": .05, "foot": .06},
         rules=[_head(.50, .22), (dict(z=(-3, -.17)), "hips")]),
    dict(id="luigi", name="Luigi", file="luigi_super_mario_64.glb", kit="mesh", height=42, yaw=55, turn=180, zc=-.02,
         longest=.1, hang=30,
         joints=figure(pelvis=.29, waist=.38, neck=.54, top=.95, shoulder=(.13, .50), elbow=(.23, .50), wrist=(.32, .50),
                       fingers=(.44, .50), hip=(.08, .27), knee=(.085, .18), ankle=(.085, .09), toe=(.10, .02, .16)),
         radii={"upper_arm": .04, "forearm": .035, "hand": .065, "thigh": .065, "shin": .05, "foot": .065},
         rules=[_head(.555, .24)]),
]

for _s in SKINS:
    if _s["id"] == "sonic":            # one shoe each
        _s["rules"] = _s["rules"][:-1] + [(dict(y=(0, .235), side=1), "foot.L"), (dict(y=(0, .235), side=-1), "foot.R")]
