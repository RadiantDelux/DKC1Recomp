"""Models that come with no usable skeleton (game rips, low-poly figures, toys, flat characters).

Each is turned to face forward, stood on the ground at height 1, given joints (read off a front and side view, see
roster.py) and weighted to them. Models with their own skeleton but an odd resting pose are stood up first.
"""
import numpy as np
from pathlib import Path
from scipy.spatial import cKDTree
import autorig, loaders
import build_skin as B

BONES = [b[0] for b in autorig.SKELETON]


# ---------------------------------------------------------------- reading
def read_mesh(path, drop=()):
    """obj / glb meshes without their skeleton -> textured primitives in world space (needs trimesh)."""
    import trimesh
    sc = trimesh.load(path, process=False)
    if isinstance(sc, trimesh.Trimesh):
        sc = trimesh.Scene(sc)
    out = []
    for node in sc.graph.nodes_geometry:
        T, gname = sc.graph[node]
        g = sc.geometry[gname]
        vis = g.visual
        mat = getattr(vis, "material", None)
        name = str(getattr(mat, "name", gname))
        if name in drop:
            continue
        uv = getattr(vis, "uv", None)
        img = getattr(mat, "image", None) or getattr(mat, "baseColorTexture", None)
        if img is not None:
            tex = np.asarray(img.convert("RGB"), float)
        else:
            c = getattr(mat, "baseColorFactor", None)
            if c is None:
                c = getattr(mat, "diffuse", [200, 200, 200])
            c = np.array(c, float)[:3]
            tex = (c * 255 if c.max() <= 1 else c).reshape(1, 1, 3)
        pos = trimesh.transform_points(g.vertices, T)
        uv = np.zeros((len(pos), 2)) if uv is None else np.array(uv, float) * [1, -1] + [0, 1]
        out.append(dict(pos=pos, uv=uv, tex=tex, tris=np.array(g.faces), name=name))
    return out


def read_skinned(path, drop=(), loose=None):
    """A skinned glb as it stands at rest (node transforms applied through the skin), with each vertex's bones."""
    import json, struct
    blob = Path(path).read_bytes(); n = struct.unpack_from("<I", blob, 12)[0]
    j = json.loads(blob[20:20+n])
    r = object.__new__(B.Model); r.j, r.bin = j, blob[20+n+8:]
    nodes, world = j["nodes"], {}

    def walk(i, M):
        nd = nodes[i]
        if "matrix" in nd:
            L = np.array(nd["matrix"], float).reshape(4, 4).T
        else:
            L = np.eye(4)
            L[:3, :3] = B.quat_matrix(nd.get("rotation", [0, 0, 0, 1])) @ np.diag(nd.get("scale", [1, 1, 1]))
            L[:3, 3] = nd.get("translation", [0, 0, 0])
        world[i] = M @ L
        for c in nd.get("children", []):
            walk(c, world[i])
    for root in j["scenes"][j.get("scene", 0)]["nodes"]:
        walk(root, np.eye(4))
    above = {c: a for a, nd in enumerate(nodes) for c in nd.get("children", [])}
    prims, joints = [], {}
    for index, nd in enumerate(nodes):
        if "mesh" not in nd:
            continue
        if "skin" not in nd:                             # a loose piece (eyes, say): it follows the bone `loose`
            if loose is None:
                continue
            for p in j["meshes"][nd["mesh"]]["primitives"]:
                mat = j["materials"][p["material"]]
                if mat.get("name", "") in drop:
                    continue
                a = p["attributes"]
                pos = r.accessor(a["POSITION"]).astype(float)
                pos = (np.c_[pos, np.ones(len(pos))] @ world[index].T)[:, :3]
                uv = r.accessor(a["TEXCOORD_0"]).astype(float) if "TEXCOORD_0" in a else np.zeros((len(pos), 2))
                prims.append(dict(pos=pos, uv=uv, tex=r.texture(mat.get("pbrMetallicRoughness", {})),
                                  tris=r.accessor(p["indices"]).astype(int).reshape(-1, 3), name=mat.get("name", ""),
                                  links=[{loose: 1.0} for _ in pos]))
            continue
        sk = j["skins"][nd["skin"]]
        ibm = r.accessor(sk["inverseBindMatrices"]).reshape(-1, 4, 4).transpose(0, 2, 1)
        mats = np.array([world[q] @ ibm[k] for k, q in enumerate(sk["joints"])])
        names = [nodes[q].get("name", str(q)) for q in sk["joints"]]
        for k, q in enumerate(sk["joints"]):
            joints[names[k]] = (nodes[above[q]].get("name") if q in above else None, world[q][:3, 3].copy())
        for p in j["meshes"][nd["mesh"]]["primitives"]:
            a = p["attributes"]
            if j["materials"][p["material"]].get("name", "") in drop:
                continue
            pos = r.accessor(a["POSITION"]).astype(float)
            jj = r.accessor(a["JOINTS_0"]).astype(int); w = r.accessor(a["WEIGHTS_0"]).astype(float)
            total = w.sum(1, keepdims=True)
            w[total[:, 0] == 0, 0] = 1
            w = w / np.where(total == 0, 1, total)
            out = np.einsum("nk,nkij,nj->ni", w, mats[jj], np.c_[pos, np.ones(len(pos))])[:, :3]
            mat = j["materials"][p["material"]]
            links = []
            for row, ww in zip(jj, w):
                link = {}
                for q, v in zip(row, ww):
                    if v:
                        link[names[q]] = link.get(names[q], 0) + v
                links.append(link)
            prims.append(dict(pos=out, uv=r.accessor(a["TEXCOORD_0"]).astype(float) if "TEXCOORD_0" in a else np.zeros((len(out), 2)),
                              tex=r.texture(mat.get("pbrMetallicRoughness", {})),
                              tris=r.accessor(p["indices"]).astype(int).reshape(-1, 3),
                              name=mat.get("name", ""), links=links))
    return joints, prims


def _skinned_dae(path, entry):
    """A COLLADA model with its skeleton, as read_skinned gives it. entry["up"] = "z" when the file is z-up."""
    bind, prims = loaders.read_dae(path, entry.get("skip", ()), behind=entry.get("behind"))
    prims = [p for i, p in enumerate(prims) if p["material"] not in entry.get("drop", ()) and i not in entry.get("drop", ())]
    R = B.rot("x", -90)[:3, :3] if entry.get("up") == "z" else np.eye(3)
    for p in prims:
        p["name"], p["pos"] = p["material"], p["pos"] @ R.T
    return {n: (up, R @ m[:3, 3]) for n, (up, m) in bind.items()}, prims


def stand(prims, yaw):
    """Face forward, soles on y=0, height 1, centred. Returns the function that moves other points the same way."""
    R = B.rot("y", yaw)[:3, :3]
    a = np.concatenate([p["pos"][np.unique(p["tris"])] for p in prims]) @ R.T
    lo, hi = a.min(0), a.max(0)
    base, h = np.array([(lo[0]+hi[0])/2, lo[1], (lo[2]+hi[2])/2]), hi[1] - lo[1]
    move = lambda q: (q @ R.T - base) / h
    for p in prims:
        p["pos"] = move(p["pos"])
    return move


def subdivide(prim, longest):
    """Split triangles until no edge is longer than `longest`, so a long thin limb can bend."""
    pos, uv, tris = prim["pos"], prim["uv"], prim["tris"]
    for _ in range(5):
        e = np.stack([np.linalg.norm(pos[tris[:, i]] - pos[tris[:, (i+1) % 3]], axis=1) for i in range(3)], 1)
        if e.max() <= longest:
            break
        mids, P, U, out = {}, list(pos), list(uv), []

        def mid(a, b):
            key = (min(a, b), max(a, b))
            if key not in mids:
                mids[key] = len(P)
                P.append((pos[a] + pos[b]) / 2); U.append((uv[a] + uv[b]) / 2)
            return mids[key]
        for a, b, c in tris:
            ab, bc, ca = mid(a, b), mid(b, c), mid(c, a)
            out += [(a, ab, ca), (ab, b, bc), (ca, bc, c), (ab, bc, ca)]
        pos, uv, tris = np.array(P), np.array(U), np.array(out)
    return dict(prim, pos=pos, uv=uv, tris=tris)


# ---------------------------------------------------------------- weighting by joint positions
def weights(P, T, joints, radii, smooth):
    dn = np.zeros((len(P), len(BONES)))
    for k, (name, _, a, b, r) in enumerate(autorig.SKELETON):
        r = radii.get(name.split(".")[0] if name != "spine.005" else "head", radii.get(name, r))
        A, C = np.array(joints[a], float), np.array(joints[b], float)
        ab = C - A
        t = np.clip(((P - A) @ ab) / (ab @ ab), 0, 1)
        dn[:, k] = np.linalg.norm(P - (A + t[:, None] * ab), axis=1) / r
    w = np.exp(-9.0 * (dn - dn.min(1, keepdims=True)))
    w /= w.sum(1, keepdims=True)
    import scipy.sparse as sp
    e = np.r_[T[:, [0, 1]], T[:, [1, 2]], T[:, [2, 0]]]
    adj = sp.coo_matrix((np.ones(len(e)), (e[:, 0], e[:, 1])), shape=(len(P), len(P))).tocsr()
    adj = ((adj + adj.T) > 0).astype(float)
    deg = np.maximum(np.asarray(adj.sum(1)).ravel(), 1)
    for _ in range(smooth):
        w = 0.5 * w + 0.5 * (adj @ w) / deg[:, None]
    return w


def pick(P, colours, rule):
    """Vertices a rule speaks about: {"y": (lo, hi), "x": (lo, hi) of |x|, "z": (lo, hi), "hue": name}."""
    m = np.ones(len(P), bool)
    for key, column in (("y", P[:, 1]), ("x", np.abs(P[:, 0])), ("z", P[:, 2])):
        if key in rule:
            m &= (column >= rule[key][0]) & (column <= rule[key][1])
    if "side" in rule:
        m &= P[:, 0] * rule["side"] > 0
    if rule.get("hue") == "teal":
        m &= (colours[:, 1] > 1.35 * colours[:, 0] + 8) & (colours[:, 2] > 1.2 * colours[:, 0] + 8)
    return m


def vertex_colours(p):
    th, tw = p["tex"].shape[:2]
    u = (np.mod(p["uv"][:, 0], 1) * tw).astype(int) % tw
    v = (np.mod(p["uv"][:, 1], 1) * th).astype(int) % th
    return p["tex"][v, u]


def by_joints(prims, entry):
    """Weights from nearness to the bones, then the entry's "rules" (a big head is all head, and so on)."""
    joints = {k: np.array(v, float) for k, v in entry["joints"].items()}
    if entry.get("longest"):
        prims = [subdivide(p, entry["longest"]) for p in prims]
    P = np.concatenate([p["pos"] for p in prims])
    colours = np.concatenate([vertex_colours(p) for p in prims])
    start = np.cumsum([0] + [len(p["pos"]) for p in prims])
    T = np.concatenate([p["tris"] + s for p, s in zip(prims, start)])
    _, first, inv = np.unique(np.round(P * 2000).astype(int), axis=0, return_index=True, return_inverse=True)
    inv = inv.ravel()
    Q, U = P[first], inv[T]
    U = U[(U[:, 0] != U[:, 1]) & (U[:, 1] != U[:, 2]) & (U[:, 0] != U[:, 2])]
    w = weights(Q, U, joints, entry.get("radii", {}), entry.get("smooth", 3))
    for rule, bone in entry.get("rules", ()):
        m = pick(Q, colours[first], rule)
        w[m] = 0
        w[m, BONES.index(bone)] = 1
    if "blobs" in entry:                      # separate pieces of the mesh (limbs of their own): each moves as one
        import scipy.sparse as sp
        from scipy.sparse.csgraph import connected_components
        e = np.r_[U[:, [0, 1]], U[:, [1, 2]]]
        graph = sp.coo_matrix((np.ones(len(e)), (e[:, 0], e[:, 1])), shape=(len(Q), len(Q)))
        count, label = connected_components(graph, directed=False)
        for k in range(count):
            m = label == k
            bone = entry["blobs"]((Q[m].min(0) + Q[m].max(0)) / 2, Q[m].min(0), Q[m].max(0))
            if bone:
                w[m] = 0
                w[m, BONES.index(bone)] = 1
    w = w[inv]
    if "parts" in entry:                      # a model made of separate pieces: piece number -> the bones it may follow
        for i, p in enumerate(prims):
            allowed = entry["parts"].get(i)
            if allowed:
                m = slice(start[i], start[i+1])
                only = np.zeros(len(BONES)); only[[BONES.index(b) for b in allowed]] = 1
                v = w[m] * only + only * 1e-9
                w[m] = v / v.sum(1, keepdims=True)
    for i, p in enumerate(prims):
        ww = w[start[i]:start[i+1]]
        keep = np.argsort(-ww, axis=1)[:, :4]
        p["links"] = [{BONES[k]: float(ww[v, k]) for k in keep[v] if ww[v, k] > 0.01} for v in range(len(ww))]
    return prims, joints


def turn_between(have, want):
    a, b = have / np.linalg.norm(have), want / np.linalg.norm(want)
    v, c = np.cross(a, b), float(a @ b)
    k = np.array([[0, -v[2], v[1]], [v[2], 0, -v[0]], [-v[1], v[0], 0]])
    return np.eye(3) + k + k @ k / max(1 + c, 1e-3)


def repose(prims, joints, targets):
    """Change the resting pose: targets = {bone: direction it should point}, applied from the hips outwards."""
    seg = {b[0]: (b[2], b[3]) for b in autorig.SKELETON}
    parent = {b[0]: b[1] for b in autorig.SKELETON}
    cur = {}
    targets = {n: (joints[seg[n][1]] - joints[seg[n][0]] if t is None else t) for n, t in targets.items()}
    for name in BONES:
        up = cur[parent[name]] if parent[name] else np.eye(4)
        cur[name] = up.copy()
        if name in targets:
            a, b = seg[name]
            ja = up[:3, :3] @ joints[a] + up[:3, 3]; jb = up[:3, :3] @ joints[b] + up[:3, 3]
            R = turn_between(jb - ja, np.array(targets[name], float))
            m = np.eye(4); m[:3, :3] = R; m[:3, 3] = ja - R @ ja
            cur[name] = m @ up
    mats = np.array([cur[n] for n in BONES])
    for p in prims:
        w = np.zeros((len(p["pos"]), len(BONES) + 1))
        for v, link in enumerate(p["links"]):
            for n, x in link.items():
                w[v, BONES.index(n) if n != "tail" else len(BONES)] = x
        w /= w.sum(1, keepdims=True)
        p["links"] = [{("hips" if n == "tail" else n): x for n, x in link.items()} for link in p["links"]]
        p["pos"] = np.einsum("nk,kij,nj->ni", w, np.concatenate([mats, np.eye(4)[None]]), np.c_[p["pos"], np.ones(len(p["pos"]))])[:, :3]
    out = {}
    for k, v in joints.items():
        owner = next((b[0] for b in autorig.SKELETON if b[2] == k), None) or next(b[0] for b in autorig.SKELETON if b[3] == k)
        out[k] = cur[owner][:3, :3] @ v + cur[owner][:3, 3]
    return out


def swing_tail(prims, spec):
    """Raise and shorten a long tail that would otherwise trail far behind the sprite."""
    pivot = np.array(spec["pivot"], float)
    R = B.rot("x", spec["up"])[:3, :3]
    for p in prims:
        q = p["pos"]
        far = np.clip((pivot[2] - q[:, 2]) / 0.12, 0, 1)[:, None]            # 0 at the body, 1 well out on the tail
        far = far * (q[:, 1:2] < spec.get("below", 2))
        moved = (q - pivot) * spec.get("scale", 1.0) @ R.T + pivot
        p["pos"] = q + (moved - q) * far


def thicken(prims, by):
    for p in prims:
        p["pos"] = p["pos"] * [1, 1, by]


class Cutout(loaders.Rigged):
    """A paper-thin character: forward and backward swings happen in the plane of the drawing, so they show."""
    def posed(self, pose):
        if not getattr(self, "solid", False):
            pose = {k: [("z", -d) if a == "x" else (a, d) for a, d in v] for k, v in pose.items()}
        return super().posed(pose)


class Waddle(loaders.Rigged):
    """A character in a long robe: the legs hardly show, so the whole body rocks from foot to foot."""
    sits = True

    def posed(self, pose):
        turn = lambda n: sum(d for a, d in pose.get(n, ()) if a == "x" and not isinstance(d, np.ndarray))
        sway = (turn("thigh.L") - turn("thigh.R")) * 0.14
        if sway:
            pose = dict(pose)
            pose["spine.001"] = list(pose.get("spine.001", [])) + [("z", sway)]
        return super().posed(pose)


def find(folder, entry):
    """The entry's model file in the models folder: as it is, or inside the download it came in (entry["zip"])."""
    import atexit, shutil, tempfile, zipfile
    folder, pattern = Path(folder), entry["file"]
    if "zip" not in entry:
        path = next(folder.rglob("*" + pattern), None)
        if path is None:
            raise SystemExit(f"{pattern} not found in {folder}")
        return path
    z = next(folder.rglob("*" + entry["zip"]), None)
    if z is None:
        raise SystemExit(f"{entry['zip']} not found in {folder}")
    hold = Path(tempfile.mkdtemp())
    atexit.register(shutil.rmtree, hold, True)
    out = hold / "files"
    zipfile.ZipFile(z).extractall(out)
    for inner in list(out.rglob("*.zip")):
        zipfile.ZipFile(inner).extractall(inner.with_suffix(""))
    path = next((q for q in sorted(out.rglob("*")) if q.as_posix().endswith(pattern)), None)
    if path is None:
        raise SystemExit(f"{pattern} not found inside {z.name}")
    return path


def _unfuse(prims):
    """Drop the triangles that join an arm to a leg or the hips; they would stretch into sheets when the arm moves."""
    for p in prims:
        links = []
        for link in p["links"]:                        # no vertex follows both an arm and the body
            top = max(link, key=link.get).split(".")[0] if link else ""
            if top in ("forearm", "hand"):
                no = ("hips", "thigh", "shin", "foot", "spine")
            elif top == "upper_arm":
                no = ("hips", "thigh", "shin", "foot")
            elif top in ("hips", "thigh", "shin"):
                no = ("forearm", "hand", "upper_arm")
            else:
                no = ("forearm", "hand")
            keep = {n: x for n, x in link.items() if n.split(".")[0] not in no}
            total = sum(keep.values()) or 1
            links.append({n: x / total for n, x in keep.items()})
        p["links"] = links
        top = [max(link, key=link.get).split(".")[0] if link else "" for link in links]
        arm = np.array([t in ("forearm", "hand") for t in top])
        low = np.array([t in ("hips", "thigh", "shin", "spine") for t in top])
        upper = np.array([t == "upper_arm" for t in top])
        legs = np.array([t in ("hips", "thigh", "shin") for t in top])
        t = p["tris"]
        p["tris"] = t[~((arm[t].any(1) & low[t].any(1)) | (upper[t].any(1) & legs[t].any(1)))]


def _lose(p, unwanted):
    """Drop the loose pieces of a mesh whose bounds `unwanted(lo, hi)` accepts."""
    import scipy.sparse as sp
    from scipy.sparse.csgraph import connected_components
    _, inv = np.unique(np.round(p["pos"] * 2000).astype(int), axis=0, return_inverse=True)
    U = inv.ravel()[p["tris"]]
    n = int(inv.max()) + 1
    e = np.r_[U[:, [0, 1]], U[:, [1, 2]]]
    _, label = connected_components(sp.coo_matrix((np.ones(len(e)), (e[:, 0], e[:, 1])), shape=(n, n)), directed=False)
    piece = label[U[:, 0]]
    gone = np.zeros(len(U), bool)
    for k in np.unique(piece):
        v = p["pos"][p["tris"][piece == k].ravel()]
        if unwanted(v.min(0), v.max(0)):
            gone |= piece == k
    p["tris"] = p["tris"][~gone]


def build(path, entry):
    kind = entry["kit"]
    path = Path(path)
    if kind == "dae":                                    # has a skeleton
        bind, prims = loaders.read_dae(path, entry.get("skip", ()))
        fix = np.eye(4); fix[:3, :3] = entry["joint_fix"]
        bind = {k: (up, fix @ m) for k, (up, m) in bind.items()}
        if "tail" in entry:
            swing_tail(prims, entry["tail"])
        return loaders.Rigged(bind, prims, entry["bones"], entry.get("hang", 14))
    if kind == "skinned":                                # has a skeleton; its bones are renamed to ours and it is stood up
        if "reader" in entry:                            # a format of its own, see readers.py
            raw, prims = entry["reader"](path)
        elif path.suffix.lower() == ".dae":
            raw, prims = _skinned_dae(path, entry)
        else:
            raw, prims = read_skinned(path, entry.get("drop", ()), loose=entry.get("loose"))
        if "hide" in entry:                              # shut eyelids and the like, by the start of their bones' names
            for p in prims:
                shut = np.array([bool(link) and max(link, key=link.get).startswith(entry["hide"]) for link in p["links"]])
                p["tris"] = p["tris"][~shut[p["tris"]].any(1)]
        for i, p in enumerate(prims):
            if i in entry.get("front", ()):                                      # face pieces: in front of the head card
                p["lift_front"] = True
            if np.ptp(p["pos"], axis=0).max() > entry.get("oversize", 1e9):      # parts exported in another unit
                p["pos"] = p["pos"] * [-1, -1, -1] / entry["shrink"]
        for p in prims:
            if p.get("lift_front"):
                p["pos"] = p["pos"] + [.25, 0, 0]                                # the source faces +x
        move = stand(prims, entry["turn"])
        names = entry["names"](raw)                      # source bone -> ours
        for p in prims:
            out = []
            for link in p["links"]:
                new = {}
                for n, x in link.items():
                    new[names.get(n, "hips")] = new.get(names.get(n, "hips"), 0) + x
                out.append(new)
            p["links"] = out
        at = {n: move(pos[None])[0] for n, (_, pos) in raw.items()}
        joints = entry["places"](at)
        if "shape" in entry:
            for p in prims:
                p["pos"] = entry["shape"](p["pos"])
        if "neutral" in entry:
            joints = repose(prims, joints, entry["neutral"])
            stand_again = stand(prims, 0)
            joints = {k: stand_again(v[None])[0] for k, v in joints.items()}
    else:                                                # a bare mesh
        if "reduce" in entry:                            # millions of triangles: simplify, keeping colours per corner
            P, T, C = autorig.reduce(path, entry["reduce"])
            prims = [dict(pos=P.astype(float), uv=np.zeros((len(P), 2)), vcol=C.astype(float), tris=T,
                          tex=np.full((1, 1, 3), 128.0), name="")]
        elif "reader" in entry:
            prims = entry["reader"](path)
        elif path.suffix.lower() == ".dae":              # read its geometry only (z is up) and rig it afresh
            _, prims = loaders.read_dae(path, entry.get("drop", ()))
            prims = [dict(pos=p["pos"] if entry.get("up") == "y" else p["pos"] @ B.rot("x", -90)[:3, :3].T, uv=p["uv"], tex=p["tex"], tris=p["tris"],
                          name=p["material"]) for p in prims]
        elif entry.get("posed"):                          # a skeleton with meaningless bone names: take it at rest
            _, prims = read_skinned(path, entry.get("drop", ()), loose=entry.get("loose"))
        else:
            prims = read_mesh(path, entry.get("drop", ()))
        for p in prims:
            if "paint" in entry and p.get("name") in entry["paint"]:
                p["tex"] = np.array([[entry["paint"][p["name"]]]], float)
        stand(prims, entry.get("turn", 0))
        for p in prims:
            p["pos"] = p["pos"] - [entry.get("xc", 0.0), 0, entry.get("zc", 0.0)]
        if "shape" in entry:                             # change the model's own shape (hair, say)
            for p in prims:
                if entry.get("longest"):
                    p.update(subdivide(p, entry["longest"]))
                p["pos"] = entry["shape"](p["pos"])
        if "cut" in entry:                               # leave a prop out
            for p in prims:
                gone = entry["cut"](*p["pos"].T)
                p["tris"] = p["tris"][~gone[p["tris"]].all(1)]
        if "lose" in entry:                              # separate pieces to leave out, told apart by their bounds
            for p in prims:
                _lose(p, entry["lose"])
        if "tail" in entry:
            swing_tail(prims, entry["tail"])
        prims, joints = by_joints(prims, entry)
        if "held" in entry:                              # turn a held object about the hand, before anything else
            h = entry["held"]
            R, pivot = B.rot("x", h["turn"])[:3, :3], np.array(h["pivot"], float)
            for p in prims:
                x, y, z = p["pos"].T
                m = h["where"](x, y, z)
                p["pos"] = np.where(m[:, None], (p["pos"] - pivot) * h.get("scale", 1.0) @ R.T + pivot, p["pos"])
                p["links"] = [{h["bone"]: 1.0} if mm else link for mm, link in zip(m, p["links"])]
        if entry.get("unfuse"):                          # hands modelled touching the thighs: part them
            _unfuse(prims)
        if "neutral" in entry:
            joints = repose(prims, joints, entry["neutral"])
    bind = {}
    for name, parent, a, _, _ in autorig.SKELETON:
        m = np.eye(4); m[:3, 3] = joints[a]
        bind[name] = (parent, m)
    for p in prims:
        if "glint" in entry:                             # pure black vanishes into the game's dark backgrounds
            black = p["tex"].max(-1, keepdims=True) < 30
            p["tex"] = np.where(black, np.array(entry["glint"], float), p["tex"])
    for p in prims:
        p["material"] = p.get("name", "")
    cls = Cutout if entry.get("cutout") else Waddle if entry.get("waddle") else loaders.Rigged
    model = cls(bind, prims, {n: n for n in BONES}, entry.get("hang", 14), entry.get("textures"))
    model.cart_width = entry.get("cart_width", B.CELL)
    model.must = entry.get("must", ())                   # colours the palette has to hold
    if "keep" in entry:                                  # a face low on the body: show more of it above the cart
        model.cart_keep = entry["keep"]
    if entry.get("sits"):                                # hardly any legs: ride sitting on the animal
        model.sits = True
    return model
