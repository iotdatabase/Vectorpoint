#!/usr/bin/env python3
"""
Generates Vectorpoint's original sun-baked desert tactical map: levels/de_kasbah.lvl
Inspired by de_dust2's 4-lane cloverleaf flow, elevation contrast, and warm golden desert lighting,
with 100% original layout, landmarks, and Blender-crafted Desert Kit assets.
"""

import os

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT_PATH = os.path.join(REPO_ROOT, "levels", "vp_kasbah.lvl")

W = 88.0
D = 96.0

lines = [
    "vectorpoint-level 1",
    "name vp_kasbah",
    f"size {W:.3f} {D:.3f}",
    "ground sand",
    # Flag (CT Garrison) & Extraction (T Caravanserai)
    "flag 44.000 0.000 84.000",
    "extract 44.000 1.600 10.000 3.60",
]


def box(kind, mat, x0, y0, z0, x1, y1, z1):
    lines.append(f"brush box {kind} {mat} {x0:.3f} {y0:.3f} {z0:.3f} {x1:.3f} {y1:.3f} {z1:.3f} +z 0")


def ramp(mat, x0, y0, z0, x1, y1, z1, rdir):
    lines.append(f"brush ramp platform {mat} {x0:.3f} {y0:.3f} {z0:.3f} {x1:.3f} {y1:.3f} {z1:.3f} {rdir} 0")


def stairs(mat, x0, y0, z0, x1, y1, z1, rdir):
    lines.append(f"brush stairs platform {mat} {x0:.3f} {y0:.3f} {z0:.3f} {x1:.3f} {y1:.3f} {z1:.3f} {rdir} 0")


def prop_model(key, x, y, z, yaw_deg=0.0, scale=None):
    base = f"prop model {x:.3f} {y:.3f} {z:.3f} {yaw_deg:.1f} 0 1 0 0 {key}"
    if scale is not None:
        base += f" s {scale[0]:.2f} {scale[1]:.2f} {scale[2]:.2f}"
    lines.append(base)


def prop_drum(x, y, z, yaw_deg=0.0, paint=0, seed=1):
    lines.append(f"prop drum {x:.3f} {y:.3f} {z:.3f} {yaw_deg:.1f} 0 1 {paint} {seed}")


def prop_sandbags(x, y, z, yaw_deg=0.0, length=2.4, courses=6, seed=1):
    lines.append(f"prop sandbags {x:.3f} {y:.3f} {z:.3f} {yaw_deg:.1f} {length:.2f} {courses} 0 {seed}")


def prop_pallets(x, y, z, yaw_deg=0.0, count=4, weather=1, seed=1):
    lines.append(f"prop pallets {x:.3f} {y:.3f} {z:.3f} {yaw_deg:.1f} 0 {count} {weather} {seed}")


def light(x, y, z, r, g, b, intensity, rng):
    lines.append(f"light {x:.2f} {y:.2f} {z:.2f} {r:.2f} {g:.2f} {b:.2f} {intensity:.2f} {rng:.2f}")


# ===========================================================================
# 1. PERIMETER CITADEL WALLS & STEPPED DESERT SKYLINE BUILDINGS
# ===========================================================================
box("wall", "sandstone", 0.0, 0.0, 0.0, W, 7.2, 2.0)           # South wall
box("wall", "sandstone", 0.0, 0.0, D - 2.0, W, 7.2, D)       # North wall
box("wall", "sandstone", 0.0, 0.0, 2.0, 2.0, 7.2, D - 2.0)   # West wall
box("wall", "sandstone", W - 2.0, 0.0, 2.0, W, 7.2, D - 2.0) # East wall

# Stepped skyline citadel towers & plaster upper facades for rich Dust-style silhouettes
box("wall", "plaster", 0.0, 7.2, 0.0, 18.0, 10.6, 2.2)
box("wall", "sandstone", 70.0, 7.2, 0.0, 88.0, 11.2, 2.2)
box("wall", "plaster", 0.0, 7.2, 72.0, 2.4, 11.0, 96.0)
box("wall", "sandstone", 85.6, 7.2, 64.0, 88.0, 11.4, 96.0)
box("wall", "plaster", 30.0, 7.2, 93.8, 58.0, 10.4, 96.0)
box("wall", "plaster", 85.8, 7.2, 18.0, 88.0, 10.2, 46.0)
box("wall", "sandstone", 0.0, 7.2, 24.0, 2.2, 10.0, 56.0)

# ===========================================================================
# 2. ELEVATED PLATFORMS, RAMPS & STAIRS (Multi-Elevation Tactical Terrain)
# ===========================================================================
# T Caravanserai Staging Terrace (South, y = 1.6m)
box("platform", "sandstone", 22.0, 0.0, 2.0, 66.0, 1.6, 18.0)
# Smooth ramps off T Terrace to West, Mid, and East lanes
ramp("concrete", 13.0, 0.0, 6.0, 22.0, 1.6, 15.0, "+x")     # West descent toward Cistern
ramp("concrete", 38.0, 0.0, 18.0, 50.0, 1.6, 25.0, "-z")    # Center descent into Mid Bazaar
ramp("concrete", 66.0, 0.0, 6.0, 75.0, 1.6, 15.0, "-x")     # East descent toward Checkpoint Blvd

# Bomb Site A: Citadel Generator Yard (North-East, y = 1.6m)
box("platform", "concrete", 58.0, 0.0, 68.0, 86.0, 1.6, 94.0)
# Three approaches onto Site A:
ramp("concrete", 70.0, 0.0, 60.0, 83.0, 1.6, 68.0, "+z")    # East Long Ramp -> Site A
ramp("concrete", 51.0, 0.0, 75.0, 58.0, 1.6, 84.0, "+x")    # CT Garrison Ramp -> Site A
# East Short Balcony ("Catwalk", y = 1.6m) linking Mid Bazaar straight into Site A!
box("platform", "sandstone", 54.0, 0.0, 44.0, 62.0, 1.6, 68.0)
stairs("sandstone", 49.0, 0.0, 45.0, 54.0, 1.6, 51.0, "+x") # Mid Bazaar -> East Balcony stairs
# Waist-high parapet on Balcony overlooking Mid Bazaar (y = 1.6..2.55m, north of stairs)
box("crate", "sandstone", 54.0, 1.6, 51.2, 54.8, 2.55, 65.5)

# Bomb Site B: Old Bazaar Courtyard (North-West, y = 0.8m) + Defender Back Platform (y = 1.6m)
box("platform", "tile", 2.0, 0.0, 64.0, 30.0, 0.8, 94.0)
box("platform", "sandstone", 2.0, 0.8, 84.0, 15.0, 1.6, 94.0)  # Elevated Site B Anchor Platform
stairs("sandstone", 15.0, 0.8, 85.0, 19.0, 1.6, 90.0, "-x")    # Stairs up to B Anchor Platform
# Three ramps into Site B Courtyard:
ramp("sandstone", 7.0, 0.0, 59.0, 19.0, 0.8, 64.0, "+z")    # Cistern Tunnel exit -> Site B
ramp("sandstone", 30.0, 0.0, 66.0, 35.0, 0.8, 73.0, "-x")   # Mid Crossroads -> Site B Alley
ramp("sandstone", 30.0, 0.0, 79.0, 35.0, 0.8, 86.0, "-x")   # CT Garrison -> Site B Gate

# ===========================================================================
# 3. MAJOR ARCHITECTURE: BUILDINGS, VAULTED CISTERN TUNNEL & LANE DIVIDERS
# ===========================================================================
# --- South-West Divider (Separates T Overlook from West Approach, with side arch passage) ---
box("wall", "plaster", 22.0, 0.0, 18.0, 31.0, 5.8, 34.0)
# --- South-East Divider (Separates T Overlook from Checkpoint Boulevard) ---
box("wall", "plaster", 57.0, 0.0, 18.0, 66.0, 5.8, 34.0)

# --- West Vaulted Cistern Tunnel (X = 2..24, Z = 34..59) ---
# East wall of Cistern Tunnel (with wide 7m Mid Connector opening at Z = 44..51!)
box("wall", "sandstone", 24.0, 0.0, 34.0, 26.5, 5.6, 44.0)
box("wall", "sandstone", 24.0, 0.0, 51.0, 26.5, 5.6, 60.0)
# South entrance wall to Cistern Tunnel (wide 10m entry X = 8..18)
box("wall", "sandstone", 2.0, 0.0, 34.0, 8.0, 5.6, 36.0)
box("wall", "sandstone", 18.0, 0.0, 34.0, 24.0, 5.6, 36.0)
# North exit wall of Cistern Tunnel into Site B (wide 10m exit X = 8..18)
box("wall", "sandstone", 2.0, 0.0, 57.5, 8.0, 5.6, 59.5)
box("wall", "sandstone", 18.0, 0.0, 57.5, 24.0, 5.6, 59.5)
# Vaulted Cistern Roof (split into South & North roof bays leaving a crisp sunlit skylight at Z = 44..48!)
box("wall", "sandstone", 2.0, 4.4, 34.0, 26.5, 5.6, 44.0)
box("wall", "sandstone", 2.0, 4.4, 48.0, 26.5, 5.6, 59.5)
# Solid interior tunnel cover pillar (breaks straight sightlines, enables close-quarters peeks)
box("wall", "sandstone", 11.5, 0.0, 44.5, 14.5, 4.4, 47.5)

# --- Mid-West Building Block (Separates Mid Bazaar from Site B south edge) ---
box("wall", "plaster", 26.5, 0.0, 58.0, 34.0, 6.2, 65.5)

# --- Mid Gatehouse Divider (Z = 56..58, iconic 7m central archway at X = 40..47) ---
box("wall", "sandstone", 32.0, 0.0, 56.0, 40.0, 5.4, 58.0)
box("wall", "sandstone", 47.0, 0.0, 56.0, 54.0, 5.4, 58.0)
box("wall", "sandstone", 40.0, 4.0, 56.0, 47.0, 5.4, 58.0) # Arch lintel overhead

# --- East Divider Block (Separates East Balcony from Checkpoint Boulevard, solid desert building) ---
box("wall", "plaster", 62.0, 0.0, 36.0, 66.5, 6.6, 66.0)
box("wall", "sandstone", 62.0, 6.6, 42.0, 66.5, 8.2, 58.0) # Upper penthouse step

# --- East Checkpoint Gatehouse (Z = 34..36 across Checkpoint Blvd, 9m wide pass X = 71..80) ---
box("wall", "sandstone", 66.0, 0.0, 34.0, 71.0, 5.2, 36.0)
box("wall", "sandstone", 80.0, 0.0, 34.0, 86.0, 5.2, 36.0)
box("wall", "sandstone", 71.0, 4.2, 34.0, 80.0, 5.2, 36.0) # Overhead checkpoint lintel

# --- Site A West Retaining Wall (Separates Site A platform from CT North Crossroads, leaving CT Ramp & Balcony open) ---
box("wall", "sandstone", 56.0, 0.0, 68.0, 58.0, 4.8, 74.8)  # South of CT Ramp
box("wall", "sandstone", 56.0, 0.0, 84.2, 58.0, 5.6, 94.0)  # North of CT Ramp

# --- Site B East Retaining Wall (Separates Site B Courtyard from CT Crossroads, leaving Alley & CT Gate open) ---
box("wall", "sandstone", 29.0, 0.0, 73.2, 31.0, 5.0, 78.8)  # Pillar between Mid-B Alley and CT-B Gate
box("wall", "sandstone", 29.0, 0.0, 86.2, 31.0, 5.6, 94.0)  # North end wall

# --- Tactical Cover Crates / Low Masonry Walls (jumpable & crisp sightline breaks) ---
# Mid Bazaar central cover cluster
box("crate", "wood", 41.5, 0.0, 36.0, 44.5, 1.35, 38.5)
box("crate", "wood", 44.5, 0.0, 36.5, 46.2, 0.85, 38.2)
# Site A tactical cover blocks
box("crate", "sandstone", 66.5, 1.6, 76.0, 69.0, 3.05, 78.5)
box("crate", "wood", 76.5, 1.6, 82.5, 79.0, 2.95, 85.0)
# Site B tactical cover blocks
box("crate", "wood", 15.0, 0.8, 71.5, 17.6, 2.25, 74.0)
box("crate", "sandstone", 9.0, 0.8, 76.5, 11.4, 2.20, 79.0)
# East Boulevard mid-lane cover wall (low desert garden wall)
box("crate", "sandstone", 74.5, 0.0, 47.0, 78.5, 1.25, 48.2)

# ===========================================================================
# 4. BLENDER DESERT KIT PROPS (Showcasing ALL 14 Unique Custom Assets!)
# ===========================================================================
# Iconic Sandstone Archways framing major map portals (collision: none -> 100% walkable!)
prop_model("desert_arch_gate", 43.5, 0.0, 57.0, 0.0)       # Mid Gatehouse Arch
prop_model("desert_arch_gate", 13.0, 0.0, 58.5, 0.0)       # Cistern Tunnel -> Site B Arch
prop_model("desert_arch_gate", 44.0, 1.6, 17.5, 0.0)       # T Caravanserai Overlook Arch
prop_model("desert_arch_gate", 75.5, 0.0, 35.0, 0.0)       # East Checkpoint Gateway Arch

# Market Canopy Stalls lining Central Mid Bazaar & Site B Old Bazaar
prop_model("desert_market_stall", 34.2, 0.0, 34.0, 90.0)   # Mid West Stall 1
prop_model("desert_market_stall", 34.2, 0.0, 41.0, 90.0)   # Mid West Stall 2
prop_model("desert_market_stall", 52.8, 0.0, 33.5, -90.0)  # Mid East Stall
prop_model("desert_market_stall", 5.2, 0.8, 71.0, 90.0)    # Site B West Bazaar Stall
prop_model("desert_market_stall", 24.5, 0.8, 91.2, 180.0)  # Site B North Bazaar Stall

# Field Diesel Generator (Site A Landmark) & Solar Water Tanks
prop_model("desert_generator", 72.5, 1.6, 78.5, 18.0)      # Bomb Site A centerpiece generator!
prop_model("desert_water_tank", 83.2, 1.6, 89.5, 0.0)      # Site A NE corner cistern tower
prop_model("desert_water_tank", 4.8, 0.0, 31.0, 45.0)      # Outside Cistern courtyard tank
prop_model("desert_water_tank", 26.5, 5.8, 25.0, 0.0)      # Rooftop cistern skyline landmark

# Checkpoint Guard Booths
prop_model("desert_security_booth", 68.5, 0.0, 30.8, 180.0) # East Checkpoint Booth
prop_model("desert_security_booth", 37.5, 0.0, 90.8, 0.0)   # CT Garrison Security Post

# Desert Utility Pickup Trucks (iconic Long A, Site B & T Spawn cover vehicles!)
prop_model("desert_pickup_wreck", 81.5, 0.0, 49.0, 162.0)  # East Long Boulevard Technical Truck
prop_model("desert_pickup_wreck", 23.5, 0.8, 77.5, -24.0)  # Site B Courtyard Truck
prop_model("desert_pickup_wreck", 58.0, 1.6, 13.8, 72.0)   # T Caravanserai Staging Truck

# Tactical Cover: HESCO Bastions, Jersey Barriers & Stacked Supply Crates
prop_model("desert_hesco_bastion", 64.5, 1.6, 71.5, 0.0)   # Site A Short peek cover
prop_model("desert_hesco_bastion", 78.0, 1.6, 72.5, 15.0)  # Site A Ramp headglitch cover
prop_model("desert_hesco_bastion", 19.5, 0.8, 67.5, 0.0)   # Site B Tunnel exit cover
prop_model("desert_hesco_bastion", 38.0, 0.0, 64.0, 20.0)  # North Crossroads cover
prop_model("desert_hesco_bastion", 69.0, 0.0, 44.5, 0.0)   # East Long flank cover

prop_model("desert_concrete_barrier", 49.5, 0.0, 62.5, 25.0) # North Crossroads barrier
prop_model("desert_concrete_barrier", 73.5, 0.0, 31.5, 10.0) # Checkpoint choke barrier
prop_model("desert_concrete_barrier", 34.5, 0.0, 52.0, 90.0) # Mid West side barrier
prop_model("desert_concrete_barrier", 44.0, 0.0, 77.5, 0.0)  # CT Spawn defense barrier
prop_model("desert_concrete_barrier", 7.0, 0.0, 24.5, -20.0) # Outside Cistern barrier

prop_model("desert_ammo_crates", 62.5, 1.6, 86.5, 12.0)    # Site A Back supply stack
prop_model("desert_ammo_crates", 8.5, 1.6, 89.5, -15.0)    # Site B Anchor platform crates
prop_model("desert_ammo_crates", 21.0, 0.0, 40.5, 90.0)    # Inside Cistern Tunnel crates
prop_model("desert_ammo_crates", 31.5, 1.6, 15.0, 0.0)     # T Staging crates

# Shade Pergolas (dramatic desert sun slats over Site B & T Courtyard!)
prop_model("desert_shade_pergola", 16.0, 0.8, 76.5, 0.0)   # Over Bomb Site B Courtyard!
prop_model("desert_shade_pergola", 44.0, 1.6, 6.5, 0.0)    # Over T Caravanserai Staging!

# HVAC Condenser Units & Terracotta Amphorae (grounded architectural detail!)
prop_model("desert_ac_unit", 64.2, 8.2, 46.0, 90.0)        # Rooftop AC on East Divider penthouse
prop_model("desert_ac_unit", 64.2, 8.2, 54.0, 90.0)        # Rooftop AC 2 on East Divider penthouse
prop_model("desert_ac_unit", 58.9, 1.6, 92.8, 0.0)         # Site A North wall AC
prop_model("desert_ac_unit", 28.0, 0.8, 65.5, 180.0)       # Site B South wall AC

prop_model("desert_terracotta_pots", 33.4, 0.0, 28.5, 15.0)
prop_model("desert_terracotta_pots", 55.2, 0.0, 39.5, -40.0)
prop_model("desert_terracotta_pots", 5.2, 0.8, 66.2, 25.0)
prop_model("desert_terracotta_pots", 26.5, 1.6, 4.5, 0.0)
prop_model("desert_terracotta_pots", 84.0, 0.0, 38.5, 60.0)

# Desert Date Palms (lush vertical landmarks framing the golden desert sky!)
prop_model("desert_date_palm", 25.0, 1.6, 5.0, 25.0)       # T Plaza West Palm
prop_model("desert_date_palm", 63.0, 1.6, 5.2, 140.0)      # T Plaza East Palm
prop_model("desert_date_palm", 83.2, 0.0, 23.0, 65.0)      # Checkpoint Approach Palm
prop_model("desert_date_palm", 83.4, 1.6, 70.5, 210.0)     # Site A East Corner Palm
prop_model("desert_date_palm", 5.0, 0.0, 20.5, 110.0)      # Outside Cistern Palm
prop_model("desert_date_palm", 51.5, 0.0, 90.8, 300.0)     # CT Garrison Palm

# Kasbah Wrought-Iron Courtyard Lamp Posts (warm golden glow + automatic point lights!)
prop_model("desert_wall_lantern", 32.8, 0.0, 48.0, 90.0)   # Mid Bazaar West Lamp
prop_model("desert_wall_lantern", 53.2, 0.0, 54.0, -90.0)  # Mid Bazaar East Lamp
prop_model("desert_wall_lantern", 61.2, 1.6, 70.0, 180.0)  # Site A Balcony Entry Lamp
prop_model("desert_wall_lantern", 83.8, 1.6, 80.0, -90.0)  # Site A East Wall Lamp
prop_model("desert_wall_lantern", 5.2, 0.8, 80.5, 90.0)    # Site B Courtyard Lamp
prop_model("desert_wall_lantern", 36.2, 0.0, 77.5, 90.0)   # CT Garrison Lamp
prop_model("desert_wall_lantern", 68.0, 0.0, 54.0, 90.0)   # East Long Blvd Lamp

# Classic Vectorpoint tactical props (sandbags, drums, pallets) for interactive destructible/tippable flavor!
prop_sandbags(59.8, 1.6, 61.5, 90.0, 2.8, 7, 101)          # East Balcony sandbag defense
prop_sandbags(71.5, 1.6, 88.5, 0.0, 3.0, 7, 102)           # Site A backline sandbags
prop_sandbags(13.5, 1.6, 84.8, 0.0, 2.6, 6, 103)           # Site B anchor sandbags
prop_drum(79.5, 0.0, 39.0, 0.0, 0, 201)
prop_drum(80.3, 0.0, 39.4, 30.0, 5, 202)
prop_drum(6.0, 0.0, 49.0, 0.0, 3, 203)
prop_drum(6.8, 0.0, 49.6, 15.0, 0, 204)
prop_pallets(60.5, 1.6, 79.5, 0.0, 5, 1, 301)
prop_pallets(26.2, 0.8, 85.0, 90.0, 4, 2, 302)

# ===========================================================================
# 5. SPAWNS (12 T + 12 CT, Wide Open, Clear of All Props & Walls!)
# ===========================================================================
t_spawns = [
    (32.0, 1.6, 8.5), (36.0, 1.6, 8.5), (40.0, 1.6, 8.5), (44.0, 1.6, 8.5),
    (48.0, 1.6, 8.5), (52.0, 1.6, 8.5), (34.0, 1.6, 12.0), (38.0, 1.6, 12.0),
    (42.0, 1.6, 12.0), (46.0, 1.6, 12.0), (50.0, 1.6, 12.0), (54.0, 1.6, 10.5),
]
for (sx, sy, sz) in t_spawns:
    lines.append(f"spawn T {sx:.3f} {sy:.3f} {sz:.3f} 0.0")

ct_spawns = [
    (37.5, 0.0, 82.0), (41.0, 0.0, 82.0), (44.5, 0.0, 82.0), (48.0, 0.0, 82.0),
    (37.5, 0.0, 85.5), (41.0, 0.0, 85.5), (44.5, 0.0, 85.5), (48.0, 0.0, 85.5),
    (39.0, 0.0, 88.5), (42.5, 0.0, 88.5), (46.0, 0.0, 88.5), (49.5, 0.0, 87.0),
]
for (sx, sy, sz) in ct_spawns:
    lines.append(f"spawn CT {sx:.3f} {sy:.3f} {sz:.3f} 180.0")

# ===========================================================================
# 6. BOMB SITES A & B
# ===========================================================================
lines.append("site A 72.000 1.600 77.500 5.20")
lines.append("site B 16.000 0.800 76.000 5.20")

# ===========================================================================
# 7. RADAR CALLOUT ZONES (minX minZ maxX maxZ Name)
# ===========================================================================
callouts = [
    (22.0, 2.0, 66.0, 18.0, "Caravanserai (T Spawn)"),
    (2.0, 18.0, 24.0, 34.0, "Outside Cistern"),
    (2.0, 34.0, 26.0, 59.0, "Cistern Tunnel"),
    (24.0, 44.0, 34.0, 52.0, "Cistern Connector"),
    (32.0, 25.0, 54.0, 56.0, "Mid Bazaar"),
    (34.0, 56.0, 56.0, 74.0, "North Crossroads"),
    (49.0, 44.0, 62.0, 68.0, "East Balcony"),
    (66.0, 18.0, 86.0, 36.0, "Checkpoint Gate"),
    (66.0, 36.0, 86.0, 68.0, "Checkpoint Boulevard"),
    (58.0, 68.0, 86.0, 94.0, "Citadel Yard (Site A)"),
    (2.0, 64.0, 30.0, 94.0, "Old Bazaar (Site B)"),
    (34.0, 74.0, 56.0, 94.0, "CT Garrison"),
]
for (x0, z0, x1, z1, cname) in callouts:
    lines.append(f"callout {x0:.2f} {z0:.2f} {x1:.2f} {z1:.2f} {cname}")

# ===========================================================================
# 8. WARM GOLDEN DESERT INTERIOR & COURTYARD ACCENT LIGHTS
# ===========================================================================
# Warm amber vault lanterns inside the shaded Cistern Tunnel (rich Dust2 warm/cool contrast!)
light(13.0, 3.6, 39.0, 1.00, 0.72, 0.36, 7.5, 13.0)
light(19.0, 3.6, 47.5, 1.00, 0.74, 0.40, 6.5, 12.0)
light(13.0, 3.6, 54.0, 1.00, 0.72, 0.36, 7.5, 13.0)
# Warm sunset bounce accents in Mid Gatehouse, Site A Generator Yard & Site B Pergola
light(43.5, 3.5, 57.0, 1.00, 0.78, 0.46, 5.0, 11.0)
light(72.0, 4.8, 78.0, 1.00, 0.80, 0.50, 5.0, 12.0)
light(16.0, 3.6, 76.0, 1.00, 0.76, 0.44, 5.5, 12.0)
light(75.5, 3.6, 35.0, 1.00, 0.76, 0.44, 4.5, 10.0)

os.makedirs(os.path.dirname(OUT_PATH), exist_ok=True)
with open(OUT_PATH, "w", encoding="utf-8") as f:
    f.write("\n".join(lines) + "\n")

print(f"[kasbah] Wrote {OUT_PATH} ({len(lines)} lines)")
