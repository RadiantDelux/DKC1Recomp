"""The characters in the pack. To add one, add an entry: the model, its height and which bone is which."""
import numpy as np
from loaders import names


def paint(body, belly=None, other=None):
    """Colour a mask texture: its blue areas, green areas and red areas each take one colour."""
    def make(tex):
        out = np.zeros_like(tex)
        for channel, colour in ((2, body), (1, belly or body), (0, other or body)):
            out += (tex[..., channel:channel + 1] / 255) * np.array(colour, float)
        return out
    return make


def brighten(gamma):
    """Lift the mid tones of a dim texture so faces still read at sprite size."""
    return lambda tex: 255 * (tex / 255) ** gamma


NAVY, WHITE, ORANGE = (30, 58, 148), (238, 240, 248), (255, 156, 24)
LR, LeftRight = ("l", "r"), ("L", "R")

# name in the menu, file, standing height in game pixels, viewing angle, extra pixels up in a mine cart,
# and for models that need it: which bones are which ("bones"), how far the arms hang from the body ("hang"),
# meshes to leave out ("skip") and recoloured textures ("textures", by material name)
SKINS = [
    dict(id="netanyahu", name="Netanyahu", file="benjamin_netanyahu_rigged.glb", height=62, yaw=58),
    dict(id="crash", name="Crash", file="characterig.glb", height=60, yaw=65, cart=7),
    dict(id="mario", name="Mario", file="mario.zip", model="mario.dae", height=50, yaw=60, cart=11, hang=28,
         skip=["*cap_off*", "*wings*", "*hand_open*", "*hand_cap*", "*peace*"],
         bones={**names("{}_{}", ("left", "right"), upper_arm="upperarm", forearm="forearm", hand="hand",
                        thigh="thigh", shin="leg", foot="foot"), "chest": "spine.001", "head": "spine.005"}),
    dict(id="gordon", cart=8, name="Gordon", file="gordon.glb", height=62, yaw=50, textures={"*": brighten(0.62)},
         bones={**{f"ValveBiped_Bip01_{s}_{theirs}_{n}": f"{ours}.{s}" for ours, theirs, s, n in (
             ("upper_arm", "UpperArm", "L", "044"), ("forearm", "Forearm", "L", "045"), ("hand", "Hand", "L", "046"),
             ("thigh", "Thigh", "L", "088"), ("shin", "Calf", "L", "089"), ("foot", "Foot", "L", "090"),
             ("upper_arm", "UpperArm", "R", "011"), ("forearm", "Forearm", "R", "012"), ("hand", "Hand", "R", "013"),
             ("thigh", "Thigh", "R", "083"), ("shin", "Calf", "R", "084"), ("foot", "Foot", "R", "085"))},
             "ValveBiped_Bip01_Spine_02": "spine.001", "ValveBiped_Bip01_Neck1_06": "spine.005"}),
    dict(id="penguin", seat=10, name="Penguin", file="penguin.zip", model="PlayerPenguin.dae", height=46, yaw=50, cart=13, hang=38,
         bones={**names("{}_{}_jnt", LR, upper_arm="shoulder", forearm="elbow", hand="wrist", thigh="ankle",
                        foot="ball"), "backbone_jnt": "spine.001", "neck_jnt": "spine.005"},
         textures={"VisualMaterial": paint(NAVY, WHITE), "VisualMaterial[56]": paint(NAVY, WHITE),
                   "VisualMaterial1": paint(NAVY), "VisualMaterial[23]": paint(NAVY, other=ORANGE)}),
    dict(id="patrick", name="Patrick", file="patrick.zip", model="patrick_bind.dae", height=56, yaw=50, cart=10, hang=42,
         hide_bones=[f"unnamed.{n:03d}" for n in (15, 16, 17, 18)],          # his eyelids are shut in the file
         bones={f"unnamed.{n:03d}": b for n, b in (
             (2, "spine.001"), (5, "spine.005"), (25, "upper_arm.L"), (27, "forearm.L"), (28, "hand.L"),
             (32, "upper_arm.R"), (34, "forearm.R"), (35, "hand.R"), (40, "thigh.L"), (41, "shin.L"),
             (43, "foot.L"), (44, "thigh.R"), (45, "shin.R"), (47, "foot.R"))}),
    dict(id="wookiee", seat=21, cart=8, name="Wookiee", file="wookiee.zip", model="wookiee-male.gltf", height=62, yaw=50,
         textures={"*": brighten(0.75)},
         bones={**names("{}{}_g", LR, upper_arm="bicep", forearm="forearm", hand="hand", thigh="thigh",
                        shin="shin", foot="foot"), "torso_g": "spine.001", "neck_g": "spine.005"}),
    dict(id="richard", seat=22, name="Richard", file="richard.zip", model="Richard_Gameplay.dae", height=60, yaw=50, cart=11, hang=36, joint_fix=[[100, 0, 0], [0, 0, 100], [0, -100, 0]],
         bones={**names("Bip001 {} {}", LeftRight, upper_arm="UpperArm", forearm="Forearm", hand="Hand",
                        thigh="Thigh", shin="Calf", foot="Foot"), "Bip001 Spine": "spine.001",
                "Bip001 Head": "spine.005"}),
    # an unrigged scan: the joints (x = its left, y = up, z = forward, height 1) are read off its front and side views
    dict(id="lolo", name="Lolo", file="man_wearing_t-shirt_3d_model_T-pose.glb", height=60, yaw=50, cart=10, hang=36,
         textures={"*": brighten(0.8)},
         joints={"pelvis": (0, .46, -.01), "waist": (0, .53, -.01), "neck": (0, .82, -.01), "top": (0, 1.0, 0),
                 "hip.L": (.065, .45, -.02), "knee.L": (.065, .25, -.02), "ankle.L": (.065, .06, -.04), "toe.L": (.09, .015, .09),
                 "hip.R": (-.065, .45, -.02), "knee.R": (-.09, .25, -.02), "ankle.R": (-.115, .06, -.04), "toe.R": (-.13, .015, .07),
                 "shoulder.L": (.14, .775, -.015), "elbow.L": (.33, .78, -.015), "wrist.L": (.46, .775, -.015), "fingers.L": (.525, .77, -.015),
                 "shoulder.R": (-.14, .775, -.015), "elbow.R": (-.33, .78, -.015), "wrist.R": (-.46, .775, -.015), "fingers.R": (-.525, .77, -.015)}),
    dict(id="mbappe", name="Mbappe", file="Footballer_T-pose.glb", height=62, yaw=50, cart=8, hang=36,
         textures={"*": brighten(0.75)},
         joints={"pelvis": (0, .50, 0), "waist": (0, .58, 0), "neck": (0, .82, -.01), "top": (0, 1.0, 0),
                 "hip.L": (.07, .47, 0), "knee.L": (.085, .32, .02), "ankle.L": (.085, .08, .03), "toe.L": (.09, .02, .12),
                 "hip.R": (-.07, .47, 0), "knee.R": (-.075, .32, .02), "ankle.R": (-.08, .08, .03), "toe.R": (-.08, .02, .12),
                 "shoulder.L": (.12, .78, .01), "elbow.L": (.30, .78, .01), "wrist.L": (.43, .78, .01), "fingers.L": (.50, .775, .01),
                 "shoulder.R": (-.12, .78, .01), "elbow.R": (-.30, .78, .01), "wrist.R": (-.43, .78, .01), "fingers.R": (-.50, .775, .01)}),
]


def model_for(skin, folder):
    import build_skin, loaders
    from pathlib import Path
    path = Path(folder) / skin["file"]
    if "joints" in skin:
        import autorig
        return autorig.load(path, skin)
    if "bones" not in skin:
        return build_skin.Model(path)
    return loaders.load(path, dict(skin, file=skin.get("model", skin["file"])))
