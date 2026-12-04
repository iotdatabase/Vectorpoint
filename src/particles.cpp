#include "particles.h"
#include "map.h"
#include <algorithm>
#include <cmath>

namespace us {

void ParticleSystem::emit(const Particle& p) {
    auto& pool = p.decal ? decals_ : parts_;
    const size_t cap = p.decal ? kMaxDecals : kMax;
    if (pool.size() >= cap) {
        // Full: replace the oldest-looking (least life left) entry in this pool.
        auto it = std::min_element(pool.begin(), pool.end(), [](const Particle& a, const Particle& b) { return a.life < b.life; });
        *it = p;
        return;
    }
    pool.push_back(p);
}

void ParticleSystem::update(float dt, const GameMap* map) {
    static const std::vector<PlayerHitbox> kNoPlayers;
    std::vector<Particle> spawnedDecals;
    for (Particle& p : parts_) {
        p.life -= dt;
        Vec3 prevPos = p.pos;
        float prevY = p.pos.y;
        p.vel.y -= p.gravity * dt;
        p.vel = p.vel * std::max(0.0f, 1.0f - p.drag * dt);
        p.pos += p.vel * dt;
        p.size = std::max(0.005f, p.size + p.grow * dt);
        if (p.maxSize > 0.0f) p.size = std::min(p.size, p.maxSize);
        p.rot += p.rotVel * dt;
        if (p.animFlip && p.flipGrid > 1 && p.maxLife > 1e-4f) {
            const float progress = clampf(1.0f - p.life / p.maxLife, 0.0f, 0.999f);
            const int totalFrames = static_cast<int>(p.flipGrid) * static_cast<int>(p.flipGrid);
            p.flipFrame = static_cast<uint8_t>(progress * static_cast<float>(totalFrames));
        }

        // Ballistic blood droplets raycast short segments against walls/floors and paint glossy splatter decals where they land.
        if (p.splatOnHit && map && p.life > 0.0f) {
            Vec3 seg = p.pos - prevPos;
            float segLen = length(seg);
            if (segLen > 0.003f) {
                RayHit h = raycastWorld(*map, prevPos, seg / segLen, segLen + 0.02f, kNoPlayers, -1);
                if (h.hit) {
                    Particle splat;
                    splat.decal = true;
                    splat.normal = h.normal;
                    splat.pos = h.point + h.normal * 0.011f;
                    splat.size = p.splatSize > 0.0f ? p.splatSize : 0.085f;
                    splat.rot = p.rot;
                    splat.color = {0.14f, 0.005f, 0.006f};
                    splat.gloss = 0.86f;
                    splat.alpha = 0.90f;
                    splat.life = splat.maxLife = 34.0f;
                    splat.fadeIn = 0.002f;
                    splat.tile = TileBlood;
                    spawnedDecals.push_back(splat);
                    p.life = 0.0f;
                    continue;
                }
            }
        }

        if (p.gravity > 0.1f && p.vel.y < 0.0f) {
            float floorY = map ? sampleSupportY(*map, p.pos.x, p.pos.z, 0.03f, prevY) : 0.0f;
            if (p.pos.y < floorY + 0.02f) {
                if (p.splatOnHit) {
                    Particle splat;
                    splat.decal = true;
                    splat.normal = {0.0f, 1.0f, 0.0f};
                    splat.pos = {p.pos.x, floorY + 0.012f, p.pos.z};
                    splat.size = p.splatSize > 0.0f ? p.splatSize : 0.08f;
                    splat.rot = p.rot;
                    splat.color = {0.14f, 0.005f, 0.006f};
                    splat.gloss = 0.86f;
                    splat.alpha = 0.88f;
                    splat.life = splat.maxLife = 34.0f;
                    splat.fadeIn = 0.002f;
                    splat.tile = TileBlood;
                    spawnedDecals.push_back(splat);
                    p.life = 0.0f;
                    continue;
                }
                p.pos.y = floorY + 0.02f;
                p.vel = {p.vel.x * 0.4f, -p.vel.y * 0.25f, p.vel.z * 0.4f};
            }
        }
    }
    parts_.erase(std::remove_if(parts_.begin(), parts_.end(), [](const Particle& p) { return p.life <= 0.0f; }), parts_.end());
    for (const Particle& s : spawnedDecals) emit(s);

    for (Particle& d : decals_) {
        d.life -= dt;
        d.size = std::max(0.005f, d.size + d.grow * dt);
        if (d.maxSize > 0.0f) d.size = std::min(d.size, d.maxSize);
    }
    decals_.erase(std::remove_if(decals_.begin(), decals_.end(), [](const Particle& d) { return d.life <= 0.0f; }), decals_.end());
}

static float particleAlpha(const Particle& p) {
    float t = 1.0f - p.life / std::max(1e-4f, p.maxLife); // 0 at birth .. 1 at death
    float in = p.fadeIn > 0.0f ? std::min(1.0f, t / p.fadeIn) : 1.0f;
    float out = std::min(1.0f, (1.0f - t) / 0.35f); // fades over the last 35% of its life
    return p.alpha * in * out;
}

static void pushQuad(const Particle& p, float a, const Vec3& camPos, const Vec3& camRight, const Vec3& camUp,
                     std::vector<ParticleVertex>& out) {
    Vec3 ax, ay;
    if (p.decal) {
        Vec3 n = normalize(p.normal);
        Vec3 t = std::fabs(n.y) < 0.9f ? normalize(cross(Vec3{0, 1, 0}, n)) : normalize(cross(Vec3{1, 0, 0}, n));
        Vec3 b = cross(n, t);
        float c = std::cos(p.rot), s = std::sin(p.rot);
        ax = (t * c + b * s) * p.size;
        ay = (b * c - t * s) * p.size;
    } else if (p.stretch > 0.0f && length(p.vel) > 0.05f) {
        Vec3 d = normalize(p.vel);
        Vec3 toCam = normalize(camPos - p.pos);
        Vec3 side = cross(d, toCam);
        side = length(side) > 1e-4f ? normalize(side) : camRight;
        float len = std::max(p.size, length(p.vel) * p.stretch);
        ax = side * p.size;
        ay = d * len;
    } else if (p.fireFlip && p.aspect > 1.01f) {
        // Upright flame billboard: stays oriented mostly skyward even when viewed from above, with gentle wind sway via rot.
        Vec3 toCam = normalize(camPos - p.pos);
        Vec3 baseUp = normalize(Vec3{0.0f, 1.0f, 0.0f} * 0.72f + camUp * 0.28f);
        Vec3 baseRight = cross(baseUp, toCam);
        baseRight = length(baseRight) > 1e-4f ? normalize(baseRight) : camRight;
        baseUp = normalize(cross(toCam, baseRight));
        const float c = std::cos(p.rot), s = std::sin(p.rot);
        ax = (baseRight * c + baseUp * s) * p.size;
        ay = (baseUp * c - baseRight * s) * (p.size * p.aspect);
    } else {
        float c = std::cos(p.rot), s = std::sin(p.rot);
        ax = (camRight * c + camUp * s) * p.size;
        ay = (camUp * c - camRight * s) * (p.size * (p.aspect > 0.01f ? p.aspect : 1.0f));
    }
    float ua = 0.0f, ub = 1.0f, va = 0.0f, vb = 1.0f;
    if (p.fireFlip && p.flipGrid > 1) {
        const int g = static_cast<int>(p.flipGrid);
        const int totalFrames = g * g;
        const int fIdx = static_cast<int>(p.flipFrame) % totalFrames;
        const int col = fIdx % g;
        const int row = fIdx / g;
        const float cell = 1.0f / static_cast<float>(g);
        const float pad = cell * 0.015f; // keep away from neighbouring flipbook frames when mip-mapped
        ua = col * cell + pad;
        ub = (col + 1) * cell - pad;
        va = row * cell + pad;
        vb = (row + 1) * cell - pad;
        if (p.flipMirror) std::swap(ua, ub);
    } else {
        // Atlas: 2 x 2 tiles.
        float u0 = (p.tile & 1) ? 0.5f : 0.0f, v0 = (p.tile & 2) ? 0.5f : 0.0f;
        const float e = 0.004f; // keep away from the neighbouring tile when mip-mapped
        ua = u0 + e;
        ub = u0 + 0.5f - e;
        va = v0 + e;
        vb = v0 + 0.5f - e;
    }
    // Negative soft encodes a lit surface decal (|soft| - 0.01 = glossiness 0..1); positive = soft billboard fade depth.
    float soft = p.decal ? -(0.01f + clampf(p.gloss, 0.0f, 1.0f)) : std::max(0.05f, p.size * 0.6f);
    Vec3 n0, n1, n2, n3;
    if (p.decal) {
        Vec3 n = normalize(p.normal);
        n0 = n1 = n2 = n3 = n;
    } else {
        // Pseudo-spherical billboard normals give volumetric smoke/dust directional sun-top lighting and soft undersides.
        Vec3 toCam = normalize(camPos - p.pos);
        Vec3 rn = length(ax) > 1e-5f ? ax / length(ax) : camRight;
        Vec3 un = length(ay) > 1e-5f ? ay / length(ay) : camUp;
        n0 = normalize(toCam * 0.62f - rn * 0.55f + un * 0.55f);
        n1 = normalize(toCam * 0.62f + rn * 0.55f + un * 0.55f);
        n2 = normalize(toCam * 0.62f + rn * 0.55f - un * 0.55f);
        n3 = normalize(toCam * 0.62f - rn * 0.55f - un * 0.55f);
    }
    ParticleVertex c[4] = {
        {p.pos.x - ax.x + ay.x, p.pos.y - ax.y + ay.y, p.pos.z - ax.z + ay.z, ua, va, p.color.x, p.color.y, p.color.z, a, soft, n0.x, n0.y, n0.z},
        {p.pos.x + ax.x + ay.x, p.pos.y + ax.y + ay.y, p.pos.z + ax.z + ay.z, ub, va, p.color.x, p.color.y, p.color.z, a, soft, n1.x, n1.y, n1.z},
        {p.pos.x + ax.x - ay.x, p.pos.y + ax.y - ay.y, p.pos.z + ax.z - ay.z, ub, vb, p.color.x, p.color.y, p.color.z, a, soft, n2.x, n2.y, n2.z},
        {p.pos.x - ax.x - ay.x, p.pos.y - ax.y - ay.y, p.pos.z - ax.z - ay.z, ua, vb, p.color.x, p.color.y, p.color.z, a, soft, n3.x, n3.y, n3.z},
    };
    out.insert(out.end(), {c[0], c[1], c[2], c[0], c[2], c[3]});
}

void ParticleSystem::build(const Vec3& camPos, const Vec3& camRight, const Vec3& camUp, const std::vector<Particle>& extra,
                           std::vector<ParticleVertex>& alphaOut, std::vector<ParticleVertex>& addOut,
                           std::vector<ParticleVertex>* fireOut) const {
    alphaOut.clear();
    addOut.clear();
    if (fireOut) fireOut->clear();
    struct Item {
        float d;
        const Particle* p;
        float a;
    };
    std::vector<Item> blended;
    std::vector<Item> fireSorted;
    blended.reserve(parts_.size() + decals_.size() + extra.size());
    if (fireOut) fireSorted.reserve(extra.size());
    auto consider = [&](const Particle& p, float a) {
        if (a <= 0.003f) return;
        if (p.fireFlip && fireOut) fireSorted.push_back({lengthSq(p.pos - camPos), &p, a});
        else if (p.additive) pushQuad(p, a, camPos, camRight, camUp, addOut);
        else blended.push_back({lengthSq(p.pos - camPos), &p, a});
    };
    for (const Particle& d : decals_) consider(d, particleAlpha(d));
    for (const Particle& p : parts_) consider(p, particleAlpha(p));
    for (const Particle& p : extra) consider(p, p.alpha);
    // Decals first (they sit on surfaces), then everything else far to near.
    std::sort(blended.begin(), blended.end(), [](const Item& a, const Item& b) {
        if (a.p->decal != b.p->decal) return a.p->decal;
        return a.d > b.d;
    });
    for (const Item& it : blended) pushQuad(*it.p, it.a, camPos, camRight, camUp, alphaOut);
    if (fireOut && !fireSorted.empty()) {
        std::sort(fireSorted.begin(), fireSorted.end(), [](const Item& a, const Item& b) { return a.d > b.d; });
        for (const Item& it : fireSorted) pushQuad(*it.p, it.a, camPos, camRight, camUp, *fireOut);
    }
}

} // namespace us
