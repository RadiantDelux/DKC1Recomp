"""Models the usual readers cannot take: pieces placed by an animation, a skeleton without bind matrices, and scenes
made of many named parts. Each reader gives the primitives (y up) that kit.build works with."""
import base64, io, json, re, struct
import xml.etree.ElementTree as ET
from pathlib import Path
import numpy as np
from PIL import Image
from scipy.ndimage import distance_transform_edt
import build_skin as B
import loaders

Z_UP = B.rot("x", -90)[:3, :3]


def opaque(img):
    """See-through pixels take the colour of the nearest solid one (the renderer has no transparency)."""
    a = np.asarray(img.convert("RGBA"), float)
    clear = a[..., 3] < 128
    if clear.any() and not clear.all():
        y, x = distance_transform_edt(clear, return_distances=False, return_indices=True)
        a = a[y, x]
    return a[..., :3]


def dae_scene(path, want):
    """The meshes of a COLLADA scene whose node names `want` accepts -> [(node name, material, points, uv, colours, triangles)]"""
    root = ET.parse(path).getroot()
    ns = {"c": root.tag.split("}")[0][1:]}
    ids = {e.get("id"): e for e in root.iter() if e.get("id")}
    nums = lambda e: np.array(e.text.split(), float)

    def source(ref):
        s = ids[ref.lstrip("#")]
        if s.tag.endswith("vertices"):
            return source(s.find("c:input[@semantic='POSITION']", ns).get("source"))
        return nums(s.find("c:float_array", ns)).reshape(-1, int(s.find("c:technique_common/c:accessor", ns).get("stride", 1)))

    out = []

    def walk(node, M):
        for t in node:
            kind, step = t.tag.split("}")[1], np.eye(4)
            if kind == "matrix":
                step = nums(t).reshape(4, 4)
            elif kind == "translate":
                step[:3, 3] = nums(t)
            elif kind == "scale":
                step[:3, :3] = np.diag(nums(t))
            elif kind == "rotate":
                x, y, z, a = nums(t)
                s, c = np.sin(np.radians(a) / 2), np.cos(np.radians(a) / 2)
                step[:3, :3] = B.quat_matrix([x * s, y * s, z * s, c])
            else:
                continue
            M = M @ step
        name = node.get("name")
        for inst in node.findall("c:instance_geometry", ns) if want(name) else ():
            bound = {m.get("symbol"): m.get("target")[1:] for m in inst.iter() if m.tag.endswith("instance_material")}
            for prim in ids[inst.get("url")[1:]].find("c:mesh", ns):
                kind = prim.tag.split("}")[1]
                if kind not in ("triangles", "polylist"):
                    continue
                inp = {}
                for i in prim.findall("c:input", ns):
                    inp.setdefault(i.get("semantic"), (int(i.get("offset")), i.get("source")))
                idx = np.array(prim.find("c:p", ns).text.split(), int).reshape(-1, max(o for o, _ in inp.values()) + 1)
                if kind == "polylist":
                    tri, at = [], 0
                    for n in prim.find("c:vcount", ns).text.split():
                        for k in range(1, int(n) - 1):
                            tri += [at, at + k, at + k + 1]
                        at += int(n)
                    idx = idx[tri]
                get = lambda what: source(inp[what][1])[idx[:, inp[what][0]]] if what in inp else None
                P = np.c_[get("VERTEX")[:, :3], np.ones(len(idx))] @ M.T
                uv = get("TEXCOORD")
                uv = np.zeros((len(P), 2)) if uv is None else uv[:, :2] * [1, -1] + [0, 1]
                out.append((name, bound.get(prim.get("material"), prim.get("material")), P[:, :3] @ Z_UP.T, uv, get("COLOR"),
                            np.arange(len(P)).reshape(-1, 3)))
        for c in node.findall("c:node", ns):
            walk(c, M)
    for n in root.findall(".//c:visual_scene/c:node", ns):
        walk(n, np.eye(4))
    return out


def boxes(path):
    """Steve: the six boxes themselves, without the layers for armour and sleeves around them."""
    parts = ("head", "body", "rightArm", "leftArm", "rightLeg", "leftLeg")
    skin = np.asarray(Image.open(Path(path).with_name("steve.png")).convert("RGB"), float)
    found = {n.split(".")[0]: dict(pos=P, uv=uv, tex=skin, tris=t, name=n.split(".")[0])
             for n, _, P, uv, _, t in dae_scene(path, lambda n: n.split(".")[0] in parts)}
    return [found[n] for n in parts]


def painted(path):
    """Banjo without the bird: every colour is a texture times the colours of the corners, so work both out on a fine mesh."""
    folder = Path(path).parent
    keep = ("Banjo_Body_High", "Banjo_LeftEye1_High", "Banjo_RightEye1_High")
    out = []
    for name, material, P, uv, C, T in dae_scene(path, lambda n: n in keep):
        C = np.ones((len(P), 3)) if C is None else C[:, :3]
        for _ in range(3):
            i = P[T]; u = uv[T]; c = C[T]                 # corners a b c -> four triangles
            split = lambda v: np.concatenate([np.stack(q, 1) for q in (
                (v[:, 0], (v[:, 0] + v[:, 1]) / 2, (v[:, 0] + v[:, 2]) / 2),
                ((v[:, 0] + v[:, 1]) / 2, v[:, 1], (v[:, 1] + v[:, 2]) / 2),
                ((v[:, 0] + v[:, 2]) / 2, (v[:, 1] + v[:, 2]) / 2, v[:, 2]),
                ((v[:, 0] + v[:, 1]) / 2, (v[:, 1] + v[:, 2]) / 2, (v[:, 0] + v[:, 2]) / 2))]).reshape(-1, v.shape[-1])
            P, uv, C = split(i), split(u), split(c)
            T = np.arange(len(P)).reshape(-1, 3)
        number = re.search(r"material_(\d+)", material or "")
        colour = C * 255
        if number:
            tex = opaque(Image.open(folder / f"image_{number[1]}.png"))
            h, w = tex.shape[:2]
            mid = uv.reshape(-1, 3, 2).mean(1).repeat(3, 0)          # one sample for each small triangle
            colour = colour * tex[(np.mod(mid[:, 1], 1) * h).astype(int) % h, (np.mod(mid[:, 0], 1) * w).astype(int) % w] / 255
        out.append(dict(pos=P, uv=np.zeros((len(P), 2)), tex=np.full((1, 1, 3), 128.0), vcol=colour, tris=T, name=name))
    return out


def by_animation(frame):
    """Knuckles: eleven loose limbs that only an animation puts in their places. Take them as they stand in one frame."""
    def read(path):
        text = Path(path).read_text()
        _, prims = loaders.read_dae(path, ())
        for p in prims:
            k = int(max(p["links"][0], key=p["links"][0].get)[-2:])
            at = text.index(f'<source id="anim_limb_{k:02d}_matrix">')
            M = np.array(re.search(r"<float_array[^>]*>([^<]*)<", text[at:])[1].split(), float).reshape(-1, 4, 4)[frame]
            p["pos"] = (np.c_[p["pos"], np.ones(len(p["pos"]))] @ M.T)[:, :3] @ Z_UP.T
            p["name"], p["limb"] = f"limb{k}", k
        return sorted(prims, key=lambda p: p["limb"])
    return read


def loose_bones(path):
    """Tomba: a glTF skeleton without bind matrices; each piece is stored around its own bone."""
    blob = Path(path).read_bytes()
    n = struct.unpack_from("<I", blob, 12)[0]
    j = json.loads(blob[20:20 + n])
    r = object.__new__(B.Model); r.j, r.bin = j, blob[20 + n + 8:]
    nodes = j["nodes"]
    above = {c: a for a, nd in enumerate(nodes) for c in nd.get("children", [])}

    def place(i):
        here = np.array(nodes[i].get("translation", [0, 0, 0]), float)
        return here + place(above[i]) if i in above else here
    joints = j["skins"][0]["joints"]
    at, name = np.array([place(i) for i in joints]), [nodes[i]["name"] for i in joints]
    prims = []
    for p in j["meshes"][0]["primitives"]:
        a = p["attributes"]
        w = r.accessor(a["WEIGHTS_0"]).astype(float)
        bone = r.accessor(a["JOINTS_0"]).astype(int)[np.arange(len(w)), w.argmax(1)]
        mat = j["materials"][p["material"]]
        image = j["images"][j["textures"][mat["pbrMetallicRoughness"]["baseColorTexture"]["index"]]["source"]]
        tex = opaque(Image.open(io.BytesIO(base64.b64decode(image["uri"].split(",", 1)[1]))))
        prims.append(dict(pos=r.accessor(a["POSITION"]).astype(float) + at[bone], uv=r.accessor(a["TEXCOORD_0"]).astype(float),
                          tex=tex, tris=r.accessor(p["indices"]).astype(int).reshape(-1, 3), name=mat["name"],
                          links=[{name[b]: 1.0} for b in bone]))
    return {n: (nodes[above[i]]["name"] if i in above else None, p) for n, i, p in zip(name, joints, at)}, prims


def console(path):
    """The Dreamcast on robot legs: the controller and its cable hang from the console, on a bone of their own."""
    import kit
    from scipy.sparse import coo_matrix
    from scipy.sparse.csgraph import connected_components
    raw, prims = kit.read_skinned(path)
    everything = np.concatenate([p["pos"] for p in prims])
    height, low = np.ptp(everything[:, 1]), everything[:, 1].min()
    for p in prims:
        if not p["name"].startswith("Buddy"):
            continue
        P, T = p["pos"], p["tris"]
        _, inv = np.unique(np.round(P / height * 3000).astype(int), axis=0, return_inverse=True)
        inv = inv.ravel()
        e = np.r_[inv[T[:, [0, 1]]], inv[T[:, [1, 2]]]]
        n = inv.max() + 1
        _, label = connected_components(coo_matrix((np.ones(len(e)), (e[:, 0], e[:, 1])), shape=(n, n)), directed=False)
        piece = label[inv]
        pieces = sorted(((piece == k).sum(), k) for k in np.unique(piece))[::-1]
        body = P[piece == pieces[0][1]]                          # the console is the largest piece
        front = body[:, 2].max()
        plug = np.array([body[:, 0].min() * .3, body[:, 1].min() + .04 * height, front])
        turn = B.rot("x", -8)[:3, :3]                           # hold the controller up, clear of the feet
        for _, k in pieces[1:]:
            m = piece == k
            tris = T[m[T].all(1)]
            u, v = p["uv"][m].mean(0)
            if len(tris) == 2 and .3 < u < .5 and .6 < v < .8:
                # the badge on the lid: a pixel or two at this size, so make it larger
                a, b, c = P[tris[0]]
                up = np.cross(b - a, c - a); up /= np.linalg.norm(up)
                up = up if up[1] > 0 else -up
                P[m] = P[m].mean(0) + (P[m] - P[m].mean(0)) * 2.4 + up * .02 * height
                continue
            if P[m, 2].max() <= front + .02 * height:             # feet, screws and labels of the console
                continue
            far = np.clip((P[m, 2] - front + .04 * height) / (.10 * height), 0, 1)     # the cable bends near its plug
            P[m] += ((P[m] - plug) * .8 @ turn.T + plug - P[m]) * far[:, None]
            for v, w in zip(np.flatnonzero(m), far):
                p["links"][v] = {"pad": float(w), "C_Pelvis": float(1 - w)}
        raw["pad"] = ("C_Pelvis", plug)
    return raw, prims


def desktop(path):
    """The PC robot: its file only has bones for the legs. The monitor becomes the head, and the controller and the mouse
    become hands on arms of their own, a little longer and larger than in the model."""
    import kit
    raw, prims = kit.read_skinned(path)
    everything = np.concatenate([p["pos"] for p in prims])
    height, low, mid = np.ptp(everything[:, 1]), everything[:, 1].min(), raw["Body"][1][0]
    out = []
    for p in prims:
        P = p["pos"]
        x, y = (P[:, 0] - mid) / height, (P[:, 1] - low) / height
        cx, cy = (x.min() + x.max()) / 2, (y.min() + y.max()) / 2
        if len(p["tris"]) == 768:                        # the cables: a pixel wide, they only smear
            continue
        if abs(cx) > .345 and cy > .43:                  # an arm: post, joint, beam, hand
            s = np.sign(cx)
            side = "L" if s > 0 else "R"
            part = "Upper" if abs(cx) < .43 else "Fore" if len(p["tris"]) == 108 and abs(cx) < .49 and np.ptp(x) > .12 else "Hand"
            if part == "Hand":
                w = np.array([mid + s * .60 * height, low + .53 * height, raw["Body"][1][2] + .16 * height])
                old = np.array([mid + s * .47 * height, low + .53 * height, raw["Body"][1][2] + .16 * height])
                p["pos"] = (P - old) * 1.42 + w
            else:                                         # stretch the arm outwards from the case
                q = P.copy()
                q[:, 0] = mid + s * (.33 + (np.abs(x) - .33) * 1.75) * height
                q[:, 1] = low + (.54 + (y - .54) * 1.45) * height
                p["pos"] = q
            p["links"] = [{part + side: 1.0} for _ in P]
        else:
            p["links"] = [({"Screen": 1.0} if v > .622 and "Body" in link else link) for v, link in zip(y, p["links"])]
        out.append(p)
    body = raw["Body"][1]
    at = lambda dx, y, dz: np.array([mid + dx * height, low + y * height, body[2] + dz * height])
    raw["Screen"] = ("Body", at(0, .62, -.02))
    for side, s in (("L", 1), ("R", -1)):
        raw["Upper" + side] = ("Body", at(s * .34, .54, .06))
        raw["Fore" + side] = ("Upper" + side, at(s * .46, .54, .08))
        raw["Hand" + side] = ("Fore" + side, at(s * .59, .53, .14))
    return raw, out
