#pragma once
#include "map.h"
#include "profile.h"
#include "vecmath.h"
#include "weapons.h"
#include <cstdint>
#include <string>
#include <vector>

namespace us {

enum class Phase : uint8_t {
    Freeze, // Buy / freeze time at start of round
    Live,   // Active round
    Post,   // Post-round celebration
    MatchOver
};

enum class RoundEndReason : uint8_t {
    None,
    TEliminated,
    CTEliminated,
    BombExploded,
    BombDefused,
    TimeExpired,
    FlagCaptured, // Vectorpoint vs Humanoids: the flag reached the extraction point
    SquadWiped,   // ... every Vectorpoint member down with no respawns left
    ScoreReached  // Versus: a team reached the points needed to win
};

// Classic: two teams of five, bomb rounds (kept for the tests). Strike: Vectorpoint (the player and AI soldiers,
// respawning from a shared pool) against the Humanoids (AI robots, three per squad member, each with a charging
// station it rebuilds at and recharges its battery at) - destroy every station to drop the shield on the robots'
// flag, then carry the flag to the extraction point.
// Versus: soldiers against soldiers, up to twelve a side, each player with two respawns for the whole match, playing one
// of three objectives.
enum class GameMode : uint8_t { Classic, Strike, Versus };
enum class Objective : uint8_t { Flag, Bomb, Points, Domination, GunGame };

// Player ids run from 1 to 24 (twelve a side); per-player tables are indexed by id.
inline constexpr int kMaxPlayerSlots = 25;

struct VersusConfig {
    static constexpr int kMaxTeam = 12;
    static constexpr int kRespawns = 2;              // per player, per match
    static constexpr float kRespawnDelay = 5.0f;
    static constexpr float kStartTime = 5.0f;        // the hold before each round goes live
    static constexpr float kMatchTime = 900.0f;      // capture the flag and team points: fifteen minutes
    static constexpr float kBombRoundTime = 150.0f;
    static constexpr int kCapturesToWin = 3;
    static constexpr int kPointsToWin = 100;
    static constexpr int kDomPointsToWin = 150;
    static constexpr float kDomCaptureSec = 4.5f;
    static constexpr float kDomTickInterval = 1.6f;
    static constexpr int kGunGameTiers = 14;
    static constexpr int kBombRoundsToWin = 3;
    static constexpr float kFlagReturn = 20.0f;      // a dropped flag goes home after this
    static constexpr float kFlagReach = 1.3f;
    static constexpr float kBaseRadius = 3.0f;       // stand in your own base circle with the enemy flag to score
    static constexpr float kCaptureHoldTime = 7.0f;  // seconds the carrier must stand inside the base circle to capture
    static constexpr float kCarrierSpeed = 0.9f;
    // Points for a kill: wiping out every life of the other team (team size x 3 lives) always reaches 100.
    static constexpr int killPoints(int teamSize) {
        const int lives = teamSize * (1 + kRespawns);
        return (kPointsToWin + lives - 1) / lives;
    }
};

struct StrikeConfig {
    static constexpr int kRobotsPerMember = 3;
    static constexpr int kMaxSquad = 4;              // 4 + 12 robots: the renderer animates up to 16 players
    static constexpr float kMatchTime = 600.0f;      // ten minutes
    static constexpr float kStartTime = 4.0f;        // the short hold before the match goes live
    static constexpr int kRespawnsPerMember = 8;     // the squad's shared pool
    static constexpr float kRespawnDelay = 6.0f;     // Vectorpoint
    static constexpr float kRobotRebuild = 15.0f;    // a robot rebuilt at its station (squad of 1)...
    static constexpr float kRobotRebuildPerMember = 5.0f; // ... and this much longer per extra member (more robots)
    static constexpr float kStationHealth = 1000.0f; // about a magazine of rifle hits (an HE grenade: one)
    static constexpr float kStationHalfW = 0.45f;    // charging cabinet: half width (across its front)
    static constexpr float kStationHalfD = 0.35f;    // half depth (front to back)
    static constexpr float kStationHeight = 2.0f;
    static constexpr float kGrenadeRadius = 3.0f;    // an HE grenade bursting this close to a station destroys it
    static constexpr float kBatterySeconds = 80.0f;  // a full charge, patrolling
    static constexpr float kChargeSeconds = 8.0f;    // empty to full at the station
    static constexpr float kLowBattery = 0.25f;      // heads for its station below this (when not fighting)
    static constexpr float kFlagReturn = 20.0f;      // a dropped flag goes home after this
    static constexpr float kFlagReach = 1.3f;
    // Robot dogs: the last of each squad member's three robots walks on four legs with a rifle turret on its back.
    static constexpr bool kDogs = false;             // off for now (createStrikeMatch can still add them)
    static constexpr int kDogEvery = 3;              // robot i is a dog when i % kDogEvery == kDogEvery - 1
    static constexpr float kDogEye = 0.745f;         // the turret gun's bore above the floor
    static constexpr float kDogTurret = 0.185f;      // the turret's axis ahead of the body's centre
    static constexpr float kDogHeight = 0.86f;       // hull: up to the top of the gun
    static constexpr float kDogChest = 0.45f;        // what others aim at: the middle of its body
    static constexpr float kDogSpeed = 1.1f;         // a little quicker than the humanoids
    static constexpr float kDogTurn = 5.0f;          // rad/s the body turns toward its travel
};

struct ChargeStation {
    int id = 0;
    int robotId = -1;  // the robot that charges and is rebuilt here
    Vec3 pos{};        // centre of its base on the floor
    float yaw = 0.0f;  // facing (multiples of 90 degrees): the robot docks in front of it
    float health = StrikeConfig::kStationHealth;
    bool destroyed = false;
    float lastHit = -100.0f; // state.time of the last damage (robots come to defend it)
    float charging = 0.0f;   // 0..1, how busy it is (the renderer pulses its lights)
};

struct StrikeState {
    int squad = 2; // Vectorpoint members (the player and AI teammates)
    std::vector<ChargeStation> stations;
    Vec3 flagHome{}, flagPos{};
    int flagCarrier = -1; // player id, -1 none
    bool flagDropped = false;
    float flagReturn = 0.0f;
    bool shieldUp = true; // until every station is destroyed
    Vec3 extract{};
    float extractRadius = 3.0f;
    int respawnsLeft = 0;
};

// Capture the flag: one flag per team, on a stand at its base.
struct TeamFlag {
    Vec3 home{}, pos{};
    int carrier = -1;     // player id of the enemy carrying it, -1 none
    bool dropped = false;
    float returnIn = 0.0f;
    float captureProgress = 0.0f; // seconds carrier has stood inside their base circle toward kCaptureHoldTime
};

struct DomZone {
    char label = 'A';       // 'A', 'B', 'C'
    Vec3 pos{};
    float radius = 3.8f;
    int owner = -1;         // -1 neutral, 0 Team T, 1 Team CT
    float progress = 0.0f;  // -1.0 (CT full) .. 0.0 (neutral) .. +1.0 (T full)
    bool contested = false;
    int capturingTeam = -1; // 0 = T pushing, 1 = CT pushing, -1 = idle
};

inline constexpr WeaponId kGunGameLadder[VersusConfig::kGunGameTiers] = {
    WeaponId::M4A4, WeaponId::Ak47, WeaponId::M4A1S, WeaponId::Sg553, WeaponId::Famas,
    WeaponId::Galil, WeaponId::Mp9, WeaponId::Mac10, WeaponId::Cv9k, WeaponId::Nova,
    WeaponId::Awp, WeaponId::Deagle, WeaponId::UspS, WeaponId::Knife
};

struct VersusState {
    Objective objective = Objective::Points;
    float attackWait[2] = {0.0f, 0.0f}; // bomb: how long AI attackers hold back from each site so the defenders can reach it
    int teamSize = 5;
    int killPoints = 7;
    TeamFlag flags[2];               // [0] the T team's, [1] the CT team's
    DomZone domZones[3];             // Domination: A, B, C capture zones
    float domTickTimer = 0.0f;
    int gunGameLeaderId = -1;        // Gun Game: leading player id
    int gunGameLeadTier = 0;         // Gun Game: highest tier reached (0..14)
    std::vector<SpawnPoint> spawns[2]; // the level's spawns plus free floor round them, enough for a full team
    bool finished = false;           // decided: the post-match pause leads to the match-over screen
};

enum class BombState : uint8_t {
    Carried,
    Dropped,
    Planted
};

struct BombInfo {
    BombState state = BombState::Carried;
    int carrierId = -1;
    Vec3 pos{};
    char siteLabel = 'A';
    float fuse = 0.0f;
    float plantProgress = 0.0f;
    float defuseProgress = 0.0f;
    int defuserId = -1;
    float dropCooldown = 0.0f; // brief lockout so a player tossing C4 with G doesn't re-grab it next tick
    int dropperId = -1;
};

struct DroppedItem {
    int id = 0;
    WeaponId weapon = WeaponId::None;
    bool isDefuseKit = false;
    int mag = 0;
    int reserve = 0;
    Vec3 pos{};
    Vec3 vel{};
    float pickupCooldown = 0.0f;
};

// Remaining ammo and grenades left on a killed player's body; walking or running over it automatically scavenges them.
struct CorpseLoot {
    Vec3 pos{};
    int primaryAmmo = 0;
    int secondaryAmmo = 0;
    std::vector<WeaponId> grenades;
    float ttl = 45.0f;
};

struct ActiveGrenade {
    int id = 0;
    WeaponId type = WeaponId::HeGrenade;
    int ownerId = -1;
    Team ownerTeam = Team::T;
    Vec3 pos{};
    Vec3 vel{};
    float fuse = 1.5f;
    float life = 0.0f;
};

struct FireZone {
    Vec3 center{};
    float radius = 3.4f;
    float ttl = 7.0f;
    int ownerId = -1;
    Team ownerTeam = Team::T;
    float tickAccum = 0.0f;
};

// Runtime state of interactive solid doors (PropType::Door) and dynamic tipping/explosive drums (PropType::Drum).
struct DoorState {
    int propIdx = -1;
    float open = 0.0f;    // 0 closed .. 1 swung open (95 deg)
    float dir = 1.0f;     // +1 or -1 swing direction (away from whoever opens/blasts it)
    float hold = 0.0f;    // seconds before closing automatically
    float health = 140.0f; // wooden door breach HP (metal doors variant==1 stay indestructible)
    bool broken = false;  // true once breached off its hinges by shotgun/HE/sustained rifle fire
};

struct DrumState {
    int propIdx = -1;
    int boxIdx = -1;
    Vec3 pos{};           // base centre in world space
    Vec3 vel{};
    float tilt = 0.0f;    // 0 upright .. pi/2 lying on its side
    float tiltVel = 0.0f;
    float fallYaw = 0.0f; // world heading in which the drum tips
    bool tipped = false;
    bool explosive = false; // variant == 2 red fuel barrel: ignites and chain-detonates!
    float health = 75.0f;
    float fuse = 0.0f;      // > 0 when hissing/igniting prior to detonation
    bool exploded = false;
    int lastAttackerId = -1;
};

struct TacticalFlare {
    int id = 0;
    int ownerId = -1;
    Team team = Team::T;
    Vec3 pos{};
    Vec3 vel{};
    float ttl = 20.0f;
    float maxTtl = 20.0f;
    bool settled = false;
};

// Per-bot tactical personality profile (CS2 botprofile.db architecture: distinct archetypes & aim focus curves).
struct BotProfile {
    const char* archetype = "Rifler"; // Entry / Anchor / Lurker / Sniper / Support
    float skill = 0.5f;               // 0..1 individual variance layered on state.botSkill
    float aggression = 0.5f;          // 0..1 push/peek vs hold-angle tendency
    float reactionMul = 1.0f;         // individual reflex speed multiplier
    float attackDelay = 0.08f;        // extra trigger hesitation on first acquisition (s)
    float aimFocusInitRad = 0.14f;    // initial aim focus cone radius on fresh sight (rad)
    float aimFocusDecay = 0.68f;      // per-interval focus cone shrink factor
    float aimFocusInterval = 0.40f;   // seconds between focus-cone updates
    float aimFocusFloor = 0.014f;     // minimum steady aim cone floor (rad)
    float crouchChance = 0.25f;       // probability of committing to a mid-range crouch spray
    float dodgeDuration = 0.65f;      // lateral combat strafe segment duration (s)
    WeaponId preferredPrimary = WeaponId::Ak47;
};

BotProfile getBotProfile(int playerId, int botSkill);

struct BotBrain {
    std::vector<Vec3> path;
    size_t pathIdx = 0;
    float pathAge = 10.0f;
    Vec3 goal{};
    int assignedSite = 0; // 0 = A, 1 = B
    int role = 0;         // 0 = site/execute, 1 = mid/lurk
    bool bought = false;
    float stuckTimer = 0.0f;
    Vec3 stuckAnchor{};
    float evadeTimer = 0.0f;
    float evadeDir = 1.0f;
    int targetId = -1;
    float targetDist = 1e9f;
    // Vectorpoint vs Humanoids: a robot's patrol point and pause there, and whether it is off to charge.
    Vec3 patrolGoal{};
    bool hasPatrol = false;
    float patrolWait = 0.0f;
    float patrolYaw = 0.0f; // which way it looks while it waits
    bool charging = false;
    int threatId = -1;
    Vec3 threatPos{};
    float threatTimer = 0.0f;
    float seeTime = 0.0f;
    float reaction = 0.35f;
    Vec3 aimOffset{};
    int burstLeft = 5;
    float burstWait = 0.0f;
    float nadeCooldown = 2.0f;
    // Robot tactics (Vectorpoint vs Humanoids): a spot out of the target's sight to fall back to (hurt or reloading)
    // and how long to stay there; a spot off to the target's side to fight from when another robot already faces it;
    // when it last called out a sighting to the robots near it.
    Vec3 coverPos{};
    float coverTimer = 0.0f;
    float coverRetry = 0.0f;
    Vec3 flankPos{};
    int flankTarget = -1;
    float alertWait = 0.0f;
    // Navigation resilience, combat strafing & multi-point aiming
    int stuckCount = 0;        // consecutive snags on the same goal -> abandons unreachable patrol/cover spot
    float evadeBack = 0.0f;    // backward release component during unstick maneuver
    float strafeTimer = 0.0f;  // active firefight lateral strafe cadence
    float strafeDir = 1.0f;    // -1 left, +1 right combat strafe direction
    bool aimHead = false;      // true when enemy chest is behind low cover and only head/shoulders are exposed
    // Human-like navigation, gaze & combat intelligence
    int badCells[4] = {-1, -1, -1, -1}; // per-bot short-term blacklisted snag cells
    float badCellTtl[4] = {};           // seconds remaining on each blacklisted cell
    Vec3 steerDir{};                    // smoothed local context-steering travel direction
    Vec3 evadeVec{};                    // world-space tangent escape vector during fast unstick
    float aimVelYaw = 0.0f;             // spring-damped human aim angular velocity (rad/s)
    float aimVelPitch = 0.0f;
    Vec3 lastSeenPos{};                 // target memory: last spotted world position
    Vec3 lastSeenVel{};                 // target memory: last spotted velocity vector for re-peek prediction
    float lastSeenTimer = 0.0f;         // seconds remaining on fresh target memory
    float scanTimer = 0.0f;             // idle angle-holding periodic flank glance timer
    float scanOffsetYaw = 0.0f;         // temporary flank-check yaw offset while holding an angle
    // CS2 tactical AI modules: return-fire through smoke, sound-memory investigation
    Vec3 smokeReturnPos{};              // incoming shot-through-smoke vector target
    float smokeReturnTimer = 0.0f;      // seconds remaining to return suppressive bursts through smoke
    int smokeReturnBurst = 0;           // remaining suppressive rounds to fire back through smoke
    Vec3 soundMemPos{};                 // memorized loud enemy audio cue (footsteps, reloads, throws, gunfire)
    float soundMemTimer = 0.0f;         // seconds remaining on memorized sound cue (ShortTermInvestigateMemory ~3s)
    float soundMemPriority = 0.0f;      // priority weight of memorized sound cue (1.0 footstep .. 3.0 gunfire)
    // CS2 shrinking aim focus cone + two-tier sensory memory (ShortTermAttackMemory 0.7s, LongTermMemory 10s)
    float aimFocusRad = 0.14f;          // active shrinking aim focus cone radius (rad)
    float aimFocusTimer = 0.0f;         // countdown to next AimFocusInterval update
    Vec3 aimFocusJitter{};              // smoothed world-space aim error inside focus cone
    float shortTermAttackMem = 0.0f;    // 0.7s instant re-peek focus retention after losing LOS
    float longTermMemTimer = 0.0f;      // 10.0s map-level last-known enemy memory
    Vec3 longTermMemPos{};
    bool commitCrouch = false;          // per-engagement crouch-spray commitment decision
};

enum class CombatMovementState : uint8_t {
    Idle = 0,
    Walking,
    Sprinting,
    TacticalSprint,
    Crouching,
    Sliding,
    Mantling,
    Prone,
    Airborne
};

struct Player {
    int id = 0;
    std::string name;
    Team team = Team::T;
    bool human = false;
    bool alive = true;

    Vec3 pos{};
    Vec3 prevPos{};
    float prevYaw = 0.0f;   // view angles at the start of the tick, so rendering can interpolate rotation too
    float prevPitch = 0.0f;
    Vec3 vel{};
    float yaw = 0.0f;
    float pitch = 0.0f;
    float hipAimDrop = 0.0f; // radians: hip shots (not aiming down sights) go this far under the view centre
    // Vectorpoint vs Humanoids: a robot's battery (0..1; it powers down at 0) and its charging station; seconds until a
    // downed player comes back (< 0: not coming back).
    float battery = 1.0f;
    int stationId = -1;
    // A robot dog (Humanoids): four legs, its gun on a turret that turns apart from the body. bodyYaw is which way the
    // body faces (it follows the travel, walking backward when that is nearer); yaw / pitch aim the turret.
    bool dog = false;
    float bodyYaw = 0.0f;
    float prevBodyYaw = 0.0f;
    float respawnTimer = -1.0f;
    int respawnsLeft = 0;    // Versus: respawns this player has left in the match
    bool outOfLives = false; // Versus: died with none left, out for the rest of the match
    float spawnYaw = 0.0f;   // which way this player faced at their last spawn
    uint8_t spawnSerial = 0; // counts spawns (a network client turns its camera to spawnYaw when it changes)
    int lagTicks = 0;        // network host: how many ticks behind this player sees the others (their shots are rewound)
    float lagFrac = 0.0f;    // sub-tick interpolation fraction (0..1) between lagTicks and lagTicks + 1
    float speed = 0.0f;
    float stepAccum = 0.0f;  // stride distance accumulator for acoustic Footstep events
    bool grounded = true;
    bool crouch = false;
    bool isProne = false;    // laying down (prone > 0.5)
    bool wantProne = false;  // toggled prone stance request
    bool proneLatch = false;
    bool walking = false;    // moving at the walk (not sprinting)
    bool sprinting = false;
    bool tacSprint = false;  // high-speed tactical sprint burst (double-tap Shift, uses tacStamina)
    float tacStamina = 1.0f; // 0..1 regenerating stamina pool for Tactical Sprint
    float sprintTapWindow = 0.0f; // double-tap Shift window (s) to trigger Tactical Sprint
    bool prevSprintInp = false;
    float sprintRecover = 0.0f; // seconds until the gun is up again after a sprint (no firing before)
    bool sliding = false;    // tactical combat slide (crouch while sprinting / high horizontal speed)
    float slideTimer = 0.0f;
    float slideCooldown = 0.0f;
    Vec3 slideDir{};
    CombatMovementState moveState = CombatMovementState::Idle;
    float duck = 0.0f;      // 0 standing .. 1 fully crouched (hull and eye blend)
    float duckSpeed = 1.0f; // 0.42..1.0 crouch-spam fatigue multiplier (recovers smoothly)
    bool prevWantDuck = false;
    float prone = 0.0f;     // 0 upright/crouch .. 1 fully laying down (hull and eye blend)
    float stamina = 0.0f;   // 0..80, raised by jumping/landing, slows movement and jump height
    float stepSmooth = 0.0f; // vertical camera smoothing offset when stepping up stairs/curbs
    float jumpBuffer = 0.0f; // brief pre-landing jump buffer for responsive edge/landing jumps
    bool airDucked = false; // legs tucked during a crouch-jump
    float lean = 0.0f;      // -1 left .. +1 right tactical corner lean (wall-clamped)
    float prevLean = 0.0f;  // lean at start of tick for smooth frame interpolation
    float cornerSlice = 0.0f;     // -1 left .. +1 right auto corner-slice gun cant around corners
    float prevCornerSlice = 0.0f; // cornerSlice at start of tick for smooth frame interpolation
    bool mantling = false;  // climbing over a waist/chest-high ledge or barrier
    float mantleT = 0.0f;   // 0..1 climb progress
    Vec3 mantleStart{};
    Vec3 mantleEnd{};
    float suppression = 0.0f; // 0..1 raised by enemy rounds passing near the head

    float health = 100.0f;
    float armor = 0.0f;
    bool helmet = false;
    bool defuseKit = false;

    int money = MatchConfig::kStartMoney;
    int kills = 0;
    int assists = 0;
    int deaths = 0;
    int mvps = 0;
    int score = 0;

    // Loadout
    WeaponId primary = WeaponId::None;
    int primaryMag = 0;
    int primaryReserve = 0;

    WeaponId secondary = WeaponId::None;
    int secondaryMag = 0;
    int secondaryReserve = 0;

    bool hasKnife = true;
    bool hasC4 = false;
    std::vector<WeaponId> grenades;
    int activeGrenadeIdx = 0;

    WeaponSlot activeSlot = WeaponSlot::Secondary;
    WeaponSlot lastSlot = WeaponSlot::Knife;

    // Free arsenal: guns cost nothing. Each player carries one rifle (picked in the loadout window) and one pistol,
    // and each gun keeps its own ammo while holstered.
    bool arsenal = false;
    std::vector<WeaponId> ownedPrimaries;
    std::vector<WeaponId> ownedSecondaries;
    int stashMag[static_cast<int>(WeaponId::Count)]{};
    int stashReserve[static_cast<int>(WeaponId::Count)]{};
    // The guns picked in the weapon menu (main menu or B): what the player holds again after respawning.
    WeaponId loadoutPrimary = WeaponId::None;
    WeaponId loadoutSecondary = WeaponId::None;
    uint8_t weaponSkin[static_cast<int>(WeaponId::Count)]{}; // finish of each gun (skins.h; cosmetic, 0 = factory)

    int scopeLevel = 0; // 0 = none, 1 = 40deg, 2 = 15deg
    int reScopeLevel = 0; // bolt-action sniper: scope level to automatically return to once the bolt finishes cycling
    float reloadLeft = 0.0f;
    bool dryReload = false;       // true when reloading from an empty chamber (needs bolt/slide cycle)
    bool reloadMagSeated = false; // staged reload checkpoint: fresh mag locked in well (allows crisp fire-finish on tactical reload)
    float shootCooldown = 0.0f;
    bool fireLatch = false;
    bool altFireLatch = false;
    bool aimHoldArmed = false; // this right-mouse press raised the rifle scope
    float aimHoldTime = 0.0f;  // how long that press has been held
    bool jumpLatch = false;
    bool dropLatch = false;
    bool useLatch = false;
    bool quickSwitchLatch = false;
    bool inspectLatch = false;
    bool pingLatch = false;
    float inspectTimer = 0.0f;
    int flares = 2;            // Night Ops tactical road flares ([H] quick-toss, 2 per round)
    bool flareLatch = false;
    int claymores = 1;         // [J] Directional laser-tripwire Claymore AP mine (1 per life)
    bool claymoreLatch = false;
    int medStims = 1;          // [M] Emergency Med-Stim syringe (+45 HP + 3.8s adrenaline boost)
    bool stimLatch = false;
    float stimHealLeft = 0.0f;
    float adrenalineTimer = 0.0f;
    int8_t suppressorOverride = -1; // -1 factory/gunsmith default, 0 detached, 1 attached ([K] live toggle)
    bool suppressorLatch = false;
    WeaponAttachments attachments[static_cast<int>(WeaponId::Count)]{}; // per-weapon modular Gunsmith kit

    int recoilShots = 0;
    float recoilIndex = 0.0f;    // continuous fractional recoil progress (smooth exponential decay after 1-tick hold)
    float recoilResetTimer = 0.0f;
    float fireInaccuracy = 0.0f; // continuous firing spread bloom (two-stage base-10 exponential decay; faster crouched/prone)
    float landInaccuracy = 0.0f; // brief jump-landing accuracy penalty
    float aimPunchPitch = 0.0f;
    float aimPunchYaw = 0.0f;
    float tagTimer = 0.0f;
    float tagStrength = 0.0f; // 0..1 weapon stopping-power tagging slowdown
    float spottedTimer = 0.0f;
    float blindTimer = 0.0f;
    float blindDuration = 1.0f;
    bool flashlightOn = false;     // active weapon tactical light (auto-on for bots in Night Ops; synced from renderer for local player)
    float muzzleAlertTimer = 0.0f; // recent gunfire flash signature (restores enemy visibility in darkness/storms)

    float damageDealtTo[kMaxPlayerSlots]{}; // indexed by player id - 1
    struct HitBreakdown {
        int hits = 0;
        float dmg = 0.0f;
    };
    struct DeathReport {
        bool valid = false;
        int killerId = -1;
        std::string killerName;
        Team killerTeam = Team::T;
        WeaponId weapon = WeaponId::None;
        bool headshot = false;
        bool throughSmoke = false;
        float distanceM = 0.0f;
        float killerHpLeft = 0.0f;
        Vec3 killerPos{};
        HitBreakdown taken[5]{}; // indexed by HitGroup (0=other/blast, 1=head, 2=chest, 3=stomach, 4=legs)
        HitBreakdown dealt[5]{}; // what this player dealt back to their killer during this life
        float killcamT = 0.0f;   // live killcam countdown in seconds
        float killcamMax = 3.6f;
        float reportT = 0.0f;    // seconds remaining to show the ELIMINATED report card (auto-hides after 4.0 s)
    };
    HitBreakdown lifeTakenFrom[kMaxPlayerSlots][5]{}; // hits/dmg taken from attacker (id - 1) per HitGroup
    HitBreakdown lifeDealtTo[kMaxPlayerSlots][5]{};   // hits/dmg dealt to victim (id - 1) per HitGroup
    DeathReport deathReport;
    int multiKillCount = 0;
    float multiKillTimer = 0.0f;
    int killStreak = 0;         // kills in current life (3=UAV, 5=Supply Drop, 7=Artillery)
    bool uavReady = false;      // [6] Recon UAV ready to deploy
    bool supplyReady = false;   // [7] Tactical Supply Drop ready
    bool artilleryReady = false;// [8] Precision Artillery ready
    int gunGameTier = 0;        // Gun Game: current weapon ladder index (0..13; 14 = win)
    std::vector<std::pair<WeaponId, int>> boughtThisRound; // for sellback

    BotBrain bot;

    WeaponId activeWeapon() const {
        switch (activeSlot) {
        case WeaponSlot::Primary: return primary;
        case WeaponSlot::Secondary: return secondary;
        case WeaponSlot::Knife: return hasKnife ? WeaponId::Knife : WeaponId::None;
        case WeaponSlot::Grenade:
            if (!grenades.empty()) {
                int idx = std::clamp(activeGrenadeIdx, 0, static_cast<int>(grenades.size()) - 1);
                return grenades[idx];
            }
            return WeaponId::None;
        case WeaponSlot::Bomb: return hasC4 ? WeaponId::C4 : WeaponId::None;
        }
        return WeaponId::Knife;
    }

    const WeaponAttachments& attachmentsFor(WeaponId w) const {
        return attachments[static_cast<int>(w)];
    }

    const WeaponAttachments& activeAttachments() const {
        return attachments[static_cast<int>(activeWeapon())];
    }

    int effectiveMagSize(WeaponId w) const {
        return attachmentMagSize(getWeaponSpec(w), attachments[static_cast<int>(w)]);
    }

    bool isSuppressed() const {
        const WeaponId aw = activeWeapon();
        const WeaponSpec& sp = getWeaponSpec(aw);
        if (sp.category == WeaponCategory::Melee || sp.category == WeaponCategory::Grenade ||
            sp.category == WeaponCategory::Bomb || sp.category == WeaponCategory::Shotgun)
            return false;
        if (suppressorOverride == 1) return true;
        if (suppressorOverride == 0) return false;
        return sp.silenced || attachments[static_cast<int>(aw)].muzzle == 3;
    }
};

struct PlayerInput {
    float yaw = 0.0f;
    float pitch = 0.0f;
    float forward = 0.0f;
    float strafe = 0.0f;
    bool jump = false;
    bool crouch = false;
    bool prone = false;        // X: toggle laying down (prone) for steady sniping and low profile
    bool sprint = false;       // Shift: sprint (only moving forward, not aiming, crouching, prone or firing)
    bool tacSprint = false;    // Optional explicit Tactical Sprint request (double-tap Shift also triggers it)
    bool fire = false;
    bool altFire = false;
    float shotSubtick = 0.0f;  // 0..1 fractional sub-tick timestamp for crisp shot/lag-comp interpolation
    bool hasShotAngles = false;// true when exact sub-tick flick yaw/pitch were captured at mouse-down
    float shotYaw = 0.0f;      // view yaw at the exact instant primary fire was clicked
    float shotPitch = 0.0f;    // view pitch at the exact instant primary fire was clicked
    bool aimHold = true;       // rifle scope: holding right mouse past a tap lowers it again on release
    float hipAimDrop = 0.0f;   // radians: hip-fire aim point under the view centre (the human's centred hold; bots 0)
    bool reload = false;
    bool use = false;
    bool drop = false;
    bool quickSwitch = false;
    bool inspect = false;
    bool ping = false;             // Middle-click / V: 3D tactical ping & squad order
    bool tossFlare = false;        // H: quick-toss Night Ops tactical road flare
    bool toggleSuppressor = false; // K: attach/detach live weapon suppressor
    bool plantClaymore = false;    // J: deploy laser-tripwire Claymore mine
    bool useStim = false;          // M: inject Med-Stim syringe (+45 HP + adrenaline speed boost)
    int callStreak = 0;            // 1=[6] UAV, 2=[7] Supply Drop, 3=[8] Precision Artillery
    int squadOrder = 0;            // 1=[F1] Follow, 2=[F2] Hold, 3=[F3] Attack, 4=[F4] Breach, 5=[F5] Backup
    float lean = 0.0f;         // -1 lean left, +1 lean right
    bool cornerSlice = true;   // auto-lean / corner-slice guns around corners while moving or aiming
    int selectSlot = -1;       // 1..5 (1=primary,2=secondary,3=knife,4=grenade,5=bomb), -1=none
    WeaponId selectGrenade = WeaponId::None;
    WeaponId selectGun = WeaponId::None; // take out this gun the player carries (the mouse wheel steps through every one)
    WeaponId buyItem = WeaponId::None;
    int buyGear = 0;           // 1=kevlar, 2=kevlar+helmet, 3=defuse kit
    bool sellLast = false;
    WeaponId sellItem = WeaponId::None;
    int sellGear = 0;          // 1=kevlar, 2=helmet, 3=kit
};

enum class SimEventKind : uint8_t {
    Shot,
    DryFire,
    ReloadStart,
    KnifeSwing,
    BulletImpact,
    HitConfirm,
    PlayerHurt,
    PlayerKill,
    GrenadeThrow,
    GrenadeBounce,
    HeExplode,
    FlashExplode,
    SmokePop,
    MolotovBurst,
    BombPlantStart,
    BombPlanted,
    BombDefuseStart,
    BombDefused,
    BombExplode,
    BombPickup,
    RoundStart,
    RoundEnd,
    BuyResult,
    Footstep,
    Mantle,
    TacticalPing,
    LightBreak,
    CrateBreak,
    // Vectorpoint vs Humanoids (targetId: the station id / the player; pos where it happened)
    StationHit,
    StationDestroyed,
    ShieldDown,
    FlagTaken,
    FlagDropped,
    FlagReturned,
    RobotPowerDown,
    Respawn,
    FlagCaptured, // Versus (team: who scored, pos: where)
    LootPickup,   // Scavenged ammo and/or grenades from a fallen player (sourceId: picker, text: summary)
    ScorestreakCalled, // Tactical scorestreak unlocked/deployed/opened (mat: 1 UAV, 2 Supply, 3 Artillery, 4 Resupply, 11..13 Ready)
    MedalEarned,       // Live combat tactical medal ribbon (sourceId: earner, mat: MedalKind, scalar: XP)
    SquadCommand,      // Commander issued tactical squad order [F1..F5] (mat: SquadOrderKind, pos: order mark)
    StimInject         // Med-Stim adrenaline syringe injected (sourceId: player)
};

struct SimEvent {
    SimEventKind kind;
    int sourceId = -1;
    int targetId = -1;
    WeaponId weapon = WeaponId::None;
    Vec3 pos{};
    Vec3 endPos{};
    bool flag = false;  // headshot / heavy / ok / killed
    bool flag2 = false; // killed / silenced / etc.
    float scalar = 0.0f;
    uint8_t mat = 0;    // BulletImpact: SurfaceMat that was hit
    uint8_t group = 0;  // BulletImpact on a player: HitGroup struck
    Vec3 dir{};         // BulletImpact: which way the shot was travelling (unit)
    Team team = Team::T;
    RoundEndReason endReason = RoundEndReason::None;
    std::string text;
};

struct KillFeedItem {
    std::string attacker;
    Team attackerTeam = Team::T;
    std::string assister;
    std::string victim;
    Team victimTeam = Team::CT;
    WeaponId weapon = WeaponId::None;
    bool headshot = false;
    bool throughSmoke = false;
    float age = 0.0f;
};

struct RoundRecord {
    int roundNum = 0;
    Team winner = Team::T;
    RoundEndReason reason = RoundEndReason::None;
};

enum class PingKind : uint8_t { Move = 0, Enemy = 1, Defend = 2 };

struct TacticalPing {
    int ownerId = -1;
    Team team = Team::T;
    PingKind kind = PingKind::Move;
    Vec3 pos{};
    float ttl = 0.0f;
    float maxTtl = 10.0f;
    std::string callout;
};

enum class SquadOrderKind : uint8_t {
    None = 0,
    FollowMe = 1,
    HoldHere = 2,
    AttackPoint = 3,
    BreachClear = 4,
    NeedBackup = 5
};

struct SquadOrder {
    SquadOrderKind kind = SquadOrderKind::None;
    int issuerId = -1;
    Team team = Team::T;
    Vec3 pos{};
    float ttl = 0.0f;
    float maxTtl = 24.0f;
    std::string callout;
};

struct RadioCallout {
    std::string speaker;
    std::string text;
    Team team = Team::T;
    float age = 0.0f;
    float ttl = 5.0f;
};

struct PracticeImpact {
    Vec3 pos{};
    Vec3 normal{};
    bool hitPlayer = false;
    bool headshot = false;
    float ttl = 5.0f;
};

struct PracticeState {
    bool enabled = false;
    bool infiniteAmmo = true;
    bool showTrajectory = true;
    bool showImpacts = true;
    bool warmupRespawn = true;
    bool hasLastThrow = false;
    WeaponId lastThrowType = WeaponId::SmokeGrenade;
    Vec3 lastThrowPos{};
    Vec3 lastThrowVel{};
    int shotsFired = 0;
    int shotsHit = 0;
    int headshots = 0;
    int kills = 0;
    std::vector<PracticeImpact> impacts;
};

// Lightweight 32 Hz replay snapshot for true first-person Killer POV Death Killcams & Round-Winning Final Killcams.
struct ReplayPlayer {
    int id = 0;
    Team team = Team::T;
    Vec3 pos{};
    float yaw = 0.0f;
    float pitch = 0.0f;
    float bodyYaw = 0.0f;
    float duck = 0.0f;
    float prone = 0.0f;
    float lean = 0.0f;
    float speed = 0.0f;
    bool alive = true;
    bool dog = false;
    WeaponId weapon = WeaponId::None;
    uint8_t scopeLevel = 0;
    int8_t suppressorOverride = -1;
};

struct ReplayShot {
    int shooterId = -1;
    Vec3 from{};
    Vec3 to{};
    bool silenced = false;
};

struct ReplayFrame {
    float simTime = 0.0f;
    std::vector<ReplayPlayer> players;
    std::vector<ReplayShot> shots;
};

struct KillcamReplay {
    bool active = false;
    bool isFinalKill = false;
    int killerId = -1;
    int victimId = -1;
    std::string killerName;
    Team killerTeam = Team::T;
    std::string victimName;
    WeaponId weapon = WeaponId::None;
    bool headshot = false;
    float distanceM = 0.0f;
    std::vector<ReplayFrame> clip;
    float cursor = 0.0f;
    float duration = 0.0f;
    float hitTime = 0.0f;
    float speedScale = 1.0f;
};

struct GameState {
    Rng rng;
    float time = 0.0f;
    Phase phase = Phase::Freeze;
    float phaseTime = MatchConfig::kFreezeTime;
    float roundElapsed = 0.0f;
    int round = 0;
    int roundsToWin = 7; // 7 = MR12 (short comp), 13 = MR24 (full comp)
    bool halftimeDone = false;

    int scoreT = 0;
    int scoreCT = 0;
    int lossStreakT = 1; // mp_starting_losses = 1
    int lossStreakCT = 1;
    bool bombPlantedThisRound = false;

    std::vector<Player> players;
    BombInfo bomb;
    std::vector<DroppedItem> drops;
    std::vector<CorpseLoot> corpseLoot;
    std::vector<ActiveGrenade> grenades;
    std::vector<SmokeCloud> smokes;
    std::vector<FireZone> fires;
    std::vector<KillFeedItem> killFeed;
    std::vector<RoundRecord> roundHistory;
    std::vector<SimEvent> events;

    std::string banner;
    float bannerTtl = 0.0f;
    Team matchWinner = Team::T;
    bool hasLookReset = false;
    float lookResetYaw = 0.0f;
    float lookResetPitch = 0.0f;
    float screenShake = 0.0f;
    int nextEntityId = 100;
    bool pauseBots = false;
    GameMode mode = GameMode::Classic;
    StrikeState strike;
    VersusState versus;
    bool matchDraw = false;      // Versus: time ran out level
    int localId = -1;            // the player on this PC (-1: the first human)
    uint32_t tickCount = 0;      // Versus: rotates whose shot is handled first each tick
    bool lagCompensation = false; // network host: keeps recent hit boxes so a shot is judged by what the shooter saw
    std::vector<std::vector<PlayerHitbox>> hitHistory;
    size_t hitHead = 0;
    bool autopilotHuman = false; // the human slot is driven by bot AI (attract mode / demo)
    bool freeArsenal = false;    // every player spawns owning every weapon, nothing has to be bought
    bool enemyHoldFire = false;  // test play: the Humanoids never shoot or throw (to look round the map and at them)
    int botSkill = 1;            // 0 Recruit, 1 Veteran, 2 Elite, 3 Spec Ops
    PracticeState practice;      // practice mode: infinite ammo/nades, grenade trajectory preview, rethrow, bot placement
    int roundCallSite = 0; // 0 or 1 for bot team execute
    std::vector<DoorState> doors;
    std::vector<DrumState> drums;
    std::vector<TacticalFlare> flares;
    std::vector<TacticalPing> pings;
    std::vector<uint8_t> brokenLights; // 1 = MapLight shot out or blasted
    std::vector<float> boxHealth;      // destructible wooden cover crate HP (>0 = intact)
    int lightingMood = 0;              // 0 Daylight, 1 Golden Hour, 2 Overcast, 3 Night Ops
    int weatherMode = 0;               // 0 Clear, 1 Rain, 2 Sandstorm, 3 Mist
    bool localFlashlightOn = false;    // local player's active flashlight (broadcasts visual signature in Night Ops/storms)
    float slowMoTimer = 0.0f;          // cinematic round-winning / final-kill slow-motion countdown (real seconds)
    float slowMoMax = 2.4f;
    std::string slowMoHeadline;        // "ROUND WINNING KILL" / "FINAL KILL"
    std::vector<ReplayFrame> replayRing; // rolling 4.0 s @ 32 Hz replay ring buffer for POV killcams
    std::vector<ReplayShot> pendingReplayShots;
    int lastKillKillerId = -1;
    int lastKillVictimId = -1;
    WeaponId lastKillWeapon = WeaponId::None;
    bool lastKillHeadshot = false;
    float lastKillDist = 0.0f;
    KillcamReplay killcam;

    // Interactive Tactical Firing Range (launched directly from Gunsmith)
    struct RangeStats {
        int shotsFired = 0;
        int shotsHit = 0;
        int headshots = 0;
        int kills = 0;
        float lastDmg = 0.0f;
        float lastDistM = 0.0f;
        bool lastHeadshot = false;
        float totalDmg = 0.0f;
        float windowDmg = 0.0f;
        float windowTime = 0.0f;
        float dps = 0.0f;
        float idleResetT = 0.0f;
    };
    struct RangeTargetTrack {
        int playerId = -1;
        Vec3 home{};
        float strafeAmp = 0.0f;
        float strafeFreq = 0.0f;
        float phase = 0.0f;
        bool armored = false;
        float respawnLeft = 0.0f;
    };
    bool firingRange = false;
    RangeStats rangeStats;
    std::vector<RangeTargetTrack> rangeTargets;

    // Tactical Scorestreaks ([6] Recon UAV, [7] Supply Drop, [8] Precision Artillery)
    struct SupplyCrate {
        int id = 0;
        int ownerId = -1;
        Team team = Team::T;
        Vec3 pos{};
        float landY = 0.0f;
        float ttl = 45.0f;
        float maxTtl = 45.0f;
        bool landed = false;
        bool opened = false;
    };
    struct ArtilleryStrike {
        int id = 0;
        int ownerId = -1;
        Team team = Team::T;
        Vec3 target{};
        float elapsed = 0.0f;
        int shellsFired = 0;
        int totalShells = 5;
        float nextShellAt = 1.25f;
    };
    float uavTimer[2]{};      // [0] Team T, [1] Team CT: seconds of active radar/compass sweep remaining
    float uavSweepPhase[2]{}; // continuous sweep angle (rad) for HUD/3D drone orbit
    std::vector<SupplyCrate> supplyCrates;
    std::vector<ArtilleryStrike> artilleryStrikes;
    bool firstBloodAwarded = false;
    SquadOrder squadOrders[2]; // active team tactical command ([0] T, [1] CT)
    std::vector<RadioCallout> radioFeed;
    struct ChatMessage {
        std::string sender;
        Team team = Team::T;
        bool teamOnly = false;
        std::string text;
        float ttl = 12.0f;
    };
    std::vector<ChatMessage> chatFeed;

    // Tactical Gear & Explodable Parked Vehicles
    struct ClaymoreMine {
        int id = 0;
        int ownerId = -1;
        Team team = Team::T;
        Vec3 pos{};
        float yaw = 0.0f;
        float armTimer = 0.7f;
        bool armed = false;
        bool detonated = false;
    };
    struct VehicleState {
        int propIdx = -1;
        int boxIdx = -1;
        Vec3 pos{};
        float health = 220.0f;
        float maxHealth = 220.0f;
        float burnTimer = 0.0f;
        bool exploded = false;
        int lastAttackerId = -1;
    };
    std::vector<ClaymoreMine> claymores;
    std::vector<VehicleState> vehicles;

    // Post-Match 2D Tactical Minimap Replay & Kill Heatmap telemetry log (0.5 s cadence, memory-capped).
    struct MatchReplayLog {
        struct PlayerSample {
            int id = 0;
            Team team = Team::T;
            bool alive = false;
            float x = 0.0f, z = 0.0f, yaw = 0.0f;
        };
        struct Frame {
            float time = 0.0f;
            std::vector<PlayerSample> players;
        };
        struct KillMark {
            float time = 0.0f;
            Vec3 killerPos{};
            Vec3 victimPos{};
            Team killerTeam = Team::T;
            WeaponId weapon = WeaponId::None;
            bool headshot = false;
        };
        struct NadeMark {
            float time = 0.0f;
            Vec3 pos{};
            WeaponId type = WeaponId::None;
        };
        std::vector<Frame> frames;
        std::vector<KillMark> kills;
        std::vector<NadeMark> nades;
        float nextSampleAt = 0.0f;
        float duration = 0.0f;
        void clear() { frames.clear(); kills.clear(); nades.clear(); nextSampleAt = 0.0f; duration = 0.0f; }
    };
    MatchReplayLog replayLog;
};

// Interpolates player positions & headings from MatchReplayLog at timestamp `t` (seconds) for smooth 2D replay playback.
bool sampleMatchReplay(const GameState::MatchReplayLog& log, float t, std::vector<GameState::MatchReplayLog::PlayerSample>& out);

// Weather- and darkness-aware bot sight range (accounts for lighting mood, weather, flashlights, and recent muzzle flash).
float botVisualRange(const GameState& state, const Player& viewer, const Player& target, float cosAng);
// Smooth slow-motion time dilation factor (0.32x during round-winning / final killcam, 1.0x otherwise).
float simTimeScale(const GameState& state);
// True POV Replay Killcam API (captures last ~3.0 s from replayRing, advances with slow-mo across hitTime, interpolates frames).
void startKillcamReplay(GameState& state, int killerId, int victimId, WeaponId weapon, bool headshot, float distM, bool isFinalKill);
void advanceKillcamReplay(GameState& state, float realDt);
bool sampleKillcamFrame(const KillcamReplay& kc, ReplayFrame& out, float& outSpeedScale);

GameState createMatch(Team humanTeam, int roundsToWin = 7, uint32_t seed = 1337);
// Vectorpoint vs Humanoids: the player and squad - 1 AI soldiers (Vectorpoint, T) against 3 robots per member
// (Humanoids, CT), each robot with its own charging station.
GameState createStrikeMatch(int squad = 2, uint32_t seed = 1337, bool dogs = StrikeConfig::kDogs);
// Charging stations still standing (Vectorpoint vs Humanoids).
int strikeStationsLeft(const GameState& state);
// Where a station's robot stands to charge (just in front of it).
Vec3 strikeStationDock(const ChargeStation& s);
// Robot tactics (exposed for the tests): the nearest spot within reach of p that `enemyEye` cannot see, and a spot off
// to the side of `target` (as seen from p) that has a clear line to it.
bool strikeFindCover(const GameState& state, const Player& p, Vec3 enemyEye, Vec3& out);
bool strikeFlankPoint(const GameState& state, const Player& p, const Player& target, Vec3& out);
// Robots that have been fighting a target for a moment call it out to the idle robots within 25 m (run each live tick).
void strikeCallouts(GameState& state, float dt);
// Versus: `teamSize` a side (1..12); the humans listed take the first places on their teams, AI soldiers fill the rest.
struct VersusSlot {
    std::string name;
    Team team = Team::T;
};
GameState createVersusMatch(Objective objective, int teamSize, uint32_t seed, const std::vector<VersusSlot>& humans);
GameState createVersusMatch(Objective objective, int teamSize, uint32_t seed, Team humanTeam = Team::T);
// Interactive Tactical Firing Range: infinite reserve ammo, 10m/25m/45m static & strafing targets, live DPS telemetry.
GameState createFiringRangeMatch(uint32_t seed = 1337);
// One player's movement for one tick, with nothing else simulated: a network client predicting its own player.
void predictPlayerMove(GameState& state, Player& p, const PlayerInput& input, float dt);
// Lives a team still has in a Versus match: everyone not out, counting the life they are on and their respawns.
int versusLivesLeft(const GameState& state, Team team);
// perPlayer (a network host): one input per entry of state.players, used for every human; otherwise humanInput is theirs.
void tickMatch(GameState& state, float dt, const PlayerInput& humanInput, const std::vector<PlayerInput>* perPlayer = nullptr);
// Turns on the free arsenal and equips every player with it right away (and again each round).
void enableFreeArsenal(GameState& state);
// Practice mode helpers: infinite ammo/grenades, trajectory preview, rethrow last grenade, place enemy bot at aim point.
void enablePracticeMode(GameState& state);
std::vector<Vec3> predictGrenadeTrajectory(const GameMap& map, const Player& p, bool underhand, bool medium = false);
bool rethrowLastGrenade(GameState& state, Player& p);
bool placePracticeBot(GameState& state, const Player& p, float maxDist = 32.0f);
// Team A and Team B stay with their players when a Versus match's sides swap: call with the match being shown.
void syncTeamNames(const GameState& state);

// Helpers exposed for HUD / Renderer / Tests
Player* findPlayer(GameState& state, int id);
const Player* findPlayer(const GameState& state, int id);
Player* humanPlayer(GameState& state);
const Player* humanPlayer(const GameState& state);

Vec3 playerEyePos(const Player& p);
Vec3 playerChestPos(const Player& p);
float computeWeaponSpread(const Player& p);
bool isPlayerInBombSite(const GameMap& map, const Player& p, char& outLabel);
bool isInBuyZone(const Player& p);
bool canPlayerBuy(const GameState& state, const Player& p);
// Whether the weapon menu (B) can be used: with the free arsenal any time while alive (nothing is bought), else when
// buying is allowed.
bool canChooseWeapons(const GameState& state, const Player& p);
bool tryBuyWeapon(GameState& state, Player& p, WeaponId w);
bool tryBuyGear(GameState& state, Player& p, int gearType);
bool trySellWeapon(GameState& state, Player& p, WeaponId w);

// Magnetic compass & tactical HUD math helpers (shared by HUD & unit tests).
inline float yawToBearingDeg(float yawRad) {
    float deg = std::fmod(yawRad * (180.0f / kPi), 360.0f);
    if (deg < 0.0f) deg += 360.0f;
    if (deg >= 360.0f) deg -= 360.0f;
    return deg;
}

inline float bearingDeltaDeg(float targetDeg, float centerDeg) {
    float d = std::fmod(targetDeg - centerDeg + 540.0f, 360.0f) - 180.0f;
    return d;
}

inline const char* cardinalLabel(int deg) {
    int n = ((deg % 360) + 360) % 360;
    switch (n) {
    case 0:   return "N";
    case 45:  return "NE";
    case 90:  return "E";
    case 135: return "SE";
    case 180: return "S";
    case 225: return "SW";
    case 270: return "W";
    case 315: return "NW";
    default:  return nullptr;
    }
}

// Tactical Radial Quick-Wheel: maps virtual screen offset (dx right, dy down) to 8 clockwise wedges (0=Top..7=Top-Left), or -1 in deadzone.
inline int radialSectorFromOffset(float dx, float dy, float deadzonePx = 28.0f) {
    if (dx * dx + dy * dy < deadzonePx * deadzonePx) return -1;
    float ang = std::atan2(dx, -dy); // 0 = Top, +pi/2 = Right, pi = Bottom, -pi/2 = Left
    if (ang < 0.0f) ang += 2.0f * kPi;
    int sec = static_cast<int>(std::floor((ang + kPi * 0.125f) / (kPi * 0.25f))) % 8;
    return sec;
}

struct PodiumEntry {
    int playerId = -1;
    int rank = 0; // 0 = #1 MVP (center), 1 = #2 (left), 2 = #3 (right)
    const char* award = "MATCH MVP";
};

inline std::vector<PodiumEntry> rankMatchPodium(const GameState& state) {
    std::vector<const Player*> pool;
    pool.reserve(state.players.size());
    for (const Player& p : state.players) {
        if (state.matchDraw || p.team == state.matchWinner) pool.push_back(&p);
    }
    if (pool.empty()) {
        for (const Player& p : state.players) pool.push_back(&p);
    }
    std::sort(pool.begin(), pool.end(), [](const Player* a, const Player* b) {
        if (a->score != b->score) return a->score > b->score;
        if (a->kills != b->kills) return a->kills > b->kills;
        if (a->deaths != b->deaths) return a->deaths < b->deaths;
        return a->id < b->id;
    });
    std::vector<PodiumEntry> out;
    const size_t n = std::min<size_t>(3, pool.size());
    out.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        const Player* p = pool[i];
        const char* title = "MATCH MVP";
        if (i == 1) {
            title = (p->kills >= 3) ? "SHARPSHOOTER" : (p->assists >= 2 ? "TACTICIAN" : "VANGUARD");
        } else if (i == 2) {
            title = (p->deaths == 0) ? "UNTOUCHABLE" : (p->assists >= 1 ? "WINGMAN" : "SPECIALIST");
        }
        out.push_back({p->id, static_cast<int>(i), title});
    }
    return out;
}

// Analytical 2-bone stair/slope Foot IK adjustment helper (shared by character grounding & unit tests).
struct FootIkSolution {
    float pelvisDrop = 0.0f;    // >= 0 downward shift of pelvis so lower foot stays planted without hyperextension
    float footDeltaY[2]{};      // clamped vertical target offset for left [0] / right [1] foot
    float kneeBendRad[2]{};     // analytical knee flexion angle (radians >= 0) satisfying exact thigh/shin lengths
};

inline FootIkSolution computeFootIkGroundAdjustment(float leftGroundY, float rightGroundY,
                                                    float upperLen = 0.44f, float lowerLen = 0.43f,
                                                    float maxStepM = 0.36f) {
    FootIkSolution sol;
    const float u = std::max(0.10f, upperLen);
    const float l = std::max(0.10f, lowerLen);
    const float maxReach = (u + l) * 0.992f;
    const float minReach = std::fabs(u - l) + 0.08f;
    sol.footDeltaY[0] = clampf(leftGroundY, -maxStepM, maxStepM);
    sol.footDeltaY[1] = clampf(rightGroundY, -maxStepM, maxStepM);
    // Drop pelvis to follow the lower foot (e.g. descending step or straddling a curb) so leg never stretches past reach.
    const float minFoot = std::min(sol.footDeltaY[0], sol.footDeltaY[1]);
    sol.pelvisDrop = std::max(0.0f, -minFoot);
    const float baseHipH = maxReach * 0.965f;
    for (int i = 0; i < 2; ++i) {
        const float hipToAnkle = clampf((baseHipH - sol.pelvisDrop) - sol.footDeltaY[i], minReach, maxReach);
        const float cosKnee = clampf((u * u + l * l - hipToAnkle * hipToAnkle) / (2.0f * u * l), -1.0f, 1.0f);
        sol.kneeBendRad[i] = kPi - std::acos(cosKnee); // 0 = fully straight, > 0 = flexed knee
    }
    return sol;
}

// Helper to cleanly push an in-game All/Team chat message (sanitized ASCII, capped history).
void pushChatMessage(GameState& state, const std::string& sender, Team team, bool teamOnly, const std::string& text);

// 7-segment LED bitmask (bits 0..6 = top, top-right, bottom-right, bottom, bottom-left, top-left, middle) for 3D Stat-Tracker.
inline uint8_t statTrackerSevenSeg(int digit) {
    static constexpr uint8_t kSegs[10] = {
        0x3F, // 0
        0x06, // 1
        0x5B, // 2
        0x4F, // 3
        0x66, // 4
        0x6D, // 5
        0x7D, // 6
        0x07, // 7
        0x7F, // 8
        0x6F, // 9
    };
    return (digit >= 0 && digit <= 9) ? kSegs[digit] : 0;
}

struct NearMissSample {
    bool hit = false;
    float dist = 999.0f;
    float side = 0.0f; // -1 left, +1 right relative to camera right vector
    Vec3 closest{};
};

// Detects supersonic near-misses when an enemy bullet passes close to the viewer's head without striking them.
inline NearMissSample computeBulletNearMiss(const Vec3& rayStart, const Vec3& rayEnd, const Vec3& eye, const Vec3& camRight,
                                            float radius = 2.2f) {
    NearMissSample out;
    const Vec3 seg = rayEnd - rayStart;
    const float segLen = length(seg);
    if (segLen < 3.5f) return out;
    const Vec3 dir = seg / segLen;
    const float proj = dot(eye - rayStart, dir);
    if (proj < 0.6f || proj > segLen - 0.25f) return out;
    const Vec3 closest = rayStart + dir * proj;
    const Vec3 off = closest - eye;
    const float d = length(off);
    if (d < 0.12f || d > radius) return out;
    out.hit = true;
    out.dist = d;
    out.side = dot(off, camRight) >= 0.0f ? 1.0f : -1.0f;
    out.closest = closest;
    return out;
}

} // namespace us
