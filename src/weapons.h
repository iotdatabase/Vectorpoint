#pragma once
#include "vecmath.h"
#include <cstdint>
#include <string>
#include <string_view>

namespace us {

enum class Team : uint8_t {
    T = 0, // Strikers / Terrorists
    CT = 1 // Wardens / Counter-Terrorists
};

// The Vectorpoint vs Humanoids mode names the sides after its teams (T plays Vectorpoint, CT the Humanoids);
// createStrikeMatch / createMatch set this.
inline bool gStrikeTeamNames = false;

// Everywhere else the teams are Team A (began on T) and Team B. The bomb's sides swap partway through a match and the
// names stay with the players (syncTeamNames keeps this current).
inline bool gTeamsSwapped = false;

inline bool isTeamA(Team t) { return (t == Team::T) != gTeamsSwapped; }

inline const char* teamName(Team t) {
    if (gStrikeTeamNames) return t == Team::T ? "Vectorpoint" : "Humanoids";
    return isTeamA(t) ? "Team A" : "Team B";
}

inline const char* teamShort(Team t) {
    if (gStrikeTeamNames) return t == Team::T ? "US" : "HU";
    return isTeamA(t) ? "A" : "B";
}

// "Team A Wins", "Humanoids Win"
inline const char* teamWinsWord() { return gStrikeTeamNames ? "Win" : "Wins"; }

enum class WeaponId : uint8_t {
    None = 0,
    Knife,
    Glock18,
    UspS,
    P250,
    Deagle,
    Mac10,
    Mp9,
    Nova,
    Galil,
    Famas,
    Ak47,
    M4A4,
    M4A1S,
    Awp,
    HeGrenade,
    Flashbang,
    SmokeGrenade,
    Molotov,
    Incendiary,
    C4,
    Ar15, // custom AR-15 with a green-dot sight (its own model, built once in Blender)
    Sg553,  // the custom AR-15 with an ACOG (the user's model, tools/wpnbuild.cpp)
    Scar20, // semi-automatic sniper rifle (not in play)
    Cv9k,   // Calder Voss CV9-K 9x19mm tactical PCC / SMG (Blender 5.2, VOSS RD-1 dot sight)
    SilverStrike, // Silver Strike Estoc suppressed tactical rifle with built-in enclosed optic scope
    Count
};

enum class WeaponSlot : uint8_t {
    Primary = 0,
    Secondary = 1,
    Knife = 2,
    Grenade = 3,
    Bomb = 4
};

enum class WeaponCategory : uint8_t {
    Melee,
    Pistol,
    SMG,
    Shotgun,
    Rifle,
    Sniper,
    Grenade,
    Bomb
};

struct RecoilOffset {
    float pitch; // radians upward kick
    float yaw;   // radians horizontal kick (+ right, - left)
};

struct WeaponSpec {
    WeaponId id;
    const char* name;
    const char* shortName;
    WeaponSlot slot;
    WeaponCategory category;
    uint8_t teamMask; // 1 = T, 2 = CT, 3 = Both
    int price;
    int killReward;
    bool automatic;
    bool silenced;
    bool hasScope;
    bool shellReload;
    int pellets;
    float damage;
    float armorRatio; // fraction of damage that penetrates Kevlar/Helmet
    float headshotMul;
    float range;
    float falloffPer10m; // multiplier decay per 10m (e.g. 0.02 = 2%)
    float cycleTime;
    float reloadTime;
    int magSize;
    int reserveMax;
    float runSpeed;
    float scopedSpeed;
    float standSpread;
    float crouchSpread;
    float moveSpread;
    float airSpread;
    float recoilScale;
    float viewKick;
};

// Modular 3D Gunsmith attachments per weapon (persisted in settings.txt, synced onto Player).
struct WeaponAttachments {
    uint8_t muzzle = 0;      // 0 Stock, 1 Compensator, 2 Flash Hider, 3 Suppressor
    uint8_t underbarrel = 0; // 0 Stock, 1 Vertical Grip, 2 Angled Grip, 3 Tac Laser/Light, 4 Grip + Light/Laser
    uint8_t magazine = 0;    // 0 Standard, 1 Fast Mag, 2 Extended Mag
    uint8_t optic = 0;       // 0 Iron Sights, 1 Micro RMR, 2 Holo EXPS3, 3 2.5x Mag, 4 Mini T-2, 5 ACRO P-2, 6 Compact SRO, 7 VOSS RD-1

    bool isStock() const { return muzzle == 0 && underbarrel == 0 && magazine == 0 && optic == 0; }
    bool operator==(const WeaponAttachments& o) const {
        return muzzle == o.muzzle && underbarrel == o.underbarrel && magazine == o.magazine && optic == o.optic;
    }
};

inline constexpr int kUnderAttachCount = 5;
inline constexpr int kOpticAttachCount = 8;
inline constexpr const char* kMuzzleAttachNames[4] = {"STOCK", "COMPENSATOR", "FLASH HIDER", "SUPPRESSOR"};
inline constexpr const char* kMuzzleAttachDesc[4]  = {"Factory barrel", "-14% Recoil", "No Flash · -6% Recoil", "Stealth · -10% Recoil"};
inline constexpr const char* kUnderAttachNames[kUnderAttachCount] = {"NONE", "VERTICAL GRIP", "ANGLED GRIP", "TAC PEQ-15", "GRIP + TAC"};
inline constexpr const char* kUnderAttachNamesCv9k[kUnderAttachCount] = {"NONE", "CV9K GRIP", "ANGLED GRIP", "LUMO-1000", "GRIP + LUMO"};
inline constexpr const char* kUnderAttachDesc[kUnderAttachCount]  = {
    "Stock handguard", "-12% Recoil · +8% Acc", "+25% ADS · -5% Recoil", "-15% Hip Spread", "-12% Recoil · -12% Hip"
};
inline constexpr const char* kMagAttachNames[3]    = {"STANDARD", "FAST MAG", "EXTENDED MAG"};
inline constexpr const char* kMagAttachDesc[3]     = {"Factory capacity", "-22% Reload Time", "+30% Mag Capacity"};
inline constexpr const char* kOpticAttachNames[kOpticAttachCount] = {
    "IRON SIGHTS", "MICRO RMR", "HOLO EXPS3", "2.5x MAG", "MINI T-2", "ACRO P-2", "COMPACT SRO", "VOSS RD-1"
};
inline constexpr const char* kOpticAttachDesc[kOpticAttachCount] = {
    "Flip-up backup irons",
    "+8% ADS · Sapphire AR",
    "+6% Acc · Aqua AR",
    "+15% Range · Deep AR",
    "+6% Acc · Emerald AR",
    "+7% ADS · Slate AR",
    "+10% ADS · Wide Sky AR",
    "+7% Acc · Ruby AR"
};

inline float attachmentRecoilMul(const WeaponAttachments& a) {
    float m = 1.0f;
    if (a.muzzle == 1) m *= 0.86f;
    else if (a.muzzle == 2) m *= 0.94f;
    else if (a.muzzle == 3) m *= 0.90f;
    if (a.underbarrel == 1 || a.underbarrel == 4) m *= 0.88f;
    else if (a.underbarrel == 2) m *= 0.95f;
    return m;
}

inline float attachmentReloadMul(const WeaponAttachments& a) {
    if (a.magazine == 1) return 0.78f;
    if (a.magazine == 2) return 1.08f;
    return 1.0f;
}

inline int attachmentMagSize(const WeaponSpec& spec, const WeaponAttachments& a) {
    if (spec.magSize <= 0) return 0;
    if (a.magazine == 2 && !spec.shellReload) {
        int boosted = static_cast<int>(spec.magSize * 1.30f + 0.5f);
        return boosted > spec.magSize + 2 ? boosted : (spec.magSize + 3);
    }
    return spec.magSize;
}

inline float attachmentSpreadMul(const WeaponAttachments& a, bool ads) {
    float m = 1.0f;
    if (a.underbarrel == 1 || a.underbarrel == 4) m *= 0.92f;
    if (a.underbarrel == 3 && !ads) m *= 0.85f;
    else if (a.underbarrel == 4 && !ads) m *= 0.88f;
    if (a.optic == 2 || a.optic == 4) m *= 0.94f;
    else if (a.optic == 7) m *= 0.93f;
    else if (a.optic == 5) m *= 0.96f;
    return m;
}

inline float attachmentAdsSpeedMul(const WeaponAttachments& a) {
    float m = 1.0f;
    if (a.underbarrel == 2) m *= 1.25f;
    if (a.optic == 1) m *= 1.08f;
    else if (a.optic == 4) m *= 1.04f;
    else if (a.optic == 5) m *= 1.07f;
    else if (a.optic == 6) m *= 1.10f;
    else if (a.optic == 7) m *= 1.05f;
    if (a.magazine == 2) m *= 0.94f;
    return m;
}

inline float attachmentRangeMul(const WeaponAttachments& a) {
    return a.optic == 3 ? 1.15f : 1.0f;
}

inline bool attachmentHidesFlash(const WeaponAttachments& a) {
    return a.muzzle == 2 || a.muzzle == 3;
}

struct MatchConfig {
    static constexpr int kStartMoney = 800;
    static constexpr int kMaxMoney = 16000;
    static constexpr int kKevlarPrice = 650;
    static constexpr int kHelmetFullPrice = 1000;
    static constexpr int kHelmetUpgradePrice = 350;
    static constexpr int kDefuseKitPrice = 400;

    static constexpr int kWinElimination = 3250;
    static constexpr int kWinTime = 3250;
    static constexpr int kWinBomb = 3500;
    static constexpr int kWinDefuse = 3500;
    static constexpr int kPlantBonusOnLoss = 800;
    static constexpr int kPlantPlayerBonus = 300;
    static constexpr int kDefusePlayerBonus = 300;
    static constexpr int kLossBase = 1400;
    static constexpr int kLossStep = 500;
    static constexpr int kMaxLossLevel = 4; // 1400..3400

    static constexpr float kFreezeTime = 10.0f;
    static constexpr float kBuyTime = 20.0f;
    static constexpr float kBuyZoneRadius = 10.0f;
    static constexpr float kRoundTime = 115.0f;
    static constexpr float kPostTime = 4.5f;
    static constexpr float kPlantTime = 3.2f;
    static constexpr float kFuseTime = 40.0f;
    static constexpr float kDefuseTime = 10.0f;
    static constexpr float kDefuseKitTime = 5.0f;

    static constexpr float kGravity = 21.5f;
    static constexpr float kJumpSpeed = 7.1f;
    static constexpr float kFriction = 5.2f;
    static constexpr float kStopSpeed = 2.1f;
    static constexpr float kGroundAccel = 5.5f;
    static constexpr float kAirAccel = 12.0f;
    static constexpr float kAirWishCap = 0.78f; // air strafing: wish speed clamp in the air
    static constexpr float kDuckTime = 0.2f;
    static constexpr float kProneTime = 0.35f;
    static constexpr float kAirDuckLift = 0.27f;
    static constexpr float kStaminaMax = 80.0f;
    static constexpr float kStaminaJumpCost = 22.0f;
    static constexpr float kStaminaRecovery = 60.0f;
    static constexpr float kPlayerRadius = 0.38f;
    static constexpr float kStandHeight = 1.78f;
    static constexpr float kCrouchHeight = 1.24f;
    static constexpr float kProneHeight = 0.56f;
    static constexpr float kStandEye = 1.62f;
    static constexpr float kCrouchEye = 1.12f;
    static constexpr float kProneEye = 0.42f;
    static constexpr float kHeadRadius = 0.16f;
    static constexpr float kStepHeight = 0.52f;
    static constexpr float kUseRadius = 2.35f;
    static constexpr float kPickupRadius = 1.35f;
    static constexpr float kBombDamage = 420.0f;
    static constexpr float kBombRadius = 22.0f;
};

const WeaponSpec& getWeaponSpec(WeaponId id);
bool weaponAllowedForTeam(WeaponId id, Team team);
RecoilOffset getWeaponRecoilStep(WeaponId id, int shotIndex);
float getWeaponRecoveryTime(WeaponId id, bool crouched, int shotIndex = 0);
float getWeaponTagging(WeaponId id, bool armored);
float getWeaponJumpApexSpread(WeaponId id);
bool isGrenadeWeapon(WeaponId id);

// The guns in play: the ones the user added (models/weapons/urban_strike_weapons, built by tools/wpnbuild.cpp) - the M4
// (M4A4 id, iron sights), the custom AR-15 (Sg553 id, aims through its ACOG), the Tactical M4 (M4A1S id, holographic
// sight, suppressed), the MP7 (Mp9 id, iron sights), the Fennec .45 (Mac10 id, holographic sight, suppressed) and the
// sniper rifle (Awp id: bolt action, its own scope, two zoom levels) - and the pistol slot (its built-in stand-in model
// until a custom pistol is added). The other weapon ids are kept for old saves and tests but are not handed out.
inline constexpr WeaponId kArsenalGuns[] = {WeaponId::UspS, WeaponId::Glock18, WeaponId::P250, WeaponId::Deagle,
                                            WeaponId::M4A1S, WeaponId::M4A4,   WeaponId::Sg553, WeaponId::SilverStrike,
                                            WeaponId::Mp9,   WeaponId::Mac10,  WeaponId::Cv9k,  WeaponId::Awp};
inline bool inArsenal(WeaponId id) {
    for (WeaponId w : kArsenalGuns)
        if (w == id) return true;
    return false;
}

// Assault rifles, SMGs and pistols aim down their sights: right mouse toggles aiming through them.
inline bool hasRedDot(const WeaponSpec& s) {
    return s.category == WeaponCategory::Rifle || s.category == WeaponCategory::SMG || s.category == WeaponCategory::Pistol;
}
// Guns that aim through their own sights instead of a scope: irons (the M4, the MP7, pistols with green/red dot) and
// holographic or dot sights on the model (the Tactical M4, the Fennec, the old green-dot AR-15). The custom AR-15 aims through its own ACOG.
inline bool ownSights(WeaponId id) {
    return id == WeaponId::M4A4 || id == WeaponId::M4A1S || id == WeaponId::Ar15 || id == WeaponId::SilverStrike ||
           id == WeaponId::Mp9 || id == WeaponId::Mac10 || id == WeaponId::Cv9k || id == WeaponId::UspS ||
           id == WeaponId::Glock18 || id == WeaponId::P250 || id == WeaponId::Deagle;
}
// A bolt-action sniper: works the bolt after every shot and drops out of the scope (the AWP; the SCAR-20 is semi-auto).
inline bool boltAction(const WeaponSpec& s) { return s.category == WeaponCategory::Sniper && s.cycleTime > 0.5f; }
// Scope zoom levels (horizontal 4:3 degrees, hip is 90): enhanced ~2x magnification for sniper optics.
inline float scopeFovDeg(WeaponId id, int level) { return level <= 1 ? 23.0f : (id == WeaponId::Scar20 ? 9.0f : 6.5f); }
constexpr float kIronSightFovDeg = 53.13f;  // 2.0x optical zoom when aiming down iron sights: tan(26.565 deg) = tan(45) / 2
// Right mouse aims this weapon (AWP scope or a rifle's red dot).
inline bool canAimDownSights(const WeaponSpec& s) { return s.hasScope || hasRedDot(s); }
// Red-dot / holo / magnified sight aiming: crisp 2x+ zoom, tighter spread, slower walk.
constexpr float kAcogFovDeg = 28.07f;       // 4x (a TA31 ACOG built into the gun): tan(14.04 deg) = tan(45 deg) / 4
constexpr float kMag3xFovDeg = 33.40f;      // ~3.3x optical zoom for the Gunsmith 3x Magnifier
constexpr float kRedDotFovDeg = 46.40f;     // ~2.33x optical zoom through holo / red-dot / small optic sights (~2x vs old 78 deg)
constexpr float kRedDotSpreadMul = 0.65f;
constexpr float kRedDotSpeedMul = 0.78f;
// Movement: the player walks by default and sprints while Shift is held (forward or diagonally forward, not while aiming,
// crouching, prone or firing). Speeds are shares of the held weapon's runSpeed (the M4A1-S: walk 2.5 m/s, strafe 7.3 m/s, sprint 8.8 m/s).
constexpr float kWalkSpeedMul = 0.42f;
constexpr float kStrafeSpeedMul = 1.20f; // side-to-side (A/D) movement speed share of runSpeed
constexpr float kSprintSpeedMul = 1.45f;
constexpr float kAimWalkMul = 0.70f;     // aiming down sights or scoped (forward/back): a share of the walk
constexpr float kAimStrafeMul = 2.65f;   // aiming down sights or scoped (side-to-side strafe): very fast lateral peek
// Centred hold (the default gun position): the hip-fire crosshair sits this far under the middle of the screen, just
// over the gun, and hip shots go along it; aiming down sights brings the aim point back to the middle.
constexpr float kHipAimDropDeg = 3.0f;

// Changing weapons (mouse wheel, number keys, Q): the new weapon comes up and can fire after this long (seconds). The
// first-person raise takes the same time, so scrolling through the weapons feels quick.
inline constexpr float kWeaponSwitchTime = 0.11f;
constexpr float kSprintOutTime = 0.16f;  // after a sprint the gun takes this long to come up before it can fire

// In-game .glb Weapon Calibration overrides (persisted in weapon_calibrations.txt when saved from the Loadout studio).
struct WeaponCalibration {
    bool active = false;
    float scale = 1.0f;       // 0.60..1.60 multiplier on weapon model scale
    Vec3 gripOff{};           // metres offset applied to rig.grip
    Vec3 muzzleOff{};         // metres offset applied to rig.muzzle
    Vec3 scopeOff{};          // metres offset applied to rig.scopeEye / sight / ironRear / ironFront
};
const WeaponCalibration& weaponCalibration(WeaponId id);
void setWeaponCalibration(WeaponId id, const WeaponCalibration& cal);
void resetWeaponCalibration(WeaponId id);
bool saveWeaponCalibrations(const std::string& path);
bool loadWeaponCalibrations(const std::string& path);
std::string weaponCalibrationPath();

} // namespace us
