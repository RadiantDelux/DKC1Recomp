"""Rig a plain, unrigged scan-like mesh (one or more triangle meshes, no skeleton) for the skin builder.

You give the joint positions once (read off a front and side view of the model, see roster.py); this
builds the skeleton, works out how much each vertex follows each bone and hands the result to the loader
like any other rigged model. Very large meshes are first reduced to a few thousand triangles (cached
next to the model as <name>.mesh.npz); that needs `pip install fast-simplification`.
"""
import io, json, struct
from pathlib import Path
import numpy as np
import scipy.sparse as sp
from scipy.spatial import cKDTree
from PIL import Image

# bone -> (parent, joint, segment end, radius around the segment in model units, "L"/"R" landmark suffix)
SKELETON = [
    ("hips",        None,          "pelvis",   "waist",    0.13),
    ("spine.001",   "hips",        "waist",    "neck",     0.135),
    ("spine.005",   "spine.001",   "neck",     "top",      0.10),
    ("upper_arm.L", "spine.001",   "shoulder.L", "elbow.L",  0.05),
    ("forearm.L",   "upper_arm.L", "elbow.L",  "wrist.L",  0.04),
    ("hand.L",      "forearm.L",   "wrist.L",  "fingers.L", 0.035),
    ("upper_arm.R", "spine.001",   "shoulder.R", "elbow.R",  0.05),
    ("forearm.R",   "upper_arm.R", "elbow.R",  "wrist.R",  0.04),
    ("hand.R",      "forearm.R",   "wrist.R",  "fingers.R", 0.035),
    ("thigh.L",     "hips",        "hip.L",    "knee.L",   0.075),
    ("shin.L",      "thigh.L",     "knee.L",   "ankle.L",  0.055),
    ("foot.L",      "shin.L",      "ankle.L",  "toe.L",    0.05),
    ("thigh.R",     "hips",        "hip.R",    "knee.R",   0.075),
    ("shin.R",      "thigh.R",     "knee.R",   "ankle.R",  0.055),
    ("foot.R",      "shin.R",      "ankle.R",  "toe.R",    0.05),
]


def read_glb(path):
    """-> (positions, triangles, colours 0-255) of every mesh in the file, welded; colours from textures or vertex colours."""
    d = Path(path).read_bytes()
    n = struct.unpack_from("<I", d, 12)[0]
    j = json.loads(d[20:20 + n]); blob = d[20 + n + 8:]
    kinds = {5126: np.float32, 5125: np.uint32, 5123: np.uint16, 5121: np.uint8}
    comps = {"VEC4": 4, "VEC3": 3, "VEC2": 2, "SCALAR": 1}

    def acc(i):
        a = j["accessors"][i]; v = j["bufferViews"][a["bufferView"]]
        nc = comps[a["type"]]
        return np.frombuffer(blob, kinds[a["componentType"]], a["count"] * nc,
                             v.get("byteOffset", 0) + a.get("byteOffset", 0)).reshape(-1, nc)
    return j, blob, acc


def reduce(path, target=24000):
    import fast_simplification as fs
    j, blob, acc = read_glb(path)
    prims = [p for m in j["meshes"] for p in m["primitives"]]
    total = sum(len(acc(p["indices"])) // 3 for p in prims)
    Ps, Ts, Cs, off = [], [], [], 0
    for p in prims:
        a = p["attributes"]; pos = acc(a["POSITION"]); tris = acc(p["indices"]).reshape(-1, 3)
        if "TEXCOORD_0" in a:
            mat = j["materials"][p["material"]]["pbrMetallicRoughness"]
            img = j["images"][j["textures"][mat["baseColorTexture"]["index"]]["source"]]
            v = j["bufferViews"][img["bufferView"]]; s = v.get("byteOffset", 0)
            tex = np.asarray(Image.open(io.BytesIO(blob[s:s + v["byteLength"]])).convert("RGB"))
            uv = acc(a["TEXCOORD_0"]); th, tw = tex.shape[:2]
            col = tex[(np.mod(uv[:, 1], 1) * th).astype(int) % th, (np.mod(uv[:, 0], 1) * tw).astype(int) % tw].astype(np.float32)
        else:
            lin = np.clip(acc(a["COLOR_0"])[:, :3].astype(np.float32), 0, 1)
            col = np.where(lin <= 0.0031308, lin * 12.92, 1.055 * lin ** (1 / 2.4) - 0.055) * 255
        q = np.round(pos.astype(np.float64) * 1e5).astype(np.int64)
        _, first, inv = np.unique(q, axis=0, return_index=True, return_inverse=True); inv = inv.ravel()
        wp = pos[first].astype(np.float32); wt = inv[tris]
        wt = wt[(wt[:, 0] != wt[:, 1]) & (wt[:, 1] != wt[:, 2]) & (wt[:, 0] != wt[:, 2])]
        goal = max(2000, int(target * len(wt) / total))
        P, T = fs.simplify(wp, wt.astype(np.int32), target_reduction=max(0, 1 - goal / len(wt)), agg=7)
        _, nn = cKDTree(pos).query(P, k=10)
        Ps.append(P); Ts.append(T + off); Cs.append(col[nn].mean(1)); off += len(P)
    return np.concatenate(Ps), np.concatenate(Ts), np.concatenate(Cs)


def weigh(P, T, joints, sharp=9.0, smooth=5, colours=None):
    """Weight of every vertex on every bone: nearness to the bone (in units of its radius), then blurred over the mesh."""
    names = [b[0] for b in SKELETON]
    dn = np.zeros((len(P), len(names)))
    for k, (name, _, a, b, r) in enumerate(SKELETON):
        A, B = np.array(joints[a], float), np.array(joints[b], float)
        ab = B - A
        t = np.clip(((P - A) @ ab) / (ab @ ab), 0, 1)
        dn[:, k] = np.linalg.norm(P - (A + t[:, None] * ab), axis=1) / r
    w = np.exp(-sharp * (dn - dn.min(1, keepdims=True)))
    w /= w.sum(1, keepdims=True)
    pinned = None
    if colours is not None:
        # bare forearms and hands (and a wristband) next to an arm bone belong to the arm, even when pressed against the chest
        r, g, b = colours[:, 0], colours[:, 1], colours[:, 2]
        skin = (r > 18) & (b < 0.95 * r) & (g > 0.4 * r) & (g < 0.8 * r)
        arm = [k for k, n in enumerate(names) if n.split(".")[0] in ("upper_arm", "forearm", "hand")]
        low = [k for k in arm if names[k].split(".")[0] != "upper_arm"]
        upper = [k for k in arm if k not in low]
        near = (dn[:, low].min(1) < 2.3) & (dn[:, low].min(1) < 0.75 * dn[:, upper].min(1))   # not the elbow
        band = (r > 150) & (g > 150) & (b > 140) & (np.abs(r - b) < 45) & (dn[:, low].min(1) < 1.3)
        pinned = (skin & near) | band
        only = np.zeros_like(dn, bool); only[:, arm] = True
        sel = np.exp(-sharp * 2 * (np.where(only, dn, 1e9) - np.where(only, dn, 1e9).min(1, keepdims=True)))
        sel /= sel.sum(1, keepdims=True)
        w[pinned] = sel[pinned]
    e = np.r_[T[:, [0, 1]], T[:, [1, 2]], T[:, [2, 0]]]
    adj = sp.coo_matrix((np.ones(len(e)), (e[:, 0], e[:, 1])), shape=(len(P), len(P))).tocsr()
    adj = ((adj + adj.T) > 0).astype(float)
    deg = np.asarray(adj.sum(1)).ravel()
    for _ in range(smooth):
        w = 0.5 * w + 0.5 * (adj @ w) / np.maximum(deg, 1)[:, None]
        if pinned is not None:
            w[pinned] = sel[pinned]
    keep = np.argsort(-w, axis=1)[:, :4]
    out = np.zeros_like(w)
    rows = np.arange(len(P))[:, None]
    out[rows, keep] = w[rows, keep]
    out /= out.sum(1, keepdims=True)
    return names, out, pinned


def neutralize(P, T, joints, weights, names, targets):
    """Re-pose the mesh and joints with linear skinning: targets = {bone: (direction its segment should point)}.
    Bones are taken parent first, each turned about its joint so that it ends up pointing the asked way."""
    parent = {b[0]: b[1] for b in SKELETON}
    seg = {b[0]: (b[2], b[3]) for b in SKELETON}
    joints = {k: np.array(v, float) for k, v in joints.items()}
    cur = {n: np.eye(4) for n in names}              # world transform of each bone so far
    for name in names:
        up = cur[parent[name]] if parent[name] else np.eye(4)
        cur[name] = up.copy()
        if name in targets:
            a, b = seg[name]
            ja = up[:3, :3] @ joints[a] + up[:3, 3]; jb = up[:3, :3] @ joints[b] + up[:3, 3]
            have = (jb - ja) / np.linalg.norm(jb - ja); want = np.array(targets[name], float); want /= np.linalg.norm(want)
            v = np.cross(have, want); c = float(have @ want)
            k = np.array([[0, -v[2], v[1]], [v[2], 0, -v[0]], [-v[1], v[0], 0]])
            R = np.eye(3) + k + k @ k / max(1 + c, 1e-3)
            turn = np.eye(4); turn[:3, :3] = R; turn[:3, 3] = ja - R @ ja
            cur[name] = turn @ up
    mats = np.array([cur[n] for n in names])
    h = np.c_[P, np.ones(len(P))]
    moved = np.einsum("nk,kij,nj->ni", weights, mats, h)[:, :3]
    # skin that was fused to the arms (crossed over the chest) is stretched into streaks: cut those triangles out
    def longest(Q):
        return np.max([np.linalg.norm(Q[T[:, i]] - Q[T[:, (i + 1) % 3]], axis=1) for i in range(3)], axis=0)
    before, after = longest(P), longest(moved)
    keep = ~((after > 2.0 * before) & (after > 0.03))
    new = {}
    for k, v in joints.items():
        owner = next((b[0] for b in SKELETON if b[2] == k), None) or next((b[0] for b in SKELETON if b[3] == k), None)
        m = cur[owner] if owner else np.eye(4)
        new[k] = m[:3, :3] @ v + m[:3, 3]
    return moved, T[keep], new


def tube(a, b, rings, colour, sides=8):
    """A closed tube from a to b; rings = [(position 0..1, radius)]. -> vertices, triangles, colours."""
    a, b = np.array(a, float), np.array(b, float)
    axis = (b - a) / np.linalg.norm(b - a)
    u = np.cross(axis, [0, 0, 1.0]); u = u / np.linalg.norm(u) if np.linalg.norm(u) > 1e-6 else np.array([1.0, 0, 0])
    v = np.cross(axis, u)
    V, T = [], []
    for t, r in rings:
        for s in range(sides):
            ang = 2 * np.pi * s / sides
            V.append(a + (b - a) * t + r * (np.cos(ang) * u + np.sin(ang) * v))
    for i in range(len(rings) - 1):
        for s in range(sides):
            p, q = i * sides + s, i * sides + (s + 1) % sides
            T += [(p, q, p + sides), (q, q + sides, p + sides)]
    for end, i in ((a, 0), (b, len(rings) - 1)):
        V.append(end); c = len(V) - 1
        for s in range(sides):
            p, q = i * sides + s, i * sides + (s + 1) % sides
            T.append((c, q, p) if i == 0 else (c, p, q))
    return np.array(V), np.array(T), np.tile(np.array(colour, float), (len(V), 1))


def replace_arms(P, T, C, w, names, joints, pinned, dirs):
    """Drop the arm skin that is fused to the body and put plain forearms, hands and wristbands on the elbows instead."""
    used = np.zeros(len(P), bool)
    T = T[~pinned[T].any(1)]
    used[T.ravel()] = True
    lit = pinned & (C[:, 0] > 110) & (C[:, 0] < 210)
    skin_colour = np.median(C[lit if lit.sum() > 20 else pinned], axis=0)
    remap = np.cumsum(used) - 1
    P, C, w = P[used], C[used], w[used]; T = remap[T]
    Ps, Ts, Cs, Ws = [P], [T], [C], [w]
    new = dict(joints)
    for s in "LR":
        e = np.array(joints["elbow." + s]); d = np.array(dirs[s], float); d /= np.linalg.norm(d)
        length = np.linalg.norm(np.array(joints["wrist." + s]) - e)
        wrist = e + d * length; tip = wrist + d * 0.075
        new["wrist." + s], new["fingers." + s] = wrist, tip
        parts = [(e - d * .04, wrist, [(0, .038), (.2, .037), (.85, .027), (1, .025)], skin_colour, "forearm." + s),
                 (wrist - d * .035, wrist + d * .02, [(0, .029), (1, .029)], (235, 235, 235), "hand." + s),
                 (wrist, tip, [(0, .027), (.3, .034), (.75, .028), (1, .012)], skin_colour, "hand." + s)]
        for p0, p1, rings, col, bone in parts:
            V, TT, CC = tube(p0, p1, rings, col)
            wt = np.zeros((len(V), len(names))); wt[:, names.index(bone)] = 1
            Ts.append(TT + sum(len(x) for x in Ps)); Ps.append(V); Cs.append(CC); Ws.append(wt)
    return np.concatenate(Ps), np.concatenate(Ts), np.concatenate(Cs), np.concatenate(Ws), new


def load(path, entry):
    import loaders
    path = Path(path)
    cache = Path(__file__).parent / (path.stem + ".mesh.npz")      # next to this script, the model may be read-only
    if cache.exists():
        z = np.load(cache); P, T, C = z["pos"], z["tris"], z["col"]
    else:
        P, T, C = reduce(path, entry.get("triangles", 24000))
        np.savez(cache, pos=P, tris=T, col=C)
    box = entry.get("crop")                       # drop stray geometry: [xmin, xmax, ymin, ymax, zmin, zmax]
    joints = {k: np.array(v, float) for k, v in entry["joints"].items()}
    names, w, pinned = weigh(P, T, joints, colours=C if entry.get("pin_skin") else None)
    if "neutral" in entry:
        P, T, joints = neutralize(P, T, joints, w, names, entry["neutral"])
    if entry.get("new_forearms"):
        P, T, C, w, joints = replace_arms(P, T, C, w, names, joints, pinned, entry["new_forearms"])
    bind = {}
    for name, parent, a, _, _ in SKELETON:
        m = np.eye(4); m[:3, 3] = joints[a]
        bind[name] = (parent, m)
    links = [{names[k]: float(w[v, k]) for k in np.nonzero(w[v])[0]} for v in range(len(P))]
    prim = dict(pos=P.astype(float), uv=np.zeros((len(P), 2)), links=links, tex=np.full((1, 1, 3), 255.0),
                material="scan", tris=T.astype(int), vcol=C.astype(float))
    return loaders.Rigged(bind, [prim], {n: n for n in names}, entry.get("hang", 14), entry.get("textures"), entry.get("credit"))
