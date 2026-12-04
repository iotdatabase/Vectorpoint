#pragma once
// CPU particle system for combat effects: camera-facing sprites from a small texture atlas (smoke puff,
// fire, soft glow, blood), simulated with velocity, drag, gravity, growth and fades; plus surface decals.
#include "vecmath.h"
#include <cstdint>
#include <vector>

namespace us {

struct GameMap;

enum ParticleTile : uint8_t { TileSmoke = 0, TileFire = 1, TileGlow = 2, TileBlood = 3 };

struct Particle {
    Vec3 pos{};
    Vec3 vel{};
    Vec3 color{1, 1, 1}; // linear HDR (additive particles may exceed 1)
    float alpha = 1.0f;
    float size = 0.2f;    // radius in metres
    float grow = 0.0f;    // size change per second
    float rot = 0.0f;
    float rotVel = 0.0f;
    float life = 1.0f;    // seconds left
    float maxLife = 1.0f;
    float drag = 0.0f;    // fraction of velocity lost per second
    float gravity = 0.0f; // m/s^2 downward (negative rises)
    float fadeIn = 0.05f; // share of the life spent fading in
    float stretch = 0.0f; // > 0: drawn along the velocity (sparks), length = speed * stretch
    float maxSize = 0.0f; // > 0: growth stops here (blood pools)
    uint8_t tile = TileSmoke;
    bool additive = false;
    // Dedicated NxN animated flipbook support (e.g. 4x4 Blender Cycles volumetric fire).
    uint8_t flipGrid = 1;
    uint8_t flipFrame = 0;
    bool flipMirror = false;
    bool fireFlip = false;
    bool animFlip = false; // advance flipFrame across lifetime in ParticleSystem::update
    float aspect = 1.0f;   // height / width multiplier for upright volumetric flame quads
    // Decals lie on a surface instead of facing the camera.
    bool decal = false;
    Vec3 normal{0, 1, 0};
    float gloss = 0.0f;      // 0 matte (soot/crater), 0.55 metallic gouge, 0.85 wet glossy blood pool
    bool splatOnHit = false; // ballistic blood droplet: spawns a glossy blood splatter decal where it hits a wall/floor
    float splatSize = 0.0f;  // radius (m) of the decal spawned on impact
};

// One corner of a particle or lit surface-decal quad, ready for the GPU.
struct ParticleVertex {
    float px, py, pz;
    float u, v;
    float r, g, b, a;
    float soft;       // > 0: soft particle fade depth (m); < 0: lit surface decal (|soft| - 0.01 = gloss 0..1)
    float nx, ny, nz; // world surface normal (decals) or pseudo-spherical puff normal (directional smoke)
};

class ParticleSystem {
public:
    static constexpr size_t kMax = 4096;
    static constexpr size_t kMaxDecals = 1024; // separate ring buffer so smoke/sparks never evict bullet holes or blood pools

    void emit(const Particle& p);
    void update(float dt, const GameMap* map = nullptr);
    void clear() {
        parts_.clear();
        decals_.clear();
    }
    size_t count() const { return parts_.size() + decals_.size(); }
    size_t decalCount() const { return decals_.size(); }

    // Builds camera-facing quads and lit surface decals: decals + alpha-blended particles sorted back to front,
    // optional back-to-front volumetric fire flipbook quads (`fireOut`), then additive sparks/glows.
    // `extra` are sprites drawn for one frame only (smoke grenade clouds, fires), already sized and coloured.
    void build(const Vec3& camPos, const Vec3& camRight, const Vec3& camUp, const std::vector<Particle>& extra,
               std::vector<ParticleVertex>& alphaOut, std::vector<ParticleVertex>& addOut,
               std::vector<ParticleVertex>* fireOut = nullptr) const;

private:
    std::vector<Particle> parts_;
    std::vector<Particle> decals_;
};

} // namespace us
