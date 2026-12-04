#pragma once
// Procedural weapon geometry. Every model is assembled from primitives in weapon-local space:
// origin near the trigger hand, +Z toward the muzzle, +Y up, +X to the right.
#include "vecmath.h"
#include "weapons.h"
#include <vector>

namespace us {
namespace wm {

enum class Shape : uint8_t { Box, RBox, Cyl, Sphere };
enum class Mt : uint8_t { Metal, DarkMetal, Polymer, Wood, Rubber, Glass, Brass, Cloth, Skin, Count };

enum PartTag : int {
    TagBody = 0,
    TagMag = 1,  // detaches during reloads
    TagBolt = 2, // slide / bolt / pump / charging handle; cycles when firing
};

struct Part {
    Vec3 c;
    Vec3 s;
    Vec3 col;
    Shape shape = Shape::Box;
    Mt mt = Mt::DarkMetal;
    float rotX = 0.0f;
    float rotY = 0.0f;
    int tag = TagBody;
};

// Hand / effect anchors in weapon-local space.
struct Rig {
    Vec3 grip{0.0f, -0.07f, 0.0f};
    Vec3 fore{0.0f, -0.02f, 0.38f};
    Vec3 muzzle{0.0f, 0.05f, 0.8f};
    Vec3 eject{0.03f, 0.05f, 0.1f};
    Vec3 mag{0.0f, -0.1f, 0.15f};
    Vec3 sight{0.0f, 0.08f, 0.15f}; // optic / rear sight, brought to the eye while scoping
    bool twoHanded = true;
    Vec3 mount{0.0f, 0.08f, 0.15f}; // top of the receiver where a red-dot optic clamps on
    bool irons = false;             // found real iron sights on the model
    Vec3 hold{};                    // support hand: centre of the handguard where it is held (found on loaded models)
    float holdRadius = 0.024f;      // the handguard's half thickness there
    bool hasHold = false;
    // A vertical foregrip (converted models mark it: foregrip_top / foregrip_bottom): the support hand closes round it
    // instead, `hold` then on its axis where the hand's middle closes and `holdAxis` up along it.
    bool hasForegrip = false;
    Vec3 holdAxis{0.0f, 0.0f, 1.0f};
    Vec3 ironRear{};                // rear sight aperture centre
    Vec3 ironFront{};               // tip of the front sight post
    float ironHold = 0.0017f;       // how far under the post's tip the sight line runs (M4A4: over its glowing insert)
    // Moving parts found on loaded models (from the skin joints that carry them), for the reload hands.
    bool hasMag = false;            // the magazine is its own part and can come out
    Vec3 magTop{};                  // centre of its top end, up inside the magazine well
    Vec3 magGrab{};                 // centre of its body where the support hand closes round it
    Vec3 magBase{};                 // centre of its floor plate
    Vec3 magAxis{0.0f, 1.0f, 0.0f}; // unit, from the grab point up into the well (the way it goes in)
    float magDepth = 0.05f;         // front to back at the grab point
    float magWidth = 0.025f;        // side to side there
    bool hasBolt = false;
    Vec3 boltGrab{};                // charging handle / bolt knob / rear of the slide, where a hand pulls it back
    int boltSide = 0;               // the handle stands out on the left (-1), right (+1) or is on top (0)
    Vec3 boltHold{};                // centre of the receiver section a hand closes over to pull it
    float boltRadius = 0.02f;
    bool ownScope = false;          // a scope built into the model (marker scope_rear): aimed through instead of a fitted optic
    Vec3 scopeEye{};                // its eyepiece (rear lens) centre
    bool hasShell = false;          // shotgun: a loose shell for the reload hand to carry
    Vec3 shellAt{};                 // its centre as modelled
    Vec3 loadPort{};                // where shells are pushed in (bottom of the loading gate)
    bool dot = false;               // a collimated dot sight: ironRear / ironFront are its lens centres
    float dotRadius = 0.0f;         // its clear aperture
    bool holo = false;              // ... a holographic sight (ring-and-dot reticle) rather than a single dot
    // Geometry-measured Gunsmith accessory mounting interfaces (weapon-local space).
    Vec3 railTop{};                 // upper Picatinny rail seat plane (optics clamp flush here)
    bool hasRailTop = false;
    Vec3 underMount{};              // lower handguard Picatinny rail seat plane (vertical/angled foregrips)
    bool hasUnderMount = false;
    Vec3 sideMount{};               // right-side handguard rail face (PEQ-15 laser module)
    bool hasSideMount = false;
    Vec3 magBaseAxis{0.0f, 1.0f, 0.0f}; // unit tangent axis pointing up from the magazine floorplate
    float magBaseWidth = 0.026f;    // exact width at the magazine floorplate (metres)
    float magBaseDepth = 0.056f;    // exact front-to-back depth at the magazine floorplate (metres)
};

struct Model {
    std::vector<Part> parts;
    Rig rig;
};

const Vec3 cMetal{0.11f, 0.11f, 0.12f};
const Vec3 cMetal2{0.21f, 0.21f, 0.22f};
const Vec3 cSteel{0.55f, 0.56f, 0.58f};
const Vec3 cPoly{0.075f, 0.075f, 0.08f};
const Vec3 cWood{0.46f, 0.27f, 0.13f};
const Vec3 cRubber{0.05f, 0.05f, 0.05f};
const Vec3 cTan{0.55f, 0.48f, 0.35f};
const Vec3 cOD{0.27f, 0.33f, 0.22f};
const Vec3 cDark{0.035f, 0.035f, 0.04f};

struct Builder {
    std::vector<Part>& p;
    void box(Vec3 c, Vec3 s, Vec3 col, Mt m, float rx = 0, int tag = 0) { p.push_back({c, s, col, Shape::Box, m, rx, 0, tag}); }
    void rbox(Vec3 c, Vec3 s, Vec3 col, Mt m, float rx = 0, int tag = 0) { p.push_back({c, s, col, Shape::RBox, m, rx, 0, tag}); }
    void cyl(Vec3 c, float r, float len, Vec3 col, Mt m, float rx = 0, float ry = 0, int tag = 0) {
        p.push_back({c, {r * 2, r * 2, len}, col, Shape::Cyl, m, rx, ry, tag});
    }
    void sph(Vec3 c, Vec3 s, Vec3 col, Mt m, int tag = 0) { p.push_back({c, s, col, Shape::Sphere, m, 0, 0, tag}); }

    void triggerGroup(float z, float y = -0.012f) {
        box({0, y, z + 0.01f}, {0.008f, 0.005f, 0.075f}, cMetal, Mt::DarkMetal);
        box({0, y - 0.024f, z + 0.046f}, {0.008f, 0.05f, 0.005f}, cMetal, Mt::DarkMetal, 0.1f);
        box({0, y, z}, {0.005f, 0.026f, 0.006f}, cMetal2, Mt::Metal, 0.25f);
    }
};

inline constexpr float kHalfPi = 1.5707963f;

inline void buildAk(Builder& b, Rig& rig, bool galil) {
    Vec3 furn = galil ? cPoly : cWood;
    Mt fm = galil ? Mt::Polymer : Mt::Wood;
    b.rbox({0, 0.030f, 0.07f}, {0.046f, 0.064f, 0.34f}, cMetal, Mt::DarkMetal);
    b.rbox({0, 0.071f, 0.055f}, {0.042f, 0.024f, 0.31f}, cMetal2, Mt::Metal);
    b.box({0.0235f, 0.046f, 0.11f}, {0.003f, 0.02f, 0.07f}, cDark, Mt::DarkMetal);
    b.box({0.026f, 0.040f, 0.06f}, {0.004f, 0.012f, 0.10f}, cMetal2, Mt::Metal);
    b.cyl({0.036f, 0.050f, 0.17f}, 0.007f, 0.035f, cSteel, Mt::Metal, 0, kHalfPi, TagBolt);
    b.box({0, 0.086f, 0.255f}, {0.03f, 0.018f, 0.06f}, cMetal, Mt::DarkMetal);
    b.rbox({0, 0.083f, 0.40f}, {0.036f, 0.028f, 0.19f}, furn, fm);
    b.rbox({0, 0.030f, 0.405f}, {0.054f, 0.052f, 0.21f}, furn, fm);
    for (int i = 0; i < 3; ++i) b.box({0, 0.03f, 0.33f + i * 0.06f}, {0.056f, 0.044f, 0.006f}, furn * 0.7f, fm);
    b.cyl({0, 0.083f, 0.56f}, 0.011f, 0.12f, cMetal, Mt::DarkMetal);
    b.box({0, 0.068f, 0.62f}, {0.018f, 0.036f, 0.022f}, cMetal, Mt::DarkMetal);
    b.cyl({0, 0.046f, 0.64f}, 0.0105f, 0.38f, cMetal, Mt::Metal);
    b.cyl({0, 0.050f, 0.77f}, 0.015f, 0.03f, cMetal, Mt::DarkMetal);
    b.box({0, 0.080f, 0.77f}, {0.006f, 0.04f, 0.012f}, cMetal, Mt::DarkMetal);
    b.cyl({0, 0.046f, 0.845f}, 0.014f, 0.06f, cMetal, Mt::DarkMetal);
    Vec3 magCol = galil ? cPoly : Vec3{0.20f, 0.12f, 0.07f};
    for (int k = 0; k < 4; ++k) {
        float fk = static_cast<float>(k);
        b.rbox({0, -0.012f - 0.052f * fk, 0.165f + 0.018f * fk + 0.006f * fk * fk}, {0.028f, 0.064f, 0.058f - 0.002f * fk}, magCol,
               Mt::Polymer, -(0.18f + 0.14f * fk), TagMag);
    }
    b.rbox({0, -0.048f, -0.005f}, {0.032f, 0.10f, 0.044f}, galil ? cPoly : Vec3{0.30f, 0.17f, 0.08f}, fm, 0.32f);
    b.triggerGroup(0.045f);
    if (!galil) {
        b.rbox({0, 0.012f, -0.21f}, {0.040f, 0.07f, 0.26f}, cWood, Mt::Wood, -0.10f);
        b.rbox({0, -0.004f, -0.33f}, {0.042f, 0.11f, 0.08f}, cWood, Mt::Wood, -0.10f);
        b.box({0, -0.006f, -0.372f}, {0.044f, 0.115f, 0.01f}, cMetal, Mt::DarkMetal, -0.1f);
    } else {
        b.cyl({0, 0.045f, -0.19f}, 0.008f, 0.30f, cMetal2, Mt::Metal);
        b.cyl({0, -0.015f, -0.20f}, 0.008f, 0.30f, cMetal2, Mt::Metal, 0.18f);
        b.rbox({0, 0.0f, -0.35f}, {0.04f, 0.11f, 0.025f}, cPoly, Mt::Rubber);
    }
    rig.grip = {0, -0.07f, 0.0f};
    rig.fore = {0, -0.022f, 0.40f};
    rig.muzzle = {0, 0.046f, 0.88f};
    rig.eject = {0.03f, 0.05f, 0.11f};
    rig.mag = {0, -0.10f, 0.20f};
}

inline void buildM4(Builder& b, Rig& rig, bool silenced) {
    b.rbox({0, 0.052f, 0.08f}, {0.044f, 0.046f, 0.30f}, cMetal, Mt::DarkMetal);
    b.rbox({0, 0.008f, 0.06f}, {0.040f, 0.046f, 0.20f}, cMetal, Mt::DarkMetal);
    b.rbox({0, -0.02f, 0.15f}, {0.036f, 0.04f, 0.07f}, cMetal, Mt::DarkMetal);
    b.box({0, 0.081f, 0.10f}, {0.024f, 0.012f, 0.34f}, cMetal, Mt::DarkMetal);
    for (int i = 0; i < 10; ++i) b.box({0, 0.089f, -0.05f + i * 0.034f}, {0.026f, 0.006f, 0.014f}, cMetal2, Mt::Metal);
    b.box({0, 0.104f, -0.04f}, {0.024f, 0.034f, 0.022f}, cMetal, Mt::DarkMetal);
    b.rbox({0, 0.05f, 0.38f}, {0.056f, 0.058f, 0.30f}, cPoly, Mt::Polymer);
    for (int i = 0; i < 5; ++i) {
        for (int s = -1; s <= 1; s += 2) b.box({0.029f * s, 0.05f, 0.27f + i * 0.05f}, {0.004f, 0.03f, 0.02f}, cMetal, Mt::DarkMetal);
    }
    b.box({0, 0.083f, 0.38f}, {0.024f, 0.01f, 0.30f}, cMetal2, Mt::Metal);
    b.cyl({0, 0.05f, 0.62f}, 0.0095f, 0.20f, cMetal, Mt::Metal);
    b.box({0, 0.088f, 0.56f}, {0.012f, 0.05f, 0.02f}, cMetal, Mt::DarkMetal);
    b.cyl({0, 0.05f, 0.56f}, 0.016f, 0.03f, cMetal, Mt::DarkMetal);
    if (silenced) {
        b.cyl({0, 0.05f, 0.83f}, 0.019f, 0.24f, cMetal, Mt::DarkMetal);
        rig.muzzle = {0, 0.05f, 0.955f};
    } else {
        b.cyl({0, 0.05f, 0.745f}, 0.012f, 0.06f, cMetal, Mt::DarkMetal);
        rig.muzzle = {0, 0.05f, 0.78f};
    }
    b.box({0, 0.072f, -0.075f}, {0.036f, 0.008f, 0.016f}, cMetal2, Mt::Metal, 0, TagBolt);
    b.cyl({0.027f, 0.062f, 0.0f}, 0.008f, 0.03f, cMetal2, Mt::Metal);
    b.box({0.0225f, 0.052f, 0.11f}, {0.003f, 0.02f, 0.06f}, cDark, Mt::DarkMetal);
    float magH = silenced ? 0.09f : 0.12f;
    b.rbox({0, -0.01f - magH * 0.5f, 0.15f}, {0.026f, magH, 0.062f}, cMetal2, Mt::DarkMetal, -0.06f, TagMag);
    b.rbox({0, -0.02f - magH, 0.157f}, {0.028f, 0.03f, 0.066f}, cMetal, Mt::Polymer, -0.12f, TagMag);
    b.rbox({0, -0.048f, -0.01f}, {0.031f, 0.10f, 0.042f}, cPoly, Mt::Polymer, 0.36f);
    b.triggerGroup(0.04f, -0.018f);
    b.cyl({0, 0.042f, -0.15f}, 0.016f, 0.20f, cMetal, Mt::DarkMetal);
    b.rbox({0, 0.025f, -0.27f}, {0.044f, 0.085f, 0.13f}, cPoly, Mt::Polymer);
    b.box({0, 0.02f, -0.34f}, {0.046f, 0.11f, 0.012f}, cRubber, Mt::Rubber);
    rig.grip = {0, -0.07f, -0.005f};
    rig.fore = {0, -0.008f, 0.38f};
    rig.eject = {0.03f, 0.052f, 0.11f};
    rig.mag = {0, -0.10f, 0.15f};
}

inline void buildFamas(Builder& b, Rig& rig) {
    Vec3 body{0.18f, 0.18f, 0.19f};
    b.rbox({0, 0.035f, -0.03f}, {0.056f, 0.085f, 0.56f}, body, Mt::Polymer);
    b.rbox({0, 0.125f, 0.04f}, {0.022f, 0.02f, 0.40f}, body, Mt::Polymer);
    b.box({0, 0.098f, 0.22f}, {0.02f, 0.04f, 0.03f}, body, Mt::Polymer);
    b.box({0, 0.098f, -0.14f}, {0.02f, 0.04f, 0.03f}, body, Mt::Polymer);
    b.box({0, 0.105f, 0.12f}, {0.012f, 0.012f, 0.02f}, cMetal2, Mt::Metal, 0, TagBolt);
    b.cyl({0, 0.05f, 0.42f}, 0.011f, 0.34f, cMetal, Mt::Metal);
    b.cyl({0, 0.05f, 0.60f}, 0.014f, 0.05f, cMetal, Mt::DarkMetal);
    for (int s = -1; s <= 1; s += 2) b.cyl({0.018f * s, 0.03f, 0.38f}, 0.005f, 0.22f, cMetal2, Mt::Metal);
    b.rbox({0, 0.035f, 0.27f}, {0.05f, 0.06f, 0.07f}, body, Mt::Polymer);
    b.rbox({0, -0.05f, 0.0f}, {0.032f, 0.10f, 0.042f}, cPoly, Mt::Polymer, 0.25f);
    b.box({0, -0.075f, 0.06f}, {0.01f, 0.006f, 0.10f}, body, Mt::Polymer);
    b.box({0, -0.04f, 0.105f}, {0.01f, 0.07f, 0.006f}, body, Mt::Polymer);
    b.box({0, -0.01f, 0.045f}, {0.005f, 0.026f, 0.006f}, cMetal2, Mt::Metal, 0.25f);
    b.rbox({0, -0.045f, -0.16f}, {0.026f, 0.10f, 0.06f}, cMetal, Mt::DarkMetal, -0.05f, TagMag);
    b.box({0, 0.03f, -0.315f}, {0.058f, 0.11f, 0.012f}, cRubber, Mt::Rubber);
    rig.grip = {0, -0.07f, 0.0f};
    rig.fore = {0, -0.004f, 0.27f};
    rig.muzzle = {0, 0.05f, 0.63f};
    rig.eject = {0.034f, 0.05f, -0.05f};
    rig.mag = {0, -0.09f, -0.16f};
}

inline void buildSniper(Builder& b, Rig& rig) {
    b.rbox({0, 0.02f, 0.10f}, {0.058f, 0.075f, 0.50f}, cOD, Mt::Polymer);
    b.cyl({0, 0.055f, 0.08f}, 0.022f, 0.26f, cMetal, Mt::DarkMetal);
    b.cyl({0.03f, 0.06f, -0.02f}, 0.006f, 0.06f, cSteel, Mt::Metal, 0, kHalfPi, TagBolt);
    b.sph({0.062f, 0.058f, -0.02f}, {0.022f, 0.022f, 0.022f}, cPoly, Mt::Polymer, TagBolt);
    b.cyl({0, 0.05f, 0.62f}, 0.0135f, 0.58f, cMetal, Mt::DarkMetal);
    b.rbox({0, 0.05f, 0.93f}, {0.035f, 0.028f, 0.06f}, cMetal, Mt::DarkMetal);
    b.cyl({0, 0.122f, 0.08f}, 0.019f, 0.34f, cPoly, Mt::DarkMetal);
    b.cyl({0, 0.122f, 0.29f}, 0.030f, 0.09f, cPoly, Mt::DarkMetal);
    b.cyl({0, 0.122f, -0.12f}, 0.025f, 0.07f, cPoly, Mt::DarkMetal);
    b.cyl({0, 0.122f, 0.336f}, 0.026f, 0.004f, {0.25f, 0.45f, 0.55f}, Mt::Glass);
    b.cyl({0, 0.122f, -0.156f}, 0.021f, 0.004f, {0.25f, 0.45f, 0.55f}, Mt::Glass);
    b.cyl({0, 0.148f, 0.08f}, 0.012f, 0.024f, cMetal, Mt::DarkMetal, kHalfPi);
    b.cyl({0.024f, 0.122f, 0.08f}, 0.011f, 0.02f, cMetal, Mt::DarkMetal, 0, kHalfPi);
    b.box({0, 0.09f, 0.0f}, {0.03f, 0.03f, 0.025f}, cMetal, Mt::DarkMetal);
    b.box({0, 0.09f, 0.17f}, {0.03f, 0.03f, 0.025f}, cMetal, Mt::DarkMetal);
    b.rbox({0, -0.035f, 0.10f}, {0.034f, 0.06f, 0.08f}, cMetal, Mt::DarkMetal, 0, TagMag);
    b.triggerGroup(0.0f, -0.02f);
    b.rbox({0, -0.04f, -0.06f}, {0.034f, 0.10f, 0.05f}, cOD, Mt::Polymer, 0.25f);
    b.rbox({0, 0.02f, -0.30f}, {0.05f, 0.09f, 0.32f}, cOD, Mt::Polymer);
    b.rbox({0, -0.06f, -0.36f}, {0.048f, 0.06f, 0.18f}, cOD, Mt::Polymer, 0.2f);
    b.rbox({0, 0.075f, -0.30f}, {0.046f, 0.025f, 0.16f}, cOD, Mt::Polymer);
    b.box({0, 0.0f, -0.465f}, {0.05f, 0.15f, 0.014f}, cRubber, Mt::Rubber);
    rig.grip = {0, -0.075f, -0.06f};
    rig.fore = {0, -0.022f, 0.34f};
    rig.muzzle = {0, 0.05f, 0.965f};
    rig.eject = {0.03f, 0.06f, 0.06f};
    rig.mag = {0, -0.06f, 0.10f};
    rig.sight = {0, 0.122f, -0.15f}; // rear of the scope tube, at the eye when scoped
}

inline void buildPistol(Builder& b, Rig& rig, WeaponId w) {
    bool deagle = w == WeaponId::Deagle;
    Vec3 slideCol = deagle ? cSteel : (w == WeaponId::P250 ? cMetal2 : cMetal);
    float len = deagle ? 0.25f : (w == WeaponId::P250 ? 0.17f : 0.19f);
    float th = deagle ? 0.036f : 0.029f;
    float sy = deagle ? 0.05f : 0.044f;
    float sz = 0.055f + (len - 0.19f) * 0.5f;
    b.rbox({0, sy, sz}, {th, deagle ? 0.044f : 0.034f, len}, slideCol, deagle ? Mt::Metal : Mt::DarkMetal, 0, TagBolt);
    for (int i = 0; i < 4; ++i) {
        for (int s = -1; s <= 1; s += 2)
            b.box({(th * 0.5f + 0.0005f) * s, sy, sz - len * 0.5f + 0.015f + i * 0.008f}, {0.001f, 0.026f, 0.003f}, cDark, Mt::DarkMetal, 0,
                  TagBolt);
    }
    if (deagle) b.box({0, 0.08f, 0.10f}, {0.014f, 0.016f, 0.20f}, cSteel, Mt::Metal, 0, TagBolt);
    b.box({0, sy + 0.021f, sz - len * 0.5f + 0.01f}, {0.022f, 0.008f, 0.01f}, cMetal, Mt::DarkMetal, 0, TagBolt);
    b.box({0, sy + 0.020f, sz + len * 0.5f - 0.01f}, {0.006f, 0.008f, 0.01f}, cMetal, Mt::DarkMetal, 0, TagBolt);
    Vec3 frameCol = deagle ? cSteel : cPoly;
    b.rbox({0, 0.016f, sz - 0.005f}, {th - 0.002f, 0.026f, len - 0.02f}, frameCol, deagle ? Mt::Metal : Mt::Polymer);
    b.rbox({0, -0.042f, -0.008f}, {th, 0.10f, 0.048f}, deagle ? cRubber : cPoly, deagle ? Mt::Rubber : Mt::Polymer, 0.28f);
    b.box({0, -0.094f, -0.022f}, {th + 0.001f, 0.012f, 0.05f}, cPoly, Mt::Polymer, 0.28f, TagMag);
    b.cyl({0, sy + 0.002f, sz + len * 0.5f + 0.002f}, 0.007f, 0.006f, cDark, Mt::DarkMetal);
    b.box({0, -0.006f, 0.045f}, {0.012f, 0.006f, 0.06f}, frameCol, Mt::Polymer);
    b.box({0, -0.018f, 0.077f}, {0.012f, 0.03f, 0.006f}, frameCol, Mt::Polymer);
    b.box({0, -0.006f, 0.035f}, {0.005f, 0.022f, 0.006f}, cMetal2, Mt::Metal, 0.2f);
    if (deagle) b.box({0, 0.05f, -0.065f}, {0.01f, 0.02f, 0.012f}, cSteel, Mt::Metal);
    float muzzle = sz + len * 0.5f + 0.005f;
    if (w == WeaponId::UspS) {
        b.cyl({0, sy, muzzle + 0.075f}, 0.016f, 0.15f, cMetal, Mt::DarkMetal);
        muzzle += 0.15f;
    }
    rig.grip = {0, -0.07f, 0.0f};
    rig.fore = {-0.022f, -0.065f, 0.012f};
    rig.muzzle = {0, sy, muzzle};
    rig.eject = {0.02f, sy + 0.01f, 0.06f};
    rig.mag = {0, -0.1f, -0.02f};
}

inline void buildSmg(Builder& b, Rig& rig, WeaponId w) {
    if (w == WeaponId::Mac10) {
        b.rbox({0, 0.03f, 0.06f}, {0.048f, 0.075f, 0.24f}, cMetal, Mt::DarkMetal);
        b.cyl({0, 0.075f, 0.10f}, 0.008f, 0.02f, cMetal2, Mt::Metal, kHalfPi, 0, TagBolt);
        b.cyl({0, 0.045f, 0.215f}, 0.011f, 0.07f, cMetal2, Mt::Metal);
        b.rbox({0, -0.05f, 0.0f}, {0.036f, 0.11f, 0.05f}, cPoly, Mt::Polymer, 0.08f);
        b.rbox({0, -0.14f, -0.006f}, {0.03f, 0.12f, 0.044f}, cMetal, Mt::DarkMetal, 0.08f, TagMag);
        b.box({0, -0.012f, 0.17f}, {0.01f, 0.04f, 0.006f}, cMetal2, Mt::Metal);
        for (int s = -1; s <= 1; s += 2) b.cyl({0.028f * s, 0.04f, -0.05f}, 0.004f, 0.20f, cMetal2, Mt::Metal);
        b.box({0, 0.04f, -0.15f}, {0.06f, 0.012f, 0.012f}, cMetal2, Mt::Metal);
        b.triggerGroup(0.04f, -0.008f);
        rig.grip = {0, -0.07f, 0.0f};
        rig.fore = {0, -0.03f, 0.17f};
        rig.muzzle = {0, 0.045f, 0.255f};
        rig.eject = {0.03f, 0.06f, 0.08f};
        rig.mag = {0, -0.16f, 0.0f};
    } else {
        b.rbox({0, 0.04f, 0.06f}, {0.046f, 0.06f, 0.26f}, cPoly, Mt::Polymer);
        b.box({0, 0.075f, 0.06f}, {0.022f, 0.01f, 0.2f}, cMetal, Mt::DarkMetal);
        b.cyl({0, 0.04f, 0.22f}, 0.01f, 0.08f, cMetal, Mt::Metal);
        b.rbox({0, -0.03f, 0.16f}, {0.03f, 0.085f, 0.035f}, cPoly, Mt::Polymer, 0.1f);
        b.rbox({0, -0.04f, -0.01f}, {0.032f, 0.10f, 0.045f}, cPoly, Mt::Polymer, 0.15f);
        b.rbox({0, -0.12f, -0.02f}, {0.028f, 0.10f, 0.04f}, cMetal, Mt::DarkMetal, 0.15f, TagMag);
        b.rbox({0.03f, 0.03f, -0.02f}, {0.012f, 0.05f, 0.2f}, cPoly, Mt::Polymer);
        b.box({0, 0.072f, -0.06f}, {0.03f, 0.008f, 0.012f}, cMetal2, Mt::Metal, 0, TagBolt);
        b.triggerGroup(0.04f, -0.006f);
        rig.grip = {0, -0.07f, -0.01f};
        rig.fore = {0, -0.07f, 0.16f};
        rig.muzzle = {0, 0.04f, 0.26f};
        rig.eject = {0.03f, 0.05f, 0.08f};
        rig.mag = {0, -0.12f, -0.02f};
    }
}

inline void buildShotgun(Builder& b, Rig& rig) {
    b.rbox({0, 0.035f, 0.05f}, {0.05f, 0.075f, 0.24f}, cMetal, Mt::DarkMetal);
    b.cyl({0, 0.058f, 0.48f}, 0.0135f, 0.62f, cMetal, Mt::Metal);
    b.cyl({0, 0.022f, 0.40f}, 0.013f, 0.46f, cMetal, Mt::DarkMetal);
    b.rbox({0, 0.025f, 0.36f}, {0.05f, 0.05f, 0.16f}, cPoly, Mt::Polymer, 0, TagBolt);
    for (int i = 0; i < 5; ++i) b.box({0, 0.025f, 0.30f + i * 0.03f}, {0.052f, 0.04f, 0.006f}, cDark, Mt::Polymer, 0, TagBolt);
    b.sph({0, 0.075f, 0.785f}, {0.008f, 0.008f, 0.008f}, cSteel, Mt::Metal);
    b.rbox({0, -0.04f, -0.06f}, {0.034f, 0.10f, 0.046f}, cPoly, Mt::Polymer, 0.35f);
    b.rbox({0, 0.01f, -0.26f}, {0.044f, 0.09f, 0.30f}, cPoly, Mt::Polymer, -0.1f);
    b.box({0, -0.006f, -0.41f}, {0.046f, 0.12f, 0.014f}, cRubber, Mt::Rubber, -0.1f);
    b.triggerGroup(0.0f, -0.01f);
    rig.grip = {0, -0.075f, -0.06f};
    rig.fore = {0, -0.004f, 0.36f};
    rig.muzzle = {0, 0.058f, 0.80f};
    rig.eject = {0.03f, 0.04f, 0.08f};
    rig.mag = {0, 0.022f, 0.20f};
}

inline void buildKnife(Builder& b, Rig& rig) {
    b.rbox({0, 0, -0.005f}, {0.026f, 0.03f, 0.11f}, cRubber, Mt::Rubber);
    for (int i = 0; i < 3; ++i) b.box({0, -0.016f, -0.04f + i * 0.03f}, {0.027f, 0.004f, 0.008f}, cDark, Mt::Rubber);
    b.rbox({0, 0, -0.065f}, {0.03f, 0.034f, 0.014f}, cMetal, Mt::DarkMetal);
    b.rbox({0, 0, 0.055f}, {0.03f, 0.05f, 0.01f}, cMetal, Mt::DarkMetal);
    b.box({0, 0.004f, 0.135f}, {0.004f, 0.032f, 0.15f}, cSteel, Mt::Metal);
    b.box({0, -0.010f, 0.135f}, {0.0022f, 0.010f, 0.15f}, {0.8f, 0.8f, 0.82f}, Mt::Metal);
    b.box({0, 0.002f, 0.218f}, {0.0035f, 0.022f, 0.04f}, cSteel, Mt::Metal, -0.55f);
    rig.grip = {0, 0, 0};
    rig.twoHanded = false;
    rig.muzzle = {0, 0, 0.23f};
}

inline void buildGrenade(Builder& b, Rig& rig, WeaponId w) {
    auto fuse = [&](float top) {
        b.cyl({0, top, 0}, 0.011f, 0.02f, cMetal2, Mt::Metal, kHalfPi);
        b.box({0.014f, top - 0.02f, 0}, {0.006f, 0.05f, 0.016f}, cMetal2, Mt::Metal);
        b.cyl({-0.018f, top + 0.006f, 0}, 0.012f, 0.003f, cSteel, Mt::Metal, 0, kHalfPi);
    };
    switch (w) {
    case WeaponId::HeGrenade:
        b.sph({0, 0, 0}, {0.06f, 0.07f, 0.06f}, cOD, Mt::Polymer);
        fuse(0.042f);
        break;
    case WeaponId::Flashbang:
        b.cyl({0, 0, 0}, 0.022f, 0.11f, cMetal2, Mt::Metal, kHalfPi);
        for (int i = 0; i < 4; ++i) b.box({std::cos(i * 1.57f) * 0.021f, 0.0f, std::sin(i * 1.57f) * 0.021f}, {0.008f, 0.03f, 0.008f}, cDark, Mt::DarkMetal);
        fuse(0.065f);
        break;
    case WeaponId::SmokeGrenade:
    default:
        b.cyl({0, 0, 0}, 0.026f, 0.12f, {0.32f, 0.36f, 0.32f}, Mt::Polymer, kHalfPi);
        b.cyl({0, 0.045f, 0}, 0.027f, 0.012f, {0.75f, 0.75f, 0.72f}, Mt::Polymer, kHalfPi);
        fuse(0.07f);
        break;
    }
    rig.grip = {0, -0.02f, 0};
    rig.twoHanded = false;
}

inline void buildC4(Builder& b, Rig& rig) {
    for (int i = -1; i <= 1; ++i) b.rbox({i * 0.068f, 0, 0.05f}, {0.065f, 0.06f, 0.14f}, cTan, Mt::Polymer);
    for (int s = -1; s <= 1; s += 2) b.box({0, 0, 0.05f + s * 0.045f}, {0.21f, 0.064f, 0.012f}, {0.12f, 0.12f, 0.12f}, Mt::Rubber);
    b.rbox({0.0f, 0.036f, 0.07f}, {0.09f, 0.014f, 0.07f}, cPoly, Mt::Polymer);
    b.box({0, 0.044f, 0.095f}, {0.06f, 0.003f, 0.02f}, {0.2f, 0.5f, 0.25f}, Mt::Glass);
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) b.box({-0.02f + c * 0.02f, 0.045f, 0.045f + r * 0.014f}, {0.012f, 0.004f, 0.01f}, cMetal2, Mt::Rubber);
    b.cyl({0.07f, 0.035f, 0.05f}, 0.003f, 0.12f, {0.6f, 0.1f, 0.1f}, Mt::Rubber, 0.2f);
    b.cyl({-0.07f, 0.035f, 0.05f}, 0.003f, 0.12f, {0.1f, 0.2f, 0.6f}, Mt::Rubber, -0.2f);
    rig.grip = {0, 0, 0};
    rig.fore = {-0.08f, -0.02f, 0.05f};
}

inline Model buildModel(WeaponId w) {
    Model m;
    Builder b{m.parts};
    switch (w) {
    case WeaponId::None: break;
    case WeaponId::Knife: buildKnife(b, m.rig); break;
    case WeaponId::Glock18:
    case WeaponId::UspS:
    case WeaponId::P250:
    case WeaponId::Deagle: buildPistol(b, m.rig, w); break;
    case WeaponId::Mac10:
    case WeaponId::Mp9:
    case WeaponId::Cv9k: buildSmg(b, m.rig, w); break;
    case WeaponId::Nova: buildShotgun(b, m.rig); break;
    case WeaponId::Galil: buildAk(b, m.rig, true); break;
    case WeaponId::Ak47: buildAk(b, m.rig, false); break;
    case WeaponId::Famas: buildFamas(b, m.rig); break;
    case WeaponId::M4A4: buildM4(b, m.rig, false); break;
    case WeaponId::M4A1S:
    case WeaponId::SilverStrike: buildM4(b, m.rig, true); break;
    case WeaponId::Ar15: buildM4(b, m.rig, false); break; // stand-in when its model is missing
    case WeaponId::Awp: buildSniper(b, m.rig); break;
    case WeaponId::Sg553: buildAk(b, m.rig, true); break; // stand-ins when the Cyrex models are missing
    case WeaponId::Scar20: buildSniper(b, m.rig); break;
    case WeaponId::C4: buildC4(b, m.rig); break;
    default:
        if (isGrenadeWeapon(w)) buildGrenade(b, m.rig, w);
        break;
    }
    return m;
}

inline const Model& model(WeaponId w) {
    static std::vector<Model> cache;
    if (cache.empty()) {
        for (int i = 0; i < static_cast<int>(WeaponId::Count); ++i) cache.push_back(buildModel(static_cast<WeaponId>(i)));
    }
    int idx = static_cast<int>(w);
    if (idx < 0 || idx >= static_cast<int>(cache.size())) idx = 0;
    return cache[idx];
}

} // namespace wm
} // namespace us
