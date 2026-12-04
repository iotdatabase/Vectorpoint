"""Generate the Vectorpoint tactical scope V game icon (.png + multi-size .ico).

Design:
  - Circular machined gunmetal tactical scope bezel (true alpha outside circle)
  - Deep AR-coated optic glass interior with subtle lens reflection & vignette
  - Illuminated/brushed-silver scope sighting reticle ring with 12/3/6/9 cardinal
    stadia crosshair posts and fine MOA rangefinder ticks
  - Bold beveled metallic titanium letter 'V' centered cleanly inside the reticle
  - Luminous red-dot optic sighting dot centered at (0, 0) between the arms of the V

Outputs:
  - textures/vectorpoint_icon.png   (1024x1024 RGBA master)
  - textures/vectorpoint.ico        (256, 128, 64, 48, 32, 24, 16 px multi-size ICO)
"""

from __future__ import annotations

import os
import struct
from io import BytesIO
import numpy as np
from PIL import Image


def clamp01(x: np.ndarray) -> np.ndarray:
    return np.clip(x, 0.0, 1.0)


def smoothstep(e0: float, e1: float, x: np.ndarray) -> np.ndarray:
    t = clamp01((x - e0) / (e1 - e0))
    return t * t * (3.0 - 2.0 * t)


def sd_segment(px: np.ndarray, py: np.ndarray, ax: float, ay: float, bx: float, by: float) -> np.ndarray:
    pax, pay = px - ax, py - ay
    bax, bay = bx - ax, by - ay
    h = clamp01((pax * bax + pay * bay) / (bax * bax + bay * bay + 1e-12))
    dx = pax - bax * h
    dy = pay - bay * h
    return np.hypot(dx, dy)


def sd_convex_poly(px: np.ndarray, py: np.ndarray, verts: list[tuple[float, float]]) -> np.ndarray:
    """Signed distance to a CCW polygon (negative inside, positive outside)."""
    n = len(verts)
    d2 = np.full_like(px, 1e9)
    inside = np.ones(px.shape, dtype=bool)
    for i in range(n):
        ax, ay = verts[i]
        bx, by = verts[(i + 1) % n]
        ex, ey = bx - ax, by - ay
        wx, wy = px - ax, py - ay
        # Segment distance
        t = clamp01((wx * ex + wy * ey) / (ex * ex + ey * ey + 1e-12))
        dx, dy = wx - ex * t, wy - ey * t
        d2 = np.minimum(d2, dx * dx + dy * dy)
        # Half-plane test (CCW in standard Y-up; here Y is down so CW/CCW sign checked via cross)
        cross = ex * wy - ey * wx
        inside &= cross >= 0.0
    dist = np.sqrt(d2)
    return np.where(inside, -dist, dist)


def ensure_y_down_ccw(verts: list[tuple[float, float]]) -> list[tuple[float, float]]:
    # Shoelace signed area; in Y-down screen coords, cross = ex*wy - ey*wx >= 0 inside when area > 0
    area = 0.0
    for i in range(len(verts)):
        x0, y0 = verts[i]
        x1, y1 = verts[(i + 1) % len(verts)]
        area += x0 * y1 - x1 * y0
    return verts if area > 0.0 else list(reversed(verts))


def sd_letter_v(px: np.ndarray, py: np.ndarray, thicken: float = 0.0) -> np.ndarray:
    """Precision geometric tactical V centered cleanly around the (0, 0) scope dot."""
    # Coordinates in normalized icon space [-1, 1], Y-down.
    # Outer tip at (0, 0.50), inner crotch at (0, 0.25), top arms at y = -0.30.
    # At y = 0 (scope center), inner opening is +/-0.138, leaving wide clear framing around the dot.
    top_y = -0.310
    tip_y = 0.480
    crotch_y = 0.260
    outer_top_x = 0.460 + thicken * 0.7
    inner_top_x = 0.295 - thicken * 0.7
    # Slight flat tactical apex bevel (width 0.036 at bottom tip) for crisp military look
    tip_half = 0.017 + thicken * 0.25

    left_arm = ensure_y_down_ccw([
        (-outer_top_x, top_y),
        (-inner_top_x, top_y),
        (0.0, crotch_y - thicken * 0.35),
        (tip_half, tip_y),
        (-tip_half, tip_y),
    ])
    right_arm = ensure_y_down_ccw([
        (inner_top_x, top_y),
        (outer_top_x, top_y),
        (tip_half, tip_y),
        (-tip_half, tip_y),
        (0.0, crotch_y - thicken * 0.35),
    ])
    d_left = sd_convex_poly(px, py, left_arm)
    d_right = sd_convex_poly(px, py, right_arm)
    return np.minimum(d_left, d_right)


def render_icon(size: int, detail_mode: str = "high") -> Image.Image:
    """Render an anti-aliased RGBA icon at `size x size`.

    detail_mode:
      - 'high': full MOA ticks & fine hairline reticle (for >= 64px)
      - 'small': slightly bolder ring, stadia, V & dot (for 16..48px taskbar crispness)
    """
    ss = 2 if size >= 512 else (4 if size >= 64 else 8)
    res = size * ss
    # Normalized coordinates [-1, 1], center (0, 0), +Y down
    lin = np.linspace(-1.0 + 1.0 / res, 1.0 - 1.0 / res, res, dtype=np.float32)
    px, py = np.meshgrid(lin, lin)
    r = np.hypot(px, py)
    ang = np.arctan2(py, px)  # [-pi, pi]
    aa = 2.2 / res

    small = detail_mode == "small"
    thicken = 0.018 if small else 0.0

    rgb = np.zeros((res, res, 3), dtype=np.float32)
    alpha = np.zeros((res, res), dtype=np.float32)

    def blend_over(col: np.ndarray, mask: np.ndarray) -> None:
        nonlocal rgb, alpha
        m = clamp01(mask)[..., None]
        rgb = rgb * (1.0 - m) + col * m
        alpha = clamp01(alpha + mask * (1.0 - alpha))

    def blend_add(col: np.ndarray, mask: np.ndarray) -> None:
        nonlocal rgb
        m = clamp01(mask)[..., None]
        rgb = np.clip(rgb + col * m, 0.0, 1.0)

    # 1. Outer circular tactical scope housing (machined anodized gunmetal aluminum)
    r_outer = 0.965
    r_bezel_in = 0.805 if not small else 0.790
    r_groove_out = 0.848
    r_groove_in = 0.818

    # Precision-turned circular outer scope housing silhouette (razor-clean on both dark and light desktops)
    outer_mask = 1.0 - smoothstep(r_outer - aa, r_outer + aa, r)

    # Directional lighting from top-left (-0.65, -0.76)
    nx = px / (r + 1e-6)
    ny = py / (r + 1e-6)
    light_dir = clamp01((-nx * 0.65 - ny * 0.76) * 0.5 + 0.5)
    rim_sheen = np.power(clamp01(-nx * 0.60 - ny * 0.80), 2.5)
    bottom_bounce = np.power(clamp01(nx * 0.45 + ny * 0.89), 3.0) * 0.35

    # Brushed radial metallic ring shading
    ring_t = clamp01((r - r_bezel_in) / (r_outer - r_bezel_in))
    bevel_profile = np.sin(ring_t * np.pi)
    housing_luma = (
        0.095
        + 0.145 * bevel_profile
        + 0.170 * rim_sheen * (0.45 + 0.55 * bevel_profile)
        + 0.055 * bottom_bounce
    )
    # Recessed dark machined groove near inner bezel edge
    groove_mask = smoothstep(r_groove_in - aa, r_groove_in + aa, r) * (
        1.0 - smoothstep(r_groove_out - aa, r_groove_out + aa, r)
    )
    housing_luma = housing_luma * (1.0 - 0.58 * groove_mask)
    # Sharp chamfered metallic edge highlights on outer & inner bezel rims
    outer_rim_hl = np.exp(-np.square((r - (r_outer - 0.012)) / 0.012)) * (0.35 + 0.65 * light_dir)
    inner_rim_hl = np.exp(-np.square((r - (r_bezel_in + 0.009)) / 0.009)) * (0.25 + 0.75 * (1.0 - light_dir))
    housing_luma += 0.22 * outer_rim_hl + 0.16 * inner_rim_hl

    # Cool tactical gunmetal tint
    housing_col = np.stack([
        housing_luma * 0.90,
        housing_luma * 0.96,
        housing_luma * 1.06,
    ], axis=-1)
    blend_over(clamp01(housing_col), outer_mask)

    # 2. Inner optic lens cavity (deep coated tactical glass with subtle blue-emerald AR sheen)
    lens_mask = 1.0 - smoothstep(r_bezel_in - aa, r_bezel_in + aa, r)
    vignette = 1.0 - 0.68 * np.power(clamp01(r / r_bezel_in), 2.1)
    # Subtle off-center optical depth glow
    lens_col = np.stack([
        0.028 + 0.036 * vignette,
        0.038 + 0.050 * vignette,
        0.056 + 0.072 * vignette,
    ], axis=-1)
    # Curved AR-coated glass reflection crescent in upper-left lens quadrant
    refl_d = np.hypot(px + 0.34, py + 0.36)
    refl_band = smoothstep(0.55, 0.20, refl_d) * smoothstep(0.10, 0.75, r / r_bezel_in)
    refl_arc = clamp01((-px * 0.55 - py * 0.83) - 0.08)
    glass_sheen = refl_band * refl_arc * 0.16
    lens_col[..., 0] += glass_sheen * 0.65
    lens_col[..., 1] += glass_sheen * 0.88
    lens_col[..., 2] += glass_sheen * 1.15
    # Deep inner bezel shadow lip right inside the ring
    inner_shadow = smoothstep(r_bezel_in - 0.085, r_bezel_in, r)
    lens_col *= (1.0 - 0.52 * inner_shadow)[..., None]
    blend_over(clamp01(lens_col), lens_mask)

    # 3. Scope sighting reticle ring + 4 cardinal crosshair stadia + MOA ticks
    r_reticle = 0.695
    reticle_hw = 0.022 if not small else 0.034
    ring_dist = np.abs(r - r_reticle)
    reticle_ring = 1.0 - smoothstep(reticle_hw - aa, reticle_hw + aa, ring_dist)

    # Subtle outer secondary precision ring (high-res only)
    if not small:
        ring2 = 1.0 - smoothstep(0.005 - aa, 0.005 + aa, np.abs(r - 0.745))
        reticle_ring = np.maximum(reticle_ring, ring2 * 0.32)

    # 4 cardinal scope stadia posts (12, 3, 6, 9 o'clock) cutting cleanly across the reticle circle
    stadia_hw = 0.022 if not small else 0.034
    stadia_in = 0.545 if not small else 0.535
    stadia_out = 0.820
    d_top = sd_segment(px, py, 0.0, -stadia_out, 0.0, -stadia_in)
    d_bot = sd_segment(px, py, 0.0, stadia_in, 0.0, stadia_out)
    d_lft = sd_segment(px, py, -stadia_out, 0.0, -stadia_in, 0.0)
    d_rgt = sd_segment(px, py, stadia_in, 0.0, stadia_out, 0.0)
    d_card = np.minimum(np.minimum(d_top, d_bot), np.minimum(d_lft, d_rgt))
    cardinal_mask = (1.0 - smoothstep(stadia_hw - aa, stadia_hw + aa, d_card)) * lens_mask

    # Fine inner crosshair hairlines extending subtly toward the center without colliding with the V or dot
    hair_mask = np.zeros_like(px)
    if not small:
        hair_hw = 0.0065
        dh_l = sd_segment(px, py, -stadia_in, 0.0, -0.34, 0.0)
        dh_r = sd_segment(px, py, 0.34, 0.0, stadia_in, 0.0)
        dh_t = sd_segment(px, py, 0.0, -stadia_in, 0.0, -0.25)
        dh_b = sd_segment(px, py, 0.0, 0.54, 0.0, stadia_in)
        d_hair = np.minimum(np.minimum(dh_l, dh_r), np.minimum(dh_t, dh_b))
        hair_mask = (1.0 - smoothstep(hair_hw - aa, hair_hw + aa, d_hair)) * 0.52

    # Subtle 45-degree diagonal MOA rangefinder ticks on the reticle ring (high-res)
    moa_mask = np.zeros_like(px)
    if not small:
        for deg in (30, 45, 60, 120, 135, 150, 210, 225, 240, 300, 315, 330):
            rad = np.deg2rad(deg)
            c, s = float(np.cos(rad)), float(np.sin(rad))
            is45 = (deg % 45 == 0)
            r0 = r_reticle - (0.048 if is45 else 0.026)
            r1 = r_reticle + (0.026 if is45 else 0.016)
            hw = 0.009 if is45 else 0.0055
            dm = sd_segment(px, py, c * r0, s * r0, c * r1, s * r1)
            moa_mask = np.maximum(moa_mask, (1.0 - smoothstep(hw - aa, hw + aa, dm)) * (0.78 if is45 else 0.45))

    # Reticle metallic silver-platinum shading (brighter toward top-left, crisp everywhere)
    ret_luma = 0.80 + 0.18 * light_dir
    ret_col = np.stack([ret_luma * 0.94, ret_luma * 0.97, np.minimum(1.0, ret_luma * 1.03)], axis=-1)
    # Soft drop shadow behind reticle ring for depth on optic glass
    ret_shadow_d = np.abs(np.hypot(px - 0.010, py - 0.014) - r_reticle)
    ret_shadow = (1.0 - smoothstep(reticle_hw, reticle_hw + 0.035, ret_shadow_d)) * 0.45 * lens_mask
    blend_over(np.zeros((res, res, 3), dtype=np.float32), ret_shadow)

    ret_combined = clamp01(np.maximum(np.maximum(reticle_ring, cardinal_mask), np.maximum(hair_mask, moa_mask)))
    blend_over(ret_col, ret_combined)

    # 4. Bold geometric letter 'V' inside the scope sighting ring
    d_v = sd_letter_v(px, py, thicken=thicken)
    v_mask = 1.0 - smoothstep(-aa, aa, d_v)

    # Soft grounded shadow under the V onto the optic glass
    d_v_sh = sd_letter_v(px - 0.014, py - 0.020, thicken=thicken)
    v_shadow = (1.0 - smoothstep(-0.01, 0.055, d_v_sh)) * 0.62 * lens_mask
    blend_over(np.zeros((res, res, 3), dtype=np.float32), v_shadow)

    # Machined beveled titanium-silver finish on the V
    # Approximate SDF normal via finite differences for crisp 3D metallic edge bevel
    eps = 0.004
    gx = sd_letter_v(px + eps, py, thicken=thicken) - sd_letter_v(px - eps, py, thicken=thicken)
    gy = sd_letter_v(px, py + eps, thicken=thicken) - sd_letter_v(px, py - eps, thicken=thicken)
    gn = np.hypot(gx, gy) + 1e-6
    vnx, vny = gx / gn, gy / gn
    edge_depth = clamp01(-d_v / 0.038)
    bevel_lit = (-vnx * 0.62 - vny * 0.78) * (1.0 - edge_depth)
    v_grad = 0.84 + 0.14 * clamp01((-py + 0.35) / 0.85) - 0.08 * clamp01(np.abs(px) / 0.50)
    v_luma = clamp01(v_grad + 0.24 * bevel_lit)
    v_col = np.stack([
        v_luma * 0.96,
        v_luma * 0.98,
        np.minimum(1.0, v_luma * 1.03),
    ], axis=-1)
    # Subtle warm crimson optic reflection bouncing off the inner walls of the V facing the glowing red dot
    dot_y = 0.0
    d_to_dot = np.hypot(px, py - dot_y)
    inner_face = clamp01((-vnx * (px / (d_to_dot + 1e-6)) - vny * ((py - dot_y) / (d_to_dot + 1e-6))))
    red_bounce = np.exp(-np.square(d_to_dot / 0.24)) * (0.28 + 0.72 * inner_face) * (1.0 - 0.5 * edge_depth)
    v_col[..., 0] = np.clip(v_col[..., 0] + 0.24 * red_bounce, 0.0, 1.0)
    v_col[..., 1] = np.clip(v_col[..., 1] - 0.06 * red_bounce, 0.0, 1.0)
    v_col[..., 2] = np.clip(v_col[..., 2] - 0.08 * red_bounce, 0.0, 1.0)
    blend_over(v_col, v_mask)

    # 5. Luminous Red-Dot Optic Sighting Dot centered right between the arms of the V
    r_dot = 0.072 if not small else 0.098
    dot_d = np.hypot(px, py - dot_y)

    # Soft holographic red-dot bloom halo over the center lens & inner V valley
    halo_wide = np.exp(-np.square(dot_d / (r_dot * 2.9))) * 0.42 * lens_mask
    halo_tight = np.exp(-np.square(dot_d / (r_dot * 1.45))) * 0.65 * lens_mask
    blend_add(np.array([1.0, 0.14, 0.10], dtype=np.float32), halo_wide)
    blend_add(np.array([1.0, 0.22, 0.14], dtype=np.float32), halo_tight)

    # Crisp illuminated reticle dot body with incandescent bright core
    dot_mask = 1.0 - smoothstep(r_dot - aa, r_dot + aa, dot_d)
    core_t = clamp01(1.0 - dot_d / r_dot)
    hot_core = np.power(core_t, 2.2)
    dot_col = np.stack([
        0.96 + 0.04 * hot_core,
        0.13 + 0.72 * hot_core,
        0.10 + 0.64 * hot_core,
    ], axis=-1)
    blend_over(clamp01(dot_col), dot_mask)

    # Subtle specular glint on the bezel outer edge to tie the whole circular emblem together
    rgba = np.concatenate([rgb, alpha[..., None]], axis=-1)
    rgba_u8 = np.clip(np.round(rgba * 255.0), 0, 255).astype(np.uint8)
    img = Image.fromarray(rgba_u8, mode="RGBA")
    if ss > 1:
        img = img.resize((size, size), Image.Resampling.LANCZOS)
    return img


def save_multisize_ico(path: str, images: list[Image.Image]) -> None:
    """Write a crisp Windows .ico file embedding PNG-encoded layers for every size."""
    blobs: list[tuple[int, bytes]] = []
    for im in images:
        buf = BytesIO()
        im.save(buf, format="PNG", optimize=True)
        blobs.append((im.width, buf.getvalue()))

    count = len(blobs)
    header = struct.pack("<HHH", 0, 1, count)
    offset = 6 + 16 * count
    entries = bytearray()
    payload = bytearray()
    for sz, data in blobs:
        w_byte = 0 if sz >= 256 else sz
        h_byte = 0 if sz >= 256 else sz
        entries += struct.pack("<BBBBHHII", w_byte, h_byte, 0, 0, 1, 32, len(data), offset)
        payload += data
        offset += len(data)
    with open(path, "wb") as f:
        f.write(header)
        f.write(entries)
        f.write(payload)


def main() -> None:
    os.makedirs("textures", exist_ok=True)
    master = render_icon(1024, detail_mode="high")
    master.save("textures/vectorpoint_icon.png")

    ico_images = [
        master.resize((256, 256), Image.Resampling.LANCZOS),
        master.resize((128, 128), Image.Resampling.LANCZOS),
        master.resize((64, 64), Image.Resampling.LANCZOS),
        render_icon(48, detail_mode="small"),
        render_icon(32, detail_mode="small"),
        render_icon(24, detail_mode="small"),
        render_icon(16, detail_mode="small"),
    ]
    save_multisize_ico("textures/vectorpoint.ico", ico_images)

    # Render a clean inspection sheet showing dark & light backgrounds + taskbar sizes
    sheet = Image.new("RGBA", (1120, 620), (20, 24, 30, 255))
    # Right half light background for contrast check
    light = Image.new("RGBA", (560, 620), (232, 236, 242, 255))
    sheet.paste(light, (560, 0))
    # Big 440px previews on dark and light
    big = master.resize((440, 440), Image.Resampling.LANCZOS)
    sheet.alpha_composite(big, (60, 40))
    sheet.alpha_composite(big, (620, 40))
    # Taskbar/desktop small sizes row on both dark & light
    x_d, x_l = 60, 620
    for im in [ico_images[1], ico_images[2], ico_images[3], ico_images[4], ico_images[5], ico_images[6]]:
        y = 510 + (96 - im.height) // 2
        if im.width <= 96:
            sheet.alpha_composite(im, (x_d, y))
            sheet.alpha_composite(im, (x_l, y))
            x_d += im.width + 26
            x_l += im.width + 26
    preview_dir = r"C:\Users\Tim\.gemini\antigravity\brain\22ddd411-2565-4e2e-8d46-3f80ba652f4d\scratch"
    os.makedirs(preview_dir, exist_ok=True)
    sheet.convert("RGB").save(os.path.join(preview_dir, "icon_preview.png"))
    print("Generated textures/vectorpoint_icon.png and textures/vectorpoint.ico successfully.")


if __name__ == "__main__":
    main()
