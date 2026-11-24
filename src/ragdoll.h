#pragma once
// Particle ragdoll (Verlet integration with distance constraints) for dead characters: 15 joints held
// together by bone-length links, a rigid torso, soft neck and joint limits, colliding with the level.
#include "map.h"
#include "vecmath.h"

namespace us {

enum RagJoint : int {
    RjPelvis,
    RjChest,
    RjHead,
    RjShoulderL,
    RjElbowL,
    RjHandL,
    RjShoulderR,
    RjElbowR,
    RjHandR,
    RjHipL,
    RjKneeL,
    RjAnkleL,
    RjHipR,
    RjKneeR,
    RjAnkleR,
    RjCount
};

class Ragdoll {
public:
    // Starts from the last two animated poses (world space), so the body keeps the momentum it had.
    void start(const Vec3* joints, const Vec3* jointsBefore, float frameDt, bool mechanical = false);
    // Adds a velocity (m/s) to one joint, e.g. the hit that killed the player.
    void push(int joint, const Vec3& velocity);
    // Applies a radial explosion shockwave impulse to all joints within radius.
    void pushBlast(const Vec3& origin, float radius, float strength);
    // Tests a bullet ray against the downed ragdoll's 15 limb/torso spheres.
    bool hitRay(const Vec3& orig, const Vec3& dir, float maxT, int& outJoint, Vec3& outPoint) const;
    void step(const GameMap& map, float dt);
    void stop() { active_ = false; }

    bool active() const { return active_; }
    bool asleep() const { return asleep_; }
    const Vec3* joints() const { return p_; }
    const Vec3& joint(int j) const { return p_[j]; }
    // Length of link i (between joints a and b) right now vs its rest length, for tests.
    int linkCount() const { return linkCount_; }
    float linkError(int i) const;

private:
    struct Link {
        int a, b;
        float rest;
        float stiffness; // 1 = rigid
        bool minOnly;    // only pushes apart (a joint limit)
    };
    void addLink(int a, int b, float stiffness = 1.0f, float minScale = 0.0f);
    void addMinLink(int a, int b, float minLen, float stiffness = 1.0f);
    void satisfy(const GameMap& map, bool contacts[RjCount], Vec3 normals[RjCount]);
    void collide(const GameMap& map, int i, bool& contact, Vec3& normal);

    static constexpr int kMaxLinks = 44;
    Vec3 p_[RjCount]{};
    Vec3 prev_[RjCount]{};
    float radius_[RjCount]{};
    float invMass_[RjCount]{};
    Link links_[kMaxLinks]{};
    int linkCount_ = 0;
    bool active_ = false;
    bool asleep_ = false;
    bool mechanical_ = false;
    float stillTime_ = 0.0f;
    float accum_ = 0.0f;
    float age_ = 0.0f;
};

} // namespace us
