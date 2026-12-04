#include "weapons.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <sstream>
#include <cmath>

namespace us {

static constexpr WeaponSpec kWeaponSpecs[] = {
    // None
    {WeaponId::None, "None", "NONE", WeaponSlot::Knife, WeaponCategory::Melee, 3, 0, 0,
     false, false, false, false, 1, 0, 0, 1, 0, 0, 1, 0, 0, 0, 6.75f, 6.75f, 0, 0, 0, 0, 0, 0},

    // Knife
    {WeaponId::Knife, "Tactical Knife", "KNIFE", WeaponSlot::Knife, WeaponCategory::Melee, 3, 0, 1500,
     false, false, false, false, 1, 40.0f, 0.85f, 1.0f, 2.05f, 0.0f, 0.40f, 0.0f, 0, 0, 6.75f, 6.75f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.015f},

    // Pistols (crisp rapid semi-auto trigger cadence, distinct caliber kick, fast tactical reload speeds)
    {WeaponId::Glock18, "Glock-18", "GLOCK", WeaponSlot::Secondary, WeaponCategory::Pistol, 3, 200, 300,
     false, false, false, false, 1, 30.0f, 0.47f, 4.0f, 80.0f, 0.14f, 0.090f, 1.22f, 20, 120, 6.48f, 6.48f, 0.0055f, 0.0040f, 0.018f, 0.065f, 0.65f, 0.019f},

    {WeaponId::UspS, "FN 502 Tactical", "FN 502", WeaponSlot::Secondary, WeaponCategory::Pistol, 3, 200, 300, // optics-ready tactical handgun
     false, false, false, false, 1, 36.0f, 0.56f, 4.0f, 90.0f, 0.09f, 0.092f, 1.20f, 15, 45, 6.48f, 6.48f, 0.0028f, 0.0020f, 0.022f, 0.068f, 0.68f, 0.020f},

    {WeaponId::P250, "P250", "P250", WeaponSlot::Secondary, WeaponCategory::Pistol, 3, 300, 300,
     false, false, false, false, 1, 38.0f, 0.64f, 4.0f, 85.0f, 0.12f, 0.095f, 1.25f, 13, 26, 6.48f, 6.48f, 0.0042f, 0.0032f, 0.026f, 0.072f, 0.80f, 0.026f},

    {WeaponId::Deagle, "Desert Eagle", "DEAGLE", WeaponSlot::Secondary, WeaponCategory::Pistol, 3, 700, 300,
     false, false, false, false, 1, 53.0f, 0.932f, 3.9f, 110.0f, 0.08f, 0.155f, 1.38f, 7, 35, 6.21f, 6.21f, 0.0025f, 0.0018f, 0.065f, 0.115f, 1.85f, 0.064f},

    // SMGs & Shotgun
    // The user's Fennec .45 (KRISS Vector-style .45 ACP SMG with suppressor, holographic sight & 40-rd drum).
    {WeaponId::Mac10, "Fennec .45", "FENNEC", WeaponSlot::Primary, WeaponCategory::SMG, 3, 1050, 600,
     true, true, false, false, 1, 29.0f, 0.575f, 3.6f, 65.0f, 0.18f, 0.038f, 1.50f, 40, 120, 6.48f, 6.48f, 0.0100f, 0.0072f, 0.022f, 0.070f, 0.76f, 0.0098f},

    // The user's MP7 (4.6x30mm PDW, flip-up irons, 40-round magazine).
    {WeaponId::Mp9, "MP7", "MP7", WeaponSlot::Primary, WeaponCategory::SMG, 3, 1250, 600,
     true, false, false, false, 1, 26.0f, 0.60f, 3.6f, 65.0f, 0.16f, 0.045f, 1.28f, 40, 120, 6.48f, 6.48f, 0.0085f, 0.0062f, 0.020f, 0.065f, 0.76f, 0.0105f},

    {WeaponId::Nova, "Nova", "NOVA", WeaponSlot::Primary, WeaponCategory::Shotgun, 3, 1050, 900,
     false, false, false, true, 9, 26.0f, 0.50f, 2.2f, 36.0f, 0.35f, 0.58f, 0.28f, 8, 32, 5.94f, 5.94f, 0.0360f, 0.0320f, 0.048f, 0.085f, 1.35f, 0.048f},

    // Rifles & Sniper
    {WeaponId::Galil, "Galil AR", "GALIL", WeaponSlot::Primary, WeaponCategory::Rifle, 1, 1800, 300,
     true, false, false, false, 1, 30.0f, 0.775f, 4.0f, 110.0f, 0.03f, 0.062f, 1.55f, 35, 90, 5.80f, 5.80f, 0.0052f, 0.0038f, 0.068f, 0.145f, 0.92f, 0.015f},

    {WeaponId::Famas, "FAMAS", "FAMAS", WeaponSlot::Primary, WeaponCategory::Rifle, 2, 2050, 300,
     true, false, false, false, 1, 30.0f, 0.70f, 4.0f, 110.0f, 0.035f, 0.056f, 1.55f, 25, 90, 5.94f, 5.94f, 0.0046f, 0.0034f, 0.065f, 0.140f, 0.88f, 0.0135f},

    {WeaponId::Ak47, "AK-47", "AK-47", WeaponSlot::Primary, WeaponCategory::Rifle, 1, 2700, 300,
     true, false, false, false, 1, 36.0f, 0.775f, 4.0f, 130.0f, 0.02f, 0.074f, 1.52f, 30, 90, 5.80f, 5.80f, 0.0032f, 0.0022f, 0.078f, 0.160f, 1.18f, 0.021f},

    {WeaponId::M4A4, "M4", "M4", WeaponSlot::Primary, WeaponCategory::Rifle, 3, 3000, 300, // high-tempo 5.56 carbine
     true, false, false, false, 1, 33.0f, 0.70f, 4.0f, 130.0f, 0.025f, 0.058f, 1.45f, 30, 90, 6.07f, 6.07f, 0.0028f, 0.0019f, 0.072f, 0.150f, 0.92f, 0.0145f},

    // Original Tactical M4 (default primary rifle): suppressed 5.56 carbine with built-in holographic sight & vertical foregrip.
    {WeaponId::M4A1S, "Tactical M4", "TAC M4", WeaponSlot::Primary, WeaponCategory::Rifle, 3, 2900, 300,
     true, true, false, false, 1, 33.0f, 0.70f, 4.0f, 130.0f, 0.03f, 0.060f, 1.42f, 30, 90, 6.07f, 6.07f, 0.0024f, 0.0016f, 0.068f, 0.145f, 0.78f, 0.0115f},

    // The user's sniper rifle (Arctic Warfare-style .338 bolt action with its own scope).
    {WeaponId::Awp, "Sniper Rifle", "SNIPER", WeaponSlot::Primary, WeaponCategory::Sniper, 3, 4750, 100,
     false, false, true, false, 1, 115.0f, 0.975f, 4.0f, 180.0f, 0.01f, 0.65f, 1.05f, 5, 30, 5.40f, 2.70f, 0.0005f, 0.0004f, 0.130f, 0.220f, 1.45f, 0.072f},

    // Grenades
    {WeaponId::HeGrenade, "HE Grenade", "HE", WeaponSlot::Grenade, WeaponCategory::Grenade, 3, 300, 300,
     false, false, false, false, 1, 98.0f, 0.50f, 1.0f, 0, 0, 0.5f, 0, 1, 0, 6.61f, 6.61f, 0, 0, 0, 0, 0, 0},

    {WeaponId::Flashbang, "Flashbang", "FLASH", WeaponSlot::Grenade, WeaponCategory::Grenade, 3, 200, 0,
     false, false, false, false, 1, 0.0f, 0.0f, 1.0f, 0, 0, 0.5f, 0, 2, 0, 6.61f, 6.61f, 0, 0, 0, 0, 0, 0},

    {WeaponId::SmokeGrenade, "Smoke Grenade", "SMOKE", WeaponSlot::Grenade, WeaponCategory::Grenade, 3, 300, 0,
     false, false, false, false, 1, 0.0f, 0.0f, 1.0f, 0, 0, 0.5f, 0, 1, 0, 6.61f, 6.61f, 0, 0, 0, 0, 0, 0},

    // Retired fire-grenade slots (kept for stable enum indices; environmental car/barrel FireZones report as "Fire").
    {WeaponId::Molotov, "Fire", "FIRE", WeaponSlot::Knife, WeaponCategory::Melee, 0, 0, 300,
     false, false, false, false, 1, 40.0f, 1.0f, 1.0f, 0, 0, 0.5f, 0, 0, 0, 6.61f, 6.61f, 0, 0, 0, 0, 0, 0},

    {WeaponId::Incendiary, "Fire", "FIRE", WeaponSlot::Knife, WeaponCategory::Melee, 0, 0, 300,
     false, false, false, false, 1, 40.0f, 1.0f, 1.0f, 0, 0, 0.5f, 0, 0, 0, 6.61f, 6.61f, 0, 0, 0, 0, 0, 0},

    // C4
    {WeaponId::C4, "C4 Explosive", "C4", WeaponSlot::Bomb, WeaponCategory::Bomb, 1, 0, 0,
     false, false, false, false, 1, 0, 0, 1, 0, 0, 0.5f, 0, 1, 0, 6.75f, 6.75f, 0, 0, 0, 0, 0, 0},

    // Custom rifle (both sides)
    {WeaponId::Ar15, "AR-15 Custom", "AR-15", WeaponSlot::Primary, WeaponCategory::Rifle, 3, 3100, 300,
     true, false, false, false, 1, 33.0f, 0.72f, 4.0f, 135.0f, 0.024f, 0.062f, 1.55f, 30, 90, 6.07f, 6.07f, 0.0024f, 0.0017f, 0.068f, 0.145f, 0.88f, 0.013f},

    // Cyrex rifles (both sides): mid-length 5.56 ACOG carbine & semi-auto 7.62 marksman rifle.
    {WeaponId::Sg553, "Custom AR-15", "AR-15", WeaponSlot::Primary, WeaponCategory::Rifle, 3, 3000, 300, // the user's ACOG carbine
     true, false, false, false, 1, 30.0f, 1.0f, 4.0f, 130.0f, 0.02f, 0.061f, 1.48f, 30, 90, 5.67f, 5.67f, 0.0030f, 0.0021f, 0.074f, 0.150f, 1.02f, 0.0155f},

    {WeaponId::Scar20, "SCAR-20", "SCAR-20", WeaponSlot::Primary, WeaponCategory::Sniper, 3, 5000, 300,
     false, false, true, false, 1, 80.0f, 0.825f, 4.0f, 180.0f, 0.02f, 0.17f, 1.08f, 20, 90, 5.80f, 3.24f, 0.0009f, 0.0007f, 0.120f, 0.210f, 1.00f, 0.038f},

    // VP-9K: modern 9x19mm tactical PCC / SMG (35-rd extended windowed mag, VOSS RD-1 dot sight, 3-chamber brake)
    {WeaponId::Cv9k, "VP-9K", "VP-9K", WeaponSlot::Primary, WeaponCategory::SMG, 3, 1500, 600,
     true, false, false, false, 1, 28.0f, 0.64f, 3.8f, 75.0f, 0.12f, 0.046f, 1.30f, 35, 140, 6.42f, 6.42f, 0.0058f, 0.0040f, 0.018f, 0.062f, 0.70f, 0.0092f},

    // Silver Strike Estoc: suppressed precision 5.56 tactical carbine with enclosed optical tube scope & translucent magazine.
    {WeaponId::SilverStrike, "Silver Strike", "S-STRIKE", WeaponSlot::Primary, WeaponCategory::Rifle, 3, 3100, 300,
     true, true, false, false, 1, 35.0f, 0.74f, 4.0f, 135.0f, 0.022f, 0.064f, 1.44f, 30, 90, 6.07f, 6.07f, 0.0020f, 0.0014f, 0.064f, 0.140f, 0.76f, 0.0110f},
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

float getWeaponRecoveryTime(WeaponId id, bool crouched, int shotIndex) {
    const WeaponSpec& spec = getWeaponSpec(id);
    // Two-stage exponential recovery (CS2-style tap-vs-spray curve):
    // Shots 1..2 recover fast for crisp tapping; sustained bursts (shot 5+) ramp smoothly to the slower spray recovery.
    float standTap = 0.34f, standSpray = 0.48f;
    float crouchTap = 0.27f, crouchSpray = 0.38f;
    if (id == WeaponId::Deagle) {
        // High-caliber handcannon: long standing reset, dramatically faster when crouched.
        standTap = 0.78f;  standSpray = 0.86f;
        crouchTap = 0.44f; crouchSpray = 0.50f;
    } else if (spec.category == WeaponCategory::Sniper) {
        standTap = 0.42f;  standSpray = 0.52f;
        crouchTap = 0.31f; crouchSpray = 0.39f;
    } else if (id == WeaponId::Ak47 || id == WeaponId::Galil) {
        standTap = 0.385f; standSpray = 0.56f;
        crouchTap = 0.315f; crouchSpray = 0.44f;
    } else if (spec.category == WeaponCategory::Rifle) {
        standTap = 0.365f; standSpray = 0.48f;
        crouchTap = 0.285f; crouchSpray = 0.37f;
    } else if (spec.category == WeaponCategory::SMG) {
        standTap = 0.24f;  standSpray = 0.32f;
        crouchTap = 0.19f; crouchSpray = 0.26f;
    } else if (spec.category == WeaponCategory::Pistol) {
        standTap = 0.28f;  standSpray = 0.36f;
        crouchTap = 0.22f; crouchSpray = 0.29f;
    } else if (spec.category == WeaponCategory::Shotgun) {
        standTap = 0.40f;  standSpray = 0.48f;
        crouchTap = 0.32f; crouchSpray = 0.39f;
    }
    // Smooth blend between tap recovery (shots <= 2) and sustained spray recovery (shot >= 5).
    const float sprayT = std::clamp((static_cast<float>(shotIndex) - 1.5f) / 3.5f, 0.0f, 1.0f);
    const float tap = crouched ? crouchTap : standTap;
    const float spray = crouched ? crouchSpray : standSpray;
    return tap + (spray - tap) * sprayT;
}

float getWeaponTagging(WeaponId id, bool armored) {
    // Returns 0..1 stopping-power tagging strength (higher = stronger movement slowdown on hit).
    // Rifles & shotguns tag decisively; Kevlar vests meaningfully soften flinch/tagging.
    const WeaponSpec& spec = getWeaponSpec(id);
    float raw = 0.46f;
    if (spec.category == WeaponCategory::Sniper) raw = 0.72f;
    else if (spec.category == WeaponCategory::Shotgun) raw = 0.68f;
    else if (spec.category == WeaponCategory::Rifle) raw = (id == WeaponId::Ak47) ? 0.64f : 0.58f;
    else if (spec.category == WeaponCategory::SMG) raw = 0.52f;
    else if (spec.category == WeaponCategory::Pistol) raw = (id == WeaponId::Deagle) ? 0.60f : 0.40f;
    else if (spec.category == WeaponCategory::Grenade) raw = 0.55f;
    return armored ? (raw * 0.78f) : raw;
}

float getWeaponJumpApexSpread(WeaponId id) {
    const WeaponSpec& spec = getWeaponSpec(id);
    // Tighter airborne spread near peak jump apex (|vel.y| -> 0); shotguns, SMGs, and scoped rifles benefit most.
    if (spec.category == WeaponCategory::Shotgun) return spec.airSpread * 0.34f;
    if (spec.category == WeaponCategory::SMG) return spec.airSpread * 0.32f;
    if (spec.category == WeaponCategory::Pistol) return spec.airSpread * 0.36f;
    if (spec.category == WeaponCategory::Sniper) return spec.airSpread * 0.42f;
    return spec.airSpread * 0.40f;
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

namespace {
std::array<WeaponCalibration, static_cast<size_t>(WeaponId::Count)> gWeaponCals{};
}

const WeaponCalibration& weaponCalibration(WeaponId id) {
    const size_t i = static_cast<size_t>(id);
    if (i >= gWeaponCals.size()) return gWeaponCals[0];
    return gWeaponCals[i];
}

void setWeaponCalibration(WeaponId id, const WeaponCalibration& cal) {
    const size_t i = static_cast<size_t>(id);
    if (i >= gWeaponCals.size()) return;
    WeaponCalibration c = cal;
    c.scale = std::clamp(c.scale, 0.60f, 1.60f);
    auto clampV = [](Vec3 v, float lim) -> Vec3 {
        return {std::clamp(v.x, -lim, lim), std::clamp(v.y, -lim, lim), std::clamp(v.z, -lim, lim)};
    };
    c.gripOff = clampV(c.gripOff, 0.25f);
    c.muzzleOff = clampV(c.muzzleOff, 0.45f);
    c.scopeOff = clampV(c.scopeOff, 0.25f);
    const bool nonDefault = std::fabs(c.scale - 1.0f) > 1e-4f || lengthSq(c.gripOff) > 1e-8f ||
                            lengthSq(c.muzzleOff) > 1e-8f || lengthSq(c.scopeOff) > 1e-8f;
    c.active = nonDefault;
    gWeaponCals[i] = c;
}

void resetWeaponCalibration(WeaponId id) {
    const size_t i = static_cast<size_t>(id);
    if (i < gWeaponCals.size()) gWeaponCals[i] = WeaponCalibration{};
}

std::string weaponCalibrationPath() { return "weapon_calibrations.txt"; }

bool saveWeaponCalibrations(const std::string& path) {
    std::ofstream f(path);
    if (!f) return false;
    f << "# Vectorpoint weapon 3D calibration overrides (id scale gx gy gz mx my mz sx sy sz)\n";
    for (size_t i = 1; i < gWeaponCals.size(); ++i) {
        const WeaponCalibration& c = gWeaponCals[i];
        if (!c.active) continue;
        f << i << ' ' << c.scale << ' '
          << c.gripOff.x << ' ' << c.gripOff.y << ' ' << c.gripOff.z << ' '
          << c.muzzleOff.x << ' ' << c.muzzleOff.y << ' ' << c.muzzleOff.z << ' '
          << c.scopeOff.x << ' ' << c.scopeOff.y << ' ' << c.scopeOff.z << '\n';
    }
    return f.good();
}

bool loadWeaponCalibrations(const std::string& path) {
    std::ifstream f(path);
    if (!f) return false;
    for (auto& c : gWeaponCals) c = WeaponCalibration{};
    std::string line;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream ss(line);
        size_t id = 0;
        WeaponCalibration c{};
        if (ss >> id >> c.scale >> c.gripOff.x >> c.gripOff.y >> c.gripOff.z >>
            c.muzzleOff.x >> c.muzzleOff.y >> c.muzzleOff.z >>
            c.scopeOff.x >> c.scopeOff.y >> c.scopeOff.z) {
            if (id < gWeaponCals.size()) setWeaponCalibration(static_cast<WeaponId>(id), c);
        }
    }
    return true;
}

} // namespace us
