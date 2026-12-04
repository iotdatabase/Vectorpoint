#pragma once
#include "vecmath.h"
#include "weapons.h"
#include <cstdint>
#include <string>
#include <vector>

namespace us {

enum class SurfaceMat : uint8_t {
    Sandstone,
    Concrete,
    WoodCrate,
    MetalDoor,
    DarkTrim,
    FloorTile,
    SandGround, // the outdoor sandy ground of de_dustyard
    // Town set (roads, sidewalks, buildings, yards, rail beds): CC0 scans from Poly Haven, see textures/CREDITS.txt
    Asphalt,
    Sidewalk,   // concrete paving slabs
    Brick,
    Plaster,
    Roof,       // grey roof tiles
    Grass,
    Gravel,     // rail ballast, yards
    LineWhite,  // road marking paint
    LineYellow,
    Glass,      // breakable translucent window glass
    // Prototype "dev" set (Source-engine test-room look): flat colours with measurement grids, meant to be
    // swapped for real textures later.
    DevOrange,  // walls: saturated orange, white measurement grid
    DevGrey,    // light grey grid walls (corridors)
    DevFloor,   // dark grey floor tiles
    DevDark,    // dark ceiling / trims
    DevWhite,   // white panels
    DevWood,    // brown beams / wood
    DevMetal,   // grey doors / metal
    DevLight,   // glowing light panel: emits light and gets a point light baked under it automatically
    Count
};

enum class BoxKind : uint8_t {
    Wall,
    Crate,
    Platform
};

enum class BoxShape : uint8_t {
    Box,
    Cylinder, // upright cylinder inscribed in the box's X/Z footprint (props such as oil drums)
    Obb       // yaw-rotated oriented bounding box (centre = mid of min/max, local half-extents hx/hz, rotated by yaw)
};

struct MapBox {
    float minX, maxX;
    float minY, maxY;
    float minZ, maxZ;
    BoxKind kind;
    SurfaceMat mat;
    BoxShape shape = BoxShape::Box;
    uint16_t prop = 0; // collision stand-in for GameMap::props[prop - 1]: solid to the game, not drawn as a box
    bool inModel = false; // drawn by the level's model (GameMap::visualModel), so not drawn as a box
    float yaw = 0.0f;     // BoxShape::Obb rotation about +Y (radians)
    float hx = 0.0f, hz = 0.0f; // BoxShape::Obb local X/Z half-extents
    bool broken = false;  // runtime break/knockdown state (shattered glass or tipped dynamic drum)
};

// Wooden cover crates that players can splinter and destroy with bullets or explosions (shared by sim, lightbake, and renderer).
inline bool isDestructibleCrateBox(const MapBox& b) {
    if (b.kind != BoxKind::Crate || b.inModel || b.prop != 0 || b.shape != BoxShape::Box) return false;
    if (b.mat != SurfaceMat::WoodCrate && b.mat != SurfaceMat::DevWood) return false;
    return (b.maxY - b.minY) <= 1.75f && (b.maxX - b.minX) <= 2.6f && (b.maxZ - b.minZ) <= 2.6f;
}

// Props: barrels, pallets, sandbags. The game collides with simple stand-ins (MapBox::prop) that addPropColliders
// puts into GameMap::boxes; the renderer draws the detailed meshes instead (props.h).
enum class PropType : uint8_t {
    Drum,        // 200-litre steel oil drum, upright
    PalletStack, // stack of wooden shipping pallets (count = how many)
    Sandbags,    // sandbag wall (length along its yaw, count = courses)
    Model,       // an object from models\props\catalog.txt (buildings, cars, trees, street furniture...); variant = its index
    Door         // a door in a doorway: swings open when someone comes near (not solid); length = width, count = height in cm
};

struct MapProp {
    PropType type = PropType::Drum;
    float x = 0.0f, y = 0.0f, z = 0.0f; // base centre
    float yaw = 0.0f;                   // radians; pallet stacks and sandbag walls collide as if yaw were the nearest 90 degrees
    float length = 0.0f;                // sandbag wall length
    int count = 1;                      // pallets in the stack / sandbag courses
    int variant = 0;                    // drum paint, pallet weathering
    uint32_t seed = 0;                  // the prop's own look (dents, rust, how bags sit); 0 = from its index in the map
    float scaleX = 1.0f, scaleY = 1.0f, scaleZ = 1.0f; // per-axis scale multiplier (1 = default size)
};

struct MapRamp {
    float minX, maxX;
    float minZ, maxZ;
    float y0, y1;
    bool alongX; // false = along Z (minZ -> y0, maxZ -> y1), true = along X (minX -> y0, maxX -> y1)
    SurfaceMat mat;
    bool inModel = false; // drawn by the level's model (GameMap::visualModel), so not drawn as a ramp
};

struct BombSite {
    char label; // 'A' or 'B'
    float x, y, z;
    float radius;
};

// A point light baked into the level's lighting.
struct MapLight {
    Vec3 pos{};
    Vec3 color{1.0f, 0.95f, 0.88f};
    float intensity = 6.0f; // light multiplier at ~1 m
    float range = 10.0f;    // fades to zero at this distance
};

// Ambient sound emitters (sounds\amb_*.wav, tools/sndbuild.cpp): a loop heard within `radius`, loudest near `pos`.
enum class AmbientKind : uint8_t { Traffic, Birds, Wind, Train, Hum, Count };
struct MapSound {
    AmbientKind kind = AmbientKind::Birds;
    Vec3 pos{};
    float radius = 20.0f;
    float volume = 1.0f;
};
const char* ambientName(AmbientKind k);  // level files: traffic, birds, wind, train, hum
const char* ambientLabel(AmbientKind k); // UI
AmbientKind ambientFromName(const std::string& s);

struct SpawnPoint {
    float x, y, z;
    float yaw;
};

struct CalloutZone {
    std::string name;
    float minX, maxX;
    float minZ, maxZ;
};

struct SmokeVoxel {
    Vec3 pos{};
    float density = 1.0f;
    float maxDensity = 1.0f;
    float delay = 0.0f;  // flood-fill expansion delay in seconds
    float radius = 0.78f;
};

struct SmokeCloud {
    Vec3 center{};
    float radius = 3.8f;
    float ttl = 10.0f;
    float maxTtl = 10.0f;
    std::vector<SmokeVoxel> voxels;
    bool built = false;
};

struct RayHit {
    bool hit = false;
    float t = 0.0f;
    Vec3 point{};
    Vec3 normal{};
    bool hitPlayer = false;
    int playerId = -1;
    bool headshot = false;
    int hitGroup = 0; // see HitGroup
    SurfaceMat mat = SurfaceMat::Sandstone;
    int boxIndex = -1; // index into map.boxes when world geometry was struck
};

enum HitGroup : int {
    HitNone = 0,
    HitHead = 1,
    HitChest = 2,
    HitStomach = 3,
    HitLegs = 4,
};

struct NavGrid {
    float cell = 1.0f;
    int cols = 0;
    int rows = 0;
    std::vector<uint8_t> blocked;
    std::vector<float> floorY;
    std::vector<uint8_t> clearance; // BFS cell distance to nearest obstacle/wall (0 = blocked, 1..8 open margin)
};

struct TacticalSpot {
    Vec3 pos{};
    Vec3 watch{}; // learned pre-aim / incoming-lane watch point
    float score = 0.0f;
};

// Per-map tactical intelligence learned automatically from map geometry and refined across matches
// (persisted in levels/cache/<map>.botbrain).
struct MapIntel {
    int cols = 0;
    int rows = 0;
    float cell = 1.0f;
    uint64_t geomHash = 0;        // geometry fingerprint so edits automatically invalidate stale .botbrain caches
    uint32_t matchesLearned = 0;
    uint32_t samplesLearned = 0;
    std::vector<float> dangerT;   // lethal-fire heatmap for Team A (T)
    std::vector<float> dangerCT;  // lethal-fire heatmap for Team B (CT)
    std::vector<float> stuck;     // obstacle/snag penalty learned when bots get stuck
    std::vector<TacticalSpot> holdSite[2]; // defense / post-plant cover angles for Site A [0] and Site B [1]
    std::vector<TacticalSpot> chokes;      // mid-map choke points & contested doorways
    std::vector<Vec3> flankWaypoints;      // spread-out lane / flank waypoints
    std::vector<Vec3> hotspots;            // real combat engagement positions observed on this map
};

struct GameMap {
    std::string name = "vp_dustyard";
    SurfaceMat ground = SurfaceMat::SandGround; // material of the base ground plane
    float width = 72.0f;
    float depth = 84.0f;
    BombSite sites[2]{};
    std::vector<SpawnPoint> spawnsT;
    std::vector<SpawnPoint> spawnsCT;
    std::vector<Vec3> patrolT;
    std::vector<Vec3> patrolCT;
    std::vector<MapBox> boxes;
    std::vector<MapRamp> ramps;
    std::vector<CalloutZone> callouts;
    std::vector<MapLight> lights;
    std::vector<MapProp> props;
    int defaultMood = -1;    // -1 = Auto (user setting), 0 Daylight, 1 Golden Hour, 2 Overcast, 3 Night Ops
    int defaultWeather = -1; // -1 = Auto (user setting), 0 Clear, 1 Rain & Puddles, 2 Sandstorm, 3 Mist
    // A level built from a model (tools/mapbuild.cpp): the model the renderer draws, relative to models\ (empty: the
    // boxes are drawn). The boxes stay what is played on - collision, bots and the light bake.
    std::string visualModel;
    std::vector<MapSound> sounds; // the author's ambient sound emitters (trees, lamps and roads add their own in the audio)
    // Vectorpoint vs Humanoids: where the robots' charging stations stand, the Humanoids' flag and Vectorpoint's
    // extraction point (levels without them get positions from their spawns and sites).
    std::vector<SpawnPoint> stationSpots;
    bool hasFlag = false;
    Vec3 flagSpot{};
    bool hasExtract = false;
    Vec3 extractSpot{};
    float extractRadius = 3.0f;
    NavGrid nav;
    MapIntel intel;
};

// The map currently being played (de_dustyard until another level is activated).
const GameMap& getGameMap();
// Replaces the active map (rebuilds its nav grid). The renderer must rebuild its world mesh afterwards.
void setActiveMap(GameMap map);
// Runtime breakable / dynamic box toggles on the active map (shattered glass panes, tipped drums).
void setActiveMapBoxBroken(size_t boxIndex, bool broken);
void resetActiveMapBroken();
// The built-in de_dustyard map.
GameMap makeDustyardMap();
// Built-in Tactical Firing Range (covered shooting bay, 10m/25m/45m target lanes, recoil wall & breach bay).
GameMap makeFiringRangeMap();
// Rebuilds the collision stand-ins of map.props in map.boxes (replacing any from an earlier call).
void addPropColliders(GameMap& map);
// The prop placed at a collision stand-in, or nullptr for ordinary level geometry.
const MapProp* propOf(const GameMap& map, const MapBox& b);
const char* getCalloutAt(const GameMap& map, float x, float z);

// Unified per-surface physical & ballistic properties (aligned with CS2 surfaceproperties_game.txt).
struct SurfacePhys {
    float penResistance; // equivalent thickness cost per metre of material (higher = harder to penetrate)
    float dmgRetention;  // damage multiplier kept per penetration (CS2 bulletPenetrationDamageModifier)
    float ricochetCos;   // max |dot(dir, normal)| for grazing ricochet (0 = never ricochets)
    float restitution;   // bounce factor for grenades/casings/debris
    float friction;      // tangential drag factor on contact
    float penDistMod;    // CS2 bulletPenetrationDistanceModifier (0.27 solidmetal .. 0.98 glass)
};
SurfacePhys surfacePhys(SurfaceMat mat);

// Floor & collision queries
float sampleTerrainY(const GameMap& map, float x, float z);
float sampleSupportY(const GameMap& map, float x, float z, float radius, float currentY);
// The lowest underside of anything over a circle at or above headY (a ceiling, a door's lintel); 1e9 when open above.
float sampleCeilingY(const GameMap& map, float x, float z, float radius, float headY);
bool circleHitsWorld(const GameMap& map, float x, float z, float y, float height, float radius);
Vec2 resolvePlayerXZ(const GameMap& map, float x, float z, float y, float height, float radius);
Vec3 rampNormal(const MapRamp& r);

// Raycasting & LOS
struct PlayerHitbox {
    int id;
    Team team;
    bool alive;
    float x, y, z;
    float height; // current hull height (blends while ducking)
    float yaw = 0.0f; // robot dogs: which way the body faces
    bool dog = false; // a robot dog: boxes for its body, legs and turret gun instead of the standing body
    float lean = 0.0f; // -1..+1 tactical corner lean: shifts head & upper torso laterally
    float prone = 0.0f; // 0 upright .. 1 laying flat on the ground (horizontal body capsules)
};

RayHit raycastWorld(
    const GameMap& map,
    const Vec3& origin,
    const Vec3& dir,
    float maxDist,
    const std::vector<PlayerHitbox>& players,
    int ignorePlayerId,
    const std::vector<SmokeCloud>* smokes = nullptr,
    bool ignoreSmokes = true,
    bool ignoreGlass = false);

bool wallBetween(const GameMap& map, const Vec3& a, const Vec3& b, bool ignoreGlass = false);
// Ray against one level box, honouring its shape (upright cylinders for round props).
bool rayMapBox(const MapBox& b, const Vec3& orig, const Vec3& dir, float maxT, float& outT, Vec3& outNormal);
// Ray against one solid ramp wedge (sloped top, vertical sides, base at y=0).
bool rayMapRamp(const MapRamp& r, const Vec3& orig, const Vec3& dir, float maxT, float& outT, Vec3& outNormal);
bool sightBlockedBySmoke(const Vec3& a, const Vec3& b, const std::vector<SmokeCloud>& smokes);
// Populates geometry-conforming volumetric smoke voxels via 3D flood-fill (stops at walls, fills corridors/doorways).
void buildSmokeVolume(const GameMap& map, SmokeCloud& smoke);
// Carves a temporary bullet tunnel through volumetric smoke clouds along a shot segment.
void carveSmokeRay(std::vector<SmokeCloud>& smokes, const Vec3& a, const Vec3& b, float strength);
// Disperses volumetric smoke temporarily from an HE explosion blast.
void disperseSmokeBlast(std::vector<SmokeCloud>& smokes, const Vec3& origin, float blastRadius);

// Navgrid A* (optionally factoring learned stuck penalties and per-team danger heatmaps).
NavGrid buildNavGrid(const GameMap& map);
// The bots' path grid (on box levels) has 1 m cells centred on half metres: a doorway is passable for them when a cell
// centre has room for a player in it. Doorways are therefore centred on a half metre: the nearest one to c.
inline float navDoorCentre(float c) { return std::floor(c) + 0.5f; }
bool segmentWalkable(const GameMap& map, float x0, float z0, float x1, float z1, float radius);
std::vector<Vec3> findNavPath(const GameMap& map, const Vec3& from, const Vec3& to,
                              Team cautionTeam = Team::T, float cautionWeight = 0.0f,
                              const int* avoidCells = nullptr, int avoidCount = 0);

// Per-map bot intelligence: automatic topology learning + persistent match learning (levels/cache/<map>.botbrain).
uint64_t mapGeometryHash(const GameMap& map);
void learnMapTopology(GameMap& map);
std::string mapIntelPath(const std::string& mapName);
bool loadMapIntel(GameMap& map, const std::string& path);
bool saveMapIntel(const GameMap& map, const std::string& path);
void recordMapDanger(Team victimTeam, const Vec3& pos, float amount = 1.0f);
void recordMapStuck(const Vec3& pos, float amount = 1.0f);
void recordMapEngagement(const Vec3& pos);
void saveActiveMapIntel(bool incrementMatch = false);

} // namespace us
