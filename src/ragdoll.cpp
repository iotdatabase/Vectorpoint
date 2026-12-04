#include "ragdoll.h"
#include <algorithm>
#include <cmath>

namespace us {

static constexpr float kStep = 1.0f / 120.0f;
static constexpr int kIterations = 16;
static constexpr int kMaxNearBoxes = 128;

void Ragdoll::addLink(int a, int b, float stiffness, float minScale) {
    if (linkCount_ >= kMaxLinks) return;
    float d = length(p_[a] - p_[b]);
    links_[linkCount_++] = {a, b, minScale > 0.0f ? d * minScale : d, stiffness, minScale > 0.0f};
}

void Ragdoll::addMinLink(int a, int b, float minLen, float stiffness) {
    if (linkCount_ >= kMaxLinks || minLen <= 1e-4f) return;
    links_[linkCount_++] = {a, b, minLen, stiffness, true};
}

float Ragdoll::linkError(int i) const {
    const Link& l = links_[i];
    if (l.minOnly || l.stiffness < 0.99f || l.rest < 1e-4f) return 0.0f;
    return (length(p_[l.b] - p_[l.a]) - l.rest) / l.rest;
}

void Ragdoll::start(const Vec3* joints, const Vec3* before, float frameDt, bool mechanical) {
    mechanical_ = mechanical;
    float inv = 1.0f / std::max(frameDt, 1e-3f);
    for (int i = 0; i < RjCount; ++i) {
        p_[i] = joints[i];
        Vec3 v = (joints[i] - before[i]) * inv;
        float s = length(v);
        if (s > 8.0f) v = v * (8.0f / s); // a teleport (respawn, first frame) is not momentum
        prev_[i] = p_[i] - v * kStep;
    }
    const float radius[RjCount] = {0.12f, 0.13f, 0.11f, 0.07f, 0.055f, 0.05f, 0.07f, 0.055f, 0.05f,
                                   0.08f, 0.06f, 0.05f, 0.08f, 0.06f, 0.05f};
    // Heavier trunk, lighter extremities: a hand hitting a wall shouldn't yank the chest equally.
    const float invMass[RjCount] = {0.55f, 0.60f, 0.95f, 0.85f, 1.25f, 1.65f, 0.85f, 1.25f, 1.65f,
                                    0.85f, 1.20f, 1.55f, 0.85f, 1.20f, 1.55f};
    for (int i = 0; i < RjCount; ++i) {
        radius_[i] = radius[i];
        invMass_[i] = invMass[i];
    }

    linkCount_ = 0;
    // Bones.
    addLink(RjPelvis, RjChest);
    addLink(RjChest, RjHead);
    addLink(RjChest, RjShoulderL);
    addLink(RjChest, RjShoulderR);
    addLink(RjShoulderL, RjElbowL);
    addLink(RjElbowL, RjHandL);
    addLink(RjShoulderR, RjElbowR);
    addLink(RjElbowR, RjHandR);
    addLink(RjPelvis, RjHipL);
    addLink(RjPelvis, RjHipR);
    addLink(RjHipL, RjKneeL);
    addLink(RjKneeL, RjAnkleL);
    addLink(RjHipR, RjKneeR);
    addLink(RjKneeR, RjAnkleR);
    // The torso is one braced block (shoulders and hips braced across and diagonally).
    addLink(RjShoulderL, RjShoulderR);
    addLink(RjHipL, RjHipR);
    addLink(RjShoulderL, RjHipL);
    addLink(RjShoulderR, RjHipR);
    addLink(RjShoulderL, RjHipR);
    addLink(RjShoulderR, RjHipL);
    addLink(RjPelvis, RjShoulderL);
    addLink(RjPelvis, RjShoulderR);
    addLink(RjChest, RjHipL);
    addLink(RjChest, RjHipR);
    // Neck & anatomical joint limits computed from bone-chain lengths (immune to dying while crouched or flinching!).
    float spineLen = length(p_[RjChest] - p_[RjPelvis]);
    float neckLen = length(p_[RjHead] - p_[RjChest]);
    float shoulderHalf = 0.5f * length(p_[RjShoulderR] - p_[RjShoulderL]);
    float neckSideMin = std::sqrt(neckLen * neckLen + shoulderHalf * shoulderHalf) * 0.78f;
    addMinLink(RjHead, RjShoulderL, neckSideMin, mechanical ? 0.55f : 0.38f);
    addMinLink(RjHead, RjShoulderR, neckSideMin, mechanical ? 0.55f : 0.38f);
    addMinLink(RjHead, RjPelvis, (spineLen + neckLen) * 0.84f, 1.0f);

    float legLenL = length(p_[RjKneeL] - p_[RjHipL]) + length(p_[RjAnkleL] - p_[RjKneeL]);
    float legLenR = length(p_[RjKneeR] - p_[RjHipR]) + length(p_[RjAnkleR] - p_[RjKneeR]);
    float armLenL = length(p_[RjElbowL] - p_[RjShoulderL]) + length(p_[RjHandL] - p_[RjElbowL]);
    float armLenR = length(p_[RjElbowR] - p_[RjShoulderR]) + length(p_[RjHandR] - p_[RjElbowR]);
    addMinLink(RjHipL, RjAnkleL, legLenL * (mechanical ? 0.56f : 0.40f), 1.0f);
    addMinLink(RjHipR, RjAnkleR, legLenR * (mechanical ? 0.56f : 0.40f), 1.0f);
    addMinLink(RjShoulderL, RjHandL, armLenL * (mechanical ? 0.45f : 0.32f), 1.0f);
    addMinLink(RjShoulderR, RjHandR, armLenR * (mechanical ? 0.45f : 0.32f), 1.0f);
    addMinLink(RjShoulderL, RjKneeL, (spineLen + legLenL * 0.5f) * 0.52f, 1.0f);
    addMinLink(RjShoulderR, RjKneeR, (spineLen + legLenR * 0.5f) * 0.52f, 1.0f);
    addMinLink(RjHandL, RjHandR, 0.14f, 1.0f);
    addMinLink(RjKneeL, RjKneeR, 0.12f, 0.8f);

    active_ = true;
    asleep_ = false;
    stillTime_ = 0.0f;
    accum_ = 0.0f;
    age_ = 0.0f;
}

void Ragdoll::push(int joint, const Vec3& velocity) {
    if (!active_ || joint < 0 || joint >= RjCount) return;
    prev_[joint] -= velocity * (mechanical_ ? kStep * 0.72f : kStep);
    asleep_ = false;
    stillTime_ = 0.0f;
}

bool Ragdoll::hitRay(const Vec3& orig, const Vec3& dir, float maxT, int& outJoint, Vec3& outPoint) const {
    if (!active_) return false;
    float bestT = maxT;
    int bestJ = -1;
    for (int i = 0; i < RjCount; ++i) {
        Vec3 oc = orig - p_[i];
        float b = dot(oc, dir);
        float r = radius_[i] + 0.09f;
        float c = dot(oc, oc) - r * r;
        float disc = b * b - c;
        if (disc < 0.0f) continue;
        float t = -b - std::sqrt(disc);
        if (t > 0.05f && t < bestT) {
            bestT = t;
            bestJ = i;
        }
    }
    if (bestJ < 0) return false;
    outJoint = bestJ;
    outPoint = orig + dir * bestT;
    return true;
}

void Ragdoll::pushBlast(const Vec3& origin, float radius, float strength) {
    if (!active_ || radius <= 0.1f) return;
    bool hit = false;
    for (int i = 0; i < RjCount; ++i) {
        Vec3 diff = p_[i] - origin;
        float dist = length(diff);
        if (dist >= radius || dist < 0.02f) continue;
        float atten = clampf(1.0f - dist / radius, 0.0f, 1.0f);
        Vec3 dir = diff / dist;
        Vec3 vel = Vec3{dir.x, std::max(0.35f, dir.y + 0.35f), dir.z} * (strength * atten * (0.65f + 0.35f * invMass_[i]));
        prev_[i] -= vel * (mechanical_ ? kStep * 0.75f : kStep);
        hit = true;
    }
    if (hit) {
        asleep_ = false;
        stillTime_ = 0.0f;
    }
}

void Ragdoll::collide(const GameMap& map, int i, bool& contact, Vec3& normal) {
    const float r = radius_[i];
    Vec3& p = p_[i];
    if (p.y < r) {
        p.y = r;
        contact = true;
        normal = {0.0f, 1.0f, 0.0f};
    }
    for (const MapRamp& rp : map.ramps) {
        if (p.x < rp.minX || p.x > rp.maxX || p.z < rp.minZ || p.z > rp.maxZ) continue;
        float u = rp.alongX ? (p.x - rp.minX) / std::max(0.01f, rp.maxX - rp.minX)
                            : (p.z - rp.minZ) / std::max(0.01f, rp.maxZ - rp.minZ);
        float y = rp.y0 + (rp.y1 - rp.y0) * clampf(u, 0.0f, 1.0f);
        if (p.y < y + r && p.y > y - 0.6f) {
            p.y = y + r;
            contact = true;
            normal = rampNormal(rp);
        }
    }
    for (const MapBox& b : map.boxes) {
        if (b.broken) continue;
        if (p.x <= b.minX - r || p.x >= b.maxX + r || p.y <= b.minY - r || p.y >= b.maxY + r || p.z <= b.minZ - r ||
            p.z >= b.maxZ + r)
            continue;
        if (b.shape == BoxShape::Obb) {
            float cx = (b.minX + b.maxX) * 0.5f, cz = (b.minZ + b.maxZ) * 0.5f;
            float c = std::cos(b.yaw), s = std::sin(b.yaw);
            float dx = p.x - cx, dz = p.z - cz;
            float lx = dx * c - dz * s, lz = dx * s + dz * c;
            if (lx <= -b.hx - r || lx >= b.hx + r || lz <= -b.hz - r || lz >= b.hz + r) continue;
            const float d[6] = {lx - (-b.hx - r), (b.hx + r) - lx, p.y - (b.minY - r),
                                (b.maxY + r) - p.y, lz - (-b.hz - r), (b.hz + r) - lz};
            int k = 0;
            for (int f = 1; f < 6; ++f)
                if (d[f] < d[k]) k = f;
            static const Vec3 ln[6] = {{-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}};
            Vec3 wn{ln[k].x * c + ln[k].z * s, ln[k].y, -ln[k].x * s + ln[k].z * c};
            p += wn * d[k];
            contact = true;
            normal = wn;
            continue;
        }
        if (b.shape == BoxShape::Cylinder) {
            float cx = (b.minX + b.maxX) * 0.5f, cz = (b.minZ + b.maxZ) * 0.5f;
            float cr = std::min(b.maxX - b.minX, b.maxZ - b.minZ) * 0.5f + r;
            float dx = p.x - cx, dz = p.z - cz;
            float d2 = dx * dx + dz * dz;
            if (d2 >= cr * cr) continue;
            float topPen = (b.maxY + r) - p.y;
            float d = std::sqrt(d2);
            float sidePen = cr - d;
            if (topPen < sidePen && p.y > (b.minY + b.maxY) * 0.5f) {
                p.y = b.maxY + r;
                normal = {0, 1, 0};
            } else {
                Vec3 sn = d > 1e-4f ? Vec3{dx / d, 0, dz / d} : Vec3{1, 0, 0};
                p.x = cx + sn.x * cr;
                p.z = cz + sn.z * cr;
                normal = sn;
            }
            contact = true;
            continue;
        }
        // Inside the box grown by the radius: leave through the nearest face.
        const float d[6] = {p.x - (b.minX - r), (b.maxX + r) - p.x, p.y - (b.minY - r),
                            (b.maxY + r) - p.y, p.z - (b.minZ - r), (b.maxZ + r) - p.z};
        int k = 0;
        for (int f = 1; f < 6; ++f)
            if (d[f] < d[k]) k = f;
        static const Vec3 n[6] = {{-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}};
        p += n[k] * d[k];
        contact = true;
        normal = n[k];
    }
}

void Ragdoll::satisfy(const GameMap& map, bool contacts[RjCount], Vec3 normals[RjCount]) {
    for (int k = 0; k < linkCount_; ++k) {
        const Link& l = links_[k];
        Vec3 d = p_[l.b] - p_[l.a];
        float len = length(d);
        if (len < 1e-6f) continue;
        if (l.minOnly && len >= l.rest) continue;
        float wSum = invMass_[l.a] + invMass_[l.b];
        float wA = invMass_[l.a] / wSum;
        float wB = invMass_[l.b] / wSum;
        float diff = (len - l.rest) / len * l.stiffness;
        p_[l.a] += d * (diff * wA);
        p_[l.b] -= d * (diff * wB);
    }
    // Knees only bend forward (keep each knee in front of the hip-ankle line); elbows only bend
    // backward/outward (keep each elbow behind/outside the shoulder-hand midpoint so arms never snap backwards).
    Vec3 up = p_[RjChest] - p_[RjPelvis];
    Vec3 right = (p_[RjShoulderR] - p_[RjShoulderL]) + (p_[RjHipR] - p_[RjHipL]);
    Vec3 fwd = cross(right, up);
    if (length(fwd) > 1e-4f) {
        fwd = normalize(fwd);
        Vec3 rDir = length(right) > 1e-4f ? normalize(right) : Vec3{1.0f, 0.0f, 0.0f};
        const int legs[2][3] = {{RjHipL, RjKneeL, RjAnkleL}, {RjHipR, RjKneeR, RjAnkleR}};
        for (const auto& leg : legs) {
            Vec3 mid = (p_[leg[0]] + p_[leg[2]]) * 0.5f;
            float d = dot(p_[leg[1]] - mid, fwd);
            const float minD = 0.0f;
            if (d < minD) {
                float c = minD - d;
                p_[leg[1]] += fwd * (c * 0.62f);
                p_[leg[0]] -= fwd * (c * 0.19f);
                p_[leg[2]] -= fwd * (c * 0.19f);
            }
        }
        const int arms[2][3] = {{RjShoulderL, RjElbowL, RjHandL}, {RjShoulderR, RjElbowR, RjHandR}};
        for (int s = 0; s < 2; ++s) {
            const float sx = (s == 0) ? -1.0f : 1.0f;
            Vec3 bendDir = normalize(fwd * -0.78f + rDir * (sx * 0.62f));
            Vec3 mid = (p_[arms[s][0]] + p_[arms[s][2]]) * 0.5f;
            float d = dot(p_[arms[s][1]] - mid, bendDir);
            const float minElbow = 0.015f;
            if (d < minElbow) {
                float c = minElbow - d;
                p_[arms[s][1]] += bendDir * (c * 0.55f);
                p_[arms[s][0]] -= bendDir * (c * 0.20f);
                p_[arms[s][2]] -= bendDir * (c * 0.25f);
            }
        }
    }
    for (int i = 0; i < RjCount; ++i) {
        bool c = false;
        Vec3 n{};
        collide(map, i, c, n);
        if (c) {
            contacts[i] = true;
            normals[i] = n;
        }
    }
}

void Ragdoll::step(const GameMap& map, float dt) {
    if (!active_ || asleep_) return;
    // Only the level boxes near the body take part in collisions.
    GameMap near;
    near.ramps = map.ramps;
    {
        Vec3 lo = p_[0], hi = p_[0];
        for (int i = 1; i < RjCount; ++i) {
            lo = {std::min(lo.x, p_[i].x), std::min(lo.y, p_[i].y), std::min(lo.z, p_[i].z)};
            hi = {std::max(hi.x, p_[i].x), std::max(hi.y, p_[i].y), std::max(hi.z, p_[i].z)};
        }
        const float m = 1.0f;
        for (const MapBox& b : map.boxes) {
            if (b.maxX < lo.x - m || b.minX > hi.x + m || b.maxY < lo.y - m || b.minY > hi.y + m || b.maxZ < lo.z - m ||
                b.minZ > hi.z + m)
                continue;
            near.boxes.push_back(b);
            if (static_cast<int>(near.boxes.size()) >= kMaxNearBoxes) break;
        }
    }
    accum_ += std::min(dt, 0.1f);
    int steps = 0;
    while (accum_ >= kStep && steps < 8) {
        accum_ -= kStep;
        ++steps;
        age_ += kStep;
        const Vec3 g{0.0f, -9.81f * kStep * kStep, 0.0f};
        const float airDamp = mechanical_ ? 0.990f : 0.995f;
        for (int i = 0; i < RjCount; ++i) {
            Vec3 v = (p_[i] - prev_[i]) * airDamp;
            prev_[i] = p_[i];
            p_[i] += v + g;
        }
        bool contacts[RjCount]{};
        Vec3 normals[RjCount]{};
        for (int it = 0; it < kIterations; ++it) satisfy(near, contacts, normals);
        // Weighted ground friction & inelastic bounce damping: resting joints grip cleanly without freezing mid-collapse.
        const float fric = mechanical_ ? 0.22f : 0.16f;
        float maxMove = 0.0f;
        for (int i = 0; i < RjCount; ++i) {
            Vec3 v = p_[i] - prev_[i];
            if (contacts[i]) {
                float vn = dot(v, normals[i]);
                Vec3 vt = v - normals[i] * vn;
                // Dampen micro-rebounds off the floor/walls and apply strong cloth-on-ground tangential friction.
                Vec3 damped = vt * fric + (vn > 0.0f ? normals[i] * (vn * 0.68f) : Vec3{});
                prev_[i] += damped;
                v = p_[i] - prev_[i];
            }
            float spd = length(v);
            if (spd < 0.0025f && age_ > 0.45f) {
                prev_[i] += v * 0.18f; // smooth low-speed settling so settled limbs don't micro-jitter
                spd = length(p_[i] - prev_[i]);
            }
            maxMove = std::max(maxMove, spd);
        }
        stillTime_ = maxMove < 0.0006f ? stillTime_ + kStep : 0.0f;
        if (stillTime_ > 0.6f && age_ > 1.0f) {
            asleep_ = true;
            break;
        }
    }
    if (steps >= 8) accum_ = 0.0f;
}

} // namespace us
