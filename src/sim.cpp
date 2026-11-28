#include "sim.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace us {

static const char* kBotNamesT[] = {"Viper", "Kestrel", "Sable", "Raze", "Onyx", "Ember",
                                   "Drift", "Flint",   "Harrow", "Jinx", "Lark", "Mako"};
static const char* kBotNamesCT[] = {"Ward", "Bishop", "Rook", "Vance", "Cross", "Knox",
                                    "Hale", "Stone",  "Pike", "Quill", "Tate",  "Brandt"};
static int vSide(Team t) { return t == Team::T ? 0 : 1; }

// Vectorpoint vs Humanoids (the section at the end of this file).
struct StrikeOrder {
    Vec3 goal{};
    bool stationAim = false; // shoot / throw at a station (no enemy in sight)
    Vec3 stationPoint{};
    bool throwHe = false;
    bool hold = false;       // stay put (charging, shooting a station)
    bool noSprint = false;   // patrolling: walk
    bool look = false;       // with no enemy in sight, look at lookPoint (docked, waiting on patrol)
    Vec3 lookPoint{};
    bool moveFiring = false; // keep walking to goal while fighting (to cover, to a flank) instead of stopping to shoot
    bool plant = false;      // Versus: plant the bomb on reaching the site
    bool defuse = false;     // Versus: defuse the bomb on reaching it
    float pushPast = 0.0f;   // Versus: keep running for the objective past enemies further away than this (0: fight them)
};
static void strikeSetup(GameState& state);
static void strikeTick(GameState& state, float dt);
static void strikeCollide(GameState& state);
static void strikeOnDeath(GameState& state, Player& victim);
static int strikeRayStation(const GameState& state, Vec3 origin, Vec3 dir, float maxT, float& outT, Vec3& outNormal);
static void strikeDamageStation(GameState& state, int stationId, float dmg, Player* attacker);
static void strikeGrenadeBlast(GameState& state, const ActiveGrenade& g);
static void strikeGrenadeBounce(GameState& state, ActiveGrenade& g);
static float strikeSpeedMul(const GameState& state, const Player& p);
static StrikeOrder strikeBotOrder(GameState& state, Player& p, bool visible, const Player* target, float dt);
static void robotCallouts(GameState& state, float dt);
static void versusOnDeath(GameState& state, Player& victim, const Player* attacker);
static void versusTick(GameState& state, float dt);
static bool versusMatchDecided(GameState& state);
static StrikeOrder versusBotOrder(GameState& state, Player& p, bool visible, const Player* target, float dt);
void strikeCallouts(GameState& state, float dt) { robotCallouts(state, dt); }

Player* findPlayer(GameState& state, int id) {
    for (auto& p : state.players) {
        if (p.id == id) return &p;
    }
    return nullptr;
}

const Player* findPlayer(const GameState& state, int id) {
    for (const auto& p : state.players) {
        if (p.id == id) return &p;
    }
    return nullptr;
}

Player* humanPlayer(GameState& state) {
    if (state.localId >= 0)
        if (Player* me = findPlayer(state, state.localId)) return me;
    for (auto& p : state.players) {
        if (p.human) return &p;
    }
    return nullptr;
}

const Player* humanPlayer(const GameState& state) {
    if (state.localId >= 0)
        if (const Player* me = findPlayer(state, state.localId)) return me;
    for (const auto& p : state.players) {
        if (p.human) return &p;
    }
    return nullptr;
}

Vec3 playerEyePos(const Player& p) {
    if (p.dog) { // the turret gun's bore, on the turret's axis
        const Vec3 f = anglesToDir(p.bodyYaw, 0.0f) * StrikeConfig::kDogTurret;
        return {p.pos.x + f.x, p.pos.y + StrikeConfig::kDogEye, p.pos.z + f.z};
    }
    const float standCrouchEye = lerpf(MatchConfig::kStandEye, MatchConfig::kCrouchEye, p.duck);
    const float ey = lerpf(standCrouchEye, MatchConfig::kProneEye, p.prone) - 0.045f * std::fabs(p.lean) + p.stepSmooth;
    const float rx = std::cos(p.yaw), rz = -std::sin(p.yaw); // character right (+X in engine axes)
    const float lat = 0.34f * p.lean;
    return {p.pos.x + rx * lat, p.pos.y + ey, p.pos.z + rz * lat};
}

static float playerHullHeight(const Player& p) {
    if (p.dog) return StrikeConfig::kDogHeight;
    const float standCrouchH = lerpf(MatchConfig::kStandHeight, MatchConfig::kCrouchHeight, p.duck);
    return lerpf(standCrouchH, MatchConfig::kProneHeight, p.prone);
}

Vec3 playerChestPos(const Player& p) {
    if (p.dog) return {p.pos.x, p.pos.y + StrikeConfig::kDogChest, p.pos.z};
    return {p.pos.x, p.pos.y + playerHullHeight(p) * 0.68f, p.pos.z};
}

bool isPlayerInBombSite(const GameMap& map, const Player& p, char& outLabel) {
    for (const auto& s : map.sites) {
        float d = std::hypot(p.pos.x - s.x, p.pos.z - s.z);
        if (d <= s.radius && std::fabs(p.pos.y - s.y) <= 1.25f) {
            outLabel = s.label;
            return true;
        }
    }
    return false;
}

bool isInBuyZone(const Player& p) {
    const GameMap& map = getGameMap();
    const auto& spawns = (p.team == Team::T) ? map.spawnsT : map.spawnsCT;
    for (const auto& sp : spawns) {
        if (std::hypot(p.pos.x - sp.x, p.pos.z - sp.z) <= MatchConfig::kBuyZoneRadius) return true;
    }
    return false;
}

bool canPlayerBuy(const GameState& state, const Player& p) {
    if (!p.alive) return false;
    if (state.phase == Phase::Freeze) return true;
    return state.phase == Phase::Live && state.roundElapsed < MatchConfig::kBuyTime && isInBuyZone(p);
}

bool canChooseWeapons(const GameState& state, const Player& p) {
    if (state.freeArsenal) return p.alive && state.phase != Phase::MatchOver;
    return canPlayerBuy(state, p);
}

// The pistol slot (UspS id, a built-in stand-in model for now) is the only pistol in play: both sides start with it.
static WeaponId defaultPistolFor(Team) { return WeaponId::UspS; }

// The gun the player spawns holding on either side until one is picked in the weapon menu (the main menu's WEAPON row
// picks it for the match): the M4A1-S. The SG 553 and SCAR-20 are still owned and one press of 1 away.
static constexpr WeaponId kPlayerStartRifle = WeaponId::M4A4;

static int wIdx(WeaponId w) { return static_cast<int>(w); }

// The bots spread over the six primaries (one or two snipers a match).
static constexpr WeaponId kBotGuns[] = {WeaponId::M4A4, WeaponId::Sg553, WeaponId::M4A1S, WeaponId::Mp9, WeaponId::Mac10, WeaponId::Awp};

// The AI soldiers filling places in a Versus match. Measured over batches of full matches: at full strength a 12-a-side
// team spent all its lives in about a minute, before either side could do anything with the objective.
struct VersusBot {
    static constexpr float kReaction = 1.35f;     // slower to react...
    static constexpr float kAimError = 1.5f;      // ... further off on first sight...
    static constexpr float kAimSettle = 1.3f;     // ... and slower to settle on the target (the classic bots: 2.2)
    static constexpr float kBurstGap = 1.5f;      // longer pauses between bursts
    static constexpr float kShotSpread = 0.02f;   // radians added to every shot: more misses the further the target
    static constexpr float kDamage = 0.6f;        // of a player's damage with the same gun
    static constexpr float kFlagPushPast = 9.0f;  // a flag runner only stops for enemies this close
    static constexpr float kRetakePushPast = 18.0f; // running to a planted bomb: the same
    static constexpr float kHuntPushPast = 28.0f; // team points: close to this range before opening fire (no long stand-offs)
    static constexpr float kAttackMargin = 2.0f;  // seconds on top of the walking-time difference before attacking a site
};

static bool ownsWeapon(const std::vector<WeaponId>& v, WeaponId w) { return std::find(v.begin(), v.end(), w) != v.end(); }

// Arsenal: remember the ammo of the gun leaving the hand so switching back to it restores it.
static void stashSlotAmmo(Player& p, WeaponSlot slot) {
    if (!p.arsenal) return;
    if (slot == WeaponSlot::Primary && p.primary != WeaponId::None) {
        p.stashMag[wIdx(p.primary)] = p.primaryMag;
        p.stashReserve[wIdx(p.primary)] = p.primaryReserve;
    } else if (slot == WeaponSlot::Secondary && p.secondary != WeaponId::None) {
        p.stashMag[wIdx(p.secondary)] = p.secondaryMag;
        p.stashReserve[wIdx(p.secondary)] = p.secondaryReserve;
    }
}

// Arsenal: put an owned gun in its slot with that gun's own stashed ammo.
static void loadArsenalWeapon(Player& p, WeaponId w) {
    const WeaponSpec& spec = getWeaponSpec(w);
    if (spec.slot == WeaponSlot::Primary) {
        stashSlotAmmo(p, WeaponSlot::Primary);
        p.primary = w;
        p.primaryMag = p.stashMag[wIdx(w)];
        p.primaryReserve = p.stashReserve[wIdx(w)];
    } else if (spec.slot == WeaponSlot::Secondary) {
        stashSlotAmmo(p, WeaponSlot::Secondary);
        p.secondary = w;
        p.secondaryMag = p.stashMag[wIdx(w)];
        p.secondaryReserve = p.stashReserve[wIdx(w)];
    }
    p.reloadLeft = 0.0f;
    p.scopeLevel = 0;
    p.reScopeLevel = 0;
}

// The standard kit for every player: one rifle, one pistol, the knife, one HE and one smoke grenade, armour and a kit (CT),
// all with full ammo.
static void grantArsenal(Player& p) {
    p.arsenal = true;
    p.ownedPrimaries.clear();
    p.ownedSecondaries.clear();
    for (int i = 1; i < static_cast<int>(WeaponId::Count); ++i) {
        const WeaponSpec& spec = getWeaponSpec(static_cast<WeaponId>(i));
        p.stashMag[i] = spec.magSize;
        p.stashReserve[i] = spec.reserveMax;
    }
    // Survivors keep what they hold; after a death the gun picked in the weapon menu comes back.
    WeaponId prim = inArsenal(p.primary) ? p.primary : WeaponId::None;
    if (prim == WeaponId::None && inArsenal(p.loadoutPrimary)) prim = p.loadoutPrimary;
    if (p.dog) prim = WeaponId::M4A4; // a robot dog: its turret rifle, nothing else
    if (prim == WeaponId::None) {
        if (p.human) prim = kPlayerStartRifle;
        else prim = kBotGuns[p.id % 6];
    }
    WeaponId sec = inArsenal(p.secondary)          ? p.secondary
                   : inArsenal(p.loadoutSecondary) ? p.loadoutSecondary
                                                   : defaultPistolFor(p.team);
    // Every player (human and bot alike) carries only their 1 chosen rifle, 1 chosen handgun, knife, and grenades.
    p.ownedPrimaries = {prim};
    p.ownedSecondaries = {sec};
    p.primary = WeaponId::None;
    p.secondary = WeaponId::None;
    loadArsenalWeapon(p, prim);
    loadArsenalWeapon(p, sec);
    p.grenades = {WeaponId::HeGrenade, WeaponId::SmokeGrenade};
    if (p.human) // and every grenade: frag, flashbang, smoke and the side's fire bomb
        p.grenades = {WeaponId::HeGrenade, WeaponId::Flashbang, WeaponId::SmokeGrenade,
                      p.team == Team::T ? WeaponId::Molotov : WeaponId::Incendiary};
    p.activeGrenadeIdx = 0;
    p.hasKnife = true;
    if (p.dog) {
        p.grenades.clear();
        p.hasKnife = false;
        p.stashReserve[static_cast<int>(prim)] = p.primaryReserve = getWeaponSpec(prim).reserveMax * 3;
    }
    p.armor = 100.0f;
    p.helmet = true;
    if (p.team == Team::CT) p.defuseKit = true;
    p.activeSlot = WeaponSlot::Primary;
}

// Arsenal: pressing a weapon's slot key again moves to the next owned gun in that slot.
static bool cycleArsenalSlot(Player& p, WeaponSlot slot) {
    if (!p.arsenal || p.activeSlot != slot) return false;
    std::vector<WeaponId>& list = slot == WeaponSlot::Primary ? p.ownedPrimaries : p.ownedSecondaries;
    if (list.size() < 2) return false;
    WeaponId cur = slot == WeaponSlot::Primary ? p.primary : p.secondary;
    auto it = std::find(list.begin(), list.end(), cur);
    size_t next = it == list.end() ? 0 : (static_cast<size_t>(it - list.begin()) + 1) % list.size();
    loadArsenalWeapon(p, list[next]);
    return true;
}

static void giveWeaponToPlayer(Player& p, WeaponId w, int customMag = -1, int customReserve = -1) {
    const WeaponSpec& spec = getWeaponSpec(w);
    int mag = (customMag >= 0) ? customMag : spec.magSize;
    int res = (customReserve >= 0) ? customReserve : spec.reserveMax;
    if (p.arsenal && (spec.slot == WeaponSlot::Primary || spec.slot == WeaponSlot::Secondary)) {
        // One gun per slot: picking a gun up replaces the current one in that slot.
        stashSlotAmmo(p, spec.slot);
        std::vector<WeaponId>& list = spec.slot == WeaponSlot::Primary ? p.ownedPrimaries : p.ownedSecondaries;
        list = {w};
    }

    if (spec.slot == WeaponSlot::Primary) {
        p.primary = w;
        p.primaryMag = mag;
        p.primaryReserve = res;
        p.activeSlot = WeaponSlot::Primary;
    } else if (spec.slot == WeaponSlot::Secondary) {
        p.secondary = w;
        p.secondaryMag = mag;
        p.secondaryReserve = res;
        if (p.primary == WeaponId::None) p.activeSlot = WeaponSlot::Secondary;
    } else if (spec.slot == WeaponSlot::Grenade) {
        if (p.grenades.size() < 4) {
            if (w == WeaponId::Flashbang) {
                int flashes = 0;
                for (auto g : p.grenades) if (g == WeaponId::Flashbang) ++flashes;
                if (flashes < 2) p.grenades.push_back(w);
            } else {
                bool exists = false;
                for (auto g : p.grenades) if (g == w) exists = true;
                if (!exists) p.grenades.push_back(w);
            }
        }
    } else if (spec.slot == WeaponSlot::Bomb) {
        p.hasC4 = true;
    }
}

static int* activeMagPtr(Player& p) {
    if (p.activeSlot == WeaponSlot::Primary) return &p.primaryMag;
    if (p.activeSlot == WeaponSlot::Secondary) return &p.secondaryMag;
    return nullptr;
}

static int* activeReservePtr(Player& p) {
    if (p.activeSlot == WeaponSlot::Primary) return &p.primaryReserve;
    if (p.activeSlot == WeaponSlot::Secondary) return &p.secondaryReserve;
    return nullptr;
}

static void dropSlotWeapon(GameState& state, Player& p, WeaponSlot slot, bool throwForward) {
    Vec3 forward = anglesToDir(p.yaw, p.pitch);
    Vec3 dropPos = playerEyePos(p);
    if (!throwForward) {
        dropPos = {p.pos.x, p.pos.y + 0.6f, p.pos.z};
    }

    if (slot == WeaponSlot::Primary && p.primary != WeaponId::None) {
        DroppedItem item;
        item.id = state.nextEntityId++;
        item.weapon = p.primary;
        item.mag = p.primaryMag;
        item.reserve = p.primaryReserve;
        item.pos = dropPos;
        item.vel = throwForward ? (forward * 6.5f + Vec3{0, 2.0f, 0}) : Vec3{(state.rng.nextFloat() - 0.5f) * 2.0f, 2.2f, (state.rng.nextFloat() - 0.5f) * 2.0f};
        item.pickupCooldown = throwForward ? 0.65f : 0.2f;
        state.drops.push_back(item);
        WeaponId dropped = p.primary;
        p.primary = WeaponId::None;
        p.primaryMag = 0;
        p.primaryReserve = 0;
        p.scopeLevel = 0;
        p.reScopeLevel = 0;
        p.reloadLeft = 0.0f;
        if (p.arsenal) {
            // The dropped gun leaves the arsenal; the next owned primary comes up in its place.
            p.ownedPrimaries.erase(std::remove(p.ownedPrimaries.begin(), p.ownedPrimaries.end(), dropped), p.ownedPrimaries.end());
            if (!p.ownedPrimaries.empty()) loadArsenalWeapon(p, p.ownedPrimaries.front());
        }
        if (p.activeSlot == WeaponSlot::Primary && p.primary == WeaponId::None) {
            p.activeSlot = (p.secondary != WeaponId::None) ? WeaponSlot::Secondary : WeaponSlot::Knife;
        }
    } else if (slot == WeaponSlot::Secondary && p.secondary != WeaponId::None) {
        DroppedItem item;
        item.id = state.nextEntityId++;
        item.weapon = p.secondary;
        item.mag = p.secondaryMag;
        item.reserve = p.secondaryReserve;
        item.pos = dropPos;
        item.vel = throwForward ? (forward * 6.5f + Vec3{0, 2.0f, 0}) : Vec3{(state.rng.nextFloat() - 0.5f) * 2.0f, 2.2f, (state.rng.nextFloat() - 0.5f) * 2.0f};
        item.pickupCooldown = throwForward ? 0.65f : 0.2f;
        state.drops.push_back(item);
        WeaponId dropped = p.secondary;
        p.secondary = WeaponId::None;
        p.secondaryMag = 0;
        p.secondaryReserve = 0;
        p.reloadLeft = 0.0f;
        if (p.arsenal) {
            p.ownedSecondaries.erase(std::remove(p.ownedSecondaries.begin(), p.ownedSecondaries.end(), dropped),
                                     p.ownedSecondaries.end());
            if (!p.ownedSecondaries.empty()) loadArsenalWeapon(p, p.ownedSecondaries.front());
        }
        if (p.activeSlot == WeaponSlot::Secondary && p.secondary == WeaponId::None) {
            p.activeSlot = (p.primary != WeaponId::None) ? WeaponSlot::Primary : WeaponSlot::Knife;
        }
    } else if (slot == WeaponSlot::Bomb && p.hasC4) {
        p.hasC4 = false;
        state.bomb.state = BombState::Dropped;
        state.bomb.carrierId = -1;
        state.bomb.plantProgress = 0.0f;
        state.bomb.dropperId = throwForward ? p.id : -1;
        state.bomb.dropCooldown = throwForward ? 0.85f : 0.0f;
        state.bomb.pos = throwForward ? (p.pos + Vec3{forward.x * 1.1f, 0.0f, forward.z * 1.1f}) : p.pos;
        const GameMap& map = getGameMap();
        Vec2 res = resolvePlayerXZ(map, state.bomb.pos.x, state.bomb.pos.z, p.pos.y, 0.5f, 0.35f);
        state.bomb.pos.x = res.x;
        state.bomb.pos.z = res.z;
        state.bomb.pos.y = sampleSupportY(map, res.x, res.z, 0.35f, p.pos.y + 0.4f);
        if (p.activeSlot == WeaponSlot::Bomb) {
            p.activeSlot = (p.primary != WeaponId::None) ? WeaponSlot::Primary : (p.secondary != WeaponId::None ? WeaponSlot::Secondary : WeaponSlot::Knife);
        }
    }
}

bool tryBuyWeapon(GameState& state, Player& p, WeaponId w) {
    if (p.arsenal) {
        // Nothing costs money: the loadout window swaps the gun carried in that slot (one rifle, one pistol) for a fresh
        // one, and it becomes the gun this player respawns with.
        const WeaponSpec& s = getWeaponSpec(w);
        if (s.slot != WeaponSlot::Primary && s.slot != WeaponSlot::Secondary) return false;
        std::vector<WeaponId>& list = s.slot == WeaponSlot::Primary ? p.ownedPrimaries : p.ownedSecondaries;
        if (!ownsWeapon(list, w)) {
            list = {w};
            p.stashMag[wIdx(w)] = s.magSize;
            p.stashReserve[wIdx(w)] = s.reserveMax;
        }
        loadArsenalWeapon(p, w);
        (s.slot == WeaponSlot::Primary ? p.loadoutPrimary : p.loadoutSecondary) = w;
        p.activeSlot = s.slot;
        return true;
    }
    if (!canPlayerBuy(state, p)) return false;
    if (!weaponAllowedForTeam(w, p.team)) return false;
    const WeaponSpec& spec = getWeaponSpec(w);
    if (spec.price <= 0) return false;

    if (spec.slot == WeaponSlot::Grenade) {
        if (p.grenades.size() >= 4) return false;
        if (w == WeaponId::Flashbang) {
            int f = 0;
            for (auto g : p.grenades) if (g == WeaponId::Flashbang) ++f;
            if (f >= 2) return false;
        } else {
            for (auto g : p.grenades) if (g == w) return false;
        }
        if (p.money < spec.price) return false;
        p.money -= spec.price;
        giveWeaponToPlayer(p, w);
        p.boughtThisRound.push_back({w, spec.price});
        return true;
    }

    if (spec.slot == WeaponSlot::Primary) {
        if (p.primary == w) return false;
        if (p.money < spec.price) return false;
        if (p.primary != WeaponId::None) {
            // Refund if bought this round, else drop on floor
            bool refunded = false;
            for (auto it = p.boughtThisRound.begin(); it != p.boughtThisRound.end(); ++it) {
                if (it->first == p.primary) {
                    p.money = std::min(MatchConfig::kMaxMoney, p.money + it->second);
                    p.boughtThisRound.erase(it);
                    p.primary = WeaponId::None;
                    refunded = true;
                    break;
                }
            }
            if (!refunded) dropSlotWeapon(state, p, WeaponSlot::Primary, false);
        }
        if (p.money < spec.price) return false;
        p.money -= spec.price;
        giveWeaponToPlayer(p, w);
        p.boughtThisRound.push_back({w, spec.price});
        return true;
    }

    if (spec.slot == WeaponSlot::Secondary) {
        if (p.secondary == w) return false;
        if (p.money < spec.price) return false;
        if (p.secondary != WeaponId::None) {
            bool refunded = false;
            for (auto it = p.boughtThisRound.begin(); it != p.boughtThisRound.end(); ++it) {
                if (it->first == p.secondary) {
                    p.money = std::min(MatchConfig::kMaxMoney, p.money + it->second);
                    p.boughtThisRound.erase(it);
                    p.secondary = WeaponId::None;
                    refunded = true;
                    break;
                }
            }
            if (!refunded && p.secondary != defaultPistolFor(p.team)) {
                dropSlotWeapon(state, p, WeaponSlot::Secondary, false);
            }
        }
        p.money -= spec.price;
        giveWeaponToPlayer(p, w);
        p.boughtThisRound.push_back({w, spec.price});
        return true;
    }
    return false;
}

bool tryBuyGear(GameState& state, Player& p, int gearType) {
    if (!canPlayerBuy(state, p)) return false;
    if (gearType == 1) { // Kevlar
        if (p.armor >= 100.0f) return false;
        int cost = MatchConfig::kKevlarPrice;
        if (p.money < cost) return false;
        p.money -= cost;
        p.armor = 100.0f;
        return true;
    }
    if (gearType == 2) { // Kevlar + Helmet
        if (p.helmet && p.armor >= 100.0f) return false;
        int cost = (p.armor >= 100.0f) ? MatchConfig::kHelmetUpgradePrice : MatchConfig::kHelmetFullPrice;
        if (p.money < cost) return false;
        p.money -= cost;
        p.armor = 100.0f;
        p.helmet = true;
        return true;
    }
    if (gearType == 3) { // Defuse Kit
        if (p.team != Team::CT || p.defuseKit) return false;
        if (p.money < MatchConfig::kDefuseKitPrice) return false;
        p.money -= MatchConfig::kDefuseKitPrice;
        p.defuseKit = true;
        return true;
    }
    return false;
}

bool trySellWeapon(GameState& state, Player& p, WeaponId w) {
    if (!canPlayerBuy(state, p)) return false;
    for (auto it = p.boughtThisRound.rbegin(); it != p.boughtThisRound.rend(); ++it) {
        if (it->first == w) {
            p.money = std::min(MatchConfig::kMaxMoney, p.money + it->second);
            const WeaponSpec& spec = getWeaponSpec(w);
            if (spec.slot == WeaponSlot::Primary && p.primary == w) {
                p.primary = WeaponId::None;
                p.primaryMag = 0;
                p.primaryReserve = 0;
                if (p.activeSlot == WeaponSlot::Primary) {
                    p.activeSlot = (p.secondary != WeaponId::None) ? WeaponSlot::Secondary : WeaponSlot::Knife;
                }
            } else if (spec.slot == WeaponSlot::Secondary && p.secondary == w) {
                p.secondary = defaultPistolFor(p.team);
                const WeaponSpec& def = getWeaponSpec(p.secondary);
                p.secondaryMag = def.magSize;
                p.secondaryReserve = def.reserveMax;
            } else if (spec.slot == WeaponSlot::Grenade) {
                for (size_t i = 0; i < p.grenades.size(); ++i) {
                    if (p.grenades[i] == w) {
                        p.grenades.erase(p.grenades.begin() + i);
                        if (p.grenades.empty() && p.activeSlot == WeaponSlot::Grenade) {
                            p.activeSlot = (p.primary != WeaponId::None) ? WeaponSlot::Primary : WeaponSlot::Secondary;
                        }
                        break;
                    }
                }
            }
            p.boughtThisRound.erase(std::next(it).base());
            return true;
        }
    }
    return false;
}

static void botBuyLoadout(GameState& state, Player& p) {
    if (!p.alive) return;
    // Smart economy: full buy >= 3900, force/half buy 2100..3899, eco < 2100
    if (p.primary != WeaponId::None) {
        // Already survived with a primary! Top up armor & utility
        tryBuyGear(state, p, 2);
        if (p.team == Team::CT) tryBuyGear(state, p, 3);
        tryBuyWeapon(state, p, WeaponId::SmokeGrenade);
        tryBuyWeapon(state, p, WeaponId::Flashbang);
        tryBuyWeapon(state, p, WeaponId::HeGrenade);
        p.activeSlot = WeaponSlot::Primary;
        return;
    }

    // Only the guns in play (kArsenalGuns): the SCAR-20 for the side's sniper, otherwise the side's rifle - SG 553 (T),
    // M4A1-S (CT), or the other one for some bots on either side. The USP-S they spawn with is the eco gun.
    bool sniper = (p.id % 5 == 0);
    WeaponId rifle = WeaponId::M4A4;
    if (sniper && p.money >= 5650) {
        tryBuyGear(state, p, 2);
        tryBuyWeapon(state, p, WeaponId::M4A4);
        if (p.team == Team::CT) tryBuyGear(state, p, 3);
        tryBuyWeapon(state, p, WeaponId::SmokeGrenade);
    } else if (p.money >= 3800) {
        tryBuyGear(state, p, 2);
        tryBuyWeapon(state, p, rifle);
        if (p.team == Team::CT) tryBuyGear(state, p, 3);
        tryBuyWeapon(state, p, WeaponId::SmokeGrenade);
        tryBuyWeapon(state, p, WeaponId::Flashbang);
        tryBuyWeapon(state, p, WeaponId::HeGrenade);
    } else if (p.money >= 2900) {
        // Force buy: the cheapest rifle, no armour.
        tryBuyWeapon(state, p, WeaponId::M4A4);
        tryBuyWeapon(state, p, WeaponId::Flashbang);
    } else if (p.money >= 2250) {
        tryBuyGear(state, p, 1);
        if (p.team == Team::CT && p.money >= 400) tryBuyGear(state, p, 3);
        tryBuyWeapon(state, p, WeaponId::Flashbang);
    }

    p.activeSlot = (p.primary != WeaponId::None) ? WeaponSlot::Primary : WeaponSlot::Secondary;
}

static void stripPlayerForDeath(Player& p) {
    p.primary = WeaponId::None;
    p.primaryMag = 0;
    p.primaryReserve = 0;
    p.secondary = (p.arsenal && inArsenal(p.loadoutSecondary)) ? p.loadoutSecondary : defaultPistolFor(p.team);
    const WeaponSpec& def = getWeaponSpec(p.secondary);
    p.secondaryMag = def.magSize;
    p.secondaryReserve = def.reserveMax;
    p.grenades.clear();
    p.hasC4 = false;
    p.armor = 0.0f;
    p.helmet = false;
    p.defuseKit = false;
    p.activeSlot = WeaponSlot::Secondary;
}

static void assignBombCarrier(GameState& state) {
    for (auto& p : state.players) p.hasC4 = false;
    std::vector<Player*> ts;
    for (auto& p : state.players) {
        if (p.alive && p.team == Team::T) ts.push_back(&p);
    }
    Player* carrier = nullptr;
    for (auto* p : ts) {
        if (p->human) { carrier = p; break; }
    }
    if (!carrier && !ts.empty()) {
        carrier = ts[state.rng.nextU32() % ts.size()];
    }
    state.bomb = BombInfo{};
    if (carrier) {
        carrier->hasC4 = true;
        state.bomb.state = BombState::Carried;
        state.bomb.carrierId = carrier->id;
        state.bomb.pos = carrier->pos;
    } else {
        state.bomb.state = BombState::Dropped;
    }
}

static void beginRound(GameState& state, bool forceResetLoadouts) {
    const GameMap& map = getGameMap();
    state.round += 1;
    state.phase = Phase::Freeze;
    state.phaseTime = state.mode == GameMode::Versus ? VersusConfig::kStartTime : MatchConfig::kFreezeTime;
    state.bombPlantedThisRound = false;
    state.drops.clear();
    state.corpseLoot.clear();
    state.grenades.clear();
    state.smokes.clear();
    state.fires.clear();
    state.doors.clear();
    state.drums.clear();
    state.brokenLights.clear();
    state.boxHealth.clear();
    resetActiveMapBroken();
    state.roundCallSite = state.rng.nextInt(0, 1);

    int tIdx = 0;
    int ctIdx = 0;
    for (auto& p : state.players) {
        if (state.mode == GameMode::Versus) {
            p.respawnTimer = -1.0f;
            if (p.outOfLives) { // no respawns left: sits out the rest of the match
                p.alive = false;
                p.health = 0.0f;
                p.hasC4 = false;
                continue;
            }
        }
        bool died = !p.alive;
        if (died || forceResetLoadouts) {
            stripPlayerForDeath(p);
        } else {
            p.hasC4 = false;
            if (p.secondary == WeaponId::None) {
                p.secondary = (p.arsenal && inArsenal(p.loadoutSecondary)) ? p.loadoutSecondary : defaultPistolFor(p.team);
                const WeaponSpec& def = getWeaponSpec(p.secondary);
                p.secondaryMag = def.magSize;
                p.secondaryReserve = def.reserveMax;
            }
        }
        if (state.freeArsenal) grantArsenal(p);
        p.alive = true;
        p.health = 100.0f;
        p.vel = {};
        p.speed = 0.0f;
        p.grounded = true;
        p.crouch = false;
        p.isProne = false;
        p.wantProne = false;
        p.proneLatch = false;
        p.duck = 0.0f;
        p.duckSpeed = 1.0f;
        p.prevWantDuck = false;
        p.prone = 0.0f;
        p.stamina = 0.0f;
        p.stepSmooth = 0.0f;
        p.jumpBuffer = 0.0f;
        p.airDucked = false;
        p.lean = 0.0f;
        p.prevLean = 0.0f;
        p.cornerSlice = 0.0f;
        p.prevCornerSlice = 0.0f;
        p.mantling = false;
        p.mantleT = 0.0f;
        p.suppression = 0.0f;
        p.walking = false;
        p.sprinting = false;
        p.tacSprint = false;
        p.tacStamina = 1.0f;
        p.sprintTapWindow = 0.0f;
        p.prevSprintInp = false;
        p.sprintRecover = 0.0f;
        p.sliding = false;
        p.slideTimer = 0.0f;
        p.slideCooldown = 0.0f;
        p.slideDir = {};
        p.moveState = CombatMovementState::Idle;
        p.scopeLevel = 0;
        p.reScopeLevel = 0;
        p.reloadLeft = 0.0f;
        p.shootCooldown = 0.0f;
        p.fireLatch = false;
        p.altFireLatch = false;
        p.recoilShots = 0;
        p.recoilResetTimer = 0.0f;
        p.fireInaccuracy = 0.0f;
        p.landInaccuracy = 0.0f;
        p.aimPunchPitch = 0.0f;
        p.aimPunchYaw = 0.0f;
        p.tagTimer = 0.0f;
        p.tagStrength = 0.0f;
        p.spottedTimer = 0.0f;
        p.blindTimer = 0.0f;
        p.boughtThisRound.clear();
        std::fill(std::begin(p.damageDealtTo), std::end(p.damageDealtTo), 0.0f);
        for (int i = 0; i < kMaxPlayerSlots; ++i) {
            for (int g = 0; g < 5; ++g) {
                p.lifeTakenFrom[i][g] = {};
                p.lifeDealtTo[i][g] = {};
            }
        }
        p.deathReport = {};
        p.multiKillCount = 0;
        p.multiKillTimer = 0.0f;

        const std::vector<SpawnPoint>& versusSpawns = state.versus.spawns[vSide(p.team)];
        const auto& spList = (state.mode == GameMode::Versus && !versusSpawns.empty()) ? versusSpawns
                             : (p.team == Team::T)                                     ? map.spawnsT
                                                                                       : map.spawnsCT;
        int idx = (p.team == Team::T) ? (tIdx++ % static_cast<int>(spList.size())) : (ctIdx++ % static_cast<int>(spList.size()));
        const SpawnPoint& sp = spList[idx];
        p.pos = {sp.x, sp.y, sp.z};
        p.prevPos = p.pos;
        p.yaw = sp.yaw;
        p.spawnYaw = sp.yaw;
        ++p.spawnSerial;
        p.pitch = 0.0f;
        p.prevYaw = p.yaw;
        p.prevPitch = p.pitch;
        p.activeSlot = (p.primary != WeaponId::None) ? WeaponSlot::Primary : WeaponSlot::Secondary;

        p.bot = BotBrain{};
        p.bot.assignedSite = (p.team == Team::T) ? state.roundCallSite : (idx < 2 ? 0 : 1);
        p.bot.role = (idx == 2) ? 1 : 0; // 1 mid player per side
        p.bot.nadeCooldown = 1.5f + state.rng.nextFloat() * 3.0f;
        if (state.mode == GameMode::Versus) {
            p.bot.role = idx; // its place on the team (who attacks, who guards, where it stands)
            p.bot.assignedSite = p.team == Team::T ? state.roundCallSite : idx % 2;
            p.bot.bought = true;
        }
        if (&p == humanPlayer(state)) {
            state.hasLookReset = true;
            state.lookResetYaw = sp.yaw;
            state.lookResetPitch = 0.0f;
        }
    }

    // No bomb in the strike mode or in the Versus objectives without one.
    if (state.mode == GameMode::Strike || (state.mode == GameMode::Versus && state.versus.objective != Objective::Bomb))
        state.bomb = BombInfo{};
    else assignBombCarrier(state);
    state.events.push_back({SimEventKind::RoundStart});
}

static void awardEconomy(GameState& state, Team winner, RoundEndReason reason) {
    int winBonus = MatchConfig::kWinElimination;
    if (reason == RoundEndReason::BombExploded) winBonus = MatchConfig::kWinBomb;
    else if (reason == RoundEndReason::BombDefused) winBonus = MatchConfig::kWinDefuse;
    else if (reason == RoundEndReason::TimeExpired) winBonus = MatchConfig::kWinTime;

    Team loser = (winner == Team::T) ? Team::CT : Team::T;
    int& loserStreak = (loser == Team::T) ? state.lossStreakT : state.lossStreakCT;
    int& winnerStreak = (winner == Team::T) ? state.lossStreakT : state.lossStreakCT;

    int lossBonus = MatchConfig::kLossBase + std::min(loserStreak, MatchConfig::kMaxLossLevel) * MatchConfig::kLossStep;

    for (auto& p : state.players) {
        if (p.team == winner) {
            p.money = std::min(MatchConfig::kMaxMoney, p.money + winBonus);
        } else {
            int bonus = lossBonus;
            if (p.team == Team::T && state.bombPlantedThisRound) {
                bonus += MatchConfig::kPlantBonusOnLoss;
            }
            if (p.team == Team::T && reason == RoundEndReason::TimeExpired && p.alive) {
                bonus = state.bombPlantedThisRound ? MatchConfig::kPlantBonusOnLoss : 0;
            }
            p.money = std::min(MatchConfig::kMaxMoney, p.money + bonus);
        }
    }

    loserStreak = std::min(MatchConfig::kMaxLossLevel, loserStreak + 1);
    winnerStreak = std::max(0, winnerStreak - 1);
}

static const char* reasonLabel(RoundEndReason r) {
    switch (r) {
    case RoundEndReason::BombExploded: return "Target Bombed";
    case RoundEndReason::BombDefused: return "Bomb Has Been Defused";
    case RoundEndReason::TEliminated: return isTeamA(Team::T) ? "Team A Eliminated" : "Team B Eliminated";
    case RoundEndReason::CTEliminated: return isTeamA(Team::CT) ? "Team A Eliminated" : "Team B Eliminated";
    case RoundEndReason::TimeExpired: return gStrikeTeamNames ? "The Flag Held" : "Target Saved";
    case RoundEndReason::FlagCaptured: return "Flag Captured";
    case RoundEndReason::SquadWiped: return "Squad Wiped Out";
    case RoundEndReason::ScoreReached: return "Score Reached";
    default: return "";
    }
}

static void endRound(GameState& state, Team winner, RoundEndReason reason) {
    if (state.phase != Phase::Live) return;
    state.phase = Phase::Post;
    state.phaseTime = MatchConfig::kPostTime;
    if (winner == Team::T) state.scoreT += 1;
    else state.scoreCT += 1;

    awardEconomy(state, winner, reason);
    state.roundHistory.push_back({state.round, winner, reason});

    char buf[128];
    std::snprintf(buf, sizeof(buf), "%s %s — %s", teamName(winner), teamWinsWord(), reasonLabel(reason));
    state.banner = buf;
    state.bannerTtl = MatchConfig::kPostTime;

    SimEvent ev;
    ev.kind = SimEventKind::RoundEnd;
    ev.team = winner;
    ev.endReason = reason;
    ev.text = state.banner;
    state.events.push_back(ev);
}

static void swapHalftime(GameState& state) {
    for (auto& p : state.players) {
        p.team = (p.team == Team::T) ? Team::CT : Team::T;
        p.money = MatchConfig::kStartMoney;
        p.alive = true;
        p.health = 100.0f;
        stripPlayerForDeath(p);
    }
    std::swap(state.scoreT, state.scoreCT);
    state.lossStreakT = 1;
    state.lossStreakCT = 1;
    state.halftimeDone = true;
    syncTeamNames(state);
    state.banner = "Halftime — Sides Swapped";
    state.bannerTtl = MatchConfig::kFreezeTime;
}

static void finishPostRound(GameState& state) {
    if (state.mode == GameMode::Versus && versusMatchDecided(state)) return;
    if (state.scoreT >= state.roundsToWin || state.scoreCT >= state.roundsToWin) {
        state.phase = Phase::MatchOver;
        if (getGameMap().intel.samplesLearned > 0) saveActiveMapIntel(true);
        state.matchWinner = (state.scoreT >= state.roundsToWin) ? Team::T : Team::CT;
        char buf[96];
        const bool tWon = state.matchWinner == Team::T;
        std::snprintf(buf, sizeof(buf), "%s %s the Match (%d - %d)", teamName(state.matchWinner), teamWinsWord(),
                      tWon ? state.scoreT : state.scoreCT, tWon ? state.scoreCT : state.scoreT);
        state.banner = buf;
        state.bannerTtl = 60.0f;
        return;
    }

    int played = state.scoreT + state.scoreCT;
    int halftimeRound = state.roundsToWin - 1;
    bool resetLoadouts = false;
    if (!state.halftimeDone && played == halftimeRound) {
        swapHalftime(state);
        resetLoadouts = true;
    }
    beginRound(state, resetLoadouts);
}

void syncTeamNames(const GameState& state) {
    // (the first player in a Versus match always began on T)
    gTeamsSwapped = state.mode == GameMode::Versus && !state.players.empty() && state.players.front().team == Team::CT;
}

void enableFreeArsenal(GameState& state) {
    state.freeArsenal = true;
    for (auto& p : state.players) {
        grantArsenal(p);
        p.bot.bought = true; // nothing left for bots to buy
    }
}

void enablePracticeMode(GameState& state) {
    state.practice.enabled = true;
    state.practice.infiniteAmmo = true;
    state.practice.showTrajectory = true;
    state.enemyHoldFire = true;
    if (state.phase == Phase::Freeze && state.phaseTime > 1.0f) state.phaseTime = 1.0f;
}

std::vector<Vec3> predictGrenadeTrajectory(const GameMap& map, const Player& p, bool underhand) {
    std::vector<Vec3> pts;
    pts.reserve(64);
    const WeaponId gType = p.activeWeapon();
    const Vec3 eye = playerEyePos(p);
    const Vec3 dir = anglesToDir(p.yaw, clampf(p.pitch + 0.08f, -1.35f, 1.35f));
    const float speed = underhand ? 8.5f : 18.5f;
    Vec3 pos = eye + dir * 0.45f;
    Vec3 vel = dir * speed + Vec3{p.vel.x * 0.35f, 2.2f, p.vel.z * 0.35f};
    float fuse = (gType == WeaponId::Molotov || gType == WeaponId::Incendiary) ? 2.2f : 1.55f;
    const float dt = 1.0f / 64.0f;
    pts.push_back(pos);
    for (int tick = 0; tick < 160 && fuse > 0.0f; ++tick) {
        fuse -= dt;
        float stepDist = length(vel) * dt;
        int sub = std::clamp(static_cast<int>(std::ceil(stepDist / 0.12f)), 1, 6);
        float sdt = dt / static_cast<float>(sub);
        bool exploded = false;
        for (int s = 0; s < sub; ++s) {
            Vec3 next = pos + vel * sdt;
            vel.y -= MatchConfig::kGravity * 0.85f * sdt;
            if (vel.y > 0.0f) {
                float ceilY = sampleCeilingY(map, next.x, next.z, 0.12f, pos.y + 0.12f);
                if (next.y + 0.12f > ceilY) {
                    next.y = ceilY - 0.12f;
                    vel.y = -vel.y * 0.45f;
                    vel.x *= 0.78f;
                    vel.z *= 0.78f;
                }
            }
            float floorY = sampleSupportY(map, next.x, next.z, 0.12f, pos.y);
            if (next.y <= floorY + 0.12f) {
                next.y = floorY + 0.12f;
                if (gType == WeaponId::Molotov || gType == WeaponId::Incendiary) {
                    pos = next;
                    exploded = true;
                    break;
                }
                SurfacePhys sp = surfacePhys(map.ground);
                if (vel.y < -1.5f) {
                    vel.x *= sp.friction;
                    vel.z *= sp.friction;
                    vel.y = -vel.y * sp.restitution;
                } else {
                    if (vel.y < 0.0f) vel.y = 0.0f;
                    float rollDamp = std::exp(-sdt * (4.0f + (1.0f - sp.friction) * 5.0f));
                    vel.x *= rollDamp;
                    vel.z *= rollDamp;
                }
            }
            Vec2 res = resolvePlayerXZ(map, next.x, next.z, next.y - 0.12f, 0.25f, 0.14f);
            if (std::fabs(res.x - next.x) > 0.002f) {
                vel.x = -vel.x * 0.55f;
                next.x = res.x;
            }
            if (std::fabs(res.z - next.z) > 0.002f) {
                vel.z = -vel.z * 0.55f;
                next.z = res.z;
            }
            pos = next;
        }
        if ((tick % 2) == 0 || exploded || fuse <= 0.0f) pts.push_back(pos);
        if (exploded) break;
    }
    return pts;
}

bool rethrowLastGrenade(GameState& state, Player& p) {
    if (!state.practice.enabled || !state.practice.hasLastThrow) return false;
    ActiveGrenade g;
    g.id = state.nextEntityId++;
    g.type = state.practice.lastThrowType;
    g.ownerId = p.id;
    g.ownerTeam = p.team;
    g.pos = state.practice.lastThrowPos;
    g.vel = state.practice.lastThrowVel;
    g.fuse = (g.type == WeaponId::Molotov || g.type == WeaponId::Incendiary) ? 2.2f : 1.55f;
    state.grenades.push_back(g);
    state.events.push_back({SimEventKind::GrenadeThrow, p.id, -1, g.type, g.pos});
    return true;
}

bool placePracticeBot(GameState& state, const Player& p, float maxDist) {
    if (!state.practice.enabled) return false;
    const GameMap& map = getGameMap();
    Player* bot = nullptr;
    for (Player& other : state.players) {
        if (!other.human && other.team != p.team) {
            bot = &other;
            if (other.alive) break;
        }
    }
    if (!bot) return false;
    const Vec3 eye = playerEyePos(p);
    const Vec3 dir = anglesToDir(p.yaw, p.pitch);
    static const std::vector<PlayerHitbox> kNoP;
    RayHit rh = raycastWorld(map, eye, dir, maxDist, kNoP, p.id, nullptr, true);
    Vec3 spot = rh.hit ? (rh.point + rh.normal * 0.55f) : (eye + dir * std::min(maxDist, 12.0f));
    spot.x = clampf(spot.x, 1.5f, map.width - 1.5f);
    spot.z = clampf(spot.z, 1.5f, map.depth - 1.5f);
    spot.y = sampleSupportY(map, spot.x, spot.z, MatchConfig::kPlayerRadius, spot.y + 0.6f);
    Vec2 res = resolvePlayerXZ(map, spot.x, spot.z, spot.y, MatchConfig::kStandHeight, MatchConfig::kPlayerRadius);
    bot->alive = true;
    bot->outOfLives = false;
    bot->health = 100.0f;
    bot->armor = 100.0f;
    bot->helmet = true;
    bot->pos = bot->prevPos = {res.x, spot.y, res.z};
    bot->vel = {};
    bot->speed = 0.0f;
    bot->yaw = bot->prevYaw = std::atan2(p.pos.x - res.x, p.pos.z - res.z);
    bot->pitch = bot->prevPitch = 0.0f;
    bot->grounded = true;
    return true;
}

GameState createMatch(Team humanTeam, int roundsToWin, uint32_t seed) {
    gStrikeTeamNames = false;
    gTeamsSwapped = false;
    GameState state;
    state.rng = Rng(seed);
    state.roundsToWin = roundsToWin;
    Team enemyTeam = (humanTeam == Team::T) ? Team::CT : Team::T;

    int id = 1;
    // Human
    {
        Player p;
        p.id = id++;
        p.name = "You";
        p.team = humanTeam;
        p.human = true;
        state.players.push_back(p);
    }
    // 4 friendly bots
    for (int i = 0; i < 4; ++i) {
        Player p;
        p.id = id++;
        p.name = (humanTeam == Team::T) ? kBotNamesT[i] : kBotNamesCT[i];
        p.team = humanTeam;
        p.human = false;
        state.players.push_back(p);
    }
    // 5 enemy bots
    for (int i = 0; i < 5; ++i) {
        Player p;
        p.id = id++;
        p.name = (enemyTeam == Team::T) ? kBotNamesT[i] : kBotNamesCT[i];
        p.team = enemyTeam;
        p.human = false;
        state.players.push_back(p);
    }

    beginRound(state, true);
    return state;
}

float computeWeaponSpread(const Player& p) {
    WeaponId wid = p.activeWeapon();
    const WeaponSpec& spec = getWeaponSpec(wid);
    if (spec.category == WeaponCategory::Melee || spec.category == WeaponCategory::Grenade || spec.category == WeaponCategory::Bomb) {
        return 0.0f;
    }

    float base = p.crouch ? spec.crouchSpread : spec.standSpread;
    if (p.prone > 0.0f) {
        // Laying down braces the weapon tightly against the ground, ideal for long-range sniping.
        base = lerpf(base, spec.crouchSpread * 0.55f, p.prone);
    }
    if (spec.hasScope && p.scopeLevel == 0) {
        // AWP noscope inaccuracy
        base += 0.055f;
    }
    // Counter-strafe feel: below ~0.85 m/s gives crisp standing accuracy, ramping quadratically with speed.
    float moveNorm = clampf((p.speed - 0.85f) / std::max(0.5f, spec.runSpeed - 0.85f), 0.0f, 1.0f);
    if (!p.grounded) {
        base += spec.airSpread;
    } else {
        base += spec.moveSpread * moveNorm * moveNorm;
        base += p.landInaccuracy;
    }
    base += p.fireInaccuracy;
    if (p.recoilShots > 0 && p.fireInaccuracy <= 1e-5f) {
        base += std::min(0.020f, static_cast<float>(p.recoilShots) * 0.0008f);
    }
    if (hasRedDot(spec) && p.scopeLevel > 0) base *= kRedDotSpreadMul;
    if (!p.human) {
        base += 0.016f;
    }
    return base;
}

static void equipSlot(Player& p, WeaponSlot slot) {
    WeaponId before = p.activeWeapon();
    if (slot == WeaponSlot::Primary && p.primary == WeaponId::None) return;
    if (slot == WeaponSlot::Secondary && p.secondary == WeaponId::None) return;
    if (slot == WeaponSlot::Grenade && p.grenades.empty()) return;
    if (slot == WeaponSlot::Bomb && !p.hasC4) return;

    if (p.activeSlot == WeaponSlot::Grenade && slot == WeaponSlot::Grenade && p.grenades.size() > 1) {
        p.activeGrenadeIdx = (p.activeGrenadeIdx + 1) % static_cast<int>(p.grenades.size());
    } else if (cycleArsenalSlot(p, slot)) {
        // already swapped to the next owned gun in this slot
    } else if (p.activeSlot != slot) {
        p.lastSlot = p.activeSlot;
        p.activeSlot = slot;
    }
    if (p.activeWeapon() != before) {
        p.reloadLeft = 0.0f;
        p.scopeLevel = 0;
        p.reScopeLevel = 0;
        p.shootCooldown = std::max(p.shootCooldown, kWeaponSwitchTime);
        p.recoilShots = 0;
        p.fireInaccuracy = 0.0f;
    }
}

// Takes out that carried gun (the mouse wheel steps through each one): swapped straight into the hand when that slot is
// already out, else that slot is taken out with it loaded.
static void selectGun(Player& p, WeaponId w) {
    const WeaponSpec& spec = getWeaponSpec(w);
    if (spec.slot != WeaponSlot::Primary && spec.slot != WeaponSlot::Secondary) return;
    const std::vector<WeaponId>& list = spec.slot == WeaponSlot::Primary ? p.ownedPrimaries : p.ownedSecondaries;
    const WeaponId cur = spec.slot == WeaponSlot::Primary ? p.primary : p.secondary;
    if (cur != w) {
        if (!p.arsenal || std::find(list.begin(), list.end(), w) == list.end()) return;
        loadArsenalWeapon(p, w);
        if (p.activeSlot == spec.slot) {
            p.shootCooldown = std::max(p.shootCooldown, kWeaponSwitchTime);
            p.recoilShots = 0;
        }
    }
    if (p.activeSlot != spec.slot) equipSlot(p, spec.slot);
}

// Takes out that grenade (the mouse wheel and 4 step through them). Already holding a grenade, it only swaps which one:
// equipSlot would also step to the next grenade, which landed back on the same one with two.
static void selectGrenade(Player& p, WeaponId g) {
    for (size_t gi = 0; gi < p.grenades.size(); ++gi) {
        if (p.grenades[gi] != g) continue;
        if (p.activeSlot != WeaponSlot::Grenade) {
            p.activeGrenadeIdx = static_cast<int>(gi);
            equipSlot(p, WeaponSlot::Grenade);
        } else if (p.activeGrenadeIdx != static_cast<int>(gi)) {
            p.activeGrenadeIdx = static_cast<int>(gi);
            p.shootCooldown = std::max(p.shootCooldown, kWeaponSwitchTime);
        }
        return;
    }
}

// Source-style acceleration: `capSpeed` limits how much velocity may be added along the wish
// direction, while `wishSpeed` scales the acceleration rate (air strafing relies on this split).
static void acceleratePlayer(Player& p, float wishX, float wishZ, float wishSpeed, float capSpeed, float accel, float dt) {
    float cur = p.vel.x * wishX + p.vel.z * wishZ;
    float add = capSpeed - cur;
    if (add <= 0.0f) return;
    float acc = accel * dt * wishSpeed;
    if (acc > add) acc = add;
    p.vel.x += acc * wishX;
    p.vel.z += acc * wishZ;
}

static bool isLockingBombAction(const GameState& state, const Player& p, const PlayerInput& inp) {
    const GameMap& map = getGameMap();
    if (p.team == Team::T && p.hasC4 && state.bomb.state == BombState::Carried) {
        bool wantPlant = inp.use || (p.activeSlot == WeaponSlot::Bomb && inp.fire);
        char lbl = 'A';
        if (wantPlant && isPlayerInBombSite(map, p, lbl)) return true;
    }
    if (p.team == Team::CT && state.bomb.state == BombState::Planted && inp.use) {
        if (length(p.pos - state.bomb.pos) <= MatchConfig::kUseRadius) return true;
    }
    return false;
}

static void applyPlayerDamage(
    GameState& state,
    Player* attacker,
    Player& victim,
    float rawDamage,
    WeaponId weapon,
    bool headshot,
    bool throughSmoke,
    int hitGroup = HitChest);

// Auto corner-slice detector: returns [-1, +1] when a firearm-wielding player is moving/peeking around a real corner
// or doorframe edge (+1 = wall on left -> slice/lean right into the opening; -1 = wall on right -> slice/lean left).
// Distinguishes genuine corners from open rooms, flat parallel walls, oblique walls, and narrow corridors.
static float detectCornerSlice(const GameMap& map, const Player& p) {
    const WeaponId w = p.activeWeapon();
    if (w == WeaponId::None) return 0.0f;
    const WeaponSpec& spec = getWeaponSpec(w);
    const bool firearm = spec.magSize > 0 && spec.category != WeaponCategory::Grenade &&
                         spec.category != WeaponCategory::Bomb && spec.category != WeaponCategory::Melee;
    if (!firearm || p.reloadLeft > 0.0f) return 0.0f;

    const float standCrouchEye = lerpf(MatchConfig::kStandEye, MatchConfig::kCrouchEye, p.duck);
    const float eyeY = p.pos.y + lerpf(standCrouchEye, MatchConfig::kProneEye, p.prone);
    const Vec3 orig{p.pos.x, eyeY - 0.14f, p.pos.z}; // shoulder / weapon height
    const Vec3 fwd{std::sin(p.yaw), 0.0f, std::cos(p.yaw)};
    const Vec3 right{std::cos(p.yaw), 0.0f, -std::sin(p.yaw)};
    static const std::vector<PlayerHitbox> kNoPlayers;

    // Must have forward sightline past the corner (nose-to-wall uses barrel tuck instead of corner slice).
    const RayHit fwdHit = raycastWorld(map, orig, fwd, 2.40f, kNoPlayers, -1, nullptr, true);
    if (fwdHit.hit && fwdHit.t < 1.10f) return 0.0f;

    auto evalSide = [&](float wallSign) -> float {
        // wallSign = -1 tests LEFT wall (slice RIGHT), +1 tests RIGHT wall (slice LEFT).
        const Vec3 sideVec = right * wallSign;
        const Vec3 openVec = right * (-wallSign);

        // Require open room on the side we would lean/cant into (blocks narrow corridors).
        const RayHit openSide = raycastWorld(map, orig, openVec, 0.72f, kNoPlayers, -1, nullptr, true);
        if (openSide.hit && openSide.t < 0.42f) return 0.0f;

        const RayHit nearSide = raycastWorld(map, orig, sideVec, 1.18f, kNoPlayers, -1, nullptr, true);
        const Vec3 aheadOrig = orig + fwd * 1.10f;
        const RayHit aheadSide = raycastWorld(map, aheadOrig, sideVec, 1.45f, kNoPlayers, -1, nullptr, true);

        float score = 0.0f;
        // Shape A: Side wall beside the player that ENDS just ahead (rounding a building/corridor corner).
        if (nearSide.hit && (!aheadSide.hit || aheadSide.t > nearSide.t + 0.45f)) {
            score = std::max(score, clampf((1.18f - nearSide.t) / 0.58f, 0.0f, 1.0f));
        }

        // Shape B: Front-side cover edge / doorway jamb (peeking/slicing past cover on front-left or front-right).
        const Vec3 diagWallDir = normalize(fwd * 0.88f + sideVec * 0.47f); // ~28 deg toward cover
        const RayHit diagWall = raycastWorld(map, orig, diagWallDir, 1.55f, kNoPlayers, -1, nullptr, true);
        if (diagWall.hit) {
            const Vec3 diagOpenDir = normalize(fwd * 0.88f + openVec * 0.47f);
            const RayHit diagOpen = raycastWorld(map, orig, diagOpenDir, 2.15f, kNoPlayers, -1, nullptr, true);
            const bool openClear = !diagOpen.hit || diagOpen.t > diagWall.t + 0.75f;
            // Reject flat walls extending across our forward ray or continuing uninterrupted along our side.
            const bool sameFwdPlane =
                fwdHit.hit && dot(fwdHit.normal, diagWall.normal) > 0.85f &&
                std::fabs(dot(fwdHit.point - diagWall.point, diagWall.normal)) < 0.30f;
            const bool flatParallel =
                nearSide.hit && aheadSide.hit && aheadSide.t <= nearSide.t + 0.25f && dot(diagWall.normal, fwd) > -0.35f;
            if (openClear && !sameFwdPlane && !flatParallel) {
                score = std::max(score, clampf((1.55f - diagWall.t) / 0.75f, 0.0f, 1.0f));
            }
        }
        return score;
    };

    const float sliceRight = evalSide(-1.0f); // wall on LEFT -> lean/slice RIGHT (+1)
    const float sliceLeft = evalSide(+1.0f);  // wall on RIGHT -> lean/slice LEFT (-1)
    if (sliceRight > 0.05f && sliceLeft > 0.05f) {
        // Symmetric doorway/corridor: stay upright unless one edge is clearly dominant.
        if (std::fabs(sliceRight - sliceLeft) <= 0.20f) return 0.0f;
        return sliceRight > sliceLeft ? clampf(sliceRight - sliceLeft, 0.0f, 1.0f)
                                      : -clampf(sliceLeft - sliceRight, 0.0f, 1.0f);
    }
    if (sliceRight > 0.05f) return sliceRight;
    if (sliceLeft > 0.05f) return -sliceLeft;
    return 0.0f;
}

static void movePlayer(const GameMap& map, GameState& state, Player& p, const PlayerInput& inp, float dt) {
    p.yaw = wrapAngle(inp.yaw);
    p.pitch = clampf(inp.pitch, -1.42f, 1.42f);
    p.hipAimDrop = clampf(inp.hipAimDrop, 0.0f, 0.2f);
    p.prevLean = p.lean;
    p.prevCornerSlice = p.cornerSlice;

    // Ledge mantling / vaulting: smoothly lift over waist-to-chest barriers, crates, and window sills.
    if (p.mantling) {
        p.mantleT += dt / 0.34f;
        float t = clampf(p.mantleT, 0.0f, 1.0f);
        float rise = std::sin(t * kPi * 0.5f); // quick vertical lift first to clear the lip
        float pull = t * t * (3.0f - 2.0f * t); // smooth horizontal pull onto the top surface
        float xzT = clampf((t - 0.18f) / 0.82f, 0.0f, 1.0f);
        xzT = xzT * xzT * (3.0f - 2.0f * xzT);
        p.pos.x = lerpf(p.mantleStart.x, p.mantleEnd.x, xzT);
        p.pos.z = lerpf(p.mantleStart.z, p.mantleEnd.z, xzT);
        p.pos.y = lerpf(p.mantleStart.y, p.mantleEnd.y, rise) + 0.06f * std::sin(kPi * pull);
        p.vel = {};
        p.speed = 0.0f;
        p.sprinting = false;
        p.tacSprint = false;
        p.sliding = false;
        p.grounded = false;
        p.moveState = CombatMovementState::Mantling;
        p.lean *= std::exp(-dt * 14.0f);
        p.cornerSlice *= std::exp(-dt * 14.0f);
        if (p.mantleT >= 1.0f) {
            p.pos = p.mantleEnd;
            p.mantling = false;
            p.mantleT = 0.0f;
            p.grounded = true;
            p.moveState = CombatMovementState::Idle;
        }
        return;
    }

    // Prone (laying down, toggle with X): low profile & rock-steady aim for sniping.
    // Pressing Crouch transitions cleanly to crouch; pressing Jump or sprinting forward stands back up.
    if (inp.prone && !p.proneLatch) {
        p.proneLatch = true;
        if (p.grounded && !p.dog) p.wantProne = !p.wantProne;
    } else if (!inp.prone) {
        p.proneLatch = false;
    }
    if (!p.grounded || p.dog) p.wantProne = false;
    if (p.wantProne && inp.crouch) p.wantProne = false;
    if (p.wantProne && inp.sprint && inp.forward > 0.5f && p.scopeLevel == 0 && !inp.fire &&
        !isLockingBombAction(state, p, inp)) {
        p.wantProne = false;
    }
    if (p.wantProne && inp.jump && !p.jumpLatch) {
        p.wantProne = false;
        p.jumpLatch = true;
    }

    bool effWantProne = p.wantProne;
    if (!effWantProne && p.prone > 0.0f) {
        float floorY = sampleSupportY(map, p.pos.x, p.pos.z, MatchConfig::kPlayerRadius, p.pos.y);
        if (circleHitsWorld(map, p.pos.x, p.pos.z, std::max(p.pos.y, floorY) + 0.02f, MatchConfig::kCrouchHeight - 0.04f,
                            MatchConfig::kPlayerRadius * 0.95f)) {
            effWantProne = true; // no headroom even to crouch
        }
    }
    float proneStep = dt / MatchConfig::kProneTime;
    p.prone = clampf(p.prone + (effWantProne ? proneStep : -proneStep), 0.0f, 1.0f);
    p.isProne = p.prone > 0.5f;

    // Tactical Slide: crouching while grounded above threshold speed (4.4 m/s) launches a low-friction combat slide
    // that transitions smoothly into crouch once speed bleeds off, or cancels immediately into a jump.
    p.slideCooldown = std::max(0.0f, p.slideCooldown - dt);
    if (!p.sliding && !p.dog && p.grounded && !p.isProne && p.prone < 0.25f && p.slideCooldown <= 0.0f &&
        inp.crouch && !p.prevWantDuck && !isLockingBombAction(state, p, inp)) {
        const float curSpd = std::hypot(p.vel.x, p.vel.z);
        if (curSpd >= 4.4f) {
            p.sliding = true;
            p.slideTimer = 0.0f;
            p.slideDir = {p.vel.x / curSpd, 0.0f, p.vel.z / curSpd};
            const float boost = std::min(9.2f, curSpd + 1.15f);
            p.vel.x = p.slideDir.x * boost;
            p.vel.z = p.slideDir.z * boost;
            p.duck = std::max(p.duck, 0.72f);
            p.sprinting = false;
            p.tacSprint = false;
            SimEvent fs{SimEventKind::Footstep};
            fs.sourceId = p.id;
            fs.pos = p.pos;
            fs.scalar = boost;
            fs.flag = true;
            state.events.push_back(fs);
        }
    } else if (p.sliding) {
        p.slideTimer += dt;
        const float curSpd = std::hypot(p.vel.x, p.vel.z);
        const bool jumpCancel = inp.jump && !p.jumpLatch;
        if (jumpCancel || !p.grounded || effWantProne || isLockingBombAction(state, p, inp) ||
            curSpd < 2.6f || p.slideTimer >= 0.72f || (!inp.crouch && p.slideTimer >= 0.24f)) {
            p.sliding = false;
            p.slideCooldown = 0.55f;
        }
    }

    // Ducking blends the hull over kDuckTime. In the air, ducking tucks the legs up instead
    // (crouch-jump), which raises the feet so slightly higher ledges can be cleared.
    bool wantDuck = (inp.crouch || p.sliding) && !effWantProne;
    if (!wantDuck && !effWantProne && (p.duck > 0.0f || p.prone > 0.0f)) {
        float standY = p.pos.y + (p.airDucked ? -MatchConfig::kAirDuckLift : 0.0f);
        float floorY = sampleSupportY(map, p.pos.x, p.pos.z, MatchConfig::kPlayerRadius, p.pos.y);
        if (circleHitsWorld(map, p.pos.x, p.pos.z, std::max(standY, floorY) + 0.02f, MatchConfig::kStandHeight - 0.04f,
                            MatchConfig::kPlayerRadius * 0.95f)) {
            wantDuck = true; // no headroom to stand up
        }
    }
    if (!p.grounded && wantDuck && !p.airDucked && p.duck < 0.5f) {
        p.airDucked = true;
        p.pos.y += MatchConfig::kAirDuckLift;
        p.duck = 1.0f;
    } else if (!p.grounded && !wantDuck && p.airDucked) {
        float floorY = sampleSupportY(map, p.pos.x, p.pos.z, MatchConfig::kPlayerRadius, p.pos.y);
        p.airDucked = false;
        p.pos.y = std::max(floorY, p.pos.y - MatchConfig::kAirDuckLift);
        p.duck = 0.0f;
    }
    if (p.grounded) p.airDucked = false;
    // Anti-crouch-spam fatigue: normal single crouch/uncrouch stays crisp, rapid spamming slows down and recovers.
    if (!wantDuck && p.prevWantDuck && p.grounded) {
        p.duckSpeed = std::max(0.42f, p.duckSpeed - 0.18f);
    }
    p.prevWantDuck = wantDuck;
    p.duckSpeed = std::min(1.0f, p.duckSpeed + 0.85f * dt);
    float duckStep = (dt / MatchConfig::kDuckTime) * p.duckSpeed;
    // When dropping from crouch into prone, keep duck held until nearly flat so the camera descends monotonically.
    if (!(effWantProne && p.prone < 0.85f)) {
        p.duck = clampf(p.duck + (wantDuck ? duckStep : -duckStep), 0.0f, 1.0f);
    }
    p.crouch = p.duck > 0.5f && !p.isProne;
    p.stepSmooth *= std::exp(-dt * 18.0f);
    if (std::fabs(p.stepSmooth) < 0.0005f) p.stepSmooth = 0.0f;

    const WeaponSpec& spec = getWeaponSpec(p.activeWeapon());
    // Sprint (Shift) & Tactical Sprint (double-tap Shift or explicit tacSprint):
    // Moving forward or diagonally forward, standing, not aiming, sliding, or firing. Tactical Sprint burns a
    // regenerating stamina pool for a +12% high-speed burst with a raised high-ready carry and longer gun-up recovery.
    {
        const bool sprintPressed = inp.sprint && !p.prevSprintInp;
        const bool sprintReleased = !inp.sprint && p.prevSprintInp;
        p.prevSprintInp = inp.sprint;
        bool wantTac = inp.tacSprint;
        if (sprintPressed) {
            if (p.sprintTapWindow > 0.0f) {
                wantTac = true;
                p.sprintTapWindow = 0.0f;
            } else {
                p.sprintTapWindow = 0.35f;
            }
        } else if (sprintReleased && p.sprinting && !p.tacSprint) {
            // Releasing from an active sprint arms a brief re-tap window so players can shift up into Tactical Sprint.
            p.sprintTapWindow = 0.35f;
        }
        p.sprintTapWindow = std::max(0.0f, p.sprintTapWindow - dt);

        const bool forwardish = inp.forward > 0.5f;
        const bool allowed = (inp.sprint || inp.tacSprint) && forwardish && !p.sliding && p.duck < 0.3f && p.prone < 0.3f &&
                             !inp.crouch && !effWantProne && p.scopeLevel == 0 && !inp.fire && !isLockingBombAction(state, p, inp);
        const bool was = p.sprinting;
        const bool wasTac = p.tacSprint;
        p.sprinting = allowed && (p.grounded || was);
        if (p.sprinting && !p.dog && p.reloadLeft <= 0.0f &&
            ((wantTac && p.tacStamina >= 0.25f) || (wasTac && p.tacStamina > 0.0f))) {
            p.tacSprint = true;
            p.tacStamina = std::max(0.0f, p.tacStamina - dt / 3.2f);
        } else {
            p.tacSprint = false;
            p.tacStamina = std::min(1.0f, p.tacStamina + dt * (p.sprinting ? 0.14f : 0.28f));
        }
        if (p.sprinting) {
            p.inspectTimer = 0.0f;
            p.reScopeLevel = 0;
        }
        if (was && !p.sprinting) p.sprintRecover = wasTac ? (kSprintOutTime * 1.45f) : kSprintOutTime;
    }
    p.sprintRecover = std::max(0.0f, p.sprintRecover - dt);
    p.walking = !p.sprinting;
    const float moveSq = inp.forward * inp.forward + inp.strafe * inp.strafe;
    const float strafeFrac = moveSq > 1e-4f ? (inp.strafe * inp.strafe) / moveSq : 0.0f;
    float maxSpeed = spec.runSpeed * (p.sprinting ? (p.tacSprint ? kSprintSpeedMul * 1.12f : kSprintSpeedMul)
                                                  : lerpf(kWalkSpeedMul, kStrafeSpeedMul, strafeFrac));
    if (p.scopeLevel > 0) {
        maxSpeed = spec.runSpeed * kWalkSpeedMul * lerpf(kAimWalkMul, kAimStrafeMul, strafeFrac);
    }
    const float crouchMul = lerpf(1.0f, 0.72f, p.grounded ? p.duck : 0.0f);
    maxSpeed *= lerpf(crouchMul, 0.38f, p.grounded ? p.prone : 0.0f);
    if (p.tagTimer > 0.0f) {
        float tagMul = p.tagStrength > 0.0f ? clampf(1.0f - p.tagStrength * 0.72f, 0.48f, 0.78f) : 0.58f;
        maxSpeed *= tagMul;
    }
    if (state.mode == GameMode::Strike) maxSpeed *= strikeSpeedMul(state, p);
    if (state.mode == GameMode::Versus && (state.versus.flags[0].carrier == p.id || state.versus.flags[1].carrier == p.id))
        maxSpeed *= VersusConfig::kCarrierSpeed;
    if (p.grounded) maxSpeed *= 1.0f - p.stamina / 100.0f * 0.6f;

    // Tactical corner leaning (manual Q/E or Z/C) + automatic Corner Slice around corners while moving or aiming.
    {
        const bool canLean = !p.dog && !p.sprinting && p.prone < 0.2f && p.grounded && !isLockingBombAction(state, p, inp);
        const float manualLean = canLean ? clampf(inp.lean, -1.0f, 1.0f) : 0.0f;
        float wantLean = manualLean;
        float wantSlice = 0.0f;

        if (canLean && std::fabs(manualLean) > 0.05f) {
            // Manual lean takes full priority with subtle matching gun cant.
            wantSlice = manualLean * 0.45f;
        } else if (canLean && inp.cornerSlice) {
            // Engage auto corner-slice when moving around a corner or aiming; keep steady if the player stops right at the edge.
            const bool activeSlice = p.speed > 0.18f || std::fabs(inp.forward) > 0.1f || std::fabs(inp.strafe) > 0.1f ||
                                     p.scopeLevel > 0 || std::fabs(p.cornerSlice) > 0.05f;
            if (activeSlice) {
                wantSlice = detectCornerSlice(map, p);
                wantLean = wantSlice * 0.56f;
            }
        }

        auto clampToWall = [&](float v) -> float {
            if (std::fabs(v) <= 0.01f) return 0.0f;
            const float standCrouchEye = lerpf(MatchConfig::kStandEye, MatchConfig::kCrouchEye, p.duck);
            const float eyeY = p.pos.y + lerpf(standCrouchEye, MatchConfig::kProneEye, p.prone);
            const float sign = v > 0.0f ? 1.0f : -1.0f;
            const Vec3 sideDir{std::cos(p.yaw) * sign, 0.0f, -std::sin(p.yaw) * sign};
            static const std::vector<PlayerHitbox> kNoPlayers;
            RayHit wh = raycastWorld(map, {p.pos.x, eyeY, p.pos.z}, sideDir, 0.52f, kNoPlayers, -1, nullptr, true);
            if (wh.hit) {
                float avail = clampf((wh.t - 0.16f) / 0.34f, 0.0f, 1.0f);
                return sign * std::min(std::fabs(v), avail);
            }
            return v;
        };
        wantLean = clampToWall(wantLean);
        wantSlice = clampToWall(wantSlice);

        p.lean += (wantLean - p.lean) * (1.0f - std::exp(-dt * 11.5f));
        if (std::fabs(p.lean) < 0.002f && std::fabs(wantLean) < 0.002f) p.lean = 0.0f;

        const float sliceRate = std::fabs(wantSlice) > std::fabs(p.cornerSlice) ? 10.5f : 12.5f;
        p.cornerSlice += (wantSlice - p.cornerSlice) * (1.0f - std::exp(-dt * sliceRate));
        if (std::fabs(p.cornerSlice) < 0.002f && std::fabs(wantSlice) < 0.002f) p.cornerSlice = 0.0f;

        // Manual full-lean slows movement for deliberate peeks; auto corner-slice stays fluid while moving around corners.
        const float manualAmt = std::fabs(manualLean) > 0.05f ? std::fabs(p.lean) : 0.0f;
        maxSpeed *= lerpf(1.0f, 0.80f, manualAmt) * lerpf(1.0f, 0.96f, std::fabs(p.cornerSlice) * (1.0f - manualAmt));
    }

    // Ledge mantle check: pressing Space while moving forward into a waist-to-chest barrier climbs cleanly onto it.
    if (!p.dog && inp.jump && inp.forward > 0.35f && p.duck < 0.5f && p.prone < 0.2f && !isLockingBombAction(state, p, inp) &&
        (p.grounded || (p.vel.y > -1.5f && p.vel.y < 5.5f))) {
        const float fx = std::sin(p.yaw), fz = std::cos(p.yaw);
        const float wallX = p.pos.x + fx * 0.56f;
        const float wallZ = p.pos.z + fz * 0.56f;
        if (circleHitsWorld(map, wallX, wallZ, p.pos.y + 0.18f, 0.42f, 0.24f)) {
            const float destX = p.pos.x + fx * 0.78f;
            const float destZ = p.pos.z + fz * 0.78f;
            const float topY = sampleSupportY(map, destX, destZ, MatchConfig::kPlayerRadius, p.pos.y + 1.46f);
            const float climb = topY - p.pos.y;
            if (climb >= 0.50f && climb <= 1.42f &&
                !circleHitsWorld(map, destX, destZ, topY + 0.04f, MatchConfig::kStandHeight - 0.06f, MatchConfig::kPlayerRadius * 0.90f)) {
                p.mantling = true;
                p.mantleT = 0.0f;
                p.mantleStart = p.pos;
                p.mantleEnd = {destX, topY, destZ};
                p.sprinting = false;
                p.jumpLatch = true;
                p.inspectTimer = 0.0f;
                state.events.push_back({SimEventKind::Mantle, p.id, -1, WeaponId::None, p.pos});
                return;
            }
        }
    }

    p.jumpBuffer = std::max(0.0f, p.jumpBuffer - dt);
    if (!p.grounded && inp.jump && !p.jumpLatch && p.prone < 0.25f) {
        p.jumpBuffer = 0.065f;
        p.jumpLatch = true;
    }
    if (p.grounded && p.prone < 0.25f && ((inp.jump && !p.jumpLatch) || p.jumpBuffer > 0.0f)) {
        p.vel.y = MatchConfig::kJumpSpeed * std::sqrt(clampf(1.0f - p.stamina / 100.0f, 0.4f, 1.0f));
        p.grounded = false;
        p.jumpLatch = true;
        p.jumpBuffer = 0.0f;
        p.stamina = std::min(MatchConfig::kStaminaMax, p.stamina + MatchConfig::kStaminaJumpCost);
    }
    if (!inp.jump) p.jumpLatch = false;
    if (p.grounded) p.stamina = std::max(0.0f, p.stamina - MatchConfig::kStaminaRecovery * dt);

    float wishX = std::sin(p.yaw) * inp.forward + std::cos(p.yaw) * inp.strafe;
    float wishZ = std::cos(p.yaw) * inp.forward - std::sin(p.yaw) * inp.strafe;
    float wishLen = std::hypot(wishX, wishZ);
    if (wishLen > 0.01f) {
        wishX /= wishLen;
        wishZ /= wishLen;
    }

    // Slope grade physics on ramps: climbing uphill costs speed against gravity; descending grants slight momentum.
    bool onRamp = false;
    if (p.grounded) {
        for (const MapRamp& r : map.ramps) {
            if (p.pos.x >= r.minX - 0.15f && p.pos.x <= r.maxX + 0.15f &&
                p.pos.z >= r.minZ - 0.15f && p.pos.z <= r.maxZ + 0.15f) {
                float u = r.alongX ? (p.pos.x - r.minX) / std::max(0.01f, r.maxX - r.minX)
                                   : (p.pos.z - r.minZ) / std::max(0.01f, r.maxZ - r.minZ);
                float ry = lerpf(r.y0, r.y1, clampf(u, 0.0f, 1.0f));
                if (std::fabs(ry - p.pos.y) < 0.18f) {
                    onRamp = true;
                    if (wishLen > 0.01f) {
                        Vec3 n = rampNormal(r);
                        float grade = -(wishX * n.x + wishZ * n.z); // > 0 uphill, < 0 downhill
                        if (grade > 0.0f) maxSpeed *= clampf(1.0f - grade * 0.42f, 0.74f, 1.0f);
                        else if (grade < 0.0f) maxSpeed *= clampf(1.0f - grade * 0.18f, 1.0f, 1.08f);
                    }
                    break;
                }
            }
        }
    }

    bool locking = isLockingBombAction(state, p, inp);
    float cutAccelMul = 1.0f;
    if (locking) {
        float damp = std::exp(-dt * 16.0f);
        p.vel.x *= damp;
        p.vel.z *= damp;
    } else if (p.grounded) {
        float spd = std::hypot(p.vel.x, p.vel.z);
        if (spd > 0.001f) {
            // Crisp counter-strafe braking: pressing the opposite direction brakes hard with full counter-acceleration;
            // non-opposing direction cuts keep weighted cornering traction. During a Tactical Slide, drop friction sharply.
            float frictionMul = p.sliding ? 0.36f : 1.0f;
            if (!p.sliding && spd > 0.55f && wishLen > 0.01f) {
                float align = (p.vel.x * wishX + p.vel.z * wishZ) / spd;
                if (align < -0.50f) {
                    float counter = clampf((-align - 0.50f) / 0.50f, 0.0f, 1.0f);
                    frictionMul = 1.0f + 0.95f * counter;
                    cutAccelMul = 1.0f + 0.35f * counter;
                } else if (spd > 3.2f && align < 0.25f) {
                    float cut = clampf((0.25f - align) / 1.25f, 0.0f, 1.0f);
                    frictionMul = 1.0f + 0.55f * cut;
                    cutAccelMul = 1.0f - 0.20f * cut;
                }
            }
            const float stopFloor = p.sliding ? 0.4f : ((wishLen > 0.01f) ? std::min(MatchConfig::kStopSpeed, maxSpeed * 0.75f) : MatchConfig::kStopSpeed);
            float control = std::max(spd, stopFloor);
            float drop = control * (MatchConfig::kFriction * frictionMul) * dt;
            float scale = std::max(0.0f, spd - drop) / spd;
            p.vel.x *= scale;
            p.vel.z *= scale;
        }
    }

    if (!locking && wishLen > 0.01f) {
        if (p.grounded) {
            if (p.sliding) {
                // Subtle lateral carving during a slide without overriding slide momentum.
                acceleratePlayer(p, wishX, wishZ, 3.2f, 3.2f, MatchConfig::kGroundAccel * 0.18f, dt);
            } else {
                const float strafeAccel = lerpf(1.0f, 1.45f, strafeFrac);
                acceleratePlayer(p, wishX, wishZ, maxSpeed, maxSpeed, MatchConfig::kGroundAccel * strafeAccel * cutAccelMul, dt);
            }
        } else {
            acceleratePlayer(p, wishX, wishZ, maxSpeed, std::min(maxSpeed, MatchConfig::kAirWishCap), MatchConfig::kAirAccel, dt);
        }
    }

    // Ground speed can't exceed the weapon limit by much (landing from a bunny hop bleeds off; sliding carries burst speed).
    float planar = std::hypot(p.vel.x, p.vel.z);
    float cap = p.grounded ? (p.sliding ? 9.4f : maxSpeed * 1.02f) : 12.0f;
    if (planar > cap) {
        p.vel.x = (p.vel.x / planar) * cap;
        p.vel.z = (p.vel.z / planar) * cap;
    }

    p.pos.x += p.vel.x * dt;
    p.pos.z += p.vel.z * dt;

    bool wasGrounded = p.grounded;
    float fallSpeed = -p.vel.y;
    if (!p.grounded || p.vel.y > 0.0f) {
        p.vel.y -= MatchConfig::kGravity * dt;
    }
    p.pos.y += p.vel.y * dt;
    // Head bump: clamp under overhead ceilings/lintels (both while rising and after stepping up).
    {
        const float hull = playerHullHeight(p);
        const float headBefore = p.pos.y - std::max(0.0f, p.vel.y * dt) + hull;
        const float ceilY = sampleCeilingY(map, p.pos.x, p.pos.z, MatchConfig::kPlayerRadius, headBefore);
        if (p.pos.y + hull > ceilY) {
            p.pos.y = std::max(ceilY - hull, p.pos.y - std::max(0.0f, p.vel.y * dt));
            if (p.vel.y > 0.0f) p.vel.y = 0.0f;
        }
    }

    const float prevFootY = p.pos.y;
    float supportY = sampleSupportY(map, p.pos.x, p.pos.z, MatchConfig::kPlayerRadius, p.pos.y);
    float snapDist = (wasGrounded && p.vel.y <= 0.0f && !inp.jump) ? (onRamp ? 0.24f : 0.16f) : 0.005f;
    if (p.pos.y <= supportY + snapDist) {
        p.pos.y = supportY;
        if (p.vel.y < 0.0f) p.vel.y = 0.0f;
        p.grounded = true;
        if (wasGrounded) {
            const float stepDy = p.pos.y - prevFootY;
            if (stepDy > 0.03f && stepDy <= MatchConfig::kStepHeight + 0.05f) {
                p.stepSmooth = clampf(p.stepSmooth - stepDy, -MatchConfig::kStepHeight, 0.0f);
            }
        }
        if (!wasGrounded) {
            // Landing costs stamina, a brief accuracy settle penalty, and a little speed scaled by impact.
            float impact = clampf((fallSpeed - 3.0f) / 6.0f, 0.0f, 1.0f);
            p.stamina = std::min(MatchConfig::kStaminaMax, p.stamina + 8.0f + impact * 20.0f);
            p.landInaccuracy = std::min(0.055f, p.landInaccuracy + 0.015f + 0.032f * impact);
            float keep = 1.0f - 0.25f * impact;
            p.vel.x *= keep;
            p.vel.z *= keep;
            if (p.airDucked) {
                p.airDucked = false;
                p.duck = inp.crouch ? 1.0f : 0.0f;
            }
            // High-drop fall damage (> 11.5 m/s, roughly > 3.5 m vertical drop; normal jump peaks ~7.1 m/s).
            if (fallSpeed > 11.5f) {
                float fallDmg = (fallSpeed - 11.5f) * 9.5f;
                applyPlayerDamage(state, nullptr, p, fallDmg, WeaponId::None, false, false, HitLegs);
            }
        }
    } else {
        p.grounded = false;
    }

    float height = playerHullHeight(p);
    Vec2 resolved = resolvePlayerXZ(map, p.pos.x, p.pos.z, p.pos.y, height, MatchConfig::kPlayerRadius);
    float pushX = resolved.x - p.pos.x;
    float pushZ = resolved.z - p.pos.z;
    p.pos.x = resolved.x;
    p.pos.z = resolved.z;
    float push = std::hypot(pushX, pushZ);
    if (push > 1e-5f) {
        float nx = pushX / push;
        float nz = pushZ / push;
        float into = p.vel.x * nx + p.vel.z * nz;
        if (into < 0.0f) {
            p.vel.x -= nx * into;
            p.vel.z -= nz * into;
        }
    }

    p.pos.x = clampf(p.pos.x, 1.4f, map.width - 1.4f);
    p.pos.z = clampf(p.pos.z, 1.4f, map.depth - 1.4f);
    p.speed = std::hypot(p.vel.x, p.vel.z);

    // Authoritative CombatMovementState for animation graph, audio, and HUD/replication consumers.
    if (p.mantling) p.moveState = CombatMovementState::Mantling;
    else if (!p.grounded) p.moveState = CombatMovementState::Airborne;
    else if (p.sliding) p.moveState = CombatMovementState::Sliding;
    else if (p.isProne) p.moveState = CombatMovementState::Prone;
    else if (p.tacSprint) p.moveState = CombatMovementState::TacticalSprint;
    else if (p.sprinting) p.moveState = CombatMovementState::Sprinting;
    else if (p.crouch) p.moveState = CombatMovementState::Crouching;
    else if (p.speed > 0.15f) p.moveState = CombatMovementState::Walking;
    else p.moveState = CombatMovementState::Idle;

    // Emit audible footstep events when sprinting (or running fast) on the ground so AI and spatial systems react.
    if (p.grounded && p.speed > 3.6f && !p.crouch && !p.isProne) {
        p.stepAccum += p.speed * dt;
        if (p.stepAccum >= 1.75f) {
            p.stepAccum -= 1.75f;
            SimEvent fs{SimEventKind::Footstep};
            fs.sourceId = p.id;
            fs.pos = p.pos;
            fs.scalar = p.speed;
            fs.flag = p.sprinting;
            state.events.push_back(fs);
        }
    } else if (!p.grounded || p.speed < 0.8f) {
        p.stepAccum = 0.0f;
    }
}

static void applyPlayerDamage(
    GameState& state,
    Player* attacker,
    Player& victim,
    float rawDamage,
    WeaponId weapon,
    bool headshot,
    bool throughSmoke,
    int hitGroup) {
    if (!victim.alive) return;
    const WeaponSpec& spec = getWeaponSpec(weapon);
    bool armored = headshot ? victim.helmet : (hitGroup != HitLegs && victim.armor > 0.0f);
    float finalDamage = rawDamage;
    if (armored && victim.armor > 0.0f) {
        float pen = spec.armorRatio;
        float dealt = rawDamage * pen;
        float armorCost = (rawDamage - dealt) * 0.5f;
        if (armorCost > victim.armor) {
            dealt = rawDamage - victim.armor * 2.0f;
            victim.armor = 0.0f;
        } else {
            victim.armor -= armorCost;
        }
        finalDamage = std::max(1.0f, dealt);
    }

    victim.health -= finalDamage;
    victim.tagTimer = std::max(victim.tagTimer, clampf(0.28f + finalDamage / 140.0f, 0.28f, 0.52f));
    victim.tagStrength = std::max(victim.tagStrength, clampf(0.32f + finalDamage / 110.0f, 0.32f, 0.65f));
    if (victim.grounded) {
        const float tagDamp = 1.0f - 0.32f * victim.tagStrength;
        victim.vel.x *= tagDamp;
        victim.vel.z *= tagDamp;
    }
    victim.spottedTimer = std::max(victim.spottedTimer, 1.2f);
    const int grp = std::clamp(hitGroup, 0, 4);
    if (attacker) {
        attacker->spottedTimer = std::max(attacker->spottedTimer, 0.9f);
        if (attacker->team != victim.team) {
            const int vIdx = victim.id - 1;
            const int aIdx = attacker->id - 1;
            if (vIdx >= 0 && vIdx < kMaxPlayerSlots) {
                attacker->damageDealtTo[vIdx] += finalDamage;
                attacker->lifeDealtTo[vIdx][grp].hits += 1;
                attacker->lifeDealtTo[vIdx][grp].dmg += finalDamage;
            }
            if (aIdx >= 0 && aIdx < kMaxPlayerSlots) {
                victim.lifeTakenFrom[aIdx][grp].hits += 1;
                victim.lifeTakenFrom[aIdx][grp].dmg += finalDamage;
            }
        }
    }

    if (!victim.human && attacker && attacker->team != victim.team) {
        victim.bot.threatId = attacker->id;
        victim.bot.threatPos = attacker->pos;
        victim.bot.threatTimer = 3.2f;
    }

    bool killed = victim.health <= 0.0f;
    if (killed) victim.health = 0.0f;

    if (victim.human) {
        if (&victim == humanPlayer(state))
            state.screenShake = std::min(0.45f, state.screenShake + std::min(0.22f, finalDamage / 120.0f));
        SimEvent ev{SimEventKind::PlayerHurt};
        ev.sourceId = attacker ? attacker->id : -1;
        ev.targetId = victim.id;
        ev.scalar = finalDamage;
        ev.flag = headshot;
        state.events.push_back(ev);
    }

    if (attacker && attacker->human && attacker->team != victim.team) {
        SimEvent ev{SimEventKind::HitConfirm};
        ev.sourceId = attacker->id;
        ev.targetId = victim.id;
        ev.flag = headshot;
        ev.flag2 = killed;
        state.events.push_back(ev);
    }

    if (killed) {
        victim.alive = false;
        victim.deaths += 1;
        victim.vel = {};
        victim.scopeLevel = 0;
        victim.reScopeLevel = 0;

        // Leave remaining ammo and grenades at the body so players walking/running over it automatically scavenge them.
        if (!victim.dog) {
            CorpseLoot loot;
            loot.pos = victim.pos;
            loot.primaryAmmo = std::max(0, victim.primaryMag + victim.primaryReserve);
            loot.secondaryAmmo = std::max(0, victim.secondaryMag + victim.secondaryReserve);
            loot.grenades = victim.grenades;
            victim.grenades.clear();
            if (loot.primaryAmmo > 0 || loot.secondaryAmmo > 0 || !loot.grenades.empty()) {
                state.corpseLoot.push_back(std::move(loot));
            }
        }

        // Drop primary weapon & defuse kit & C4 (not in the strike mode: everyone respawns armed, nothing to pick up)
        if (state.mode == GameMode::Strike || state.mode == GameMode::Versus) {
            // nothing dropped
        } else if (victim.primary != WeaponId::None) {
            dropSlotWeapon(state, victim, WeaponSlot::Primary, false);
        }
        if (victim.hasC4) {
            dropSlotWeapon(state, victim, WeaponSlot::Bomb, false);
        }
        if (victim.defuseKit && state.mode != GameMode::Versus) { // (Versus: everyone respawns with the full kit)
            victim.defuseKit = false;
            DroppedItem kit;
            kit.id = state.nextEntityId++;
            kit.isDefuseKit = true;
            kit.pos = {victim.pos.x, victim.pos.y + 0.35f, victim.pos.z};
            kit.vel = {0.0f, 1.5f, 0.0f};
            kit.pickupCooldown = 0.25f;
            state.drops.push_back(kit);
        }

        // Find assister (>= 40 dmg)
        Player* assister = nullptr;
        float bestAssistDmg = 40.0f;
        int vIdx = victim.id - 1;
        if (vIdx >= 0 && vIdx < kMaxPlayerSlots) {
            for (auto& p : state.players) {
                if (&p == attacker || p.team == victim.team) continue;
                if (p.damageDealtTo[vIdx] >= bestAssistDmg) {
                    bestAssistDmg = p.damageDealtTo[vIdx];
                    assister = &p;
                }
            }
        }
        if (assister) assister->assists += 1;

        if (attacker && attacker->team != victim.team) {
            attacker->kills += 1;
            attacker->score += 2;
            attacker->money = std::min(MatchConfig::kMaxMoney, attacker->money + spec.killReward);
            attacker->multiKillCount = (attacker->multiKillTimer > 0.0f) ? (attacker->multiKillCount + 1) : 1;
            attacker->multiKillTimer = 4.5f;
        }

        // Populate itemized DeathReport & Killcam tracking for the eliminated player.
        {
            Player::DeathReport& dr = victim.deathReport;
            dr = {};
            dr.valid = true;
            dr.weapon = weapon;
            dr.headshot = headshot;
            dr.throughSmoke = throughSmoke;
            dr.killcamMax = 3.6f;
            dr.killcamT = 3.6f;
            if (attacker && attacker != &victim) {
                dr.killerId = attacker->id;
                dr.killerName = attacker->name;
                dr.killerTeam = attacker->team;
                dr.distanceM = length(attacker->pos - victim.pos);
                dr.killerHpLeft = attacker->alive ? attacker->health : 0.0f;
                dr.killerPos = attacker->pos;
                const int aIdx = attacker->id - 1;
                if (aIdx >= 0 && aIdx < kMaxPlayerSlots) {
                    for (int g = 0; g < 5; ++g) {
                        dr.taken[g] = victim.lifeTakenFrom[aIdx][g];
                        dr.dealt[g] = victim.lifeDealtTo[aIdx][g];
                    }
                }
            } else {
                dr.killerId = -1;
                dr.killerName = (weapon == WeaponId::None) ? "FALL DAMAGE" : (weapon == WeaponId::C4 ? "C4 BLAST" : "SELF");
                dr.killerTeam = victim.team;
                dr.killerPos = victim.pos;
                dr.taken[grp].hits = 1;
                dr.taken[grp].dmg = finalDamage;
            }
        }

        KillFeedItem kf;
        kf.attacker = attacker ? attacker->name : (weapon == WeaponId::None ? "FALL" : "C4");
        kf.attackerTeam = attacker ? attacker->team : Team::T;
        kf.assister = assister ? assister->name : "";
        kf.victim = victim.name;
        kf.victimTeam = victim.team;
        kf.weapon = weapon;
        kf.headshot = headshot;
        kf.throughSmoke = throughSmoke;
        state.killFeed.push_back(kf);
        if (state.killFeed.size() > 6) state.killFeed.erase(state.killFeed.begin());

        SimEvent kev{SimEventKind::PlayerKill};
        kev.sourceId = attacker ? attacker->id : -1;
        kev.targetId = victim.id;
        kev.weapon = weapon;
        kev.flag = headshot;
        state.events.push_back(kev);
        recordMapDanger(victim.team, victim.pos, 1.0f);
        recordMapEngagement(victim.pos);
        if (state.mode == GameMode::Strike) strikeOnDeath(state, victim);
        if (state.mode == GameMode::Versus) versusOnDeath(state, victim, attacker);
    }
}

// Everyone's hit boxes. For a shooter on a network host: where the others were when the shooter saw them.
static std::vector<PlayerHitbox> gatherHitboxes(const GameState& state, const Player* shooter = nullptr) {
    std::vector<PlayerHitbox> hbs;
    hbs.reserve(state.players.size());
    for (const auto& p : state.players) {
        hbs.push_back({p.id, p.team, p.alive, p.pos.x, p.pos.y, p.pos.z, playerHullHeight(p), p.dog ? p.bodyYaw : p.yaw, p.dog, p.lean, p.prone});
    }
    if (shooter && state.lagCompensation && (shooter->lagTicks > 0 || shooter->lagFrac > 1e-3f) && !state.hitHistory.empty()) {
        const size_t n = state.hitHistory.size();
        const size_t back0 = std::min(static_cast<size_t>(std::max(0, shooter->lagTicks)), n - 1);
        const size_t back1 = std::min(back0 + 1, n - 1);
        const float frac = clampf(shooter->lagFrac, 0.0f, 1.0f);
        const std::vector<PlayerHitbox>& past0 = state.hitHistory[(state.hitHead + n - back0) % n];
        const std::vector<PlayerHitbox>& past1 = state.hitHistory[(state.hitHead + n - back1) % n];
        if (past0.size() == hbs.size()) {
            const bool canLerp = past1.size() == hbs.size() && frac > 1e-3f && back1 != back0;
            for (size_t i = 0; i < hbs.size(); ++i) {
                if (hbs[i].id == shooter->id || !hbs[i].alive || !past0[i].alive) continue;
                if (canLerp && past1[i].alive &&
                    std::hypot(past0[i].x - past1[i].x, past0[i].z - past1[i].z) < 2.0f) {
                    hbs[i].x = lerpf(past0[i].x, past1[i].x, frac);
                    hbs[i].y = lerpf(past0[i].y, past1[i].y, frac);
                    hbs[i].z = lerpf(past0[i].z, past1[i].z, frac);
                    hbs[i].height = lerpf(past0[i].height, past1[i].height, frac);
                    hbs[i].yaw = wrapAngle(past0[i].yaw + wrapAngle(past1[i].yaw - past0[i].yaw) * frac);
                    hbs[i].lean = lerpf(past0[i].lean, past1[i].lean, frac);
                    hbs[i].prone = lerpf(past0[i].prone, past1[i].prone, frac);
                } else {
                    hbs[i].x = past0[i].x;
                    hbs[i].y = past0[i].y;
                    hbs[i].z = past0[i].z;
                    hbs[i].height = past0[i].height;
                    hbs[i].yaw = past0[i].yaw;
                    hbs[i].lean = past0[i].lean;
                    hbs[i].prone = past0[i].prone;
                }
            }
        }
    }
    return hbs;
}

static void recordHitboxes(GameState& state) {
    constexpr size_t kHistory = 48; // 0.75 seconds of ticks for high-latency sub-tick lag compensation
    if (state.hitHistory.size() != kHistory) state.hitHistory.assign(kHistory, {});
    state.hitHead = (state.hitHead + 1) % kHistory;
    state.hitHistory[state.hitHead] = gatherHitboxes(state);
}

static void fireKnife(GameState& state, Player& p, bool heavy) {
    const GameMap& map = getGameMap();
    Vec3 eye = playerEyePos(p);
    Vec3 fwd = anglesToDir(p.yaw, p.pitch);
    float range = heavy ? 2.25f : 2.35f;

    SimEvent sw{SimEventKind::KnifeSwing};
    sw.sourceId = p.id;
    sw.flag = heavy;
    state.events.push_back(sw);

    // Build enemy-only hitboxes so nearby teammates never absorb a close-range knife thrust.
    std::vector<PlayerHitbox> hbs = gatherHitboxes(state, &p);
    hbs.erase(std::remove_if(hbs.begin(), hbs.end(),
                             [&](const PlayerHitbox& hb) { return hb.id == p.id || hb.team == p.team || !hb.alive; }),
              hbs.end());

    Player* best = nullptr;
    Vec3 hitPos{};
    Vec3 hitNormal = fwd * -1.0f;
    int hitGroup = HitChest;
    bool headshot = false;

    // Pass 1: exact center raycast against enemy hitboxes (catches head, torso, legs, crouched, prone, and dogs).
    RayHit rh = raycastWorld(map, eye, fwd, range, hbs, p.id, nullptr, true);
    int stationHit = -1;
    float stationT = range;
    Vec3 stationN = fwd * -1.0f;
    if (state.mode == GameMode::Strike && p.team == Team::T) {
        stationHit = strikeRayStation(state, eye, fwd, rh.hit ? rh.t : range, stationT, stationN);
    }

    if (stationHit < 0 && rh.hit && rh.hitPlayer) {
        Player* victim = findPlayer(state, rh.playerId);
        if (victim && victim->alive && victim->team != p.team) {
            best = victim;
            hitPos = rh.point;
            hitNormal = rh.normal;
            hitGroup = rh.hitGroup;
            headshot = rh.headshot;
        }
    }

    // Pass 2: forgiving close-quarters melee sweep cone across each enemy's body (standing, crouched, prone, dog).
    if (!best) {
        float bestDist = 1e9f;
        for (auto& other : state.players) {
            if (!other.alive || other.id == p.id || other.team == p.team) continue;
            Vec3 pts[3];
            int nPts = 0;
            if (other.dog) {
                pts[nPts++] = playerChestPos(other);
                pts[nPts++] = other.pos + Vec3{0.0f, 0.30f, 0.0f};
            } else if (other.prone) {
                const float sy = std::sin(other.yaw), cy = std::cos(other.yaw);
                pts[nPts++] = playerChestPos(other);
                pts[nPts++] = other.pos + Vec3{sy * 0.50f, 0.24f, cy * 0.50f};
                pts[nPts++] = other.pos - Vec3{sy * 0.45f, -0.22f, cy * 0.45f};
            } else {
                float h = playerHullHeight(other);
                pts[nPts++] = playerChestPos(other);
                pts[nPts++] = other.pos + Vec3{0.0f, h - 0.14f, 0.0f};
                pts[nPts++] = other.pos + Vec3{0.0f, h * 0.42f, 0.0f};
            }
            for (int k = 0; k < nPts; ++k) {
                Vec3 d = pts[k] - eye;
                float dist = length(d);
                if (dist > range || dist < 0.001f) continue;
                float align = dot(d / dist, fwd);
                float minAlign = (dist < 0.80f) ? 0.25f : 0.50f;
                if (align < minAlign) continue;
                if (wallBetween(map, eye, pts[k])) continue;
                if (dist < bestDist) {
                    bestDist = dist;
                    best = &other;
                    hitPos = pts[k];
                    hitNormal = (eye - pts[k]) / dist;
                    headshot = (!other.dog && !other.prone && k == 1 && align >= 0.90f);
                    hitGroup = headshot ? HitHead : HitChest;
                }
            }
        }
    }

    if (best) {
        float facing = std::sin(best->yaw) * std::sin(p.yaw) + std::cos(best->yaw) * std::cos(p.yaw);
        bool backstab = !best->dog && (facing > 0.35f);
        float dmg = heavy ? (backstab ? 220.0f : 120.0f) : (backstab ? 115.0f : (headshot ? 75.0f : 55.0f));
        float hlen = std::hypot(fwd.x, fwd.z);
        if (hlen > 1e-4f && !best->dog) {
            float push = heavy ? 1.35f : 0.65f;
            best->vel.x += (fwd.x / hlen) * push;
            best->vel.z += (fwd.z / hlen) * push;
        }
        applyPlayerDamage(state, &p, *best, dmg, WeaponId::Knife, headshot, false, hitGroup);

        SimEvent imp{SimEventKind::BulletImpact};
        imp.pos = hitPos;
        imp.endPos = hitNormal;
        imp.dir = fwd;
        imp.sourceId = p.id;
        imp.targetId = best->id;
        imp.weapon = WeaponId::Knife;
        imp.flag = true;
        imp.flag2 = !best->alive;
        imp.group = static_cast<uint8_t>(hitGroup);
        imp.scalar = heavy ? 1.8f : 1.0f;
        state.events.push_back(imp);
        return;
    }

    if (stationHit >= 0 && p.team == Team::T) {
        SimEvent imp{SimEventKind::BulletImpact};
        imp.pos = eye + fwd * stationT;
        imp.endPos = stationN;
        imp.dir = fwd;
        imp.sourceId = p.id;
        imp.weapon = WeaponId::Knife;
        imp.flag = false;
        imp.mat = static_cast<uint8_t>(SurfaceMat::MetalDoor);
        state.events.push_back(imp);
        strikeDamageStation(state, stationHit, heavy ? 85.0f : 45.0f, &p);
        return;
    }

    if (rh.hit && !rh.hitPlayer) {
        SimEvent imp{SimEventKind::BulletImpact};
        imp.pos = rh.point;
        imp.endPos = rh.normal;
        imp.dir = fwd;
        imp.sourceId = p.id;
        imp.weapon = WeaponId::Knife;
        imp.flag = false;
        imp.mat = static_cast<uint8_t>(rh.mat);
        state.events.push_back(imp);
    }
}

static void throwGrenade(GameState& state, Player& p, bool underhand) {
    if (p.grenades.empty()) return;
    int idx = std::clamp(p.activeGrenadeIdx, 0, static_cast<int>(p.grenades.size()) - 1);
    WeaponId gType = p.grenades[idx];
    p.grenades.erase(p.grenades.begin() + idx);
    if (p.activeGrenadeIdx >= static_cast<int>(p.grenades.size())) p.activeGrenadeIdx = 0;
    if (p.grenades.empty()) {
        p.activeSlot = (p.primary != WeaponId::None) ? WeaponSlot::Primary : ((p.secondary != WeaponId::None) ? WeaponSlot::Secondary : WeaponSlot::Knife);
    }

    Vec3 eye = playerEyePos(p);
    Vec3 dir = anglesToDir(p.yaw, clampf(p.pitch + 0.08f, -1.35f, 1.35f));
    float speed = underhand ? 8.5f : 18.5f;

    ActiveGrenade g;
    g.id = state.nextEntityId++;
    g.type = gType;
    g.ownerId = p.id;
    g.ownerTeam = p.team;
    g.pos = eye + dir * 0.45f;
    g.vel = dir * speed + Vec3{p.vel.x * 0.35f, 2.2f, p.vel.z * 0.35f};
    g.fuse = (gType == WeaponId::Molotov || gType == WeaponId::Incendiary) ? 2.2f : 1.55f;
    state.grenades.push_back(g);

    // Practice mode: record last throw for instant rethrow & replenish thrown grenade for continuous utility drills.
    if (state.practice.enabled && p.human) {
        state.practice.hasLastThrow = true;
        state.practice.lastThrowType = gType;
        state.practice.lastThrowPos = g.pos;
        state.practice.lastThrowVel = g.vel;
        if (state.practice.infiniteAmmo) {
            p.grenades.insert(p.grenades.begin() + std::min(idx, static_cast<int>(p.grenades.size())), gType);
            p.activeSlot = WeaponSlot::Grenade;
            p.activeGrenadeIdx = std::min(idx, static_cast<int>(p.grenades.size()) - 1);
        }
    }

    SimEvent ev{SimEventKind::GrenadeThrow};
    ev.sourceId = p.id;
    ev.weapon = gType;
    ev.pos = g.pos;
    state.events.push_back(ev);
}

struct BallisticProfile {
    float muzzleVel; // m/s
    float drag;      // air drag coefficient (1/s)
    float massKg;    // projectile mass (kg) for impact momentum
    float penPower;  // base penetration energy
};

static BallisticProfile weaponBallistics(const WeaponSpec& spec) {
    switch (spec.category) {
    case WeaponCategory::Sniper: return {930.0f, 0.0020f, 0.0162f, 2.55f};
    case WeaponCategory::Rifle: return {spec.silenced ? 790.0f : 885.0f, 0.0032f, 0.0042f, 1.40f};
    case WeaponCategory::SMG: return {spec.silenced ? 340.0f : 430.0f, 0.0050f, 0.0075f, 0.68f};
    case WeaponCategory::Shotgun: return {395.0f, 0.0110f, 0.0035f, 0.36f};
    default: // Pistol (Deagle .50 AE vs 9mm/.45)
        if (spec.damage > 45.0f) return {470.0f, 0.0044f, 0.0194f, 1.25f};
        return {spec.silenced ? 310.0f : 375.0f, 0.0055f, 0.0080f, 0.56f};
    }
}

static bool pointInSolidWorld(const GameMap& map, const Vec3& pt) {
    if (pt.y < 0.0f) return true;
    for (const MapBox& b : map.boxes) {
        if (b.broken) continue;
        if (pt.x < b.minX || pt.x > b.maxX || pt.y < b.minY || pt.y > b.maxY || pt.z < b.minZ || pt.z > b.maxZ) continue;
        if (b.shape == BoxShape::Cylinder) {
            float cx = (b.minX + b.maxX) * 0.5f, cz = (b.minZ + b.maxZ) * 0.5f;
            float r = std::min(b.maxX - b.minX, b.maxZ - b.minZ) * 0.5f;
            float dx = pt.x - cx, dz = pt.z - cz;
            if (dx * dx + dz * dz > r * r) continue;
        } else if (b.shape == BoxShape::Obb) {
            float cx = (b.minX + b.maxX) * 0.5f, cz = (b.minZ + b.maxZ) * 0.5f;
            float c = std::cos(b.yaw), s = std::sin(b.yaw);
            float dx = pt.x - cx, dz = pt.z - cz;
            float lx = dx * c - dz * s, lz = dx * s + dz * c;
            if (lx < -b.hx || lx > b.hx || lz < -b.hz || lz > b.hz) continue;
        }
        return true;
    }
    return false;
}

static bool isDestructibleCrate(const MapBox& b) {
    if (b.kind != BoxKind::Crate || b.inModel || b.prop != 0) return false;
    if (b.mat != SurfaceMat::WoodCrate && b.mat != SurfaceMat::DevWood) return false;
    return (b.maxY - b.minY) <= 1.75f && (b.maxX - b.minX) <= 2.6f && (b.maxZ - b.minZ) <= 2.6f;
}

static void syncDynamicProps(GameState& state, const GameMap& map) {
    if (state.brokenLights.size() != map.lights.size()) state.brokenLights.assign(map.lights.size(), 0);
    if (state.boxHealth.size() != map.boxes.size()) {
        state.boxHealth.assign(map.boxes.size(), 0.0f);
        for (size_t bi = 0; bi < map.boxes.size(); ++bi)
            if (isDestructibleCrate(map.boxes[bi]) && !map.boxes[bi].broken) state.boxHealth[bi] = 115.0f;
    }
    size_t doorCount = 0, drumCount = 0;
    for (const MapProp& pr : map.props) {
        if (pr.type == PropType::Door) ++doorCount;
        else if (pr.type == PropType::Drum) ++drumCount;
    }
    if (state.doors.size() == doorCount && state.drums.size() == drumCount) return;
    state.doors.clear();
    state.drums.clear();
    for (size_t i = 0; i < map.props.size(); ++i) {
        const MapProp& pr = map.props[i];
        if (pr.type == PropType::Door) {
            state.doors.push_back({static_cast<int>(i), 0.0f, 1.0f, 0.0f});
        } else if (pr.type == PropType::Drum) {
            int bi = -1;
            for (size_t k = 0; k < map.boxes.size(); ++k) {
                if (map.boxes[k].prop == static_cast<uint16_t>(i + 1)) {
                    bi = static_cast<int>(k);
                    break;
                }
            }
            state.drums.push_back({static_cast<int>(i), bi, {pr.x, pr.y, pr.z}, {}, 0.0f, 0.0f, pr.yaw, false});
        }
    }
}

static void knockDrum(GameState& state, const GameMap& map, int propIdx, const Vec3& dir, float impulse) {
    syncDynamicProps(state, map);
    for (DrumState& d : state.drums) {
        if (d.propIdx != propIdx) continue;
        float hl = std::hypot(dir.x, dir.z);
        float dx = hl > 1e-4f ? dir.x / hl : 1.0f;
        float dz = hl > 1e-4f ? dir.z / hl : 0.0f;
        if (!d.tipped) {
            d.tipped = true;
            d.fallYaw = std::atan2(dx, dz);
        }
        d.tiltVel = std::min(9.5f, d.tiltVel + 2.6f * impulse);
        d.vel.x += dx * (1.25f * impulse);
        d.vel.z += dz * (1.25f * impulse);
        d.vel.y = std::max(d.vel.y, 0.45f * impulse);
        break;
    }
}

static bool rayClosedDoor(
    const GameState& state,
    const GameMap& map,
    const Vec3& orig,
    const Vec3& dir,
    float maxT,
    float& outT,
    Vec3& outNormal,
    int& outDoorIdx,
    SurfaceMat& outMat) {
    bool hit = false;
    float best = maxT;
    for (size_t di = 0; di < state.doors.size(); ++di) {
        const DoorState& ds = state.doors[di];
        if (ds.open > 0.35f || ds.propIdx < 0 || ds.propIdx >= static_cast<int>(map.props.size())) continue;
        const MapProp& p = map.props[ds.propIdx];
        const float hw = std::max(0.3f, p.length) * 0.5f;
        const float h = std::max(1.0f, p.count / 100.0f);
        MapBox leaf{};
        leaf.shape = BoxShape::Obb;
        leaf.yaw = p.yaw;
        leaf.hx = hw;
        leaf.hz = 0.045f;
        float c = std::cos(p.yaw), s = std::sin(p.yaw);
        float ex = std::fabs(c) * leaf.hx + std::fabs(s) * leaf.hz;
        float ez = std::fabs(s) * leaf.hx + std::fabs(c) * leaf.hz;
        leaf.minX = p.x - ex;
        leaf.maxX = p.x + ex;
        leaf.minZ = p.z - ez;
        leaf.maxZ = p.z + ez;
        leaf.minY = p.y;
        leaf.maxY = p.y + h;
        leaf.mat = p.variant == 1 ? SurfaceMat::MetalDoor : SurfaceMat::WoodCrate;
        float t = 0.0f;
        Vec3 n{};
        if (rayMapBox(leaf, orig, dir, best, t, n)) {
            best = t;
            outT = t;
            outNormal = n;
            outDoorIdx = static_cast<int>(di);
            outMat = leaf.mat;
            hit = true;
        }
    }
    return hit;
}

static void updateDynamicProps(GameState& state, const GameMap& map, float dt) {
    syncDynamicProps(state, map);
    for (DoorState& ds : state.doors) {
        if (ds.propIdx < 0 || ds.propIdx >= static_cast<int>(map.props.size())) continue;
        const MapProp& p = map.props[ds.propIdx];
        bool wantOpen = false;
        float swingDir = ds.dir;
        for (const Player& pl : state.players) {
            if (!pl.alive) continue;
            float dx = pl.pos.x - p.x, dz = pl.pos.z - p.z;
            if (dx * dx + dz * dz < 2.25f * 2.25f && std::fabs(pl.pos.y - p.y) < 2.0f) {
                wantOpen = true;
                // Swing away from the approaching player's side of the doorway (+Z in door local frame).
                float localZ = dx * std::sin(p.yaw) + dz * std::cos(p.yaw);
                swingDir = localZ >= 0.0f ? -1.0f : 1.0f;
                break;
            }
        }
        if (wantOpen) {
            if (ds.open < 0.08f) ds.dir = swingDir;
            ds.hold = 2.6f;
        } else {
            ds.hold = std::max(0.0f, ds.hold - dt);
        }
        float target = (wantOpen || ds.hold > 0.0f) ? 1.0f : 0.0f;
        float rate = target > ds.open ? 5.5f : 2.2f;
        ds.open += (target - ds.open) * std::min(1.0f, dt * rate);
    }

    for (DrumState& d : state.drums) {
        if (!d.tipped) continue;
        // Gravity torque tips the steel barrel over onto its side, with a subtle metallic bounce on contact.
        if (d.tilt < kPi * 0.5f) {
            d.tiltVel += 12.5f * std::sin(d.tilt + 0.18f) * dt;
            d.tilt += d.tiltVel * dt;
            if (d.tilt >= kPi * 0.5f) {
                d.tilt = kPi * 0.5f;
                d.tiltVel = -d.tiltVel * 0.22f;
                if (std::fabs(d.tiltVel) < 0.35f) d.tiltVel = 0.0f;
            }
        } else if (std::fabs(d.tiltVel) > 0.01f) {
            d.tiltVel += 14.0f * dt;
            d.tilt = std::min(kPi * 0.5f, d.tilt + d.tiltVel * dt);
            if (d.tilt >= kPi * 0.5f) d.tiltVel = 0.0f;
        }
        if (d.tilt > 0.55f && d.boxIdx >= 0) setActiveMapBoxBroken(static_cast<size_t>(d.boxIdx), true);
        d.vel.y -= MatchConfig::kGravity * 0.7f * dt;
        Vec3 next = d.pos + d.vel * dt;
        float fy = sampleSupportY(map, next.x, next.z, 0.28f, d.pos.y + 0.2f);
        if (next.y <= fy) {
            next.y = fy;
            if (d.vel.y < -1.0f) d.vel.y = -d.vel.y * 0.25f;
            else d.vel.y = 0.0f;
            float drag = std::exp(-dt * 4.5f);
            d.vel.x *= drag;
            d.vel.z *= drag;
        }
        Vec2 res = resolvePlayerXZ(map, next.x, next.z, next.y, 0.6f, 0.30f);
        if (std::fabs(res.x - next.x) > 1e-4f) d.vel.x *= -0.35f;
        if (std::fabs(res.z - next.z) > 1e-4f) d.vel.z *= -0.35f;
        d.pos = {res.x, next.y, res.z};
    }
}

static void blastDynamicWorld(GameState& state, const GameMap& map, const Vec3& center, float radius, float strength) {
    syncDynamicProps(state, map);
    // Shatter nearby breakable glass panels and splinter destructible wooden cover crates.
    for (size_t bi = 0; bi < map.boxes.size(); ++bi) {
        const MapBox& b = map.boxes[bi];
        if (b.broken) continue;
        Vec3 bc{(b.minX + b.maxX) * 0.5f, (b.minY + b.maxY) * 0.5f, (b.minZ + b.maxZ) * 0.5f};
        float d = length(bc - center);
        if (b.mat == SurfaceMat::Glass && d <= radius * 1.15f) {
            setActiveMapBoxBroken(bi, true);
            SimEvent imp{SimEventKind::BulletImpact};
            imp.pos = bc;
            imp.endPos = normalize(bc - center + Vec3{0, 0.01f, 0});
            imp.mat = static_cast<uint8_t>(SurfaceMat::Glass);
            state.events.push_back(imp);
        } else if (bi < state.boxHealth.size() && state.boxHealth[bi] > 0.0f && d <= radius * 1.15f) {
            state.boxHealth[bi] -= strength * 22.0f * (1.0f - d / (radius * 1.25f));
            if (state.boxHealth[bi] <= 0.0f) {
                state.boxHealth[bi] = 0.0f;
                setActiveMapBoxBroken(bi, true);
                state.events.push_back({SimEventKind::CrateBreak, -1, static_cast<int>(bi), WeaponId::HeGrenade, bc,
                                        normalize(bc - center + Vec3{0, 0.2f, 0})});
            }
        }
    }
    // Knock out nearby map lights within blast radius.
    for (size_t li = 0; li < map.lights.size() && li < state.brokenLights.size(); ++li) {
        if (state.brokenLights[li]) continue;
        if (length(map.lights[li].pos - center) <= radius * 1.1f) {
            state.brokenLights[li] = 1;
            state.events.push_back({SimEventKind::LightBreak, -1, static_cast<int>(li), WeaponId::HeGrenade, map.lights[li].pos});
        }
    }
    // Blow closed doors open.
    for (DoorState& ds : state.doors) {
        if (ds.propIdx < 0 || ds.propIdx >= static_cast<int>(map.props.size())) continue;
        const MapProp& p = map.props[ds.propIdx];
        Vec3 dp{p.x, p.y + 1.0f, p.z};
        if (length(dp - center) <= radius) {
            float dx = center.x - p.x, dz = center.z - p.z;
            float localZ = dx * std::sin(p.yaw) + dz * std::cos(p.yaw);
            ds.dir = localZ >= 0.0f ? -1.0f : 1.0f;
            ds.open = 1.0f;
            ds.hold = 5.0f;
        }
    }
    // Knock over and launch nearby steel drums.
    for (const DrumState& d : state.drums) {
        Vec3 diff = d.pos + Vec3{0, 0.45f, 0} - center;
        float dist = length(diff);
        if (dist > radius || dist < 0.05f) continue;
        float atten = 1.0f - dist / radius;
        knockDrum(state, map, d.propIdx, diff / dist, std::max(0.6f, strength * atten * 0.45f));
    }
}

static void fireGun(GameState& state, Player& p) {
    const GameMap& map = getGameMap();
    WeaponId wid = p.activeWeapon();
    const WeaponSpec& spec = getWeaponSpec(wid);

    float totalPitchKick = p.aimPunchPitch;
    float totalYawKick = p.aimPunchYaw;

    RecoilOffset rStep = getWeaponRecoilStep(wid, p.recoilShots);
    // Steady shooting: controlled vertical climb, minimal horizontal jitter, and strong brace when ADS/crouched/prone.
    const float adsStab = p.scopeLevel > 0 ? 0.60f : 1.0f;
    const float stanceStab = lerpf(lerpf(1.0f, 0.80f, p.duck), 0.50f, p.prone);
    const float totalStab = 0.55f * adsStab * stanceStab;
    p.recoilShots += 1;
    p.recoilResetTimer = std::max(0.30f, spec.cycleTime * 2.2f);
    p.aimPunchPitch += rStep.pitch * totalStab;
    p.aimPunchYaw += (rStep.yaw + (state.rng.nextFloat() - 0.5f) * spec.viewKick * 0.05f) * totalStab;

    float spread = computeWeaponSpread(p);
    if (state.mode == GameMode::Versus && !p.human) spread += VersusBot::kShotSpread;
    // Apply continuous firing inaccuracy bloom AFTER computing this shot's spread so first-shot tap accuracy stays crisp.
    const float shotBloom = (spec.category == WeaponCategory::Sniper) ? 0.022f
                          : (wid == WeaponId::Deagle)                 ? 0.016f
                          : (spec.category == WeaponCategory::Rifle)  ? 0.0026f * spec.recoilScale
                          : (spec.category == WeaponCategory::SMG)    ? 0.0018f * spec.recoilScale
                                                                      : 0.0038f * spec.recoilScale;
    p.fireInaccuracy = std::min(0.032f, p.fireInaccuracy + shotBloom * stanceStab * adsStab);
    Vec3 eye = playerEyePos(p);
    auto hitboxes = gatherHitboxes(state, &p);
    // From the hip the shot goes along the crosshair, which the centred hold puts a little under the view centre.
    const float hipDrop = p.scopeLevel == 0 ? p.hipAimDrop : 0.0f;
    const BallisticProfile bal = weaponBallistics(spec);
    const float v0 = bal.muzzleVel;
    const float basePen = bal.penPower;

    for (int pellet = 0; pellet < spec.pellets; ++pellet) {
        float ang = 0.0f;
        float rad = 0.0f;
        if (spec.pellets > 1) {
            // Stratified shotgun pattern: 1 tight center pellet + evenly spaced outer ring with organic jitter.
            if (pellet == 0) {
                ang = state.rng.nextFloat() * kTwoPi;
                rad = spread * (0.08f + 0.14f * state.rng.nextFloat());
            } else {
                const int ringN = spec.pellets - 1;
                const float sector = kTwoPi / static_cast<float>(ringN);
                ang = (pellet - 1) * sector + (state.rng.nextFloat() - 0.5f) * sector * 0.45f;
                rad = spread * (0.55f + 0.45f * state.rng.nextFloat());
            }
        } else {
            ang = state.rng.nextFloat() * kTwoPi;
            rad = spread * std::sqrt(state.rng.nextFloat());
        }
        float syaw = p.yaw + totalYawKick + std::cos(ang) * rad;
        float spitch = clampf(p.pitch - hipDrop + totalPitchKick + std::sin(ang) * rad, -1.45f, 1.45f);
        Vec3 dir = anglesToDir(syaw, spitch);

        Vec3 segOrig = eye;
        Vec3 segDir = dir;
        float curVel = v0;
        float distLeft = spec.range;
        float totalDist = 0.0f;
        float dmgMul = 1.0f;
        float penLeft = basePen;
        bool ricocheted = false;
        int ignoreId = p.id;
        Vec3 firstEnd = eye + dir * std::min(spec.range, 90.0f);

        for (int seg = 0; seg < 6 && distLeft > 0.25f && dmgMul > 0.12f && curVel > 40.0f; ++seg) {
            // Multi-segment ballistic trajectory: crisp straight flight inside 30 m (zero close-quarters offset),
            // then realistic aerodynamic drag + parabolic gravity drop every 24 m beyond 30 m.
            float segMax = distLeft;
            const float stepCap = (totalDist < 0.01f) ? 30.0f : 24.0f;
            const bool splitStep = spec.category != WeaponCategory::Shotgun && distLeft > stepCap;
            if (splitStep) segMax = stepCap;

            RayHit hit = raycastWorld(map, segOrig, segDir, segMax, hitboxes, ignoreId, &state.smokes, true);
            int doorHit = -1;
            {
                float dtDoor = 0.0f;
                Vec3 dn{};
                SurfaceMat dMat = SurfaceMat::WoodCrate;
                if (rayClosedDoor(state, map, segOrig, segDir, hit.hit ? hit.t : segMax, dtDoor, dn, doorHit, dMat)) {
                    hit = RayHit{};
                    hit.hit = true;
                    hit.t = dtDoor;
                    hit.point = segOrig + segDir * dtDoor;
                    hit.normal = dn;
                    hit.mat = dMat;
                }
            }
            int stationHit = -1;
            if (state.mode == GameMode::Strike) {
                float st = 0.0f;
                Vec3 sn{};
                stationHit = strikeRayStation(state, segOrig, segDir, hit.hit ? hit.t : segMax, st, sn);
                if (stationHit >= 0) {
                    hit = RayHit{};
                    hit.hit = true;
                    hit.t = st;
                    hit.point = segOrig + segDir * st;
                    hit.normal = sn;
                    hit.mat = SurfaceMat::MetalDoor;
                }
            }

            // Shootable dynamic map lights along this exact ballistic segment (accurate before any long-range drop).
            if (pellet == 0 && !map.lights.empty()) {
                syncDynamicProps(state, map);
                const float segLen = hit.hit ? hit.t : segMax;
                for (size_t li = 0; li < map.lights.size() && li < state.brokenLights.size(); ++li) {
                    if (state.brokenLights[li]) continue;
                    const float proj = clampf(dot(map.lights[li].pos - segOrig, segDir), 0.0f, segLen);
                    const Vec3 cl = segOrig + segDir * proj;
                    if (length(map.lights[li].pos - cl) < 0.45f) {
                        state.brokenLights[li] = 1;
                        state.events.push_back({SimEventKind::LightBreak, p.id, static_cast<int>(li), wid, map.lights[li].pos});
                    }
                }
            }

            if (!hit.hit) {
                if (splitStep) {
                    // Advance ballistic projectile: aerodynamic velocity drag + gravity deflection along flight time.
                    segOrig = segOrig + segDir * segMax;
                    totalDist += segMax;
                    distLeft -= segMax;
                    float tFlight = segMax / std::max(curVel, 60.0f);
                    curVel *= std::exp(-bal.drag * segMax);
                    float dropRate = (totalDist > 30.01f) ? 9.81f : 4.9f;
                    segDir = normalize(segDir + Vec3{0.0f, -dropRate * tFlight / std::max(curVel, 80.0f), 0.0f});
                    firstEnd = segOrig + segDir * std::min(distLeft, 50.0f);
                    continue;
                }
                if (seg == 0) firstEnd = segOrig + segDir * std::min(segMax, 90.0f);
                break;
            }

            totalDist += hit.t;
            distLeft -= hit.t;
            curVel *= std::exp(-bal.drag * hit.t);
            const float keRatio = clampf((curVel * curVel) / std::max(1.0f, v0 * v0), 0.25f, 1.0f);
            if (seg == 0) firstEnd = hit.point;

            SimEvent imp{SimEventKind::BulletImpact};
            imp.pos = hit.point;
            imp.endPos = hit.normal;
            imp.flag = hit.hitPlayer;
            imp.mat = static_cast<uint8_t>(hit.mat);
            imp.dir = segDir;
            imp.weapon = wid;
            imp.sourceId = p.id;
            imp.scalar = clampf(bal.massKg * curVel * 0.22f, 0.25f, 3.0f); // physical bullet momentum scalar
            if (hit.hitPlayer) {
                imp.targetId = hit.playerId;
                imp.group = static_cast<uint8_t>(hit.hitGroup);
            }

            if (stationHit >= 0 && p.team == Team::T) {
                state.events.push_back(imp);
                float falloff = std::max(0.45f, 1.0f - (totalDist / 10.0f) * spec.falloffPer10m);
                strikeDamageStation(state, stationHit, spec.damage * falloff * dmgMul, &p);
                break;
            }
            if (hit.hitPlayer) {
                bool killedTarget = false;
                Player* victim = findPlayer(state, hit.playerId);
                if (victim && victim->team != p.team) {
                    const bool wasAlive = victim->alive;
                    float falloff = std::max(0.45f, 1.0f - (totalDist / 10.0f) * spec.falloffPer10m);
                    float dmg = spec.damage * falloff * dmgMul;
                    if (state.mode == GameMode::Versus && !p.human) dmg *= VersusBot::kDamage;
                    if (hit.hitGroup == HitHead) dmg *= spec.headshotMul;
                    else if (hit.hitGroup == HitStomach) dmg *= 1.25f;
                    else if (hit.hitGroup == HitLegs) dmg *= 0.75f;
                    bool throughSmoke = sightBlockedBySmoke(eye, hit.point, state.smokes);
                    // Physical bullet momentum knockback (staggers target slightly along shot vector).
                    float hlen = std::hypot(segDir.x, segDir.z);
                    if (hlen > 1e-4f && !victim->dog) {
                        float push = clampf(imp.scalar * 0.42f * dmgMul, 0.10f, 1.25f);
                        victim->vel.x += (segDir.x / hlen) * push;
                        victim->vel.z += (segDir.z / hlen) * push;
                    }
                    applyPlayerDamage(state, &p, *victim, dmg, wid, hit.headshot, throughSmoke, hit.hitGroup);
                    killedTarget = wasAlive && !victim->alive;
                }
                imp.flag2 = killedTarget; // signals kill-shot for heavier arterial blood & ragdoll impulse
                state.events.push_back(imp);
                // High-power rifle & sniper rounds can pass through a body for collateral hits.
                if (penLeft * keRatio >= 1.10f) {
                    penLeft -= 1.05f;
                    dmgMul *= 0.65f;
                    curVel *= 0.72f;
                    ignoreId = hit.playerId;
                    segOrig = hit.point + segDir * 0.45f;
                    continue;
                }
                break;
            }

            // World geometry hit: breakable glass shatters, lights burst, wooden crates splinter, drums tip.
            syncDynamicProps(state, map);
            if (hit.boxIndex >= 0 && hit.boxIndex < static_cast<int>(map.boxes.size())) {
                const MapBox& hb = map.boxes[hit.boxIndex];
                if (hb.mat == SurfaceMat::Glass) {
                    state.events.push_back(imp);
                    setActiveMapBoxBroken(static_cast<size_t>(hit.boxIndex), true);
                    dmgMul *= 0.94f;
                    curVel *= 0.92f;
                    segOrig = hit.point + segDir * 0.04f;
                    continue;
                }
                if (hb.mat == SurfaceMat::DevLight) {
                    setActiveMapBoxBroken(static_cast<size_t>(hit.boxIndex), true);
                    state.events.push_back({SimEventKind::LightBreak, p.id, hit.boxIndex, wid, hit.point});
                    for (size_t li = 0; li < map.lights.size() && li < state.brokenLights.size(); ++li)
                        if (!state.brokenLights[li] && length(map.lights[li].pos - hit.point) < 2.2f) state.brokenLights[li] = 1;
                }
                if (static_cast<size_t>(hit.boxIndex) < state.boxHealth.size() && state.boxHealth[hit.boxIndex] > 0.0f) {
                    state.boxHealth[hit.boxIndex] -= spec.damage * dmgMul;
                    if (state.boxHealth[hit.boxIndex] <= 0.0f) {
                        state.boxHealth[hit.boxIndex] = 0.0f;
                        setActiveMapBoxBroken(static_cast<size_t>(hit.boxIndex), true);
                        Vec3 bc{(hb.minX + hb.maxX) * 0.5f, (hb.minY + hb.maxY) * 0.5f, (hb.minZ + hb.maxZ) * 0.5f};
                        state.events.push_back({SimEventKind::CrateBreak, p.id, hit.boxIndex, wid, bc, segDir});
                    }
                }
                if (hb.prop > 0 && hb.prop <= map.props.size() && map.props[hb.prop - 1].type == PropType::Drum) {
                    knockDrum(state, map, static_cast<int>(hb.prop - 1), segDir, clampf(imp.scalar * 0.95f, 0.45f, 2.2f));
                }
            }
            if (doorHit >= 0 && doorHit < static_cast<int>(state.doors.size())) {
                state.events.push_back(imp);
                // Shooting a closed door nudges it proportional to bullet momentum; rifles punch straight through thin wood leaves.
                DoorState& ds = state.doors[doorHit];
                ds.open = std::min(1.0f, ds.open + clampf(0.08f * imp.scalar, 0.06f, 0.22f));
                SurfacePhys dsp = surfacePhys(hit.mat);
                float doorCost = 0.09f * dsp.penResistance;
                if (penLeft * keRatio > doorCost) {
                    dmgMul *= dsp.dmgRetention;
                    penLeft -= doorCost;
                    curVel *= 0.78f;
                    segOrig = hit.point + segDir * 0.10f;
                    continue;
                }
                break;
            }
            // World geometry hit: test kinetic-energy material penetration first, then shallow-angle grazing ricochet.
            SurfacePhys sp = surfacePhys(hit.mat);
            bool penetrated = false;
            float effPen = penLeft * (0.45f + 0.55f * keRatio);
            float maxThick = std::min(0.85f, effPen / std::max(0.5f, sp.penResistance));
            if (maxThick >= 0.08f && hit.point.y > 0.02f) {
                const float step = 0.08f;
                for (float th = step; th <= maxThick; th += step) {
                    Vec3 probe = hit.point + segDir * th;
                    if (!pointInSolidWorld(map, probe)) {
                        float cost = th * sp.penResistance;
                        if (cost < effPen) {
                            state.events.push_back(imp);
                            // Emit exit-face impact decal/dust and continue weakened round!
                            SimEvent exitImp{SimEventKind::BulletImpact};
                            exitImp.pos = probe - segDir * (step * 0.4f);
                            exitImp.endPos = segDir;
                            exitImp.flag = false;
                            exitImp.mat = static_cast<uint8_t>(hit.mat);
                            exitImp.dir = segDir;
                            exitImp.weapon = wid;
                            exitImp.sourceId = p.id;
                            state.events.push_back(exitImp);
                            dmgMul *= sp.dmgRetention * clampf(1.0f - 0.55f * (cost / effPen), 0.25f, 1.0f);
                            penLeft -= cost;
                            curVel *= clampf(1.0f - 0.35f * (cost / effPen), 0.45f, 0.90f);
                            segOrig = probe + segDir * 0.02f;
                            distLeft -= th;
                            totalDist += th;
                            penetrated = true;
                        }
                        break;
                    }
                }
            }
            if (penetrated) continue;

            // Grazing ricochet off hard surfaces (metal, concrete, tile, brick): sparks, deflected tracer & metallic zing!
            float cosIn = -dot(segDir, hit.normal);
            if (!ricocheted && sp.ricochetCos > 0.0f && cosIn > 0.02f && cosIn < sp.ricochetCos && dmgMul > 0.25f) {
                ricocheted = true;
                Vec3 refl = normalize(segDir - hit.normal * (2.0f * dot(segDir, hit.normal)));
                imp.flag2 = true; // marks grazing ricochet for sparks, tracer & zing audio
                imp.dir = refl;   // deflected exit vector for ricochet VFX
                state.events.push_back(imp);
                segOrig = hit.point + hit.normal * 0.02f;
                segDir = refl;
                dmgMul *= 0.32f;
                penLeft *= 0.35f;
                curVel *= 0.58f;
                distLeft = std::min(distLeft, 35.0f);
                continue;
            }
            state.events.push_back(imp);
            break;
        }

        if (pellet == 0) {
            // Volumetric smoke interaction: bullets carve brief, refillable sight tunnels through smoke clouds.
            if (!state.smokes.empty()) {
                const float carvePower = (spec.category == WeaponCategory::Sniper) ? 0.95f
                                       : (spec.category == WeaponCategory::Rifle)  ? 0.72f
                                       : (spec.category == WeaponCategory::Shotgun) ? 0.85f
                                                                                   : 0.52f;
                carveSmokeRay(state.smokes, eye, firstEnd, carvePower);
            }

            SimEvent sev{SimEventKind::Shot};
            sev.sourceId = p.id;
            sev.weapon = wid;
            sev.pos = eye;
            sev.endPos = firstEnd;
            sev.flag = spec.silenced;
            state.events.push_back(sev);

            // Near-miss suppression: enemy rounds snapping past a player's head build suppression stress & micro-flinch.
            if (spec.category != WeaponCategory::Shotgun) {
                const Vec3 ab = firstEnd - eye;
                const float abLen2 = dot(ab, ab);
                if (abLen2 > 9.0f) {
                    const float supPower = spec.category == WeaponCategory::Sniper ? 0.68f
                                         : spec.category == WeaponCategory::Rifle  ? 0.48f
                                         : spec.silenced                           ? 0.22f
                                                                                   : 0.34f;
                    for (auto& other : state.players) {
                        if (!other.alive || other.id == p.id || other.team == p.team || other.dog) continue;
                        const Vec3 oEye = playerEyePos(other);
                        const float tt = clampf(dot(oEye - eye, ab) / abLen2, 0.0f, 1.0f);
                        if (tt < 0.04f || tt > 0.995f) continue;
                        const Vec3 closest = eye + ab * tt;
                        const float d = length(oEye - closest);
                        if (d > 0.16f && d < 2.4f) {
                            const float prox = 1.0f - d / 2.4f;
                            const float add = supPower * (0.35f + 0.65f * prox * prox);
                            other.suppression = std::min(1.0f, other.suppression + add);
                            if (other.human) other.aimPunchPitch += 0.0045f * add;
                        }
                    }
                }
            }
        }
    }

    if (boltAction(spec)) {
        // Remember active scope zoom so the view automatically returns to the scope after cycling the bolt.
        p.reScopeLevel = p.scopeLevel;
        p.scopeLevel = 0; // a bolt-action unscopes while working the bolt (the semi-auto SCAR-20 stays scoped)
    }
}

static void startReload(Player& p) {
    WeaponId wid = p.activeWeapon();
    const WeaponSpec& spec = getWeaponSpec(wid);
    int* mag = activeMagPtr(p);
    int* res = activeReservePtr(p);
    if (!mag || !res || spec.magSize <= 0 || p.reloadLeft > 0.0f) return;
    int maxLoad = (!spec.shellReload && spec.magSize > 1 && *mag > 0) ? (spec.magSize + 1) : spec.magSize;
    if (*mag >= maxLoad || *res <= 0) return;
    p.dryReload = (*mag == 0);
    // Tactical reload (round still chambered): skips cycling the bolt/slide, ~22% quicker.
    p.reloadLeft = (!p.dryReload && !spec.shellReload) ? (spec.reloadTime * 0.78f) : spec.reloadTime;
    p.scopeLevel = 0;
    p.reScopeLevel = 0;
}

static void finishReload(Player& p) {
    WeaponId wid = p.activeWeapon();
    const WeaponSpec& spec = getWeaponSpec(wid);
    int* mag = activeMagPtr(p);
    int* res = activeReservePtr(p);
    if (!mag || !res || spec.magSize <= 0) {
        p.reloadLeft = 0.0f;
        p.dryReload = false;
        return;
    }
    if (spec.shellReload) {
        if (*mag < spec.magSize && *res > 0) {
            *mag += 1;
            *res -= 1;
            if (*mag < spec.magSize && *res > 0) {
                p.reloadLeft = spec.reloadTime;
                return;
            }
        }
        p.reloadLeft = 0.0f;
        p.dryReload = false;
    } else {
        // Chambered round (+1): reloading with a live round in the chamber keeps it chambered on top of the full mag.
        int targetMag = (!p.dryReload && spec.magSize > 1 && *mag > 0) ? (spec.magSize + 1) : spec.magSize;
        int need = std::max(0, targetMag - *mag);
        int take = std::min(need, *res);
        *mag += take;
        *res -= take;
        p.reloadLeft = 0.0f;
        p.dryReload = false;
    }
}

static void addExplosionShake(GameState& state, const Vec3& origin, float maxShake, float radius) {
    const Player* viewer = humanPlayer(state);
    if (!viewer) {
        state.screenShake = std::max(state.screenShake, maxShake);
        return;
    }
    float dist = length(playerEyePos(*viewer) - origin);
    if (dist >= radius) return;
    float t = 1.0f - dist / std::max(1.0f, radius);
    state.screenShake = std::max(state.screenShake, maxShake * t * t);
}

static void applyBlastImpulse(const GameMap& map, GameState& state, const Vec3& origin, float radius, float strength) {
    for (auto& p : state.players) {
        if (!p.alive) continue;
        Vec3 diff = playerChestPos(p) - origin;
        float dist = length(diff);
        if (dist > radius || dist < 0.05f) continue;
        bool blocked = wallBetween(map, origin + Vec3{0, 0.2f, 0}, playerChestPos(p));
        float atten = clampf(1.0f - dist / radius, 0.0f, 1.0f) * (blocked ? 0.25f : 1.0f);
        Vec3 dir = diff / dist;
        p.vel.x += dir.x * strength * atten;
        p.vel.z += dir.z * strength * atten;
        if (atten > 0.2f) {
            p.vel.y = std::max(p.vel.y, (0.35f + std::max(0.0f, dir.y)) * strength * atten * 0.55f);
            p.grounded = false;
        }
    }
    for (auto& d : state.drops) {
        Vec3 diff = d.pos - origin;
        float dist = length(diff);
        if (dist > radius || dist < 0.05f) continue;
        float atten = clampf(1.0f - dist / radius, 0.0f, 1.0f);
        Vec3 dir = diff / dist;
        d.vel += Vec3{dir.x, std::max(0.35f, dir.y), dir.z} * (strength * atten * 1.15f);
    }
    blastDynamicWorld(state, map, origin, radius, strength);
}

static void detonateGrenade(GameState& state, const ActiveGrenade& g) {
    const GameMap& map = getGameMap();
    Player* owner = findPlayer(state, g.ownerId);

    if (g.type == WeaponId::HeGrenade) {
        SimEvent ev{SimEventKind::HeExplode};
        ev.pos = g.pos;
        state.events.push_back(ev);
        addExplosionShake(state, g.pos, 0.35f, 24.0f);
        applyBlastImpulse(map, state, g.pos, 7.5f, 5.2f);
        // HE blast temporarily disperses nearby volumetric smoke clouds, opening brief sightlines.
        disperseSmokeBlast(state.smokes, g.pos, 4.4f);
        for (auto& victim : state.players) {
            if (!victim.alive) continue;
            Vec3 chest = playerChestPos(victim);
            float dist = length(chest - g.pos);
            if (dist > 7.5f) continue;
            bool blocked = wallBetween(map, g.pos + Vec3{0, 0.2f, 0}, chest);
            float scale = clampf(1.0f - dist / 7.5f, 0.0f, 1.0f);
            float dmg = 98.0f * scale * (blocked ? 0.35f : 1.0f);
            if (dmg >= 2.0f) {
                applyPlayerDamage(state, owner, victim, dmg, WeaponId::HeGrenade, false, false);
            }
        }
        if (state.mode == GameMode::Strike) strikeGrenadeBlast(state, g);
    } else if (g.type == WeaponId::Flashbang) {
        SimEvent ev{SimEventKind::FlashExplode};
        ev.pos = g.pos;
        state.events.push_back(ev);
        for (auto& p : state.players) {
            if (!p.alive) continue;
            Vec3 eye = playerEyePos(p);
            Vec3 toFlash = g.pos - eye;
            float dist = length(toFlash);
            if (dist > 28.0f || dist < 0.05f) continue;
            if (wallBetween(map, eye, g.pos)) continue;
            Vec3 look = anglesToDir(p.yaw, p.pitch);
            float d = dot(look, toFlash / dist);
            float distFactor = clampf(1.0f - dist / 28.0f, 0.15f, 1.0f);
            float dur = (d > 0.35f) ? (3.2f * distFactor) : (d > -0.2f ? 1.6f * distFactor : 0.65f * distFactor);
            if (dur > p.blindTimer) {
                p.blindTimer = dur;
                p.blindDuration = std::max(dur, 0.5f);
            }
        }
    } else if (g.type == WeaponId::SmokeGrenade) {
        // Extinguish any overlapping fire zones!
        for (auto& f : state.fires) {
            if (distXZ(f.center, g.pos) <= f.radius + 3.8f) {
                f.ttl = 0.0f;
            }
        }
        SmokeCloud cloud;
        cloud.center = g.pos + Vec3{0, 0.55f, 0};
        cloud.radius = 3.8f;
        cloud.ttl = 10.0f;
        cloud.maxTtl = 10.0f;
        buildSmokeVolume(map, cloud);
        state.smokes.push_back(std::move(cloud));
        SimEvent ev{SimEventKind::SmokePop};
        ev.pos = g.pos;
        state.events.push_back(ev);
    } else if (g.type == WeaponId::Molotov || g.type == WeaponId::Incendiary) {
        // Check if inside existing smoke
        bool extinguished = false;
        for (const auto& s : state.smokes) {
            if (s.ttl > 0.0f && distXZ(s.center, g.pos) <= s.radius) {
                extinguished = true;
                break;
            }
        }
        if (!extinguished) {
            state.fires.push_back({g.pos, 3.4f, 7.0f, g.ownerId, g.ownerTeam, 0.0f});
            SimEvent ev{SimEventKind::MolotovBurst};
            ev.pos = g.pos;
            state.events.push_back(ev);
        }
    }
}

static void updateGrenadesAndFields(GameState& state, float dt) {
    const GameMap& map = getGameMap();
    for (int i = static_cast<int>(state.grenades.size()) - 1; i >= 0; --i) {
        ActiveGrenade& g = state.grenades[i];
        g.life += dt;
        g.fuse -= dt;

        // Substep fast throws so grenades never tunnel through thin interior walls or ceilings.
        float stepDist = length(g.vel) * dt;
        int sub = std::clamp(static_cast<int>(std::ceil(stepDist / 0.12f)), 1, 6);
        float sdt = dt / static_cast<float>(sub);
        bool exploded = false;
        for (int s = 0; s < sub && !exploded; ++s) {
            Vec3 next = g.pos + g.vel * sdt;
            g.vel.y -= MatchConfig::kGravity * 0.85f * sdt;

            // Ceiling bounce
            if (g.vel.y > 0.0f) {
                float ceilY = sampleCeilingY(map, next.x, next.z, 0.12f, g.pos.y + 0.12f);
                if (next.y + 0.12f > ceilY) {
                    next.y = ceilY - 0.12f;
                    if (g.vel.y > 1.5f) state.events.push_back({SimEventKind::GrenadeBounce, g.ownerId, -1, g.type, next});
                    g.vel.y = -g.vel.y * 0.45f;
                    g.vel.x *= 0.78f;
                    g.vel.z *= 0.78f;
                }
            }

            // Floor / 2nd-floor / crate / ramp support
            float floorY = sampleSupportY(map, next.x, next.z, 0.12f, g.pos.y);
            if (next.y <= floorY + 0.12f) {
                next.y = floorY + 0.12f;
                if (g.type == WeaponId::Molotov || g.type == WeaponId::Incendiary) {
                    g.pos = next;
                    detonateGrenade(state, g);
                    state.grenades.erase(state.grenades.begin() + i);
                    exploded = true;
                    break;
                }
                // Check if resting on a ramp for true slope reflection and surface physics.
                Vec3 n{0.0f, 1.0f, 0.0f};
                SurfaceMat mat = map.ground;
                for (const MapRamp& r : map.ramps) {
                    if (next.x >= r.minX - 0.12f && next.x <= r.maxX + 0.12f && next.z >= r.minZ - 0.12f && next.z <= r.maxZ + 0.12f) {
                        float u = r.alongX ? (next.x - r.minX) / std::max(0.01f, r.maxX - r.minX)
                                           : (next.z - r.minZ) / std::max(0.01f, r.maxZ - r.minZ);
                        float ry = lerpf(r.y0, r.y1, clampf(u, 0.0f, 1.0f));
                        if (std::fabs(ry - floorY) < 0.08f) {
                            n = rampNormal(r);
                            mat = r.mat;
                            break;
                        }
                    }
                }
                for (const MapBox& b : map.boxes) {
                    if (b.kind == BoxKind::Wall) continue;
                    if (next.x >= b.minX - 0.12f && next.x <= b.maxX + 0.12f && next.z >= b.minZ - 0.12f &&
                        next.z <= b.maxZ + 0.12f && std::fabs(b.maxY - floorY) < 0.05f) {
                        mat = b.mat;
                        break;
                    }
                }
                SurfacePhys sp = surfacePhys(mat);
                float vn = dot(g.vel, n);
                if (vn < -1.5f) {
                    Vec3 vt = g.vel - n * vn;
                    g.vel = vt * sp.friction - n * (vn * sp.restitution);
                    state.events.push_back({SimEventKind::GrenadeBounce, g.ownerId, -1, g.type, next});
                } else {
                    if (vn < 0.0f) g.vel -= n * vn;
                    float rollDamp = std::exp(-sdt * (4.0f + (1.0f - sp.friction) * 5.0f));
                    g.vel.x *= rollDamp;
                    g.vel.z *= rollDamp;
                }
            }

            Vec2 res = resolvePlayerXZ(map, next.x, next.z, next.y - 0.12f, 0.25f, 0.14f);
            bool hitWall = false;
            float wallImpact = 0.0f;
            if (std::fabs(res.x - next.x) > 0.002f) {
                wallImpact = std::max(wallImpact, std::fabs(g.vel.x));
                g.vel.x = -g.vel.x * 0.55f;
                next.x = res.x;
                hitWall = true;
            }
            if (std::fabs(res.z - next.z) > 0.002f) {
                wallImpact = std::max(wallImpact, std::fabs(g.vel.z));
                g.vel.z = -g.vel.z * 0.55f;
                next.z = res.z;
                hitWall = true;
            }
            if (hitWall && wallImpact > 1.5f) {
                state.events.push_back({SimEventKind::GrenadeBounce, g.ownerId, -1, g.type, next});
            }
            g.pos = next;
            if (state.mode == GameMode::Strike) strikeGrenadeBounce(state, g);
        }
        if (exploded) continue;

        // Smoke pops faster if near fire
        if (g.type == WeaponId::SmokeGrenade && g.life > 0.35f) {
            for (const auto& f : state.fires) {
                if (f.ttl > 0.0f && distXZ(f.center, g.pos) <= f.radius + 1.5f) {
                    g.fuse = 0.0f;
                    break;
                }
            }
        }

        if (g.fuse <= 0.0f) {
            detonateGrenade(state, g);
            state.grenades.erase(state.grenades.begin() + i);
        }
    }

    for (int i = static_cast<int>(state.smokes.size()) - 1; i >= 0; --i) {
        SmokeCloud& sm = state.smokes[i];
        sm.ttl -= dt;
        if (sm.ttl <= 0.0f) {
            state.smokes.erase(state.smokes.begin() + i);
            continue;
        }
        // Refill bullet/HE carved holes back toward full volumetric density (except during final dissipation).
        if (sm.ttl > 1.8f) {
            for (SmokeVoxel& v : sm.voxels) {
                if (v.density < v.maxDensity) {
                    v.density = std::min(v.maxDensity, v.density + dt * 0.48f);
                }
            }
        }
    }

    for (int i = static_cast<int>(state.fires.size()) - 1; i >= 0; --i) {
        FireZone& f = state.fires[i];
        f.ttl -= dt;
        if (f.ttl <= 0.0f) {
            state.fires.erase(state.fires.begin() + i);
            continue;
        }
        f.tickAccum += dt;
        if (f.tickAccum >= 0.25f) {
            f.tickAccum -= 0.25f;
            Player* owner = findPlayer(state, f.ownerId);
            for (auto& victim : state.players) {
                if (!victim.alive) continue;
                if (distXZ(victim.pos, f.center) <= f.radius && std::fabs(victim.pos.y - f.center.y) <= 1.5f) {
                    applyPlayerDamage(state, owner, victim, 10.0f, WeaponId::Molotov, false, false);
                }
            }
        }
    }
}

static void updateDroppedItems(GameState& state, float dt) {
    const GameMap& map = getGameMap();
    for (auto& d : state.drops) {
        d.pickupCooldown = std::max(0.0f, d.pickupCooldown - dt);
        float prevY = d.pos.y;
        d.pos += d.vel * dt;
        d.vel.y -= MatchConfig::kGravity * dt;
        float fy = sampleSupportY(map, d.pos.x, d.pos.z, 0.20f, prevY);
        if (d.pos.y <= fy + 0.14f) {
            d.pos.y = fy + 0.14f;
            if (d.vel.y < -2.2f) {
                d.vel.y = -d.vel.y * 0.22f;
                d.vel.x *= 0.65f;
                d.vel.z *= 0.65f;
            } else {
                d.vel.y = 0.0f;
                d.vel.x *= std::exp(-dt * 8.0f);
                d.vel.z *= std::exp(-dt * 8.0f);
            }
        }
        Vec2 res = resolvePlayerXZ(map, d.pos.x, d.pos.z, d.pos.y, 0.3f, 0.22f);
        if (std::fabs(res.x - d.pos.x) > 0.002f) d.vel.x = -d.vel.x * 0.3f;
        if (std::fabs(res.z - d.pos.z) > 0.002f) d.vel.z = -d.vel.z * 0.3f;
        d.pos.x = res.x;
        d.pos.z = res.z;
    }

    // Auto-pickup drops
    for (int i = static_cast<int>(state.drops.size()) - 1; i >= 0; --i) {
        const DroppedItem& d = state.drops[i];
        if (d.pickupCooldown > 0.0f) continue;

        Player* picker = nullptr;
        for (auto& p : state.players) {
            if (!p.alive) continue;
            if (distXZ(p.pos, d.pos) > MatchConfig::kPickupRadius || std::fabs(p.pos.y - d.pos.y) > 1.3f) continue;
            if (d.isDefuseKit) {
                if (p.team == Team::CT && !p.defuseKit) { picker = &p; break; }
            } else {
                const WeaponSpec& spec = getWeaponSpec(d.weapon);
                if (spec.slot == WeaponSlot::Primary && p.primary == WeaponId::None) { picker = &p; break; }
                if (spec.slot == WeaponSlot::Secondary && p.secondary == WeaponId::None) { picker = &p; break; }
            }
        }

        if (picker) {
            if (d.isDefuseKit) {
                picker->defuseKit = true;
            } else {
                giveWeaponToPlayer(*picker, d.weapon, d.mag, d.reserve);
            }
            state.drops.erase(state.drops.begin() + i);
        }
    }

    // Auto-scavenge ammo and grenades when walking or running over a killed player's body.
    for (int i = static_cast<int>(state.corpseLoot.size()) - 1; i >= 0; --i) {
        CorpseLoot& loot = state.corpseLoot[i];
        loot.ttl -= dt;
        if (loot.ttl <= 0.0f) {
            state.corpseLoot.erase(state.corpseLoot.begin() + i);
            continue;
        }
        auto tryScavenge = [&](Player& p) {
            if (!p.alive || p.dog) return;
            if (distXZ(p.pos, loot.pos) > 1.55f || std::fabs(p.pos.y - loot.pos.y) > 1.4f) return;
            int ammoGot = 0;
            std::vector<WeaponId> nadesGot;
            if (p.primary != WeaponId::None && loot.primaryAmmo > 0) {
                const WeaponSpec& sp = getWeaponSpec(p.primary);
                const int need = std::max(0, sp.reserveMax - p.primaryReserve);
                const int take = std::min(need, loot.primaryAmmo);
                if (take > 0) {
                    p.primaryReserve += take;
                    if (p.arsenal) p.stashReserve[wIdx(p.primary)] = p.primaryReserve;
                    loot.primaryAmmo -= take;
                    ammoGot += take;
                }
            }
            if (p.secondary != WeaponId::None && loot.secondaryAmmo > 0) {
                const WeaponSpec& sp = getWeaponSpec(p.secondary);
                const int need = std::max(0, sp.reserveMax - p.secondaryReserve);
                const int take = std::min(need, loot.secondaryAmmo);
                if (take > 0) {
                    p.secondaryReserve += take;
                    if (p.arsenal) p.stashReserve[wIdx(p.secondary)] = p.secondaryReserve;
                    loot.secondaryAmmo -= take;
                    ammoGot += take;
                }
            }
            auto isFireNade = [](WeaponId w) { return w == WeaponId::Molotov || w == WeaponId::Incendiary; };
            for (int gi = static_cast<int>(loot.grenades.size()) - 1; gi >= 0; --gi) {
                if (p.grenades.size() >= 4) break;
                const WeaponId gw = loot.grenades[gi];
                bool canCarry = false;
                if (gw == WeaponId::Flashbang) {
                    int cnt = 0;
                    for (WeaponId owned : p.grenades)
                        if (owned == WeaponId::Flashbang) ++cnt;
                    canCarry = cnt < 2;
                } else if (isFireNade(gw)) {
                    bool hasFire = false;
                    for (WeaponId owned : p.grenades)
                        if (isFireNade(owned)) hasFire = true;
                    canCarry = !hasFire;
                } else {
                    canCarry = std::find(p.grenades.begin(), p.grenades.end(), gw) == p.grenades.end();
                }
                if (canCarry) {
                    p.grenades.push_back(gw);
                    nadesGot.push_back(gw);
                    loot.grenades.erase(loot.grenades.begin() + gi);
                }
            }
            if (ammoGot > 0 || !nadesGot.empty()) {
                std::string summary;
                if (ammoGot > 0) summary += "+" + std::to_string(ammoGot) + " AMMO";
                for (WeaponId gw : nadesGot) {
                    if (!summary.empty()) summary += "  ";
                    summary += std::string("+") + getWeaponSpec(gw).shortName;
                }
                SimEvent ev{SimEventKind::LootPickup, p.id};
                ev.pos = loot.pos;
                ev.text = std::move(summary);
                state.events.push_back(std::move(ev));
            }
        };
        // Give human players priority if overlapping a body with AI teammates.
        for (auto& p : state.players)
            if (p.human) tryScavenge(p);
        for (auto& p : state.players)
            if (!p.human) tryScavenge(p);
        if (loot.primaryAmmo <= 0 && loot.secondaryAmmo <= 0 && loot.grenades.empty()) {
            state.corpseLoot.erase(state.corpseLoot.begin() + i);
        }
    }

    // Bomb pickup
    if (state.bomb.dropCooldown > 0.0f) {
        state.bomb.dropCooldown = std::max(0.0f, state.bomb.dropCooldown - dt);
        if (state.bomb.dropCooldown <= 0.0f) state.bomb.dropperId = -1;
    }
    if (state.bomb.state == BombState::Dropped && state.phase == Phase::Live) {
        for (auto& p : state.players) {
            if (!p.alive || p.team != Team::T) continue;
            if (state.bomb.dropCooldown > 0.0f && p.id == state.bomb.dropperId) continue;
            if (distXZ(p.pos, state.bomb.pos) <= MatchConfig::kPickupRadius && std::fabs(p.pos.y - state.bomb.pos.y) <= 1.3f) {
                p.hasC4 = true;
                state.bomb.state = BombState::Carried;
                state.bomb.carrierId = p.id;
                state.bomb.dropCooldown = 0.0f;
                state.bomb.dropperId = -1;
                state.events.push_back({SimEventKind::BombPickup, p.id});
                break;
            }
        }
    }
}

static void updatePlantAndDefuse(GameState& state, const std::vector<PlayerInput>& intents, float dt) {
    const GameMap& map = getGameMap();
    BombInfo& bomb = state.bomb;

    // Planting
    if (bomb.state == BombState::Carried) {
        Player* carrier = findPlayer(state, bomb.carrierId);
        if (carrier && carrier->alive) {
            const PlayerInput* inp = nullptr;
            for (size_t i = 0; i < state.players.size(); ++i) {
                if (state.players[i].id == carrier->id) { inp = &intents[i]; break; }
            }
            char siteLbl = 'A';
            bool wantPlant = inp && (inp->use || (carrier->activeSlot == WeaponSlot::Bomb && inp->fire));
            if (wantPlant && carrier->speed < 1.5f && isPlayerInBombSite(map, *carrier, siteLbl)) {
                if (bomb.plantProgress == 0.0f) {
                    state.events.push_back({SimEventKind::BombPlantStart, carrier->id});
                }
                bomb.plantProgress += dt;
                bomb.siteLabel = siteLbl;
                if (bomb.plantProgress >= MatchConfig::kPlantTime) {
                    bomb.state = BombState::Planted;
                    bomb.carrierId = -1;
                    carrier->hasC4 = false;
                    if (carrier->activeSlot == WeaponSlot::Bomb) {
                        carrier->activeSlot = (carrier->primary != WeaponId::None) ? WeaponSlot::Primary : WeaponSlot::Secondary;
                    }
                    bomb.pos = carrier->pos;
                    bomb.fuse = MatchConfig::kFuseTime;
                    bomb.plantProgress = 0.0f;
                    bomb.defuseProgress = 0.0f;
                    bomb.defuserId = -1;
                    state.bombPlantedThisRound = true;
                    carrier->money = std::min(MatchConfig::kMaxMoney, carrier->money + MatchConfig::kPlantPlayerBonus);
                    carrier->score += 2;
                    state.banner = std::string("Bomb Planted at Site ") + siteLbl;
                    state.bannerTtl = 3.0f;
                    state.events.push_back({SimEventKind::BombPlanted, carrier->id, -1, WeaponId::C4, bomb.pos});
                }
            } else {
                bomb.plantProgress = 0.0f;
            }
        }
    }

    // Defusing
    if (bomb.state == BombState::Planted) {
        Player* chosen = nullptr;
        for (size_t i = 0; i < state.players.size(); ++i) {
            Player& p = state.players[i];
            if (!p.alive || p.team != Team::CT || !intents[i].use) continue;
            if (p.speed > 1.5f) continue;
            if (length(p.pos - bomb.pos) > MatchConfig::kUseRadius) continue;
            if (p.human || !chosen) {
                chosen = &p;
                if (p.human) break;
            }
        }
        if (!chosen) {
            bomb.defuseProgress = 0.0f;
            bomb.defuserId = -1;
        } else {
            if (bomb.defuserId != chosen->id) {
                bomb.defuserId = chosen->id;
                bomb.defuseProgress = 0.0f;
                state.events.push_back({SimEventKind::BombDefuseStart, chosen->id});
            }
            bomb.defuseProgress += dt;
            float needed = chosen->defuseKit ? MatchConfig::kDefuseKitTime : MatchConfig::kDefuseTime;
            if (bomb.defuseProgress >= needed) {
                chosen->money = std::min(MatchConfig::kMaxMoney, chosen->money + MatchConfig::kDefusePlayerBonus);
                chosen->score += 3;
                state.events.push_back({SimEventKind::BombDefused, chosen->id});
                endRound(state, Team::CT, RoundEndReason::BombDefused);
            }
        }
    }
}

static bool isBotControlled(const GameState& state, const Player& p) { return !p.human || state.autopilotHuman; }

static void separatePlayers(GameState& state) {
    const GameMap& map = getGameMap();
    const float minDist = MatchConfig::kPlayerRadius * 2.0f;
    for (size_t i = 0; i < state.players.size(); ++i) {
        Player& a = state.players[i];
        if (!a.alive) continue;
        for (size_t j = i + 1; j < state.players.size(); ++j) {
            Player& b = state.players[j];
            if (!b.alive || std::fabs(a.pos.y - b.pos.y) > 1.2f) continue;
            float dx = b.pos.x - a.pos.x;
            float dz = b.pos.z - a.pos.z;
            float d = std::hypot(dx, dz);
            if (d >= minDist) continue;
            if (d < 1e-4f) {
                dx = (a.id < b.id) ? 1.0f : -1.0f;
                dz = 0.0f;
                d = 1.0f;
            }
            float push = (minDist - d) * 0.5f;
            float nx = dx / d, nz = dz / d;
            a.pos.x -= nx * push;
            a.pos.z -= nz * push;
            b.pos.x += nx * push;
            b.pos.z += nz * push;
            for (Player* p : {&a, &b}) {
                float h = playerHullHeight(*p);
                Vec2 r = resolvePlayerXZ(map, p->pos.x, p->pos.z, p->pos.y, h, MatchConfig::kPlayerRadius);
                p->pos.x = r.x;
                p->pos.z = r.z;
            }
        }
    }
}

static void perceivePlayers(GameState& state) {
    const GameMap& map = getGameMap();
    for (auto& p : state.players) {
        if (isBotControlled(state, p)) {
            p.bot.targetId = -1;
            p.bot.targetDist = 1e9f;
        }
    }

    const int sk = std::clamp(state.botSkill, 0, 3);
    static constexpr float kFovCos[4] = {0.52f, 0.45f, 0.34f, 0.24f};
    static constexpr float kHearDist[4] = {10.0f, 13.0f, 17.5f, 22.0f};
    for (auto& viewer : state.players) {
        if (!viewer.alive) continue;
        Vec3 eye = playerEyePos(viewer);
        Vec3 fwd = anglesToDir(viewer.yaw, viewer.pitch);

        for (auto& other : state.players) {
            if (!other.alive || other.team == viewer.team) continue;
            Vec3 chest = playerChestPos(other);
            Vec3 d = chest - eye;
            float dist = length(d);
            if (dist > 60.0f || dist < 0.05f) continue;
            float cosAng = dot(d / dist, fwd);
            if (cosAng < (isBotControlled(state, viewer) ? kFovCos[sk] : 0.45f)) continue;
            if (wallBetween(map, eye, chest)) continue;
            if (sightBlockedBySmoke(eye, chest, state.smokes)) continue;

            other.spottedTimer = 1.25f;
            if (isBotControlled(state, viewer) && viewer.blindTimer <= 0.25f && dist < viewer.bot.targetDist) {
                viewer.bot.targetId = other.id;
                viewer.bot.targetDist = dist;
            }
        }
    }

    // Acoustic awareness: nearby bots hear sprinting enemies (even around corners / behind cover).
    for (const SimEvent& ev : state.events) {
        if (ev.kind != SimEventKind::Footstep || !ev.flag) continue;
        const Player* runner = findPlayer(state, ev.sourceId);
        if (!runner || !runner->alive) continue;
        for (auto& listener : state.players) {
            if (!listener.alive || listener.team == runner->team || !isBotControlled(state, listener)) continue;
            float d = length(ev.pos - listener.pos);
            if (d < kHearDist[sk] && std::fabs(ev.pos.y - listener.pos.y) < 3.5f) {
                if (listener.bot.threatTimer < 1.2f) {
                    listener.bot.threatId = runner->id;
                    listener.bot.threatPos = ev.pos;
                    listener.bot.threatTimer = 1.6f;
                }
            }
        }
    }
}

static PlayerInput computeBotInput(GameState& state, Player& p, float dt) {
    const GameMap& map = getGameMap();
    PlayerInput inp;
    inp.yaw = p.yaw;
    inp.pitch = p.pitch;

    BotBrain& bot = p.bot;
    bot.nadeCooldown = std::max(0.0f, bot.nadeCooldown - dt);
    Player* target = (bot.targetId > 0) ? findPlayer(state, bot.targetId) : nullptr;
    bool visible = (target && target->alive && target->team != p.team && p.blindTimer <= 0.25f);
    if (visible && bot.seeTime <= 0.0f) {
        // Fresh sighting: humans need time to react and settle their crosshair.
        float a = state.rng.nextFloat() * kTwoPi;
        float r = 0.35f + state.rng.nextFloat() * 0.65f;
        bot.aimOffset = {std::cos(a) * r, (state.rng.nextFloat() - 0.3f) * 0.6f, std::sin(a) * r};
        bot.reaction = 0.30f + state.rng.nextFloat() * 0.28f;
        if (state.mode == GameMode::Strike && p.team == Team::CT) bot.reaction *= 0.85f; // a machine's reflexes
        if (state.mode == GameMode::Versus) {
            bot.reaction *= VersusBot::kReaction;
            bot.aimOffset *= VersusBot::kAimError;
        }
        // Holding a pre-aimed angle while stationary gives the defender's advantage.
        Vec3 toT = target->pos - p.pos;
        float angOff = std::fabs(wrapAngle(std::atan2(toT.x, toT.z) - p.yaw));
        if (p.speed < 1.0f && angOff < 0.35f) {
            bot.reaction *= 0.75f;
            bot.aimOffset *= 0.6f;
        }
    }
    bot.seeTime = visible ? (bot.seeTime + dt) : 0.0f;
    bot.aimOffset *= std::exp(-dt * (state.mode == GameMode::Versus ? VersusBot::kAimSettle : 2.2f));

    Vec3 goal = p.pos;
    bool hasGoal = false;
    bool wantPlant = false;
    bool wantDefuse = false;

    // Vectorpoint vs Humanoids: the robots patrol, charge and defend; Vectorpoint goes for the stations, then the flag.
    const bool strikeMode = state.mode == GameMode::Strike;
    const bool versusMode = state.mode == GameMode::Versus;
    StrikeOrder order;
    if (strikeMode) {
        order = strikeBotOrder(state, p, visible, target, dt);
        goal = order.goal;
        hasGoal = true;
    } else if (versusMode) {
        order = versusBotOrder(state, p, visible, target, dt);
        goal = order.goal;
        hasGoal = true;
        wantPlant = order.plant;
        wantDefuse = order.defuse;
        if (order.pushPast > 0.0f && visible && bot.targetDist > order.pushPast) { // not stopping for them: run on
            visible = false;
            bot.seeTime = 0.0f;
        }
    } else {
        if (p.team == Team::T) {
            if (state.bomb.state == BombState::Dropped) {
                goal = state.bomb.pos;
                hasGoal = true;
            } else if (p.hasC4 && state.bomb.state == BombState::Carried) {
                const BombSite& site = map.sites[bot.assignedSite % 2];
                goal = {site.x, site.y, site.z};
                hasGoal = true;
                wantPlant = !visible;
            } else if (state.bomb.state == BombState::Planted) {
                goal = state.bomb.pos;
                hasGoal = true;
            }
        } else {
            if (state.bomb.state == BombState::Planted) {
                if (state.bomb.fuse < 12.0f || !visible || bot.targetDist > 12.0f) {
                    goal = state.bomb.pos;
                    hasGoal = true;
                    wantDefuse = true;
                }
            }
        }

        // Defenders keep their angle instead of chasing until the bomb is down.
        bool ctDefending = p.team == Team::CT && state.bomb.state != BombState::Planted;
        if (!hasGoal && visible && target && !ctDefending) {
            goal = target->pos;
            hasGoal = true;
        } else if (!hasGoal && bot.threatTimer > 0.0f && !ctDefending) {
            goal = bot.threatPos;
            hasGoal = true;
        } else if (!hasGoal) {
            if (p.team == Team::T) {
                const BombSite& site = map.sites[bot.assignedSite % 2];
                if (bot.role == 1 && state.roundElapsed < 30.0f) {
                    if (!map.intel.chokes.empty()) {
                        goal = map.intel.chokes[p.id % map.intel.chokes.size()].pos;
                    } else if (!map.intel.flankWaypoints.empty()) {
                        goal = map.intel.flankWaypoints[p.id % map.intel.flankWaypoints.size()];
                    } else {
                        goal = {map.width * 0.5f, site.y, map.depth * 0.5f};
                    }
                } else {
                    goal = {site.x, site.y, site.z};
                }
            } else {
                // Rotate toward a site where Terrorists have been spotted.
                for (const auto& o : state.players) {
                    if (!o.alive || o.team == p.team || o.spottedTimer <= 0.0f) continue;
                    for (int s = 0; s < 2; ++s) {
                        if (distXZ(o.pos, Vec3{map.sites[s].x, 0.0f, map.sites[s].z}) < 17.0f) {
                            bot.assignedSite = s;
                            bot.role = 0;
                        }
                    }
                }
                // CT defends assigned site or learned mid choke
                const int sIdx = bot.assignedSite % 2;
                if (bot.role == 1 && !map.intel.chokes.empty()) {
                    goal = map.intel.chokes[p.id % map.intel.chokes.size()].pos;
                } else if (!map.intel.holdSite[sIdx].empty()) {
                    goal = map.intel.holdSite[sIdx][p.id % map.intel.holdSite[sIdx].size()].pos;
                } else {
                    const BombSite& site = map.sites[sIdx];
                    goal = {site.x, site.y, site.z};
                }
            }
        }
    }

    const int botSk = std::clamp(state.botSkill, 0, 3);
    static constexpr float kSkWobble[4]  = {1.65f, 1.00f, 0.56f, 0.28f};
    static constexpr float kSkTurn[4]    = {0.72f, 1.00f, 1.38f, 1.80f};
    static constexpr float kSkReact[4]   = {1.55f, 1.00f, 0.62f, 0.36f};
    static constexpr float kSkBurst[4]   = {1.42f, 1.00f, 0.72f, 0.46f};
    static constexpr float kSkHead[4]    = {0.00f, 0.03f, 0.13f, 0.23f};
    static constexpr float kSkCaution[4] = {0.50f, 1.00f, 1.45f, 1.85f};
    static constexpr float kSkAimErr[4]  = {0.14f, 0.10f, 0.075f, 0.055f};

    bot.pathAge += dt;
    float goalMoved = distXZ(goal, bot.goal);
    if (bot.path.empty() || bot.pathAge > 0.55f || goalMoved > 2.2f) {
        const int enemyFlagIdx = (p.team == Team::T) ? 1 : 0;
        const bool carryingFlag = versusMode && state.versus.objective == Objective::Flag &&
                                  state.versus.flags[enemyFlagIdx].carrier == p.id;
        float caution = 0.0f;
        if (p.hasC4 || carryingFlag) caution = 2.0f;
        else if (p.health < 45.0f || (bot.role % 3 == 1)) caution = 1.4f;
        else if (map.intel.samplesLearned > 0) caution = 0.35f;
        caution *= kSkCaution[botSk];
        bot.path = findNavPath(map, p.pos, goal, p.team, caution);
        bot.pathIdx = 0;
        bot.pathAge = 0.0f;
        bot.goal = goal;
    }

    // Next waypoint once this one is close - and the next is in a clear line from here (passing a waypoint early at a
    // doorway's corner would walk the bot into the wall beside the door).
    while (bot.pathIdx + 1 < bot.path.size() && distXZ(bot.path[bot.pathIdx], p.pos) < 0.85f &&
           (distXZ(bot.path[bot.pathIdx], p.pos) < 0.25f ||
            segmentWalkable(map, p.pos.x, p.pos.z, bot.path[bot.pathIdx + 1].x, bot.path[bot.pathIdx + 1].z,
                            MatchConfig::kPlayerRadius * 0.9f))) {
        bot.pathIdx += 1;
    }

    Vec3 wp = (!bot.path.empty()) ? bot.path[std::min(bot.pathIdx, bot.path.size() - 1)] : goal;
    Vec3 aimTarget = {wp.x, wp.y + 1.45f, wp.z};
    bool planted = state.bomb.state == BombState::Planted;
    bool ctHolding = !strikeMode && !versusMode && p.team == Team::CT && !planted && distXZ(goal, p.pos) < 2.2f;
    bool tGuarding = !strikeMode && !versusMode && p.team == Team::T && planted && distXZ(state.bomb.pos, p.pos) < 6.0f;
    if (!visible && order.stationAim) aimTarget = order.stationPoint;
    else if (!visible && order.look) aimTarget = order.lookPoint;
    if (!visible && (ctHolding || tGuarding)) {
        // Holding an angle: watch learned map approaches/sightlines instead of hardcoded spots.
        Vec3 w{map.width * 0.5f, p.pos.y, map.depth * 0.5f};
        if (tGuarding) {
            const int sIdx = state.bomb.siteLabel == 'B' ? 1 : 0;
            if (!map.intel.holdSite[sIdx].empty()) {
                int pick = (p.id + static_cast<int>(state.roundElapsed / 6.0f)) % static_cast<int>(map.intel.holdSite[sIdx].size());
                w = map.intel.holdSite[sIdx][pick].watch;
            } else if (!map.spawnsCT.empty()) {
                w = {map.spawnsCT[0].x, map.spawnsCT[0].y, map.spawnsCT[0].z};
            }
        } else {
            const int sIdx = bot.assignedSite % 2;
            if (bot.role == 1 && !map.intel.chokes.empty()) {
                w = map.intel.chokes[p.id % map.intel.chokes.size()].watch;
            } else if (!map.intel.holdSite[sIdx].empty()) {
                w = map.intel.holdSite[sIdx][p.id % map.intel.holdSite[sIdx].size()].watch;
            } else if (!map.spawnsT.empty()) {
                w = {map.spawnsT[0].x, map.spawnsT[0].y, map.spawnsT[0].z};
            }
        }
        aimTarget = {w.x, w.y + 1.4f, w.z};
    }
    if (visible && target && !wantPlant && !(wantDefuse && state.bomb.fuse >= 11.0f)) {
        aimTarget = playerChestPos(*target);
        aimTarget.y += kSkHead[botSk];
        if (p.activeWeapon() == WeaponId::Sg553 || p.activeWeapon() == WeaponId::Scar20) {
            aimTarget.y += 0.14f; // Aim higher toward head
        }
        float wob = (0.06f + 0.004f * bot.targetDist) * kSkWobble[botSk];
        aimTarget += bot.aimOffset * kSkWobble[botSk] + Vec3{std::sin(state.time * 2.3f + p.id) * wob,
                                          std::sin(state.time * 3.1f + p.id * 2.0f) * wob * 0.7f,
                                          std::cos(state.time * 2.7f + p.id) * wob};
    }

    Vec3 eye = playerEyePos(p);
    Vec3 ad = aimTarget - eye;
    float adHoriz = std::hypot(ad.x, ad.z);
    float desiredYaw = std::atan2(ad.x, ad.z) - p.aimPunchYaw * 0.8f;
    float desiredPitch = clampf(std::atan2(ad.y, std::max(0.2f, adHoriz)) - p.aimPunchPitch * 0.8f, -1.1f, 1.1f);
    float turn = (visible ? 5.2f * kSkTurn[botSk] : 3.4f * (0.85f + 0.15f * botSk)) * dt;
    inp.yaw = approachAngle(p.yaw, desiredYaw, turn);
    inp.pitch = approachAngle(p.pitch, desiredPitch, turn);

    char siteLbl = 'A';
    bool plantingNow = wantPlant && isPlayerInBombSite(map, p, siteLbl);
    bool defusingNow = wantDefuse && state.bomb.state == BombState::Planted && length(p.pos - state.bomb.pos) <= MatchConfig::kUseRadius;

    if (plantingNow || defusingNow) {
        inp.use = true;
        inp.crouch = true;
    } else if (visible && order.moveFiring && distXZ(goal, p.pos) > 0.7f) {
        // On the move while fighting (a robot heading for cover or a flank): walk the path, still aiming at the target.
        const float dx = wp.x - p.pos.x, dz = wp.z - p.pos.z, dl = std::hypot(dx, dz);
        if (dl > 0.05f) {
            inp.forward = (dx * std::sin(inp.yaw) + dz * std::cos(inp.yaw)) / dl;
            inp.strafe = (dx * std::cos(inp.yaw) - dz * std::sin(inp.yaw)) / dl;
        }
    } else if (visible && bot.targetDist < 45.0f) {
        // Active counter-strafe: brake opposite to planar velocity to zero speed crisply before opening fire.
        if (p.speed > 0.9f) {
            const float inv = 1.0f / std::max(0.1f, p.speed);
            const float bx = -p.vel.x * inv, bz = -p.vel.z * inv;
            inp.forward = clampf(bx * std::sin(inp.yaw) + bz * std::cos(inp.yaw), -1.0f, 1.0f);
            inp.strafe = clampf(bx * std::cos(inp.yaw) - bz * std::sin(inp.yaw), -1.0f, 1.0f);
        } else if (getWeaponSpec(p.activeWeapon()).hasScope) {
            inp.crouch = true;
            if (p.scopeLevel == 0) inp.altFire = true;
        } else {
            inp.crouch = (bot.targetDist > 6.0f && bot.seeTime > 0.35f);
        }
    } else {
        float yawErr = std::fabs(wrapAngle(desiredYaw - p.yaw));
        float distGoal = distXZ(goal, p.pos);
        if (distGoal > 1.2f && yawErr < 0.9f && !order.hold) {
            inp.forward = 1.0f;
            // Travelling: sprint until close to the goal; slow down to a walk for the last stretch and when recently hit.
            inp.sprint = !order.noSprint && distGoal > 7.0f && yawErr < 0.45f && (p.health > 35.0f || order.pushPast > 0.0f) &&
                         bot.seeTime <= 0.0f;
        }
    }

    // Self-learning stuck detection: detect snags on any imported map geometry, record them to MapIntel so A*
    // routes around them on future paths, and strafe+jump free.
    const bool wantsMove = (inp.forward > 0.25f || std::fabs(inp.strafe) > 0.25f) && !plantingNow && !defusingNow && !order.hold;
    if (wantsMove) {
        if ((bot.stuckAnchor.x == 0.0f && bot.stuckAnchor.z == 0.0f) || distXZ(p.pos, bot.stuckAnchor) > 0.55f) {
            bot.stuckAnchor = p.pos;
            bot.stuckTimer = 0.0f;
        } else {
            bot.stuckTimer += dt;
            if (bot.stuckTimer > 0.55f && p.speed < 0.45f) inp.jump = true;
            if (bot.stuckTimer > 1.15f) {
                recordMapStuck(p.pos, 1.0f);
                bot.evadeTimer = 0.65f;
                bot.evadeDir = (bot.evadeDir >= 0.0f) ? -1.0f : 1.0f;
                bot.path.clear();
                bot.stuckTimer = 0.0f;
                bot.stuckAnchor = p.pos;
            }
        }
    } else {
        bot.stuckTimer = std::max(0.0f, bot.stuckTimer - dt * 2.0f);
    }
    if (bot.evadeTimer > 0.0f) {
        bot.evadeTimer = std::max(0.0f, bot.evadeTimer - dt);
        inp.strafe = bot.evadeDir;
        inp.forward = 0.35f;
        inp.crouch = false;
        if (bot.evadeTimer > 0.45f) inp.jump = true;
    }

    // Hazard avoidance: steer clear of burning Molotov fire zones and imminent HE grenades.
    {
        Vec3 evade{};
        for (const FireZone& fz : state.fires) {
            if (fz.ttl <= 0.0f || std::fabs(p.pos.y - fz.center.y) > 2.2f) continue;
            Vec3 away{p.pos.x - fz.center.x, 0.0f, p.pos.z - fz.center.z};
            float d = std::hypot(away.x, away.z);
            float safeR = fz.radius + 1.1f;
            if (d < safeR) {
                if (d < 0.05f) away = {1.0f, 0.0f, 0.0f};
                else away = away * (1.0f / d);
                evade += away * (1.5f * (safeR - d) / safeR + 0.5f);
            }
        }
        for (const ActiveGrenade& g : state.grenades) {
            if (g.type != WeaponId::HeGrenade || g.fuse > 1.15f) continue;
            Vec3 away{p.pos.x - g.pos.x, 0.0f, p.pos.z - g.pos.z};
            float d = std::hypot(away.x, away.z);
            if (d < 4.2f) {
                if (d < 0.05f) away = {1.0f, 0.0f, 0.0f};
                else away = away * (1.0f / d);
                evade += away * 1.4f;
            }
        }
        float el = std::hypot(evade.x, evade.z);
        if (el > 0.1f) {
            evade.x /= el;
            evade.z /= el;
            inp.forward = evade.x * std::sin(inp.yaw) + evade.z * std::cos(inp.yaw);
            inp.strafe = evade.x * std::cos(inp.yaw) - evade.z * std::sin(inp.yaw);
            inp.crouch = false;
            inp.sprint = inp.forward > 0.5f;
        }
        // Anti-flash reflex: briefly turn away from an imminent flashbang directly in front of the bot.
        for (const ActiveGrenade& g : state.grenades) {
            if (g.type != WeaponId::Flashbang || g.fuse > 0.45f) continue;
            Vec3 toF = g.pos - eye;
            float d = length(toF);
            if (d < 0.5f || d > 16.0f) continue;
            Vec3 look = anglesToDir(p.yaw, p.pitch);
            if (dot(look, toF / d) > 0.45f && !wallBetween(map, eye, g.pos)) {
                float awayYaw = wrapAngle(std::atan2(toF.x, toF.z) + kPi * 0.72f);
                inp.yaw = approachAngle(p.yaw, awayYaw, 10.5f * dt);
                break;
            }
        }
    }

    // Weapon slot selection
    if (p.primary != WeaponId::None && (p.primaryMag + p.primaryReserve > 0)) {
        if (p.activeSlot != WeaponSlot::Primary) inp.selectSlot = 1;
    } else if (p.secondary != WeaponId::None && (p.secondaryMag + p.secondaryReserve > 0)) {
        if (p.activeSlot != WeaponSlot::Secondary) inp.selectSlot = 2;
    } else if (p.activeSlot != WeaponSlot::Knife) {
        inp.selectSlot = 3;
    }

    // Reload when low/empty
    int* mag = activeMagPtr(p);
    int* res = activeReservePtr(p);
    if (mag && res && *res > 0) {
        if (*mag <= 0 || (!visible && *mag <= 5)) inp.reload = true;
    }

    // Strike: an HE grenade lobbed at a charging station.
    if (!visible && order.throwHe) {
        const bool hasHe = std::find(p.grenades.begin(), p.grenades.end(), WeaponId::HeGrenade) != p.grenades.end();
        if (hasHe) inp.selectSlot = 0; // (not back to the rifle)
        if (hasHe && p.activeWeapon() != WeaponId::HeGrenade) {
            inp.selectGrenade = WeaponId::HeGrenade;
            return inp;
        }
        const float pitchErr = std::fabs(desiredPitch - inp.pitch);
        if (hasHe && std::fabs(wrapAngle(desiredYaw - inp.yaw)) < 0.06f && pitchErr < 0.06f && p.shootCooldown <= 0.0f) {
            inp.fire = true;
            bot.nadeCooldown = 9.0f;
            return inp;
        }
        if (hasHe) return inp;
    }

    // Smart tactical utility usage:
    // 1) Behind cover after taking fire/suppression: deploy smoke to break sightline.
    // 2) Enemy just ducked behind a corner (not visible, fresh threat): lob flashbang/HE/molotov to flush cover.
    // 3) Opening long-range contact (healthy, > 18 m, before committing to a rifle duel): throw HE/flash.
    // Never holster a rifle to pull a grenade in the middle of a close/mid-range visible firefight!
    if (!p.grenades.empty() && bot.nadeCooldown <= 0.0f && !(visible && bot.targetDist < 18.0f)) {
        auto hasNade = [&](WeaponId g) { return std::find(p.grenades.begin(), p.grenades.end(), g) != p.grenades.end(); };
        WeaponId pickNade = WeaponId::None;
        if (!visible && (p.suppression > 0.38f || p.health < 55.0f) && bot.threatTimer > 0.8f && hasNade(WeaponId::SmokeGrenade)) {
            pickNade = WeaponId::SmokeGrenade;
        } else if (!visible && bot.threatTimer > 0.7f && distXZ(p.pos, bot.threatPos) > 8.0f && distXZ(p.pos, bot.threatPos) < 24.0f) {
            if (hasNade(WeaponId::Flashbang)) pickNade = WeaponId::Flashbang;
            else if (hasNade(WeaponId::HeGrenade)) pickNade = WeaponId::HeGrenade;
            else if (hasNade(WeaponId::Molotov)) pickNade = WeaponId::Molotov;
            else if (hasNade(WeaponId::Incendiary)) pickNade = WeaponId::Incendiary;
        } else if (visible && bot.targetDist > 18.0f && bot.targetDist < 32.0f && bot.seeTime < 0.28f && p.health > 65.0f &&
                   !getWeaponSpec(p.primary).hasScope) {
            if (hasNade(WeaponId::HeGrenade)) pickNade = WeaponId::HeGrenade;
            else if (hasNade(WeaponId::Flashbang)) pickNade = WeaponId::Flashbang;
        }
        if (pickNade != WeaponId::None) {
            inp.selectSlot = -1;
            if (p.activeWeapon() != pickNade) {
                inp.selectGrenade = pickNade;
            } else {
                // Hold the pin until weapon switch cooldown completes, then arc cleanly over cover.
                inp.pitch = clampf(desiredPitch + 0.16f, -1.2f, 1.2f);
                if (p.shootCooldown <= 0.0f) {
                    inp.fire = true;
                    bot.nadeCooldown = 14.0f;
                }
            }
            return inp;
        }
    }

    // Tactical corner leaning & cover peek during active firefights: lean out around adjacent cover edges.
    if (visible && target && !p.dog && p.speed < 2.2f) {
        static const std::vector<PlayerHitbox> kNoP;
        const Vec3 eye = playerEyePos(p);
        const Vec3 right{std::cos(inp.yaw), 0.0f, -std::sin(inp.yaw)};
        RayHit hitL = raycastWorld(map, eye, right * -1.0f, 1.05f, kNoP, -1, nullptr, true);
        RayHit hitR = raycastWorld(map, eye, right, 1.05f, kNoP, -1, nullptr, true);
        if (hitL.hit && !hitR.hit) inp.lean = 1.0f;
        else if (hitR.hit && !hitL.hit) inp.lean = -1.0f;
    }

    float aimErr = std::fabs(wrapAngle(desiredYaw - inp.yaw));
    bool readyGun = visible && p.activeWeapon() != WeaponId::Knife && !isGrenadeWeapon(p.activeWeapon()) &&
                    bot.seeTime > bot.reaction * kSkReact[botSk] &&
                    aimErr < (getWeaponSpec(p.activeWeapon()).hasScope ? 0.04f : kSkAimErr[botSk]) &&
                    p.speed < 1.5f;
    bool readyKnife = visible && p.activeWeapon() == WeaponId::Knife && bot.targetDist < 2.0f && aimErr < 0.6f;
    if (!visible && order.stationAim && !order.throwHe && p.activeWeapon() != WeaponId::Knife &&
        !isGrenadeWeapon(p.activeWeapon()) && aimErr < 0.07f && std::fabs(desiredPitch - inp.pitch) < 0.07f && p.speed < 1.5f)
        readyGun = true; // shooting at a charging station

    bot.burstWait = std::max(0.0f, bot.burstWait - dt);
    if ((readyGun || readyKnife) && bot.burstWait <= 0.0f && p.shootCooldown <= 0.0f && p.reloadLeft <= 0.0f && !inp.reload) {
        inp.fire = true;
        const WeaponSpec& spec = getWeaponSpec(p.activeWeapon());
        if (spec.automatic) {
            bot.burstLeft -= 1;
            if (bot.burstLeft <= 0) {
                bot.burstLeft = state.rng.nextInt(3, 6);
                bot.burstWait = (0.24f + state.rng.nextFloat() * 0.22f) * kSkBurst[botSk] *
                                (state.mode == GameMode::Versus ? VersusBot::kBurstGap : 1.0f);
            }
        }
    }
    return inp;
}

static void handleHumanInteractPickup(GameState& state, Player& p) {
    // Press E near a dropped gun when not planting/defusing to swap
    int bestIdx = -1;
    float bestDist = 1.9f;
    for (int i = 0; i < static_cast<int>(state.drops.size()); ++i) {
        const auto& d = state.drops[i];
        if (d.isDefuseKit || d.pickupCooldown > 0.0f) continue;
        float dist = length(d.pos - p.pos);
        if (dist < bestDist) {
            bestDist = dist;
            bestIdx = i;
        }
    }
    if (bestIdx < 0) return;

    DroppedItem item = state.drops[bestIdx];
    const WeaponSpec& spec = getWeaponSpec(item.weapon);
    if (spec.slot == WeaponSlot::Primary) {
        state.drops.erase(state.drops.begin() + bestIdx);
        if (p.primary != WeaponId::None) dropSlotWeapon(state, p, WeaponSlot::Primary, true);
        giveWeaponToPlayer(p, item.weapon, item.mag, item.reserve);
    } else if (spec.slot == WeaponSlot::Secondary) {
        state.drops.erase(state.drops.begin() + bestIdx);
        if (p.secondary != WeaponId::None) dropSlotWeapon(state, p, WeaponSlot::Secondary, true);
        giveWeaponToPlayer(p, item.weapon, item.mag, item.reserve);
    }
}

static void checkElimination(GameState& state) {
    if (state.phase != Phase::Live) return;
    int aliveT = 0;
    int aliveCT = 0;
    for (const auto& p : state.players) {
        if (!p.alive && p.respawnTimer < 0.0f) continue; // (Versus: someone about to respawn still counts)
        if (p.team == Team::T) aliveT += 1;
        else aliveCT += 1;
    }
    if (aliveCT == 0) {
        endRound(state, Team::T, RoundEndReason::CTEliminated);
    } else if (aliveT == 0 && state.bomb.state != BombState::Planted) {
        endRound(state, Team::CT, RoundEndReason::TEliminated);
    }
}

static void explodeBomb(GameState& state) {
    const GameMap& map = getGameMap();
    Vec3 origin = state.bomb.pos + Vec3{0, 0.5f, 0};
    addExplosionShake(state, origin, 0.65f, 45.0f);
    applyBlastImpulse(map, state, origin, MatchConfig::kBombRadius, 9.5f);
    state.events.push_back({SimEventKind::BombExplode, -1, -1, WeaponId::C4, origin});

    for (auto& p : state.players) {
        if (!p.alive) continue;
        Vec3 chest = playerChestPos(p);
        float dist = length(chest - origin);
        if (dist > MatchConfig::kBombRadius) continue;
        bool blocked = wallBetween(map, origin, chest);
        float scale = 1.0f - dist / MatchConfig::kBombRadius;
        float dmg = MatchConfig::kBombDamage * scale * scale * (blocked ? 0.38f : 1.0f);
        if (dmg > 1.0f) {
            applyPlayerDamage(state, nullptr, p, dmg, WeaponId::C4, false, false);
        }
    }
    endRound(state, Team::T, RoundEndReason::BombExploded);
}

static void ageCommon(GameState& state, float dt) {
    state.time += dt;
    state.screenShake = std::max(0.0f, state.screenShake - dt * 1.4f);
    if (state.bannerTtl > 0.0f) {
        state.bannerTtl = std::max(0.0f, state.bannerTtl - dt);
        if (state.bannerTtl <= 0.0f) state.banner.clear();
    }
    for (int i = static_cast<int>(state.killFeed.size()) - 1; i >= 0; --i) {
        state.killFeed[i].age += dt;
        if (state.killFeed[i].age > 7.0f) state.killFeed.erase(state.killFeed.begin() + i);
    }
    for (int i = static_cast<int>(state.pings.size()) - 1; i >= 0; --i) {
        state.pings[i].ttl -= dt;
        if (state.pings[i].ttl <= 0.0f) state.pings.erase(state.pings.begin() + i);
    }
    for (auto& p : state.players) {
        p.spottedTimer = std::max(0.0f, p.spottedTimer - dt);
        p.tagTimer = std::max(0.0f, p.tagTimer - dt);
        if (p.tagTimer <= 0.0f) p.tagStrength = 0.0f;
        p.blindTimer = std::max(0.0f, p.blindTimer - dt);
        p.inspectTimer = std::max(0.0f, p.inspectTimer - dt);
        p.suppression = std::max(0.0f, p.suppression - dt * 0.72f);
        if (p.deathReport.killcamT > 0.0f) p.deathReport.killcamT = std::max(0.0f, p.deathReport.killcamT - dt);
        if (p.multiKillTimer > 0.0f) {
            p.multiKillTimer = std::max(0.0f, p.multiKillTimer - dt);
            if (p.multiKillTimer <= 0.0f) p.multiKillCount = 0;
        }
        if (p.fireInaccuracy > 0.0f) {
            const float recTau = std::max(0.08f, getWeaponRecoveryTime(p.activeWeapon(), p.crouch || p.isProne));
            p.fireInaccuracy *= std::exp(-dt / recTau);
            if (p.fireInaccuracy < 1e-5f) p.fireInaccuracy = 0.0f;
        }
        if (p.landInaccuracy > 0.0f) {
            p.landInaccuracy *= std::exp(-dt * 9.5f);
            if (p.landInaccuracy < 1e-5f) p.landInaccuracy = 0.0f;
        }
        if (p.recoilResetTimer > 0.0f) {
            p.recoilResetTimer -= dt;
            if (p.recoilResetTimer <= 0.0f) p.recoilShots = 0;
            float slow = std::exp(-dt * 1.2f);
            p.aimPunchPitch *= slow;
            p.aimPunchYaw *= slow;
        } else {
            float fast = std::exp(-dt * 14.0f);
            p.aimPunchPitch *= fast;
            p.aimPunchYaw *= fast;
        }
        if (isBotControlled(state, p)) p.bot.threatTimer = std::max(0.0f, p.bot.threatTimer - dt);
    }
    if (state.bomb.state == BombState::Carried) {
        Player* carrier = findPlayer(state, state.bomb.carrierId);
        if (carrier && carrier->alive) {
            state.bomb.pos = carrier->pos;
        }
    }
}

static void processHumanBuys(GameState& state, Player& human, const PlayerInput& in) {
    auto report = [&](WeaponId w, bool ok) {
        state.events.push_back({SimEventKind::BuyResult, human.id, -1, w, {}, {}, ok});
    };
    if (in.buyItem != WeaponId::None) report(in.buyItem, tryBuyWeapon(state, human, in.buyItem));
    if (in.buyGear > 0) report(WeaponId::None, tryBuyGear(state, human, in.buyGear));
    if (in.sellItem != WeaponId::None) {
        report(in.sellItem, trySellWeapon(state, human, in.sellItem));
    } else if (in.sellLast && !human.boughtThisRound.empty()) {
        WeaponId lastW = human.boughtThisRound.back().first;
        report(lastW, trySellWeapon(state, human, lastW));
    }
}

// A robot dog's body turns toward where it is going (backing up when that is behind it); standing still it turns to
// face its aim once the turret is well round.
static void turnDogBody(Player& p, float dt) {
    const float speed = std::hypot(p.vel.x, p.vel.z);
    float want = p.bodyYaw;
    if (speed > 0.4f) {
        want = std::atan2(p.vel.x, p.vel.z);
        if (std::fabs(wrapAngle(want - p.bodyYaw)) > 2.2f && speed < 2.0f) want = wrapAngle(want + kPi); // backing up
    } else if (std::fabs(wrapAngle(p.yaw - p.bodyYaw)) > 1.1f) {
        want = p.yaw;
    }
    p.bodyYaw = approachAngle(p.bodyYaw, want, StrikeConfig::kDogTurn * dt);
}

void predictPlayerMove(GameState& state, Player& p, const PlayerInput& input, float dt) {
    if (!p.alive) return;
    movePlayer(getGameMap(), state, p, input, clampf(dt, 0.0f, 0.05f));
}

void tickMatch(GameState& state, float dt, const PlayerInput& humanInput, const std::vector<PlayerInput>* perPlayer) {
    syncTeamNames(state);
    dt = clampf(dt, 0.0f, 0.05f);
    if (dt <= 0.0f) return;

    // What a human pressed this tick: the one input, or (a network host) their own.
    const auto inputFor = [&](size_t i) -> const PlayerInput& {
        return perPlayer && i < perPlayer->size() ? (*perPlayer)[i] : humanInput;
    };
    if (!state.autopilotHuman)
        for (size_t i = 0; i < state.players.size(); ++i) {
            Player& h = state.players[i];
            if (!h.human || !h.alive) continue;
            h.yaw = wrapAngle(inputFor(i).yaw);
            h.pitch = clampf(inputFor(i).pitch, -1.42f, 1.42f);
        }

    if (state.phase == Phase::MatchOver) {
        ageCommon(state, dt);
        return;
    }

    if (state.phase == Phase::Post) {
        state.phaseTime -= dt;
        updateGrenadesAndFields(state, dt);
        updateDroppedItems(state, dt);
        updateDynamicProps(state, getGameMap(), dt);
        if (state.phaseTime <= 0.0f) {
            finishPostRound(state);
        }
        ageCommon(state, dt);
        return;
    }

    for (auto& p : state.players) {
        p.prevPos = p.pos;
        p.prevYaw = p.yaw;
        p.prevPitch = p.pitch;
        p.prevBodyYaw = p.bodyYaw;
    }

    if (state.phase == Phase::Freeze) {
        for (size_t i = 0; i < state.players.size(); ++i) {
            Player& h = state.players[i];
            if (!h.human || !h.alive) continue;
            const PlayerInput& in = inputFor(i);
            if (in.selectSlot >= 1 && in.selectSlot <= 5) equipSlot(h, static_cast<WeaponSlot>(in.selectSlot - 1));
            if (in.selectGrenade != WeaponId::None) selectGrenade(h, in.selectGrenade);
            if (in.selectGun != WeaponId::None) selectGun(h, in.selectGun);
            processHumanBuys(state, h, in);
        }
        if (!state.pauseBots) {
            for (auto& p : state.players) {
                if (isBotControlled(state, p) && !p.bot.bought) {
                    botBuyLoadout(state, p);
                    p.bot.bought = true;
                }
            }
        }
        for (auto& p : state.players) {
            p.vel = {};
            p.speed = 0.0f;
        }
        state.phaseTime -= dt;
        if (state.phaseTime <= 0.0f) {
            state.phase = Phase::Live;
            state.phaseTime = state.mode == GameMode::Strike ? StrikeConfig::kMatchTime
                              : state.mode != GameMode::Versus ? MatchConfig::kRoundTime
                              : state.versus.objective == Objective::Bomb ? VersusConfig::kBombRoundTime
                                                                          : VersusConfig::kMatchTime;
            state.roundElapsed = 0.0f;
        }
        ageCommon(state, dt);
        return;
    }

    // Live Phase
    const GameMap& map = getGameMap();
    state.roundElapsed += dt;
    for (size_t i = 0; i < state.players.size(); ++i)
        if (state.players[i].human && state.players[i].alive) processHumanBuys(state, state.players[i], inputFor(i));
    perceivePlayers(state);
    const Player* holdFireFor = humanPlayer(state);

    std::vector<PlayerInput> intents(state.players.size());
    for (size_t i = 0; i < state.players.size(); ++i) {
        Player& p = state.players[i];
        if (!p.alive) continue;
        intents[i] = !isBotControlled(state, p) ? inputFor(i)
                     : (state.pauseBots ? PlayerInput{p.yaw, p.pitch} : computeBotInput(state, p, dt));
        PlayerInput& inp = intents[i];
        // Test play: the other side patrols and looks, but never attacks.
        if (state.enemyHoldFire && (state.mode == GameMode::Versus ? !p.human && holdFireFor && p.team != holdFireFor->team
                                                                   : p.team == Team::CT)) {
            inp.fire = inp.altFire = false;
            inp.selectGrenade = WeaponId::None;
            if (inp.selectSlot == 4) inp.selectSlot = -1;
        }
        if (p.dog) { // four legs and a fixed turret gun: no crouch, jump, scope, grenades or other weapons
            inp.crouch = inp.jump = inp.altFire = false;
            inp.selectGrenade = inp.selectGun = WeaponId::None;
            if (inp.selectSlot != 1) inp.selectSlot = -1;
        }

        if (inp.selectSlot >= 1 && inp.selectSlot <= 5) {
            equipSlot(p, static_cast<WeaponSlot>(inp.selectSlot - 1));
        }
        if (inp.selectGrenade != WeaponId::None) selectGrenade(p, inp.selectGrenade);
        if (inp.selectGun != WeaponId::None) selectGun(p, inp.selectGun);
        if (inp.quickSwitch && !p.quickSwitchLatch) {
            p.quickSwitchLatch = true;
            equipSlot(p, p.lastSlot);
        } else if (!inp.quickSwitch) {
            p.quickSwitchLatch = false;
        }

        if (inp.inspect && !p.inspectLatch && p.reloadLeft <= 0.0f && p.scopeLevel == 0 && !p.sprinting && !p.mantling) {
            p.inspectLatch = true;
            p.inspectTimer = 2.4f;
        } else if (!inp.inspect) {
            p.inspectLatch = false;
        }
        if (p.inspectTimer > 0.0f && (inp.fire || p.scopeLevel > 0 || p.reloadLeft > 0.0f || p.sprinting || p.mantling)) {
            p.inspectTimer = 0.0f;
        }

        // Player 3D tactical ping & squad order (Middle-click / V): spots enemies, marks objectives, or rallies bots.
        if (inp.ping && !p.pingLatch) {
            p.pingLatch = true;
            const Vec3 eye = playerEyePos(p);
            const Vec3 dir = anglesToDir(p.yaw, p.pitch);
            auto hbs = gatherHitboxes(state, &p);
            RayHit ph = raycastWorld(map, eye, dir, 120.0f, hbs, p.id, nullptr, true);
            if (ph.hit) {
                PingKind pk = PingKind::Move;
                if (ph.hitPlayer) {
                    const Player* hitP = findPlayer(state, ph.playerId);
                    if (hitP && hitP->team != p.team) pk = PingKind::Enemy;
                } else {
                    for (const auto& other : state.players) {
                        if (other.alive && other.team != p.team && length(other.pos + Vec3{0, 1.0f, 0} - ph.point) < 2.2f) {
                            pk = PingKind::Enemy;
                            break;
                        }
                    }
                    if (pk == PingKind::Move) {
                        for (const auto& site : map.sites)
                            if (std::hypot(ph.point.x - site.x, ph.point.z - site.z) <= site.radius + 1.5f) pk = PingKind::Defend;
                    }
                }
                TacticalPing tp;
                tp.ownerId = p.id;
                tp.team = p.team;
                tp.kind = pk;
                tp.pos = ph.point;
                tp.ttl = tp.maxTtl = (pk == PingKind::Enemy ? 8.5f : 11.0f);
                const char* call = getCalloutAt(map, ph.point.x, ph.point.z);
                tp.callout = call ? call : "";
                // Keep at most one active ping per player so spamming stays tidy.
                state.pings.erase(std::remove_if(state.pings.begin(), state.pings.end(),
                                                 [&](const TacticalPing& x) { return x.ownerId == p.id; }),
                                  state.pings.end());
                state.pings.push_back(tp);
                state.events.push_back({SimEventKind::TacticalPing, p.id, -1, WeaponId::None, ph.point, {}, pk == PingKind::Enemy,
                                        pk == PingKind::Defend, 0.0f, 0, 0, {}, p.team});
                // Alert friendly bots within 45 m immediately so squadmates act on the ping!
                for (auto& ally : state.players) {
                    if (!ally.alive || ally.team != p.team || ally.id == p.id || !isBotControlled(state, ally)) continue;
                    if (distXZ(ally.pos, ph.point) > 45.0f) continue;
                    if (pk == PingKind::Enemy) {
                        ally.bot.threatPos = ph.point;
                        ally.bot.threatTimer = std::max(ally.bot.threatTimer, 6.0f);
                    }
                }
            }
        } else if (!inp.ping) {
            p.pingLatch = false;
        }

        if (inp.drop && !p.dropLatch) {
            p.dropLatch = true;
            if (p.activeSlot == WeaponSlot::Primary || p.activeSlot == WeaponSlot::Secondary || p.activeSlot == WeaponSlot::Bomb) {
                dropSlotWeapon(state, p, p.activeSlot, true);
            }
        } else if (!inp.drop) {
            p.dropLatch = false;
        }

        if (inp.use && !p.useLatch) {
            p.useLatch = true;
            char dummy;
            bool bombAction = (p.hasC4 && isPlayerInBombSite(map, p, dummy)) ||
                              (p.team == Team::CT && state.bomb.state == BombState::Planted &&
                               length(p.pos - state.bomb.pos) <= MatchConfig::kUseRadius);
            if (p.human && !bombAction) handleHumanInteractPickup(state, p);
        } else if (!inp.use) {
            p.useLatch = false;
        }

        movePlayer(map, state, p, inp, dt);
        if (p.dog) turnDogBody(p, dt);
    }
    separatePlayers(state);
    if (state.mode == GameMode::Strike) strikeCollide(state);
    if (state.lagCompensation) recordHitboxes(state);

    // Weapon reload & scope & firing. (Versus: who is handled first rotates each tick, so when two players fire in the
    // same tick neither team always gets its shot in first.)
    const size_t shooters = state.players.size();
    const size_t firstShooter = state.mode == GameMode::Versus && shooters ? state.tickCount++ % shooters : 0;
    for (size_t k = 0; k < shooters; ++k) {
        const size_t i = (k + firstShooter) % shooters;
        Player& p = state.players[i];
        if (!p.alive) continue;
        const PlayerInput& inp = intents[i];

        p.shootCooldown = std::max(0.0f, p.shootCooldown - dt);
        if (p.reloadLeft > 0.0f) {
            p.reloadLeft -= dt;
            if (p.reloadLeft <= 0.0f) finishReload(p);
        } else if (inp.reload) {
            startReload(p);
        }

        WeaponId wid = p.activeWeapon();
        const WeaponSpec& spec = getWeaponSpec(wid);

        // Bolt-action auto-rescope: return to the previous scope zoom once the bolt finishes cycling.
        if (p.reScopeLevel > 0 && p.shootCooldown <= 0.0f) {
            if (boltAction(spec) && p.reloadLeft <= 0.0f && !p.sprinting && p.scopeLevel == 0) {
                p.scopeLevel = std::clamp(p.reScopeLevel, 1, 2);
            }
            p.reScopeLevel = 0;
        }

        // Alt-fire (AWP scope / Knife heavy / Grenade underhand)
        if (inp.altFire && !p.altFireLatch) {
            p.altFireLatch = true;
            if (spec.hasScope && p.reloadLeft <= 0.0f) {
                p.reScopeLevel = 0;
                p.scopeLevel = (p.scopeLevel + 1) % 3;
            } else if (hasRedDot(spec) && p.reloadLeft <= 0.0f) {
                // Rifle scope: a press raises or lowers it. If this press raised it, holding past a tap makes it a
                // quick peek that drops on release (see below).
                p.aimHoldArmed = p.scopeLevel == 0;
                p.aimHoldTime = 0.0f;
                p.scopeLevel = p.scopeLevel > 0 ? 0 : 1;
            } else if (wid == WeaponId::Knife && p.shootCooldown <= 0.0f && !p.mantling) {
                p.shootCooldown = 0.68f;
                fireKnife(state, p, true);
            } else if (isGrenadeWeapon(wid) && p.shootCooldown <= 0.0f) {
                p.shootCooldown = 0.45f;
                throwGrenade(state, p, true);
            }
        } else if (!inp.altFire) {
            const float kTapTime = 0.40f; // shorter presses are taps (toggle); only a real hold peeks
            if (p.altFireLatch && p.aimHoldArmed && inp.aimHold && p.aimHoldTime >= kTapTime && hasRedDot(spec)) {
                p.scopeLevel = 0; // held to peek: released, so the scope comes down
            }
            p.aimHoldArmed = false;
            p.altFireLatch = false;
        }
        if (inp.altFire && p.aimHoldArmed) p.aimHoldTime += dt;

        // Primary fire
        if (p.reloadLeft > 0.0f) {
            if (!spec.shellReload) continue;
            // Shotgun shell reload can be interrupted by firing!
            if (inp.fire && p.primaryMag > 0) p.reloadLeft = 0.0f;
            else continue;
        }

        if (!inp.fire) {
            p.fireLatch = false;
            continue;
        }
        if (p.mantling) continue;
        if (wid != WeaponId::Knife && (p.sprinting || p.sprintRecover > 0.0f)) continue; // the gun is down (the press waits until it is up)
        if (!spec.automatic && p.fireLatch) continue;
        if (p.shootCooldown > 0.0f) continue;

        if (wid == WeaponId::Knife) {
            p.fireLatch = true;
            p.shootCooldown = spec.cycleTime;
            fireKnife(state, p, false);
        } else if (isGrenadeWeapon(wid)) {
            p.fireLatch = true;
            p.shootCooldown = 0.45f;
            throwGrenade(state, p, false);
        } else if (wid == WeaponId::C4) {
            // Handled in updatePlantAndDefuse
        } else if (spec.magSize > 0) {
            int* mag = activeMagPtr(p);
            int* res = activeReservePtr(p);
            if (mag && *mag <= 0) {
                p.fireLatch = true;
                if (res && *res > 0) {
                    startReload(p);
                } else {
                    p.shootCooldown = 0.25f;
                    state.events.push_back({SimEventKind::DryFire, p.id, -1, wid});
                }
                continue;
            }
            p.fireLatch = true;
            p.shootCooldown = spec.cycleTime;
            if (mag) *mag -= 1;
            if (state.practice.enabled && state.practice.infiniteAmmo && p.human && res && *res < spec.reserveMax) {
                *res = spec.reserveMax;
            }
            fireGun(state, p);
        }
    }

    updateGrenadesAndFields(state, dt);
    updateDroppedItems(state, dt);
    updateDynamicProps(state, map, dt);
    if (state.mode == GameMode::Strike) {
        strikeTick(state, dt);
        ageCommon(state, dt);
        return;
    }
    if (state.mode == GameMode::Versus) {
        versusTick(state, dt);
        if (state.versus.objective != Objective::Bomb) { // (the bomb rounds carry on with the rules below)
            ageCommon(state, dt);
            return;
        }
    }
    updatePlantAndDefuse(state, intents, dt);

    if (state.phase == Phase::Live && state.bomb.state == BombState::Planted) {
        state.bomb.fuse -= dt;
        if (state.bomb.fuse <= 0.0f) {
            state.bomb.fuse = 0.0f;
            explodeBomb(state);
        }
    }

    checkElimination(state);

    if (state.phase == Phase::Live && state.bomb.state != BombState::Planted) {
        state.phaseTime -= dt;
        if (state.phaseTime <= 0.0f) {
            endRound(state, Team::CT, RoundEndReason::TimeExpired);
        }
    }

    ageCommon(state, dt);
}

// =====================================================================================================================
// Vectorpoint vs Humanoids
//
// Vectorpoint (Team::T: the player and AI soldiers) respawn from a shared pool. The Humanoids (Team::CT) are robots,
// three per squad member, each with its own charging station: its battery runs down (faster in a fight) and it walks back
// to recharge; a robot that is destroyed is rebuilt at its station - unless the station is gone. Gunfire wears a station
// down and an HE grenade bursting at it destroys it. With every station destroyed the shield on the robots' flag drops and
// Vectorpoint wins by carrying the flag to its extraction point.
// =====================================================================================================================

static const char* kRobotNames[] = {"Rivet", "Servo", "Piston", "Sprocket", "Axle", "Diode",
                                    "Relay", "Torque", "Flux",  "Cog",      "Gauge", "Volt"};

static const char* kDogNames[] = {"Hound", "Jackal", "Talon", "Rover"};

static float stationHeight(const ChargeStation& s) {
    return s.destroyed ? 1.1f : StrikeConfig::kStationHeight; // the wreck still stands, lower
}

// The cabinet's footprint: yaw is a multiple of 90 degrees, so facing along X swaps its width and depth.
static void stationHalfExtents(const ChargeStation& s, float& hx, float& hz) {
    const bool sideways = std::fabs(std::sin(s.yaw)) > 0.7f;
    hx = sideways ? StrikeConfig::kStationHalfD : StrikeConfig::kStationHalfW;
    hz = sideways ? StrikeConfig::kStationHalfW : StrikeConfig::kStationHalfD;
}

// Where its robot stands to charge: just in front of it.
static Vec3 stationDock(const ChargeStation& s) {
    const Vec3 f = anglesToDir(s.yaw, 0.0f);
    const float reach = StrikeConfig::kStationHalfD + 0.6f;
    return {s.pos.x + f.x * reach, s.pos.y, s.pos.z + f.z * reach};
}

static Vec3 stationCentre(const ChargeStation& s) {
    return s.pos + Vec3{0.0f, stationHeight(s) * 0.5f, 0.0f};
}

// The closest point of the station's box to p.
static Vec3 stationClosestPoint(const ChargeStation& s, Vec3 p) {
    float hx, hz;
    stationHalfExtents(s, hx, hz);
    return {clampf(p.x, s.pos.x - hx, s.pos.x + hx), clampf(p.y, s.pos.y, s.pos.y + stationHeight(s)),
            clampf(p.z, s.pos.z - hz, s.pos.z + hz)};
}

static ChargeStation* stationById(GameState& state, int id) {
    if (id < 0 || id >= static_cast<int>(state.strike.stations.size())) return nullptr;
    return &state.strike.stations[id];
}

Vec3 strikeStationDock(const ChargeStation& s) {
    return stationDock(s);
}

int strikeStationsLeft(const GameState& state) {
    int n = 0;
    for (const ChargeStation& s : state.strike.stations) n += s.destroyed ? 0 : 1;
    return n;
}

static void strikeBanner(GameState& state, const char* text, float ttl = 3.0f) {
    state.banner = text;
    state.bannerTtl = ttl;
}

// ------------------------------------------------------------------ setup

static bool stationSpotFree(const GameMap& map, const std::vector<ChargeStation>& placed, Vec3 c) {
    if (circleHitsWorld(map, c.x, c.z, c.y + 0.1f, 1.8f, 0.8f)) return false;
    for (const ChargeStation& s : placed) {
        if (distXZ(s.pos, c) < 3.0f) return false;
    }
    return true;
}

static float snapYaw90(float yaw) {
    const float q = kPi * 0.5f;
    return std::round(yaw / q) * q;
}

static void strikeSetup(GameState& state) {
    const GameMap& map = getGameMap();
    StrikeState& S = state.strike;
    S.stations.clear();

    std::vector<Player*> robots;
    for (Player& p : state.players) {
        if (p.team == Team::CT) robots.push_back(&p);
    }

    // Stations: the level's spots in order, then (levels without enough) free floor around the robots' spawns and sites.
    std::vector<Vec3> anchors;
    for (const SpawnPoint& sp : map.spawnsCT) anchors.push_back({sp.x, sp.y, sp.z});
    for (const BombSite& site : map.sites) anchors.push_back({site.x, site.y, site.z});
    if (anchors.empty()) anchors.push_back({map.width * 0.5f, 0.0f, map.depth * 0.5f});
    for (size_t i = 0; i < robots.size(); ++i) {
        ChargeStation st;
        st.id = static_cast<int>(i);
        if (i < map.stationSpots.size()) {
            const SpawnPoint& sp = map.stationSpots[i];
            st.pos = {sp.x, sp.y, sp.z};
            st.yaw = snapYaw90(sp.yaw);
        } else {
            const Vec3 a = anchors[i % anchors.size()];
            bool found = false;
            for (float r = 2.5f; r <= 9.0f && !found; r += 1.5f) {
                for (int k = 0; k < 12 && !found; ++k) {
                    const float ang = (k + static_cast<float>(i) * 0.37f) * kTwoPi / 12.0f;
                    Vec3 c{a.x + std::sin(ang) * r, 0.0f, a.z + std::cos(ang) * r};
                    if (c.x < 1.5f || c.z < 1.5f || c.x > map.width - 1.5f || c.z > map.depth - 1.5f) continue;
                    c.y = sampleTerrainY(map, c.x, c.z);
                    if (std::fabs(c.y - a.y) > 0.6f || !stationSpotFree(map, S.stations, c)) continue;
                    st.pos = c;
                    st.yaw = snapYaw90(std::atan2(a.x - c.x, a.z - c.z)); // faces the open floor it was found from
                    found = true;
                }
            }
            if (!found) st.pos = a;
        }
        st.robotId = robots[i]->id;
        S.stations.push_back(st);
    }

    if (map.hasFlag) {
        S.flagHome = map.flagSpot;
    } else {
        S.flagHome = {map.sites[0].x, map.sites[0].y, map.sites[0].z};
    }
    S.flagPos = S.flagHome;
    S.flagCarrier = -1;
    S.flagDropped = false;
    S.shieldUp = !S.stations.empty();

    if (map.hasExtract) {
        S.extract = map.extractSpot;
        S.extractRadius = map.extractRadius;
    } else {
        Vec3 c{};
        for (const SpawnPoint& sp : map.spawnsT) c += Vec3{sp.x, sp.y, sp.z};
        S.extract = map.spawnsT.empty() ? Vec3{} : c / static_cast<float>(map.spawnsT.size());
        S.extractRadius = 3.0f;
    }
    S.respawnsLeft = S.squad * StrikeConfig::kRespawnsPerMember;

    // Robots start docked at their stations, batteries staggered so they do not all leave to charge at once.
    for (size_t i = 0; i < robots.size(); ++i) {
        Player& r = *robots[i];
        const ChargeStation& st = S.stations[i];
        r.stationId = st.id;
        r.battery = 0.55f + 0.45f * static_cast<float>(i) / std::max<size_t>(1, robots.size());
        r.pos = stationDock(st);
        r.pos.y = std::max(r.pos.y, sampleSupportY(map, r.pos.x, r.pos.z, MatchConfig::kPlayerRadius, r.pos.y + 0.5f));
        r.prevPos = r.pos;
        r.yaw = r.prevYaw = st.yaw;
        r.bodyYaw = r.prevBodyYaw = st.yaw;
    }
    for (Player& p : state.players) {
        p.respawnTimer = -1.0f;
        p.bot.bought = true;
    }
    state.phaseTime = StrikeConfig::kStartTime;
}

GameState createStrikeMatch(int squad, uint32_t seed, bool dogs) {
    gStrikeTeamNames = true;
    gTeamsSwapped = false;
    GameState state;
    state.rng = Rng(seed);
    state.roundsToWin = 1;
    state.mode = GameMode::Strike;
    state.freeArsenal = true;
    state.strike.squad = std::clamp(squad, 1, StrikeConfig::kMaxSquad);

    int id = 1;
    {
        Player p;
        p.id = id++;
        p.name = "You";
        p.team = Team::T;
        p.human = true;
        state.players.push_back(p);
    }
    for (int i = 1; i < state.strike.squad; ++i) {
        Player p;
        p.id = id++;
        p.name = kBotNamesT[(i - 1) % 5];
        p.team = Team::T;
        state.players.push_back(p);
    }
    const int robots = state.strike.squad * StrikeConfig::kRobotsPerMember;
    for (int i = 0; i < robots; ++i) {
        Player p;
        p.id = id++;
        p.name = kRobotNames[i % 12];
        p.team = Team::CT;
        p.dog = dogs && i % StrikeConfig::kDogEvery == StrikeConfig::kDogEvery - 1;
        if (p.dog) p.name = kDogNames[(i / StrikeConfig::kDogEvery) % 4];
        state.players.push_back(p);
    }

    beginRound(state, true);
    strikeSetup(state);
    return state;
}

// ------------------------------------------------------------------ stations: damage, collision

static void strikeDestroyStation(GameState& state, ChargeStation& st, Player* attacker) {
    StrikeState& S = state.strike;
    st.destroyed = true;
    st.health = 0.0f;
    st.charging = 0.0f;
    SimEvent ev{SimEventKind::StationDestroyed};
    ev.sourceId = attacker ? attacker->id : -1;
    ev.targetId = st.id;
    ev.pos = stationCentre(st);
    state.events.push_back(ev);
    addExplosionShake(state, ev.pos, 0.32f, 22.0f);
    if (attacker) attacker->score += 4;

    // Its robot is not rebuilt any more (a robot still walking keeps going until its battery is flat).
    if (Player* r = findPlayer(state, st.robotId); r && !r->alive) r->respawnTimer = -1.0f;

    const int left = strikeStationsLeft(state);
    char buf[96];
    if (left > 0) {
        std::snprintf(buf, sizeof(buf), "Charging station destroyed - %d left", left);
        strikeBanner(state, buf);
    } else {
        S.shieldUp = false;
        SimEvent sev{SimEventKind::ShieldDown};
        sev.pos = S.flagPos;
        state.events.push_back(sev);
        strikeBanner(state, "All stations down - the flag's shield is off. Take the flag!", 4.5f);
    }
}

static void strikeDamageStation(GameState& state, int stationId, float dmg, Player* attacker) {
    ChargeStation* st = stationById(state, stationId);
    if (!st || st->destroyed || state.phase != Phase::Live || dmg <= 0.0f) return;
    st->health -= dmg;
    st->lastHit = state.time;
    if (attacker) { // the robots near it (and its own, from anywhere) learn where the attack is coming from
        for (Player& r : state.players) {
            if (!r.alive || r.team != Team::CT || r.bot.targetId > 0) continue;
            if (r.id != st->robotId && distXZ(r.pos, st->pos) > 45.0f) continue;
            r.bot.threatId = attacker->id;
            r.bot.threatPos = attacker->pos;
            r.bot.threatTimer = std::max(r.bot.threatTimer, 4.0f);
        }
    }
    SimEvent ev{SimEventKind::StationHit};
    ev.sourceId = attacker ? attacker->id : -1;
    ev.targetId = st->id;
    ev.pos = stationCentre(*st);
    ev.scalar = std::max(0.0f, st->health) / StrikeConfig::kStationHealth;
    ev.flag = attacker && attacker->human;
    state.events.push_back(ev);
    if (st->health <= 0.0f) strikeDestroyStation(state, *st, attacker);
}

// Ray against the stations' boxes (slab test): the nearest hit closer than maxT, or -1.
static int strikeRayStation(const GameState& state, Vec3 origin, Vec3 dir, float maxT, float& outT, Vec3& outNormal) {
    int best = -1;
    float bestT = maxT;
    for (const ChargeStation& s : state.strike.stations) {
        float hx, hz;
        stationHalfExtents(s, hx, hz);
        const float lo[3] = {s.pos.x - hx, s.pos.y, s.pos.z - hz};
        const float hi[3] = {s.pos.x + hx, s.pos.y + stationHeight(s), s.pos.z + hz};
        const float o[3] = {origin.x, origin.y, origin.z};
        const float d[3] = {dir.x, dir.y, dir.z};
        float tmin = 0.0f, tmax = bestT;
        int axis = -1;
        float sign = 0.0f;
        bool miss = false;
        for (int a = 0; a < 3 && !miss; ++a) {
            if (std::fabs(d[a]) < 1e-6f) {
                if (o[a] < lo[a] || o[a] > hi[a]) miss = true;
                continue;
            }
            float t0 = (lo[a] - o[a]) / d[a];
            float t1 = (hi[a] - o[a]) / d[a];
            float sg = -1.0f;
            if (t0 > t1) {
                std::swap(t0, t1);
                sg = 1.0f;
            }
            if (t0 > tmin) {
                tmin = t0;
                axis = a;
                sign = sg;
            }
            tmax = std::min(tmax, t1);
            if (tmin > tmax) miss = true;
        }
        if (miss || axis < 0 || tmin <= 0.0f || tmin >= bestT) continue; // (axis < 0: the ray starts inside)
        bestT = tmin;
        best = s.id;
        outNormal = {axis == 0 ? sign : 0.0f, axis == 1 ? sign : 0.0f, axis == 2 ? sign : 0.0f};
    }
    if (best >= 0) outT = bestT;
    return best;
}

// Players walk around the cabinets (they are not level boxes: they can be destroyed and the level stays as it is).
static void strikeCollide(GameState& state) {
    const float r = MatchConfig::kPlayerRadius;
    for (const ChargeStation& s : state.strike.stations) {
        float hx, hz;
        stationHalfExtents(s, hx, hz);
        for (Player& p : state.players) {
            if (!p.alive || p.pos.y > s.pos.y + stationHeight(s) - 0.3f || p.pos.y + 1.6f < s.pos.y) continue;
            const float cx = clampf(p.pos.x, s.pos.x - hx, s.pos.x + hx);
            const float cz = clampf(p.pos.z, s.pos.z - hz, s.pos.z + hz);
            float dx = p.pos.x - cx, dz = p.pos.z - cz;
            const float d = std::hypot(dx, dz);
            if (d >= r) continue;
            if (d > 1e-4f) {
                p.pos.x = cx + dx / d * r;
                p.pos.z = cz + dz / d * r;
            } else { // centre inside the box: out the nearest side
                const float px = hx - std::fabs(p.pos.x - s.pos.x), pz = hz - std::fabs(p.pos.z - s.pos.z);
                if (px < pz) p.pos.x = s.pos.x + (p.pos.x >= s.pos.x ? hx + r : -hx - r);
                else p.pos.z = s.pos.z + (p.pos.z >= s.pos.z ? hz + r : -hz - r);
            }
        }
    }
}

// A grenade bounces off a cabinet; an HE grenade that hits one drops at its foot (it goes off right against it).
static void strikeGrenadeBounce(GameState& state, ActiveGrenade& g) {
    for (const ChargeStation& s : state.strike.stations) {
        float hx, hz;
        stationHalfExtents(s, hx, hz);
        const float pad = 0.08f;
        const float top = s.pos.y + stationHeight(s);
        if (g.pos.x < s.pos.x - hx - pad || g.pos.x > s.pos.x + hx + pad || g.pos.z < s.pos.z - hz - pad ||
            g.pos.z > s.pos.z + hz + pad || g.pos.y > top + pad || g.pos.y < s.pos.y)
            continue;
        const float px = hx + pad - std::fabs(g.pos.x - s.pos.x);
        const float pz = hz + pad - std::fabs(g.pos.z - s.pos.z);
        const float py = top + pad - g.pos.y;
        const float keep = g.type == WeaponId::HeGrenade ? 0.15f : 0.5f;
        if (py < px && py < pz) {
            g.pos.y = top + pad;
            g.vel.y = std::fabs(g.vel.y) * keep;
        } else if (px < pz) {
            g.pos.x = s.pos.x + (g.pos.x >= s.pos.x ? hx + pad : -hx - pad);
            g.vel.x = -g.vel.x * keep;
            g.vel.z *= keep;
        } else {
            g.pos.z = s.pos.z + (g.pos.z >= s.pos.z ? hz + pad : -hz - pad);
            g.vel.z = -g.vel.z * keep;
            g.vel.x *= keep;
        }
        if (g.type == WeaponId::HeGrenade) g.fuse = std::min(g.fuse, 0.35f);
    }
}

static void strikeGrenadeBlast(GameState& state, const ActiveGrenade& g) {
    if (g.ownerTeam != Team::T) return;
    const GameMap& map = getGameMap();
    Player* owner = findPlayer(state, g.ownerId);
    for (ChargeStation& s : state.strike.stations) {
        if (s.destroyed) continue;
        const Vec3 c = stationClosestPoint(s, g.pos);
        const float d = length(c - g.pos);
        if (d > StrikeConfig::kGrenadeRadius * 2.0f) continue;
        if (wallBetween(map, g.pos + Vec3{0.0f, 0.2f, 0.0f}, c + Vec3{0.0f, 0.05f, 0.0f})) continue;
        // Close: destroyed outright. Further out: a heavy hit.
        const float dmg = d <= StrikeConfig::kGrenadeRadius
                              ? s.health + 1.0f
                              : 140.0f * (1.0f - (d - StrikeConfig::kGrenadeRadius) / StrikeConfig::kGrenadeRadius);
        strikeDamageStation(state, s.id, dmg, owner);
    }
}

// ------------------------------------------------------------------ deaths, respawns

static void strikeOnDeath(GameState& state, Player& victim) {
    StrikeState& S = state.strike;
    if (S.flagCarrier == victim.id) {
        S.flagCarrier = -1;
        S.flagDropped = true;
        S.flagPos = victim.pos;
        S.flagReturn = StrikeConfig::kFlagReturn;
        SimEvent ev{SimEventKind::FlagDropped};
        ev.sourceId = victim.id;
        ev.pos = S.flagPos;
        state.events.push_back(ev);
        strikeBanner(state, "The flag was dropped");
    }
    if (victim.team == Team::T) {
        if (S.respawnsLeft > 0) {
            S.respawnsLeft -= 1;
            victim.respawnTimer = StrikeConfig::kRespawnDelay;
        } else {
            victim.respawnTimer = -1.0f;
        }
    } else {
        const ChargeStation* st = stationById(state, victim.stationId);
        const float rebuild = StrikeConfig::kRobotRebuild + StrikeConfig::kRobotRebuildPerMember * static_cast<float>(S.squad - 1);
        victim.respawnTimer = (st && !st->destroyed) ? rebuild : -1.0f;
    }
}

static void respawnAt(GameState& state, Player& p, Vec3 pos, float yaw);

static void strikeRespawn(GameState& state, Player& p) {
    const GameMap& map = getGameMap();
    Vec3 pos = p.pos;
    float yaw = p.yaw;
    if (p.team == Team::T) {
        // The squad's spawn furthest from any robot.
        float bestScore = -1.0f;
        for (const SpawnPoint& sp : map.spawnsT) {
            const Vec3 c{sp.x, sp.y, sp.z};
            float nearest = 1e9f;
            for (const Player& o : state.players) {
                if (o.alive && o.team != p.team) nearest = std::min(nearest, distXZ(o.pos, c));
            }
            for (const Player& o : state.players) { // and not on top of a teammate
                if (o.alive && o.team == p.team && distXZ(o.pos, c) < 0.8f) nearest *= 0.5f;
            }
            if (nearest > bestScore) {
                bestScore = nearest;
                pos = c;
                yaw = sp.yaw;
            }
        }
    } else {
        const ChargeStation* st = stationById(state, p.stationId);
        if (!st || st->destroyed) return;
        pos = stationDock(*st);
        pos.y = std::max(pos.y, sampleSupportY(map, pos.x, pos.z, MatchConfig::kPlayerRadius, pos.y + 0.5f));
        yaw = st->yaw;
    }
    respawnAt(state, p, pos, yaw);
}

// Back in play at this spot with a full kit.
static void respawnAt(GameState& state, Player& p, Vec3 pos, float yaw) {
    stripPlayerForDeath(p);
    grantArsenal(p);
    p.alive = true;
    p.health = 100.0f;
    p.battery = 1.0f;
    p.respawnTimer = -1.0f;
    p.vel = {};
    p.speed = 0.0f;
    p.grounded = true;
    p.crouch = false;
    p.isProne = false;
    p.wantProne = false;
    p.proneLatch = false;
    p.duck = 0.0f;
    p.prone = 0.0f;
    p.stamina = 0.0f;
    p.airDucked = false;
    p.walking = false;
    p.sprinting = false;
    p.tacSprint = false;
    p.tacStamina = 1.0f;
    p.sprintTapWindow = 0.0f;
    p.prevSprintInp = false;
    p.sprintRecover = 0.0f;
    p.sliding = false;
    p.slideTimer = 0.0f;
    p.slideCooldown = 0.0f;
    p.slideDir = {};
    p.moveState = CombatMovementState::Idle;
    p.scopeLevel = 0;
    p.reScopeLevel = 0;
    p.reloadLeft = 0.0f;
    p.shootCooldown = 0.3f;
    p.fireLatch = p.altFireLatch = false;
    p.recoilShots = 0;
    p.recoilResetTimer = 0.0f;
    p.aimPunchPitch = p.aimPunchYaw = 0.0f;
    p.tagTimer = p.spottedTimer = p.blindTimer = 0.0f;
    p.lean = p.prevLean = 0.0f;
    p.cornerSlice = p.prevCornerSlice = 0.0f;
    p.mantling = false;
    p.mantleT = 0.0f;
    p.suppression = 0.0f;
    p.deathReport = {};
    p.multiKillCount = 0;
    p.multiKillTimer = 0.0f;
    std::fill(std::begin(p.damageDealtTo), std::end(p.damageDealtTo), 0.0f);
    for (int i = 0; i < kMaxPlayerSlots; ++i) {
        for (int g = 0; g < 5; ++g) {
            p.lifeTakenFrom[i][g] = {};
            p.lifeDealtTo[i][g] = {};
        }
    }
    const int pIdx = p.id - 1;
    if (pIdx >= 0 && pIdx < kMaxPlayerSlots) {
        for (Player& o : state.players) {
            o.damageDealtTo[pIdx] = 0.0f;
            for (int g = 0; g < 5; ++g) {
                o.lifeTakenFrom[pIdx][g] = {};
                o.lifeDealtTo[pIdx][g] = {};
            }
        }
    }
    p.pos = p.prevPos = pos;
    p.yaw = p.prevYaw = yaw;
    p.spawnYaw = yaw;
    ++p.spawnSerial;
    p.bodyYaw = p.prevBodyYaw = yaw;
    p.pitch = p.prevPitch = 0.0f;
    const int role = p.bot.role, site = p.bot.assignedSite;
    p.bot = BotBrain{};
    p.bot.role = role;
    p.bot.assignedSite = site;
    p.bot.bought = true;
    p.bot.nadeCooldown = 2.0f + state.rng.nextFloat() * 2.0f;
    if (&p == humanPlayer(state)) {
        state.hasLookReset = true;
        state.lookResetYaw = yaw;
        state.lookResetPitch = 0.0f;
    }
    SimEvent ev{SimEventKind::Respawn};
    ev.targetId = p.id;
    ev.team = p.team;
    ev.pos = pos;
    state.events.push_back(ev);
}

// A robot whose battery is flat shuts down (it counts as destroyed; its station rebuilds it).
static void strikePowerDown(GameState& state, Player& r) {
    SimEvent ev{SimEventKind::RobotPowerDown};
    ev.targetId = r.id;
    ev.pos = r.pos;
    state.events.push_back(ev);
    r.armor = 0.0f;
    r.helmet = false;
    const size_t feed = state.killFeed.size();
    applyPlayerDamage(state, nullptr, r, 10000.0f, WeaponId::None, false, false);
    if (state.killFeed.size() > feed || (!state.killFeed.empty() && state.killFeed.back().victim == r.name)) {
        state.killFeed.back().attacker = "Battery";
        state.killFeed.back().attackerTeam = Team::CT;
    }
}

static float strikeSpeedMul(const GameState& state, const Player& p) {
    float m = 1.0f;
    if (p.team == Team::CT && p.battery < StrikeConfig::kLowBattery) m *= 0.8f; // running on reserve
    if (state.strike.flagCarrier == p.id) m *= 0.9f;
    if (p.dog) m *= StrikeConfig::kDogSpeed;
    return m;
}

// ------------------------------------------------------------------ the mode's tick

static void strikeTick(GameState& state, float dt) {
    if (state.phase != Phase::Live) return;
    StrikeState& S = state.strike;
    robotCallouts(state, dt);

    for (ChargeStation& st : S.stations) st.charging = std::max(0.0f, st.charging - dt * 2.0f);

    // Batteries: drain (faster fighting), recharge docked at an intact station, shut down when flat.
    for (Player& p : state.players) {
        if (!p.alive || p.team != Team::CT) continue;
        ChargeStation* st = stationById(state, p.stationId);
        const bool docked = st && !st->destroyed && distXZ(p.pos, stationDock(*st)) < 1.3f &&
                            std::fabs(p.pos.y - st->pos.y) < 1.0f;
        if (docked && p.battery < 1.0f) {
            p.battery = std::min(1.0f, p.battery + dt / StrikeConfig::kChargeSeconds);
            st->charging = 1.0f;
        } else if (!docked) {
            const bool combat = p.bot.targetId > 0 || p.bot.threatTimer > 0.0f || p.sprinting;
            p.battery -= dt / StrikeConfig::kBatterySeconds * (combat ? 1.4f : 1.0f);
        }
        if (p.battery >= 1.0f) p.bot.charging = false;
        if (p.battery <= 0.0f) {
            p.battery = 0.0f;
            strikePowerDown(state, p);
        }
    }

    // Respawns: the squad at its spawns, robots rebuilt at their own (intact) stations.
    for (Player& p : state.players) {
        if (p.alive || p.respawnTimer < 0.0f) continue;
        p.respawnTimer -= dt;
        if (p.respawnTimer <= 0.0f) {
            p.respawnTimer = -1.0f;
            strikeRespawn(state, p);
        }
    }

    // The flag.
    if (S.flagCarrier >= 0) {
        Player* c = findPlayer(state, S.flagCarrier);
        if (c && c->alive) {
            S.flagPos = c->pos;
            if (distXZ(c->pos, S.extract) <= S.extractRadius && std::fabs(c->pos.y - S.extract.y) < 2.0f) {
                endRound(state, Team::T, RoundEndReason::FlagCaptured);
                return;
            }
        } else {
            S.flagCarrier = -1; // (a death drops it: strikeOnDeath)
        }
    } else {
        if (S.flagDropped) {
            S.flagReturn -= dt;
            if (S.flagReturn <= 0.0f) {
                S.flagDropped = false;
                S.flagPos = S.flagHome;
                state.events.push_back({SimEventKind::FlagReturned, -1, -1, WeaponId::None, S.flagPos});
                strikeBanner(state, "The flag went back to its stand");
            }
        }
        for (Player& p : state.players) {
            if (!p.alive || distXZ(p.pos, S.flagPos) > StrikeConfig::kFlagReach || std::fabs(p.pos.y - S.flagPos.y) > 1.6f)
                continue;
            if (p.team == Team::T && !S.shieldUp) {
                S.flagCarrier = p.id;
                S.flagDropped = false;
                SimEvent ev{SimEventKind::FlagTaken};
                ev.sourceId = p.id;
                ev.pos = S.flagPos;
                state.events.push_back(ev);
                char buf[96];
                if (p.human) std::snprintf(buf, sizeof(buf), "You have the flag - get it to the extraction point!");
                else std::snprintf(buf, sizeof(buf), "%s has the flag", p.name.c_str());
                strikeBanner(state, buf);
                break;
            }
            if (p.team == Team::CT && S.flagDropped) {
                S.flagDropped = false;
                S.flagPos = S.flagHome;
                state.events.push_back({SimEventKind::FlagReturned, p.id, -1, WeaponId::None, S.flagPos});
                strikeBanner(state, "A robot returned the flag");
                break;
            }
        }
    }

    // The squad is out when nobody is up and nobody is coming back.
    bool squadLeft = false;
    for (const Player& p : state.players) {
        if (p.team == Team::T && (p.alive || p.respawnTimer >= 0.0f)) squadLeft = true;
    }
    if (!squadLeft) {
        endRound(state, Team::CT, RoundEndReason::SquadWiped);
        return;
    }

    state.phaseTime -= dt;
    if (state.phaseTime <= 0.0f) endRound(state, Team::CT, RoundEndReason::TimeExpired);
}

// ------------------------------------------------------------------ the bots' orders

// A spot that can be walked to in a straight line from p and stood on (the floor at p's height, nothing in the way).
static bool standable(const GameMap& map, const Player& p, Vec3& c) {
    if (c.x < 1.0f || c.z < 1.0f || c.x > map.width - 1.0f || c.z > map.depth - 1.0f) return false;
    c.y = sampleTerrainY(map, c.x, c.z);
    if (std::fabs(c.y - p.pos.y) > 0.45f) return false;
    if (circleHitsWorld(map, c.x, c.z, c.y + 0.05f, MatchConfig::kStandHeight - 0.1f, MatchConfig::kPlayerRadius)) return false;
    return segmentWalkable(map, p.pos.x, p.pos.z, c.x, c.z, MatchConfig::kPlayerRadius * 0.9f);
}

bool strikeFindCover(const GameState& state, const Player& p, Vec3 enemyEye, Vec3& out) {
    const GameMap& map = getGameMap();
    const float chest = p.dog ? StrikeConfig::kDogChest : 1.2f;
    const float base = std::atan2(p.pos.x - enemyEye.x, p.pos.z - enemyEye.z); // away from the enemy first
    for (float r : {1.6f, 2.6f, 3.8f, 5.2f, 6.8f, 8.5f}) {
        for (int k = 0; k < 16; ++k) {
            const float a = base + (k % 2 ? 1.0f : -1.0f) * static_cast<float>((k + 1) / 2) * (kTwoPi / 16.0f);
            Vec3 c{p.pos.x + std::sin(a) * r, 0.0f, p.pos.z + std::cos(a) * r};
            if (!standable(map, p, c)) continue;
            if (distXZ(c, enemyEye) < 3.0f) continue;
            bool inCabinet = false; // (not inside a charging station, nor pressed into it)
            for (const ChargeStation& st : state.strike.stations)
                if (distXZ(stationClosestPoint(st, c), c) < MatchConfig::kPlayerRadius + 0.05f) inCabinet = true;
            if (inCabinet) continue;
            // Hidden behind a wall, or behind a charging station's cabinet.
            const Vec3 aim = c + Vec3{0.0f, chest, 0.0f};
            bool hidden = wallBetween(map, enemyEye, aim);
            if (!hidden) {
                const Vec3 d = aim - enemyEye;
                const float len = length(d);
                float t;
                Vec3 nrm;
                hidden = strikeRayStation(state, enemyEye, d / len, len, t, nrm) >= 0;
            }
            if (!hidden) continue;
            out = c;
            return true;
        }
    }
    return false;
}

bool strikeFlankPoint(const GameState& state, const Player& p, const Player& target, Vec3& out) {
    const GameMap& map = getGameMap();
    const Vec3 tEye = playerEyePos(target);
    const float toMe = std::atan2(p.pos.x - target.pos.x, p.pos.z - target.pos.z);
    const float side = (p.id % 2) ? 1.0f : -1.0f; // robots split to either side
    for (float s : {side, -side}) {
        for (float swing : {1.25f, 0.95f, 1.6f}) {
            for (float r : {7.0f, 5.5f, 9.0f}) {
                const float a = toMe + s * swing;
                Vec3 c{target.pos.x + std::sin(a) * r, 0.0f, target.pos.z + std::cos(a) * r};
                c.y = sampleTerrainY(map, c.x, c.z);
                if (c.x < 1.0f || c.z < 1.0f || c.x > map.width - 1.0f || c.z > map.depth - 1.0f) continue;
                if (std::fabs(c.y - target.pos.y) > 0.6f) continue;
                if (circleHitsWorld(map, c.x, c.z, c.y + 0.05f, MatchConfig::kStandHeight - 0.1f, MatchConfig::kPlayerRadius)) continue;
                if (wallBetween(map, c + Vec3{0.0f, p.dog ? StrikeConfig::kDogEye : MatchConfig::kStandEye, 0.0f}, tEye)) continue;
                if (findNavPath(map, p.pos, c).empty()) continue;
                (void)state;
                out = c;
                return true;
            }
        }
    }
    return false;
}

// A robot in a fight: falls back to cover when hurt or reloading, takes a side angle when another robot already faces
// the same target, otherwise stands and shoots (and closes in when far).
static void robotEngage(GameState& state, Player& p, const Player& target, StrikeOrder& o, float dt) {
    BotBrain& bot = p.bot;
    o.goal = target.pos;
    bot.coverRetry = std::max(0.0f, bot.coverRetry - dt);
    const bool reloading = p.reloadLeft > 0.0f;
    const bool hurt = bot.threatTimer > 2.4f && p.health < 70.0f; // just hit, and the damage is adding up
    if (bot.coverTimer <= 0.0f && bot.coverRetry <= 0.0f && (reloading || hurt)) {
        Vec3 c;
        if (strikeFindCover(state, p, playerEyePos(target), c)) {
            bot.coverPos = c;
            bot.coverTimer = reloading ? std::max(1.2f, p.reloadLeft + 0.4f) : 1.6f + state.rng.nextFloat() * 1.2f;
        }
        bot.coverRetry = 1.5f; // (not every tick, found or not)
    }
    if (bot.coverTimer > 0.0f) {
        bot.coverTimer -= dt;
        o.goal = bot.coverPos;
        o.moveFiring = true;
        o.hold = distXZ(p.pos, bot.coverPos) < 0.6f;
        if (bot.coverTimer <= 0.0f) bot.coverRetry = 3.0f; // back out to fight before ducking again
        return;
    }
    // Two on one: the robot that saw it last swings round to the target's side instead of lining up with the first.
    bool other = false;
    for (const Player& r : state.players) {
        if (r.id == p.id || !r.alive || r.team != p.team || r.bot.targetId != target.id || r.bot.seeTime <= 0.0f) continue;
        if (r.bot.seeTime > bot.seeTime || (r.bot.seeTime == bot.seeTime && r.id < p.id)) other = true;
    }
    if (!other) {
        bot.flankTarget = -1;
        return;
    }
    if (bot.flankTarget != target.id || distXZ(bot.flankPos, target.pos) > 12.0f) {
        Vec3 f;
        bot.flankTarget = target.id;
        bot.flankPos = strikeFlankPoint(state, p, target, f) ? f : p.pos;
    }
    if (distXZ(p.pos, bot.flankPos) > 1.2f) {
        o.goal = bot.flankPos;
        o.moveFiring = true;
    }
}

// Robots tell each other: one that has been fighting a target for a moment calls it out to the robots near it that are
// not fighting, which come at it - each from its own side.
static void robotCallouts(GameState& state, float dt) {
    for (Player& p : state.players) {
        if (!p.alive || p.team != Team::CT) continue;
        p.bot.alertWait = std::max(0.0f, p.bot.alertWait - dt);
        if (p.bot.targetId <= 0 || p.bot.seeTime < 0.4f || p.bot.alertWait > 0.0f) continue;
        const Player* t = findPlayer(state, p.bot.targetId);
        if (!t || !t->alive) continue;
        p.bot.alertWait = 1.0f;
        for (Player& r : state.players) {
            if (r.id == p.id || !r.alive || r.team != Team::CT || r.bot.targetId > 0) continue;
            if (distXZ(r.pos, p.pos) > 25.0f) continue;
            r.bot.threatId = t->id;
            r.bot.threatPos = t->pos;
            r.bot.threatTimer = std::max(r.bot.threatTimer, 4.0f);
        }
    }
}

// Where a robot heads to deal with a threat it has not seen yet: the spot itself, or (far enough off) a point beside it,
// so robots answering the same call come from different sides.
static Vec3 robotApproach(GameState& state, const Player& p) {
    const Vec3 t = p.bot.threatPos;
    if (distXZ(p.pos, t) < 9.0f) return t;
    const GameMap& map = getGameMap();
    const float toMe = std::atan2(p.pos.x - t.x, p.pos.z - t.z);
    const float side = (p.id % 2) ? 1.0f : -1.0f;
    for (float r : {5.0f, 3.5f}) {
        Vec3 c{t.x + std::sin(toMe + side * 1.1f) * r, 0.0f, t.z + std::cos(toMe + side * 1.1f) * r};
        if (c.x < 1.0f || c.z < 1.0f || c.x > map.width - 1.0f || c.z > map.depth - 1.0f) continue;
        c.y = sampleTerrainY(map, c.x, c.z);
        if (std::fabs(c.y - t.y) > 0.6f) continue;
        if (circleHitsWorld(map, c.x, c.z, c.y + 0.05f, MatchConfig::kStandHeight - 0.1f, MatchConfig::kPlayerRadius)) continue;
        (void)state;
        return c;
    }
    return t;
}

static void pickPatrolPoint(GameState& state, Player& p) {
    const GameMap& map = getGameMap();
    const StrikeState& S = state.strike;
    std::vector<Vec3> spots;
    const ChargeStation* home = (p.stationId >= 0 && p.stationId < static_cast<int>(S.stations.size()))
                                    ? &S.stations[p.stationId]
                                    : nullptr;
    // Mostly round its own station (each robot guards the one it charges at), sometimes the flag, sometimes further out.
    const float roll = state.rng.nextFloat();
    if (home && !home->destroyed && roll < 0.55f) {
        const Vec3 dock = stationDock(*home);
        spots.push_back(dock);
        for (const SpawnPoint& sp : map.spawnsCT) // (and the robots' own ground near it)
            if (distXZ({sp.x, sp.y, sp.z}, dock) < 18.0f) spots.push_back({sp.x, sp.y, sp.z});
        for (const ChargeStation& s : S.stations)
            if (!s.destroyed && s.id != home->id && distXZ(s.pos, dock) < 18.0f) spots.push_back(stationDock(s));
    } else if (roll < 0.75f) {
        spots.push_back(S.flagHome);
    } else {
        for (const ChargeStation& s : S.stations) {
            if (!s.destroyed) spots.push_back(stationDock(s));
        }
        for (const SpawnPoint& sp : map.spawnsCT) spots.push_back({sp.x, sp.y, sp.z});
        for (const BombSite& site : map.sites) spots.push_back({site.x, site.y, site.z});
    }
    if (spots.empty()) spots.push_back(S.flagHome);
    Vec3 pick = spots[state.rng.nextU32() % spots.size()];
    if (distXZ(pick, p.pos) < 3.0f && spots.size() > 1) pick = spots[(state.rng.nextU32() + 1) % spots.size()];
    p.bot.patrolGoal = pick;
    p.bot.hasPatrol = true;
    p.bot.patrolWait = -1.0f; // travelling
}

static StrikeOrder strikeBotOrder(GameState& state, Player& p, bool visible, const Player* target, float dt) {
    const GameMap& map = getGameMap();
    StrikeState& S = state.strike;
    BotBrain& bot = p.bot;
    StrikeOrder o;
    o.goal = p.pos;

    if (p.team == Team::CT) {
        // ---- a robot
        ChargeStation* home = stationById(state, p.stationId);
        const bool canCharge = home && !home->destroyed;
        if (canCharge && (bot.charging || (p.battery < StrikeConfig::kLowBattery && !visible))) {
            bot.charging = true;
            o.goal = stationDock(*home);
            o.hold = distXZ(p.pos, o.goal) < 1.1f; // docked: watch the room in front of the station
            if (o.hold) {
                o.look = true;
                o.lookPoint = o.goal + anglesToDir(home->yaw, 0.0f) * 6.0f + Vec3{0.0f, 1.45f, 0.0f};
            }
            return o;
        }
        if (visible && target) {
            robotEngage(state, p, *target, o, dt);
            return o;
        }
        bot.coverTimer = 0.0f;
        bot.flankTarget = -1;
        if (S.flagCarrier >= 0) {
            if (const Player* c = findPlayer(state, S.flagCarrier); c && c->alive) {
                o.goal = c->pos;
                return o;
            }
        }
        if (S.flagDropped) {
            o.goal = S.flagPos;
            return o;
        }
        if (bot.threatTimer > 0.0f) {
            o.goal = robotApproach(state, p);
            return o;
        }
        // A station under fire: robots near it (and its own robot, from anywhere) come to defend it.
        float bestD = 45.0f;
        for (const ChargeStation& s : S.stations) {
            if (s.destroyed || state.time - s.lastHit > 6.0f) continue;
            const float d = s.id == p.stationId ? 0.0f : distXZ(s.pos, p.pos);
            if (d < bestD) {
                bestD = d;
                o.goal = stationDock(s);
            }
        }
        if (bestD < 45.0f) return o;
        // Patrol between the stations, the flag and the robots' ground, pausing at each stop.
        if (!bot.hasPatrol) {
            pickPatrolPoint(state, p);
        } else if (distXZ(p.pos, bot.patrolGoal) < 1.4f) {
            if (bot.patrolWait < 0.0f) {
                bot.patrolWait = 2.0f + state.rng.nextFloat() * 4.0f;
                bot.patrolYaw = p.yaw;
            }
            bot.patrolWait -= dt;
            o.hold = true;
            o.look = true; // scanning slowly side to side
            const float scan = bot.patrolYaw + std::sin(state.time * 0.7f + static_cast<float>(p.id)) * 1.3f;
            o.lookPoint = p.pos + anglesToDir(scan, 0.0f) * 6.0f + Vec3{0.0f, 1.45f, 0.0f};
            if (bot.patrolWait <= 0.0f) pickPatrolPoint(state, p);
        }
        o.goal = bot.patrolGoal;
        o.noSprint = true;
        return o;
    }

    // ---- an Vectorpoint soldier
    if (S.flagCarrier == p.id) {
        o.goal = S.extract;
        return o;
    }
    if (!S.shieldUp) {
        if (S.flagCarrier >= 0) {
            // Escort: clear the way to the extraction point ahead of the carrier (crowding round the carrier jams it in
            // doorways); one that has fallen far behind goes back to it.
            const Player* c = findPlayer(state, S.flagCarrier);
            o.goal = (c && distXZ(c->pos, p.pos) > 14.0f) ? c->pos : S.extract;
            if (visible && target) o.goal = target->pos;
        } else {
            o.goal = S.flagPos;
        }
        return o;
    }
    // The nearest standing station: walk up until it is in sight and in range, then shoot it or lob an HE grenade at it.
    const ChargeStation* best = nullptr;
    float bestD = 1e9f;
    for (const ChargeStation& s : S.stations) {
        if (s.destroyed) continue;
        const float d = distXZ(s.pos, p.pos);
        if (d < bestD) {
            bestD = d;
            best = &s;
        }
    }
    if (!best) {
        o.goal = S.flagPos;
        return o;
    }
    o.goal = stationDock(*best);
    const Vec3 eye = playerEyePos(p);
    const Vec3 centre = stationCentre(*best);
    if (bestD < 14.0f && !wallBetween(map, eye, centre) && !sightBlockedBySmoke(eye, centre, state.smokes)) {
        // With a grenade ready, close in to throwing range first; otherwise shoot from where it came into view.
        const bool hasHe = std::find(p.grenades.begin(), p.grenades.end(), WeaponId::HeGrenade) != p.grenades.end();
        const bool nade = hasHe && bot.nadeCooldown <= 0.0f && best->health > 60.0f;
        o.hold = nade ? bestD < 8.5f : bestD < 12.0f;
        o.stationAim = true;
        o.stationPoint = centre + Vec3{0.0f, -0.1f, 0.0f};
        if (nade && bestD > 3.0f && bestD < 10.0f) o.throwHe = true;
    }
    return o;
}

// =====================================================================================================================
// Versus: soldiers against soldiers
//
// Up to twelve a side, humans first and AI soldiers filling the rest. Each player has two respawns for the whole match;
// one who dies with none left is out until the match ends, and a team with nobody left loses.
//   Capture the flag: carry the enemy flag to your own stand. First to three captures.
//   Bomb: first to three rounds, sides swapping after two. A player's respawns carry across the rounds.
//   Team points: kills score points, first team to 100.
// =====================================================================================================================

static Team otherTeam(Team t) { return t == Team::T ? Team::CT : Team::T; }

static bool teamHasLives(const GameState& state, Team t) {
    for (const Player& p : state.players)
        if (p.team == t && !p.outOfLives) return true;
    return false;
}

int versusLivesLeft(const GameState& state, Team team) {
    int lives = 0;
    for (const Player& p : state.players)
        if (p.team == team && !p.outOfLives) lives += 1 + p.respawnsLeft;
    return lives;
}

// The level's spawns, then free floor round them until there is a place for everyone on the team.
static void versusSpawnList(const GameMap& map, const std::vector<SpawnPoint>& base, size_t need, std::vector<SpawnPoint>& out) {
    out = base;
    const float radius = MatchConfig::kPlayerRadius;
    for (float r = 1.6f; r <= 9.7f && out.size() < need; r += 1.6f) {
        for (size_t b = 0; b < base.size() && out.size() < need; ++b) {
            for (int k = 0; k < 8 && out.size() < need; ++k) {
                const float a = static_cast<float>(k) * kTwoPi / 8.0f;
                SpawnPoint c = base[b];
                c.x += std::sin(a) * r;
                c.z += std::cos(a) * r;
                if (c.x < 1.5f || c.z < 1.5f || c.x > map.width - 1.5f || c.z > map.depth - 1.5f) continue;
                c.y = sampleSupportY(map, c.x, c.z, radius, base[b].y + 0.4f);
                if (std::fabs(c.y - base[b].y) > 0.35f) continue;
                if (circleHitsWorld(map, c.x, c.z, c.y + 0.02f, MatchConfig::kStandHeight, radius + 0.05f)) continue;
                if (!segmentWalkable(map, base[b].x, base[b].z, c.x, c.z, radius)) continue;
                bool taken = false;
                for (const SpawnPoint& o : out) taken = taken || std::hypot(o.x - c.x, o.z - c.z) < 1.25f;
                if (!taken) out.push_back(c);
            }
        }
    }
}

GameState createVersusMatch(Objective objective, int teamSize, uint32_t seed, const std::vector<VersusSlot>& humans) {
    gStrikeTeamNames = false;
    gTeamsSwapped = false;
    GameState state;
    state.rng = Rng(seed);
    state.mode = GameMode::Versus;
    state.freeArsenal = true;
    state.roundsToWin = objective == Objective::Bomb ? VersusConfig::kBombRoundsToWin : 1;
    VersusState& V = state.versus;
    V.objective = objective;
    int onSide[2] = {0, 0};
    for (const VersusSlot& h : humans) ++onSide[vSide(h.team)];
    V.teamSize = std::clamp(std::max({teamSize, onSide[0], onSide[1]}), 1, VersusConfig::kMaxTeam);
    V.killPoints = VersusConfig::killPoints(V.teamSize);

    int id = 1;
    for (Team side : {Team::T, Team::CT}) {
        int filled = 0;
        for (const VersusSlot& h : humans) {
            if (h.team != side || filled >= V.teamSize) continue;
            Player p;
            p.id = id++;
            p.name = h.name;
            p.team = side;
            p.human = true;
            p.respawnsLeft = VersusConfig::kRespawns;
            if (state.localId < 0) state.localId = p.id;
            state.players.push_back(std::move(p));
            ++filled;
        }
        const char* const* names = side == Team::T ? kBotNamesT : kBotNamesCT;
        for (int b = 0; filled < V.teamSize; ++filled, ++b) {
            Player p;
            p.id = id++;
            p.name = names[b % 12];
            p.team = side;
            p.respawnsLeft = VersusConfig::kRespawns;
            p.loadoutPrimary = kBotGuns[filled % 6]; // by place on the team, so both teams field the same guns
            state.players.push_back(std::move(p));
        }
    }

    const GameMap& map = getGameMap();
    const size_t need = static_cast<size_t>(V.teamSize);
    versusSpawnList(map, map.spawnsT, need, V.spawns[0]);
    versusSpawnList(map, map.spawnsCT, need, V.spawns[1]);
    // The flag stands: the level's extraction point is the T team's base and its flag spot the CT team's.
    const auto firstSpawn = [](const std::vector<SpawnPoint>& l) { return l.empty() ? Vec3{} : Vec3{l[0].x, l[0].y, l[0].z}; };
    V.flags[0].home = map.hasExtract ? map.extractSpot : firstSpawn(map.spawnsT);
    V.flags[1].home = map.hasFlag ? map.flagSpot : firstSpawn(map.spawnsCT);
    for (TeamFlag& f : V.flags) f.pos = f.home;

    // The bomb: a site the attackers can walk to well before the defenders gets a head start taken off it.
    if (objective == Objective::Bomb && !V.spawns[0].empty() && !V.spawns[1].empty()) {
        const auto walk = [&map](Vec3 from, Vec3 to) {
            const std::vector<Vec3> path = findNavPath(map, from, to);
            if (path.size() < 2) return distXZ(from, to);
            float d = distXZ(from, path[0]);
            for (size_t i = 1; i < path.size(); ++i) d += distXZ(path[i - 1], path[i]);
            return d;
        };
        const Vec3 attackers{V.spawns[0][0].x, V.spawns[0][0].y, V.spawns[0][0].z};
        const Vec3 defenders{V.spawns[1][0].x, V.spawns[1][0].y, V.spawns[1][0].z};
        for (int s = 0; s < 2; ++s) {
            const Vec3 site{map.sites[s].x, map.sites[s].y, map.sites[s].z};
            V.attackWait[s] = std::clamp((walk(defenders, site) - walk(attackers, site)) / 6.0f + VersusBot::kAttackMargin, 0.0f, 25.0f);
        }
    }

    beginRound(state, true);
    return state;
}

GameState createVersusMatch(Objective objective, int teamSize, uint32_t seed, Team humanTeam) {
    return createVersusMatch(objective, teamSize, seed, std::vector<VersusSlot>{{"You", humanTeam}});
}

// The match is decided: a pause on the result, then the match-over screen. Time running out goes to the higher score,
// then the team with more lives left; level on both is a draw.
static void versusFinish(GameState& state, Team winner, RoundEndReason reason, bool draw = false) {
    if (state.phase != Phase::Live) return;
    state.versus.finished = true;
    state.matchDraw = draw;
    state.matchWinner = winner;
    state.phase = Phase::Post;
    state.phaseTime = MatchConfig::kPostTime;
    state.roundHistory.push_back({state.round, winner, reason});
    char buf[128];
    if (draw) std::snprintf(buf, sizeof(buf), "Time - the match is a draw");
    else if (reason == RoundEndReason::TimeExpired) std::snprintf(buf, sizeof(buf), "Time - %s %s", teamName(winner), teamWinsWord());
    else std::snprintf(buf, sizeof(buf), "%s %s \xE2\x80\x94 %s", teamName(winner), teamWinsWord(), reasonLabel(reason));
    state.banner = buf;
    state.bannerTtl = MatchConfig::kPostTime;
    SimEvent ev;
    ev.kind = SimEventKind::RoundEnd;
    ev.team = winner;
    ev.endReason = reason;
    ev.text = state.banner;
    state.events.push_back(ev);
}

static bool versusMatchDecided(GameState& state) {
    VersusState& V = state.versus;
    if (!V.finished) { // (a bomb round just ended) a team with nobody left has lost the match
        const bool t = teamHasLives(state, Team::T), ct = teamHasLives(state, Team::CT);
        if (t && ct) return false;
        V.finished = true;
        if (t != ct) state.matchWinner = t ? Team::T : Team::CT;
        else if (state.scoreT != state.scoreCT) state.matchWinner = state.scoreT > state.scoreCT ? Team::T : Team::CT;
        else state.matchDraw = true;
    }
    state.phase = Phase::MatchOver;
    if (getGameMap().intel.samplesLearned > 0) saveActiveMapIntel(true);
    char buf[96];
    if (state.matchDraw) std::snprintf(buf, sizeof(buf), "Draw (%d - %d)", state.scoreT, state.scoreCT);
    else {
        const bool tWon = state.matchWinner == Team::T; // (the winner's score first: running out of lives can beat a lead)
        std::snprintf(buf, sizeof(buf), "%s %s the Match (%d - %d)", teamName(state.matchWinner), teamWinsWord(),
                      tWon ? state.scoreT : state.scoreCT, tWon ? state.scoreCT : state.scoreT);
    }
    state.banner = buf;
    state.bannerTtl = 60.0f;
    return true;
}

static void versusDropFlag(GameState& state, TeamFlag& f, const Player& carrier) {
    f.carrier = -1;
    f.dropped = true;
    f.captureProgress = 0.0f;
    f.pos = carrier.pos;
    f.returnIn = VersusConfig::kFlagReturn;
    SimEvent ev{SimEventKind::FlagDropped};
    ev.sourceId = carrier.id;
    ev.pos = f.pos;
    state.events.push_back(ev);
    strikeBanner(state, "The flag was dropped");
}

static void versusOnDeath(GameState& state, Player& victim, const Player* attacker) {
    VersusState& V = state.versus;
    for (TeamFlag& f : V.flags)
        if (f.carrier == victim.id) versusDropFlag(state, f, victim);
    if (V.objective == Objective::Points && attacker && attacker->team != victim.team)
        (attacker->team == Team::T ? state.scoreT : state.scoreCT) += V.killPoints;
    if (victim.respawnsLeft > 0) {
        victim.respawnsLeft -= 1;
        victim.respawnTimer = VersusConfig::kRespawnDelay;
    } else {
        victim.respawnTimer = -1.0f;
        victim.outOfLives = true;
    }
}

// Back at the team's spawn furthest from the enemy, not on top of a teammate.
static void versusRespawn(GameState& state, Player& p) {
    const std::vector<SpawnPoint>& spots = state.versus.spawns[vSide(p.team)];
    if (spots.empty()) return;
    const SpawnPoint* best = &spots[0];
    float bestScore = -1.0f;
    for (const SpawnPoint& sp : spots) {
        const Vec3 c{sp.x, sp.y, sp.z};
        float nearest = 200.0f;
        for (const Player& o : state.players) {
            if (!o.alive) continue;
            const float d = distXZ(o.pos, c);
            if (o.team != p.team) nearest = std::min(nearest, d);
            else if (d < 0.9f) nearest *= 0.25f;
        }
        if (nearest > bestScore) {
            bestScore = nearest;
            best = &sp;
        }
    }
    respawnAt(state, p, {best->x, best->y, best->z}, best->yaw);
}

static void versusFlags(GameState& state, float dt) {
    VersusState& V = state.versus;
    for (int side = 0; side < 2; ++side) {
        TeamFlag& f = V.flags[side];
        const Team owner = side == 0 ? Team::T : Team::CT;
        if (f.carrier >= 0) {
            const Player* c = findPlayer(state, f.carrier);
            if (!c || !c->alive) {
                f.carrier = -1;
                f.dropped = true;
                f.captureProgress = 0.0f;
                f.returnIn = VersusConfig::kFlagReturn;
                continue;
            }
            f.pos = c->pos;
            const Vec3 base = V.flags[1 - side].home;
            if (distXZ(c->pos, base) > VersusConfig::kBaseRadius || std::fabs(c->pos.y - base.y) > 2.0f) {
                f.captureProgress = 0.0f;
                continue;
            }
            // Hold inside your base circle for kCaptureHoldTime (7 seconds) to complete the flag capture.
            f.captureProgress += dt;
            if (f.captureProgress < VersusConfig::kCaptureHoldTime) continue;
            // Captured: the flag goes home and the carrier's team scores.
            const Team scorer = c->team;
            int& score = scorer == Team::T ? state.scoreT : state.scoreCT;
            score += 1;
            findPlayer(state, f.carrier)->score += 5;
            f.carrier = -1;
            f.dropped = false;
            f.captureProgress = 0.0f;
            f.pos = f.home;
            SimEvent ev{SimEventKind::FlagCaptured};
            ev.sourceId = c->id;
            ev.team = scorer;
            ev.pos = base;
            state.events.push_back(ev);
            char buf[96];
            std::snprintf(buf, sizeof(buf), "%s captured the flag (%d of %d)", c->name.c_str(), score, VersusConfig::kCapturesToWin);
            strikeBanner(state, buf);
            if (score >= VersusConfig::kCapturesToWin) {
                versusFinish(state, scorer, RoundEndReason::FlagCaptured);
                return;
            }
            continue;
        }
        if (f.dropped) {
            f.returnIn -= dt;
            if (f.returnIn <= 0.0f) {
                f.dropped = false;
                f.pos = f.home;
                state.events.push_back({SimEventKind::FlagReturned, -1, -1, WeaponId::None, f.pos});
                strikeBanner(state, "A flag went back to its stand");
            }
        }
        for (Player& p : state.players) {
            if (!p.alive || distXZ(p.pos, f.pos) > VersusConfig::kFlagReach || std::fabs(p.pos.y - f.pos.y) > 1.6f) continue;
            if (p.team != owner) { // an enemy takes it
                f.carrier = p.id;
                f.dropped = false;
                SimEvent ev{SimEventKind::FlagTaken};
                ev.sourceId = p.id;
                ev.team = owner;
                ev.pos = f.pos;
                state.events.push_back(ev);
                char buf[96];
                if (&p == humanPlayer(state)) std::snprintf(buf, sizeof(buf), "You have the flag - stand in your base circle for 7s!");
                else std::snprintf(buf, sizeof(buf), "%s has the %s flag", p.name.c_str(), teamShort(owner));
                strikeBanner(state, buf);
                break;
            }
            if (f.dropped) { // its own team touches it: straight home
                f.dropped = false;
                f.pos = f.home;
                state.events.push_back({SimEventKind::FlagReturned, p.id, -1, WeaponId::None, f.pos});
                strikeBanner(state, "A flag was returned");
                break;
            }
        }
    }
}

static void versusTick(GameState& state, float dt) {
    if (state.phase != Phase::Live) return;
    VersusState& V = state.versus;
    for (Player& p : state.players) {
        if (p.alive || p.respawnTimer < 0.0f) continue;
        p.respawnTimer -= dt;
        if (p.respawnTimer <= 0.0f) {
            p.respawnTimer = -1.0f;
            versusRespawn(state, p);
        }
    }
    if (V.objective == Objective::Bomb) return; // (rounds, plant and defuse: tickMatch)

    if (V.objective == Objective::Flag) {
        versusFlags(state, dt);
        if (state.phase != Phase::Live) return;
    } else if (state.scoreT >= VersusConfig::kPointsToWin || state.scoreCT >= VersusConfig::kPointsToWin) {
        versusFinish(state, state.scoreT >= state.scoreCT ? Team::T : Team::CT, RoundEndReason::ScoreReached);
        return;
    }
    const bool t = teamHasLives(state, Team::T), ct = teamHasLives(state, Team::CT);
    if (!t || !ct) {
        if (t != ct) versusFinish(state, t ? Team::T : Team::CT, t ? RoundEndReason::CTEliminated : RoundEndReason::TEliminated);
        else versusFinish(state, Team::T, RoundEndReason::TimeExpired, true);
        return;
    }
    state.phaseTime -= dt;
    if (state.phaseTime > 0.0f) return;
    int lead = state.scoreT - state.scoreCT;
    if (lead == 0) lead = versusLivesLeft(state, Team::T) - versusLivesLeft(state, Team::CT);
    versusFinish(state, lead >= 0 ? Team::T : Team::CT, RoundEndReason::TimeExpired, lead == 0);
}

// ------------------------------------------------------------------ the soldiers' orders

// A spot of its own near c, the same one each time for this place on the team (so a group does not jam on one point).
static Vec3 versusPostNear(const GameMap& map, Vec3 c, int slot, float radius) {
    const float a = static_cast<float>(slot) * 2.399963f;
    const float r = radius * (0.45f + 0.55f * std::fmod(static_cast<float>(slot) * 0.381966f, 1.0f));
    Vec3 q{c.x + std::sin(a) * r, c.y, c.z + std::cos(a) * r};
    if (q.x < 1.5f || q.z < 1.5f || q.x > map.width - 1.5f || q.z > map.depth - 1.5f) return c;
    q.y = sampleSupportY(map, q.x, q.z, MatchConfig::kPlayerRadius, c.y + 0.5f);
    if (std::fabs(q.y - c.y) > 0.6f || circleHitsWorld(map, q.x, q.z, q.y + 0.02f, MatchConfig::kStandHeight, MatchConfig::kPlayerRadius) ||
        !segmentWalkable(map, c.x, c.z, q.x, q.z, MatchConfig::kPlayerRadius))
        return c;
    return q;
}

// Stand at a post and watch, turning slowly round the way the enemy will come from.
static void versusHoldPost(const GameState& state, const Player& p, Vec3 post, Vec3 watch, StrikeOrder& o) {
    o.goal = post;
    if (distXZ(p.pos, post) >= 1.3f) return;
    o.hold = true;
    o.look = true;
    const float toward = std::atan2(watch.x - p.pos.x, watch.z - p.pos.z);
    const float scan = toward + std::sin(state.time * 0.6f + static_cast<float>(p.id)) * 1.1f;
    o.lookPoint = p.pos + anglesToDir(scan, 0.0f) * 6.0f + Vec3{0.0f, 1.45f, 0.0f};
}

// Head for the nearest enemy or contest learned map chokes/flanks/hotspots so bots work all lanes of any map.
static void versusHunt(GameState& state, Player& p, StrikeOrder& o, float dt) {
    const GameMap& map = getGameMap();
    BotBrain& bot = p.bot;
    bot.patrolWait -= dt;
    if (!bot.hasPatrol || bot.patrolWait <= 0.0f || distXZ(p.pos, bot.patrolGoal) < 2.2f) {
        const Player* nearest = nullptr;
        float best = 1e9f;
        for (const Player& e : state.players) {
            if (!e.alive || e.team == p.team) continue;
            const float d = distXZ(e.pos, p.pos);
            if (d < best) {
                best = d;
                nearest = &e;
            }
        }
        bool pickedIntel = false;
        if (best > 20.0f && state.rng.nextFloat() < 0.55f) {
            // Contest learned choke points, flanks, or high-traffic engagement hotspots.
            const int roll = (bot.role + static_cast<int>(state.time * 0.25f)) % 3;
            if (roll == 0 && !map.intel.hotspots.empty()) {
                bot.patrolGoal = map.intel.hotspots[state.rng.nextInt(0, static_cast<int>(map.intel.hotspots.size()) - 1)];
                pickedIntel = true;
            } else if (roll == 1 && !map.intel.chokes.empty()) {
                bot.patrolGoal = map.intel.chokes[state.rng.nextInt(0, static_cast<int>(map.intel.chokes.size()) - 1)].pos;
                pickedIntel = true;
            } else if (!map.intel.flankWaypoints.empty()) {
                bot.patrolGoal = map.intel.flankWaypoints[state.rng.nextInt(0, static_cast<int>(map.intel.flankWaypoints.size()) - 1)];
                pickedIntel = true;
            }
        }
        if (pickedIntel) {
            bot.hasPatrol = true;
            bot.patrolWait = 4.5f + state.rng.nextFloat() * 3.5f;
        } else if (nearest) {
            bot.patrolGoal = nearest->pos;
            bot.hasPatrol = true;
            bot.patrolWait = 3.5f + state.rng.nextFloat() * 3.0f;
        }
    }
    o.goal = bot.hasPatrol ? bot.patrolGoal : p.pos;
}

static StrikeOrder versusBotOrder(GameState& state, Player& p, bool visible, const Player* target, float dt) {
    const GameMap& map = getGameMap();
    VersusState& V = state.versus;
    BotBrain& bot = p.bot;
    StrikeOrder o;
    o.goal = p.pos;
    const auto fight = [&]() {
        if (visible && target) {
            o.goal = target->pos;
            return true;
        }
        if (bot.threatTimer > 0.0f) {
            o.goal = bot.threatPos;
            return true;
        }
        return false;
    };

    // Friendly bots respond to teammate tactical pings (Move / Defend / Enemy) and share enemy callouts across the squad.
    if (!visible && !p.hasC4 && !(V.objective == Objective::Flag && V.flags[1 - vSide(p.team)].carrier == p.id)) {
        for (const TacticalPing& pg : state.pings) {
            if (pg.team != p.team || pg.ttl <= 0.0f) continue;
            if (distXZ(p.pos, pg.pos) > 36.0f) continue;
            if (pg.kind == PingKind::Move) {
                o.goal = pg.pos;
                o.hold = distXZ(p.pos, pg.pos) < 2.2f;
                return o;
            }
            if (pg.kind == PingKind::Defend) {
                versusHoldPost(state, p, versusPostNear(map, pg.pos, bot.role, 3.5f), pg.pos, o);
                return o;
            }
        }
    }
    // Squad-level callout sharing & crossfire flanking in Versus mode.
    if (visible && target) {
        bot.alertWait = std::max(0.0f, bot.alertWait - dt);
        if (bot.seeTime > 0.28f && bot.alertWait <= 0.0f) {
            bot.alertWait = 2.6f;
            for (Player& ally : state.players) {
                if (!ally.alive || ally.team != p.team || ally.id == p.id || !isBotControlled(state, ally)) continue;
                if (distXZ(ally.pos, p.pos) <= 28.0f && ally.bot.threatTimer < 2.0f) {
                    ally.bot.threatPos = target->pos;
                    ally.bot.threatTimer = 4.5f;
                }
            }
        }
        // Under suppression or reloading: duck briefly behind cover instead of standing in the open.
        if ((p.reloadLeft > 0.2f || p.suppression > 0.65f || p.health < 38.0f) && bot.coverTimer <= 0.0f && bot.coverRetry <= 0.0f) {
            Vec3 cov{};
            if (strikeFindCover(state, p, playerEyePos(*target), cov)) {
                bot.coverPos = cov;
                bot.coverTimer = p.reloadLeft > 0.2f ? std::max(1.1f, p.reloadLeft + 0.3f) : 1.5f;
            }
            bot.coverRetry = 2.0f;
        }
    }
    bot.coverRetry = std::max(0.0f, bot.coverRetry - dt);
    if (bot.coverTimer > 0.0f) {
        bot.coverTimer -= dt;
        o.goal = bot.coverPos;
        o.moveFiring = true;
        o.hold = distXZ(p.pos, bot.coverPos) < 0.7f;
        return o;
    }

    if (V.objective == Objective::Points) {
        o.pushPast = VersusBot::kHuntPushPast;
        if (!fight()) versusHunt(state, p, o, dt);
        return o;
    }

    if (V.objective == Objective::Flag) {
        const TeamFlag& own = V.flags[vSide(p.team)];
        const TeamFlag& enemy = V.flags[1 - vSide(p.team)];
        if (enemy.carrier == p.id) { // run it home and hold inside the base circle for 7 seconds to capture
            o.goal = own.home;
            o.moveFiring = true;
            o.pushPast = 6.0f;
            if (distXZ(p.pos, own.home) <= VersusConfig::kBaseRadius * 0.55f) o.hold = true;
            return o;
        }
        // Every third soldier still up stays back; the rest go for the flag (so a team worn down to its guards attacks).
        int rank = 0;
        for (const Player& m : state.players) rank += m.team == p.team && m.alive && m.bot.role < bot.role;
        const bool guard = rank % 3 == 2;
        const Player* thief = own.carrier >= 0 ? findPlayer(state, own.carrier) : nullptr;
        if (thief && thief->alive && (guard || distXZ(thief->pos, p.pos) < 30.0f)) {
            o.goal = thief->pos;
            return o;
        }
        if (own.dropped && (guard || distXZ(own.pos, p.pos) < 30.0f)) {
            o.goal = own.pos;
            return o;
        }
        if ((enemy.carrier >= 0 || guard) && fight()) return o;
        if (!guard && enemy.carrier < 0 && visible && target && bot.targetDist <= VersusBot::kFlagPushPast) { // too close to run past
            o.goal = target->pos;
            return o;
        }
        if (guard) {
            versusHoldPost(state, p, versusPostNear(map, own.home, bot.role, 6.0f), enemy.home, o);
            return o;
        }
        if (enemy.carrier >= 0) { // a teammate has it: clear the way home, or catch up if far behind
            const Player* c = findPlayer(state, enemy.carrier);
            o.goal = (c && distXZ(c->pos, p.pos) > 14.0f) ? c->pos : own.home;
            return o;
        }
        o.goal = enemy.pos;
        o.moveFiring = distXZ(enemy.pos, p.pos) < 18.0f; // close to the flag: go for it instead of stopping to trade shots
        o.pushPast = VersusBot::kFlagPushPast;
        return o;
    }

    // ---- the bomb
    const BombInfo& B = state.bomb;
    if (p.team == Team::T) {
        // The carrier's site; every third soldier works the other one, so the defenders cannot all stack on one.
        const int siteIdx = p.hasC4 ? bot.assignedSite : bot.assignedSite + (bot.role % 3 == 2 ? 1 : 0);
        const BombSite& site = map.sites[siteIdx % 2];
        const Vec3 centre{site.x, site.y, site.z};
        // A site much nearer the attackers' spawn (Downtown's B): give the defenders time to get there too.
        if (B.state == BombState::Carried && !V.spawns[0].empty() && !V.spawns[1].empty() && !visible && bot.threatTimer <= 0.0f) {
            const Vec3 attackers{V.spawns[0][0].x, V.spawns[0][0].y, V.spawns[0][0].z};
            if (state.roundElapsed < V.attackWait[siteIdx % 2]) {
                versusHoldPost(state, p, versusPostNear(map, attackers, bot.role, 5.0f), centre, o);
                return o;
            }
        }
        if (p.hasC4 && B.state == BombState::Carried) {
            o.goal = centre;
            o.plant = !visible;
            return o;
        }
        if (B.state == BombState::Dropped) {
            o.goal = B.pos;
            return o;
        }
        if (fight()) return o;
        if (B.state == BombState::Planted) {
            const int ps = B.siteLabel == 'B' ? 1 : 0;
            if (!map.intel.holdSite[ps].empty()) {
                const TacticalSpot& sp = map.intel.holdSite[ps][bot.role % map.intel.holdSite[ps].size()];
                versusHoldPost(state, p, sp.pos, sp.watch, o);
            } else {
                versusHoldPost(state, p, versusPostNear(map, B.pos, bot.role, 6.0f),
                               V.spawns[1].empty() ? B.pos : Vec3{V.spawns[1][0].x, 0.0f, V.spawns[1][0].z}, o);
            }
        } else if (bot.role % 3 == 1 && state.roundElapsed < 14.0f && !map.intel.chokes.empty()) {
            // Flank / mid-pressure bot contests learned choke before executing onto site.
            o.goal = map.intel.chokes[bot.role % map.intel.chokes.size()].pos;
        } else {
            o.goal = versusPostNear(map, centre, bot.role, site.radius);
        }
        return o;
    }
    if (B.state == BombState::Planted) {
        // The nearest soldier takes the bomb and the rest cover them; with time short, everyone goes for it.
        const Player* nearest = nullptr;
        float nearestDist = 1e9f;
        for (const Player& m : state.players) {
            if (!m.alive || m.team != p.team) continue;
            const float d = distXZ(m.pos, B.pos);
            if (d < nearestDist) {
                nearestDist = d;
                nearest = &m;
            }
        }
        // Still on the way: keep running, stopping only for enemies close enough to matter (on long streets they would
        // otherwise stand trading shots at range until the bomb goes off).
        const bool onTheWay = distXZ(p.pos, B.pos) > 12.0f;
        if (onTheWay) o.pushPast = VersusBot::kRetakePushPast;
        if (nearest != &p && B.fuse >= 12.0f) {
            if (onTheWay) o.goal = versusPostNear(map, B.pos, bot.role, 5.0f);
            else if (!fight()) versusHoldPost(state, p, versusPostNear(map, B.pos, bot.role, 5.0f), B.pos, o);
            return o;
        }
        const bool safe = !visible || bot.targetDist > 12.0f || B.fuse < 12.0f;
        o.goal = safe || !target ? B.pos : target->pos;
        o.defuse = safe;
        return o;
    }
    bool enemySpottedAtSite = false;
    for (const Player& e : state.players) { // rotate to a site the enemy has been seen at
        if (!e.alive || e.team == p.team || e.spottedTimer <= 0.0f) continue;
        for (int s = 0; s < 2; ++s) {
            if (distXZ(e.pos, Vec3{map.sites[s].x, 0.0f, map.sites[s].z}) < 17.0f) {
                bot.assignedSite = s;
                enemySpottedAtSite = true;
            }
        }
    }
    if (fight()) return o;
    const int sIdx = bot.assignedSite % 2;
    if (!enemySpottedAtSite && bot.role % 3 == 1 && !map.intel.chokes.empty()) {
        const TacticalSpot& ch = map.intel.chokes[bot.role % map.intel.chokes.size()];
        versusHoldPost(state, p, ch.pos, ch.watch, o);
        return o;
    }
    if (!map.intel.holdSite[sIdx].empty()) {
        const TacticalSpot& sp = map.intel.holdSite[sIdx][bot.role % map.intel.holdSite[sIdx].size()];
        versusHoldPost(state, p, sp.pos, sp.watch, o);
        return o;
    }
    const BombSite& site = map.sites[sIdx];
    const Vec3 centre{site.x, site.y, site.z};
    versusHoldPost(state, p, versusPostNear(map, centre, bot.role, site.radius + 2.0f),
                   V.spawns[0].empty() ? centre : Vec3{V.spawns[0][0].x, 0.0f, V.spawns[0][0].z}, o);
    return o;
}

} // namespace us
