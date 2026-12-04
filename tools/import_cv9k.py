#!/usr/bin/env python3
"""
Converts the modular CV9-K source package (CV9K_Assembled.glb + CV9K_manifest.json + textures/)
into Vectorpoint's native modular weapon + separate Gunsmith attachment glTF 2.0 assets:

  1. models/weapons/models/cv9k/cv9k.gltf + cv9k.bin + tex/*.png
     - Clean modular base CV9-K (Receiver, Handguard, PistolGrip, Stock, Controls, animated
       Bolt + ChargingHandle, animated windowed 35-rd Magazine, AND mechanically folding/deploying
       Front & Rear BUIS flip-up iron sights!).
     - Explicit Vectorpoint rig markers matching exact CV9K_manifest.json sockets!
  2. models/weapons/attachments/cv9k_muzzle_comp.gltf    (CV9-K Copper-Baffle Compensator)
  3. models/weapons/attachments/cv9k_optic_rd1.gltf      (VOSS RD-1 Red Dot w/ tinted AR front/rear lenses)
  4. models/weapons/attachments/cv9k_foregrip.gltf       (CV9-K Stippled Vertical Foregrip)
  5. models/weapons/attachments/cv9k_light_lumo.gltf     (LUMO-1000 Tactical Light + Top-Rail Tape Switch)
"""

import io
import json
import math
import os
import struct
import sys

import numpy as np
from PIL import Image

DEFAULT_SRC = r"C:\Users\Tim\.gemini\antigravity\brain\22ddd411-2565-4e2e-8d46-3f80ba652f4d\scratch\cv9k_src"

# Proper -90 deg rotation around +Y: (gx forward, gy up, gz right) -> (out_x=-gz, out_y=gy, out_z=gx)
# Det = +1 (zero mirroring, preserves triangle winding & rollmarks). Vectorpoint's transformPoint
# flips x = -x to D3D11 LH (+X right, +Y up, +Z forward).
def rot_to_vp(v):
    """Transforms Nx3 or 3-vector from CV9K GLB space (X fwd, Y up, Z right) to Vectorpoint glTF space."""
    arr = np.asarray(v, dtype=np.float64)
    if arr.ndim == 1:
        return np.array([-arr[2], arr[1], arr[0]], dtype=np.float64)
    out = np.empty_like(arr)
    out[:, 0] = -arr[:, 2]
    out[:, 1] = arr[:, 1]
    out[:, 2] = arr[:, 0]
    return out


def rot_z_90(pts, pivot, sign=+1.0):
    """Rotates Nx3 points by sign*90 deg around +Z passing through pivot (for CV9K flip-up BUIS blades!).
       sign=+1: (dx, dy, dz) -> (-dy, +dx, dz)  (rear flip blade +X -> +Y upright!)
       sign=-1: (dx, dy, dz) -> (+dy, -dx, dz)  (front flip blade -X -> +Y upright!)"""
    p = np.asarray(pts, dtype=np.float64) - pivot
    out = np.empty_like(p)
    if sign > 0:
        out[:, 0] = -p[:, 1]
        out[:, 1] =  p[:, 0]
        out[:, 2] =  p[:, 2]
    else:
        out[:, 0] =  p[:, 1]
        out[:, 1] = -p[:, 0]
        out[:, 2] =  p[:, 2]
    return out + pivot


def rot_z_90_nrm(nrms, sign=+1.0):
    n = np.asarray(nrms, dtype=np.float64)
    out = np.empty_like(n)
    if sign > 0:
        out[:, 0] = -n[:, 1]
        out[:, 1] =  n[:, 0]
        out[:, 2] =  n[:, 2]
    else:
        out[:, 0] =  n[:, 1]
        out[:, 1] = -n[:, 0]
        out[:, 2] =  n[:, 2]
    return out


def load_glb(path):
    with open(path, "rb") as f:
        magic, ver, total = struct.unpack("<4sII", f.read(12))
        if magic != b"glTF":
            raise ValueError(f"Not a GLB file: {path}")
        clen, ctype = struct.unpack("<II", f.read(8))
        j = json.loads(f.read(clen))
        blen, btype = struct.unpack("<II", f.read(8))
        blob = f.read(blen)
    return j, blob


def node_mat(n):
    if "matrix" in n:
        return np.array(n["matrix"], dtype=np.float64).reshape(4, 4).T
    M = np.eye(4, dtype=np.float64)
    t = n.get("translation", [0.0, 0.0, 0.0])
    s = n.get("scale", [1.0, 1.0, 1.0])
    x, y, z, w = n.get("rotation", [0.0, 0.0, 0.0, 1.0])
    R = np.array([
        [1 - 2 * (y * y + z * z), 2 * (x * y - z * w),     2 * (x * z + y * w),     0.0],
        [2 * (x * y + z * w),     1 - 2 * (x * x + z * z), 2 * (y * z - x * w),     0.0],
        [2 * (x * z - y * w),     2 * (y * z + x * w),     1 - 2 * (x * x + y * y), 0.0],
        [0.0,                     0.0,                     0.0,                     1.0],
    ], dtype=np.float64)
    M[:3, 3] = t
    return M @ R @ np.diag([s[0], s[1], s[2], 1.0])


def read_accessor(j, blob, acc_idx):
    acc = j["accessors"][acc_idx]
    bv = j["bufferViews"][acc["bufferView"]]
    comp_map = {5120: np.int8, 5121: np.uint8, 5122: np.int16, 5123: np.uint16, 5125: np.uint32, 5126: np.float32}
    ncomp_map = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}
    dt = comp_map[acc["componentType"]]
    nc = ncomp_map[acc["type"]]
    cnt = acc["count"]
    off = bv.get("byteOffset", 0) + acc.get("byteOffset", 0)
    stride = bv.get("byteStride", 0)
    item_sz = np.dtype(dt).itemsize * nc
    if stride and stride != item_sz:
        out = np.empty((cnt, nc), dtype=dt)
        for i in range(cnt):
            out[i] = np.frombuffer(blob, dtype=dt, count=nc, offset=off + i * stride)
    else:
        out = np.frombuffer(blob, dtype=dt, count=cnt * nc, offset=off).reshape(cnt, nc).copy()
    if nc == 1:
        return out.reshape(-1)
    return out


def compute_world_mats(j):
    nodes = j["nodes"]
    parent = {}
    for idx, n in enumerate(nodes):
        for ch in n.get("children", []):
            parent[ch] = idx
    wmats = {}
    for idx in range(len(nodes)):
        chain = []
        cur = idx
        while cur is not None:
            chain.append(cur)
            cur = parent.get(cur)
        M = np.eye(4, dtype=np.float64)
        for k in reversed(chain):
            M = M @ node_mat(nodes[k])
        wmats[idx] = M
    return wmats


def save_resized_tex(src_path, dst_path, max_dim):
    os.makedirs(os.path.dirname(dst_path), exist_ok=True)
    im = Image.open(src_path)
    if max(im.size) > max_dim:
        scale = max_dim / float(max(im.size))
        nw = max(4, int(round(im.size[0] * scale)))
        nh = max(4, int(round(im.size[1] * scale)))
        im = im.resize((nw, nh), Image.Resampling.LANCZOS)
    im.save(dst_path, optimize=False)


def export_part_gltf(out_dir, slug, prim_records, tex_src_dir, tex_max_map,
                     skinned=False, markers=None, generator="Vectorpoint tools/import_cv9k.py"):
    """Writes <out_dir>/<slug>.gltf + <slug>.bin + resized PBR textures."""
    os.makedirs(out_dir, exist_ok=True)
    buf = bytearray()
    bvs, accs, images, textures, mats, prims = [], [], [], [], [], []
    img_cache = {}
    mat_cache = {}

    def push(raw, comp_type, acc_type, count, target=None, minmax=False, arr=None):
        while len(buf) % 4 != 0:
            buf.append(0)
        off = len(buf)
        buf.extend(raw)
        bv = {"buffer": 0, "byteOffset": off, "byteLength": len(raw)}
        if target is not None:
            bv["target"] = target
        bvi = len(bvs)
        bvs.append(bv)
        acc = {"bufferView": bvi, "componentType": comp_type, "count": int(count), "type": acc_type}
        if minmax and arr is not None and len(arr):
            acc["min"] = [float(x) for x in arr.min(axis=0)]
            acc["max"] = [float(x) for x in arr.max(axis=0)]
        ai = len(accs)
        accs.append(acc)
        return ai

    def get_tex(fname, max_dim=1024):
        if not fname:
            return None
        if fname not in img_cache:
            src_p = os.path.join(tex_src_dir, fname)
            dst_p = os.path.join(out_dir, fname)
            save_resized_tex(src_p, dst_p, max_dim)
            ii = len(images)
            images.append({"uri": fname})
            textures.append({"source": ii, "sampler": 0})
            img_cache[fname] = ii
        return img_cache[fname]

    def get_mat(mspec):
        key = mspec["name"]
        if key in mat_cache:
            return mat_cache[key]
        max_dim = tex_max_map.get(mspec.get("part_key", ""), 1024)
        pbr = {
            "baseColorFactor": mspec.get("baseColorFactor", [1.0, 1.0, 1.0, 1.0]),
            "roughnessFactor": float(mspec.get("rough", 1.0)),
            "metallicFactor": float(mspec.get("metal", 1.0)),
        }
        bt = get_tex(mspec.get("albedo"), max_dim)
        if bt is not None:
            pbr["baseColorTexture"] = {"index": bt}
        ot = get_tex(mspec.get("orm"), max_dim)
        if ot is not None:
            pbr["metallicRoughnessTexture"] = {"index": ot}
        mobj = {"name": key, "pbrMetallicRoughness": pbr}
        nt = get_tex(mspec.get("normal"), max_dim)
        if nt is not None:
            mobj["normalTexture"] = {"index": nt}
        if mspec.get("alphaMode"):
            mobj["alphaMode"] = mspec["alphaMode"]
        if mspec.get("extras"):
            mobj["extras"] = mspec["extras"]
        mi = len(mats)
        mats.append(mobj)
        mat_cache[key] = mi
        return mi

    total_tris = 0
    for rec in prim_records:
        pos = np.asarray(rec["pos"], dtype=np.float32)
        nrm = np.asarray(rec["nrm"], dtype=np.float32)
        uv  = np.asarray(rec["uv"],  dtype=np.float32)
        idx = np.asarray(rec["idx"], dtype=np.uint32)
        if len(pos) == 0 or len(idx) < 3:
            continue
        total_tris += len(idx) // 3
        pa = push(pos.tobytes(), 5126, "VEC3", len(pos), 34962, minmax=True, arr=pos)
        na = push(nrm.tobytes(), 5126, "VEC3", len(nrm), 34962)
        ua = push(uv.tobytes(),  5126, "VEC2", len(uv),  34962)
        ia = push(idx.tobytes(), 5125, "SCALAR", len(idx), 34963)
        attrs = {"POSITION": pa, "NORMAL": na, "TEXCOORD_0": ua}
        if skinned:
            joint_id = int(rec.get("joint", 0))
            jts = np.zeros((len(pos), 4), dtype=np.uint8)
            jts[:, 0] = joint_id
            wts = np.zeros((len(pos), 4), dtype=np.float32)
            wts[:, 0] = 1.0
            attrs["JOINTS_0"] = push(jts.tobytes(), 5121, "VEC4", len(pos), 34962)
            attrs["WEIGHTS_0"] = push(wts.tobytes(), 5126, "VEC4", len(pos), 34962)
        prims.append({"attributes": attrs, "indices": ia, "material": get_mat(rec["mat"])})

    if skinned:
        # 3 identity inverse-bind matrices for root(0), charging_handle(1), magazine(2)
        ibms = np.tile(np.eye(4, dtype=np.float32), (3, 1, 1))
        ibm_acc = push(ibms.tobytes(), 5126, "MAT4", 3)
        nodes = [
            {"name": slug, "mesh": 0, "skin": 0},
            {"name": "root", "children": [2, 3]},
            {"name": "charging_handle"},
            {"name": "magazine"},
        ]
        scene_nodes = [0, 1]
        for mk_name, mk_pos in (markers or {}).items():
            scene_nodes.append(len(nodes))
            nodes.append({"name": mk_name, "translation": [round(float(c), 5) for c in mk_pos]})
        gltf = {
            "asset": {"version": "2.0", "generator": generator},
            "scene": 0,
            "scenes": [{"name": slug, "nodes": scene_nodes}],
            "nodes": nodes,
            "skins": [{"joints": [1, 2, 3], "inverseBindMatrices": ibm_acc}],
            "meshes": [{"name": slug, "primitives": prims}],
            "materials": mats,
            "textures": textures,
            "images": images,
            "samplers": [{"magFilter": 9729, "minFilter": 9987, "wrapS": 10497, "wrapT": 10497}],
            "buffers": [{"uri": f"{slug}.bin", "byteLength": len(buf)}],
            "bufferViews": bvs,
            "accessors": accs,
        }
    else:
        gltf = {
            "asset": {"version": "2.0", "generator": generator},
            "scene": 0,
            "scenes": [{"name": slug, "nodes": [0]}],
            "nodes": [{"name": slug, "mesh": 0}],
            "meshes": [{"name": slug, "primitives": prims}],
            "materials": mats,
            "textures": textures,
            "images": images,
            "samplers": [{"magFilter": 9729, "minFilter": 9987, "wrapS": 10497, "wrapT": 10497}],
            "buffers": [{"uri": f"{slug}.bin", "byteLength": len(buf)}],
            "bufferViews": bvs,
            "accessors": accs,
        }

    with open(os.path.join(out_dir, f"{slug}.bin"), "wb") as f:
        f.write(buf)
    with open(os.path.join(out_dir, f"{slug}.gltf"), "w", encoding="utf-8") as f:
        json.dump(gltf, f, indent=1)
    print(f"[import_cv9k] Wrote {slug}.gltf ({len(prims)} prims, {total_tris:,} tris, {len(images)} imgs, {len(buf)/1024:.1f} KB .bin)")


def main():
    src_dir = sys.argv[1] if len(sys.argv) > 1 else DEFAULT_SRC
    repo_root = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
    glb_path = os.path.join(src_dir, "CV9K_Assembled.glb")
    tex_src = os.path.join(src_dir, "textures")

    j, blob = load_glb(glb_path)
    wmats = compute_world_mats(j)
    node_by_name = {n["name"]: idx for idx, n in enumerate(j["nodes"]) if "name" in n}

    def socket_world(sname):
        return wmats[node_by_name[sname]][:3, 3].copy()

    def tex_set(prefix):
        return (f"{prefix}_BaseColor.png", f"{prefix}_Normal.png", f"{prefix}_ORM.png")

    def extract_node_prims(node_name, origin_sub=None, joint=0, mat_override_fn=None, post_xform_fn=None):
        """Extracts primitives from a GLB node in world space, optionally shifted by origin_sub, then rotated to VP space."""
        idx_n = node_by_name[node_name]
        M = wmats[idx_n]
        R = M[:3, :3]
        t = M[:3, 3]
        mesh = j["meshes"][j["nodes"][idx_n]["mesh"]]
        out = []
        for pi, pr in enumerate(mesh["primitives"]):
            pos_l = read_accessor(j, blob, pr["attributes"]["POSITION"]).astype(np.float64)
            nrm_l = read_accessor(j, blob, pr["attributes"]["NORMAL"]).astype(np.float64)
            if "TEXCOORD_0" in pr["attributes"]:
                uv = read_accessor(j, blob, pr["attributes"]["TEXCOORD_0"]).astype(np.float32)
            else:
                uv = np.zeros((len(pos_l), 2), dtype=np.float32)
            idx = read_accessor(j, blob, pr["indices"]).astype(np.uint32)

            pos_w = pos_l @ R.T + t
            nrm_w = nrm_l @ R.T
            if post_xform_fn is not None:
                pos_w, nrm_w = post_xform_fn(pos_w, nrm_w)
            if origin_sub is not None:
                pos_w = pos_w - origin_sub

            pos_vp = rot_to_vp(pos_w)
            nrm_vp = rot_to_vp(nrm_w)
            nl = np.linalg.norm(nrm_vp, axis=1, keepdims=True)
            nrm_vp = np.where(nl > 1e-8, nrm_vp / nl, np.array([[0.0, 1.0, 0.0]]))

            raw_mname = j["materials"][pr["material"]]["name"]
            mspec = mat_override_fn(pi, raw_mname)
            out.append({"pos": pos_vp, "nrm": nrm_vp, "uv": uv, "idx": idx, "joint": joint, "mat": mspec})
        return out

    # Texture size policy: crisp 2K on hero Receiver, 1K on major parts, 512 on small hardware controls!
    tex_max = {
        "CV9K_Receiver": 2048,
        "CV9K_Handguard": 1024,
        "CV9K_Stock_Arm": 1024,
        "CV9K_PistolGrip": 1024,
        "CV9K_Magazine_35": 1024,
        "CV9K_Optic_RD1": 1024,
        "CV9K_Light_LUMO1000": 1024,
        "CV9K_Foregrip": 1024,
        "CV9K_Muzzle_Comp": 1024,
        "CV9K_TapeSwitch": 1024,
        "CV9K_Sight_Rear": 512,
        "CV9K_Sight_Front": 512,
        "CV9K_Sight_Rear_Flip": 512,
        "CV9K_Sight_Front_Flip": 512,
        "CV9K_Bolt": 512,
        "CV9K_ChargingHandle": 512,
        "CV9K_Stock_Hinge": 512,
        "CV9K_Trigger": 512,
        "CV9K_Selector": 512,
        "CV9K_MagRelease": 512,
        "CV9K_BoltRelease": 512,
    }

    # ------------------------------------------------------------------
    # 1. BASE MODULAR CV9-K (models/weapons/models/cv9k/cv9k.gltf)
    # ------------------------------------------------------------------
    base_prims = []

    def std_mat(part_key, finish=True, ref=0.28, name_override=None):
        alb, nrm, orm = tex_set(part_key)
        return {
            "name": name_override or f"cv9k_{part_key.lower()}",
            "part_key": part_key,
            "albedo": alb, "normal": nrm, "orm": orm,
            "rough": 1.0, "metal": 1.0,
            "extras": {"finish": finish, "ref": ref},
        }

    # Static body parts (joint 0)
    body_parts = [
        ("CV9K_Receiver",       True,  0.34),
        ("CV9K_Handguard",      True,  0.34),
        ("CV9K_PistolGrip",     True,  0.14),
        ("CV9K_Stock_Hinge",    False, 0.16),
        ("CV9K_Stock_Arm",      True,  0.32),
        ("CV9K_Trigger",        False, 0.45),
        ("CV9K_Selector",       False, 0.28),
        ("CV9K_MagRelease",     False, 0.16),
        ("CV9K_BoltRelease",    False, 0.32),
        ("CV9K_Sight_Rear",     False, 0.16),
        ("CV9K_Sight_Front",    False, 0.16),
    ]
    for pk, fin, ref in body_parts:
        base_prims.extend(extract_node_prims(pk, joint=0, mat_override_fn=lambda pi, rn, pk=pk, fin=fin, ref=ref: std_mat(pk, fin, ref)))

    # Flip-up BUIS blades:
    #  a) Folded flat on the rail (shown ONLY when an optic is mounted -> "cv9k_folded_buis")
    base_prims.extend(extract_node_prims(
        "CV9K_Sight_Rear_Flip", joint=0,
        mat_override_fn=lambda pi, rn: std_mat("CV9K_Sight_Rear_Flip", False, 0.16, "cv9k_rear_folded_buis")
    ))
    base_prims.extend(extract_node_prims(
        "CV9K_Sight_Front_Flip", joint=0,
        mat_override_fn=lambda pi, rn: std_mat("CV9K_Sight_Front_Flip", False, 0.16, "cv9k_front_folded_buis")
    ))

    #  b) Deployed upright 90 deg around exact hinge pivots (shown ONLY when Iron Sights are active -> "cv9k_ironsight")
    rear_pivot = wmats[node_by_name["CV9K_Sight_Rear_Flip"]][:3, 3].copy()
    front_pivot = wmats[node_by_name["CV9K_Sight_Front_Flip"]][:3, 3].copy()
    base_prims.extend(extract_node_prims(
        "CV9K_Sight_Rear_Flip", joint=0,
        post_xform_fn=lambda p, n: (rot_z_90(p, rear_pivot, +1.0), rot_z_90_nrm(n, +1.0)),
        mat_override_fn=lambda pi, rn: std_mat("CV9K_Sight_Rear_Flip", False, 0.16, "cv9k_rear_ironsight")
    ))
    base_prims.extend(extract_node_prims(
        "CV9K_Sight_Front_Flip", joint=0,
        post_xform_fn=lambda p, n: (rot_z_90(p, front_pivot, -1.0), rot_z_90_nrm(n, -1.0)),
        mat_override_fn=lambda pi, rn: std_mat("CV9K_Sight_Front_Flip", False, 0.16, "cv9k_front_ironsight")
    ))

    # Animated reciprocating Bolt + Charging Handle (joint 1 = charging_handle)
    for pk in ("CV9K_Bolt", "CV9K_ChargingHandle"):
        base_prims.extend(extract_node_prims(pk, joint=1, mat_override_fn=lambda pi, rn, pk=pk: std_mat(pk, False, 0.42)))

    # Animated Windowed 35-rd Magazine (joint 2 = magazine)
    base_prims.extend(extract_node_prims("CV9K_Magazine_35", joint=2,
                                         mat_override_fn=lambda pi, rn: std_mat("CV9K_Magazine_35", True, 0.18)))
    base_prims.extend(extract_node_prims("CV9K_Magazine_35_Glass", joint=2, mat_override_fn=lambda pi, rn: {
        "name": "cv9k_mag_window",
        "baseColorFactor": [0.22, 0.24, 0.26, 0.34],
        "rough": 0.14, "metal": 0.05,
        "alphaMode": "BLEND",
        "extras": {"finish": False, "ref": 0.22},
    }))

    # Exact markers in Vectorpoint glTF space (-gz, gy, gx) matching CV9K_manifest.json sockets!
    sk_muzzle  = rot_to_vp(socket_world("SOCKET_Muzzle"))
    sk_optic   = rot_to_vp(socket_world("SOCKET_Optic"))
    sk_fgrip   = rot_to_vp(socket_world("SOCKET_Foregrip"))
    # Deployed flip-up BUIS aperture center: pivot Y=0.0362 + 0.0195 = 0.0557
    markers = {
        "weapon_hand_r": (0.0, -0.092, 0.026),
        "shell_eject":   (-0.020, 0.005, 0.150),   # D3D11 right side (+0.020) at CV9K_Bolt ejection port
        "iron_rear":     (0.0, 0.0555, float(rear_pivot[0])),
        "iron_front":    (0.0, 0.0555, float(front_pivot[0])),
        "muzzle_tip":    tuple(float(c) for c in sk_muzzle),
        "rail_top":      tuple(float(c) for c in sk_optic),
        "rail_under":    tuple(float(c) for c in sk_fgrip),
        "rail_side":     (-0.0205, 0.000, 0.292),  # D3D11 right M-LOK rail (+0.0205) for PEQ-15
    }

    cv9k_dir = os.path.join(repo_root, "models", "weapons", "models", "cv9k")
    export_part_gltf(cv9k_dir, "cv9k", base_prims, tex_src, tex_max, skinned=True, markers=markers)

    # ------------------------------------------------------------------
    # 2. SEPARATE CV9-K ATTACHMENTS (models/weapons/attachments/cv9k_*.gltf)
    # ------------------------------------------------------------------
    att_dir = os.path.join(repo_root, "models", "weapons", "attachments")

    # 2a. CV9-K Custom Copper-Baffle Compensator (origin at SOCKET_Muzzle)
    comp_prims = extract_node_prims(
        "CV9K_Muzzle_Comp", origin_sub=socket_world("SOCKET_Muzzle"),
        mat_override_fn=lambda pi, rn: std_mat("CV9K_Muzzle_Comp", False, 0.25, "cv9k_comp_mat")
    )
    export_part_gltf(att_dir, "cv9k_muzzle_comp", comp_prims, tex_src, tex_max)

    # 2b. VOSS RD-1 Compact Red Dot Sight (origin at SOCKET_Optic, with separate front & rear tinted AR lenses!)
    opt_origin = socket_world("SOCKET_Optic")
    rd1_prims = extract_node_prims(
        "CV9K_Optic_RD1", origin_sub=opt_origin,
        mat_override_fn=lambda pi, rn: std_mat("CV9K_Optic_RD1", False, 0.18, "cv9k_rd1_body")
    )
    def rd1_glass_mat(pi, rn):
        is_front = ("RedCoat" in rn) or (pi == 0)
        return {
            "name": "cv9k_rd1_lens_front" if is_front else "cv9k_rd1_lens_rear",
            "baseColorFactor": [0.36, 0.14, 0.16, 0.28] if is_front else [0.14, 0.24, 0.30, 0.22],
            "rough": 0.05, "metal": 0.0,
            "alphaMode": "BLEND",
            "extras": {"finish": False, "ref": 0.20},
        }
    rd1_prims.extend(extract_node_prims("CV9K_Optic_RD1_Glass", origin_sub=opt_origin, mat_override_fn=rd1_glass_mat))
    export_part_gltf(att_dir, "cv9k_optic_rd1", rd1_prims, tex_src, tex_max)

    # 2c. CV9-K Stippled Vertical Foregrip (origin at SOCKET_Foregrip)
    fg_prims = extract_node_prims(
        "CV9K_Foregrip", origin_sub=socket_world("SOCKET_Foregrip"),
        mat_override_fn=lambda pi, rn: std_mat("CV9K_Foregrip", False, 0.14, "cv9k_foregrip_mat")
    )
    export_part_gltf(att_dir, "cv9k_foregrip", fg_prims, tex_src, tex_max)

    # 2d. LUMO-1000 Tactical Weapon Light + Top-Rail Tape Switch (origin at SOCKET_Light so both sit 100% flush on CV9-K!)
    light_origin = socket_world("SOCKET_Light")
    lumo_prims = extract_node_prims(
        "CV9K_Light_LUMO1000", origin_sub=light_origin,
        mat_override_fn=lambda pi, rn: std_mat("CV9K_Light_LUMO1000", False, 0.18, "cv9k_lumo_body")
    )
    lumo_prims.extend(extract_node_prims(
        "CV9K_Light_LUMO1000_Glass", origin_sub=light_origin,
        mat_override_fn=lambda pi, rn: {
            "name": "cv9k_lumo_lens_front",
            "baseColorFactor": [0.85, 0.92, 1.0, 0.32],
            "rough": 0.05, "metal": 0.0,
            "alphaMode": "BLEND",
            "extras": {"finish": False, "ref": 0.25},
        }
    ))
    lumo_prims.extend(extract_node_prims(
        "CV9K_TapeSwitch", origin_sub=light_origin,
        mat_override_fn=lambda pi, rn: std_mat("CV9K_TapeSwitch", False, 0.14, "cv9k_tapeswitch_mat")
    ))
    export_part_gltf(att_dir, "cv9k_light_lumo", lumo_prims, tex_src, tex_max)


if __name__ == "__main__":
    main()
