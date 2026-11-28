#include "weapons.h"
#include <algorithm>
#include <cmath>

namespace us {

static constexpr WeaponSpec kWeaponSpecs[] = {
    // None
    {WeaponId::None, "None", "NONE", WeaponSlot::Knife, WeaponCategory::Melee, 3, 0, 0,
     false, false, false, false, 1, 0, 0, 1, 0, 0, 1, 0, 0, 0, 6.75f, 6.75f, 0, 0, 0, 0, 0, 0},

    // Knife
    {WeaponId::Knife, "Tactical Knife", "KNIFE", WeaponSlot::Knife, WeaponCategory::Melee, 3, 0, 1500,
     false, false, false, false, 1, 40.0f, 0.85f, 1.0f, 2.05f, 0.0f, 0.40f, 0.0f, 0, 0, 6.75f, 6.75f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.015f},

    // Pistols
    {WeaponId::Glock18, "Glock-18", "GLOCK", WeaponSlot::Secondary, WeaponCategory::Pistol, 3, 200, 300,
     false, false, false, false, 1, 30.0f, 0.47f, 4.0f, 80.0f, 0.14f, 0.15f, 2.2f, 20, 120, 6.48f, 6.48f, 0.0055f, 0.0040f, 0.018f, 0.065f, 0.65f, 0.018f},

    {WeaponId::UspS, "FN 502 Tactical", "FN 502", WeaponSlot::Secondary, WeaponCategory::Pistol, 3, 200, 300, // optics-ready tactical handgun
     false, false, false, false, 1, 36.0f, 0.56f, 4.0f, 90.0f, 0.09f, 0.155f, 2.0f, 15, 45, 6.48f, 6.48f, 0.0028f, 0.0020f, 0.022f, 0.068f, 0.68f, 0.018f},

    {WeaponId::P250, "P250", "P250", WeaponSlot::Secondary, WeaponCategory::Pistol, 3, 300, 300,
     false, false, false, false, 1, 38.0f, 0.64f, 4.0f, 85.0f, 0.12f, 0.15f, 2.2f, 13, 26, 6.48f, 6.48f, 0.0042f, 0.0032f, 0.026f, 0.072f, 0.80f, 0.024f},

    {WeaponId::Deagle, "Desert Eagle", "DEAGLE", WeaponSlot::Secondary, WeaponCategory::Pistol, 3, 700, 300,
     false, false, false, false, 1, 53.0f, 0.932f, 3.9f, 110.0f, 0.08f, 0.225f, 2.2f, 7, 35, 6.21f, 6.21f, 0.0025f, 0.0018f, 0.065f, 0.115f, 1.85f, 0.055f},

    // SMGs & Shotgun
    // The user's Fennec .45 (a Vector-style SMG with a suppressor, holographic sight and a 40-round drum): very fast.
    {WeaponId::Mac10, "Fennec .45", "FENNEC", WeaponSlot::Primary, WeaponCategory::SMG, 3, 1050, 600,
     true, true, false, false, 1, 29.0f, 0.575f, 3.6f, 65.0f, 0.18f, 0.055f, 2.6f, 40, 120, 6.48f, 6.48f, 0.0100f, 0.0072f, 0.022f, 0.070f, 0.80f, 0.010f},

    // The user's MP7 (4.6 mm PDW, flip-up irons, 40-round magazine).
    {WeaponId::Mp9, "MP7", "MP7", WeaponSlot::Primary, WeaponCategory::SMG, 3, 1250, 600,
     true, false, false, false, 1, 26.0f, 0.60f, 3.6f, 65.0f, 0.16f, 0.063f, 2.1f, 40, 120, 6.48f, 6.48f, 0.0085f, 0.0062f, 0.020f, 0.065f, 0.78f, 0.010f},

    {WeaponId::Nova, "Nova", "NOVA", WeaponSlot::Primary, WeaponCategory::Shotgun, 3, 1050, 900,
     false, false, false, true, 9, 26.0f, 0.50f, 2.2f, 36.0f, 0.35f, 0.88f, 0.45f, 8, 32, 5.94f, 5.94f, 0.0360f, 0.0320f, 0.048f, 0.085f, 1.35f, 0.045f},

    // Rifles & Sniper
    {WeaponId::Galil, "Galil AR", "GALIL", WeaponSlot::Primary, WeaponCategory::Rifle, 1, 1800, 300,
     true, false, false, false, 1, 30.0f, 0.775f, 4.0f, 110.0f, 0.03f, 0.090f, 3.0f, 35, 90, 5.80f, 5.80f, 0.0052f, 0.0038f, 0.068f, 0.145f, 0.92f, 0.014f},

    {WeaponId::Famas, "FAMAS", "FAMAS", WeaponSlot::Primary, WeaponCategory::Rifle, 2, 2050, 300,
     true, false, false, false, 1, 30.0f, 0.70f, 4.0f, 110.0f, 0.035f, 0.090f, 3.3f, 25, 90, 5.94f, 5.94f, 0.0046f, 0.0034f, 0.065f, 0.140f, 0.88f, 0.013f},

    {WeaponId::Ak47, "AK-47", "AK-47", WeaponSlot::Primary, WeaponCategory::Rifle, 1, 2700, 300,
     true, false, false, false, 1, 36.0f, 0.775f, 4.0f, 130.0f, 0.02f, 0.100f, 2.45f, 30, 90, 5.80f, 5.80f, 0.0032f, 0.0022f, 0.078f, 0.160f, 1.15f, 0.017f},

    {WeaponId::M4A4, "M4", "M4", WeaponSlot::Primary, WeaponCategory::Rifle, 3, 3000, 300, // the user's M4 (tools/wpnbuild.cpp)
     true, false, false, false, 1, 33.0f, 0.70f, 4.0f, 130.0f, 0.025f, 0.090f, 3.05f, 30, 90, 6.07f, 6.07f, 0.0028f, 0.0019f, 0.072f, 0.150f, 0.95f, 0.014f},

    // The user's Tactical M4 (suppressor, holographic sight, vertical grip, laser).
    {WeaponId::M4A1S, "Tactical M4", "TAC M4", WeaponSlot::Primary, WeaponCategory::Rifle, 3, 2900, 300,
     true, true, false, false, 1, 33.0f, 0.70f, 4.0f, 130.0f, 0.03f, 0.090f, 3.05f, 30, 90, 6.07f, 6.07f, 0.0024f, 0.0016f, 0.068f, 0.145f, 0.80f, 0.012f},

    // The user's sniper rifle (an Arctic Warfare-style bolt action with its own scope).
    {WeaponId::Awp, "Sniper Rifle", "SNIPER", WeaponSlot::Primary, WeaponCategory::Sniper, 3, 4750, 100,
     false, false, true, false, 1, 115.0f, 0.975f, 4.0f, 180.0f, 0.01f, 0.90f, 1.45f, 5, 30, 5.40f, 2.70f, 0.0005f, 0.0004f, 0.130f, 0.220f, 1.40f, 0.065f},

    // Grenades
    {WeaponId::HeGrenade, "HE Grenade", "HE", WeaponSlot::Grenade, WeaponCategory::Grenade, 3, 300, 300,
     false, false, false, false, 1, 98.0f, 0.50f, 1.0f, 0, 0, 0.5f, 0, 1, 0, 6.61f, 6.61f, 0, 0, 0, 0, 0, 0},

    {WeaponId::Flashbang, "Flashbang", "FLASH", WeaponSlot::Grenade, WeaponCategory::Grenade, 3, 200, 0,
     false, false, false, false, 1, 0.0f, 0.0f, 1.0f, 0, 0, 0.5f, 0, 2, 0, 6.61f, 6.61f, 0, 0, 0, 0, 0, 0},

    {WeaponId::SmokeGrenade, "Smoke Grenade", "SMOKE", WeaponSlot::Grenade, WeaponCategory::Grenade, 3, 300, 0,
     false, false, false, false, 1, 0.0f, 0.0f, 1.0f, 0, 0, 0.5f, 0, 1, 0, 6.61f, 6.61f, 0, 0, 0, 0, 0, 0},

    {WeaponId::Molotov, "Molotov", "MOLO", WeaponSlot::Grenade, WeaponCategory::Grenade, 1, 400, 300,
     false, false, false, false, 1, 40.0f, 1.0f, 1.0f, 0, 0, 0.5f, 0, 1, 0, 6.61f, 6.61f, 0, 0, 0, 0, 0, 0},

    {WeaponId::Incendiary, "Incendiary", "INCEND", WeaponSlot::Grenade, WeaponCategory::Grenade, 2, 500, 300,
     false, false, false, false, 1, 40.0f, 1.0f, 1.0f, 0, 0, 0.5f, 0, 1, 0, 6.61f, 6.61f, 0, 0, 0, 0, 0, 0},

    // C4
    {WeaponId::C4, "C4 Explosive", "C4", WeaponSlot::Bomb, WeaponCategory::Bomb, 1, 0, 0,
     false, false, false, false, 1, 0, 0, 1, 0, 0, 0.5f, 0, 1, 0, 6.75f, 6.75f, 0, 0, 0, 0, 0, 0},

    // Custom rifle (both sides)
    {WeaponId::Ar15, "AR-15 Custom", "AR-15", WeaponSlot::Primary, WeaponCategory::Rifle, 3, 3100, 300,
     true, false, false, false, 1, 33.0f, 0.72f, 4.0f, 135.0f, 0.024f, 0.088f, 2.95f, 30, 90, 6.07f, 6.07f, 0.0024f, 0.0017f, 0.068f, 0.145f, 0.88f, 0.013f},

    // Cyrex rifles (both sides): a scoped 5.56 assault rifle that goes straight through armour, and a semi-automatic
    // 7.62 sniper rifle (two zoom levels, stays scoped between shots).
    {WeaponId::Sg553, "Custom AR-15", "AR-15", WeaponSlot::Primary, WeaponCategory::Rifle, 3, 3000, 300, // the user's ACOG carbine
     true, false, false, false, 1, 30.0f, 1.0f, 4.0f, 130.0f, 0.02f, 0.0896f, 2.8f, 30, 90, 5.67f, 5.67f, 0.0030f, 0.0021f, 0.074f, 0.150f, 1.05f, 0.016f},

    {WeaponId::Scar20, "SCAR-20", "SCAR-20", WeaponSlot::Primary, WeaponCategory::Sniper, 3, 5000, 300,
     false, false, true, false, 1, 80.0f, 0.825f, 4.0f, 180.0f, 0.02f, 0.25f, 1.50f, 20, 90, 5.80f, 3.24f, 0.0009f, 0.0007f, 0.120f, 0.210f, 1.00f, 0.035f},
};

const WeaponSpec& getWeaponSpec(WeaponId id) {
    auto idx = static_cast<size_t>(id);
    if (idx >= static_cast<size_t>(WeaponId::Count)) idx = 0;
    return kWeaponSpecs[idx];
}

bool weaponAllowedForTeam(WeaponId id, Team team) {
    uint8_t mask = (team == Team::T) ? 1 : 2;
    return (getWeaponSpec(id).teamMask & mask) != 0;
}

bool isGrenadeWeapon(WeaponId id) {
    return getWeaponSpec(id).category == WeaponCategory::Grenade;
}

float getWeaponRecoveryTime(WeaponId id, bool crouched) {
    const WeaponSpec& spec = getWeaponSpec(id);
    float base = 0.34f;
    if (id == WeaponId::Deagle) base = 0.52f;
    else if (spec.category == WeaponCategory::Sniper) base = 0.46f;
    else if (spec.category == WeaponCategory::Rifle) base = (id == WeaponId::Ak47) ? 0.38f : 0.31f;
    else if (spec.category == WeaponCategory::SMG) base = 0.24f;
    else if (spec.category == WeaponCategory::Pistol) base = 0.26f;
    else if (spec.category == WeaponCategory::Shotgun) base = 0.40f;
    return crouched ? (base * 0.72f) : base;
}

RecoilOffset getWeaponRecoilStep(WeaponId id, int shotIndex) {
    const WeaponSpec& spec = getWeaponSpec(id);
    if (spec.recoilScale <= 0.0f) return {0.0f, 0.0f};
    if (spec.category == WeaponCategory::Pistol || spec.category == WeaponCategory::Sniper || spec.category == WeaponCategory::Shotgun) {
        float dir = (shotIndex % 2 == 0) ? 0.0022f : -0.0022f;
        float up = (id == WeaponId::Deagle) ? 0.017f : 0.013f;
        return {up * spec.recoilScale, dir * spec.recoilScale};
    }

    // Distinct, learnable 30-shot deterministic spray tables per rifle/SMG family.
    // Values are per-shot incremental (pitchUp, yawRight) offsets in radians before recoilScale.
    static constexpr RecoilOffset kAkPattern[30] = {
        {0.0045f, 0.0000f}, {0.0115f, -0.0008f}, {0.0125f, 0.0010f}, {0.0120f, -0.0014f}, {0.0110f, 0.0018f},
        {0.0095f, -0.0038f}, {0.0082f, -0.0052f}, {0.0065f, -0.0058f}, {0.0048f, -0.0040f}, {0.0032f, 0.0035f},
        {0.0026f, 0.0072f}, {0.0022f, 0.0085f}, {0.0020f, 0.0082f}, {0.0018f, 0.0070f}, {0.0022f, 0.0045f},
        {0.0024f, -0.0035f}, {0.0026f, -0.0078f}, {0.0025f, -0.0092f}, {0.0022f, -0.0090f}, {0.0020f, -0.0082f},
        {0.0018f, -0.0065f}, {0.0020f, -0.0042f}, {0.0022f, 0.0025f}, {0.0024f, 0.0064f}, {0.0022f, 0.0074f},
        {0.0020f, 0.0068f}, {0.0018f, 0.0052f}, {0.0016f, -0.0028f}, {0.0018f, -0.0048f}, {0.0018f, -0.0040f}
    };
    static constexpr RecoilOffset kM4Pattern[30] = {
        {0.0036f, 0.0000f}, {0.0092f, 0.0005f}, {0.0100f, -0.0006f}, {0.0102f, 0.0010f}, {0.0096f, 0.0018f},
        {0.0085f, 0.0028f}, {0.0072f, 0.0040f}, {0.0054f, 0.0046f}, {0.0038f, 0.0032f}, {0.0028f, -0.0030f},
        {0.0024f, -0.0062f}, {0.0022f, -0.0072f}, {0.0020f, -0.0070f}, {0.0018f, -0.0058f}, {0.0020f, -0.0032f},
        {0.0022f, 0.0032f}, {0.0024f, 0.0065f}, {0.0022f, 0.0074f}, {0.0020f, 0.0070f}, {0.0018f, 0.0056f},
        {0.0018f, 0.0036f}, {0.0020f, -0.0024f}, {0.0020f, -0.0052f}, {0.0018f, -0.0060f}, {0.0018f, -0.0052f},
        {0.0016f, -0.0034f}, {0.0016f, 0.0024f}, {0.0016f, 0.0042f}, {0.0015f, 0.0038f}, {0.0015f, 0.0026f}
    };
    static constexpr RecoilOffset kSgPattern[30] = {
        {0.0040f, 0.0008f}, {0.0098f, 0.0026f}, {0.0104f, 0.0034f}, {0.0102f, 0.0038f}, {0.0096f, 0.0042f},
        {0.0088f, 0.0046f}, {0.0076f, 0.0048f}, {0.0064f, 0.0046f}, {0.0052f, 0.0040f}, {0.0042f, 0.0028f},
        {0.0032f, -0.0028f}, {0.0026f, -0.0068f}, {0.0024f, -0.0082f}, {0.0022f, -0.0080f}, {0.0020f, -0.0072f},
        {0.0020f, -0.0054f}, {0.0022f, -0.0030f}, {0.0022f, 0.0038f}, {0.0022f, 0.0068f}, {0.0020f, 0.0076f},
        {0.0018f, 0.0068f}, {0.0018f, 0.0050f}, {0.0018f, 0.0024f}, {0.0018f, -0.0034f}, {0.0018f, -0.0058f},
        {0.0016f, -0.0062f}, {0.0016f, -0.0048f}, {0.0016f, 0.0026f}, {0.0015f, 0.0044f}, {0.0015f, 0.0036f}
    };
    static constexpr RecoilOffset kSmgPattern[30] = {
        {0.0030f, 0.0000f}, {0.0068f, -0.0010f}, {0.0074f, 0.0012f}, {0.0070f, -0.0016f}, {0.0062f, 0.0022f},
        {0.0054f, 0.0032f}, {0.0045f, 0.0038f}, {0.0036f, 0.0028f}, {0.0028f, -0.0026f}, {0.0024f, -0.0046f},
        {0.0020f, -0.0052f}, {0.0018f, -0.0044f}, {0.0018f, -0.0026f}, {0.0018f, 0.0028f}, {0.0020f, 0.0048f},
        {0.0018f, 0.0050f}, {0.0016f, 0.0040f}, {0.0016f, -0.0022f}, {0.0016f, -0.0044f}, {0.0016f, -0.0046f},
        {0.0015f, -0.0032f}, {0.0015f, 0.0026f}, {0.0015f, 0.0044f}, {0.0015f, 0.0042f}, {0.0014f, 0.0028f},
        {0.0014f, -0.0024f}, {0.0014f, -0.0040f}, {0.0014f, -0.0036f}, {0.0014f, 0.0024f}, {0.0014f, 0.0032f}
    };

    const int i = std::clamp(shotIndex, 0, 29);
    RecoilOffset o{};
    if (id == WeaponId::Ak47 || id == WeaponId::Galil) o = kAkPattern[i];
    else if (id == WeaponId::Sg553) o = kSgPattern[i];
    else if (spec.category == WeaponCategory::SMG) o = kSmgPattern[i];
    else o = kM4Pattern[i];
    return {o.pitch * spec.recoilScale, o.yaw * spec.recoilScale};
}

} // namespace us
