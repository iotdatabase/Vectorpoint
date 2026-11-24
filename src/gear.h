#pragma once
// Team gear generated from the shaped body: a plate carrier with plates and pouches, a ballistic helmet, gloves,
// knee pads and a belt with a holster. Each piece is a shell offset from the body surface it covers (so it fits any
// body the sliders make and bends with the same skin weights), with a rim for thickness, plus rigid boxes for pouches
// and helmet fittings. Colours come from the team's gear textures ("@vest_t", "@helmet_ct", ... made by ModelLibrary).
#include "human.h"
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace us {

// The shaped body as gear sees it (all in MakeHuman axes, metres, soles at y = 0).
struct GearBody {
    const std::vector<float>* P = nullptr;        // every base vertex, 3 floats each
    std::vector<Vec3> N;                          // smooth body normals per base vertex (zero off the body)
    std::vector<uint32_t> tris;                   // body triangles as base-vertex indices
    const std::vector<uint8_t>* joints = nullptr; // 4 per base vertex
    const std::vector<float>* weights = nullptr;  // 4 per base vertex
    const std::vector<HumanBuild::Bone>* bones = nullptr;
    std::vector<char> isBody;                     // base vertex belongs to the visible body
    float height = 1.75f;                         // soles to crown
    std::vector<Vec3> cloth;                      // clothing vertices (gear sits outside them)
    std::unordered_map<uint64_t, std::vector<uint32_t>> clothGrid; // 3 cm cells -> cloth indices (indexCloth)
};

// Buckets the clothing points so gear can find the clothes over each body point quickly.
void indexCloth(GearBody& b);

// Where a helmet sits: the head vertices it covers and the edge line, so hair can be pressed flat under it.
struct HelmetFit {
    std::vector<uint32_t> covered;
    float headTop = 0.0f, cz = 0.0f, s = 1.0f;
    float shell = 0.022f; // offset of the helmet shell from the scalp
    float room = 0.010f;  // hair may stand this far off the scalp under the helmet
    bool ok = false;
    float edgeAt(float z) const; // height of the helmet's lower edge at depth z
};

// Fills the per-vertex normals and body triangles from the body mesh (call once per build).
void prepareGearBody(GearBody& b, const std::vector<uint32_t>& bodyTris);
HelmetFit fitHelmet(const GearBody& b);
// Adds one team's gear (part.team = team, 0 = T, 1 = CT).
void buildGear(const GearBody& b, const HumanGear& gear, int team, std::vector<HumanBuild::Part>& out);
// Presses hair vertices (xyz floats) that are under the helmet down to `room` above the scalp.
void flattenHair(const GearBody& b, const HelmetFit& h, std::vector<float>& pos);

} // namespace us
