#!/usr/bin/env python3
"""
Converts models/weapons/urban_strike_weapons/silver_strike/source.glb ("SILVER STRIKE ESTOC")
into Vectorpoint's native glTF 2.0 weapon asset:
  models/weapons/models/silver_strike/silver_strike.gltf + silver_strike.bin + 1024px PBR PNGs

Features:
- Un-tilts Sketchfab's showcase rotation back to exact 0.000 deg level bore/rail axes.
- Proper right-handed rotation (det = +1): raw (x, y, z) -> glTF (-x, z, y) so D3D11 LH (+X right,
  +Y up, +Z forward) places the ejection port & forward assist on the right side with zero mirroring.
- Scales to 0.88 m suppressed tactical carbine length, anchored around pistol grip near origin.
- Splits Glass_003_0 into two dedicated BLEND lens meshes (silver_strike_lens_rear &
  silver_strike_lens_front) with finish:false + exact optic_rear / optic_front / optic_lens_edge
  markers so the hollow 3D tactical scope tube renders crystal-clear with collimated reticle & zoom!
- Preserves animated magazine (translucent smoke polymer + visible brass rounds) and reciprocating
  charging handle, plus exact muzzle_tip, shell_eject, rail_top, rail_under, rail_side markers.
"""

import io
import json
import math
import os
import struct

import numpy as np
from PIL import Image

SRC_GLB = os.path.join("models", "weapons", "urban_strike_weapons", "silver_strike", "source.glb")
OUT_DIR = os.path.join("models", "weapons", "models", "silver_strike")
TEX_SIZE = 1024

# Raw length Y = [-8.2896, +7.8209] => 16.1105 units -> 0.880 m suppressed tactical carbine
SCALE = 0.880 / 16.1105
# Anchor pistol grip near origin (raw X=0, Y=-3.62, Z=-0.58)
RAW_ORIGIN = np.array([0.0, -3.62, -0.58], dtype=np.float64)


def raw_to_gltf_pos(pts):
    """Proper RH rotation (det=+1): (rx, ry, rz) -> (-rx, rz, ry) * SCALE centered at RAW_ORIGIN."""
    p = np.asarray(pts, dtype=np.float64) - RAW_ORIGIN
    if p.ndim == 1:
        return np.array([-p[0] * SCALE, p[2] * SCALE, p[1] * SCALE], dtype=np.float32)
    out = np.empty_like(p, dtype=np.float32)
    out[:, 0] = -p[:, 0] * SCALE
    out[:, 1] =  p[:, 2] * SCALE
    out[:, 2] =  p[:, 1] * SCALE
    return out


def raw_to_gltf_nrm(nrms):
    n = np.asarray(nrms, dtype=np.float64)
    out = np.empty_like(n, dtype=np.float32)
    out[:, 0] = -n[:, 0]
    out[:, 1] =  n[:, 2]
    out[:, 2] =  n[:, 1]
    lens = np.linalg.norm(out, axis=1, keepdims=True)
    out = np.where(lens > 1e-6, out / np.maximum(lens, 1e-6), np.array([0, 1, 0], dtype=np.float32))
    return out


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
    return out.reshape(-1) if nc == 1 else out


def extract_image(j, blob, img_idx):
    im = j["images"][img_idx]
    bv = j["bufferViews"][im["bufferView"]]
    off = bv.get("byteOffset", 0)
    return Image.open(io.BytesIO(blob[off:off + bv["byteLength"]]))


def save_resized(pil_img, out_path, mode="RGB", size=TEX_SIZE):
    im = pil_img.convert(mode)
    if im.size != (size, size):
        im = im.resize((size, size), Image.Resampling.LANCZOS)
    im.save(out_path, optimize=True)


def tex_image_idx(j, tex_obj):
    if not tex_obj:
        return None
    ti = tex_obj.get("index", -1)
    if ti < 0 or ti >= len(j.get("textures", [])):
        return None
    return j["textures"][ti].get("source", None)


def main():
    os.makedirs(OUT_DIR, exist_ok=True)
    with open(SRC_GLB, "rb") as f:
        magic, ver, _ = struct.unpack("<4sII", f.read(12))
        assert magic == b"glTF"
        clen, _ = struct.unpack("<II", f.read(8))
        j = json.loads(f.read(clen))
        blen, _ = struct.unpack("<II", f.read(8))
        blob = f.read(blen)

    # 1. Extract and resize PBR textures for the 4 source materials (001, 002, 003, 003Transparent)
    mat_prefixes = ["ss_receiver", "ss_handguard", "ss_optics_ctrl", "ss_mag_glass"]
    out_images = []
    out_textures = []
    out_materials = []

    def add_tex(filename):
        img_i = len(out_images)
        out_images.append({"uri": filename})
        tex_i = len(out_textures)
        out_textures.append({"source": img_i, "sampler": 0})
        return tex_i

    for mi, m in enumerate(j["materials"]):
        pref = mat_prefixes[mi] if mi < len(mat_prefixes) else f"ss_mat{mi}"
        pbr = m.get("pbrMetallicRoughness", {})
        b_idx = tex_image_idx(j, pbr.get("baseColorTexture"))
        mr_idx = tex_image_idx(j, pbr.get("metallicRoughnessTexture"))
        n_idx = tex_image_idx(j, m.get("normalTexture"))
        occ_idx = tex_image_idx(j, m.get("occlusionTexture"))
        is_trans = (m.get("alphaMode") == "BLEND")

        alb_tex = None
        if b_idx is not None:
            fn = f"{pref}_albedo.png"
            pil = extract_image(j, blob, b_idx)
            if is_trans:
                # Translucent smoke polymer magazine: preserve crisp semi-transparent smoke tint so bullets show inside!
                rgba = pil.convert("RGBA").resize((TEX_SIZE, TEX_SIZE), Image.Resampling.LANCZOS)
                arr = np.asarray(rgba, dtype=np.uint8).copy()
                # Subtle dark smoke polymer with ~58% opacity
                arr[:, :, 3] = np.clip((arr[:, :, 3].astype(np.float32) * 0.58), 90, 165).astype(np.uint8)
                Image.fromarray(arr, "RGBA").save(os.path.join(OUT_DIR, fn), optimize=True)
            else:
                save_resized(pil, os.path.join(OUT_DIR, fn), "RGB")
            alb_tex = add_tex(fn)

        orm_tex = None
        if mr_idx is not None:
            fn = f"{pref}_orm.png"
            mr_im = extract_image(j, blob, mr_idx).convert("RGB").resize((TEX_SIZE, TEX_SIZE), Image.Resampling.LANCZOS)
            mr_arr = np.asarray(mr_im, dtype=np.uint8).copy()
            if occ_idx is not None and occ_idx != mr_idx:
                occ_im = extract_image(j, blob, occ_idx).convert("L").resize((TEX_SIZE, TEX_SIZE), Image.Resampling.LANCZOS)
                mr_arr[:, :, 0] = np.asarray(occ_im, dtype=np.uint8)
            else:
                # Ensure R (AO) isn't black if MR texture left R=0
                if mr_arr[:, :, 0].mean() < 20:
                    mr_arr[:, :, 0] = 235
            Image.fromarray(mr_arr, "RGB").save(os.path.join(OUT_DIR, fn), optimize=True)
            orm_tex = add_tex(fn)

        nrm_tex = None
        if n_idx is not None:
            fn = f"{pref}_normal.png"
            save_resized(extract_image(j, blob, n_idx), os.path.join(OUT_DIR, fn), "RGB")
            nrm_tex = add_tex(fn)

        mat_def = {
            "name": f"silver_strike_{pref}",
            "pbrMetallicRoughness": {
                "roughnessFactor": float(pbr.get("roughnessFactor", 1.0)),
                "metallicFactor": float(pbr.get("metallicFactor", 1.0)),
            },
            "extras": {"finish": not is_trans},
        }
        if alb_tex is not None:
            mat_def["pbrMetallicRoughness"]["baseColorTexture"] = {"index": alb_tex}
        if orm_tex is not None:
            mat_def["pbrMetallicRoughness"]["metallicRoughnessTexture"] = {"index": orm_tex}
            mat_def["occlusionTexture"] = {"index": orm_tex}
        if nrm_tex is not None:
            mat_def["normalTexture"] = {"index": nrm_tex}
        if is_trans:
            mat_def["alphaMode"] = "BLEND"
            mat_def["doubleSided"] = True
            mat_def["pbrMetallicRoughness"]["baseColorFactor"] = [0.42, 0.44, 0.48, 0.62]
        out_materials.append(mat_def)

    # Dedicated bullets (keep brass finish under weapon skins) + rear & front scope optical lens materials!
    mat_bullets = len(out_materials)
    out_materials.append({
        "name": "silver_strike_bullets",
        "pbrMetallicRoughness": {
            "baseColorTexture": out_materials[2]["pbrMetallicRoughness"]["baseColorTexture"],
            "metallicRoughnessTexture": out_materials[2]["pbrMetallicRoughness"]["metallicRoughnessTexture"],
            "roughnessFactor": 1.0,
            "metallicFactor": 1.0,
        },
        "occlusionTexture": out_materials[2]["occlusionTexture"],
        "normalTexture": out_materials[2]["normalTexture"],
        "extras": {"finish": False},
    })
    mat_lens_rear = len(out_materials)
    out_materials.append({
        "name": "silver_strike_lens_rear",
        "alphaMode": "BLEND",
        "doubleSided": True,
        "pbrMetallicRoughness": {
            "baseColorFactor": [0.10, 0.28, 0.36, 0.24],
            "roughnessFactor": 0.08,
            "metallicFactor": 0.05,
        },
        "extras": {"finish": False},
    })
    mat_lens_front = len(out_materials)
    out_materials.append({
        "name": "silver_strike_lens_front",
        "alphaMode": "BLEND",
        "doubleSided": True,
        "pbrMetallicRoughness": {
            "baseColorFactor": [0.10, 0.28, 0.36, 0.24],
            "roughnessFactor": 0.08,
            "metallicFactor": 0.05,
        },
        "extras": {"finish": False},
    })

    # 2. Group source meshes into static body, magazine, charging_handle, and split rear/front scope lenses
    MAG_NAMES = {"MagBottom_003_0", "MagBody_003Transparent_0", "MagTop_003_0", "Cube.122_003_0", "Bullets_003_0"}
    BOLT_NAMES = {"Cube.004_001_0"}

    # Accumulate merged primitives per (group, material_idx) for ultra-low draw calls!
    buckets = {"body": {}, "mag": {}, "bolt": {}}

    def add_prim(group, mat_i, pos, nrm, uv, idx):
        b = buckets[group].setdefault(mat_i, {"pos": [], "nrm": [], "uv": [], "idx": [], "voff": 0})
        voff = b["voff"]
        b["pos"].append(pos.astype(np.float32))
        b["nrm"].append(nrm.astype(np.float32))
        b["uv"].append(uv.astype(np.float32))
        b["idx"].append((idx.astype(np.uint32) + voff))
        b["voff"] += len(pos)

    for m in j["meshes"]:
        nm = m.get("name", "")
        for p in m["primitives"]:
            attrs = p["attributes"]
            raw_pos = read_accessor(j, blob, attrs["POSITION"])
            raw_nrm = read_accessor(j, blob, attrs["NORMAL"]) if "NORMAL" in attrs else np.tile([0, 0, 1], (len(raw_pos), 1))
            uv = read_accessor(j, blob, attrs["TEXCOORD_0"]) if "TEXCOORD_0" in attrs else np.zeros((len(raw_pos), 2), dtype=np.float32)
            idx = read_accessor(j, blob, p["indices"]).astype(np.uint32)
            g_pos = raw_to_gltf_pos(raw_pos)
            g_nrm = raw_to_gltf_nrm(raw_nrm)

            if nm == "Glass_003_0":
                # Split glass triangles into rear eyepiece (raw Y < -1.445) and front objective (raw Y >= -1.445)
                tris = idx.reshape(-1, 3)
                tri_y = raw_pos[tris, 1].mean(axis=1)
                rear_tris = tris[tri_y < -1.445].reshape(-1)
                front_tris = tris[tri_y >= -1.445].reshape(-1)
                if len(rear_tris) > 0:
                    add_prim("body", mat_lens_rear, g_pos, g_nrm, uv, rear_tris)
                if len(front_tris) > 0:
                    add_prim("body", mat_lens_front, g_pos, g_nrm, uv, front_tris)
                continue

            mat_i = p.get("material", 0)
            if nm == "Bullets_003_0":
                mat_i = mat_bullets

            if nm in MAG_NAMES:
                grp = "mag"
            elif nm in BOLT_NAMES:
                grp = "bolt"
            else:
                grp = "body"
            add_prim(grp, mat_i, g_pos, g_nrm, uv, idx)

    # 3. Pack binary buffer, bufferViews, accessors, and a single 3-joint skinned mesh
    #    (root=0, charging_handle=1, magazine=2) so ModelLibrary::loadWeapon splits PartMag & PartBolt!
    bin_chunks = bytearray()
    buffer_views = []
    accessors = []

    def append_bytes(arr, target=None):
        while len(bin_chunks) % 4 != 0:
            bin_chunks.append(0)
        off = len(bin_chunks)
        raw = arr.tobytes()
        bin_chunks.extend(raw)
        bv = {"buffer": 0, "byteOffset": off, "byteLength": len(raw)}
        if target is not None:
            bv["target"] = target
        bvi = len(buffer_views)
        buffer_views.append(bv)
        return bvi

    prims = []
    for grp_name, joint_id in (("body", 0), ("bolt", 1), ("mag", 2)):
        for mat_i, b in sorted(buckets[grp_name].items()):
            pos = np.concatenate(b["pos"], axis=0)
            nrm = np.concatenate(b["nrm"], axis=0)
            uv = np.concatenate(b["uv"], axis=0)
            idx = np.concatenate(b["idx"], axis=0)

            bv_p = append_bytes(pos, 34962)
            a_p = len(accessors)
            accessors.append({
                "bufferView": bv_p, "componentType": 5126, "count": len(pos), "type": "VEC3",
                "min": [float(v) for v in pos.min(axis=0)], "max": [float(v) for v in pos.max(axis=0)],
            })
            bv_n = append_bytes(nrm, 34962)
            a_n = len(accessors)
            accessors.append({"bufferView": bv_n, "componentType": 5126, "count": len(nrm), "type": "VEC3"})
            bv_u = append_bytes(uv, 34962)
            a_u = len(accessors)
            accessors.append({"bufferView": bv_u, "componentType": 5126, "count": len(uv), "type": "VEC2"})

            jts = np.zeros((len(pos), 4), dtype=np.uint8)
            jts[:, 0] = joint_id
            wts = np.zeros((len(pos), 4), dtype=np.float32)
            wts[:, 0] = 1.0
            bv_j = append_bytes(jts, 34962)
            a_j = len(accessors)
            accessors.append({"bufferView": bv_j, "componentType": 5121, "count": len(pos), "type": "VEC4"})
            bv_w = append_bytes(wts, 34962)
            a_w = len(accessors)
            accessors.append({"bufferView": bv_w, "componentType": 5126, "count": len(pos), "type": "VEC4"})

            bv_i = append_bytes(idx, 34963)
            a_i = len(accessors)
            accessors.append({"bufferView": bv_i, "componentType": 5125, "count": len(idx), "type": "SCALAR"})

            prims.append({
                "attributes": {"POSITION": a_p, "NORMAL": a_n, "TEXCOORD_0": a_u, "JOINTS_0": a_j, "WEIGHTS_0": a_w},
                "indices": a_i,
                "material": mat_i,
            })

    ibms = np.tile(np.eye(4, dtype=np.float32), (3, 1, 1))
    bv_ibm = append_bytes(ibms)
    a_ibm = len(accessors)
    accessors.append({"bufferView": bv_ibm, "componentType": 5126, "count": 3, "type": "MAT4"})

    out_meshes = [{"name": "silver_strike", "primitives": prims}]

    # Exact optical & ergonomic rig markers (in raw coords -> converted via raw_to_gltf_pos!)
    def mk_node(name, raw_pt):
        gp = raw_to_gltf_pos(raw_pt)
        return {"name": name, "translation": [round(float(gp[0]), 5), round(float(gp[1]), 5), round(float(gp[2]), 5)]}

    # Scope lens center: raw X=0.0, Z=2.2080 (mid of [1.997, 2.419]), rear Y=-1.974, front Y=-0.917, radius=0.211
    marker_nodes = [
        mk_node("weapon_hand_r",   [0.0,   -3.62, -0.58]),
        mk_node("shell_eject",     [0.42,  -1.40,  0.80]),
        mk_node("optic_rear",      [0.0,   -1.974, 2.208]),
        mk_node("optic_front",     [0.0,   -0.917, 2.208]),
        mk_node("optic_lens_edge", [0.211, -0.917, 2.208]),
        mk_node("muzzle_tip",      [0.0,    7.821, 1.013]),
        mk_node("rail_top",        [0.0,    0.35,  1.786]),
        mk_node("rail_under",      [0.0,    1.95,  0.450]),
        mk_node("rail_side",       [-0.391, 2.55,  1.050]),
    ]
    out_nodes = [
        {"name": "silver_strike", "mesh": 0, "skin": 0},
        {"name": "root", "children": [2, 3]},
        {"name": "charging_handle"},
        {"name": "magazine"},
    ] + marker_nodes
    scene_nodes = [0, 1] + list(range(4, len(out_nodes)))

    bin_path = os.path.join(OUT_DIR, "silver_strike.bin")
    with open(bin_path, "wb") as bf:
        bf.write(bin_chunks)

    gltf = {
        "asset": {"version": "2.0", "generator": "Vectorpoint import_silver_strike.py"},
        "scene": 0,
        "scenes": [{"name": "silver_strike", "nodes": scene_nodes}],
        "nodes": out_nodes,
        "skins": [{"joints": [1, 2, 3], "inverseBindMatrices": a_ibm}],
        "meshes": out_meshes,
        "materials": out_materials,
        "textures": out_textures,
        "images": out_images,
        "samplers": [{"magFilter": 9729, "minFilter": 9987, "wrapS": 10497, "wrapT": 10497}],
        "accessors": accessors,
        "bufferViews": buffer_views,
        "buffers": [{"uri": "silver_strike.bin", "byteLength": len(bin_chunks)}],
    }
    gltf_path = os.path.join(OUT_DIR, "silver_strike.gltf")
    with open(gltf_path, "w", encoding="utf-8") as gf:
        json.dump(gltf, gf, indent=1)

    total_v = sum(a["count"] for a in accessors if a["type"] == "VEC3") // 2
    print(f"Built {gltf_path} ({len(bin_chunks)//1024} KB bin, {len(prims)} prims, {len(out_materials)} materials, ~{total_v} verts)")
    print("  optic_rear gltf:", out_nodes[6]["translation"])
    print("  optic_front gltf:", out_nodes[7]["translation"])
    print("  lens radius (m):", round(0.211 * SCALE, 5))


if __name__ == "__main__":
    main()
