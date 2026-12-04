#!/usr/bin/env python3
"""
Vectorpoint Comic-Book Indoor Shopping Mall Builder (Blender 5.2)
Creates a high-detail, clean-lines comic-book / cel-shaded small indoor shopping mall
inspired by Shopify BFCM Skate's bright sunlit modernist aesthetic:
  - models/maps/comic_mall/source/comic_mall.blend   (editable Blender 5.2 scene with cel shaders + ink outlines)
  - models/maps/comic_mall/game/comic_mall.gltf+.bin (optimized Vectorpoint toon-shaded glTF 2.0 + tex/*.png)
  - levels/vp_comic_mall.lvl                         (playable multi-level Vectorpoint map with exact collision)

Usage:
  1) Direct Python launcher (auto-invokes Blender 5.2):
       python tools/build_comic_mall.py [--renders-dir <dir>]
  2) Inside Blender:
       blender --background --python tools/build_comic_mall.py -- [--renders-dir <dir>]
"""

import json
import math
import os
import shutil
import subprocess
import sys

# ---------------------------------------------------------------------------
# Bootstrap: If launched with system Python (outside Blender), build textures
# and invoke Blender 5.2 cleanly.
# ---------------------------------------------------------------------------

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MAP_KEY = "comic_mall"
LEVEL_NAME = "vp_comic_mall"
SOURCE_DIR = os.path.join(REPO_ROOT, "models", "maps", MAP_KEY, "source")
GAME_DIR = os.path.join(REPO_ROOT, "models", "maps", MAP_KEY, "game")
TEX_DIR = os.path.join(GAME_DIR, "tex")
BLEND_PATH = os.path.join(SOURCE_DIR, f"{MAP_KEY}.blend")
GLTF_PATH = os.path.join(GAME_DIR, f"{MAP_KEY}.gltf")
LVL_PATH = os.path.join(REPO_ROOT, "levels", f"{LEVEL_NAME}.lvl")


def find_blender():
    candidates = [
        r"C:\Program Files\Blender Foundation\Blender 5.2\blender.exe",
        r"C:\Program Files\Blender Foundation\Blender 5.1\blender.exe",
        r"C:\Program Files\Blender Foundation\Blender 5.0\blender.exe",
        r"C:\Program Files\Blender Foundation\Blender 4.4\blender.exe",
        r"C:\Program Files\Blender Foundation\Blender 4.3\blender.exe",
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
# 1. Crisp Clean-Lines Comic-Book Texture Generator (PIL + NumPy)
#    Runs in system Python before launching Blender (since PIL is installed in
#    system Python and guaranteed available).
# ---------------------------------------------------------------------------

def generate_comic_textures():
    from PIL import Image, ImageDraw, ImageFont

    os.makedirs(TEX_DIR, exist_ok=True)
    INK = (22, 25, 36, 255)
    INK_RGB = (22, 25, 36)
    INK_SOFT = (54, 60, 77)

    def load_font(size, bold=True):
        fonts = (
            [r"C:\Windows\Fonts\bahnschrift.ttf", r"C:\Windows\Fonts\impact.ttf",
             r"C:\Windows\Fonts\ariblk.ttf", r"C:\Windows\Fonts\arialbd.ttf",
             r"C:\Windows\Fonts\segoeuib.ttf"]
            if bold else
            [r"C:\Windows\Fonts\bahnschrift.ttf", r"C:\Windows\Fonts\segoeui.ttf",
             r"C:\Windows\Fonts\arial.ttf"]
        )
        for fp in fonts:
            if os.path.isfile(fp):
                try:
                    return ImageFont.truetype(fp, size)
                except Exception:
                    pass
        return ImageFont.load_default()

    def save_tex(im, name):
        path = os.path.join(TEX_DIR, name)
        im.save(path, optimize=True)
        return path

    # 1) Atrium sandstone-peach plaza terrazzo tiles (calm matte tan matching step_8.png!)
    im = Image.new("RGB", (1024, 1024), (196, 168, 142))
    dr = ImageDraw.Draw(im)
    tiles = 4
    step = 1024 // tiles
    pal = [(198, 170, 144), (191, 163, 137), (202, 174, 149), (194, 166, 140)]
    for ty in range(tiles):
        for tx in range(tiles):
            x0, y0 = tx * step, ty * step
            c = pal[(tx * 3 + ty * 5) % len(pal)]
            dr.rectangle([x0, y0, x0 + step, y0 + step], fill=c)
            for k in range(5):
                fx = x0 + ((tx * 73 + ty * 41 + k * 53) % (step - 36)) + 18
                fy = y0 + ((tx * 29 + ty * 83 + k * 67) % (step - 36)) + 18
                dr.ellipse([fx, fy, fx + 5, fy + 5], fill=(176, 148, 124))
            dr.rectangle([x0, y0, x0 + step - 1, y0 + step - 1], outline=(82, 86, 100), width=4)
    save_tex(im, "tex_floor_atrium.png")

    # 2) Cool matte architectural slate-gray walkway / mezzanine tiles (matches step_8.png & final_step_10.png!)
    im = Image.new("RGB", (1024, 1024), (144, 149, 158))
    dr = ImageDraw.Draw(im)
    pal_s = [(147, 152, 161), (140, 145, 155), (150, 155, 164), (142, 147, 156)]
    for ty in range(tiles):
        for tx in range(tiles):
            x0, y0 = tx * step, ty * step
            c = pal_s[(tx * 5 + ty * 3) % len(pal_s)]
            dr.rectangle([x0, y0, x0 + step, y0 + step], fill=c)
            for k in range(4):
                fx = x0 + ((tx * 61 + ty * 37 + k * 47) % (step - 36)) + 18
                fy = y0 + ((tx * 43 + ty * 71 + k * 59) % (step - 36)) + 18
                dr.ellipse([fx, fy, fx + 5, fy + 5], fill=(126, 131, 142))
            dr.rectangle([x0, y0, x0 + step - 1, y0 + step - 1], outline=(64, 70, 84), width=4)
    save_tex(im, "tex_floor_slate.png")

    # 3) Rich warm medium-dark walnut-cedar diagonal wood planks (matches final_step_10.png!)
    im = Image.new("RGB", (1024, 1024), (142, 92, 56))
    dr = ImageDraw.Draw(im)
    plank_w = 86
    wood_cols = [(146, 95, 58), (137, 88, 53), (152, 100, 62), (132, 84, 50)]
    for i in range(-16, 28):
        x0 = i * plank_w
        c = wood_cols[i % len(wood_cols)]
        poly = [(x0, 0), (x0 + plank_w, 0), (x0 + plank_w + 1024, 1024), (x0 + 1024, 1024)]
        dr.polygon(poly, fill=c)
        dr.line([(x0, 0), (x0 + 1024, 1024)], fill=(58, 36, 22), width=5)
        for j in range(3):
            t = ((i * 37 + j * 131) % 880) + 70
            px = x0 + t
            py = t
            dr.line([(px, py), (px + plank_w, py)], fill=(58, 36, 22), width=4)
    save_tex(im, "tex_wood_diag.png")

    # 4) Horizontal warm cedar wood-slat soffit ceiling (matches final_step_10.png!)
    im = Image.new("RGB", (1024, 1024), (112, 73, 46))
    dr = ImageDraw.Draw(im)
    slat = 48
    slat_cols = [(116, 76, 48), (108, 70, 44), (121, 80, 52), (110, 72, 46)]
    for y in range(0, 1024, slat):
        dr.rectangle([0, y, 1024, y + slat], fill=slat_cols[(y // slat) % len(slat_cols)])
        dr.line([(0, y), (1024, y)], fill=(46, 28, 18), width=5)
    save_tex(im, "tex_wood_soffit.png")

    # 5) Matte warm putty-cream plaster architectural panels (matches step_4.png & step_8.png!)
    im = Image.new("RGB", (1024, 1024), (210, 204, 193))
    dr = ImageDraw.Draw(im)
    for x in (0, 512):
        dr.line([(x, 0), (x, 1024)], fill=(138, 136, 142), width=4)
    dr.line([(0, 512), (1024, 512)], fill=(154, 152, 158), width=3)
    dr.rectangle([0, 984, 1024, 1024], fill=(188, 182, 174))
    dr.line([(0, 984), (1024, 984)], fill=INK_SOFT, width=5)
    save_tex(im, "tex_plaster_cream.png")

    # 6) Muted coastal seafoam-mint & warm putty vertical balcony fascia stripes (matches step_4.png!)
    im = Image.new("RGB", (1024, 512), (210, 206, 198))
    dr = ImageDraw.Draw(im)
    n_stripes = 16
    sw = 1024 // n_stripes
    for i in range(n_stripes):
        col = (98, 172, 162) if i % 2 == 0 else (210, 206, 198)
        dr.rectangle([i * sw, 0, (i + 1) * sw, 512], fill=col)
        dr.line([(i * sw, 0), (i * sw, 512)], fill=INK_RGB, width=5)
    dr.rectangle([0, 0, 1023, 26], fill=INK_RGB)
    dr.rectangle([0, 486, 1023, 511], fill=INK_RGB)
    save_tex(im, "tex_fascia_mint.png")

    # 7) Rich Matte Cerulean-Cobalt Comic Storefront Glass with Soft Diagonal Gloss Streaks (matches step_8.png!)
    im = Image.new("RGB", (1024, 1024), (48, 112, 194))
    dr = ImageDraw.Draw(im)
    dr.rectangle([0, 0, 1024, 340], fill=(58, 124, 204))
    dr.rectangle([0, 340, 1024, 720], fill=(46, 108, 188))
    dr.rectangle([0, 720, 1024, 1024], fill=(38, 94, 172))
    streaks = [
        (80, 110, (98, 164, 224)),
        (220, 44, (164, 208, 238)),
        (510, 135, (98, 164, 224)),
        (675, 48, (164, 208, 238)),
        (890, 82, (98, 164, 224)),
    ]
    for sx, w, col in streaks:
        dr.polygon([(sx, 0), (sx + w, 0), (sx + w - 420, 1024), (sx - 420, 1024)], fill=col)
        dr.polygon([(sx + 1024, 0), (sx + 1024 + w, 0), (sx + 1024 + w - 420, 1024), (sx + 1024 - 420, 1024)], fill=col)
    for mx in (0, 341, 682, 1023):
        dr.rectangle([mx - 14, 0, mx + 14, 1024], fill=INK_RGB)
    dr.rectangle([0, 0, 1024, 24], fill=INK_RGB)
    dr.rectangle([0, 996, 1024, 1024], fill=INK_RGB)
    dr.rectangle([0, 760, 1024, 778], fill=INK_RGB)
    save_tex(im, "tex_glass_storefront.png")

    # 8) Calm Translucent Sky-Blue Barrel-Vault Skylight Glass (RGBA)
    im = Image.new("RGBA", (1024, 1024), (72, 148, 206, 76))
    dr = ImageDraw.Draw(im)
    for sx, w, alpha in [(140, 120, 120), (300, 45, 165), (640, 110, 120), (790, 40, 160)]:
        dr.polygon([(sx, 0), (sx + w, 0), (sx + w - 380, 1024), (sx - 380, 1024)], fill=(176, 214, 238, alpha))
    for mx in (0, 256, 512, 768, 1023):
        dr.rectangle([mx - 10, 0, mx + 10, 1024], fill=INK)
    for my in (0, 512, 1023):
        dr.rectangle([0, my - 10, 1024, my + 10], fill=INK)
    save_tex(im, "tex_glass_skylight.png")

    # 9) Translucent Blue Balcony Balustrade Glass (RGBA)
    im = Image.new("RGBA", (512, 512), (68, 138, 198, 92))
    dr = ImageDraw.Draw(im)
    dr.polygon([(90, 0), (175, 0), (45, 512), (-40, 512)], fill=(168, 208, 236, 145))
    dr.polygon([(205, 0), (242, 0), (112, 512), (75, 512)], fill=(196, 224, 242, 170))
    dr.rectangle([0, 0, 511, 511], outline=INK, width=14)
    save_tex(im, "tex_glass_railing.png")

    # 10) Matte Coral-Terracotta & Slate-Cobalt Checkered Ramp (matches step_4.png!)
    im = Image.new("RGB", (1024, 1024), (194, 92, 82))
    dr = ImageDraw.Draw(im)
    cn = 8
    cs = 1024 // cn
    for cy in range(cn):
        for cx in range(cn):
            col = (194, 92, 82) if (cx + cy) % 2 == 0 else (64, 102, 182)
            dr.rectangle([cx * cs, cy * cs, (cx + 1) * cs, (cy + 1) * cs], fill=col)
            dr.rectangle([cx * cs, cy * cs, (cx + 1) * cs - 1, (cy + 1) * cs - 1], outline=INK_RGB, width=5)
    save_tex(im, "tex_checker_ramp.png")

    # 11) Iconic Striped Typographic Monument Globe (muted cobalt & warm paper!)
    im = Image.new("RGB", (1024, 512), (56, 104, 186))
    dr = ImageDraw.Draw(im)
    bands = [
        (55, 125, (28, 32, 44), (216, 212, 204), "VECTORPOINT  *  PLAZA  *  LIVE  *  "),
        (195, 275, (216, 212, 204), (28, 32, 44), "SHOP  *  SKATE  *  ARCADE  *  PLAY  *  "),
        (335, 415, (112, 68, 178), (216, 212, 204), "LEVEL 1  *  ATRIUM  *  COMIC MALL  *  "),
    ]
    f_globe = load_font(54, bold=True)
    for y0, y1, bg, fg, txt in bands:
        dr.rectangle([0, y0, 1024, y1], fill=bg)
        dr.line([(0, y0), (1024, y0)], fill=INK_RGB, width=7)
        dr.line([(0, y1), (1024, y1)], fill=INK_RGB, width=7)
        dr.text((18, y0 + 10), txt, fill=fg, font=f_globe)
    save_tex(im, "tex_globe_bands.png")

    # 12) Hero Mall Billboard ("WATCH THE WORLD / SHOP LIVE" matte paper + purple-black frame - step_4.png!)
    im = Image.new("RGB", (1024, 512), (126, 76, 192))
    dr = ImageDraw.Draw(im)
    for i in range(-12, 40):
        x = i * 44
        dr.polygon([(x, 0), (x + 22, 0), (x - 490, 512), (x - 512, 512)], fill=INK_RGB)
    dr.rectangle([0, 0, 1023, 511], outline=INK_RGB, width=12)
    dr.rectangle([42, 42, 982, 470], fill=(216, 211, 202), outline=INK_RGB, width=10)
    f_big = load_font(96, bold=True)
    f_sub = load_font(44, bold=True)
    dr.text((76, 92), "WATCH THE WORLD", fill=INK_RGB, font=f_big)
    dr.text((76, 212), "SHOP LIVE", fill=(104, 60, 174), font=f_big)
    dr.rounded_rectangle([76, 355, 490, 424], radius=16, fill=(196, 88, 78), outline=INK_RGB, width=6)
    dr.text((104, 365), "VECTORPOINT PLAZA", fill=(224, 220, 212), font=f_sub)
    save_tex(im, "tex_billboard_main.png")

    # 13) Live Atrium Ticker Display (matte paper + cobalt/ochre trim - step_8.png!)
    im = Image.new("RGB", (1024, 256), (216, 212, 203))
    dr = ImageDraw.Draw(im)
    dr.rectangle([0, 0, 1023, 255], outline=(62, 118, 198), width=26)
    dr.rectangle([18, 18, 1005, 237], outline=(206, 166, 62), width=10)
    dr.rectangle([28, 28, 995, 227], outline=INK_RGB, width=6)
    f_t1 = load_font(78, bold=True)
    f_t2 = load_font(34, bold=True)
    dr.text((70, 46), "VECTORPOINT PLAZA", fill=(54, 102, 186), font=f_t1)
    dr.text((74, 150), "KICK LAB   \xB7   DECK & RAIL   \xB7   BREW & BAO   \xB7   PIXEL ARCADE", fill=INK_RGB, font=f_t2)
    save_tex(im, "tex_billboard_ticker.png")

    # 14) Boutique Storefront Marquee Signs (rich matte comic inks!)
    def make_shop_sign(filename, title, subtitle, bg, accent, fg):
        s_im = Image.new("RGB", (1024, 256), bg)
        sd = ImageDraw.Draw(s_im)
        sd.polygon([(780, 0), (1024, 0), (1024, 256), (700, 256)], fill=accent)
        sd.line([(780, 0), (700, 256)], fill=INK_RGB, width=10)
        sd.rectangle([0, 0, 1023, 255], outline=INK_RGB, width=16)
        ft = load_font(96, bold=True)
        fs = load_font(36, bold=True)
        sd.text((54, 40), title, fill=INK_RGB, font=ft)
        sd.text((46, 32), title, fill=fg, font=ft)
        sd.text((50, 166), subtitle, fill=fg, font=fs)
        sd.ellipse([835, 52, 975, 192], fill=(216, 212, 204), outline=INK_RGB, width=9)
        sd.polygon([(912, 74), (878, 128), (906, 128), (892, 172), (936, 114), (906, 114)], fill=bg, outline=INK_RGB)
        save_tex(s_im, filename)

    make_shop_sign("tex_sign_kicklab.png", "KICK LAB", "SNEAKERS & STREETWEAR", (194, 88, 78), (206, 166, 62), (226, 222, 214))
    make_shop_sign("tex_sign_deckrail.png", "DECK & RAIL", "SKATE  \xB7  BOARDS  \xB7  GEAR", (56, 108, 188), (88, 166, 156), (226, 222, 214))
    make_shop_sign("tex_sign_brewbao.png", "BREW & BAO", "ESPRESSO  \xB7  MATCHA  \xB7  SNACKS", (84, 162, 150), (206, 166, 62), (24, 28, 38))
    make_shop_sign("tex_sign_arcade.png", "PIXEL ARCADE", "RETRO GAMES  \xB7  HIGH SCORES", (110, 66, 178), (194, 88, 78), (226, 208, 126))
    make_shop_sign("tex_sign_botanica.png", "BOTANICA", "PLANTS  \xB7  COFFEE  \xB7  LOUNGE", (96, 152, 68), (212, 208, 198), (24, 28, 38))
    make_shop_sign("tex_sign_upper1.png", "STUDIO 88", "DESIGN  \xB7  APPAREL  \xB7  VINYL", (204, 164, 62), (56, 108, 188), (24, 28, 38))
    make_shop_sign("tex_sign_upper2.png", "HYPER TECH", "AUDIO  \xB7  GADGETS  \xB7  DRONES", (64, 146, 138), (110, 66, 178), (226, 222, 214))

    # 15) Matte Dusty Coral-Red A-Frame Sandwich Board (exact match for final_step_10.png!)
    im = Image.new("RGB", (512, 640), (194, 92, 82))
    dr = ImageDraw.Draw(im)
    dr.rectangle([0, 0, 511, 639], outline=INK_RGB, width=26)
    dr.rounded_rectangle([146, 210, 366, 468], radius=22, fill=(224, 220, 212), outline=INK_RGB, width=10)
    dr.arc([196, 134, 316, 270], start=180, end=360, fill=(224, 220, 212), width=18)
    dr.arc([196, 134, 316, 270], start=180, end=360, fill=INK_RGB, width=5)
    f_af = load_font(120, bold=True)
    dr.text((218, 272), "V", fill=(194, 92, 82), font=f_af)
    f_af2 = load_font(44, bold=True)
    dr.text((132, 518), "OPEN NOW!", fill=(226, 222, 214), font=f_af2)
    save_tex(im, "tex_aframe_shop.png")

    # 16) Vertical Hanging Atrium Fabric Banners (matte tones!)
    def make_banner(filename, c1, c2, c3):
        b_im = Image.new("RGB", (256, 1024), c1)
        bd = ImageDraw.Draw(b_im)
        for y in range(-256, 1280, 96):
            bd.polygon([(0, y), (256, y + 128), (256, y + 176), (0, y + 48)], fill=c2)
            bd.line([(0, y), (256, y + 128)], fill=INK_RGB, width=6)
        bd.rectangle([0, 0, 255, 1023], outline=INK_RGB, width=14)
        bd.ellipse([48, 390, 208, 550], fill=c3, outline=INK_RGB, width=10)
        fb = load_font(86, bold=True)
        bd.text((92, 418), "VP", fill=INK_RGB, font=fb)
        save_tex(b_im, filename)

    make_banner("tex_banner_1.png", (194, 88, 78), (58, 138, 86), (216, 212, 204))
    make_banner("tex_banner_2.png", (110, 66, 178), (204, 164, 62), (88, 166, 156))

    # 17) Retro Comic Arcade Cabinet Front Graphic (rich matte comic palette!)
    im = Image.new("RGB", (512, 1024), (102, 62, 172))
    dr = ImageDraw.Draw(im)
    dr.rectangle([0, 0, 511, 1023], outline=INK_RGB, width=16)
    dr.rectangle([28, 28, 484, 152], fill=(204, 164, 62), outline=INK_RGB, width=10)
    dr.text((58, 54), "TURBO SK8", fill=INK_RGB, font=load_font(72, bold=True))
    dr.rectangle([42, 194, 470, 540], fill=(28, 36, 68), outline=INK_RGB, width=12)
    dr.rectangle([62, 214, 450, 520], fill=(56, 146, 196))
    dr.rectangle([62, 390, 450, 520], fill=(194, 88, 78))
    for gx in range(82, 450, 46):
        dr.line([(gx, 390), (gx, 520)], fill=INK_RGB, width=4)
    dr.ellipse([290, 238, 386, 334], fill=(214, 184, 72), outline=INK_RGB, width=6)
    dr.text((92, 260), "SCORE 9990", fill=(224, 224, 220), font=load_font(44, bold=True))
    dr.rectangle([34, 570, 478, 680], fill=(44, 50, 68), outline=INK_RGB, width=10)
    dr.ellipse([94, 594, 154, 654], fill=(194, 88, 78), outline=INK_RGB, width=6)
    for bx, col in [(250, (204, 164, 62)), (318, (84, 162, 150)), (386, (194, 88, 78))]:
        dr.ellipse([bx, 602, bx + 48, 650], fill=col, outline=INK_RGB, width=5)
    dr.rectangle([136, 740, 376, 940], fill=(38, 42, 56), outline=INK_RGB, width=10)
    dr.rectangle([180, 780, 240, 860], fill=(194, 88, 78), outline=INK_RGB, width=5)
    dr.rectangle([272, 780, 332, 860], fill=(194, 88, 78), outline=INK_RGB, width=5)
    save_tex(im, "tex_arcade_front.png")

    # 18) Comic Café Menu Board (BREW & BAO)
    im = Image.new("RGB", (1024, 512), (34, 39, 52))
    dr = ImageDraw.Draw(im)
    dr.rectangle([0, 0, 1023, 511], outline=(146, 95, 58), width=26)
    dr.rectangle([22, 22, 1001, 489], outline=INK_RGB, width=8)
    dr.text((64, 48), "BREW & BAO MENU", fill=(208, 170, 68), font=load_font(68, bold=True))
    dr.line([(60, 136), (964, 136)], fill=(86, 164, 152), width=8)
    f_m = load_font(42, bold=True)
    items_l = [("ICED MATCHA", "$5"), ("COLD BREW", "$4"), ("YUZU SODA", "$4"), ("CHAI LATTE", "$5")]
    items_r = [("PORK BAO", "$7"), ("CRISPY TOFU", "$6"), ("RAMEN BOWL", "$12"), ("MOCHI BOX", "$6")]
    for idx, (nm, pr) in enumerate(items_l):
        yy = 170 + idx * 72
        dr.text((68, yy), nm, fill=(216, 212, 204), font=f_m)
        dr.text((400, yy), pr, fill=(88, 166, 154), font=f_m)
    for idx, (nm, pr) in enumerate(items_r):
        yy = 170 + idx * 72
        dr.text((540, yy), nm, fill=(216, 212, 204), font=f_m)
        dr.text((870, yy), pr, fill=(196, 92, 82), font=f_m)
    save_tex(im, "tex_cafe_menu.png")

    print(f"[comic_mall] Generated 18 crisp comic textures in {TEX_DIR}", flush=True)


# ---------------------------------------------------------------------------
# 2. Blender 5.2 Comic Shopping Mall Geometry, Materials, Outlines & Export
# ---------------------------------------------------------------------------

def run_in_blender(renders_dir=None):
    import bpy
    import bmesh
    from mathutils import Matrix, Vector

    os.makedirs(SOURCE_DIR, exist_ok=True)
    os.makedirs(GAME_DIR, exist_ok=True)

    # Start from a completely clean Blender scene
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    scene.render.engine = "BLENDER_EEVEE"
    scene.view_settings.view_transform = "Standard"
    scene.view_settings.look = "None"
    scene.view_settings.exposure = 0.0

    # Organize clean Blender collections for easy editing in comic_mall.blend
    def make_col(name):
        c = bpy.data.collections.new(name)
        scene.collection.children.link(c)
        return c

    col_arch = make_col("01_Architecture")
    col_sky = make_col("02_Skylight")
    col_mezz = make_col("03_Mezzanine_Stairs")
    col_shops = make_col("04_Boutique_Shops")
    col_atrium = make_col("05_Atrium_Centerpiece")
    col_foliage = make_col("06_Foliage")
    col_signs = make_col("07_Signage_Banners")
    col_ink = make_col("08_Comic_Ink_Outlines")
    col_lights = make_col("09_Lights_Cameras")

    # Coordinate conversion: Vectorpoint (vx, vy_up, vz) -> Blender (bx=vx, by=-vz, bz=vy_up)
    # When Blender exports glTF with export_yup=True: (bx, bz, -by) == (vx, vy_up, vz) EXACTLY!
    def vp(x, y, z):
        return Vector((float(x), -float(z), float(y)))

    # Collision brush collector (written straight into levels/vp_comic_mall.lvl!)
    # Tuples: (type, kind, mat, x0, y0, z0, x1, y1, z1, dir_str)
    col_brushes = []

    def add_col_box(kind, mat, x0, y0, z0, x1, y1, z1):
        ax0, ax1 = min(x0, x1), max(x0, x1)
        ay0, ay1 = min(y0, y1), max(y0, y1)
        az0, az1 = min(z0, z1), max(z0, z1)
        if ax1 - ax0 > 0.05 and ay1 - ay0 > 0.05 and az1 - az0 > 0.05:
            col_brushes.append(("box", kind, mat, ax0, ay0, az0, ax1, ay1, az1, "+z"))

    def add_col_ramp(mat, x0, y0, z0, x1, y1, z1, rise_dir):
        col_brushes.append(("ramp", "platform", mat, min(x0, x1), min(y0, y1), min(z0, z1),
                            max(x0, x1), max(y0, y1), max(z0, z1), rise_dir))

    # -----------------------------------------------------------------------
    # Material Library: Dual-wired Blender 5.2 Comic Cel Shader + glTF PBR!
    # -----------------------------------------------------------------------
    mat_registry = []  # list of (mat, out_node, cel_socket, pbr_socket)
    loaded_images = {}

    def get_image(tex_name):
        if tex_name in loaded_images:
            return loaded_images[tex_name]
        p = os.path.join(TEX_DIR, tex_name)
        im = bpy.data.images.load(p, check_existing=True)
        loaded_images[tex_name] = im
        return im

    def srgb_to_lin(c):
        return tuple(pow(max(0.0, min(1.0, v)), 2.2) for v in c[:3])

    def make_mat(name, color=(0.95, 0.93, 0.88), tex=None, alpha_mode="OPAQUE",
                 emissive=0.0, is_ink=False, roughness=0.82, metallic=0.0):
        m = bpy.data.materials.new(name=name)
        m.use_nodes = True
        nt = m.node_tree
        nt.nodes.clear()

        out = nt.nodes.new("ShaderNodeOutputMaterial")
        out.location = (700, 0)

        pbr = nt.nodes.new("ShaderNodeBsdfPrincipled")
        pbr.location = (220, -220)
        pbr.inputs["Roughness"].default_value = roughness
        pbr.inputs["Metallic"].default_value = metallic

        lin_col = srgb_to_lin(color)
        base_sock = None
        alpha_sock = None
        if tex:
            img_node = nt.nodes.new("ShaderNodeTexImage")
            img_node.image = get_image(tex)
            img_node.location = (-520, 60)
            base_sock = img_node.outputs["Color"]
            nt.links.new(base_sock, pbr.inputs["Base Color"])
            if alpha_mode in ("BLEND", "MASK"):
                alpha_sock = img_node.outputs["Alpha"]
                nt.links.new(alpha_sock, pbr.inputs["Alpha"])
        else:
            pbr.inputs["Base Color"].default_value = (*lin_col, 1.0)

        if emissive > 0.0:
            if "Emission Strength" in pbr.inputs:
                pbr.inputs["Emission Strength"].default_value = emissive
            if "Emission Color" in pbr.inputs:
                if base_sock:
                    nt.links.new(base_sock, pbr.inputs["Emission Color"])
                else:
                    pbr.inputs["Emission Color"].default_value = (*lin_col, 1.0)

        # Build genuine Blender 5.2 2-Tone Comic Cel-Shader preview branch (periwinkle shadows!)
        if is_ink:
            cel = nt.nodes.new("ShaderNodeEmission")
            cel.location = (360, 180)
            cel.inputs["Color"].default_value = (0.008, 0.010, 0.018, 1.0)
            cel.inputs["Strength"].default_value = 1.0
            cel_sock = cel.outputs["Emission"]
        elif alpha_mode == "BLEND" and alpha_sock is not None:
            em = nt.nodes.new("ShaderNodeEmission")
            em.location = (180, 180)
            nt.links.new(base_sock, em.inputs["Color"])
            em.inputs["Strength"].default_value = 1.05
            tr = nt.nodes.new("ShaderNodeBsdfTransparent")
            tr.location = (180, 320)
            mx = nt.nodes.new("ShaderNodeMixShader")
            mx.location = (440, 220)
            nt.links.new(alpha_sock, mx.inputs["Fac"])
            nt.links.new(tr.outputs["BSDF"], mx.inputs[1])
            nt.links.new(em.outputs["Emission"], mx.inputs[2])
            cel_sock = mx.outputs["Shader"]
        else:
            diff = nt.nodes.new("ShaderNodeBsdfDiffuse")
            diff.location = (-220, 280)
            diff.inputs["Color"].default_value = (1.0, 1.0, 1.0, 1.0)
            s2r = nt.nodes.new("ShaderNodeShaderToRGB")
            s2r.location = (-40, 280)
            nt.links.new(diff.outputs["BSDF"], s2r.inputs["Shader"])

            ramp = nt.nodes.new("ShaderNodeValToRGB")
            ramp.location = (130, 280)
            ramp.color_ramp.interpolation = "CONSTANT"
            ramp.color_ramp.elements[0].position = 0.0
            ramp.color_ramp.elements[0].color = (0.46, 0.51, 0.74, 1.0)  # Cool dusty periwinkle comic shadow!
            ramp.color_ramp.elements[1].position = 0.36
            ramp.color_ramp.elements[1].color = (0.94, 0.92, 0.88, 1.0)  # Calm matte afternoon sunlight!
            nt.links.new(s2r.outputs["Color"], ramp.inputs["Fac"])

            mul = nt.nodes.new("ShaderNodeMix")
            mul.data_type = "RGBA"
            mul.blend_type = "MULTIPLY"
            mul.inputs["Factor"].default_value = 1.0
            mul.location = (370, 200)
            if base_sock:
                nt.links.new(base_sock, mul.inputs["A"])
            else:
                mul.inputs["A"].default_value = (*lin_col, 1.0)
            nt.links.new(ramp.outputs["Color"], mul.inputs["B"])

            em = nt.nodes.new("ShaderNodeEmission")
            em.location = (520, 200)
            nt.links.new(mul.outputs["Result"], em.inputs["Color"])
            em.inputs["Strength"].default_value = 1.0 + emissive * 0.25
            cel_sock = em.outputs["Emission"]

        nt.links.new(cel_sock, out.inputs["Surface"])

        # Configure Blender 5.2 alpha / backface culling
        if alpha_mode == "BLEND":
            if hasattr(m, "blend_method"):
                m.blend_method = "BLEND"
            if hasattr(m, "surface_render_method"):
                m.surface_render_method = "BLENDED"
        elif alpha_mode == "MASK":
            if hasattr(m, "blend_method"):
                m.blend_method = "CLIP"
        if is_ink:
            m.use_backface_culling = True

        mat_registry.append((m, out, cel_sock, pbr.outputs["BSDF"]))
        return m

    # Palette Materials (calm matte Shopify BFCM Skate tones — zero neon blowout!)
    M_INK = make_mat("Comic_Ink_Outline", (0.04, 0.05, 0.08), is_ink=True, roughness=1.0)
    M_TRIM = make_mat("Comic_Ink_Trim", (0.08, 0.09, 0.13), roughness=0.95)
    M_FLOOR_ATRIUM = make_mat("Floor_Atrium_Tile", tex="tex_floor_atrium.png")
    M_FLOOR_SLATE = make_mat("Floor_Slate_Tile", tex="tex_floor_slate.png")
    M_WOOD_DIAG = make_mat("Wood_Boutique_Deck", tex="tex_wood_diag.png")
    M_WOOD_SOFFIT = make_mat("Wood_Shop_Soffit", tex="tex_wood_soffit.png")
    M_PLASTER = make_mat("Wall_Cream_Plaster", tex="tex_plaster_cream.png")
    M_CREAM = make_mat("Cream_Solid", (0.83, 0.81, 0.77))
    M_LAVENDER_WALL = make_mat("Wall_Shop_Lavender", (0.68, 0.70, 0.82))
    M_MINT_FASCIA = make_mat("Balcony_Mint_Stripe", tex="tex_fascia_mint.png")
    M_GLASS_SHOP = make_mat("Glass_Comic_Storefront", tex="tex_glass_storefront.png", roughness=0.25)
    M_GLASS_SKY = make_mat("Glass_Comic_Skylight", tex="tex_glass_skylight.png", alpha_mode="BLEND", roughness=0.15)
    M_GLASS_RAIL = make_mat("Glass_Comic_Balustrade", tex="tex_glass_railing.png", alpha_mode="BLEND", roughness=0.20)
    M_CHECKER = make_mat("Ramp_Comic_Checker", tex="tex_checker_ramp.png")
    M_GLOBE = make_mat("Monument_Comic_Globe", tex="tex_globe_bands.png")
    # Matte painted comic signage (no Emission bloom blowout — matches step_4.png & step_8.png!)
    M_BILL_MAIN = make_mat("ComicSign_Billboard_Hero", tex="tex_billboard_main.png")
    M_BILL_TICK = make_mat("ComicSign_Billboard_Ticker", tex="tex_billboard_ticker.png")
    M_SIGN_KICK = make_mat("ComicSign_KickLab", tex="tex_sign_kicklab.png")
    M_SIGN_DECK = make_mat("ComicSign_DeckRail", tex="tex_sign_deckrail.png")
    M_SIGN_CAFE = make_mat("ComicSign_BrewBao", tex="tex_sign_brewbao.png")
    M_SIGN_ARC = make_mat("ComicSign_Arcade", tex="tex_sign_arcade.png")
    M_SIGN_BOT = make_mat("ComicSign_Botanica", tex="tex_sign_botanica.png")
    M_SIGN_UP1 = make_mat("ComicSign_Upper1", tex="tex_sign_upper1.png")
    M_SIGN_UP2 = make_mat("ComicSign_Upper2", tex="tex_sign_upper2.png")
    M_AFRAME = make_mat("Prop_AFrame_Coral", tex="tex_aframe_shop.png")
    M_BANNER1 = make_mat("Banner_Coral_Green", tex="tex_banner_1.png")
    M_BANNER2 = make_mat("Banner_Purple_Gold", tex="tex_banner_2.png")
    M_ARCADE_FR = make_mat("ComicSign_Arcade_Front", tex="tex_arcade_front.png")
    M_CAFE_MENU = make_mat("ComicSign_Cafe_Menu", tex="tex_cafe_menu.png")
    M_LAMP = make_mat("Ceiling_Lamp_Pod", (0.86, 0.84, 0.78), emissive=0.25)

    # Muted matte comic accent colors (exact Shopify Skate coastal-modernist saturation)
    M_CORAL = make_mat("Accent_Coral", (0.76, 0.35, 0.31))
    M_COBALT = make_mat("Accent_Cobalt", (0.22, 0.42, 0.74))
    M_TEAL = make_mat("Accent_Teal", (0.32, 0.63, 0.59))
    M_PURPLE = make_mat("Accent_Purple", (0.43, 0.27, 0.69))
    M_GOLD = make_mat("Accent_Gold", (0.80, 0.65, 0.24))
    M_SLATE = make_mat("Accent_Slate", (0.56, 0.59, 0.66))
    M_CHROME = make_mat("Metal_Chrome_Rail", (0.70, 0.74, 0.79), roughness=0.28, metallic=0.45)
    M_WOOD_WARM = make_mat("Wood_Bench_Warm", (0.58, 0.38, 0.23))
    M_TRUNK = make_mat("Palm_Trunk", (0.49, 0.33, 0.22))
    M_LEAF_LIGHT = make_mat("Foliage_Lime", (0.41, 0.61, 0.27))
    M_LEAF_DARK = make_mat("Foliage_Emerald", (0.22, 0.43, 0.25))
    M_FLOWER_PINK = make_mat("Foliage_CoralFlower", (0.79, 0.41, 0.38))
    M_WHITE_POT = make_mat("Ceramic_White", (0.84, 0.83, 0.80))

    # -----------------------------------------------------------------------
    # Geometry Builders (with World-Space Box UV + Optional Inverted-Hull Ink!)
    # -----------------------------------------------------------------------
    def apply_box_uv(bm, uv_scale=2.0, fit_faces=False):
        uv_layer = bm.loops.layers.uv.verify()
        for f in bm.faces:
            n = f.normal
            ax, ay, az = abs(n.x), abs(n.y), abs(n.z)
            coords = []
            for loop in f.loops:
                co = loop.vert.co  # Blender coords: x=vx, y=-vz, z=vy
                if az >= ax and az >= ay:
                    u, v = co.x, -co.y
                elif ax >= ay:
                    # Wall facing +X or -X: horizontal = -y (=vz), vertical = z (=vy)
                    u = -co.y if n.x > 0 else co.y
                    v = co.z
                else:
                    # Wall facing +Y (= -Z in VP) or -Y (= +Z in VP)
                    u = co.x if n.y < 0 else -co.x
                    v = co.z
                coords.append((u, v))
            if fit_faces and coords:
                u0 = min(c[0] for c in coords)
                u1 = max(c[0] for c in coords)
                v0 = min(c[1] for c in coords)
                v1 = max(c[1] for c in coords)
                du = max(1e-5, u1 - u0)
                dv = max(1e-5, v1 - v0)
                for loop, (u, v) in zip(f.loops, coords):
                    loop[uv_layer].uv = ((u - u0) / du, (v - v0) / dv)
            else:
                for loop, (u, v) in zip(f.loops, coords):
                    loop[uv_layer].uv = (u / uv_scale, v / uv_scale)

    def create_mesh_obj(name, bm, mat, col, ink_width=0.0):
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
        me = bpy.data.meshes.new(name)
        bm.to_mesh(me)
        bm.free()
        me.materials.append(mat)
        obj = bpy.data.objects.new(name, me)
        col.objects.link(obj)
        if ink_width > 0.0:
            add_ink_hull(obj, ink_width)
        return obj

    def add_ink_hull(src_obj, thickness=0.018):
        """Build a clean inverted-hull comic silhouette outline mesh around src_obj."""
        bm = bmesh.new()
        bm.from_mesh(src_obj.data)
        bm.verts.ensure_lookup_table()
        bm.faces.ensure_lookup_table()
        # Weld co-located vertices so averaged vertex normals expand seamlessly with zero cracked corners!
        bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=0.002)
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
        bm.normal_update()
        # Push each vertex outward along its smooth vertex normal
        offsets = []
        for v in bm.verts:
            n = v.normal
            if n.length > 1e-5:
                offsets.append((v, n.normalized() * thickness))
        for v, delta in offsets:
            v.co += delta
        # Flip face winding inward so backface culling draws ONLY the comic-book silhouette outline!
        bmesh.ops.reverse_faces(bm, faces=bm.faces)
        me = bpy.data.meshes.new(src_obj.name + "_Ink")
        bm.to_mesh(me)
        bm.free()
        me.materials.append(M_INK)
        ink_obj = bpy.data.objects.new(src_obj.name + "_Ink", me)
        ink_obj.matrix_world = src_obj.matrix_world.copy()
        col_ink.objects.link(ink_obj)
        return ink_obj

    def add_box(name, x0, y0, z0, x1, y1, z1, mat, col, uv_scale=2.0, fit_uv=False, ink=0.0, trim_edges=False):
        ax0, ax1 = min(x0, x1), max(x0, x1)
        ay0, ay1 = min(y0, y1), max(y0, y1)
        az0, az1 = min(z0, z1), max(z0, z1)
        cx, cy, cz = 0.5 * (ax0 + ax1), 0.5 * (ay0 + ay1), 0.5 * (az0 + az1)
        sx, sy, sz = max(0.005, ax1 - ax0), max(0.005, ay1 - ay0), max(0.005, az1 - az0)
        bm = bmesh.new()
        bmesh.ops.create_cube(bm, size=1.0)
        # Scale in Blender space (X=sx, Y=sz, Z=sy) then translate to vp(cx, cy, cz)
        M = Matrix.Translation(vp(cx, cy, cz)) @ Matrix.Diagonal((sx, sz, sy, 1.0))
        bmesh.ops.transform(bm, matrix=M, verts=bm.verts)
        apply_box_uv(bm, uv_scale=uv_scale, fit_faces=fit_uv)
        obj = create_mesh_obj(name, bm, mat, col, ink_width=ink)
        if trim_edges:
            # Crisp thin black ink outline rails along top & bottom horizontal rims
            t = 0.035
            add_box(name + "_TrimT", ax0 - t * 0.4, ay1 - t, az0 - t * 0.4, ax1 + t * 0.4, ay1 + t * 0.4, az1 + t * 0.4, M_TRIM, col_ink)
        return obj

    def add_cyl(name, cx, y0, cz, r_bot, r_top, height, segs, mat, col, uv_scale=2.0, ink=0.0):
        bm = bmesh.new()
        bmesh.ops.create_cone(
            bm, cap_ends=True, cap_tris=False, segments=segs,
            radius1=r_bot, radius2=r_top, depth=height
        )
        bmesh.ops.transform(bm, matrix=Matrix.Translation(vp(cx, y0 + height * 0.5, cz)), verts=bm.verts)
        apply_box_uv(bm, uv_scale=uv_scale)
        return create_mesh_obj(name, bm, mat, col, ink_width=ink)

    def add_sphere(name, cx, cy, cz, rx, ry, rz, segs, rings, mat, col, ink=0.0, tilt_deg=0.0):
        bm = bmesh.new()
        bmesh.ops.create_uvsphere(bm, u_segments=segs, v_segments=rings, radius=1.0)
        R = Matrix.Rotation(math.radians(tilt_deg), 4, "Y")
        M = Matrix.Translation(vp(cx, cy, cz)) @ R @ Matrix.Diagonal((rx, rz, ry, 1.0))
        bmesh.ops.transform(bm, matrix=M, verts=bm.verts)
        # Keep equirectangular UV on UV spheres (ideal for typographic globe!)
        uv_layer = bm.loops.layers.uv.verify()
        for f in bm.faces:
            for loop in f.loops:
                d = (loop.vert.co - vp(cx, cy, cz))
                lon = -math.atan2(d.y, d.x) / (2.0 * math.pi) + 0.5
                lat = math.asin(max(-1.0, min(1.0, d.z / max(1e-5, d.length)))) / math.pi + 0.5
                loop[uv_layer].uv = (lon, lat)
        return create_mesh_obj(name, bm, mat, col, ink_width=ink)

    def add_extruded_poly(name, pts_xz, y0, y1, mat, col, uv_scale=2.0, ink=0.0):
        """Create a closed vertical prism from an XZ polygon list [(x,z), ...] from y0 to y1."""
        bm = bmesh.new()
        bot = [bm.verts.new(vp(x, y0, z)) for (x, z) in pts_xz]
        top = [bm.verts.new(vp(x, y1, z)) for (x, z) in pts_xz]
        bm.faces.new(list(reversed(bot)))
        bm.faces.new(top)
        n = len(pts_xz)
        for i in range(n):
            j = (i + 1) % n
            bm.faces.new([bot[i], bot[j], top[j], top[i]])
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
        apply_box_uv(bm, uv_scale=uv_scale)
        return create_mesh_obj(name, bm, mat, col, ink_width=ink)

    def add_sign_quad(name, p0, p1, y0, y1, mat, col, thickness=0.08, ink=0.018):
        """Create a clean framed comic signboard spanning XZ line p0=(x0,z0) [viewer left] -> p1=(x1,z1) [viewer right], height y0..y1."""
        x0, z0 = p0
        x1, z1 = p1
        dx, dz = x1 - x0, z1 - z0
        ln = max(1e-4, math.hypot(dx, dz))
        nx, nz = dz / ln, -dx / ln  # front outward normal so p0 is viewer's LEFT and p1 is viewer's RIGHT!
        ht = thickness * 0.5
        bm = bmesh.new()
        v00 = bm.verts.new(vp(x0 + nx * ht, y0, z0 + nz * ht))
        v10 = bm.verts.new(vp(x1 + nx * ht, y0, z1 + nz * ht))
        v11 = bm.verts.new(vp(x1 + nx * ht, y1, z1 + nz * ht))
        v01 = bm.verts.new(vp(x0 + nx * ht, y1, z0 + nz * ht))
        b00 = bm.verts.new(vp(x0 - nx * ht, y0, z0 - nz * ht))
        b10 = bm.verts.new(vp(x1 - nx * ht, y0, z1 - nz * ht))
        b11 = bm.verts.new(vp(x1 - nx * ht, y1, z1 - nz * ht))
        b01 = bm.verts.new(vp(x0 - nx * ht, y1, z0 - nz * ht))
        ff = bm.faces.new([v00, v01, v11, v10])
        bf = bm.faces.new([b10, b11, b01, b00])
        bm.faces.new([b00, b01, v01, v00])
        bm.faces.new([v10, v11, b11, b10])
        bm.faces.new([v01, b01, b11, v11])
        bm.faces.new([b00, v00, v10, b10])
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
        uv_layer = bm.loops.layers.uv.verify()
        for f in bm.faces:
            if f in (ff, bf):
                verts_ord = [v00, v10, v11, v01] if f == ff else [b10, b00, b01, b11]
                # Map u=0 at viewer-left (p0) -> u=1 at viewer-right (p1) cleanly in Vectorpoint D3D11!
                uvs = [(0, 0), (1, 0), (1, 1), (0, 1)]
                for loop in f.loops:
                    idx = verts_ord.index(loop.vert) if loop.vert in verts_ord else 0
                    loop[uv_layer].uv = uvs[idx]
            else:
                for loop in f.loops:
                    loop[uv_layer].uv = (0.02, 0.02)
        return create_mesh_obj(name, bm, mat, col, ink_width=ink)

    def add_pipe(name, p0, p1, radius, mat, col, segs=10, ink=0.012):
        """Create a tubular rail/post from VP point p0=(x,y,z) to p1=(x,y,z)."""
        a = vp(*p0)
        b = vp(*p1)
        d = b - a
        ln = d.length
        if ln < 1e-4:
            return None
        bm = bmesh.new()
        bmesh.ops.create_cone(bm, cap_ends=True, segments=segs, radius1=radius, radius2=radius, depth=ln)
        mid = (a + b) * 0.5
        quat = Vector((0, 0, 1)).rotation_difference(d.normalized())
        bmesh.ops.transform(bm, matrix=Matrix.Translation(mid) @ quat.to_matrix().to_4x4(), verts=bm.verts)
        apply_box_uv(bm, uv_scale=1.0)
        return create_mesh_obj(name, bm, mat, col, ink_width=ink)

    # =======================================================================
    # SECTION A: SHELL ARCHITECTURE, FLOORS & PERIMETER WALLS (44m x 36m)
    # =======================================================================
    W, D = 44.0, 36.0
    MEZZ_Y = 3.8
    ROOF_Y = 8.4

    # Ground Floors (different comic tiles per zone!)
    # Central Atrium Sandstone-Peach Plaza
    add_box("Floor_Atrium", 10.5, -0.30, 6.5, 33.5, 0.0, 29.5, M_FLOOR_ATRIUM, col_arch, uv_scale=3.6)
    # South Lobby & North Terrace Slate-Gray Walkways
    add_box("Floor_SouthLobby", 0.0, -0.30, 0.0, W, 0.0, 6.5, M_FLOOR_SLATE, col_arch, uv_scale=3.6)
    add_box("Floor_NorthTerrace", 0.0, -0.30, 29.5, W, 0.0, D, M_FLOOR_SLATE, col_arch, uv_scale=3.6)
    # West & East Ground Shop Floors (warm diagonal caramel wood inside Kick Lab & Brew/Bao, slate in Deck & Arcade!)
    add_box("Floor_KickLab", 0.0, -0.30, 6.5, 10.5, 0.0, 18.0, M_WOOD_DIAG, col_shops, uv_scale=2.6)
    add_box("Floor_DeckRail", 0.0, -0.30, 18.0, 10.5, 0.0, 29.5, M_FLOOR_SLATE, col_shops, uv_scale=2.8)
    add_box("Floor_BrewBao", 33.5, -0.30, 6.5, W, 0.0, 18.0, M_WOOD_DIAG, col_shops, uv_scale=2.6)
    add_box("Floor_Arcade", 33.5, -0.30, 18.0, W, 0.0, 29.5, M_FLOOR_SLATE, col_shops, uv_scale=2.8)
    # Ground floor ink divider trim strips between tile zones
    for z_seam in (6.5, 29.5):
        add_box(f"FloorSeam_Z{int(z_seam)}", 10.5, -0.01, z_seam - 0.06, 33.5, 0.015, z_seam + 0.06, M_TRIM, col_ink)
    for x_seam in (10.5, 33.5):
        add_box(f"FloorSeam_X{int(x_seam)}", x_seam - 0.06, -0.01, 6.5, x_seam + 0.06, 0.015, 29.5, M_TRIM, col_ink)

    # Exact ground walkable platform collider
    add_col_box("platform", "tile", 0.0, -0.3, 0.0, W, 0.0, D)

    # Outer Perimeter Mall Walls (thick cream modernist plaster + dramatic comic blue glass entrances!)
    # West Wall (X = 0..0.7) & East Wall (X = 43.3..44)
    add_box("Wall_West", 0.0, 0.0, 0.0, 0.7, ROOF_Y, D, M_PLASTER, col_arch, uv_scale=4.0)
    add_box("Wall_East", W - 0.7, 0.0, 0.0, W, ROOF_Y, D, M_PLASTER, col_arch, uv_scale=4.0)
    add_col_box("wall", "plaster", 0.0, 0.0, 0.0, 0.7, ROOF_Y, D)
    add_col_box("wall", "plaster", W - 0.7, 0.0, 0.0, W, ROOF_Y, D)

    # South Entrance Wall (Z = 0..0.7): Cream side piers + huge Electric-Blue Comic Glass Entrance Center!
    add_box("Wall_SouthW", 0.7, 0.0, 0.0, 11.5, ROOF_Y, 0.7, M_PLASTER, col_arch, uv_scale=4.0)
    add_box("Wall_SouthE", 32.5, 0.0, 0.0, W - 0.7, ROOF_Y, 0.7, M_PLASTER, col_arch, uv_scale=4.0)
    add_box("Glass_SouthEnt", 11.5, 0.35, 0.25, 32.5, ROOF_Y - 0.4, 0.55, M_GLASS_SHOP, col_arch, uv_scale=4.2)
    add_box("Wall_SouthCurb", 11.5, 0.0, 0.0, 32.5, 0.38, 0.7, M_CREAM, col_arch, trim_edges=True)
    add_box("Wall_SouthHeader", 11.5, ROOF_Y - 0.55, 0.0, 32.5, ROOF_Y, 0.7, M_CREAM, col_arch, trim_edges=True)
    add_col_box("wall", "plaster", 0.0, 0.0, 0.0, W, ROOF_Y, 0.7)

    # North Terrace Wall (Z = 35.3..36.0): Cream piers + Electric-Blue Comic Glass Facade!
    add_box("Wall_NorthW", 0.7, 0.0, D - 0.7, 11.5, ROOF_Y, D, M_PLASTER, col_arch, uv_scale=4.0)
    add_box("Wall_NorthE", 32.5, 0.0, D - 0.7, W - 0.7, ROOF_Y, D, M_PLASTER, col_arch, uv_scale=4.0)
    add_box("Glass_NorthEnt", 11.5, 0.35, D - 0.55, 32.5, ROOF_Y - 0.4, D - 0.25, M_GLASS_SHOP, col_arch, uv_scale=4.2)
    add_box("Wall_NorthCurb", 11.5, 0.0, D - 0.7, 32.5, 0.38, D, M_CREAM, col_arch, trim_edges=True)
    add_box("Wall_NorthHeader", 11.5, ROOF_Y - 0.55, D - 0.7, 32.5, ROOF_Y, D, M_CREAM, col_arch, trim_edges=True)
    add_col_box("wall", "plaster", 0.0, 0.0, D - 0.7, W, ROOF_Y, D)

    # Crisp vertical dark-ink architectural pilasters along outer walls
    for z_pil in (6.5, 18.0, 29.5):
        add_box(f"Pilaster_W_{int(z_pil)}", 0.65, 0.0, z_pil - 0.25, 1.15, ROOF_Y, z_pil + 0.25, M_CREAM, col_arch, ink=0.02)
        add_box(f"Pilaster_E_{int(z_pil)}", W - 1.15, 0.0, z_pil - 0.25, W - 0.65, ROOF_Y, z_pil + 0.25, M_CREAM, col_arch, ink=0.02)

    # Roof side decks over the West/East/South/North wings (leaving X: 11..33, Z: 6.5..29.5 open to skylight!)
    add_box("Roof_WestWing", 0.0, ROOF_Y, 0.0, 11.2, ROOF_Y + 0.5, D, M_CREAM, col_arch, uv_scale=4.0)
    add_box("Roof_EastWing", 32.8, ROOF_Y, 0.0, W, ROOF_Y + 0.5, D, M_CREAM, col_arch, uv_scale=4.0)
    add_box("Roof_SouthWing", 11.2, ROOF_Y, 0.0, 32.8, ROOF_Y + 0.5, 6.6, M_CREAM, col_arch, uv_scale=4.0)
    add_box("Roof_NorthWing", 11.2, ROOF_Y, 29.4, 32.8, ROOF_Y + 0.5, D, M_CREAM, col_arch, uv_scale=4.0)
    # Crisp black ink rim framing the central skylight opening
    add_box("SkyRim_W", 11.0, ROOF_Y - 0.25, 6.4, 11.35, ROOF_Y + 0.55, 29.6, M_TRIM, col_sky)
    add_box("SkyRim_E", 32.65, ROOF_Y - 0.25, 6.4, 33.0, ROOF_Y + 0.55, 29.6, M_TRIM, col_sky)
    add_box("SkyRim_S", 11.0, ROOF_Y - 0.25, 6.4, 33.0, ROOF_Y + 0.55, 6.75, M_TRIM, col_sky)
    add_box("SkyRim_N", 11.0, ROOF_Y - 0.25, 29.25, 33.0, ROOF_Y + 0.55, 29.6, M_TRIM, col_sky)

    # =======================================================================
    # SECTION B: DRAMATIC ARCHED COMIC-GLASS BARREL-VAULT SKYLIGHT (Y: 8.4..11.4)
    # =======================================================================
    vault_segs = 12
    vault_rx = 11.0
    vault_ry = 3.0
    vault_cx = 22.0
    vault_z0, vault_z1 = 6.5, 29.5

    # Translucent comic cerulean-blue glass vault shell (double-sided thin sheet, casts NO shadow so sunlight floods atrium!)
    bm_sky = bmesh.new()
    uv_s = bm_sky.loops.layers.uv.verify()
    ring_s_in, ring_n_in = [], []
    ring_s_out, ring_n_out = [], []
    for i in range(vault_segs + 1):
        ang = math.pi * (i / vault_segs)  # 0 (East) -> pi (West)
        ca, sa = math.cos(ang), math.sin(ang)
        ring_s_in.append(bm_sky.verts.new(vp(vault_cx + ca * vault_rx, ROOF_Y + sa * vault_ry, vault_z0)))
        ring_n_in.append(bm_sky.verts.new(vp(vault_cx + ca * vault_rx, ROOF_Y + sa * vault_ry, vault_z1)))
        ring_s_out.append(bm_sky.verts.new(vp(vault_cx + ca * (vault_rx + 0.04), ROOF_Y + sa * (vault_ry + 0.04), vault_z0)))
        ring_n_out.append(bm_sky.verts.new(vp(vault_cx + ca * (vault_rx + 0.04), ROOF_Y + sa * (vault_ry + 0.04), vault_z1)))
    for i in range(vault_segs):
        u0, u1 = i / vault_segs * 3.0, (i + 1) / vault_segs * 3.0
        f1 = bm_sky.faces.new([ring_s_in[i], ring_n_in[i], ring_n_in[i + 1], ring_s_in[i + 1]])
        f2 = bm_sky.faces.new([ring_s_out[i + 1], ring_n_out[i + 1], ring_n_out[i], ring_s_out[i]])
        for lp, uv_c in zip(f1.loops, [(u0, 0), (u0, 4.0), (u1, 4.0), (u1, 0)]):
            lp[uv_s].uv = uv_c
        for lp, uv_c in zip(f2.loops, [(u1, 0), (u1, 4.0), (u0, 4.0), (u0, 0)]):
            lp[uv_s].uv = uv_c
    me_sky = bpy.data.meshes.new("Skylight_Glass_Vault")
    bm_sky.to_mesh(me_sky)
    bm_sky.free()
    me_sky.materials.append(M_GLASS_SKY)
    obj_sky = bpy.data.objects.new("Skylight_Glass_Vault", me_sky)
    obj_sky.visible_shadow = False
    col_sky.objects.link(obj_sky)

    # Translucent arched end-gable glass windows at South & North ends of vault (double-sided)
    for end_z, tag in [(vault_z0, "S"), (vault_z1, "N")]:
        bm_g = bmesh.new()
        uv_g = bm_g.loops.layers.uv.verify()
        for dz_off, flip in [(-0.02, False), (0.02, True)]:
            ctr = bm_g.verts.new(vp(vault_cx, ROOF_Y, end_z + dz_off))
            arc_vs = [bm_g.verts.new(vp(vault_cx + math.cos(math.pi * i / vault_segs) * vault_rx,
                                        ROOF_Y + math.sin(math.pi * i / vault_segs) * vault_ry, end_z + dz_off))
                      for i in range(vault_segs + 1)]
            for i in range(vault_segs):
                vs_tri = [ctr, arc_vs[i + 1], arc_vs[i]] if flip else [ctr, arc_vs[i], arc_vs[i + 1]]
                fg = bm_g.faces.new(vs_tri)
                for lp in fg.loops:
                    lp[uv_g].uv = ((lp.vert.co.x - 11.0) / 22.0, (lp.vert.co.z - ROOF_Y) / 3.0)
        me_g = bpy.data.meshes.new(f"Skylight_Gable_{tag}")
        bm_g.to_mesh(me_g)
        bm_g.free()
        me_g.materials.append(M_GLASS_SKY)
        obj_g = bpy.data.objects.new(f"Skylight_Gable_{tag}", me_g)
        obj_g.visible_shadow = False
        col_sky.objects.link(obj_g)

    # 7 Exposed Black-Ink Curved Steel Skylight Arch Trusses (CAST CRISP PERIWINKLE RIB SHADOWS!)
    for ti in range(7):
        tz = vault_z0 + (vault_z1 - vault_z0) * (ti / 6.0)
        prev_pt = None
        for i in range(vault_segs + 1):
            ang = math.pi * (i / vault_segs)
            px = vault_cx + math.cos(ang) * (vault_rx - 0.14)
            py = ROOF_Y + math.sin(ang) * (vault_ry - 0.14)
            cur_pt = (px, py, tz)
            if prev_pt:
                add_pipe(f"ArchRib_{ti}_{i}", prev_pt, cur_pt, 0.16, M_TRIM, col_sky, segs=8)
            prev_pt = cur_pt
        # Horizontal tie rod & hanging warm skylight lamp pods
        if 1 <= ti <= 5:
            add_pipe(f"ArchTie_{ti}", (12.2, ROOF_Y + 0.55, tz), (31.8, ROOF_Y + 0.55, tz), 0.055, M_TRIM, col_sky, segs=6)
            for lx in (16.5, 22.0, 27.5):
                add_cyl(f"SkyLamp_{ti}_{int(lx)}", lx, ROOF_Y + 0.22, tz, 0.32, 0.24, 0.24, 12, M_LAMP, col_sky, ink=0.018)
    # 3 Longitudinal skylight purlins
    for ang_deg in (40, 90, 140):
        ang = math.radians(ang_deg)
        px = vault_cx + math.cos(ang) * (vault_rx - 0.12)
        py = ROOF_Y + math.sin(ang) * (vault_ry - 0.12)
        add_pipe(f"SkyPurlin_{ang_deg}", (px, py, vault_z0), (px, py, vault_z1), 0.10, M_TRIM, col_sky, segs=8)

    # =======================================================================
    # SECTION C: UPPER MEZZANINE BALCONY RING (Y = 3.8 m) & 4 STAIRCASES
    # =======================================================================
    # Mezzanine slab thickness: Y = 3.40 .. 3.80 (walkable top at 3.80!)
    # Gallery ring spans:
    #   West balcony:  X: 0.7..11.0,  Z: 0.7..35.3
    #   East balcony:  X: 33.0..43.3, Z: 0.7..35.3
    #   South bridge:  X: 11.0..33.0, Z: 0.7..7.2
    #   North bridge:  X: 11.0..33.0, Z: 28.8..35.3
    SLAB_BOT = MEZZ_Y - 0.42

    # West & East mezzanine walkways
    add_box("Mezz_West", 0.7, SLAB_BOT, 0.7, 11.0, MEZZ_Y, 35.3, M_FLOOR_SLATE, col_mezz, uv_scale=3.2)
    add_box("Mezz_East", 33.0, SLAB_BOT, 0.7, 43.3, MEZZ_Y, 35.3, M_FLOOR_SLATE, col_mezz, uv_scale=3.2)
    add_box("Mezz_SouthBridge", 11.0, SLAB_BOT, 0.7, 33.0, MEZZ_Y, 7.2, M_FLOOR_SLATE, col_mezz, uv_scale=3.2)
    add_box("Mezz_NorthBridge", 11.0, SLAB_BOT, 28.8, 33.0, MEZZ_Y, 35.3, M_FLOOR_SLATE, col_mezz, uv_scale=3.2)

    # Mezzanine walkable collision platforms (leave stair head-openings clean!)
    # Stair landing openings:
    #   SW stair rises from Z=12.5->7.2 along X=11.0..13.6 (lands at South Bridge Z=7.2!)
    #   SE stair rises from Z=12.5->7.2 along X=30.4..33.0 (lands at South Bridge Z=7.2!)
    #   NW stair rises from Z=23.5->28.8 along X=11.0..13.6 (lands at North Bridge Z=28.8!)
    #   NE stair rises from Z=23.5->28.8 along X=30.4..33.0 (lands at North Bridge Z=28.8!)
    # Notice: all 4 stairs sit INSIDE the open atrium along the West & East edges so the mezzanine slabs themselves are 100% continuous!
    add_col_box("platform", "tile", 0.7, SLAB_BOT, 0.7, 11.0, MEZZ_Y, 35.3)
    add_col_box("platform", "tile", 33.0, SLAB_BOT, 0.7, 43.3, MEZZ_Y, 35.3)
    add_col_box("platform", "tile", 11.0, SLAB_BOT, 0.7, 33.0, MEZZ_Y, 7.2)
    add_col_box("platform", "tile", 11.0, SLAB_BOT, 28.8, 33.0, MEZZ_Y, 35.3)

    # Signature Shopify-Skate MINT-TURQUOISE & CREAM STRIPED BALCONY FASCIA wrapping the atrium opening!
    add_box("Fascia_West", 10.95, SLAB_BOT - 0.04, 7.1, 11.20, MEZZ_Y + 0.08, 28.9, M_MINT_FASCIA, col_mezz, uv_scale=2.2)
    add_box("Fascia_East", 32.80, SLAB_BOT - 0.04, 7.1, 33.05, MEZZ_Y + 0.08, 28.9, M_MINT_FASCIA, col_mezz, uv_scale=2.2)
    add_box("Fascia_South", 11.0, SLAB_BOT - 0.04, 7.05, 33.0, MEZZ_Y + 0.08, 7.30, M_MINT_FASCIA, col_mezz, uv_scale=2.2)
    add_box("Fascia_North", 11.0, SLAB_BOT - 0.04, 28.70, 33.0, MEZZ_Y + 0.08, 28.95, M_MINT_FASCIA, col_mezz, uv_scale=2.2)

    # Rounded curved modernist corner chamfers on all 4 atrium mezzanine corners!
    def add_corner_curve(tag, cx, cz, ang0, ang1):
        pts = [(cx, cz)]
        for k in range(7):
            a = ang0 + (ang1 - ang0) * (k / 6.0)
            pts.append((cx + math.cos(a) * 1.4, cz + math.sin(a) * 1.4))
        add_extruded_poly(f"MezzCurve_{tag}", pts, SLAB_BOT - 0.02, MEZZ_Y + 0.06, M_CREAM, col_mezz, ink=0.02)

    add_corner_curve("SW", 11.0, 7.2, 0.0, math.pi * 0.5)
    add_corner_curve("SE", 33.0, 7.2, math.pi * 0.5, math.pi)
    add_corner_curve("NE", 33.0, 28.8, math.pi, math.pi * 1.5)
    add_corner_curve("NW", 11.0, 28.8, math.pi * 1.5, math.pi * 2.0)

    # Structural Atrium Columns supporting the Mezzanine & Skylight (rounded cylindrical comic pillars with ink hulls!)
    col_spots = [(10.8, 7.0), (10.8, 18.0), (10.8, 29.0), (33.2, 7.0), (33.2, 18.0), (33.2, 29.0)]
    for idx, (cx, cz) in enumerate(col_spots):
        add_cyl(f"AtriumCol_{idx}", cx, 0.0, cz, 0.42, 0.42, ROOF_Y, 16, M_CREAM, col_arch, ink=0.022)
        add_cyl(f"AtriumColBase_{idx}", cx, 0.0, cz, 0.54, 0.48, 0.32, 16, M_TRIM, col_arch)
        add_cyl(f"AtriumColCap_{idx}", cx, MEZZ_Y - 0.48, cz, 0.52, 0.52, 0.14, 16, M_TEAL, col_arch, ink=0.016)
        add_col_box("wall", "concrete", cx - 0.45, 0.0, cz - 0.45, cx + 0.45, ROOF_Y, cz + 0.45)

    # Electric-Blue Comic Glass Balcony Balustrades + Crisp Black Ink Handrails (leaving 4 stair entries open!)
    RAIL_H = 1.05
    def add_balustrade(name, x0, z0, x1, z1, coll=True):
        # Glass panel
        if abs(x1 - x0) > abs(z1 - z0):
            add_box(name + "_Glass", x0, MEZZ_Y + 0.08, z0 - 0.04, x1, MEZZ_Y + RAIL_H - 0.06, z0 + 0.04, M_GLASS_RAIL, col_mezz, fit_uv=True)
            add_pipe(name + "_Top", (x0, MEZZ_Y + RAIL_H, z0), (x1, MEZZ_Y + RAIL_H, z0), 0.045, M_TRIM, col_mezz)
            n_posts = max(2, int(abs(x1 - x0) / 2.2) + 1)
            for pi in range(n_posts):
                px = x0 + (x1 - x0) * (pi / (n_posts - 1))
                add_pipe(f"{name}_P{pi}", (px, MEZZ_Y, z0), (px, MEZZ_Y + RAIL_H, z0), 0.035, M_TRIM, col_mezz)
            if coll:
                add_col_box("crate", "glass", x0, MEZZ_Y, z0 - 0.10, x1, MEZZ_Y + RAIL_H, z0 + 0.10)
        else:
            add_box(name + "_Glass", x0 - 0.04, MEZZ_Y + 0.08, z0, x0 + 0.04, MEZZ_Y + RAIL_H - 0.06, z1, M_GLASS_RAIL, col_mezz, fit_uv=True)
            add_pipe(name + "_Top", (x0, MEZZ_Y + RAIL_H, z0), (x0, MEZZ_Y + RAIL_H, z1), 0.045, M_TRIM, col_mezz)
            n_posts = max(2, int(abs(z1 - z0) / 2.2) + 1)
            for pi in range(n_posts):
                pz = z0 + (z1 - z0) * (pi / (n_posts - 1))
                add_pipe(f"{name}_P{pi}", (x0, MEZZ_Y, pz), (x0, MEZZ_Y + RAIL_H, pz), 0.035, M_TRIM, col_mezz)
            if coll:
                add_col_box("crate", "glass", x0 - 0.10, MEZZ_Y, z0, x0 + 0.10, MEZZ_Y + RAIL_H, z1)

    # West & East balcony glass railings (solid run between South & North stair landings)
    add_balustrade("Rail_West", 11.05, 7.4, 11.05, 28.6)
    add_balustrade("Rail_East", 32.95, 7.4, 32.95, 28.6)
    # South & North bridge glass railings (leaving 2.6m stair openings at X=11.1..13.7 and X=30.3..32.9!)
    add_balustrade("Rail_SouthMid", 13.8, 7.15, 30.2, 7.15)
    add_balustrade("Rail_NorthMid", 13.8, 28.85, 30.2, 28.85)

    # 4 Sweeping Walkable Mall Staircases / Escalator Runs (Ground 0.0 -> Mezzanine 3.8 m!)
    def add_mall_stair(name, x0, x1, z_bot, z_top, rise_dir):
        steps = 16
        dz = (z_top - z_bot) / steps
        dy = MEZZ_Y / steps
        # Sculpted comic steps with dark ink step nosings
        for si in range(steps):
            sz0 = z_bot + si * dz
            sz1 = z_bot + (si + 1) * dz
            sy_top = (si + 1) * dy
            sy_bot = max(0.0, si * dy - 0.25)
            add_box(f"{name}_Step{si}", x0 + 0.12, sy_bot, min(sz0, sz1), x1 - 0.12, sy_top, max(sz0, sz1),
                    M_FLOOR_SLATE if si % 2 == 0 else M_CREAM, col_mezz, uv_scale=1.6)
            # Crisp dark ink nosing strip on every step!
            nz = sz0
            add_box(f"{name}_Nose{si}", x0 + 0.12, sy_top - 0.04, nz - 0.03, x1 - 0.12, sy_top + 0.01, nz + 0.03,
                    M_TRIM, col_ink)
        # Side escalator/stair stringers (cream + coral/teal racing stripe + chrome handrail!)
        for sx, stag in [(x0, "L"), (x1, "R")]:
            bm_st = bmesh.new()
            # Angled stringer polygon in YZ
            w_s = 0.16
            p_b0 = (z_bot, 0.0)
            p_b1 = (z_top, MEZZ_Y - 0.45)
            p_t1 = (z_top, MEZZ_Y + 0.35)
            p_t0 = (z_bot, 0.80)
            verts_l = [bm_st.verts.new(vp(sx - w_s * 0.5, y, z)) for (z, y) in (p_b0, p_b1, p_t1, p_t0)]
            verts_r = [bm_st.verts.new(vp(sx + w_s * 0.5, y, z)) for (z, y) in (p_b0, p_b1, p_t1, p_t0)]
            bm_st.faces.new(verts_l)
            bm_st.faces.new(list(reversed(verts_r)))
            for k in range(4):
                kn = (k + 1) % 4
                bm_st.faces.new([verts_l[k], verts_r[k], verts_r[kn], verts_l[kn]])
            apply_box_uv(bm_st, uv_scale=1.5)
            create_mesh_obj(f"{name}_Str{stag}", bm_st, M_CREAM, col_mezz, ink_width=0.016)
            # Chrome & black-ink handrail above stringer
            add_pipe(f"{name}_Rail{stag}", (sx, 0.96, z_bot), (sx, MEZZ_Y + 0.96, z_top), 0.045, M_TRIM, col_mezz)
        # Smooth walkable collision ramp for effortless sprinting & bot nav!
        add_col_ramp("tile", x0, 0.0, min(z_bot, z_top), x1, MEZZ_Y, max(z_bot, z_top), rise_dir)

    add_mall_stair("Stair_SW", 11.1, 13.7, 13.2, 7.2, "-z")
    add_mall_stair("Stair_SE", 30.3, 32.9, 13.2, 7.2, "-z")
    add_mall_stair("Stair_NW", 11.1, 13.7, 22.8, 28.8, "+z")
    add_mall_stair("Stair_NE", 30.3, 32.9, 22.8, 28.8, "+z")

    # =======================================================================
    # SECTION D: FOUR DETAILED GROUND-FLOOR BOUTIQUE SHOPS
    # =======================================================================
    # Dividing walls between the North/South shops on West & East wings (leaving wide 9m open shop fronts!)
    # West shop divider (Z = 17.75..18.25, X = 0.7..9.8) & shop end-frame pilasters
    add_box("ShopDiv_W", 0.7, 0.0, 17.75, 9.8, SLAB_BOT, 18.25, M_PLASTER, col_shops, uv_scale=3.0, ink=0.015)
    add_col_box("wall", "plaster", 0.7, 0.0, 17.75, 9.8, SLAB_BOT, 18.25)
    # East shop divider (Z = 17.75..18.25, X = 34.2..43.3)
    add_box("ShopDiv_E", 34.2, 0.0, 17.75, 43.3, SLAB_BOT, 18.25, M_PLASTER, col_shops, uv_scale=3.0, ink=0.015)
    add_col_box("wall", "plaster", 34.2, 0.0, 17.75, 43.3, SLAB_BOT, 18.25)
    # Low flank partition walls separating shops from South Lobby (Z=6.5) and North Terrace (Z=29.5) with wide 3.5m walk-through side doors!
    for z_w in (6.5, 29.5):
        add_box(f"ShopFlank_W_{int(z_w)}", 0.7, 0.0, z_w - 0.22, 6.4, SLAB_BOT, z_w + 0.22, M_PLASTER, col_shops, uv_scale=3.0)
        add_col_box("wall", "plaster", 0.7, 0.0, z_w - 0.22, 6.4, SLAB_BOT, z_w + 0.22)
        add_box(f"ShopFlank_E_{int(z_w)}", 37.6, 0.0, z_w - 0.22, 43.3, SLAB_BOT, z_w + 0.22, M_PLASTER, col_shops, uv_scale=3.0)
        add_col_box("wall", "plaster", 37.6, 0.0, z_w - 0.22, 43.3, SLAB_BOT, z_w + 0.22)

    # Wood-slat soffit ceilings inside Kick Lab & Brew/Bao (matches final_step_10.png!)
    add_box("Soffit_KickLab", 0.7, SLAB_BOT - 0.08, 6.6, 10.6, SLAB_BOT, 17.8, M_WOOD_SOFFIT, col_shops, uv_scale=2.2)
    add_box("Soffit_BrewBao", 33.4, SLAB_BOT - 0.08, 6.6, 43.3, SLAB_BOT, 17.8, M_WOOD_SOFFIT, col_shops, uv_scale=2.2)

    # -----------------------------------------------------------------------
    # SHOP 1: KICK LAB (West-South: X 0.7..10.5, Z 6.7..17.7) — Sneaker & Streetwear Shop!
    # Direct homage to the open-air shop booth in final_step_10.png!
    # -----------------------------------------------------------------------
    # Cool lavender-white interior feature backwall (exact hue of final_step_10.png shop wall!)
    add_box("Kick_BackWall", 0.72, 0.0, 6.8, 1.05, SLAB_BOT - 0.08, 17.6, M_LAVENDER_WALL, col_shops)
    # Coral accent stripe band
    add_box("Kick_Stripe", 1.05, 2.75, 7.0, 1.16, 3.12, 17.4, M_CORAL, col_shops, ink=0.015)
    # 3-Tier white sneaker & apparel display shelves along back wall (with crisp black ink wall dividers!)
    for si, sy in enumerate((1.02, 1.68, 2.34)):
        add_box(f"Kick_Shelf_{si}", 1.05, sy, 7.6, 1.68, sy + 0.08, 16.8, M_CREAM, col_shops, ink=0.015)
    for vz in (7.55, 10.65, 13.75, 16.85):
        add_box(f"Kick_WallTrim_{int(vz*10)}", 1.04, 0.0, vz - 0.035, 1.14, SLAB_BOT - 0.08, vz + 0.035, M_TRIM, col_ink)
    # 12 High-Detail Stylized Comic Sneakers (chunky sole, angled vamp, high-top collar & contrast stripe!)
    shoe_cols = [M_CORAL, M_COBALT, M_TEAL, M_GOLD, M_PURPLE, M_CORAL]
    for si in range(12):
        row = si // 6
        col_i = si % 6
        sz = 8.3 + col_i * 1.42
        sy = 1.10 + row * 0.66
        sm = shoe_cols[si % len(shoe_cols)]
        # Pair of chunky comic sneakers side by side!
        for pair_i, dz_p in enumerate((-0.14, 0.14)):
            cz_s = sz + dz_p
            add_box(f"SneakerSole_{si}_{pair_i}", 1.16, sy, cz_s - 0.09, 1.56, sy + 0.075, cz_s + 0.09, M_WHITE_POT, col_shops, ink=0.010)
            add_box(f"SneakerMid_{si}_{pair_i}", 1.18, sy + 0.075, cz_s - 0.08, 1.52, sy + 0.19, cz_s + 0.08, sm, col_shops, ink=0.011)
            add_box(f"SneakerCollar_{si}_{pair_i}", 1.18, sy + 0.19, cz_s - 0.075, 1.36, sy + 0.30, cz_s + 0.075, sm, col_shops, ink=0.010)
            add_box(f"SneakerToe_{si}_{pair_i}", 1.42, sy + 0.075, cz_s - 0.078, 1.55, sy + 0.15, cz_s + 0.078, M_CREAM, col_shops, ink=0.009)
    # 4 Sculpted Hanging Streetwear Hoodies (torso + outstretched sleeves + hood — matches final_step_10.png!)
    for hi, hm in enumerate((M_CORAL, M_PURPLE, M_TEAL, M_GOLD)):
        hz = 8.8 + hi * 2.2
        add_box(f"HoodieTorso_{hi}", 1.18, 2.42, hz - 0.28, 1.46, 3.04, hz + 0.28, hm, col_shops, ink=0.015)
        add_box(f"HoodieSleeveL_{hi}", 1.18, 2.58, hz - 0.50, 1.44, 2.98, hz - 0.26, hm, col_shops, ink=0.013)
        add_box(f"HoodieSleeveR_{hi}", 1.18, 2.58, hz + 0.26, 1.44, 2.98, hz + 0.50, hm, col_shops, ink=0.013)
        add_sphere(f"HoodieHood_{hi}", 1.30, 3.12, hz, 0.15, 0.16, 0.18, 8, 6, hm, col_shops, ink=0.012)
    # Stylized Comic Robot Shopkeeper behind Kick Lab counter (cute waving Easter egg nod to final_step_10.png!)
    rk_x, rk_z = 2.65, 12.4
    add_box("ShopBot_LegL", rk_x - 0.10, 0.0, rk_z - 0.22, rk_x + 0.10, 0.72, rk_z - 0.04, M_LEAF_DARK, col_shops, ink=0.013)
    add_box("ShopBot_LegR", rk_x - 0.10, 0.0, rk_z + 0.04, rk_x + 0.10, 0.72, rk_z + 0.22, M_LEAF_DARK, col_shops, ink=0.013)
    add_box("ShopBot_Torso", rk_x - 0.18, 0.72, rk_z - 0.26, rk_x + 0.18, 1.38, rk_z + 0.26, M_TEAL, col_shops, ink=0.016)
    add_box("ShopBot_Head", rk_x - 0.22, 1.42, rk_z - 0.24, rk_x + 0.22, 1.78, rk_z + 0.24, M_CREAM, col_shops, ink=0.016)
    add_box("ShopBot_Visor", rk_x + 0.19, 1.49, rk_z - 0.18, rk_x + 0.24, 1.70, rk_z + 0.18, M_TRIM, col_shops)
    add_box("ShopBot_EyeL", rk_x + 0.23, 1.57, rk_z - 0.10, rk_x + 0.26, 1.63, rk_z - 0.04, M_GOLD, col_shops)
    add_box("ShopBot_EyeR", rk_x + 0.23, 1.57, rk_z + 0.04, rk_x + 0.26, 1.63, rk_z + 0.10, M_GOLD, col_shops)
    add_cyl("ShopBot_PhoneL", rk_x, 1.54, rk_z - 0.27, 0.10, 0.10, 0.12, 10, M_COBALT, col_shops, ink=0.012)
    add_cyl("ShopBot_PhoneR", rk_x, 1.54, rk_z + 0.27, 0.10, 0.10, 0.12, 10, M_COBALT, col_shops, ink=0.012)
    add_pipe("ShopBot_ArmWave", (rk_x, 1.30, rk_z + 0.28), (rk_x + 0.16, 1.82, rk_z + 0.44), 0.07, M_TEAL, col_shops, ink=0.013)
    add_pipe("ShopBot_ArmRest", (rk_x, 1.30, rk_z - 0.28), (rk_x + 0.18, 1.05, rk_z - 0.34), 0.07, M_TEAL, col_shops, ink=0.013)
    # Geometric White Angled Checkout Counter (angled slanted silhouette matching final_step_10.png!)
    bm_cnt = bmesh.new()
    # Angled trapezoid cross-section in XY (X = depth 3.6..5.1, Y = height 0..1.04) extruded along Z = 10.4..14.4
    cnt_prof = [(3.6, 0.0), (4.65, 0.0), (5.25, 1.04), (3.6, 1.04)]
    v_s = [bm_cnt.verts.new(vp(x, y, 10.4)) for (x, y) in cnt_prof]
    v_n = [bm_cnt.verts.new(vp(x, y, 14.4)) for (x, y) in cnt_prof]
    bm_cnt.faces.new(v_s)
    bm_cnt.faces.new(list(reversed(v_n)))
    for k in range(4):
        kn = (k + 1) % 4
        bm_cnt.faces.new([v_s[k], v_s[kn], v_n[kn], v_n[k]])
    apply_box_uv(bm_cnt, uv_scale=2.0)
    create_mesh_obj("Kick_CounterBase", bm_cnt, M_CREAM, col_shops, ink_width=0.019)
    add_box("Kick_CounterTop", 3.52, 1.04, 10.28, 5.36, 1.14, 14.52, M_WOOD_WARM, col_shops, ink=0.016)
    add_box("Kick_Register", 4.1, 1.14, 12.1, 4.65, 1.48, 12.65, M_TRIM, col_shops, ink=0.012)
    add_col_box("crate", "concrete", 3.5, 0.0, 10.3, 5.35, 1.16, 14.5)
    # Center Sneaker Pedestal Display Box (tactical cover!)
    add_box("Kick_Pedestal", 7.2, 0.0, 11.4, 8.6, 0.95, 13.4, M_CREAM, col_shops, ink=0.018)
    add_box("Kick_PedTop", 7.3, 0.95, 11.5, 8.5, 1.04, 13.3, M_CORAL, col_shops, ink=0.014)
    add_col_box("crate", "crate", 7.2, 0.0, 11.4, 8.6, 1.05, 13.4)
    # Storefront Marquee Sign ("KICK LAB") facing East into the Atrium!
    add_sign_quad("Sign_KickLab", (10.55, 7.6), (10.55, 16.8), 2.85, 3.80, M_SIGN_KICK, col_signs, thickness=0.14)

    # -----------------------------------------------------------------------
    # SHOP 2: DECK & RAIL (West-North: X 0.7..10.5, Z 18.3..29.3) — Skate & Gear Shop!
    # -----------------------------------------------------------------------
    add_box("Deck_BackWall", 0.72, 0.0, 18.4, 1.05, SLAB_BOT - 0.08, 29.2, M_SLATE, col_shops)
    # 8 Wall-Mounted Stylized Comic Skateboard Decks (vibrant colors + black wheel trucks!)
    deck_mats = [M_CORAL, M_GOLD, M_TEAL, M_PURPLE, M_COBALT, M_CORAL, M_TEAL, M_GOLD]
    for di, dm in enumerate(deck_mats):
        dz = 19.6 + di * 1.18
        add_box(f"SkateDeck_{di}", 1.12, 1.25, dz - 0.16, 1.24, 2.38, dz + 0.16, dm, col_shops, ink=0.014)
        # Twin wheel trucks on each deck
        for wy in (1.50, 2.12):
            add_box(f"SkateTruck_{di}_{int(wy*10)}", 1.22, wy - 0.04, dz - 0.12, 1.34, wy + 0.04, dz + 0.12, M_TRIM, col_shops)
    # Low Cobalt Display Counter (tactical crouch cover!)
    add_box("Deck_Counter", 4.0, 0.0, 21.8, 5.5, 1.05, 25.8, M_COBALT, col_shops, ink=0.018)
    add_box("Deck_CounterTop", 3.9, 1.05, 21.7, 5.6, 1.16, 25.9, M_CREAM, col_shops, ink=0.015)
    add_col_box("crate", "concrete", 3.9, 0.0, 21.7, 5.6, 1.16, 25.9)
    # Indoor Display Grind Rail prop!
    add_pipe("Deck_GrindTop", (7.6, 0.52, 21.6), (7.6, 0.52, 26.2), 0.045, M_CHROME, col_shops, ink=0.012)
    for rz in (22.0, 25.8):
        add_pipe(f"Deck_GrindLeg_{int(rz)}", (7.6, 0.0, rz), (7.6, 0.52, rz), 0.04, M_TRIM, col_shops)
    add_sign_quad("Sign_DeckRail", (10.55, 19.2), (10.55, 28.4), 2.85, 3.80, M_SIGN_DECK, col_signs, thickness=0.14)

    # -----------------------------------------------------------------------
    # SHOP 3: BREW & BAO (East-South: X 33.5..43.3, Z 6.7..17.7) — Modern Comic Café!
    # -----------------------------------------------------------------------
    add_box("Cafe_BackWall", 42.95, 0.0, 6.8, 43.28, SLAB_BOT - 0.08, 17.6, M_CREAM, col_shops)
    # Glowing Hand-Inked Comic Café Menu Board on East back wall!
    add_sign_quad("Cafe_MenuBoard", (42.85, 14.8), (42.85, 9.6), 1.65, 3.15, M_CAFE_MENU, col_signs, thickness=0.10)
    # Warm Wood Café Serving Bar (L-shaped cover!)
    add_box("Cafe_Bar", 38.6, 0.0, 8.8, 40.2, 1.08, 15.6, M_WOOD_WARM, col_shops, ink=0.018)
    add_box("Cafe_BarTop", 38.45, 1.08, 8.65, 40.35, 1.18, 15.75, M_CREAM, col_shops, ink=0.016)
    add_col_box("crate", "wood", 38.5, 0.0, 8.7, 40.3, 1.18, 15.7)
    # Sculpted Comic Espresso Machine & Glass Pastry Display on bar
    add_box("Cafe_Espresso", 39.0, 1.18, 10.0, 39.8, 1.72, 11.1, M_CORAL, col_shops, ink=0.014)
    add_box("Cafe_PastryCase", 38.8, 1.18, 13.0, 39.7, 1.68, 14.6, M_GLASS_RAIL, col_shops, ink=0.014)
    # Turquoise-and-cream striped angled café awning overhang!
    add_box("Cafe_Awning", 33.3, 2.75, 7.6, 35.4, 3.25, 16.8, M_MINT_FASCIA, col_shops, uv_scale=1.8, ink=0.018)
    # 3 Round Comic Café Tables with Black-Ink Stools
    for ti, tz in enumerate((9.2, 12.2, 15.2)):
        add_cyl(f"CafeTblTop_{ti}", 35.8, 0.74, tz, 0.56, 0.56, 0.07, 16, M_CREAM, col_shops, ink=0.014)
        add_cyl(f"CafeTblLeg_{ti}", 35.8, 0.0, tz, 0.06, 0.06, 0.74, 10, M_TRIM, col_shops)
        add_cyl(f"CafeTblFoot_{ti}", 35.8, 0.0, tz, 0.28, 0.24, 0.05, 12, M_TRIM, col_shops)
        for sx, sm in [(34.9, M_TEAL), (36.7, M_GOLD)]:
            add_cyl(f"CafeStool_{ti}_{int(sx*10)}", sx, 0.45, tz, 0.22, 0.22, 0.06, 12, sm, col_shops, ink=0.012)
            add_cyl(f"CafeStoolLeg_{ti}_{int(sx*10)}", sx, 0.0, tz, 0.04, 0.04, 0.45, 8, M_TRIM, col_shops)
    add_sign_quad("Sign_BrewBao", (33.45, 16.8), (33.45, 7.6), 2.85, 3.80, M_SIGN_CAFE, col_signs, thickness=0.14)

    # -----------------------------------------------------------------------
    # SHOP 4: PIXEL ARCADE (East-North: X 33.5..43.3, Z 18.3..29.3) — Retro Comic Arcade!
    # -----------------------------------------------------------------------
    add_box("Arc_BackWall", 42.95, 0.0, 18.4, 43.28, SLAB_BOT - 0.08, 29.2, M_PURPLE, col_shops)
    # 5 Sculpted Retro Comic Arcade Cabinets lined along East wall + 2 Center Back-to-Back Island Cabinets!
    def add_arcade_cabinet(name, cx, cz, facing="W", body_mat=M_PURPLE):
        # Cabinet footprint ~0.95m x 0.95m x 1.95m tall
        w, d, h = 0.88, 0.96, 1.95
        add_box(name + "_Body", cx - d * 0.5, 0.0, cz - w * 0.5, cx + d * 0.5, h, cz + w * 0.5, body_mat, col_shops, ink=0.018)
        # Glowing comic front screen face
        if facing == "W":
            add_sign_quad(name + "_Face", (cx - d * 0.5 - 0.02, cz + w * 0.46), (cx - d * 0.5 - 0.02, cz - w * 0.46),
                          0.08, h - 0.08, M_ARCADE_FR, col_shops, thickness=0.04, ink=0.0)
        else:
            add_sign_quad(name + "_Face", (cx + d * 0.5 + 0.02, cz - w * 0.46), (cx + d * 0.5 + 0.02, cz + w * 0.46),
                          0.08, h - 0.08, M_ARCADE_FR, col_shops, thickness=0.04, ink=0.0)
        add_col_box("crate", "metal", cx - d * 0.5, 0.0, cz - w * 0.5, cx + d * 0.5, h, cz + w * 0.5)

    cab_mats = [M_PURPLE, M_COBALT, M_CORAL, M_TEAL, M_GOLD]
    for ci, cm in enumerate(cab_mats):
        add_arcade_cabinet(f"ArcCab_Wall_{ci}", 42.1, 20.0 + ci * 1.9, facing="W", body_mat=cm)
    # Center island arcade kiosk (great tactical cover in East-North!)
    add_arcade_cabinet("ArcCab_Mid1", 37.6, 22.8, facing="W", body_mat=M_CORAL)
    add_arcade_cabinet("ArcCab_Mid2", 37.6, 24.4, facing="W", body_mat=M_COBALT)
    # Claw Prize Machine with translucent blue glass box & colorful plush balls inside!
    add_box("Claw_Base", 37.0, 0.0, 26.2, 38.2, 0.95, 27.4, M_GOLD, col_shops, ink=0.018)
    add_box("Claw_Glass", 37.05, 0.95, 26.25, 38.15, 2.05, 27.35, M_GLASS_RAIL, col_shops, ink=0.015)
    add_box("Claw_Top", 36.98, 2.05, 26.18, 38.22, 2.30, 27.42, M_CORAL, col_shops, ink=0.016)
    for bi, (bx, bz, bm_c) in enumerate([(37.4, 26.6, M_CORAL), (37.8, 26.9, M_TEAL), (37.5, 27.1, M_PURPLE), (37.9, 26.5, M_GOLD)]):
        add_sphere(f"ClawPlush_{bi}", bx, 1.12, bz, 0.16, 0.16, 0.16, 10, 8, bm_c, col_shops, ink=0.010)
    add_col_box("crate", "metal", 37.0, 0.0, 26.2, 38.2, 2.3, 27.4)
    add_sign_quad("Sign_Arcade", (33.45, 28.4), (33.45, 19.2), 2.85, 3.80, M_SIGN_ARC, col_signs, thickness=0.14)

    # =======================================================================
    # SECTION E: CENTRAL SUNLIT ATRIUM CENTERPIECE, KIOSK, RAMPS & FOLIAGE
    # =======================================================================
    # 1) Central Monument Island (X = 22.0, Z = 18.0): Golden-Yellow Circular Curb + Iconic Striped Comic Globe!
    add_cyl("Atrium_GoldCurb", 22.0, 0.0, 18.0, 3.25, 3.25, 0.34, 28, M_GOLD, col_atrium, ink=0.022)
    add_cyl("Atrium_InnerPad", 22.0, 0.34, 18.0, 2.95, 2.95, 0.12, 28, M_CREAM, col_atrium)
    # Stepped modernist pedestal + tilted comic monument globe (homage to BFCM Shopify Globe in step_4.png!)
    add_cyl("Globe_Plinth1", 22.0, 0.46, 18.0, 1.35, 1.20, 0.72, 20, M_CREAM, col_atrium, ink=0.020)
    add_cyl("Globe_Plinth2", 22.0, 1.18, 18.0, 0.78, 0.62, 0.56, 20, M_COBALT, col_atrium, ink=0.018)
    add_sphere("Atrium_ComicGlobe", 22.0, 3.25, 18.0, 1.65, 1.65, 1.65, 28, 18, M_GLOBE, col_atrium, ink=0.028, tilt_deg=18.0)
    # Orbiting golden comic accent ring around the globe!
    bm_ring = bmesh.new()
    r_maj, r_min = 2.05, 0.075
    n_u, n_v = 32, 10
    verts_r = []
    for iu in range(n_u):
        au = 2.0 * math.pi * iu / n_u
        cu, su = math.cos(au), math.sin(au)
        row_v = []
        for iv in range(n_v):
            av = 2.0 * math.pi * iv / n_v
            rr = r_maj + r_min * math.cos(av)
            zz = r_min * math.sin(av)
            p = Vector((rr * cu, rr * su, zz))
            row_v.append(bm_ring.verts.new(p))
        verts_r.append(row_v)
    for iu in range(n_u):
        iu2 = (iu + 1) % n_u
        for iv in range(n_v):
            iv2 = (iv + 1) % n_v
            bm_ring.faces.new([verts_r[iu][iv], verts_r[iu2][iv], verts_r[iu2][iv2], verts_r[iu][iv2]])
    M_ring = Matrix.Translation(vp(22.0, 3.25, 18.0)) @ Matrix.Rotation(math.radians(24.0), 4, "X") @ Matrix.Rotation(math.radians(-16.0), 4, "Y")
    bmesh.ops.transform(bm_ring, matrix=M_ring, verts=bm_ring.verts)
    apply_box_uv(bm_ring, uv_scale=1.0)
    create_mesh_obj("Atrium_GlobeRing", bm_ring, M_GOLD, col_atrium, ink_width=0.016)
    # Solid cover collider for the central monument plinth (players can crouch-peek or strafe around it!)
    add_col_box("wall", "concrete", 20.6, 0.0, 16.6, 23.4, 3.6, 19.4)
    add_col_box("crate", "concrete", 19.2, 0.0, 15.2, 24.8, 0.45, 20.8)

    # 2) BOTANICA Center South Kiosk (X: 19.5..24.5, Z: 10.6..12.8) — Crisp modern mall island kiosk!
    add_box("Bot_Counter", 19.6, 0.0, 10.7, 24.4, 1.05, 12.6, M_CREAM, col_atrium, ink=0.018)
    add_box("Bot_CounterTop", 19.45, 1.05, 10.55, 24.55, 1.16, 12.75, M_WOOD_WARM, col_atrium, ink=0.016)
    for px in (19.8, 24.2):
        for pz in (10.9, 12.4):
            add_pipe(f"Bot_Post_{int(px)}_{int(pz)}", (px, 1.12, pz), (px, 3.05, pz), 0.07, M_TRIM, col_atrium)
    add_box("Bot_Roof", 19.4, 3.00, 10.5, 24.6, 3.24, 12.8, M_WOOD_SOFFIT, col_atrium, uv_scale=1.8, ink=0.018)
    add_sign_quad("Sign_Botanica", (19.6, 10.48), (24.4, 10.48), 2.55, 3.22, M_SIGN_BOT, col_signs, thickness=0.10)
    add_col_box("crate", "wood", 19.5, 0.0, 10.6, 24.5, 1.18, 12.7)

    # 3) Checkered Skate-Style Feature Podium & Grind Rails (North Atrium X: 19.2..24.8, Z: 23.4..25.8)
    # Direct visual homage to the red-and-blue checkerboard ramps & silver grind rails in step_4.png & step_8.png!
    add_box("Ramp_CheckBox", 19.8, 0.0, 23.6, 24.2, 0.72, 25.6, M_CHECKER, col_atrium, uv_scale=1.4, ink=0.020)
    add_col_box("crate", "concrete", 19.8, 0.0, 23.6, 24.2, 0.72, 25.6)
    # Side sloping ramps on West & East ends of the checkered funbox
    for side, x_lo, x_hi, rdir in [("W", 18.2, 19.8, "+x"), ("E", 24.2, 25.8, "-x")]:
        bm_rp = bmesh.new()
        if side == "W":
            pts_side = [(x_lo, 0.0), (x_hi, 0.0), (x_hi, 0.72)]
        else:
            pts_side = [(x_lo, 0.0), (x_hi, 0.0), (x_lo, 0.72)]
        v_s = [bm_rp.verts.new(vp(x, y, 23.6)) for (x, y) in pts_side]
        v_n = [bm_rp.verts.new(vp(x, y, 25.6)) for (x, y) in pts_side]
        bm_rp.faces.new(v_s)
        bm_rp.faces.new(list(reversed(v_n)))
        for k in range(3):
            kn = (k + 1) % 3
            bm_rp.faces.new([v_s[k], v_s[kn], v_n[kn], v_n[k]])
        apply_box_uv(bm_rp, uv_scale=1.4)
        create_mesh_obj(f"Ramp_Slope_{side}", bm_rp, M_CHECKER, col_atrium, ink_width=0.018)
        add_col_ramp("concrete", x_lo, 0.0, 23.6, x_hi, 0.72, 25.6, rdir)
    # Silver Chrome Tubular Grind Rail running over the top of the checkered podium!
    add_pipe("Atrium_GrindRail", (18.8, 1.05, 24.6), (25.2, 1.05, 24.6), 0.045, M_CHROME, col_atrium, ink=0.012)
    for rx in (19.9, 24.1):
        add_pipe(f"Atrium_GrindPost_{int(rx)}", (rx, 0.70, 24.6), (rx, 1.05, 24.6), 0.038, M_TRIM, col_atrium)

    # 4) Stylized Mall Props: Wooden Park Benches, Coral A-Frame Signs, Tapered Ceramic Planters & Cel-Shaded Foliage!
    def add_mall_bench(name, cx, y0, cz, along_z=False):
        if along_z:
            add_box(name + "_Seat", cx - 0.34, y0 + 0.44, cz - 1.15, cx + 0.34, y0 + 0.52, cz + 1.15, M_WOOD_WARM, col_atrium, ink=0.014)
            for dz in (-0.90, 0.90):
                add_box(name + f"_Leg{int(dz*10)}", cx - 0.30, y0, cz + dz - 0.06, cx + 0.30, y0 + 0.44, cz + dz + 0.06, M_TRIM, col_atrium)
            add_col_box("crate", "wood", cx - 0.35, y0, cz - 1.15, cx + 0.35, y0 + 0.52, cz + 1.15)
        else:
            add_box(name + "_Seat", cx - 1.15, y0 + 0.44, cz - 0.34, cx + 1.15, y0 + 0.52, cz + 0.34, M_WOOD_WARM, col_atrium, ink=0.014)
            for dx in (-0.90, 0.90):
                add_box(name + f"_Leg{int(dx*10)}", cx + dx - 0.06, y0, cz - 0.30, cx + dx + 0.06, y0 + 0.44, cz + 0.30, M_TRIM, col_atrium)
            add_col_box("crate", "wood", cx - 1.15, y0, cz - 0.35, cx + 1.15, y0 + 0.52, cz + 0.35)

    def add_aframe_sign(name, cx, y0, cz, yaw_deg=0.0):
        """Black-framed coral-red A-frame sandwich board (exact match for final_step_10.png!)."""
        bm = bmesh.new()
        # Two leaning boards meeting at y=0.95
        h = 0.96
        w = 0.64
        spread = 0.28
        for side in (-1, 1):
            p0 = Vector((-w * 0.5, side * spread, 0.0))
            p1 = Vector((w * 0.5, side * spread, 0.0))
            p2 = Vector((w * 0.5, side * 0.03, h))
            p3 = Vector((-w * 0.5, side * 0.03, h))
            # Extrude thickness 0.04
            nrm = Vector((0, side, 0.25)).normalized() * 0.025
            fv = [bm.verts.new(p + nrm) for p in (p0, p1, p2, p3)]
            bv = [bm.verts.new(p - nrm) for p in (p0, p1, p2, p3)]
            f_front = bm.faces.new(fv if side < 0 else list(reversed(fv)))
            bm.faces.new(list(reversed(bv)) if side < 0 else bv)
            for k in range(4):
                kn = (k + 1) % 4
                bm.faces.new([fv[k], fv[kn], bv[kn], bv[k]])
            uv_l = bm.loops.layers.uv.verify()
            for lp, uvc in zip(f_front.loops, [(0, 0), (1, 0), (1, 1), (0, 1)]):
                lp[uv_l].uv = uvc
        M = Matrix.Translation(vp(cx, y0, cz)) @ Matrix.Rotation(math.radians(yaw_deg), 4, "Z")
        bmesh.ops.transform(bm, matrix=M, verts=bm.verts)
        create_mesh_obj(name, bm, M_AFRAME, col_signs, ink_width=0.016)

    def add_potted_plant(name, cx, y0, cz, scale=1.0):
        """Tapered white ceramic planter with cel-shaded tropical foliage (matches final_step_10.png!)."""
        add_cyl(name + "_Pot", cx, y0, cz, 0.26 * scale, 0.36 * scale, 0.62 * scale, 12, M_WHITE_POT, col_foliage, ink=0.015)
        # 5 stylized arching tropical leaves
        for li in range(5):
            ang = li * (2.0 * math.pi / 5.0) + 0.3
            lx = cx + math.cos(ang) * 0.34 * scale
            lz = cz + math.sin(ang) * 0.34 * scale
            ly = y0 + (0.86 + (li % 2) * 0.16) * scale
            lm = M_LEAF_LIGHT if li % 2 == 0 else M_LEAF_DARK
            add_sphere(f"{name}_Leaf{li}", lx, ly, lz, 0.28 * scale, 0.13 * scale, 0.16 * scale, 8, 6, lm, col_foliage,
                       ink=0.013, tilt_deg=math.degrees(ang))
        add_sphere(name + "_Crown", cx, y0 + 0.92 * scale, cz, 0.26 * scale, 0.24 * scale, 0.26 * scale, 10, 8, M_LEAF_LIGHT, col_foliage, ink=0.014)

    def add_hedge_planter(name, x0, y0, z0, x1, z1):
        """Cream planter box topped with lush 2-tone cel-shaded clipped hedge puffs & coral flowers (matches final_step_10.png!)."""
        add_box(name + "_Box", x0, y0, z0, x1, y0 + 0.56, z1, M_CREAM, col_foliage, ink=0.018)
        add_col_box("crate", "concrete", x0, y0, z0, x1, y0 + 1.15, z1)
        nx_p = max(2, int((x1 - x0) / 0.85))
        nz_p = max(1, int((z1 - z0) / 0.85))
        for ix in range(nx_p):
            for iz in range(nz_p):
                px = x0 + (x1 - x0) * ((ix + 0.5) / nx_p)
                pz = z0 + (z1 - z0) * ((iz + 0.5) / nz_p)
                r = 0.44 + ((ix + iz) % 2) * 0.08
                lm = M_LEAF_LIGHT if (ix + iz) % 2 == 0 else M_LEAF_DARK
                add_sphere(f"{name}_Bush_{ix}_{iz}", px, y0 + 0.88 + ((ix * 3 + iz) % 2) * 0.10, pz,
                           r, r * 0.88, r, 10, 8, lm, col_foliage, ink=0.016)
                if (ix + iz) % 2 == 0:
                    add_sphere(f"{name}_Flw_{ix}_{iz}", px + 0.16, y0 + 1.18, pz + 0.12, 0.11, 0.11, 0.11, 8, 6,
                               M_FLOWER_PINK, col_foliage, ink=0.008)

    def add_indoor_palm(name, cx, y0, cz, height=4.4):
        """Sculpted comic tropical palm tree in golden-curb planter (matches step_4.png & final_step_10.png!)."""
        add_cyl(name + "_Curb", cx, y0, cz, 0.72, 0.72, 0.42, 14, M_GOLD, col_foliage, ink=0.018)
        add_col_box("crate", "concrete", cx - 0.65, y0, cz - 0.65, cx + 0.65, y0 + 0.45, cz + 0.65)
        # Slightly curved segmented trunk
        segs = 5
        for si in range(segs):
            t0, t1 = si / segs, (si + 1) / segs
            p0 = (cx + math.sin(t0 * 1.4) * 0.22, y0 + 0.35 + t0 * (height - 0.35), cz + math.cos(t0 * 1.1) * 0.10)
            p1 = (cx + math.sin(t1 * 1.4) * 0.22, y0 + 0.35 + t1 * (height - 0.35), cz + math.cos(t1 * 1.1) * 0.10)
            add_pipe(f"{name}_Trk{si}", p0, p1, 0.19 - t0 * 0.06, M_TRUNK, col_foliage, segs=10, ink=0.015)
        top_x = cx + math.sin(1.4) * 0.22
        top_y = y0 + height
        top_z = cz + math.cos(1.1) * 0.10
        # 7 Stylized radiating palm fronds (2-tone lime & emerald!)
        for fi in range(7):
            ang = fi * (2.0 * math.pi / 7.0)
            fm = M_LEAF_LIGHT if fi % 2 == 0 else M_LEAF_DARK
            dx, dz = math.cos(ang), math.sin(ang)
            add_sphere(f"{name}_FrondA_{fi}", top_x + dx * 0.72, top_y + 0.16, top_z + dz * 0.72,
                       0.68, 0.13, 0.26, 8, 6, fm, col_foliage, ink=0.014, tilt_deg=math.degrees(ang))
            add_sphere(f"{name}_FrondB_{fi}", top_x + dx * 1.38, top_y - 0.18, top_z + dz * 1.38,
                       0.52, 0.10, 0.20, 8, 6, M_LEAF_DARK, col_foliage, ink=0.012, tilt_deg=math.degrees(ang))

    # Place rich tactical & decorative atrium props (clean sightlines + awesome cover!)
    add_indoor_palm("Palm_SW", 15.6, 0.0, 12.0, 4.6)
    add_indoor_palm("Palm_SE", 28.4, 0.0, 12.0, 4.8)
    add_indoor_palm("Palm_NW", 15.6, 0.0, 24.0, 4.7)
    add_indoor_palm("Palm_NE", 28.4, 0.0, 24.0, 4.5)

    add_hedge_planter("Hedge_W", 14.2, 0.0, 16.4, 15.4, 19.6)
    add_hedge_planter("Hedge_E", 28.6, 0.0, 16.4, 29.8, 19.6)
    add_hedge_planter("Hedge_S", 18.8, 0.0, 4.0, 25.2, 5.1)
    add_hedge_planter("Hedge_N", 18.8, 0.0, 30.9, 25.2, 32.0)

    add_mall_bench("Bench_AtriumSW", 16.8, 0.0, 14.5, along_z=False)
    add_mall_bench("Bench_AtriumSE", 27.2, 0.0, 14.5, along_z=False)
    add_mall_bench("Bench_AtriumNW", 16.8, 0.0, 21.5, along_z=False)
    add_mall_bench("Bench_AtriumNE", 27.2, 0.0, 21.5, along_z=False)

    add_aframe_sign("AFrame_KickLab", 11.4, 0.0, 14.6, yaw_deg=18.0)
    add_aframe_sign("AFrame_DeckRail", 11.4, 0.0, 21.6, yaw_deg=-15.0)
    add_aframe_sign("AFrame_BrewBao", 32.6, 0.0, 14.6, yaw_deg=-22.0)
    add_aframe_sign("AFrame_Arcade", 32.6, 0.0, 21.6, yaw_deg=16.0)

    for pi, (px, pz) in enumerate([(11.4, 9.6), (11.4, 26.6), (32.6, 9.6), (32.6, 26.6), (17.2, 6.2), (26.8, 29.8)]):
        add_potted_plant(f"Pot_Ground_{pi}", px, 0.0, pz, scale=1.05)

    # Trailing Cel-Shaded Ivy Vines cascading down the Mint-Striped Balcony Fascia (matches step_4.png & step_8.png!)
    ivy_spots = [(11.2, 11.5), (11.2, 16.0), (11.2, 23.0), (32.8, 13.0), (32.8, 21.0), (32.8, 26.0),
                 (17.5, 7.25), (26.5, 7.25), (18.0, 28.75), (26.0, 28.75)]
    for ii, (ix, iz) in enumerate(ivy_spots):
        for drop in range(4):
            iy = MEZZ_Y - 0.10 - drop * 0.34
            r = 0.24 - drop * 0.03
            ox = ((drop % 2) - 0.5) * 0.20
            add_sphere(f"Ivy_{ii}_{drop}", ix + (0.0 if ix in (11.2, 32.8) else ox), iy,
                       iz + (ox if ix in (11.2, 32.8) else 0.0), r, r * 1.15, r, 8, 6,
                       M_LEAF_LIGHT if drop % 2 == 0 else M_LEAF_DARK, col_foliage, ink=0.011)

    # =======================================================================
    # SECTION F: UPPER MEZZANINE STOREFRONTS, BILLBOARDS, BANNERS & BUNTING
    # =======================================================================
    # Upper Storefront Curved Electric-Blue Comic Glass Windows on West & East Mezzanine Back Walls!
    # West Upper Storefronts (X = 0.72..1.15, Y = MEZZ_Y..ROOF_Y)
    add_box("UpperGlass_W1", 0.74, MEZZ_Y + 0.45, 7.5, 1.02, ROOF_Y - 1.0, 17.2, M_GLASS_SHOP, col_mezz, uv_scale=3.4)
    add_box("UpperGlass_W2", 0.74, MEZZ_Y + 0.45, 18.8, 1.02, ROOF_Y - 1.0, 28.5, M_GLASS_SHOP, col_mezz, uv_scale=3.4)
    add_sign_quad("Sign_UpperW1", (1.12, 8.6), (1.12, 16.2), ROOF_Y - 0.95, ROOF_Y - 0.08, M_SIGN_UP1, col_signs, thickness=0.10)
    add_sign_quad("Sign_UpperW2", (1.12, 19.8), (1.12, 27.4), ROOF_Y - 0.95, ROOF_Y - 0.08, M_SIGN_UP2, col_signs, thickness=0.10)

    # East Upper Storefronts (X = 42.98..43.26, Y = MEZZ_Y..ROOF_Y)
    add_box("UpperGlass_E1", 42.98, MEZZ_Y + 0.45, 7.5, 43.26, ROOF_Y - 1.0, 17.2, M_GLASS_SHOP, col_mezz, uv_scale=3.4)
    add_box("UpperGlass_E2", 42.98, MEZZ_Y + 0.45, 18.8, 43.26, ROOF_Y - 1.0, 28.5, M_GLASS_SHOP, col_mezz, uv_scale=3.4)
    add_sign_quad("Sign_UpperE1", (42.88, 16.2), (42.88, 8.6), ROOF_Y - 0.95, ROOF_Y - 0.08, M_SIGN_UP2, col_signs, thickness=0.10)
    add_sign_quad("Sign_UpperE2", (42.88, 27.4), (42.88, 19.8), ROOF_Y - 0.95, ROOF_Y - 0.08, M_SIGN_UP1, col_signs, thickness=0.10)

    # Upper Mezzanine Benches, Planters & Cover Props (makes Level 2 combat super fun!)
    for ui, (ux, uz) in enumerate([(4.6, 12.4), (4.6, 23.6), (39.4, 12.4), (39.4, 23.6)]):
        add_mall_bench(f"Bench_Upper_{ui}", ux, MEZZ_Y, uz, along_z=True)
    for pi, (px, pz) in enumerate([(7.8, 18.0), (36.2, 18.0), (16.5, 3.8), (27.5, 3.8), (16.5, 32.2), (27.5, 32.2)]):
        add_potted_plant(f"Pot_Upper_{pi}", px, MEZZ_Y, pz, scale=0.95)
    # Waist-high decorative directory kiosks on Mezzanine bridges (cover for balcony duels!)
    for bi, (bx, bz) in enumerate([(22.0, 3.6), (22.0, 32.4)]):
        add_box(f"MezzKiosk_{bi}", bx - 1.2, MEZZ_Y, bz - 0.45, bx + 1.2, MEZZ_Y + 1.35, bz + 0.45, M_CREAM, col_mezz, ink=0.018)
        add_box(f"MezzKioskTop_{bi}", bx - 1.28, MEZZ_Y + 1.35, bz - 0.50, bx + 1.28, MEZZ_Y + 1.48, bz + 0.50, M_COBALT, col_mezz, ink=0.014)
        add_col_box("crate", "concrete", bx - 1.25, MEZZ_Y, bz - 0.48, bx + 1.25, MEZZ_Y + 1.48, bz + 0.48)

    # HERO MALL BILLBOARDS (Iconic Shopify-Skate Purple-Striped "WATCH THE WORLD / SHOP LIVE" & Live Ticker!)
    # North Mezzanine Overhead Hero Billboard (faces South across the whole atrium: viewer looks North -> left=16.8, right=27.2!)
    add_sign_quad("Billboard_NorthHero", (16.8, 28.9), (27.2, 28.9), 5.65, 8.20, M_BILL_MAIN, col_signs, thickness=0.24, ink=0.024)
    # South Mezzanine Overhead Hero Billboard (faces North across the atrium: viewer looks South -> left=27.2, right=16.8!)
    add_sign_quad("Billboard_SouthHero", (27.2, 7.1), (16.8, 7.1), 5.65, 8.20, M_BILL_MAIN, col_signs, thickness=0.24, ink=0.024)
    # Live Atrium Ticker Boards on West & East Upper Fascia (facing inward into the atrium!)
    add_sign_quad("Ticker_West", (11.25, 14.0), (11.25, 22.0), 6.20, 7.65, M_BILL_TICK, col_signs, thickness=0.16, ink=0.020)
    add_sign_quad("Ticker_East", (32.75, 22.0), (32.75, 14.0), 6.20, 7.65, M_BILL_TICK, col_signs, thickness=0.16, ink=0.020)

    # 4 Tall Vertical Hanging Atrium Graphic Banners (coral-green & purple-gold — matches step_4.png & final_step_10.png!)
    banner_specs = [
        ("Banner_SW", (13.4, 10.6), (14.4, 10.6), M_BANNER1),
        ("Banner_SE", (29.6, 10.6), (30.6, 10.6), M_BANNER2),
        ("Banner_NW", (13.4, 25.4), (14.4, 25.4), M_BANNER2),
        ("Banner_NE", (29.6, 25.4), (30.6, 25.4), M_BANNER1),
    ]
    for bname, bp0, bp1, bmat in banner_specs:
        add_sign_quad(bname, bp0, bp1, 4.95, 8.25, bmat, col_signs, thickness=0.04, ink=0.014)
        add_pipe(bname + "_Rod", (bp0[0] - 0.1, 8.28, bp0[1]), (bp1[0] + 0.1, 8.28, bp1[1]), 0.035, M_TRIM, col_signs)

    # Festive Crisscrossing Overhead Comic Pennant Bunting Strings across the Skylight Atrium!
    bunting_mats = [M_CORAL, M_GOLD, M_TEAL, M_PURPLE, M_COBALT]
    for bi, (bz0, bz1) in enumerate([(9.5, 14.5), (14.5, 21.5), (21.5, 26.5)]):
        p_a = (11.4, 7.85, bz0)
        p_b = (32.6, 7.85, bz1)
        add_pipe(f"BuntingWire_{bi}", p_a, p_b, 0.018, M_TRIM, col_signs, segs=6)
        n_flags = 14
        for fi in range(1, n_flags):
            t = fi / n_flags
            fx = p_a[0] + (p_b[0] - p_a[0]) * t
            fz = p_a[2] + (p_b[2] - p_a[2]) * t
            sag = math.sin(t * math.pi) * 0.65
            fy = 7.85 - sag
            # Cute triangular pennant flag with dark ink hull
            bm_f = bmesh.new()
            v0 = bm_f.verts.new(vp(fx - 0.24, fy, fz - 0.04))
            v1 = bm_f.verts.new(vp(fx + 0.24, fy, fz + 0.04))
            v2 = bm_f.verts.new(vp(fx, fy - 0.48, fz))
            b0 = bm_f.verts.new(vp(fx - 0.24, fy, fz + 0.02))
            b1 = bm_f.verts.new(vp(fx + 0.24, fy, fz + 0.10))
            b2 = bm_f.verts.new(vp(fx, fy - 0.48, fz + 0.06))
            bm_f.faces.new([v0, v1, v2])
            bm_f.faces.new([b1, b0, b2])
            bm_f.faces.new([v0, b0, b1, v1])
            bm_f.faces.new([v1, b1, b2, v2])
            bm_f.faces.new([v2, b2, b0, v0])
            apply_box_uv(bm_f, uv_scale=1.0)
            create_mesh_obj(f"Pennant_{bi}_{fi}", bm_f, bunting_mats[(fi + bi) % len(bunting_mats)], col_signs, ink_width=0.010)

    # =======================================================================
    # SECTION G: BLENDER WORLD, SUNLIGHT, SHOWCASE CAMERAS & BEAUTY RENDERS
    # =======================================================================
    world = bpy.data.worlds.new("ComicMallWorld")
    scene.world = world
    world.use_nodes = True
    bg = world.node_tree.nodes.get("Background")
    if bg:
        bg.inputs["Color"].default_value = (0.31, 0.76, 0.97, 1.0)  # Bright sunlit cerulean sky outside skylight!
        bg.inputs["Strength"].default_value = 0.85

    # High afternoon directional sunlight casting sharp cool periwinkle comic shadows through skylight!
    sun_data = bpy.data.lights.new("ComicSun", type="SUN")
    sun_data.energy = 4.6
    sun_data.angle = math.radians(0.5)  # Crisp hard comic shadow edge!
    sun_obj = bpy.data.objects.new("ComicSun", sun_data)
    col_lights.objects.link(sun_obj)
    sun_obj.rotation_euler = (math.radians(34.0), math.radians(22.0), math.radians(-32.0))

    # Gentle overhead fill so shadows stay crisp periwinkle-lavender without washing out the 2-tone cel ramp
    fill_data = bpy.data.lights.new("AtriumSkyFill", type="AREA")
    fill_data.energy = 18.0
    fill_data.size = 16.0
    fill_obj = bpy.data.objects.new("AtriumSkyFill", fill_data)
    col_lights.objects.link(fill_obj)
    fill_obj.location = vp(22.0, 9.2, 18.0)

    # Showcase Cameras (saved inside comic_mall.blend + rendered if renders_dir is passed)
    def add_camera(name, pos_vp, target_vp, lens=28.0):
        cd = bpy.data.cameras.new(name)
        cd.lens = lens
        cd.clip_end = 250.0
        co = bpy.data.objects.new(name, cd)
        col_lights.objects.link(co)
        co.location = vp(*pos_vp)
        direction = vp(*target_vp) - co.location
        co.rotation_euler = direction.to_track_quat("-Z", "Y").to_euler()
        return co

    cam_atrium = add_camera("Cam_Atrium_Hero", (12.4, 5.6, 8.6), (25.5, 2.3, 22.0), lens=24.0)
    cam_shop = add_camera("Cam_KickLab_View", (12.2, 1.9, 14.4), (3.8, 1.5, 12.2), lens=24.0)
    scene.camera = cam_atrium

    # Save the editable Blender 5.2 scene WITH live comic cel shaders active (un-joined, cleanly organized!)
    bpy.ops.wm.save_as_mainfile(filepath=BLEND_PATH)
    print(f"[comic_mall] Saved Blender 5.2 scene -> {BLEND_PATH}", flush=True)

    # Optional crisp Blender EEVEE beauty renders for visual verification!
    if renders_dir:
        os.makedirs(renders_dir, exist_ok=True)
        scene.render.resolution_x = 1280
        scene.render.resolution_y = 720
        scene.render.resolution_percentage = 100
        scene.render.image_settings.file_format = "PNG"
        if hasattr(scene.eevee, "taa_render_samples"):
            scene.eevee.taa_render_samples = 24
        for cam_obj, fname in [(cam_atrium, "blender_comic_mall_atrium.png"), (cam_shop, "blender_comic_mall_shop.png")]:
            scene.camera = cam_obj
            scene.render.filepath = os.path.join(renders_dir, fname)
            bpy.ops.render.render(write_still=True)
            print(f"[comic_mall] Rendered Blender preview -> {scene.render.filepath}", flush=True)

    # -----------------------------------------------------------------------
    # SECTION H: Export Batched Optimized Vectorpoint glTF 2.0 (~42 draw calls!)
    # -----------------------------------------------------------------------
    # Switch material outputs to Principled BSDF cleanly so glTF 2.0 exports
    # exact albedo textures, colors, and alpha modes!
    for m, out, _cel_sock, pbr_sock in mat_registry:
        nt = m.node_tree
        for lnk in list(out.inputs["Surface"].links):
            nt.links.remove(lnk)
        nt.links.new(pbr_sock, out.inputs["Surface"])

    # Merge exported geometry into one lightweight batched mesh per material (keeps comic_mall.blend untouched!)
    by_mat = {}
    for obj in list(bpy.data.objects):
        if obj.type != "MESH" or not obj.data.materials:
            continue
        mat = obj.data.materials[0]
        by_mat.setdefault(mat, []).append(obj)

    batch_objs = []
    for mat, objs in by_mat.items():
        bm_all = bmesh.new()
        for src in objs:
            bm_all.from_mesh(src.data)
        me_b = bpy.data.meshes.new("Batch_" + mat.name)
        bm_all.to_mesh(me_b)
        bm_all.free()
        me_b.materials.append(mat)
        bo = bpy.data.objects.new("Batch_" + mat.name, me_b)
        scene.collection.objects.link(bo)
        batch_objs.append(bo)

    bpy.ops.object.select_all(action="DESELECT")
    for bo in batch_objs:
        bo.select_set(True)

    bpy.ops.export_scene.gltf(
        filepath=GLTF_PATH,
        export_format="GLTF_SEPARATE",
        export_texture_dir="tex",
        export_yup=True,
        export_apply=True,
        export_normals=True,
        export_texcoords=True,
        export_materials="EXPORT",
        export_keep_originals=True,
        use_selection=True,
    )

    # Remove temporary export batch objects so saved comic_mall.blend stays clean
    for bo in batch_objs:
        me_b = bo.data
        bpy.data.objects.remove(bo, do_unlink=True)
        bpy.data.meshes.remove(me_b, do_unlink=True)

    # Post-process glTF JSON: inject asset.extras.toon = true & lit = false, verify tex/ URIs
    with open(GLTF_PATH, "r", encoding="utf-8") as f:
        gdoc = json.load(f)
    gdoc.setdefault("asset", {})["generator"] = "Vectorpoint Blender 5.2 Comic Mall Builder"
    gdoc["asset"]["extras"] = {"lit": False, "toon": True}
    # Ensure every image URI uses clean relative "tex/<filename>"
    for img in gdoc.get("images", []):
        uri = img.get("uri", "").replace("\\", "/")
        base = os.path.basename(uri)
        if base and os.path.isfile(os.path.join(TEX_DIR, base)):
            img["uri"] = f"tex/{base}"
    # Keep solid alphaMode on opaque materials and BLEND on skylight/balustrade glass
    for mat in gdoc.get("materials", []):
        nm = mat.get("name", "")
        if nm in ("Glass_Comic_Skylight", "Glass_Comic_Balustrade"):
            mat["alphaMode"] = "BLEND"
        elif "Ink_Outline" in nm:
            mat["doubleSided"] = False
            mat.setdefault("pbrMetallicRoughness", {})["baseColorFactor"] = [0.008, 0.010, 0.018, 1.0]
    with open(GLTF_PATH, "w", encoding="utf-8") as f:
        json.dump(gdoc, f)
    print(f"[comic_mall] Exported toon glTF -> {GLTF_PATH} ({len(gdoc.get('meshes', []))} meshes, {len(gdoc.get('images', []))} textures)", flush=True)

    # Restore cel shaders on .blend so reopening in Blender shows live comic shading immediately
    for m, out, cel_sock, _pbr_sock in mat_registry:
        nt = m.node_tree
        for lnk in list(out.inputs["Surface"].links):
            nt.links.remove(lnk)
        nt.links.new(cel_sock, out.inputs["Surface"])
    bpy.ops.wm.save_as_mainfile(filepath=BLEND_PATH)

    # -----------------------------------------------------------------------
    # SECTION I: Write Playable Vectorpoint Level File (levels/vp_comic_mall.lvl)
    # -----------------------------------------------------------------------
    os.makedirs(os.path.dirname(LVL_PATH), exist_ok=True)
    with open(LVL_PATH, "w", encoding="utf-8") as f:
        f.write("vectorpoint-level 1\n")
        f.write(f"name {LEVEL_NAME}\n")
        f.write(f"size {W:.3f} {D:.3f}\n")
        f.write("ground tile\n")
        f.write(f"model maps\\{MAP_KEY}\\game\\{MAP_KEY}.gltf\n")
        # CTF Flag (North Terrace) & Extract (South Lobby)
        f.write("flag 22.000 0.000 33.200\n")
        f.write("extract 22.000 0.000 2.800 3.20\n")

        # All exact collision brushes (inModel = model so visual glTF draws cleanly!)
        for (btype, kind, mat, x0, y0, z0, x1, y1, z1, rdir) in col_brushes:
            f.write(f"brush {btype} {kind} {mat} {x0:.3f} {y0:.3f} {z0:.3f} {x1:.3f} {y1:.3f} {z1:.3f} {rdir} 0 model\n")

        # 12 Team A spawns (South Entrance Lobby, facing North +Z = 0 deg)
        spawns_a = [
            (14.5, 0.0, 2.2, 0.0), (16.5, 0.0, 2.2, 0.0), (18.5, 0.0, 2.2, 0.0),
            (25.5, 0.0, 2.2, 0.0), (27.5, 0.0, 2.2, 0.0), (29.5, 0.0, 2.2, 0.0),
            (13.5, 0.0, 4.2, 0.0), (15.5, 0.0, 4.2, 0.0), (17.5, 0.0, 4.2, 0.0),
            (26.5, 0.0, 4.2, 0.0), (28.5, 0.0, 4.2, 0.0), (30.5, 0.0, 4.2, 0.0),
        ]
        for (sx, sy, sz, yaw) in spawns_a:
            f.write(f"spawn T {sx:.3f} {sy:.3f} {sz:.3f} {yaw:.1f}\n")

        # 12 Team B spawns (North Terrace, facing South -Z = 180 deg)
        spawns_b = [
            (14.5, 0.0, 33.8, 180.0), (16.5, 0.0, 33.8, 180.0), (18.5, 0.0, 33.8, 180.0),
            (25.5, 0.0, 33.8, 180.0), (27.5, 0.0, 33.8, 180.0), (29.5, 0.0, 33.8, 180.0),
            (13.5, 0.0, 31.8, 180.0), (15.5, 0.0, 31.8, 180.0), (17.5, 0.0, 31.8, 180.0),
            (26.5, 0.0, 31.8, 180.0), (28.5, 0.0, 31.8, 180.0), (30.5, 0.0, 31.8, 180.0),
        ]
        for (sx, sy, sz, yaw) in spawns_b:
            f.write(f"spawn CT {sx:.3f} {sy:.3f} {sz:.3f} {yaw:.1f}\n")

        # Bomb Sites A (West Atrium / Kick Lab Plaza) & B (East Atrium / Cafe-Arcade Plaza)
        f.write("site A 14.200 0.000 14.500 3.60\n")
        f.write("site B 29.800 0.000 21.500 3.60\n")

        # Strike stations for Vectorpoint vs Humanoids mode
        for (sx, sy, sz, yaw) in [(16.5, 0.0, 29.5, 180.0), (27.5, 0.0, 29.5, 180.0), (6.5, MEZZ_Y, 18.0, 90.0), (37.5, MEZZ_Y, 18.0, -90.0)]:
            f.write(f"station {sx:.3f} {sy:.3f} {sz:.3f} {yaw:.1f}\n")

        # Radar / HUD tactical callouts
        callouts = [
            ("South_Lobby", 10.0, 0.7, 34.0, 6.8),
            ("North_Terrace", 10.0, 29.2, 34.0, 35.3),
            ("Central_Atrium", 11.0, 7.2, 33.0, 28.8),
            ("Kick_Lab", 0.7, 6.5, 10.8, 18.0),
            ("Deck_And_Rail", 0.7, 18.0, 10.8, 29.5),
            ("Brew_And_Bao", 33.2, 6.5, 43.3, 18.0),
            ("Pixel_Arcade", 33.2, 18.0, 43.3, 29.5),
        ]
        for (cname, x0, z0, x1, z1) in callouts:
            f.write(f"callout {cname} {x0:.2f} {z0:.2f} {x1:.2f} {z1:.2f}\n")

        # Mall interior accent lights (for character/weapon illumination inside shops & atrium!)
        mall_lights = [
            (22.0, 7.5, 18.0, 1.00, 0.98, 0.94, 7.0, 18.0),
            (22.0, 6.5, 10.5, 1.00, 0.96, 0.90, 5.5, 14.0),
            (22.0, 6.5, 25.5, 1.00, 0.96, 0.90, 5.5, 14.0),
            (5.5, 3.0, 12.2, 1.00, 0.92, 0.84, 5.0, 11.0),
            (5.5, 3.0, 23.8, 0.86, 0.95, 1.00, 5.0, 11.0),
            (38.5, 3.0, 12.2, 1.00, 0.94, 0.82, 5.0, 11.0),
            (38.5, 3.0, 23.8, 0.90, 0.82, 1.00, 5.5, 11.0),
            (6.0, 7.0, 18.0, 0.98, 0.96, 0.92, 5.0, 13.0),
            (38.0, 7.0, 18.0, 0.98, 0.96, 0.92, 5.0, 13.0),
        ]
        for (lx, ly, lz, r, g, b, inten, rng) in mall_lights:
            f.write(f"light {lx:.2f} {ly:.2f} {lz:.2f} {r:.2f} {g:.2f} {b:.2f} {inten:.1f} {rng:.1f}\n")

    print(f"[comic_mall] Wrote playable Vectorpoint level -> {LVL_PATH} ({len(col_brushes)} collision brushes)", flush=True)


def main():
    # Detect whether we are running inside Blender or system Python
    in_blender = False
    try:
        import bpy  # noqa: F401
        in_blender = True
    except ImportError:
        in_blender = False

    argv = sys.argv
    if "--" in argv:
        argv = argv[argv.index("--") + 1:]
    else:
        argv = argv[1:]

    renders_dir = None
    if "--renders-dir" in argv:
        i = argv.index("--renders-dir")
        if i + 1 < len(argv):
            renders_dir = argv[i + 1]

    if not in_blender:
        generate_comic_textures()
        blender = find_blender()
        if not blender:
            raise RuntimeError("Blender not found. Install Blender 5.x to build comic_mall.blend.")
        cmd = [blender, "--background", "--python", os.path.abspath(__file__), "--"]
        if renders_dir:
            cmd.extend(["--renders-dir", renders_dir])
        print(f"[comic_mall] Launching Blender: {blender}", flush=True)
        res = subprocess.run(cmd)
        if res.returncode != 0:
            sys.exit(res.returncode)
    else:
        run_in_blender(renders_dir=renders_dir)


if __name__ == "__main__":
    main()
