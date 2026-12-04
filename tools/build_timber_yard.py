#!/usr/bin/env python3
"""
Builds the Vectorpoint realistic sample map `vp_timber_yard` using authentic 2K Quixel Megascans
PBR texture sets downloaded from Fab.com:
  1. Mud Tire Tracks              -> muddy haul road with sculpted wheel ruts, POM depth & mirror puddles
  2. Construction Gravel          -> heavy-equipment gravel yard aprons & shoulders with POM & damp pools
  3. Concrete Damaged             -> loading slabs, Jersey barriers, retaining walls, bunkers & culvert pipes
  4. Mossy Forest Floor           -> mossy wooded flank trails & forest perimeter floor
  5. Forest Nordic Tree Bark      -> towering wind-animated conifers & stacked raw timber log piles

Outputs:
  - models/maps/timber_yard/game/timber_yard.gltf + timber_yard.bin + tex/*.png
  - levels/vp_timber_yard.lvl (1:1 solid collision boxes for EVERY object, spawns, sites, callouts, lights)
"""

import io
import json
import math
import os
import random
import zipfile

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

MAP_KEY = "timber_yard"
LEVEL_NAME = "vp_timber_yard"
MAP_W = 54.0
MAP_D = 48.0

QUIXEL_DIR = r"C:\Users\Tim\.gemini\antigravity\brain\22ddd411-2565-4e2e-8d46-3f80ba652f4d\browser_sandbox\downloads"

QUIXEL_ZIPS = {
    "mud":      "mud_tire_tracks_td0jdges_2k.zip",
    "gravel":   "construction_gravel_pjwth0_2k.zip",
    "concrete": "concrete_damaged_ogiqr20_2k.zip",
    "moss":     "mossy_forest_floor_vfylbge_2k.zip",
    "bark":     "forest_nordic_tree_bark_wood_medium_xerodh3_2k.zip",
}


def log(msg):
    print(f"[timber_yard] {msg}", flush=True)


# ---------------------------------------------------------------------------
# 1. Quixel 2K Texture Unpacking & ORMH (AO, Roughness, Metal, Height) Packing
# ---------------------------------------------------------------------------

def unpack_quixel_sets(tex_dir, max_dim=1024):
    """Unpacks all 5 downloaded Quixel Megascans 2K zips into Vectorpoint Albedo + Normal + RGBA ORMH PNGs.
    RaoTex.a carries the percentile-normalized real Quixel photogrammetry Displacement map for POM & puddles!"""
    os.makedirs(tex_dir, exist_ok=True)
    out = {}
    for key, zname in QUIXEL_ZIPS.items():
        zpath = os.path.join(QUIXEL_DIR, zname)
        if not os.path.isfile(zpath):
            raise FileNotFoundError(f"Missing Quixel Megascans archive: {zpath}")
        alb_p = os.path.join(tex_dir, f"qx_{key}_albedo.png")
        nrm_p = os.path.join(tex_dir, f"qx_{key}_normal.png")
        orm_p = os.path.join(tex_dir, f"qx_{key}_ormh.png")

        with zipfile.ZipFile(zpath) as z:
            names = z.namelist()
            def pick(sub):
                for n in names:
                    if sub.lower() in n.lower() and n.lower().endswith((".jpg", ".jpeg", ".png")):
                        return n
                return None

            def load_img(sub, mode="RGB"):
                fn = pick(sub)
                if not fn:
                    return None
                im = Image.open(io.BytesIO(z.read(fn))).convert(mode)
                if max(im.size) > max_dim:
                    im = im.resize((max_dim, max_dim), Image.Resampling.LANCZOS)
                return im

            alb = load_img("basecolor", "RGB")
            nrm = load_img("normal", "RGB")
            ao  = load_img("_ao.", "L") or load_img("ao", "L")
            cav = load_img("cavity", "L")
            rgh = load_img("roughness", "L")
            dsp = load_img("displacement", "L") or load_img("bump", "L")

            if alb is None or nrm is None:
                raise RuntimeError(f"Incomplete Quixel maps in {zname}: {names}")

            W, H = alb.size
            def to_arr(im, default_val):
                if im is None:
                    return np.full((H, W), default_val, dtype=np.float32)
                if im.size != (W, H):
                    im = im.resize((W, H), Image.Resampling.LANCZOS)
                return np.asarray(im, dtype=np.float32) / 255.0

            ao_a = to_arr(ao, 1.0)
            if cav is not None:
                cav_a = to_arr(cav, 1.0)
                ao_a = np.clip(ao_a * (0.68 + 0.32 * cav_a), 0.0, 1.0)
            rgh_a = to_arr(rgh, 0.82)
            # Keep mud & gravel natural outdoor roughness range while letting puddles drop to 0.022 in shader
            if key == "mud":
                rgh_a = np.clip(rgh_a * 0.82, 0.24, 0.92)
            elif key == "bark":
                rgh_a = np.clip(rgh_a * 1.05, 0.55, 0.96)
            met_a = np.zeros((H, W), dtype=np.float32)

            # Percentile-stretch photogrammetry Displacement so 0.0 = deepest rut/crevice and 1.0 = highest crest
            dsp_a = to_arr(dsp, 0.5)
            lo, hi = float(np.percentile(dsp_a, 2.0)), float(np.percentile(dsp_a, 98.0))
            if hi - lo > 1e-3:
                dsp_a = np.clip((dsp_a - lo) / (hi - lo), 0.0, 1.0)

            ormh = np.stack([
                np.clip(ao_a * 255.0, 0, 255).astype(np.uint8),
                np.clip(rgh_a * 255.0, 0, 255).astype(np.uint8),
                np.clip(met_a * 255.0, 0, 255).astype(np.uint8),
                np.clip(dsp_a * 255.0, 0, 255).astype(np.uint8),
            ], axis=-1)

            alb.save(alb_p, optimize=False)
            nrm.save(nrm_p, optimize=False)
            Image.fromarray(ormh, mode="RGBA").save(orm_p, optimize=False)
            log(f"Packed Quixel 2K -> {key} ({W}x{H}, disp [{lo:.2f}..{hi:.2f}])")

        out[key] = (
            f"tex/qx_{key}_albedo.png",
            f"tex/qx_{key}_normal.png",
            f"tex/qx_{key}_ormh.png",
        )
    return out


# ---------------------------------------------------------------------------
# 2. High-Detail Procedural Foliage & Industrial PBR Textures (Pine, Fern, Steel, Timber End)
# ---------------------------------------------------------------------------

def height_to_normal(h, strength=3.0):
    gx = np.roll(h, -1, axis=1) - np.roll(h, 1, axis=1)
    gy = np.roll(h, -1, axis=0) - np.roll(h, 1, axis=0)
    nx = -gx * strength
    ny = gy * strength  # OpenGL +Y up
    nz = np.ones_like(h)
    inv = 1.0 / np.sqrt(nx * nx + ny * ny + nz * nz + 1e-8)
    n = np.stack([(nx * inv) * 0.5 + 0.5, (ny * inv) * 0.5 + 0.5, (nz * inv) * 0.5 + 0.5], axis=-1)
    return np.clip(n * 255.0, 0, 255).astype(np.uint8)


def generate_companion_textures(tex_dir):
    """Generates botanical alpha-cutout pine boughs, sword ferns/grass, corrugated steel, and sawn log endcaps."""
    os.makedirs(tex_dir, exist_ok=True)
    rng = random.Random(4207)

    # A. Realistic Pacific Northwest Pine/Spruce Bough (1024x1024 RGBA cutout + Normal + ORM)
    S = 1024
    alb = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    dr = ImageDraw.Draw(alb)
    hmap = Image.new("L", (S, S), 0)
    dh = ImageDraw.Draw(hmap)

    # Main central woody branch stem running bottom-center (512, 995) to top (512, 85)
    stem_pts = []
    for k in range(28):
        t = k / 27.0
        y = 995 - t * 900
        x = 512 + math.sin(t * 4.5) * 10
        stem_pts.append((x, y))
    for k in range(len(stem_pts) - 1):
        t = k / len(stem_pts)
        w = max(4, int(18 * (1.0 - 0.72 * t)))
        dr.line([stem_pts[k], stem_pts[k + 1]], fill=(72, 50, 34, 255), width=w)
        dh.line([stem_pts[k], stem_pts[k + 1]], fill=int(215 - 40 * t), width=w)

    # 16 side branch shoots fanning out diagonally left & right + hundreds of crisp pine needle clusters
    shoots = []
    for i in range(16):
        t = 0.08 + 0.84 * (i / 15.0)
        sy = 995 - t * 900
        sx = 512 + math.sin(t * 4.5) * 10
        span = (1.0 - 0.70 * t) * 420.0 * (0.85 + 0.25 * math.sin(i * 1.9))
        for side in (-1, 1):
            ang = math.radians(side * (56 - 24 * t) + rng.uniform(-6, 6))
            ex = sx + math.sin(ang) * span
            ey = sy - math.cos(ang) * span * 0.78
            shoots.append((sx, sy, ex, ey, t))
            sw = max(3, int(9 * (1.0 - 0.65 * t)))
            dr.line([(sx, sy), (ex, ey)], fill=(66, 48, 32, 255), width=sw)
            dh.line([(sx, sy), (ex, ey)], fill=175, width=sw)

    # Draw dense overlapping pine needle fans along every shoot AND central leader
    all_twigs = [(stem_pts[k][0], stem_pts[k][1], stem_pts[k + 1][0], stem_pts[k + 1][1], k / 27.0)
                 for k in range(len(stem_pts) - 1)] + shoots
    for (x0, y0, x1, y1, tb) in all_twigs:
        dist = math.hypot(x1 - x0, y1 - y0)
        n_needles = max(14, int(dist * 0.62))
        base_ang = math.atan2(y1 - y0, x1 - x0)
        for j in range(n_needles):
            f = j / max(1, n_needles - 1)
            px = x0 + (x1 - x0) * f + rng.uniform(-3, 3)
            py = y0 + (y1 - y0) * f + rng.uniform(-3, 3)
            side = -1 if (j % 2 == 0) else 1
            spread = side * rng.uniform(0.32, 1.12)
            nlen = rng.uniform(34, 72) * (1.0 - 0.28 * f) * (1.0 - 0.22 * tb)
            nx = px + math.cos(base_ang + spread) * nlen
            ny = py + math.sin(base_ang + spread) * nlen
            # Deep Pacific Northwest Douglas-fir & Sitka spruce evergreen richness (never pale/frosted!)
            tip_bright = 0.74 + 0.42 * f + rng.uniform(-0.12, 0.14)
            r = int(np.clip(26 * tip_bright + rng.randint(-5, 6), 12, 62))
            g = int(np.clip(64 * tip_bright + rng.randint(-8, 12), 30, 114))
            b = int(np.clip(24 * tip_bright + rng.randint(-5, 6), 10, 54))
            nw = rng.choice([4, 5, 5, 6])
            dr.line([(px, py), (nx, ny)], fill=(r, g, b, 255), width=nw)
            dh.line([(px, py), (nx, ny)], fill=int(np.clip(115 + 115 * f + rng.randint(-18, 18), 40, 245)), width=nw)

    # Dilate RGB color slightly into transparent border pixels so mipmaps never bleed black fringes!
    arr = np.asarray(alb, dtype=np.uint8).copy()
    a_mask = arr[:, :, 3] > 20
    rgb_blur = np.asarray(alb.convert("RGB").filter(ImageFilter.GaussianBlur(radius=4)), dtype=np.uint8)
    for c in range(3):
        arr[:, :, c] = np.where(a_mask, arr[:, :, c], rgb_blur[:, :, c])
    Image.fromarray(arr, mode="RGBA").save(os.path.join(tex_dir, "pine_bough_albedo.png"))

    hf = np.asarray(hmap.filter(ImageFilter.GaussianBlur(radius=1.0)), dtype=np.float32) / 255.0
    Image.fromarray(height_to_normal(hf, 4.2), mode="RGB").save(os.path.join(tex_dir, "pine_bough_normal.png"))
    ao_p = np.clip((0.55 + 0.45 * hf) * 255.0, 0, 255).astype(np.uint8)
    rgh_p = np.clip((0.62 - 0.16 * hf) * 255.0, 0, 255).astype(np.uint8)
    met_p = np.zeros_like(ao_p)
    Image.fromarray(np.stack([ao_p, rgh_p, met_p], axis=-1), mode="RGB").save(os.path.join(tex_dir, "pine_bough_orm.png"))

    # B. Forest Sword Ferns & Tall Wild Grass Clump (512x512 RGBA cutout + Normal + ORM)
    G = 512
    galb = Image.new("RGBA", (G, G), (0, 0, 0, 0))
    gdr = ImageDraw.Draw(galb)
    ghm = Image.new("L", (G, G), 0)
    gdh = ImageDraw.Draw(ghm)
    for b_i in range(44):
        bx = rng.uniform(55, G - 55)
        lean = rng.uniform(-110, 110)
        bh = rng.uniform(220, 440)
        is_fern = (b_i % 3 == 0)
        pts = []
        for s in range(12):
            t = s / 11.0
            px = bx + lean * (t ** 1.55)
            py = G - 4 - bh * t
            pts.append((px, py))
        for s in range(len(pts) - 1):
            t = s / (len(pts) - 1)
            w = max(2, int((7 if not is_fern else 5) * (1.0 - 0.72 * t)))
            col_r = int(np.clip(48 + 42 * t + rng.randint(-8, 12), 24, 130))
            col_g = int(np.clip(78 + 56 * t + rng.randint(-10, 14), 44, 165))
            col_b = int(np.clip(30 + 20 * t + rng.randint(-6, 8), 16, 78))
            gdr.line([pts[s], pts[s + 1]], fill=(col_r, col_g, col_b, 255), width=w)
            gdh.line([pts[s], pts[s + 1]], fill=int(80 + 160 * t), width=w)
            if is_fern and s >= 2:
                # Serrated fern pinnae leaflets!
                plen = (1.0 - 0.65 * t) * 32.0
                for side in (-1, 1):
                    lx = pts[s][0] + side * plen
                    ly = pts[s][1] - plen * 0.28
                    gdr.line([pts[s], (lx, ly)], fill=(col_r, col_g, col_b, 255), width=max(2, int(6 * (1.0 - 0.5 * t))))
                    gdh.line([pts[s], (lx, ly)], fill=int(100 + 140 * t), width=max(2, int(6 * (1.0 - 0.5 * t))))

    garr = np.asarray(galb, dtype=np.uint8).copy()
    ga = garr[:, :, 3] > 20
    gblur = np.asarray(galb.convert("RGB").filter(ImageFilter.GaussianBlur(radius=4)), dtype=np.uint8)
    for c in range(3):
        garr[:, :, c] = np.where(ga, garr[:, :, c], gblur[:, :, c])
    Image.fromarray(garr, mode="RGBA").save(os.path.join(tex_dir, "fern_grass_albedo.png"))
    ghf = np.asarray(ghm.filter(ImageFilter.GaussianBlur(radius=1.0)), dtype=np.float32) / 255.0
    Image.fromarray(height_to_normal(ghf, 3.4), mode="RGB").save(os.path.join(tex_dir, "fern_grass_normal.png"))
    gao = np.clip((0.52 + 0.48 * ghf) * 255.0, 0, 255).astype(np.uint8)
    grg = np.clip((0.58 - 0.14 * ghf) * 255.0, 0, 255).astype(np.uint8)
    Image.fromarray(np.stack([gao, grg, np.zeros_like(gao)], axis=-1), mode="RGB").save(os.path.join(tex_dir, "fern_grass_orm.png"))

    # C. Weathered Corrugated Industrial Steel (1024x1024 — Olive Workshop & Rust Red-Oxide Container)
    CS = 1024
    yy, xx = np.mgrid[0:CS, 0:CS].astype(np.float32) / CS
    # Trapezoidal corrugated metal ribs (14 ribs across width)
    rib_phase = np.sin(xx * 2.0 * math.pi * 14.0)
    rib_h = np.clip(rib_phase * 1.45, -1.0, 1.0) * 0.5 + 0.5
    # Multi-scale vertical rain-streak weathering & rust patches
    n_seed = np.random.default_rng(7731)
    def tile_noise(res):
        base = n_seed.random((res, res), dtype=np.float32)
        return np.asarray(Image.fromarray((base * 255).astype(np.uint8)).resize((CS, CS), Image.Resampling.BICUBIC), dtype=np.float32) / 255.0
    streak = tile_noise(16) * 0.5 + tile_noise(64) * 0.35 + tile_noise(128) * 0.15
    rust_n = tile_noise(12) * 0.55 + tile_noise(48) * 0.45
    bottom_rust = np.clip((yy - 0.62) * 2.4 + (rust_n - 0.52) * 1.3, 0.0, 1.0)
    rust_mask = np.clip(np.maximum(bottom_rust, np.clip((rust_n - 0.66) * 3.8, 0.0, 1.0)), 0.0, 1.0)
    steel_h = np.clip(rib_h * 0.78 + streak * 0.12 - rust_mask * 0.14, 0.0, 1.0)
    nrm_steel = height_to_normal(steel_h, 5.2)
    ao_s = np.clip((0.72 + 0.28 * rib_h) * (1.0 - 0.22 * rust_mask) * 255.0, 0, 255).astype(np.uint8)
    rgh_s = np.clip((0.36 + 0.20 * streak + 0.42 * rust_mask) * 255.0, 0, 255).astype(np.uint8)
    met_s = np.clip((0.76 * (1.0 - 0.85 * rust_mask)) * 255.0, 0, 255).astype(np.uint8)
    orm_steel = np.stack([ao_s, rgh_s, met_s], axis=-1)

    for variant, base_rgb in [
        ("steel_slate", (74, 86, 94)),
        ("steel_olive", (72, 82, 62)),
        ("steel_oxide", (128, 62, 46)),
    ]:
        rust_rgb = np.array([104.0, 56.0, 32.0])
        col = np.zeros((CS, CS, 3), dtype=np.float32)
        for c in range(3):
            v = base_rgb[c] * (0.82 + 0.32 * streak) * (0.88 + 0.16 * rib_h)
            col[:, :, c] = v * (1.0 - rust_mask) + rust_rgb[c] * (0.75 + 0.35 * streak) * rust_mask
        Image.fromarray(np.clip(col, 0, 255).astype(np.uint8), mode="RGB").save(os.path.join(tex_dir, f"{variant}_albedo.png"))
        Image.fromarray(nrm_steel, mode="RGB").save(os.path.join(tex_dir, f"{variant}_normal.png"))
        Image.fromarray(orm_steel, mode="RGB").save(os.path.join(tex_dir, f"{variant}_orm.png"))

    # D. Sawn Timber Log End-Cap (512x512 concentric annual rings + radial checks + bark rim)
    E = 512
    ey, ex = np.mgrid[0:E, 0:E].astype(np.float32) / (E * 0.5) - 1.0
    rad = np.sqrt(ex * ex + ey * ey)
    ang = np.arctan2(ey, ex)
    wob = 0.035 * np.sin(ang * 3.0 + 0.5) + 0.02 * np.cos(ang * 7.0)
    r_w = rad + wob
    rings = 0.5 + 0.5 * np.sin(r_w * 48.0)
    cracks = np.clip(1.0 - np.abs(np.sin(ang * 2.5 + 0.4)) * 28.0, 0.0, 1.0) * np.clip(1.0 - rad * 1.15, 0.0, 1.0)
    bark_rim = np.clip((r_w - 0.86) * 14.0, 0.0, 1.0)
    wood_c = np.zeros((E, E, 3), dtype=np.float32)
    wood_c[:, :, 0] = (174 - 38 * rings) * (1.0 - 0.45 * cracks) * (1.0 - 0.65 * bark_rim)
    wood_c[:, :, 1] = (132 - 34 * rings) * (1.0 - 0.48 * cracks) * (1.0 - 0.68 * bark_rim)
    wood_c[:, :, 2] = (88 - 26 * rings) * (1.0 - 0.50 * cracks) * (1.0 - 0.68 * bark_rim)
    Image.fromarray(np.clip(wood_c, 0, 255).astype(np.uint8), mode="RGB").save(os.path.join(tex_dir, "log_end_albedo.png"))
    eh = np.clip(0.65 - 0.25 * rings - 0.45 * cracks + 0.2 * bark_rim, 0.0, 1.0)
    Image.fromarray(height_to_normal(eh, 3.0), mode="RGB").save(os.path.join(tex_dir, "log_end_normal.png"))
    e_ao = np.clip((0.75 + 0.25 * eh) * 255.0, 0, 255).astype(np.uint8)
    e_rg = np.full((E, E), 210, dtype=np.uint8)
    Image.fromarray(np.stack([e_ao, e_rg, np.zeros_like(e_ao)], axis=-1), mode="RGB").save(os.path.join(tex_dir, "log_end_orm.png"))

    # E. Warm Industrial Halogen Worklight Emitter (64x64)
    Image.new("RGB", (64, 64), (255, 224, 152)).save(os.path.join(tex_dir, "worklight_albedo.png"))
    log("Generated botanical foliage, corrugated steel, and sawn timber companion PBR textures.")


# ---------------------------------------------------------------------------
# 3. Mesh Builder & 1:1 Collision Registry
# ---------------------------------------------------------------------------

class SceneBuilder:
    def __init__(self):
        self.batches = {}  # mat_key -> dict(pos, nrm, uv, col, idx, vcount)
        self.brushes = []  # (kind, mat_name, x0, y0, z0, x1, y1, z1)

    def _batch(self, mat):
        b = self.batches.get(mat)
        if b is None:
            b = {"pos": [], "nrm": [], "uv": [], "col": [], "idx": [], "vcount": 0}
            self.batches[mat] = b
        return b

    def add_mesh(self, mat, pos, nrm, uv, idx, col=None):
        b = self._batch(mat)
        p = np.asarray(pos, dtype=np.float32)
        n = np.asarray(nrm, dtype=np.float32)
        u = np.asarray(uv, dtype=np.float32)
        if col is None:
            c = np.ones((len(p), 4), dtype=np.float32)
        else:
            c = np.asarray(col, dtype=np.float32)
        base = b["vcount"]
        b["pos"].append(p)
        b["nrm"].append(n)
        b["uv"].append(u)
        b["col"].append(c)
        b["idx"].append(np.asarray(idx, dtype=np.uint32) + base)
        b["vcount"] += len(p)

    def add_collider(self, kind, mat_name, x0, y0, z0, x1, y1, z1):
        # Clamp strictly inside map bounds and ensure valid non-zero volume
        x0, x1 = min(x0, x1), max(x0, x1)
        y0, y1 = min(y0, y1), max(y0, y1)
        z0, z1 = min(z0, z1), max(z0, z1)
        if x1 - x0 < 0.05 or y1 - y0 < 0.05 or z1 - z0 < 0.05:
            return
        self.brushes.append((kind, mat_name, x0, y0, z0, x1, y1, z1))

    def add_box(self, mat, x0, y0, z0, x1, y1, z1, uv_scale=2.2, col_rgba=(1, 1, 1, 1),
                collide=None, col_mat="concrete"):
        """Adds a crisp UV-mapped 3D box (and optional exact 1:1 collision brush!)."""
        dx, dy, dz = x1 - x0, y1 - y0, z1 - z0
        faces = [
            # +Y top
            ([(x0, y1, z0), (x1, y1, z0), (x1, y1, z1), (x0, y1, z1)], (0, 1, 0),
             [(x0 / uv_scale, z0 / uv_scale), (x1 / uv_scale, z0 / uv_scale),
              (x1 / uv_scale, z1 / uv_scale), (x0 / uv_scale, z1 / uv_scale)]),
            # -Y bottom
            ([(x0, y0, z1), (x1, y0, z1), (x1, y0, z0), (x0, y0, z0)], (0, -1, 0),
             [(0, 0), (dx / uv_scale, 0), (dx / uv_scale, dz / uv_scale), (0, dz / uv_scale)]),
            # +Z front
            ([(x0, y0, z1), (x0, y1, z1), (x1, y1, z1), (x1, y0, z1)], (0, 0, 1),
             [(0, 0), (0, dy / uv_scale), (dx / uv_scale, dy / uv_scale), (dx / uv_scale, 0)]),
            # -Z back
            ([(x1, y0, z0), (x1, y1, z0), (x0, y1, z0), (x0, y0, z0)], (0, 0, -1),
             [(0, 0), (0, dy / uv_scale), (dx / uv_scale, dy / uv_scale), (dx / uv_scale, 0)]),
            # +X right
            ([(x1, y0, z1), (x1, y1, z1), (x1, y1, z0), (x1, y0, z0)], (1, 0, 0),
             [(0, 0), (0, dy / uv_scale), (dz / uv_scale, dy / uv_scale), (dz / uv_scale, 0)]),
            # -X left
            ([(x0, y0, z0), (x0, y1, z0), (x0, y1, z1), (x0, y0, z1)], (-1, 0, 0),
             [(0, 0), (0, dy / uv_scale), (dz / uv_scale, dy / uv_scale), (dz / uv_scale, 0)]),
        ]
        pos, nrm, uv, idx = [], [], [], []
        for pts, n, uvs in faces:
            b = len(pos)
            for p, u in zip(pts, uvs):
                pos.append(p)
                nrm.append(n)
                uv.append(u)
            idx.extend([b, b + 1, b + 2, b, b + 2, b + 3])
        col = np.tile(np.array(col_rgba, dtype=np.float32), (len(pos), 1))
        self.add_mesh(mat, pos, nrm, uv, idx, col)
        if collide:
            self.add_collider(collide, col_mat, x0, y0, z0, x1, y1, z1)

    def add_cylinder(self, mat, p0, p1, r0, r1=None, segs=16, uv_u_tiles=2.0, uv_v_scale=1.2,
                     cap_mat=None, col_fn=None):
        """Adds an oriented tapered cylinder (tree trunk, timber log, steel pipe) with optional growth-ring endcaps."""
        if r1 is None:
            r1 = r0
        a = np.array(p0, dtype=np.float64)
        b = np.array(p1, dtype=np.float64)
        axis = b - a
        L = float(np.linalg.norm(axis))
        if L < 1e-5:
            return
        ax = axis / L
        ref = np.array([0.0, 1.0, 0.0]) if abs(ax[1]) < 0.9 else np.array([1.0, 0.0, 0.0])
        u_dir = np.cross(ax, ref)
        u_dir /= np.linalg.norm(u_dir)
        v_dir = np.cross(ax, u_dir)

        pos, nrm, uv, col, idx = [], [], [], [], []
        for s in range(segs + 1):
            ang = 2.0 * math.pi * s / segs
            ca, sa = math.cos(ang), math.sin(ang)
            radial = u_dir * ca + v_dir * sa
            q0 = a + radial * r0
            q1 = b + radial * r1
            pos.append(q0); nrm.append(radial); uv.append((uv_u_tiles * s / segs, 0.0))
            pos.append(q1); nrm.append(radial); uv.append((uv_u_tiles * s / segs, L / uv_v_scale))
            if col_fn:
                col.append(col_fn(q0, 0.0))
                col.append(col_fn(q1, 1.0))
            else:
                col.append((1, 1, 1, 1)); col.append((1, 1, 1, 1))
        for s in range(segs):
            i0 = s * 2
            idx.extend([i0, i0 + 1, i0 + 3, i0, i0 + 3, i0 + 2])
        self.add_mesh(mat, pos, nrm, uv, idx, col)

        if cap_mat:
            for end_pt, rad, sign in [(a, r0, -1.0), (b, r1, 1.0)]:
                cpos = [end_pt]
                cnrm = [ax * sign]
                cuv = [(0.5, 0.5)]
                cidx = []
                for s in range(segs + 1):
                    ang = 2.0 * math.pi * s / segs
                    ca, sa = math.cos(ang), math.sin(ang)
                    cpos.append(end_pt + (u_dir * ca + v_dir * sa) * rad)
                    cnrm.append(ax * sign)
                    cuv.append((0.5 + 0.48 * ca, 0.5 + 0.48 * sa))
                for s in range(segs):
                    if sign > 0:
                        cidx.extend([0, s + 1, s + 2])
                    else:
                        cidx.extend([0, s + 2, s + 1])
                self.add_mesh(cap_mat, cpos, cnrm, cuv, cidx)


# ---------------------------------------------------------------------------
# 4. Sculpted Muddy Haul Road, Gravel Yard, Mossy Forest Floor & Architectural Cover
# ---------------------------------------------------------------------------

def road_center_x(z):
    """Gentle natural S-curving muddy logging/construction haul road running South -> North."""
    return 27.0 + 3.6 * math.sin((z - 6.0) * 0.135)


def build_terrain(sb):
    """Builds the realistic multi-zone ground surface:
       - Sculpted 3D tire-rutted Quixel Mud Haul Road (central + spur branches) with vertex-painted puddle basins!
       - Quixel Construction Gravel equipment yards flanking East & West!
       - Quixel Mossy Forest Floor wooded outer lanes & embankments extending into the pine forest!"""
    # A. Outer & Wooded Forest Floor (extends 16m beyond playable fence on all sides so horizon is lush!)
    fx0, fx1, fz0, fz1 = -16.0, MAP_W + 16.0, -16.0, MAP_D + 16.0
    nx, nz = 48, 44
    xs = np.linspace(fx0, fx1, nx)
    zs = np.linspace(fz0, fz1, nz)
    pos, nrm, uv, col, idx = [], [], [], [], []
    for j, z in enumerate(zs):
        for i, x in enumerate(xs):
            # Keep playable interior well below gravel & sculpted mud wheel ruts (-0.16), while mossy outer flanks stay at y=0!
            edge_d = max(0.0, 1.5 - x, x - (MAP_W - 1.5), 1.5 - z, z - (MAP_D - 1.5))
            h = -0.16
            if edge_d > 0.0:
                h = -0.025 + min(2.4, (edge_d ** 1.15) * 0.18) * (0.65 + 0.35 * math.sin(x * 0.22 + z * 0.19))
            elif x < 10.2 or x > MAP_W - 6.8 or z < 2.6 or z > MAP_D - 2.6:
                h = 0.0  # walkable mossy flank trails right at ground level!
            pos.append((x, h, z))
            nrm.append((0.0, 1.0, 0.0))
            uv.append((x / 1.85, z / 1.85))
            # Subtle dampness near low areas, crisp ground AO
            wet = 0.45 if (edge_d <= 0.0 and (x < 11.5 or x > MAP_W - 8.5)) else 0.18
            col.append((wet, 0.92, 1.0, 1.0))
    for j in range(nz - 1):
        for i in range(nx - 1):
            a = j * nx + i
            idx.extend([a, a + 1, a + nx + 1, a, a + nx + 1, a + nx])
    sb.add_mesh("quixel_moss", pos, nrm, uv, idx, col)

    # B. Quixel Construction Gravel Yard Pads (covering main working yard x=9.5..48.0, z=2.0..46.0)
    gx0, gx1, gz0, gz1 = 9.5, 48.0, 2.0, 46.0
    gnx, gnz = 64, 64
    gxs = np.linspace(gx0, gx1, gnx)
    gzs = np.linspace(gz0, gz1, gnz)
    pos, nrm, uv, col, idx = [], [], [], [], []
    for j, z in enumerate(gzs):
        rc = road_center_x(z)
        for i, x in enumerate(gxs):
            # Subtle natural micro-undulation (±1.0 cm), tapering cleanly into mossy edges
            edge_fade = min(1.0, (x - gx0) / 1.6, (gx1 - x) / 1.6, (z - gz0) / 1.4, (gz1 - z) / 1.4)
            y = -0.012 + 0.014 * edge_fade + 0.008 * math.sin(x * 0.45 + z * 0.38)
            # Sink gravel cleanly BELOW the sculpted 3D mud ruts so gravel NEVER pokes through tire tracks!
            d_road = abs(x - rc)
            if d_road < 5.0:
                t_r = max(0.0, 1.0 - d_road / 5.0)
                y -= 0.14 * (t_r * t_r * (3.0 - 2.0 * t_r))
            # Also sink cleanly beneath the East-West cross mud service track (z ~ 23.5 + 1.4*sin)
            if 10.5 <= x <= 45.0:
                cz = 23.5 + 1.4 * math.sin((x - 12.0) * 0.18)
                d_cr = abs(z - cz)
                if d_cr < 3.4:
                    t_c = max(0.0, 1.0 - d_cr / 3.4)
                    y -= 0.12 * (t_c * t_c * (3.0 - 2.0 * t_c))
            # Wet gravel basins near low spots & road aprons
            puddle_w = 0.52 + 0.48 * math.sin(x * 0.31 - z * 0.27 + 1.2)
            wet = max(0.18, min(0.92, puddle_w))
            pos.append((x, y, z))
            nrm.append((0.0, 1.0, 0.0))
            uv.append((x / 1.55, z / 1.55))
            col.append((wet, 0.90 + 0.10 * edge_fade, 1.0, 1.0))
    for j in range(gnz - 1):
        for i in range(gnx - 1):
            a = j * gnx + i
            idx.extend([a, a + 1, a + gnx + 1, a, a + gnx + 1, a + gnx])
    sb.add_mesh("quixel_gravel", pos, nrm, uv, idx, col)

    # C. Sculpted 3D Quixel Mud Tire-Track Haul Road (Central S-curve + East/West truck spurs!)
    # High-density grid (0.28 m cross-section) sculpting REAL 3D dual wheel ruts + center mud crown + shoulder berms!
    def add_mud_road_strip(z_start, z_end, center_fn, half_w=4.3, n_along=96, n_across=30):
        pos, nrm, uv, col, idx = [], [], [], [], []
        zs_r = np.linspace(z_start, z_end, n_along)
        ts_r = np.linspace(-1.0, 1.0, n_across)
        grid = np.zeros((n_along, n_across, 3), dtype=np.float64)
        for j, z in enumerate(zs_r):
            cx = center_fn(z)
            # Local tangent slope dx/dz for aligned wheel tracks
            for i, t in enumerate(ts_r):
                lat = t * half_w
                x = cx + lat
                # Dual truck-axle wheel tracks at lat = ±1.18m (width ~0.68m each) + raised shoulder berm!
                rut_l = math.exp(-((lat + 1.22) / 0.52) ** 2)
                rut_r = math.exp(-((lat - 1.22) / 0.52) ** 2)
                rut_depth = 0.068 * (rut_l + rut_r)
                # Subtle organic variation along the track
                wave = 0.012 * math.sin(z * 0.55 + lat * 0.9)
                # Smoothly tuck outer edges into the gravel yard
                edge = 1.0 - max(0.0, (abs(t) - 0.72) / 0.28) ** 2
                y = 0.024 * edge - rut_depth * edge + wave * edge
                grid[j, i] = (x, y, z)
        # Compute accurate vertex normals from sculpted heightfield so ruts catch grazing sunlight crisply!
        for j in range(n_along):
            for i in range(n_across):
                x, y, z = grid[j, i]
                pL = grid[j, max(0, i - 1)]
                pR = grid[j, min(n_across - 1, i + 1)]
                pD = grid[max(0, j - 1), i]
                pU = grid[min(n_along - 1, j + 1), i]
                tx = pR - pL
                tz = pU - pD
                nv = np.cross(tz, tx)
                nl = np.linalg.norm(nv)
                nv = nv / nl if nl > 1e-8 else np.array([0.0, 1.0, 0.0])
                if nv[1] < 0:
                    nv = -nv
                lat = ts_r[i] * half_w
                rut_l = math.exp(-((lat + 1.22) / 0.62) ** 2)
                rut_r = math.exp(-((lat - 1.22) / 0.62) ** 2)
                in_rut = min(1.0, rut_l + rut_r)
                # Large dramatic mirror puddles pooled in strategic stretches along the tire tracks!
                pool_zone = 0.55 + 0.45 * math.sin(z * 0.28 + 0.6)
                wet = min(1.0, 0.35 + 0.75 * in_rut * (0.65 + 0.55 * pool_zone))
                crevice_ao = 1.0 - 0.34 * in_rut
                pos.append((x, y, z))
                nrm.append((nv[0], nv[1], nv[2]))
                # Align Quixel Mud Tire Tracks UV so tire grooves run STRAIGHT ALONG the haul road travel axis!
                uv.append((z / 2.25, lat / 2.25 + 0.5))
                col.append((wet, crevice_ao, 1.0, 1.0))
        for j in range(n_along - 1):
            for i in range(n_across - 1):
                a = j * n_across + i
                idx.extend([a, a + 1, a + n_across + 1, a, a + n_across + 1, a + n_across])
        sb.add_mesh("quixel_mud", pos, nrm, uv, idx, col)

    # Main North-South muddy haul road straight through the middle of the yard!
    add_mud_road_strip(2.2, 45.8, road_center_x, half_w=4.6, n_along=104, n_across=32)

    # Secondary East-West muddy service track crossing center (connecting Site A timber pad <-> Site B equipment yard)
    def add_mud_cross_strip(x_start, x_end, z_center_fn, half_w=3.2, n_along=64, n_across=24):
        pos, nrm, uv, col, idx = [], [], [], [], []
        xs_r = np.linspace(x_start, x_end, n_along)
        ts_r = np.linspace(-1.0, 1.0, n_across)
        grid = np.zeros((n_along, n_across, 3), dtype=np.float64)
        for j, x in enumerate(xs_r):
            cz = z_center_fn(x)
            for i, t in enumerate(ts_r):
                lat = t * half_w
                z = cz + lat
                rut = math.exp(-((lat + 1.05) / 0.46) ** 2) + math.exp(-((lat - 1.05) / 0.46) ** 2)
                edge = 1.0 - max(0.0, (abs(t) - 0.70) / 0.30) ** 2
                end_fade = min(1.0, (x - x_start) / 2.2, (x_end - x) / 2.2)
                y = (0.020 - 0.056 * rut) * edge * end_fade + 0.002
                grid[j, i] = (x, y, z)
        for j in range(n_along):
            for i in range(n_across):
                x, y, z = grid[j, i]
                pL = grid[j, max(0, i - 1)]
                pR = grid[j, min(n_across - 1, i + 1)]
                pD = grid[max(0, j - 1), i]
                pU = grid[min(n_along - 1, j + 1), i]
                nv = np.cross(pR - pL, pU - pD)
                nl = np.linalg.norm(nv)
                nv = nv / nl if nl > 1e-8 else np.array([0.0, 1.0, 0.0])
                if nv[1] < 0:
                    nv = -nv
                lat = ts_r[i] * half_w
                in_rut = min(1.0, math.exp(-((lat + 1.05) / 0.55) ** 2) + math.exp(-((lat - 1.05) / 0.55) ** 2))
                wet = min(1.0, 0.38 + 0.70 * in_rut)
                pos.append((x, y, z))
                nrm.append((nv[0], nv[1], nv[2]))
                uv.append((x / 2.25, lat / 2.25 + 0.5))
                col.append((wet, 1.0 - 0.30 * in_rut, 1.0, 1.0))
        for j in range(n_along - 1):
            for i in range(n_across - 1):
                a = j * n_across + i
                idx.extend([a, a + 1, a + n_across + 1, a, a + n_across + 1, a + n_across])
        sb.add_mesh("quixel_mud", pos, nrm, uv, idx, col)

    add_mud_cross_strip(11.0, 44.5, lambda x: 23.5 + 1.4 * math.sin((x - 12.0) * 0.18), half_w=3.0)


# ---------------------------------------------------------------------------
# 5. Wind-Animated Pacific Northwest Conifer Trees, Ferns & Tall Grass
# ---------------------------------------------------------------------------

def add_conifer_tree(sb, tx, tz, height=12.5, seed=0, collide_trunk=True, ground_y=0.0):
    """Builds a realistic multi-whorl Douglas Fir / Spruce tree using Quixel Nordic Bark + alpha-cutout pine boughs.
       Vertex colors drive GPU hierarchical wind animation (R = height flex, G = branch/tip flutter, B = tree phase)."""
    rng = random.Random(seed)
    phase = rng.random()
    base_r = 0.22 + 0.015 * height
    lean_x = rng.uniform(-0.22, 0.22)
    lean_z = rng.uniform(-0.22, 0.22)

    # A. Tapered organic trunk in 5 stacked segments (Quixel Nordic Bark, GPU wind anchored at roots!)
    segs_y = 6
    trunk_pts = []
    for k in range(segs_y + 1):
        f = k / segs_y
        px = tx + lean_x * (f ** 1.4) + math.sin(f * 3.1 + seed) * 0.05
        pz = tz + lean_z * (f ** 1.4) + math.cos(f * 2.7 + seed) * 0.05
        py = ground_y - 0.15 + f * height
        rad = base_r * (1.0 - 0.88 * f) + (0.09 if k == 0 else 0.0)
        trunk_pts.append((px, py, pz, rad, f))

    for k in range(segs_y):
        x0, y0, z0, r0, f0 = trunk_pts[k]
        x1, y1, z1, r1, f1 = trunk_pts[k + 1]
        def trunk_col(q, frac, f0=f0, f1=f1):
            ff = f0 + (f1 - f0) * frac
            # R = quadratic height bend weight (0 at roots!), G = subtle sway, B = per-tree phase
            return (min(1.0, max(0.0, ff ** 1.25)), min(1.0, max(0.0, ff * 0.35)), phase, 1.0)
        sb.add_cylinder("quixel_bark_wind", (x0, y0, z0), (x1, y1, z1), r0, r1,
                        segs=10, uv_u_tiles=2.5, uv_v_scale=1.1, col_fn=trunk_col)

    # Flared exposed surface buttress roots anchoring tree visibly into mossy ground
    for ri in range(4):
        ra = ri * (math.pi * 0.5) + rng.uniform(-0.35, 0.35)
        rx = tx + math.cos(ra) * (base_r * 2.4)
        rz = tz + math.sin(ra) * (base_r * 2.4)
        sb.add_cylinder("quixel_bark", (tx, ground_y + 0.38, tz), (rx, ground_y - 0.08, rz),
                        base_r * 0.42, base_r * 0.14, segs=6, uv_u_tiles=1.5, uv_v_scale=0.8)

    # Exact solid collision box for every playable-area tree trunk!
    if collide_trunk:
        cr = max(0.32, base_r * 1.15)
        sb.add_collider("wall", "wood", tx - cr, ground_y, tz - cr, tx + cr, ground_y + 3.4, tz + cr)

    # B. Dense, lush multi-tiered drooping conifer branch whorls (12 rich overlapping layers -> realistic PNW spruce/fir!)
    n_tiers = 12 if height >= 10.0 else 9
    b_pos, b_nrm, b_uv, b_col, b_idx = [], [], [], [], []
    for tier in range(n_tiers):
        tf = 0.17 + 0.80 * (tier / max(1, n_tiers - 1))
        # Interpolate trunk center at this height
        cx = tx + lean_x * (tf ** 1.4)
        cz = tz + lean_z * (tf ** 1.4)
        cy = ground_y + tf * height
        tier_len = (1.0 - 0.78 * ((tf - 0.17) / 0.80)) * (0.31 * height) * rng.uniform(0.86, 1.18)
        tier_w = tier_len * 0.92
        n_boughs = 7 if tier < n_tiers - 3 else 5
        base_rot = tier * 0.95 + rng.uniform(0.0, 0.6)
        for bi in range(n_boughs):
            ang = base_rot + (2.0 * math.pi * bi / n_boughs) + rng.uniform(-0.24, 0.24)
            dx, dz = math.cos(ang), math.sin(ang)
            rx, rz = -dz, dx  # side perpendicular
            droop = -0.34 * tier_len * (1.0 - 0.50 * tf) + rng.uniform(-0.12, 0.08)
            # Build a gently arched 2-segment cross-arched pine bough frond (gives fullness from every angle!)
            base_pt = np.array([cx + dx * 0.08, cy + rng.uniform(-0.14, 0.14), cz + dz * 0.08])
            mid_pt  = base_pt + np.array([dx * tier_len * 0.52, droop * 0.42 + 0.10, dz * tier_len * 0.52])
            tip_pt  = base_pt + np.array([dx * tier_len, droop, dz * tier_len])
            side_v  = np.array([rx, 0.0, rz]) * (tier_w * 0.5)
            up_tilt = np.array([0.0, 0.14 * tier_w, 0.0])

            # Main arched horizontal bough (2 quads = 6 verts)
            p00 = base_pt - side_v * 0.35
            p01 = base_pt + side_v * 0.35
            p10 = mid_pt - side_v + up_tilt * 0.3
            p11 = mid_pt + side_v + up_tilt * 0.3
            p20 = tip_pt - side_v * 0.45 - up_tilt * 0.2
            p21 = tip_pt + side_v * 0.45 - up_tilt * 0.2

            v0 = len(b_pos)
            # Soft spherical outward canopy normal for luscious volumetric shading!
            n_up = np.array([dx * 0.42, 0.85, dz * 0.42])
            n_up /= np.linalg.norm(n_up)
            # Vertex colors: R = trunk height bend, G = radial branch/needle flutter weight, B = tree phase
            c_base = (min(1.0, tf ** 1.15), min(1.0, 0.25 * tf), phase, 1.0)
            c_mid  = (min(1.0, tf ** 1.10), min(1.0, 0.68), phase, 1.0)
            c_tip  = (min(1.0, tf ** 1.05), 1.0, phase, 1.0)

            for p, u, c in [
                (p00, (0.28, 0.98), c_base), (p01, (0.72, 0.98), c_base),
                (p10, (0.04, 0.48), c_mid),  (p11, (0.96, 0.48), c_mid),
                (p20, (0.20, 0.02), c_tip),  (p21, (0.80, 0.02), c_tip),
            ]:
                b_pos.append(p); b_nrm.append(n_up); b_uv.append(u); b_col.append(c)
            b_idx.extend([v0, v0 + 1, v0 + 3, v0, v0 + 3, v0 + 2,
                          v0 + 2, v0 + 3, v0 + 5, v0 + 2, v0 + 5, v0 + 4])

            # Cross-angled vertical fin along the same bough so trees look rich even straight from the side!
            v1 = len(b_pos)
            fin_h = tier_w * 0.32
            fv_up = np.array([0.0, fin_h, 0.0])
            for p, u, c in [
                (base_pt - fv_up * 0.3, (0.32, 0.98), c_base), (base_pt + fv_up * 0.4, (0.68, 0.98), c_base),
                (mid_pt - fv_up * 0.6, (0.08, 0.48), c_mid),   (mid_pt + fv_up * 0.8, (0.92, 0.48), c_mid),
                (tip_pt - fv_up * 0.25, (0.24, 0.02), c_tip),  (tip_pt + fv_up * 0.35, (0.76, 0.02), c_tip),
            ]:
                b_pos.append(p); b_nrm.append(n_up); b_uv.append(u); b_col.append(c)
            b_idx.extend([v1, v1 + 1, v1 + 3, v1, v1 + 3, v1 + 2,
                          v1 + 2, v1 + 3, v1 + 5, v1 + 2, v1 + 5, v1 + 4])

    # Upright crown spire boughs at treetop
    top_x, top_y, top_z = tx + lean_x, ground_y + height - 0.4, tz + lean_z
    for ci in range(3):
        ang = ci * (math.pi / 3.0) + seed
        dx, dz = math.cos(ang) * 0.95, math.sin(ang) * 0.95
        v0 = len(b_pos)
        pts_c = [
            (top_x - dx, top_y - 1.1, top_z - dz), (top_x + dx, top_y - 1.1, top_z + dz),
            (top_x + dx * 0.65, top_y + 1.15, top_z + dz * 0.65), (top_x - dx * 0.65, top_y + 1.15, top_z - dz * 0.65),
        ]
        uvs_c = [(0.1, 0.98), (0.9, 0.98), (0.85, 0.02), (0.15, 0.02)]
        cols_c = [(0.92, 0.65, phase, 1.0), (0.92, 0.65, phase, 1.0), (1.0, 1.0, phase, 1.0), (1.0, 1.0, phase, 1.0)]
        for p, u, c in zip(pts_c, uvs_c, cols_c):
            b_pos.append(p); b_nrm.append((0.0, 1.0, 0.0)); b_uv.append(u); b_col.append(c)
        b_idx.extend([v0, v0 + 1, v0 + 2, v0, v0 + 2, v0 + 3])

    sb.add_mesh("pine_bough", b_pos, b_nrm, b_uv, b_idx, b_col)


def add_fern_grass_cluster(sb, gx, gz, scale=1.0, seed=0, ground_y=0.0):
    """Adds a wind-swaying cross-card forest fern & tall wild grass cluster anchored cleanly at y=ground_y."""
    rng = random.Random(seed)
    phase = rng.random()
    w = 0.72 * scale
    h = 0.66 * scale
    pos, nrm, uv, col, idx = [], [], [], [], []
    for k in range(3):
        ang = k * (math.pi / 3.0) + rng.uniform(-0.25, 0.25)
        dx, dz = math.cos(ang) * w * 0.5, math.sin(ang) * w * 0.5
        v0 = len(pos)
        pts = [
            (gx - dx, ground_y - 0.02, gz - dz),
            (gx + dx, ground_y - 0.02, gz + dz),
            (gx + dx * 1.12, ground_y + h, gz + dz * 1.12),
            (gx - dx * 1.12, ground_y + h, gz - dz * 1.12),
        ]
        uvs = [(0.0, 0.99), (1.0, 0.99), (1.0, 0.01), (0.0, 0.01)]
        # R=0 at roots (bolted to mud!), R=1, G=1 at tips (fluidly waving in wind!)
        cols = [(0.0, 0.0, phase, 1.0), (0.0, 0.0, phase, 1.0), (1.0, 1.0, phase, 1.0), (1.0, 1.0, phase, 1.0)]
        for p, u, c in zip(pts, uvs, cols):
            pos.append(p); nrm.append((0.0, 1.0, 0.0)); uv.append(u); col.append(c)
        idx.extend([v0, v0 + 1, v0 + 2, v0, v0 + 2, v0 + 3])
    sb.add_mesh("fern_grass", pos, nrm, uv, idx, col)


# ---------------------------------------------------------------------------
# 6. Construction & Timber Yard Structures (ALL with 1:1 Solid Colliders!)
# ---------------------------------------------------------------------------

def add_jersey_barrier(sb, cx, cz, length=3.2, along_z=False):
    """Precast Quixel Damaged Concrete Jersey road barrier (tapered profile + exact solid crate collider)."""
    hw = 0.34
    hl = length * 0.5
    if along_z:
        sb.add_box("quixel_concrete", cx - hw, 0.0, cz - hl, cx + hw, 0.44, cz + hl, uv_scale=2.2)
        sb.add_box("quixel_concrete", cx - hw * 0.62, 0.44, cz - hl, cx + hw * 0.62, 1.06, cz + hl, uv_scale=2.2)
        sb.add_collider("crate", "concrete", cx - hw, 0.0, cz - hl, cx + hw, 1.06, cz + hl)
    else:
        sb.add_box("quixel_concrete", cx - hl, 0.0, cz - hw, cx + hl, 0.44, cz + hw, uv_scale=2.2)
        sb.add_box("quixel_concrete", cx - hl, 0.44, cz - hw * 0.62, cx + hl, 1.06, cz + hw * 0.62, uv_scale=2.2)
        sb.add_collider("crate", "concrete", cx - hl, 0.0, cz - hw, cx + hl, 1.06, cz + hw)


def add_log_stack(sb, cx, cz, length=4.4, rows=3, along_z=True, base_y=0.0):
    """Pyramidal stack of raw Quixel Nordic Tree Bark timber logs with sawn growth-ring endcaps + exact solid collider!"""
    r = 0.24
    cols_bottom = rows + 1
    half_span = (cols_bottom * 2.0 * r) * 0.5
    hl = length * 0.5
    # Heavy concrete/timber skid beams underneath
    for s_off in (-hl * 0.68, hl * 0.68):
        if along_z:
            sb.add_box("quixel_bark", cx - half_span - 0.08, base_y, cz + s_off - 0.14,
                       cx + half_span + 0.08, base_y + 0.16, cz + s_off + 0.14, uv_scale=1.2)
        else:
            sb.add_box("quixel_bark", cx + s_off - 0.14, base_y, cz - half_span - 0.08,
                       cx + s_off + 0.14, base_y + 0.16, cz + half_span + 0.08, uv_scale=1.2)
    top_y = base_y + 0.16
    for row in range(rows):
        n_logs = cols_bottom - row
        ly = base_y + 0.16 + r + row * (r * 1.72)
        top_y = max(top_y, ly + r)
        for k in range(n_logs):
            lat = (k - (n_logs - 1) * 0.5) * (2.0 * r * 1.02)
            if along_z:
                p0, p1 = (cx + lat, ly, cz - hl), (cx + lat, ly, cz + hl)
            else:
                p0, p1 = (cx - hl, ly, cz + lat), (cx + hl, ly, cz + lat)
            sb.add_cylinder("quixel_bark", p0, p1, r, r * 0.96, segs=12,
                            uv_u_tiles=2.0, uv_v_scale=1.0, cap_mat="log_end")
    # Exact solid collider matching the stack footprint (player/bot can use as cover or climb low stacks)
    kind = "crate" if (top_y - base_y) <= 1.55 else "wall"
    if along_z:
        sb.add_collider(kind, "wood", cx - half_span, base_y, cz - hl, cx + half_span, top_y, cz + hl)
    else:
        sb.add_collider(kind, "wood", cx - hl, base_y, cz - half_span, cx + hl, top_y, cz + half_span)


def add_culvert_pipe(sb, cx, cz, length=3.2, radius=0.68, along_z=False):
    """Heavy precast Quixel Damaged Concrete drainage culvert pipe + exact solid collider."""
    hl = length * 0.5
    p0 = (cx, radius, cz - hl) if along_z else (cx - hl, radius, cz)
    p1 = (cx, radius, cz + hl) if along_z else (cx + hl, radius, cz)
    sb.add_cylinder("quixel_concrete", p0, p1, radius, radius, segs=18, uv_u_tiles=2.5, uv_v_scale=1.8, cap_mat="quixel_concrete")
    # Concrete cradle chocks so the round pipe sits solidly grounded in the gravel/mud
    if along_z:
        sb.add_box("quixel_concrete", cx - radius * 0.95, 0.0, cz - hl + 0.1, cx + radius * 0.95, 0.24, cz + hl - 0.1, uv_scale=2.2)
        sb.add_collider("crate", "concrete", cx - radius, 0.0, cz - hl, cx + radius, radius * 2.0, cz + hl)
    else:
        sb.add_box("quixel_concrete", cx - hl + 0.1, 0.0, cz - radius * 0.95, cx + hl - 0.1, 0.24, cz + radius * 0.95, uv_scale=2.2)
        sb.add_collider("crate", "concrete", cx - hl, 0.0, cz - radius, cx + hl, radius * 2.0, cz + radius)


def add_shipping_container(sb, x0, z0, x1, z1, mat="steel_olive", h=2.65):
    """Weathered corrugated steel shipping container with structural corner posts & exact solid wall collider."""
    sb.add_box(mat, x0, 0.0, z0, x1, h, z1, uv_scale=2.4, collide="wall", col_mat="metal")
    # Heavy corner rail beams & top frame lip
    sb.add_box("steel_slate", x0 - 0.04, h - 0.14, z0 - 0.04, x1 + 0.04, h + 0.04, z1 + 0.04, uv_scale=2.0)
    sb.add_box("steel_slate", x0 - 0.04, 0.0, z0 - 0.04, x1 + 0.04, 0.14, z1 + 0.04, uv_scale=2.0)


def add_worklight_tower(sb, lx, lz):
    """Industrial halogen construction site worklight mast (emissive glow + solid base collider)."""
    # Heavy steel generator box base (solid collider)
    sb.add_box("steel_slate", lx - 0.40, 0.0, lz - 0.40, lx + 0.40, 0.65, lz + 0.40, uv_scale=1.5, collide="crate", col_mat="metal")
    # Vertical steel mast
    sb.add_cylinder("steel_slate", (lx, 0.65, lz), (lx, 4.45, lz), 0.06, 0.045, segs=8)
    # Crossbar & glowing twin halogen lamp heads
    sb.add_box("steel_slate", lx - 0.55, 4.35, lz - 0.08, lx + 0.55, 4.48, lz + 0.08, uv_scale=1.0)
    sb.add_box("worklight_Emission", lx - 0.48, 4.22, lz - 0.14, lx - 0.16, 4.44, lz + 0.14, uv_scale=1.0)
    sb.add_box("worklight_Emission", lx + 0.16, 4.22, lz - 0.14, lx + 0.48, 4.44, lz + 0.14, uv_scale=1.0)


def build_structures(sb):
    """Builds the Timber Mill Workshop, Concrete Bunkers, Containers, Log Stacks, Barriers, Culverts & Perimeter Fence."""
    # 1. NORTH OPEN-BAY TIMBER MILL WORKSHOP (x: 18..36, z: 34..42.5) — CT stronghold with 4 wide open passages!
    # Concrete slab floor (slightly proud at y=0.05 so it's crisp dry/damp concrete pad — smooth step-up!)
    sb.add_box("quixel_concrete", 17.5, -0.02, 33.5, 36.5, 0.06, 43.0, uv_scale=2.4,
               col_rgba=(0.55, 0.92, 1.0, 1.0))
    # South facing walls with HUGE 5.2m central haulway opening (x=24.4..29.6)
    sb.add_box("quixel_concrete", 18.0, 0.06, 33.8, 24.4, 1.45, 34.35, uv_scale=2.4, collide="wall", col_mat="concrete")
    sb.add_box("steel_slate",     18.0, 1.45, 33.8, 24.4, 4.30, 34.35, uv_scale=2.6, collide="wall", col_mat="metal")
    sb.add_box("quixel_concrete", 29.6, 0.06, 33.8, 36.0, 1.45, 34.35, uv_scale=2.4, collide="wall", col_mat="concrete")
    sb.add_box("steel_slate",     29.6, 1.45, 33.8, 36.0, 4.30, 34.35, uv_scale=2.6, collide="wall", col_mat="metal")
    # North facing walls with HUGE 5.2m rear opening (x=24.4..29.6)
    sb.add_box("quixel_concrete", 18.0, 0.06, 42.1, 24.4, 1.45, 42.65, uv_scale=2.4, collide="wall", col_mat="concrete")
    sb.add_box("steel_slate",     18.0, 1.45, 42.1, 24.4, 4.30, 42.65, uv_scale=2.6, collide="wall", col_mat="metal")
    sb.add_box("quixel_concrete", 29.6, 0.06, 42.1, 36.0, 1.45, 42.65, uv_scale=2.4, collide="wall", col_mat="concrete")
    sb.add_box("steel_slate",     29.6, 1.45, 42.1, 36.0, 4.30, 42.65, uv_scale=2.6, collide="wall", col_mat="metal")
    # West & East side walls with wide 4.0m flanking doorways (z=36.2..40.2)!
    sb.add_box("steel_slate", 18.0, 0.06, 34.35, 18.55, 4.30, 36.2, uv_scale=2.4, collide="wall", col_mat="metal")
    sb.add_box("steel_slate", 18.0, 0.06, 40.2,  18.55, 4.30, 42.1, uv_scale=2.4, collide="wall", col_mat="metal")
    sb.add_box("steel_slate", 35.45, 0.06, 34.35, 36.0, 4.30, 36.2, uv_scale=2.4, collide="wall", col_mat="metal")
    sb.add_box("steel_slate", 35.45, 0.06, 40.2,  36.0, 4.30, 42.1, uv_scale=2.4, collide="wall", col_mat="metal")
    # Corrugated workshop roof with central open skylight strip so sunbeams stream into the bay!
    sb.add_box("steel_slate", 17.6, 4.30, 33.4, 25.0, 4.62, 43.0, uv_scale=2.8)
    sb.add_box("steel_slate", 29.0, 4.30, 33.4, 36.4, 4.62, 43.0, uv_scale=2.8)
    # Interior hanging glowing worklight strips under the roof rafters
    sb.add_box("worklight_Emission", 20.5, 4.18, 37.9, 22.8, 4.28, 38.2, uv_scale=1.0)
    sb.add_box("worklight_Emission", 31.2, 4.18, 37.9, 33.5, 4.28, 38.2, uv_scale=1.0)

    # 2. WEST TIMBER DECK & BOMB SITE A (x: 9..19, z: 21..29) — Quixel concrete pad + massive Nordic bark log decks
    sb.add_box("quixel_concrete", 10.0, -0.02, 20.5, 19.5, 0.05, 29.5, uv_scale=2.4, col_rgba=(0.60, 0.92, 1.0, 1.0))
    add_log_stack(sb, 13.5, 27.6, length=4.4, rows=3, along_z=False, base_y=0.05)
    add_log_stack(sb, 11.4, 23.0, length=4.2, rows=2, along_z=True, base_y=0.05)
    add_jersey_barrier(sb, 17.8, 22.0, length=3.0, along_z=True)
    # Low Quixel Concrete retaining bunker wall on West Flank (z=30.5..31.1)
    sb.add_box("quixel_concrete", 8.0, 0.0, 31.2, 14.5, 1.75, 31.85, uv_scale=2.2, collide="wall", col_mat="concrete")

    # 3. EAST GRAVEL EQUIPMENT YARD & BOMB SITE B (x: 36..49, z: 16..34)
    # Concrete loading dock pad at Site B
    sb.add_box("quixel_concrete", 37.5, -0.02, 16.5, 47.0, 0.05, 25.5, uv_scale=2.4, col_rgba=(0.65, 0.90, 1.0, 1.0))
    # Weathered Red-Oxide Shipping Container shielding Site B north flank
    add_shipping_container(sb, 41.8, 27.2, 44.5, 33.8, mat="steel_oxide")
    # Heavy precast concrete drainage culvert pipes & cover barriers around Site B
    add_culvert_pipe(sb, 39.2, 18.2, length=3.0, radius=0.68, along_z=False)
    add_culvert_pipe(sb, 45.2, 21.8, length=3.2, radius=0.68, along_z=True)
    add_jersey_barrier(sb, 37.4, 23.6, length=3.2, along_z=True)
    add_log_stack(sb, 45.6, 14.2, length=3.8, rows=2, along_z=False)

    # 4. CENTER MUDDY HAUL ROAD TACTICAL COVER (staggered so mid fights are intense & puddles remain wide open!)
    add_jersey_barrier(sb, 21.6, 17.8, length=3.2, along_z=False)
    add_jersey_barrier(sb, 33.4, 29.2, length=3.2, along_z=False)
    add_culvert_pipe(sb, 33.2, 15.2, length=2.8, radius=0.62, along_z=True)
    add_log_stack(sb, 20.8, 30.8, length=3.6, rows=2, along_z=True)

    # 5. SOUTH STAGING YARD (T Spawn area, z: 4..14)
    # Weathered Olive-Drab Shipping Container on South-West corner
    add_shipping_container(sb, 7.6, 11.2, 10.3, 17.6, mat="steel_olive")
    add_jersey_barrier(sb, 16.2, 11.6, length=3.2, along_z=False)
    add_jersey_barrier(sb, 37.2, 11.2, length=3.2, along_z=False)
    add_log_stack(sb, 13.8, 5.2, length=4.2, rows=2, along_z=False)

    # 6. FOUR GLOWING CONSTRUCTION WORKLIGHT TOWERS (casting warm reflections into the mud puddles!)
    add_worklight_tower(sb, 21.8, 25.4)
    add_worklight_tower(sb, 34.4, 19.6)
    add_worklight_tower(sb, 16.0, 15.8)
    add_worklight_tower(sb, 39.4, 34.6)

    # 7. SOLID TIMBER & CONCRETE PERIMETER ENCLOSURE (x=1.0..53.0, z=1.0..47.0)
    # Concrete base curb + heavy timber rail fence posts so you see the towering wind-blown pine forest beyond!
    def add_perimeter_wall(x0, z0, x1, z1):
        # Solid invisible-free fence collider (full height so nobody jumps out of bounds!)
        sb.add_collider("wall", "concrete", x0, 0.0, z0, x1, 3.6, z1)
        # Concrete Jersey-curb base (0.95m tall) + heavy Nordic timber posts & top rail!
        sb.add_box("quixel_concrete", x0, 0.0, z0, x1, 0.92, z1, uv_scale=2.4)
        horiz_x = (x1 - x0) > (z1 - z0)
        span = (x1 - x0) if horiz_x else (z1 - z0)
        n_posts = max(2, int(span / 4.0) + 1)
        for k in range(n_posts):
            t = k / max(1, n_posts - 1)
            px = x0 + 0.25 + t * (x1 - x0 - 0.5) if horiz_x else (x0 + x1) * 0.5
            pz = (z0 + z1) * 0.5 if horiz_x else z0 + 0.25 + t * (z1 - z0 - 0.5)
            sb.add_box("quixel_bark", px - 0.14, 0.90, pz - 0.14, px + 0.14, 2.35, pz + 0.14, uv_scale=1.2)
        # Two horizontal heavy timber fence rails between posts (open sightlines to the swaying forest!)
        for ry in (1.42, 2.08):
            if horiz_x:
                sb.add_box("quixel_bark", x0, ry, (z0 + z1) * 0.5 - 0.07, x1, ry + 0.14, (z0 + z1) * 0.5 + 0.07, uv_scale=1.6)
            else:
                sb.add_box("quixel_bark", (x0 + x1) * 0.5 - 0.07, ry, z0, (x0 + x1) * 0.5 + 0.07, ry + 0.14, z1, uv_scale=1.6)

    add_perimeter_wall(0.6, 0.6, 53.4, 1.3)    # South border
    add_perimeter_wall(0.6, 46.7, 53.4, 47.4)  # North border
    add_perimeter_wall(0.6, 1.3, 1.3, 46.7)    # West border
    add_perimeter_wall(52.7, 1.3, 53.4, 46.7)  # East border


def build_forest_and_foliage(sb):
    """Places 6 inner playable-yard wind-blown pines (with solid trunk colliders!), 46 towering outer forest conifers,
       and 170 swaying fern & tall wild grass clusters framing the muddy roads, barriers, and forest edges."""
    # Inner courtyard conifers (positioned cleanly off main nav corridors, ALL with 1:1 solid trunk colliders!)
    inner_trees = [
        (4.6, 8.2, 11.8),
        (4.2, 21.8, 12.6),
        (5.0, 37.5, 11.4),
        (49.2, 9.5, 12.2),
        (49.8, 25.5, 11.6),
        (48.6, 39.2, 12.8),
        (16.8, 39.8, 10.6),
        (38.8, 41.2, 11.2),
    ]
    for idx_t, (tx, tz, th) in enumerate(inner_trees):
        add_conifer_tree(sb, tx, tz, height=th, seed=100 + idx_t * 17, collide_trunk=True, ground_y=0.0)

    # Dense staggered Pacific Northwest forest skyline outside the perimeter fence (68 varied towering & mid conifers!)
    rng = random.Random(9001)
    outer_ring = []
    for x in np.linspace(-7.0, MAP_W + 7.0, 18):
        outer_ring.append((float(x) + rng.uniform(-1.5, 1.5), -2.8 - rng.uniform(0.0, 4.2), rng.uniform(9.5, 16.5)))
        outer_ring.append((float(x) + rng.uniform(-1.5, 1.5), MAP_D + 2.8 + rng.uniform(0.0, 4.2), rng.uniform(9.5, 16.5)))
        if rng.random() < 0.70:
            outer_ring.append((float(x) + rng.uniform(-2.0, 2.0), MAP_D + 7.2 + rng.uniform(0.0, 5.0), rng.uniform(13.5, 19.5)))
    for z in np.linspace(0.5, MAP_D - 0.5, 12):
        outer_ring.append((-2.8 - rng.uniform(0.0, 4.8), float(z) + rng.uniform(-1.5, 1.5), rng.uniform(9.5, 17.0)))
        outer_ring.append((MAP_W + 2.8 + rng.uniform(0.0, 4.8), float(z) + rng.uniform(-1.5, 1.5), rng.uniform(9.5, 17.0)))

    for idx_o, (tx, tz, th) in enumerate(outer_ring):
        edge_d = max(0.0, 1.5 - tx, tx - (MAP_W - 1.5), 1.5 - tz, tz - (MAP_D - 1.5))
        gy = -0.025 + min(2.4, (edge_d ** 1.15) * 0.18) * (0.65 + 0.35 * math.sin(tx * 0.22 + tz * 0.19))
        add_conifer_tree(sb, tx, tz, height=th, seed=500 + idx_o * 31, collide_trunk=False, ground_y=gy)

    # 175 swaying sword ferns & wild tall grass clumps bordering the muddy haul road, forest edges, and cover bases!
    grng = random.Random(31415)
    placed = 0
    for k in range(280):
        if placed >= 175:
            break
        # Cluster either along the wooded perimeter OR hugging the muddy road embankments!
        if k < 110:
            side = k % 4
            if side == 0:
                gx, gz = grng.uniform(1.8, 9.2), grng.uniform(2.2, 45.8)
            elif side == 1:
                gx, gz = grng.uniform(45.5, 52.0), grng.uniform(2.2, 45.8)
            elif side == 2:
                gx, gz = grng.uniform(2.5, 51.5), grng.uniform(1.8, 5.2)
            else:
                gx, gz = grng.uniform(2.5, 51.5), grng.uniform(43.2, 46.2)
        else:
            # Road shoulders right beside the muddy tire tracks!
            gz = grng.uniform(3.5, 33.0)
            rc = road_center_x(gz)
            gx = rc + grng.choice([-1, 1]) * grng.uniform(3.9, 5.2)
        # Keep clear of the workshop interior and concrete slabs
        if 17.3 <= gx <= 36.7 and 33.3 <= gz <= 43.2:
            continue
        if 10.2 <= gx <= 19.3 and 20.7 <= gz <= 29.3:
            continue
        if 37.7 <= gx <= 46.8 and 16.7 <= gz <= 25.3:
            continue
        add_fern_grass_cluster(sb, gx, gz, scale=grng.uniform(0.75, 1.38), seed=2000 + k, ground_y=0.0)
        placed += 1


# ---------------------------------------------------------------------------
# 7. glTF 2.0 Export (with COLOR_0 + Quixel ORMH + Material Extras) & .lvl Writer
# ---------------------------------------------------------------------------

def export_gltf_and_level(sb, qx_tex, out_dir, repo_root):
    os.makedirs(out_dir, exist_ok=True)

    # Material catalog with exact Quixel Megascans physical parameters & RoadCraft-grade shader extras!
    mat_specs = {
        "quixel_mud": {
            "albedo": qx_tex["mud"][0], "normal": qx_tex["mud"][1], "orm": qx_tex["mud"][2],
            "rough": 0.90, "metal": 0.0, "normalScale": 1.38,
            "extras": {"hasHeight": True, "pomDepth": 0.048, "puddleLevel": 0.44, "microDetail": 0.55},
        },
        "quixel_gravel": {
            "albedo": qx_tex["gravel"][0], "normal": qx_tex["gravel"][1], "orm": qx_tex["gravel"][2],
            "rough": 0.92, "metal": 0.0, "normalScale": 1.25,
            "extras": {"hasHeight": True, "pomDepth": 0.026, "puddleLevel": 0.24, "microDetail": 0.62},
        },
        "quixel_concrete": {
            "albedo": qx_tex["concrete"][0], "normal": qx_tex["concrete"][1], "orm": qx_tex["concrete"][2],
            "rough": 0.88, "metal": 0.0, "normalScale": 1.05,
            "extras": {"hasHeight": True, "pomDepth": 0.014, "puddleLevel": 0.14, "microDetail": 0.45},
        },
        "quixel_moss": {
            "albedo": qx_tex["moss"][0], "normal": qx_tex["moss"][1], "orm": qx_tex["moss"][2],
            "rough": 0.94, "metal": 0.0, "normalScale": 1.25,
            "extras": {"hasHeight": True, "pomDepth": 0.024, "puddleLevel": 0.12, "microDetail": 0.55},
        },
        "quixel_bark": {
            "albedo": qx_tex["bark"][0], "normal": qx_tex["bark"][1], "orm": qx_tex["bark"][2],
            "rough": 0.92, "metal": 0.0, "normalScale": 1.30,
            "extras": {"hasHeight": True, "pomDepth": 0.018, "microDetail": 0.50},
        },
        "quixel_bark_wind": {
            "albedo": qx_tex["bark"][0], "normal": qx_tex["bark"][1], "orm": qx_tex["bark"][2],
            "rough": 0.92, "metal": 0.0, "normalScale": 1.30,
            "extras": {"hasHeight": True, "pomDepth": 0.015, "windAmp": 0.22, "microDetail": 0.45},
        },
        "pine_bough": {
            "albedo": "tex/pine_bough_albedo.png", "normal": "tex/pine_bough_normal.png", "orm": "tex/pine_bough_orm.png",
            "rough": 0.72, "metal": 0.0, "normalScale": 1.15, "alphaMode": "MASK",
            "extras": {"windAmp": 0.36, "subsurface": 0.65},
        },
        "fern_grass": {
            "albedo": "tex/fern_grass_albedo.png", "normal": "tex/fern_grass_normal.png", "orm": "tex/fern_grass_orm.png",
            "rough": 0.68, "metal": 0.0, "normalScale": 1.05, "alphaMode": "MASK",
            "extras": {"windAmp": 0.30, "subsurface": 0.72},
        },
        "steel_slate": {
            "albedo": "tex/steel_slate_albedo.png", "normal": "tex/steel_slate_normal.png", "orm": "tex/steel_slate_orm.png",
            "rough": 0.85, "metal": 0.35, "normalScale": 1.25,
            "extras": {"microDetail": 0.35},
        },
        "steel_olive": {
            "albedo": "tex/steel_olive_albedo.png", "normal": "tex/steel_olive_normal.png", "orm": "tex/steel_olive_orm.png",
            "rough": 0.85, "metal": 0.30, "normalScale": 1.25,
            "extras": {"microDetail": 0.35},
        },
        "steel_oxide": {
            "albedo": "tex/steel_oxide_albedo.png", "normal": "tex/steel_oxide_normal.png", "orm": "tex/steel_oxide_orm.png",
            "rough": 0.88, "metal": 0.28, "normalScale": 1.25,
            "extras": {"microDetail": 0.35},
        },
        "log_end": {
            "albedo": "tex/log_end_albedo.png", "normal": "tex/log_end_normal.png", "orm": "tex/log_end_orm.png",
            "rough": 0.88, "metal": 0.0, "normalScale": 1.15,
            "extras": {"microDetail": 0.40},
        },
        "worklight_Emission": {
            "albedo": "tex/worklight_albedo.png", "normal": None, "orm": None,
            "rough": 0.25, "metal": 0.0, "normalScale": 1.0,
            "extras": {},
        },
    }

    images, textures = [], []
    tex_cache = {}
    def get_tex(uri):
        if not uri:
            return None
        if uri in tex_cache:
            return tex_cache[uri]
        img_i = len(images)
        images.append({"uri": uri})
        tex_i = len(textures)
        textures.append({"sampler": 0, "source": img_i})
        tex_cache[uri] = tex_i
        return tex_i

    bin_chunks = []
    bin_len = 0
    bvs, accs, mats, prims = [], [], [], []

    def push_buf(raw, comp_type, vtype, count, target, minmax=False, arr=None):
        nonlocal bin_len
        pad = (4 - (bin_len % 4)) % 4
        if pad:
            bin_chunks.append(b"\x00" * pad)
            bin_len += pad
        bv_i = len(bvs)
        bvs.append({"buffer": 0, "byteOffset": bin_len, "byteLength": len(raw), "target": target})
        bin_chunks.append(raw)
        bin_len += len(raw)
        acc = {"bufferView": bv_i, "componentType": comp_type, "count": count, "type": vtype}
        if minmax and arr is not None and len(arr):
            acc["min"] = [float(x) for x in arr.min(axis=0)]
            acc["max"] = [float(x) for x in arr.max(axis=0)]
        acc_i = len(accs)
        accs.append(acc)
        return acc_i

    total_tris = 0
    for mkey, b in sb.batches.items():
        if b["vcount"] == 0:
            continue
        spec = mat_specs[mkey]
        pos_all = np.vstack(b["pos"]).astype(np.float32)
        nrm_all = np.vstack(b["nrm"]).astype(np.float32)
        uv_all  = np.vstack(b["uv"]).astype(np.float32)
        col_all = np.vstack(b["col"]).astype(np.float32)
        idx_all = np.concatenate(b["idx"]).astype(np.uint32)
        total_tris += len(idx_all) // 3

        pbr = {
            "baseColorFactor": [1.0, 1.0, 1.0, 1.0],
            "roughnessFactor": spec["rough"],
            "metallicFactor": spec["metal"],
        }
        bt = get_tex(spec["albedo"])
        if bt is not None:
            pbr["baseColorTexture"] = {"index": bt}
        ot = get_tex(spec["orm"])
        if ot is not None:
            pbr["metallicRoughnessTexture"] = {"index": ot}

        mat_obj = {"name": mkey, "pbrMetallicRoughness": pbr}
        nt = get_tex(spec["normal"])
        if nt is not None:
            mat_obj["normalTexture"] = {"index": nt, "scale": spec["normalScale"]}
        if spec.get("alphaMode"):
            mat_obj["alphaMode"] = spec["alphaMode"]
        if spec.get("extras"):
            mat_obj["extras"] = spec["extras"]

        mi = len(mats)
        mats.append(mat_obj)

        pa = push_buf(pos_all.tobytes(), 5126, "VEC3", len(pos_all), 34962, minmax=True, arr=pos_all)
        na = push_buf(nrm_all.tobytes(), 5126, "VEC3", len(nrm_all), 34962)
        ua = push_buf(uv_all.tobytes(),  5126, "VEC2", len(uv_all),  34962)
        ca = push_buf(col_all.tobytes(), 5126, "VEC4", len(col_all), 34962)
        ia = push_buf(idx_all.tobytes(), 5125, "SCALAR", len(idx_all), 34963)
        prims.append({
            "attributes": {"POSITION": pa, "NORMAL": na, "TEXCOORD_0": ua, "COLOR_0": ca},
            "indices": ia,
            "material": mi,
        })

    bin_path = os.path.join(out_dir, f"{MAP_KEY}.bin")
    with open(bin_path, "wb") as f:
        for ch in bin_chunks:
            f.write(ch)

    gltf = {
        "asset": {
            "version": "2.0",
            "generator": "Vectorpoint tools/build_timber_yard.py (Quixel Megascans 2K PBR)",
            "extras": {"lit": True},
        },
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": [{"name": MAP_KEY, "mesh": 0}],
        "meshes": [{"name": MAP_KEY, "primitives": prims}],
        "materials": mats,
        "textures": textures,
        "images": images,
        "samplers": [{"magFilter": 9729, "minFilter": 9987, "wrapS": 10497, "wrapT": 10497}],
        "buffers": [{"uri": f"{MAP_KEY}.bin", "byteLength": bin_len}],
        "bufferViews": bvs,
        "accessors": accs,
    }
    gltf_path = os.path.join(out_dir, f"{MAP_KEY}.gltf")
    with open(gltf_path, "w", encoding="utf-8") as f:
        json.dump(gltf, f, indent=2)
    log(f"Wrote {gltf_path} ({len(prims)} parts, {total_tris:,} tris, {len(images)} textures, {bin_len / 1048576:.2f} MB .bin)")

    # Write levels/vp_timber_yard.lvl with exact 1:1 colliders, wide clear spawns, objectives, lights & 9 callouts!
    spawns_t = [
        (23.5, 0.0, 4.5, 0.0), (26.5, 0.0, 4.5, 0.0), (29.5, 0.0, 4.5, 0.0), (32.5, 0.0, 4.5, 0.0),
        (21.0, 0.0, 6.8, 0.0), (25.0, 0.0, 7.2, 0.0), (29.0, 0.0, 7.2, 0.0), (33.5, 0.0, 6.8, 0.0),
    ]
    spawns_ct = [
        (23.5, 0.0, 44.5, 180.0), (26.5, 0.0, 44.5, 180.0), (29.5, 0.0, 44.5, 180.0), (32.5, 0.0, 44.5, 180.0),
        (13.0, 0.0, 43.2, 180.0), (27.0, 0.06, 39.2, 180.0), (41.0, 0.0, 43.2, 180.0), (27.0, 0.06, 36.8, 180.0),
    ]
    stations = [
        (22.0, 0.06, 38.0, 0.0),
        (27.0, 0.0, 8.8, 180.0),
    ]
    lights = [
        (21.8, 4.3, 25.4, 1.00, 0.86, 0.62, 5.2, 15.0),
        (34.4, 4.3, 19.6, 1.00, 0.86, 0.62, 5.2, 15.0),
        (16.0, 4.3, 15.8, 1.00, 0.86, 0.62, 4.8, 14.0),
        (39.4, 4.3, 34.6, 1.00, 0.86, 0.62, 4.8, 14.0),
        (21.6, 3.8, 38.0, 1.00, 0.90, 0.72, 4.5, 12.0),
        (32.4, 3.8, 38.0, 1.00, 0.90, 0.72, 4.5, 12.0),
    ]
    callouts = [
        ("SouthStaging",  16.0,  2.0, 38.0, 11.0),
        ("MudHaulRoad",   21.0, 11.0, 34.0, 33.5),
        ("TimberDeckA",    9.0, 20.0, 20.5, 30.5),
        ("EquipmentYardB", 36.0, 15.0, 48.0, 27.0),
        ("TimberMill",    17.5, 33.5, 36.5, 43.0),
        ("NorthDispatch", 16.0, 42.5, 38.0, 46.5),
        ("WestPineTrail",  1.5, 11.0, 10.0, 37.0),
        ("EastContainer", 37.0, 27.0, 51.5, 37.0),
        ("SouthPines",     2.0,  2.0, 16.0, 11.0),
    ]

    lvl_path = os.path.join(repo_root, "levels", f"{LEVEL_NAME}.lvl")
    with open(lvl_path, "w", encoding="utf-8") as f:
        f.write("vectorpoint-level 1\n")
        f.write(f"name {LEVEL_NAME}\n")
        f.write(f"size {MAP_W:.3f} {MAP_D:.3f}\n")
        f.write("ground gravel\n")
        f.write(f"model maps\\{MAP_KEY}\\game\\{MAP_KEY}.gltf\n")
        for (sx, sy, sz, syaw) in stations:
            f.write(f"station {sx:.3f} {sy:.3f} {sz:.3f} {syaw:.1f}\n")
        f.write("flag 27.000 0.060 38.000\n")
        f.write("extract 27.000 0.000 6.500 4.20\n")
        for (kind, mat, x0, y0, z0, x1, y1, z1) in sb.brushes:
            f.write(f"brush box {kind} {mat} {x0:.3f} {y0:.3f} {z0:.3f} {x1:.3f} {y1:.3f} {z1:.3f} +z 0 model\n")
        for (lx, ly, lz, cr, cg, cb, intensity, rng) in lights:
            f.write(f"light {lx:.3f} {ly:.3f} {lz:.3f} {cr:.3f} {cg:.3f} {cb:.3f} {intensity:.2f} {rng:.2f}\n")
        for (sx, sy, sz, yaw) in spawns_t:
            f.write(f"spawn T {sx:.3f} {sy:.3f} {sz:.3f} {yaw:.1f}\n")
        for (sx, sy, sz, yaw) in spawns_ct:
            f.write(f"spawn CT {sx:.3f} {sy:.3f} {sz:.3f} {yaw:.1f}\n")
        f.write("site A 14.800 0.050 24.800 4.60\n")
        f.write("site B 41.200 0.050 21.400 4.60\n")
        for (cname, x0, z0, x1, z1) in callouts:
            f.write(f"callout {x0:.3f} {z0:.3f} {x1:.3f} {z1:.3f} {cname}\n")
    log(f"Wrote {lvl_path} ({len(sb.brushes)} exact solid colliders, {len(spawns_t)}T/{len(spawns_ct)}CT spawns, {len(callouts)} callouts)")


def main():
    repo_root = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
    out_dir = os.path.join(repo_root, "models", "maps", MAP_KEY, "game")
    tex_dir = os.path.join(out_dir, "tex")

    qx_tex = unpack_quixel_sets(tex_dir, max_dim=2048)
    generate_companion_textures(tex_dir)

    sb = SceneBuilder()
    build_terrain(sb)
    build_structures(sb)
    build_forest_and_foliage(sb)
    export_gltf_and_level(sb, qx_tex, out_dir, repo_root)


if __name__ == "__main__":
    main()
