#!/usr/bin/env python3
"""
Vectorpoint Smart 3D Model Importer & Asset Library Thumbnail Renderer

Usage:
  1) Import a custom 3D model (.glb/.gltf/.fbx/.obj/.blend/.stl/.ply/.dae) via Blender:
       python tools/prop_import.py "<path/to/model>" [--name <key>] [--out-root <repo>]
     Automatically converts via Blender 5.2, fixes Y-up orientation & scale, packs PBR textures,
     auto-categorizes, configures collision & lamp lights, renders a 3D studio thumbnail,
     and registers the asset in models/props/catalog.txt.

  2) Generate 3D preview thumbnails for all catalog assets missing one:
       python tools/prop_import.py --thumbs [--force] [--out-root <repo>]
"""

import argparse
import json
import math
import os
import re
import shutil
import subprocess
import sys

import numpy as np
from PIL import Image


def find_repo_root():
    return os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def find_blender():
    candidates = [
        r"C:\Program Files\Blender Foundation\Blender 5.2\blender.exe",
        r"C:\Program Files\Blender Foundation\Blender 5.1\blender.exe",
        r"C:\Program Files\Blender Foundation\Blender 5.0\blender.exe",
        r"C:\Program Files\Blender Foundation\Blender 4.4\blender.exe",
        r"C:\Program Files\Blender Foundation\Blender 4.3\blender.exe",
        r"C:\Program Files\Blender Foundation\Blender 4.2\blender.exe",
    ]
    for c in candidates:
        if os.path.isfile(c):
            return c
    w = shutil.which("blender")
    if w:
        return w
    base = r"C:\Program Files\Blender Foundation"
    if os.path.isdir(base):
        for d in sorted(os.listdir(base), reverse=True):
            p = os.path.join(base, d, "blender.exe")
            if os.path.isfile(p):
                return p
    return None


# ---------------------------------------------------------------------------
# 1. Auto-Categorizer & Auto-Configurator
# ---------------------------------------------------------------------------

CATEGORY_RULES = [
    ("Vehicles", ("car", "truck", "van", "jeep", "humvee", "tank_mil", "apc", "bus", "bike", "moto",
                  "heli", "chopper", "boat", "vehicle", "sedan", "pickup", "taxi", "police", "suv", "ambulance")),
    ("Desert", ("desert", "sand", "kasbah", "palm", "cactus", "adobe", "terracotta", "amphora",
                "bazaar", "hesco", "sandstone", "medina", "minaret", "pergola", "camel")),
    ("Nature", ("tree", "oak", "pine", "birch", "spruce", "bush", "shrub", "rock", "boulder",
                "stone", "grass", "plant", "fern", "flower", "log", "stump", "cliff", "foliage")),
    ("Buildings", ("building", "house", "tower", "office", "shop", "store", "villa", "cabin",
                   "barn", "church", "mosque", "temple", "apartment", "hangar", "warehouse",
                   "shed", "garage", "hotel", "diner", "facade", "brownstone", "townhouse", "mall")),
    ("Industrial", ("crane", "silo", "pipe", "container", "generator", "hvac", "ac_unit", "transformer",
                    "factory", "forklift", "barrel", "drum", "water_tank", "cistern", "machinery", "turbine")),
    ("Rail", ("train", "rail", "boxcar", "flatcar", "locomotive", "railway")),
    ("Street", ("lamp", "light", "lantern", "pole", "sign", "bench", "dumpster", "trash", "bin",
                "hydrant", "barrier", "jersey", "fence", "gate", "cone", "bollard", "booth",
                "kiosk", "mailbox", "traffic", "arch", "pillar", "column", "statue", "fountain")),
    ("Military", ("crate", "ammo", "sandbag", "turret", "radar", "missile", "tent", "barricade",
                  "bunker", "checkpoint", "watchtower", "pallet", "case", "weapon", "military", "tactical")),
]

NO_COLLIDE_WORDS = ("arch", "pergola", "canopy", "track", "rail_track", "rug", "carpet", "wire", "cable", "decal", "banner", "curtain")
POLE_WORDS = ("lamp", "lantern", "pole", "post", "tree", "palm", "hydrant", "sign", "bollard", "trash_can", "bin", "cone", "pots", "amphora", "pillar")
LAMP_WORDS = ("lamp", "lantern", "street_light", "streetlight", "light_post", "lamppost")


def infer_metadata(key, bmin, bmax, has_emissive=False):
    w = max(0.01, float(bmax[0] - bmin[0]))
    h = max(0.01, float(bmax[1] - bmin[1]))
    d = max(0.01, float(bmax[2] - bmin[2]))
    kl = key.lower()

    # Category
    category = None
    for cat, words in CATEGORY_RULES:
        if any(wd in kl for wd in words):
            category = cat
            break
    if not category:
        if h >= 5.5 and max(w, d) >= 3.8:
            category = "Buildings"
        elif h >= 2.0 and max(w, d) <= 1.2:
            category = "Street"
        elif max(w, d) >= 3.0 and 1.1 <= h <= 3.2 and min(w, d) >= 1.3:
            category = "Vehicles"
        else:
            category = "Imported"

    # Collision
    if any(wd in kl for wd in NO_COLLIDE_WORDS) or h < 0.22:
        collision = "none"
    elif any(wd in kl for wd in POLE_WORDS) or (h > 2.2 * max(w, d) and max(w, d) < 1.35):
        rad = max(0.08, min(0.55, min(w, d) * 0.32))
        collision = f"pole {rad:.2f}"
    else:
        collision = "box"

    # Lamp light position
    if has_emissive or any(wd in kl for wd in LAMP_WORDS):
        lamp_str = f"0.00 {h * 0.86:.2f} 0.00"
    else:
        lamp_str = "-"

    label = " ".join(part.capitalize() for part in key.replace("-", "_").split("_") if part)
    if len(label) > 28:
        label = label[:28].strip()
    return label, category, collision, lamp_str


# ---------------------------------------------------------------------------
# 2. Fast Vectorized 3D Studio Thumbnail Renderer (glTF -> 256x256 PNG)
# ---------------------------------------------------------------------------

def _read_accessor(gltf, bin_data, acc_idx):
    acc = gltf["accessors"][acc_idx]
    bv = gltf["bufferViews"][acc["bufferView"]]
    off = bv.get("byteOffset", 0) + acc.get("byteOffset", 0)
    cnt = acc["count"]
    ctype = acc["componentType"]
    tmap = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}
    nc = tmap[acc["type"]]
    dtmap = {5120: np.int8, 5121: np.uint8, 5122: np.int16, 5123: np.uint16, 5125: np.uint32, 5126: np.float32}
    dt = dtmap[ctype]
    stride = bv.get("byteStride", 0)
    elem_bytes = np.dtype(dt).itemsize * nc
    if stride and stride > elem_bytes:
        raw = np.frombuffer(bin_data, dtype=np.uint8, count=stride * cnt, offset=off).reshape(cnt, stride)
        arr = np.frombuffer(raw[:, :elem_bytes].tobytes(), dtype=dt).reshape(cnt, nc)
    else:
        arr = np.frombuffer(bin_data, dtype=dt, count=cnt * nc, offset=off).reshape(cnt, nc)
    return arr


def _load_texture_rgb(gltf_path, uri):
    if not uri:
        return None
    full = os.path.normpath(os.path.join(os.path.dirname(gltf_path), uri))
    if not os.path.isfile(full):
        return None
    try:
        im = Image.open(full).convert("RGB")
        im.thumbnail((256, 256), Image.Resampling.BILINEAR)
        return np.asarray(im, dtype=np.float32) / 255.0
    except Exception:
        return None


def render_gltf_thumbnail(gltf_path, out_png, size=192):
    """Renders a crisp, shaded, textured 3D isometric studio preview PNG from any glTF 2.0 model."""
    with open(gltf_path, "r", encoding="utf-8") as f:
        gltf = json.load(f)
    buf_uri = gltf["buffers"][0]["uri"]
    bin_path = os.path.join(os.path.dirname(gltf_path), buf_uri)
    with open(bin_path, "rb") as f:
        bin_data = f.read()

    # Load per-material albedo color / texture
    images = gltf.get("images", [])
    textures = gltf.get("textures", [])
    materials = gltf.get("materials", [])
    mat_cache = {}

    def get_mat_look(mi):
        if mi in mat_cache:
            return mat_cache[mi]
        col = np.array([0.74, 0.72, 0.68], dtype=np.float32)
        tex_arr = None
        if 0 <= mi < len(materials):
            pbr = materials[mi].get("pbrMetallicRoughness", {})
            bcf = pbr.get("baseColorFactor")
            if bcf and len(bcf) >= 3:
                col = np.array(bcf[:3], dtype=np.float32)
            bct = pbr.get("baseColorTexture")
            if bct and "index" in bct:
                ti = bct["index"]
                if 0 <= ti < len(textures):
                    si = textures[ti].get("source", -1)
                    if 0 <= si < len(images):
                        tex_arr = _load_texture_rgb(gltf_path, images[si].get("uri", ""))
                        if tex_arr is not None:
                            # Fast average tint fallback + UV sample
                            pass
        mat_cache[mi] = (col, tex_arr)
        return col, tex_arr

    tri_p0, tri_p1, tri_p2, tri_col = [], [], [], []
    all_pts = []
    for mesh in gltf.get("meshes", []):
        for prim in mesh.get("primitives", []):
            attrs = prim.get("attributes", {})
            if "POSITION" not in attrs:
                continue
            pos = _read_accessor(gltf, bin_data, attrs["POSITION"]).astype(np.float32)
            if "indices" in prim:
                idx = _read_accessor(gltf, bin_data, prim["indices"]).ravel().astype(np.int32)
            else:
                idx = np.arange(len(pos), dtype=np.int32)
            n_tri = len(idx) // 3
            if n_tri <= 0:
                continue
            idx = idx[:n_tri * 3].reshape(-1, 3)
            # Cap extremely dense props to ~12k triangles for instant thumbnails
            if n_tri > 12000:
                step = max(1, n_tri // 12000)
                idx = idx[::step]
            p0, p1, p2 = pos[idx[:, 0]], pos[idx[:, 1]], pos[idx[:, 2]]
            all_pts.append(pos)

            base_c, tex_arr = get_mat_look(prim.get("material", -1))
            if tex_arr is not None and "TEXCOORD_0" in attrs:
                uv = _read_accessor(gltf, bin_data, attrs["TEXCOORD_0"]).astype(np.float32)
                uc = ((uv[idx[:, 0]] + uv[idx[:, 1]] + uv[idx[:, 2]]) / 3.0) % 1.0
                th, tw, _ = tex_arr.shape
                tx = np.clip((uc[:, 0] * (tw - 1)).astype(np.int32), 0, tw - 1)
                ty = np.clip((uc[:, 1] * (th - 1)).astype(np.int32), 0, th - 1)
                c = tex_arr[ty, tx] * base_c
            elif tex_arr is not None:
                c = np.broadcast_to(tex_arr.mean(axis=(0, 1)) * base_c, (len(p0), 3)).copy()
            else:
                c = np.broadcast_to(base_c, (len(p0), 3)).copy()
            tri_p0.append(p0)
            tri_p1.append(p1)
            tri_p2.append(p2)
            tri_col.append(c)

    if not tri_p0:
        return False

    p0 = np.vstack(tri_p0)
    p1 = np.vstack(tri_p1)
    p2 = np.vstack(tri_p2)
    cols = np.vstack(tri_col)
    pts_all = np.vstack(all_pts)
    bmin = pts_all.min(axis=0)
    bmax = pts_all.max(axis=0)
    center = (bmin + bmax) * 0.5
    ext = bmax - bmin
    radius = max(0.05, float(np.linalg.norm(ext)) * 0.5)

    # Isometric 3/4 tactical camera looking at model center
    yaw = math.radians(38.0)
    pitch = math.radians(24.0)
    cam_dir = np.array([math.sin(yaw) * math.cos(pitch), math.sin(pitch), math.cos(yaw) * math.cos(pitch)], dtype=np.float32)
    forward = -cam_dir
    up_w = np.array([0.0, 1.0, 0.0], dtype=np.float32)
    right = np.cross(up_w, forward)
    right /= max(1e-6, float(np.linalg.norm(right)))
    up = np.cross(forward, right)

    def to_cam(p):
        q = p - center
        return np.stack([q @ right, q @ up, q @ forward], axis=-1)

    c0, c1, c2 = to_cam(p0), to_cam(p1), to_cam(p2)

    # Compute exact projected screen extents so model fills ~82% of the card nicely!
    all_c = to_cam(pts_all)
    span_x = max(0.05, float(all_c[:, 0].max() - all_c[:, 0].min()))
    span_y = max(0.05, float(all_c[:, 1].max() - all_c[:, 1].min()))
    mid_x = 0.5 * float(all_c[:, 0].max() + all_c[:, 0].min())
    mid_y = 0.5 * float(all_c[:, 1].max() + all_c[:, 1].min())
    scale = (size * 0.80) / max(span_x, span_y)

    # World-space face normals for crisp studio 3-point lighting
    fn = np.cross(p1 - p0, p2 - p0)
    fn_len = np.linalg.norm(fn, axis=1, keepdims=True)
    valid = (fn_len[:, 0] > 1e-7)
    fn = np.where(fn_len > 1e-7, fn / np.maximum(fn_len, 1e-7), np.array([0, 1, 0], dtype=np.float32))

    # Warm sun key + cool sky hemisphere + subtle amber rim light
    key_l = np.array([0.55, 0.72, 0.42], dtype=np.float32)
    key_l /= np.linalg.norm(key_l)
    rim_l = np.array([-0.65, 0.35, -0.65], dtype=np.float32)
    rim_l /= np.linalg.norm(rim_l)
    ndl = np.maximum(0.0, fn @ key_l)[:, None]
    ndl2 = np.maximum(0.0, fn @ rim_l)[:, None]
    hemi = (fn[:, 1:2] * 0.5 + 0.5)
    lit = cols * (
        np.array([0.22, 0.24, 0.28], dtype=np.float32) * (0.65 + 0.55 * hemi)
        + np.array([1.05, 0.96, 0.84], dtype=np.float32) * ndl
        + np.array([0.28, 0.36, 0.46], dtype=np.float32) * ndl2
    )
    # Gamma lift for crisp readability in dark editor UI
    lit = np.clip(np.power(np.clip(lit, 0.0, 1.0), 1.0 / 1.35), 0.0, 1.0)

    # Painter's algorithm sorted back-to-front (fast & clean with PIL/numpy scanline or vectorized barycentric!)
    z_avg = (c0[:, 2] + c1[:, 2] + c2[:, 2]) / 3.0
    # Wait: forward points INTO the model (from camera toward center), so LARGER z_avg is FURTHER away!
    # We draw largest z_avg first (back-to-front).
    order = np.argsort(-z_avg)

    # Project vertices to 2D pixel coordinates
    def proj(c):
        sx = (c[:, 0] - mid_x) * scale + size * 0.5
        sy = size * 0.52 - (c[:, 1] - mid_y) * scale
        return sx, sy

    x0, y0 = proj(c0)
    x1, y1 = proj(c1)
    x2, y2 = proj(c2)

    # Render with true per-pixel Z-buffer in numpy (zero triangle-sorting overlap artifacts!)
    bg = np.zeros((size, size, 3), dtype=np.uint8)
    gy = np.linspace(0.0, 1.0, size, dtype=np.float32)[:, None]
    bg[:, :, 0] = np.clip((26 - gy * 12), 0, 255).astype(np.uint8)
    bg[:, :, 1] = np.clip((30 - gy * 13), 0, 255).astype(np.uint8)
    bg[:, :, 2] = np.clip((36 - gy * 15), 0, 255).astype(np.uint8)
    yy, xx = np.mgrid[0:size, 0:size].astype(np.float32)
    dist = np.hypot((xx - size * 0.5) / (size * 0.5), (yy - size * 0.52) / (size * 0.5))
    glow = np.clip(1.0 - dist * 0.95, 0.0, 1.0) ** 2 * 20.0
    color_buf = np.clip(bg.astype(np.float32) + glow[:, :, None], 0, 255).astype(np.uint8)

    # Soft ground contact shadow ellipse
    ground_y = size * 0.52 - (float(all_c[:, 1].min()) - mid_y) * scale
    sh_rx = max(6.0, min(size * 0.38, span_x * scale * 0.44))
    sh_ry = max(4.0, sh_rx * 0.24)
    if 0 < ground_y < size:
        ed = ((xx - size * 0.5) / sh_rx) ** 2 + ((yy - ground_y) / sh_ry) ** 2
        sh_a = np.clip(1.0 - ed, 0.0, 1.0) * 0.62
        color_buf = (color_buf.astype(np.float32) * (1.0 - sh_a[:, :, None]) + 8.0 * sh_a[:, :, None]).astype(np.uint8)

    zbuf = np.full((size, size), 1e9, dtype=np.float32)
    z0, z1, z2 = c0[:, 2], c1[:, 2], c2[:, 2]
    lit_u8 = (lit * 255.0).astype(np.uint8)

    for ti in range(len(x0)):
        if not valid[ti]:
            continue
        ax, ay, az = float(x0[ti]), float(y0[ti]), float(z0[ti])
        bx, by, bz = float(x1[ti]), float(y1[ti]), float(z1[ti])
        cx, cy, cz = float(x2[ti]), float(y2[ti]), float(z2[ti])
        denom = (by - cy) * (ax - cx) + (cx - bx) * (ay - cy)
        if abs(denom) < 0.25:
            continue
        ix0 = max(0, int(math.floor(min(ax, bx, cx))))
        ix1 = min(size - 1, int(math.ceil(max(ax, bx, cx))))
        iy0 = max(0, int(math.floor(min(ay, by, cy))))
        iy1 = min(size - 1, int(math.ceil(max(ay, by, cy))))
        if ix0 > ix1 or iy0 > iy1:
            continue
        inv_d = 1.0 / denom
        px = xx[iy0:iy1 + 1, ix0:ix1 + 1]
        py = yy[iy0:iy1 + 1, ix0:ix1 + 1]
        w0 = ((by - cy) * (px - cx) + (cx - bx) * (py - cy)) * inv_d
        w1 = ((cy - ay) * (px - cx) + (ax - cx) * (py - cy)) * inv_d
        w2 = 1.0 - w0 - w1
        inside = (w0 >= -1e-4) & (w1 >= -1e-4) & (w2 >= -1e-4)
        if not inside.any():
            continue
        zz = w0 * az + w1 * bz + w2 * cz
        sub_z = zbuf[iy0:iy1 + 1, ix0:ix1 + 1]
        hit = inside & (zz < sub_z)
        if hit.any():
            sub_z[hit] = zz[hit]
            color_buf[iy0:iy1 + 1, ix0:ix1 + 1][hit] = lit_u8[ti]

    img = Image.fromarray(color_buf, mode="RGB")
    os.makedirs(os.path.dirname(out_png), exist_ok=True)
    img.save(out_png, "PNG")
    return True


def build_all_thumbnails(repo_root, force=False):
    catalog = os.path.join(repo_root, "models", "props", "catalog.txt")
    thumbs_dir = os.path.join(repo_root, "models", "props", "thumbs")
    os.makedirs(thumbs_dir, exist_ok=True)
    if not os.path.isfile(catalog):
        print("[prop_import] catalog.txt not found", file=sys.stderr)
        return 0
    built = 0
    skipped = 0
    for line in open(catalog, "r", encoding="utf-8"):
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        cols = [c.strip() for c in line.split("|")]
        if len(cols) < 4:
            continue
        key, rel = cols[0], cols[3]
        out_png = os.path.join(thumbs_dir, f"{key}.png")
        if not force and os.path.isfile(out_png):
            skipped += 1
            continue
        gltf_path = os.path.join(repo_root, "models", rel)
        if not os.path.isfile(gltf_path):
            continue
        if render_gltf_thumbnail(gltf_path, out_png, size=192):
            built += 1
    print(f"[prop_import] Thumbnails ready: built {built}, kept {skipped} -> {thumbs_dir}")
    return built


# ---------------------------------------------------------------------------
# 3. Blender Headless Multi-Format Importer & Auto-Configurator
# ---------------------------------------------------------------------------

BLENDER_WORKER_CODE = r'''
import bpy, bmesh, os, sys, json, math
from mathutils import Vector
import numpy as np

argv = sys.argv[sys.argv.index("--") + 1:]
src_path, out_gltf, key = argv[0], argv[1], argv[2]
ext = os.path.splitext(src_path)[1].lower()

bpy.ops.wm.read_factory_settings(use_empty=True)

if ext in (".glb", ".gltf"):
    bpy.ops.import_scene.gltf(filepath=src_path)
elif ext == ".fbx":
    bpy.ops.import_scene.fbx(filepath=src_path)
elif ext == ".obj":
    bpy.ops.wm.obj_import(filepath=src_path)
elif ext == ".stl":
    bpy.ops.wm.stl_import(filepath=src_path)
elif ext == ".ply":
    bpy.ops.wm.ply_import(filepath=src_path)
elif ext == ".blend":
    with bpy.data.libraries.load(src_path, link=False) as (data_from, data_to):
        data_to.objects = list(data_from.objects)
    for o in data_to.objects:
        if o is not None:
            bpy.context.scene.collection.objects.link(o)
else:
    raise RuntimeError(f"Unsupported 3D model format: {ext}")

# Keep only mesh objects (convert curves if any, drop cameras/lights/armatures)
meshes = []
for obj in list(bpy.context.scene.collection.all_objects):
    if obj.type == 'MESH' and obj.data and len(obj.data.vertices) > 0:
        meshes.append(obj)
    elif obj.type in ('CAMERA', 'LIGHT', 'EMPTY', 'ARMATURE'):
        pass

if not meshes:
    raise RuntimeError("No mesh geometry found in imported 3D file.")

bpy.ops.object.select_all(action='DESELECT')
for m in meshes:
    m.select_set(True)
bpy.context.view_layer.objects.active = meshes[0]
# Apply modifiers & parent transforms cleanly
bpy.ops.object.parent_clear(type='CLEAR_KEEP_TRANSFORM')
bpy.ops.object.convert(target='MESH')
if len(meshes) > 1:
    bpy.ops.object.join()
obj = bpy.context.view_layer.objects.active
obj.name = key
bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)

# Inspect raw bounds (Blender Z-up)
cos = np.array([[v.co.x, v.co.y, v.co.z] for v in obj.data.vertices], dtype=np.float32)
bmin = cos.min(axis=0)
bmax = cos.max(axis=0)
ext_v = bmax - bmin
h_raw = float(ext_v[2])
span_raw = float(max(ext_v[0], ext_v[1], ext_v[2]))

# Smart scale normalization into Vectorpoint real-world metres
scale_f = 1.0
if span_raw > 95.0 or h_raw > 65.0:
    scale_f = 0.01
    if span_raw * scale_f > 95.0 or h_raw * scale_f > 65.0:
        scale_f = 0.001
elif span_raw < 0.14:
    scale_f = 1.4 / max(0.001, span_raw)

if abs(scale_f - 1.0) > 1e-4:
    for v in obj.data.vertices:
        v.co *= scale_f
    cos *= scale_f
    bmin = cos.min(axis=0)
    bmax = cos.max(axis=0)

# Center XY on origin and place bottom flush on Z = 0 (Y = 0 in glTF)
dx = -0.5 * float(bmin[0] + bmax[0])
dy = -0.5 * float(bmin[1] + bmax[1])
dz = -float(bmin[2])
for v in obj.data.vertices:
    v.co.x += dx
    v.co.y += dy
    v.co.z += dz
obj.data.update()

# Ensure triangulated mesh & clean UVs
bm = bmesh.new()
bm.from_mesh(obj.data)
bmesh.ops.triangulate(bm, faces=bm.faces)
bm.to_mesh(obj.data)
bm.free()

if not obj.data.uv_layers:
    uv_layer = obj.data.uv_layers.new(name="UVMap").data
    verts = obj.data.vertices
    for poly in obj.data.polygons:
        n = poly.normal
        ax, ay, az = abs(n.x), abs(n.y), abs(n.z)
        for li in poly.loop_indices:
            v = verts[obj.data.loops[li].vertex_index].co
            if az >= ax and az >= ay:
                uv_layer[li].uv = (v.x * 0.5, v.y * 0.5)
            elif ax >= ay:
                uv_layer[li].uv = (v.y * 0.5, v.z * 0.5)
            else:
                uv_layer[li].uv = (v.x * 0.5, v.z * 0.5)

# Check if any material has emission
has_emissive = False
if not obj.data.materials:
    mat = bpy.data.materials.new(name="Imported_Default")
    mat.use_nodes = True
    bsdf = mat.node_tree.nodes.get("Principled BSDF")
    if bsdf:
        bsdf.inputs["Base Color"].default_value = (0.68, 0.65, 0.60, 1.0)
        bsdf.inputs["Roughness"].default_value = 0.78
    obj.data.materials.append(mat)
else:
    for m in obj.data.materials:
        if m and m.use_nodes and m.node_tree:
            for nd in m.node_tree.nodes:
                if nd.type == 'BSDF_PRINCIPLED':
                    es = nd.inputs.get("Emission Strength")
                    if es and es.default_value > 0.5:
                        has_emissive = True

# Compute exact glTF Y-up bounds (x_vp = x_bl, y_vp = z_bl, z_vp = -y_bl)
vp_cos = np.array([[v.co.x, v.co.z, -v.co.y] for v in obj.data.vertices], dtype=np.float32)
vp_min = vp_cos.min(axis=0).tolist()
vp_max = vp_cos.max(axis=0).tolist()
tris = len(obj.data.polygons)

os.makedirs(os.path.dirname(out_gltf), exist_ok=True)
bpy.ops.object.select_all(action='DESELECT')
obj.select_set(True)
bpy.context.view_layer.objects.active = obj
bpy.ops.export_scene.gltf(
    filepath=out_gltf,
    export_format='GLTF_SEPARATE',
    export_texture_dir='tex',
    export_yup=True,
    export_apply=True,
    export_normals=True,
    export_texcoords=True,
    export_materials='EXPORT',
    use_selection=True,
)

meta_path = out_gltf + ".meta.json"
with open(meta_path, "w", encoding="utf-8") as f:
    json.dump({"bmin": vp_min, "bmax": vp_max, "tris": tris, "emissive": has_emissive, "scale": scale_f}, f)
print(f"[blender_import] OK tris={tris} scale={scale_f}")
'''


def import_3d_model(src_path, repo_root, explicit_name=None):
    src_path = os.path.abspath(src_path)
    if not os.path.isfile(src_path):
        raise FileNotFoundError(f"Model file not found: {src_path}")
    blender = find_blender()
    if not blender:
        raise RuntimeError("Blender not found. Install Blender to import custom 3D models.")

    stem = explicit_name or os.path.splitext(os.path.basename(src_path))[0].lower()
    key = re.sub(r"[^a-z0-9_]+", "_", stem).strip("_") or "custom_prop"
    out_dir = os.path.join(repo_root, "models", "props", "imported", key)
    out_gltf = os.path.join(out_dir, f"{key}.gltf")
    os.makedirs(out_dir, exist_ok=True)

    worker_py = os.path.join(out_dir, "_vp_import_worker.py")
    with open(worker_py, "w", encoding="utf-8") as f:
        f.write(BLENDER_WORKER_CODE)
    try:
        res = subprocess.run(
            [blender, "--background", "--python", worker_py, "--", src_path, out_gltf, key],
            capture_output=True,
            text=True,
            timeout=180,
        )
        if res.returncode != 0 or not os.path.isfile(out_gltf):
            raise RuntimeError(f"Blender import failed:\n{res.stdout}\n{res.stderr}")
    finally:
        if os.path.isfile(worker_py):
            os.remove(worker_py)

    meta_path = out_gltf + ".meta.json"
    with open(meta_path, "r", encoding="utf-8") as f:
        meta = json.load(f)
    os.remove(meta_path)

    bmin, bmax, tris, has_em = meta["bmin"], meta["bmax"], int(meta["tris"]), bool(meta["emissive"])
    label, category, collision, lamp_str = infer_metadata(key, bmin, bmax, has_em)

    # Render crisp 3D preview thumbnail
    thumb_png = os.path.join(repo_root, "models", "props", "thumbs", f"{key}.png")
    render_gltf_thumbnail(out_gltf, thumb_png, size=192)

    # Register / update catalog.txt
    catalog_path = os.path.join(repo_root, "models", "props", "catalog.txt")
    rel_gltf = f"props\\imported\\{key}\\{key}.gltf"
    entry = (
        f"{key} | {label} | {category} | {rel_gltf} | "
        f"{bmin[0]:.2f} {max(0.0, bmin[1]):.2f} {bmin[2]:.2f} {bmax[0]:.2f} {bmax[1]:.2f} {bmax[2]:.2f} | "
        f"{collision} | {lamp_str} | {tris}"
    )
    existing = open(catalog_path, "r", encoding="utf-8").read().splitlines() if os.path.isfile(catalog_path) else []
    kept = [ln for ln in existing if not (ln.strip() and not ln.strip().startswith("#") and ln.split("|")[0].strip() == key)]
    kept.append(entry)
    with open(catalog_path, "w", encoding="utf-8") as f:
        f.write("\n".join(kept) + "\n")

    print(f"RESULT_KEY={key}")
    print(f"RESULT_CATEGORY={category}")
    print(f"RESULT_LABEL={label}")
    print(f"[prop_import] Imported '{label}' -> category={category}, collision={collision}, tris={tris}")
    return key, category, label


def main():
    ap = argparse.ArgumentParser(description="Vectorpoint Smart 3D Model Importer & Thumbnail Renderer")
    ap.add_argument("model", nargs="?", help="Path to 3D model file (.glb/.gltf/.fbx/.obj/.blend/.stl/.ply)")
    ap.add_argument("--name", help="Optional override catalog key")
    ap.add_argument("--out-root", help="Vectorpoint workspace root")
    ap.add_argument("--thumbs", action="store_true", help="Generate 3D preview thumbnails for all catalog assets")
    ap.add_argument("--force", action="store_true", help="Rebuild existing thumbnails")
    args = ap.parse_args()
    root = args.out_root or find_repo_root()
    try:
        if args.thumbs:
            build_all_thumbnails(root, force=args.force)
        elif args.model:
            import_3d_model(args.model, root, explicit_name=args.name)
        else:
            ap.print_help()
            sys.exit(2)
    except Exception as e:
        print(f"[prop_import] ERROR: {e}", file=sys.stderr)
        sys.exit(1)


if __name__ == "__main__":
    main()
