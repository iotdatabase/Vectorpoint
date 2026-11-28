#!/usr/bin/env python3
"""
Vectorpoint Source 2 VPK Map Importer
Converts a compiled Source 2 CS2 .vpk map (e.g. de_dust2.vpk) into a playable Vectorpoint level:
  - models/maps/<key>/game/<key>.gltf + <key>.bin + tex/*.png  (optimized PBR visual model)
  - levels/<key>.lvl                                           (multi-elevation collision, spawns, sites, callouts)

Usage:
  python tools/vpk_import.py "<path/to/map.vpk>" [--game "<cs2/game/csgo>"] [--name "<key>"] [--reuse-raw "<dir>"]
"""

import argparse
import collections
import json
import math
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time

import numpy as np
from PIL import Image

INCH_TO_M = 0.0254
CELL = 0.55          # horizontal collision grid resolution (metres; fine enough for narrow 1.2m doorways)
STEP_QUANT = 0.20    # vertical height quantization for smooth stair/ramp stepping (<< 0.52m kStepHeight)
MAX_STEP_UP = 0.50   # max climbable step per cell (matches Vectorpoint kStepHeight = 0.48m)
MAX_DROP_DOWN = 2.60 # max safe ledge drop-down (e.g. Catwalk, Suicide, Pit, B Window)
PLAYER_H = 1.68      # vertical headroom needed for reachable walkable space
OVERPASS_GAP = 2.25  # min vertical separation between lower and upper walkable floors (e.g. CT Spawn / Catwalk)

SKIP_MAT_SUBSTRS = (
    'tools', 'nodraw', 'clip', 'trigger', 'sky', 'fog', 'lightshaft',
    'wires', 'wire_', 'cable', 'rope', 'decal_shadow', 'water_lod',
    'invisible', 'occlusion', 'hint', 'skip', 'areaportal', 'origin',
    'black_unlit', 'black_matte', 'steam_', 'smoke_', 'sunbeam', 'godray',
    'volumetric', 'dust_001',
)

NON_COLLIDE_MAT_SUBSTRS = (
    'foliage', 'palm', 'frond', 'leaf', 'leaves', 'plant', 'bush', 'ivy', 'grass',
    'decal', 'spray', 'poster', 'sign', 'graffiti', 'overlay', 'cloth', 'tarp',
    'curtain', 'flag', 'banner', 'paper', 'trash', 'bottle', 'can_', 'bird',
    'wire', 'cable', 'rope', 'light', 'lamp', 'bulb', 'glow', 'glass', 'window_bars',
    'antenna', 'dish', 'chain', 'clothes', 'carpet', 'rug', 'mat_', 'shadow',
)

def log(msg):
    print(f"[vpk_import] {msg}", flush=True)


def find_repo_root():
    here = os.path.dirname(os.path.abspath(__file__))
    return os.path.dirname(here)


def find_cs2_game_dir(explicit=None):
    if explicit and os.path.isdir(explicit):
        return explicit
    candidates = [
        r"D:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive\game\csgo",
        r"C:\Program Files (x86)\Steam\steamapps\common\Counter-Strike Global Offensive\game\csgo",
        r"C:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive\game\csgo",
        r"E:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive\game\csgo",
        r"F:\SteamLibrary\steamapps\common\Counter-Strike Global Offensive\game\csgo",
    ]
    # Also scan Steam libraryfolders.vdf if present
    vdf = r"C:\Program Files (x86)\Steam\steamapps\libraryfolders.vdf"
    if os.path.isfile(vdf):
        try:
            txt = open(vdf, "r", encoding="utf-8", errors="replace").read()
            for m in re.finditer(r'"path"\s+"([^"]+)"', txt):
                lib = m.group(1).replace("\\\\", "\\")
                candidates.append(os.path.join(lib, "steamapps", "common", "Counter-Strike Global Offensive", "game", "csgo"))
        except Exception:
            pass
    for c in candidates:
        if os.path.isfile(os.path.join(c, "gameinfo.gi")) or os.path.isfile(os.path.join(c, "pak01_dir.vpk")):
            return c
    return None


def scan_vpk_tree(vpk_path):
    """Read VPK v1/v2 directory tree to find world.vwrld_c and default_ents.vents_c paths."""
    worlds = []
    ents = []
    with open(vpk_path, "rb") as f:
        hdr = f.read(12)
        if len(hdr) < 12:
            raise RuntimeError("File is too small to be a valid VPK archive.")
        sig, ver, tree_sz = struct.unpack("<III", hdr)
        if sig != 0x55AA1234:
            raise RuntimeError(f"Not a valid VPK file (bad magic 0x{sig:08x}).")
        if ver == 2:
            f.read(16)

        def rstr():
            buf = bytearray()
            while True:
                c = f.read(1)
                if not c or c == b"\x00":
                    return buf.decode("utf-8", "replace")
                buf += c

        while True:
            ext = rstr()
            if not ext:
                break
            while True:
                path = rstr()
                if not path:
                    break
                while True:
                    name = rstr()
                    if not name:
                        break
                    crc, pre, arch, off, sz, term = struct.unpack("<IHHIIH", f.read(18))
                    if pre:
                        f.read(pre)
                    full = (path + "/" if path != " " else "") + name + "." + ext
                    lo = full.lower()
                    if lo.endswith(".vwrld_c"):
                        worlds.append(full)
                    elif lo.endswith(".vents_c"):
                        ents.append(full)
    return worlds, ents


def parse_vec(s):
    nums = [float(x) for x in re.findall(r"-?\d+(?:\.\d+)?(?:[eE][+-]?\d+)?", s or "")]
    return nums if len(nums) >= 3 else None


def parse_entities(ent_path):
    if not ent_path or not os.path.isfile(ent_path):
        return []
    txt = open(ent_path, "r", encoding="utf-8", errors="replace").read()
    blocks = re.split(r"^====\d+====\s*$", txt, flags=re.M)
    ents = []
    for b in blocks:
        e = {}
        for line in b.strip().splitlines():
            m = re.match(r"^(\S+)\s+(.*)$", line.strip())
            if m:
                k, v = m.group(1), m.group(2).strip()
                if len(v) >= 2 and v[0] == '"' and v[-1] == '"':
                    v = v[1:-1]
                e[k] = v
        if "classname" in e:
            ents.append(e)
    return ents


def quat_to_mat3(q):
    x, y, z, w = q
    return np.array([
        [1 - 2*(y*y + z*z), 2*(x*y - z*w),     2*(x*z + y*w)],
        [2*(x*y + z*w),     1 - 2*(x*x + z*z), 2*(y*z - x*w)],
        [2*(x*z - y*w),     2*(y*z + x*w),     1 - 2*(x*x + y*y)],
    ], dtype=np.float64)


def node_local_mat(node):
    if "matrix" in node:
        return np.array(node["matrix"], dtype=np.float64).reshape(4, 4).T
    M = np.eye(4, dtype=np.float64)
    if "scale" in node:
        sx, sy, sz = node["scale"]
        M = M @ np.diag([sx, sy, sz, 1.0])
    if "rotation" in node:
        R = np.eye(4, dtype=np.float64)
        R[:3, :3] = quat_to_mat3(node["rotation"])
        M = R @ M
    if "translation" in node:
        tx, ty, tz = node["translation"]
        T = np.eye(4, dtype=np.float64)
        T[:3, 3] = [tx, ty, tz]
        M = T @ M
    return M


def read_accessor(g, raw, idx):
    acc = g["accessors"][idx]
    bv = g["bufferViews"][acc["bufferView"]]
    off = bv.get("byteOffset", 0) + acc.get("byteOffset", 0)
    cnt = acc["count"]
    ctype = acc["componentType"]
    dtype_map = {5120: "<i1", 5121: "<u1", 5122: "<i2", 5123: "<u2", 5125: "<u4", 5126: "<f4"}
    ncomp_map = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}
    dt = dtype_map[ctype]
    nc = ncomp_map[acc["type"]]
    stride = bv.get("byteStride", 0)
    item_sz = np.dtype(dt).itemsize * nc
    if stride and stride != item_sz:
        # Strided view
        buf = np.frombuffer(raw, dtype=np.uint8, count=stride * cnt, offset=off).reshape(cnt, stride)
        arr = np.frombuffer(np.ascontiguousarray(buf[:, :item_sz]).tobytes(), dtype=dt).reshape(cnt, nc)
    else:
        arr = np.frombuffer(raw, dtype=dt, count=cnt * nc, offset=off).reshape(cnt, nc)
    return arr.reshape(-1) if nc == 1 else arr


def src_to_vp_raw(sx_in, sy_in, sz_in):
    """Source 2 (X east, Y north, Z up) inches -> Vectorpoint pre-shift (X east, Y up, Z north) metres."""
    return (sx_in * INCH_TO_M, sz_in * INCH_TO_M, sy_in * INCH_TO_M)


def gltf_to_vp_raw(pts):
    """VRF glTF (X=srcY, Y=srcZ, Z=-srcX) -> Vectorpoint pre-shift (X=srcX=-Z, Y=srcZ=Y, Z=srcY=X). det = +1."""
    out = np.empty_like(pts)
    out[:, 0] = -pts[:, 2]
    out[:, 1] = pts[:, 1]
    out[:, 2] = pts[:, 0]
    return out


def largest_rects(mask, min_area=1):
    """Greedy largest-rectangle decomposition of a 2D bool/uint8 grid (nz, nx)."""
    m = mask.astype(np.uint8).copy()
    nz, nx = m.shape
    rects = []
    while m.any():
        H = np.zeros((nz, nx), dtype=np.int32)
        H[0] = m[0]
        for z in range(1, nz):
            H[z] = np.where(m[z] > 0, H[z - 1] + 1, 0)
        best_a = 0
        bz0 = bz1 = bx0 = bx1 = 0
        for z in range(nz):
            row = H[z]
            if int(row.max()) * nx <= best_a:
                continue
            stack = []
            for x in range(nx + 1):
                h = int(row[x]) if x < nx else 0
                start = x
                while stack and stack[-1][1] >= h:
                    s0, sh = stack.pop()
                    area = sh * (x - s0)
                    if area > best_a:
                        best_a = area
                        bz0, bz1, bx0, bx1 = z - sh + 1, z + 1, s0, x
                    start = s0
                stack.append((start, h))
        if best_a == 0:
            break
        m[bz0:bz1, bx0:bx1] = 0
        if best_a >= min_area:
            rects.append((bz0, bz1, bx0, bx1))
    return rects


def should_skip_visual_mat(name):
    lo = (name or "").lower()
    return any(s in lo for s in SKIP_MAT_SUBSTRS)


def is_non_collide_mat(name):
    lo = (name or "").lower()
    return any(s in lo for s in NON_COLLIDE_MAT_SUBSTRS)


def convert_vpk(vpk_path, map_key=None, cs2_game=None, repo_root=None, reuse_raw=None):
    t0 = time.time()
    repo_root = repo_root or find_repo_root()
    vpk_path = os.path.abspath(vpk_path)
    if not os.path.isfile(vpk_path):
        raise FileNotFoundError(f"VPK not found: {vpk_path}")

    if not map_key:
        stem = os.path.splitext(os.path.basename(vpk_path))[0].lower()
        clean = re.sub(r"[^a-z0-9_]+", "_", stem).strip("_") or "imported"
        clean = re.sub(r"^(de|cs|ar|aim|fy|gd|dz)_", "", clean)
        map_key = clean if clean.startswith("vp_") else f"vp_{clean}"
    else:
        clean = re.sub(r"[^a-z0-9_]+", "_", map_key.lower()).strip("_") or "imported"
        map_key = clean if clean.startswith("vp_") else f"vp_{clean}"

    vrf_cli = os.path.join(repo_root, "tools", "vrf", "Source2Viewer-CLI.exe")
    if not os.path.isfile(vrf_cli):
        raise RuntimeError(f"Source2Viewer-CLI.exe not found at {vrf_cli}")

    cs2_game = find_cs2_game_dir(cs2_game)
    log(f"Importing '{vpk_path}' -> key='{map_key}' (CS2 game dir: {cs2_game or 'none'})")

    # 1. Inspect VPK tree & decompile via Source2Viewer-CLI
    temp_dir = None
    if reuse_raw and os.path.isdir(reuse_raw) and os.path.isfile(os.path.join(reuse_raw, f"{map_key}.gltf")):
        raw_dir = reuse_raw
        gltf_raw_path = os.path.join(raw_dir, f"{map_key}.gltf")
        ent_raw_path = os.path.join(raw_dir, "default_ents.txt")
        log(f"Reusing pre-decompiled raw assets in {raw_dir}")
    else:
        worlds, ent_files = scan_vpk_tree(vpk_path)
        if not worlds:
            raise RuntimeError("No Source 2 compiled world (.vwrld_c) found inside this VPK.")
        world_file = sorted(worlds, key=lambda s: ("skybox" in s.lower(), len(s)))[0]
        ent_file = sorted(ent_files, key=lambda s: ("default" not in s.lower(), len(s)))[0] if ent_files else None
        log(f"Found world='{world_file}', entities='{ent_file}'")

        temp_dir = tempfile.mkdtemp(prefix="vp_vpk_")
        raw_dir = temp_dir
        gltf_raw_path = os.path.join(raw_dir, f"{map_key}.gltf")
        ent_raw_path = os.path.join(raw_dir, "default_ents.txt")
        game_args = ["--game", cs2_game] if cs2_game else []

        if ent_file:
            cmd_ent = [vrf_cli, "-i", vpk_path, *game_args, "-f", ent_file, "-d", "-o", ent_raw_path, "-q"]
            subprocess.run(cmd_ent, check=False)

        cmd_gltf = [
            vrf_cli, "-i", vpk_path, *game_args,
            "-f", world_file, "-o", gltf_raw_path,
            "--gltf_export_format", "gltf",
            "--gltf_export_materials",
            "--gltf_textures_adapt",
            "--threads", "8", "-q",
        ]
        log("Running Source2Viewer-CLI world export to glTF...")
        res = subprocess.run(cmd_gltf, capture_output=True, text=True)
        if not os.path.isfile(gltf_raw_path):
            raise RuntimeError(f"Source2Viewer-CLI failed to export glTF (rc={res.returncode}): {res.stderr[:400]}")

    try:
        # 2. Parse entities (spawns, places/bombsites, minimap boundary, lights)
        ents = parse_entities(ent_raw_path)
        spawns_t_raw = []
        spawns_ct_raw = []
        places_raw = collections.defaultdict(list)
        minimap_pts = []
        lights_raw = []

        for e in ents:
            cn = e.get("classname", "")
            org = parse_vec(e.get("origin"))
            ang = parse_vec(e.get("angles"))
            yaw_deg = ang[1] if ang else 0.0
            vp_yaw = math.radians(90.0 - yaw_deg)
            if cn == "info_player_terrorist" and org:
                p = src_to_vp_raw(*org)
                spawns_t_raw.append((p[0], p[1], p[2], vp_yaw))
            elif cn == "info_player_counterterrorist" and org:
                p = src_to_vp_raw(*org)
                spawns_ct_raw.append((p[0], p[1], p[2], vp_yaw))
            elif cn == "env_cs_place" and org and e.get("place_name"):
                places_raw[e["place_name"]].append(src_to_vp_raw(*org))
            elif cn == "cs_minimap_boundary" and org:
                minimap_pts.append(src_to_vp_raw(*org))
            elif cn in ("light_omni2", "light_rect") and org:
                col = parse_vec(e.get("color")) or [255.0, 240.0, 210.0]
                lights_raw.append((src_to_vp_raw(*org), [c / 255.0 for c in col[:3]]))

        log(f"Parsed entities: {len(spawns_t_raw)} T spawns, {len(spawns_ct_raw)} CT spawns, {len(places_raw)} callout places, {len(minimap_pts)} boundary pts")

        # 3. Determine playable bounds (in pre-shift VP metres)
        ref_pts = []
        for s in spawns_t_raw + spawns_ct_raw:
            ref_pts.append((s[0], s[1], s[2]))
        for plist in places_raw.values():
            ref_pts.extend(plist)
        ref_pts.extend(minimap_pts)

        # Load glTF JSON & binary
        g = json.load(open(gltf_raw_path, "r", encoding="utf-8"))
        bin_uri = g["buffers"][0]["uri"]
        raw_bin = open(os.path.join(raw_dir, bin_uri), "rb").read()
        nodes = g.get("nodes", [])
        meshes = g.get("meshes", [])
        materials = g.get("materials", [])
        textures = g.get("textures", [])
        images = g.get("images", [])

        # Walk scene hierarchy to collect (mesh_idx, world_mat4)
        mesh_instances = []
        scene_roots = g.get("scenes", [{}])[0].get("nodes", list(range(len(nodes))))

        def walk_node(ni, parent_m):
            n = nodes[ni]
            M = parent_m @ node_local_mat(n)
            if "mesh" in n:
                mesh_instances.append((n["mesh"], M, n.get("name", "")))
            for ch in n.get("children", []):
                walk_node(ch, M)

        ident = np.eye(4, dtype=np.float64)
        for rn in scene_roots:
            walk_node(rn, ident)
        log(f"Loaded glTF: {len(mesh_instances)} mesh instances, {len(materials)} materials, {len(images)} images")

        if ref_pts:
            ref_arr = np.array(ref_pts, dtype=np.float64)
            play_min_x = float(ref_arr[:, 0].min()) - 6.0
            play_max_x = float(ref_arr[:, 0].max()) + 6.0
            play_min_z = float(ref_arr[:, 2].min()) - 6.0
            play_max_z = float(ref_arr[:, 2].max()) + 6.0
            play_min_y = float(ref_arr[:, 1].min()) - 2.5
            play_max_y = float(ref_arr[:, 1].max()) + 14.0
        else:
            # Fallback to mesh bounds
            all_b = []
            for mi, M, _ in mesh_instances:
                for pr in meshes[mi]["primitives"]:
                    ai = pr["attributes"].get("POSITION")
                    if ai is not None:
                        acc = g["accessors"][ai]
                        if "min" in acc and "max" in acc:
                            pts = np.array([acc["min"], acc["max"]], dtype=np.float64)
                            all_b.append(gltf_to_vp_raw(pts))
            all_b = np.vstack(all_b)
            play_min_x, play_min_y, play_min_z = [float(x) for x in all_b.min(axis=0)]
            play_max_x, play_max_y, play_max_z = [float(x) for x in all_b.max(axis=0)]

        # Shift so playable bounds sit cleanly in positive quadrant [2..width-2, 0.6..height, 2..depth-2]
        shift_x = -play_min_x + 2.0
        shift_z = -play_min_z + 2.0
        # We refine shift_y after inspecting actual floor heights under spawns/places!
        shift_y = -play_min_y + 0.8
        map_w = math.ceil((play_max_x - play_min_x) + 4.0)
        map_d = math.ceil((play_max_z - play_min_z) + 4.0)
        vis_pad = 28.0  # Keep scenic skyline/walls within 28m outside playable bounds

        # 4. Extract visual & collision triangles (in VP coordinates with shift_x, shift_z; shift_y finalized right after)
        # Group visual geometry by material index for fast batched rendering!
        mat_batches = collections.defaultdict(lambda: {"pos": [], "nrm": [], "uv": [], "idx": [], "vcount": 0})
        col_tri_v0 = []
        col_tri_v1 = []
        col_tri_v2 = []

        skipped_mats = 0
        kept_tris = 0
        for mi, M, node_name in mesh_instances:
            nlo = node_name.lower()
            if "skybox" in nlo or "lightshaft" in nlo or "dust_wires" in nlo:
                continue
            is_ident = np.allclose(M, ident, atol=1e-5)
            R3 = M[:3, :3]
            if not is_ident:
                try:
                    N3 = np.linalg.inv(R3).T
                except np.linalg.LinAlgError:
                    N3 = R3
            else:
                N3 = None

            for pr in meshes[mi]["primitives"]:
                if pr.get("mode", 4) != 4:
                    continue
                mat_i = pr.get("material", -1)
                mat_name = materials[mat_i].get("name", "") if 0 <= mat_i < len(materials) else ""
                if should_skip_visual_mat(mat_name):
                    skipped_mats += 1
                    continue

                attrs = pr["attributes"]
                if "POSITION" not in attrs or "indices" not in pr:
                    continue
                pos_acc = g["accessors"][attrs["POSITION"]]
                # Quick AABB cull against visual margin (when identity transform)
                if is_ident and "min" in pos_acc and "max" in pos_acc:
                    b0 = gltf_to_vp_raw(np.array([pos_acc["min"], pos_acc["max"]], dtype=np.float64))
                    bmin = b0.min(axis=0)
                    bmax = b0.max(axis=0)
                    if (bmax[0] < play_min_x - vis_pad or bmin[0] > play_max_x + vis_pad or
                        bmax[2] < play_min_z - vis_pad or bmin[2] > play_max_z + vis_pad):
                        continue

                idx = read_accessor(g, raw_bin, pr["indices"]).astype(np.uint32)
                if len(idx) < 3:
                    continue

                # CRITICAL: Source 2 fragment meshes share huge vertex buffers across many primitives!
                # Compact to ONLY the vertices referenced by this primitive (30x smaller .bin!).
                u_verts, inv_idx = np.unique(idx, return_inverse=True)
                pos = read_accessor(g, raw_bin, attrs["POSITION"])[u_verts].astype(np.float64)
                if not is_ident:
                    pos = (pos @ R3.T) + M[:3, 3]
                pos = gltf_to_vp_raw(pos)

                # Post-transform AABB cull
                pmin = pos.min(axis=0)
                pmax = pos.max(axis=0)
                if (pmax[0] < play_min_x - vis_pad or pmin[0] > play_max_x + vis_pad or
                    pmax[2] < play_min_z - vis_pad or pmin[2] > play_max_z + vis_pad):
                    continue

                idx = inv_idx.astype(np.uint32)

                if "NORMAL" in attrs:
                    nrm = read_accessor(g, raw_bin, attrs["NORMAL"])[u_verts].astype(np.float64)
                    if not is_ident:
                        nrm = nrm @ N3.T
                    nrm = gltf_to_vp_raw(nrm)
                    nl = np.linalg.norm(nrm, axis=1, keepdims=True)
                    nrm = np.where(nl > 1e-6, nrm / np.maximum(nl, 1e-6), np.array([0.0, 1.0, 0.0]))
                else:
                    nrm = np.zeros_like(pos)
                    nrm[:, 1] = 1.0

                if "TEXCOORD_0" in attrs:
                    uv = read_accessor(g, raw_bin, attrs["TEXCOORD_0"])[u_verts].astype(np.float32)
                else:
                    uv = np.zeros((len(pos), 2), dtype=np.float32)

                # Shift XZ immediately (Y shifted after finalizing floor min)
                pos_s = pos.astype(np.float32)
                pos_s[:, 0] += shift_x
                pos_s[:, 2] += shift_z

                # Merge primitives that share the same texture/alpha signature to keep draw calls lean!
                rm = materials[mat_i] if 0 <= mat_i < len(materials) else {}
                pbr_m = rm.get("pbrMetallicRoughness", {})
                alb_ti = pbr_m.get("baseColorTexture", {}).get("index", -1)
                nrm_ti = rm.get("normalTexture", {}).get("index", -1)
                orm_ti = pbr_m.get("metallicRoughnessTexture", {}).get("index", -1)
                alb_si = textures[alb_ti].get("source", -1) if 0 <= alb_ti < len(textures) else -1
                nrm_si = textures[nrm_ti].get("source", -1) if 0 <= nrm_ti < len(textures) else -1
                orm_si = textures[orm_ti].get("source", -1) if 0 <= orm_ti < len(textures) else -1
                amode = rm.get("alphaMode", "OPAQUE")
                batch_key = (alb_si, nrm_si, orm_si, amode) if alb_si >= 0 else (-1, mat_i, -1, amode)

                b = mat_batches[batch_key]
                if "raw_mi" not in b:
                    b["raw_mi"] = mat_i
                base_v = b["vcount"]
                b["pos"].append(pos_s)
                b["nrm"].append(nrm.astype(np.float32))
                b["uv"].append(uv)
                b["idx"].append(idx + np.uint32(base_v))
                b["vcount"] += len(pos_s)
                kept_tris += len(idx) // 3

                # Collect solid collision triangles inside playable bounds
                if amode == "OPAQUE" and not is_non_collide_mat(mat_name):
                    if not (pmax[0] < play_min_x or pmin[0] > play_max_x or pmax[2] < play_min_z or pmin[2] > play_max_z):
                        tris_i = idx.reshape(-1, 3)
                        col_tri_v0.append(pos_s[tris_i[:, 0]])
                        col_tri_v1.append(pos_s[tris_i[:, 1]])
                        col_tri_v2.append(pos_s[tris_i[:, 2]])

        log(f"Batched visual geometry: {len(mat_batches)} materials, {kept_tris:,} triangles (skipped {skipped_mats} tool/wire prims)")
        if not col_tri_v0:
            raise RuntimeError("No solid collision geometry found in playable bounds.")

        tv0 = np.vstack(col_tri_v0)
        tv1 = np.vstack(col_tri_v1)
        tv2 = np.vstack(col_tri_v2)

        # Refine shift_y using actual lowest walkable floor triangle inside playable area!
        e1 = tv1 - tv0
        e2 = tv2 - tv0
        tn = np.cross(e1, e2)
        tlen = np.linalg.norm(tn, axis=1)
        valid_t = tlen > 1e-5
        tv0, tv1, tv2, tn, tlen = tv0[valid_t], tv1[valid_t], tv2[valid_t], tn[valid_t], tlen[valid_t]
        ny = tn[:, 1] / tlen

        # Walkable surfaces: strictly upward-facing horizontal/sloped floors (ny >= 0.55); downward ceilings (ny <= -0.55) ignored!
        walk_mask = ny >= 0.55
        w_min_x = np.minimum(np.minimum(tv0[walk_mask, 0], tv1[walk_mask, 0]), tv2[walk_mask, 0])
        w_max_x = np.maximum(np.maximum(tv0[walk_mask, 0], tv1[walk_mask, 0]), tv2[walk_mask, 0])
        w_min_z = np.minimum(np.minimum(tv0[walk_mask, 2], tv1[walk_mask, 2]), tv2[walk_mask, 2])
        w_max_z = np.maximum(np.maximum(tv0[walk_mask, 2], tv1[walk_mask, 2]), tv2[walk_mask, 2])
        w_y_avg = (tv0[walk_mask, 1] + tv1[walk_mask, 1] + tv2[walk_mask, 1]) / 3.0

        # Shift Y so lowest playable floor near spawns/places is at +0.60m (never below y=0!)
        if ref_pts:
            # Find lowest spawn/place Y minus 2.0m (to accommodate Pit below CT spawn)
            min_ref_y = min(p[1] for p in ref_pts)
            low_floors = w_y_avg[(w_y_avg >= min_ref_y - 3.0) & (w_y_avg <= min_ref_y + 10.0)]
            base_y = float(np.percentile(low_floors, 1)) if len(low_floors) else (min_ref_y - 2.0)
        else:
            base_y = float(np.percentile(w_y_avg, 2))
        shift_y = -base_y + 0.60
        log(f"Map dimensions: {map_w}m x {map_d}m, shift=({shift_x:.2f}, {shift_y:.2f}, {shift_z:.2f})")

        # Apply shift_y to collision triangles & visual batches
        tv0[:, 1] += shift_y
        tv1[:, 1] += shift_y
        tv2[:, 1] += shift_y
        w_y_avg = w_y_avg + shift_y
        for b in mat_batches.values():
            for p_arr in b["pos"]:
                p_arr[:, 1] += shift_y

        # Transform entities into final VP coordinates
        spawns_t = [(x + shift_x, y + shift_y, z + shift_z, yaw) for (x, y, z, yaw) in spawns_t_raw]
        spawns_ct = [(x + shift_x, y + shift_y, z + shift_z, yaw) for (x, y, z, yaw) in spawns_ct_raw]
        places = {k: [(x + shift_x, y + shift_y, z + shift_z) for (x, y, z) in pts] for k, pts in places_raw.items()}
        lights = [((p[0] + shift_x, p[1] + shift_y, p[2] + shift_z), col) for (p, col) in lights_raw]

        # 5. Build Multi-Layer Playable Collision Grid (0.50 m cells, up to 2 walkable floor layers + walls/crates!)
        nx = int(math.ceil(map_w / CELL))
        nz = int(math.ceil(map_d / CELL))
        log(f"Building multi-elevation collision grid ({nx} x {nz} cells @ {CELL}m)...")

        # Per-cell lists of floor heights and blocking wall vertical intervals
        floor_cells = [[[] for _ in range(nx)] for _ in range(nz)]
        wall_cells = [[[] for _ in range(nx)] for _ in range(nz)]

        # Rasterize walkable triangles (exact barycentric sample at cell centers for crisp height accuracy!)
        w_v0 = tv0[walk_mask]
        w_v1 = tv1[walk_mask]
        w_v2 = tv2[walk_mask]
        for i in range(len(w_v0)):
            x0, y0, z0 = float(w_v0[i, 0]), float(w_v0[i, 1]), float(w_v0[i, 2])
            x1, y1, z1 = float(w_v1[i, 0]), float(w_v1[i, 1]), float(w_v1[i, 2])
            x2, y2, z2 = float(w_v2[i, 0]), float(w_v2[i, 1]), float(w_v2[i, 2])
            if max(y0, y1, y2) < -0.5 or min(y0, y1, y2) > 22.0:
                continue
            ix0 = max(0, int(math.floor(min(x0, x1, x2) / CELL)))
            ix1 = min(nx - 1, int(math.floor(max(x0, x1, x2) / CELL)))
            iz0 = max(0, int(math.floor(min(z0, z1, z2) / CELL)))
            iz1 = min(nz - 1, int(math.floor(max(z0, z1, z2) / CELL)))
            denom = (z1 - z2) * (x0 - x2) + (x2 - x1) * (z0 - z2)
            if abs(denom) < 1e-6:
                continue
            inv_d = 1.0 / denom
            if ix0 == ix1 and iz0 == iz1:
                floor_cells[iz0][ix0].append((y0 + y1 + y2) / 3.0)
                continue
            for iz in range(iz0, iz1 + 1):
                cz = (iz + 0.5) * CELL
                row = floor_cells[iz]
                for ix in range(ix0, ix1 + 1):
                    cx = (ix + 0.5) * CELL
                    u = ((z1 - z2) * (cx - x2) + (x2 - x1) * (cz - z2)) * inv_d
                    if u < -0.15 or u > 1.15:
                        continue
                    v = ((z2 - z0) * (cx - x2) + (x0 - x2) * (cz - z2)) * inv_d
                    if v < -0.15 or u + v > 1.15:
                        continue
                    w = 1.0 - u - v
                    hy = u * y0 + v * y1 + w * y2
                    row[ix].append(hy)

        # Rasterize vertical wall/obstacle triangles (|ny| < 0.55; downward ceilings are NOT walls!)
        wall_mask = np.abs(ny) < 0.55
        wl_v0 = tv0[wall_mask]
        wl_v1 = tv1[wall_mask]
        wl_v2 = tv2[wall_mask]
        for i in range(len(wl_v0)):
            x0, y0, z0 = float(wl_v0[i, 0]), float(wl_v0[i, 1]), float(wl_v0[i, 2])
            x1, y1, z1 = float(wl_v1[i, 0]), float(wl_v1[i, 1]), float(wl_v1[i, 2])
            x2, y2, z2 = float(wl_v2[i, 0]), float(wl_v2[i, 1]), float(wl_v2[i, 2])
            ymn = min(y0, y1, y2)
            ymx = max(y0, y1, y2)
            # Skip short stair risers / curbs below step height so staircases never seal off
            if ymx < 0.0 or ymn > 18.0 or (ymx - ymn) < 0.42:
                continue
            ix0 = max(0, int(math.floor(min(x0, x1, x2) / CELL)))
            ix1 = min(nx - 1, int(math.floor(max(x0, x1, x2) / CELL)))
            iz0 = max(0, int(math.floor(min(z0, z1, z2) / CELL)))
            iz1 = min(nz - 1, int(math.floor(max(z0, z1, z2) / CELL)))
            # Sample edges along XZ so diagonal walls don't flood their entire bounding box!
            if (ix1 - ix0) <= 1 and (iz1 - iz0) <= 1:
                for iz in range(iz0, iz1 + 1):
                    for ix in range(ix0, ix1 + 1):
                        wall_cells[iz][ix].append((ymn, ymx))
            else:
                for (ax, az, bx, bz) in ((x0, z0, x1, z1), (x1, z1, x2, z2), (x2, z2, x0, z0)):
                    dist = math.hypot(bx - ax, bz - az)
                    steps = max(1, int(math.ceil(dist / (CELL * 0.5))))
                    for s in range(steps + 1):
                        f = s / steps
                        ix = max(0, min(nx - 1, int((ax + (bx - ax) * f) / CELL)))
                        iz = max(0, min(nz - 1, int((az + (bz - az) * f) / CELL)))
                        wall_cells[iz][ix].append((ymn, ymx))

        # Cluster each cell's floor hits into up to 3 distinct floor layers separated by >= OVERPASS_GAP.
        # When two upward faces are closer than OVERPASS_GAP (e.g. a subfloor/foundation under a ramp or stair),
        # there isn't headroom to stand on the lower face, so the HIGHER face replaces it as the walkable top!
        LAYERS = 3
        floor_y = np.full((LAYERS, nz, nx), np.nan, dtype=np.float32)
        for iz in range(nz):
            for ix in range(nx):
                hs = floor_cells[iz][ix]
                if not hs:
                    continue
                hs.sort()
                clusters = []
                cur = [hs[0]]
                for h in hs[1:]:
                    if h - cur[-1] <= 0.45:
                        cur.append(h)
                    else:
                        clusters.append(cur[-1])
                        cur = [h]
                clusters.append(cur[-1])
                kept = [clusters[0]]
                for c in clusters[1:]:
                    if c - kept[-1] >= OVERPASS_GAP:
                        kept.append(c)
                    else:
                        kept[-1] = c
                for li in range(min(LAYERS, len(kept))):
                    floor_y[li, iz, ix] = kept[li]

        def cell_has_blocking_wall(ix, iz, y_bot, y_top):
            for (ymn, ymx) in wall_cells[iz][ix]:
                if ymx > y_bot and ymn < y_top:
                    # Ignore thin tiny curbs (< 0.35m) below step height
                    if ymx <= y_bot + 0.08:
                        continue
                    return True
            return False

        # 3D reachability flood-fill from ALL T spawns, CT spawns, and env_cs_place seeds!
        reachable = np.zeros((LAYERS, nz, nx), dtype=bool)
        q = collections.deque()

        def seed_point(px, py, pz, radius=3):
            cx = max(0, min(nx - 1, int(px / CELL)))
            cz = max(0, min(nz - 1, int(pz / CELL)))
            best = None
            best_d = 1e9
            for dz in range(-radius, radius + 1):
                for dx in range(-radius, radius + 1):
                    ix, iz = cx + dx, cz + dz
                    if ix < 0 or ix >= nx or iz < 0 or iz >= nz:
                        continue
                    for li in range(LAYERS):
                        hy = floor_y[li, iz, ix]
                        if math.isnan(hy):
                            continue
                        dy = abs(float(hy) - py)
                        if dy < 2.2:
                            d = dy + 0.3 * math.hypot(dx, dz)
                            if d < best_d:
                                best_d = d
                                best = (li, iz, ix)
            if best and not reachable[best]:
                reachable[best] = True
                q.append(best)

        for (x, y, z, _) in spawns_t + spawns_ct:
            seed_point(x, y, z, 3)
        for plist in places.values():
            for (x, y, z) in plist:
                seed_point(x, y, z, 3)

        if not q:
            # Fallback: seed from center floor cell
            ys = np.argwhere(~np.isnan(floor_y[0]))
            if len(ys):
                mid = ys[len(ys) // 2]
                reachable[0, mid[0], mid[1]] = True
                q.append((0, int(mid[0]), int(mid[1])))

        while q:
            li, iz, ix = q.popleft()
            h0 = float(floor_y[li, iz, ix])
            for (dz, dx) in ((1, 0), (-1, 0), (0, 1), (0, -1)):
                jz, jx = iz + dz, ix + dx
                if jz < 0 or jz >= nz or jx < 0 or jx >= nx:
                    continue
                for nli in range(LAYERS):
                    if reachable[nli, jz, jx]:
                        continue
                    h1 = floor_y[nli, jz, jx]
                    if math.isnan(h1):
                        continue
                    h1 = float(h1)
                    dy = h1 - h0
                    if dy > MAX_STEP_UP or dy < -MAX_DROP_DOWN:
                        continue
                    # Check if a solid vertical wall stands inside destination cell blocking torso
                    y_chk_bot = max(h0, h1) + MAX_STEP_UP + 0.08
                    y_chk_top = min(h0, h1) + PLAYER_H - 0.18
                    if y_chk_top > y_chk_bot and cell_has_blocking_wall(jx, jz, y_chk_bot, y_chk_top):
                        continue
                    # Check ceiling clearance if an upper layer sits right above lower layer
                    if nli + 1 < LAYERS and not math.isnan(floor_y[nli + 1, jz, jx]):
                        if float(floor_y[nli + 1, jz, jx]) - h1 < 1.75:
                            continue
                    reachable[nli, jz, jx] = True
                    q.append((nli, jz, jx))

        # Fill isolated 1-cell holes inside reachable walkable space (door thresholds / tiny floor seams)
        for li in range(LAYERS):
            for _ in range(2):
                add_pts = []
                for iz in range(1, nz - 1):
                    for ix in range(1, nx - 1):
                        if reachable[li, iz, ix]:
                            continue
                        nbs = []
                        for (dz, dx) in ((1, 0), (-1, 0), (0, 1), (0, -1)):
                            if reachable[li, iz + dz, ix + dx]:
                                nbs.append(float(floor_y[li, iz + dz, ix + dx]))
                        if len(nbs) >= 3:
                            avg_h = sum(nbs) / len(nbs)
                            if not cell_has_blocking_wall(ix, iz, avg_h + 0.50, avg_h + 1.55):
                                add_pts.append((iz, ix, avg_h))
                for (iz, ix, avg_h) in add_pts:
                    reachable[li, iz, ix] = True
                    floor_y[li, iz, ix] = avg_h

        reach_cnt = int(reachable.sum())
        log(f"Reachable walkable area: {reach_cnt} cells ({reach_cnt * CELL * CELL:.0f} m^2, upper-layer cells={int(reachable[1].sum())})")

        # 6. Pack reachable floors into clean merged Platform boxes (inModel = true)
        brushes = []  # tuples: (kind, mat, x0, y0, z0, x1, y1, z1)
        for li in range(LAYERS):
            rmask = reachable[li]
            if not rmask.any():
                continue
            qheights = np.where(rmask, np.round(floor_y[li] / STEP_QUANT) * STEP_QUANT, -999.0)
            unique_hs = sorted(set(float(h) for h in qheights[rmask]))
            for uh in unique_hs:
                sl = rmask & (np.abs(qheights - uh) < 0.01)
                if not sl.any():
                    continue
                for (z0, z1, x0, x1) in largest_rects(sl, min_area=1):
                    top_y = max(0.05, uh)
                    bot_y = 0.0 if li == 0 else max(0.0, top_y - 0.35)
                    brushes.append(("platform", "sandstone", x0 * CELL, bot_y, z0 * CELL, x1 * CELL, top_y, z1 * CELL))

        # 7. Pack blocking walls & jumpable crates adjacent to walkable space (within 3 cells)
        any_reach = np.any(reachable, axis=0)
        # Dilate reachable mask by 3 cells to find boundary ring
        near_reach = any_reach.copy()
        for _ in range(3):
            nr = near_reach.copy()
            nr[1:, :] |= near_reach[:-1, :]
            nr[:-1, :] |= near_reach[1:, :]
            nr[:, 1:] |= near_reach[:, :-1]
            nr[:, :-1] |= near_reach[:, 1:]
            near_reach = nr

        # Estimate local floor height for boundary cells (from nearest reachable neighbor)
        local_floor = np.full((nz, nx), np.nan, dtype=np.float32)
        for li in range(LAYERS):
            take = np.isnan(local_floor) & reachable[li]
            local_floor[take] = floor_y[li, take]
        for _ in range(3):
            lf = local_floor.copy()
            for (dz, dx) in ((1, 0), (-1, 0), (0, 1), (0, -1)):
                src = np.roll(np.roll(local_floor, dz, axis=0), dx, axis=1)
                fill = np.isnan(lf) & ~np.isnan(src)
                lf[fill] = src[fill]
            local_floor = lf

        solid_ring = near_reach & (~any_reach) & (~np.isnan(local_floor))
        wall_mask_2d = np.zeros((nz, nx), dtype=bool)
        crate_height = np.zeros((nz, nx), dtype=np.float32)

        for iz in range(nz):
            for ix in range(nx):
                if not solid_ring[iz, ix]:
                    continue
                fl = float(local_floor[iz, ix])
                # Check actual obstacle height in this cell
                max_obs = 0.0
                for (ymn, ymx) in wall_cells[iz][ix]:
                    if ymx > fl + 0.30 and ymn < fl + 3.2:
                        max_obs = max(max_obs, ymx - fl)
                if not math.isnan(floor_y[0, iz, ix]) and floor_y[0, iz, ix] > fl + 0.45:
                    max_obs = max(max_obs, float(floor_y[0, iz, ix]) - fl)
                if max_obs >= 0.45 and max_obs <= 1.75:
                    # Low cover crate / vehicle / ledge you can jump onto or shoot over
                    crate_height[iz, ix] = round(max_obs / 0.30) * 0.30
                else:
                    # Full-height solid wall boundary
                    wall_mask_2d[iz, ix] = True

        # Pack full walls
        for (z0, z1, x0, x1) in largest_rects(wall_mask_2d, min_area=1):
            fl_vals = local_floor[z0:z1, x0:x1]
            fl_min = float(np.nanmin(fl_vals))
            fl_max = float(np.nanmax(fl_vals))
            brushes.append(("wall", "sandstone", x0 * CELL, max(0.0, fl_min - 0.5), z0 * CELL, x1 * CELL, fl_max + 4.8, z1 * CELL))

        # Pack cover crates by quantized height
        crate_hs = sorted(set(float(h) for h in crate_height[crate_height > 0.1]))
        for ch in crate_hs:
            cm = np.abs(crate_height - ch) < 0.05
            for (z0, z1, x0, x1) in largest_rects(cm, min_area=1):
                fl_vals = local_floor[z0:z1, x0:x1]
                fl_avg = float(np.nanmedian(fl_vals))
                brushes.append(("crate", "wood", x0 * CELL, max(0.0, fl_avg - 0.1), z0 * CELL, x1 * CELL, fl_avg + ch, z1 * CELL))

        log(f"Generated {len(brushes)} collision brushes (platforms + walls + crates)")

        # 8. Snap spawns, Bomb Sites A & B, Flag, Extract, and Callouts onto exact reachable floor!
        def snap_to_floor(px, py, pz):
            cx = max(0, min(nx - 1, int(px / CELL)))
            cz = max(0, min(nz - 1, int(pz / CELL)))
            best = None
            best_d = 1e9
            for r in (2, 5, 10):
                for dz in range(-r, r + 1):
                    for dx in range(-r, r + 1):
                        ix, iz = cx + dx, cz + dz
                        if ix < 0 or ix >= nx or iz < 0 or iz >= nz:
                            continue
                        for li in range(LAYERS):
                            if not reachable[li, iz, ix]:
                                continue
                            hy = float(floor_y[li, iz, ix])
                            # Prefer cells with open neighbors (not hugging a wall)
                            open_nb = sum(1 for (oz, ox) in ((1,0),(-1,0),(0,1),(0,-1))
                                          if 0 <= iz+oz < nz and 0 <= ix+ox < nx and reachable[li, iz+oz, ix+ox])
                            pen = 0.0 if open_nb == 4 else 1.5
                            d = math.hypot(dx, dz) * CELL + abs(hy - py) * 0.5 + pen
                            if d < best_d:
                                best_d = d
                                best = ((ix + 0.5) * CELL, hy, (iz + 0.5) * CELL)
                if best:
                    return best
            return (max(2.0, min(map_w - 2.0, px)), max(0.5, py), max(2.0, min(map_d - 2.0, pz)))

        def dedup_spawns(sp_list, limit=12):
            out = []
            for (x, y, z, yaw) in sp_list:
                sx, sy, sz = snap_to_floor(x, y, z)
                if all(math.hypot(sx - ox, sz - oz) >= 1.2 for (ox, _, oz, _) in out):
                    out.append((sx, sy, sz, yaw))
                    if len(out) >= limit:
                        break
            return out

        final_t = dedup_spawns(spawns_t, 12)
        final_ct = dedup_spawns(spawns_ct, 12)
        # Ensure at least 5 spawns per side
        reach_coords = np.argwhere(reachable[0])
        if len(final_t) < 5 and len(reach_coords):
            p0 = reach_coords[0]
            bx, bz = (p0[1] + 0.5) * CELL, (p0[0] + 0.5) * CELL
            by = float(floor_y[0, p0[0], p0[1]])
            while len(final_t) < 5:
                final_t.append((bx + len(final_t) * 1.3, by, bz, 0.0))
        if len(final_ct) < 5 and len(reach_coords):
            p1 = reach_coords[-1]
            bx, bz = (p1[1] + 0.5) * CELL, (p1[0] + 0.5) * CELL
            by = float(floor_y[0, p1[0], p1[1]])
            while len(final_ct) < 5:
                final_ct.append((bx + len(final_ct) * 1.3, by, bz, math.pi))

        # Bomb sites A and B from env_cs_place (or fallback)
        def find_site(names, fallback_pt):
            for nm in names:
                for k, pts in places.items():
                    if k.lower() == nm.lower() and pts:
                        arr = np.array(pts)
                        mx, my, mz = arr.mean(axis=0)
                        return snap_to_floor(float(mx), float(my), float(mz))
            return snap_to_floor(*fallback_pt)

        ct_mean = np.mean([(x, y, z) for (x, y, z, _) in final_ct], axis=0)
        t_mean = np.mean([(x, y, z) for (x, y, z, _) in final_t], axis=0)
        mid_pt = (0.5 * (ct_mean + t_mean)).tolist()
        site_a = find_site(["BombsiteA", "SiteA", "A"], [ct_mean[0] + 10.0, ct_mean[1], ct_mean[2]])
        site_b = find_site(["BombsiteB", "SiteB", "B"], [ct_mean[0] - 10.0, ct_mean[1], ct_mean[2]])
        flag_pt = snap_to_floor(float(ct_mean[0]), float(ct_mean[1]), float(ct_mean[2]))
        extract_pt = snap_to_floor(float(t_mean[0]), float(t_mean[1]), float(t_mean[2]))

        # Callout zones from env_cs_place
        callouts = []
        for pname, pts in sorted(places.items()):
            arr = np.array(pts)
            x0, z0 = max(0.0, float(arr[:, 0].min()) - 4.0), max(0.0, float(arr[:, 2].min()) - 4.0)
            x1, z1 = min(float(map_w), float(arr[:, 0].max()) + 4.0), min(float(map_d), float(arr[:, 2].max()) + 4.0)
            clean_name = re.sub(r"\s+", "_", pname.strip())
            if clean_name and x1 > x0 + 1.0 and z1 > z0 + 1.0:
                callouts.append((clean_name, x0, z0, x1, z1))

        # 9. Export Optimized Batched glTF Visual Model -> models/maps/<key>/game/<key>.gltf + .bin + tex/
        model_dir = os.path.join(repo_root, "models", "maps", map_key, "game")
        tex_dir = os.path.join(model_dir, "tex")
        os.makedirs(tex_dir, exist_ok=True)
        log(f"Writing optimized visual glTF to {model_dir}...")

        tex_cache = {}  # raw_image_idx -> (out_img_idx, out_tex_idx)
        out_images = []
        out_textures = []
        out_materials = []

        def export_image(raw_tex_obj, kind):
            if not raw_tex_obj or "index" not in raw_tex_obj:
                return None
            ti = raw_tex_obj["index"]
            if ti < 0 or ti >= len(textures):
                return None
            src_i = textures[ti].get("source")
            if src_i is None or src_i < 0 or src_i >= len(images):
                return None
            key = (src_i, kind)
            if key in tex_cache:
                return tex_cache[key]
            uri = images[src_i].get("uri", "")
            src_path = os.path.join(raw_dir, uri)
            if not uri or not os.path.isfile(src_path) or os.path.getsize(src_path) < 160:
                tex_cache[key] = None
                return None
            max_dim = 512 if kind in ("albedo", "normal") else 256
            out_name = f"{kind}_{src_i}.png"
            out_path = os.path.join(tex_dir, out_name)
            try:
                im = Image.open(src_path)
                im.load()
                if max(im.size) > max_dim:
                    im.thumbnail((max_dim, max_dim), Image.Resampling.LANCZOS)
                if kind == "albedo":
                    im = im.convert("RGBA" if im.mode in ("RGBA", "LA") else "RGB")
                else:
                    im = im.convert("RGB")
                im.save(out_path, optimize=True)
            except Exception:
                tex_cache[key] = None
                return None
            img_idx = len(out_images)
            out_images.append({"uri": f"tex/{out_name}"})
            tex_idx = len(out_textures)
            out_textures.append({"source": img_idx, "sampler": 0})
            tex_cache[key] = tex_idx
            return tex_idx

        bin_chunks = []
        bin_len = 0
        out_bvs = []
        out_accs = []
        out_prims = []

        def push_buf(data_bytes, comp_type, acc_type, count, target, minmax=False, arr=None):
            nonlocal bin_len
            pad = (4 - (bin_len % 4)) % 4
            if pad:
                bin_chunks.append(b"\x00" * pad)
                bin_len += pad
            bv_i = len(out_bvs)
            out_bvs.append({"buffer": 0, "byteOffset": bin_len, "byteLength": len(data_bytes), "target": target})
            bin_chunks.append(data_bytes)
            bin_len += len(data_bytes)
            acc = {"bufferView": bv_i, "componentType": comp_type, "count": count, "type": acc_type}
            if minmax and arr is not None and len(arr):
                acc["min"] = [float(x) for x in arr.min(axis=0)]
                acc["max"] = [float(x) for x in arr.max(axis=0)]
            acc_i = len(out_accs)
            out_accs.append(acc)
            return acc_i

        for _bkey, b in sorted(mat_batches.items(), key=lambda kv: kv[1]["raw_mi"]):
            raw_mi = b["raw_mi"]
            pos_all = np.vstack(b["pos"]).astype(np.float32)
            nrm_all = np.vstack(b["nrm"]).astype(np.float32)
            uv_all = np.vstack(b["uv"]).astype(np.float32)
            idx_all = np.concatenate(b["idx"]).astype(np.uint32)
            if len(pos_all) == 0 or len(idx_all) < 3:
                continue

            rm = materials[raw_mi] if 0 <= raw_mi < len(materials) else {}
            pbr_in = rm.get("pbrMetallicRoughness", {})
            alb_t = export_image(pbr_in.get("baseColorTexture"), "albedo")
            # Skip untextured alpha-blended procedural shader cards (steam, dust motes, sunbeams, fog volumes).
            if rm.get("alphaMode") == "BLEND" and alb_t is None:
                continue
            nrm_t = export_image(rm.get("normalTexture"), "normal")
            orm_t = export_image(pbr_in.get("metallicRoughnessTexture"), "orm")

            pbr_out = {
                "baseColorFactor": pbr_in.get("baseColorFactor", [1.0, 1.0, 1.0, 1.0]),
                "roughnessFactor": float(pbr_in.get("roughnessFactor", 0.85)),
                "metallicFactor": float(pbr_in.get("metallicFactor", 0.0)),
            }
            if alb_t is not None:
                pbr_out["baseColorTexture"] = {"index": alb_t}
            if orm_t is not None:
                pbr_out["metallicRoughnessTexture"] = {"index": orm_t}
            mat_out = {"name": rm.get("name", f"mat_{raw_mi}"), "pbrMetallicRoughness": pbr_out}
            if nrm_t is not None:
                mat_out["normalTexture"] = {"index": nrm_t}
            if rm.get("alphaMode") in ("MASK", "BLEND"):
                mat_out["alphaMode"] = rm["alphaMode"]
            out_mi = len(out_materials)
            out_materials.append(mat_out)

            pa = push_buf(pos_all.tobytes(), 5126, "VEC3", len(pos_all), 34962, minmax=True, arr=pos_all)
            na = push_buf(nrm_all.tobytes(), 5126, "VEC3", len(nrm_all), 34962)
            ua = push_buf(uv_all.tobytes(), 5126, "VEC2", len(uv_all), 34962)
            ia = push_buf(idx_all.tobytes(), 5125, "SCALAR", len(idx_all), 34963)
            out_prims.append({
                "attributes": {"POSITION": pa, "NORMAL": na, "TEXCOORD_0": ua},
                "indices": ia,
                "material": out_mi,
            })

        bin_out_path = os.path.join(model_dir, f"{map_key}.bin")
        with open(bin_out_path, "wb") as f:
            for ch in bin_chunks:
                f.write(ch)

        out_gltf = {
            "asset": {"version": "2.0", "generator": "Vectorpoint VPK Importer", "extras": {"lit": True}},
            "scene": 0,
            "scenes": [{"nodes": [0]}],
            "nodes": [{"name": map_key, "mesh": 0}],
            "meshes": [{"name": map_key, "primitives": out_prims}],
            "materials": out_materials,
            "textures": out_textures,
            "images": out_images,
            "samplers": [{"magFilter": 9729, "minFilter": 9987, "wrapS": 10497, "wrapT": 10497}],
            "buffers": [{"uri": f"{map_key}.bin", "byteLength": bin_len}],
            "bufferViews": out_bvs,
            "accessors": out_accs,
        }
        gltf_out_path = os.path.join(model_dir, f"{map_key}.gltf")
        with open(gltf_out_path, "w", encoding="utf-8") as f:
            json.dump(out_gltf, f)
        log(f"Wrote {gltf_out_path} ({len(out_prims)} parts, {len(out_images)} textures, {bin_len / (1024*1024):.1f} MB .bin)")

        # 10. Write Playable Vectorpoint Level File -> levels/<key>.lvl
        lvl_path = os.path.join(repo_root, "levels", f"{map_key}.lvl")
        os.makedirs(os.path.dirname(lvl_path), exist_ok=True)
        with open(lvl_path, "w", encoding="utf-8") as f:
            f.write("vectorpoint-level 1\n")
            f.write(f"name {map_key}\n")
            f.write(f"size {map_w:.3f} {map_d:.3f}\n")
            f.write("ground sand\n")
            f.write(f"model maps\\{map_key}\\game\\{map_key}.gltf\n")
            f.write(f"flag {flag_pt[0]:.3f} {flag_pt[1]:.3f} {flag_pt[2]:.3f}\n")
            f.write(f"extract {extract_pt[0]:.3f} {extract_pt[1]:.3f} {extract_pt[2]:.3f} 3.50\n")
            for (kind, mat, x0, y0, z0, x1, y1, z1) in brushes:
                f.write(f"brush box {kind} {mat} {x0:.3f} {y0:.3f} {z0:.3f} {x1:.3f} {y1:.3f} {z1:.3f} +z 0 model\n")
            for (x, y, z, yaw) in final_t:
                f.write(f"spawn T {x:.3f} {y:.3f} {z:.3f} {math.degrees(yaw):.1f}\n")
            for (x, y, z, yaw) in final_ct:
                f.write(f"spawn CT {x:.3f} {y:.3f} {z:.3f} {math.degrees(yaw):.1f}\n")
            f.write(f"site A {site_a[0]:.3f} {site_a[1]:.3f} {site_a[2]:.3f} 4.80\n")
            f.write(f"site B {site_b[0]:.3f} {site_b[1]:.3f} {site_b[2]:.3f} 4.80\n")
            for (cname, x0, z0, x1, z1) in callouts:
                f.write(f"callout {cname} {x0:.2f} {z0:.2f} {x1:.2f} {z1:.2f}\n")
            # Emit up to 24 interior lights
            emitted_l = 0
            for ((lx, ly, lz), lcol) in lights:
                if 1.0 <= lx <= map_w - 1.0 and 1.0 <= lz <= map_d - 1.0 and 0.5 <= ly <= 12.0:
                    f.write(f"light {lx:.2f} {ly:.2f} {lz:.2f} {lcol[0]:.2f} {lcol[1]:.2f} {lcol[2]:.2f} 4.5 10.0\n")
                    emitted_l += 1
                    if emitted_l >= 24:
                        break
        log(f"Wrote playable level {lvl_path} in {time.time() - t0:.1f}s!")

        # 11. Automatically train bots on the newly imported map so they learn its lanes, cover spots,
        # chokepoints, killzones, and snag spots right away (saved to levels/cache/<key>.botbrain).
        vp_exe = os.path.join(repo_root, "build", "Vectorpoint.exe")
        if os.path.isfile(vp_exe):
            log(f"Training bots on {map_key} (topology, sightlines, lanes & stuck-spot avoidance)...")
            try:
                tr = subprocess.run(
                    [vp_exe, "--train-map", map_key, "--train-rounds", "4"],
                    cwd=repo_root,
                    capture_output=True,
                    text=True,
                    timeout=180,
                )
                for line in (tr.stdout or "").splitlines():
                    if line.strip():
                        log(line.strip())
                if tr.returncode != 0 and tr.stderr:
                    log(f"Bot training warning: {tr.stderr.strip()}")
            except Exception as exc:
                log(f"Bot training skipped: {exc}")

        log(f"RESULT_LEVEL={lvl_path}")
        log(f"RESULT_NAME={map_key}")
        return lvl_path, map_key
    finally:
        if temp_dir and os.path.isdir(temp_dir):
            shutil.rmtree(temp_dir, ignore_errors=True)


def main():
    ap = argparse.ArgumentParser(description="Import a Source 2 .vpk map into Vectorpoint.")
    ap.add_argument("vpk", help="Path to source .vpk map file")
    ap.add_argument("--name", help="Override output level key name")
    ap.add_argument("--game", help="Path to CS2 game/csgo folder for shared textures/models")
    ap.add_argument("--out-root", help="Vectorpoint workspace root directory")
    ap.add_argument("--reuse-raw", help="Optional pre-decompiled raw directory (for fast iteration)")
    args = ap.parse_args()
    try:
        convert_vpk(args.vpk, map_key=args.name, cs2_game=args.game, repo_root=args.out_root, reuse_raw=args.reuse_raw)
    except Exception as e:
        print(f"[vpk_import] ERROR: {e}", file=sys.stderr)
        sys.exit(1)


if __name__ == "__main__":
    main()
