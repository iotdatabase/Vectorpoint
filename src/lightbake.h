#pragma once
// Offline lighting for levels (CPU, no graphics dependency): lightmaps with soft sun shadows, sky light, point
// lights and two bounces of indirect light, plus a grid of ambient light probes for moving objects.
#include "map.h"
#include <string>
#include <vector>

namespace us {

// Lighting constants shared by the baker and the shaders. All values are linear "multipliers on albedo":
// a surface's final colour is albedo * (indirect + sun * N.L * visibility).
constexpr float kSunIntensity = 2.25f;
inline Vec3 sunTint() { return {1.0f, 0.92f, 0.80f}; }
inline Vec3 skyZenith() { return {0.30f, 0.45f, 0.78f}; }
inline Vec3 skyHorizon() { return {0.70f, 0.74f, 0.80f}; }

struct BakeFace {
    Vec3 p0{}, u{}, v{}, n{};  // origin and edge vectors of the face rectangle; lightmap texels run along u then v
    Vec3 poly[4]{};             // the drawn polygon (the rectangle, or a trapezoid for ramp sides)
    SurfaceMat mat = SurfaceMat::DevOrange;
    float uvScale = 2.5f;       // albedo texture tiling: metres per repeat
    Vec3 tint{1, 1, 1};
    int x = 0, y = 0, w = 1, h = 1; // inner texel rectangle in the atlas (each face has a 1-texel border)
    bool slopedTop = false;     // ramp surface (trapezoid sides are clipped instead)
    bool inModel = false;       // of a box / ramp (or the ground) the level's model draws: lit, but not drawn
    int boxIndex = -1;          // index into GameMap::boxes (-1 for ground/ramps/cylinders)
};

struct BakeSettings {
    Vec3 sunDir{-0.38f, 0.80f, -0.46f}; // towards the sun
    float texelsPerMeter = 4.0f;
    int gatherRays = 160;  // first indirect pass (sky + first bounce)
    int bounceRays = 48;   // second bounce; 0 = single bounce
    int sunSamples = 8;    // jittered sun rays per texel (crisp, anti-aliased shadow penumbras)
    int probeRays = 24;    // per probe direction
    int threads = 0;       // 0 = all cores
};

struct LightBake {
    int atlasW = 1, atlasH = 1;
    std::vector<float> texels;    // RGBA per texel: rgb = indirect + point light, a = sun visibility
    std::vector<BakeFace> faces;
    // Ambient probes: six directional values (+X, -X, +Y, -Y, +Z, -Z) per probe on a regular grid.
    Vec3 probeOrigin{};
    float probeCell = 2.0f, probeStepY = 1.6f;
    int pnx = 0, pny = 0, pnz = 0;
    std::vector<Vec3> probes;
    double seconds = 0.0;
    long long rays = 0;
    bool baked = false;

    // Ambient cube at a world position (trilinear between probes); flat sky light when not baked.
    void ambientAt(const Vec3& p, Vec3 out[6]) const;
    // Indirect light / sun visibility stored on the face under a point (for tests and tools).
    bool sample(const Vec3& p, const Vec3& n, Vec3& indirect, float& sunVis) const;
};

// The face layout of the world mesh. The renderer draws exactly these faces so lightmap texels line up.
std::vector<BakeFace> buildBakeFaces(const GameMap& map);
LightBake bakeLighting(const GameMap& map, const BakeSettings& s);
// Same, but reuses a previous bake stored in cacheDir when the level geometry, lights and settings are unchanged
// (and stores new bakes there). fromCache reports which happened.
LightBake bakeLightingCached(const GameMap& map, const BakeSettings& s, const std::string& cacheDir, bool* fromCache = nullptr);
// Placeholder lighting (faces laid out, uniform light): instant, used while editing.
LightBake flatLighting(const GameMap& map, float texelsPerMeter = 2.0f);
// Light at points that are not in the lightmap (prop vertices): rgba = indirect light gathered over the hemisphere
// around nrm from the finished bake (sky, lit surfaces, props), and sun visibility past the level geometry.
// skipProp[i] = GameMap::props index + 1 of the prop the point lies on (its own stand-in must not shade it), or 0.
void lightPoints(const GameMap& map, const LightBake& bake, const Vec3& sunDir, const std::vector<Vec3>& pos, const std::vector<Vec3>& nrm,
                 const std::vector<uint16_t>& skipProp, int rays, std::vector<float>& rgba);

Vec3 surfaceAlbedo(SurfaceMat m);   // linear average albedo, for bounce light
Vec3 surfaceEmission(SurfaceMat m); // light emitted by glowing materials
Vec3 skyRadiance(const Vec3& dir);

} // namespace us
