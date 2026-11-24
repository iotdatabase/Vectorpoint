#pragma once
// Weapon finishes chosen in the loadout window. The parts of a gun that take a finish (the whole gun - sights, optics,
// grips, handles and suppressors too - but its rounds, trigger, glass and inner parts: tools/wpnbuild.cpp) get its colour
// or pattern with their texture's wear, edges and recesses kept as brightness detail; bright markings and the ACOG's
// fibre-optic strip keep their own look (PSWeapon in renderer.cpp). Patterns
// are 3D noise in the gun's own space, so they wrap the gun without seams.
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

namespace us {

struct WeaponSkin {
    const char* name;
    uint8_t pattern;   // 0 factory (the gun's own finish), 1 solid, 2 camo, 3 digital camo, 4 tiger stripes, 5 polished metal
    float scale;       // pattern cells per metre
    float c[4][3];     // pattern colours (sRGB): the base and three blotch colours
    float spec, gloss; // surface response (Renderer::Material)
    float metal;       // 0 paint .. 1 bare polished metal (tinted reflections)
};

inline constexpr WeaponSkin kWeaponSkins[] = {
    {"Factory", 0, 0.0f, {{0.10f, 0.10f, 0.10f}, {0.75f, 0.10f, 0.10f}, {0.85f, 0.85f, 0.85f}, {0.10f, 0.10f, 0.10f}},
     0.32f, 28.0f, 0.0f},
    {"Gunmetal", 1, 0.0f, {{0.24f, 0.25f, 0.27f}, {0.24f, 0.25f, 0.27f}, {0.24f, 0.25f, 0.27f}, {0.24f, 0.25f, 0.27f}},
     0.45f, 40.0f, 0.35f},
    {"Desert Tan", 1, 0.0f, {{0.50f, 0.41f, 0.29f}, {0.50f, 0.41f, 0.29f}, {0.50f, 0.41f, 0.29f}, {0.50f, 0.41f, 0.29f}},
     0.15f, 16.0f, 0.0f},
    {"Olive Drab", 1, 0.0f, {{0.30f, 0.32f, 0.21f}, {0.30f, 0.32f, 0.21f}, {0.30f, 0.32f, 0.21f}, {0.30f, 0.32f, 0.21f}},
     0.15f, 16.0f, 0.0f},
    {"Woodland", 2, 9.0f, {{0.30f, 0.33f, 0.20f}, {0.40f, 0.31f, 0.19f}, {0.16f, 0.20f, 0.12f}, {0.06f, 0.06f, 0.05f}},
     0.18f, 18.0f, 0.0f},
    {"Desert Storm", 2, 8.0f, {{0.60f, 0.51f, 0.37f}, {0.46f, 0.36f, 0.24f}, {0.34f, 0.26f, 0.17f}, {0.72f, 0.66f, 0.53f}},
     0.15f, 16.0f, 0.0f},
    {"Urban Digital", 3, 24.0f, {{0.44f, 0.45f, 0.47f}, {0.28f, 0.29f, 0.31f}, {0.62f, 0.63f, 0.64f}, {0.12f, 0.12f, 0.13f}},
     0.18f, 18.0f, 0.0f},
    {"Arctic", 2, 8.0f, {{0.74f, 0.75f, 0.77f}, {0.56f, 0.59f, 0.64f}, {0.40f, 0.43f, 0.49f}, {0.84f, 0.85f, 0.87f}},
     0.16f, 18.0f, 0.0f},
    {"Tiger", 4, 14.0f, {{0.74f, 0.34f, 0.05f}, {0.05f, 0.04f, 0.04f}, {0.36f, 0.15f, 0.03f}, {0.74f, 0.34f, 0.05f}},
     0.30f, 26.0f, 0.0f},
    {"Crimson", 1, 0.0f, {{0.40f, 0.04f, 0.05f}, {0.40f, 0.04f, 0.05f}, {0.40f, 0.04f, 0.05f}, {0.40f, 0.04f, 0.05f}},
     0.40f, 34.0f, 0.0f},
    {"Cobalt", 1, 0.0f, {{0.07f, 0.17f, 0.46f}, {0.07f, 0.17f, 0.46f}, {0.07f, 0.17f, 0.46f}, {0.07f, 0.17f, 0.46f}},
     0.40f, 34.0f, 0.0f},
    {"Gold", 5, 0.0f, {{1.00f, 0.76f, 0.33f}, {1.00f, 0.76f, 0.33f}, {1.00f, 0.76f, 0.33f}, {1.00f, 0.76f, 0.33f}},
     0.90f, 64.0f, 1.0f},
    {"Platinum", 5, 0.0f, {{0.82f, 0.84f, 0.88f}, {0.82f, 0.84f, 0.88f}, {0.82f, 0.84f, 0.88f}, {0.82f, 0.84f, 0.88f}},
     0.90f, 70.0f, 1.0f},
};
inline constexpr int kSkinCount = static_cast<int>(sizeof(kWeaponSkins) / sizeof(kWeaponSkins[0]));

inline int clampSkin(int s) { return s >= 0 && s < kSkinCount ? s : 0; }
// How rough a finish's surface is for the weapon shader (from its gloss; polished metal smoother still).
inline float skinRoughness(const WeaponSkin& k) {
    const float r = 2.2f / std::sqrt(k.gloss > 1.0f ? k.gloss : 1.0f) - 0.08f * k.metal;
    return r < 0.12f ? 0.12f : (r > 0.85f ? 0.85f : r);
}

// The player's own image wraps (made on the Weapons page from any picture): the picture is laid over the gun's
// finish parts like a printed film. A weapon skin value of kWrapSkinBase + i wears wrap i; kWrapEditSkin is the one
// being edited (the turntable preview).
struct WeaponWrap {
    std::string name;    // shown on the Weapons page (from the picture's file name)
    std::string file;    // the picture, copied into the wraps folder next to settings.txt
    float size = 1.0f;   // how many times the picture fits along the gun (1 = once; more = smaller and repeated)
    float rotate = 0.0f; // degrees
    float moveX = 0.0f;  // shift along the gun, in picture widths
    float moveY = 0.0f;  // shift up / down, in picture heights
    float wear = 0.10f;  // 0 factory new .. 1 battle worn (chipped edges show the gun underneath)
    int finish = 1;      // 0 gloss, 1 satin, 2 matte
    float brightness = 0.85f; // 0.20..1.50 wrap light/albedo brightness multiplier (default slightly toned down)
};
inline constexpr int kWrapSkinBase = 64;
inline constexpr int kMaxWraps = 64;
inline constexpr int kWrapEditSkin = 255;
inline constexpr const char* kWrapFinishNames[3] = {"Gloss", "Satin", "Matte"};
inline float wrapRoughness(int finish) { return finish <= 0 ? 0.30f : finish == 1 ? 0.45f : 0.68f; }
inline float wrapClearCoat(int finish) { return finish <= 0 ? 1.0f : finish == 1 ? 0.35f : 0.0f; }
inline bool isWrapSkin(int s) { return (s >= kWrapSkinBase && s < kWrapSkinBase + kMaxWraps) || s == kWrapEditSkin; }
// Index of the finish with this name (settings.txt), or -1.
inline int skinByName(const char* name) {
    for (int i = 0; i < kSkinCount; ++i)
        if (std::strcmp(kWeaponSkins[i].name, name) == 0) return i;
    return -1;
}

} // namespace us
