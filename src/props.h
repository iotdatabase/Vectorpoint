#pragma once
// Props: steel oil drums, stacks of wooden pallets and sandbag walls. This file places them in de_dustyard, builds the
// simple solid stand-ins the game collides with (addPropColliders in map.h) and the detailed meshes the renderer draws.
// Everything here is CPU-only so the tests can check it.
#include "map.h"
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace us {

namespace prop {
constexpr float kDrumRadius = 0.291f;  // body; the rolling hoops and rims stand up to 1 cm proud of it
constexpr float kDrumHeight = 0.88f;
constexpr float kDrumCollide = 0.30f;  // collision radius, outside the hoops
constexpr float kPalletLength = 1.2f;  // EUR pallet: 1200 x 800 x 144 mm
constexpr float kPalletWidth = 0.8f;
constexpr float kPalletHeight = 0.144f;
constexpr float kBagCourse = 0.118f;   // height gained per course of filled, settled sandbags
constexpr float kBagWall = 0.56f;      // sandbag wall thickness at the base (two bags side by side, or one across)
constexpr float kBagBatter = 0.006f;   // each course steps in this much on both faces
constexpr float kBagMinLength = 0.6f, kBagMaxLength = 8.0f;
constexpr int kMaxBagCourses = 12;     // 1.43 m: a sandbag wall taller than that would need a second skin
constexpr int kMaxPalletStack = 10;
constexpr int kDrumPaints = 6;
constexpr int kPalletWeathers = 4;
constexpr size_t kMaxProps = 65535;    // MapBox::prop is 16 bits
} // namespace prop

// Placeable objects (PropType::Model): models\props\catalog.txt, written by tools/propbuild.cpp from the downloaded
// Sketchfab models (models\props\CREDITS.txt). Bounds are in the object's own frame (metres, y up, standing on y = 0,
// centred on its footprint).
struct PropSubBox {
    Vec3 lo{}, hi{};
    BoxKind kind = BoxKind::Wall;
};

struct PropModelDef {
    std::string key, label, category, path; // path relative to models\ (a .gltf)
    Vec3 lo{}, hi{};
    bool solid = true;   // false: walked through (rail track)
    bool pole = false;   // collides as an upright cylinder of `radius` round its origin (lamps, signs, trees)
    float radius = 0.0f;
    bool lamp = false;   // gets a light at `light` (own frame)
    Vec3 light{};
    int tris = 0;
    // Optional multi-part local colliders for walk-through structures (e.g. archways, shade pergolas) so their
    // piers, posts, and overhead beams are solid while the center passage remains open.
    std::vector<PropSubBox> subBoxes;
};
const std::vector<PropModelDef>& propModels();     // empty when the catalogue is missing
void reloadPropModels();                           // reloads models\props\catalog.txt (after importing new 3D models)
int propModelIndex(const std::string& key);        // -1 when unknown
std::vector<std::string> propModelCategories();    // in catalogue order
const PropModelDef* propModelOf(const MapProp& p); // the object a Model prop shows (null for other types)
bool propSolid(const MapProp& p);                  // has a collision stand-in

// The props of the built-in de_dustyard map (against walls and in corners, plus a few sandbag walls as cover).
std::vector<MapProp> dustyardProps();

// The solid stand-in the game collides with (drums: an upright cylinder; pallets and sandbags: a box turned to the
// nearest 90 degrees). propCollider returns the single envelope box (used by the editor for picking/dragging);
// propColliders returns all solid collision parts (multiple boxes for composite props like archways & pergolas,
// empty for non-solid props). addPropColliders puts every solid part into GameMap::boxes.
MapBox propCollider(const MapProp& p);
std::vector<MapBox> propColliders(const MapProp& p);
// Keeps a prop's settings in range (paint, stack height, wall length and courses), e.g. after loading a level file.
void clampProp(MapProp& p);
const char* propTypeName(PropType t);           // level files: drum, pallets, sandbags
PropType propTypeFromName(const std::string& s);
const char* propLabel(PropType t);              // UI: Drum, Pallets, Sandbags
const char* drumPaintLabel(int paint);
const char* palletWeatherLabel(int weather);

enum PropMaterial : int { PropPaintedMetal = 0, PropWood = 1, PropBurlap = 2, kPropMaterials = 3 };

struct PropVertex {
    Vec3 pos{}, nrm{};
    Vec3 tan{};                  // direction of increasing u, perpendicular to the normal
    float tanSign = 1.0f;        // cross(nrm, tan) * tanSign = direction of increasing v
    float u = 0.0f, v = 0.0f;
    Vec3 tint{1.0f, 1.0f, 1.0f}; // albedo multiplier
    float ao = 1.0f;             // occlusion by the prop's own parts (crevices, the bags around a bag)
    float paint = 0.0f;          // drums: paint colour (0 olive drab, 1 blue, 2 red, 3 yellow, 4 black, 5 olive rusted through)
    float rust = 0.0f;           // drums: how far rust has eaten through the paint (0..1)
    uint16_t prop = 0;           // GameMap::props index + 1: lighting skips the prop's own stand-in
};

struct PropMeshes {
    std::vector<PropVertex> verts[kPropMaterials];
    std::vector<uint32_t> inds[kPropMaterials];
    size_t vertexCount() const;
    size_t triangleCount() const;
};

// Meshes for every prop of the map, in world space, with tangents.
// Pass includeDrums = false when drums are rendered individually with runtime tipping physics.
PropMeshes buildPropMeshes(const GameMap& map, bool includeDrums = true);
// Builds one drum centred at (0, 0, 0) in local space (for runtime tipping/rolling rendering).
PropMeshes buildSingleDrumMesh(const MapProp& p, uint16_t propId);

} // namespace us
