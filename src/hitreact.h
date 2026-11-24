#pragma once
// Physical flinch of a character struck by a bullet. Each hit hands a few damped springs the shot's momentum about the
// point it struck - the upper body bends and twists away from the shot about the waist, the head snaps back from a
// headshot, the hips are knocked along the shot, a struck leg buckles, a struck arm is thrown back - plus the reflex
// of being hit (the body hunches), and they ring back to rest within about a second. Rapid hits add up but stay bounded.
//
// Character space (engine axes): +X the character's right, +Y up, +Z forward; metres above the feet.
#include "vecmath.h"

namespace us {

struct HitImpulse {
    Vec3 point{};          // where it struck (character space)
    Vec3 dir{0, 0, 1};     // which way the shot was travelling (character space, unit)
    float strength = 1.0f; // ~0.6 pistol .. 1 rifle .. 2.5 sniper
    int group = 2;         // HitGroup: 1 head, 2 chest, 3 stomach, 4 legs
    float duck = 0.0f;     // 0 standing .. 1 crouched (scales waist/neck lever heights)
    bool mechanical = false; // robot chassis: stiffer, heavier, no organic startle hunch
};

struct HitPose {
    Vec3 torso{};          // rotation vector (axis * radians) of the upper body about the waist
    Vec3 head{};           // rotation vector of the head about the neck
    Vec3 pelvis{};         // hips offset (metres)
    float knee[2]{};       // [0] left, [1] right: how far that knee gives way, 0..1
    float arm[2]{};        // [0] left, [1] right: how far that arm is thrown back, 0..1
    float flinch = 0.0f;   // 0..1 the startle of being hit
};

class HitReaction {
public:
    void hit(const HitImpulse& h);
    void update(float dt);
    HitPose pose() const;
    void reset();
    bool active() const; // still moving or displaced

    // Landmarks the impulses act about (character space).
    static constexpr float kWaistY = 1.00f;
    static constexpr float kNeckY = 1.52f;

private:
    struct Spring3 {
        Vec3 x{}, v{};
    };
    struct Spring1 {
        float x = 0.0f, v = 0.0f;
    };
    Spring3 torso_, head_, pelvis_;
    Spring1 knee_[2], arm_[2], flinch_;
};

} // namespace us
