#pragma once
// Level authoring data, the .lvl text format, and compilation into the runtime GameMap.
#include "map.h"
#include <string>
#include <vector>

namespace us {

enum class BrushType : uint8_t { Box, Ramp, Stairs, Cylinder }; // Cylinder: an upright pillar inscribed in the box's X/Z extent

// Direction a ramp or staircase rises toward.
enum class RiseDir : uint8_t { PosZ, NegZ, PosX, NegX };

struct Brush {
    BrushType type = BrushType::Box;
    // Boxes: Wall = solid obstacle, Crate = cover you can jump onto, Platform = floor you walk on (counts as terrain).
    BoxKind kind = BoxKind::Wall;
    SurfaceMat mat = SurfaceMat::DevOrange;
    Vec3 mn{}, mx{};          // world-space bounds; ramps/stairs rise from mn.y to mx.y
    RiseDir dir = RiseDir::PosZ;
    int group = 0;            // brushes placed together (a room) share a group id > 0
    // Part of what the level's model draws (LevelData::model; saved as a trailing "model"): played on but not drawn as
    // a box. Brushes added in the editor have it off, so they are drawn over the model.
    bool inModel = false;
};

struct LevelData {
    std::string name = "untitled";
    float width = 64.0f, depth = 64.0f; // playable area, x in [0,width], z in [0,depth]
    SurfaceMat ground = SurfaceMat::DevFloor;
    std::vector<Brush> brushes;
    std::vector<SpawnPoint> spawnsT, spawnsCT;
    bool hasSite[2] = {false, false};
    BombSite sites[2] = {{'A', 0.0f, 0.0f, 0.0f, 4.5f}, {'B', 0.0f, 0.0f, 0.0f, 4.5f}};
    std::vector<Vec3> patrolT, patrolCT;   // optional bot routes; generated when empty
    std::vector<CalloutZone> callouts;     // optional radar callouts; generated when empty
    std::vector<MapLight> lights;          // point lights (light panels add their own automatically)
    std::vector<MapProp> props;            // drums, pallet stacks, sandbag walls (solid, drawn as detailed meshes)
    std::vector<MapSound> sounds;          // ambient sound emitters
    std::string model;                     // drawn instead of the boxes (models\ relative; see GameMap::visualModel)
    std::vector<SpawnPoint> stationSpots;  // Vectorpoint vs Humanoids (see GameMap)
    bool hasFlag = false, hasExtract = false;
    Vec3 flagSpot{}, extractSpot{};
    float extractRadius = 3.0f;
};

struct LevelEntry {
    std::string name;
    std::string path; // empty = the built-in de_dustyard
};

std::string levelsDirectory();
std::string levelPathForName(const std::string& name);
std::vector<LevelEntry> listLevels(); // built-in de_dustyard first, then levels\*.lvl
bool loadLevelFile(const std::string& path, LevelData& out, std::string* error = nullptr);
bool saveLevelFile(const std::string& path, const LevelData& level, std::string* error = nullptr);

// What stops the level from being playable (missing spawns or bombsites, a prop standing on a spawn); empty when it
// is ready.
std::vector<std::string> validateLevel(const LevelData& level);
// Compiles authoring data into the runtime map: stairs become solid steps you climb, ramps become slopes,
// and missing bot patrol routes / callouts are generated from the spawns and sites.
GameMap buildGameMap(const LevelData& level);
LevelData levelFromGameMap(const GameMap& map);
// A small enclosed level that is playable straight away: floor, perimeter walls, spawns, both sites, cover.
LevelData makeStarterLevel();
// The editor's New map. A town: a grid of roads (1, 2 or 3 each way) with sidewalks, lane lines, street lamps and parked
// cars inside a boundary wall; enterable brick and plaster buildings of `storeys` floors (doors, windows, stairs, a
// walkable roof, crates), rows of shops and townhouses and an industrial yard from the objects, a park and a car park;
// the Vectorpoint spawn plaza in the south, the robots' (with their flag) in the north, site A in a building and site B
// in the park. size 0 small (64 m), 1 medium (112 m), 2 large (176 m). Or just grass of that size with spawns and sites.
LevelData makeTownLevel(int size, int storeys, uint32_t seed = 1);
LevelData makeEmptyLevel(int size);
// Downtown, the finished town map: a rail yard (the Vectorpoint squad's spawn and extraction), a freight depot, Union
// Square, the Grand Hotel (site A), shops, apartments and the City Hall plaza (the robots' flag), closed off by the
// buildings round it. levels\downtown.lvl was written from this (Vectorpoint.exe --write-downtown).
LevelData makeDowntownLevel();

const char* materialName(SurfaceMat m);
const char* materialLabel(SurfaceMat m); // short UI label

} // namespace us
