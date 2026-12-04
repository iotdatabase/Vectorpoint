#include "hitreact.h"
#include <algorithm>
#include <cmath>

namespace us {

namespace {

// Spring constants: natural frequency (rad/s) and damping ratio. Snappy ballistic impact transfer:
// torso takes solid rotational kick without rubbery wobble, head snaps sharply, hips & knees carry real mass.
constexpr float kTorsoW = 11.4f, kTorsoZ = 0.58f;
constexpr float kHeadW = 15.8f, kHeadZ = 0.48f;
constexpr float kPelvisW = 9.4f, kPelvisZ = 0.68f;
constexpr float kKneeW = 7.6f, kKneeZ = 0.56f;
constexpr float kArmW = 10.2f, kArmZ = 0.52f;
constexpr float kFlinchW = 8.6f, kFlinchZ = 0.88f;

// Impulse gains: angular velocity per unit of torque (lever arm x shot strength), metres/second per unit strength.
constexpr float kTorsoGain = 12.2f;
constexpr float kHeadGain = 76.0f;
constexpr float kWhiplash = 0.36f; // a body hit throws the head the other way relative to the chest (it lags)

Vec3 clampLen(const Vec3& v, float m) {
    float l = length(v);
    return l > m ? v * (m / l) : v;
}

template <typename T>
void step(T& x, T& v, float w, float z, float dt) {
    v = v + (x * (-w * w) + v * (-2.0f * z * w)) * dt;
    x = x + v * dt;
}

} // namespace

void HitReaction::hit(const HitImpulse& h) {
    float s = std::clamp(h.strength, 0.0f, 3.0f);
    if (h.mechanical) s *= 0.60f;
    Vec3 d = length(h.dir) > 1e-5f ? normalize(h.dir) : Vec3{0, 0, 1};
    Vec3 dh{d.x, 0.0f, d.z};
    float dk = std::clamp(h.duck, 0.0f, 1.0f);
    float waistY = kWaistY + (0.68f - kWaistY) * dk;
    float neckY = kNeckY + (1.06f - kNeckY) * dk;

    // Upper body: the shot's push about the waist bends and twists it away from the shot. Leg hits push below the
    // waist and barely turn the chest; stomach hits double the torso subtly forward.
    if (h.group != 4) {
        Vec3 r = h.point - Vec3{0.0f, waistY, 0.0f};
        Vec3 tq = cross(r, d) * (s * kTorsoGain);
        if (h.group == 3 && !h.mechanical) {
            tq.x += 1.65f * s; // gut shot hunches the abdomen inward
        }
        torso_.v = clampLen(torso_.v + tq, 6.4f);
        if (h.group != 1) head_.v = head_.v - tq * (h.mechanical ? kWhiplash * 0.4f : kWhiplash);
    }
    // Head: a headshot snaps it about the neck.
    if (h.group == 1) {
        Vec3 r = h.point - Vec3{0.0f, neckY, 0.0f};
        head_.v = head_.v + cross(r, d) * (s * kHeadGain);
    }
    head_.v = clampLen(head_.v, 16.0f);

    // Hips: knocked along the shot, hardest by low hits.
    float hipGain = h.group == 4 ? 0.58f : h.group == 3 ? 0.48f : h.group == 2 ? 0.26f : 0.08f;
    pelvis_.v = clampLen(pelvis_.v + dh * (s * hipGain), 1.25f);

    // A struck leg gives way; a struck shoulder or upper arm is thrown back.
    int side = h.point.x >= 0.0f ? 1 : 0;
    if (h.group == 4) knee_[side].v = std::min(knee_[side].v + 3.6f * s, 7.5f);
    float shoulderY = 1.18f - 0.35f * dk;
    if (h.group == 2 && std::fabs(h.point.x) > 0.13f && h.point.y > shoulderY) arm_[side].v = std::min(arm_[side].v + 4.4f * s, 8.5f);

    // The startle of being hit (robots don't hunch organically).
    if (!h.mechanical) flinch_.v = std::min(flinch_.v + 10.0f * s, 15.0f);
}

void HitReaction::update(float dt) {
    if (dt <= 0.0f) return;
    int n = std::max(1, static_cast<int>(std::ceil(dt * 240.0f)));
    float h = dt / n;
    for (int i = 0; i < n; ++i) {
        step(torso_.x, torso_.v, kTorsoW, kTorsoZ, h);
        step(head_.x, head_.v, kHeadW, kHeadZ, h);
        step(pelvis_.x, pelvis_.v, kPelvisW, kPelvisZ, h);
        for (int s = 0; s < 2; ++s) {
            step(knee_[s].x, knee_[s].v, kKneeW, kKneeZ, h);
            step(arm_[s].x, arm_[s].v, kArmW, kArmZ, h);
        }
        step(flinch_.x, flinch_.v, kFlinchW, kFlinchZ, h);
    }
}

HitPose HitReaction::pose() const {
    HitPose p;
    float f = std::clamp(flinch_.x, 0.0f, 1.0f);
    p.torso = clampLen(torso_.x + Vec3{0.16f * f, 0.0f, 0.0f}, 0.50f); // the startle hunches the shoulders forward
    p.head = clampLen(head_.x, 0.8f);
    p.pelvis = clampLen(pelvis_.x, 0.10f);
    for (int s = 0; s < 2; ++s) {
        p.knee[s] = std::clamp(knee_[s].x, 0.0f, 0.85f);
        p.arm[s] = std::clamp(arm_[s].x, 0.0f, 1.0f);
    }
    p.pelvis.y -= 0.08f * std::max(p.knee[0], p.knee[1]); // the hips drop onto the buckling knee
    p.flinch = f;
    return p;
}

void HitReaction::reset() { *this = HitReaction{}; }

bool HitReaction::active() const {
    const float e = 1e-3f;
    float sum = length(torso_.x) + length(torso_.v) * 0.1f + length(head_.x) + length(head_.v) * 0.1f + length(pelvis_.x) +
                length(pelvis_.v) * 0.1f + std::fabs(flinch_.x) + std::fabs(flinch_.v) * 0.1f;
    for (int s = 0; s < 2; ++s) sum += std::fabs(knee_[s].x) + std::fabs(arm_[s].x) + 0.1f * (std::fabs(knee_[s].v) + std::fabs(arm_[s].v));
    return sum > e;
}

} // namespace us
