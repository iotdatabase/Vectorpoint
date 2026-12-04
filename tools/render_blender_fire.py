"""
Headless Blender 5.2 Cycles Volumetric Fire Flipbook Generator for Vectorpoint.
Renders a 4x4 (16-frame) photorealistic, physically-based blackbody volumetric flame flipbook
(textures/fire_flipbook.png, 1536x1536 RGBA) with organic curling flame tongues, rich crimson-orange-gold
hydrocarbon fire gradation, swirling luminous core filaments, and silky-smooth alpha — zero clipped edges.
"""
import math
import os
import sys
import bpy

OUT_PATH = os.path.abspath(
    sys.argv[sys.argv.index("--") + 1]
    if "--" in sys.argv and len(sys.argv) > sys.argv.index("--") + 1
    else os.path.join("textures", "fire_flipbook.png")
)
TMP_DIR = os.path.join(os.path.dirname(OUT_PATH), "_blender_fire_tmp")
os.makedirs(TMP_DIR, exist_ok=True)
os.makedirs(os.path.dirname(OUT_PATH), exist_ok=True)

TILE = 384
GRID = 4
FRAMES = GRID * GRID

bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene
scene.render.engine = "CYCLES"

# Prefer RTX GPU (OptiX / CUDA); fall back gracefully to denoised CPU
use_gpu = False
try:
    prefs = bpy.context.preferences.addons["cycles"].preferences
    for backend in ("OPTIX", "CUDA"):
        try:
            prefs.compute_device_type = backend
            prefs.get_devices()
            devs = [d for d in prefs.devices if d.type == backend]
            if devs:
                for d in prefs.devices:
                    d.use = (d.type == backend)
                scene.cycles.device = "GPU"
                use_gpu = True
                print(f"[BlenderFire] Using Cycles GPU backend: {backend} ({devs[0].name})")
                break
        except Exception:
            pass
except Exception:
    pass

if not use_gpu:
    scene.cycles.device = "CPU"
    print("[BlenderFire] Using Cycles CPU backend")

scene.cycles.samples = 64 if use_gpu else 32
scene.cycles.use_adaptive_sampling = True
scene.cycles.adaptive_threshold = 0.015
scene.cycles.use_denoising = True
try:
    scene.cycles.denoiser = "OPENIMAGEDENOISE"
    scene.cycles.denoising_input_passes = "RGB_ALBEDO_NORMAL"
except Exception:
    pass
scene.cycles.volume_bounces = 2
scene.cycles.volume_step_rate = 0.22
scene.cycles.volume_max_steps = 384
scene.cycles.max_bounces = 3

scene.render.resolution_x = TILE
scene.render.resolution_y = TILE
scene.render.resolution_percentage = 100
scene.render.film_transparent = True
scene.render.image_settings.file_format = "PNG"
scene.render.image_settings.color_mode = "RGBA"
scene.render.image_settings.color_depth = "8"

# Filmic preserves deep fiery reds/oranges without AgX highlight desaturation while avoiding harsh clipping
vt_items = [i.identifier for i in scene.view_settings.bl_rna.properties["view_transform"].enum_items]
scene.view_settings.view_transform = "Filmic" if "Filmic" in vt_items else "Standard"
try:
    scene.view_settings.look = "Medium High Contrast"
except Exception:
    pass
scene.view_settings.exposure = -0.55

# Pure black transparent background
world = bpy.data.worlds.new("FireWorld")
scene.world = world
world.use_nodes = True
bg = world.node_tree.nodes.get("Background")
if bg:
    bg.inputs[0].default_value = (0.0, 0.0, 0.0, 1.0)
    bg.inputs[1].default_value = 0.0

# Orthographic front camera framing the whole volumetric flame with generous padding
cam_data = bpy.data.cameras.new("FireCam")
cam_data.type = "ORTHO"
cam_data.ortho_scale = 3.55
cam_obj = bpy.data.objects.new("FireCam", cam_data)
scene.collection.objects.link(cam_obj)
cam_obj.location = (0.0, -5.0, 0.08)
cam_obj.rotation_euler = (math.radians(90.0), 0.0, 0.0)
scene.camera = cam_obj

# Subtle warm under-glow illuminating upper wispy smoke pockets
light_data = bpy.data.lights.new("FireInnerGlow", type="POINT")
light_data.energy = 120.0
light_data.color = (1.0, 0.42, 0.10)
light_data.shadow_soft_size = 0.7
light_obj = bpy.data.objects.new("FireInnerGlow", light_data)
scene.collection.objects.link(light_obj)
light_obj.location = (0.0, -0.8, -0.7)

# Volumetric flame domain cube (2.6 x 2.6 x 3.3 m)
bpy.ops.mesh.primitive_cube_add(size=1.0, location=(0.0, 0.0, 0.0))
dom = bpy.context.active_object
dom.name = "FlameDomain"
dom.scale = (2.6, 2.6, 3.3)

mat = bpy.data.materials.new("RealisticVolumetricFire")
mat.use_nodes = True
nt = mat.node_tree
nt.nodes.clear()
links = nt.links


def add(node_type, loc=(0, 0)):
    n = nt.nodes.new(node_type)
    n.location = loc
    return n


out_node = add("ShaderNodeOutputMaterial", (1600, 0))
vol = add("ShaderNodeVolumePrincipled", (1300, 0))
links.new(vol.outputs["Volume"], out_node.inputs["Volume"])

# Normalized local coordinates x,y,z in [-1, 1]
tex_coord = add("ShaderNodeTexCoord", (-1400, 0))
map_norm = add("ShaderNodeMapping", (-1200, 0))
map_norm.inputs["Scale"].default_value = (2.0, 2.0, 2.0)
links.new(tex_coord.outputs["Object"], map_norm.inputs["Vector"])

sep = add("ShaderNodeSeparateXYZ", (-1000, 260))
links.new(map_norm.outputs["Vector"], sep.inputs["Vector"])

# Height h in [0, 1] from bottom (-1) to top (+1)
h_add = add("ShaderNodeMath", (-820, 340))
h_add.operation = "ADD"
h_add.inputs[1].default_value = 1.0
links.new(sep.outputs["Z"], h_add.inputs[0])

h_norm = add("ShaderNodeMath", (-660, 340))
h_norm.operation = "MULTIPLY"
h_norm.inputs[1].default_value = 0.5
h_norm.use_clamp = True
links.new(h_add.outputs["Value"], h_norm.inputs[0])

# Driven per frame to advect upward billowing fire
advect_val = add("ShaderNodeValue", (-1200, -300))
advect_val.name = "AdvectTime"
advect_val.outputs[0].default_value = 0.0

# Upward advection vector for large curling flames
adv_neg = add("ShaderNodeMath", (-1020, -300))
adv_neg.operation = "MULTIPLY"
adv_neg.inputs[1].default_value = -1.0
links.new(advect_val.outputs[0], adv_neg.inputs[0])

adv_comb = add("ShaderNodeCombineXYZ", (-860, -300))
links.new(adv_neg.outputs["Value"], adv_comb.inputs["Z"])

# Slightly compress Z in noise space so flames stretch vertically like rising hot gas!
stretch_p = add("ShaderNodeVectorMath", (-940, -140))
stretch_p.operation = "MULTIPLY"
stretch_p.inputs[1].default_value = (1.15, 1.15, 0.68)
links.new(map_norm.outputs["Vector"], stretch_p.inputs[0])

warp_in = add("ShaderNodeVectorMath", (-680, -220))
warp_in.operation = "ADD"
links.new(stretch_p.outputs["Vector"], warp_in.inputs[0])
links.new(adv_comb.outputs["Vector"], warp_in.inputs[1])

# Sweeping large-scale turbulent curl (gives organic wavy asymmetric licking tongues!)
noise_big = add("ShaderNodeTexNoise", (-480, -220))
noise_big.noise_dimensions = "4D"
noise_big.inputs["Scale"].default_value = 1.75
noise_big.inputs["Detail"].default_value = 3.8
noise_big.inputs["Roughness"].default_value = 0.48
noise_big.inputs["Distortion"].default_value = 1.85
links.new(warp_in.outputs["Vector"], noise_big.inputs["Vector"])
links.new(advect_val.outputs[0], noise_big.inputs["W"])

# Faster medium-scale silky flame filaments (NO grainy high-frequency stipple!)
adv_fast = add("ShaderNodeMath", (-700, -520))
adv_fast.operation = "MULTIPLY"
adv_fast.inputs[1].default_value = -1.55
links.new(advect_val.outputs[0], adv_fast.inputs[0])

adv_comb2 = add("ShaderNodeCombineXYZ", (-540, -520))
links.new(adv_fast.outputs["Value"], adv_comb2.inputs["Z"])

warp_in2 = add("ShaderNodeVectorMath", (-360, -480))
warp_in2.operation = "ADD"
links.new(stretch_p.outputs["Vector"], warp_in2.inputs[0])
links.new(adv_comb2.outputs["Vector"], warp_in2.inputs[1])

noise_mid = add("ShaderNodeTexNoise", (-180, -480))
noise_mid.noise_dimensions = "4D"
noise_mid.inputs["Scale"].default_value = 3.1
noise_mid.inputs["Detail"].default_value = 4.2
noise_mid.inputs["Roughness"].default_value = 0.46
noise_mid.inputs["Distortion"].default_value = 1.25
links.new(warp_in2.outputs["Vector"], noise_mid.inputs["Vector"])
links.new(advect_val.outputs[0], noise_mid.inputs["W"])

# Internal incandescent core veins (swirling ribbons of hotter gas INSIDE the flame body!)
noise_veins = add("ShaderNodeTexNoise", (-180, -760))
noise_veins.noise_dimensions = "4D"
noise_veins.inputs["Scale"].default_value = 2.65
noise_veins.inputs["Detail"].default_value = 3.5
noise_veins.inputs["Roughness"].default_value = 0.50
noise_veins.inputs["Distortion"].default_value = 2.2
links.new(warp_in2.outputs["Vector"], noise_veins.inputs["Vector"])
links.new(advect_val.outputs[0], noise_veins.inputs["W"])

# Center big noise to [-0.5, 0.5] and curl more strongly as flame rises
n_center = add("ShaderNodeVectorMath", (-260, -200))
n_center.operation = "SUBTRACT"
n_center.inputs[1].default_value = (0.5, 0.5, 0.5)
links.new(noise_big.outputs["Color"], n_center.inputs[0])

disp_amp = add("ShaderNodeMapRange", (-260, 120))
disp_amp.inputs["From Min"].default_value = 0.0
disp_amp.inputs["From Max"].default_value = 1.0
disp_amp.inputs["To Min"].default_value = 0.28
disp_amp.inputs["To Max"].default_value = 1.15
links.new(h_norm.outputs["Value"], disp_amp.inputs["Value"])

n_scaled = add("ShaderNodeVectorMath", (-60, -120))
n_scaled.operation = "SCALE"
links.new(n_center.outputs["Vector"], n_scaled.inputs[0])
links.new(disp_amp.outputs["Result"], n_scaled.inputs["Scale"])

warped_p = add("ShaderNodeVectorMath", (120, 40))
warped_p.operation = "ADD"
links.new(map_norm.outputs["Vector"], warped_p.inputs[0])
links.new(n_scaled.outputs["Vector"], warped_p.inputs[1])

w_sep = add("ShaderNodeSeparateXYZ", (280, 40))
links.new(warped_p.outputs["Vector"], w_sep.inputs["Vector"])

w_xy = add("ShaderNodeCombineXYZ", (420, 40))
links.new(w_sep.outputs["X"], w_xy.inputs["X"])
links.new(w_sep.outputs["Y"], w_xy.inputs["Y"])

radial_dist = add("ShaderNodeVectorMath", (560, 40))
radial_dist.operation = "LENGTH"
links.new(w_xy.outputs["Vector"], radial_dist.inputs[0])

# Broad roaring fire base tapering into slender curling tongues up top
rad_profile = add("ShaderNodeFloatCurve", (380, 340))
crv = rad_profile.mapping.curves[0]
crv.points[0].location = (0.00, 0.00)
crv.points[1].location = (1.00, 0.00)
crv.points.new(0.06, 0.45)
crv.points.new(0.18, 0.62)
crv.points.new(0.42, 0.46)
crv.points.new(0.68, 0.26)
crv.points.new(0.88, 0.06)
rad_profile.mapping.update()
links.new(h_norm.outputs["Value"], rad_profile.inputs["Value"])

# Safe soft boundary falloff so flame NEVER clips domain box borders
orig_xy = add("ShaderNodeCombineXYZ", (-500, 120))
links.new(sep.outputs["X"], orig_xy.inputs["X"])
links.new(sep.outputs["Y"], orig_xy.inputs["Y"])
orig_r = add("ShaderNodeVectorMath", (-340, 120))
orig_r.operation = "LENGTH"
links.new(orig_xy.outputs["Vector"], orig_r.inputs[0])

edge_mask_r = add("ShaderNodeMapRange", (-160, 220))
edge_mask_r.inputs["From Min"].default_value = 0.56
edge_mask_r.inputs["From Max"].default_value = 0.92
edge_mask_r.inputs["To Min"].default_value = 1.0
edge_mask_r.inputs["To Max"].default_value = 0.0
edge_mask_r.interpolation_type = "SMOOTHSTEP"
edge_mask_r.clamp = True
links.new(orig_r.outputs["Value"], edge_mask_r.inputs["Value"])

# Also smoothly fade bottom/top edge so base never looks cut flat
edge_mask_z = add("ShaderNodeFloatCurve", (-160, 420))
cz = edge_mask_z.mapping.curves[0]
cz.points[0].location = (0.00, 0.00)
cz.points[1].location = (1.00, 0.00)
cz.points.new(0.09, 1.00)
cz.points.new(0.86, 1.00)
edge_mask_z.mapping.update()
links.new(h_norm.outputs["Value"], edge_mask_z.inputs["Value"])

edge_mask = add("ShaderNodeMath", (40, 280))
edge_mask.operation = "MULTIPLY"
links.new(edge_mask_r.outputs["Result"], edge_mask.inputs[0])
links.new(edge_mask_z.outputs["Value"], edge_mask.inputs[1])

# Signed flame volume field with silky mid-scale flame tongues
raw_inside = add("ShaderNodeMath", (700, 180))
raw_inside.operation = "SUBTRACT"
links.new(rad_profile.outputs["Value"], raw_inside.inputs[0])
links.new(radial_dist.outputs["Value"], raw_inside.inputs[1])

mid_carve = add("ShaderNodeMapRange", (200, -480))
mid_carve.inputs["From Min"].default_value = 0.24
mid_carve.inputs["From Max"].default_value = 0.78
mid_carve.inputs["To Min"].default_value = -0.32
mid_carve.inputs["To Max"].default_value = 0.28
mid_carve.clamp = True
links.new(noise_mid.outputs["Fac"], mid_carve.inputs["Value"])

flame_field = add("ShaderNodeMath", (820, 120))
flame_field.operation = "ADD"
links.new(raw_inside.outputs["Value"], flame_field.inputs[0])
links.new(mid_carve.outputs["Result"], flame_field.inputs[1])

flame_masked = add("ShaderNodeMath", (920, 140))
flame_masked.operation = "MULTIPLY"
links.new(flame_field.outputs["Value"], flame_masked.inputs[0])
links.new(edge_mask.outputs["Value"], flame_masked.inputs[1])

# Smooth flame body factor [0, 1]
flame_body = add("ShaderNodeMapRange", (860, -60))
flame_body.inputs["From Min"].default_value = 0.02
flame_body.inputs["From Max"].default_value = 0.48
flame_body.inputs["To Min"].default_value = 0.0
flame_body.inputs["To Max"].default_value = 1.0
flame_body.interpolation_type = "SMOOTHSTEP"
flame_body.clamp = True
links.new(flame_masked.outputs["Value"], flame_body.inputs["Value"])

# Modulate heat with swirling turbulent veins so the core has rich layered fire ribbons (NOT a solid white blob!)
vein_factor = add("ShaderNodeMapRange", (420, -760))
vein_factor.inputs["From Min"].default_value = 0.30
vein_factor.inputs["From Max"].default_value = 0.76
vein_factor.inputs["To Min"].default_value = 0.35
vein_factor.inputs["To Max"].default_value = 1.15
vein_factor.clamp = True
links.new(noise_veins.outputs["Fac"], vein_factor.inputs["Value"])

# Heat cools naturally toward upper tips (h_norm -> 1)
height_cool = add("ShaderNodeMapRange", (420, -560))
height_cool.inputs["From Min"].default_value = 0.08
height_cool.inputs["From Max"].default_value = 0.85
height_cool.inputs["To Min"].default_value = 1.05
height_cool.inputs["To Max"].default_value = 0.42
height_cool.clamp = True
links.new(h_norm.outputs["Value"], height_cool.inputs["Value"])

heat_mul1 = add("ShaderNodeMath", (680, -620))
heat_mul1.operation = "MULTIPLY"
links.new(flame_body.outputs["Result"], heat_mul1.inputs[0])
links.new(vein_factor.outputs["Result"], heat_mul1.inputs[1])

heat = add("ShaderNodeMath", (840, -620))
heat.operation = "MULTIPLY"
heat.use_clamp = True
links.new(heat_mul1.outputs["Value"], heat.inputs[0])
links.new(height_cool.outputs["Result"], heat.inputs[1])

# Artistic + Physically-based Hydrocarbon Fire Color Ramp (deep smoky crimson -> rich fiery orange -> molten gold -> selective cream-white core veins!)
fire_ramp = add("ShaderNodeValToRGB", (1020, -480))
cr = fire_ramp.color_ramp
cr.interpolation = "B_SPLINE"
cr.elements[0].position = 0.00
cr.elements[0].color = (0.04, 0.002, 0.000, 1.0)
cr.elements[1].position = 0.96
cr.elements[1].color = (1.00, 0.94, 0.68, 1.0)
e1 = cr.elements.new(0.18)
e1.color = (0.48, 0.045, 0.003, 1.0)   # deep crimson-red outer flame wisps
e2 = cr.elements.new(0.42)
e2.color = (0.98, 0.20, 0.012, 1.0)    # rich vivid burnt-orange licking tongues
e3 = cr.elements.new(0.68)
e3.color = (1.00, 0.54, 0.055, 1.0)    # molten amber-gold mid flame
e4 = cr.elements.new(0.86)
e4.color = (1.00, 0.80, 0.26, 1.0)     # bright incandescent golden-yellow tendrils
links.new(heat.outputs["Value"], fire_ramp.inputs["Fac"])

# Emission strength: strong enough for rich volumetric self-glow, soft enough to preserve every flame filament!
emit_curve = add("ShaderNodeMath", (1020, -180))
emit_curve.operation = "POWER"
emit_curve.inputs[1].default_value = 1.45
links.new(heat.outputs["Value"], emit_curve.inputs[0])

emit_str = add("ShaderNodeMath", (1140, -180))
emit_str.operation = "MULTIPLY"
emit_str.inputs[1].default_value = 5.4
links.new(emit_curve.outputs["Value"], emit_str.inputs[0])

# Physical optical density (soot + dense burning plasma): thicker near base & outer envelope so flames look solid & 3D!
dens_base = add("ShaderNodeMath", (1040, 220))
dens_base.operation = "POWER"
dens_base.inputs[1].default_value = 0.85
links.new(flame_body.outputs["Result"], dens_base.inputs[0])

smoke_dens = add("ShaderNodeMath", (1160, 220))
smoke_dens.operation = "MULTIPLY"
smoke_dens.inputs[1].default_value = 2.65
links.new(dens_base.outputs["Value"], smoke_dens.inputs[0])

vol.inputs["Color"].default_value = (0.045, 0.025, 0.018, 1.0)
vol.inputs["Anisotropy"].default_value = 0.30
vol.inputs["Blackbody Intensity"].default_value = 0.0
links.new(smoke_dens.outputs["Value"], vol.inputs["Density"])
links.new(fire_ramp.outputs["Color"], vol.inputs["Emission Color"])
links.new(emit_str.outputs["Value"], vol.inputs["Emission Strength"])

dom.data.materials.append(mat)

# Render all 16 distinct turbulent frames
frame_paths = []
for f in range(FRAMES):
    advect_val.outputs[0].default_value = f * 0.42 + 0.35
    dom.rotation_euler = (0.0, 0.0, f * 0.41)
    fp = os.path.join(TMP_DIR, f"flame_{f:02d}.png")
    scene.render.filepath = fp
    bpy.ops.render.render(write_still=True)
    frame_paths.append(fp)
    print(f"[BlenderFire] Rendered frame {f + 1}/{FRAMES}")

# Stitch 16 tiles into a single 4x4 RGBA flipbook (row 0 at top for D3D11 UVs)
atlas_w = TILE * GRID
atlas_h = TILE * GRID
atlas = bpy.data.images.new("FireFlipbookAtlas", width=atlas_w, height=atlas_h, alpha=True)
buf = [0.0] * (atlas_w * atlas_h * 4)

for idx, fp in enumerate(frame_paths):
    img = bpy.data.images.load(fp)
    src = list(img.pixels)
    col = idx % GRID
    row_top = idx // GRID
    row_y0 = (GRID - 1 - row_top) * TILE
    col_x0 = col * TILE
    for y in range(TILE):
        src_off = y * TILE * 4
        dst_off = ((row_y0 + y) * atlas_w + col_x0) * 4
        buf[dst_off : dst_off + TILE * 4] = src[src_off : src_off + TILE * 4]
    bpy.data.images.remove(img)

# Smoothly refine alpha from rendered volume opacity + flame luminance (silky feathered zero-box edges!)
for i in range(0, len(buf), 4):
    r, g, b, a = buf[i], buf[i + 1], buf[i + 2], buf[i + 3]
    lum = max(r, g, b)
    # Softly remove microscopic denoiser haze far outside the flame while preserving lush glowing outer tongues
    t = max(0.0, min(1.0, (max(a, lum * 1.25) - 0.012) / 0.55))
    smooth_a = t * t * (3.0 - 2.0 * t)
    new_a = max(a * 0.92, smooth_a)
    if lum < 0.010 and a < 0.015:
        new_a = 0.0
        buf[i] = buf[i + 1] = buf[i + 2] = 0.0
    buf[i + 3] = min(1.0, new_a)

atlas.pixels.foreach_set(buf)
atlas.filepath_raw = OUT_PATH
atlas.file_format = "PNG"
atlas.save()
print(f"[BlenderFire] Saved {atlas_w}x{atlas_h} 4x4 volumetric fire flipbook to: {OUT_PATH}")

for fp in frame_paths:
    try:
        os.remove(fp)
    except OSError:
        pass
try:
    os.rmdir(TMP_DIR)
except OSError:
    pass
