#pragma once
#include <cstdint>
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
float getWeaponRecoveryTime(WeaponId id, bool crouched);
bool isGrenadeWeapon(WeaponId id);

// The guns in play: the ones the user added (models/weapons/urban_strike_weapons, built by tools/wpnbuild.cpp) - the M4
// (M4A4 id, iron sights), the custom AR-15 (Sg553 id, aims through its ACOG), the Tactical M4 (M4A1S id, holographic
// sight, suppressed), the MP7 (Mp9 id, iron sights), the Fennec .45 (Mac10 id, holographic sight, suppressed) and the
// sniper rifle (Awp id: bolt action, its own scope, two zoom levels) - and the pistol slot (its built-in stand-in model
// until a custom pistol is added). The other weapon ids are kept for old saves and tests but are not handed out.
inline constexpr WeaponId kArsenalGuns[] = {WeaponId::UspS, WeaponId::Glock18, WeaponId::P250, WeaponId::Deagle,
                                            WeaponId::M4A4, WeaponId::Sg553,   WeaponId::M4A1S, WeaponId::Mp9,
                                            WeaponId::Mac10, WeaponId::Awp};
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
    return id == WeaponId::M4A4 || id == WeaponId::M4A1S || id == WeaponId::Ar15 || id == WeaponId::Mp9 || id == WeaponId::Mac10 ||
           id == WeaponId::UspS || id == WeaponId::Glock18 || id == WeaponId::P250 || id == WeaponId::Deagle;
}
// A bolt-action sniper: works the bolt after every shot and drops out of the scope (the AWP; the SCAR-20 is semi-auto).
inline bool boltAction(const WeaponSpec& s) { return s.category == WeaponCategory::Sniper && s.cycleTime > 0.8f; }
// Scope zoom levels (horizontal 4:3 degrees): the AWP closes to 10, the SCAR-20 to 15.
inline float scopeFovDeg(WeaponId id, int level) { return level <= 1 ? 40.0f : (id == WeaponId::Scar20 ? 15.0f : 10.0f); }
constexpr float kIronSightFovDeg = 78.0f;   // slight zoom when aiming down iron sights
// Right mouse aims this weapon (AWP scope or a rifle's red dot).
inline bool canAimDownSights(const WeaponSpec& s) { return s.hasScope || hasRedDot(s); }
// Red-dot aiming: moderate zoom, tighter spread, slower walk.
constexpr float kAcogFovDeg = 28.07f;     // 4x (a TA31 ACOG built into the gun): tan(14.04 deg) = tan(45 deg) / 4
constexpr float kRedDotFovDeg = 64.0f;      // horizontal 4:3 degrees (hip is 90): about 1.6x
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
inline constexpr float kWeaponSwitchTime = 0.15f;
constexpr float kSprintOutTime = 0.22f;  // after a sprint the gun takes this long to come up before it can fire

} // namespace us
