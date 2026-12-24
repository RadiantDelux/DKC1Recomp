"""Read the other model formats (COLLADA and glTF rips, plain or zipped) into build_skin's Model.

A model is described by a small entry: which file, which of its bones are which, and what to leave out.
Everything is turned upright, facing the camera axis, using the bone positions, so the source's axes don't matter.
"""
import io, json, struct, tempfile, zipfile, fnmatch
import xml.etree.ElementTree as ET
from pathlib import Path
import numpy as np
from PIL import Image
import build_skin as B

ORDER = ("upper_arm", "forearm", "hand", "thigh", "shin", "foot")


def sided(**parts):
    """sided(thigh="{s}_thigh") -> {"left_thigh": "thigh.L", "right_thigh": "thigh.R"}"""
    out = {}
    for ours, pattern in parts.items():
        for word, s in zip(pattern[1], "LR"):
            out[pattern[0].format(word)] = f"{ours}.{s}"
    return out


def names(pattern, words, **parts):
    """names("{}_{}", ("l", "r"), thigh="thigh") -> {"l_thigh": "thigh.L", ...}"""
    return {pattern.format(w, theirs): f"{ours}.{s}" for ours, theirs in parts.items() for w, s in zip(words, "LR")}


def on_disk(path):
    """The file whatever the case of its name (rips made on Windows mix it up)."""
    if path.exists():
        return path
    return next((f for f in path.parent.iterdir() if f.name.lower() == path.name.lower()), path)


# ---------------------------------------------------------------- COLLADA
def read_dae(path, skip, use_nodes=False, behind=None):
    """-> (joints: {name: (parent name, bind matrix)}, primitives in bind pose)
    behind: the colour to show where a texture is see-through."""
    root = ET.parse(path).getroot()
    ns = {"c": root.tag.split("}")[0][1:]}
    ids = {e.get("id"): e for e in root.iter() if e.get("id")}
    find, every = lambda e, p: e.find(p, ns), lambda e, p: e.findall(p, ns)
    nums = lambda e: np.array(e.text.split(), float)

    def source(ref):
        s = ids[ref.lstrip("#")]
        if s.tag.endswith("vertices"):
            return source(find(s, "c:input[@semantic='POSITION']").get("source"))
        arr = find(s, "c:float_array")
        if arr is None:
            return np.array(find(s, "c:Name_array").text.split() if find(s, "c:Name_array") is not None
                            else find(s, "c:IDREF_array").text.split())
        stride = int(find(s, "c:technique_common/c:accessor").get("stride", 1))
        return nums(arr).reshape(-1, stride)

    def said(e):                       # COLLADA 1.5 puts the name in a <ref> of its own
        inner = find(e, "c:ref")
        return (e if inner is None else inner).text

    def texture(material):
        effect = ids[find(ids[material], "c:instance_effect").get("url")[1:]]
        diffuse = effect.find(".//c:diffuse", ns)
        tex = find(diffuse, "c:texture")
        if tex is None:
            return np.array([[nums(find(diffuse, "c:color"))[:3] * 255]])
        ref = tex.get("texture")
        params = {p.get("sid"): p for p in effect.iter() if p.tag.endswith("newparam")}
        if ref in params:
            ref = find(params[ref], "c:sampler2D/c:source").text
            ref = said(find(params[ref], "c:surface/c:init_from"))
        file = said(find(ids[ref], "c:init_from"))
        img = Image.open(on_disk(Path(path).parent / file))
        if behind is not None:
            back = Image.new("RGBA", img.size, (*behind, 255))
            back.alpha_composite(img.convert("RGBA"))
            img = back
        return np.asarray(img.convert("RGB"), float)

    # joint nodes, by every name a skin might use for them, with their parents
    parent, label, placed = {}, {}, {}

    def local(node):
        m = np.eye(4)
        for t in node:
            kind = t.tag.split("}")[1]
            step = np.eye(4)
            if kind == "matrix":
                step = nums(t).reshape(4, 4)
            elif kind == "translate":
                step[:3, 3] = nums(t)
            elif kind == "scale":
                step[:3, :3] = np.diag(nums(t))
            elif kind == "rotate":
                x, y, z, a = nums(t)
                q = np.array([x, y, z]) * np.sin(np.radians(a) / 2)
                step[:3, :3] = B.quat_matrix([*q, np.cos(np.radians(a) / 2)])
            else:
                continue
            m = m @ step
        return m

    def walk(node, above, base=np.eye(4)):
        key = node.get("name") or node.get("id")
        if key in parent:
            key = node.get("id")
        parent[key] = above
        placed[key] = base @ local(node)
        for k in (node.get("name"), node.get("sid"), node.get("id")):
            if k:
                label.setdefault(k, key)
        for c in every(node, "c:node"):
            walk(c, key, placed[key])
    for n in every(root, ".//c:visual_scene/c:node"):
        walk(n, None)

    # which material each instance of a mesh uses
    bound = {}
    for inst in root.iter():
        if inst.tag.split("}")[1] in ("instance_controller", "instance_geometry"):
            bound[inst.get("url")[1:]] = {m.get("symbol"): m.get("target")[1:]
                                          for m in inst.iter() if m.tag.endswith("instance_material")}

    bind, prims = {}, []
    stand = use_nodes and {}           # joint -> how far the scene's skeleton moves it from the bind pose
    for ctrl in every(root, ".//c:controller"):
        skin = find(ctrl, "c:skin")
        geom = next(g for g in every(root, ".//c:geometry") if g.get("id") == skin.get("source")[1:])
        if any(fnmatch.fnmatch(geom.get("name") or geom.get("id"), p) for p in skip):
            continue
        shape = find(skin, "c:bind_shape_matrix")
        shape = nums(shape).reshape(4, 4) if shape is not None else np.eye(4)
        joint_in = {i.get("semantic"): i.get("source") for i in every(find(skin, "c:joints"), "c:input")}
        joint_names = [str(n) for n in source(joint_in["JOINT"])]
        for name, ibm in zip(joint_names, source(joint_in["INV_BIND_MATRIX"]).reshape(-1, 4, 4)):
            key = label.get(name, name)
            if use_nodes:
                stand[key] = placed[key] @ ibm
                bind.setdefault(key, placed[key])
            else:
                bind.setdefault(key, np.linalg.inv(ibm))

        weights = find(skin, "c:vertex_weights")
        inputs = {i.get("semantic"): (int(i.get("offset")), i.get("source")) for i in every(weights, "c:input")}
        values = source(inputs["WEIGHT"][1]).ravel()
        counts = np.array(find(weights, "c:vcount").text.split(), int)
        pairs = np.array(find(weights, "c:v").text.split(), int).reshape(-1, max(o for o, _ in inputs.values()) + 1)
        links, at = [], 0
        for n in counts:
            row = pairs[at:at + n]; at += n
            link = {}
            for r in row:
                key = label.get(joint_names[r[inputs["JOINT"][0]]], joint_names[r[inputs["JOINT"][0]]])
                link[key] = link.get(key, 0) + values[r[inputs["WEIGHT"][0]]]
            total = sum(link.values()) or 1
            links.append({k: v / total for k, v in link.items()})

        mesh = find(geom, "c:mesh")
        url = ctrl.get("id")
        for prim in list(mesh):
            kind = prim.tag.split("}")[1]
            if kind not in ("triangles", "polylist"):
                continue
            inp = {}
            for i in every(prim, "c:input"):       # keep the first of each, the first UV set for one
                inp.setdefault(i.get("semantic"), (int(i.get("offset")), i.get("source")))
            step = max(o for o, _ in inp.values()) + 1
            idx = np.array(find(prim, "c:p").text.split(), int).reshape(-1, step)
            if kind == "polylist":
                tri, at = [], 0
                for n in np.array(find(prim, "c:vcount").text.split(), int):
                    for k in range(1, n - 1):
                        tri += [at, at + k, at + k + 1]
                    at += n
                idx = idx[tri]
            # some exporters list the UVs with the vertices instead of with the triangles
            for i in every(ids[inp["VERTEX"][1].lstrip("#")], "c:input"):
                if i.get("semantic") == "TEXCOORD":
                    inp.setdefault("TEXCOORD", (inp["VERTEX"][0], i.get("source")))
            pos = source(inp["VERTEX"][1])
            v = idx[:, inp["VERTEX"][0]]
            homo = np.c_[pos[v, :3], np.ones(len(v))] @ shape.T
            if use_nodes:
                homo = np.array([sum(w * stand[k] for k, w in links[i].items()) @ h if links[i] else h
                                 for i, h in zip(v, homo)])
            uv = np.zeros((len(v), 2))
            if "TEXCOORD" in inp:
                uv = source(inp["TEXCOORD"][1])[idx[:, inp["TEXCOORD"][0]], :2] * [1, -1] + [0, 1]
            material = bound.get(url, {}).get(prim.get("material"), prim.get("material"))
            prims.append(dict(pos=homo[:, :3], uv=uv, links=[links[i] for i in v],
                              tris=np.arange(len(v)).reshape(-1, 3), tex=texture(material), material=material))

    for name in list(bind):
        up = parent.get(name)
        while up is not None and up not in bind:
            up = parent.get(up)
        bind[name] = (up, bind[name])
    return bind, prims


# ---------------------------------------------------------------- glTF
def read_gltf(path, skip):
    blob = Path(path).read_bytes()
    if blob[:4] == b"glTF":
        n = struct.unpack_from("<I", blob, 12)[0]
        j, data = json.loads(blob[20:20 + n]), blob[20 + n + 8:]
    else:
        j = json.loads(blob)
        data = (Path(path).parent / j["buffers"][0]["uri"]).read_bytes()
    reader = object.__new__(B.Model)
    reader.j, reader.bin = j, data
    if any("uri" in i for i in j.get("images", [])):
        def texture(mat):
            src = j["textures"][mat["baseColorTexture"]["index"]]["source"]
            return np.asarray(Image.open(Path(path).parent / j["images"][src]["uri"]).convert("RGB"), float)
        reader.texture = texture
    nodes = j["nodes"]
    above = {c: i for i, n in enumerate(nodes) for c in n.get("children", [])}
    skin = j["skins"][0]
    ibm = reader.accessor(skin["inverseBindMatrices"]).reshape(-1, 4, 4).transpose(0, 2, 1)
    name = {i: nodes[i].get("name", str(i)) for i in range(len(nodes))}
    bind = {}
    for k, i in enumerate(skin["joints"]):
        up = above.get(i)
        while up is not None and up not in skin["joints"]:
            up = above.get(up)
        bind[name[i]] = (None if up is None else name[up], np.linalg.inv(ibm[k]))
    prims = []
    for node in nodes:
        if "mesh" not in node or "skin" not in node:
            continue
        for p in j["meshes"][node["mesh"]]["primitives"]:
            a = p["attributes"]
            mat = j["materials"][p["material"]]
            joints = reader.accessor(a["JOINTS_0"]).astype(int)
            w = reader.accessor(a["WEIGHTS_0"]).astype(float)
            w = w / w.sum(1, keepdims=True)
            links = []
            for row, ww in zip(joints, w):
                link = {}
                for q, v in zip(row, ww):
                    if v:
                        key = name[skin["joints"][q]]
                        link[key] = link.get(key, 0) + v
                links.append(link)
            prims.append(dict(pos=reader.accessor(a["POSITION"]).astype(float),
                              uv=reader.accessor(a["TEXCOORD_0"]).astype(float), links=links,
                              tris=reader.accessor(p["indices"]).astype(int).reshape(-1, 3),
                              tex=reader.texture(mat.get("pbrMetallicRoughness", {})), material=mat.get("name", "")))
    return bind, prims


# ---------------------------------------------------------------- the model
class Rigged(B.Model):
    """A Model built from joint bind matrices and bind-pose vertices, stood upright and renamed."""

    def __init__(self, bind, prims, bones, hang=14, textures=None, credit=None):
        bones = dict(bones)
        missing = [k for k in bones if k not in bind]
        if missing:
            raise SystemExit(f"bones not found: {missing}; the model has {list(bind)}")
        canon = {k: bones.get(k, f"x{n}") for n, k in enumerate(bind)}
        at = {canon[k]: m[:3, 3] for k, (_, m) in bind.items()}

        # which way is up, and which way is the character's left
        def axis(v):
            i = int(np.abs(v).argmax())
            out = np.zeros(3); out[i] = np.sign(v[i])
            return out
        feet = (at["foot.L"] + at["foot.R"]) / 2
        up = axis(at["spine.005"] - feet)
        left = at["upper_arm.L"] - at["upper_arm.R"]
        left = axis(left - up * (left @ up))
        turn = np.array([left, up, np.cross(left, up)])
        everything = np.concatenate([p["pos"] for p in prims]) @ turn.T
        origin = np.array([(turn @ feet)[0], everything[:, 1].min(), (turn @ feet)[2]])
        place = np.eye(4); place[:3, :3] = turn; place[:3, 3] = -origin

        order = list(bind)
        index = {k: n for n, k in enumerate(order)}
        world = []
        for k in order:
            m = np.eye(4); m[:3, 3] = turn @ bind[k][1][:3, 3] - origin
            world.append(m)
        self.nodes, roots = [], []
        for n, k in enumerate(order):
            up_name = bind[k][0]
            local = world[n] if up_name is None else np.linalg.inv(world[index[up_name]]) @ world[n]
            self.nodes.append(dict(name=canon[k] + "_0", matrix=local.T.ravel().tolist(), children=[]))
        for n, k in enumerate(order):
            if bind[k][0] is None:
                roots.append(n)
            else:
                self.nodes[index[bind[k][0]]]["children"].append(n)
        self.j = {"scenes": [{"nodes": roots}], "asset": {"extras": credit or {}}}
        self.skin = {"joints": list(range(len(order)))}
        self.ibm = np.array([np.linalg.inv(m) for m in world])
        self.hang = hang
        self.prims = []
        for p in prims:
            pos = np.c_[p["pos"], np.ones(len(p["pos"]))] @ place.T
            slots = max(len(l) for l in p["links"]) or 1
            joints = np.zeros((len(pos), slots), int)
            weights = np.zeros((len(pos), slots))
            for v, link in enumerate(p["links"]):
                for s, (name, w) in enumerate(link.items()):
                    joints[v, s], weights[v, s] = index[name], w
            loose = weights.sum(1) == 0
            weights[loose, 0] = 1
            tex = p["tex"]
            for pattern, make in (textures or {}).items():
                if fnmatch.fnmatch(p["material"], pattern):
                    tex = make(tex)
            vcol = p.get("vcol")
            if vcol is not None:
                for pattern, make in (textures or {}).items():
                    if fnmatch.fnmatch(p["material"], pattern):
                        vcol = make(vcol[None])[0]
            self.prims.append(dict(pos=pos[:, :3], uv=p["uv"], joints=joints, weights=weights, tris=p["tris"], tex=tex,
                                   vcol=vcol))

    def arm_fix(self):
        """Bring arms that rest out to the side down to `hang` degrees from straight down."""
        rest = {B.bone(self.nodes[i]): m[:3, 3] for i, m in self.world({}, {}).items()}
        fix = {}
        for side, sign in (("L", 1), ("R", -1)):
            a, b = rest.get("upper_arm." + side), rest.get("forearm." + side)
            if a is None or b is None:
                continue
            d = (b - a) / np.linalg.norm(b - a)
            from_down = np.degrees(np.arccos(np.clip(-d[1], -1, 1)))
            if from_down > self.hang + 12:
                fix["upper_arm." + side] = -sign * (from_down - self.hang)
        return fix


def load(path, entry):
    """path: a .glb/.gltf/.dae, or a .zip holding entry['file']."""
    path = Path(path)
    hold = None
    if path.suffix.lower() == ".zip":
        hold = tempfile.TemporaryDirectory()
        with zipfile.ZipFile(path) as z:
            z.extractall(hold.name)
        path = next(Path(hold.name).rglob(entry["file"]))
    if path.suffix.lower() == ".dae":
        bind, prims = read_dae(path, entry.get("skip", ()), entry.get("scene_pose", False))
    else:
        bind, prims = read_gltf(path, entry.get("skip", ()))
    if "joint_fix" in entry:        # a skeleton exported at another scale or with another axis up than the mesh
        fix = np.eye(4); fix[:3, :3] = entry["joint_fix"]
        bind = {k: (up, fix @ m) for k, (up, m) in bind.items()}
    for p in prims:                  # e.g. eyelids that are shut in the bind pose
        hide = set(entry.get("hide_bones", ()))
        if hide:
            p["tris"] = np.array([t for t in p["tris"] if max(p["links"][t[0]], key=p["links"][t[0]].get) not in hide])
    model = Rigged(bind, prims, entry["bones"], entry.get("hang", 14), entry.get("textures"), entry.get("credit"))
    if hold:
        hold.cleanup()
    return model
