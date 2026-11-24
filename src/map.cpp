#include "map.h"
#include "props.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <queue>

namespace us {

static MapBox makeWall(float x0, float x1, float z0, float z1, float h = 4.2f, SurfaceMat m = SurfaceMat::Sandstone) {
    return {x0, x1, 0.0f, h, z0, z1, BoxKind::Wall, m};
}

static MapBox makeWallRange(float x0, float x1, float y0, float y1, float z0, float z1, SurfaceMat m = SurfaceMat::Sandstone) {
    return {x0, x1, y0, y1, z0, z1, BoxKind::Wall, m};
}

static MapBox makeCrate(float x0, float x1, float y0, float h, float z0, float z1, SurfaceMat m = SurfaceMat::WoodCrate) {
    return {x0, x1, y0, y0 + h, z0, z1, BoxKind::Crate, m};
}

static MapBox makePlatform(float x0, float x1, float h, float z0, float z1, SurfaceMat m = SurfaceMat::Sandstone) {
    return {x0, x1, 0.0f, h, z0, z1, BoxKind::Platform, m};
}

GameMap makeDustyardMap() {
    GameMap map;
    map.name = "de_dustyard";
    map.width = 72.0f;
    map.depth = 84.0f;

    // Two bombsites: Site A (East elevated platform) and Site B (West enclosed yard)
    map.sites[0] = {'A', 60.5f, 1.0f, 75.0f, 4.5f};
    map.sites[1] = {'B', 11.0f, 0.0f, 71.5f, 4.5f};

    // 5 T Spawns (South, facing North)
    map.spawnsT = {
        {32.0f, 0.0f, 4.5f, 0.0f},
        {35.5f, 0.0f, 5.2f, 0.0f},
        {39.0f, 0.0f, 4.5f, 0.0f},
        {29.0f, 0.0f, 6.5f, 0.0f},
        {42.0f, 0.0f, 6.5f, 0.0f},
    };

    // 5 CT Spawns (North-Center, facing South)
    map.spawnsCT = {
        {31.0f, 0.0f, 76.5f, kPi},
        {34.5f, 0.0f, 77.5f, kPi},
        {38.0f, 0.0f, 76.5f, kPi},
        {32.5f, 0.0f, 79.5f, kPi},
        {36.5f, 0.0f, 79.5f, kPi},
    };

    map.patrolT = {
        {35.0f, 0.0f, 20.0f}, // Top Mid
        {59.0f, 0.0f, 38.0f}, // Long A
        {45.0f, 1.0f, 52.0f}, // Short A / Catwalk
        {58.5f, 1.0f, 72.5f}, // Site A
        {12.0f, 0.0f, 38.0f}, // Upper Tunnels
        {13.5f, 0.0f, 68.5f}, // Site B
    };

    map.patrolCT = {
        {58.5f, 1.0f, 72.5f}, // Site A
        {57.0f, 1.0f, 64.0f}, // A Ramp top
        {34.0f, 0.0f, 58.0f}, // CT Mid
        {19.0f, 0.0f, 64.0f}, // B Site anchor
        {13.5f, 0.0f, 68.5f}, // Site B
        {45.0f, 1.0f, 66.0f}, // Short A watch
    };

    auto& b = map.boxes;
    // Perimeter walls
    b.push_back(makeWall(0.0f, 72.0f, 0.0f, 1.0f, 5.4f));
    b.push_back(makeWall(0.0f, 72.0f, 83.0f, 84.0f, 5.4f));
    b.push_back(makeWall(0.0f, 1.0f, 0.0f, 84.0f, 5.4f));
    b.push_back(makeWall(71.0f, 72.0f, 0.0f, 84.0f, 5.4f));

    // Elevated platforms
    b.push_back(makePlatform(42.0f, 48.0f, 1.0f, 44.0f, 70.0f, SurfaceMat::Concrete)); // Short A / Catwalk
    b.push_back(makePlatform(48.0f, 71.0f, 1.0f, 64.0f, 83.0f, SurfaceMat::Sandstone)); // A Site
    b.push_back(makePlatform(48.0f, 52.0f, 1.0f, 62.0f, 64.0f, SurfaceMat::Concrete));  // Short A landing

    // Ramps (walkable slopes)
    // Catwalk Ramp: climbs North from Z=36 (y=0) to Z=44 (y=1.0)
    map.ramps.push_back({42.0f, 48.0f, 36.0f, 44.0f, 0.0f, 1.0f, false, SurfaceMat::Concrete});
    // Long A Ramp: climbs North from Z=56 (y=0) to Z=64 (y=1.0)
    map.ramps.push_back({52.0f, 71.0f, 56.0f, 64.0f, 0.0f, 1.0f, false, SurfaceMat::Sandstone});
    // CT-to-A Ramp: climbs East from X=42 (y=0) to X=48 (y=1.0)
    map.ramps.push_back({42.0f, 48.0f, 70.0f, 83.0f, 0.0f, 1.0f, true, SurfaceMat::Concrete});

    // West Building: divides T->B Tunnels from Mid
    b.push_back(makeWall(18.0f, 28.0f, 14.0f, 34.0f, 4.4f));
    b.push_back(makeWall(18.0f, 26.0f, 34.0f, 36.0f, 4.4f));
    // Gap Z: 36..41 = Lower Tunnels connector
    b.push_back(makeWall(18.0f, 26.0f, 41.0f, 52.0f, 4.4f));

    // Upper Tunnels exit wall into B Site (gap X: 7..14)
    b.push_back(makeWall(1.0f, 7.0f, 48.0f, 52.0f, 4.4f));
    b.push_back(makeWall(14.0f, 18.0f, 48.0f, 52.0f, 4.4f));
    // Overhead lintel above B Tunnels exit
    b.push_back(makeWallRange(7.0f, 14.0f, 2.8f, 4.4f, 48.0f, 52.0f, SurfaceMat::DarkTrim));

    // B Site <-> CT Mid dividing wall (B Doors at Z=56..61, B Window at Z=66..70)
    b.push_back(makeWall(24.0f, 26.0f, 52.0f, 56.0f, 4.4f));
    b.push_back(makeWallRange(24.0f, 26.0f, 2.7f, 4.4f, 56.0f, 61.0f, SurfaceMat::DarkTrim)); // B Door lintel
    b.push_back(makeWall(24.0f, 26.0f, 61.0f, 66.0f, 4.4f));
    b.push_back(makeWall(24.0f, 26.0f, 66.0f, 70.0f, 0.95f, SurfaceMat::Concrete)); // B Window sill
    b.push_back(makeWallRange(24.0f, 26.0f, 2.75f, 4.4f, 66.0f, 70.0f, SurfaceMat::DarkTrim)); // B Window top
    b.push_back(makeWall(24.0f, 26.0f, 70.0f, 83.0f, 4.4f));

    // Mid Doors wall (Z=50..52, gap at X=32.5..36.0)
    b.push_back(makeWall(26.0f, 32.3f, 50.0f, 52.0f, 4.0f, SurfaceMat::Concrete));
    b.push_back(makeWall(35.8f, 40.0f, 50.0f, 52.0f, 4.0f, SurfaceMat::Concrete));
    // Metal double-door panels slightly protruding for iconic Mid peek
    b.push_back(makeWall(31.8f, 32.5f, 49.6f, 52.4f, 3.1f, SurfaceMat::MetalDoor));
    b.push_back(makeWall(35.6f, 36.3f, 49.6f, 52.4f, 3.1f, SurfaceMat::MetalDoor));
    b.push_back(makeWallRange(32.3f, 35.8f, 3.0f, 4.0f, 50.0f, 52.0f, SurfaceMat::DarkTrim));
    // CT Mid blocker: breaks the T Spawn -> CT Spawn sightline through Mid Doors
    b.push_back(makeWall(31.0f, 37.5f, 54.5f, 55.7f, 3.2f));

    // East Building: separates Mid from Long A
    b.push_back(makeWall(44.0f, 52.0f, 14.0f, 26.0f, 4.4f));
    // Long Doors (Z=26..28, gap at X=56.5..61.5)
    b.push_back(makeWall(52.0f, 56.5f, 26.0f, 28.0f, 4.4f));
    b.push_back(makeWall(61.5f, 71.0f, 26.0f, 28.0f, 4.4f));
    b.push_back(makeWallRange(56.5f, 61.5f, 2.9f, 4.4f, 26.0f, 28.0f, SurfaceMat::DarkTrim));

    // Long A <-> Catwalk divider
    b.push_back(makeWall(48.0f, 52.0f, 26.0f, 62.0f, 4.4f));

    // Catwalk <-> CT Mid wall (keeps Catwalk elevated, separates from CT Mid)
    b.push_back(makeWall(40.0f, 42.0f, 44.0f, 69.5f, 4.4f));
    // Short A parapet between Short A corner (Z<69) and CT-to-A Ramp (Z>=70)
    b.push_back(makeWall(42.0f, 48.0f, 69.2f, 70.0f, 1.95f, SurfaceMat::Concrete));

    // Tactical cover crates & pillars
    // T Spawn / Top Mid cover
    b.push_back(makeCrate(35.0f, 37.2f, 0.0f, 1.35f, 23.0f, 25.0f)); // Mid palm/box
    b.push_back(makeCrate(29.2f, 31.4f, 0.0f, 1.20f, 14.0f, 16.0f)); // T Mid box
    // Upper B Tunnels pillar
    b.push_back(makeWall(10.5f, 13.0f, 34.0f, 36.5f, 4.4f, SurfaceMat::Concrete));
    // B Site cover
    b.push_back(makeCrate(14.5f, 16.5f, 0.0f, 2.20f, 66.5f, 68.5f)); // B Double stack
    b.push_back(makeCrate(12.5f, 14.5f, 0.0f, 1.12f, 66.5f, 68.2f)); // B Plant box (jumpable)
    b.push_back(makeCrate(5.5f, 7.8f, 0.0f, 1.25f, 76.0f, 78.2f));   // B Back plat crate
    b.push_back(makeCrate(3.5f, 6.2f, 0.0f, 1.35f, 58.0f, 60.6f, SurfaceMat::MetalDoor)); // B Car
    // CT Mid cover
    b.push_back(makeCrate(28.5f, 30.7f, 0.0f, 1.25f, 58.0f, 60.2f));
    // Long A cover
    b.push_back(makeCrate(53.0f, 55.2f, 0.0f, 1.20f, 34.5f, 36.7f)); // Long Pit crate
    b.push_back(makeCrate(65.0f, 68.2f, 0.0f, 1.35f, 50.0f, 52.8f, SurfaceMat::MetalDoor)); // A Car
    b.push_back(makeCrate(67.2f, 69.5f, 0.0f, 1.15f, 39.0f, 41.4f)); // Blue/Long side crate
    // A Site cover (on y=1.0 platform)
    b.push_back(makeCrate(56.5f, 58.5f, 1.0f, 2.15f, 70.5f, 72.5f)); // A Double stack
    b.push_back(makeCrate(58.5f, 60.5f, 1.0f, 1.12f, 70.5f, 72.2f)); // A Plant box
    b.push_back(makeCrate(50.2f, 52.0f, 1.0f, 1.22f, 76.2f, 78.0f)); // A Ninja box
    b.push_back(makeCrate(66.5f, 68.7f, 1.0f, 1.18f, 75.5f, 77.7f)); // Goose box

    // Callout zones
    map.callouts = {
        {"A Site", 48.0f, 71.0f, 64.0f, 83.0f},
        {"B Site", 1.0f, 24.0f, 52.0f, 83.0f},
        {"CT Spawn", 26.0f, 48.0f, 70.0f, 83.0f},
        {"T Spawn", 24.0f, 48.0f, 1.0f, 14.0f},
        {"Short A / Catwalk", 42.0f, 48.0f, 36.0f, 70.0f},
        {"Long A", 52.0f, 71.0f, 28.0f, 64.0f},
        {"Long Doors", 52.0f, 71.0f, 14.0f, 28.0f},
        {"Upper Tunnels", 1.0f, 18.0f, 26.0f, 52.0f},
        {"Lower Tunnels", 18.0f, 26.0f, 34.0f, 44.0f},
        {"Outside Tunnels", 1.0f, 24.0f, 1.0f, 26.0f},
        {"CT Mid", 24.0f, 40.0f, 52.0f, 70.0f},
        {"Mid Doors", 26.0f, 40.0f, 48.0f, 52.0f},
        {"Mid", 26.0f, 48.0f, 14.0f, 48.0f},
        {"Switchyard", 0.0f, 72.0f, 0.0f, 84.0f}, // everything else
    };

    // Barrels, pallets and sandbags (props.cpp): solid stand-ins join the boxes above.
    map.props = dustyardProps();
    addPropColliders(map);

    map.nav = buildNavGrid(map);
    return map;
}

static GameMap& activeMap() {
    static GameMap map = makeDustyardMap();
    return map;
}

const GameMap& getGameMap() { return activeMap(); }

void setActiveMap(GameMap map) {
    map.nav = buildNavGrid(map);
    activeMap() = std::move(map);
}

void setActiveMapBoxBroken(size_t boxIndex, bool broken) {
    GameMap& m = activeMap();
    if (boxIndex < m.boxes.size()) m.boxes[boxIndex].broken = broken;
}

void resetActiveMapBroken() {
    for (MapBox& b : activeMap().boxes) b.broken = false;
}

const char* getCalloutAt(const GameMap& map, float x, float z) {
    for (const auto& c : map.callouts) {
        if (x >= c.minX && x <= c.maxX && z >= c.minZ && z <= c.maxZ) {
            return c.name.c_str();
        }
    }
    return "";
}

SurfacePhys surfacePhys(SurfaceMat mat) {
    switch (mat) {
    case SurfaceMat::Glass:
        return {0.4f, 0.94f, 0.0f, 0.15f, 0.30f};
    case SurfaceMat::WoodCrate:
    case SurfaceMat::DevWood:
        return {2.2f, 0.70f, 0.05f, 0.36f, 0.65f};
    case SurfaceMat::Plaster:
    case SurfaceMat::DevWhite:
        return {3.5f, 0.62f, 0.06f, 0.38f, 0.68f};
    case SurfaceMat::MetalDoor:
    case SurfaceMat::DevMetal:
        return {7.5f, 0.50f, 0.26f, 0.52f, 0.75f};
    case SurfaceMat::Roof:
        return {5.5f, 0.55f, 0.14f, 0.44f, 0.70f};
    case SurfaceMat::SandGround:
    case SurfaceMat::Grass:
        return {10.0f, 0.40f, 0.0f, 0.22f, 0.45f};
    case SurfaceMat::Gravel:
        return {9.5f, 0.42f, 0.05f, 0.28f, 0.55f};
    case SurfaceMat::FloorTile:
    case SurfaceMat::DevFloor:
        return {11.0f, 0.40f, 0.14f, 0.48f, 0.72f};
    case SurfaceMat::Brick:
    case SurfaceMat::Sandstone:
        return {13.0f, 0.36f, 0.10f, 0.42f, 0.68f};
    default: // Concrete, Asphalt, Sidewalk, DarkTrim, Dev*
        return {16.0f, 0.32f, 0.14f, 0.45f, 0.70f};
    }
}

Vec3 rampNormal(const MapRamp& r) {
    if (!r.alongX) {
        float dz = std::max(0.01f, r.maxZ - r.minZ);
        return normalize(Vec3{0.0f, dz, -(r.y1 - r.y0)});
    }
    float dx = std::max(0.01f, r.maxX - r.minX);
    return normalize(Vec3{-(r.y1 - r.y0), dx, 0.0f});
}

// For boxes this is just the footprint test the callers already made; cylinders and OBBs test their exact XZ shape.
static bool circleTouchesShape(const MapBox& b, float x, float z, float radius) {
    if (b.broken) return false;
    if (b.shape == BoxShape::Cylinder) {
        float cx = (b.minX + b.maxX) * 0.5f, cz = (b.minZ + b.maxZ) * 0.5f;
        float r = std::min(b.maxX - b.minX, b.maxZ - b.minZ) * 0.5f + radius;
        float dx = x - cx, dz = z - cz;
        return dx * dx + dz * dz < r * r;
    }
    if (b.shape == BoxShape::Obb) {
        float cx = (b.minX + b.maxX) * 0.5f, cz = (b.minZ + b.maxZ) * 0.5f;
        float dx = x - cx, dz = z - cz;
        float c = std::cos(b.yaw), s = std::sin(b.yaw);
        float lx = dx * c - dz * s;
        float lz = dx * s + dz * c;
        float clx = clampf(lx, -b.hx, b.hx);
        float clz = clampf(lz, -b.hz, b.hz);
        float ex = lx - clx, ez = lz - clz;
        return ex * ex + ez * ez < radius * radius;
    }
    return true;
}

static float rampHeightAt(const MapRamp& r, float x, float z) {
    if (x < r.minX || x > r.maxX || z < r.minZ || z > r.maxZ) return -1.0f;
    float t = r.alongX
        ? (x - r.minX) / std::max(0.01f, r.maxX - r.minX)
        : (z - r.minZ) / std::max(0.01f, r.maxZ - r.minZ);
    t = clampf(t, 0.0f, 1.0f);
    return lerpf(r.y0, r.y1, t);
}

float sampleTerrainY(const GameMap& map, float x, float z) {
    float best = 0.0f;
    for (const auto& b : map.boxes) {
        if (b.kind != BoxKind::Platform) continue;
        // Only platforms standing on the ground count as terrain; a raised floor slab (a second storey) must
        // not make the ground beneath it look high to the nav grid and item drops.
        if (b.minY > 0.6f) continue;
        if (x >= b.minX && x <= b.maxX && z >= b.minZ && z <= b.maxZ) {
            if (b.maxY > best) best = b.maxY;
        }
    }
    for (const auto& r : map.ramps) {
        float ry = rampHeightAt(r, x, z);
        if (ry > best) best = ry;
    }
    return best;
}

float sampleSupportY(const GameMap& map, float x, float z, float radius, float currentY) {
    float best = 0.0f;
    for (const auto& r : map.ramps) {
        if (x >= r.minX - radius && x <= r.maxX + radius &&
            z >= r.minZ - radius && z <= r.maxZ + radius) {
            float cx = clampf(x, r.minX, r.maxX);
            float cz = clampf(z, r.minZ, r.maxZ);
            float ry = rampHeightAt(r, cx, cz);
            if (ry >= 0.0f && ry <= currentY + MatchConfig::kStepHeight + 0.15f && ry > best) {
                best = ry;
            }
        }
    }
    for (const auto& b : map.boxes) {
        if (b.kind == BoxKind::Wall) continue;
        if (x > b.minX - radius && x < b.maxX + radius &&
            z > b.minZ - radius && z < b.maxZ + radius && circleTouchesShape(b, x, z, radius)) {
            if (b.maxY <= currentY + MatchConfig::kStepHeight && b.maxY > best) {
                best = b.maxY;
            }
        }
    }
    return best;
}

float sampleCeilingY(const GameMap& map, float x, float z, float radius, float headY) {
    float best = 1e9f;
    for (const auto& b : map.boxes) {
        if (b.minY < headY - 0.06f || b.minY >= best) continue;
        if (x > b.minX - radius && x < b.maxX + radius && z > b.minZ - radius && z < b.maxZ + radius &&
            circleTouchesShape(b, x, z, radius))
            best = b.minY;
    }
    return best;
}

static bool boxBlocksPlayerY(const MapBox& b, float y, float height) {
    if (b.broken) return false;
    if (b.maxY <= y + MatchConfig::kStepHeight) return false;
    if (b.minY >= y + height - 0.05f) return false;
    return true;
}

bool circleHitsWorld(const GameMap& map, float x, float z, float y, float height, float radius) {
    for (const auto& b : map.boxes) {
        if (!boxBlocksPlayerY(b, y, height)) continue;
        if (x > b.minX - radius && x < b.maxX + radius &&
            z > b.minZ - radius && z < b.maxZ + radius && circleTouchesShape(b, x, z, radius)) {
            return true;
        }
    }
    return false;
}

Vec2 resolvePlayerXZ(const GameMap& map, float x, float z, float y, float height, float radius) {
    float px = x;
    float pz = z;
    for (int pass = 0; pass < 3; ++pass) {
        for (const auto& b : map.boxes) {
            if (!boxBlocksPlayerY(b, y, height)) continue;
            // Overhead boxes (ceilings, high lintels): if the player is already under its footprint, let vertical
            // ceiling clamping handle headroom instead of shoving them sideways; if walking into a low overhang
            // from outside, block horizontal entry until crouched.
            if (b.minY > y + height * 0.6f && x >= b.minX && x <= b.maxX && z >= b.minZ && z <= b.maxZ) continue;
            if (b.shape == BoxShape::Cylinder) {
                // Round props: push straight out from the axis.
                float cx = (b.minX + b.maxX) * 0.5f, cz = (b.minZ + b.maxZ) * 0.5f;
                float r = std::min(b.maxX - b.minX, b.maxZ - b.minZ) * 0.5f + radius;
                float dx = px - cx, dz = pz - cz;
                float d2 = dx * dx + dz * dz;
                if (d2 >= r * r) continue;
                float d = std::sqrt(d2);
                if (d < 1e-4f) {
                    dx = 1.0f;
                    dz = 0.0f;
                    d = 1.0f;
                }
                px = cx + dx / d * r;
                pz = cz + dz / d * r;
                continue;
            }
            if (b.shape == BoxShape::Obb) {
                float cx = (b.minX + b.maxX) * 0.5f, cz = (b.minZ + b.maxZ) * 0.5f;
                float dx = px - cx, dz = pz - cz;
                float c = std::cos(b.yaw), s = std::sin(b.yaw);
                float lx = dx * c - dz * s;
                float lz = dx * s + dz * c;
                float clx = clampf(lx, -b.hx, b.hx);
                float clz = clampf(lz, -b.hz, b.hz);
                float ex = lx - clx, ez = lz - clz;
                float d2 = ex * ex + ez * ez;
                if (d2 >= radius * radius) continue;
                if (d2 > 1e-8f) {
                    float d = std::sqrt(d2);
                    lx = clx + (ex / d) * radius;
                    lz = clz + (ez / d) * radius;
                } else {
                    float left = lx - (-b.hx - radius), right = (b.hx + radius) - lx;
                    float down = lz - (-b.hz - radius), up = (b.hz + radius) - lz;
                    float m = std::min(std::min(left, right), std::min(down, up));
                    if (m == left) lx = -b.hx - radius;
                    else if (m == right) lx = b.hx + radius;
                    else if (m == down) lz = -b.hz - radius;
                    else lz = b.hz + radius;
                }
                px = cx + lx * c + lz * s;
                pz = cz - lx * s + lz * c;
                continue;
            }
            // True circle-vs-AABB resolution: smooth around corners instead of square Minkowski snagging.
            float cx = clampf(px, b.minX, b.maxX);
            float cz = clampf(pz, b.minZ, b.maxZ);
            float dx = px - cx;
            float dz = pz - cz;
            float d2 = dx * dx + dz * dz;
            if (d2 >= radius * radius) continue;
            if (d2 > 1e-8f) {
                float d = std::sqrt(d2);
                px = cx + (dx / d) * radius;
                pz = cz + (dz / d) * radius;
            } else {
                float minX = b.minX - radius;
                float maxX = b.maxX + radius;
                float minZ = b.minZ - radius;
                float maxZ = b.maxZ + radius;
                float left = px - minX;
                float right = maxX - px;
                float down = pz - minZ;
                float up = maxZ - pz;
                float m = std::min(std::min(left, right), std::min(down, up));
                if (m == left) px = minX;
                else if (m == right) px = maxX;
                else if (m == down) pz = minZ;
                else pz = maxZ;
            }
        }
    }
    return {px, pz};
}

static bool rayAABB(
    const Vec3& orig,
    const Vec3& dir,
    const MapBox& b,
    float maxT,
    float& outT,
    Vec3& outNormal) {
    float tmin = 0.0f;
    float tmax = maxT;
    Vec3 nMin{};
    Vec3 nMax{};

    auto checkAxis = [&](float o, float d, float bMin, float bMax, Vec3 nLo, Vec3 nHi) -> bool {
        if (std::fabs(d) < 1e-7f) {
            return o >= bMin && o <= bMax;
        }
        float inv = 1.0f / d;
        float t1 = (bMin - o) * inv;
        float t2 = (bMax - o) * inv;
        Vec3 n1 = nLo;
        Vec3 n2 = nHi;
        if (t1 > t2) {
            std::swap(t1, t2);
            std::swap(n1, n2);
        }
        if (t1 > tmin) {
            tmin = t1;
            nMin = n1;
        }
        if (t2 < tmax) {
            tmax = t2;
            nMax = n2;
        }
        return tmin <= tmax;
    };

    if (!checkAxis(orig.x, dir.x, b.minX, b.maxX, {-1, 0, 0}, {1, 0, 0})) return false;
    if (!checkAxis(orig.y, dir.y, b.minY, b.maxY, {0, -1, 0}, {0, 1, 0})) return false;
    if (!checkAxis(orig.z, dir.z, b.minZ, b.maxZ, {0, 0, -1}, {0, 0, 1})) return false;

    if (tmax < 0.0f) return false;
    float t = (tmin >= 0.005f) ? tmin : tmax;
    if (t < 0.005f || t > maxT) return false;
    outT = t;
    outNormal = (tmin >= 0.005f) ? nMin : nMax;
    return true;
}

// Upright cylinder inscribed in the box footprint: side and top cap (props never show their bottom).
static bool rayCylinderY(const Vec3& orig, const Vec3& dir, const MapBox& b, float maxT, float& outT, Vec3& outNormal) {
    float cx = (b.minX + b.maxX) * 0.5f, cz = (b.minZ + b.maxZ) * 0.5f;
    float r = std::min(b.maxX - b.minX, b.maxZ - b.minZ) * 0.5f;
    float best = maxT;
    bool hit = false;
    float ox = orig.x - cx, oz = orig.z - cz;
    float a = dir.x * dir.x + dir.z * dir.z;
    if (a > 1e-9f) {
        float bq = ox * dir.x + oz * dir.z;
        float c = ox * ox + oz * oz - r * r;
        float disc = bq * bq - a * c;
        if (disc >= 0.0f) {
            float t = (-bq - std::sqrt(disc)) / a;
            float y = orig.y + dir.y * t;
            if (t >= 0.005f && t < best && y >= b.minY && y <= b.maxY) {
                best = t;
                outNormal = normalize(Vec3{ox + dir.x * t, 0.0f, oz + dir.z * t});
                hit = true;
            }
        }
    }
    for (float capY : {b.maxY, b.minY}) {
        if (std::fabs(dir.y) < 1e-9f) break;
        float t = (capY - orig.y) / dir.y;
        if (t < 0.005f || t >= best) continue;
        float hx = ox + dir.x * t, hz = oz + dir.z * t;
        if (hx * hx + hz * hz > r * r) continue;
        best = t;
        outNormal = {0.0f, capY == b.maxY ? 1.0f : -1.0f, 0.0f};
        hit = true;
    }
    if (hit) outT = best;
    return hit;
}

bool rayMapBox(const MapBox& b, const Vec3& orig, const Vec3& dir, float maxT, float& outT, Vec3& outNormal) {
    if (b.broken) return false;
    if (b.shape == BoxShape::Cylinder) return rayCylinderY(orig, dir, b, maxT, outT, outNormal);
    if (b.shape == BoxShape::Obb) {
        float cx = (b.minX + b.maxX) * 0.5f, cz = (b.minZ + b.maxZ) * 0.5f;
        float c = std::cos(b.yaw), s = std::sin(b.yaw);
        float ox = orig.x - cx, oz = orig.z - cz;
        Vec3 lo{ox * c - oz * s, orig.y, ox * s + oz * c};
        Vec3 ld{dir.x * c - dir.z * s, dir.y, dir.x * s + dir.z * c};
        MapBox local{-b.hx, b.hx, b.minY, b.maxY, -b.hz, b.hz, b.kind, b.mat};
        Vec3 ln{};
        if (!rayAABB(lo, ld, local, maxT, outT, ln)) return false;
        outNormal = {ln.x * c + ln.z * s, ln.y, -ln.x * s + ln.z * c};
        return true;
    }
    return rayAABB(orig, dir, b, maxT, outT, outNormal);
}

bool rayMapRamp(const MapRamp& r, const Vec3& orig, const Vec3& dir, float maxT, float& outT, Vec3& outNormal) {
    float hmax = std::max(r.y0, r.y1);
    if (hmax <= 1e-4f) return false;
    Vec3 topN = rampNormal(r);
    Vec3 topP{r.minX, r.y0, r.minZ};
    const Vec3 normals[6] = {
        {-1, 0, 0}, {1, 0, 0}, {0, 0, -1}, {0, 0, 1}, {0, -1, 0}, topN
    };
    const float offsets[6] = {
        -r.minX, r.maxX, -r.minZ, r.maxZ, 0.0f, dot(topN, topP)
    };
    float tmin = 0.0f;
    float tmax = maxT;
    Vec3 nMin{};
    Vec3 nMax{};
    for (int i = 0; i < 6; ++i) {
        float dist = dot(normals[i], orig) - offsets[i];
        float denom = dot(normals[i], dir);
        if (std::fabs(denom) < 1e-7f) {
            if (dist > 0.0f) return false;
            continue;
        }
        float t = -dist / denom;
        if (denom < 0.0f) {
            if (t > tmin) {
                tmin = t;
                nMin = normals[i];
            }
        } else {
            if (t < tmax) {
                tmax = t;
                nMax = normals[i];
            }
        }
        if (tmin > tmax) return false;
    }
    if (tmax < 0.0f) return false;
    float t = (tmin >= 0.005f) ? tmin : tmax;
    if (t < 0.005f || t > maxT) return false;
    outT = t;
    outNormal = (tmin >= 0.005f) ? nMin : nMax;
    return true;
}

static bool raySphere(const Vec3& orig, const Vec3& dir, const Vec3& center, float r, float maxT, float& outT) {
    Vec3 oc = orig - center;
    float b = dot(oc, dir);
    float c = dot(oc, oc) - r * r;
    float disc = b * b - c;
    if (disc < 0.0f) return false;
    float s = std::sqrt(disc);
    float t = -b - s;
    if (t < 0.01f) t = -b + s;
    if (t < 0.01f || t > maxT) return false;
    outT = t;
    return true;
}

// Exact ray vs finite capsule (segment a..b with radius r).
static bool rayCapsule(const Vec3& orig, const Vec3& dir, const Vec3& a, const Vec3& b, float r, float maxT, float& outT) {
    Vec3 ba = b - a;
    float baba = dot(ba, ba);
    if (baba < 1e-8f) return raySphere(orig, dir, a, r, maxT, outT);
    Vec3 oa = orig - a;
    float bard = dot(ba, dir);
    float baoa = dot(ba, oa);
    float rdoa = dot(dir, oa);
    float oaoa = dot(oa, oa);
    float qa = baba - bard * bard;
    float qb = baba * rdoa - baoa * bard;
    float qc = baba * oaoa - baoa * baoa - r * r * baba;
    float best = std::numeric_limits<float>::infinity();
    float disc = qb * qb - qa * qc;
    if (disc >= 0.0f && qa > 1e-8f) {
        float sd = std::sqrt(disc);
        float ts[2] = {(-qb - sd) / qa, (-qb + sd) / qa};
        for (float t : ts) {
            if (t < 0.01f || t > maxT || t >= best) continue;
            float y = baoa + t * bard;
            if (y >= 0.0f && y <= baba) best = t;
        }
    }
    float st = 0.0f;
    if (raySphere(orig, dir, a, r, std::min(maxT, best), st) && st < best) best = st;
    if (raySphere(orig, dir, b, r, std::min(maxT, best), st) && st < best) best = st;
    if (!std::isfinite(best)) return false;
    outT = best;
    return true;
}

// A robot dog (dog space: x right, y up, z forward, centred on its body): the gun on its turret counts as the head, the
// body as the chest, the four legs as legs.
static bool rayDog(const Vec3& orig, const Vec3& dir, const PlayerHitbox& p, float maxT, float& outT, int& outGroup) {
    struct Box {
        float x0, x1, y0, y1, z0, z1;
        int group;
    };
    static const Box kBoxes[] = {
        {-0.22f, 0.22f, 0.34f, 0.53f, -0.58f, 0.58f, HitChest},   // body
        {-0.06f, 0.06f, 0.52f, 0.75f, 0.10f, 0.27f, HitChest},    // turret post
        {-0.04f, 0.04f, 0.70f, 0.86f, -0.10f, 0.54f, HitHead},    // gun
        {0.18f, 0.25f, 0.0f, 0.36f, 0.08f, 0.52f, HitLegs},       // legs
        {-0.25f, -0.18f, 0.0f, 0.36f, 0.08f, 0.52f, HitLegs},
        {0.18f, 0.25f, 0.0f, 0.36f, -0.59f, -0.15f, HitLegs},
        {-0.25f, -0.18f, 0.0f, 0.36f, -0.59f, -0.15f, HitLegs},
    };
    // Into dog space: undo its yaw (+yaw turns +z toward +x).
    const float c = std::cos(p.yaw), s = std::sin(p.yaw);
    const Vec3 o{orig.x - p.x, orig.y - p.y, orig.z - p.z};
    const Vec3 lo{o.x * c - o.z * s, o.y, o.x * s + o.z * c};
    const Vec3 ld{dir.x * c - dir.z * s, dir.y, dir.x * s + dir.z * c};
    float best = std::numeric_limits<float>::infinity();
    int group = HitNone;
    for (const Box& b : kBoxes) {
        float t0 = 0.01f, t1 = maxT;
        const float mn[3] = {b.x0, b.y0, b.z0}, mx[3] = {b.x1, b.y1, b.z1};
        const float ro[3] = {lo.x, lo.y, lo.z}, rd[3] = {ld.x, ld.y, ld.z};
        bool hit = true;
        for (int k = 0; k < 3 && hit; ++k) {
            if (std::fabs(rd[k]) < 1e-8f) {
                hit = ro[k] >= mn[k] && ro[k] <= mx[k];
                continue;
            }
            float a = (mn[k] - ro[k]) / rd[k], z = (mx[k] - ro[k]) / rd[k];
            if (a > z) std::swap(a, z);
            t0 = std::max(t0, a);
            t1 = std::min(t1, z);
            hit = t0 <= t1;
        }
        if (hit && t0 < best) {
            best = t0;
            group = b.group;
        }
    }
    if (!std::isfinite(best)) return false;
    outT = best;
    outGroup = group;
    return true;
}

static bool rayPlayer(const Vec3& orig, const Vec3& dir, const PlayerHitbox& p, float maxT, float& outT, int& outGroup) {
    if (p.dog) return rayDog(orig, dir, p, maxT, outT, outGroup);
    // Transform ray into yaw-oriented character-local space (+X right, +Y up, +Z forward).
    const float c = std::cos(p.yaw), s = std::sin(p.yaw);
    const Vec3 o{orig.x - p.x, orig.y - p.y, orig.z - p.z};
    const Vec3 lo{o.x * c - o.z * s, o.y, o.x * s + o.z * c};
    const Vec3 ld{dir.x * c - dir.z * s, dir.y, dir.x * s + dir.z * c};

    const float height = p.height;
    const float sc = clampf(height / MatchConfig::kStandHeight, 0.55f, 1.15f);
    const float headR = MatchConfig::kHeadRadius;
    const float crouch = clampf(1.0f - sc, 0.0f, 1.0f);
    const float pr = clampf(p.prone, 0.0f, 1.0f);

    struct Cap {
        Vec3 a, b;
        float r;
        int group;
    };
    const float chestTop = std::max(1.16f * sc, height - headR * 2.05f);
    // Tactical corner lean shifts head & upper torso laterally while keeping legs planted (disabled when prone).
    const float lx = p.lean * 0.34f * (1.0f - pr);
    const float ly = -0.045f * std::fabs(p.lean) * (1.0f - pr);
    auto L = [&](Vec3 u, Vec3 q) -> Vec3 { return {lerpf(u.x, q.x, pr), lerpf(u.y, q.y, pr), lerpf(u.z, q.z, pr)}; };
    const Cap caps[7] = {
        // Head (sphere)
        {L({lx, height - headR - 0.02f + ly, 0.04f * crouch}, {0.0f, 0.34f, 0.48f}),
         L({lx, height - headR - 0.02f + ly, 0.04f * crouch}, {0.0f, 0.34f, 0.48f}), headR, HitHead},
        // Upper chest / thorax
        {L({lx * 0.40f, 1.13f * sc + ly * 0.35f, 0.0f}, {0.0f, 0.25f, 0.06f}),
         L({lx * 0.78f, chestTop + ly * 0.75f, 0.0f}, {0.0f, 0.30f, 0.32f}), lerpf(0.195f, 0.185f, pr), HitChest},
        // Left & right shoulders / upper arms
        {L({-0.21f + lx * 0.72f, 1.37f * sc + ly * 0.65f, 0.01f}, {-0.21f, 0.25f, 0.28f}),
         L({-0.23f + lx * 0.45f, 1.04f * sc + ly * 0.35f, 0.09f}, {-0.14f, 0.23f, 0.52f}), 0.085f, HitChest},
        {L({0.21f + lx * 0.72f, 1.37f * sc + ly * 0.65f, 0.01f}, {0.21f, 0.25f, 0.28f}),
         L({0.23f + lx * 0.45f, 1.04f * sc + ly * 0.35f, 0.09f}, {0.14f, 0.23f, 0.52f}), 0.085f, HitChest},
        // Stomach / lower torso
        {L({lx * 0.12f, 0.87f * sc, 0.0f}, {0.0f, 0.20f, -0.25f}),
         L({lx * 0.38f, 1.11f * sc + ly * 0.30f, 0.0f}, {0.0f, 0.24f, 0.06f}), lerpf(0.175f, 0.17f, pr), HitStomach},
        // Left & right legs (thigh + shin)
        {L({-0.095f, 0.82f * sc, 0.0f}, {-0.12f, 0.15f, -0.28f}),
         L({-0.095f, 0.08f * sc, 0.0f}, {-0.14f, 0.11f, -0.96f}), 0.105f, HitLegs},
        {L({0.095f, 0.82f * sc, 0.0f}, {0.12f, 0.15f, -0.28f}),
         L({0.095f, 0.08f * sc, 0.0f}, {0.14f, 0.11f, -0.96f}), 0.105f, HitLegs},
    };

    float bestT = std::numeric_limits<float>::infinity();
    int group = HitNone;
    for (const Cap& cap : caps) {
        float t = 0.0f;
        if (rayCapsule(lo, ld, cap.a, cap.b, cap.r, maxT, t)) {
            if (t < bestT || (cap.group == HitHead && t < bestT + 0.02f)) {
                bestT = t;
                group = cap.group;
            }
        }
    }

    if (!std::isfinite(bestT)) return false;
    outT = bestT;
    outGroup = group;
    return true;
}

bool sightBlockedBySmoke(const Vec3& a, const Vec3& b, const std::vector<SmokeCloud>& smokes) {
    if (smokes.empty()) return false;
    Vec3 ab = b - a;
    float lenSq = dot(ab, ab);
    if (lenSq < 1e-6f) return false;
    for (const auto& s : smokes) {
        if (s.ttl <= 0.0f) continue;
        float r = s.radius * 0.85f;
        float t = clampf(dot(s.center - a, ab) / lenSq, 0.0f, 1.0f);
        Vec3 closest = a + ab * t;
        if (lengthSq(closest - s.center) <= r * r) {
            return true;
        }
    }
    return false;
}

RayHit raycastWorld(
    const GameMap& map,
    const Vec3& origin,
    const Vec3& dir,
    float maxDist,
    const std::vector<PlayerHitbox>& players,
    int ignorePlayerId,
    const std::vector<SmokeCloud>* smokes,
    bool ignoreSmokes) {
    RayHit best;
    best.t = maxDist;

    // Ground plane y = 0
    if (dir.y < -1e-6f && origin.y > 0.0f) {
        float tg = -origin.y / dir.y;
        if (tg >= 0.01f && tg < best.t) {
            best.hit = true;
            best.t = tg;
            best.point = origin + dir * tg;
            best.normal = {0, 1, 0};
            best.hitPlayer = false;
            best.mat = map.ground;
        }
    }

    for (size_t bi = 0; bi < map.boxes.size(); ++bi) {
        const auto& box = map.boxes[bi];
        float bt = 0.0f;
        Vec3 bn{};
        if (rayMapBox(box, origin, dir, best.t, bt, bn)) {
            best.hit = true;
            best.t = bt;
            best.point = origin + dir * bt;
            best.normal = bn;
            best.hitPlayer = false;
            best.mat = box.mat;
            best.boxIndex = static_cast<int>(bi);
        }
    }

    for (const auto& ramp : map.ramps) {
        float rt = 0.0f;
        Vec3 rn{};
        if (rayMapRamp(ramp, origin, dir, best.t, rt, rn)) {
            best.hit = true;
            best.t = rt;
            best.point = origin + dir * rt;
            best.normal = rn;
            best.hitPlayer = false;
            best.mat = ramp.mat;
            best.boxIndex = -1;
        }
    }

    for (const auto& p : players) {
        if (!p.alive || p.id == ignorePlayerId) continue;
        float pt = 0.0f;
        int group = HitNone;
        if (rayPlayer(origin, dir, p, best.t, pt, group)) {
            if (!ignoreSmokes && smokes && sightBlockedBySmoke(origin, origin + dir * pt, *smokes)) {
                continue;
            }
            best.hit = true;
            best.t = pt;
            best.point = origin + dir * pt;
            best.normal = normalize(Vec3{best.point.x - p.x, 0.0f, best.point.z - p.z});
            best.hitPlayer = true;
            best.playerId = p.id;
            best.headshot = group == HitHead;
            best.hitGroup = group;
            best.boxIndex = -1;
        }
    }

    return best;
}

bool wallBetween(const GameMap& map, const Vec3& a, const Vec3& b) {
    Vec3 diff = b - a;
    float dist = length(diff);
    if (dist < 0.02f) return false;
    Vec3 dir = diff / dist;
    std::vector<PlayerHitbox> none;
    RayHit hit = raycastWorld(map, a, dir, dist - 0.05f, none, -1);
    return hit.hit && !hit.hitPlayer;
}

NavGrid buildNavGrid(const GameMap& map) {
    NavGrid g;
    // Box levels are laid out on whole metres; a level built from a model has doorways wherever its model has them,
    // and a one-metre cell centre may find no room in a 1.5 m doorway - half-metre cells there.
    g.cell = map.visualModel.empty() ? 1.0f : 0.5f;
    g.cols = static_cast<int>(std::ceil(map.width / g.cell));
    g.rows = static_cast<int>(std::ceil(map.depth / g.cell));
    g.blocked.assign(g.cols * g.rows, 0);
    g.floorY.assign(g.cols * g.rows, 0.0f);

    for (int j = 0; j < g.rows; ++j) {
        for (int i = 0; i < g.cols; ++i) {
            float x = (i + 0.5f) * g.cell;
            float z = (j + 0.5f) * g.cell;
            float fy = sampleTerrainY(map, x, z);
            g.floorY[j * g.cols + i] = fy;
            if (circleHitsWorld(map, x, z, fy, MatchConfig::kStandHeight, MatchConfig::kPlayerRadius)) {
                g.blocked[j * g.cols + i] = 1;
            }
        }
    }
    // A level built from a model has empty space outside its walls (inside the map's bounds but behind solid walls):
    // only what can be walked to from the spawns is open, so nothing ever plans a path - or puts a player - out there.
    if (!map.visualModel.empty() && (!map.spawnsT.empty() || !map.spawnsCT.empty())) {
        std::vector<uint8_t> seen(g.blocked.size(), 0);
        std::vector<int> stack;
        for (const auto* list : {&map.spawnsT, &map.spawnsCT})
            for (const SpawnPoint& sp : *list) {
                const int i = std::clamp(static_cast<int>(sp.x / g.cell), 0, g.cols - 1);
                const int j = std::clamp(static_cast<int>(sp.z / g.cell), 0, g.rows - 1);
                if (!g.blocked[j * g.cols + i] && !seen[j * g.cols + i]) {
                    seen[j * g.cols + i] = 1;
                    stack.push_back(j * g.cols + i);
                }
            }
        while (!stack.empty()) {
            const int k = stack.back();
            stack.pop_back();
            const int i = k % g.cols, j = k / g.cols;
            const int nb[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
            for (const auto& d : nb) {
                const int a = i + d[0], b = j + d[1];
                if (a < 0 || b < 0 || a >= g.cols || b >= g.rows) continue;
                const int n = b * g.cols + a;
                if (g.blocked[n] || seen[n]) continue;
                seen[n] = 1;
                stack.push_back(n);
            }
        }
        for (size_t k = 0; k < g.blocked.size(); ++k)
                if (!seen[k]) g.blocked[k] = 1;
    }
    return g;
}

static bool navOpen(const NavGrid& g, int i, int j) {
    if (i < 0 || j < 0 || i >= g.cols || j >= g.rows) return false;
    return g.blocked[j * g.cols + i] == 0;
}

static bool nearestNavOpen(const NavGrid& g, float x, float z, int& oi, int& oj) {
    int i0 = std::clamp(static_cast<int>(x / g.cell), 0, g.cols - 1);
    int j0 = std::clamp(static_cast<int>(z / g.cell), 0, g.rows - 1);
    if (navOpen(g, i0, j0)) {
        oi = i0; oj = j0;
        return true;
    }
    for (int r = 1; r < 14; ++r) {
        for (int dj = -r; dj <= r; ++dj) {
            for (int di = -r; di <= r; ++di) {
                if (std::abs(di) != r && std::abs(dj) != r) continue;
                if (navOpen(g, i0 + di, j0 + dj)) {
                    oi = i0 + di; oj = j0 + dj;
                    return true;
                }
            }
        }
    }
    return false;
}

bool segmentWalkable(const GameMap& map, float x0, float z0, float x1, float z1, float radius) {
    float dist = std::hypot(x1 - x0, z1 - z0);
    int steps = std::max(1, static_cast<int>(std::ceil(dist / 0.4f)));
    float prevY = sampleTerrainY(map, x0, z0);
    for (int i = 0; i <= steps; ++i) {
        float t = static_cast<float>(i) / static_cast<float>(steps);
        float x = lerpf(x0, x1, t);
        float z = lerpf(z0, z1, t);
        float fy = sampleTerrainY(map, x, z);
        if (std::fabs(fy - prevY) > 0.55f) return false;
        if (circleHitsWorld(map, x, z, fy, MatchConfig::kStandHeight, radius)) return false;
        prevY = fy;
    }
    return true;
}

std::vector<Vec3> findNavPath(const GameMap& map, const Vec3& from, const Vec3& to) {
    const NavGrid& g = map.nav;
    int si = 0, sj = 0, gi = 0, gj = 0;
    if (!nearestNavOpen(g, from.x, from.z, si, sj) || !nearestNavOpen(g, to.x, to.z, gi, gj)) {
        return {to};
    }

    Vec3 endPt{
        (gi + 0.5f) * g.cell,
        g.floorY[gj * g.cols + gi],
        (gj + 0.5f) * g.cell
    };
    if (!circleHitsWorld(map, to.x, to.z, sampleTerrainY(map, to.x, to.z), MatchConfig::kStandHeight, MatchConfig::kPlayerRadius)) {
        endPt = {to.x, sampleTerrainY(map, to.x, to.z), to.z};
    }

    if (si == gi && sj == gj) return {endPt};

    int total = g.cols * g.rows;
    std::vector<float> gScore(total, std::numeric_limits<float>::infinity());
    std::vector<int> parent(total, -1);
    std::vector<uint8_t> closed(total, 0);

    auto key = [&](int i, int j) { return j * g.cols + i; };
    int startKey = key(si, sj);
    int goalKey = key(gi, gj);
    gScore[startKey] = 0.0f;

    struct Node {
        int k;
        float f;
        bool operator>(const Node& o) const { return f > o.f; }
    };
    std::priority_queue<Node, std::vector<Node>, std::greater<Node>> pq;
    pq.push({startKey, std::hypot(static_cast<float>(si - gi), static_cast<float>(sj - gj))});

    static constexpr int dirs[8][2] = {
        {1, 0}, {-1, 0}, {0, 1}, {0, -1},
        {1, 1}, {1, -1}, {-1, 1}, {-1, -1}
    };

    while (!pq.empty()) {
        Node cur = pq.top();
        pq.pop();
        if (closed[cur.k]) continue;
        closed[cur.k] = 1;
        if (cur.k == goalKey) {
            std::vector<Vec3> path;
            int k = cur.k;
            while (k != -1) {
                int i = k % g.cols;
                int j = k / g.cols;
                path.push_back({(i + 0.5f) * g.cell, g.floorY[k], (j + 0.5f) * g.cell});
                k = parent[k];
            }
            std::reverse(path.begin(), path.end());
            path.back() = endPt;

            // Smooth line-of-walkability
            if (path.size() >= 3) {
                std::vector<Vec3> smoothed;
                smoothed.push_back(path[0]);
                size_t anchor = 0;
                for (size_t i = 2; i < path.size(); ++i) {
                    if (!segmentWalkable(map, path[anchor].x, path[anchor].z, path[i].x, path[i].z, MatchConfig::kPlayerRadius)) {
                        smoothed.push_back(path[i - 1]);
                        anchor = i - 1;
                    }
                }
                smoothed.push_back(path.back());
                return smoothed;
            }
            return path;
        }

        int ci = cur.k % g.cols;
        int cj = cur.k / g.cols;
        float cy = g.floorY[cur.k];

        for (auto& d : dirs) {
            int ni = ci + d[0];
            int nj = cj + d[1];
            if (!navOpen(g, ni, nj)) continue;
            if (d[0] != 0 && d[1] != 0) {
                if (!navOpen(g, ci + d[0], cj) || !navOpen(g, ci, cj + d[1])) continue;
            }
            int nk = key(ni, nj);
            if (closed[nk]) continue;
            if (std::fabs(g.floorY[nk] - cy) > 0.55f) continue;

            float step = (d[0] != 0 && d[1] != 0) ? 1.41421356f : 1.0f;
            float nextG = gScore[cur.k] + step;
            if (nextG < gScore[nk]) {
                gScore[nk] = nextG;
                parent[nk] = cur.k;
                float h = std::hypot(static_cast<float>(ni - gi), static_cast<float>(nj - gj));
                pq.push({nk, nextG + h});
            }
        }
    }
    return {endPt};
}

} // namespace us
