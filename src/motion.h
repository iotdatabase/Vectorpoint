#pragma once
// Motion-captured locomotion: looping idles and gait cycles (mocap/motion.bin, built by tools/motionbuild.cpp from the
// 100STYLE dataset - Ian Mason, CC BY 4.0) blended by stance, direction and speed.
//
// The capture was walked at 0.5 - 1.5 m/s and the game moves at up to 6.75 m/s. So the body - hips, spine, head,
// shoulders, the bend of the knees and the roll of each foot - comes from the capture, while the feet are re-spaced
// and re-timed to the speed the body really travels at: a planted foot moves back exactly as fast as the body moves
// forward, and faster gaits spend less of each cycle on the ground and lift the feet higher, as running does.
#include "vecmath.h"
#include <string>
#include <vector>

namespace us {

struct Quat {
    float x = 0.0f, y = 0.0f, z = 0.0f, w = 1.0f;
};
Quat qmul(const Quat& a, const Quat& b);
Quat qconj(const Quat& q);
Vec3 qrotate(const Quat& q, const Vec3& v);
Quat qaxisAngle(const Vec3& axis, float angle);
Quat qfromTo(const Vec3& from, const Vec3& to); // shortest rotation taking direction `from` onto `to`
Quat qslerp(const Quat& a, const Quat& b, float t);
Quat qnormalize(const Quat& q);
float qangle(const Quat& q); // rotation angle, radians (0..pi)

// Capture skeleton joints (the 100STYLE order). The capture's +X is the subject's left, like the game's models.
enum MoJoint : int {
    MjHips, MjChest, MjChest2, MjChest3, MjChest4, MjNeck, MjHead,
    MjCollarR, MjShoulderR, MjElbowR, MjWristR, MjCollarL, MjShoulderL, MjElbowL, MjWristL,
    MjHipR, MjKneeR, MjAnkleR, MjToeR, MjHipL, MjKneeL, MjAnkleL, MjToeL,
    MjCount
};

struct MotionInput {
    float speed = 0.0f;    // horizontal m/s in capture-body units (world speed / body scale)
    Vec3 dir{0, 0, 1};     // travel direction in the character frame, capture axes (+X left, +Z forward)
    float gait = 0.0f;     // 0 standing .. 1 moving
    float duck = 0.0f;     // 0 standing .. 1 crouched
    float phase = 0.0f;    // gait cycle 0..1, right foot contact at 0
    float idleTime = 0.0f; // seconds, drives the idle loops
    float cycle = 1.0f;    // metres (capture units) the body travels per gait cycle (what advanced the phase)
    float armed = 1.0f;    // 1 holding a weapon (ready stance) .. 0 empty-handed (relaxed standing idle)
    float walkUpTo = 0.0f; // capture-body m/s the gait stays a walk up to (not sprinting: the game's walk speed)
};

struct MotionPose {
    Quat rot[MjCount];  // each joint's rotation from the capture rest pose (global, character frame)
    Vec3 pos[MjCount];  // joint positions, metres, relative to the ground point under the character
    Vec3 ankle[2];      // [0] left, [1] right: where each ankle goes (feet re-spaced to the real speed)
    float planted[2]{}; // 1 while the foot is on the ground
    float swing[2]{};   // 0 on the ground, rising to 1 mid-swing (the foot then follows the shin)
    float heel[2]{};    // metres the ankle is raised for toe-off (foot pitches about the ball so toes stay down)
    float footPitch[2]{}; // anatomical foot pitch (rad, + toes down / plantarflexion, - toes up / heel strike)
    float toeBend[2]{};   // toe bend upward (rad, + keeps toes flat on ground during heel lift)
    float pelvisYaw = 0.0f;  // pelvic torsion around vertical axis (rad, + left hip back / right hip forward)
    float pelvisRoll = 0.0f; // Trendelenburg pelvic tilt toward swing leg (rad)
    float spineYaw = 0.0f;   // thoracic counter-rotation balancing pelvic twist (rad)
    float hipsY = 0.0f; // hips height above the ground (capture metres)
    float run = 0.0f;   // 0 at the capture's own pace .. 1 a full run
};

struct GaitTiming {
    float cycle = 1.0f; // metres per gait cycle (two steps)
    float beta = 0.6f;  // fraction of the cycle each foot is planted
    float run = 0.0f;   // 0 .. 1: how far past the capture's own pace (lean, higher feet)
    float jog = 0.0f;   // 0 .. 1: walking turned into a running gait (flight, heel kick)
    float lift = 1.0f;  // swing-foot height multiplier
};

class MotionLibrary {
public:
    bool load(const std::string& path);
    bool ok() const { return ok_; }
    void clear();

    // Timing of the gait at a speed (m/s, capture-body units) for the stance and travel direction.
    // walkUpTo: stay a walking gait up to this speed (0: walking turns into running past the capture's own pace).
    GaitTiming timing(float speed, float duck, const Vec3& dir, float walkUpTo = 0.0f) const;
    void sample(const MotionInput& in, MotionPose& out) const;

    const Vec3& restOffset(int j) const { return rest_[j]; } // from the parent joint, metres
    const Vec3& endOffset(int j) const { return end_[j]; }   // tip of a joint with no children (zero otherwise)
    int parent(int j) const { return parent_[j]; }
    Vec3 restPos(int j) const { return restPos_[j]; }        // rest pose, standing, relative to the ground point
    // The capture standing still (the armed standing idle, averaged): where its joints are and how they are turned.
    // A character standing still matches its own bind pose; the capture's motion away from standing moves it.
    Vec3 standPos(int j) const { return standPos_[j]; }
    Quat standRot(int j) const { return standRot_[j]; }
    float legLength() const { return legLen_; }              // hip to knee to ankle
    int clipCount() const { return static_cast<int>(clips_.size()); }
    const std::string& clipName(int i) const { return clips_[i].name; }
    float clipSpeed(int i) const { return clips_[i].speed; }

private:
    struct Clip {
        std::string name;
        int kind = 0, stance = 0, dir = 4; // kind 0 cycle / 1 idle; dir 0 F, 1 B, 2 L, 3 R
        float T = 1.0f, speed = 0.0f;
        Vec3 stride{};
        float rOff = 0.5f, lOn = 0.5f, lOff = 1.0f;
        int K = 0;
        std::vector<Quat> rot; // K * MjCount
        std::vector<Vec3> hips, ankle; // K, K * 2
        float beta(int side) const { return side == 1 ? rOff : lOff - lOn; }
    };
    struct Weighted {
        const Clip* c;
        float w;
    };
    void sampleRot(const Clip& c, float phase, int j, Quat& q) const;
    Vec3 sampleVec(const Clip& c, const std::vector<Vec3>& v, int stride, int idx, float phase) const;
    int gather(float speed, float duck, float gait, float armed, const Vec3& dir, float walkUpTo, Weighted* out) const;
    void moving(int stance, float speed, const Vec3& dir, float walkUpTo, Weighted* out, int& n, float w) const;

    bool ok_ = false;
    Vec3 rest_[MjCount]{}, end_[MjCount]{}, restPos_[MjCount]{};
    Vec3 standPos_[MjCount]{};
    Quat standRot_[MjCount]{};
    int parent_[MjCount]{};
    float legLen_ = 0.87f;
    std::vector<Clip> clips_;
    const Clip* idle_[2] = {nullptr, nullptr};
    const Clip* relaxed_ = nullptr; // standing idle without a weapon (optional)
    const Clip* walk_[2][4] = {}; // [stance][dir]
    const Clip* run_[2][4] = {};
};

// The fastest the gait stays a walk (m/s) at a sprint blend of 0..1: the game's walk speed when not sprinting, so a
// walking player walks (heel to toe) and only a sprint turns into a run.
inline float walkGaitTop(float sprint) { return 2.9f * (1.0f - (sprint < 0.0f ? 0.0f : sprint > 1.0f ? 1.0f : sprint)); }

// The game's motion library: loaded with the models (mocap/motion.bin); empty if the file is missing.
MotionLibrary& gameMotion();
// Mocap movement on / off (off: the procedural gait). On by default when the library loaded.
void setMocapEnabled(bool on);
bool mocapEnabled();

} // namespace us
