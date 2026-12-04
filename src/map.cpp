#include "map.h"
#include "level.h"
#include "props.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <queue>
#include <sstream>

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
    map.name = "vp_dustyard";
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
    b.push_back(makeWallRange(24.94f, 25.06f, 0.95f, 2.75f, 66.0f, 70.0f, SurfaceMat::Glass)); // B Window shootable glass pane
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
    learnMapTopology(map);
    loadMapIntel(map, mapIntelPath(map.name));
    return map;
}

GameMap makeFiringRangeMap() {
    GameMap map;
    map.name = "vp_firing_range";
    map.ground = SurfaceMat::Concrete;
    map.width = 36.0f;
    map.depth = 66.0f;
    map.defaultMood = 0;    // Crisp Daylight
    map.defaultWeather = 0; // Clear

    // Zero-radius placeholder sites (omits bomb site floor decals on the ballistic range)
    map.sites[0] = {'A', 18.0f, 0.0f, 22.0f, 0.0f};
    map.sites[1] = {'B', 18.0f, 0.0f, 45.0f, 0.0f};

    // Player shooting bay spawn (facing straight North downrange)
    map.spawnsT = {
        {18.0f, 0.0f, 8.5f, 0.0f},
        {14.0f, 0.0f, 8.5f, 0.0f},
        {22.0f, 0.0f, 8.5f, 0.0f},
    };
    // Target lane spawns (10m, 25m, 45m facing South toward the shooter)
    map.spawnsCT = {
        {14.5f, 0.0f, 21.5f, kPi},
        {21.5f, 0.0f, 21.5f, kPi},
        {14.5f, 0.0f, 36.5f, kPi},
        {21.5f, 0.0f, 36.5f, kPi},
        {14.5f, 0.0f, 54.5f, kPi},
        {21.5f, 0.0f, 54.5f, kPi},
    };

    auto& b = map.boxes;
    // Perimeter ballistic range walls + raised sand/concrete backstop berm
    b.push_back(makeWall(0.0f, 36.0f, 0.0f, 1.0f, 5.2f, SurfaceMat::Concrete));
    b.push_back(makeWall(0.0f, 36.0f, 64.5f, 66.0f, 6.2f, SurfaceMat::Sandstone));
    b.push_back(makeWall(0.0f, 1.0f, 0.0f, 66.0f, 5.2f, SurfaceMat::Concrete));
    b.push_back(makeWall(35.0f, 36.0f, 0.0f, 66.0f, 5.2f, SurfaceMat::Concrete));

    // Covered Armory Shooting Shelter (z = 1..12)
    b.push_back(makeWallRange(1.0f, 35.0f, 3.65f, 4.10f, 1.0f, 12.2f, SurfaceMat::DarkTrim)); // shelter roof slab
    b.push_back(makeWall(1.0f, 1.8f, 11.4f, 12.2f, 3.65f, SurfaceMat::Concrete));
    b.push_back(makeWall(11.0f, 11.6f, 11.4f, 12.2f, 3.65f, SurfaceMat::DarkTrim));
    b.push_back(makeWall(24.4f, 25.0f, 11.4f, 12.2f, 3.65f, SurfaceMat::DarkTrim));
    b.push_back(makeWall(34.2f, 35.0f, 11.4f, 12.2f, 3.65f, SurfaceMat::Concrete));

    // Shooting booth waist-high firing benches with a wide open walk-out center lane (x = 15..21)
    b.push_back(makeWall(1.8f, 14.8f, 11.1f, 12.0f, 0.96f, SurfaceMat::WoodCrate));
    b.push_back(makeWall(21.2f, 34.2f, 11.1f, 12.0f, 0.96f, SurfaceMat::WoodCrate));
    // Rear gear rack bench
    b.push_back(makeWall(10.0f, 26.0f, 1.0f, 2.2f, 0.92f, SurfaceMat::DarkTrim));

    // Left Lane: Bright Recoil Spray Pattern Wall at ~15m (x = 2.0..9.8, z = 25.5..26.2)
    b.push_back(makeWall(2.0f, 9.8f, 25.5f, 26.2f, 3.4f, SurfaceMat::DevWhite));
    b.push_back(makeWallRange(1.8f, 10.0f, 3.4f, 3.65f, 25.4f, 26.3f, SurfaceMat::DarkTrim));

    // Distance yard-line floor strips (10m, 25m, 45m) & side marker blocks
    b.push_back(makePlatform(10.5f, 25.5f, 0.03f, 21.3f, 21.7f, SurfaceMat::LineYellow));
    b.push_back(makePlatform(10.5f, 25.5f, 0.03f, 36.3f, 36.7f, SurfaceMat::LineYellow));
    b.push_back(makePlatform(10.5f, 25.5f, 0.03f, 54.3f, 54.7f, SurfaceMat::LineYellow));
    b.push_back(makeWall(10.0f, 11.2f, 21.0f, 22.0f, 0.85f, SurfaceMat::DevOrange));
    b.push_back(makeWall(10.0f, 11.2f, 36.0f, 37.0f, 0.85f, SurfaceMat::DevOrange));
    b.push_back(makeWall(10.0f, 11.2f, 54.0f, 55.0f, 0.85f, SurfaceMat::DevOrange));

    // Center tactical ballistic low cover barriers (clean sightlines to all 6 targets!)
    b.push_back(makeWall(17.4f, 18.6f, 28.0f, 29.0f, 1.05f, SurfaceMat::Concrete));
    b.push_back(makeWall(17.4f, 18.6f, 45.0f, 46.0f, 1.05f, SurfaceMat::Concrete));

    // Right Lane: CQB Breach & Destructible Cover Testing Bay (x = 26.5..34.5, z = 20..36)
    b.push_back(makeWall(26.5f, 29.3f, 24.5f, 25.0f, 3.1f, SurfaceMat::Brick));
    b.push_back(makeWall(31.1f, 35.0f, 24.5f, 25.0f, 3.1f, SurfaceMat::Brick));
    b.push_back(makeWallRange(29.3f, 31.1f, 2.35f, 3.1f, 24.5f, 25.0f, SurfaceMat::DarkTrim)); // doorway lintel
    // Destructible wooden crates for penetration/splinter testing
    b.push_back(makeCrate(27.0f, 28.4f, 0.0f, 1.25f, 18.0f, 19.4f, SurfaceMat::WoodCrate));
    b.push_back(makeCrate(31.8f, 33.2f, 0.0f, 1.25f, 28.0f, 29.4f, SurfaceMat::WoodCrate));
    // Breakable glass test pane in the left-side window frame
    b.push_back(makeWall(2.0f, 4.6f, 18.5f, 18.7f, 1.0f, SurfaceMat::Concrete));
    b.push_back(makeWallRange(2.0f, 4.6f, 1.0f, 2.4f, 18.55f, 18.65f, SurfaceMat::Glass));

    // Props: breachable wooden door in the right CQB bay + explosive red fuel drums + sandbag bunker
    MapProp door;
    door.type = PropType::Door;
    door.x = 30.2f;
    door.y = 0.0f;
    door.z = 24.75f;
    door.yaw = 0.0f;
    door.length = 1.65f;
    door.count = 230; // 2.30m tall
    map.props.push_back(door);

    MapProp drum1;
    drum1.type = PropType::Drum;
    drum1.x = 28.6f;
    drum1.y = 0.0f;
    drum1.z = 21.8f;
    drum1.variant = 1; // Explosive red fuel drum
    map.props.push_back(drum1);

    MapProp drum2;
    drum2.type = PropType::Drum;
    drum2.x = 31.2f;
    drum2.y = 0.0f;
    drum2.z = 32.5f;
    drum2.variant = 1; // Explosive red fuel drum
    map.props.push_back(drum2);

    MapProp bags;
    bags.type = PropType::Sandbags;
    bags.x = 6.2f;
    bags.y = 0.0f;
    bags.z = 36.5f;
    bags.yaw = 0.0f;
    bags.length = 3.2f;
    bags.count = 3;
    map.props.push_back(bags);

    // Overhead shelter lights so the firing bench looks sharp and bright
    map.lights.push_back({{8.0f, 3.4f, 7.0f}, {1.0f, 0.96f, 0.90f}, 7.0f, 14.0f});
    map.lights.push_back({{18.0f, 3.4f, 7.0f}, {1.0f, 0.96f, 0.90f}, 8.5f, 15.0f});
    map.lights.push_back({{28.0f, 3.4f, 7.0f}, {1.0f, 0.96f, 0.90f}, 7.0f, 14.0f});

    map.callouts = {
        {"Shooting Bay", 1.0f, 35.0f, 1.0f, 12.2f},
        {"Recoil Wall", 1.0f, 10.5f, 12.2f, 29.0f},
        {"CQB Breach Bay", 25.5f, 35.0f, 12.2f, 36.0f},
        {"10m Lane", 10.5f, 25.5f, 12.2f, 27.5f},
        {"25m Lane", 10.5f, 25.5f, 27.5f, 45.0f},
        {"45m Long Lane", 10.5f, 25.5f, 45.0f, 64.5f},
        {"Firing Range", 0.0f, 36.0f, 0.0f, 66.0f},
    };

    addPropColliders(map);
    map.nav = buildNavGrid(map);
    learnMapTopology(map);
    return map;
}

static GameMap& activeMap() {
    static GameMap map = makeDustyardMap();
    return map;
}

const GameMap& getGameMap() { return activeMap(); }

void setActiveMap(GameMap map) {
    map.nav = buildNavGrid(map);
    learnMapTopology(map);
    loadMapIntel(map, mapIntelPath(map.name));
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
        return {0.4f, 0.96f, 0.0f, 0.15f, 0.30f, 0.98f};
    case SurfaceMat::WoodCrate:
    case SurfaceMat::DevWood:
        return {2.2f, 0.65f, 0.05f, 0.36f, 0.65f, 0.90f};
    case SurfaceMat::Plaster:
    case SurfaceMat::DevWhite:
        return {3.5f, 0.58f, 0.06f, 0.38f, 0.68f, 0.78f};
    case SurfaceMat::MetalDoor:
    case SurfaceMat::DevMetal:
        return {7.5f, 0.45f, 0.26f, 0.52f, 0.75f, 0.50f};
    case SurfaceMat::Roof:
        return {5.5f, 0.48f, 0.14f, 0.44f, 0.70f, 0.62f};
    case SurfaceMat::SandGround:
    case SurfaceMat::Grass:
        return {10.0f, 0.35f, 0.0f, 0.22f, 0.45f, 0.60f};
    case SurfaceMat::Gravel:
        return {9.5f, 0.38f, 0.05f, 0.28f, 0.55f, 0.60f};
    case SurfaceMat::FloorTile:
    case SurfaceMat::DevFloor:
        return {11.0f, 0.35f, 0.14f, 0.48f, 0.72f, 0.70f};
    case SurfaceMat::Brick:
    case SurfaceMat::Sandstone:
        return {13.0f, 0.36f, 0.10f, 0.42f, 0.68f, 0.52f};
    default: // Concrete, Asphalt, Sidewalk, DarkTrim, Dev*
        return {16.0f, 0.35f, 0.14f, 0.45f, 0.70f, 0.50f};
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

static bool smokePointBlocked(const GameMap& map, const Vec3& pt) {
    if (pt.x < 0.25f || pt.z < 0.25f || pt.x > map.width - 0.25f || pt.z > map.depth - 0.25f) return true;
    const float floorY = sampleTerrainY(map, pt.x, pt.z);
    if (pt.y < floorY + 0.12f) return true;
    for (const MapBox& b : map.boxes) {
        if (b.broken) continue;
        if (pt.x < b.minX - 0.08f || pt.x > b.maxX + 0.08f || pt.y < b.minY - 0.08f || pt.y > b.maxY + 0.08f ||
            pt.z < b.minZ - 0.08f || pt.z > b.maxZ + 0.08f)
            continue;
        if (b.shape == BoxShape::Cylinder) {
            float cx = (b.minX + b.maxX) * 0.5f, cz = (b.minZ + b.maxZ) * 0.5f;
            float r = std::min(b.maxX - b.minX, b.maxZ - b.minZ) * 0.5f + 0.08f;
            float dx = pt.x - cx, dz = pt.z - cz;
            if (dx * dx + dz * dz > r * r) continue;
        } else if (b.shape == BoxShape::Obb) {
            float cx = (b.minX + b.maxX) * 0.5f, cz = (b.minZ + b.maxZ) * 0.5f;
            float c = std::cos(b.yaw), s = std::sin(b.yaw);
            float dx = pt.x - cx, dz = pt.z - cz;
            float lx = dx * c - dz * s, lz = dx * s + dz * c;
            if (lx < -b.hx - 0.08f || lx > b.hx + 0.08f || lz < -b.hz - 0.08f || lz > b.hz + 0.08f) continue;
        }
        return true;
    }
    return false;
}

void buildSmokeVolume(const GameMap& map, SmokeCloud& smoke) {
    smoke.voxels.clear();
    smoke.built = true;

    const float cell = 0.78f;
    const int rXZ = std::clamp(static_cast<int>(std::ceil(smoke.radius / cell)), 2, 6);
    const int minY = -2;
    const int maxY = 4;
    const int nx = rXZ * 2 + 1;
    const int ny = maxY - minY + 1;
    const int nz = rXZ * 2 + 1;
    const int total = nx * ny * nz;

    Vec3 origin = smoke.center;
    const float groundY = sampleTerrainY(map, origin.x, origin.z);
    if (origin.y < groundY + 0.45f) origin.y = groundY + 0.45f;

    auto idx = [&](int ix, int iy, int iz) { return (iy * nz + iz) * nx + ix; };
    auto cellPos = [&](int ix, int iy, int iz) -> Vec3 {
        return {origin.x + (ix - rXZ) * cell, origin.y + (iy + minY) * cell, origin.z + (iz - rXZ) * cell};
    };

    std::vector<uint8_t> visited(total, 0);
    struct Node {
        int ix, iy, iz;
        float dist;
    };
    std::vector<Node> queue;
    queue.reserve(256);

    int sx = rXZ, sy = -minY, sz = rXZ;
    // If the canister popped right against a wall, nudge the seed to the nearest open cell.
    if (smokePointBlocked(map, cellPos(sx, sy, sz))) {
        static constexpr int kNudge[7][3] = {{0, 1, 0}, {1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}, {0, 2, 0}, {0, -1, 0}};
        for (const auto& d : kNudge) {
            int tx = sx + d[0], ty = sy + d[1], tz = sz + d[2];
            if (tx >= 0 && tx < nx && ty >= 0 && ty < ny && tz >= 0 && tz < nz && !smokePointBlocked(map, cellPos(tx, ty, tz))) {
                sx = tx;
                sy = ty;
                sz = tz;
                break;
            }
        }
    }

    visited[idx(sx, sy, sz)] = 1;
    queue.push_back({sx, sy, sz, 0.0f});

    static constexpr int kDirs[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}, {0, 1, 0}, {0, -1, 0}};
    const float maxDist = smoke.radius * 1.12f;
    const size_t kMaxVoxels = 148;

    for (size_t head = 0; head < queue.size() && smoke.voxels.size() < kMaxVoxels; ++head) {
        const Node cur = queue[head];
        const Vec3 cp = cellPos(cur.ix, cur.iy, cur.iz);

        // Volumetric cloud profile: wider near floor/mid-height, gently tapered near top cap.
        const float relY = cp.y - origin.y;
        const float horizDist = std::hypot(cp.x - origin.x, cp.z - origin.z);
        const float effDist = std::hypot(horizDist, relY * 1.25f);
        if (effDist > smoke.radius * 1.05f) continue;

        SmokeVoxel v;
        v.pos = cp;
        const float edgeFade = clampf(1.0f - (effDist / (smoke.radius * 1.15f)) * 0.35f, 0.62f, 1.0f);
        v.density = edgeFade;
        v.maxDensity = edgeFade;
        v.delay = clampf(cur.dist / std::max(1.0f, smoke.radius * 1.45f), 0.0f, 0.78f);
        v.radius = cell * (0.98f + 0.18f * edgeFade);
        smoke.voxels.push_back(v);

        for (const auto& d : kDirs) {
            const int nix = cur.ix + d[0];
            const int niy = cur.iy + d[1];
            const int niz = cur.iz + d[2];
            if (nix < 0 || nix >= nx || niy < 0 || niy >= ny || niz < 0 || niz >= nz) continue;
            const int k = idx(nix, niy, niz);
            if (visited[k]) continue;
            const Vec3 np = cellPos(nix, niy, niz);
            // Smoke expands slightly slower upward and spills smoothly downward/horizontally.
            const float stepCost = (d[1] > 0) ? cell * 1.22f : (d[1] < 0 ? cell * 0.92f : cell);
            const float ndist = cur.dist + stepCost;
            if (ndist > maxDist) continue;
            if (smokePointBlocked(map, np)) continue;
            if (wallBetween(map, cp, np)) continue;
            visited[k] = 1;
            queue.push_back({nix, niy, niz, ndist});
        }
    }
}

void carveSmokeRay(std::vector<SmokeCloud>& smokes, const Vec3& a, const Vec3& b, float strength) {
    if (smokes.empty()) return;
    Vec3 ab = b - a;
    float lenSq = dot(ab, ab);
    if (lenSq < 1e-5f) return;
    const float holeR = 0.88f;
    const float holeR2 = holeR * holeR;
    for (SmokeCloud& s : smokes) {
        if (s.ttl <= 0.0f || s.voxels.empty()) continue;
        // Quick sphere reject before visiting voxels.
        float tc = clampf(dot(s.center - a, ab) / lenSq, 0.0f, 1.0f);
        Vec3 closeC = a + ab * tc;
        float bound = s.radius + 1.5f;
        if (lengthSq(closeC - s.center) > bound * bound) continue;
        for (SmokeVoxel& v : s.voxels) {
            float tv = clampf(dot(v.pos - a, ab) / lenSq, 0.0f, 1.0f);
            Vec3 cv = a + ab * tv;
            float d2 = lengthSq(cv - v.pos);
            if (d2 < holeR2) {
                float fall = 1.0f - std::sqrt(d2) / holeR;
                v.density = std::max(0.0f, v.density - strength * (0.45f + 0.55f * fall));
            }
        }
    }
}

void disperseSmokeBlast(std::vector<SmokeCloud>& smokes, const Vec3& origin, float blastRadius) {
    if (smokes.empty()) return;
    const float r = std::max(1.5f, blastRadius);
    for (SmokeCloud& s : smokes) {
        if (s.ttl <= 0.0f || s.voxels.empty()) continue;
        if (length(s.center - origin) > s.radius + r + 1.5f) continue;
        for (SmokeVoxel& v : s.voxels) {
            float d = length(v.pos - origin);
            if (d < r) {
                float clear = clampf(1.25f - d / r, 0.0f, 1.0f);
                v.density = std::max(0.0f, v.density - clear * 1.15f);
            }
        }
    }
}

bool sightBlockedBySmoke(const Vec3& a, const Vec3& b, const std::vector<SmokeCloud>& smokes) {
    if (smokes.empty()) return false;
    Vec3 ab = b - a;
    float lenSq = dot(ab, ab);
    if (lenSq < 1e-6f) return false;
    for (const auto& s : smokes) {
        if (s.ttl <= 0.0f) continue;
        if (s.voxels.empty()) {
            // Fallback for simple/unit-test spherical SmokeCloud instances without built voxels.
            float r = s.radius * 0.85f;
            float t = clampf(dot(s.center - a, ab) / lenSq, 0.0f, 1.0f);
            Vec3 closest = a + ab * t;
            if (lengthSq(closest - s.center) <= r * r) {
                return true;
            }
            continue;
        }
        // Quick sphere reject
        float tc = clampf(dot(s.center - a, ab) / lenSq, 0.0f, 1.0f);
        float bound = s.radius + 1.2f;
        if (lengthSq(a + ab * tc - s.center) > bound * bound) continue;

        const float age = std::max(0.0f, s.maxTtl - s.ttl);
        const float fade = clampf(s.ttl / 1.8f, 0.0f, 1.0f);
        float optical = 0.0f;
        for (const SmokeVoxel& v : s.voxels) {
            if (v.density < 0.24f || age < v.delay) continue;
            const float grow = clampf((age - v.delay) / 0.35f, 0.0f, 1.0f);
            const float vr = v.radius * 0.82f * grow;
            if (vr < 0.15f) continue;
            float tv = clampf(dot(v.pos - a, ab) / lenSq, 0.0f, 1.0f);
            float d2 = lengthSq(a + ab * tv - v.pos);
            if (d2 < vr * vr) {
                float core = 1.0f - std::sqrt(d2) / vr;
                optical += v.density * fade * grow * (0.45f + 0.55f * core);
                if (optical >= 0.72f) return true;
            }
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
    bool ignoreSmokes,
    bool ignoreGlass) {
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
        if (ignoreGlass && box.mat == SurfaceMat::Glass) continue;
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

bool wallBetween(const GameMap& map, const Vec3& a, const Vec3& b, bool ignoreGlass) {
    Vec3 diff = b - a;
    float dist = length(diff);
    if (dist < 0.02f) return false;
    Vec3 dir = diff / dist;
    std::vector<PlayerHitbox> none;
    RayHit hit = raycastWorld(map, a, dir, dist - 0.05f, none, -1, nullptr, true, ignoreGlass);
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

    // Model-based maps (e.g. imported VPK maps) use 0.5m nav cells whose centers can sit up to 0.25m off a
    // doorway's centerline; using a 0.28m cell-test radius avoids falsely sealing 1.1-1.3m doorways that a
    // 0.38m-radius player walks through cleanly.
    const float navTestRadius = map.visualModel.empty() ? MatchConfig::kPlayerRadius : 0.28f;
    for (int j = 0; j < g.rows; ++j) {
        for (int i = 0; i < g.cols; ++i) {
            float x = (i + 0.5f) * g.cell;
            float z = (j + 0.5f) * g.cell;
            float fy = sampleTerrainY(map, x, z);
            g.floorY[j * g.cols + i] = fy;
            if (circleHitsWorld(map, x, z, fy, MatchConfig::kStandHeight, navTestRadius)) {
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
                const int i0 = std::clamp(static_cast<int>(sp.x / g.cell), 0, g.cols - 1);
                const int j0 = std::clamp(static_cast<int>(sp.z / g.cell), 0, g.rows - 1);
                int si = i0, sj = j0;
                if (g.blocked[sj * g.cols + si]) {
                    bool found = false;
                    for (int r = 1; r <= 2 && !found; ++r)
                        for (int dj = -r; dj <= r && !found; ++dj)
                            for (int di = -r; di <= r && !found; ++di) {
                                int ni = i0 + di, nj = j0 + dj;
                                if (ni >= 0 && nj >= 0 && ni < g.cols && nj < g.rows && !g.blocked[nj * g.cols + ni]) {
                                    si = ni; sj = nj; found = true;
                                }
                            }
                }
                if (!g.blocked[sj * g.cols + si] && !seen[sj * g.cols + si]) {
                    seen[sj * g.cols + si] = 1;
                    stack.push_back(sj * g.cols + si);
                }
            }
        while (!stack.empty()) {
            const int k = stack.back();
            stack.pop_back();
            const int i = k % g.cols, j = k / g.cols;
            const float ky = g.floorY[k];
            const int nb[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
            for (const auto& d : nb) {
                const int a = i + d[0], b = j + d[1];
                if (a < 0 || b < 0 || a >= g.cols || b >= g.rows) continue;
                const int n = b * g.cols + a;
                if (g.blocked[n] || seen[n]) continue;
                const float dy = g.floorY[n] - ky;
                if (dy > 0.58f || dy < -2.6f) continue;
                seen[n] = 1;
                stack.push_back(n);
            }
        }
        for (size_t k = 0; k < g.blocked.size(); ++k)
                if (!seen[k]) g.blocked[k] = 1;
    }
    // Precompute obstacle clearance distance field (multi-source BFS from blocked cells & map edges)
    // so A* naturally routes down corridor/doorway centers instead of scraping props, vehicles, and corners.
    {
        const int total = g.cols * g.rows;
        g.clearance.assign(total, 8);
        std::vector<int> q;
        q.reserve(total);
        for (int j = 0; j < g.rows; ++j) {
            for (int i = 0; i < g.cols; ++i) {
                const int k = j * g.cols + i;
                if (g.blocked[k] || i == 0 || j == 0 || i == g.cols - 1 || j == g.rows - 1) {
                    g.clearance[k] = g.blocked[k] ? 0 : 1;
                    q.push_back(k);
                }
            }
        }
        static constexpr int nb[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
        for (size_t head = 0; head < q.size(); ++head) {
            const int k = q[head];
            const uint8_t d0 = g.clearance[k];
            if (d0 >= 6) continue;
            const int ci = k % g.cols, cj = k / g.cols;
            for (const auto& d : nb) {
                const int ni = ci + d[0], nj = cj + d[1];
                if (ni < 0 || nj < 0 || ni >= g.cols || nj >= g.rows) continue;
                const int nk = nj * g.cols + ni;
                if (g.clearance[nk] > d0 + 1) {
                    g.clearance[nk] = static_cast<uint8_t>(d0 + 1);
                    q.push_back(nk);
                }
            }
        }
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
        const float dy = fy - prevY;
        if (dy > 0.55f || dy < -2.2f) return false;
        if (circleHitsWorld(map, x, z, fy, MatchConfig::kStandHeight, radius)) return false;
        prevY = fy;
    }
    return true;
}

std::vector<Vec3> findNavPath(const GameMap& map, const Vec3& from, const Vec3& to,
                              Team cautionTeam, float cautionWeight,
                              const int* avoidCells, int avoidCount) {
    const NavGrid& g = map.nav;
    int si = 0, sj = 0, gi = 0, gj = 0;
    if (!nearestNavOpen(g, from.x, from.z, si, sj) || !nearestNavOpen(g, to.x, to.z, gi, gj)) {
        return {};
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
    const bool hasIntel = map.intel.cols == g.cols && map.intel.rows == g.rows &&
                          static_cast<int>(map.intel.stuck.size()) == total;
    const std::vector<float>* dangerGrid = nullptr;
    if (hasIntel && cautionWeight > 0.01f) {
        const auto& dg = (cautionTeam == Team::T) ? map.intel.dangerT : map.intel.dangerCT;
        if (static_cast<int>(dg.size()) == total) dangerGrid = &dg;
    }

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

            // Smooth line-of-walkability with generous prop/corner margin so diagonals never clip crates, cars, or doorframes.
            if (path.size() >= 3) {
                std::vector<Vec3> smoothed;
                smoothed.push_back(path[0]);
                size_t anchor = 0;
                for (size_t i = 2; i < path.size(); ++i) {
                    bool keepBend = !segmentWalkable(map, path[anchor].x, path[anchor].z, path[i].x, path[i].z,
                                                     MatchConfig::kPlayerRadius * 1.32f);
                    if (!keepBend && hasIntel && cautionWeight > 0.25f && i - anchor > 6) keepBend = true;
                    if (keepBend) {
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
            const float dy = g.floorY[nk] - cy;
            if (dy > 0.56f || dy < -2.6f) continue;

            float step = (d[0] != 0 && d[1] != 0) ? 1.41421356f : 1.0f;
            if (dy < -0.6f) step += 0.5f; // slight preference for ramps over steep drops unless shorter
            // Clearance distance-field repulsion keeps bots centered through doorways, alleys, and around props/cars.
            if (static_cast<int>(g.clearance.size()) == total) {
                const uint8_t clr = g.clearance[nk];
                if (clr <= 1) step += 0.85f;
                else if (clr == 2) step += 0.22f;
            } else if (!navOpen(g, ni + 1, nj) || !navOpen(g, ni - 1, nj) || !navOpen(g, ni, nj + 1) || !navOpen(g, ni, nj - 1)) {
                step += 0.55f;
            }
            if (avoidCells && avoidCount > 0) {
                for (int ai = 0; ai < avoidCount; ++ai) {
                    if (avoidCells[ai] == nk) {
                        step += 18.0f;
                        break;
                    }
                }
            }
            if (hasIntel) {
                if (map.intel.stuck[nk] > 0.01f) step += std::min(16.0f, map.intel.stuck[nk] * 4.5f);
                if (dangerGrid && (*dangerGrid)[nk] > 0.01f) step += std::min(12.0f, (*dangerGrid)[nk] * cautionWeight);
            }
            float nextG = gScore[cur.k] + step;
            if (nextG < gScore[nk]) {
                gScore[nk] = nextG;
                parent[nk] = cur.k;
                float h = std::hypot(static_cast<float>(ni - gi), static_cast<float>(nj - gj));
                pq.push({nk, nextG + h});
            }
        }
    }
    // Goal cell is disconnected / unreachable: return empty so bots abandon unreachable goals instead of walking into walls!
    return {};
}

// ---------------------------------------------------------------------------------------------------------------
// Automatic Map Topology Learning & Persistent Per-Map Bot Intelligence (.botbrain)
// ---------------------------------------------------------------------------------------------------------------

static std::vector<float> navDistanceField(const NavGrid& g, const std::vector<Vec3>& seeds) {
    const int total = g.cols * g.rows;
    std::vector<float> dist(total, 1e9f);
    if (total <= 0) return dist;
    struct N { int k; float d; bool operator>(const N& o) const { return d > o.d; } };
    std::priority_queue<N, std::vector<N>, std::greater<N>> pq;
    for (const Vec3& s : seeds) {
        int i = 0, j = 0;
        if (!nearestNavOpen(g, s.x, s.z, i, j)) continue;
        int k = j * g.cols + i;
        if (dist[k] > 0.0f) {
            dist[k] = 0.0f;
            pq.push({k, 0.0f});
        }
    }
    static constexpr int dirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    while (!pq.empty()) {
        N cur = pq.top();
        pq.pop();
        if (cur.d > dist[cur.k] + 1e-4f) continue;
        int ci = cur.k % g.cols, cj = cur.k / g.cols;
        float cy = g.floorY[cur.k];
        for (const auto& d : dirs) {
            int ni = ci + d[0], nj = cj + d[1];
            if (!navOpen(g, ni, nj)) continue;
            int nk = nj * g.cols + ni;
            const float dy = g.floorY[nk] - cy;
            if (dy > 0.56f || dy < -2.6f) continue;
            float nd = cur.d + g.cell;
            if (nd < dist[nk]) {
                dist[nk] = nd;
                pq.push({nk, nd});
            }
        }
    }
    return dist;
}

uint64_t mapGeometryHash(const GameMap& map) {
    uint64_t h = 14695981039346656037ull;
    auto mix = [&](uint64_t v) {
        h ^= v;
        h *= 1099511628211ull;
    };
    auto mixF = [&](float f) {
        // Quantize to millimetres so tiny text-format rounding never spuriously invalidates a .botbrain.
        int64_t q = static_cast<int64_t>(std::llround(static_cast<double>(f) * 1000.0));
        mix(static_cast<uint64_t>(q));
    };
    mixF(map.width);
    mixF(map.depth);
    mix(static_cast<uint64_t>(map.boxes.size()));
    for (const MapBox& b : map.boxes) {
        mixF(b.minX); mixF(b.maxX);
        mixF(b.minY); mixF(b.maxY);
        mixF(b.minZ); mixF(b.maxZ);
        mix(static_cast<uint64_t>(b.kind));
        mix(static_cast<uint64_t>(b.shape));
        if (b.shape == BoxShape::Obb) {
            mixF(b.yaw); mixF(b.hx); mixF(b.hz);
        }
    }
    mix(static_cast<uint64_t>(map.ramps.size()));
    for (const MapRamp& r : map.ramps) {
        mixF(r.minX); mixF(r.maxX);
        mixF(r.minZ); mixF(r.maxZ);
        mixF(r.y0); mixF(r.y1);
        mix(r.alongX ? 1ull : 0ull);
    }
    mix(static_cast<uint64_t>(map.spawnsT.size()));
    for (const SpawnPoint& sp : map.spawnsT) { mixF(sp.x); mixF(sp.y); mixF(sp.z); }
    mix(static_cast<uint64_t>(map.spawnsCT.size()));
    for (const SpawnPoint& sp : map.spawnsCT) { mixF(sp.x); mixF(sp.y); mixF(sp.z); }
    for (int i = 0; i < 2; ++i) { mixF(map.sites[i].x); mixF(map.sites[i].y); mixF(map.sites[i].z); }
    if (map.hasFlag) { mix(1ull); mixF(map.flagSpot.x); mixF(map.flagSpot.y); mixF(map.flagSpot.z); }
    if (map.hasExtract) { mix(2ull); mixF(map.extractSpot.x); mixF(map.extractSpot.y); mixF(map.extractSpot.z); }
    return h;
}

void learnMapTopology(GameMap& map) {
    const NavGrid& g = map.nav;
    MapIntel& intel = map.intel;
    intel.cols = g.cols;
    intel.rows = g.rows;
    intel.cell = g.cell;
    intel.geomHash = mapGeometryHash(map);
    const int total = g.cols * g.rows;
    if (static_cast<int>(intel.dangerT.size()) != total) {
        intel.dangerT.assign(total, 0.0f);
        intel.dangerCT.assign(total, 0.0f);
        intel.stuck.assign(total, 0.0f);
    }
    intel.holdSite[0].clear();
    intel.holdSite[1].clear();
    intel.chokes.clear();
    intel.flankWaypoints.clear();
    if (total <= 0) return;

    auto cellPos = [&](int i, int j) {
        return Vec3{(i + 0.5f) * g.cell, g.floorY[j * g.cols + i], (j + 0.5f) * g.cell};
    };

    std::vector<Vec3> seedsT, seedsCT;
    for (const SpawnPoint& sp : map.spawnsT) seedsT.push_back({sp.x, sp.y, sp.z});
    for (const SpawnPoint& sp : map.spawnsCT) seedsCT.push_back({sp.x, sp.y, sp.z});
    const std::vector<float> distT = navDistanceField(g, seedsT);
    const std::vector<float> distCT = navDistanceField(g, seedsCT);

    // Helper: count nearby blocked cells (1..2 ring) to identify cover-backed angles and narrow choke corridors.
    auto wallNear = [&](int i, int j, int r) {
        int cnt = 0;
        for (int dj = -r; dj <= r; ++dj)
            for (int di = -r; di <= r; ++di)
                if ((di || dj) && !navOpen(g, i + di, j + dj)) ++cnt;
        return cnt;
    };

    // Helper: trace downhill along a distance field to find where enemies approach from (for pre-aim watch points!).
    // Tolerates grazing a corner/crate briefly and falls back to an 8-ray enemy-side sightline scan if needed.
    auto traceApproach = [&](int i, int j, const std::vector<float>& df, int steps) {
        int ci = i, cj = j;
        const Vec3 origin = cellPos(i, j);
        Vec3 best = origin;
        float bestDist = 0.0f;
        Vec3 eye0 = origin + Vec3{0.0f, MatchConfig::kStandEye, 0.0f};
        int blockedRun = 0;
        for (int s = 0; s < steps; ++s) {
            int bi = ci, bj = cj;
            float bd = df[cj * g.cols + ci];
            for (int dj = -1; dj <= 1; ++dj) {
                for (int di = -1; di <= 1; ++di) {
                    if (!di && !dj) continue;
                    int ni = ci + di, nj = cj + dj;
                    if (!navOpen(g, ni, nj)) continue;
                    int nk = nj * g.cols + ni;
                    if (df[nk] < bd) {
                        bd = df[nk];
                        bi = ni;
                        bj = nj;
                    }
                }
            }
            if (bi == ci && bj == cj) break;
            ci = bi;
            cj = bj;
            Vec3 cand = cellPos(ci, cj);
            if (!wallBetween(map, eye0, cand + Vec3{0.0f, 1.35f, 0.0f})) {
                float d = std::hypot(cand.x - origin.x, cand.z - origin.z);
                if (d > bestDist) {
                    best = cand;
                    bestDist = d;
                }
                blockedRun = 0;
            } else {
                if (++blockedRun >= 5) break;
            }
        }
        if (bestDist < 3.5f) {
            // Sweep 8 directions to find the furthest visible point leading toward lower enemy distance.
            const float curD = df[j * g.cols + i];
            float bestScore = -1e9f;
            for (int a = 0; a < 8; ++a) {
                const float ang = static_cast<float>(a) * (kPi * 0.25f);
                const float dx = std::cos(ang), dz = std::sin(ang);
                for (float dist = 4.0f; dist <= 16.0f; dist += 2.5f) {
                    int ni = static_cast<int>((origin.x + dx * dist) / g.cell);
                    int nj = static_cast<int>((origin.z + dz * dist) / g.cell);
                    if (!navOpen(g, ni, nj)) break;
                    Vec3 cand = cellPos(ni, nj);
                    if (wallBetween(map, eye0, cand + Vec3{0.0f, 1.35f, 0.0f})) break;
                    const float nd = df[nj * g.cols + ni];
                    float sc = dist * 0.7f + (nd < 1e8f ? (curD - nd) * 1.5f : 0.0f);
                    if (sc > bestScore) {
                        bestScore = sc;
                        best = cand;
                        bestDist = dist;
                    }
                }
            }
        }
        return best;
    };

    const int stride = g.cell < 0.75f ? 3 : 2;
    const int covR = g.cell < 0.75f ? 3 : 2;
    const int covMax = ((2 * covR + 1) * (2 * covR + 1) - 1) * 3 / 4;

    // 1. Learn Tactical Defense / Post-Plant Hold Spots around Site A & Site B
    for (int s = 0; s < 2; ++s) {
        const Vec3 siteC{map.sites[s].x, map.sites[s].y, map.sites[s].z};
        std::vector<TacticalSpot> cands;
        const int rCells = static_cast<int>(std::ceil(18.0f / g.cell));
        int si = std::clamp(static_cast<int>(siteC.x / g.cell), 0, g.cols - 1);
        int sj = std::clamp(static_cast<int>(siteC.z / g.cell), 0, g.rows - 1);
        for (int j = std::max(1, sj - rCells); j < std::min(g.rows - 1, sj + rCells); j += stride) {
            for (int i = std::max(1, si - rCells); i < std::min(g.cols - 1, si + rCells); i += stride) {
                int k = j * g.cols + i;
                if (g.blocked[k] || distT[k] > 1e8f || distCT[k] > 1e8f) continue;
                Vec3 p = cellPos(i, j);
                float dSite = std::hypot(p.x - siteC.x, p.z - siteC.z);
                if (dSite < 2.5f || dSite > 17.5f) continue;
                int wn = wallNear(i, j, covR);
                if (wn < 1 || wn > covMax) continue; // want cover nearby, not dead-end closet or wide-open field
                Vec3 watch = traceApproach(i, j, distT, static_cast<int>(18.0f / g.cell));
                float sightLen = std::hypot(watch.x - p.x, watch.z - p.z);
                if (sightLen < 3.0f) continue;
                bool seesSite = !wallBetween(map, p + Vec3{0, MatchConfig::kStandEye, 0}, siteC + Vec3{0, 1.2f, 0});
                float sc = sightLen * 1.2f + (seesSite ? 8.0f : 0.0f) + (p.y - siteC.y) * 2.5f - std::fabs(dSite - 8.5f) * 0.5f;
                cands.push_back({p, watch, sc});
            }
        }
        std::sort(cands.begin(), cands.end(), [](const TacticalSpot& a, const TacticalSpot& b) { return a.score > b.score; });
        for (const TacticalSpot& c : cands) {
            bool far = true;
            for (const TacticalSpot& kept : intel.holdSite[s])
                if (std::hypot(c.pos.x - kept.pos.x, c.pos.z - kept.pos.z) < 5.5f) { far = false; break; }
            if (far) {
                intel.holdSite[s].push_back(c);
                if (intel.holdSite[s].size() >= 6) break;
            }
        }
    }

    // 2. Learn Contested Mid-Map Choke Points & Doorways (meeting line where distT ≈ distCT)
    {
        const float meetTol = std::max(12.0f, (map.width + map.depth) * 0.08f);
        std::vector<TacticalSpot> cands;
        for (int j = 2; j < g.rows - 2; j += stride) {
            for (int i = 2; i < g.cols - 2; i += stride) {
                int k = j * g.cols + i;
                if (g.blocked[k] || distT[k] > 1e8f || distCT[k] > 1e8f) continue;
                float diff = std::fabs(distT[k] - distCT[k]);
                if (diff > meetTol) continue;
                int wn = wallNear(i, j, covR);
                if (wn < 2 || wn > covMax) continue;
                Vec3 p = cellPos(i, j);
                Vec3 watch = traceApproach(i, j, distT[k] <= distCT[k] ? distCT : distT, static_cast<int>(16.0f / g.cell));
                float sightLen = std::hypot(watch.x - p.x, watch.z - p.z);
                if (sightLen < 3.0f) continue;
                float sc = (meetTol - diff) * 1.2f + sightLen * 0.8f + static_cast<float>(std::min(wn, 14)) * 0.6f;
                cands.push_back({p, watch, sc});
            }
        }
        std::sort(cands.begin(), cands.end(), [](const TacticalSpot& a, const TacticalSpot& b) { return a.score > b.score; });
        for (const TacticalSpot& c : cands) {
            bool far = true;
            for (const TacticalSpot& kept : intel.chokes)
                if (std::hypot(c.pos.x - kept.pos.x, c.pos.z - kept.pos.z) < 10.5f) { far = false; break; }
            if (far) {
                intel.chokes.push_back(c);
                if (intel.chokes.size() >= 8) break;
            }
        }
    }

    // 3. Learn Distinct Flank & Lane Waypoints across callouts + map quadrants
    {
        auto tryAddFlank = [&](Vec3 pt) {
            int oi = 0, oj = 0;
            if (!nearestNavOpen(g, pt.x, pt.z, oi, oj)) return;
            int k = oj * g.cols + oi;
            if (distT[k] > 1e8f && distCT[k] > 1e8f) return;
            Vec3 p = cellPos(oi, oj);
            for (const Vec3& q : intel.flankWaypoints)
                if (std::hypot(p.x - q.x, p.z - q.z) < 9.5f) return;
            intel.flankWaypoints.push_back(p);
        };
        for (const CalloutZone& cz : map.callouts)
            tryAddFlank({(cz.minX + cz.maxX) * 0.5f, 0.0f, (cz.minZ + cz.maxZ) * 0.5f});
        for (const TacticalSpot& ch : intel.chokes) tryAddFlank(ch.pos);
        // Also ensure coverage across 4x4 map sectors
        for (int sz = 0; sz < 4; ++sz)
            for (int sx = 0; sx < 4; ++sx)
                tryAddFlank({(sx + 0.5f) * map.width * 0.25f, 0.0f, (sz + 0.5f) * map.depth * 0.25f});
    }

    // Populate patrol lists cleanly on maps that only had naive midpoint fallbacks
    if (map.patrolT.size() <= 4 && !intel.flankWaypoints.empty()) {
        for (const TacticalSpot& ch : intel.chokes) map.patrolT.push_back(ch.pos);
        for (const Vec3& fw : intel.flankWaypoints)
            if (map.patrolT.size() < 14) map.patrolT.push_back(fw);
    }
    if (map.patrolCT.size() <= 4 && !intel.flankWaypoints.empty()) {
        for (const TacticalSpot& ch : intel.chokes) map.patrolCT.push_back(ch.pos);
        for (const Vec3& fw : intel.flankWaypoints)
            if (map.patrolCT.size() < 14) map.patrolCT.push_back(fw);
    }
}

std::string mapIntelPath(const std::string& mapName) {
    std::string clean;
    for (char c : mapName) {
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-') clean.push_back(c);
        else if (c >= 'A' && c <= 'Z') clean.push_back(static_cast<char>(c - 'A' + 'a'));
        else clean.push_back('_');
    }
    if (clean.empty()) clean = "map";
    return levelsDirectory() + "cache\\" + clean + ".botbrain";
}

bool loadMapIntel(GameMap& map, const std::string& path) {
    std::ifstream f(path);
    if (!f) return false;
    std::string hdr;
    int ver = 0;
    if (!(f >> hdr >> ver) || hdr != "vectorpoint-botbrain" || ver != 1) return false;
    int cols = 0, rows = 0;
    float cell = 1.0f;
    std::string tag;
    if (!(f >> tag >> cols >> rows >> cell) || tag != "grid") return false;
    if (cols != map.intel.cols || rows != map.intel.rows || std::fabs(cell - map.intel.cell) > 0.02f) return false;
    const int total = cols * rows;
    std::string line;
    std::getline(f, line);
    std::vector<float> tmpDangerT(total, 0.0f);
    std::vector<float> tmpDangerCT(total, 0.0f);
    std::vector<float> tmpStuck(total, 0.0f);
    std::vector<Vec3> tmpHotspots;
    uint32_t loadedMatches = 0, loadedSamples = 0;
    while (std::getline(f, line)) {
        std::istringstream in(line);
        std::string k;
        if (!(in >> k)) continue;
        if (k == "geom") {
            uint64_t savedHash = 0;
            if ((in >> std::hex >> savedHash >> std::dec) && map.intel.geomHash != 0 && savedHash != map.intel.geomHash) {
                return false; // map geometry changed since this .botbrain was recorded — keep fresh topology!
            }
        } else if (k == "stats") {
            in >> loadedMatches >> loadedSamples;
        } else if (k == "dt" || k == "dc" || k == "st") {
            int idx = -1;
            float val = 0.0f;
            if ((in >> idx >> val) && idx >= 0 && idx < total && val > 0.0f) {
                if (k == "dt") tmpDangerT[idx] = std::clamp(val, 0.0f, 10.0f);
                else if (k == "dc") tmpDangerCT[idx] = std::clamp(val, 0.0f, 10.0f);
                else tmpStuck[idx] = std::clamp(val, 0.0f, 10.0f);
            }
        } else if (k == "hot") {
            Vec3 p{};
            if ((in >> p.x >> p.y >> p.z) && tmpHotspots.size() < 48) tmpHotspots.push_back(p);
        }
    }
    map.intel.matchesLearned = loadedMatches;
    map.intel.samplesLearned = loadedSamples;
    map.intel.dangerT = std::move(tmpDangerT);
    map.intel.dangerCT = std::move(tmpDangerCT);
    map.intel.stuck = std::move(tmpStuck);
    map.intel.hotspots = std::move(tmpHotspots);
    return true;
}

bool saveMapIntel(const GameMap& map, const std::string& path) {
    const MapIntel& in = map.intel;
    if (in.cols <= 0 || in.rows <= 0) return false;
    // Ensure levels/cache directory exists
    std::error_code ec;
    std::filesystem::create_directories(levelsDirectory() + "cache", ec);
    std::ofstream f(path, std::ios::trunc);
    if (!f) return false;
    const uint64_t gh = in.geomHash != 0 ? in.geomHash : mapGeometryHash(map);
    f << "vectorpoint-botbrain 1\n";
    f << "grid " << in.cols << " " << in.rows << " " << in.cell << "\n";
    f << "geom " << std::hex << gh << std::dec << "\n";
    f << "stats " << in.matchesLearned << " " << in.samplesLearned << "\n";
    const int total = in.cols * in.rows;
    auto writeGrid = [&](const char* tag, const std::vector<float>& g) {
        if (static_cast<int>(g.size()) != total) return;
        for (int i = 0; i < total; ++i)
            if (g[i] >= 0.05f) f << tag << " " << i << " " << g[i] << "\n";
    };
    writeGrid("dt", in.dangerT);
    writeGrid("dc", in.dangerCT);
    writeGrid("st", in.stuck);
    for (const Vec3& h : in.hotspots) f << "hot " << h.x << " " << h.y << " " << h.z << "\n";
    return static_cast<bool>(f);
}

static void splatIntelGrid(MapIntel& in, std::vector<float>& grid, const Vec3& pos, float amount, int radiusCells) {
    if (in.cols <= 0 || in.rows <= 0 || static_cast<int>(grid.size()) != in.cols * in.rows) return;
    int ci = std::clamp(static_cast<int>(pos.x / in.cell), 0, in.cols - 1);
    int cj = std::clamp(static_cast<int>(pos.z / in.cell), 0, in.rows - 1);
    for (int dj = -radiusCells; dj <= radiusCells; ++dj) {
        for (int di = -radiusCells; di <= radiusCells; ++di) {
            int i = ci + di, j = cj + dj;
            if (i < 0 || j < 0 || i >= in.cols || j >= in.rows) continue;
            float d = std::hypot(static_cast<float>(di), static_cast<float>(dj));
            if (d > static_cast<float>(radiusCells) + 0.25f) continue;
            float w = 1.0f - d / (static_cast<float>(radiusCells) + 1.0f);
            float& cell = grid[j * in.cols + i];
            cell = std::min(10.0f, cell * 0.96f + amount * w);
        }
    }
    in.samplesLearned += 1;
}

void recordMapDanger(Team victimTeam, const Vec3& pos, float amount) {
    GameMap& m = activeMap();
    auto& g = (victimTeam == Team::T) ? m.intel.dangerT : m.intel.dangerCT;
    splatIntelGrid(m.intel, g, pos, amount, m.intel.cell < 0.75f ? 3 : 2);
}

void recordMapStuck(const Vec3& pos, float amount) {
    GameMap& m = activeMap();
    splatIntelGrid(m.intel, m.intel.stuck, pos, amount, 1);
}

void recordMapEngagement(const Vec3& pos) {
    GameMap& m = activeMap();
    for (Vec3& h : m.intel.hotspots) {
        if (std::hypot(h.x - pos.x, h.z - pos.z) < 6.0f) {
            h = (h * 0.75f) + (pos * 0.25f);
            return;
        }
    }
    if (m.intel.hotspots.size() < 48) m.intel.hotspots.push_back(pos);
    else m.intel.hotspots[m.intel.samplesLearned % 48] = pos;
}

void saveActiveMapIntel(bool incrementMatch) {
    GameMap& m = activeMap();
    if (incrementMatch) m.intel.matchesLearned += 1;
    saveMapIntel(m, mapIntelPath(m.name));
}

} // namespace us
