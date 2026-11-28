#!/usr/bin/env python3
"""
Vectorpoint Blender Desert Tactical Asset Kit Builder
Run via:
  "C:\\Program Files\\Blender Foundation\\Blender 5.2\\blender.exe" --background --python tools/build_desert_assets.py

Generates 14 unique, textured PBR glTF 2.0 desert tactical assets in models/props/desert/
and registers them under the "Desert" category in models/props/catalog.txt for the Map Builder.
"""

import math
import os
import sys
import json
import struct
import bpy
import bmesh
from mathutils import Vector, Matrix, Euler
import numpy as np

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT_DIR = os.path.join(REPO_ROOT, "models", "props", "desert")
TEX_DIR = os.path.join(OUT_DIR, "tex")
CATALOG_PATH = os.path.join(REPO_ROOT, "models", "props", "catalog.txt")

os.makedirs(TEX_DIR, exist_ok=True)


# ---------------------------------------------------------------------------
# 1. Procedural PBR Texture Synthesis (Albedo + Normal + ORM PNGs via Blender)
# ---------------------------------------------------------------------------

def save_rgba_png(path, arr_float):
    """Save HxWx4 float32 [0..1] array to PNG using Blender's built-in image writer."""
    h, w, _ = arr_float.shape
    img = bpy.data.images.new("_tmp_tex", width=w, height=h, alpha=True)
    # Blender image pixels are bottom-to-top flat float list
    flat = np.clip(arr_float[::-1, :, :], 0.0, 1.0).astype(np.float32).ravel()
    img.pixels.foreach_set(flat)
    img.filepath_raw = path
    img.file_format = 'PNG'
    img.save()
    bpy.data.images.remove(img)


def fbm2(h, w, seed=1, octaves=4, base_freq=8):
    rng = np.random.default_rng(seed)
    out = np.zeros((h, w), dtype=np.float32)
    amp = 0.5
    freq = base_freq
    for _ in range(octaves):
        gh = max(2, freq)
        gw = max(2, freq)
        grid = rng.random((gh, gw), dtype=np.float32)
        ys = np.linspace(0, gh, h, endpoint=False)
        xs = np.linspace(0, gw, w, endpoint=False)
        y0 = np.floor(ys).astype(int) % gh
        y1 = (y0 + 1) % gh
        x0 = np.floor(xs).astype(int) % gw
        x1 = (x0 + 1) % gw
        fy = (ys - np.floor(ys))[:, None]
        fx = (xs - np.floor(xs))[None, :]
        fy = fy * fy * (3.0 - 2.0 * fy)
        fx = fx * fx * (3.0 - 2.0 * fx)
        v00 = grid[np.ix_(y0, x0)]
        v10 = grid[np.ix_(y0, x1)]
        v01 = grid[np.ix_(y1, x0)]
        v11 = grid[np.ix_(y1, x1)]
        val = (v00 * (1 - fx) + v10 * fx) * (1 - fy) + (v01 * (1 - fx) + v11 * fx) * fy
        out += val * amp
        amp *= 0.5
        freq *= 2
    out = (out - out.min()) / max(1e-5, out.max() - out.min())
    return out


def height_to_normal(height, strength=2.2):
    gx = np.roll(height, -1, axis=1) - np.roll(height, 1, axis=1)
    gy = np.roll(height, -1, axis=0) - np.roll(height, 1, axis=0)
    nx = -gx * strength
    ny = -gy * strength
    nz = np.ones_like(height)
    ln = np.sqrt(nx * nx + ny * ny + nz * nz)
    nrm = np.stack([nx / ln * 0.5 + 0.5, ny / ln * 0.5 + 0.5, nz / ln * 0.5 + 0.5, np.ones_like(height)], axis=-1)
    return nrm


def generate_textures():
    S = 512
    yy, xx = np.mgrid[0:S, 0:S].astype(np.float32) / S
    tex_specs = {}

    def emit(name, rgb, height, rough, metal=None, alpha=None):
        a = np.ones((S, S), dtype=np.float32) if alpha is None else alpha
        alb = np.concatenate([np.clip(rgb, 0.0, 1.0), a[:, :, None]], axis=-1)
        nrm = height_to_normal(height, strength=2.5)
        ao = np.clip(0.75 + 0.25 * height, 0.0, 1.0)
        r_arr = np.full((S, S), float(rough), dtype=np.float32) if np.isscalar(rough) else rough
        m = np.zeros((S, S), dtype=np.float32) if metal is None else (np.full((S, S), float(metal), dtype=np.float32) if np.isscalar(metal) else metal)
        orm = np.stack([ao, np.clip(r_arr, 0.08, 0.98), np.clip(m, 0.0, 1.0), np.ones((S, S), dtype=np.float32)], axis=-1)
        p_alb = os.path.join(TEX_DIR, f"{name}_albedo.png")
        p_nrm = os.path.join(TEX_DIR, f"{name}_normal.png")
        p_orm = os.path.join(TEX_DIR, f"{name}_orm.png")
        save_rgba_png(p_alb, alb)
        save_rgba_png(p_nrm, nrm)
        save_rgba_png(p_orm, orm)
        tex_specs[name] = (p_alb, p_nrm, p_orm)

    n1 = fbm2(S, S, seed=11, octaves=5, base_freq=6)
    n2 = fbm2(S, S, seed=29, octaves=4, base_freq=14)
    n3 = fbm2(S, S, seed=47, octaves=5, base_freq=4)

    # 1. Dressed golden desert sandstone ashlar blocks
    rows = 8
    cols = 4
    row_id = np.floor(yy * rows)
    u_shift = (xx * cols + 0.5 * (row_id % 2)) % 1.0
    v_in = (yy * rows) % 1.0
    mortar = ((u_shift < 0.03) | (u_shift > 0.97) | (v_in < 0.05) | (v_in > 0.95)).astype(np.float32)
    block_var = np.sin(row_id * 12.7 + np.floor(xx * cols + 0.5 * (row_id % 2)) * 7.3) * 0.05
    h_sand = np.clip(0.72 + 0.22 * n1 + 0.08 * n2 - 0.55 * mortar, 0.0, 1.0)
    rgb = np.stack([
        0.79 + 0.10 * n1 + block_var - 0.22 * mortar,
        0.67 + 0.09 * n1 + block_var * 0.9 - 0.20 * mortar,
        0.49 + 0.07 * n2 + block_var * 0.7 - 0.16 * mortar,
    ], axis=-1)
    emit("sandstone_block", rgb, h_sand, 0.84 + 0.10 * mortar - 0.08 * n2)

    # 2. Sun-baked plaster stucco
    h_pl = 0.5 + 0.35 * n3 + 0.15 * n2
    rgb = np.stack([
        0.84 + 0.07 * n3 - 0.06 * (1 - yy),
        0.74 + 0.07 * n3 - 0.06 * (1 - yy),
        0.58 + 0.06 * n1 - 0.05 * (1 - yy),
    ], axis=-1)
    emit("plaster_ochre", rgb, h_pl, 0.88 - 0.08 * n1)

    # 3. Concrete Jersey barrier with weathered hazard chevrons
    stripe_band = ((yy > 0.74) & (yy < 0.90)).astype(np.float32)
    diag = (((xx * 10.0 + yy * 6.0) % 1.0) < 0.5).astype(np.float32)
    yellow_mask = stripe_band * diag * (0.75 + 0.25 * (n2 > 0.25))
    black_mask = stripe_band * (1.0 - diag) * (0.75 + 0.25 * (n2 > 0.25))
    base_c = 0.66 + 0.11 * n1 - 0.08 * (1 - yy)
    r = base_c * (1 - stripe_band) + yellow_mask * 0.86 + black_mask * 0.14
    g = (base_c - 0.02) * (1 - stripe_band) + yellow_mask * 0.66 + black_mask * 0.14
    b = (base_c - 0.06) * (1 - stripe_band) + yellow_mask * 0.12 + black_mask * 0.13
    emit("concrete_barrier", np.stack([r, g, b], axis=-1), 0.55 + 0.35 * n1 + 0.1 * n2, 0.86 - 0.1 * yellow_mask)

    # 4. HESCO tan geotextile + welded wire mesh
    gx = ((xx * 16.0) % 1.0)
    gy = ((yy * 16.0) % 1.0)
    wire = ((gx < 0.08) | (gx > 0.92) | (gy < 0.08) | (gy > 0.92)).astype(np.float32)
    weave = 0.5 + 0.5 * np.sin(xx * 220.0) * np.sin(yy * 220.0)
    h_hesco = np.clip(0.45 + 0.15 * n1 + 0.08 * weave + 0.32 * wire, 0.0, 1.0)
    rgb = np.stack([
        (0.67 + 0.08 * n1 - 0.04 * weave) * (1 - wire) + 0.56 * wire,
        (0.58 + 0.07 * n1 - 0.04 * weave) * (1 - wire) + 0.55 * wire,
        (0.43 + 0.06 * n2 - 0.03 * weave) * (1 - wire) + 0.52 * wire,
    ], axis=-1)
    emit("hesco_tan", rgb, h_hesco, 0.88 * (1 - wire) + 0.38 * wire, metal=wire * 0.75)

    # 5. Olive military supply crate slats
    slat = ((yy * 6.0) % 1.0)
    gap = ((slat < 0.05) | (slat > 0.95)).astype(np.float32)
    grain = fbm2(S, S, seed=71, octaves=4, base_freq=18)
    edge = ((xx < 0.07) | (xx > 0.93) | (yy < 0.07) | (yy > 0.93)).astype(np.float32)
    h_cr = np.clip(0.60 + 0.18 * grain + 0.15 * edge - 0.45 * gap, 0.0, 1.0)
    rgb = np.stack([
        0.34 + 0.08 * grain - 0.14 * gap + 0.06 * edge,
        0.36 + 0.08 * grain - 0.14 * gap + 0.04 * edge,
        0.24 + 0.05 * n2 - 0.10 * gap + 0.03 * edge,
    ], axis=-1)
    emit("crate_olive", rgb, h_cr, 0.78 - 0.18 * edge, metal=edge * 0.35)

    # 6. Weathered warm timber wood (pergola / market stalls / beams)
    grain_x = np.sin(yy * 140.0 + n1 * 9.0) * 0.5 + 0.5
    h_wd = 0.5 + 0.25 * grain_x + 0.25 * n2
    rgb = np.stack([
        0.46 + 0.10 * grain_x + 0.06 * n1,
        0.34 + 0.08 * grain_x + 0.05 * n1,
        0.22 + 0.05 * grain_x + 0.04 * n2,
    ], axis=-1)
    emit("wood_cedar", rgb, h_wd, 0.82 - 0.08 * grain_x)

    # 7. Galvanized desert metal (water tank / AC / roof)
    corr = np.sin(xx * 24.0 * math.pi) * 0.5 + 0.5
    h_galv = 0.45 + 0.35 * corr + 0.20 * n2
    dust = np.clip((n3 - 0.45) * 1.4, 0.0, 0.55)
    rgb = np.stack([
        0.58 + 0.09 * n2 + 0.12 * dust,
        0.57 + 0.08 * n2 + 0.07 * dust,
        0.55 + 0.07 * n2 - 0.02 * dust,
    ], axis=-1)
    emit("metal_galv", rgb, h_galv, 0.42 + 0.42 * dust, metal=np.clip(0.78 - 0.55 * dust, 0.0, 1.0))

    # 8. Dark charcoal tactical steel / rubber
    rgb = np.stack([0.16 + 0.05 * n2, 0.165 + 0.05 * n2, 0.175 + 0.05 * n2], axis=-1)
    emit("metal_dark", rgb, 0.5 + 0.3 * n2, 0.52 + 0.20 * n1, metal=np.full((S, S), 0.55, dtype=np.float32))

    # 9. Terracotta desert clay
    rings = np.sin(yy * 90.0) * 0.04
    rgb = np.stack([
        0.68 + 0.09 * n1 + rings,
        0.39 + 0.07 * n1 + rings * 0.7,
        0.25 + 0.05 * n2 + rings * 0.5,
    ], axis=-1)
    emit("terracotta", rgb, 0.55 + 0.25 * n2 + rings * 2.0, 0.78 + 0.10 * n1)

    # 10. Market striped canvas awning (terracotta-red & sun-bleached cream)
    stripe = (((xx * 10.0) % 1.0) < 0.5).astype(np.float32)
    weave2 = np.sin(xx * 260.0) * 0.03 + np.sin(yy * 260.0) * 0.03
    rgb = np.stack([
        stripe * (0.72 + 0.06 * n1) + (1 - stripe) * (0.86 + 0.05 * n1) + weave2,
        stripe * (0.28 + 0.05 * n1) + (1 - stripe) * (0.78 + 0.05 * n1) + weave2,
        stripe * (0.18 + 0.04 * n2) + (1 - stripe) * (0.62 + 0.05 * n2) + weave2,
    ], axis=-1)
    emit("fabric_striped", rgb, 0.5 + 0.25 * n3 + weave2 * 4.0, 0.90)

    # 11. Desert palm bark
    ring_b = np.abs(np.sin(yy * 22.0 * math.pi + 0.4 * np.sin(xx * 6.0 * math.pi)))
    rgb = np.stack([
        0.38 + 0.12 * ring_b + 0.06 * n2,
        0.29 + 0.09 * ring_b + 0.05 * n2,
        0.20 + 0.06 * ring_b + 0.04 * n2,
    ], axis=-1)
    emit("palm_bark", rgb, 0.35 + 0.45 * ring_b + 0.2 * n2, 0.90)

    # 12. Palm frond lush sunlit olive-green
    ribs = np.abs(np.sin(xx * 32.0 * math.pi))
    rgb = np.stack([
        0.24 + 0.12 * ribs + 0.05 * n1,
        0.41 + 0.14 * ribs + 0.06 * n1,
        0.16 + 0.06 * ribs + 0.04 * n2,
    ], axis=-1)
    emit("palm_frond", rgb, 0.4 + 0.45 * ribs + 0.15 * n2, 0.68)

    # 13. Dusty khaki tactical truck steel
    rgb = np.stack([
        0.54 + 0.07 * n1 + 0.08 * (1 - yy),
        0.49 + 0.07 * n1 + 0.07 * (1 - yy),
        0.38 + 0.06 * n2 + 0.05 * (1 - yy),
    ], axis=-1)
    emit("truck_khaki", rgb, 0.5 + 0.25 * n2, 0.58 + 0.24 * (1 - yy), metal=np.full((S, S), 0.35, dtype=np.float32))

    # 14. Industrial generator yellow
    vent = ((yy > 0.35) & (yy < 0.72) & (((yy * 32.0) % 1.0) < 0.35) & (xx > 0.15) & (xx < 0.85)).astype(np.float32)
    rgb = np.stack([
        (0.84 + 0.06 * n1) * (1 - 0.72 * vent),
        (0.63 + 0.06 * n1) * (1 - 0.72 * vent),
        (0.14 + 0.04 * n2) * (1 - 0.60 * vent),
    ], axis=-1)
    emit("generator_yellow", rgb, 0.60 + 0.2 * n2 - 0.45 * vent, 0.48 + 0.25 * n1, metal=np.full((S, S), 0.42, dtype=np.float32))

    # 15. Warm amber lantern glass
    glow_v = 0.85 + 0.15 * np.sin(yy * math.pi)
    rgb = np.stack([1.0 * glow_v, 0.78 * glow_v, 0.38 * glow_v], axis=-1)
    emit("lantern_glass", rgb, 0.5 + 0.1 * n2, 0.22)

    return tex_specs


# ---------------------------------------------------------------------------
# 2. Blender Material & Mesh Construction Helpers
# ---------------------------------------------------------------------------

def clear_scene():
    bpy.ops.wm.read_factory_settings(use_empty=True)


def make_pbr_mat(name, tex_specs, tex_key, roughness=0.75, metallic=0.0, emissive=False):
    mat = bpy.data.materials.new(name=name)
    mat.use_nodes = True
    nt = mat.node_tree
    nt.nodes.clear()
    out = nt.nodes.new("ShaderNodeOutputMaterial")
    bsdf = nt.nodes.new("ShaderNodeBsdfPrincipled")
    bsdf.inputs["Roughness"].default_value = roughness
    bsdf.inputs["Metallic"].default_value = metallic
    nt.links.new(bsdf.outputs["BSDF"], out.inputs["Surface"])

    p_alb, p_nrm, p_orm = tex_specs[tex_key]
    img_alb = bpy.data.images.load(p_alb, check_existing=True)
    img_nrm = bpy.data.images.load(p_nrm, check_existing=True)
    img_nrm.colorspace_settings.name = "Non-Color"
    img_orm = bpy.data.images.load(p_orm, check_existing=True)
    img_orm.colorspace_settings.name = "Non-Color"

    t_alb = nt.nodes.new("ShaderNodeTexImage")
    t_alb.image = img_alb
    nt.links.new(t_alb.outputs["Color"], bsdf.inputs["Base Color"])

    t_nrm = nt.nodes.new("ShaderNodeTexImage")
    t_nrm.image = img_nrm
    nrm_node = nt.nodes.new("ShaderNodeNormalMap")
    nrm_node.inputs["Strength"].default_value = 0.85
    nt.links.new(t_nrm.outputs["Color"], nrm_node.inputs["Color"])
    nt.links.new(nrm_node.outputs["Normal"], bsdf.inputs["Normal"])

    t_orm = nt.nodes.new("ShaderNodeTexImage")
    t_orm.image = img_orm
    sep = nt.nodes.new("ShaderNodeSeparateColor")
    nt.links.new(t_orm.outputs["Color"], sep.inputs["Color"])
    nt.links.new(sep.outputs["Green"], bsdf.inputs["Roughness"])
    nt.links.new(sep.outputs["Blue"], bsdf.inputs["Metallic"])

    if emissive:
        if "Emission Color" in bsdf.inputs:
            bsdf.inputs["Emission Color"].default_value = (1.0, 0.72, 0.30, 1.0)
            bsdf.inputs["Emission Strength"].default_value = 2.4
    return mat


def add_box_part(parts, name, center, size, mat, rot_deg=(0, 0, 0), bevel=0.0):
    mesh = bpy.data.meshes.new(name)
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=1.0)
    bmesh.ops.scale(bm, vec=Vector(size), verts=bm.verts)
    if bevel > 0.0:
        bmesh.ops.bevel(bm, geom=list(bm.edges), offset=bevel, segments=2, affect='EDGES', clamp_overlap=True)
    bm.to_mesh(mesh)
    bm.free()
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.scene.collection.objects.link(obj)
    obj.location = Vector(center)
    obj.rotation_euler = Euler([math.radians(a) for a in rot_deg], 'XYZ')
    obj.data.materials.append(mat)
    parts.append(obj)
    return obj


def add_cyl_part(parts, name, center, radius1, radius2, depth, segs, mat, rot_deg=(0, 0, 0)):
    mesh = bpy.data.meshes.new(name)
    bm = bmesh.new()
    bmesh.ops.create_cone(bm, cap_ends=True, cap_tris=False, segments=segs, radius1=radius1, radius2=radius2, depth=depth)
    bm.to_mesh(mesh)
    bm.free()
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.scene.collection.objects.link(obj)
    obj.location = Vector(center)
    obj.rotation_euler = Euler([math.radians(a) for a in rot_deg], 'XYZ')
    obj.data.materials.append(mat)
    parts.append(obj)
    return obj


def box_project_uvs(obj, uv_scale=1.0):
    """Deterministic tri-planar box UV projection in world space so every face has crisp, unstretched UVs."""
    mesh = obj.data
    if not mesh.uv_layers:
        mesh.uv_layers.new(name="UVMap")
    uv_layer = mesh.uv_layers.active.data
    verts = mesh.vertices
    for poly in mesh.polygons:
        n = poly.normal
        ax, ay, az = abs(n.x), abs(n.y), abs(n.z)
        for li in poly.loop_indices:
            v = verts[mesh.loops[li].vertex_index].co
            if az >= ax and az >= ay:
                u, w = v.x * uv_scale, v.y * uv_scale
            elif ax >= ay:
                u, w = v.y * uv_scale, v.z * uv_scale
            else:
                u, w = v.x * uv_scale, v.z * uv_scale
            uv_layer[li].uv = (u, w)


def finalize_and_export(parts, key, uv_scale=0.65, center_xy=True):
    """Join all parts, bake world transforms, place cleanly on Z=0 (Y=0 in glTF), project UVs, export glTF."""
    bpy.ops.object.select_all(action='DESELECT')
    for o in parts:
        o.select_set(True)
    bpy.context.view_layer.objects.active = parts[0]
    if len(parts) > 1:
        bpy.ops.object.join()
    obj = bpy.context.view_layer.objects.active
    obj.name = key
    bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)

    # Shift so minZ == 0 and centered in XY
    cos = np.array([[v.co.x, v.co.y, v.co.z] for v in obj.data.vertices], dtype=np.float32)
    min_c = cos.min(axis=0)
    max_c = cos.max(axis=0)
    dx = -0.5 * (min_c[0] + max_c[0]) if center_xy else 0.0
    dy = -0.5 * (min_c[1] + max_c[1]) if center_xy else 0.0
    dz = -min_c[2]
    for v in obj.data.vertices:
        v.co.x += dx
        v.co.y += dy
        v.co.z += dz
    obj.data.update()

    # Triangulate & compute UVs
    bm = bmesh.new()
    bm.from_mesh(obj.data)
    bmesh.ops.triangulate(bm, faces=bm.faces)
    bm.to_mesh(obj.data)
    bm.free()
    box_project_uvs(obj, uv_scale=uv_scale)

    # Compute exact glTF Y-up bounds: (x_vp = x_bl, y_vp = z_bl, z_vp = -y_bl)
    cos = np.array([[v.co.x, v.co.z, -v.co.y] for v in obj.data.vertices], dtype=np.float32)
    bmin = cos.min(axis=0)
    bmax = cos.max(axis=0)
    tris = len(obj.data.polygons)

    out_gltf = os.path.join(OUT_DIR, f"{key}.gltf")
    bpy.ops.export_scene.gltf(
        filepath=out_gltf,
        export_format='GLTF_SEPARATE',
        export_texture_dir='tex',
        export_keep_originals=True,
        export_yup=True,
        export_apply=True,
        export_normals=True,
        export_texcoords=True,
        export_materials='EXPORT',
        use_selection=True,
    )

    # Fix image URIs in exported glTF so they point cleanly to shared tex/<name>.png without duplicate copies
    with open(out_gltf, "r", encoding="utf-8") as f:
        gd = json.load(f)
    for img in gd.get("images", []):
        uri = img.get("uri", "")
        base = os.path.basename(uri)
        img["uri"] = f"tex/{base}"
    # Mark extras.lit so Vectorpoint renders with full PBR sun + ambient lighting
    gd.setdefault("asset", {})["generator"] = "Vectorpoint Blender Desert Kit"
    with open(out_gltf, "w", encoding="utf-8") as f:
        json.dump(gd, f, indent=1)

    return bmin, bmax, tris


# ---------------------------------------------------------------------------
# 3. 14 Unique Vectorpoint Desert Tactical Assets
# ---------------------------------------------------------------------------

def build_all_assets(tex_specs):
    catalog_entries = []

    def run_asset(key, label, collision, lamp_str, uv_scale, builder_fn):
        clear_scene()
        mats = {
            "sand": make_pbr_mat("Mat_Sandstone", tex_specs, "sandstone_block", 0.85),
            "plaster": make_pbr_mat("Mat_Plaster", tex_specs, "plaster_ochre", 0.88),
            "concrete": make_pbr_mat("Mat_Concrete", tex_specs, "concrete_barrier", 0.85),
            "hesco": make_pbr_mat("Mat_Hesco", tex_specs, "hesco_tan", 0.86),
            "crate": make_pbr_mat("Mat_Crate", tex_specs, "crate_olive", 0.78),
            "wood": make_pbr_mat("Mat_Wood", tex_specs, "wood_cedar", 0.82),
            "galv": make_pbr_mat("Mat_Galv", tex_specs, "metal_galv", 0.45, 0.70),
            "dark": make_pbr_mat("Mat_Dark", tex_specs, "metal_dark", 0.50, 0.55),
            "clay": make_pbr_mat("Mat_Clay", tex_specs, "terracotta", 0.78),
            "fabric": make_pbr_mat("Mat_Fabric", tex_specs, "fabric_striped", 0.90),
            "bark": make_pbr_mat("Mat_Bark", tex_specs, "palm_bark", 0.90),
            "frond": make_pbr_mat("Mat_Frond", tex_specs, "palm_frond", 0.68),
            "truck": make_pbr_mat("Mat_Truck", tex_specs, "truck_khaki", 0.60, 0.30),
            "yellow": make_pbr_mat("Mat_Yellow", tex_specs, "generator_yellow", 0.52, 0.40),
            "glow": make_pbr_mat("Mat_Emission_Lantern", tex_specs, "lantern_glass", 0.22, 0.0, emissive=True),
        }
        parts = []
        builder_fn(parts, mats)
        bmin, bmax, tris = finalize_and_export(parts, key, uv_scale=uv_scale)
        rel = f"props\\desert\\{key}.gltf"
        line = (
            f"{key} | {label} | Desert | {rel} | "
            f"{bmin[0]:.2f} {max(0.0, bmin[1]):.2f} {bmin[2]:.2f} {bmax[0]:.2f} {bmax[1]:.2f} {bmax[2]:.2f} | "
            f"{collision} | {lamp_str} | {tris}"
        )
        catalog_entries.append((key, line))
        print(f"[desert_kit] Built {key}: {tris} tris, bounds=({bmin[0]:.2f},{bmin[1]:.2f},{bmin[2]:.2f})..({bmax[0]:.2f},{bmax[1]:.2f},{bmax[2]:.2f})")

    # 1. Sandstone Archway Gate (iconic Mediterranean/desert architectural portal)
    def build_arch(parts, m):
        # Flanking pillars with plinths & capitals
        for sx in (-2.05, 2.05):
            add_box_part(parts, "plinth", (sx, 0, 0.22), (0.98, 1.18, 0.44), m["sand"], bevel=0.03)
            add_box_part(parts, "pillar", (sx, 0, 1.55), (0.82, 1.02, 2.35), m["sand"], bevel=0.025)
            add_box_part(parts, "cap", (sx, 0, 2.82), (0.96, 1.14, 0.22), m["plaster"], bevel=0.02)
        # Segmented semicircular voussoir arch stones
        n_seg = 9
        R = 1.85
        for k in range(n_seg):
            a = math.pi * (k + 0.5) / n_seg
            ax = math.cos(a) * R
            az = 2.65 + math.sin(a) * R * 0.72
            rot_y = math.degrees(a - math.pi * 0.5)
            is_key = (k == n_seg // 2)
            w_st = 0.52 if is_key else 0.62
            h_st = 0.64 if is_key else 0.52
            add_box_part(parts, f"arch_{k}", (ax, 0, az), (w_st, 1.08 if is_key else 0.98, h_st),
                         m["plaster"] if is_key else m["sand"], rot_deg=(0, rot_y, 0), bevel=0.02)
        # Upper entablature spandrel + stepped parapet cornice + protruding cedar beams
        add_box_part(parts, "spandrel_l", (-1.58, 0, 3.68), (1.75, 0.94, 0.98), m["sand"], bevel=0.02)
        add_box_part(parts, "spandrel_r", (1.58, 0, 3.68), (1.75, 0.94, 0.98), m["sand"], bevel=0.02)
        add_box_part(parts, "cornice", (0, 0, 4.30), (5.15, 1.24, 0.28), m["plaster"], bevel=0.025)
        for bx in (-1.9, -0.95, 0.0, 0.95, 1.9):
            add_box_part(parts, "beam", (bx, 0, 4.02), (0.14, 1.48, 0.14), m["wood"], bevel=0.01)

    run_asset("desert_arch_gate", "Sandstone Archway", "none", "-", 0.45, build_arch)

    # 2. Market Canopy Stall (bazaar landmark + cover)
    def build_stall(parts, m):
        # Wooden counter frame + table top + front panel
        add_box_part(parts, "counter_base", (0, 0, 0.44), (2.70, 1.08, 0.86), m["wood"], bevel=0.02)
        add_box_part(parts, "counter_top", (0, 0, 0.91), (2.90, 1.24, 0.09), m["wood"], bevel=0.015)
        # 4 timber corner posts (taller in back for pitched canopy)
        for sx in (-1.32, 1.32):
            add_box_part(parts, "post_f", (sx, -0.54, 1.22), (0.11, 0.11, 2.44), m["wood"], bevel=0.01)
            add_box_part(parts, "post_b", (sx, 0.54, 1.42), (0.11, 0.11, 2.84), m["wood"], bevel=0.01)
        # Top crossbeams
        add_box_part(parts, "bar_f", (0, -0.54, 2.40), (2.82, 0.10, 0.10), m["wood"])
        add_box_part(parts, "bar_b", (0, 0.54, 2.80), (2.82, 0.10, 0.10), m["wood"])
        # Sloped striped cloth awning + front valance flap
        add_box_part(parts, "awning", (0, -0.04, 2.66), (3.10, 1.88, 0.05), m["fabric"], rot_deg=(-17, 0, 0), bevel=0.01)
        add_box_part(parts, "valance", (0, -0.92, 2.24), (3.10, 0.04, 0.34), m["fabric"])
        # Goods on counter: spice crates + clay pots
        add_box_part(parts, "box1", (-0.82, -0.10, 1.12), (0.58, 0.48, 0.34), m["crate"], rot_deg=(0, 0, 7), bevel=0.015)
        add_box_part(parts, "box2", (-0.12, 0.08, 1.10), (0.54, 0.44, 0.30), m["wood"], rot_deg=(0, 0, -5), bevel=0.015)
        add_cyl_part(parts, "jar1", (0.68, -0.12, 1.16), 0.18, 0.14, 0.42, 12, m["clay"])
        add_cyl_part(parts, "jar2", (1.02, 0.14, 1.12), 0.15, 0.12, 0.34, 12, m["clay"])

    run_asset("desert_market_stall", "Market Canopy Stall", "box", "-", 0.65, build_stall)

    # 3. Tactical Concrete Jersey Barrier (crisp beveled profile)
    def build_barrier(parts, m):
        mesh = bpy.data.meshes.new("jersey")
        bm = bmesh.new()
        # Authentic sloped concrete Jersey barrier cross-section in YZ, extruded along X=2.4m
        prof = [
            (-0.34, 0.00), (0.34, 0.00),
            (0.34, 0.18), (0.20, 0.38),
            (0.11, 0.96), (-0.11, 0.96),
            (-0.20, 0.38), (-0.34, 0.18),
        ]
        v_front = [bm.verts.new((-1.20, y, z)) for (y, z) in prof]
        v_back = [bm.verts.new((1.20, y, z)) for (y, z) in prof]
        n = len(prof)
        for i in range(n):
            j = (i + 1) % n
            bm.faces.new((v_front[i], v_front[j], v_back[j], v_back[i]))
        bm.faces.new(v_front[::-1])
        bm.faces.new(v_back)
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
        bmesh.ops.bevel(bm, geom=list(bm.edges), offset=0.018, segments=2, affect='EDGES', clamp_overlap=True)
        bm.to_mesh(mesh)
        bm.free()
        obj = bpy.data.objects.new("jersey", mesh)
        bpy.context.scene.collection.objects.link(obj)
        obj.data.materials.append(m["concrete"])
        parts.append(obj)
        # Steel lifting pins at ends
        for sx in (-0.82, 0.82):
            add_box_part(parts, "slot", (sx, 0, 0.06), (0.26, 0.70, 0.10), m["dark"])

    run_asset("desert_concrete_barrier", "Jersey Barrier", "box", "-", 0.55, build_barrier)

    # 4. HESCO Sand-Filled Bastion
    def build_hesco(parts, m):
        add_box_part(parts, "body", (0, 0, 0.64), (1.32, 1.32, 1.28), m["hesco"], bevel=0.04)
        # Heaped sand top mound
        add_cyl_part(parts, "sand_top", (0, 0, 1.32), 0.64, 0.38, 0.18, 12, m["sand"])
        # Corner welded steel framing coils
        for sx in (-0.66, 0.66):
            for sy in (-0.66, 0.66):
                add_cyl_part(parts, "pin", (sx, sy, 0.66), 0.032, 0.032, 1.34, 8, m["galv"])

    run_asset("desert_hesco_bastion", "HESCO Bastion", "box", "-", 0.80, build_hesco)

    # 5. Stacked Military Supply Crates
    def build_crates(parts, m):
        add_box_part(parts, "c1", (-0.28, -0.05, 0.40), (1.08, 0.86, 0.80), m["crate"], bevel=0.025)
        add_box_part(parts, "c2", (0.58, 0.18, 0.36), (0.74, 0.74, 0.72), m["wood"], rot_deg=(0, 0, 12), bevel=0.02)
        add_box_part(parts, "c3", (-0.10, 0.06, 1.06), (0.86, 0.68, 0.54), m["crate"], rot_deg=(0, 0, -9), bevel=0.02)
        # Steel strapping bands on main crate
        for sx in (-0.62, 0.06):
            add_box_part(parts, "strap", (sx, -0.05, 0.40), (0.045, 0.88, 0.82), m["dark"])

    run_asset("desert_ammo_crates", "Supply Crate Stack", "box", "-", 0.85, build_crates)

    # 6. Rooftop / Courtyard HVAC Condenser Unit
    def build_ac(parts, m):
        add_box_part(parts, "skid_l", (-0.42, 0, 0.04), (0.10, 0.58, 0.08), m["dark"])
        add_box_part(parts, "skid_r", (0.42, 0, 0.04), (0.10, 0.58, 0.08), m["dark"])
        add_box_part(parts, "housing", (0, 0, 0.48), (1.14, 0.48, 0.80), m["plaster"], bevel=0.02)
        add_box_part(parts, "top_lid", (0, 0, 0.90), (1.18, 0.52, 0.06), m["galv"], bevel=0.01)
        # Circular fan grille & hub on front face (-Y)
        add_cyl_part(parts, "shroud", (-0.16, -0.25, 0.48), 0.30, 0.30, 0.05, 18, m["dark"], rot_deg=(90, 0, 0))
        add_cyl_part(parts, "hub", (-0.16, -0.27, 0.48), 0.07, 0.07, 0.04, 10, m["galv"], rot_deg=(90, 0, 0))
        for k in range(4):
            add_box_part(parts, f"blade_{k}", (-0.16, -0.26, 0.48), (0.50, 0.02, 0.06), m["galv"], rot_deg=(0, k * 45, 0))
        # Side service panel & copper refrigerant pipes
        add_box_part(parts, "panel", (0.38, -0.25, 0.48), (0.28, 0.03, 0.62), m["galv"], bevel=0.008)
        add_cyl_part(parts, "pipe1", (0.60, 0.05, 0.30), 0.022, 0.022, 0.42, 8, m["clay"])
        add_cyl_part(parts, "pipe2", (0.60, -0.06, 0.25), 0.018, 0.018, 0.34, 8, m["clay"])

    run_asset("desert_ac_unit", "HVAC Condenser", "box", "-", 1.1, build_ac)

    # 7. Elevated Solar Water Cistern Tank
    def build_water_tank(parts, m):
        # Welded steel tower legs + cross braces
        for sx in (-0.68, 0.68):
            for sy in (-0.68, 0.68):
                add_box_part(parts, "leg", (sx, sy, 0.85), (0.09, 0.09, 1.70), m["dark"])
        for z in (0.55, 1.20, 1.68):
            for sy in (-0.68, 0.68):
                add_box_part(parts, "bx", (0, sy, z), (1.44, 0.07, 0.07), m["dark"])
            for sx in (-0.68, 0.68):
                add_box_part(parts, "by", (sx, 0, z), (0.07, 1.44, 0.07), m["dark"])
        add_box_part(parts, "deck", (0, 0, 1.72), (1.56, 1.56, 0.08), m["wood"], bevel=0.01)
        # Galvanized cylindrical water tank + domed cap + vertical downpipe
        add_cyl_part(parts, "tank", (0, 0, 2.52), 0.68, 0.68, 1.52, 20, m["galv"])
        add_cyl_part(parts, "dome", (0, 0, 3.34), 0.68, 0.24, 0.16, 20, m["galv"])
        add_cyl_part(parts, "hatch", (0, 0, 3.45), 0.22, 0.22, 0.10, 12, m["dark"])
        add_cyl_part(parts, "pipe", (0.56, -0.56, 1.10), 0.045, 0.045, 2.15, 8, m["galv"])

    run_asset("desert_water_tank", "Solar Water Tank", "box", "-", 0.65, build_water_tank)

    # 8. Desert Date Palm Tree (curved ringed trunk + arching palm frond crown)
    def build_palm(parts, m):
        # Gently curved segmented trunk
        n_tr = 11
        prev = Vector((0, 0, 0))
        top_pt = Vector((0, 0, 0))
        for i in range(n_tr):
            t0 = i / n_tr
            t1 = (i + 1) / n_tr
            p0 = Vector((math.sin(t0 * 1.4) * 0.42, math.cos(t0 * 1.1) * 0.18 - 0.18, t0 * 5.25))
            p1 = Vector((math.sin(t1 * 1.4) * 0.42, math.cos(t1 * 1.1) * 0.18 - 0.18, t1 * 5.25))
            mid = (p0 + p1) * 0.5
            seg = p1 - p0
            r0 = 0.28 * (1.0 - 0.35 * t0)
            r1 = 0.28 * (1.0 - 0.35 * t1)
            q = seg.normalized().to_track_quat('Z', 'Y').to_euler()
            add_cyl_part(parts, f"trunk_{i}", mid, r0, r1, seg.length * 1.08, 10, m["bark"],
                         rot_deg=(math.degrees(q.x), math.degrees(q.y), math.degrees(q.z)))
            top_pt = p1
        # Crownshaft & date clusters
        add_cyl_part(parts, "crown", top_pt + Vector((0, 0, 0.10)), 0.26, 0.18, 0.42, 10, m["bark"])
        for k in range(5):
            ang = k * math.tau / 5.0
            dp = top_pt + Vector((math.cos(ang) * 0.28, math.sin(ang) * 0.28, -0.18))
            add_cyl_part(parts, f"dates_{k}", dp, 0.11, 0.05, 0.36, 7, m["clay"])
        # 14 arching palm fronds in 2 tiers
        for tier, (cnt, lift, flen) in enumerate([(7, 22, 2.55), (7, 48, 2.05)]):
            for k in range(cnt):
                az = (k + tier * 0.5) * math.tau / cnt
                # Build arched 3-segment blade along local +X then rotate around Z by az
                cur = top_pt + Vector((0, 0, 0.22 + tier * 0.14))
                for s in range(3):
                    pitch = math.radians(lift - s * 28.0)
                    sl = flen / 3.0
                    fw = 0.46 if s == 1 else (0.34 if s == 0 else 0.18)
                    step = Vector((math.cos(az) * math.cos(pitch), math.sin(az) * math.cos(pitch), math.sin(pitch))) * sl
                    mid = cur + step * 0.5
                    # Thin diamond/blade plank
                    add_box_part(parts, f"frond_{tier}_{k}_{s}", mid, (sl * 1.06, fw, 0.04), m["frond"],
                                 rot_deg=(0, -math.degrees(pitch), math.degrees(az)), bevel=0.008)
                    cur = cur + step

    run_asset("desert_date_palm", "Desert Date Palm", "pole 0.24", "-", 0.80, build_palm)

    # 9. Terracotta Amphora Jar Cluster
    def build_pots(parts, m):
        def lathe_jar(name, ox, oy, scale):
            mesh = bpy.data.meshes.new(name)
            bm = bmesh.new()
            # Profile (radius, height)
            prof = [
                (0.14, 0.00), (0.24, 0.18), (0.28, 0.42), (0.22, 0.66),
                (0.12, 0.80), (0.16, 0.90), (0.14, 0.92), (0.09, 0.82),
            ]
            segs = 14
            rings = []
            for r, h in prof:
                ring = [bm.verts.new((ox + math.cos(k * math.tau / segs) * r * scale,
                                      oy + math.sin(k * math.tau / segs) * r * scale,
                                      h * scale)) for k in range(segs)]
                rings.append(ring)
            for ri in range(len(rings) - 1):
                for k in range(segs):
                    k1 = (k + 1) % segs
                    bm.faces.new((rings[ri][k], rings[ri][k1], rings[ri + 1][k1], rings[ri + 1][k]))
            bm.faces.new(rings[0][::-1])
            bm.faces.new(rings[-1])
            bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
            bm.to_mesh(mesh)
            bm.free()
            obj = bpy.data.objects.new(name, mesh)
            bpy.context.scene.collection.objects.link(obj)
            obj.data.materials.append(m["clay"])
            parts.append(obj)

        lathe_jar("jar_tall", -0.18, 0.10, 1.05)
        lathe_jar("jar_med", 0.28, -0.08, 0.82)
        lathe_jar("jar_sm", -0.02, -0.32, 0.62)

    run_asset("desert_terracotta_pots", "Terracotta Amphorae", "pole 0.45", "-", 1.2, build_pots)

    # 10. Field Diesel Generator (Bomb Site A centerpiece!)
    def build_generator(parts, m):
        # Heavy steel base skid
        add_box_part(parts, "skid", (0, 0, 0.11), (2.34, 1.12, 0.22), m["dark"], bevel=0.02)
        # Main yellow acoustic enclosure
        add_box_part(parts, "body", (0, 0, 0.76), (2.14, 1.02, 1.08), m["yellow"], bevel=0.03)
        add_box_part(parts, "roof", (0, 0, 1.33), (2.22, 1.08, 0.08), m["dark"], bevel=0.015)
        # Exhaust muffler stack + rain cap
        add_cyl_part(parts, "muffler", (0.68, 0.18, 1.56), 0.11, 0.11, 0.42, 12, m["dark"])
        add_cyl_part(parts, "stack", (0.68, 0.18, 1.92), 0.055, 0.055, 0.36, 10, m["galv"])
        # Control panel recessed on front (-X) + radiator louvers on +X
        add_box_part(parts, "ctrl", (-1.08, 0, 0.82), (0.06, 0.58, 0.56), m["dark"], bevel=0.01)
        add_box_part(parts, "rad", (1.08, 0, 0.78), (0.05, 0.74, 0.76), m["dark"])
        # Side cable reel
        add_cyl_part(parts, "reel", (-0.35, -0.56, 0.55), 0.26, 0.26, 0.12, 14, m["dark"], rot_deg=(90, 0, 0))

    run_asset("desert_generator", "Field Generator", "box", "-", 0.65, build_generator)

    # 11. Checkpoint Guard Booth
    def build_booth(parts, m):
        add_box_part(parts, "slab", (0, 0, 0.08), (2.16, 2.16, 0.16), m["concrete"], bevel=0.02)
        # Lower waist walls all around
        add_box_part(parts, "wall_lo", (0, 0, 0.64), (1.96, 1.96, 1.00), m["plaster"], bevel=0.02)
        # 4 corner concrete posts + back solid wall
        for sx in (-0.88, 0.88):
            for sy in (-0.88, 0.88):
                add_box_part(parts, "cpost", (sx, sy, 1.72), (0.22, 0.22, 1.24), m["sand"], bevel=0.015)
        add_box_part(parts, "back_up", (0, 0.88, 1.72), (1.60, 0.18, 1.18), m["plaster"])
        # Front counter shelf + overhanging corrugated steel visor roof
        add_box_part(parts, "shelf", (0, -1.04, 1.12), (1.65, 0.28, 0.07), m["wood"], bevel=0.01)
        add_box_part(parts, "roof", (0, -0.08, 2.44), (2.48, 2.52, 0.18), m["galv"], rot_deg=(-4, 0, 0), bevel=0.02)
        # Small AC box on top
        add_box_part(parts, "ac_top", (0.45, 0.35, 2.74), (0.68, 0.52, 0.42), m["plaster"], bevel=0.02)

    run_asset("desert_security_booth", "Checkpoint Booth", "box", "-", 0.55, build_booth)

    # 12. Desert Utility Pickup Truck (iconic tactical Long/Site cover piece)
    def build_truck(parts, m):
        # Chassis frame & lower body
        add_box_part(parts, "chassis", (0, 0, 0.52), (1.84, 4.42, 0.42), m["dark"], bevel=0.03)
        # Front hood & fenders (+Y is front in Blender -> -Z in glTF, symmetric enough and clean!)
        add_box_part(parts, "hood", (0, 1.38, 0.94), (1.86, 1.56, 0.56), m["truck"], bevel=0.05)
        add_box_part(parts, "grill", (0, 2.18, 0.88), (1.58, 0.08, 0.42), m["dark"], bevel=0.015)
        # Heavy tactical bullbar
        add_box_part(parts, "bumper_f", (0, 2.28, 0.58), (1.92, 0.20, 0.24), m["dark"], bevel=0.02)
        add_box_part(parts, "bull_t", (0, 2.30, 1.06), (1.35, 0.07, 0.07), m["dark"])
        for sx in (-0.58, 0.58):
            add_box_part(parts, "bull_p", (sx, 2.30, 0.82), (0.07, 0.07, 0.52), m["dark"])
        # Cab body + roof + recessed windshield frame
        add_box_part(parts, "cab_lo", (0, 0.15, 0.94), (1.88, 1.24, 0.56), m["truck"], bevel=0.04)
        add_box_part(parts, "cab_up", (0, 0.05, 1.50), (1.72, 1.12, 0.62), m["truck"], bevel=0.05)
        add_box_part(parts, "windshield", (0, 0.62, 1.46), (1.54, 0.14, 0.46), m["dark"], rot_deg=(-22, 0, 0))
        add_box_part(parts, "win_side", (0, 0.05, 1.50), (1.76, 0.82, 0.40), m["dark"])
        # Rear pickup bed sides + tailgate + roll bar + spare wheel in bed
        add_box_part(parts, "bed_fl", (0, -1.32, 0.72), (1.84, 1.76, 0.14), m["truck"])
        for sx in (-0.86, 0.86):
            add_box_part(parts, "bed_s", (sx, -1.32, 1.00), (0.16, 1.78, 0.54), m["truck"], bevel=0.03)
        add_box_part(parts, "tailgate", (0, -2.18, 0.98), (1.86, 0.14, 0.52), m["truck"], bevel=0.02)
        add_box_part(parts, "bumper_r", (0, -2.28, 0.54), (1.90, 0.16, 0.20), m["dark"], bevel=0.02)
        # Roll bar in bed
        for sx in (-0.72, 0.72):
            add_cyl_part(parts, "rbar_v", (sx, -0.58, 1.46), 0.045, 0.045, 0.86, 8, m["dark"])
            add_cyl_part(parts, "rbar_k", (sx, -1.04, 1.44), 0.04, 0.04, 0.96, 8, m["dark"], rot_deg=(48, 0, 0))
        add_cyl_part(parts, "rbar_h", (0, -0.58, 1.86), 0.045, 0.045, 1.48, 8, m["dark"], rot_deg=(0, 90, 0))
        # 4 chunky off-road wheels + spare tire in bed
        for sx in (-0.90, 0.90):
            for sy in (-1.34, 1.38):
                add_cyl_part(parts, "tire", (sx, sy, 0.42), 0.42, 0.42, 0.28, 16, m["dark"], rot_deg=(0, 90, 0))
                add_cyl_part(parts, "rim", (sx * 1.03, sy, 0.42), 0.22, 0.22, 0.26, 12, m["galv"], rot_deg=(0, 90, 0))
        add_cyl_part(parts, "spare", (0.28, -1.52, 0.92), 0.38, 0.38, 0.24, 14, m["dark"], rot_deg=(12, 0, 0))

    run_asset("desert_pickup_wreck", "Desert Utility Truck", "box", "-", 0.55, build_truck)

    # 13. Kasbah Wrought-Iron Courtyard Lamp Post (emits warm golden light!)
    def build_lantern(parts, m):
        add_cyl_part(parts, "base", (0, 0, 0.24), 0.20, 0.12, 0.48, 10, m["dark"])
        add_cyl_part(parts, "pole", (0, 0, 1.98), 0.075, 0.05, 3.30, 10, m["dark"])
        # Bracket arm extending toward -Y (+Z in glTF!)
        add_box_part(parts, "arm", (0, -0.22, 3.60), (0.06, 0.52, 0.06), m["dark"])
        add_box_part(parts, "brace", (0, -0.18, 3.42), (0.045, 0.42, 0.045), m["dark"], rot_deg=(38, 0, 0))
        # Hanging lantern hood + glowing amber glass + finial
        add_cyl_part(parts, "hood", (0, -0.40, 3.56), 0.24, 0.06, 0.16, 8, m["dark"])
        add_cyl_part(parts, "glass", (0, -0.40, 3.34), 0.13, 0.17, 0.30, 8, m["glow"])
        add_cyl_part(parts, "bot", (0, -0.40, 3.16), 0.04, 0.14, 0.08, 8, m["dark"])

    run_asset("desert_wall_lantern", "Kasbah Lamp Post", "pole 0.14", "0.00 3.34 0.40", 1.0, build_lantern)

    # 14. Weathered Cedar Courtyard Shade Pergola
    def build_pergola(parts, m):
        # 4 stone footings + timber columns
        for sx in (-2.40, 2.40):
            for sy in (-1.55, 1.55):
                add_box_part(parts, "foot", (sx, sy, 0.24), (0.36, 0.36, 0.48), m["sand"], bevel=0.02)
                add_box_part(parts, "col", (sx, sy, 1.82), (0.18, 0.18, 2.84), m["wood"], bevel=0.015)
        # Main longitudinal beams
        for sy in (-1.55, 1.55):
            add_box_part(parts, "lbeam", (0, sy, 3.24), (5.36, 0.20, 0.24), m["wood"], bevel=0.015)
        # 11 cross sun-baffle slats
        for k in range(11):
            x = -2.45 + k * 0.49
            add_box_part(parts, f"slat_{k}", (x, 0, 3.42), (0.10, 3.64, 0.14), m["wood"], bevel=0.01)

    run_asset("desert_shade_pergola", "Shade Pergola", "none", "-", 0.55, build_pergola)

    return catalog_entries


def update_catalog(entries):
    existing = []
    if os.path.isfile(CATALOG_PATH):
        with open(CATALOG_PATH, "r", encoding="utf-8") as f:
            existing = f.read().splitlines()
    new_keys = {k for k, _ in entries}
    kept = [ln for ln in existing if not (ln.strip() and not ln.strip().startswith("#") and ln.split("|")[0].strip() in new_keys)]
    for _, line in entries:
        kept.append(line)
    with open(CATALOG_PATH, "w", encoding="utf-8") as f:
        f.write("\n".join(kept) + "\n")
    print(f"[desert_kit] Registered {len(entries)} Desert assets in {CATALOG_PATH} (total entries: {len([l for l in kept if l.strip() and not l.startswith('#')])})")


def main():
    print("[desert_kit] Generating procedural desert PBR textures...")
    tex_specs = generate_textures()
    print(f"[desert_kit] Generated {len(tex_specs)} PBR material sets (albedo + normal + ORM)")
    entries = build_all_assets(tex_specs)
    update_catalog(entries)
    print("[desert_kit] Done!")


if __name__ == "__main__":
    main()
