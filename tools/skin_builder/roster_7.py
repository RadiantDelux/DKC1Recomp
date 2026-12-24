"""Seven more characters, for both Kongs (see roster_more.py for how an entry works)."""
import numpy as np
from roster_diddy import figure, _head
from roster_more import limbs_at, shifted, extremities
from roster_19 import bones, lift, vivid, tail
import readers


def _placed(j, **move):
    """Joints of figure() with their depth changed: _placed(j, knee=.08, ...)."""
    return {k: (x, y, move.get(k.split(".")[0], z)) for k, (x, y, z) in j.items()}


def _kenny(c, lo, hi):               # the hood, and the two shoes; the coat bends with everything else
    if hi[1] > .9:
        return "spine.005"
    if hi[1] < .2:
        return "foot.L" if c[0] > 0 else "foot.R"


def _nearest(joints, names, radii):
    from autorig import SKELETON
    seg = {b[0]: (np.array(joints[b[2]]), np.array(joints[b[3]])) for b in SKELETON}

    def which(c):
        def far(n):
            a, b = seg[n]
            t = np.clip((c - a) @ (b - a) / ((b - a) @ (b - a)), 0, 1)
            return np.linalg.norm(c - a - t * (b - a)) / radii.get(n.split(".")[0], .05)
        return min(names, key=far)
    return which


ATLAS = _placed(figure(pelvis=.54, waist=.58, neck=.66, top=.84, shoulder=(.16, .90), elbow=(.40, .77), wrist=(.53, .595),
                       fingers=(.62, .565), hip=(.165, .54), knee=(.165, .34), ankle=(.12, .10), toe=(.125, .02, .12)),
                knee=.07, elbow=.02, wrist=.06, fingers=.08)


def _atlas(c, lo, hi):
    """Hundreds of hard parts: each follows one bone."""
    side, x = ("L" if c[0] > 0 else "R"), abs(c[0])
    if x < .19 and lo[1] > .52 and max(abs(lo[0]), abs(hi[0])) < .2:      # the ball, its shoulder posts and what is on them
        inside = max(abs(lo[0]), abs(hi[0])) < .195 and np.linalg.norm(c - [0, .67, .01]) < .17
        return "spine.005" if inside and x < .09 else "spine.001"         # the ball turns like a head
    if hi[1] - lo[1] > .3:                                              # the cable of a whole leg
        return None
    if x > .27 or c[1] > .66 and x > .15:
        return _nearest(ATLAS, [f"{b}.{side}" for b in ("upper_arm", "forearm", "hand")], {"hand": .06})(c)
    return _nearest(ATLAS, [f"{b}.{side}" for b in ("thigh", "shin", "foot")], {"foot": .06})(c)


def _belongs(a, b=None):
    return ["upper_arm." + a, "forearm." + a, "hand." + a] if b is None else [f"{n}.{a}" for n in b]


LEG = ("thigh", "shin", "foot")

TOMBA = bones(
    [("bone_16", "spine.005"), ("bone_15", "spine.005"), ("bone_10", "shin.L"), ("bone_11", "foot.L"), ("bone_12", "thigh.R"),
     ("bone_13", "shin.R"), ("bone_14", "foot.R"), ("bone_1", "spine.005"), ("bone_2", "upper_arm.L"), ("bone_3", "forearm.L"),
     ("bone_4", "hand.L"), ("bone_5", "upper_arm.R"), ("bone_6", "forearm.R"), ("bone_7", "hand.R"), ("bone_8", "hips"),
     ("bone_9", "thigh.L"), ("bone_0", "spine.001")],
    {"pelvis": "bone_8", "waist": shifted("pelvis", y=.03), "neck": "bone_1", "top": shifted("neck", y=.3),
     **limbs_at(shoulder=("bone_2", "bone_5"), elbow=("bone_3", "bone_6"), wrist=("bone_4", "bone_7"),
                hip=("bone_9", "bone_12"), knee=("bone_10", "bone_13"), ankle=("bone_11", "bone_14")),
     **extremities(fingers=.45, toe=(0, -.03, .12))})

def _sturdy(P):
    """Atlas is all thin rods: a larger ball with its eye, and thicker limbs around the same joints."""
    out, x = P.copy(), np.abs(P[:, 0])
    centre = np.array([0, .67, .01])
    r = np.linalg.norm(P - centre, axis=1)
    ball = (r < .155) & (x < .125)
    chains = [("shoulder", "elbow", "wrist", "fingers"), ("hip", "knee", "ankle")]
    Q = np.c_[x, P[:, 1:]]
    near, best = np.zeros_like(P), np.full(len(P), 9.0)
    for k, chain in enumerate(chains):
        mine = x > .20 if k == 0 else (x <= .20) & (P[:, 1] < .56)
        for a, b in zip(chain, chain[1:]):
            a, b = np.array(ATLAS[a + ".L"]), np.array(ATLAS[b + ".L"])
            t = np.clip((Q - a) @ (b - a) / ((b - a) @ (b - a)), 0, 1)[:, None]
            c = a + t * (b - a)
            d = np.where(mine, np.linalg.norm(Q - c, axis=1), 9)
            m = d < best
            best[m], near[m] = d[m], c[m]
    limb = (best < .15) & ~ball
    grown = near + (Q - near) * 1.55
    out[limb] = np.c_[np.sign(P[:, 0]) * grown[:, 0], grown[:, 1:]][limb]
    out[ball] = centre + (P[ball] - centre) * 1.38
    out[:, 1] = np.maximum(out[:, 1], 0)
    return out


def pupils(size, box=None):
    """Larger pupils, which would be less than a pixel wide otherwise. box = the eyes' place in the texture (x0, x1, y0, y1)."""
    from scipy.ndimage import binary_dilation, label

    def make(t):
        x0, x1, y0, y1 = box or (0, t.shape[1], 0, t.shape[0])
        dark = np.zeros(t.shape[:2], bool)
        dark[y0:y1, x0:x1] = t[y0:y1, x0:x1].max(-1) < 90
        inside = np.zeros_like(dark); inside[y0:y1, x0:x1] = True
        if box:                      # what reaches the edge of the box is the empty part of the texture, not a pupil
            parts, _ = label(dark)
            rim = np.r_[parts[y0, x0:x1], parts[y1-1, x0:x1], parts[y0:y1, x0], parts[y0:y1, x1-1]]
            dark &= ~np.isin(parts, rim)
        dark = binary_dilation(dark, np.ones((size, size))) & inside
        return np.where(dark[..., None], 16.0, t)
    return make


def shell(t):                        # a clean white shell, so that it stands out from the frame
    return np.clip(120 + t * .62, 0, 246)


def frame(t):
    return 30 + t * .28


def eye(t):
    v = t.max(-1, keepdims=True) / 255
    return np.where(v > .25, [40, 150, 255] + 80 * v, [10., 24, 60])


def _agumon(P):                      # shorten the tail, and only the tail
    return np.where((np.abs(P[:, 0]) < .17)[:, None], tail((.36, -.16), 10, .8, below=.55)(P), P)


def _ink(t):                         # plain colours in a .glb are in linear light
    c = np.clip(t / 255, 0, 1)
    return 255 * np.where(c < .0031308, c * 12.92, 1.055 * c ** (1 / 2.4) - .055)


def _lid(t):
    """The Dreamcast's texture with a bold blue swirl and a line around the lid that lasts at this size."""
    from scipy.ndimage import binary_dilation
    out = np.clip((t - 128) * 1.15 + 150, 0, 250)
    ring = np.zeros(t.shape[:2], bool)
    ring[154:240, 18:192] = t[154:240, 18:192].max(-1) < 165
    ring[158:202, 70:138] = False
    out[binary_dilation(ring, np.ones((3, 3)))] = [104, 106, 118]
    swirl = np.zeros_like(ring)
    swirl[158:192, 70:138] = t[158:192, 70:138, 2] - t[158:192, 70:138, 0] > 60
    out[158:202, 70:138] = [240, 240, 244]
    out[binary_dilation(swirl, np.ones((2, 2)))] = [24, 100, 224]
    return out


def _dark(t):                        # joints and treads a good deal darker than the shell
    return _ink(t) * .55


def _screen(t):
    """The PC's texture with the flag filling its screen, stronger colours there, and a lighter case."""
    from PIL import Image
    keys = t.min(-1, keepdims=True) > 192
    out = np.where(keys, [252, 247, 230], np.clip((t / 255) ** .95 * 255 * [1.04, 1.0, .94], 0, 255))
    flag = np.asarray(Image.fromarray(t[544:668, 1072:1212].astype(np.uint8)).resize((236, 250), Image.LANCZOS), float)
    grey = flag.mean(-1, keepdims=True)
    vivid_ = np.clip(grey + (flag - grey) * 2.0, 0, 255)
    sky = np.array([104, 190, 248.])
    pale = (flag[..., 2:] > 205) & (flag.min(-1, keepdims=True) > 120)        # cloud and sky around the flag
    out[458:822, 1002:1277] = sky
    out[515:765, 1022:1258] = np.where(pale, sky, vivid_)
    return out


PC = bones(
    [("Screen", "spine.005"), *[(f"{n}{a}", f"{o}.{a}") for a in "LR" for n, o in (("Upper", "upper_arm"), ("Fore", "forearm"), ("Hand", "hand"))],
     *[(f"{n}.{a}", f"{o}.{b}") for a, b in ("LR", "RL") for n, o in (("Thigh", "thigh"), ("Shin", "shin"), ("Foot", "foot"))],
     ("Body", "spine.001")],
    {"pelvis": "Body", "waist": shifted("pelvis", y=.02), "neck": "Screen", "top": shifted("neck", y=.35),
     **limbs_at(shoulder=("UpperL", "UpperR"), elbow=("ForeL", "ForeR"), wrist=("HandL", "HandR"),
                hip=("Thigh.R", "Thigh.L"), knee=("Shin.R", "Shin.L"), ankle=("Foot.R", "Foot.L")),
     **{f"fingers.{s}": (lambda k: lambda j: j[f"wrist.{k}"] + (j[f"wrist.{k}"] - j[f"elbow.{k}"]) * .8)(s) for s in "LR"},
     **{f"toe.{s}": shifted(f"ankle.{s}", 0, -.06, .13) for s in "LR"}})

# the file calls the legs left and right as seen from the front
DREAMCAST = bones(
    [("pad", "spine.005"), *[(f"{n}.{a}", f"{o}.{b}") for a, b in ("LR", "RL")
                             for n, o in (("Thigh", "thigh"), ("Shin", "shin"), ("Foot", "foot"))], ("C_Pelvis", "spine.001")],
    {"pelvis": "C_Pelvis", "waist": shifted("pelvis", y=.02), "neck": "pad", "top": shifted("neck", y=.05, z=.3),
     **limbs_at(hip=("Thigh.R", "Thigh.L"), knee=("Shin.R", "Shin.L"), ankle=("Foot.R", "Foot.L")),
     **{f"{n}.{s}": (lambda x, y: lambda j: j["pelvis"] + [x, y, .1])(k * x, y) for s, k in (("L", 1), ("R", -1))
        for n, x, y in (("shoulder", .25, .05), ("elbow", .27, -.12), ("wrist", .27, -.28), ("fingers", .27, -.36))},
     **{f"toe.{s}": shifted(f"ankle.{s}", 0, -.08, .15) for s in "LR"}})

DK = [
    dict(id="knuckles", name="Knuckles", zip="Knuckles_the_Echidna.zip", file="Knuckles.dae", kit="mesh",
         reader=readers.by_animation(60), turn=90, zc=.07, height=58, yaw=52, longest=.06, hang=30, cart=16, keep=.62, textures={"limb1": pupils(5, (300, 490, 2, 36))}, must=[(18, 14, 18), (244, 240, 226)],
         joints=_placed(figure(pelvis=.36, waist=.41, neck=.53, top=.95, shoulder=(.085, .505), elbow=(.12, .465), wrist=(.16, .41),
                               fingers=(.23, .25), hip=(.04, .37), knee=(.06, .31), ankle=(.09, .24), toe=(.13, .03, .16))),
         parts={0: ["hips", "spine.001"], 1: ["spine.005"], 2: ["hand.L"], 3: ["upper_arm.L", "forearm.L"], 4: ["thigh.L", "shin.L"],
                5: ["foot.L"], 6: ["hand.R"], 7: ["foot.R"], 8: ["upper_arm.R", "forearm.R"], 9: ["thigh.R", "shin.R"], 10: ["hips"]}),
    dict(id="banjo", name="Banjo", zip="Playable_Characters_-_Banjo__Kazooie.zip", file="Kazooie/BanjoKazooie_HighPoly.dae", kit="mesh",
         reader=readers.painted, zc=-.10, height=60, yaw=50, hang=22, must=[(36, 84, 200), (230, 196, 20)],
         joints=figure(pelvis=.17, waist=.30, neck=.60, top=.97, shoulder=(.25, .57), elbow=(.45, .555), wrist=(.59, .55),
                       fingers=(.72, .53), hip=(.16, .13), knee=(.25, .14), ankle=(.36, .15), toe=(.52, .15, .15)),
         radii={"upper_arm": .08, "forearm": .07, "hand": .07, "thigh": .09, "shin": .08, "foot": .10, "hips": .16, "spine.001": .19},
         rules=[_head(.63, .24), (dict(y=(.28, .64), z=(-1, -.10), x=(0, .19)), "spine.001"),
                (dict(y=(0, .34), x=(.345, 1), side=1), "foot.L"), (dict(y=(0, .34), x=(.345, 1), side=-1), "foot.R")],
         neutral={"thigh.L": (.35, -1, 0), "shin.L": (0, -1, 0), "thigh.R": (-.35, -1, 0), "shin.R": (0, -1, 0)}),
    dict(id="tomba", name="Tomba", file="tombamodel.glb", kit="skinned", reader=readers.loose_bones, turn=0, height=60, yaw=48,
         hang=18, cart=14, keep=.62, **TOMBA),
    dict(id="dreamcast", name="Dreamcast", file="Dreamcast_Robotic_Legs.glb", kit="skinned", reader=readers.console, turn=0, height=60,
         yaw=42, seat=23, cart=12, keep=.62, textures={"03*": _dark, "04*": _dark, "05*": lambda t: t * 0 + [24, 110, 235], "0[126]*": _ink, "Buddy*": _lid}, must=[(30, 110, 215), (244, 244, 246), (44, 46, 54)],
         **DREAMCAST),
]

DIDDY = [
    dict(id="kenny", name="Kenny", zip="Playable_Characters_-_Kenny.zip", file="kenny.obj", kit="mesh", height=40, yaw=36, longest=.08,
         hang=48, sits=True, keep=.72, textures={"kenny_eyes": pupils(5)}, cart=16, glint=(44, 38, 40), must=[(236, 236, 236)],
         joints=figure(pelvis=.11, waist=.17, neck=.36, top=.95, shoulder=(.20, .335), elbow=(.30, .335), wrist=(.385, .33),
                       fingers=(.46, .33), hip=(.11, .14), knee=(.115, .10), ankle=(.12, .055), toe=(.12, .02, .12)),
         radii={"upper_arm": .05, "forearm": .05, "hand": .06, "hips": .2, "spine.001": .2},
         rules=[(dict(y=(0, .5), x=(0, .19)), "spine.001"), (dict(y=(0, .24)), "spine.001")], blobs=_kenny),
    dict(id="atlas", name="Atlas", zip="Playable_Characters_-_Atlas.zip", file="Atlas.obj", kit="mesh", height=47, yaw=30, hang=34,
         textures={"acmat_0": shell, "acmat_1": frame, "acmat_2": eye}, must=[(50, 160, 255), (240, 240, 244), (40, 42, 48)],
         lose=lambda lo, hi: hi[1] > .8 and hi[0] - lo[0] < .02 and hi[2] < -.05, joints=ATLAS, blobs=_atlas, shape=_sturdy,
         radii={"thigh": .06, "shin": .06}),
    dict(id="steve", name="Steve", zip="Playable_Characters_-_Steve.zip", file="steve.dae", kit="mesh", reader=readers.boxes, turn=180,
         height=46, yaw=42, longest=.045, hang=10, textures={"*": vivid(.75, 1.1)}, smooth=1,
         joints=figure(pelvis=.375, waist=.44, neck=.75, top=1, shoulder=(.18, .70), elbow=(.187, .56), wrist=(.187, .43),
                       fingers=(.187, .37), hip=(.0625, .375), knee=(.0625, .19), ankle=(.0625, .05), toe=(.0625, .02, .06)),
         parts={0: ["spine.005"], 1: ["spine.001", "hips"], 2: _belongs("R"), 3: _belongs("L"), 4: _belongs("R", LEG), 5: _belongs("L", LEG)}),
    dict(id="agumon", name="Agumon", zip="Agumon_Classic.zip", file="Agumon.obj", kit="mesh", height=44, yaw=48, longest=.08, hang=28,
         zc=-.03, lose=lambda lo, hi: lo[1] > .76 and .06 < min(abs(lo[0]), abs(hi[0])) and hi[0] - lo[0] < .12,
         shape=_agumon, must=[(20, 140, 70), (236, 240, 240)],
         joints=_placed(figure(pelvis=.30, waist=.38, neck=.58, top=.95, shoulder=(.15, .50), elbow=(.30, .40), wrist=(.43, .315),
                               fingers=(.55, .24), hip=(.12, .28), knee=(.13, .19), ankle=(.14, .09), toe=(.15, .03, .14)),
                        ankle=-.05, elbow=-.05, wrist=-.09, fingers=-.12),
         radii={"upper_arm": .075, "forearm": .08, "hand": .09, "thigh": .07, "shin": .065, "foot": .07, "hips": .15, "spine.001": .14},
         rules=[_head(.605), (dict(y=(.2, .6), z=(-1, -.2), x=(0, .16)), "hips")]),
    dict(id="win95", name="Windows 95 PC", file="Windows95_PC_Robot.glb", kit="skinned", reader=readers.desktop, turn=0, height=46, yaw=34,
         hang=50, cart=16, keep=.60, glint=(34, 34, 38), must=[(96, 184, 246), (232, 96, 40), (240, 208, 40), (56, 168, 72), (36, 36, 40)],
         textures={"None": _screen, "Rubber*": _dark, "Graphite*": _dark, "Warm beige*": lambda t: t * 0 + [208, 196, 172],
                   "Power green": lambda t: t * 0 + [40, 200, 80], "Green*": lambda t: t * 0 + [40, 180, 70],
                   "Blue*": lambda t: t * 0 + [50, 110, 230], "Muted red*": lambda t: t * 0 + [226, 60, 40],
                   "Warm yellow*": lambda t: t * 0 + [244, 206, 40], "*alloy": _ink, "Hydraulic*": _ink}, **PC),
]

for _e in DK + DIDDY:
    _e.setdefault("cart_width", 21 if _e in DK else 18)
