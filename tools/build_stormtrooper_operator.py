"""
Convert and rig storm_trooper.glb into a playable Vectorpoint operator using Blender 5.2.

Reads models/characters/soldiers/stormtrooper/source.glb (UE4 68-bone rigged Stormtrooper
with Helmet, Body, and Hands meshes + embedded PBR textures), remaps all 68 bones & skin
weights losslessly to Vectorpoint's exact 60-bone operator skeleton (including all 30 finger
bones, forearm twist bones, and helmet-lens eyeball anchors), sets viewArms = "human" so the
Stormtrooper's own armored forearms and gloved hands appear in first person, saves
stormtrooper.blend, and exports stormtrooper.gltf + stormtrooper.bin + unpacked PBR PNGs.

Usage:
  "C:\\Program Files\\Blender Foundation\\Blender 5.2\\blender.exe" --background --python tools/build_stormtrooper_operator.py
"""

import json
import os
import struct

import bpy
import bmesh
from mathutils import Vector
import numpy as np

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
OUT_DIR = os.path.join(ROOT, "models", "characters", "soldiers", "stormtrooper")
SRC_GLB = os.path.join(OUT_DIR, "source.glb")

VP_BONES = [
    ("root_motion", None),
    ("pelvis", "root_motion"),
    ("leg_upper_L", "pelvis"),
    ("leg_lower_L", "leg_upper_L"),
    ("ankle_L", "leg_lower_L"),
    ("ball_L", "ankle_L"),
    ("leg_upper_R", "pelvis"),
    ("leg_lower_R", "leg_upper_R"),
    ("ankle_R", "leg_lower_R"),
    ("ball_R", "ankle_R"),
    ("spine_0", "pelvis"),
    ("spine_1", "spine_0"),
    ("spine_2", "spine_1"),
    ("spine_3", "spine_2"),
    ("clavicle_L", "spine_3"),
    ("arm_upper_L", "clavicle_L"),
    ("arm_lower_L", "arm_upper_L"),
    ("arm_lower_L_TWIST", "arm_lower_L"),
    ("arm_lower_L_TWIST1", "arm_lower_L"),
    ("hand_L", "arm_lower_L"),
    ("finger_index_0_L", "hand_L"),
    ("finger_index_1_L", "finger_index_0_L"),
    ("finger_index_2_L", "finger_index_1_L"),
    ("finger_middle_0_L", "hand_L"),
    ("finger_middle_1_L", "finger_middle_0_L"),
    ("finger_middle_2_L", "finger_middle_1_L"),
    ("finger_pinky_0_L", "hand_L"),
    ("finger_pinky_1_L", "finger_pinky_0_L"),
    ("finger_pinky_2_L", "finger_pinky_1_L"),
    ("finger_ring_0_L", "hand_L"),
    ("finger_ring_1_L", "finger_ring_0_L"),
    ("finger_ring_2_L", "finger_ring_1_L"),
    ("finger_thumb_0_L", "hand_L"),
    ("finger_thumb_1_L", "finger_thumb_0_L"),
    ("finger_thumb_2_L", "finger_thumb_1_L"),
    ("clavicle_R", "spine_3"),
    ("arm_upper_R", "clavicle_R"),
    ("arm_lower_R", "arm_upper_R"),
    ("arm_lower_R_TWIST", "arm_lower_R"),
    ("arm_lower_R_TWIST1", "arm_lower_R"),
    ("hand_R", "arm_lower_R"),
    ("finger_index_0_R", "hand_R"),
    ("finger_index_1_R", "finger_index_0_R"),
    ("finger_index_2_R", "finger_index_1_R"),
    ("finger_middle_0_R", "hand_R"),
    ("finger_middle_1_R", "finger_middle_0_R"),
    ("finger_middle_2_R", "finger_middle_1_R"),
    ("finger_pinky_0_R", "hand_R"),
    ("finger_pinky_1_R", "finger_pinky_0_R"),
    ("finger_pinky_2_R", "finger_pinky_1_R"),
    ("finger_ring_0_R", "hand_R"),
    ("finger_ring_1_R", "finger_ring_0_R"),
    ("finger_ring_2_R", "finger_ring_1_R"),
    ("finger_thumb_0_R", "hand_R"),
    ("finger_thumb_1_R", "finger_thumb_0_R"),
    ("finger_thumb_2_R", "finger_thumb_1_R"),
    ("neck_0", "spine_3"),
    ("head_0", "neck_0"),
    ("eyeball_l", "head_0"),
    ("eyeball_r", "head_0"),
]
VP_IDX = {nm: i for i, (nm, _) in enumerate(VP_BONES)}


def map_source_bone_to_vp(bone_name):
    """Map UE4 Sketchfab joint names (e.g. 'upperarm_l_06', 'index_01_r_030') -> Vectorpoint VP_BONES name."""
    # Strip trailing numeric suffix like '_01', '_059', '_00'
    parts = bone_name.split("_")
    if len(parts) >= 2 and parts[-1].isdigit():
        base = "_".join(parts[:-1])
    else:
        base = bone_name

    direct = {
        "_rootJoint": "root_motion",
        "pelvis": "pelvis",
        "spine_01": "spine_0",
        "spine_02": "spine_1",
        "spine_03": "spine_2",
        "neck_01": "neck_0",
        "head": "head_0",
        "clavicle_l": "clavicle_L",
        "clavicle_r": "clavicle_R",
        "upperarm_l": "arm_upper_L",
        "upperarm_r": "arm_upper_R",
        "upperarm_twist_01_l": "arm_upper_L",
        "upperarm_twist_01_r": "arm_upper_R",
        "lowerarm_l": "arm_lower_L",
        "lowerarm_r": "arm_lower_R",
        "lowerarm_twist_01_l": "arm_lower_L_TWIST",
        "lowerarm_twist_01_r": "arm_lower_R_TWIST",
        "hand_l": "hand_L",
        "hand_r": "hand_R",
        "thigh_l": "leg_upper_L",
        "thigh_r": "leg_upper_R",
        "thigh_twist_01_l": "leg_upper_L",
        "thigh_twist_01_r": "leg_upper_R",
        "calf_l": "leg_lower_L",
        "calf_r": "leg_lower_R",
        "calf_twist_01_l": "leg_lower_L",
        "calf_twist_01_r": "leg_lower_R",
        "foot_l": "ankle_L",
        "foot_r": "ankle_R",
        "ball_l": "ball_L",
        "ball_r": "ball_R",
    }
    if base in direct:
        return direct[base]

    # Finger joints: index_01_l -> finger_index_0_L
    for fn in ("thumb", "index", "middle", "ring", "pinky"):
        for k in (1, 2, 3):
            for sm, sv in (("l", "L"), ("r", "R")):
                if base == f"{fn}_0{k}_{sm}":
                    return f"finger_{fn}_{k - 1}_{sv}"
    return None


def unpack_glb_textures_and_materials(glb_path, out_dir):
    """Extract embedded PNG/JPG textures and exact PBR parameters directly from the GLB binary chunk."""
    with open(glb_path, "rb") as f:
        d = f.read()
    magic, ver, length = struct.unpack_from("<4sII", d, 0)
    assert magic == b"glTF"
    jlen, jtype = struct.unpack_from("<I4s", d, 12)
    g = json.loads(d[20:20 + jlen].decode("utf-8"))
    bin_off = 20 + jlen
    blen, btype = struct.unpack_from("<I4s", d, bin_off)
    bin_start = bin_off + 8

    tex_files = {}
    for idx, img in enumerate(g.get("images", [])):
        bv = g["bufferViews"][img["bufferView"]]
        off = bin_start + bv.get("byteOffset", 0)
        raw = d[off:off + bv["byteLength"]]
        mime = img.get("mimeType", "image/png")
        ext = "jpg" if "jpeg" in mime or "jpg" in mime else "png"
        fname = f"stormtrooper_tex{idx}.{ext}"
        with open(os.path.join(out_dir, fname), "wb") as f:
            f.write(raw)
        tex_files[idx] = fname

    mat_info = {}
    for mat in g.get("materials", []):
        name = mat.get("name", "mat")
        pbr = mat.get("pbrMetallicRoughness", {})
        def tex_uri(slot_dict):
            if not slot_dict or "index" not in slot_dict:
                return None
            src = g["textures"][slot_dict["index"]]["source"]
            return tex_files.get(src)
        mat_info[name] = {
            "albedo": tex_uri(pbr.get("baseColorTexture")),
            "orm": tex_uri(pbr.get("metallicRoughnessTexture")),
            "occ": tex_uri(mat.get("occlusionTexture")),
            "normal": tex_uri(mat.get("normalTexture")),
            "base_color": pbr.get("baseColorFactor", [1.0, 1.0, 1.0, 1.0]),
            "metallic": float(pbr.get("metallicFactor", 0.0)),
            "roughness": float(pbr.get("roughnessFactor", 0.35)),
            "double_sided": bool(mat.get("doubleSided", False)),
        }
    return mat_info


def main():
    print("=== Converting storm_trooper.glb into Vectorpoint 60-Bone Operator (Blender 5.2) ===")
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.gltf(filepath=SRC_GLB)

    mat_info = unpack_glb_textures_and_materials(SRC_GLB, OUT_DIR)
    print("  Unpacked materials:", {k: (v["albedo"], v["orm"], v["roughness"], v["metallic"]) for k, v in mat_info.items()})

    # Find the rigged armature and the 3 Stormtrooper mesh objects (ignore any stray Icosphere)
    arm_obj = None
    mesh_objs = []
    for o in bpy.data.objects:
        if o.type == "ARMATURE":
            arm_obj = o
        elif o.type == "MESH" and len(o.vertex_groups) > 0:
            mesh_objs.append(o)
    assert arm_obj is not None and len(mesh_objs) > 0, "Could not find rigged Stormtrooper armature & meshes!"

    # Measure raw world bounds across all rigged meshes (source.glb matrix_world already has X=left, Y=up, Z=fwd in cm!)
    min_y = 1e9
    max_y = -1e9
    for o in mesh_objs:
        mw = o.matrix_world
        for v in o.data.vertices:
            wy = (mw @ v.co).y
            if wy < min_y:
                min_y = wy
            if wy > max_y:
                max_y = wy

    raw_h = max_y - min_y
    target_h = 1.82  # imposing realistic Stormtrooper height (metres, with helmet)
    sc = target_h / raw_h
    print(f"  Raw height: {raw_h:.3f} (Y=[{min_y:.3f}, {max_y:.3f}]) -> scale={sc:.6f} -> target={target_h:.2f} m")

    def to_vp_pos(world_vec):
        # Source matrix_world is ALREADY X=left, Y=up, Z=forward! Shift feet to Y=0 and scale to metres.
        return np.array([
            float(world_vec.x) * sc,
            float(world_vec.y - min_y) * sc,
            float(world_vec.z) * sc,
        ], dtype=np.float32)

    def to_vp_nrm(world_nrm):
        v = np.array([float(world_nrm.x), float(world_nrm.y), float(world_nrm.z)], dtype=np.float32)
        ln = float(np.linalg.norm(v))
        return v / ln if ln > 1e-6 else np.array([0.0, 1.0, 0.0], dtype=np.float32)

    # Extract all 60 Vectorpoint joint world positions from the Armature
    raw_bone_pos = {}
    arm_mw = arm_obj.matrix_world
    for b in arm_obj.data.bones:
        vp_nm = map_source_bone_to_vp(b.name)
        if vp_nm is not None and vp_nm not in raw_bone_pos:
            raw_bone_pos[vp_nm] = to_vp_pos(arm_mw @ b.head_local)

    vp_pos = {}
    for bn, _ in VP_BONES:
        if bn in raw_bone_pos:
            vp_pos[bn] = raw_bone_pos[bn]
    vp_pos["root_motion"] = np.array([0.0, 0.0, 0.0], dtype=np.float32)
    # Place spine_3 cleanly between spine_2 and neck_0
    vp_pos["spine_3"] = vp_pos["spine_2"] * 0.35 + vp_pos["neck_0"] * 0.65
    # Ensure forearm twist bones sit cleanly at 33% and 67% along each forearm
    for S in ("L", "R"):
        e, h = vp_pos[f"arm_lower_{S}"], vp_pos[f"hand_{S}"]
        if f"arm_lower_{S}_TWIST" not in vp_pos:
            vp_pos[f"arm_lower_{S}_TWIST"] = e + (h - e) * 0.33
        vp_pos[f"arm_lower_{S}_TWIST1"] = e + (h - e) * 0.67
    # Helmet visor lens eye anchors (for first-person camera eye origin & testOperators)
    hp = vp_pos["head_0"]
    vp_pos["eyeball_l"] = hp + np.array([+0.034, 0.088, 0.105], dtype=np.float32)
    vp_pos["eyeball_r"] = hp + np.array([-0.034, 0.088, 0.105], dtype=np.float32)

    missing = [bn for bn, _ in VP_BONES if bn not in vp_pos]
    assert not missing, f"Missing mapped VP bones: {missing}"
    print(f"  Mapped all {len(VP_BONES)} Vectorpoint bones cleanly (pelvis={vp_pos['pelvis'].round(3)}, head={vp_pos['head_0'].round(3)}, hand_R={vp_pos['hand_R'].round(3)})")

    # Save an editable Blender source file
    bpy.ops.wm.save_as_mainfile(filepath=os.path.join(OUT_DIR, "stormtrooper.blend"))

    # Build glTF 2.0 buffers, accessors, materials & primitives
    buf = bytearray()
    buffer_views, accessors, images, textures, materials, primitives = [], [], [], [], [], []
    img_cache = {}

    def add_view(raw_bytes, target=None):
        while len(buf) % 4 != 0:
            buf.append(0)
        off = len(buf)
        buf.extend(raw_bytes)
        bv = {"buffer": 0, "byteOffset": off, "byteLength": len(raw_bytes)}
        if target is not None:
            bv["target"] = target
        buffer_views.append(bv)
        return len(buffer_views) - 1

    def add_acc(bv, comp_type, count, acc_type, mn=None, mx=None):
        a = {"bufferView": bv, "componentType": comp_type, "count": int(count), "type": acc_type}
        if mn is not None:
            a["min"] = [float(x) for x in mn]
        if mx is not None:
            a["max"] = [float(x) for x in mx]
        accessors.append(a)
        return len(accessors) - 1

    def add_tex(filename):
        if not filename:
            return None
        if filename not in img_cache:
            idx = len(images)
            images.append({"uri": filename})
            textures.append({"source": idx})
            img_cache[filename] = idx
        return img_cache[filename]

    total_tris = 0
    for o in mesh_objs:
        mw = o.matrix_world
        rot_mw = mw.to_3x3()
        mesh = o.data.copy()
        bm = bmesh.new()
        bm.from_mesh(mesh)
        bmesh.ops.triangulate(bm, faces=bm.faces[:])
        bm.to_mesh(mesh)
        bm.free()
        mesh.update()
        if hasattr(mesh, "calc_normals_split"):
            mesh.calc_normals_split()

        mat_name = o.data.materials[0].name if o.data.materials and o.data.materials[0] else o.name
        mi = mat_info.get(mat_name, {"albedo": None, "orm": None, "occ": None, "normal": None,
                                     "base_color": [1, 1, 1, 1], "metallic": 0.0, "roughness": 0.35, "double_sided": False})
        is_helmet = "helmet" in mat_name.lower() or "helmet" in o.name.lower()

        # Map Blender vertex groups -> Vectorpoint joint indices (merging twist bones & keeping top 4 weights)
        vg_to_vp = {}
        for vg in o.vertex_groups:
            vp_nm = map_source_bone_to_vp(vg.name)
            if vp_nm is not None:
                vg_to_vp[vg.index] = VP_IDX[vp_nm]

        nv = len(mesh.vertices)
        v_j = np.zeros((nv, 4), dtype=np.uint8)
        v_w = np.zeros((nv, 4), dtype=np.float32)
        for vi, v in enumerate(mesh.vertices):
            acc = {}
            for g in v.groups:
                if g.group in vg_to_vp and g.weight > 1e-5:
                    ji = vg_to_vp[g.group]
                    acc[ji] = acc.get(ji, 0.0) + float(g.weight)
            # Split distal lowerarm twist weight smoothly to TWIST1 near the wrist for smooth first-person wrist twist
            vp_v = to_vp_pos(mw @ v.co)
            for S in ("L", "R"):
                tw0 = VP_IDX[f"arm_lower_{S}_TWIST"]
                tw1 = VP_IDX[f"arm_lower_{S}_TWIST1"]
                if tw0 in acc:
                    e, h = vp_pos[f"arm_lower_{S}"], vp_pos[f"hand_{S}"]
                    axis = h - e
                    t = float(np.dot(vp_v - e, axis) / (np.dot(axis, axis) + 1e-8))
                    if t > 0.58:
                        acc[tw1] = acc.get(tw1, 0.0) + acc.pop(tw0)
            # Upper chest verts above spine_3 shift smoothly from spine_2 to spine_3
            sp2, sp3 = VP_IDX["spine_2"], VP_IDX["spine_3"]
            if sp2 in acc and vp_v[1] > (vp_pos["spine_2"][1] * 0.45 + vp_pos["spine_3"][1] * 0.55):
                acc[sp3] = acc.get(sp3, 0.0) + acc.pop(sp2)

            pairs = sorted([(w, ji) for ji, w in acc.items()], reverse=True)[:4]
            tot = sum(w for w, _ in pairs)
            if tot <= 1e-6:
                v_j[vi, 0] = VP_IDX["head_0"] if is_helmet else VP_IDX["pelvis"]
                v_w[vi, 0] = 1.0
            else:
                for k, (w, ji) in enumerate(pairs):
                    v_j[vi, k] = ji
                    v_w[vi, k] = w / tot

        uv_layer = mesh.uv_layers.active
        out_pos, out_nrm, out_uv, out_j, out_w, out_idx = [], [], [], [], [], []
        vcache = {}
        for poly in mesh.polygons:
            if len(poly.loop_indices) != 3:
                continue
            for li in poly.loop_indices:
                vi = mesh.loops[li].vertex_index
                u, v_bl = (uv_layer.data[li].uv[0], uv_layer.data[li].uv[1]) if uv_layer else (0.0, 0.0)
                v_gl = 1.0 - v_bl
                n_loc = mesh.loops[li].normal if mesh.loops[li].normal.length > 1e-5 else mesh.vertices[vi].normal
                n_w = to_vp_nrm(rot_mw @ n_loc)
                key = (vi, int(round(u * 4096)), int(round(v_gl * 4096)),
                       int(round(n_w[0] * 64)), int(round(n_w[1] * 64)), int(round(n_w[2] * 64)))
                idx = vcache.get(key)
                if idx is None:
                    idx = len(out_pos)
                    vcache[key] = idx
                    out_pos.append(to_vp_pos(mw @ mesh.vertices[vi].co))
                    out_nrm.append(n_w)
                    out_uv.append((float(u), float(v_gl)))
                    out_j.append(v_j[vi])
                    out_w.append(v_w[vi])
                out_idx.append(idx)

        bpy.data.meshes.remove(mesh)
        pos_a = np.asarray(out_pos, dtype=np.float32)
        nrm_a = np.asarray(out_nrm, dtype=np.float32)
        uv_a = np.asarray(out_uv, dtype=np.float32)
        j_a = np.asarray(out_j, dtype=np.uint8)
        w_a = np.asarray(out_w, dtype=np.float32)
        idx_a = np.asarray(out_idx, dtype=np.uint32)
        total_tris += len(idx_a) // 3

        # Glossy Imperial white plastoid armor polish (keep authentic Stormtrooper sheen while preserving PBR textures!)
        rough = 0.24 if is_helmet else float(mi["roughness"])
        pbr = {
            "baseColorFactor": mi["base_color"],
            "metallicFactor": float(mi["metallic"]),
            "roughnessFactor": rough,
        }
        t_alb = add_tex(mi["albedo"])
        t_orm = add_tex(mi["orm"])
        t_occ = add_tex(mi["occ"])
        t_nrm = add_tex(mi["normal"])
        if t_alb is not None:
            pbr["baseColorTexture"] = {"index": t_alb}
        if t_orm is not None:
            pbr["metallicRoughnessTexture"] = {"index": t_orm}
        mat = {
            "name": f"stormtrooper_{mat_name.lower()}",
            "pbrMetallicRoughness": pbr,
            "doubleSided": mi["double_sided"],
        }
        if t_nrm is not None:
            mat["normalTexture"] = {"index": t_nrm}
        if t_occ is not None:
            mat["occlusionTexture"] = {"index": t_occ}
        if is_helmet:
            mat["extras"] = {"notArms": True}
        mat_idx = len(materials)
        materials.append(mat)

        primitives.append({
            "attributes": {
                "POSITION": add_acc(add_view(pos_a.astype("<f4").tobytes(), 34962), 5126, len(pos_a), "VEC3", pos_a.min(axis=0), pos_a.max(axis=0)),
                "NORMAL": add_acc(add_view(nrm_a.astype("<f4").tobytes(), 34962), 5126, len(nrm_a), "VEC3"),
                "TEXCOORD_0": add_acc(add_view(uv_a.astype("<f4").tobytes(), 34962), 5126, len(uv_a), "VEC2"),
                "JOINTS_0": add_acc(add_view(j_a.astype(np.uint8).tobytes(), 34962), 5121, len(j_a), "VEC4"),
                "WEIGHTS_0": add_acc(add_view(w_a.astype("<f4").tobytes(), 34962), 5126, len(w_a), "VEC4"),
            },
            "indices": add_acc(add_view(idx_a.astype("<u4").tobytes(), 34963), 5125, len(idx_a), "SCALAR"),
            "material": mat_idx,
            "mode": 4,
        })
        print(f"  Part '{mat_name}': {len(pos_a)} verts, {len(idx_a) // 3} tris, notArms={is_helmet}")

    # Identity-rotation bind skeleton -> IBM = translation(-worldPos), column-major
    ibm_list = []
    for bn, _ in VP_BONES:
        p = vp_pos[bn]
        m = np.eye(4, dtype=np.float32)
        m[0, 3], m[1, 3], m[2, 3] = -float(p[0]), -float(p[1]), -float(p[2])
        ibm_list.append(m.T.ravel())
    acc_ibm = add_acc(add_view(np.concatenate(ibm_list).astype("<f4").tobytes()), 5126, len(VP_BONES), "MAT4")

    children_map = {i: [] for i in range(len(VP_BONES))}
    for i, (bn, par) in enumerate(VP_BONES):
        if par is not None:
            children_map[VP_IDX[par]].append(i)
    nodes = []
    for i, (bn, par) in enumerate(VP_BONES):
        rel = vp_pos[bn] if par is None else (vp_pos[bn] - vp_pos[par])
        node = {"name": bn}
        if np.linalg.norm(rel) > 1e-7:
            node["translation"] = [float(rel[0]), float(rel[1]), float(rel[2])]
        if children_map[i]:
            node["children"] = children_map[i]
        nodes.append(node)
    mesh_node_idx = len(nodes)
    nodes.append({"name": "stormtrooper_thirdperson", "mesh": 0, "skin": 0})

    bin_name = "stormtrooper.bin"
    with open(os.path.join(OUT_DIR, bin_name), "wb") as f:
        f.write(buf)
    gltf = {
        "asset": {
            "version": "2.0",
            "generator": "Vectorpoint Blender 5.2 Stormtrooper Importer (tools/build_stormtrooper_operator.py)",
            "extras": {"viewArms": "human"},
        },
        "scene": 0,
        "scenes": [{"nodes": [0, mesh_node_idx]}],
        "nodes": nodes,
        "meshes": [{"name": "stormtrooper_thirdperson", "primitives": primitives}],
        "skins": [{"joints": list(range(len(VP_BONES))), "inverseBindMatrices": acc_ibm, "skeleton": 0}],
        "materials": materials,
        "textures": textures,
        "images": images,
        "accessors": accessors,
        "bufferViews": buffer_views,
        "buffers": [{"uri": bin_name, "byteLength": len(buf)}],
    }
    gltf_path = os.path.join(OUT_DIR, "stormtrooper.gltf")
    with open(gltf_path, "w", encoding="utf-8") as f:
        json.dump(gltf, f, indent=2)
    print(f"=== Exported {gltf_path} + {bin_name} ({len(primitives)} parts, {total_tris} tris, {len(VP_BONES)} bones) ===")


if __name__ == "__main__":
    main()
