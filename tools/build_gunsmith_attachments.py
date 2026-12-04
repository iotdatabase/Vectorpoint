"""
Precision Ultra-Realistic Gunsmith Attachment Builder for Vectorpoint (Blender 5.2 + PBR glTF 2.0).

Generates ALL 11 modular Gunsmith accessory models + shared 1024x1024 pure-NumPy PBR textures:
  Muzzle Slot (Origin = barrel thread shoulder, extends +Y forward):
    1. muzzle_comp.gltf   - Dual-Chamber CNC Compensator / Muzzle Brake
    2. muzzle_flash.gltf  - 3-Prong QD Tactical Flash Hider (SF3P / WarComp style)
    3. muzzle_supp.gltf   - Fluted Tactical QD Suppressor w/ Stitched Cordura Heat-Wrap
  Underbarrel Slot (Origin = Picatinny rail seat, extends -Z down or +X right):
    4. under_vgrip.gltf   - Contoured Vertical Tactical Foregrip w/ 1913 Clamp & Storage Cap
    5. under_afg.gltf     - Swept Ergonomic Angled Foregrip (AFG-2) w/ FDE Insert & Finger Shelf
    6. under_peq15.gltf   - L3 AN/PEQ-15 ATPIAL Tactical Laser / IR Illuminator (FDE + Dual Optics)
  Magazine Slot (Origin = mag floorplate mating seam, extends -Z down; 26x56mm reference footprint):
    7. mag_fast.gltf      - Magpul Ranger-Plate Rubberized Quick-Pull Baseplate & Finger Loop
    8. mag_ext.gltf       - CNC-Machined Extended Magazine Basepad Extension w/ Fluted Grip & Detent
  Optic / Magnifier Slot (Origin = bottom Picatinny rail clamp plane, extends +Z up):
    9. optic_reflex.gltf  - Trijicon RMR-Style Ruggedized Micro Reflex Sight w/ AR Glass
   10. optic_holo.gltf    - EOTech EXPS3-Style Dual-Shroud Tactical Holographic Sight w/ QD Lever
   11. optic_mag.gltf     - EOTech G33 2.5x Flip-To-Side Tactical Magnifier w/ STS Mount & Diopter Ring
"""
import json
import math
import os
import struct
import zlib
import bpy
import bmesh
import numpy as np
from mathutils import Matrix, Vector, Euler

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.dirname(SCRIPT_DIR)
ATT_DIR = os.path.join(REPO_ROOT, "models", "weapons", "attachments")
TEX_DIR = os.path.join(ATT_DIR, "textures")


# =============================================================================
# 1. Pure-NumPy 1024x1024 Shared Attachment PBR Texture Bank
# =============================================================================

def _save_png(path, arr_u8):
    h, w, c = arr_u8.shape
    color_type = 6 if c == 4 else 2
    raw = b"".join(b"\x00" + arr_u8[y].tobytes() for y in range(h))

    def chunk(tag, data):
        crc = zlib.crc32(tag + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", crc)

    ihdr = struct.pack(">IIBBBBB", w, h, 8, color_type, 0, 0, 0)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        f.write(chunk(b"IHDR", ihdr))
        f.write(chunk(b"IDAT", zlib.compress(raw, level=6)))
        f.write(chunk(b"IEND", b""))


def _noise_grid(h, w, cy, cx, seed):
    rng = np.random.default_rng(seed)
    gh = max(2, h // cy)
    gw = max(2, w // cx)
    g = rng.random((gh, gw), dtype=np.float32)
    y = np.linspace(0, gh, h, endpoint=False, dtype=np.float32)
    x = np.linspace(0, gw, w, endpoint=False, dtype=np.float32)
    y0 = np.floor(y).astype(np.int32) % gh
    x0 = np.floor(x).astype(np.int32) % gw
    y1 = (y0 + 1) % gh
    x1 = (x0 + 1) % gw
    fy = (y - np.floor(y))[:, None]
    fx = (x - np.floor(x))[None, :]
    fy = fy * fy * (3.0 - 2.0 * fy)
    fx = fx * fx * (3.0 - 2.0 * fx)
    v00 = g[y0[:, None], x0[None, :]]
    v10 = g[y0[:, None], x1[None, :]]
    v01 = g[y1[:, None], x0[None, :]]
    v11 = g[y1[:, None], x1[None, :]]
    return (v00 * (1.0 - fx) + v10 * fx) * (1.0 - fy) + (v01 * (1.0 - fx) + v11 * fx) * fy


def _height_to_normal(height, strength=1.4):
    gx = np.roll(height, -1, axis=1) - np.roll(height, 1, axis=1)
    gy = np.roll(height, -1, axis=0) - np.roll(height, 1, axis=0)
    nx = -gx * strength
    ny = gy * strength
    nz = np.ones_like(height)
    ln = np.sqrt(nx * nx + ny * ny + nz * nz) + 1e-8
    out = np.stack([(nx / ln) * 0.5 + 0.5, (ny / ln) * 0.5 + 0.5, (nz / ln) * 0.5 + 0.5], axis=-1)
    return np.clip(out * 255.0 + 0.5, 0, 255).astype(np.uint8)


def _save_pbr(prefix, alb_f, h, ao_f, rough_f, metal_f, nstr=1.4):
    _save_png(os.path.join(TEX_DIR, f"{prefix}_albedo.png"), np.clip(alb_f * 255.0 + 0.5, 0, 255).astype(np.uint8))
    _save_png(os.path.join(TEX_DIR, f"{prefix}_normal.png"), _height_to_normal(h, strength=nstr))
    orm = np.clip(np.stack([ao_f, rough_f, metal_f], axis=-1) * 255.0 + 0.5, 0, 255).astype(np.uint8)
    _save_png(os.path.join(TEX_DIR, f"{prefix}_orm.png"), orm)


def generate_attachment_textures():
    os.makedirs(TEX_DIR, exist_ok=True)
    S = 1024
    yy, xx = np.mgrid[0:S, 0:S].astype(np.float32)

    n4 = _noise_grid(S, S, 4, 4, 11)
    n16 = _noise_grid(S, S, 16, 16, 12)
    n64 = _noise_grid(S, S, 64, 64, 13)
    n_aniso = _noise_grid(S, S, 3, 48, 14)

    # 1. Type-III Hard-Coat Anodized Aerospace Aluminum (satin titanium-graphite catching studio rim highlights!)
    h_an = 0.45 * n_aniso + 0.35 * n4 + 0.20 * n16
    alb = np.clip(np.array([0.205, 0.216, 0.232], dtype=np.float32)[None, None, :] +
                  ((n64 - 0.5) * 0.032 + (n_aniso - 0.5) * 0.022)[:, :, None], 0.06, 0.90)
    _save_pbr("anodized_black", alb, h_an, np.clip(0.95 - 0.05 * np.abs(n16 - 0.5), 0.84, 1.0),
              np.clip(0.27 + (n16 - 0.5) * 0.07, 0.14, 0.50), np.full((S, S), 0.80, dtype=np.float32), nstr=0.55)

    # 2. Machined QPQ Nitride / Bead-Blasted Tactical Steel (muzzle brakes, QD mounts, bolts)
    h_st = 0.55 * n_aniso + 0.30 * _noise_grid(S, S, 3, 3, 21) + 0.15 * n16
    alb = np.clip(np.array([0.29, 0.305, 0.325], dtype=np.float32)[None, None, :] +
                  ((n64 - 0.5) * 0.04 + (n_aniso - 0.5) * 0.03)[:, :, None], 0.08, 0.92)
    _save_pbr("machined_steel", alb, h_st, np.clip(0.95 - 0.05 * np.abs(n16 - 0.5), 0.84, 1.0),
              np.clip(0.24 + (n16 - 0.5) * 0.07, 0.12, 0.48), np.full((S, S), 0.88, dtype=np.float32), nstr=0.55)

    # 3. Authentic L3 / Magpul Flat Dark Earth (FDE H-265 Cerakote)
    h_fde = 0.50 * _noise_grid(S, S, 4, 4, 31) + 0.35 * n16 + 0.15 * n64
    alb = np.clip(np.array([0.52, 0.445, 0.335], dtype=np.float32)[None, None, :] +
                  ((n64 - 0.5) * 0.035 + (h_fde - 0.5) * 0.020)[:, :, None], 0.08, 0.92)
    _save_pbr("fde_cerakote", alb, h_fde, np.clip(0.95 - 0.05 * (1.0 - h_fde), 0.80, 1.0),
              np.clip(0.44 + (n16 - 0.5) * 0.08, 0.28, 0.68), np.full((S, S), 0.18, dtype=np.float32), nstr=0.70)

    # 4. Stippled Glass-Filled Nylon Polymer (foregrips, AFG, extended mag body)
    gx = np.abs(((xx / 6.5) % 1.0) - 0.5) * 2.0
    gy = np.abs(((yy / 6.5) % 1.0) - 0.5) * 2.0
    pyr = np.maximum(0.0, 1.0 - np.maximum(gx, gy) * 1.15)
    h_pol = 0.60 * pyr + 0.25 * n4 + 0.15 * n16
    alb = np.clip(np.array([0.155, 0.162, 0.174], dtype=np.float32)[None, None, :] * (0.90 + 0.18 * h_pol[:, :, None]), 0.05, 0.85)
    _save_pbr("polymer_stipple", alb, h_pol, np.clip(0.78 + 0.22 * h_pol, 0.62, 1.0),
              np.clip(0.66 - 0.06 * h_pol, 0.45, 0.84), np.full((S, S), 0.04, dtype=np.float32), nstr=1.65)

    # 5. 1000D Ballistic Cordura Tactical Weave (Suppressor heat-wrap cover in Coyote/Dark Earth)
    wx = np.sin(xx * (2.0 * math.pi / 7.0)) * 0.5 + 0.5
    wy = np.sin(yy * (2.0 * math.pi / 7.0)) * 0.5 + 0.5
    checker = (((xx // 7.0).astype(np.int32) + (yy // 7.0).astype(np.int32)) % 2).astype(np.float32)
    weave = checker * wx + (1.0 - checker) * wy
    h_cor = 0.70 * weave + 0.20 * n16 + 0.10 * n64
    alb = np.clip(np.array([0.32, 0.275, 0.215], dtype=np.float32)[None, None, :] * (0.84 + 0.28 * h_cor[:, :, None]), 0.05, 0.85)
    _save_pbr("cordura_wrap", alb, h_cor, np.clip(0.76 + 0.24 * weave, 0.62, 1.0),
              np.clip(0.84 - 0.08 * weave, 0.65, 0.95), np.full((S, S), 0.02, dtype=np.float32), nstr=3.2)

    # 6. Matte Textured Santoprene Tactical Rubber Armor (G33 Magnifier jacket, Ranger loop, PEQ caps)
    h_rub = 0.60 * _noise_grid(S, S, 3, 3, 61) + 0.25 * n16 + 0.15 * n64
    alb = np.clip(np.array([0.085, 0.089, 0.096], dtype=np.float32)[None, None, :] * (0.90 + 0.18 * h_rub[:, :, None]), 0.03, 0.80)
    _save_pbr("rubber_armor", alb, h_rub, np.clip(0.84 + 0.16 * h_rub, 0.68, 1.0),
              np.clip(0.78 - 0.06 * h_rub, 0.58, 0.92), np.full((S, S), 0.02, dtype=np.float32), nstr=2.2)

    # 7. Precision Diamond-Knurled Metal (QD collars, diopter rings, battery caps, PEQ mode dial!)
    u = (xx + yy) / 14.0
    v = (xx - yy) / 14.0
    du = np.abs((u % 1.0) - 0.5) * 2.0
    dv = np.abs((v % 1.0) - 0.5) * 2.0
    knurl = np.maximum(0.0, 1.0 - (du + dv) * 0.68)
    h_kn = 0.82 * knurl + 0.18 * n4
    alb = np.clip(np.array([0.19, 0.20, 0.215], dtype=np.float32)[None, None, :] * (0.72 + 0.44 * knurl[:, :, None]), 0.04, 0.92)
    _save_pbr("knurled_metal", alb, h_kn, np.clip(0.58 + 0.42 * knurl, 0.45, 1.0),
              np.clip(0.36 - 0.12 * knurl, 0.16, 0.62), np.full((S, S), 0.86, dtype=np.float32), nstr=4.2)

    # 8. Satin Titanium-Bronze / Burnt Bronze Hardware Accent (weld rings, detent pins, mag basepad)
    h_br = 0.60 * n_aniso + 0.40 * n16
    alb = np.clip(np.array([0.52, 0.41, 0.28], dtype=np.float32)[None, None, :] +
                  ((n_aniso - 0.5) * 0.04)[:, :, None], 0.08, 0.95)
    _save_pbr("bronze_accent", alb, h_br, np.full((S, S), 0.95, dtype=np.float32),
              np.clip(0.25 + (n16 - 0.5) * 0.07, 0.14, 0.45), np.full((S, S), 0.90, dtype=np.float32), nstr=1.1)

    # 9. Multi-Coated Sapphire/Emerald Anti-Reflective Optical Lens Glass
    S2 = 256
    rad = np.sqrt(((np.linspace(-1, 1, S2)[None, :])**2 + (np.linspace(-1, 1, S2)[:, None])**2))
    lens_col = np.stack([
        np.clip(0.06 + 0.10 * rad, 0.02, 0.35),
        np.clip(0.22 + 0.16 * (1.0 - np.clip(rad, 0, 1)), 0.08, 0.50),
        np.clip(0.36 + 0.22 * (1.0 - np.clip(rad, 0, 1)), 0.15, 0.72),
    ], axis=-1).astype(np.float32)
    _save_pbr("optic_lens", lens_col, np.full((S2, S2), 0.5, dtype=np.float32),
              np.full((S2, S2), 1.0, dtype=np.float32),
              np.full((S2, S2), 0.08, dtype=np.float32),
              np.full((S2, S2), 0.12, dtype=np.float32), nstr=0.2)

    # 10. Vibrant Emerald Laser Diode Crystal (PEQ-15 visible emitter)
    em_col = np.full((S2, S2, 3), np.array([0.16, 0.96, 0.40], dtype=np.float32))
    _save_pbr("laser_emerald", em_col, np.full((S2, S2), 0.5, dtype=np.float32),
              np.full((S2, S2), 1.0, dtype=np.float32),
              np.full((S2, S2), 0.10, dtype=np.float32),
              np.full((S2, S2), 0.15, dtype=np.float32), nstr=0.2)

    print("  Generated 10 shared 1024px PBR attachment texture sets in models/weapons/attachments/textures/.")


# =============================================================================
# 2. Hard-Surface Precision BMesh & Manifold Boolean Helpers
# =============================================================================

def bm_box(center, size, rot=(0, 0, 0), bevel=0.0, segs=3):
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=1.0)
    bmesh.ops.scale(bm, vec=Vector(size), verts=bm.verts[:])
    if bevel > 0.0:
        bmesh.ops.bevel(bm, geom=bm.edges[:], offset=bevel, segments=segs, affect="EDGES", clamp_overlap=True)
        bmesh.ops.remove_doubles(bm, verts=bm.verts[:], dist=1e-6)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces[:])
    m = Matrix.Translation(center) @ Euler(rot, "XYZ").to_matrix().to_4x4()
    bmesh.ops.transform(bm, matrix=m, verts=bm.verts[:])
    return bm


def bm_cyl(p0, p1, r0, r1=None, segs=36, cap=True):
    if r1 is None:
        r1 = r0
    v0, v1 = Vector(p0), Vector(p1)
    d = v1 - v0
    bm = bmesh.new()
    bmesh.ops.create_cone(bm, cap_ends=cap, segments=segs, radius1=r0, radius2=r1, depth=max(d.length, 1e-5))
    q = Vector((0, 0, 1)).rotation_difference(d.normalized())
    bmesh.ops.transform(bm, matrix=Matrix.Translation((v0 + v1) * 0.5) @ q.to_matrix().to_4x4(), verts=bm.verts[:])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces[:])
    return bm


def bm_tube_y(cx, cz, y0, y1, r_out, r_in, segs=44):
    bm = bmesh.new()
    v_o0, v_o1, v_i0, v_i1 = [], [], [], []
    for i in range(segs):
        a = 2.0 * math.pi * i / segs
        ca, sa = math.cos(a), math.sin(a)
        v_o0.append(bm.verts.new((cx + r_out * ca, y0, cz + r_out * sa)))
        v_o1.append(bm.verts.new((cx + r_out * ca, y1, cz + r_out * sa)))
        v_i0.append(bm.verts.new((cx + r_in * ca, y0, cz + r_in * sa)))
        v_i1.append(bm.verts.new((cx + r_in * ca, y1, cz + r_in * sa)))
    for i in range(segs):
        j = (i + 1) % segs
        bm.faces.new((v_o0[i], v_o0[j], v_o1[j], v_o1[i]))
        bm.faces.new((v_i0[j], v_i0[i], v_i1[i], v_i1[j]))
        bm.faces.new((v_i0[i], v_i0[j], v_o0[j], v_o0[i]))
        bm.faces.new((v_o1[i], v_o1[j], v_i1[j], v_i1[i]))
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces[:])
    return bm


def bm_extrude_profile_x(pts_yz, x0, x1, bevel=0.0, segs=3):
    bm = bmesh.new()
    v0 = [bm.verts.new((x0, y, z)) for (y, z) in pts_yz]
    v1 = [bm.verts.new((x1, y, z)) for (y, z) in pts_yz]
    n = len(pts_yz)
    bm.faces.new(v0[::-1])
    bm.faces.new(v1)
    for i in range(n):
        j = (i + 1) % n
        bm.faces.new((v0[i], v0[j], v1[j], v1[i]))
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces[:])
    if bevel > 0.0:
        bmesh.ops.bevel(bm, geom=bm.edges[:], offset=bevel, segments=segs, affect="EDGES", clamp_overlap=True)
        bmesh.ops.remove_doubles(bm, verts=bm.verts[:], dist=1e-6)
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces[:])
    return bm


def bm_extrude_profile_y(pts_xz, y0, y1, bevel=0.0, segs=3):
    bm = bmesh.new()
    v0 = [bm.verts.new((x, y0, z)) for (x, z) in pts_xz]
    v1 = [bm.verts.new((x, y1, z)) for (x, z) in pts_xz]
    n = len(pts_xz)
    bm.faces.new(v0)
    bm.faces.new(v1[::-1])
    for i in range(n):
        j = (i + 1) % n
        bm.faces.new((v0[i], v1[i], v1[j], v0[j]))
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces[:])
    if bevel > 0.0:
        bmesh.ops.bevel(bm, geom=bm.edges[:], offset=bevel, segments=segs, affect="EDGES", clamp_overlap=True)
        bmesh.ops.remove_doubles(bm, verts=bm.verts[:], dist=1e-6)
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces[:])
    return bm


def bm_loft_rings(rings, cap_start=True, cap_end=True):
    bm = bmesh.new()
    m = len(rings[0])
    vrings = [[bm.verts.new(p) for p in r] for r in rings]
    for k in range(len(vrings) - 1):
        r0, r1 = vrings[k], vrings[k + 1]
        for i in range(m):
            j = (i + 1) % m
            bm.faces.new((r0[i], r0[j], r1[j], r1[i]))
    if cap_start:
        bm.faces.new(vrings[0][::-1])
    if cap_end:
        bm.faces.new(vrings[-1])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces[:])
    return bm


def rounded_rect_ring_xy(cx, cy, z, rx, ry, corner=0.004, segs_corner=5):
    pts = []
    cr = min(corner, rx * 0.45, ry * 0.45)
    corners = [
        (rx - cr, ry - cr, 0.0),
        (-(rx - cr), ry - cr, math.pi * 0.5),
        (-(rx - cr), -(ry - cr), math.pi),
        (rx - cr, -(ry - cr), math.pi * 1.5),
    ]
    for ox, oy, a0 in corners:
        for s in range(segs_corner):
            a = a0 + (math.pi * 0.5) * (s / segs_corner)
            pts.append((cx + ox + cr * math.cos(a), cy + oy + cr * math.sin(a), z))
    return pts


def picatinny_clamp_bms(y0, y1, z_rail=0.0, upside_down=False, side_x=None):
    """Generates a precision MIL-STD-1913 Picatinny clamp housing with angled dovetail jaws & cross-bolts."""
    s = -1.0 if upside_down else 1.0  # +1 for top-rail optic (extends +Z), -1 for underbarrel grip (extends -Z)
    yc = 0.5 * (y0 + y1)
    ylen = max(0.020, y1 - y0)
    bms = []
    # Main clamp saddle block hugging standard 21.2mm rail width (half-width 10.6mm -> jaws 13.8mm)
    clamp_prof = [
        (-0.0138, z_rail + s * 0.0010),
        (-0.0104, z_rail - s * 0.0022),
        (-0.0136, z_rail - s * 0.0056),
        (-0.0144, z_rail + s * 0.0045),
        (-0.0120, z_rail + s * 0.0085),
        (0.0120, z_rail + s * 0.0085),
        (0.0144, z_rail + s * 0.0045),
        (0.0136, z_rail - s * 0.0056),
        (0.0104, z_rail - s * 0.0022),
        (0.0138, z_rail + s * 0.0010),
        (0.0102, z_rail + s * 0.0030),
        (-0.0102, z_rail + s * 0.0030),
    ]
    # Simpler watertight two-jaw + central saddle construction (zero self-intersection!)
    bms.append(bm_box((0.0, yc, z_rail + s * 0.0048), (0.0268, ylen, 0.0088), bevel=0.0009, segs=2))
    # Left & right dovetail clamping jaws gripping the Picatinny bevel
    for sx in (-1.0, 1.0):
        bms.append(bm_box((sx * 0.0124, yc, z_rail - s * 0.0014), (0.0044, ylen * 0.96, 0.0072),
                          rot=(0.0, sx * s * 0.22, 0.0), bevel=0.0007, segs=2))
    # Precision hex cross-bolt(s) + knurled locking nut on left side
    n_bolts = 2 if ylen >= 0.060 else 1
    for i in range(n_bolts):
        by = yc if n_bolts == 1 else (y0 + ylen * (0.26 + 0.48 * i))
        bms.append(bm_cyl((-0.0168, by, z_rail + s * 0.0018), (0.0158, by, z_rail + s * 0.0018), 0.0032, segs=18))
        bms.append(bm_cyl((-0.0162, by, z_rail + s * 0.0018), (-0.0196, by, z_rail + s * 0.0018), 0.0052, segs=6))
    return bms


ATT_MAT_DEFS = {
    "att_anodized": {"albedo": "anodized_black_albedo.png", "normal": "anodized_black_normal.png", "orm": "anodized_black_orm.png", "rough": 0.30, "metal": 0.82, "finish": True, "ref": 0.16, "alpha": 1.0},
    "att_steel":    {"albedo": "machined_steel_albedo.png", "normal": "machined_steel_normal.png", "orm": "machined_steel_orm.png", "rough": 0.26, "metal": 0.88, "finish": False, "ref": 0.25, "alpha": 1.0},
    "att_fde":      {"albedo": "fde_cerakote_albedo.png",   "normal": "fde_cerakote_normal.png",   "orm": "fde_cerakote_orm.png",   "rough": 0.46, "metal": 0.18, "finish": True, "ref": 0.44, "alpha": 1.0},
    "att_polymer":  {"albedo": "polymer_stipple_albedo.png","normal": "polymer_stipple_normal.png","orm": "polymer_stipple_orm.png","rough": 0.70, "metal": 0.03, "finish": True, "ref": 0.12, "alpha": 1.0},
    "att_cordura":  {"albedo": "cordura_wrap_albedo.png",   "normal": "cordura_wrap_normal.png",   "orm": "cordura_wrap_orm.png",   "rough": 0.82, "metal": 0.02, "finish": False, "ref": 0.28, "alpha": 1.0},
    "att_rubber":   {"albedo": "rubber_armor_albedo.png",   "normal": "rubber_armor_normal.png",   "orm": "rubber_armor_orm.png",   "rough": 0.78, "metal": 0.02, "finish": False, "ref": 0.09, "alpha": 1.0},
    "att_knurled":  {"albedo": "knurled_metal_albedo.png",  "normal": "knurled_metal_normal.png",  "orm": "knurled_metal_orm.png",  "rough": 0.32, "metal": 0.86, "finish": False, "ref": 0.20, "alpha": 1.0},
    "att_bronze":   {"albedo": "bronze_accent_albedo.png",  "normal": "bronze_accent_normal.png",  "orm": "bronze_accent_orm.png",  "rough": 0.25, "metal": 0.90, "finish": False, "ref": 0.42, "alpha": 1.0},
    "att_laser":    {"albedo": "laser_emerald_albedo.png",  "normal": "laser_emerald_normal.png",  "orm": "laser_emerald_orm.png",  "rough": 0.10, "metal": 0.15, "finish": False, "ref": 0.70, "alpha": 1.0},
    "att_lens_front": {"albedo": "optic_lens_albedo.png",   "normal": "optic_lens_normal.png",     "orm": "optic_lens_orm.png",     "rough": 0.08, "metal": 0.12, "finish": False, "ref": 0.30, "alpha": 0.38},
    "att_lens_rear":  {"albedo": "optic_lens_albedo.png",   "normal": "optic_lens_normal.png",     "orm": "optic_lens_orm.png",     "rough": 0.08, "metal": 0.12, "finish": False, "ref": 0.30, "alpha": 0.38},
}


class AttBuilder:
    def __init__(self):
        bpy.ops.wm.read_factory_settings(use_empty=True)
        self.records = []

    def add(self, name, mat, bm, smooth=False, uv_scale=12.0):
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces[:])
        for f in bm.faces:
            f.smooth = smooth
        me = bpy.data.meshes.new(name)
        bm.to_mesh(me)
        bm.free()
        obj = bpy.data.objects.new(name, me)
        bpy.context.scene.collection.objects.link(obj)
        self.records.append({"obj": obj, "mat": mat, "uv_scale": uv_scale})
        return obj

    def add_group(self, name, mat, bms, smooth=False, uv_scale=12.0):
        comb = bmesh.new()
        for src in bms:
            tmp = bpy.data.meshes.new("_g")
            src.to_mesh(tmp)
            src.free()
            comb.from_mesh(tmp)
            bpy.data.meshes.remove(tmp)
        return self.add(name, mat, comb, smooth=smooth, uv_scale=uv_scale)

    def boolean_cut(self, target_obj, cutter_bms):
        ok = 0
        for cbm in cutter_bms:
            bmesh.ops.recalc_face_normals(cbm, faces=cbm.faces[:])
            cme = bpy.data.meshes.new("_cut")
            cbm.to_mesh(cme)
            cbm.free()
            cobj = bpy.data.objects.new("_cut", cme)
            bpy.context.scene.collection.objects.link(cobj)
            for solver in ("MANIFOLD", "FLOAT", "EXACT"):
                mod = target_obj.modifiers.new("Cut", "BOOLEAN")
                mod.operation = "DIFFERENCE"
                mod.object = cobj
                try:
                    mod.solver = solver
                except Exception:
                    target_obj.modifiers.clear()
                    continue
                deps = bpy.context.evaluated_depsgraph_get()
                ev = target_obj.evaluated_get(deps)
                new_me = bpy.data.meshes.new_from_object(ev)
                target_obj.modifiers.clear()
                if len(new_me.polygons) > 0:
                    old = target_obj.data
                    target_obj.data = new_me
                    bpy.data.meshes.remove(old)
                    ok += 1
                    break
                bpy.data.meshes.remove(new_me)
            bpy.data.objects.remove(cobj, do_unlink=True)
            bpy.data.meshes.remove(cme)
        return ok

    def export(self, slug):
        out_gltf = os.path.join(ATT_DIR, f"{slug}.gltf")
        out_bin = os.path.join(ATT_DIR, f"{slug}.bin")
        buf = bytearray()
        buffer_views, accessors, images, textures, materials, primitives = [], [], [], [], [], []
        img_cache, mat_idx_map = {}, {}

        def add_view(raw, target=None):
            while len(buf) % 4 != 0:
                buf.append(0)
            off = len(buf)
            buf.extend(raw)
            bv = {"buffer": 0, "byteOffset": off, "byteLength": len(raw)}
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

        def add_tex(fname):
            uri = "textures/" + fname
            if uri not in img_cache:
                idx = len(images)
                images.append({"uri": uri})
                textures.append({"source": idx})
                img_cache[uri] = idx
            return img_cache[uri]

        buckets = {}
        for rec in self.records:
            buckets.setdefault(rec["mat"], []).append(rec)

        for mname in sorted(buckets.keys()):
            md = ATT_MAT_DEFS[mname]
            ai = add_tex(md["albedo"])
            ni = add_tex(md["normal"])
            oi = add_tex(md["orm"])
            pbr = {
                "baseColorFactor": [1.0, 1.0, 1.0, md["alpha"]],
                "metallicFactor": md["metal"],
                "roughnessFactor": md["rough"],
                "baseColorTexture": {"index": ai},
                "metallicRoughnessTexture": {"index": oi},
            }
            gmat = {
                "name": mname,
                "pbrMetallicRoughness": pbr,
                "normalTexture": {"index": ni},
                "occlusionTexture": {"index": oi},
                "extras": {"finish": md["finish"], "finishRef": md["ref"], "finishRefPaint": md["ref"]},
            }
            if md["alpha"] < 0.99:
                gmat["alphaMode"] = "BLEND"
            mat_idx_map[mname] = len(materials)
            materials.append(gmat)

        total_v, total_t = 0, 0
        for mname, rec_list in buckets.items():
            pos_list, nrm_list, uv_list, idx_list = [], [], [], []
            vert_map = {}
            for rec in rec_list:
                bm = bmesh.new()
                bm.from_mesh(rec["obj"].data)
                bmesh.ops.triangulate(bm, faces=bm.faces[:])
                tme = bpy.data.meshes.new("_exp")
                bm.to_mesh(tme)
                bm.free()
                sc = rec["uv_scale"]
                for poly in tme.polygons:
                    if len(poly.loop_indices) != 3:
                        continue
                    fn = poly.normal
                    tri = []
                    for li in poly.loop_indices:
                        vi = tme.loops[li].vertex_index
                        vp = tme.vertices[vi].co
                        vn = tme.vertices[vi].normal if poly.use_smooth else fn
                        gp = (-float(vp[0]), float(vp[2]), float(vp[1]))
                        gn = (-float(vn[0]), float(vn[2]), float(vn[1]))
                        gln = math.sqrt(gn[0]*gn[0] + gn[1]*gn[1] + gn[2]*gn[2])
                        gn = (gn[0]/gln, gn[1]/gln, gn[2]/gln) if gln > 1e-6 else (0.0, 1.0, 0.0)
                        ax, ay, az = abs(vn[0]), abs(vn[1]), abs(vn[2])
                        if ax >= ay and ax >= az:
                            u, v = vp[1] * sc + 0.5, vp[2] * sc + 0.5
                        elif ay >= ax and ay >= az:
                            u, v = vp[0] * sc + 0.5, vp[2] * sc + 0.5
                        else:
                            u, v = vp[0] * sc + 0.5, vp[1] * sc + 0.5
                        uv = (u, 1.0 - v)
                        key = (round(gp[0], 5), round(gp[1], 5), round(gp[2], 5),
                               round(gn[0], 3), round(gn[1], 3), round(gn[2], 3),
                               round(uv[0], 4), round(uv[1], 4))
                        oi = vert_map.get(key)
                        if oi is None:
                            oi = len(pos_list)
                            vert_map[key] = oi
                            pos_list.append(gp)
                            nrm_list.append(gn)
                            uv_list.append(uv)
                        tri.append(oi)
                    idx_list.extend(tri)
                bpy.data.meshes.remove(tme)
            if not idx_list:
                continue
            p_arr = np.array(pos_list, dtype=np.float32)
            n_arr = np.array(nrm_list, dtype=np.float32)
            u_arr = np.array(uv_list, dtype=np.float32)
            i_arr = np.array(idx_list, dtype=np.uint32)
            attrs = {
                "POSITION": add_acc(add_view(p_arr.tobytes(), 34962), 5126, len(p_arr), "VEC3", p_arr.min(axis=0), p_arr.max(axis=0)),
                "NORMAL": add_acc(add_view(n_arr.tobytes(), 34962), 5126, len(n_arr), "VEC3"),
                "TEXCOORD_0": add_acc(add_view(u_arr.tobytes(), 34962), 5126, len(u_arr), "VEC2"),
            }
            primitives.append({
                "attributes": attrs,
                "indices": add_acc(add_view(i_arr.tobytes(), 34963), 5125, len(i_arr), "SCALAR"),
                "material": mat_idx_map[mname],
                "mode": 4,
            })
            total_v += len(p_arr)
            total_t += len(i_arr) // 3

        gltf = {
            "asset": {"version": "2.0", "generator": f"Vectorpoint Blender 5.2 Gunsmith Attachment ({slug})"},
            "scene": 0,
            "scenes": [{"name": slug, "nodes": [0]}],
            "nodes": [{"name": slug, "mesh": 0}],
            "meshes": [{"name": slug, "primitives": primitives}],
            "materials": materials,
            "textures": textures,
            "images": images,
            "accessors": accessors,
            "bufferViews": buffer_views,
            "buffers": [{"uri": os.path.basename(out_bin), "byteLength": len(buf)}],
        }
        with open(out_bin, "wb") as f:
            f.write(buf)
        with open(out_gltf, "w", encoding="utf-8") as f:
            json.dump(gltf, f, indent=1)
        print(f"  [{slug:14s}] {total_v:5d} verts, {total_t:5d} tris, {len(materials)} mats, {len(buf)/1024:5.1f} KB")
        return total_t


# =============================================================================
# 3. ALL 11 PRECISION ULTRA-REALISTIC GUNSMITH ACCESSORIES
# =============================================================================

def build_muzzle_comp():
    """1. Dual-Chamber CNC Compensator / Muzzle Brake (SureFire ProComp / VG6 Gamma style)."""
    ab = AttBuilder()
    # Rear crush-washer + wrench-flat locking collar (slightly overlaps barrel tip -5mm..+10mm)
    ab.add_group("Comp_Collar", "att_steel", [
        bm_tube_y(0.0, 0.0, -0.005, 0.001, 0.0112, 0.0062, segs=36),
        bm_tube_y(0.0, 0.0, 0.000, 0.011, 0.0124, 0.0062, segs=36),
        # Stepped bronze crush washer detail ring
    ], smooth=True, uv_scale=16.0)
    ab.add("Comp_CrushWasher", "att_bronze", bm_tube_y(0.0, 0.0, -0.004, 0.0015, 0.0116, 0.0072, segs=36), smooth=True, uv_scale=20.0)

    # Octagonal/slab-sided CNC billet compensator body (+8mm..+62mm)
    prof = [
        (-0.0124, -0.0072), (-0.0080, -0.0112), (0.0080, -0.0112), (0.0124, -0.0072),
        (0.0124, 0.0072), (0.0080, 0.0112), (-0.0080, 0.0112), (-0.0124, 0.0072),
    ]
    body_obj = ab.add("Comp_Body", "att_anodized", bm_extrude_profile_y(prof, 0.009, 0.062, bevel=0.0012, segs=3), smooth=False, uv_scale=14.0)
    cuts = [
        # Central axial bore channel + recessed crown step
        bm_cyl((0.0, 0.004, 0.0), (0.0, 0.068, 0.0), 0.0056, segs=32),
        bm_cyl((0.0, 0.056, 0.0), (0.0, 0.068, 0.0), 0.0082, segs=32),
        # Dual wide angled side baffle chambers cut CLEANLY through!
        bm_box((0.0, 0.024, 0.0), (0.032, 0.0115, 0.0135), rot=(0.0, 0.0, 0.16), bevel=0.0012, segs=2),
        bm_box((0.0, 0.043, 0.0), (0.032, 0.0115, 0.0135), rot=(0.0, 0.0, 0.16), bevel=0.0012, segs=2),
        # 3 top anti-muzzle-rise circular gas compensation vents!
        bm_cyl((0.0, 0.019, 0.002), (0.0, 0.019, 0.016), 0.0028, segs=20),
        bm_cyl((0.0, 0.033, 0.002), (0.0, 0.033, 0.016), 0.0028, segs=20),
        bm_cyl((0.0, 0.048, 0.002), (0.0, 0.048, 0.016), 0.0028, segs=20),
        # Wrench flats near rear shoulder
        bm_box((-0.0124, 0.0125, 0.0), (0.0024, 0.0068, 0.016)),
        bm_box((0.0124, 0.0125, 0.0), (0.0024, 0.0068, 0.016)),
    ]
    ab.boolean_cut(body_obj, cuts)
    # Dark inner baffle throat liner so ports have realistic deep shadow depth
    ab.add("Comp_BoreLiner", "att_rubber", bm_tube_y(0.0, 0.0, 0.002, 0.017, 0.0055, 0.0046, segs=24), smooth=True)
    return ab.export("muzzle_comp")


def build_muzzle_flash():
    """2. 3-Prong QD Tactical Flash Hider (SureFire SF3P / WarComp style)."""
    ab = AttBuilder()
    # Stepped QD suppressor-mount rear collar with 3 circumferential labyrinth gas-seal grooves
    collar_rings = []
    segs = 40
    profile_y_r = [
        (-0.005, 0.0108), (0.000, 0.0114), (0.005, 0.0114),
        (0.0055, 0.0102), (0.0075, 0.0102), (0.008, 0.0116),
        (0.011, 0.0116), (0.0115, 0.0102), (0.0135, 0.0102),
        (0.014, 0.0116), (0.017, 0.0116), (0.0175, 0.0102),
        (0.0195, 0.0102), (0.020, 0.0114), (0.025, 0.0112),
    ]
    for y, r in profile_y_r:
        collar_rings.append([(r * math.cos(2*math.pi*i/segs), y, r * math.sin(2*math.pi*i/segs)) for i in range(segs)])
    col_obj = ab.add("FH_LabyrinthCollar", "att_steel", bm_loft_rings(collar_rings, cap_start=True, cap_end=True), smooth=True, uv_scale=16.0)
    # Bore out center blast chamber + twin wrench flats
    ab.boolean_cut(col_obj, [
        bm_cyl((0.0, -0.008, 0.0), (0.0, 0.028, 0.0), 0.0065, segs=28),
        bm_box((-0.0112, 0.0025, 0.0), (0.0024, 0.006, 0.018)),
        bm_box((0.0112, 0.0025, 0.0), (0.0024, 0.006, 0.018)),
    ])
    # Bottom indexing alignment pin (classic SureFire QD suppressor mount detail!)
    ab.add("FH_IndexPin", "att_bronze", bm_cyl((0.0, 0.009, -0.0105), (0.0, 0.009, -0.0132), 0.0018, segs=14), smooth=True)

    # 3 Precision CNC-Tapered Open Tines arranged at 120 degrees (+22mm..+64mm)
    tine_bms = []
    for k in range(3):
        ang = k * (2.0 * math.pi / 3.0) + math.pi * 0.5
        # Loft each tine with true curved outer arc, chamfered inner flash-breaking V-edges, and slight forward taper!
        rings = []
        for y, r_in, r_out, half_arc in [
            (0.021, 0.0060, 0.0112, 0.44),
            (0.032, 0.0062, 0.0110, 0.38),
            (0.052, 0.0064, 0.0106, 0.34),
            (0.0635, 0.0066, 0.0096, 0.28),
            (0.0650, 0.0070, 0.0086, 0.22),
        ]:
            ring = []
            for s in range(5):
                a = ang - half_arc + (2.0 * half_arc) * (s / 4.0)
                ring.append((r_out * math.cos(a), y, r_out * math.sin(a)))
            for s in range(4, -1, -1):
                a = ang - half_arc * 0.78 + (1.56 * half_arc) * (s / 4.0)
                ring.append((r_in * math.cos(a), y, r_in * math.sin(a)))
            rings.append(ring)
        tine_bms.append(bm_loft_rings(rings, cap_start=True, cap_end=True))
    ab.add_group("FH_ThreeProngs", "att_anodized", tine_bms, smooth=False, uv_scale=16.0)
    return ab.export("muzzle_flash")


def build_muzzle_supp():
    """3. Fluted Tactical QD Suppressor with Ratcheting Collar & Stitched Cordura Heat-Wrap."""
    ab = AttBuilder()
    R = 0.0188  # 37.6mm authentic SOCOM RC2 outer diameter
    # A. Rear QD Ratcheting Locking Collar (-6mm..+22mm)
    ab.add_group("Supp_QDCollar", "att_knurled", [
        bm_tube_y(0.0, 0.0, -0.005, 0.016, R * 1.12, 0.009, segs=44),
        bm_tube_y(0.0, 0.0, 0.015, 0.022, R * 1.06, 0.009, segs=44),
    ], smooth=True, uv_scale=18.0)
    # QD cam-latch release tab & titanium weld rings
    ab.add_group("Supp_QDLatch", "att_steel", [
        bm_box((R * 1.08, 0.006, 0.0), (0.0065, 0.016, 0.012), bevel=0.0012, segs=2),
        bm_cyl((R * 1.15, 0.002, 0.004), (R * 1.15, 0.002, -0.004), 0.0022, segs=12),
    ], smooth=False, uv_scale=16.0)
    ab.add_group("Supp_WeldRings", "att_bronze", [
        bm_tube_y(0.0, 0.0, 0.021, 0.025, R * 1.03, R * 0.96, segs=44),
        bm_tube_y(0.0, 0.0, 0.148, 0.152, R * 1.03, R * 0.96, segs=44),
    ], smooth=True, uv_scale=18.0)

    # B. Main Inconel Suppressor Tube (+22mm..+174mm) with 12 Front CNC Cooling Flutes & Recessed Flash-Hider Endcap!
    tube_obj = ab.add("Supp_Body", "att_anodized", bm_tube_y(0.0, 0.0, 0.022, 0.174, R, 0.0058, segs=48), smooth=True, uv_scale=10.0)
    flute_cuts = [
        # Recessed front stepped blast chamber
        bm_cyl((0.0, 0.163, 0.0), (0.0, 0.180, 0.0), 0.0128, segs=36),
    ]
    # 12 radial CNC cooling flutes around the exposed front nose (+134mm..+168mm)
    for k in range(12):
        a = k * (2.0 * math.pi / 12.0)
        fx, fz = (R + 0.0008) * math.cos(a), (R + 0.0008) * math.sin(a)
        flute_cuts.append(bm_cyl((fx, 0.132, fz), (fx, 0.168, fz), 0.0028, segs=14))
    # 6 front flash-hider endcap notches
    for k in range(6):
        a = k * (2.0 * math.pi / 6.0)
        flute_cuts.append(bm_box((0.014 * math.cos(a), 0.173, 0.014 * math.sin(a)), (0.0055, 0.011, 0.0055), rot=(0.0, a, 0.0)))
    ab.boolean_cut(tube_obj, flute_cuts)
    # Dark exit bore core inside front endcap
    ab.add("Supp_BoreCore", "att_rubber", bm_tube_y(0.0, 0.0, 0.140, 0.165, 0.0122, 0.0052, segs=32), smooth=True)

    # C. Stitched 1000D Tactical Cordura Heat-Wrap Cover (+30mm..+130mm) + 3 Sculpted Paracord Cinch Straps!
    wrap_rings = []
    segs = 44
    for y, r in [(0.030, R * 1.03), (0.034, R * 1.11), (0.056, R * 1.09), (0.080, R * 1.12),
                 (0.104, R * 1.09), (0.126, R * 1.11), (0.130, R * 1.03)]:
        wrap_rings.append([(r * math.cos(2*math.pi*i/segs), y, r * math.sin(2*math.pi*i/segs)) for i in range(segs)])
    ab.add("Supp_CorduraWrap", "att_cordura", bm_loft_rings(wrap_rings, cap_start=True, cap_end=True), smooth=True, uv_scale=18.0)

    # 3 cinch straps + seam overlap welt + cord-lock toggle underneath!
    strap_bms = [
        bm_tube_y(0.0, 0.0, 0.042, 0.049, R * 1.155, R * 1.06, segs=40),
        bm_tube_y(0.0, 0.0, 0.077, 0.084, R * 1.155, R * 1.06, segs=40),
        bm_tube_y(0.0, 0.0, 0.112, 0.119, R * 1.155, R * 1.06, segs=40),
        # Stitched overlap seam flap along underside
        bm_box((0.0, 0.080, -R * 1.12), (0.012, 0.096, 0.0045), bevel=0.0012, segs=2),
        # Polymer paracord spring toggle on rear bottom of cover
        bm_cyl((0.0, 0.033, -R * 1.24), (0.0, 0.045, -R * 1.24), 0.0052, segs=18),
    ]
    ab.add_group("Supp_CinchStraps", "att_rubber", strap_bms, smooth=True, uv_scale=16.0)
    return ab.export("muzzle_supp")


def build_under_vgrip():
    """4. Contoured Tactical Vertical Foregrip (BCM Gunfighter / TangoDown style). Origin = top Picatinny rail seat."""
    ab = AttBuilder()
    # A. MIL-STD-1913 Picatinny Clamp Housing + Cross-Bolt Thumbscrew (Z: -0.010 .. +0.006)
    ab.add_group("VGrip_RailClamp", "att_anodized", picatinny_clamp_bms(-0.023, 0.023, z_rail=0.0, upside_down=True), smooth=False, uv_scale=14.0)

    # B. 5-deg Combat-Raked Contoured Ergonomic Polymer Grip Shaft (Z: -0.009 .. -0.095)
    # Sculpted oval cross-section: slight narrow index neck -> meaty palm swell -> slight bottom flare!
    specs = [
        # (z,      cy,     rx,     ry)
        (-0.008,  0.000,  0.0132, 0.0175),
        (-0.018,  0.0010, 0.0124, 0.0155),
        (-0.032,  0.0022, 0.0138, 0.0168),
        (-0.052,  0.0040, 0.0146, 0.0178),
        (-0.072,  0.0058, 0.0140, 0.0170),
        (-0.088,  0.0072, 0.0136, 0.0165),
        (-0.094,  0.0078, 0.0142, 0.0172),
    ]
    rings = [rounded_rect_ring_xy(0.0, cy, z, rx, ry, corner=0.0075, segs_corner=6) for (z, cy, rx, ry) in specs]
    shaft_obj = ab.add("VGrip_Shaft", "att_polymer", bm_loft_rings(rings, cap_start=True, cap_end=True), smooth=True, uv_scale=16.0)

    # Cut 5 crisp horizontal anti-slip finger grooves along front & rear spines
    rib_cuts = []
    for i in range(5):
        rz = -0.024 - i * 0.0125
        ry = 0.0015 + i * 0.0011
        rib_cuts.append(bm_box((0.0, ry + 0.0175, rz), (0.018, 0.0036, 0.0034)))
        rib_cuts.append(bm_box((0.0, ry - 0.0175, rz), (0.018, 0.0036, 0.0034)))
    ab.boolean_cut(shaft_obj, rib_cuts)

    # C. Waterproof Knurled Battery Storage Endcap + Titanium-Bronze O-Ring Accent (Z: -0.094 .. -0.108)
    ab.add("VGrip_ORing", "att_bronze", bm_cyl((0.0, 0.0078, -0.093), (0.0, 0.0080, -0.0965), 0.0144, segs=36), smooth=True)
    ab.add_group("VGrip_Cap", "att_knurled", [
        bm_cyl((0.0, 0.0080, -0.096), (0.0, 0.0086, -0.1055), 0.0146, 0.0142, segs=36),
        bm_cyl((0.0, 0.0086, -0.1055), (0.0, 0.0088, -0.1085), 0.0140, 0.0112, segs=36),
    ], smooth=True, uv_scale=18.0)
    return ab.export("under_vgrip")


def build_under_afg():
    """5. Swept Ergonomic Angled Foregrip (Magpul AFG-2 style). Origin = top Picatinny rail seat."""
    ab = AttBuilder()
    # A. Full-Length 1913 Picatinny Rail Spine + Twin Cross-Bolts (Y: -0.056 .. +0.060)
    ab.add_group("AFG_RailClamp", "att_anodized", picatinny_clamp_bms(-0.056, 0.060, z_rail=0.0, upside_down=True), smooth=False, uv_scale=14.0)

    # B. Swept 30-Deg Ergonomic Polymer Main Chassis (classic Magpul AFG-2 side silhouette!)
    afg_side = [
        (-0.056, -0.007), (-0.056, -0.022), (-0.044, -0.032),  # rear heel cradle
        (-0.012, -0.038), (0.016, -0.046), (0.036, -0.051),    # swept palm ramp + finger shelf
        (0.054, -0.044), (0.061, -0.024), (0.060, -0.007),     # upturned front hand-stop lip!
    ]
    body_obj = ab.add("AFG_Body", "att_polymer", bm_extrude_profile_x(afg_side, -0.0155, 0.0155, bevel=0.0024, segs=3), smooth=False, uv_scale=14.0)

    # Cut side weight-relief finger indexing scallops + underside anti-slip ribs
    cuts = []
    for sx in (-1.0, 1.0):
        cuts.append(bm_box((sx * 0.0155, -0.006, -0.018), (0.0042, 0.056, 0.0095), rot=(-0.22, 0.0, 0.0), bevel=0.0012, segs=2))
    for i in range(6):
        ry = -0.036 + i * 0.011
        rz = -0.033 - i * 0.0026
        cuts.append(bm_box((0.0, ry, rz), (0.022, 0.0038, 0.0038), rot=(-0.25, 0.0, 0.0)))
    ab.boolean_cut(body_obj, cuts)

    # C. Contrasting FDE Cerakote Ergonomic Finger-Shelf & Palm Insert Panel!
    fde_insert = [
        (-0.040, -0.028), (-0.012, -0.036), (0.010, -0.047), (0.019, -0.053),  # pronounced A2 finger shelf!
        (0.028, -0.049), (0.048, -0.043), (0.056, -0.026), (0.048, -0.022),
        (0.026, -0.036), (-0.014, -0.026), (-0.036, -0.020),
    ]
    ab.add("AFG_FDEInsert", "att_fde", bm_extrude_profile_x(fde_insert, -0.0122, 0.0122, bevel=0.0014, segs=2), smooth=False, uv_scale=14.0)
    # Recessed hex assembly bolts on flank
    ab.add_group("AFG_Bolts", "att_steel", [
        bm_cyl((-0.0162, -0.024, -0.019), (0.0162, -0.024, -0.019), 0.0028, segs=14),
        bm_cyl((-0.0162, 0.032, -0.026), (0.0162, 0.032, -0.026), 0.0028, segs=14),
    ], smooth=True)
    return ab.export("under_afg")


def build_under_peq15():
    """6. L3 AN/PEQ-15 ATPIAL Tactical Laser / IR Illuminator Module. Origin = inner left rail clamp face (extends +X, +Y)."""
    ab = AttBuilder()
    # A. Side-Rail 1913 QD Clamp + Large Knurled Thumbscrew at X=0 (seats flush against right handguard rail!)
    ab.add_group("PEQ_RailClamp", "att_anodized", [
        bm_box((0.0045, -0.002, 0.0), (0.010, 0.048, 0.024), bevel=0.0012, segs=2),
        # Lower & upper rail clamp lips hugging the side Picatinny rail
        bm_box((-0.001, -0.002, 0.0118), (0.006, 0.046, 0.0045), bevel=0.0006, segs=2),
        bm_box((-0.001, -0.002, -0.0118), (0.006, 0.046, 0.0045), bevel=0.0006, segs=2),
    ], smooth=False, uv_scale=14.0)
    # Knurled QD thumbscrew on underside of clamp
    ab.add("PEQ_Thumbscrew", "att_knurled", bm_cyl((0.004, -0.002, -0.012), (0.004, -0.002, -0.020), 0.0065, segs=24), smooth=True, uv_scale=20.0)

    # B. Iconic Asymmetrical L3 AN/PEQ-15 FDE Cerakote Main Housing (X: +0.007..+0.045, Y: -0.044..+0.046, Z: -0.016..+0.017)
    peq_prof_xy = [
        # Side profile in XZ extruded along Y for iconic stepped asymmetrical PEQ-15 shape!
        (0.007, -0.0145), (0.036, -0.0145), (0.044, -0.0075),
        (0.044, 0.0105), (0.037, 0.0168), (0.011, 0.0168), (0.007, 0.0115),
    ]
    body_obj = ab.add("PEQ_Housing", "att_fde", bm_extrude_profile_y(peq_prof_xy, -0.042, 0.044, bevel=0.0016, segs=3), smooth=False, uv_scale=12.0)
    # Sculpted rear cutout step & front emitter recesses
    ab.boolean_cut(body_obj, [
        bm_box((0.036, -0.036, 0.010), (0.022, 0.022, 0.020), bevel=0.0012, segs=2),
        bm_cyl((0.019, 0.034, 0.0065), (0.019, 0.050, 0.0065), 0.0062, segs=24),
        bm_cyl((0.033, 0.034, -0.0035), (0.033, 0.050, -0.0035), 0.0085, segs=28),
    ])
    # Molded structural top stiffening ribs & tactile FIRE button guard bezel
    ab.add_group("PEQ_HousingRibs", "att_fde", [
        bm_box((0.024, 0.016, 0.0178), (0.022, 0.024, 0.0032), bevel=0.0008, segs=2),
        bm_box((0.024, -0.004, 0.0172), (0.024, 0.004, 0.0024), bevel=0.0005, segs=1),
        bm_box((0.024, -0.014, 0.0172), (0.024, 0.004, 0.0024), bevel=0.0005, segs=1),
    ], smooth=False, uv_scale=14.0)

    # C. Dual Front Optical Emitter Barrels (Visible Emerald Laser + Knurled IR Illuminator Bezel!)
    ab.add_group("PEQ_OpticBezels", "att_knurled", [
        # Upper-inner visible laser emitter collar
        bm_tube_y(0.019, 0.0065, 0.038, 0.0525, 0.0068, 0.0044, segs=28),
        # Lower-outer IR illuminator adjustable focus ring (larger!)
        bm_tube_y(0.033, -0.0035, 0.038, 0.0560, 0.0096, 0.0066, segs=32),
        # Top 7-position rotary mode selector dial!
        bm_cyl((0.023, -0.025, 0.0155), (0.023, -0.025, 0.0235), 0.0082, 0.0076, segs=24),
        # Rear CR123A battery compartment knurled cap
        bm_cyl((0.034, -0.025, -0.0055), (0.034, -0.047, -0.0055), 0.0086, segs=24),
    ], smooth=True, uv_scale=20.0)
    # Mode selector pointer lever + 4 recessed elevation/windage zeroing turrets
    ab.add_group("PEQ_Controls", "att_steel", [
        bm_box((0.023, -0.022, 0.0242), (0.0042, 0.0145, 0.0032), bevel=0.0006, segs=2),
        bm_cyl((0.018, 0.028, 0.0165), (0.018, 0.028, 0.0202), 0.0035, segs=16),
        bm_cyl((0.031, 0.028, 0.0165), (0.031, 0.028, 0.0202), 0.0035, segs=16),
        bm_cyl((0.043, 0.022, 0.004), (0.0475, 0.022, 0.004), 0.0035, segs=16),
        bm_cyl((0.043, 0.004, 0.004), (0.0475, 0.004, 0.004), 0.0035, segs=16),
    ], smooth=True, uv_scale=18.0)

    # D. Tactile Rubber FIRE Button + Flip-Open Tethered Lens Caps!
    ab.add_group("PEQ_RubberParts", "att_rubber", [
        # Tactile recessed top FIRE push-button
        bm_cyl((0.024, 0.016, 0.0185), (0.024, 0.016, 0.0218), 0.0068, segs=20),
        # Flipped-open rubber dust cap resting above laser emitter
        bm_cyl((0.019, 0.045, 0.0195), (0.019, 0.048, 0.0195), 0.0068, segs=20),
        bm_box((0.019, 0.046, 0.0135), (0.0030, 0.0035, 0.0095)),
        # Flipped-open IR illuminator diffuser cap resting on outer flank
        bm_cyl((0.048, 0.048, -0.0035), (0.051, 0.048, -0.0035), 0.0092, segs=22),
    ], smooth=True, uv_scale=16.0)

    # E. Glowing Emerald Visible Laser Diode + AR-Coated IR Illuminator Lens!
    ab.add("PEQ_LaserDiode", "att_laser", bm_cyl((0.019, 0.049, 0.0065), (0.019, 0.0518, 0.0065), 0.0042, segs=20), smooth=True)
    ab.add("PEQ_IRLens", "att_lens_front", bm_cyl((0.033, 0.052, -0.0035), (0.033, 0.0545, -0.0035), 0.0064, segs=24), smooth=True)
    return ab.export("under_peq15")


def build_mag_fast():
    """7. Magpul Ranger-Plate Quick-Pull Magazine Baseplate & Overmolded Finger Loop.
    Origin = top mating seam flush on mag floorplate (Z=0), extends -Z; 26mm x 56mm reference footprint."""
    ab = AttBuilder()
    # A. Stepped FDE Cerakote Locking Floorplate Bumper Collar (Z: +0.006 .. -0.014, slight +6mm lip hugs mag base!)
    collar_rings = [
        rounded_rect_ring_xy(0.0, 0.0, 0.006,  0.0146, 0.0298, corner=0.0036, segs_corner=5),
        rounded_rect_ring_xy(0.0, 0.0, 0.001,  0.0156, 0.0312, corner=0.0038, segs_corner=5),
        rounded_rect_ring_xy(0.0, 0.0, -0.010, 0.0158, 0.0315, corner=0.0038, segs_corner=5),
        rounded_rect_ring_xy(0.0, 0.0, -0.015, 0.0144, 0.0292, corner=0.0035, segs_corner=5),
    ]
    col_obj = ab.add("FastMag_Collar", "att_fde", bm_loft_rings(collar_rings, cap_start=True, cap_end=True), smooth=False, uv_scale=14.0)
    # Molded traction ribs on front/rear/sides of collar
    cuts = []
    for i in range(3):
        rz = -0.0015 - i * 0.0038
        cuts.append(bm_box((-0.0158, 0.0, rz), (0.0022, 0.044, 0.0016)))
        cuts.append(bm_box((0.0158, 0.0, rz), (0.0022, 0.044, 0.0016)))
    ab.boolean_cut(col_obj, cuts)

    # B. Contoured Overmolded Santoprene Ergonomic Finger Pull-Loop (smooth organic U-loop sweeping down 30mm!)
    # Loft a rounded-oval cross-section smoothly along a true U-curve in YZ plane!
    n_path = 24
    loop_rings = []
    for k in range(n_path + 1):
        t = k / float(n_path)  # 0 (rear anchor) -> 0.5 (bottom center) -> 1.0 (front anchor)
        ang = math.pi * t  # 0..pi
        py = -0.0185 * math.cos(ang)
        pz = -0.013 - 0.0285 * math.sin(ang)
        # Tangent vector along curve in YZ
        ty = 0.0185 * math.sin(ang)
        tz = -0.0285 * math.cos(ang)
        tl = math.hypot(ty, tz) + 1e-8
        ty, tz = ty / tl, tz / tl
        # Normal in YZ plane (pointing outward from loop center)
        ny, nz = -tz, ty
        # Ribbed grip swell along bottom grip section!
        rib = 0.0011 * math.sin(t * math.pi * 14.0) if 0.22 < t < 0.78 else 0.0
        half_w = 0.0095 - 0.0012 * math.sin(ang)
        half_th = 0.0040 + rib * 0.65
        ring = []
        m = 16
        for i in range(m):
            a = 2.0 * math.pi * i / m
            lx = half_w * math.cos(a)
            ln = half_th * math.sin(a)
            ring.append((lx, py + ny * ln, pz + nz * ln))
        loop_rings.append(ring)
    ab.add("FastMag_PullLoop", "att_rubber", bm_loft_rings(loop_rings, cap_start=True, cap_end=True), smooth=True, uv_scale=16.0)
    # Retention floorplate locking button
    ab.add("FastMag_Detent", "att_steel", bm_cyl((0.0, 0.0, -0.013), (0.0, 0.0, -0.0168), 0.0042, segs=16), smooth=True)
    return ab.export("mag_fast")


def build_mag_ext():
    """8. CNC-Machined Tactical Extended Magazine Extension (+5/+10 basepad).
    Origin = mag floorplate mating seam (Z=0), extends -Z; 26mm x 56mm reference footprint."""
    ab = AttBuilder()
    # A. Seamless Tapered CNC Extension Housing (Z: +0.008 .. -0.046, overlaps +8mm into mag base for ZERO seam gap!)
    ext_rings = [
        rounded_rect_ring_xy(0.0, 0.0, 0.008,  0.0134, 0.0280, corner=0.0032, segs_corner=5),
        rounded_rect_ring_xy(0.0, 0.0, 0.000,  0.0144, 0.0294, corner=0.0035, segs_corner=5),
        rounded_rect_ring_xy(0.0, 0.0, -0.038, 0.0150, 0.0306, corner=0.0036, segs_corner=5),
        rounded_rect_ring_xy(0.0, 0.0, -0.045, 0.0156, 0.0318, corner=0.0038, segs_corner=5),
    ]
    ext_obj = ab.add("ExtMag_Body", "att_anodized", bm_loft_rings(ext_rings, cap_start=True, cap_end=True), smooth=False, uv_scale=14.0)
    # Machine 4 deep horizontal CNC grip flutes on both flanks + scalloped front index cuts + capacity witness dots!
    cuts = []
    for i in range(4):
        rz = -0.006 - i * 0.0088
        for sx in (-1.0, 1.0):
            cuts.append(bm_box((sx * 0.0148, 0.0, rz), (0.0032, 0.042, 0.0038), bevel=0.0005, segs=1))
        # Front chamfered grip groove
        cuts.append(bm_box((0.0, 0.0302, rz), (0.018, 0.0034, 0.0034)))
    # Side capacity witness dot countersinks on left/right rear
    for i in range(3):
        rz = -0.010 - i * 0.011
        cuts.append(bm_cyl((-0.016, -0.022, rz), (0.016, -0.022, rz), 0.0018, segs=12))
    ab.boolean_cut(ext_obj, cuts)

    # B. Thick Chamfered Titanium-Bronze Flared Tactical Bumper Floorplate (Z: -0.044 .. -0.056)
    pad_rings = [
        rounded_rect_ring_xy(0.0, 0.0, -0.043, 0.0162, 0.0326, corner=0.0040, segs_corner=5),
        rounded_rect_ring_xy(0.0, 0.0, -0.047, 0.0168, 0.0340, corner=0.0042, segs_corner=5),
        rounded_rect_ring_xy(0.0, 0.0, -0.053, 0.0166, 0.0336, corner=0.0042, segs_corner=5),
        rounded_rect_ring_xy(0.0, 0.0, -0.0565, 0.0148, 0.0308, corner=0.0036, segs_corner=5),
    ]
    ab.add("ExtMag_BronzePad", "att_bronze", bm_loft_rings(pad_rings, cap_start=True, cap_end=True), smooth=False, uv_scale=16.0)
    # Rear spring-loaded retention locking plate & detent pin!
    ab.add_group("ExtMag_Retention", "att_steel", [
        bm_box((0.0, -0.0308, -0.020), (0.011, 0.0034, 0.032), bevel=0.0006, segs=2),
        bm_cyl((0.0, -0.029, -0.008), (0.0, -0.0332, -0.008), 0.0026, segs=14),
    ], smooth=False, uv_scale=18.0)
    return ab.export("mag_ext")


def build_optic_reflex():
    """9. Trijicon RMR-Style Ruggedized Micro Reflex Sight. Origin = bottom 1913 Picatinny rail seat (Z=0)."""
    ab = AttBuilder()
    # A. 1913 Picatinny Low-Profile Clamp Base + Cross-Bolt (Z: -0.003 .. +0.009)
    ab.add_group("RMR_Clamp", "att_steel", picatinny_clamp_bms(-0.022, 0.024, z_rail=0.0, upside_down=False), smooth=False, uv_scale=16.0)

    # B. Base Optical Deck Housing (Z: +0.008 .. +0.016, Y: -0.022 .. +0.024)
    deck_obj = ab.add("RMR_Deck", "att_anodized", bm_box((0.0, 0.001, 0.0122), (0.0282, 0.0455, 0.0092), bevel=0.0012, segs=3), smooth=False, uv_scale=16.0)
    # Recessed inner LED emitter cavity behind the lens!
    ab.boolean_cut(deck_obj, [
        bm_box((0.0, -0.007, 0.0155), (0.0185, 0.022, 0.0052), bevel=0.0008, segs=2),
    ])

    # C. Iconic Patented Trijicon RMR "Owl-Ear" Curved Protective Hood!
    # Sweeping hollow arch frame centered at Y=+0.010, rising from Z=+0.015 to Z=+0.036!
    outer_pts = [
        (-0.0142, 0.0145), (-0.0142, 0.0315), (-0.0112, 0.0358),
        (-0.0068, 0.0354), (0.0, 0.0336), (0.0068, 0.0354),
        (0.0112, 0.0358), (0.0142, 0.0315), (0.0142, 0.0145),
    ]
    hood_obj = ab.add("RMR_OwlHood", "att_anodized", bm_extrude_profile_y(outer_pts, -0.004, 0.0235, bevel=0.0012, segs=3), smooth=False, uv_scale=16.0)
    # Cut clean arched optical aperture window right through the hood!
    win_pts = [
        (-0.0108, 0.0168), (-0.0108, 0.0295), (-0.0078, 0.0322),
        (0.0, 0.0310), (0.0078, 0.0322), (0.0108, 0.0295), (0.0108, 0.0168),
    ]
    ab.boolean_cut(hood_obj, [
        bm_extrude_profile_y(win_pts, -0.010, 0.030, bevel=0.0008, segs=2),
        # Subtle swept side bevels toward rear of hood
        bm_box((-0.0145, -0.006, 0.028), (0.008, 0.014, 0.020), rot=(-0.48, 0.0, 0.0)),
        bm_box((0.0145, -0.006, 0.028), (0.008, 0.014, 0.020), rot=(-0.48, 0.0, 0.0)),
    ])

    # D. Precision Elevation & Windage Slotted Click Turrets, Emitter Diode, Brightness +/- Rubber Pads!
    ab.add_group("RMR_Turrets", "att_steel", [
        # Top elevation dial behind hood
        bm_cyl((0.0, -0.012, 0.0145), (0.0, -0.012, 0.0176), 0.0042, segs=20),
        # Right-side windage dial
        bm_cyl((0.0132, -0.006, 0.0122), (0.0156, -0.006, 0.0122), 0.0036, segs=20),
        # Twin top mounting Torx cap screws
        bm_cyl((-0.0082, -0.015, 0.0145), (-0.0082, -0.015, 0.0172), 0.0020, segs=12),
        bm_cyl((0.0082, -0.015, 0.0145), (0.0082, -0.015, 0.0172), 0.0020, segs=12),
        # Recessed angled red-dot LED emitter projector lens
        bm_box((0.0, -0.0155, 0.0146), (0.0042, 0.0042, 0.0034), rot=(0.38, 0.0, 0.0)),
    ], smooth=True, uv_scale=20.0)
    # Tactile rubberized '+' and '-' brightness pads on left & right flanks!
    ab.add_group("RMR_Buttons", "att_rubber", [
        bm_box((-0.0143, 0.004, 0.0125), (0.0018, 0.0115, 0.0055), bevel=0.0005, segs=2),
        bm_box((0.0143, 0.004, 0.0125), (0.0018, 0.0115, 0.0055), bevel=0.0005, segs=2),
    ], smooth=False)

    # E. Anti-Reflective Coated Optical Glass Lens (triggers Vectorpoint real coated lens reflection!)
    ab.add("RMR_LensFront", "att_lens_front", bm_box((0.0, 0.0145, 0.0242), (0.0210, 0.0014, 0.0145)), smooth=False)
    ab.add("RMR_LensRear",  "att_lens_rear",  bm_box((0.0, 0.0120, 0.0242), (0.0210, 0.0014, 0.0145)), smooth=False)
    return ab.export("optic_reflex")


def build_optic_holo():
    """10. EOTech EXPS3-Style Dual-Shroud Tactical Holographic Weapon Sight. Origin = bottom 1913 rail seat."""
    ab = AttBuilder()
    # A. 7mm Raised QD Throw-Lever Picatinny Mount Base (Z: -0.003 .. +0.013, Y: -0.032 .. +0.042)
    ab.add_group("Holo_QDMount", "att_steel", picatinny_clamp_bms(-0.030, 0.036, z_rail=0.0, upside_down=False) + [
        # Side QD throw-lever paddle + pivot pin (left side!)
        bm_box((-0.0175, -0.006, 0.0048), (0.0048, 0.032, 0.0082), bevel=0.0010, segs=2),
        bm_cyl((-0.016, 0.008, 0.000), (-0.016, 0.008, 0.010), 0.0032, segs=14),
    ], smooth=False, uv_scale=15.0)
    # Riser deck platform
    ab.add("Holo_BaseDeck", "att_anodized", bm_box((0.0, 0.004, 0.0135), (0.0335, 0.068, 0.0115), bevel=0.0014, segs=3), smooth=False, uv_scale=14.0)

    # B. Iconic Outer Protective Aluminum Roll-Cage Shroud (Z: +0.016 .. +0.054, Y: -0.030 .. +0.018)
    outer_shroud = [
        (-0.0195, 0.015), (-0.0195, 0.0485), (-0.0145, 0.0545),
        (0.0145, 0.0545), (0.0195, 0.0485), (0.0195, 0.015),
    ]
    shroud_obj = ab.add("Holo_OuterShroud", "att_anodized", bm_extrude_profile_y(outer_shroud, -0.028, 0.018, bevel=0.0014, segs=3), smooth=False, uv_scale=12.0)
    # Hollow out interior with REAL air gap between outer roll-cage and inner optic housing!
    inner_cut = [
        (-0.0162, 0.017), (-0.0162, 0.0468), (-0.0124, 0.0512),
        (0.0124, 0.0512), (0.0162, 0.0468), (0.0162, 0.017),
    ]
    ab.boolean_cut(shroud_obj, [
        bm_extrude_profile_y(inner_cut, -0.034, 0.024, bevel=0.0010, segs=2),
        # Side airflow/access windows on outer shroud (iconic EXPS3 detail!)
        bm_box((-0.0195, -0.005, 0.034), (0.006, 0.024, 0.018), bevel=0.0012, segs=2),
        bm_box((0.0195, -0.005, 0.034), (0.006, 0.024, 0.018), bevel=0.0012, segs=2),
    ])

    # C. Inner Recessed Holographic Optical Frame (nested cleanly inside outer shroud with visible air gap!)
    in_frame = [
        (-0.0146, 0.017), (-0.0146, 0.0455), (-0.0114, 0.0492),
        (0.0114, 0.0492), (0.0146, 0.0455), (0.0146, 0.017),
    ]
    in_obj = ab.add("Holo_InnerFrame", "att_polymer", bm_extrude_profile_y(in_frame, -0.025, 0.015, bevel=0.0010, segs=2), smooth=False, uv_scale=14.0)
    win_cut = [
        (-0.0114, 0.0225), (-0.0114, 0.0432), (-0.0088, 0.0460),
        (0.0088, 0.0460), (0.0114, 0.0432), (0.0114, 0.0225),
    ]
    ab.boolean_cut(in_obj, [bm_extrude_profile_y(win_cut, -0.032, 0.022, bevel=0.0008, segs=2)])

    # D. Forward Transverse CR123A Battery Compartment + Knurled Tethered Battery Cap (sits cleanly BELOW the glass sill at Z=0.0228!)
    ab.add_group("Holo_BatteryHousing", "att_anodized", [
        bm_cyl((-0.0170, 0.0275, 0.0152), (0.0185, 0.0275, 0.0152), 0.0074, segs=32),
        bm_box((0.0, 0.0245, 0.0145), (0.031, 0.020, 0.0095), bevel=0.0012, segs=2),
    ], smooth=True, uv_scale=14.0)
    ab.add_group("Holo_BatteryCap", "att_knurled", [
        bm_cyl((0.0175, 0.0275, 0.0152), (0.0230, 0.0275, 0.0152), 0.0072, 0.0068, segs=28),
    ], smooth=True, uv_scale=20.0)

    # E. Side Windage/Elevation Zeroing Screws, Shroud Fasteners & Rear Rubber UP/DOWN/NV Buttons!
    ab.add_group("Holo_Hardware", "att_steel", [
        bm_cyl((0.015, 0.004, 0.025), (0.0192, 0.004, 0.025), 0.0038, segs=18),
        bm_cyl((0.015, -0.012, 0.025), (0.0192, -0.012, 0.025), 0.0038, segs=18),
        # Shroud anchor Torx screws on both sides
        bm_cyl((-0.0205, 0.012, 0.018), (0.0205, 0.012, 0.018), 0.0024, segs=12),
        bm_cyl((-0.0205, -0.022, 0.018), (0.0205, -0.022, 0.018), 0.0024, segs=12),
    ], smooth=True)
    ab.add_group("Holo_RearButtons", "att_rubber", [
        # Side-rear EXPS3 tactile UP / DOWN / NV control pad on left cheek
        bm_box((-0.0168, -0.028, 0.0265), (0.0038, 0.0045, 0.0145), bevel=0.0007, segs=2),
        bm_box((-0.006, -0.0272, 0.0188), (0.0065, 0.0032, 0.0045), bevel=0.0005, segs=1),
        bm_box((0.006, -0.0272, 0.0188), (0.0065, 0.0032, 0.0045), bevel=0.0005, segs=1),
    ], smooth=False)

    # F. Multi-Coated Holographic Optical Windows
    ab.add("Holo_LensFront", "att_lens_front", bm_box((0.0, 0.0115, 0.0342), (0.0224, 0.0014, 0.0225)), smooth=False)
    ab.add("Holo_LensRear",  "att_lens_rear",  bm_box((0.0, -0.0215, 0.0342), (0.0224, 0.0014, 0.0225)), smooth=False)
    return ab.export("optic_holo")


def build_optic_mag():
    """11. EOTech G33 2.5x Flip-To-Side Tactical Magnifier. Origin = bottom 1913 rail seat."""
    ab = AttBuilder()
    # A. Articulated STS (Switch-To-Side) QD Picatinny Mount + Side Hinge Knuckle + Throw Lever!
    ab.add_group("Mag_STSMount", "att_steel", picatinny_clamp_bms(-0.020, 0.020, z_rail=0.0, upside_down=False) + [
        # Side QD throw-lever paddle
        bm_box((-0.0172, -0.002, 0.0045), (0.0045, 0.026, 0.0076), bevel=0.0009, segs=2),
        # Articulated STS right-side pivot knuckle & hinge barrel!
        bm_cyl((0.0115, -0.018, 0.0135), (0.0115, 0.018, 0.0135), 0.0058, segs=22),
        # Skeletonized angled riser pedestal arm supporting the optical tube cleanly below the bore (top Z=0.0245 < bore bottom 0.0251)
        bm_box((0.001, 0.0, 0.0160), (0.022, 0.030, 0.0120), bevel=0.0014, segs=2),
        bm_box((0.0, 0.0, 0.0220), (0.020, 0.026, 0.0050), bevel=0.0010, segs=2),
    ], smooth=False, uv_scale=15.0)
    # Bronze stainless hinge torsion detent pin
    ab.add("Mag_HingePin", "att_bronze", bm_cyl((0.0115, -0.0205, 0.0135), (0.0115, 0.0205, 0.0135), 0.0028, segs=16), smooth=True)

    # B. Rubber-Armored Sculpted Optical Main Tube (centered at Z=+0.038, Y: -0.038..+0.040)
    Z0 = 0.0375
    segs = 44
    armor_prof = [
        (-0.024, 0.0158), (-0.020, 0.0176), (-0.006, 0.0178),
        (0.000, 0.0188), (0.012, 0.0188), (0.018, 0.0178),
        (0.030, 0.0182), (0.034, 0.0168),
    ]
    a_rings = [[(r * math.cos(2*math.pi*i/segs), y, Z0 + r * math.sin(2*math.pi*i/segs)) for i in range(segs)] for y, r in armor_prof]
    ab.add("Mag_RubberArmor", "att_rubber", bm_loft_rings(a_rings, cap_start=False, cap_end=False), smooth=True, uv_scale=14.0)

    # C. Stepped Anodized Front Objective Sunshade Bezel, Hollow Inner Bore Tube & Rear Eyepiece Tube
    ab.add_group("Mag_OpticTube", "att_anodized", [
        # Hollow anodized inner optical bore liner connecting rear & front bezels (100% open bore, r_in=12.4mm!)
        bm_tube_y(0.0, Z0, -0.024, 0.034, 0.0156, 0.0124, segs=44),
        # Front stepped objective sunshade housing (+28mm..+44mm)
        bm_tube_y(0.0, Z0, 0.026, 0.044, 0.0168, 0.0134, segs=44),
        bm_tube_y(0.0, Z0, 0.038, 0.0445, 0.0174, 0.0140, segs=44),
        # Rear ocular eyepiece extension (-40mm..-22mm)
        bm_tube_y(0.0, Z0, -0.040, -0.022, 0.0162, 0.0124, segs=44),
    ], smooth=True, uv_scale=16.0)

    # D. Knurled Rear Rapid-Focus Diopter Ring + Tool-Free Top & Right Centering Adjustment Dials!
    ab.add_group("Mag_KnurledDials", "att_knurled", [
        # Thick diamond-knurled rear rapid-focus diopter ring (-37mm..-25mm)
        bm_tube_y(0.0, Z0, -0.037, -0.025, 0.0186, 0.0156, segs=44),
        # Top tool-free vertical centering turret
        bm_cyl((0.0, 0.006, Z0 + 0.016), (0.0, 0.006, Z0 + 0.0255), 0.0072, 0.0068, segs=24),
        # Right-side tool-free horizontal centering turret
        bm_cyl((0.016, 0.006, Z0), (0.0255, 0.006, Z0), 0.0072, 0.0068, segs=24),
    ], smooth=True, uv_scale=20.0)
    # Tactile index ridge on diopter ring + turret indicator caps
    ab.add_group("Mag_DialAccents", "att_bronze", [
        bm_box((0.0, -0.031, Z0 + 0.0192), (0.0038, 0.011, 0.0030), bevel=0.0005, segs=1),
        bm_cyl((0.0, 0.006, Z0 + 0.0252), (0.0, 0.006, Z0 + 0.0266), 0.0052, segs=20),
        bm_cyl((0.0252, 0.006, Z0), (0.0266, 0.006, Z0), 0.0052, segs=20),
    ], smooth=True)

    # E. Multi-Coated Sapphire AR Objective & Ocular Glass Lenses!
    ab.add("Mag_LensFront", "att_lens_front", bm_cyl((0.0, 0.036, Z0), (0.0, 0.0385, Z0), 0.0138, segs=36), smooth=True)
    ab.add("Mag_LensRear",  "att_lens_rear",  bm_cyl((0.0, -0.0375, Z0), (0.0, -0.0350, Z0), 0.0128, segs=36), smooth=True)
    return ab.export("optic_mag")


def build_optic_micro_t2():
    """12. Aimpoint Micro T-2 Compact 20mm Closed-Tube Red Dot on CNC Skeletonized Scalarworks Riser."""
    ab = AttBuilder()
    Z0 = 0.0365
    # A. 1913 Picatinny Clamp + Lightweight Skeletonized Scalarworks Leap Riser Mount (Z: 0..+0.025)
    ab.add_group("T2_Clamp", "att_steel", picatinny_clamp_bms(-0.020, 0.020, z_rail=0.0, upside_down=False), smooth=False, uv_scale=16.0)
    # Iconic left-side CNC knurled thumbwheel mounting knob!
    ab.add("T2_Thumbwheel", "att_knurled", bm_cyl((-0.014, 0.0, 0.0055), (-0.0215, 0.0, 0.0055), 0.0086, segs=28), smooth=True, uv_scale=22.0)

    # Skeletonized Scalarworks riser tower (cut clean triangular lightening window through center!)
    riser_side = [
        (-0.018, 0.007), (0.018, 0.007), (0.015, 0.025), (-0.015, 0.025),
    ]
    riser_obj = ab.add("T2_SkeletonRiser", "att_anodized", bm_extrude_profile_x(riser_side, -0.0115, 0.0115, bevel=0.0012, segs=2), smooth=False, uv_scale=16.0)
    ab.boolean_cut(riser_obj, [
        bm_extrude_profile_x([(-0.010, 0.010), (0.010, 0.010), (0.0, 0.0225)], -0.016, 0.016, bevel=0.0012, segs=2),
        bm_box((0.0, 0.0, 0.016), (0.014, 0.044, 0.010), bevel=0.0012, segs=2),
    ])

    # B. Compact 20mm Aimpoint Micro T-2 Optical Cylinder (hollow all the way through so you SEE through tinted lenses!)
    tube_bms = [
        # Outer main anodized cylinder body (Y: -0.028 .. +0.030, OD 25.4mm, ID 20.4mm)
        bm_tube_y(0.0, Z0, -0.026, 0.028, 0.0128, 0.0102, segs=44),
        # Stepped front objective hood bevel & rear ocular collar
        bm_tube_y(0.0, Z0, 0.024, 0.0315, 0.0138, 0.0106, segs=44),
        bm_tube_y(0.0, Z0, -0.030, -0.023, 0.0134, 0.0104, segs=44),
        # Underside mounting saddle mating cleanly to skeletonized riser
        bm_box((0.0, 0.0, 0.0255), (0.0205, 0.034, 0.0052), bevel=0.0008, segs=2),
        # Protective reinforcement ears cradling the top elevation turret!
        bm_box((-0.0068, -0.002, Z0 + 0.0135), (0.0028, 0.013, 0.0068), bevel=0.0006, segs=2),
        bm_box((0.0068, -0.002, Z0 + 0.0135), (0.0028, 0.013, 0.0068), bevel=0.0006, segs=2),
    ]
    ab.add_group("T2_OpticalTube", "att_anodized", tube_bms, smooth=True, uv_scale=16.0)

    # C. Iconic 45-Deg Right-Side 12-Position Knurled CR2032 Rotary Brightness Drum + Capped Turrets!
    ab.add_group("T2_KnurledDial", "att_knurled", [
        # Right-side angled CR2032 battery & rotary intensity drum (signature Aimpoint T-2 silhouette!)
        bm_cyl((0.010, -0.002, Z0 + 0.003), (0.0215, -0.002, Z0 + 0.0095), 0.0094, 0.0090, segs=32),
        # Top elevation & lower-right windage knurled protective turret caps
        bm_cyl((0.0, -0.002, Z0 + 0.012), (0.0, -0.002, Z0 + 0.0185), 0.0052, segs=22),
        bm_cyl((0.011, 0.012, Z0 - 0.004), (0.0175, 0.012, Z0 - 0.004), 0.0048, segs=22),
    ], smooth=True, uv_scale=22.0)
    # Bronze turret index ring + flipped-open rear lens ring collar
    ab.add_group("T2_Accents", "att_bronze", [
        bm_cyl((0.0195, -0.002, Z0 + 0.0084), (0.0222, -0.002, Z0 + 0.0098), 0.0074, segs=24),
    ], smooth=True)
    ab.add_group("T2_RubberRings", "att_rubber", [
        bm_tube_y(0.0, Z0, 0.0295, 0.0322, 0.0144, 0.0110, segs=36),
        bm_tube_y(0.0, Z0, -0.0312, -0.0285, 0.0140, 0.0108, segs=36),
    ], smooth=True)

    # D. Thin Realistic Tinted Multi-Coated Front & Rear Optical Glass Lenses!
    ab.add("T2_LensFront", "att_lens_front", bm_cyl((0.0, 0.0235, Z0), (0.0, 0.0247, Z0), 0.0102, segs=36), smooth=True)
    ab.add("T2_LensRear",  "att_lens_rear",  bm_cyl((0.0, -0.0225, Z0), (0.0, -0.0213, Z0), 0.0100, segs=36), smooth=True)
    return ab.export("optic_micro_t2")


def build_optic_acro():
    """13. Aimpoint ACRO P-2 Compact Enclosed Armored Box Reflex Sight on Low Cantilevered QD Mount."""
    ab = AttBuilder()
    Z0 = 0.0255
    # A. Low-Profile 1913 Picatinny QD Clamp Base (Z: 0..+0.011)
    ab.add_group("ACRO_Clamp", "att_steel", picatinny_clamp_bms(-0.021, 0.021, z_rail=0.0, upside_down=False), smooth=False, uv_scale=16.0)

    # B. Iconic Chamfered Forged-Aluminum Armored Box Enclosure (30mm W x 28mm H x 46mm L, hollow square tunnel!)
    outer_box = [
        (-0.0150, 0.0140), (-0.0150, 0.0355), (-0.0112, 0.0392),
        (0.0112, 0.0392), (0.0150, 0.0355), (0.0150, 0.0140),
        (0.0115, 0.0105), (-0.0115, 0.0105),
    ]
    body_obj = ab.add("ACRO_ArmoredBox", "att_anodized", bm_extrude_profile_y(outer_box, -0.022, 0.023, bevel=0.0014, segs=3), smooth=False, uv_scale=15.0)
    # Cut REAL hollow rectangular optical window clean through front-to-back + front/rear lens sunshade recess!
    win_tunnel = [
        (-0.0098, 0.0170), (-0.0098, 0.0325), (-0.0074, 0.0348),
        (0.0074, 0.0348), (0.0098, 0.0325), (0.0098, 0.0170),
        (0.0076, 0.0152), (-0.0076, 0.0152),
    ]
    ab.boolean_cut(body_obj, [
        bm_extrude_profile_y(win_tunnel, -0.028, 0.029, bevel=0.0008, segs=2),
        # Side sculpted chamfer pockets
        bm_box((-0.0152, 0.002, 0.0255), (0.0024, 0.022, 0.012), bevel=0.0008, segs=2),
    ])

    # C. Signature Large Right-Side Circular CR2032 Coin-Slot Battery Compartment + Recessed Zeroing Turrets!
    ab.add_group("ACRO_BatteryBezel", "att_knurled", [
        bm_cyl((0.0135, 0.004, 0.0255), (0.0176, 0.004, 0.0255), 0.0096, segs=32),
    ], smooth=True, uv_scale=22.0)
    ab.add_group("ACRO_Hardware", "att_steel", [
        # Coin-slot stainless battery lid
        bm_cyl((0.0172, 0.004, 0.0255), (0.0184, 0.004, 0.0255), 0.0076, segs=28),
        # Top elevation & right-rear windage flush slotted zeroing dials
        bm_cyl((0.0, -0.008, 0.0382), (0.0, -0.008, 0.0405), 0.0040, segs=18),
        bm_cyl((0.0140, -0.012, 0.0245), (0.0165, -0.012, 0.0245), 0.0038, segs=18),
    ], smooth=True)
    # Left-side tactile rubber '+' and '-' intensity push buttons!
    ab.add_group("ACRO_RubberPads", "att_rubber", [
        bm_box((-0.0152, 0.009, 0.0255), (0.0020, 0.0072, 0.0072), bevel=0.0007, segs=2),
        bm_box((-0.0152, -0.004, 0.0255), (0.0020, 0.0072, 0.0072), bevel=0.0007, segs=2),
    ], smooth=False)

    # D. Realistic Tinted Front & Rear Rectangular Optical Glass Panes!
    ab.add("ACRO_LensFront", "att_lens_front", bm_box((0.0, 0.0180, Z0), (0.0192, 0.0012, 0.0182)), smooth=False)
    ab.add("ACRO_LensRear",  "att_lens_rear",  bm_box((0.0, -0.0180, Z0), (0.0192, 0.0012, 0.0182)), smooth=False)
    return ab.export("optic_acro")


def build_optic_sro():
    """14. Trijicon SRO Circular Wide-Window Micro Reflex Sight on Low-Profile 1913 Clamp."""
    ab = AttBuilder()
    Z0 = 0.0278
    # A. Ultra-Low 1913 Picatinny Clamp + Sleek Tapered Optical Deck (Z: 0..+0.0155)
    ab.add_group("SRO_Clamp", "att_steel", picatinny_clamp_bms(-0.022, 0.024, z_rail=0.0, upside_down=False), smooth=False, uv_scale=16.0)
    deck_obj = ab.add("SRO_Deck", "att_anodized", bm_box((0.0, 0.001, 0.0115), (0.0274, 0.048, 0.0085), bevel=0.0014, segs=3), smooth=False, uv_scale=15.0)
    ab.boolean_cut(deck_obj, [
        bm_box((0.0, -0.008, 0.0148), (0.0175, 0.020, 0.0048), bevel=0.0008, segs=2),
    ])

    # B. Iconic Thin Circular Panoramic SRO Protective Ring (OD 29.2mm, ID 23.6mm — widest clean view!)
    ab.add("SRO_CircularRing", "att_anodized", bm_tube_y(0.0, Z0, 0.006, 0.0225, 0.0146, 0.0118, segs=48), smooth=True, uv_scale=16.0)
    # Sculpted curved lower cradle buttressing the circular ring into the emitter deck
    ab.add_group("SRO_Cradle", "att_anodized", [
        bm_box((-0.0124, 0.013, 0.0168), (0.0046, 0.0175, 0.0082), rot=(0.0, 0.25, 0.0), bevel=0.0009, segs=2),
        bm_box((0.0124, 0.013, 0.0168), (0.0046, 0.0175, 0.0082), rot=(0.0, -0.25, 0.0), bevel=0.0009, segs=2),
    ], smooth=False, uv_scale=16.0)

    # C. Signature Top-Loading Circular CR2032 Coin-Slot Battery Cap + Brass-Slotted Click Turrets!
    ab.add_group("SRO_TopBattery", "att_knurled", [
        bm_cyl((0.0, -0.010, 0.0140), (0.0, -0.010, 0.0178), 0.0084, segs=28),
    ], smooth=True, uv_scale=22.0)
    ab.add_group("SRO_Turrets", "att_bronze", [
        # Top elevation dial & right-side windage dial in crisp satin bronze!
        bm_cyl((0.0, -0.010, 0.0175), (0.0, -0.010, 0.0185), 0.0066, segs=24),
        bm_cyl((0.0130, -0.004, 0.0118), (0.0156, -0.004, 0.0118), 0.0036, segs=18),
        bm_cyl((0.0, -0.020, 0.0145), (0.0, -0.020, 0.0170), 0.0034, segs=18),
    ], smooth=True)
    ab.add_group("SRO_RubberPads", "att_rubber", [
        bm_box((-0.0140, 0.003, 0.0118), (0.0018, 0.0110, 0.0052), bevel=0.0005, segs=2),
        bm_box((0.0140, 0.003, 0.0118), (0.0018, 0.0110, 0.0052), bevel=0.0005, segs=2),
    ], smooth=False)

    # D. Realistic Curved Circular Tinted Anti-Reflective Glass Lens!
    ab.add("SRO_LensFront", "att_lens_front", bm_cyl((0.0, 0.0128, Z0), (0.0, 0.0140, Z0), 0.0118, segs=44), smooth=True)
    ab.add("SRO_LensRear",  "att_lens_rear",  bm_cyl((0.0, 0.0112, Z0), (0.0, 0.0124, Z0), 0.0118, segs=44), smooth=True)
    return ab.export("optic_sro")


def main():
    print("=== Building ALL 14 Precision Ultra-Realistic Gunsmith Accessory Models (Blender 5.2) ===")
    os.makedirs(ATT_DIR, exist_ok=True)
    generate_attachment_textures()
    totals = [
        build_muzzle_comp(),
        build_muzzle_flash(),
        build_muzzle_supp(),
        build_under_vgrip(),
        build_under_afg(),
        build_under_peq15(),
        build_mag_fast(),
        build_mag_ext(),
        build_optic_reflex(),
        build_optic_micro_t2(),
        build_optic_acro(),
        build_optic_sro(),
        build_optic_holo(),
        build_optic_mag(),
    ]
    print(f"\n=== ALL 14 GUNSMITH ATTACHMENTS COMPLETE: {sum(totals)} total precision tris across 14 glTF assets ===")


if __name__ == "__main__":
    main()
