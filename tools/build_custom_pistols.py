"""
Precision Ultra-Realistic Custom Handgun Builder for Vectorpoint (Blender 5.2 + PBR glTF 2.0).

Builds 3 distinct, museum-grade custom handguns replacing low-poly placeholder models:
  1. Glock-18C Tactical    -> models/weapons/models/glock18/glock18.gltf
  2. SIG P250 Tactical     -> models/weapons/models/p250/p250.gltf
  3. Desert Eagle .50 AE   -> models/weapons/models/deagle/deagle.gltf

Every gun features:
  - Real-world millimeter dimensions in Blender (X right, Y forward/muzzle, Z up)
  - 1024x1024 pure-NumPy PBR textures (Albedo, Tangent Normal green-up, ORM AO/Rough/Metal)
  - Anti-aliased SDF vector slide markings & calibrated finishRef for Gunsmith Skins/Wraps
  - Rigged moving 'slide' and 'magazine' skin joints + brass rounds visible in mag windows
  - Explicit rig empty markers: weapon_hand_r, shell_eject, iron_rear, iron_front,
    muzzle_tip, rail_top, rail_under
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
MODELS_DIR = os.path.join(REPO_ROOT, "models", "weapons", "models")

J_BODY = 0
J_SLIDE = 1
J_MAG = 2


# =============================================================================
# 1. Pure-NumPy 1024x1024 PBR Texture & Anti-Aliased SDF Marking Synthesizer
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


def _noise_grid(h, w, cell_y, cell_x, seed):
    rng = np.random.default_rng(seed)
    gh = max(2, h // cell_y)
    gw = max(2, w // cell_x)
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


def _height_to_normal(height, strength=1.2):
    gx = np.roll(height, -1, axis=1) - np.roll(height, 1, axis=1)
    gy = np.roll(height, -1, axis=0) - np.roll(height, 1, axis=0)
    nx = -gx * strength
    ny = gy * strength
    nz = np.ones_like(height)
    ln = np.sqrt(nx * nx + ny * ny + nz * nz) + 1e-8
    out = np.stack([(nx / ln) * 0.5 + 0.5, (ny / ln) * 0.5 + 0.5, (nz / ln) * 0.5 + 0.5], axis=-1)
    return np.clip(out * 255.0 + 0.5, 0, 255).astype(np.uint8)


def _save_pbr_set(out_dir, prefix, albedo_f, height, ao_f, rough_f, metal_f, norm_strength=1.4):
    albedo = np.clip(albedo_f * 255.0 + 0.5, 0, 255).astype(np.uint8)
    normal = _height_to_normal(height, strength=norm_strength)
    orm = np.clip(np.stack([ao_f, rough_f, metal_f], axis=-1) * 255.0 + 0.5, 0, 255).astype(np.uint8)
    _save_png(os.path.join(out_dir, f"{prefix}_albedo.png"), albedo)
    _save_png(os.path.join(out_dir, f"{prefix}_normal.png"), normal)
    _save_png(os.path.join(out_dir, f"{prefix}_orm.png"), orm)


def generate_shared_pistol_textures(out_dir, style):
    """Synthesize crisp 1024x1024 PBR texture sets tailored for each pistol's real finishes."""
    os.makedirs(out_dir, exist_ok=True)
    S = 1024

    # 1. CNC Nitron / DLC Gunmetal (silky anisotropic brushed micro-grain + bead blast)
    n_fine = _noise_grid(S, S, 4, 4, 101)
    n_med = _noise_grid(S, S, 16, 16, 102)
    n_brush = _noise_grid(S, S, 2, 128, 103)
    n_macro = _noise_grid(S, S, 64, 64, 104)
    h_metal = 0.45 * n_brush + 0.35 * n_fine + 0.20 * n_med
    if style == "glock":
        base_col = np.array([0.225, 0.236, 0.252], dtype=np.float32)  # Satin nDLC titanium-charcoal (shows CNC serrations!)
        rough_base, metal_base, nstr_metal = 0.26, 0.78, 0.35
    elif style == "p250":
        base_col = np.array([0.255, 0.268, 0.288], dtype=np.float32)  # SIG Nitron satin slate steel
        rough_base, metal_base, nstr_metal = 0.24, 0.82, 0.35
    else:  # deagle: silky CNC-machined satin brushed stainless steel!
        base_col = np.array([0.66, 0.68, 0.71], dtype=np.float32)
        rough_base, metal_base, nstr_metal = 0.20, 0.88, 0.24
        h_metal = 0.60 * n_brush + 0.25 * n_fine + 0.15 * n_med

    var = (n_macro - 0.5) * 0.032 + (n_brush - 0.5) * 0.022 + (n_fine - 0.5) * 0.012
    alb = np.clip(base_col[None, None, :] + var[:, :, None], 0.06, 0.94)
    ao = np.clip(0.96 - 0.04 * np.abs(n_med - 0.5), 0.86, 1.0)
    rough = np.clip(rough_base + (n_med - 0.5) * 0.06 + (n_brush - 0.5) * 0.04, 0.12, 0.55)
    metal = np.clip(metal_base + (n_macro - 0.5) * 0.04, 0.0, 0.96)
    _save_pbr_set(out_dir, "slide_metal", alb, h_metal, ao, rough, metal, norm_strength=nstr_metal)

    # 2. Secondary Frame / Polymer / FDE / Brushed Steel Frame
    n_p1 = _noise_grid(S, S, 3, 3, 201)
    n_p2 = _noise_grid(S, S, 12, 12, 202)
    n_p3 = _noise_grid(S, S, 48, 48, 203)
    h_poly = 0.55 * n_p1 + 0.30 * n_p2 + 0.15 * n_p3
    if style == "glock":
        p_col = np.array([0.165, 0.172, 0.184], dtype=np.float32)  # Matte tactical charcoal polymer
        p_rough, p_metal, p_nstr = 0.58, 0.05, 0.75
    elif style == "p250":
        p_col = np.array([0.50, 0.43, 0.32], dtype=np.float32)  # Coyote M18 FDE Polymer
        p_rough, p_metal, p_nstr = 0.54, 0.05, 0.65
    else:  # deagle silky machined satin-stainless frame
        p_col = np.array([0.54, 0.56, 0.59], dtype=np.float32)
        p_rough, p_metal, p_nstr = 0.24, 0.86, 0.24
        h_poly = 0.55 * n_brush + 0.30 * n_p1 + 0.15 * n_p2
    pvar = (n_p3 - 0.5) * 0.025 + (n_p1 - 0.5) * 0.015
    palb = np.clip(p_col[None, None, :] + pvar[:, :, None], 0.05, 0.92)
    pao = np.clip(0.95 - 0.05 * (1.0 - n_p1), 0.82, 1.0)
    prgh = np.clip(p_rough + (n_p2 - 0.5) * 0.07, 0.14, 0.80)
    pmtl = np.full((S, S), p_metal, dtype=np.float32)
    _save_pbr_set(out_dir, "frame_body", palb, h_poly, pao, prgh, pmtl, norm_strength=p_nstr)

    # 3. High-Detail Micro-Stippled / Diamond-Checkered Tactical Grip Texture
    yy, xx = np.mgrid[0:S, 0:S].astype(np.float32)
    if style == "glock":
        gx = np.abs(((xx / 5.5) % 1.0) - 0.5) * 2.0
        gy = np.abs(((yy / 5.5) % 1.0) - 0.5) * 2.0
        pyr = np.maximum(0.0, 1.0 - np.maximum(gx, gy) * 1.15)
        h_grip = 0.65 * pyr + 0.25 * _noise_grid(S, S, 3, 3, 301) + 0.10 * n_p2
        g_col = np.array([0.135, 0.142, 0.152], dtype=np.float32)
        g_rough, g_nstr = 0.72, 1.65
    elif style == "p250":
        n_peb1 = _noise_grid(S, S, 4, 4, 305)
        n_peb2 = _noise_grid(S, S, 8, 8, 306)
        peb = np.clip((n_peb1 * 0.7 + n_peb2 * 0.3 - 0.35) * 2.0, 0.0, 1.0)
        h_grip = peb
        g_col = np.array([0.44, 0.37, 0.275], dtype=np.float32)
        g_rough, g_nstr = 0.70, 1.45
    else:
        u = (xx + yy) / 9.5
        v = (xx - yy) / 9.5
        du = np.abs((u % 1.0) - 0.5) * 2.0
        dv = np.abs((v % 1.0) - 0.5) * 2.0
        diam = np.maximum(0.0, 1.0 - (du + dv) * 0.68)
        h_grip = 0.75 * diam + 0.25 * _noise_grid(S, S, 4, 4, 309)
        g_col = np.array([0.105, 0.110, 0.118], dtype=np.float32)
        g_rough, g_nstr = 0.74, 1.80
    galb = np.clip(g_col[None, None, :] * (0.90 + 0.18 * h_grip[:, :, None]), 0.04, 0.90)
    gao = np.clip(0.78 + 0.22 * h_grip, 0.62, 1.0)
    grgh = np.clip(g_rough - 0.06 * h_grip, 0.48, 0.88)
    gmtl = np.full((S, S), 0.02, dtype=np.float32)
    _save_pbr_set(out_dir, "grip_stipple", galb, h_grip, gao, grgh, gmtl, norm_strength=g_nstr)

    # 4. Match Barrel & Hardware Metal (Gold TiN for Glock-18C, Satin Stainless for P250, Dark Blued-Steel for Deagle)
    n_b1 = _noise_grid(S, S, 3, 64, 401)
    n_b2 = _noise_grid(S, S, 8, 8, 402)
    h_brl = 0.70 * n_b1 + 0.30 * n_b2
    if style == "glock":
        # Champagne Titanium Nitride (TiN) match barrel!
        b_col = np.array([0.76, 0.60, 0.28], dtype=np.float32)
        b_rough, b_metal = 0.22, 0.92
    elif style == "p250":
        # Machined satin stainless match barrel
        b_col = np.array([0.66, 0.68, 0.70], dtype=np.float32)
        b_rough, b_metal = 0.23, 0.90
    else:
        # Dark blued gunmetal accents (controls, barrel flutes, mag)
        b_col = np.array([0.11, 0.118, 0.130], dtype=np.float32)
        b_rough, b_metal = 0.30, 0.84
    balb = np.clip(b_col[None, None, :] + (n_b1 - 0.5)[:, :, None] * 0.04, 0.04, 0.95)
    bao = np.clip(0.95 - 0.05 * np.abs(n_b2 - 0.5), 0.85, 1.0)
    brgh = np.clip(b_rough + (n_b2 - 0.5) * 0.07, 0.12, 0.55)
    bmtl = np.full((S, S), b_metal, dtype=np.float32)
    _save_pbr_set(out_dir, "barrel_accent", balb, h_brl, bao, brgh, bmtl, norm_strength=1.1)

    # 5. Dark Blued Steel Hardware (controls, pins, mag body, sights, trigger)
    h_hw = 0.55 * _noise_grid(S, S, 4, 32, 501) + 0.45 * _noise_grid(S, S, 10, 10, 502)
    hw_col = np.array([0.12, 0.126, 0.138], dtype=np.float32)
    hwalb = np.clip(hw_col[None, None, :] + (h_hw - 0.5)[:, :, None] * 0.035, 0.04, 0.90)
    _save_pbr_set(out_dir, "hardware_dark", hwalb, h_hw,
                  np.full((S, S), 0.94, dtype=np.float32),
                  np.clip(0.32 + (h_hw - 0.5) * 0.08, 0.18, 0.52),
                  np.full((S, S), 0.85, dtype=np.float32), norm_strength=1.1)

    # 6. Gleaming Cartridge Brass (visible inside magazine witness slots & chamber)
    h_br = 0.6 * _noise_grid(S, S, 4, 40, 601) + 0.4 * n_fine
    br_col = np.array([0.82, 0.66, 0.30], dtype=np.float32)
    bralb = np.clip(br_col[None, None, :] + (h_br - 0.5)[:, :, None] * 0.05, 0.1, 0.98)
    _save_pbr_set(out_dir, "brass_ammo", bralb, h_br,
                  np.full((S, S), 0.96, dtype=np.float32),
                  np.full((S, S), 0.20, dtype=np.float32),
                  np.full((S, S), 0.94, dtype=np.float32), norm_strength=0.6)

    # 7. Tritium Luminous Sight Dots (crisp white-green ring)
    tr_alb = np.full((256, 256, 3), np.array([0.78, 0.98, 0.82], dtype=np.float32))
    tr_h = np.full((256, 256), 0.5, dtype=np.float32)
    _save_pbr_set(out_dir, "tritium_dot", tr_alb, tr_h,
                  np.full((256, 256), 1.0, dtype=np.float32),
                  np.full((256, 256), 0.18, dtype=np.float32),
                  np.full((256, 256), 0.05, dtype=np.float32), norm_strength=0.2)

    # 8. Crisp Anti-Aliased Laser-Etched Slide Marking Decal (using slide metal base!)
    decal_alb = np.clip(alb * 255.0 + 0.5, 0, 255).astype(np.uint8)
    _draw_slide_markings(decal_alb, style)
    _save_png(os.path.join(out_dir, "slide_decal_albedo.png"), decal_alb)


def _aa_seg(img, x0, y0, x1, y1, width, col):
    pad = int(width + 3)
    xmin = max(0, int(min(x0, x1)) - pad)
    xmax = min(img.shape[1], int(max(x0, x1)) + pad + 1)
    ymin = max(0, int(min(y0, y1)) - pad)
    ymax = min(img.shape[0], int(max(y0, y1)) + pad + 1)
    if xmax <= xmin or ymax <= ymin:
        return
    yy, xx = np.mgrid[ymin:ymax, xmin:xmax].astype(np.float32)
    dx, dy = float(x1 - x0), float(y1 - y0)
    l2 = dx * dx + dy * dy + 1e-8
    t = np.clip(((xx - x0) * dx + (yy - y0) * dy) / l2, 0.0, 1.0)
    dist = np.sqrt((xx - (x0 + t * dx)) ** 2 + (yy - (y0 + t * dy)) ** 2)
    alpha = np.clip(width * 0.5 + 0.65 - dist, 0.0, 1.0)[:, :, None]
    patch = img[ymin:ymax, xmin:xmax].astype(np.float32)
    img[ymin:ymax, xmin:xmax] = np.clip(patch * (1.0 - alpha) + col.astype(np.float32) * alpha, 0, 255).astype(np.uint8)


_VEC_FONT = {
    "A": [(0.0, 1.0, 0.5, 0.0), (0.5, 0.0, 1.0, 1.0), (0.2, 0.65, 0.8, 0.65)],
    "C": [(0.9, 0.15, 0.25, 0.0), (0.25, 0.0, 0.05, 0.3), (0.05, 0.3, 0.05, 0.7), (0.05, 0.7, 0.25, 1.0), (0.25, 1.0, 0.9, 0.85)],
    "D": [(0.1, 0.0, 0.1, 1.0), (0.1, 0.0, 0.7, 0.0), (0.7, 0.0, 0.95, 0.3), (0.95, 0.3, 0.95, 0.7), (0.95, 0.7, 0.7, 1.0), (0.7, 1.0, 0.1, 1.0)],
    "E": [(0.1, 0.0, 0.1, 1.0), (0.1, 0.0, 0.9, 0.0), (0.1, 0.5, 0.78, 0.5), (0.1, 1.0, 0.9, 1.0)],
    "G": [(0.9, 0.18, 0.25, 0.0), (0.25, 0.0, 0.05, 0.3), (0.05, 0.3, 0.05, 0.7), (0.05, 0.7, 0.25, 1.0), (0.25, 1.0, 0.9, 0.9), (0.9, 0.9, 0.9, 0.55), (0.9, 0.55, 0.5, 0.55)],
    "I": [(0.2, 0.0, 0.8, 0.0), (0.5, 0.0, 0.5, 1.0), (0.2, 1.0, 0.8, 1.0)],
    "K": [(0.1, 0.0, 0.1, 1.0), (0.9, 0.0, 0.15, 0.5), (0.25, 0.44, 0.92, 1.0)],
    "L": [(0.1, 0.0, 0.1, 1.0), (0.1, 1.0, 0.9, 1.0)],
    "M": [(0.05, 1.0, 0.05, 0.0), (0.05, 0.0, 0.5, 0.58), (0.5, 0.58, 0.95, 0.0), (0.95, 0.0, 0.95, 1.0)],
    "P": [(0.1, 1.0, 0.1, 0.0), (0.1, 0.0, 0.78, 0.0), (0.78, 0.0, 0.95, 0.22), (0.95, 0.22, 0.95, 0.38), (0.95, 0.38, 0.78, 0.55), (0.78, 0.55, 0.1, 0.55)],
    "R": [(0.1, 1.0, 0.1, 0.0), (0.1, 0.0, 0.78, 0.0), (0.78, 0.0, 0.95, 0.22), (0.95, 0.22, 0.95, 0.38), (0.95, 0.38, 0.78, 0.55), (0.78, 0.55, 0.1, 0.55), (0.52, 0.55, 0.95, 1.0)],
    "S": [(0.9, 0.12, 0.25, 0.0), (0.25, 0.0, 0.08, 0.22), (0.08, 0.22, 0.25, 0.48), (0.25, 0.48, 0.75, 0.52), (0.75, 0.52, 0.92, 0.78), (0.92, 0.78, 0.75, 1.0), (0.75, 1.0, 0.08, 0.88)],
    "T": [(0.05, 0.0, 0.95, 0.0), (0.5, 0.0, 0.5, 1.0)],
    "U": [(0.1, 0.0, 0.1, 0.78), (0.1, 0.78, 0.3, 1.0), (0.3, 1.0, 0.7, 1.0), (0.7, 1.0, 0.9, 0.78), (0.9, 0.78, 0.9, 0.0)],
    "X": [(0.1, 0.0, 0.9, 1.0), (0.9, 0.0, 0.1, 1.0)],
    "0": [(0.25, 0.0, 0.75, 0.0), (0.75, 0.0, 0.92, 0.25), (0.92, 0.25, 0.92, 0.75), (0.92, 0.75, 0.75, 1.0), (0.75, 1.0, 0.25, 1.0), (0.25, 1.0, 0.08, 0.75), (0.08, 0.75, 0.08, 0.25), (0.08, 0.25, 0.25, 0.0)],
    "1": [(0.28, 0.18, 0.55, 0.0), (0.55, 0.0, 0.55, 1.0), (0.22, 1.0, 0.85, 1.0)],
    "2": [(0.12, 0.22, 0.32, 0.0), (0.32, 0.0, 0.75, 0.0), (0.75, 0.0, 0.92, 0.22), (0.92, 0.22, 0.1, 1.0), (0.1, 1.0, 0.92, 1.0)],
    "5": [(0.88, 0.0, 0.12, 0.0), (0.12, 0.0, 0.12, 0.45), (0.12, 0.45, 0.72, 0.45), (0.72, 0.45, 0.92, 0.65), (0.92, 0.65, 0.92, 0.82), (0.92, 0.82, 0.72, 1.0), (0.72, 1.0, 0.12, 0.92)],
    "8": [(0.25, 0.0, 0.75, 0.0), (0.75, 0.0, 0.88, 0.22), (0.88, 0.22, 0.72, 0.48), (0.72, 0.48, 0.28, 0.48), (0.28, 0.48, 0.12, 0.22), (0.12, 0.22, 0.25, 0.0), (0.28, 0.48, 0.10, 0.75), (0.10, 0.75, 0.25, 1.0), (0.25, 1.0, 0.75, 1.0), (0.75, 1.0, 0.90, 0.75), (0.90, 0.75, 0.72, 0.48)],
    "9": [(0.88, 0.25, 0.72, 0.0), (0.72, 0.0, 0.25, 0.0), (0.25, 0.0, 0.10, 0.24), (0.10, 0.24, 0.25, 0.48), (0.25, 0.48, 0.88, 0.48), (0.88, 0.25, 0.88, 0.78), (0.88, 0.78, 0.68, 1.0), (0.68, 1.0, 0.18, 0.92)],
    ".": [(0.44, 0.88, 0.56, 1.0)],
    "-": [(0.15, 0.5, 0.85, 0.5)],
}


def _draw_text(img, text, x0, y0, ch_w, ch_h, stroke, col):
    cx = x0
    for ch in text:
        segs = _VEC_FONT.get(ch.upper(), [])
        for (ax, ay, bx, by) in segs:
            _aa_seg(img, cx + ax * ch_w, y0 + ay * ch_h, cx + bx * ch_w, y0 + by * ch_h, stroke, col)
        cx += ch_w * (0.55 if ch in (" ", ".", "-") else 1.28)


def _draw_slide_markings(img, style):
    if style == "glock":
        col = np.array([185, 192, 202], dtype=np.float32)
        _draw_text(img, "G18C", 130, 380, 62, 115, 10.0, col)
        _draw_text(img, "9X19  TACTICAL", 130, 560, 34, 62, 6.0, col * 0.88)
        _aa_seg(img, 120, 525, 890, 525, 4.0, col * 0.72)
    elif style == "p250":
        col = np.array([205, 210, 218], dtype=np.float32)
        _draw_text(img, "P250", 150, 370, 68, 120, 10.5, col)
        _draw_text(img, "9MM  TACTICAL", 150, 555, 34, 62, 6.0, col * 0.85)
        _aa_seg(img, 140, 520, 870, 520, 4.0, col * 0.70)
    else:
        col = np.array([42, 46, 52], dtype=np.float32)  # Dark laser-etched on brushed stainless!
        _draw_text(img, "DESERT EAGLE", 95, 370, 46, 98, 9.0, col)
        _draw_text(img, ".50 AE   MK XIX", 155, 545, 38, 68, 7.0, col * 1.15)
        _aa_seg(img, 95, 510, 920, 510, 4.5, col * 1.2)


# =============================================================================
# 2. Hard-Surface Precision BMesh Toolkit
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


def rounded_rect_ring_xy(cx, cy, z, rx, ry, corner=0.004, segs_corner=4, tilt_y=0.0):
    """Generates a smooth rounded-rectangle ring in horizontal XY plane (optionally tilted)."""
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
            x = ox + cr * math.cos(a)
            y = oy + cr * math.sin(a)
            pts.append((cx + x, cy + y, z + y * tilt_y))
    return pts


class PistolBuilder:
    def __init__(self, mat_defs):
        self.mat_defs = mat_defs
        self.records = []

    def add(self, name, mat, joint, bm, smooth=False, uv_scale=8.0, decal_bounds=None):
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces[:])
        for f in bm.faces:
            f.smooth = smooth
        me = bpy.data.meshes.new(name)
        bm.to_mesh(me)
        bm.free()
        obj = bpy.data.objects.new(name, me)
        bpy.context.scene.collection.objects.link(obj)
        self.records.append({"obj": obj, "mat": mat, "joint": joint, "uv_scale": uv_scale, "decal_bounds": decal_bounds})
        return obj

    def add_group(self, name, mat, joint, bms, smooth=False, uv_scale=8.0):
        comb = bmesh.new()
        for src in bms:
            tmp = bpy.data.meshes.new("_g")
            src.to_mesh(tmp)
            src.free()
            comb.from_mesh(tmp)
            bpy.data.meshes.remove(tmp)
        return self.add(name, mat, joint, comb, smooth=smooth, uv_scale=uv_scale)

    def boolean_cut(self, target_obj, cutter_bms):
        """Cut each BMesh sequentially using Blender 5.2 Manifold -> Float -> Exact fallback."""
        ok_count = 0
        for idx, cbm in enumerate(cutter_bms):
            bmesh.ops.recalc_face_normals(cbm, faces=cbm.faces[:])
            cme = bpy.data.meshes.new("_cutter")
            cbm.to_mesh(cme)
            cbm.free()
            cobj = bpy.data.objects.new("_cutter", cme)
            bpy.context.scene.collection.objects.link(cobj)
            applied = False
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
                    applied = True
                    ok_count += 1
                    break
                bpy.data.meshes.remove(new_me)
            if not applied:
                print(f"  [WARN] Boolean cutter #{idx} failed on {target_obj.name}")
            bpy.data.objects.remove(cobj, do_unlink=True)
            bpy.data.meshes.remove(cme)
        print(f"  Boolean cuts on {target_obj.name}: {ok_count}/{len(cutter_bms)} succeeded ({len(target_obj.data.polygons)} polys)")
        return target_obj


def bl_to_gltf(v):
    return (-float(v[0]), float(v[2]), float(v[1]))


def box_uv(vp, vn, scale):
    ax, ay, az = abs(vn[0]), abs(vn[1]), abs(vn[2])
    if ax >= ay and ax >= az:
        return (vp[1] * scale + 0.5, vp[2] * scale + 0.5)
    elif ay >= ax and ay >= az:
        return (vp[0] * scale + 0.5, vp[2] * scale + 0.5)
    return (vp[0] * scale + 0.5, vp[1] * scale + 0.5)


def export_pistol_gltf(records, mat_defs, markers, out_dir, slug):
    out_gltf = os.path.join(out_dir, f"{slug}.gltf")
    out_bin = os.path.join(out_dir, f"{slug}.bin")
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
        if not fname:
            return None
        if fname not in img_cache:
            idx = len(images)
            images.append({"uri": fname})
            textures.append({"source": idx})
            img_cache[fname] = idx
        return img_cache[fname]

    buckets = {}
    for rec in records:
        buckets.setdefault((rec["mat"], rec["joint"]), []).append(rec)

    for mname in sorted({k[0] for k in buckets.keys()}):
        md = mat_defs[mname]
        pbr = {
            "baseColorFactor": [1.0, 1.0, 1.0, 1.0],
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
            "extras": {"finish": md["finish"], "finishRef": md["ref"], "finishRefPaint": md["ref_paint"]},
        }
        ni = add_tex(md["normal"])
        if ni is not None:
            gmat["normalTexture"] = {"index": ni}
        if oi is not None:
            gmat["occlusionTexture"] = {"index": oi}
        mat_idx_map[mname] = len(materials)
        materials.append(gmat)

    total_verts, total_tris = 0, 0
    for (mname, jidx), rec_list in buckets.items():
        pos_list, nrm_list, uv_list, j_list, w_list, idx_list = [], [], [], [], [], []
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
                    gp, gn = bl_to_gltf(vp), bl_to_gltf(vn)
                    gln = math.sqrt(gn[0] * gn[0] + gn[1] * gn[1] + gn[2] * gn[2])
                    gn = (gn[0] / gln, gn[1] / gln, gn[2] / gln) if gln > 1e-6 else (0.0, 1.0, 0.0)
                    if rec.get("decal_bounds") is not None:
                        y0, y1, z0, z1, flip_u = rec["decal_bounds"]
                        u = (vp[1] - y0) / max(1e-5, y1 - y0)
                        if flip_u:
                            u = 1.0 - u
                        v = (vp[2] - z0) / max(1e-5, z1 - z0)
                        uv = (max(0.0, min(1.0, u)), 1.0 - max(0.0, min(1.0, v)))
                    else:
                        u, v = box_uv(vp, vn, sc)
                        uv = (u, 1.0 - v)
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
            bpy.data.meshes.remove(tme)
        if not idx_list:
            continue
        p_arr = np.array(pos_list, dtype=np.float32)
        n_arr = np.array(nrm_list, dtype=np.float32)
        u_arr = np.array(uv_list, dtype=np.float32)
        j_arr = np.array(j_list, dtype=np.uint8)
        w_arr = np.array(w_list, dtype=np.float32)
        i_arr = np.array(idx_list, dtype=np.uint32)
        attrs = {
            "POSITION": add_acc(add_view(p_arr.tobytes(), 34962), 5126, len(p_arr), "VEC3", p_arr.min(axis=0), p_arr.max(axis=0)),
            "NORMAL": add_acc(add_view(n_arr.tobytes(), 34962), 5126, len(n_arr), "VEC3"),
            "TEXCOORD_0": add_acc(add_view(u_arr.tobytes(), 34962), 5126, len(u_arr), "VEC2"),
            "JOINTS_0": add_acc(add_view(j_arr.tobytes(), 34962), 5121, len(j_arr), "VEC4"),
            "WEIGHTS_0": add_acc(add_view(w_arr.tobytes(), 34962), 5126, len(w_arr), "VEC4"),
        }
        primitives.append({
            "attributes": attrs,
            "indices": add_acc(add_view(i_arr.tobytes(), 34963), 5125, len(i_arr), "SCALAR"),
            "material": mat_idx_map[mname],
            "mode": 4,
        })
        total_verts += len(p_arr)
        total_tris += len(i_arr) // 3

    ibm = np.tile(np.eye(4, dtype=np.float32), (3, 1, 1))
    acc_ibm = add_acc(add_view(ibm.tobytes()), 5126, 3, "MAT4")
    nodes = [
        {"name": slug, "mesh": 0, "skin": 0},
        {"name": "root", "children": [2, 3]},
        {"name": "slide"},
        {"name": "magazine"},
    ]
    scene_nodes = [0, 1]
    for mname, mpos in markers.items():
        scene_nodes.append(len(nodes))
        nodes.append({"name": mname, "translation": list(bl_to_gltf(mpos))})

    gltf = {
        "asset": {"version": "2.0", "generator": f"Vectorpoint Blender 5.2 Precision Pistol Builder ({slug})"},
        "scene": 0,
        "scenes": [{"name": slug, "nodes": scene_nodes}],
        "nodes": nodes,
        "meshes": [{"name": slug, "primitives": primitives}],
        "skins": [{"name": f"{slug}_skin", "joints": [1, 2, 3], "inverseBindMatrices": acc_ibm, "skeleton": 1}],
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
    print(f"  Exported {slug}.gltf: {total_verts} verts, {total_tris} tris, {len(materials)} mats, {len(buf)/1024:.1f} KB")
    return total_tris


def make_mat_defs(slug, slide_ref, frame_ref, barrel_finish=False):
    return {
        f"{slug}_slide": {
            "albedo": "slide_metal_albedo.png", "normal": "slide_metal_normal.png", "orm": "slide_metal_orm.png",
            "rough": 0.30, "metal": 0.82, "finish": True, "ref": slide_ref, "ref_paint": slide_ref,
        },
        f"{slug}_decal": {
            "albedo": "slide_decal_albedo.png", "normal": "slide_metal_normal.png", "orm": "slide_metal_orm.png",
            "rough": 0.30, "metal": 0.82, "finish": True, "ref": slide_ref, "ref_paint": slide_ref,
        },
        f"{slug}_frame": {
            "albedo": "frame_body_albedo.png", "normal": "frame_body_normal.png", "orm": "frame_body_orm.png",
            "rough": 0.58, "metal": 0.06, "finish": True, "ref": frame_ref, "ref_paint": frame_ref,
        },
        f"{slug}_grip": {
            "albedo": "grip_stipple_albedo.png", "normal": "grip_stipple_normal.png", "orm": "grip_stipple_orm.png",
            "rough": 0.76, "metal": 0.02, "finish": True, "ref": frame_ref * 0.85, "ref_paint": frame_ref * 0.85,
        },
        f"{slug}_barrel": {
            "albedo": "barrel_accent_albedo.png", "normal": "barrel_accent_normal.png", "orm": "barrel_accent_orm.png",
            "rough": 0.22, "metal": 0.90, "finish": barrel_finish, "ref": 0.45, "ref_paint": 0.45,
        },
        f"{slug}_hardware": {
            "albedo": "hardware_dark_albedo.png", "normal": "hardware_dark_normal.png", "orm": "hardware_dark_orm.png",
            "rough": 0.32, "metal": 0.85, "finish": False, "ref": 0.14, "ref_paint": 0.14,
        },
        f"{slug}_brass": {
            "albedo": "brass_ammo_albedo.png", "normal": "brass_ammo_normal.png", "orm": "brass_ammo_orm.png",
            "rough": 0.20, "metal": 0.94, "finish": False, "ref": 0.55, "ref_paint": 0.55,
        },
        f"{slug}_tritium": {
            "albedo": "tritium_dot_albedo.png", "normal": "tritium_dot_normal.png", "orm": "tritium_dot_orm.png",
            "rough": 0.18, "metal": 0.05, "finish": False, "ref": 0.85, "ref_paint": 0.85,
        },
    }


# =============================================================================
# 3. GUN 1: GLOCK-18C TACTICAL (Ported Slide, Selector Switch, Gold TiN Barrel)
# =============================================================================

def build_glock18():
    print("\n=== Building Precision Custom Glock-18C Tactical ===")
    bpy.ops.wm.read_factory_settings(use_empty=True)
    out_dir = os.path.join(MODELS_DIR, "glock18")
    generate_shared_pistol_textures(out_dir, "glock")
    mdefs = make_mat_defs("glock18", slide_ref=0.16, frame_ref=0.12, barrel_finish=False)
    pb = PistolBuilder(mdefs)

    # --- A. CNC-MILLED PORTED SLIDE (joint = J_SLIDE) ---
    # Classic Glock chamfered rectangular cross-section: width 25.4mm, Z from +0.0155 to +0.0415, Y from -0.046 to +0.149
    slide_prof = [
        (-0.0127, 0.0155), (0.0127, 0.0155),
        (0.0127, 0.0372), (0.0094, 0.0414),
        (-0.0094, 0.0414), (-0.0127, 0.0372),
    ]
    slide_bm = bm_extrude_profile_y(slide_prof, -0.045, 0.148, bevel=0.0009, segs=2)
    slide_obj = pb.add("G18_Slide", "glock18_slide", J_SLIDE, slide_bm, smooth=False, uv_scale=7.0)

    # Real boolean cuts: ejection port, 7 rear angled serrations, 5 front serrations, twin V-compensator top ports, muzzle bore hole, RMR recess!
    cutters = []
    # Right-side + top-right ejection port cutout
    cutters.append(bm_box((0.0068, 0.034, 0.0345), (0.0175, 0.031, 0.0175), bevel=0.0012, segs=2))
    # Rear angled serrations (both flanks, 7 crisp CNC grooves)
    for i in range(7):
        yy = -0.034 + i * 0.0052
        for sx in (-1.0, 1.0):
            cutters.append(bm_box((sx * 0.0127, yy, 0.0278), (0.0024, 0.0022, 0.0205), rot=(0.14, 0.0, 0.0)))
    # Front press-check serrations (5 grooves, both flanks)
    for i in range(5):
        yy = 0.106 + i * 0.0052
        for sx in (-1.0, 1.0):
            cutters.append(bm_box((sx * 0.0127, yy, 0.0278), (0.0024, 0.0022, 0.0185), rot=(0.14, 0.0, 0.0)))
    # Twin top V-shaped Glock-18C compensator gas exhaust slots!
    for sx in (-1.0, 1.0):
        cutters.append(bm_box((sx * 0.0046, 0.116, 0.0410), (0.0034, 0.0175, 0.0085), rot=(0.0, sx * 0.28, sx * 0.12)))
    # Front bore opening & recoil spring opening in slide nose
    cutters.append(bm_cyl((0.0, 0.130, 0.0295), (0.0, 0.155, 0.0295), 0.0076, segs=28))
    cutters.append(bm_cyl((0.0, 0.132, 0.0192), (0.0, 0.155, 0.0192), 0.0046, segs=20))
    # Subtle RMR optic deck cut on top rear slide
    cutters.append(bm_box((0.0, -0.004, 0.0414), (0.0195, 0.039, 0.0024)))
    pb.boolean_cut(slide_obj, cutters)

    # Flush anti-aliased laser-etched slide rollmark plaque on both flanks (G18C 9x19 TACTICAL)
    pb.add("G18_SlideDecalL", "glock18_decal", J_SLIDE,
           bm_box((-0.01282, 0.056, 0.0278), (0.0003, 0.068, 0.0175)),
           smooth=False, decal_bounds=(0.022, 0.090, 0.019, 0.0365, True))
    pb.add("G18_SlideDecalR", "glock18_decal", J_SLIDE,
           bm_box((0.01282, 0.075, 0.0278), (0.0003, 0.044, 0.0145)),
           smooth=False, decal_bounds=(0.053, 0.097, 0.0205, 0.0350, False))

    # Slide rear cover plate + RMR milled cover plate + Torx screws + External extractor (J_SLIDE)
    slide_hw = [
        bm_box((0.0, -0.0454, 0.0280), (0.0165, 0.0022, 0.0215), bevel=0.0005, segs=2),
        # RMR tactical cover plate seated in milled cut
        bm_box((0.0, -0.004, 0.0410), (0.0188, 0.0378, 0.0020), bevel=0.0004, segs=2),
        # Twin counterbored RMR Torx screws
        bm_cyl((-0.0062, -0.016, 0.0405), (-0.0062, -0.016, 0.0425), 0.0019, segs=12),
        bm_cyl((0.0062, -0.016, 0.0405), (0.0062, -0.016, 0.0425), 0.0019, segs=12),
        # External steel extractor claw on right side of ejection port
        bm_box((0.0124, 0.011, 0.0305), (0.0024, 0.018, 0.0052), bevel=0.0004, segs=1),
        # Iconic Glock-18 Fire Selector Switch on rear left slide!
        bm_cyl((-0.0115, -0.029, 0.0315), (-0.0155, -0.029, 0.0315), 0.0054, segs=22),
        bm_box((-0.0156, -0.0345, 0.0285), (0.0032, 0.0125, 0.0048), rot=(0.45, 0.0, 0.0), bevel=0.0006, segs=2),
    ]
    pb.add_group("G18_SlideHardware", "glock18_hardware", J_SLIDE, slide_hw, smooth=False, uv_scale=12.0)

    # Suppressor-height 3-Dot Tritium Combat Sights (J_SLIDE)
    sight_bms = [
        # Rear dovetail base + twin U-notch ears
        bm_box((0.0, -0.034, 0.0426), (0.0185, 0.0115, 0.0032), bevel=0.0005, segs=2),
        bm_box((-0.0058, -0.0355, 0.0468), (0.0056, 0.0085, 0.0074), rot=(-0.18, 0.0, 0.0), bevel=0.0006, segs=2),
        bm_box((0.0058, -0.0355, 0.0468), (0.0056, 0.0085, 0.0074), rot=(-0.18, 0.0, 0.0), bevel=0.0006, segs=2),
        # Front suppressor-height ramped blade
        bm_box((0.0, 0.1385, 0.0456), (0.0036, 0.0135, 0.0086), rot=(-0.12, 0.0, 0.0), bevel=0.0005, segs=2),
    ]
    pb.add_group("G18_IronSights", "glock18_hardware", J_SLIDE, sight_bms, smooth=False, uv_scale=14.0)
    trit_bms = [
        bm_cyl((-0.0058, -0.0392, 0.0472), (-0.0058, -0.0405, 0.0472), 0.0012, segs=12),
        bm_cyl((0.0058, -0.0392, 0.0472), (0.0058, -0.0405, 0.0472), 0.0012, segs=12),
        bm_cyl((0.0, 0.1318, 0.0472), (0.0, 0.1306, 0.0472), 0.0013, segs=12),
    ]
    pb.add_group("G18_TritiumDots", "glock18_tritium", J_SLIDE, trit_bms, smooth=True, uv_scale=20.0)

    # --- B. GOLD TiN PORTED MATCH BARREL & GUIDE ROD (J_BODY) ---
    brl_bms = [
        # Crowned fluted match barrel tube (protruding 6mm ahead of slide with crisp target crown)
        bm_tube_y(0.0, 0.0295, 0.018, 0.1545, 0.0073, 0.0046, segs=36),
        # Chamfered crown collar ring
        bm_tube_y(0.0, 0.0295, 0.148, 0.1552, 0.0075, 0.0048, segs=36),
        # Squared locking chamber hood block visible right inside the open ejection port!
        bm_box((0.0, 0.0335, 0.0315), (0.0168, 0.0305, 0.0165), bevel=0.0010, segs=2),
    ]
    pb.add_group("G18_BarrelTiN", "glock18_barrel", J_BODY, brl_bms, smooth=True, uv_scale=10.0)
    # Dark inner barrel bore plug + stainless recoil guide rod & spring cap
    recoil_bms = [
        bm_cyl((0.0, 0.050, 0.0295), (0.0, 0.132, 0.0295), 0.0045, segs=20),
        bm_cyl((0.0, 0.052, 0.0192), (0.0, 0.1488, 0.0192), 0.0042, segs=20),
        bm_cyl((0.0, 0.148, 0.0192), (0.0, 0.1502, 0.0192), 0.0028, segs=16),
    ]
    pb.add_group("G18_RecoilRod", "glock18_hardware", J_BODY, recoil_bms, smooth=True, uv_scale=12.0)

    # --- C. STIPPLED GEN-5 POLYMER FRAME, RAIL, FINGER GROOVES, MAGWELL (J_BODY) ---
    # Upper dustcover & rail frame (Y from -0.044 to +0.144, Z from +0.002 to +0.0158)
    frame_prof = [
        (-0.0138, 0.0032), (0.0138, 0.0032),
        (0.0144, 0.0155), (-0.0144, 0.0155),
    ]
    frame_bm = bm_extrude_profile_y(frame_prof, -0.038, 0.143, bevel=0.0011, segs=2)
    frame_obj = pb.add("G18_UpperFrame", "glock18_frame", J_BODY, frame_bm, smooth=False, uv_scale=8.0)

    # Picatinny 1913 under-barrel rail slots + side clamp grooves cut into dustcover!
    rail_cuts = []
    for i in range(3):
        ry = 0.096 + i * 0.0135
        rail_cuts.append(bm_box((0.0, ry, 0.0032), (0.032, 0.0052, 0.0048)))
    for sx in (-1.0, 1.0):
        rail_cuts.append(bm_box((sx * 0.0138, 0.114, 0.0068), (0.0036, 0.062, 0.0038)))
    # Sloped nose bevel under dustcover tip
    rail_cuts.append(bm_box((0.0, 0.147, 0.0030), (0.034, 0.014, 0.010), rot=(0.65, 0.0, 0.0)))
    pb.boolean_cut(frame_obj, rail_cuts)

    # Sculpted Ergonomic Glock Grip (109 deg rake, beavertail tang, finger grooves, palm swell!)
    grip_rings = []
    # Build 12 smooth lofted sections from top tang (Z=+0.008) down to grip base (Z=-0.096)
    grip_specs = [
        # (z,    y_center,  half_x, half_y, corner)
        (0.009, -0.012,     0.0140, 0.031,  0.0045),
        (0.002, -0.018,     0.0142, 0.029,  0.0050),
        (-0.008, -0.018,    0.0145, 0.024,  0.0055),  # high undercut neck
        (-0.018, -0.020,    0.0152, 0.0255, 0.0058),  # 1st finger groove crest
        (-0.028, -0.0235,   0.0156, 0.0265, 0.0060),  # palm swell
        (-0.038, -0.0265,   0.0158, 0.0258, 0.0060),  # 2nd finger groove
        (-0.048, -0.0298,   0.0156, 0.0268, 0.0060),  # crest
        (-0.058, -0.0332,   0.0154, 0.0256, 0.0060),  # 3rd finger groove
        (-0.068, -0.0368,   0.0152, 0.0265, 0.0058),
        (-0.080, -0.0410,   0.0150, 0.0262, 0.0055),
        (-0.092, -0.0452,   0.0152, 0.0268, 0.0050),
        (-0.098, -0.0472,   0.0156, 0.0274, 0.0045),
    ]
    for z, cy, rx, ry, cr in grip_specs:
        grip_rings.append(rounded_rect_ring_xy(0.0, cy, z, rx, ry, corner=cr, segs_corner=4, tilt_y=0.08))
    grip_bm = bm_loft_rings(grip_rings, cap_start=True, cap_end=True)
    pb.add("G18_GripBody", "glock18_frame", J_BODY, grip_bm, smooth=True, uv_scale=8.0)

    # Raised laser-stippled side & front/back grip panels (uses high-detail stipple PBR normal map!)
    stip_rings = []
    for z, cy, rx, ry, cr in grip_specs[2:-1]:
        stip_rings.append(rounded_rect_ring_xy(0.0, cy, z, rx + 0.00055, ry - 0.0015, corner=cr * 0.9, segs_corner=4, tilt_y=0.08))
    pb.add("G18_GripStipple", "glock18_grip", J_BODY, bm_loft_rings(stip_rings), smooth=True, uv_scale=12.0)

    # Sculpted Beavertail Tang blended seamlessly into rear grip neck + Squared Tactical Trigger Guard
    beaver_pts = [
        (-0.044, 0.0148), (-0.056, 0.0120), (-0.055, 0.0055),
        (-0.046, -0.0015), (-0.043, -0.0135), (-0.026, -0.0135), (-0.026, 0.0148),
    ]
    tg_pts = [
        # Outer loop traced as U-bar via 3 joined beveled segments for watertight precision
    ]
    frame_extra = [
        bm_extrude_profile_x(beaver_pts, -0.0128, 0.0128, bevel=0.0018, segs=2),
        # Trigger guard bottom horizontal bar (with tactical finger undercut)
        bm_box((0.0, 0.036, -0.0235), (0.0125, 0.055, 0.0052), rot=(-0.06, 0.0, 0.0), bevel=0.0012, segs=2),
        # Trigger guard front squared checkered vertical strut
        bm_box((0.0, 0.0655, -0.0095), (0.0125, 0.0062, 0.0315), rot=(-0.18, 0.0, 0.0), bevel=0.0012, segs=2),
        # Flared CNC Aluminum Tactical Magwell Funnel at grip base!
        bm_loft_rings([
            rounded_rect_ring_xy(0.0, -0.0458, -0.091, 0.0158, 0.0278, corner=0.0045, segs_corner=4, tilt_y=0.08),
            rounded_rect_ring_xy(0.0, -0.0480, -0.099, 0.0188, 0.0310, corner=0.0050, segs_corner=4, tilt_y=0.08),
            rounded_rect_ring_xy(0.0, -0.0492, -0.103, 0.0184, 0.0306, corner=0.0050, segs_corner=4, tilt_y=0.08),
        ]),
    ]
    pb.add_group("G18_FrameDetails", "glock18_frame", J_BODY, frame_extra, smooth=False, uv_scale=8.0)

    # Frame Controls, Steel Cross-Pins, Flat Match Trigger + Safe-Action Blade (J_BODY)
    ctrl_bms = [
        # Flat-faced match trigger shoe + center safety lever blade
        bm_box((0.0, 0.0345, -0.0072), (0.0068, 0.0055, 0.0235), rot=(-0.22, 0.0, 0.0), bevel=0.0008, segs=2),
        bm_box((0.0, 0.0372, -0.0085), (0.0024, 0.0042, 0.0175), rot=(-0.32, 0.0, 0.0), bevel=0.0004, segs=1),
        # Extended serrated slide stop lever (left side)
        bm_box((-0.0148, 0.016, 0.0125), (0.0026, 0.022, 0.0055), bevel=0.0006, segs=2),
        bm_box((-0.0158, 0.006, 0.0128), (0.0032, 0.0075, 0.0065), bevel=0.0006, segs=2),
        # Textured takedown lock tabs (both sides)
        bm_box((0.0, 0.056, 0.0110), (0.0305, 0.0048, 0.0058), bevel=0.0005, segs=1),
        # Textured reversible magazine release button (left side behind trigger guard)
        bm_box((-0.0145, 0.0045, -0.0145), (0.0042, 0.0095, 0.0085), bevel=0.0008, segs=2),
        # 3 Steel frame cross-pins (trigger pin, locking block pin, trigger housing pin)
        bm_cyl((-0.0146, 0.025, 0.0065), (0.0146, 0.025, 0.0065), 0.0019, segs=14),
        bm_cyl((-0.0146, 0.028, 0.0118), (0.0146, 0.028, 0.0118), 0.0016, segs=14),
        bm_cyl((-0.0146, -0.028, 0.0070), (0.0146, -0.028, 0.0070), 0.0017, segs=14),
    ]
    pb.add_group("G18_Controls", "glock18_hardware", J_BODY, ctrl_bms, smooth=False, uv_scale=12.0)

    # --- D. EXTENDED 20-RD TACTICAL MAGAZINE + BRASS ROUNDS (J_MAG) ---
    mag_rings = [
        rounded_rect_ring_xy(0.0, -0.016, -0.002, 0.0112, 0.0182, corner=0.0028, segs_corner=3, tilt_y=0.08),
        rounded_rect_ring_xy(0.0, -0.027, -0.035, 0.0112, 0.0182, corner=0.0028, segs_corner=3, tilt_y=0.08),
        rounded_rect_ring_xy(0.0, -0.038, -0.068, 0.0112, 0.0182, corner=0.0028, segs_corner=3, tilt_y=0.08),
        rounded_rect_ring_xy(0.0, -0.048, -0.098, 0.0112, 0.0182, corner=0.0028, segs_corner=3, tilt_y=0.08),
        rounded_rect_ring_xy(0.0, -0.0525, -0.111, 0.0114, 0.0186, corner=0.0028, segs_corner=3, tilt_y=0.08),
    ]
    mag_bms = [
        bm_loft_rings(mag_rings),
        # Machined +2 extended polymer/alloy tactical basepad with grip scallops
        bm_loft_rings([
            rounded_rect_ring_xy(0.0, -0.0518, -0.106, 0.0136, 0.0218, corner=0.0032, segs_corner=4, tilt_y=0.08),
            rounded_rect_ring_xy(0.0, -0.0562, -0.1195, 0.0144, 0.0230, corner=0.0032, segs_corner=4, tilt_y=0.08),
            rounded_rect_ring_xy(0.0, -0.0570, -0.1220, 0.0132, 0.0215, corner=0.0030, segs_corner=4, tilt_y=0.08),
        ]),
    ]
    pb.add_group("G18_Magazine", "glock18_hardware", J_MAG, mag_bms, smooth=False, uv_scale=10.0)
    # Visible gleaming 9mm brass rounds at top feed lips + rear witness holes!
    brass_bms = [
        bm_cyl((0.0, -0.026, -0.001), (0.0, -0.002, 0.0025), 0.0046, 0.0042, segs=16),
        bm_cyl((0.0, -0.028, -0.009), (0.0, -0.004, -0.0055), 0.0046, 0.0042, segs=16),
    ]
    pb.add_group("G18_Ammo", "glock18_brass", J_MAG, brass_bms, smooth=True, uv_scale=16.0)

    markers = {
        "weapon_hand_r": (0.0, -0.016, -0.044),
        "shell_eject": (0.015, 0.034, 0.033),
        "iron_rear": (0.0, -0.036, 0.0472),
        "iron_front": (0.0, 0.138, 0.0472),
        "muzzle_tip": (0.0, 0.1552, 0.0295),
        "rail_top": (0.0, 0.005, 0.0414),
        "rail_under": (0.0, 0.110, 0.0030),
    }
    return export_pistol_gltf(pb.records, mdefs, markers, out_dir, "glock18")


# =============================================================================
# 4. GUN 2: SIG P250 / M18 MODULAR TACTICAL (Two-Tone FDE Frame + Beveled Nitron Slide)
# =============================================================================

def build_p250():
    print("\n=== Building Precision Custom SIG P250 Tactical ===")
    bpy.ops.wm.read_factory_settings(use_empty=True)
    out_dir = os.path.join(MODELS_DIR, "p250")
    generate_shared_pistol_textures(out_dir, "p250")
    mdefs = make_mat_defs("p250", slide_ref=0.19, frame_ref=0.40, barrel_finish=False)
    pb = PistolBuilder(mdefs)

    # --- A. SIGNATURE SIG TRAPEZOIDAL BEVELED NITRON SLIDE (J_SLIDE) ---
    # Notice the distinctly angled upper slide facets & taller SIG bore axis!
    slide_prof = [
        (-0.0134, 0.0148), (0.0134, 0.0148),
        (0.0134, 0.0315), (0.0076, 0.0422),
        (-0.0076, 0.0422), (-0.0134, 0.0315),
    ]
    slide_bm = bm_extrude_profile_y(slide_prof, -0.048, 0.141, bevel=0.0010, segs=2)
    slide_obj = pb.add("P250_Slide", "p250_slide", J_SLIDE, slide_bm, smooth=False, uv_scale=7.0)

    cutters = []
    # Chamfered top-right ejection port
    cutters.append(bm_box((0.0065, 0.030, 0.0358), (0.0185, 0.032, 0.0165), bevel=0.0012, segs=2))
    # Signature SIG wide angled scallop rear serrations (6 bold cuts)
    for i in range(6):
        yy = -0.038 + i * 0.0064
        for sx in (-1.0, 1.0):
            cutters.append(bm_box((sx * 0.0132, yy, 0.0272), (0.0028, 0.0030, 0.0225), rot=(0.24, 0.0, 0.0)))
    # Forward SIG press-check serrations (4 bold cuts)
    for i in range(4):
        yy = 0.098 + i * 0.0064
        for sx in (-1.0, 1.0):
            cutters.append(bm_box((sx * 0.0132, yy, 0.0272), (0.0028, 0.0030, 0.0195), rot=(0.24, 0.0, 0.0)))
    # Front tapered nose relief + bore hole + recoil rod hole
    cutters.append(bm_cyl((0.0, 0.124, 0.0298), (0.0, 0.148, 0.0298), 0.0078, segs=28))
    cutters.append(bm_cyl((0.0, 0.125, 0.0192), (0.0, 0.148, 0.0192), 0.0046, segs=20))
    # Rear hammer clearance recess in underside of slide tail
    cutters.append(bm_box((0.0, -0.047, 0.0215), (0.0085, 0.012, 0.016)))
    pb.boolean_cut(slide_obj, cutters)

    # Flush anti-aliased laser-etched SIG P250 slide rollmarks on left & right flanks
    pb.add("P250_SlideDecalL", "p250_decal", J_SLIDE,
           bm_box((-0.01352, 0.048, 0.0235), (0.0003, 0.066, 0.0145)),
           smooth=False, decal_bounds=(0.015, 0.081, 0.0162, 0.0308, True))
    pb.add("P250_SlideDecalR", "p250_decal", J_SLIDE,
           bm_box((0.01352, 0.072, 0.0235), (0.0003, 0.042, 0.0130)),
           smooth=False, decal_bounds=(0.051, 0.093, 0.0170, 0.0300, False))

    # External pinned extractor, optic plate + screws, loaded chamber indicator, rear slide cap (J_SLIDE)
    slide_hw = [
        bm_box((0.0128, 0.007, 0.0300), (0.0026, 0.020, 0.0056), bevel=0.0005, segs=1),
        bm_box((0.0, -0.008, 0.0420), (0.0142, 0.034, 0.0018), bevel=0.0004, segs=2),
        bm_cyl((-0.0045, -0.018, 0.0415), (-0.0045, -0.018, 0.0433), 0.0016, segs=12),
        bm_cyl((0.0045, -0.018, 0.0415), (0.0045, -0.018, 0.0433), 0.0016, segs=12),
        # Tactile Loaded Chamber Indicator tab behind ejection port
        bm_box((0.0, 0.0135, 0.0424), (0.0036, 0.0095, 0.0026), rot=(-0.10, 0.0, 0.0), bevel=0.0004, segs=1),
    ]
    pb.add_group("P250_SlideHW", "p250_hardware", J_SLIDE, slide_hw, smooth=False, uv_scale=12.0)

    # SIGLITE Contrast 3-Dot Combat Sights (J_SLIDE)
    sights = [
        bm_box((0.0, -0.037, 0.0432), (0.0165, 0.0110, 0.0030), bevel=0.0005, segs=2),
        bm_box((-0.0052, -0.038, 0.0470), (0.0052, 0.0092, 0.0068), rot=(-0.22, 0.0, 0.0), bevel=0.0006, segs=2),
        bm_box((0.0052, -0.038, 0.0470), (0.0052, 0.0092, 0.0068), rot=(-0.22, 0.0, 0.0), bevel=0.0006, segs=2),
        bm_box((0.0, 0.132, 0.0458), (0.0038, 0.0125, 0.0076), rot=(-0.14, 0.0, 0.0), bevel=0.0005, segs=2),
    ]
    pb.add_group("P250_Sights", "p250_hardware", J_SLIDE, sights, smooth=False, uv_scale=14.0)
    trits = [
        bm_cyl((-0.0052, -0.0418, 0.0474), (-0.0052, -0.0432, 0.0474), 0.0011, segs=12),
        bm_cyl((0.0052, -0.0418, 0.0474), (0.0052, -0.0432, 0.0474), 0.0011, segs=12),
        bm_cyl((0.0, 0.1260, 0.0472), (0.0, 0.1248, 0.0472), 0.0012, segs=12),
    ]
    pb.add_group("P250_Tritium", "p250_tritium", J_SLIDE, trits, smooth=True, uv_scale=20.0)

    # --- B. SATIN STAINLESS MATCH BARREL & GUIDE ROD (J_BODY) ---
    brl = [
        bm_tube_y(0.0, 0.0298, 0.016, 0.1445, 0.0074, 0.0046, segs=36),
        bm_box((0.0, 0.030, 0.0322), (0.0172, 0.030, 0.0160), bevel=0.0012, segs=2),
        bm_cyl((0.0, 0.052, 0.0192), (0.0, 0.1415, 0.0192), 0.0042, segs=20),
    ]
    pb.add_group("P250_StainlessBarrel", "p250_barrel", J_BODY, brl, smooth=True, uv_scale=10.0)
    pb.add("P250_BoreCore", "p250_hardware", J_BODY, bm_cyl((0.0, 0.045, 0.0298), (0.0, 0.125, 0.0298), 0.0045, segs=20), smooth=True)

    # --- C. COYOTE FDE MODULAR X-CARRY POLYMER GRIP MODULE (J_BODY) ---
    # Distinctive SIG curved sculpted frame with deep thumb relief + 3-slot Picatinny rail
    f_prof = [
        (-0.0142, 0.0018), (0.0142, 0.0018),
        (0.0150, 0.0148), (-0.0150, 0.0148),
    ]
    f_bm = bm_extrude_profile_y(f_prof, -0.044, 0.137, bevel=0.0012, segs=2)
    f_obj = pb.add("P250_UpperFrame", "p250_frame", J_BODY, f_bm, smooth=False, uv_scale=8.0)
    rcuts = []
    for i in range(3):
        ry = 0.090 + i * 0.0132
        rcuts.append(bm_box((0.0, ry, 0.0018), (0.034, 0.0052, 0.0048)))
    for sx in (-1.0, 1.0):
        rcuts.append(bm_box((sx * 0.0144, 0.108, 0.0058), (0.0038, 0.060, 0.0036)))
    rcuts.append(bm_box((0.0, 0.141, 0.0020), (0.036, 0.015, 0.011), rot=(0.58, 0.0, 0.0)))
    pb.boolean_cut(f_obj, rcuts)

    # Ergonomic rounded SIG grip (steeper 106 deg classic SIG angle, deep curved backstrap swell, NO finger grooves)
    grip_specs = [
        (0.008, -0.015,  0.0146, 0.030,  0.0062),
        (0.000, -0.020,  0.0148, 0.027,  0.0068),
        (-0.010, -0.020, 0.0148, 0.0245, 0.0070),
        (-0.022, -0.023, 0.0160, 0.0268, 0.0074),  # ergonomic SIG palm contour
        (-0.036, -0.027, 0.0166, 0.0278, 0.0076),
        (-0.052, -0.0315, 0.0164, 0.0272, 0.0076),
        (-0.068, -0.0360, 0.0158, 0.0264, 0.0072),
        (-0.082, -0.0402, 0.0156, 0.0262, 0.0066),
        (-0.094, -0.0438, 0.0164, 0.0275, 0.0058),  # subtle integral flare
    ]
    pb.add("P250_GripModule", "p250_frame", J_BODY,
           bm_loft_rings([rounded_rect_ring_xy(0.0, cy, z, rx, ry, corner=cr, segs_corner=5, tilt_y=0.06) for z, cy, rx, ry, cr in grip_specs]),
           smooth=True, uv_scale=8.0)
    # Recessed micro-pebble stippled side grip panels
    pb.add("P250_GripStipple", "p250_grip", J_BODY,
           bm_loft_rings([rounded_rect_ring_xy(0.0, cy, z, rx + 0.00055, ry - 0.0022, corner=cr * 0.9, segs_corner=5, tilt_y=0.06) for z, cy, rx, ry, cr in grip_specs[2:-1]]),
           smooth=True, uv_scale=12.0)

    # Sweeping SIG Beavertail Tang blended smoothly into rear grip neck + Rounded Combat Trigger Guard
    beaver_pts = [
        (-0.044, 0.0144), (-0.061, 0.0114), (-0.060, 0.0058),
        (-0.048, -0.0010), (-0.044, -0.0145), (-0.028, -0.0145), (-0.028, 0.0144),
    ]
    tg_pts = [
        (0.004, -0.018), (0.046, -0.024), (0.064, -0.015), (0.066, 0.003),
        (0.059, 0.003), (0.058, -0.012), (0.044, -0.019), (0.004, -0.013),
    ]
    pb.add_group("P250_FrameSculpt", "p250_frame", J_BODY, [
        bm_extrude_profile_x(beaver_pts, -0.0130, 0.0130, bevel=0.0020, segs=3),
        bm_extrude_profile_x(tg_pts, -0.0062, 0.0062, bevel=0.0014, segs=2),
    ], smooth=True, uv_scale=8.0)

    # Signature SIG Controls: Rotary Takedown Lever, Ambi Slide Catch, Curved DAO Trigger, Recessed Bobbed Hammer!
    ctrls = [
        # Signature SIG rotary takedown lever (left side!)
        bm_cyl((-0.0145, 0.054, 0.0095), (-0.0180, 0.054, 0.0095), 0.0052, segs=22),
        bm_box((-0.0178, 0.045, 0.0085), (0.0030, 0.0155, 0.0048), rot=(-0.12, 0.0, 0.0), bevel=0.0007, segs=2),
        # Ambidextrous low-profile SIG slide catch levers
        bm_box((-0.0154, 0.008, 0.0122), (0.0028, 0.024, 0.0046), bevel=0.0006, segs=2),
        bm_box((0.0154, 0.008, 0.0122), (0.0024, 0.020, 0.0042), bevel=0.0006, segs=2),
        # Triangular ergonomic SIG magazine release button
        bm_box((-0.0152, 0.002, -0.0155), (0.0040, 0.0105, 0.0085), bevel=0.0009, segs=2),
        # Smooth curved brushed combat DAO trigger
        bm_extrude_profile_x([
            (0.036, 0.004), (0.040, 0.004), (0.036, -0.008), (0.041, -0.018),
            (0.036, -0.019), (0.031, -0.008),
        ], -0.0036, 0.0036, bevel=0.0008, segs=2),
        # Bobbed internal-style DAO hammer visible in rear tang channel
        bm_cyl((-0.0032, -0.0465, 0.0205), (0.0032, -0.0465, 0.0205), 0.0068, segs=18),
        # Frame steel takedown & fire-control pins
        bm_cyl((-0.0152, -0.032, 0.0075), (0.0152, -0.032, 0.0075), 0.0018, segs=14),
        bm_cyl((-0.0152, 0.022, 0.0072), (0.0152, 0.022, 0.0072), 0.0017, segs=14),
    ]
    pb.add_group("P250_Controls", "p250_hardware", J_BODY, ctrls, smooth=False, uv_scale=12.0)

    # --- D. FLUSH-FIT STEEL 13-RD MAGAZINE + BRASS ROUNDS (J_MAG) ---
    mag_bms = [
        bm_loft_rings([
            rounded_rect_ring_xy(0.0, -0.019, -0.002, 0.0110, 0.0180, corner=0.0030, segs_corner=3, tilt_y=0.06),
            rounded_rect_ring_xy(0.0, -0.027, -0.033, 0.0110, 0.0180, corner=0.0030, segs_corner=3, tilt_y=0.06),
            rounded_rect_ring_xy(0.0, -0.036, -0.064, 0.0110, 0.0180, corner=0.0030, segs_corner=3, tilt_y=0.06),
            rounded_rect_ring_xy(0.0, -0.044, -0.095, 0.0110, 0.0180, corner=0.0030, segs_corner=3, tilt_y=0.06),
        ]),
        # Beveled polymer SIG floorplate with ergonomic front pinky toe!
        bm_loft_rings([
            rounded_rect_ring_xy(0.0, -0.0445, -0.094, 0.0154, 0.0268, corner=0.0052, segs_corner=4, tilt_y=0.06),
            rounded_rect_ring_xy(0.0, -0.0462, -0.1045, 0.0156, 0.0278, corner=0.0052, segs_corner=4, tilt_y=0.06),
            rounded_rect_ring_xy(0.0, -0.0470, -0.1072, 0.0140, 0.0255, corner=0.0046, segs_corner=4, tilt_y=0.06),
        ]),
    ]
    pb.add_group("P250_Magazine", "p250_hardware", J_MAG, mag_bms, smooth=False, uv_scale=10.0)
    pb.add_group("P250_Ammo", "p250_brass", J_MAG, [
        bm_cyl((0.0, -0.028, -0.001), (0.0, -0.004, 0.0025), 0.0046, 0.0042, segs=16),
    ], smooth=True, uv_scale=16.0)

    markers = {
        "weapon_hand_r": (0.0, -0.018, -0.042),
        "shell_eject": (0.015, 0.030, 0.035),
        "iron_rear": (0.0, -0.039, 0.0474),
        "iron_front": (0.0, 0.132, 0.0472),
        "muzzle_tip": (0.0, 0.1445, 0.0298),
        "rail_top": (0.0, 0.002, 0.0422),
        "rail_under": (0.0, 0.104, 0.0016),
    }
    return export_pistol_gltf(pb.records, mdefs, markers, out_dir, "p250")


# =============================================================================
# 5. GUN 3: IMI DESERT EAGLE .50 AE MARK XIX (Triangular Fluted Barrel, Picatinny Top Rail, Brushed Stainless)
# =============================================================================

def build_deagle():
    print("\n=== Building Precision Custom Desert Eagle .50 AE Mark XIX ===")
    bpy.ops.wm.read_factory_settings(use_empty=True)
    out_dir = os.path.join(MODELS_DIR, "deagle")
    generate_shared_pistol_textures(out_dir, "deagle")
    mdefs = make_mat_defs("deagle", slide_ref=0.60, frame_ref=0.45, barrel_finish=False)
    pb = PistolBuilder(mdefs)

    # --- A. ICONIC FIXED TRIANGULAR HEAVY .50 AE BARREL & FULL TOP WEAVER RAIL (J_BODY) ---
    # Distinctive sloped Desert Eagle triangular barrel cross-section!
    # Runs from chamber breech (Y=+0.056) all the way to the massive nose at Y=+0.204!
    brl_prof = [
        (-0.0152, 0.0155), (0.0152, 0.0155),
        (0.0152, 0.0245), (0.0098, 0.0488),
        (-0.0098, 0.0488), (-0.0152, 0.0245),
    ]
    brl_bm = bm_extrude_profile_y(brl_prof, 0.052, 0.204, bevel=0.0012, segs=2)
    brl_obj = pb.add("DE_TriangularBarrel", "deagle_slide", J_BODY, brl_bm, smooth=False, uv_scale=6.0)

    b_cuts = []
    # 7 crisp Weaver/Picatinny transverse mounting slots along the top barrel rail!
    for i in range(7):
        ry = 0.068 + i * 0.0155
        b_cuts.append(bm_box((0.0, ry, 0.0488), (0.024, 0.0058, 0.0046)))
    # Side Picatinny bevel grooves along top flanks
    for sx in (-1.0, 1.0):
        b_cuts.append(bm_box((sx * 0.0108, 0.120, 0.0445), (0.0036, 0.124, 0.0034), rot=(0.0, sx * 0.30, 0.0)))
        # Iconic Desert Eagle sculpted side weight-reduction scallops along barrel flanks!
        b_cuts.append(bm_box((sx * 0.0148, 0.132, 0.0285), (0.0042, 0.098, 0.0095), rot=(0.0, sx * 0.20, 0.0), bevel=0.0012, segs=2))
    # Integral twin top muzzle compensator ports (Mark XIX L5/Comp style)
    for i in range(2):
        py = 0.175 + i * 0.0125
        for sx in (-1.0, 1.0):
            b_cuts.append(bm_box((sx * 0.0042, py, 0.0470), (0.0038, 0.0068, 0.012), rot=(0.18, sx * 0.24, 0.0)))
    # Massive .50 AE (12.7mm) bore + dark muzzle crown chamfer!
    b_cuts.append(bm_cyl((0.0, 0.145, 0.0315), (0.0, 0.212, 0.0315), 0.0068, segs=32))
    # Front muzzle chin bevel
    b_cuts.append(bm_box((0.0, 0.206, 0.0165), (0.038, 0.014, 0.010), rot=(0.60, 0.0, 0.0)))
    pb.boolean_cut(brl_obj, b_cuts)

    # Flush dark-etched DESERT EAGLE .50 AE MK XIX rollmark on barrel flanks (just below angled scallop)
    pb.add("DE_BarrelDecalL", "deagle_decal", J_BODY,
           bm_box((-0.01532, 0.126, 0.0200), (0.0003, 0.096, 0.0088)),
           smooth=False, decal_bounds=(0.078, 0.174, 0.0156, 0.0244, True))
    pb.add("DE_BarrelDecalR", "deagle_decal", J_BODY,
           bm_box((0.01532, 0.126, 0.0200), (0.0003, 0.096, 0.0088)),
           smooth=False, decal_bounds=(0.078, 0.174, 0.0156, 0.0244, False))

    # Dark recessed .50 AE barrel bore sleeve + heavy gas cylinder & front lock plug underneath barrel
    pb.add_group("DE_BoreAndGas", "deagle_barrel", J_BODY, [
        bm_tube_y(0.0, 0.0315, 0.120, 0.2044, 0.0072, 0.0062, segs=32),
        bm_cyl((0.0, 0.060, 0.0315), (0.0, 0.155, 0.0315), 0.0061, segs=24),
        # Front gas block plug under barrel nose
        bm_cyl((0.0, 0.190, 0.0135), (0.0, 0.2025, 0.0135), 0.0055, segs=20),
    ], smooth=True, uv_scale=12.0)

    # --- B. HEAVY REAR-RECIPROCATING MAGNUM SLIDE + WING SAFETIES (J_SLIDE) ---
    # Classic Desert Eagle slide wraps the rear of the gun (Y: -0.058 .. +0.068) with huge open top breech!
    s_prof = [
        (-0.0164, 0.0145), (0.0164, 0.0145),
        (0.0164, 0.0345), (0.0112, 0.0488),
        (-0.0112, 0.0488), (-0.0164, 0.0345),
    ]
    sl_bm = bm_extrude_profile_y(s_prof, -0.056, 0.062, bevel=0.0012, segs=2)
    sl_obj = pb.add("DE_Slide", "deagle_slide", J_SLIDE, sl_bm, smooth=False, uv_scale=6.0)

    s_cuts = []
    # Iconic huge open-top scalloped ejection port exposing the rotating multi-lug bolt!
    s_cuts.append(bm_box((0.002, 0.025, 0.0415), (0.0265, 0.056, 0.0245), bevel=0.0022, segs=2))
    # Deep bold rear angled serrations (7 crisp CNC grooves on both sides)
    for i in range(7):
        yy = -0.048 + i * 0.0065
        for sx in (-1.0, 1.0):
            s_cuts.append(bm_box((sx * 0.0162, yy, 0.0300), (0.0032, 0.0030, 0.0265), rot=(0.24, 0.0, 0.0)))
    # Sloped rear tail bevel + hammer slot
    s_cuts.append(bm_box((0.0, -0.056, 0.0205), (0.0115, 0.016, 0.021)))
    pb.boolean_cut(sl_obj, s_cuts)

    # Rotating multi-lug bolt body visible inside open ejection port + Ambi Wing Safety Levers + Rear Sight (J_SLIDE)
    sl_hw = [
        # Rotating bolt cylinder inside breech
        bm_cyl((0.0, -0.005, 0.0325), (0.0, 0.054, 0.0325), 0.0096, segs=24),
        # Ambidextrous Desert Eagle slide-mounted wing safety levers!
        bm_cyl((-0.0145, -0.042, 0.0375), (0.0145, -0.042, 0.0375), 0.0050, segs=18),
        bm_box((-0.0178, -0.034, 0.0375), (0.0040, 0.018, 0.0068), rot=(-0.10, 0.0, 0.0), bevel=0.0009, segs=2),
        bm_box((0.0178, -0.034, 0.0375), (0.0040, 0.018, 0.0068), rot=(-0.10, 0.0, 0.0), bevel=0.0009, segs=2),
        # Rear combat dovetail notch sight on slide
        bm_box((0.0, -0.046, 0.0502), (0.0195, 0.012, 0.0036), bevel=0.0005, segs=2),
        bm_box((-0.0062, -0.047, 0.0542), (0.0060, 0.010, 0.0068), rot=(-0.18, 0.0, 0.0), bevel=0.0006, segs=2),
        bm_box((0.0062, -0.047, 0.0542), (0.0060, 0.010, 0.0068), rot=(-0.18, 0.0, 0.0), bevel=0.0006, segs=2),
    ]
    pb.add_group("DE_SlideHardware", "deagle_barrel", J_SLIDE, sl_hw, smooth=False, uv_scale=12.0)

    # Ramped front combat blade mounted on the fixed barrel nose (J_BODY)
    pb.add_group("DE_FrontSight", "deagle_barrel", J_BODY, [
        bm_box((0.0, 0.193, 0.0528), (0.0042, 0.0155, 0.0085), rot=(-0.22, 0.0, 0.0), bevel=0.0005, segs=2),
    ], smooth=False, uv_scale=14.0)
    pb.add_group("DE_Tritium", "deagle_tritium", J_SLIDE, [
        bm_cyl((-0.0062, -0.0512, 0.0546), (-0.0062, -0.0525, 0.0546), 0.0012, segs=12),
        bm_cyl((0.0062, -0.0512, 0.0546), (0.0062, -0.0525, 0.0546), 0.0012, segs=12),
    ], smooth=True, uv_scale=20.0)
    pb.add("DE_FrontTritium", "deagle_tritium", J_BODY,
           bm_cyl((0.0, 0.1862, 0.0546), (0.0, 0.1848, 0.0546), 0.0014, segs=12), smooth=True, uv_scale=20.0)

    # --- C. MASSIVE STEEL MAGNUM FRAME, HOOKED TRIGGER GUARD & EXPOSED HAMMER (J_BODY) ---
    # Heavy under-barrel frame & gas cylinder dustcover running all the way under the barrel!
    df_prof = [
        (-0.0148, 0.0025), (0.0148, 0.0025),
        (0.0158, 0.0155), (-0.0158, 0.0155),
    ]
    df_bm = bm_extrude_profile_y(df_prof, -0.052, 0.196, bevel=0.0014, segs=2)
    df_obj = pb.add("DE_HeavyFrame", "deagle_frame", J_BODY, df_bm, smooth=False, uv_scale=6.0)
    # Tapered classic Desert Eagle under-nose bevel + bottom twin-rail accessory cuts
    df_cuts = [
        bm_box((0.0, 0.200, 0.0025), (0.038, 0.020, 0.012), rot=(0.45, 0.0, 0.0)),
        bm_box((0.0, 0.145, 0.0022), (0.036, 0.0055, 0.0045)),
        bm_box((0.0, 0.165, 0.0022), (0.036, 0.0055, 0.0045)),
    ]
    pb.boolean_cut(df_obj, df_cuts)

    # Massive steel grip frame core (wide magnum front-to-back to house .50 AE cartridges!)
    g_specs = [
        (0.010, -0.020,  0.0152, 0.0355, 0.0055),
        (-0.002, -0.024, 0.0154, 0.0335, 0.0060),
        (-0.016, -0.025, 0.0158, 0.0320, 0.0062),
        (-0.034, -0.030, 0.0164, 0.0328, 0.0065),
        (-0.054, -0.036, 0.0164, 0.0330, 0.0065),
        (-0.074, -0.042, 0.0162, 0.0328, 0.0062),
        (-0.094, -0.048, 0.0160, 0.0332, 0.0055),
        (-0.104, -0.051, 0.0162, 0.0338, 0.0050),
    ]
    pb.add("DE_SteelGripFrame", "deagle_frame", J_BODY,
           bm_loft_rings([rounded_rect_ring_xy(0.0, cy, z, rx, ry, corner=cr, segs_corner=4, tilt_y=0.05) for z, cy, rx, ry, cr in g_specs]),
           smooth=True, uv_scale=7.0)

    # Wraparound Hogue-style thick checkered black rubber grip panels (iconic Desert Eagle contrast!)
    hogue_specs = [
        (-0.014, -0.027, 0.0172, 0.0310, 0.0065),
        (-0.030, -0.0315, 0.0184, 0.0320, 0.0072),
        (-0.050, -0.0375, 0.0188, 0.0324, 0.0075),
        (-0.070, -0.0435, 0.0184, 0.0320, 0.0072),
        (-0.090, -0.0495, 0.0176, 0.0316, 0.0065),
        (-0.099, -0.0522, 0.0170, 0.0312, 0.0058),
    ]
    pb.add("DE_RubberGrips", "deagle_grip", J_BODY,
           bm_loft_rings([rounded_rect_ring_xy(0.0, cy, z, rx, ry, corner=cr, segs_corner=5, tilt_y=0.05) for z, cy, rx, ry, cr in hogue_specs]),
           smooth=True, uv_scale=11.0)

    # Iconic Heavy Beavertail Tang + Hooked Combat Trigger Guard (classic Desert Eagle finger-hook!)
    de_beaver = [
        (-0.052, 0.0145), (-0.070, 0.0105), (-0.068, 0.0030),
        (-0.052, -0.0050), (-0.032, -0.0010), (-0.032, 0.0145),
    ]
    de_tg = [
        (0.005, -0.022), (0.052, -0.029), (0.074, -0.024), (0.078, -0.016),
        (0.071, -0.008), (0.074, 0.004), (0.065, 0.004), (0.063, -0.014),
        (0.050, -0.022), (0.005, -0.015),
    ]
    pb.add_group("DE_FrameSculpt", "deagle_frame", J_BODY, [
        bm_extrude_profile_x(de_beaver, -0.0140, 0.0140, bevel=0.0022, segs=3),
        bm_extrude_profile_x(de_tg, -0.0072, 0.0072, bevel=0.0015, segs=2),
    ], smooth=False, uv_scale=7.0)

    # Exposed Serrated Magnum Spur Hammer, Wide Grooved Match Trigger, Heavy Slide Stop, Grip Screws & Medallion!
    de_ctrls = [
        # Exposed serrated Desert Eagle spur hammer!
        bm_extrude_profile_x([
            (-0.052, 0.014), (-0.068, 0.024), (-0.071, 0.032), (-0.063, 0.035),
            (-0.053, 0.028), (-0.046, 0.020),
        ], -0.0042, 0.0042, bevel=0.0010, segs=2),
        # Wide grooved match trigger
        bm_extrude_profile_x([
            (0.038, 0.004), (0.043, 0.004), (0.039, -0.009), (0.045, -0.021),
            (0.038, -0.022), (0.033, -0.009),
        ], -0.0045, 0.0045, bevel=0.0009, segs=2),
        # Heavy extended slide stop lever (left) & barrel release lock (right)
        bm_box((-0.0168, 0.020, 0.0120), (0.0032, 0.028, 0.0062), bevel=0.0008, segs=2),
        bm_box((0.0168, 0.066, 0.0110), (0.0032, 0.016, 0.0075), bevel=0.0008, segs=2),
        # Oversized round checkered mag release button (left)
        bm_cyl((-0.0158, 0.002, -0.0175), (-0.0195, 0.002, -0.0175), 0.0052, segs=18),
        # Twin recessed Torx grip screws (both sides)
        bm_cyl((-0.0185, -0.026, -0.025), (0.0185, -0.026, -0.025), 0.0030, segs=14),
        bm_cyl((-0.0185, -0.048, -0.082), (0.0185, -0.048, -0.082), 0.0030, segs=14),
    ]
    pb.add_group("DE_Controls", "deagle_barrel", J_BODY, de_ctrls, smooth=False, uv_scale=12.0)

    # --- D. HEAVY STEEL 7-RD .50 AE MAGNUM MAGAZINE + MASSIVE .50 AE BRASS CARTRIDGE (J_MAG) ---
    de_mag = [
        bm_loft_rings([
            rounded_rect_ring_xy(0.0, -0.022, -0.002, 0.0118, 0.0235, corner=0.0030, segs_corner=3, tilt_y=0.05),
            rounded_rect_ring_xy(0.0, -0.032, -0.036, 0.0118, 0.0235, corner=0.0030, segs_corner=3, tilt_y=0.05),
            rounded_rect_ring_xy(0.0, -0.041, -0.070, 0.0118, 0.0235, corner=0.0030, segs_corner=3, tilt_y=0.05),
            rounded_rect_ring_xy(0.0, -0.051, -0.104, 0.0118, 0.0235, corner=0.0030, segs_corner=3, tilt_y=0.05),
        ]),
        # Thick machined magnum alloy basepad
        bm_loft_rings([
            rounded_rect_ring_xy(0.0, -0.0512, -0.103, 0.0168, 0.0342, corner=0.0046, segs_corner=4, tilt_y=0.05),
            rounded_rect_ring_xy(0.0, -0.0532, -0.1145, 0.0172, 0.0352, corner=0.0046, segs_corner=4, tilt_y=0.05),
            rounded_rect_ring_xy(0.0, -0.0542, -0.1175, 0.0155, 0.0328, corner=0.0042, segs_corner=4, tilt_y=0.05),
        ]),
    ]
    pb.add_group("DE_Magazine", "deagle_barrel", J_MAG, de_mag, smooth=False, uv_scale=10.0)
    # Massive gleaming .50 AE brass cartridge at feed lips!
    pb.add_group("DE_Ammo50AE", "deagle_brass", J_MAG, [
        bm_cyl((0.0, -0.036, 0.000), (0.0, 0.002, 0.0035), 0.0066, 0.0063, segs=18),
        bm_cyl((0.0, 0.002, 0.0035), (0.0, 0.012, 0.0044), 0.0063, 0.0035, segs=18),
    ], smooth=True, uv_scale=16.0)

    markers = {
        "weapon_hand_r": (0.0, -0.022, -0.048),
        "shell_eject": (0.019, 0.025, 0.038),
        "iron_rear": (0.0, -0.047, 0.0546),
        "iron_front": (0.0, 0.193, 0.0546),
        "muzzle_tip": (0.0, 0.2044, 0.0315),
        "rail_top": (0.0, 0.105, 0.0488),
        "rail_under": (0.0, 0.155, 0.0022),
    }
    return export_pistol_gltf(pb.records, mdefs, markers, out_dir, "deagle")


def main():
    t1 = build_glock18()
    t2 = build_p250()
    t3 = build_deagle()
    print(f"\n=== ALL 3 PRECISION CUSTOM PISTOLS BUILT: Glock-18C ({t1} tris), SIG P250 ({t2} tris), Desert Eagle ({t3} tris) ===")


if __name__ == "__main__":
    main()
