"""
Build the ultra-realistic CV9-K 9x19mm tactical PCC / SMG for Vectorpoint using Blender 5.2.

Features (faithfully modeled from CV9-K references, NO flower icon, gunmetal black finish):
  - Billet CNC-machined octagonal/beveled upper & lower receivers in satin gunmetal black
  - Full-length 29-lug monolithic 1913 Picatinny top rail
  - Recessed right ejection port, angled brass deflector, fluted steel bolt carrier (animated)
  - Folding bronze-anodized charging handle (animated with bolt), flat match trigger, serrated mag release
  - Skeletonized octagonal M-LOK handguard with top-45 deg cooling vents & side M-LOK slots
  - Brushed bronze barrel nut collar + aggressive 3-chamber ported tactical muzzle brake
  - Ergonomic stippled black polymer pistol grip & stubby vertical foregrip
  - Curved 35-round windowed 9mm magazine (animated) with visible brass cartridges & +5 gunmetal baseplate
  - Side-folding skeletonized triangle stock with scalloped cutouts, cheek riser, QD socket & ribbed buttpad
  - VOSS RD-1 micro red-dot optic on tall skeletonized riser mount (knurled turrets + optical lens glass)
  - LUMO 1000 left-side offset tactical flashlight + top rail pressure switch pad & looped cable
  - Folded low-profile front & rear backup iron sights
  - 2048x2048 procedural PBR Albedo / Normal / ORM maps + full skin/wrap finish metadata

Usage:
  "C:\\Program Files\\Blender Foundation\\Blender 5.2\\blender.exe" --background --python tools/build_cv9k.py
"""

import json
import math
import os
import struct
import zlib

import bpy
import bmesh
from mathutils import Matrix, Vector
import numpy as np

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
OUT_DIR = os.path.join(ROOT, "models", "weapons", "models", "cv9k")
os.makedirs(OUT_DIR, exist_ok=True)


# ---------------------------------------------------------------------------
# Pure-NumPy PNG & Procedural 1024x1024 PBR Texture Synthesis (Zero external deps!)
# ---------------------------------------------------------------------------

def _save_png_rgb(path, arr_u8):
    h, w, c = arr_u8.shape
    assert c == 3
    raw = b"".join(b"\x00" + arr_u8[y].tobytes() for y in range(h))
    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)
    ihdr = struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png)


def _noise_grid(h, w, scale, seed):
    rng = np.random.default_rng(seed)
    gh = max(2, h // scale)
    gw = max(2, w // scale)
    g = rng.random((gh, gw), dtype=np.float32)
    # Bilinear upsample purely in NumPy (fast & seamless)
    y = np.linspace(0, gh - 1e-4, h, dtype=np.float32)
    x = np.linspace(0, gw - 1e-4, w, dtype=np.float32)
    y0 = np.floor(y).astype(np.int32)
    x0 = np.floor(x).astype(np.int32)
    y1 = (y0 + 1) % gh
    x1 = (x0 + 1) % gw
    wy = (y - y0)[:, None]
    wx = (x - x0)[None, :]
    top = g[y0[:, None], x0[None, :]] * (1.0 - wx) + g[y0[:, None], x1[None, :]] * wx
    bot = g[y1[:, None], x0[None, :]] * (1.0 - wx) + g[y1[:, None], x1[None, :]] * wx
    return top * (1.0 - wy) + bot * wy


def _height_to_normal(height, strength=1.0):
    gx = np.roll(height, -1, axis=1) - np.roll(height, 1, axis=1)
    gy = np.roll(height, -1, axis=0) - np.roll(height, 1, axis=0)
    nx = -gx * strength
    ny = gy * strength  # OpenGL green-up (+Y up)
    nz = np.ones_like(height)
    ln = np.sqrt(nx * nx + ny * ny + nz * nz) + 1e-8
    out = np.stack([(nx / ln) * 0.5 + 0.5, (ny / ln) * 0.5 + 0.5, (nz / ln) * 0.5 + 0.5], axis=-1)
    return np.clip(out * 255.0 + 0.5, 0, 255).astype(np.uint8)


_FONT_5X7 = {
    "C": ["01110", "10001", "10000", "10000", "10000", "10001", "01110"],
    "V": ["10001", "10001", "10001", "10001", "10001", "01010", "00100"],
    "P": ["11110", "10001", "10001", "11110", "10000", "10000", "10000"],
    "9": ["01110", "10001", "10001", "01111", "00001", "10001", "01110"],
    "-": ["00000", "00000", "00000", "11111", "00000", "00000", "00000"],
    "K": ["10001", "10010", "10100", "11000", "10100", "10010", "10001"],
    " ": ["00000", "00000", "00000", "00000", "00000", "00000", "00000"],
}


def _stamp_text(img, text, x0, y0, px, col):
    cx = x0
    for ch in text:
        rows = _FONT_5X7.get(ch, _FONT_5X7[" "])
        for ry, row in enumerate(rows):
            for rx, bit in enumerate(row):
                if bit == "1":
                    img[y0 + ry * px:y0 + (ry + 1) * px, cx + rx * px:cx + (rx + 1) * px] = col
        cx += 6 * px


def generate_pbr_textures(out_dir):
    """Create crisp 1024x1024 PBR Albedo, Normal (green-up), and ORM (AO/Rough/Metal) maps."""
    S = 1024

    # 1. Gunmetal Black CNC-Anodized Receiver / Handguard / Stock / Mag Baseplate (NO flower icon!)
    n_fine = _noise_grid(S, S, 2, 101)
    n_med = _noise_grid(S, S, 12, 102)
    n_coarse = _noise_grid(S, S, 48, 103)
    # Anisotropic horizontal CNC milling brush lines
    brush = 0.5 * _noise_grid(S, S, 3, 104) + 0.5 * np.roll(_noise_grid(S, S, 3, 104), 2, axis=1)
    grain = 0.50 * n_fine + 0.30 * n_med + 0.20 * n_coarse

    # Rich Type-III anodized satin gunmetal-black (#424750) — clearly contrasts with deep matte-black polymer & hardware!
    gm_r = 0.255 + (grain - 0.5) * 0.036 + (brush - 0.5) * 0.018
    gm_g = 0.275 + (grain - 0.5) * 0.036 + (brush - 0.5) * 0.018
    gm_b = 0.308 + (grain - 0.5) * 0.040 + (brush - 0.5) * 0.018
    alb_gm = np.clip(np.stack([gm_r, gm_g, gm_b], axis=-1) * 255.0, 0, 255).astype(np.uint8)
    _save_png_rgb(os.path.join(out_dir, "cv9k_metal_albedo.png"), alb_gm)

    h_gm = grain * 0.55 + brush * 0.45
    _save_png_rgb(os.path.join(out_dir, "cv9k_metal_normal.png"), _height_to_normal(h_gm, strength=1.2))

    ao_gm = np.clip(0.94 + (n_coarse - 0.5) * 0.08, 0.78, 1.0)
    rough_gm = np.clip(0.36 + (grain - 0.5) * 0.09, 0.28, 0.46)
    metal_gm = np.clip(0.56 + (n_med - 0.5) * 0.08, 0.48, 0.66)
    orm_gm = np.clip(np.stack([ao_gm, rough_gm, metal_gm], axis=-1) * 255.0, 0, 255).astype(np.uint8)
    _save_png_rgb(os.path.join(out_dir, "cv9k_metal_orm.png"), orm_gm)

    # 2. Dedicated Receiver Side Decal Plate (crisp laser-etched "VP-9K" on gunmetal black, NO flower!)
    dec = alb_gm.copy()
    _stamp_text(dec, "VP-9K", 170, 120, 12, np.array([188, 195, 205], dtype=np.uint8))
    _save_png_rgb(os.path.join(out_dir, "cv9k_decal_albedo.png"), dec)

    # 3. Stippled Matte Black Tactical Polymer (Grip, Foregrip, Magazine, Cheek Riser, Buttpad)
    yy, xx = np.mgrid[0:S, 0:S].astype(np.float32)
    stip = np.sin((xx + yy) * 0.55) * np.sin((xx - yy) * 0.55)
    stip_n = _noise_grid(S, S, 2, 201)
    p_fine = _noise_grid(S, S, 6, 202)
    poly_h = 0.50 + 0.28 * stip + 0.22 * (stip_n - 0.5)
    poly_col = 0.088 + (poly_h - 0.5) * 0.025 + (p_fine - 0.5) * 0.015
    alb_poly = np.clip(np.stack([poly_col, poly_col * 1.02, poly_col * 1.06], axis=-1) * 255.0, 0, 255).astype(np.uint8)
    _save_png_rgb(os.path.join(out_dir, "cv9k_polymer_albedo.png"), alb_poly)
    _save_png_rgb(os.path.join(out_dir, "cv9k_polymer_normal.png"), _height_to_normal(poly_h, strength=2.6))
    orm_poly = np.clip(np.stack([
        np.clip(0.90 + (poly_h - 0.5) * 0.14, 0.72, 1.0),
        np.clip(0.74 + (p_fine - 0.5) * 0.10, 0.62, 0.86),
        np.full((S, S), 0.02, dtype=np.float32),
    ], axis=-1) * 255.0, 0, 255).astype(np.uint8)
    _save_png_rgb(os.path.join(out_dir, "cv9k_polymer_orm.png"), orm_poly)

    # 4. Satin Hard-Anodized Black Aluminum Hardware (VOSS RD-1 Optic, Muzzle Brake, LUMO 1000 Light, Sights)
    knurl = np.sin((xx + yy) * 0.40) * np.sin((xx - yy) * 0.40)
    h_hw = 0.5 + 0.10 * (n_fine - 0.5) + 0.06 * (n_med - 0.5) + 0.06 * knurl
    hw_v = 0.072 + (n_fine - 0.5) * 0.018 + (n_med - 0.5) * 0.016
    alb_hw = np.clip(np.stack([hw_v, hw_v * 1.03, hw_v * 1.08], axis=-1) * 255.0, 0, 255).astype(np.uint8)
    _save_png_rgb(os.path.join(out_dir, "cv9k_hardware_albedo.png"), alb_hw)
    _save_png_rgb(os.path.join(out_dir, "cv9k_hardware_normal.png"), _height_to_normal(h_hw, strength=1.2))
    orm_hw = np.clip(np.stack([
        np.clip(0.92 + (n_coarse - 0.5) * 0.08, 0.78, 1.0),
        np.clip(0.32 + (n_fine - 0.5) * 0.08, 0.24, 0.42),
        np.full((S, S), 0.88, dtype=np.float32),
    ], axis=-1) * 255.0, 0, 255).astype(np.uint8)
    _save_png_rgb(os.path.join(out_dir, "cv9k_hardware_orm.png"), orm_hw)

    # 5. Brushed Bronze/Copper Competition Hardware (Trigger, Mag Release, Charging Handle, Barrel Nut Collar)
    br_r = 0.68 + (brush - 0.5) * 0.08
    br_g = 0.43 + (brush - 0.5) * 0.06
    br_b = 0.24 + (brush - 0.5) * 0.04
    alb_br = np.clip(np.stack([br_r, br_g, br_b], axis=-1) * 255.0, 0, 255).astype(np.uint8)
    _save_png_rgb(os.path.join(out_dir, "cv9k_bronze_albedo.png"), alb_br)
    _save_png_rgb(os.path.join(out_dir, "cv9k_bronze_normal.png"), _height_to_normal(brush * 0.7 + n_fine * 0.3, strength=1.0))
    orm_br = np.clip(np.stack([
        np.full((S, S), 0.94, dtype=np.float32),
        np.clip(0.28 + (n_fine - 0.5) * 0.08, 0.20, 0.38),
        np.full((S, S), 0.94, dtype=np.float32),
    ], axis=-1) * 255.0, 0, 255).astype(np.uint8)
    _save_png_rgb(os.path.join(out_dir, "cv9k_bronze_orm.png"), orm_br)


# ---------------------------------------------------------------------------
# Blender 5.2 Geometry Helpers (All coordinates in Blender metres: +X right, +Y forward, +Z up)
# ---------------------------------------------------------------------------

class MeshBuilder:
    """Accumulates high-detail bmesh sub-parts grouped by (material_name, joint_index)."""

    def __init__(self):
        self.buckets = {}  # (mat, joint) -> list of bmesh objects

    def add_bm(self, mat, joint, bm, bevel=0.0, bevel_segs=2, smooth=False):
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces[:])
        if bevel > 0.0 and len(bm.edges) > 0:
            sharp = [e for e in bm.edges if len(e.link_faces) == 2 and e.calc_face_angle(0.0) > 0.35]
            if sharp:
                bmesh.ops.bevel(bm, geom=sharp, offset=bevel, segments=bevel_segs, affect='EDGES', clamp_overlap=True)
        for f in bm.faces:
            f.smooth = smooth
        self.buckets.setdefault((mat, joint), []).append(bm)

    def box(self, mat, joint, center, size, rot=(0.0, 0.0, 0.0), bevel=0.0012, bevel_segs=2):
        bm = bmesh.new()
        bmesh.ops.create_cube(bm, size=1.0)
        m = (Matrix.Translation(center)
             @ Matrix.Rotation(rot[2], 4, 'Z')
             @ Matrix.Rotation(rot[1], 4, 'Y')
             @ Matrix.Rotation(rot[0], 4, 'X')
             @ Matrix.Diagonal((size[0], size[1], size[2], 1.0)))
        bmesh.ops.transform(bm, matrix=m, verts=bm.verts[:])
        self.add_bm(mat, joint, bm, bevel=bevel, bevel_segs=bevel_segs, smooth=False)

    def prism_y(self, mat, joint, profile_xz, y0, y1, bevel=0.0010, bevel_segs=2):
        """Extrude a 2D (x, z) convex/chamfered polygon cleanly from y0 to y1."""
        bm = bmesh.new()
        front_v = [bm.verts.new((x, y0, z)) for (x, z) in profile_xz]
        back_v = [bm.verts.new((x, y1, z)) for (x, z) in profile_xz]
        bm.verts.ensure_lookup_table()
        bm.faces.new(front_v)
        bm.faces.new(list(reversed(back_v)))
        n = len(profile_xz)
        for i in range(n):
            j = (i + 1) % n
            bm.faces.new([front_v[i], back_v[i], back_v[j], front_v[j]])
        self.add_bm(mat, joint, bm, bevel=bevel, bevel_segs=bevel_segs, smooth=False)

    def prism_x(self, mat, joint, profile_yz, x0, x1, bevel=0.0010, bevel_segs=2):
        """Extrude a 2D (y, z) polygon cleanly from x0 to x1 (for contoured side silhouettes)."""
        bm = bmesh.new()
        left_v = [bm.verts.new((x0, y, z)) for (y, z) in profile_yz]
        right_v = [bm.verts.new((x1, y, z)) for (y, z) in profile_yz]
        bm.verts.ensure_lookup_table()
        bm.faces.new(list(reversed(left_v)))
        bm.faces.new(right_v)
        n = len(profile_yz)
        for i in range(n):
            j = (i + 1) % n
            bm.faces.new([left_v[i], left_v[j], right_v[j], right_v[i]])
        self.add_bm(mat, joint, bm, bevel=bevel, bevel_segs=bevel_segs, smooth=False)

    def cyl_y(self, mat, joint, x, z, y0, y1, r0, r1=None, segs=24, smooth=True, cap=True):
        if r1 is None:
            r1 = r0
        bm = bmesh.new()
        bmesh.ops.create_cone(
            bm, cap_ends=cap, cap_tris=False, segments=segs,
            radius1=r0, radius2=r1, depth=abs(y1 - y0)
        )
        # create_cone is along Z; rotate -90 deg around X so +Z -> +Y
        m = Matrix.Translation((x, 0.5 * (y0 + y1), z)) @ Matrix.Rotation(-math.pi * 0.5, 4, 'X')
        bmesh.ops.transform(bm, matrix=m, verts=bm.verts[:])
        self.add_bm(mat, joint, bm, bevel=0.0, smooth=smooth)

    def cyl_x(self, mat, joint, y, z, x0, x1, r0, r1=None, segs=20, smooth=True):
        if r1 is None:
            r1 = r0
        bm = bmesh.new()
        bmesh.ops.create_cone(
            bm, cap_ends=True, cap_tris=False, segments=segs,
            radius1=r0, radius2=r1, depth=abs(x1 - x0)
        )
        m = Matrix.Translation((0.5 * (x0 + x1), y, z)) @ Matrix.Rotation(math.pi * 0.5, 4, 'Y')
        bmesh.ops.transform(bm, matrix=m, verts=bm.verts[:])
        self.add_bm(mat, joint, bm, bevel=0.0, smooth=smooth)

    def cyl_z(self, mat, joint, x, y, z0, z1, r0, r1=None, segs=20, smooth=True):
        if r1 is None:
            r1 = r0
        bm = bmesh.new()
        bmesh.ops.create_cone(
            bm, cap_ends=True, cap_tris=False, segments=segs,
            radius1=r0, radius2=r1, depth=abs(z1 - z0)
        )
        m = Matrix.Translation((x, y, 0.5 * (z0 + z1)))
        bmesh.ops.transform(bm, matrix=m, verts=bm.verts[:])
        self.add_bm(mat, joint, bm, bevel=0.0, smooth=smooth)

    def tube_y(self, mat, joint, x, z, y0, y1, r_out, r_in, segs=28):
        """Hollow cylinder along Y (for optic housing, muzzle brake, flashlight bezel, handguard bore)."""
        bm = bmesh.new()
        o0, o1, i0, i1 = [], [], [], []
        for k in range(segs):
            a = 2.0 * math.pi * k / segs
            ca, sa = math.cos(a), math.sin(a)
            o0.append(bm.verts.new((x + ca * r_out, y0, z + sa * r_out)))
            o1.append(bm.verts.new((x + ca * r_out, y1, z + sa * r_out)))
            i0.append(bm.verts.new((x + ca * r_in, y0, z + sa * r_in)))
            i1.append(bm.verts.new((x + ca * r_in, y1, z + sa * r_in)))
        for k in range(segs):
            kn = (k + 1) % segs
            bm.faces.new([o0[k], o1[k], o1[kn], o0[kn]])
            bm.faces.new([i0[kn], i1[kn], i1[k], i0[k]])
            bm.faces.new([o0[k], o0[kn], i0[kn], i0[k]])
            bm.faces.new([o1[kn], o1[k], i1[k], i1[kn]])
        self.add_bm(mat, joint, bm, bevel=0.0, smooth=True)

    def loft_sections(self, mat, joint, sections, smooth=True, cap=True):
        """Loft a list of closed 3D rings (each ring same vertex count) into a smooth sculpted solid."""
        bm = bmesh.new()
        rings = [[bm.verts.new(p) for p in ring] for ring in sections]
        n = len(rings[0])
        for r_i in range(len(rings) - 1):
            a, b = rings[r_i], rings[r_i + 1]
            for k in range(n):
                kn = (k + 1) % n
                bm.faces.new([a[k], b[k], b[kn], a[kn]])
        if cap:
            bm.faces.new(list(reversed(rings[0])))
            bm.faces.new(rings[-1])
        self.add_bm(mat, joint, bm, bevel=0.0, smooth=smooth)


def _rounded_rect_ring(cx, cy, cz, rx, ry, angle_x=0.0, segs_corner=3, n_override=None):
    """Return a 16-point rounded rectangle ring centered at (cx,cy,cz), tilted by angle_x around X."""
    pts_2d = []
    cr = min(rx, ry) * 0.35
    corners = [
        (rx - cr, ry - cr, 0.0),
        (-rx + cr, ry - cr, math.pi * 0.5),
        (-rx + cr, -ry + cr, math.pi),
        (rx - cr, -ry + cr, math.pi * 1.5),
    ]
    for (ox, oy, a0) in corners:
        for s in range(segs_corner + 1):
            a = a0 + (math.pi * 0.5) * (s / segs_corner)
            pts_2d.append((ox + math.cos(a) * cr, oy + math.sin(a) * cr))
    ca, sa = math.cos(angle_x), math.sin(angle_x)
    out = []
    for (px, py) in pts_2d:
        out.append((cx + px, cy + py * ca, cz + py * sa))
    return out


# ---------------------------------------------------------------------------
# Build Every Anatomical Part of the CV9-K
# ---------------------------------------------------------------------------

def build_cv9k_geometry():
    mb = MeshBuilder()

    # Joint indices matching Vectorpoint weapon skinning:
    J_BODY = 0  # root
    J_BOLT = 1  # charging_handle (bolt carrier + folding bronze charging handle)
    J_MAG = 2   # magazine (curved 9mm mag + brass rounds + gunmetal +5 baseplate)

    # =========================================================================
    # 1. UPPER RECEIVER & MONOLITHIC 1913 PICATINNY TOP RAIL (Gunmetal Black)
    # =========================================================================
    # Octagonal/chamfered CNC upper receiver cross-section (y = -0.022 .. +0.206)
    # Left wall & top-rear section are solid; right side has recessed ejection port window at y = 0.108..0.168
    upper_prof = [
        (-0.0145, 0.032), (0.0145, 0.032),
        (0.0195, 0.025), (0.0195, 0.002),
        (0.0175, -0.002), (-0.0175, -0.002),
        (-0.0195, 0.002), (-0.0195, 0.025),
    ]
    # Rear solid upper receiver behind ejection port
    mb.prism_y("cv9k_gunmetal", J_BODY, upper_prof, -0.022, 0.106, bevel=0.0012, bevel_segs=2)
    # Ejection port span (y = 0.106 .. 0.172): top bridge, left wall, and bottom rail leaving open right window!
    mb.box("cv9k_gunmetal", J_BODY, (-0.010, 0.139, 0.015), (0.018, 0.068, 0.034), bevel=0.0010)
    mb.box("cv9k_gunmetal", J_BODY, (0.003, 0.139, 0.0295), (0.032, 0.068, 0.0065), bevel=0.0008)
    mb.box("cv9k_gunmetal", J_BODY, (0.003, 0.139, 0.0005), (0.034, 0.068, 0.0065), bevel=0.0008)
    # Sculpted triangular brass deflector right behind ejection port on +X side
    mb.prism_y("cv9k_gunmetal", J_BODY,
               [(0.0185, 0.005), (0.0255, 0.011), (0.0255, 0.018), (0.0185, 0.024)],
               0.088, 0.106, bevel=0.0012)
    # Forward upper bridge (y = 0.170 .. 0.212) with charging handle track slot on +X side
    mb.box("cv9k_gunmetal", J_BODY, (-0.006, 0.191, 0.015), (0.026, 0.044, 0.034), bevel=0.0010)
    mb.box("cv9k_gunmetal", J_BODY, (0.013, 0.191, 0.028), (0.013, 0.044, 0.009), bevel=0.0008)
    mb.box("cv9k_gunmetal", J_BODY, (0.013, 0.191, 0.004), (0.013, 0.044, 0.013), bevel=0.0008)
    # Sleek upper side fluting bevel strips & right nameplate decal plate (CV9-K)
    mb.box("cv9k_decal", J_BODY, (0.0198, 0.042, 0.015), (0.0016, 0.082, 0.016), bevel=0.0005)
    mb.box("cv9k_gunmetal", J_BODY, (-0.0198, 0.068, 0.015), (0.0016, 0.115, 0.015), bevel=0.0006)
    # Machined rear angled serrations (3 crisp ribs on upper rear)
    for k in range(3):
        mb.box("cv9k_gunmetal", J_BODY, (0.0200, -0.008 + k * 0.006, 0.016), (0.0015, 0.0028, 0.016),
               rot=(0.28, 0.0, 0.0), bevel=0.0004)
        mb.box("cv9k_gunmetal", J_BODY, (-0.0200, -0.008 + k * 0.006, 0.016), (0.0015, 0.0028, 0.016),
               rot=(0.28, 0.0, 0.0), bevel=0.0004)
    # Rear QD sling socket on upper receiver
    mb.cyl_x("cv9k_hardware", J_BODY, -0.015, 0.015, -0.0215, 0.0215, 0.0062, segs=18)
    mb.cyl_x("cv9k_polymer", J_BODY, -0.015, 0.015, -0.0220, 0.0220, 0.0038, segs=16)

    # Monolithic Full-Length 1913 Picatinny Top Rail (29 beveled recoil lugs from y = -0.016 to +0.342)
    rail_base = [(-0.0090, 0.0315), (0.0090, 0.0315), (0.0108, 0.0345), (0.0108, 0.0355), (-0.0108, 0.0355), (-0.0108, 0.0345)]
    mb.prism_y("cv9k_gunmetal", J_BODY, rail_base, -0.018, 0.344, bevel=0.0005, bevel_segs=1)
    for i in range(29):
        ry = -0.012 + i * 0.0122
        mb.box("cv9k_gunmetal", J_BODY, (0.0, ry, 0.0372), (0.0212, 0.0062, 0.0036), bevel=0.0005, bevel_segs=1)

    # =========================================================================
    # 2. LOWER RECEIVER, FLARED COMPETITION MAGWELL & CONTROLS (NO FLOWER!)
    # =========================================================================
    # Main sculpted lower receiver body (y = -0.020 .. +0.188, z = -0.032 .. 0.000)
    mb.box("cv9k_gunmetal", J_BODY, (0.0, 0.082, -0.014), (0.034, 0.204, 0.029), bevel=0.0018, bevel_segs=2)
    # Clean recessed billet panel on lower receiver sides (where flower used to be — pure machined gunmetal!)
    mb.box("cv9k_gunmetal", J_BODY, (0.0, 0.145, -0.044), (0.035, 0.062, 0.044), bevel=0.0022, bevel_segs=2)
    # Flared competition magwell funnel collar at bottom
    flare_prof = [
        (-0.022, -0.069), (0.022, -0.069),
        (0.0185, -0.058), (-0.0185, -0.058),
    ]
    mb.prism_y("cv9k_gunmetal", J_BODY, flare_prof, 0.112, 0.178, bevel=0.0012, bevel_segs=2)
    # 8 crisp horizontal front grip serrations on the front face of the magwell (y = 0.176)
    for s in range(8):
        sz = -0.062 + s * 0.0046
        mb.box("cv9k_gunmetal", J_BODY, (0.0, 0.1768, sz), (0.028, 0.0032, 0.0024), bevel=0.0005)
    # Sculpted integrated trigger guard loop
    mb.box("cv9k_gunmetal", J_BODY, (0.0, 0.084, -0.055), (0.017, 0.062, 0.0075), bevel=0.0016)
    mb.box("cv9k_gunmetal", J_BODY, (0.0, 0.054, -0.040), (0.017, 0.010, 0.030), rot=(0.35, 0.0, 0.0), bevel=0.0014)
    mb.box("cv9k_gunmetal", J_BODY, (0.0, 0.114, -0.042), (0.017, 0.010, 0.028), rot=(-0.22, 0.0, 0.0), bevel=0.0014)
    # Front receiver pivot lug
    mb.cyl_x("cv9k_gunmetal", J_BODY, 0.184, -0.018, -0.019, 0.019, 0.0115, segs=20)
    mb.cyl_x("cv9k_hardware", J_BODY, 0.184, -0.018, -0.0205, 0.0205, 0.0060, segs=18)
    # Rear takedown pin & trigger pins (matte black Torx/hex)
    for (py, pz, pr) in [(-0.010, -0.015, 0.0052), (0.072, -0.018, 0.0030), (0.095, -0.012, 0.0030)]:
        mb.cyl_x("cv9k_hardware", J_BODY, py, pz, -0.0188, 0.0188, pr, segs=16)
    # Ambidextrous fire selector switch (matte black paddle + bronze center ring)
    for sx in (-1.0, 1.0):
        mb.cyl_x("cv9k_hardware", J_BODY, 0.040, -0.014, sx * 0.017, sx * 0.0225, 0.0068, segs=18)
        mb.cyl_x("cv9k_bronze", J_BODY, 0.040, -0.014, sx * 0.0215, sx * 0.0232, 0.0042, segs=16)
        mb.box("cv9k_hardware", J_BODY, (sx * 0.0215, 0.048, -0.012), (0.0045, 0.016, 0.0060),
               rot=(0.24, 0.0, 0.0), bevel=0.0008)
    # Bronze competition flat match trigger (ribbed face, vertical blade)
    mb.box("cv9k_bronze", J_BODY, (0.0, 0.088, -0.038), (0.0068, 0.0062, 0.026), rot=(-0.10, 0.0, 0.0), bevel=0.0008)
    mb.box("cv9k_hardware", J_BODY, (0.0, 0.085, -0.036), (0.0030, 0.0040, 0.018), rot=(-0.10, 0.0, 0.0), bevel=0.0004)
    # Round horizontally-serrated bronze magazine release button (both sides)
    mb.cyl_x("cv9k_bronze", J_BODY, 0.112, -0.016, -0.0205, 0.0205, 0.0064, segs=22)
    for r in range(-2, 3):
        mb.box("cv9k_hardware", J_BODY, (0.0206, 0.112, -0.016 + r * 0.0019), (0.0010, 0.0092, 0.0007), bevel=0.0)
        mb.box("cv9k_hardware", J_BODY, (-0.0206, 0.112, -0.016 + r * 0.0019), (0.0010, 0.0092, 0.0007), bevel=0.0)

    # =========================================================================
    # 3. BOLT CARRIER & FOLDING BRONZE CHARGING HANDLE (J_BOLT — Animated!)
    # =========================================================================
    # Fluted chrome/steel cylindrical bolt carrier visible through right ejection port
    mb.cyl_y("cv9k_bolt", J_BOLT, 0.003, 0.015, 0.095, 0.180, 0.0122, segs=24)
    # Recessed black steel extractor claw along outer right side of bolt
    mb.box("cv9k_hardware", J_BOLT, (0.0152, 0.140, 0.016), (0.0036, 0.044, 0.0062), bevel=0.0006)
    # Forward bolt charging rod + sculpted folding bronze charging handle on right (+X)
    mb.cyl_y("cv9k_hardware", J_BOLT, 0.008, 0.016, 0.175, 0.228, 0.0042, segs=14)
    mb.box("cv9k_hardware", J_BOLT, (0.019, 0.220, 0.016), (0.011, 0.0075, 0.0055), bevel=0.0006)
    mb.box("cv9k_bronze", J_BOLT, (0.030, 0.214, 0.016), (0.017, 0.010, 0.0095),
           rot=(0.0, 0.0, -0.38), bevel=0.0016, bevel_segs=2)

    # =========================================================================
    # 4. SKELETONIZED OCTAGONAL M-LOK HANDGUARD (y = 0.205 .. 0.348)
    # =========================================================================
    # Built as a real hollow octagonal cage with open top-45 deg vents & elongated M-LOK side slots!
    # Solid front & rear handguard collar rings (hollow octagons)
    for (ya, yb) in [(0.202, 0.222), (0.334, 0.350)]:
        # Top, bottom, left, right + 4 diagonal walls forming crisp hollow octagonal ring
        mb.box("cv9k_gunmetal", J_BODY, (0.0, 0.5 * (ya + yb), 0.0295), (0.024, yb - ya, 0.0055), bevel=0.0008)
        mb.box("cv9k_gunmetal", J_BODY, (0.0, 0.5 * (ya + yb), -0.0255), (0.024, yb - ya, 0.0060), bevel=0.0008)
        for sx in (-1.0, 1.0):
            mb.box("cv9k_gunmetal", J_BODY, (sx * 0.0205, 0.5 * (ya + yb), 0.002), (0.0052, yb - ya, 0.026), bevel=0.0008)
            mb.box("cv9k_gunmetal", J_BODY, (sx * 0.0158, 0.5 * (ya + yb), 0.0218), (0.0052, yb - ya, 0.0155),
                   rot=(0.0, sx * 0.785, 0.0), bevel=0.0008)
            mb.box("cv9k_gunmetal", J_BODY, (sx * 0.0158, 0.5 * (ya + yb), -0.0178), (0.0052, yb - ya, 0.0155),
                   rot=(0.0, -sx * 0.785, 0.0), bevel=0.0008)

    # Longitudinal top/bottom & side rails along handguard length (y = 0.220 .. 0.336)
    mb.box("cv9k_gunmetal", J_BODY, (0.0, 0.278, 0.0295), (0.024, 0.118, 0.0055), bevel=0.0008)
    mb.box("cv9k_gunmetal", J_BODY, (0.0, 0.278, -0.0255), (0.024, 0.118, 0.0065), bevel=0.0008)
    for sx in (-1.0, 1.0):
        # Upper & lower side horizontal ribs framing the elongated M-LOK slots
        mb.box("cv9k_gunmetal", J_BODY, (sx * 0.0205, 0.278, 0.0115), (0.0050, 0.118, 0.0075), bevel=0.0008)
        mb.box("cv9k_gunmetal", J_BODY, (sx * 0.0205, 0.278, -0.0085), (0.0050, 0.118, 0.0075), bevel=0.0008)
        # Lower 45 deg diagonal rail bar
        mb.box("cv9k_gunmetal", J_BODY, (sx * 0.0158, 0.278, -0.0178), (0.0050, 0.118, 0.0135),
               rot=(0.0, -sx * 0.785, 0.0), bevel=0.0008)
        # Vertical bridge pillars between M-LOK side slots (creates 2 crisp open M-LOK slots per side!)
        for py in (0.244, 0.280, 0.316):
            mb.box("cv9k_gunmetal", J_BODY, (sx * 0.0205, py, 0.0015), (0.0050, 0.010, 0.015), bevel=0.0007)
        # Upper 45 deg cooling vent pillars (creates 4 crisp open top-angle cooling ports per side!)
        for vy in (0.236, 0.260, 0.284, 0.308, 0.330):
            mb.box("cv9k_gunmetal", J_BODY, (sx * 0.0158, vy, 0.0218), (0.0050, 0.0085, 0.0155),
                   rot=(0.0, sx * 0.785, 0.0), bevel=0.0007)
        # Dark recessed hex mounting screws at handguard-to-receiver junction
        for sz in (-0.010, 0.008):
            mb.cyl_x("cv9k_hardware", J_BODY, 0.212, sz, sx * 0.0185, sx * 0.0232, 0.0036, segs=14)

    # =========================================================================
    # 5. BARREL, BRONZE COLLAR & 3-CHAMBER TACTICAL MUZZLE BRAKE
    # =========================================================================
    # Inner heavy 9mm steel barrel (visible through handguard vents!)
    mb.cyl_y("cv9k_hardware", J_BODY, 0.0, 0.002, 0.180, 0.362, 0.0090, segs=24)
    # Brushed bronze/copper stepped barrel nut & locking collar emerging from front of handguard
    mb.cyl_y("cv9k_bronze", J_BODY, 0.0, 0.002, 0.326, 0.362, 0.0124, 0.0120, segs=28)
    mb.cyl_y("cv9k_hardware", J_BODY, 0.0, 0.002, 0.354, 0.366, 0.0128, segs=28)
    mb.cyl_y("cv9k_bronze", J_BODY, 0.0, 0.002, 0.363, 0.367, 0.0132, segs=28)  # bronze locking ring accent
    # Aggressive 3-chamber ported tactical muzzle brake / compensator (y = 0.366 .. 0.415)
    mb.tube_y("cv9k_hardware", J_BODY, 0.0, 0.002, 0.366, 0.414, 0.0132, 0.0062, segs=28)
    # 4 heavy baffle rings creating 3 distinct side gas chambers & crown ribs
    for by in (0.371, 0.384, 0.397, 0.410):
        mb.tube_y("cv9k_hardware", J_BODY, 0.0, 0.002, by - 0.0032, by + 0.0032, 0.0144, 0.0056, segs=24)
    # Recessed dark port slots on top & sides of compensator
    for cy in (0.3775, 0.3905, 0.4035):
        mb.box("cv9k_polymer", J_BODY, (0.0, cy, 0.002), (0.0272, 0.0065, 0.0085), bevel=0.0004)
        mb.box("cv9k_polymer", J_BODY, (0.0, cy, 0.0125), (0.0055, 0.0060, 0.0040), bevel=0.0004)

    # =========================================================================
    # 6. ERGONOMIC STIPPLED PISTOL GRIP & STUBBY VERTICAL FOREGRIP
    # =========================================================================
    # Swept ergonomic pistol grip lofted smoothly from receiver base down to flared heel
    grip_secs = [
        _rounded_rect_ring(0.0, 0.025, -0.024, 0.0155, 0.0260, angle_x=-0.26),
        _rounded_rect_ring(0.0, 0.018, -0.048, 0.0150, 0.0235, angle_x=-0.30),
        _rounded_rect_ring(0.0, 0.008, -0.078, 0.0162, 0.0245, angle_x=-0.30),
        _rounded_rect_ring(0.0, -0.002, -0.112, 0.0158, 0.0240, angle_x=-0.28),
        _rounded_rect_ring(0.0, -0.008, -0.134, 0.0168, 0.0262, angle_x=-0.20),
        _rounded_rect_ring(0.0, -0.009, -0.140, 0.0152, 0.0245, angle_x=-0.18),
    ]
    mb.loft_sections("cv9k_polymer", J_BODY, grip_secs, smooth=True, cap=True)
    # Curved beaver-tail web joining rear of grip to lower receiver
    mb.box("cv9k_polymer", J_BODY, (0.0, -0.004, -0.028), (0.024, 0.030, 0.016), rot=(0.25, 0.0, 0.0), bevel=0.003)

    # Stubby vertical foregrip under M-LOK handguard (y = 0.256, z = -0.029 .. -0.118)
    mb.box("cv9k_hardware", J_BODY, (0.0, 0.256, -0.032), (0.025, 0.046, 0.011), bevel=0.0018)
    fg_secs = [
        _rounded_rect_ring(0.0, 0.256, -0.036, 0.0145, 0.0220, angle_x=0.0),
        _rounded_rect_ring(0.0, 0.257, -0.056, 0.0140, 0.0175, angle_x=0.04),
        _rounded_rect_ring(0.0, 0.256, -0.084, 0.0145, 0.0172, angle_x=0.03),
        _rounded_rect_ring(0.0, 0.255, -0.110, 0.0158, 0.0195, angle_x=0.0),
        _rounded_rect_ring(0.0, 0.255, -0.118, 0.0145, 0.0180, angle_x=0.0),
    ]
    mb.loft_sections("cv9k_polymer", J_BODY, fg_secs, smooth=True, cap=True)

    # =========================================================================
    # 7. CURVED 35-ROUND WINDOWED 9MM MAGAZINE (J_MAG — Animated on Reload!)
    # =========================================================================
    # Forward-curved magazine body sweeping cleanly downward from magwell (z = -0.045 .. -0.224)
    mag_secs = []
    n_seg = 9
    for k in range(n_seg):
        u = k / (n_seg - 1)
        mz = -0.042 - u * 0.184
        # Authentic forward MP5/MPX/CV9 curve: leans gently forward as it goes down
        my = 0.145 + 0.006 * u + 0.026 * (u * u)
        ang = 0.06 + 0.24 * u
        mag_secs.append(_rounded_rect_ring(0.0, my, mz, 0.0124, 0.0225, angle_x=ang))
    mb.loft_sections("cv9k_polymer", J_MAG, mag_secs, smooth=True, cap=True)

    # Front tactile horizontal ribs along curved magazine spine
    for k in range(18):
        u = 0.16 + 0.78 * (k / 17.0)
        mz = -0.042 - u * 0.184
        my = 0.145 + 0.006 * u + 0.026 * (u * u) + 0.0222
        ang = 0.06 + 0.24 * u
        mb.box("cv9k_polymer", J_MAG, (0.0, my, mz), (0.0155, 0.0028, 0.0034), rot=(ang, 0.0, 0.0), bevel=0.0005)

    # Recessed witness slot & 7 gleaming brass 9x19mm cartridges visible along both magazine sides!
    for k in range(7):
        u = 0.26 + 0.58 * (k / 6.0)
        mz = -0.042 - u * 0.184
        my = 0.145 + 0.006 * u + 0.026 * (u * u) - 0.003
        # Dark recessed witness channel
        mb.box("cv9k_hardware", J_MAG, (0.0, my, mz), (0.0254, 0.0115, 0.0135), bevel=0.0004)
        # Gleaming brass 9mm round peering out of witness window on both sides
        mb.cyl_y("cv9k_ammo", J_MAG, 0.0, mz, my - 0.009, my + 0.009, 0.0044, segs=12)
        for sx in (-1.0, 1.0):
            mb.cyl_y("cv9k_ammo", J_MAG, sx * 0.0092, mz, my - 0.004, my + 0.006, 0.0038, segs=12)

    # Extended +5 CNC-machined gunmetal black aluminum magazine baseplate (NO flower icon!)
    mb.box("cv9k_gunmetal", J_MAG, (0.0, 0.180, -0.232), (0.0295, 0.052, 0.020), rot=(0.28, 0.0, 0.0), bevel=0.0020)
    mb.box("cv9k_polymer", J_MAG, (0.0, 0.182, -0.242), (0.025, 0.046, 0.0035), rot=(0.28, 0.0, 0.0), bevel=0.0008)
    # 3 crisp machined vertical grip grooves on sides of +5 baseplate
    for g in range(3):
        for sx in (-1.0, 1.0):
            mb.box("cv9k_hardware", J_MAG, (sx * 0.0150, 0.172 + g * 0.0055, -0.231), (0.0012, 0.0022, 0.013),
                   rot=(0.28, 0.0, 0.0), bevel=0.0003)

    # =========================================================================
    # 8. SKELETONIZED SIDE-FOLDING TRIANGLE STOCK (Gunmetal + Black Cheek Riser & Buttpad)
    # =========================================================================
    # Rear steel folding hinge block bolted to receiver backplate (y = -0.052 .. -0.020)
    mb.box("cv9k_hardware", J_BODY, (0.0, -0.032, 0.000), (0.032, 0.022, 0.052), bevel=0.0016)
    mb.cyl_z("cv9k_hardware", J_BODY, 0.017, -0.040, -0.024, 0.024, 0.0062, segs=18)
    # Stock hinge neck & bronze release button
    mb.box("cv9k_gunmetal", J_BODY, (0.0, -0.068, 0.006), (0.026, 0.048, 0.028), bevel=0.0018)
    mb.cyl_x("cv9k_bronze", J_BODY, -0.068, 0.006, -0.0142, 0.0142, 0.0065, segs=18)

    # Upper horizontal triangle stock strut (y = -0.234 .. -0.088, z = +0.012 .. +0.024)
    mb.box("cv9k_gunmetal", J_BODY, (0.0, -0.161, 0.017), (0.020, 0.150, 0.016), bevel=0.0018)
    # Contoured matte black polymer cheek riser bolted over top stock strut
    mb.box("cv9k_polymer", J_BODY, (0.0, -0.152, 0.025), (0.027, 0.108, 0.013), bevel=0.0032, bevel_segs=3)
    for cx in (-1.0, 1.0):
        for cy in (-0.114, -0.192):
            mb.box("cv9k_hardware", J_BODY, (cx * 0.0125, cy, 0.017), (0.004, 0.014, 0.015), bevel=0.0008)
            mb.cyl_x("cv9k_bronze", J_BODY, cy, 0.017, cx * 0.014, cx * 0.0155, 0.0024, segs=12)
    # Scalloped weight-reduction holes along upper & lower triangle struts
    for k in range(5):
        hy = -0.125 - k * 0.014
        mb.cyl_x("cv9k_hardware", J_BODY, hy, 0.017, -0.0110, 0.0110, 0.0040, segs=14)
    # Lower angled diagonal triangle strut (y = -0.084, z = -0.004 -> y = -0.234, z = -0.072)
    mb.box("cv9k_gunmetal", J_BODY, (0.0, -0.159, -0.038), (0.019, 0.168, 0.015),
           rot=(0.425, 0.0, 0.0), bevel=0.0018)
    for k in range(6):
        u = (k + 0.5) / 6.0
        mb.cyl_x("cv9k_hardware", J_BODY, -0.095 - u * 0.125, -0.011 - u * 0.056, -0.0105, 0.0105, 0.0038, segs=14)
    # Rear vertical stock spine connecting upper & lower struts + rear QD sling cup
    mb.box("cv9k_gunmetal", J_BODY, (0.0, -0.228, -0.026), (0.022, 0.020, 0.106), bevel=0.0018)
    mb.cyl_x("cv9k_hardware", J_BODY, -0.226, -0.068, -0.0125, 0.0125, 0.0058, segs=16)
    # Thick horizontally ribbed matte-black rubber buttpad
    mb.box("cv9k_polymer", J_BODY, (0.0, -0.242, -0.026), (0.029, 0.015, 0.118), bevel=0.0030, bevel_segs=2)
    for r in range(11):
        rz = -0.078 + r * 0.0104
        mb.box("cv9k_polymer", J_BODY, (0.0, -0.2495, rz), (0.025, 0.004, 0.0045), bevel=0.0006)

    # =========================================================================
    # 9. VOSS RD-1 MICRO RED-DOT OPTIC ON TALL SKELETONIZED RISER MOUNT
    # =========================================================================
    # Clamp base gripping top Picatinny rail (y = 0.098 .. 0.148, z = 0.037 .. 0.048)
    mb.box("cv9k_hardware", J_BODY, (0.0, 0.123, 0.0425), (0.028, 0.050, 0.012), bevel=0.0012)
    for cy in (0.108, 0.138):
        mb.cyl_x("cv9k_hardware", J_BODY, cy, 0.0425, -0.0158, 0.0158, 0.0042, segs=14)
    # Tall skeletonized dual-pillar riser legs (leaves open see-through window below optic!)
    mb.box("cv9k_hardware", J_BODY, (0.0, 0.106, 0.058), (0.020, 0.011, 0.022), bevel=0.0010)
    mb.box("cv9k_hardware", J_BODY, (0.0, 0.140, 0.058), (0.020, 0.011, 0.022), bevel=0.0010)
    # Upper optic cradle saddle (kept cleanly below the widened optical bore)
    mb.box("cv9k_hardware", J_BODY, (0.0, 0.123, 0.0695), (0.026, 0.048, 0.0075), bevel=0.0012)
    # VOSS RD-1 compact micro red-dot body centered on z = 0.090 (thin bezel + wide hollow bore for crisp ADS sight picture!)
    mb.tube_y("cv9k_hardware", J_BODY, 0.0, 0.090, 0.102, 0.146, 0.0176, 0.0158, segs=36)
    # Stepped front & rear thin bevel rings
    mb.tube_y("cv9k_hardware", J_BODY, 0.0, 0.090, 0.138, 0.148, 0.0182, 0.0160, segs=36)
    mb.tube_y("cv9k_hardware", J_BODY, 0.0, 0.090, 0.100, 0.108, 0.0180, 0.0160, segs=36)
    # Knurled top elevation turret & right windage turret (strictly outside inner bore r=0.0160)
    mb.cyl_z("cv9k_hardware", J_BODY, 0.0, 0.124, 0.1072, 0.1145, 0.0074, segs=24)
    mb.cyl_z("cv9k_hardware", J_BODY, 0.0, 0.124, 0.1135, 0.1162, 0.0064, segs=24)
    mb.cyl_x("cv9k_hardware", J_BODY, 0.124, 0.090, 0.0172, 0.0245, 0.0074, segs=24)
    mb.cyl_x("cv9k_hardware", J_BODY, 0.124, 0.090, 0.0235, 0.0260, 0.0064, segs=24)
    # Left illumination rheostat dial
    mb.cyl_x("cv9k_hardware", J_BODY, 0.126, 0.092, -0.0225, -0.0170, 0.0062, segs=20)
    # Optical glass lens discs (materials named *_lens_rear / *_lens_front -> clear in 1P ADS, coated in 3P/Loadout!)
    mb.cyl_y("cv9k_lens_rear", J_BODY, 0.0, 0.090, 0.1035, 0.1045, 0.0157, segs=32)
    mb.cyl_y("cv9k_lens_front", J_BODY, 0.0, 0.090, 0.1435, 0.1445, 0.0158, segs=32)

    # =========================================================================
    # 10. LUMO 1000 TACTICAL WEAPON LIGHT + TOP PRESSURE PAD + FOLDED IRON SIGHTS
    # =========================================================================
    # Left-side 45 deg offset rail bracket (x = -0.028, y = 0.295, z = 0.022)
    mb.box("cv9k_hardware", J_BODY, (-0.019, 0.296, 0.028), (0.016, 0.028, 0.009),
           rot=(0.0, 0.72, 0.0), bevel=0.0010)
    # Flashlight tailcap, main body tube, cooling fins, crenelated front bezel & parabolic lens
    mb.cyl_y("cv9k_hardware", J_BODY, -0.030, 0.022, 0.258, 0.342, 0.0125, segs=24)
    mb.cyl_y("cv9k_hardware", J_BODY, -0.030, 0.022, 0.332, 0.360, 0.0152, segs=28)
    mb.tube_y("cv9k_hardware", J_BODY, -0.030, 0.022, 0.354, 0.365, 0.0158, 0.0128, segs=28)
    mb.cyl_y("cv9k_bolt", J_BODY, -0.030, 0.022, 0.356, 0.358, 0.0125, segs=24)  # reflective LED dish
    # Remote pressure switch pad mounted on top Picatinny rail ahead of optic + curved rubber cable
    mb.box("cv9k_polymer", J_BODY, (0.0, 0.232, 0.0415), (0.023, 0.058, 0.0075), bevel=0.0014)
    mb.box("cv9k_hardware", J_BODY, (0.0, 0.232, 0.0450), (0.015, 0.042, 0.0022), bevel=0.0005)
    # Looped rubber wire from pressure pad back/left to weapon light tailcap
    cable_pts = [
        (0.0, 0.204, 0.042), (-0.014, 0.200, 0.042), (-0.028, 0.214, 0.036),
        (-0.032, 0.236, 0.028), (-0.030, 0.258, 0.022),
    ]
    for k in range(len(cable_pts) - 1):
        p0, p1 = Vector(cable_pts[k]), Vector(cable_pts[k + 1])
        mid = (p0 + p1) * 0.5
        d = p1 - p0
        ln = d.length
        bm = bmesh.new()
        bmesh.ops.create_cone(bm, cap_ends=True, segments=10, radius1=0.0021, radius2=0.0021, depth=ln + 0.002)
        q = Vector((0, 0, 1)).rotation_difference(d.normalized())
        bmesh.ops.transform(bm, matrix=Matrix.Translation(mid) @ q.to_matrix().to_4x4(), verts=bm.verts[:])
        mb.add_bm("cv9k_polymer", J_BODY, bm, smooth=True)

    # Folded low-profile backup flip-up iron sights on top rail (rear & front)
    mb.box("cv9k_hardware", J_BODY, (0.0, 0.010, 0.0435), (0.026, 0.034, 0.011), bevel=0.0014)
    mb.box("cv9k_hardware", J_BODY, (0.0, 0.318, 0.0440), (0.025, 0.038, 0.012), bevel=0.0014)
    mb.cyl_x("cv9k_bolt", J_BODY, 0.330, 0.049, -0.007, 0.007, 0.0030, segs=12)  # front sight spring coil

    return mb


# ---------------------------------------------------------------------------
# Export to Blender .blend + Vectorpoint glTF 2.0 (.gltf + .bin)
# ---------------------------------------------------------------------------

def box_project_uv(pos, nrm, scale=4.5):
    ax, ay, az = abs(nrm[0]), abs(nrm[1]), abs(nrm[2])
    if ax >= ay and ax >= az:
        return (pos[1] * scale + 0.5, pos[2] * scale + 0.5)
    elif ay >= ax and ay >= az:
        return (pos[0] * scale + 0.5, pos[2] * scale + 0.5)
    else:
        return (pos[0] * scale + 0.5, pos[1] * scale + 0.5)


def decal_uv(pos):
    """Map the right receiver nameplate cleanly onto the CV9-K engraving region."""
    u = (pos[1] - 0.001) / 0.082
    v = 1.0 - (pos[2] - 0.007) / 0.016
    return (0.12 + u * 0.42, 0.08 + v * 0.22)


def bl_to_gltf(v):
    """Convert Blender Z-up (+X right, +Y forward, +Z up) -> glTF Y-up (-X right, +Y up, +Z forward), det=+1."""
    return (-float(v[0]), float(v[2]), float(v[1]))


def main():
    print("=== Building Ultra-Realistic Gunmetal Black CV9-K in Blender 5.2 ===")
    bpy.ops.wm.read_factory_settings(use_empty=True)

    generate_pbr_textures(OUT_DIR)
    print("  Generated 1024x1024 PBR Albedo / Normal / ORM textures (NO flower icon).")

    mb = build_cv9k_geometry()

    # Create clean Blender scene objects for saving cv9k.blend AND collect triangulated glTF primitives
    mat_defs = {
        "cv9k_gunmetal": {
            "albedo": "cv9k_metal_albedo.png", "normal": "cv9k_metal_normal.png", "orm": "cv9k_metal_orm.png",
            "rough": 0.36, "metal": 0.56, "finish": True, "ref": 0.27, "ref_paint": 0.27, "alpha": 1.0,
        },
        "cv9k_decal": {
            "albedo": "cv9k_decal_albedo.png", "normal": "cv9k_metal_normal.png", "orm": "cv9k_metal_orm.png",
            "rough": 0.36, "metal": 0.56, "finish": True, "ref": 0.27, "ref_paint": 0.27, "alpha": 1.0,
        },
        "cv9k_polymer": {
            "albedo": "cv9k_polymer_albedo.png", "normal": "cv9k_polymer_normal.png", "orm": "cv9k_polymer_orm.png",
            "rough": 0.74, "metal": 0.02, "finish": False, "ref": 0.10, "ref_paint": 0.10, "alpha": 1.0,
        },
        "cv9k_hardware": {
            "albedo": "cv9k_hardware_albedo.png", "normal": "cv9k_hardware_normal.png", "orm": "cv9k_hardware_orm.png",
            "rough": 0.32, "metal": 0.88, "finish": False, "ref": 0.10, "ref_paint": 0.10, "alpha": 1.0,
        },
        "cv9k_bronze": {
            "albedo": "cv9k_bronze_albedo.png", "normal": "cv9k_bronze_normal.png", "orm": "cv9k_bronze_orm.png",
            "rough": 0.28, "metal": 0.94, "finish": False, "ref": 0.45, "ref_paint": 0.45, "alpha": 1.0,
        },
        "cv9k_bolt": {
            "albedo": None, "normal": None, "orm": None, "color": [0.76, 0.78, 0.82, 1.0],
            "rough": 0.22, "metal": 0.95, "finish": False, "ref": 0.78, "ref_paint": 0.78, "alpha": 1.0,
        },
        "cv9k_ammo": {
            "albedo": None, "normal": None, "orm": None, "color": [0.84, 0.66, 0.30, 1.0],
            "rough": 0.24, "metal": 0.94, "finish": False, "ref": 0.68, "ref_paint": 0.68, "alpha": 1.0,
        },
        "cv9k_lens_front": {
            "albedo": None, "normal": None, "orm": None, "color": [0.14, 0.04, 0.04, 0.30],
            "rough": 0.06, "metal": 0.0, "finish": False, "ref": 0.10, "ref_paint": 0.10, "alpha": 0.30,
        },
        "cv9k_lens_rear": {
            "albedo": None, "normal": None, "orm": None, "color": [0.05, 0.08, 0.10, 0.22],
            "rough": 0.06, "metal": 0.0, "finish": False, "ref": 0.10, "ref_paint": 0.10, "alpha": 0.22,
        },
    }

    # Build Blender materials & mesh objects for editable cv9k.blend
    bpy_mats = {}
    for mname, md in mat_defs.items():
        m = bpy.data.materials.new(name=mname)
        m.use_nodes = True
        bsdf = m.node_tree.nodes.get("Principled BSDF")
        if bsdf:
            c = md.get("color", [0.18, 0.19, 0.21, 1.0])
            bsdf.inputs["Base Color"].default_value = c
            bsdf.inputs["Roughness"].default_value = md["rough"]
            bsdf.inputs["Metallic"].default_value = md["metal"]
        bpy_mats[mname] = m

    # Merge each (mat, joint) bucket into clean triangulated vertex/index arrays
    buf = bytearray()
    buffer_views, accessors, images, textures, materials, primitives = [], [], [], [], [], []
    img_cache = {}
    mat_idx_map = {}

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
        if not fname:
            return None
        if fname not in img_cache:
            idx = len(images)
            images.append({"uri": fname})
            textures.append({"source": idx})
            img_cache[fname] = idx
        return img_cache[fname]

    for mname, md in mat_defs.items():
        pbr = {
            "baseColorFactor": md.get("color", [1.0, 1.0, 1.0, md["alpha"]]),
            "metallicFactor": md["metal"],
            "roughnessFactor": md["rough"],
        }
        ai = add_tex(md["albedo"])
        if ai is not None:
            pbr["baseColorTexture"] = {"index": ai}
        oi = add_tex(md["orm"])
        if oi is not None:
            pbr["metallicRoughnessTexture"] = {"index": oi}
        gmat = {
            "name": mname,
            "pbrMetallicRoughness": pbr,
            "extras": {
                "finish": md["finish"],
                "finishRef": md["ref"],
                "finishRefPaint": md["ref_paint"],
            },
        }
        ni = add_tex(md["normal"])
        if ni is not None:
            gmat["normalTexture"] = {"index": ni}
        if oi is not None:
            gmat["occlusionTexture"] = {"index": oi}
        if md["alpha"] < 0.99:
            gmat["alphaMode"] = "BLEND"
        mat_idx_map[mname] = len(materials)
        materials.append(gmat)

    total_tris = 0
    total_verts = 0
    for (mname, jidx), bm_list in mb.buckets.items():
        # Combine bmeshes in this bucket and convert into a Blender mesh so normals are exact
        comb = bmesh.new()
        for src_bm in bm_list:
            # Copy via temp mesh into comb
            tmp_m = bpy.data.meshes.new("_tmp")
            src_bm.to_mesh(tmp_m)
            src_bm.free()
            comb.from_mesh(tmp_m)
            bpy.data.meshes.remove(tmp_m)

        bmesh.ops.triangulate(comb, faces=comb.faces[:])
        bmesh.ops.recalc_face_normals(comb, faces=comb.faces[:])

        me = bpy.data.meshes.new(f"cv9k_{mname}_j{jidx}")
        comb.to_mesh(me)
        comb.free()
        me.materials.append(bpy_mats[mname])
        obj = bpy.data.objects.new(f"cv9k_{mname}_j{jidx}", me)
        bpy.context.collection.objects.link(obj)
        me.update()

        # Extract per-loop vertices (preserves sharp creases AND smooth curved surfaces cleanly!)
        pos_list, nrm_list, uv_list, j_list, w_list, idx_list = [], [], [], [], [], []
        vert_map = {}
        uv_scale = 5.5 if mname == "cv9k_polymer" else 3.8
        for poly in me.polygons:
            if len(poly.loop_indices) != 3:
                continue
            tri = []
            fn = poly.normal
            for li in poly.loop_indices:
                vi = me.loops[li].vertex_index
                vp = me.vertices[vi].co
                vn = me.vertices[vi].normal if poly.use_smooth else fn
                gp = bl_to_gltf(vp)
                gn = bl_to_gltf(vn)
                gln = math.sqrt(gn[0] * gn[0] + gn[1] * gn[1] + gn[2] * gn[2])
                if gln > 1e-6:
                    gn = (gn[0] / gln, gn[1] / gln, gn[2] / gln)
                else:
                    gn = (0.0, 1.0, 0.0)
                uv = decal_uv(vp) if mname == "cv9k_decal" else box_project_uv(vp, vn, uv_scale)
                key = (round(gp[0], 5), round(gp[1], 5), round(gp[2], 5),
                       round(gn[0], 3), round(gn[1], 3), round(gn[2], 3),
                       round(uv[0], 4), round(uv[1], 4))
                out_i = vert_map.get(key)
                if out_i is None:
                    out_i = len(pos_list)
                    vert_map[key] = out_i
                    pos_list.append(gp)
                    nrm_list.append(gn)
                    uv_list.append(uv)
                    j_list.append((jidx, 0, 0, 0))
                    w_list.append((1.0, 0.0, 0.0, 0.0))
                tri.append(out_i)
            idx_list.extend(tri)

        if not idx_list:
            continue
        p_arr = np.array(pos_list, dtype=np.float32)
        n_arr = np.array(nrm_list, dtype=np.float32)
        u_arr = np.array(uv_list, dtype=np.float32)
        j_arr = np.array(j_list, dtype=np.uint8)
        w_arr = np.array(w_list, dtype=np.float32)
        i_arr = np.array(idx_list, dtype=np.uint32)

        bv_p = add_view(p_arr.tobytes(), 34962)
        bv_n = add_view(n_arr.tobytes(), 34962)
        bv_u = add_view(u_arr.tobytes(), 34962)
        bv_j = add_view(j_arr.tobytes(), 34962)
        bv_w = add_view(w_arr.tobytes(), 34962)
        bv_i = add_view(i_arr.tobytes(), 34963)

        primitives.append({
            "attributes": {
                "POSITION": add_acc(bv_p, 5126, len(p_arr), "VEC3", p_arr.min(axis=0), p_arr.max(axis=0)),
                "NORMAL": add_acc(bv_n, 5126, len(n_arr), "VEC3"),
                "TEXCOORD_0": add_acc(bv_u, 5126, len(u_arr), "VEC2"),
                "JOINTS_0": add_acc(bv_j, 5121, len(j_arr), "VEC4"),
                "WEIGHTS_0": add_acc(bv_w, 5126, len(w_arr), "VEC4"),
            },
            "indices": add_acc(bv_i, 5125, len(i_arr), "SCALAR"),
            "material": mat_idx_map[mname],
            "mode": 4,
        })
        total_verts += len(p_arr)
        total_tris += len(i_arr) // 3

    # Save editable Blender 5.2 source file
    bpy.ops.wm.save_as_mainfile(filepath=os.path.join(OUT_DIR, "cv9k.blend"))

    # Identity inverse bind matrices for 3 skin joints (root, charging_handle, magazine)
    ibm = np.tile(np.eye(4, dtype=np.float32), (3, 1, 1))
    bv_ibm = add_view(ibm.tobytes())
    acc_ibm = add_acc(bv_ibm, 5126, 3, "MAT4")

    # Vectorpoint weapon rig nodes (glTF right-handed Y-up: (-bx, bz, by))
    nodes = [
        {"name": "cv9k", "mesh": 0, "skin": 0},
        {"name": "root", "children": [2, 3]},
        {"name": "charging_handle"},
        {"name": "magazine"},
        {"name": "weapon_hand_r", "translation": list(bl_to_gltf((0.0, 0.015, -0.062)))},
        {"name": "shell_eject", "translation": list(bl_to_gltf((0.022, 0.140, 0.016)))},
        {"name": "foregrip_top", "translation": list(bl_to_gltf((0.0, 0.256, -0.038)))},
        {"name": "foregrip_bottom", "translation": list(bl_to_gltf((0.0, 0.255, -0.118)))},
        {"name": "optic_rear", "translation": list(bl_to_gltf((0.0, 0.104, 0.090)))},
        {"name": "optic_front", "translation": list(bl_to_gltf((0.0, 0.144, 0.090)))},
        {"name": "optic_lens_edge", "translation": list(bl_to_gltf((0.0, 0.144, 0.1058)))},
    ]

    gltf = {
        "asset": {"version": "2.0", "generator": "Vectorpoint Blender 5.2 CV9-K Builder (tools/build_cv9k.py)"},
        "scene": 0,
        "scenes": [{"name": "cv9k", "nodes": [0, 1, 4, 5, 6, 7, 8, 9, 10]}],
        "nodes": nodes,
        "meshes": [{"name": "cv9k", "primitives": primitives}],
        "skins": [{"name": "cv9k_skin", "joints": [1, 2, 3], "inverseBindMatrices": acc_ibm, "skeleton": 1}],
        "materials": materials,
        "textures": textures,
        "images": images,
        "accessors": accessors,
        "bufferViews": buffer_views,
        "buffers": [{"uri": "cv9k.bin", "byteLength": len(buf)}],
    }

    with open(os.path.join(OUT_DIR, "cv9k.bin"), "wb") as f:
        f.write(buf)
    with open(os.path.join(OUT_DIR, "cv9k.gltf"), "w", encoding="utf-8") as f:
        json.dump(gltf, f, indent=1)

    print(f"  Exported cv9k.gltf + cv9k.bin ({len(buf)/1024:.1f} KB, {total_verts} verts, {total_tris} tris, {len(primitives)} primitives).")
    print("  Saved editable cv9k.blend.")


if __name__ == "__main__":
    main()
