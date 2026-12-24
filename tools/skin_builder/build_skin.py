#!/usr/bin/env python3
"""Turn a skinned .glb character into a Donkey Kong skin for DKC1Recomp.

  python build_skin.py characterig.glb --game "C:\\path\\DKC1Recomp-windows-test"

It pre-renders every move into SNES sprite tiles, writes mods/<name>/main.lua and
turns the mod on. The game draws the skin as a real sprite, so scenery layering and
level lighting apply to it. Needs Python 3.8+ with:  pip install numpy pillow

Works with Rigify-style (thigh.L, upper_arm.R...) and Mixamo (mixamorig:LeftArm...) skeletons.
Axes used by the poses: X = the character's left, Y = up, Z = the way it faces.
"""
import argparse, io, json, math, os, struct, types
from pathlib import Path
import numpy as np
from PIL import Image

DTYPE = {5120: np.int8, 5121: np.uint8, 5122: np.int16, 5123: np.uint16, 5125: np.uint32, 5126: np.float32}
NCOMP = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}


def quat_matrix(q):
    x, y, z, w = q
    return np.array([[1-2*(y*y+z*z), 2*(x*y-z*w), 2*(x*z+y*w)],
                     [2*(x*y+z*w), 1-2*(x*x+z*z), 2*(y*z-x*w)],
                     [2*(x*z-y*w), 2*(y*z+x*w), 1-2*(x*x+y*y)]])


def rot(axis, deg):
    a = math.radians(deg); c, s = math.cos(a), math.sin(a)
    m = np.eye(4)
    i, j = {"x": (1, 2), "y": (2, 0), "z": (0, 1)}[axis]
    m[i, i] = m[j, j] = c; m[i, j] = -s; m[j, i] = s
    return m


def shift(v):
    m = np.eye(4); m[:3, 3] = v
    return m


# Mixamo bone names -> the Rigify-style names the poses use.
ALIASES = {"Spine": "spine.001", "Neck": "spine.005"}
for side, s in (("Left", "L"), ("Right", "R")):
    for mixamo, ours in (("UpLeg", "thigh"), ("Leg", "shin"), ("Foot", "foot"),
                         ("Arm", "upper_arm"), ("ForeArm", "forearm"), ("Hand", "hand")):
        ALIASES[side + mixamo] = f"{ours}.{s}"


def bone(node):
    name = node.get("name", "").rsplit("_", 1)[0]
    if name.startswith("mixamorig"):
        name = name.split(":", 1)[-1]
        return ALIASES.get(name, name)
    return name


class Model:
    def __init__(self, path):
        blob = open(path, "rb").read()
        if blob[:4] != b"glTF":
            raise SystemExit(f"{path} is not a .glb file")
        n = struct.unpack_from("<I", blob, 12)[0]
        self.j = json.loads(blob[20:20+n])
        self.bin = blob[20+n+8:]
        self.nodes = self.j["nodes"]
        self.parent = {c: i for i, nd in enumerate(self.nodes) for c in nd.get("children", [])}
        self.skin = self.j["skins"][0]
        self.ibm = self.accessor(self.skin["inverseBindMatrices"]).reshape(-1, 4, 4).transpose(0, 2, 1)
        self.prims = []
        for node in self.nodes:
            if "mesh" not in node or "skin" not in node:
                continue
            for p in self.j["meshes"][node["mesh"]]["primitives"]:
                a = p["attributes"]
                mat = self.j["materials"][p["material"]]["pbrMetallicRoughness"]
                w = self.accessor(a["WEIGHTS_0"]).astype(float)
                self.prims.append(dict(
                    pos=self.accessor(a["POSITION"]).astype(float),
                    uv=self.accessor(a["TEXCOORD_0"]).astype(float),
                    joints=self.accessor(a["JOINTS_0"]).astype(int),
                    weights=w / w.sum(1, keepdims=True),
                    tris=self.accessor(p["indices"]).astype(int).reshape(-1, 3),
                    tex=self.texture(mat)))

    def accessor(self, i):
        a = self.j["accessors"][i]; v = self.j["bufferViews"][a["bufferView"]]
        dt, nc = DTYPE[a["componentType"]], NCOMP[a["type"]]
        start = v.get("byteOffset", 0) + a.get("byteOffset", 0)
        stride = v.get("byteStride", 0) or nc * dt().itemsize
        raw = np.frombuffer(self.bin, np.uint8, (a["count"]-1)*stride + nc*dt().itemsize, start)
        rows = raw[np.arange(a["count"])[:, None]*stride + np.arange(nc*dt().itemsize)]
        out = np.frombuffer(rows.tobytes(), dt).reshape(a["count"], nc)
        if a.get("normalized"):
            out = out / np.iinfo(dt).max
        return out

    def texture(self, mat):
        if "baseColorTexture" not in mat:
            c = mat.get("baseColorFactor", [1, 1, 1, 1])
            return np.array([[np.array(c[:3])*255]], float)
        src = self.j["textures"][mat["baseColorTexture"]["index"]]["source"]
        v = self.j["bufferViews"][self.j["images"][src]["bufferView"]]
        start = v.get("byteOffset", 0)
        return np.asarray(Image.open(io.BytesIO(self.bin[start:start+v["byteLength"]])).convert("RGB"), float)

    def local(self, nd):
        if "matrix" in nd:
            return np.array(nd["matrix"], float).reshape(4, 4).T
        m = np.eye(4)
        m[:3, :3] = quat_matrix(nd.get("rotation", [0, 0, 0, 1])) * np.array(nd.get("scale", [1, 1, 1]))
        m[:3, 3] = nd.get("translation", [0, 0, 0])
        return m

    def arm_fix(self):
        """T-pose rigs: how far to turn each upper arm so that a zero pose means arms hanging."""
        # joint positions of the unposed skeleton (the bind matrices can be in another space, Z-up for one)
        rest = {bone(self.nodes[i]): m[:3, 3] for i, m in self.world({}, {}).items()}
        fix = {}
        for side, sign in (("L", 1), ("R", -1)):
            a, b = rest.get("upper_arm." + side), rest.get("forearm." + side)
            if a is None or b is None:
                continue
            d = (b - a) / np.linalg.norm(b - a)
            from_down = math.degrees(math.acos(np.clip(-d[1], -1, 1)))
            if from_down > 30:
                fix["upper_arm." + side] = -sign * (from_down - 14)
        return fix

    def posed(self, pose):
        """pose: {bone-name-prefix: [(axis, degrees), ...]}, rotations about the joint in character axes."""
        fix = self.arm_fix()
        if fix:
            # second pass: A/T-pose rigs often rest with bent elbows, so straighten them
            at = {bone(self.nodes[i]): m[:3, 3] for i, m in self.world({}, fix).items()}
            for s in "LR":
                a, b, c = (at.get(f"{n}.{s}") for n in ("upper_arm", "forearm", "hand"))
                if a is None or b is None or c is None:
                    continue
                pitch = lambda d: math.degrees(math.atan2(d[2], -d[1]))   # forward of straight down
                fix["forearm." + s] = [("x", pitch(c - b) - pitch(b - a))]
        glob = self.glob = self.world(pose, fix)
        mats = np.array([glob[n] @ self.ibm[k] for k, n in enumerate(self.skin["joints"])])
        out = []
        for p in self.prims:
            h = np.c_[p["pos"], np.ones(len(p["pos"]))]
            m = (mats[p["joints"]] * p["weights"][:, :, None, None]).sum(1)
            out.append(np.einsum("nij,nj->ni", m, h)[:, :3])
        return out

    def world(self, pose, fix):
        """World matrix of every node with the arm correction and the pose applied."""
        glob = {}
        def visit(i, pm):
            m = pm @ self.local(self.nodes[i])
            name = bone(self.nodes[i])
            if name in fix:
                turns = fix[name] if isinstance(fix[name], list) else [("z", fix[name])]
                p = m[:3, 3].copy()
                for axis, deg in turns:
                    m = shift(p) @ rot(axis, deg) @ shift(-p) @ m
            if name in pose:
                p = m[:3, 3].copy()
                d = np.eye(4)
                for axis, deg in pose[name]:
                    d = (deg if axis == "m" else rot(axis, deg)) @ d
                m = shift(p) @ d @ shift(-p) @ m
            glob[i] = m
            for c in self.nodes[i].get("children", []):
                visit(c, m)
        for r in self.j["scenes"][0]["nodes"]:
            visit(r, np.eye(4))
        return glob


LIGHT = np.array([0.35, 0.75, 0.6]); LIGHT /= np.linalg.norm(LIGHT)


def c_raster():
    """raster.c compiled on the spot if there is a C compiler (much faster); otherwise None."""
    import ctypes, shutil, subprocess, sys, tempfile
    src, cc = Path(__file__).with_name("raster.c"), shutil.which("gcc") or shutil.which("clang") or shutil.which("cc")
    if not (src.exists() and cc) or sys.platform == "win32":
        return None
    out = Path(tempfile.gettempdir()) / f"skin_raster_{os.getpid()}.so"
    subprocess.run([cc, "-O3", "-march=native", "-shared", "-fPIC", str(src), "-o", str(out), "-lm"], check=True)
    fn = ctypes.CDLL(str(out)).raster
    out.unlink()
    return fn


C_RASTER = c_raster()


def rasterize(model, verts, yaw, scale, size, anchor, spin=0.0, roll=0.0, centre_y=0.0):
    """Orthographic render. anchor = pixel where the character's origin (between the feet) lands."""
    img = np.zeros((size, size, 3)); depth = np.full((size, size), -1e18); alpha = np.zeros((size, size), bool)
    view = rot("x", 6) @ rot("y", yaw + spin)
    for prim, v in zip(model.prims, verts):
        q = v @ view[:3, :3].T
        if roll:   # somersault in the screen plane
            c = np.array([0, centre_y, 0])
            q = (q - c) @ rot("z", roll)[:3, :3].T + c
        sx = anchor[0] + q[:, 0]*scale
        sy = anchor[1] - q[:, 1]*scale
        tex = prim["tex"]; th, tw = tex.shape[:2]
        if C_RASTER:
            import ctypes
            d = lambda a: np.ascontiguousarray(a, np.float64)
            vc = prim.get("vcol")
            args = [np.ascontiguousarray(prim["tris"], np.int32), d(sx), d(sy), d(q), d(prim["uv"]),
                    None if vc is None else d(vc), d(tex[..., :3])]
            ptr = lambda a: None if a is None else a.ctypes.data_as(ctypes.c_void_p)
            C_RASTER(len(prim["tris"]), *map(ptr, args), th, tw, size, ptr(d(LIGHT)), ptr(img), ptr(depth), ptr(alpha))
            continue
        for t in prim["tris"]:
            x, y = sx[t], sy[t]
            x0, x1 = max(int(x.min()), 0), min(int(x.max())+1, size-1)
            y0, y1 = max(int(y.min()), 0), min(int(y.max())+1, size-1)
            if x1 < x0 or y1 < y0:
                continue
            den = (y[1]-y[2])*(x[0]-x[2]) + (x[2]-x[1])*(y[0]-y[2])
            if abs(den) < 1e-9:
                continue
            gx, gy = np.meshgrid(np.arange(x0, x1+1)+0.5, np.arange(y0, y1+1)+0.5)
            a = ((y[1]-y[2])*(gx-x[2]) + (x[2]-x[1])*(gy-y[2])) / den
            b = ((y[2]-y[0])*(gx-x[2]) + (x[0]-x[2])*(gy-y[2])) / den
            c = 1 - a - b
            z = a*q[t[0], 2] + b*q[t[1], 2] + c*q[t[2], 2]
            hit = (a >= -1e-6) & (b >= -1e-6) & (c >= -1e-6) & (z > depth[y0:y1+1, x0:x1+1])
            if not hit.any():
                continue
            nrm = np.cross(q[t[1]]-q[t[0]], q[t[2]]-q[t[0]])
            nrm /= np.linalg.norm(nrm) + 1e-12
            if nrm[2] < 0:
                nrm = -nrm
            light = 0.55 + 0.6*max(0.0, float(nrm @ LIGHT))
            ys, xs = np.nonzero(hit)
            if prim.get("vcol") is not None:       # colour stored on the vertices (meshes without a usable texture)
                vc = prim["vcol"]
                rgb = a[hit, None]*vc[t[0]] + b[hit, None]*vc[t[1]] + c[hit, None]*vc[t[2]]
                img[ys+y0, xs+x0] = np.clip(rgb*light, 0, 255)
            else:
                uv = a[hit, None]*prim["uv"][t[0]] + b[hit, None]*prim["uv"][t[1]] + c[hit, None]*prim["uv"][t[2]]
                tx = (np.mod(uv[:, 0], 1)*tw).astype(int) % tw
                ty = (np.mod(uv[:, 1], 1)*th).astype(int) % th
                img[ys+y0, xs+x0] = np.clip(tex[ty, tx]*light, 0, 255)
            depth[ys+y0, xs+x0] = z[hit]; alpha[ys+y0, xs+x0] = True
    return img, alpha


# ---------------------------------------------------------------- animations
def limbs(legL=(0, 0), legR=(0, 0), armL=(0, 0, 0), armR=(0, 0, 0), lean=0, head=0):
    """leg = (hip swing forward, knee bend); arm = (swing forward, raise sideways, elbow bend)."""
    p = {}
    for s, (hip, knee) in (("L", legL), ("R", legR)):
        p["thigh." + s] = [("x", -hip)]
        p["shin." + s] = [("x", knee)]
        p["foot." + s] = [("x", -(knee - hip) * 0.6)]
    for s, sign, (fwd, out, elbow) in (("L", 1, armL), ("R", -1, armR)):
        p["upper_arm." + s] = [("z", sign * out), ("x", -fwd)]
        p["forearm." + s] = [("x", -elbow)]
    if lean:
        p["spine.001"] = [("x", lean)]
    if head or lean:
        p["spine.005"] = [("x", head - lean * 0.7)]
    return p


def cycle(n, fn):
    return [fn(2 * math.pi * i / n) for i in range(n)]


def F(pose, **kw):
    return dict(pose=pose, **kw)


# Where a rider's hands go: on the animal's head, ahead of the hips. In game pixels as seen on screen.
REACH_FORWARD, REACH_UP = 19, 1
REACH_STRETCH = 1.6             # short arms may be drawn this much longer to get there


def reach(model, pose, yaw, scale):
    """The pose with both arms aimed (and if need be lengthened) so that the hands rest on the animal's head."""
    pose = dict(pose)
    model.posed(pose)
    at = {bone(model.nodes[i]): m[:3, 3].copy() for i, m in model.glob.items()}
    hips = (at["thigh.L"] + at["thigh.R"]) / 2
    forward = REACH_FORWARD / scale / max(math.sin(math.radians(abs(yaw))), 0.5)
    for side, sign in (("L", 1), ("R", -1)):
        shoulder, hand = at.get("upper_arm." + side), at.get("hand." + side)
        if shoulder is None or hand is None:
            continue
        target = hips + np.array([sign * 3 / scale, REACH_UP / scale, forward])
        have, want = hand - shoulder, target - shoulder
        a, b = have / np.linalg.norm(have), want / np.linalg.norm(want)
        v, c = np.cross(a, b), float(a @ b)
        k = np.array([[0, -v[2], v[1]], [v[2], 0, -v[0]], [-v[1], v[0], 0]])
        turn, stretch = np.eye(4), np.eye(4)
        turn[:3, :3] = np.eye(3) + k + k @ k / max(1 + c, 1e-3)
        longer = min(max(np.linalg.norm(want) / np.linalg.norm(have), 1.0), REACH_STRETCH)
        stretch[:3, :3] += (longer - 1) * np.outer(b, b)
        name = "upper_arm." + side
        pose[name] = pose.get(name, []) + [("m", turn), ("m", stretch)]
    return pose


def astride_parts(model, verts, yaw):
    """For a rider: (the model without the leg on the far side of the animal, the model cut down to the near
    leg, height of the hips)."""
    view = (rot("x", 6) @ rot("y", yaw))[:3, :3]

    def joints(top):                    # the skin joints on a bone and everything that hangs from it
        under, todo = set(), [top]
        while todo:
            i = todo.pop()
            under.add(i)
            todo += model.nodes[i].get("children", [])
        return [k for k, n in enumerate(model.skin["joints"]) if n in under]

    def share(p, wanted):
        return (p["weights"] * np.isin(p["joints"], wanted)).sum(1)

    legs = []
    for side in "LR":
        top = next((i for i, nd in enumerate(model.nodes) if bone(nd) == "thigh." + side), None)
        if top is None:
            return None
        wanted = joints(top)
        depth = [z for p, v in zip(model.prims, verts) for z in (v[share(p, wanted) > 0.5] @ view.T)[:, 2]]
        legs.append((np.mean(depth) if depth else 0, wanted, (model.glob[top][:3, 3] @ view.T)[1]))
    (_, far, _), (_, near, hip) = sorted(legs, key=lambda leg: leg[0])

    def keep(test):
        return types.SimpleNamespace(prims=[dict(p, tris=p["tris"][test(p)]) for p in model.prims])

    return (keep(lambda p: share(p, far)[p["tris"]].mean(1) <= 0.35),
            keep(lambda p: share(p, near)[p["tris"]].mean(1) > 0.35), hip)


def animations():
    s, c = math.sin, math.cos
    A = {}
    A["idle"] = cycle(8, lambda t: F(limbs((4, 8), (-4, 6), (3*s(t), 6+4*s(t), 12), (-3*s(t), 6+4*s(t), 12),
                                          lean=4+3*s(t), head=4*s(t))))
    A["walk"] = cycle(10, lambda t: F(limbs((28*s(t), 8+32*max(0, c(t))), (-28*s(t), 8+32*max(0, -c(t))),
                                           (-30*s(t), 8, 20), (30*s(t), 8, 20), lean=10)))
    A["run"] = cycle(10, lambda t: F(limbs((55*s(t), 15+85*max(0, c(t))), (-55*s(t), 15+85*max(0, -c(t))),
                                          (-65*s(t), 14, 75), (65*s(t), 14, 75), lean=24)))
    # DK's jump arc: push off, stretch upwards, tuck at the top, reach for the ground
    A["jump"] = [F(limbs((45, 80), (20, 60), (-40, 20, 30), (-40, 20, 30), lean=22)),
                 F(limbs((15, 20), (-20, 35), (165, 20, 10), (30, 35, 30), lean=6)),
                 F(limbs((65, 100), (20, 70), (150, 30, 30), (60, 45, 40), lean=14)),
                 F(limbs((85, 120), (60, 105), (80, 75, 30), (80, 75, 30), lean=20)),
                 F(limbs((45, 55), (15, 35), (120, 70, 25), (120, 70, 25), lean=10)),
                 F(limbs((35, 30), (10, 20), (60, 80, 25), (60, 80, 25), lean=8, head=8))]
    A["land"] = [F(limbs((55, 100), (45, 90), (35, 35, 40), (35, 35, 40), lean=28))]
    # DK's roll: a tight forward somersault along the ground
    A["roll"] = [F(limbs((115, 140), (100, 135), (55, 20, 100), (55, 20, 100), lean=60, head=30), roll=i*45)
                 for i in range(8)]
    A["duck"] = [F(limbs((85, 135), (75, 130), (50, 25, 80), (50, 25, 80), lean=45))]
    A["hurt"] = [F(limbs((50, 70), (20, 40), (60, 100, 30), (-30, 100, 30), lean=-15), roll=i*60) for i in range(6)]
    A["victory"] = cycle(8, lambda t: F(limbs((20*max(0, s(t)), 40*max(0, s(t))), (20*max(0, -s(t)), 40*max(0, -s(t))),
                                             (20, 140+25*s(t), 25), (20, 140-25*s(t), 25)), lift=5*abs(s(t))))
    # DK's hand slap: down in a squat, the hands hit the ground in turn
    A["slap"] = cycle(10, lambda t: F(limbs((80, 130), (65, 125),
                                           (75+100*max(0, s(t)), 18, 5+20*max(0, s(t))),
                                           (75+100*max(0, -s(t)), 18, 5+20*max(0, -s(t))), lean=62)))
    A["swim"] = cycle(8, lambda t: F(limbs((28*s(t), 20), (-28*s(t), 20), (90+80*s(t), 30, 20), (90+80*s(t), 30, 20),
                                          lean=0, head=-40), roll=70))
    # astride: thighs apart and forward, shins hanging down the animal's sides
    def astride(t):
        p = limbs((68, 72), (68, 72), (60, 8, 12+4*s(t)), (60, 8, 12+4*s(t)), lean=28)
        for side, sign in (("L", 1), ("R", -1)):
            p["thigh." + side] = [("z", sign*24)] + p["thigh." + side]
        return F(p)
    A["ride"] = cycle(4, astride)
    # in a mine cart only the head and chest show, tipped with the track (see CART_TILT in the mod)
    A["cart"] = [F(limbs((80, 85), (72, 80), (35, 12, 75), (35, 12, 75), lean=16), tilt=t) for t in (0, 18, 30, -18, -30)]
    A["carry"] = cycle(8, lambda t: F(limbs((26*s(t), 8+30*max(0, c(t))), (-26*s(t), 8+30*max(0, -c(t))),
                                           (165, 20, 15), (165, 20, 15), lean=4)))
    A["hold"] = [A["carry"][0]]
    A["pickup"] = [F(limbs((60, 100), (50, 95), (60, 15, 10), (60, 15, 10), lean=50))]
    A["throw"] = [F(limbs((-10, 15), (30, 35), (x, 20, e), (x, 20, e), lean=l))
                  for x, e, l in ((185, 45, -12), (130, 20, 5), (75, 5, 22))]
    A["rope"] = cycle(4, lambda t: F(limbs((45+25*s(t), 80), (45-25*s(t), 80),
                                          (165+12*s(t), 8, 25), (165-12*s(t), 8, 25))))
    # The three routines below follow Donkey Kong frame for frame; see FOLLOW in the mod.
    # Losing a life: startled, thrown onto his back, sits up and scratches his head.
    fall = [(-20, (55, 30), (20, 50), 165, 8), (-38, (70, 40), (35, 60), 155, 8), (-55, (80, 50), (50, 70), 145, 6),
            (-70, (90, 50), (65, 70), 135, 4), (-82, (95, 45), (75, 65), 125, 2), (-90, (100, 40), (80, 70), 120, 0),
            (-95, (80, 20), (110, 60), 110, 0), (-90, (70, 30), (60, 60), 90, 0), (-90, (60, 100), (50, 90), 60, 0),
            (-90, (20, 30), (10, 20), 25, 0)]
    A["die"] = [F(limbs((30, 40), (-25, 50), (40, 115, 30), (20, 115, 30), lean=-12, head=-12), yaw=20)]
    A["die"] += [F(limbs(l, r, (a, 35, 25), (a - 25, 55, 40), lean=-6), roll=t, lift=h) for t, l, r, a, h in fall]
    sit = lambda lean, arm, other, head: F(with_arm(limbs((100, 35), (112, 80), other, (0, 0, 0), lean=lean, head=head),
                                                    "R", *arm), yaw=45)
    A["die"] += [sit(-18, (60, 40), (20, 25, 30), 12), sit(0, (95, 90), (30, 15, 45), 15),
                 sit(8, (105, 125), (35, 10, 50), 12)]
    A["die"] += [sit(8, (105, 132 + d), (35, 10, 50), 8 + d // 2) for d in (-8, 4, 12, 0)]
    # A bonus lost: stands up, throws his head back to wail, then hangs it.
    A["sad"] = [F(limbs((10, 20), (-6, 14), (a, out, e), (a, out, e), lean=l, head=h), yaw=y)
                for l, h, a, out, e, y in ((24, 0, 20, 8, 20, 55), (14, -8, 10, 10, 20, 45), (0, -22, 0, 18, 25, 35),
                                           (-10, -34, -10, 30, 40, 25), (-10, -34, 10, 35, 60, 20),
                                           (-4, -14, 15, 20, 35, 16), (10, 22, 8, 8, 8, 12), (18, 36, 6, 4, 4, 10),
                                           (22, 42, 4, 3, 3, 10), (20, 38, 4, 3, 3, 10))]
    # Despair: hands to his mouth, over his ears, over his eyes, then on top of his head.
    def both(lean, fwd, out, bend, head=0, yaw=15, inward=0):
        p = limbs((12, 24), (-6, 16), (fwd, 0, inward), (fwd, 0, inward), lean=lean, head=head)
        for side in "LR":
            if out:
                with_arm(p, side, out, bend, fwd)
        return F(p, yaw=yaw)
    A["fret"] = [both(40, 40, 0, 0, 0, 55, 10), both(28, 35, 0, 0, 0, 40, 30),
                 both(10, 45, 0, 0, 10, 20, 125), both(8, 50, 0, 0, 14, 15, 132), both(12, 46, 0, 0, 16, 15, 128),
                 both(6, 52, 0, 0, 10, 15, 135),
                 both(4, 35, 65, 100, 5), both(0, 10, 88, 125), both(4, 10, 92, 130, 10), both(0, 10, 85, 122),
                 both(14, 40, 0, 0, 15, 15, 75), both(14, 80, 25, 110, 30), both(4, 20, 120, 110, 15),
                 both(0, 10, 140, 105), both(-2, 10, 145, 100, -5), both(-6, 0, 158, 80, -8)]
    return A


def diddy_animations():
    """Diddy Kong's moves. Most reuse the ones above; he has a cartwheel, carries barrels in front and stamps."""
    s = math.sin
    D, A = animations(), {}
    A["idle"] = D["idle"]
    A["front"] = [F(D["idle"][0]["pose"], yaw=0)]
    for name in ("walk", "run", "jump", "land", "roll"):
        A[name] = D[name]
    # hands and feet out like the spokes of a wheel, turning while facing the player
    wheel = limbs((0, 8), (0, 8), (0, 140, 10), (0, 140, 10))
    for side, sign in (("L", 1), ("R", -1)):
        wheel["thigh." + side] = [("z", sign*34)] + wheel["thigh." + side]
    A["cartwheel"] = [F(wheel, roll=i*45, yaw=12) for i in range(8)]
    A["duck"], A["hurt"] = D["duck"], D["hurt"]
    # losing a life, in step with Diddy's own 17 pictures: thrown down, then sits dazed with his hands by his head
    def dazed(i):
        sway = s(math.tau*i/4)
        p = limbs((92, 12), (92, 12), (20+10*sway, 135, 95), (20-10*sway, 135, 95), lean=-12, head=9*sway)
        for side, sign in (("L", 1), ("R", -1)):
            p["thigh." + side] = [("z", sign*34)] + p["thigh." + side]
        return F(p, yaw=18)
    A["die"] = D["die"][:8] + [D["die"][11]] + [dazed(i) for i in range(8)]
    A["victory"] = D["victory"]
    A["cheer"] = cycle(8, lambda t: F(limbs((6, 14), (-6, 14), (10, 150+22*s(t), 20+25*s(t)),
                                           (10, 150-22*s(t), 20-25*s(t)), head=6*s(t)), yaw=20, lift=2*abs(s(t))))
    A["dance"] = cycle(8, lambda t: F(limbs((35*max(0, s(t)), 60*max(0, s(t))), (35*max(0, -s(t)), 60*max(0, -s(t))),
                                           (40+50*s(t), 40, 70), (40-50*s(t), 40, 70), lean=8*s(t), head=-8*s(t)),
                                     yaw=25+25*s(t), lift=2*abs(s(t))))
    A["sit"] = cycle(4, lambda t: F(limbs((95, 20), (88, 35), (-20+6*s(t), 20, 15), (-20-6*s(t), 20, 15),
                                        lean=-10, head=6+6*s(t)), yaw=40))
    # a bonus lost: clutches his head, flings his arms down, then stamps one foot after the other
    A["sad"] = [F(limbs((8, 16), (-6, 14), (20, 125, 100), (20, 125, 100), lean=-6, head=-14), yaw=30),
                F(limbs((35, 70), (10, 25), (30, 20, 10), (30, 20, 10), lean=30, head=20), yaw=30)]
    for i in range(10):
        up = (1, 1, 0.4, 0, 0)[i % 5]
        left, right = (up, 0) if i < 5 else (0, up)
        A["sad"].append(F(limbs((70*left, 8+95*left), (70*right, 8+95*right), (-18, 22, 35), (-18, 22, 35),
                               lean=14+10*(1-up), head=12 if i % 2 else 4), yaw=30 + (8 if i % 2 else -8)))
    for name in ("swim", "ride", "cart"):
        A[name] = D[name]
    front = lambda t: F(limbs((26*s(t), 8+30*max(0, math.cos(t))), (-26*s(t), 8+30*max(0, -math.cos(t))),
                             (80, 6, 30), (80, 6, 30), lean=-4))
    A["carry"] = cycle(8, front)
    A["hold"] = [F(limbs((10, 16), (-8, 14), (80, 6, 30), (80, 6, 30), lean=-4))]
    A["pickup"] = [F(limbs((55, 95), (45, 90), (55, 8, 15), (55, 8, 15), lean=42))]
    A["throw"] = [F(limbs((-10, 15), (30, 35), (x, 12, e), (x, 12, e), lean=l))
                  for x, e, l in ((45, 95, -14), (85, 40, 8), (70, 5, 24))]
    A["rope"] = D["rope"]
    return A


def with_arm(p, side, out, bend, fwd=0):
    """Raise one arm sideways by `out` degrees and fold the forearm on in the same plane, towards the head."""
    sign = 1 if side == "L" else -1
    p["upper_arm." + side] = [("z", sign * out), ("x", -fwd)]
    p["forearm." + side] = [("z", sign * bend), ("x", -fwd / 2)]
    return p


CART_KEEP = 0.6                     # how much of the seated figure shows above the floor of a mine cart
CENTRED = {"hurt", "swim", "cartwheel"}          # rotate about the middle instead of standing on the ground
CELL, COLS, FOOT_X, FOOT_Y = 96, 10, 48, 84
KONG_TILES, RIDER_TILES = 64, 32    # sprite memory the game sets aside for Donkey Kong
OUTLINE = (24, 8, 8)
DK_PALETTE = (0x0043, 0x0088, 0x00cc, 0x0111, 0x0155, 0x0198, 0x01da, 0x001f,   # his colours 1..15
              0x0010, 0x00d3, 0x3a1f, 0x4a9f, 0x5f1f, 0x6f9f, 0x7fff)
SS = 5                              # supersampling
SEAT = 16                           # a rider's hips sit this many pixels above the line his feet are placed on


def render_sheets(model, out_dir, height, yaw, colors, seat=SEAT, moves=animations, room=KONG_TILES):
    rest = np.concatenate(model.posed({}))
    scale = height / (rest[:, 1].max() - rest[:, 1].min())
    anims = moves()
    frames = [(name, fr) for name, seq in anims.items() for fr in seq]
    rows = math.ceil(len(frames) / COLS)
    if rows * CELL > 2048:
        raise SystemExit("too many frames")
    cells, legs = {"right": []}, {}
    for name, fr in frames:
        pose = fr["pose"]
        sits = name == "ride" and getattr(model, "sits", False)    # a robe: no legs to put either side
        if sits:
            pose = moves()["idle"][0]["pose"]
        model.solid = name == "ride"                # a paper-thin character turns solid to sit astride
        if name == "ride":
            yaw_here = fr.get("yaw", max(yaw, 50))
            fr = dict(fr, yaw=yaw_here)
            pose = reach(model, pose, yaw_here, scale)
        verts = model.posed(pose)
        for side, sign in (("right", 1),):          # facing left is the hardware's mirror
            every = np.concatenate(verts)
            mid = (every[:, 1].min() + every[:, 1].max()) / 2
            args = dict(yaw=sign*fr.get("yaw", yaw), spin=sign*fr.get("spin", 0), roll=-sign*fr.get("roll", 0), centre_y=mid)
            W = CELL * SS
            # first pass to find where the lowest pixel falls, second pass to stand it on the ground line
            _, mask = rasterize(model, verts, scale=scale*SS, size=W, anchor=(FOOT_X*SS, W//2+100), **args)
            ys = np.nonzero(mask)[0]
            low, high = ys.max() + 1, ys.min()
            if name == "cart":          # stand the cut-off line, not the feet, on the ground line
                line = high + round(height * getattr(model, "cart_keep", CART_KEEP)) * SS
                ay = W//2 + 100 + FOOT_Y*SS - line
            elif sits:
                ay = W//2 + 100 + (FOOT_Y - (seat - 6))*SS - low
            elif name in CENTRED:
                ay = W//2 + 100 + (FOOT_Y - height/2)*SS - (low + high)/2
            else:
                ay = W//2 + 100 + (FOOT_Y - fr.get("lift", 0))*SS - low
            leg = astride_parts(model, verts, args["yaw"]) if name == "ride" and not sits else None
            if leg:                     # a rider is placed by his hips, not his feet
                ay = (FOOT_Y - seat)*SS + leg[2]*scale*SS
            img, mask = rasterize(leg[0] if leg else model, verts, scale=scale*SS, size=W, anchor=(FOOT_X*SS, ay), **args)
            if name == "cart":
                mask[FOOT_Y*SS:] = False
                reach_out = getattr(model, "cart_width", CELL)        # long arms and tails stay inside the cart
                mask[:, :max(0, (FOOT_X - reach_out)*SS)] = False
                mask[:, (FOOT_X + reach_out)*SS:] = False
                turn = lambda a: np.array(Image.fromarray(a).rotate(fr["tilt"], Image.NEAREST,
                                                                    center=(FOOT_X*SS, FOOT_Y*SS)))
                img = turn(np.clip(img * mask[:, :, None], 0, 255).astype(np.uint8)).astype(float)
                mask = turn(mask.astype(np.uint8)) > 0
            small = lambda a: a.reshape(CELL, SS, CELL, SS, -1).mean((1, 3))
            cover = small(mask[:, :, None].astype(float))[:, :, 0]
            rgb = small(img * mask[:, :, None]) / np.maximum(cover, 1e-6)[:, :, None]
            cells[side].append((np.clip(rgb, 0, 255).astype(np.uint8), cover >= 0.42))
            if leg:                     # which pixels belong to the leg that hangs in front of the animal
                _, only = rasterize(leg[1], verts, scale=scale*SS, size=W, anchor=(FOOT_X*SS, ay), **args)
                legs[len(cells[side]) - 1] = small(only[:, :, None].astype(float))[:, :, 0] >= 0.42

    # One shared SNES-style palette: `colors` shades snapped to 15-bit colour, plus an outline.
    pixels = np.concatenate([rgb[m] for side in cells.values() for rgb, m in side])
    strip = Image.fromarray(np.unique(pixels, axis=0)[None, :, :])
    always = np.array(getattr(model, "must", ()), float).reshape(-1, 3)      # small but telling: eyes, a hair colour
    colors -= len(always)
    pal = np.array(strip.quantize(colors, method=Image.Quantize.MEDIANCUT).getpalette()[:colors*3]).reshape(-1, 3)
    # Refine with k-means, damping large flat areas so small ones (skin, eyes) keep their own shades.
    uniq, count = np.unique(pixels, axis=0, return_counts=True)
    uniq, weight, pal = uniq.astype(float), count**0.3, pal.astype(float)
    for _ in range(12):
        near = ((uniq[:, None] - np.concatenate([pal, always])[None])**2 * [3, 4, 2]).sum(-1).argmin(1)
        for k in range(len(pal)):
            if (near == k).any():
                pal[k] = np.average(uniq[near == k], axis=0, weights=weight[near == k])
    pal = np.concatenate([pal, always])
    pal = (pal.astype(int) >> 3) * 255 // 31
    out_dir.mkdir(parents=True, exist_ok=True)
    palette = [OUTLINE] + [tuple(int(v) for v in c) for c in pal]       # colour numbers 1..15
    preview = np.zeros((rows*CELL, COLS*CELL, 4), np.uint8)
    pictures = []
    for i, (rgb, m) in enumerate(cells["right"]):
        near = ((rgb[:, :, None, :].astype(int) - pal[None, None])**2 * [3, 4, 2]).sum(-1).argmin(-1)
        if frames[i][0] == "cart":
            m = despeckle(m)
        m = m.copy(); m[[0, -1]] = False; m[:, [0, -1]] = False      # the outline must not wrap round to the other side
        idx = np.where(m, near + 2, 0)
        outline(idx, m)
        if i in legs:                   # an outline round the rider's near leg, so it reads against the body
            leg = legs[i] & m
            front = np.where(leg, idx, 0)
            outline(front, leg)
            idx = np.where(front > 0, front, idx)
        y, x = divmod(i, COLS)
        rgba = np.array([(0, 0, 0, 0)] + [c + (255,) for c in palette] + [(0, 0, 0, 0)]*(15-len(palette)), np.uint8)
        preview[y*CELL:(y+1)*CELL, x*CELL:(x+1)*CELL] = rgba[idx]
        pictures.append(idx)
    Image.fromarray(preview, "RGBA").save(out_dir / "preview.png")
    table, start = {}, 0
    for name, seq in anims.items():
        table[name] = (start, len(seq))
        start += len(seq)
    packed = []
    for i, idx in enumerate(pictures):
        name = frames[i][0]
        limit = RIDER_TILES if name == "ride" else room
        for _ in range(12):
            try:
                packed.append(pack(idx, limit, name))
                break
            except SystemExit:                  # a wide character: draw just this picture a little smaller
                idx = shrink(idx, 0.95)
        else:
            packed.append(pack(idx, limit, name))
    return table, packed, palette


def outline(idx, m):
    grow = m.copy()
    for axis, d in ((0, 1), (0, -1), (1, 1), (1, -1)):
        grow |= np.roll(m, d, axis)
    idx[grow & ~m] = 1


def despeckle(m, least=8):
    """Drop crumbs left beside a cut-off figure (a finger or a toe poking past the cart)."""
    left, out = set(zip(*np.nonzero(m))), np.zeros_like(m)
    while left:
        piece, todo = [], [left.pop()]
        while todo:
            y, x = todo.pop()
            piece.append((y, x))
            for n in ((y+1, x), (y-1, x), (y, x+1), (y, x-1), (y+1, x+1), (y-1, x-1), (y+1, x-1), (y-1, x+1)):
                if n in left:
                    left.remove(n); todo.append(n)
        if len(piece) >= least:
            for y, x in piece:
                out[y, x] = True
    return out


def shrink(idx, by):
    """Scale a picture of colour numbers about the point between the feet."""
    small = Image.fromarray(idx.astype(np.uint8)).transform(
        (CELL, CELL), Image.AFFINE, (1/by, 0, FOOT_X*(1 - 1/by), 0, 1/by, FOOT_Y*(1 - 1/by)), Image.NEAREST)
    return np.array(small).astype(idx.dtype)


def tile_words(t):
    """8x8 colour numbers -> the SNES's 4-bitplane format (16 words)."""
    bits = 1 << np.arange(7, -1, -1)
    plane = [(((t >> p) & 1) * bits).sum(1) for p in range(4)]
    return [int(plane[0][y] | plane[1][y] << 8) for y in range(8)] + \
           [int(plane[2][y] | plane[3][y] << 8) for y in range(8)]


def pack(idx, limit, name):
    """Cut one picture into 16x16 and 8x8 hardware sprites that fit in `limit` tiles."""
    ys, xs = np.nonzero(idx)
    best = None
    for ox in range(8):
        for oy in range(8):
            x0, y0 = xs.min() - ox, ys.min() - oy
            pad = np.zeros((idx.shape[0] + 32, idx.shape[1] + 32), int)
            pad[16:16+idx.shape[0], 16:16+idx.shape[1]] = idx
            cut = pad[y0+16:, x0+16:]
            h = (ys.max() - y0) // 8 + 1
            w = (xs.max() - x0) // 8 + 1
            full = np.zeros((h + 1, w + 1), bool)
            for cy in range(h):
                for cx in range(w):
                    full[cy, cx] = cut[cy*8:cy*8+8, cx*8:cx*8+8].any()
            big, small = [], []
            for cy in range(h):
                for cx in range(w):
                    if full[cy:cy+2, cx:cx+2].sum() >= 3:
                        big.append((cx, cy)); full[cy:cy+2, cx:cx+2] = False
            small = [(cx, cy) for cy in range(h) for cx in range(w) if full[cy, cx]]
            cost = (4*len(big) + len(small), len(big) + len(small))
            if best is None or cost < best[0]:
                best = (cost, x0, y0, big, small, cut)
    cost, x0, y0, big, small, cut = best
    if cost[0] > limit:
        raise SystemExit(f"the '{name}' pose needs {cost[0]} tiles and only {limit} fit; use a smaller --height")
    parts, tiles, used = [], {}, set()
    def take(cx, cy, tile):
        tiles[tile] = tile_words(cut[cy*8:cy*8+8, cx*8:cx*8+8])
        used.add(tile)
    for n, (cx, cy) in enumerate(big):          # a 16x16 sprite uses tiles t, t+1, t+16, t+17
        t = (n // 8) * 32 + (n % 8) * 2
        for dx, dy in ((0, 0), (1, 0), (0, 1), (1, 1)):
            take(cx+dx, cy+dy, t + dx + 16*dy)
        parts.append((x0 + cx*8 - FOOT_X, y0 + cy*8 - FOOT_Y, 16, t))
    spare = (t for t in range(limit) if t not in used)
    for cx, cy in small:
        t = next(spare)
        take(cx, cy, t)
        parts.append((x0 + cx*8 - FOOT_X, y0 + cy*8 - FOOT_Y, 8, t))
    return [int(v) for part in parts for v in part], tiles


# ---------------------------------------------------------------- the Lua mod
LUA = r"""-- name: %(title)s skin
-- description: Replaces Donkey Kong with %(title)s (pre-rendered from a 3D model).
-- author: build_skin.py
-- version: 2.0
-- model: %(credit)s
--
-- The character is drawn by the game itself: its pixels go into Donkey Kong's sprite memory, its colours into
-- his palette and its pieces into the sprite table. So scenery covers it, and dark levels darken it.

local GROUND = 3          -- the Kong's soles are this many pixels below his position
local RIDE_X, RIDE_Y = -6, -5   -- nudge from the middle/bottom of the game's own rider to our feet
local DONKEY = 1          -- actor id
local CART, IN_CART = 81, 23     -- mine cart actor id; the Kong's animation while he sits in one
local CART_X, CART_Y = 2, -11    -- where the bottom of our cut-off figure sits, from the Kong's position
-- the Kong's cart picture (pose) -> our picture: 0 level, 1 climbing, 2 steep climb, 3 falling, 4 steep fall
local CART_TILT = { [1740] = 2, [1744] = 1, [1748] = 1, [1752] = 1,
                    [1768] = 3, [1772] = 3, [1776] = 3, [1780] = 4 }
local ANIMALS = { Rambi = true, Expresso = true, Winky = true, Enguarde = true }
local PALETTE_POINTERS = 6867    -- WRAM: which palette is loaded in each of the 8 sprite slots
local UPLOADS = 0x170F           -- WRAM: graphics waiting to be copied to sprite memory, 8 bytes each
local ANIMS = {           -- name = {first picture, count}
%(table)s}
-- {parts = {x, y, size, tile, ...}, tiles = "ttwwww...": tile number and 16 words each, in hex}
local PICTURES = {
%(pictures)s}
local COLOURS = { %(colours)s }          -- sprite colours 1..15, 5 bits a channel
local NORMAL = { %(normal)s }            -- Donkey Kong's own colours 1..15 in daylight

-- game animation id -> our animation
local MAP = {}
local function map(name, ...) for _, id in ipairs({...}) do MAP[id] = name end end
map("idle",   0x01, 0x04, 0x06, 0x0B, 0x2A, 0x2B, 0x2C, 0x61, 0x62)
map("walk",   0x03)
map("run",    0x02, 0x0E, 0x14)
map("jump",   0x05, 0x07, 0x08, 0x15, 0x17, 0x22, 0x23, 0x24, 0x25, 0x2E, 0x2F, 0x30, 0x31,
              0x36, 0x37, 0x38, 0x39, 0x4D, 0x52, 0x53, 0x68)
map("land",   0x16, 0x19, 0x1A)
map("roll",   0x18)
map("hurt",   0x0C, 0x0D, 0x10, 0x64, 0x66)
map("victory", 0x09, 0x51, 0x63)
map("slap",   0x11, 0x12, 0x13, 0x67)
map("swim",   0x0F, 0x2D, 0x60, 0x65)
map("ride",   0x1B, 0x1C, 0x1D, 0x1E, 0x1F, 0x20, 0x21, 0x26, 0x27, 0x28, 0x29, 0x32, 0x33,
              0x34, 0x35, 0x3E, 0x3F, 0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x4E, 0x5B)
map("throw",  0x3A, 0x3B, 0x3C, 0x3D, 0x4A)
map("pickup", 0x47, 0x4B)
map("hold",   0x48)
map("carry",  0x49)
map("rope",   0x5C, 0x5D, 0x5E, 0x5F)
map("duck",   0x0A, 0x54, 0x55, 0x56, 0x57, 0x59, 0x5A)

-- frames of game time per picture; walking and running advance with distance instead
-- DK's own animation frames: {first pose number, how many} (poses are 4 apart). While the game shows one of
-- these, our picture is chosen from his frame, so the two stay in step.
local SYNC = { walk = {224, 20}, run = {816, 20}, jump = {304, 20}, roll = {1208, 11}, slap = {392, 30} }
local TICKS = { idle = 8, roll = 3, hurt = 4, victory = 5, slap = 3, swim = 5, ride = 6, rope = 6, throw = 4 }
local STRIDE = { walk = 5, run = 8, carry = 5 }

local enabled = true
hook_mod_menu_checkbox("Use the %(title)s skin", true, function(v) enabled = v end)

local decoded = {}
local function picture(n)
  local d = decoded[n]
  if d then return d end
  local p = PICTURES[n + 1]
  d = { parts = p.parts, tiles = {} }
  for i = 1, #p.tiles, 66 do
    local words = {}
    for w = 0, 15 do words[w] = tonumber(p.tiles:sub(i + 2 + w * 4, i + 5 + w * 4), 16) end
    d.tiles[tonumber(p.tiles:sub(i, i + 1), 16)] = words
  end
  decoded[n] = d
  return d
end

-- ---------------------------------------------------------------- lighting
-- The game gives Donkey Kong a different palette in dark, rainy or tinted levels. Measure how it differs
-- from his daylight palette and apply the same change to our colours.
local game_pal, ours, slot = nil, nil, nil

-- Least squares 3x3 colour mix taking the daylight palette to the one on screen.
local function channels(c) return { c & 31, (c >> 5) & 31, (c >> 10) & 31 } end

local function fit(ref, now)
  local xx = { {0,0,0}, {0,0,0}, {0,0,0} }
  local xy = { {0,0,0}, {0,0,0}, {0,0,0} }
  local sum_x, sum_y = 0, 0
  for n = 1, 15 do
    local x, y = channels(ref[n]), channels(now[n])
    for i = 1, 3 do
      sum_x, sum_y = sum_x + x[i], sum_y + y[i]
      for j = 1, 3 do
        xx[i][j] = xx[i][j] + x[i] * x[j]
        xy[i][j] = xy[i][j] + x[i] * y[j]
      end
    end
  end
  local gain = sum_y / sum_x
  for i = 1, 3 do xx[i][i] = xx[i][i] + 1; xy[i][i] = xy[i][i] + gain end
  for i = 1, 3 do                       -- Gauss-Jordan
    local d = xx[i][i]
    for j = 1, 3 do xx[i][j], xy[i][j] = xx[i][j] / d, xy[i][j] / d end
    for k = 1, 3 do
      if k ~= i then
        local f = xx[k][i]
        for j = 1, 3 do xx[k][j], xy[k][j] = xx[k][j] - f * xx[i][j], xy[k][j] - f * xy[i][j] end
      end
    end
  end
  return xy                             -- xy[from][to]
end

local function recolour(pal)
  local first = 128 + pal * 16
  local now, changed = {}, slot ~= pal or ours == nil
  for i = 1, 15 do
    local r, g, b = ppu.get_color(first + i)
    now[i] = r | g << 5 | b << 10
    if ours and now[i] ~= ours[i] then changed = true end
  end
  if changed then          -- the game has written its palette again (or this is the first look)
    game_pal, slot = now, pal
    local m = fit(NORMAL, game_pal)
    ours = {}
    for i = 1, 15 do
      local c, v = channels(COLOURS[i]), {}
      for k = 1, 3 do
        v[k] = math.max(0, math.min(31, math.floor(m[1][k] * c[1] + m[2][k] * c[2] + m[3][k] * c[3] + 0.5)))
      end
      ours[i] = v[1] | v[2] << 5 | v[3] << 10
    end
  end
  for i = 1, 15 do
    local c = ours[i]
    ppu.set_color(first + i, c & 31, (c >> 5) & 31, (c >> 10) & 31)
  end
end

-- ---------------------------------------------------------------- sprites
local anim, clock, travel, last_x, last_y, rising = nil, 0, 0, nil, nil, false
local seat, wrote = nil, nil      -- where the game's rider sits; our first table entry of the last frame
local middle = nil                -- where the middle of a swimming Kong is
local pending = nil               -- pixels to copy into sprite memory

-- The sprite table we write reaches the screen a frame later, so the pixels wait a frame too.
-- Writing them straight away would show the new pose's pixels in the old pose's layout.
hook_event(HOOK_BEFORE_UPDATE, function()
  if not pending then return end
  for t, words in pairs(pending[2]) do
    local at = (pending[1] + t) * 16
    for w = 0, 15 do ppu.write_vram(at + w, words[w]) end
  end
  pending = nil
end)

local function reset() anim, last_x, last_y, ours, game_pal, seat, wrote, pending, middle = nil, nil, nil, nil, nil, nil, nil, nil, nil end
hook_event(HOOK_ON_LEVEL_INIT, reset)
hook_event(HOOK_ON_LEVEL_EXIT, reset)
hook_event(HOOK_ON_AREA_CHANGE, reset)
-- A quick save holds our colours, so keep the game's own ones with it.
hook_event(HOOK_ON_STATE_SAVE, function()
  if not game_pal then return nil end
  return slot .. " " .. table.concat(game_pal, " ") .. " " .. table.concat(ours, " ")
end)
hook_event(HOOK_ON_STATE_LOAD, function(data)
  reset()
  local n = {}
  for v in (data or ""):gmatch("%%d+") do n[#n + 1] = tonumber(v) end
  if #n == 31 then
    slot, game_pal, ours = n[1], {table.unpack(n, 2, 16)}, {table.unpack(n, 17, 31)}
  end
end)

-- The object that is drawing Donkey Kong. While he rides an animal buddy the game swaps their graphics:
-- his own object draws the animal, and the animal's object draws him. The swap starts before the game says
-- he is riding, so follow his palette instead.
local kong_palette = 0x849A

local function loaded(a)
  return memory.read_u16(PALETTE_POINTERS + ((a.flags >> 9) & 7) * 2)
end

local function donkey()
  local dk, animals = nil, {}
  for _, a in ipairs(dkc.actors()) do
    if a.id == DONKEY then dk = a elseif ANIMALS[a.name] then animals[#animals + 1] = a end
  end
  if dk and #animals == 0 and loaded(dk) ~= 0 then kong_palette = loaded(dk) end
  if dk and loaded(dk) == kong_palette then return dk, false end
  for _, a in ipairs(animals) do
    if loaded(a) == kong_palette then return a, true end
  end
end

local function entry(i)
  local at = dkc.wram.Global_OAMBuffer + i * 4
  return at, memory.read_u8(at + 1)
end

local function set_high(i, x_high, big)
  local at = dkc.wram.Global_OAMBuffer + 512 + i // 4
  local shift = (i %% 4) * 2
  local v = memory.read_u8(at) & ~(3 << shift)
  memory.write_u8(at, v | ((x_high | big << 1) << shift))
end

hook_event(HOOK_UPDATE, function()
  if not enabled or not dkc.in_level() then return end
  local a, riding = donkey()
  if not a then return end
  local pal, base = (a.flags >> 9) & 7, a.flags & 0x1FF
  local room = riding and 0x20 or 0x40          -- tiles in his part of sprite memory

  -- take out Donkey Kong's pieces
  local free, priority = {}, nil
  local left, right, top, bottom, stale = 999, -999, 999, -999, false
  for i = 0, 127 do
    local at, y = entry(i)
    if y ~= 240 then
      local tile, attr = memory.read_u8(at + 2), memory.read_u8(at + 3)
      local n = tile + (attr & 1) * 256
      if ((attr >> 1) & 7) == pal and n >= base and n < base + room then
        free[#free + 1] = i
        priority = priority or (attr & 0x30)
        -- if this is still our own entry (the game has not redrawn, e.g. paused), keep the old seat
        local x = memory.read_u8(at)
        if wrote and x == wrote[1] and y == wrote[2] and tile == wrote[3] then stale = true end
        local high = memory.read_u8(dkc.wram.Global_OAMBuffer + 512 + i // 4) >> ((i %% 4) * 2)
        local size = (high & 2) ~= 0 and 16 or 8
        if (high & 1) ~= 0 then x = x - 256 end
        left, right = math.min(left, x), math.max(right, x + size)
        top, bottom = math.min(top, y), math.max(bottom, y + size)
        memory.write_u8(at + 1, 240)
      end
    end
  end
  if #free == 0 then return end     -- blinking, off screen or inside a barrel: nothing to draw

  -- In a mine cart our pieces go after the cart's in the sprite table, which puts them behind it.
  local cart, incart, after = nil, false, nil
  for _, other in ipairs(dkc.actors()) do
    if other.id == CART then cart = other end
  end
  if cart and a.anim == IN_CART and math.abs(a.y - cart.y) < 8 then
    incart = true
    local cpal, cbase = (cart.flags >> 9) & 7, cart.flags & 0x1FF
    for i = 0, 127 do
      local at, y = entry(i)
      local tile, attr = memory.read_u8(at + 2), memory.read_u8(at + 3)
      local n = tile + (attr & 1) * 256
      if y ~= 240 and ((attr >> 1) & 7) == cpal and n >= cbase and n < cbase + 0x40 then after = i end
    end
    if after then free = {} end
  end

  local moved = last_x and math.abs(a.x - last_x) or 0
  if moved > 32 then moved = 0 end
  if last_y and a.y ~= last_y then rising = a.y < last_y end
  last_x, last_y = a.x, a.y

  local name = MAP[a.anim] or (moved > 0 and "run" or "idle")
  if riding then name = "ride" end
  if a.anim == IN_CART then name = incart and "cart" or "roll" end      -- roll: tumbling in from the barrel
  if name ~= "jump" then rising = true end
  if name == "idle" and moved > 1 then name = "walk" end
  if name ~= anim then anim, clock, travel = name, 0, 0 end
  clock, travel = clock + 1, travel + moved

  local first, count = ANIMS[name][1], ANIMS[name][2]
  local step = STRIDE[name] and math.floor(travel / STRIDE[name]) or clock // (TICKS[name] or 6)
  if name == "throw" then step = math.min(step, count - 1) end
  if name == "jump" then step = rising and 2 or 4 end
  local sync = SYNC[name]
  if sync then
    local k = (a.pose - sync[1]) // 4
    if k >= 0 and k < sync[2] then step = k * count // sync[2] end
  end
  if name == "cart" then step = CART_TILT[a.pose] or 0 end
  local pic = picture(first + step %% count)

  -- The game queues the Kong's next animation pose for the coming frame; take it out of the queue, or it
  -- lands on top of our pixels and shows up as blocks. Entries are size, sprite-memory address, source and
  -- source bank. The game stops at the first empty bank, so close the gap: blanking one would also throw
  -- away everything queued after it (Diddy's pose, for one).
  local keep = 0
  for i = 0, 15 do
    local at = UPLOADS + i * 8
    if memory.read_u8(at + 6) < 0xC0 then break end
    local dest = memory.read_u16(at + 2)
    if dest < base * 16 or dest >= (base + room) * 16 then
      if keep ~= i then
        for k = 0, 6, 2 do memory.write_u16(UPLOADS + keep * 8 + k, memory.read_u16(at + k)) end
      end
      keep = keep + 1
    end
  end
  if keep < 16 and memory.read_u8(UPLOADS + keep * 8 + 6) >= 0xC0 then memory.write_u16(UPLOADS + keep * 8 + 6, 0) end

  pending = { base, pic.tiles }
  recolour(pal)

  local flip = (a.flags & 0x4000) ~= 0
  local sx, sy = dkc.world_to_screen(a.x, a.y)
  local ax, ay = sx - (hud.width() - 256) // 2, sy + GROUND
  if incart then
    ax, ay = ax + CART_X, sy + CART_Y
  elseif riding then
    if not stale or not seat then
      seat = { (left + right) // 2 + (flip and -RIDE_X or RIDE_X) - ax, bottom + RIDE_Y - sy }
    end
    ax, ay = ax + seat[1], sy + seat[2]
  elseif name == "swim" or math.abs(sy - bottom) > 96 then
    -- Swimming has no floor to stand on, and in water levels world_to_screen gets the height badly wrong,
    -- so centre our picture on the spot where the game itself drew the Kong.
    if not stale or not middle then
      middle = { (left + right) // 2 - ax, (top + bottom) // 2 - sy }
    end
    local x1, x2, y1, y2 = 999, -999, 999, -999
    for p = 1, #pic.parts, 4 do
      local dx, dy, size = pic.parts[p], pic.parts[p + 1], pic.parts[p + 2]
      x1, x2 = math.min(x1, dx), math.max(x2, dx + size)
      y1, y2 = math.min(y1, dy), math.max(y2, dy + size)
    end
    local mx = (x1 + x2) // 2
    ax, ay = ax + middle[1] - (flip and -mx or mx), sy + middle[2] - (y1 + y2) // 2
  end

  local next_free, scan = 1, after and after + 1 or 0
  wrote = nil
  local parts = pic.parts
  for p = 1, #parts, 4 do
    local dx, dy, size, tile = parts[p], parts[p + 1], parts[p + 2], base + parts[p + 3]
    local x, y = ax + (flip and -dx - size or dx), ay + dy
    if y > -size and y < 224 and x > -64 and x < 320 then
      local i = free[next_free]
      next_free = next_free + 1
      if not i then          -- more pieces than the Kong had: use unused table entries
        while scan < 128 do
          local _, used = entry(scan)
          scan = scan + 1
          if used == 240 then i = scan - 1 break end
        end
      end
      if i then
        local at = entry(i)
        memory.write_u8(at, x & 0xFF)
        memory.write_u8(at + 1, y & 0xFF)
        memory.write_u8(at + 2, tile & 0xFF)
        memory.write_u8(at + 3, (tile >> 8) & 1 | pal << 1 | priority | (flip and 0x40 or 0))
        set_high(i, (x >> 8) & 1, size == 16 and 1 or 0)
        if not wrote then wrote = { x & 0xFF, y & 0xFF, tile & 0xFF } end
      end
    end
  end
end)
"""


def other_skins(mods, mod_id):
    """Skins this script made earlier. Two at once would fight over Donkey Kong."""
    found = []
    for lua in mods.glob("*-skin/main.lua"):
        if lua.parent.name != mod_id and "-- author: build_skin.py" in lua.read_text(encoding="utf-8"):
            found.append(lua.parent.name)
    return found


def enable(mod_id, turn_off):
    appdata = os.environ.get("APPDATA")
    if not appdata:
        return False
    path = Path(appdata) / "Flat2VR" / "DKC1Recomp" / "mods_enabled.txt"
    path.parent.mkdir(parents=True, exist_ok=True)
    text = path.read_text(encoding="utf-8") if path.exists() else ""
    lines = [l for l in text.splitlines() if l.strip() not in turn_off + [mod_id]]
    path.write_text("".join(l + "\n" for l in lines + [mod_id]), encoding="utf-8")
    return True


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("model", help="skinned .glb file")
    ap.add_argument("--game", required=True, help="folder that contains DKC1Recomp.exe")
    ap.add_argument("--name", default="Crash", help="skin name (default: Crash)")
    ap.add_argument("--height", type=float, default=44, help="standing height in game pixels")
    ap.add_argument("--yaw", type=float, default=65, help="90 = pure side view, 0 = facing you")
    ap.add_argument("--colors", type=int, default=14, choices=range(4, 15), help="colours besides the outline")
    ap.add_argument("--no-enable", action="store_true", help="install but do not turn the mod on")
    a = ap.parse_args()
    game = Path(a.game)
    if not (game / "DKC1Recomp.exe").exists():
        raise SystemExit(f"DKC1Recomp.exe not found in {game}")
    mod_id = "".join(ch if ch.isalnum() else "-" for ch in a.name.lower()) + "-skin"
    out = game / "mods" / mod_id
    print("Rendering...")
    model = Model(a.model)
    info = model.j.get("asset", {}).get("extras", {})
    credit = " | ".join(str(info[k]) for k in ("title", "author", "license", "source") if k in info) or "unknown"
    credit = " ".join(credit.split())
    table, packed, palette = render_sheets(model, out, a.height, a.yaw, a.colors)
    rows = "".join(f"  {n} = {{ {s}, {c} }},\n" for n, (s, c) in table.items())
    title = "".join(ch for ch in a.name if ch.isalnum() or ch == " ")
    pictures = "".join(
        "  { parts = {%s},\n    tiles = \"%s\" },\n" % (
            ",".join(map(str, parts)),
            "".join("%02x" % t + "".join("%04x" % w for w in words) for t, words in sorted(tiles.items())))
        for parts, tiles in packed)
    def snes(c):
        return "0x%04x" % (c[0] >> 3 | (c[1] >> 3) << 5 | (c[2] >> 3) << 10)
    colours = [snes(c) for c in palette] + ["0"] * (15 - len(palette))
    (out / "main.lua").write_text(LUA % dict(title=title, table=rows, credit=credit, pictures=pictures,
                                             colours=", ".join(colours), normal=", ".join("0x%04x" % c for c in DK_PALETTE)),
                                  encoding="utf-8")
    for stale in ("left.png", "right.png"):          # left over from version 1
        (out / stale).unlink(missing_ok=True)
    print("Installed", out)
    if not a.no_enable and enable(mod_id, other_skins(game / "mods", mod_id)):
        print("Turned on (other skins off). Start the game (or press F5 if it is running).")
    else:
        print("Turn it on in the game's Mods menu.")


if __name__ == "__main__":
    main()
