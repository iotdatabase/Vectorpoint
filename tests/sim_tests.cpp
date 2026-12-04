#include "skins.h"
#include <windows.h>
#include "map.h"
#include "sim.h"
#include "weapons.h"
#include "level.h"
#include "editor.h"
#include "lightbake.h"
#include "audio_mix.h"
#include "acoustics.h"
#include "ragdoll.h"
#include "detail.h"
#include "props.h"
#include "human.h"
#include "creator.h"
#include "motion.h"
#include "hitreact.h"
#include "operators.h"
#include "net.h"
#include "netgame.h"
#include "gamepad.h"
#include "keybinds.h"
#include <algorithm>
#include <cstring>
#include <cmath>
#include <cstdio>

static const char* testEnv(const char* name) {
#pragma warning(suppress : 4996)
    return std::getenv(name);
}
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <vector>

using namespace us;

static int gFailures = 0;
static int gChecks = 0;

#define CHECK(cond)                                                                 \
    do {                                                                            \
        ++gChecks;                                                                  \
        if (!(cond)) {                                                              \
            ++gFailures;                                                            \
            std::printf("    FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);         \
        }                                                                           \
    } while (0)

static Player& human(GameState& s) { return *humanPlayer(s); }

static Player& firstEnemy(GameState& s) {
    Team mine = human(s).team;
    for (auto& p : s.players) {
        if (p.team != mine) return p;
    }
    return s.players.back();
}

static PlayerInput idle(const Player& p) {
    PlayerInput in;
    in.yaw = p.yaw;
    in.pitch = 0.0f;
    return in;
}

static GameState liveMatch(Team team = Team::T, uint32_t seed = 1) {
    GameState s = createMatch(team, 7, seed);
    s.pauseBots = true;
    s.phase = Phase::Live;
    s.phaseTime = 100.0f;
    s.roundElapsed = 30.0f;
    return s;
}

static void parkEveryoneElse(GameState& s, int keepA, int keepB) {
    float x = 3.0f;
    for (auto& p : s.players) {
        if (p.id == keepA || p.id == keepB) continue;
        p.pos = {x, 0.0f, 3.0f};
        x += 1.2f;
    }
}

static void testMapWalkable() {
    const GameMap& map = getGameMap();
    for (const auto& sp : map.spawnsT) {
        CHECK(!circleHitsWorld(map, sp.x, sp.z, 0.0f, MatchConfig::kStandHeight, MatchConfig::kPlayerRadius));
    }
    for (const auto& sp : map.spawnsCT) {
        CHECK(!circleHitsWorld(map, sp.x, sp.z, 0.0f, MatchConfig::kStandHeight, MatchConfig::kPlayerRadius));
    }
    for (const auto& site : map.sites) {
        CHECK(!circleHitsWorld(map, site.x, site.z, site.y, MatchConfig::kStandHeight, MatchConfig::kPlayerRadius));
        CHECK(std::fabs(sampleTerrainY(map, site.x, site.z) - site.y) < 0.01f);
    }
}

static void testNavReachesBothSites() {
    const GameMap& map = getGameMap();
    Vec3 tSpawn{map.spawnsT[0].x, 0.0f, map.spawnsT[0].z};
    Vec3 ctSpawn{map.spawnsCT[0].x, 0.0f, map.spawnsCT[0].z};
    for (const auto& site : map.sites) {
        Vec3 goal{site.x, site.y, site.z};
        for (const Vec3& from : {tSpawn, ctSpawn}) {
            auto path = findNavPath(map, from, goal);
            CHECK(path.size() >= 2);
            CHECK(!path.empty() && distXZ(path.back(), goal) < 1.5f);
        }
    }
}

static void testWallsStopSprint() {
    GameState s = liveMatch();
    Player& p = human(s);
    p.pos = {3.0f, 0.0f, 20.0f};
    p.vel = {-80.0f, 0.0f, 0.0f};
    tickMatch(s, 0.05f, idle(p));
    CHECK(p.pos.x > 1.35f);
    CHECK(p.pos.x < 10.0f);
}

static void testRunningIsInaccurate() {
    GameState s = liveMatch();
    Player& p = human(s);
    p.primary = WeaponId::Ak47;
    p.activeSlot = WeaponSlot::Primary;
    p.grounded = true;
    p.speed = 0.0f;
    float still = computeWeaponSpread(p);
    p.speed = getWeaponSpec(WeaponId::Ak47).runSpeed;
    float running = computeWeaponSpread(p);
    CHECK(running > still * 8.0f);
    p.speed = 0.0f;
    p.grounded = false;
    CHECK(computeWeaponSpread(p) > still * 10.0f);
}

static float pitchTo(const Player& shooter, const Player& target, float targetY) {
    Vec3 eye = playerEyePos(shooter);
    float horiz = distXZ(eye, target.pos);
    return std::atan2(targetY - eye.y, horiz);
}

static void testAkHeadshotKillsHelmetedTarget() {
    GameState s = liveMatch();
    Player& p = human(s);
    Player& e = firstEnemy(s);
    parkEveryoneElse(s, p.id, e.id);
    p.pos = {36.0f, 0.0f, 30.0f};
    e.pos = {36.0f, 0.0f, 40.0f};
    e.armor = 100.0f;
    e.helmet = true;
    p.primary = WeaponId::Ak47;
    p.primaryMag = 30;
    p.activeSlot = WeaponSlot::Primary;
    PlayerInput in = idle(p);
    in.yaw = 0.0f;
    in.pitch = pitchTo(p, e, MatchConfig::kStandHeight - MatchConfig::kHeadRadius - 0.02f);
    in.fire = true;
    tickMatch(s, 1.0f / 64.0f, in);
    CHECK(!e.alive);
    CHECK(p.kills == 1);
    CHECK(p.money == MatchConfig::kStartMoney + getWeaponSpec(WeaponId::Ak47).killReward);
}

static void testArmorSoaksBodyShots() {
    GameState s = liveMatch();
    Player& p = human(s);
    Player& e = firstEnemy(s);
    parkEveryoneElse(s, p.id, e.id);
    p.pos = {36.0f, 0.0f, 30.0f};
    e.pos = {36.0f, 0.0f, 37.0f};
    p.primary = WeaponId::M4A4;
    p.primaryMag = 30;
    p.activeSlot = WeaponSlot::Primary;
    PlayerInput in = idle(p);
    in.yaw = 0.0f;
    in.pitch = pitchTo(p, e, 1.05f);
    in.fire = true;

    e.armor = 0.0f;
    tickMatch(s, 1.0f / 64.0f, in);
    float open = 100.0f - e.health;
    CHECK(open > 25.0f);

    e.health = 100.0f;
    e.armor = 100.0f;
    p.shootCooldown = 0.0f;
    p.aimPunchPitch = p.aimPunchYaw = 0.0f;
    p.recoilShots = 0;
    p.fireLatch = false;
    tickMatch(s, 1.0f / 64.0f, in);
    float armored = 100.0f - e.health;
    CHECK(armored > 5.0f);
    CHECK(armored < open - 5.0f);
    CHECK(e.armor < 100.0f);
}

static float singleShotDamage(float aimY, float armor) {
    GameState s = liveMatch();
    Player& p = human(s);
    Player& e = firstEnemy(s);
    parkEveryoneElse(s, p.id, e.id);
    p.pos = {36.0f, 0.0f, 30.0f};
    e.pos = {36.0f, 0.0f, 37.0f};
    e.armor = armor;
    e.helmet = false;
    p.primary = WeaponId::M4A4;
    p.primaryMag = 30;
    p.activeSlot = WeaponSlot::Primary;
    PlayerInput in = idle(p);
    in.yaw = 0.0f;
    in.pitch = pitchTo(p, e, aimY);
    in.fire = true;
    tickMatch(s, 1.0f / 64.0f, in);
    return 100.0f - e.health;
}

static void testHitGroups() {
    float legs = singleShotDamage(0.45f, 0.0f);
    float stomach = singleShotDamage(0.98f, 0.0f);
    float chest = singleShotDamage(1.30f, 0.0f);
    CHECK(legs > 0.0f);
    CHECK(legs < chest);
    CHECK(chest < stomach);
    CHECK(std::fabs(stomach / chest - 1.25f) < 0.02f);
    CHECK(std::fabs(legs / chest - 0.75f) < 0.02f);
    // Kevlar doesn't cover the legs.
    CHECK(std::fabs(singleShotDamage(0.45f, 100.0f) - legs) < 0.01f);
    CHECK(singleShotDamage(1.30f, 100.0f) < chest - 3.0f);
}

static void testDuckTransition() {
    GameState s = liveMatch();
    Player& p = human(s);
    PlayerInput in = idle(p);
    in.crouch = true;
    float standEye = playerEyePos(p).y;
    for (int i = 0; i < 6; ++i) tickMatch(s, 1.0f / 64.0f, in);  // ~0.09 s
    CHECK(p.duck > 0.3f && p.duck < 0.65f);
    CHECK(playerEyePos(p).y < standEye && playerEyePos(p).y > standEye - 0.5f);
    for (int i = 0; i < 12; ++i) tickMatch(s, 1.0f / 64.0f, in);
    CHECK(p.duck == 1.0f);
    CHECK(p.crouch);
    in.crouch = false;
    for (int i = 0; i < 16; ++i) tickMatch(s, 1.0f / 64.0f, in);
    CHECK(p.duck == 0.0f);
}

static void testJumpStaminaAndCrouchJump() {
    GameState s = liveMatch();
    Player& p = human(s);
    p.pos = {36.0f, 0.0f, 30.0f};
    PlayerInput in = idle(p);
    in.jump = true;
    tickMatch(s, 1.0f / 64.0f, in);
    float firstJump = p.vel.y;
    CHECK(!p.grounded && firstJump > 5.0f);
    in.jump = false;
    for (int i = 0; i < 200 && !p.grounded; ++i) tickMatch(s, 1.0f / 64.0f, in);
    CHECK(p.grounded);
    CHECK(p.stamina > 20.0f);
    in.jump = true;
    tickMatch(s, 1.0f / 64.0f, in);
    CHECK(!p.grounded && p.vel.y < firstJump - 0.3f);

    // Ducking mid-air tucks the legs: the feet rise immediately.
    in.jump = false;
    float before = p.pos.y;
    in.crouch = true;
    tickMatch(s, 1.0f / 64.0f, in);
    CHECK(p.airDucked);
    CHECK(p.pos.y > before + 0.2f);
}

static void testAirStrafeGainsSpeed() {
    GameState s = liveMatch();
    Player& p = human(s);
    p.pos = {36.0f, 6.0f, 28.0f};
    p.grounded = false;
    p.yaw = 0.0f;
    p.vel = {0.0f, 0.0f, 4.0f};
    PlayerInput in = idle(p);
    in.strafe = 1.0f;
    for (int i = 0; i < 24; ++i) {
        in.yaw += 0.035f;
        tickMatch(s, 1.0f / 64.0f, in);
    }
    CHECK(!p.grounded);
    CHECK(std::hypot(p.vel.x, p.vel.z) > 4.6f);

    // Holding the strafe key without turning can't add speed past the air cap.
    GameState s2 = liveMatch();
    Player& q = human(s2);
    q.pos = {36.0f, 6.0f, 28.0f};
    q.grounded = false;
    q.vel = {0.0f, 0.0f, 0.0f};
    PlayerInput in2 = idle(q);
    in2.forward = 1.0f;
    for (int i = 0; i < 24; ++i) tickMatch(s2, 1.0f / 64.0f, in2);
    CHECK(std::hypot(q.vel.x, q.vel.z) < MatchConfig::kAirWishCap + 0.05f);
}

static void testWallStopsBullet() {
    GameState s = liveMatch();
    Player& p = human(s);
    Player& e = firstEnemy(s);
    parkEveryoneElse(s, p.id, e.id);
    p.pos = {23.0f, 0.0f, 10.0f}; // south of the West building
    e.pos = {23.0f, 0.0f, 38.5f}; // inside lower tunnels, wall in between
    p.primary = WeaponId::Awp;
    p.primaryMag = 5;
    p.activeSlot = WeaponSlot::Primary;
    p.scopeLevel = 1;
    PlayerInput in = idle(p);
    in.yaw = 0.0f;
    in.pitch = pitchTo(p, e, 1.1f);
    in.fire = true;
    tickMatch(s, 1.0f / 64.0f, in);
    CHECK(e.health == 100.0f);
}

static void testScopedAwpOneShotsBody() {
    GameState s = liveMatch();
    Player& p = human(s);
    Player& e = firstEnemy(s);
    parkEveryoneElse(s, p.id, e.id);
    p.pos = {36.0f, 0.0f, 20.0f};
    e.pos = {36.0f, 0.0f, 45.0f};
    e.armor = 100.0f;
    p.primary = WeaponId::Awp;
    p.primaryMag = 5;
    p.activeSlot = WeaponSlot::Primary;
    p.scopeLevel = 1;
    PlayerInput in = idle(p);
    in.yaw = 0.0f;
    in.pitch = pitchTo(p, e, 1.1f);
    in.fire = true;
    tickMatch(s, 1.0f / 64.0f, in);
    CHECK(!e.alive);
    CHECK(p.scopeLevel == 0);
}

// The guns in play: the two rifles the user added (the M4 and the custom AR-15) and the pistol slot. Every Counter-Strike
// weapon model is gone.
static void testUserGunsArsenal() {
    CHECK(sizeof(kArsenalGuns) / sizeof(kArsenalGuns[0]) == 12);
    CHECK(inArsenal(WeaponId::M4A4) && inArsenal(WeaponId::Sg553) && inArsenal(WeaponId::SilverStrike) && inArsenal(WeaponId::UspS) && inArsenal(WeaponId::Cv9k));
    CHECK(inArsenal(WeaponId::Glock18) && inArsenal(WeaponId::P250) && inArsenal(WeaponId::Deagle));
    CHECK(inArsenal(WeaponId::M4A1S) && inArsenal(WeaponId::Mp9) && inArsenal(WeaponId::Mac10) && inArsenal(WeaponId::Awp));
    CHECK(!inArsenal(WeaponId::Scar20) && !inArsenal(WeaponId::Ar15));
    for (WeaponId w : kArsenalGuns) CHECK(weaponAllowedForTeam(w, Team::T) && weaponAllowedForTeam(w, Team::CT));
    const WeaponSpec& m4 = getWeaponSpec(WeaponId::M4A4);
    CHECK(std::string(m4.name) == "M4" && m4.automatic && m4.magSize == 30 && !m4.silenced);
    CHECK(ownSights(WeaponId::M4A4) && canAimDownSights(m4) && !m4.hasScope); // right mouse aims down its iron sights

    // Its model (tools/wpnbuild.cpp) is on disk: the magazine and charging handle as joints, the grip, sights and port marked.
    std::string dir;
    for (const char* d : {"models@weapons@models@m4@", "..@models@weapons@models@m4@"}) {
        std::string t(d);
        for (char& c : t)
            if (c == '@') c = '\\';
        if (std::ifstream(t + "m4.gltf")) {
            dir = t;
            break;
        }
    }
    CHECK(!dir.empty());
    std::ifstream f(dir + "m4.gltf");
    std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    for (const char* w : {"\"magazine\"", "\"charging_handle\"", "\"weapon_hand_r\"", "\"iron_rear\"", "\"iron_front\"", "\"shell_eject\"",
                          "m4_window.png", "\"BLEND\""})
        CHECK(text.find(w) != std::string::npos);
    // Verify Phase 3 Blender-authored handgun & tactical knife glTF models (skin joints + markers on disk).
    {
        const std::string wroot = dir + ".." + std::string(1, '\\');
        for (const char* pName : {"pistol_tac", "pistol_comp", "deagle"}) {
            std::ifstream pf(wroot + pName + "\\" + pName + ".gltf");
            CHECK(static_cast<bool>(pf));
            std::string pt((std::istreambuf_iterator<char>(pf)), std::istreambuf_iterator<char>());
            for (const char* tok : {"\"slide\"", "\"magazine\"", "\"weapon_hand_r\"", "\"iron_rear\"", "\"iron_front\"", "\"shell_eject\""})
                CHECK(pt.find(tok) != std::string::npos);
        }
        std::ifstream kf(wroot + "knife_tac\\knife_tac.gltf");
        CHECK(static_cast<bool>(kf));
        std::string kt((std::istreambuf_iterator<char>(kf)), std::istreambuf_iterator<char>());
        CHECK(kt.find("\"weapon_hand_r\"") != std::string::npos);
    }
    CHECK(static_cast<bool>(std::ifstream(dir + "m4.bin")) && static_cast<bool>(std::ifstream(dir + "m4_catch.png")));
    // The sights: the rear aperture (found by casting rays through it) and the front post's tip on one line along the
    // bore, about 68 mm above it as on a real M4, 45 cm apart.
    auto markerAt = [&](const char* name, float* xyz) {
        size_t at = text.find(std::string("\"") + name + "\"");
        if (at == std::string::npos || (at = text.find('[', at)) == std::string::npos) return false;
#pragma warning(suppress : 4996)
        return std::sscanf(text.c_str() + at, "[ %f , %f , %f", &xyz[0], &xyz[1], &xyz[2]) == 3;
    };
    float rear[3]{}, front[3]{}, hand[3]{};
    CHECK(markerAt("iron_rear", rear) && markerAt("iron_front", front) && markerAt("weapon_hand_r", hand));
    CHECK(std::fabs(rear[0] - front[0]) < 1e-4f && std::fabs(rear[0]) < 0.001f);
    CHECK(std::fabs(rear[1] - front[1]) < 0.001f && rear[1] > 0.060f && rear[1] < 0.075f && front[2] - rear[2] > 0.40f);
    CHECK(hand[1] < -0.06f && hand[1] > -0.13f && hand[2] < rear[2]); // under the receiver, behind the rear sight
    // Loadout finishes (material extras from tools/wpnbuild.cpp): receiver, handguard, magazine, grip, stock, the irons and
    // the flash hider take one; the rounds and magazine window keep their own look. -1: material or flag missing.
    auto finishOf = [](const std::string& gl, const std::string& mat) {
        size_t at = gl.find("\"name\": \"" + mat + "\"");
        if (at == std::string::npos) return -1;
        size_t next = gl.find("\"name\"", at + 8), f = gl.find("\"finish\": ", at);
        if (f == std::string::npos || (next != std::string::npos && f > next)) return -1;
        return gl.compare(f + 10, 4, "true") == 0 ? 1 : 0;
    };
    for (const char* m : {"m4_catch", "m4_barrel", "m4_base", "m4_grip", "m4_stock", "m4_sight", "m4_flashhider"})
        CHECK(finishOf(text, m) == 1);
    for (const char* m : {"m4_bullets", "m4_window"}) CHECK(finishOf(text, m) == 0);
    CHECK(text.find("\"finishRef\"") != std::string::npos && text.find("\"finishRefPaint\"") != std::string::npos);

    // The custom AR-15 aims through its ACOG: the eyepiece and objective glass marked (and drawn as coated glass), on the
    // bore line about 8 cm above it, the objective ahead of the eyepiece.
    const WeaponSpec& ar = getWeaponSpec(WeaponId::Sg553);
    CHECK(std::string(ar.name) == "Custom AR-15" && ar.automatic && ar.magSize == 30 && hasRedDot(ar) && !ownSights(WeaponId::Sg553));
    {
        std::string adir = dir + ".." + std::string(1, '\\') + "ar15c" + std::string(1, '\\');
        std::ifstream af(adir + "ar15c.gltf");
        CHECK(static_cast<bool>(af));
        std::string at((std::istreambuf_iterator<char>(af)), std::istreambuf_iterator<char>());
        for (const char* w : {"\"magazine\"", "\"charging_handle\"", "\"weapon_hand_r\"", "\"scope_rear\"", "\"scope_front\"",
                              "ar15c_lens_rear", "ar15c_lens_front", "\"shell_eject\""})
            CHECK(at.find(w) != std::string::npos);
        // The rifle's own textures and the ACOG's housing take a finish; the ACOG's glass, the inside of its eyepiece and
        // objective (with the rings round the glass), the GPS on the stock and the rounds do not.
        CHECK(finishOf(at, "ar15c_ar15_1") == 1 && finishOf(at, "ar15c_ar_15_2") == 1 && finishOf(at, "ar15c_optic.001") == 1);
        for (const char* m : {"ar15c_gps", "ar15c_bullets", "ar15c_lens_rear", "ar15c_lens_front", "ar15c_glass", "ar15c_optic.001_inner"})
            CHECK(finishOf(at, m) == 0);
        // Aiming through it magnifies 4x (an ACOG TA31).
        CHECK(std::fabs(std::tan(kAcogFovDeg * 0.5f * kPi / 180.0f) / std::tan(45.0f * kPi / 180.0f) - 0.25f) < 0.002f);
        std::swap(text, at);
        float eye[3]{}, obj[3]{};
        CHECK(markerAt("scope_rear", eye) && markerAt("scope_front", obj));
        CHECK(std::fabs(eye[0]) < 0.002f && eye[1] > 0.06f && eye[1] < 0.10f && obj[2] > eye[2] + 0.10f);
        std::swap(text, at);
    }

    // Every converted gun carries its surface maps: a normal map and an occlusion / roughness / metal map.
    CHECK(text.find("\"normalTexture\"") != std::string::npos && text.find("\"metallicRoughnessTexture\"") != std::string::npos);

    // Original Tactical M4 (suppressed, holo, foregrip), Silver Strike (suppressed, tactical scope), MP7 (irons) and Fennec .45 (suppressed, holo).
    {
        const WeaponSpec& tac = getWeaponSpec(WeaponId::M4A1S);
        const WeaponSpec& ss  = getWeaponSpec(WeaponId::SilverStrike);
        const WeaponSpec& mp7 = getWeaponSpec(WeaponId::Mp9);
        const WeaponSpec& fen = getWeaponSpec(WeaponId::Mac10);
        CHECK(std::string(tac.name) == "Tactical M4" && tac.silenced && tac.magSize == 30 && tac.category == WeaponCategory::Rifle);
        CHECK(std::string(ss.name) == "Silver Strike" && ss.silenced && ss.magSize == 30 && ss.category == WeaponCategory::Rifle);
        CHECK(inArsenal(WeaponId::SilverStrike));
        CHECK(std::string(mp7.name) == "MP7" && !mp7.silenced && mp7.category == WeaponCategory::SMG);
        CHECK(std::string(fen.name) == "Fennec .45" && fen.silenced && fen.category == WeaponCategory::SMG && fen.cycleTime < mp7.cycleTime);
        for (WeaponId w : {WeaponId::M4A1S, WeaponId::SilverStrike, WeaponId::Mp9, WeaponId::Mac10})
            CHECK(ownSights(w) && canAimDownSights(getWeaponSpec(w)));
        struct Gun {
            const char* key;
            std::vector<const char*> marks, finish, keep;
        };
        const Gun guns[] = {
            // Original Tactical M4: built-in suppressor, holographic sight, foregrip, and full PBR finish support.
            {"tacm4", {"optic_rear", "optic_front", "optic_lens_edge", "optic_holo", "foregrip_top", "foregrip_bottom"},
             {"body", "upper", "handguard", "magazine", "pistolgrip", "stock", "ironsight", "holo", "silencer", "foregrip", "laser"},
             {"ammo", "glass"}},
            // Silver Strike Estoc: suppressed tactical carbine with built-in enclosed tube scope & translucent magazine.
            {"silver_strike", {"optic_rear", "optic_front", "optic_lens_edge", "muzzle_tip", "rail_under", "rail_side"},
             {"ss_receiver", "ss_handguard", "ss_optics_ctrl"},
             {"bullets", "lens_rear", "lens_front"}},
            {"mp7", {"iron_rear", "iron_front"}, {"lower", "upper", "mag", "stock", "sights", "muzzle", "frontcap", "mount"}, {}},
            {"fennec", {"optic_rear", "optic_front", "optic_lens_edge", "optic_holo"},
             {"receiver", "handguard", "stock", "drum", "holo", "suppressor", "foregrip", "irons", "adapter", "buffer", "railcap",
              "grip", "flashlight"},
             {"rounds", "inner2", "glass"}},
        };
        for (const Gun& g : guns) {
            std::string gdir = dir + ".." + std::string(1, '\\') + g.key + std::string(1, '\\');
            std::ifstream gf(gdir + g.key + ".gltf");
            if (!gf) { // a checkout without these converted models skips them
                std::printf("         %s: model not on this machine, skipped\n", g.key);
                continue;
            }
            std::string gt((std::istreambuf_iterator<char>(gf)), std::istreambuf_iterator<char>());
            for (const char* w : {"\"magazine\"", "\"weapon_hand_r\"", "\"shell_eject\"", "\"normalTexture\"", "\"metallicRoughnessTexture\""})
                CHECK(gt.find(w) != std::string::npos);
            for (const char* m : g.marks) CHECK(gt.find(std::string("\"") + m + "\"") != std::string::npos);
            for (const char* m : g.finish) CHECK(finishOf(gt, std::string(g.key) + "_" + m) == 1);
            for (const char* m : g.keep) CHECK(finishOf(gt, std::string(g.key) + "_" + m) == 0);
            // The firing grip under the receiver, the sights above the bore on its line.
            std::swap(text, gt);
            float hr[3]{}, sr[3]{}, sf[3]{};
            const bool holo = g.marks[0] == std::string("optic_rear");
            CHECK(markerAt("weapon_hand_r", hr) && markerAt(holo ? "optic_rear" : "iron_rear", sr) && markerAt(holo ? "optic_front" : "iron_front", sf));
            CHECK(hr[1] < 0.01f && hr[1] > -0.13f);
            CHECK(sr[1] > 0.04f && sr[1] < 0.18f && std::fabs(sr[0]) < 0.003f && sf[2] > sr[2]);
            CHECK(std::fabs(sr[1] - sf[1]) < (holo ? 0.001f : 0.002f));
            std::swap(text, gt);
        }
    }

    // The sniper rifle: a bolt action that aims through its own scope (eyepiece and objective on the bore line, lenses
    // drawn as coated glass); the round and trigger keep their look under a finish, the rest - scope and bolt too - takes it.
    {
        const WeaponSpec& sn = getWeaponSpec(WeaponId::Awp);
        CHECK(std::string(sn.name) == "Sniper Rifle" && sn.hasScope && boltAction(sn) && sn.category == WeaponCategory::Sniper);
        std::string sdir = dir + ".." + std::string(1, '\\') + "sniper" + std::string(1, '\\');
        std::ifstream sf(sdir + "sniper.gltf");
        if (!sf) {
            std::printf("         sniper: model not on this machine, skipped\n");
        } else {
            std::string st((std::istreambuf_iterator<char>(sf)), std::istreambuf_iterator<char>());
            for (const char* w : {"\"magazine\"", "\"charging_handle\"", "\"weapon_hand_r\"", "\"scope_rear\"", "\"scope_front\"",
                                  "sniper_lens_rear", "sniper_lens_front", "\"normalTexture\""})
                CHECK(st.find(w) != std::string::npos);
            for (const char* m : {"sniper_body", "sniper_scope", "sniper_bolt"}) CHECK(finishOf(st, m) == 1);
            for (const char* m : {"sniper_round", "sniper_trigger", "sniper_lens_rear", "sniper_lens_front", "sniper_scope_inner"})
                CHECK(finishOf(st, m) == 0);
            std::swap(text, st);
            float eye[3]{}, obj[3]{}, hand[3]{};
            CHECK(markerAt("scope_rear", eye) && markerAt("scope_front", obj) && markerAt("weapon_hand_r", hand));
            CHECK(std::fabs(eye[0]) < 0.003f && eye[1] > 0.04f && eye[1] < 0.08f && obj[2] > eye[2] + 0.25f);
            CHECK(hand[1] < -0.05f && hand[2] < eye[2] + 0.05f);
            std::swap(text, st);
        }
    }

    // No Counter-Strike weapon models are left in the project.
    for (const char* gone : {"cyrex@m4a1s.gltf", "knife@knife_default_ct@weapon_knife_default_ct.gltf", "grenade@hegrenade@weapon_hegrenade.gltf",
                             "c4@weapon_c4.gltf", "defuser@defuser.gltf"}) {
        std::string g(gone);
        for (char& c : g)
            if (c == '@') c = '\\';
        CHECK(!std::ifstream(dir + ".." + std::string(1, '\\') + g));
    }
}

// The centred hold's hip crosshair sits kHipAimDropDeg under the middle of the screen, and hip shots go along it
// (PlayerInput::hipAimDrop); aiming down the sights brings the aim point back to the middle; bots (0) are unchanged.
static void testHipAimDrop() {
    auto shotPitch = [](float drop, bool aim) {
        GameState s = liveMatch();
        Player& p = human(s);
        parkEveryoneElse(s, p.id, -1);
        p.pos = {36.0f, 0.0f, 30.0f};
        p.primary = WeaponId::M4A4;
        p.primaryMag = 30;
        p.activeSlot = WeaponSlot::Primary;
        p.scopeLevel = aim ? 1 : 0;
        PlayerInput in = idle(p);
        in.yaw = 0.0f;
        in.pitch = 0.0f;
        in.hipAimDrop = drop;
        tickMatch(s, 1.0f / 64.0f, in); // settle the angles
        in.fire = true;
        s.events.clear();
        tickMatch(s, 1.0f / 64.0f, in);
        for (const SimEvent& e : s.events)
            if (e.kind == SimEventKind::Shot) {
                Vec3 d = e.endPos - e.pos;
                return std::asin(std::clamp(d.y / std::max(1e-4f, length(d)), -1.0f, 1.0f));
            }
        return 99.0f;
    };
    const float drop = kHipAimDropDeg * kPi / 180.0f;
    CHECK(kHipAimDropDeg > 1.0f && kHipAimDropDeg < 6.0f);
    CHECK(std::fabs(shotPitch(0.0f, false)) < 0.012f);
    CHECK(std::fabs(shotPitch(drop, false) + drop) < 0.012f);
    CHECK(std::fabs(shotPitch(drop, true)) < 0.012f);
}

// Image wraps (skins.h): the skin numbers that mean a wrap, and the coats.
static void testWrapSkins() {
    CHECK(!isWrapSkin(0) && !isWrapSkin(kSkinCount - 1) && kSkinCount <= kWrapSkinBase);
    CHECK(isWrapSkin(kWrapSkinBase) && isWrapSkin(kWrapSkinBase + kMaxWraps - 1) && !isWrapSkin(kWrapSkinBase + kMaxWraps));
    CHECK(isWrapSkin(kWrapEditSkin) && kWrapSkinBase + kMaxWraps <= 255);
    CHECK(wrapRoughness(0) < wrapRoughness(1) && wrapRoughness(1) < wrapRoughness(2));
    CHECK(wrapClearCoat(0) > wrapClearCoat(1) && wrapClearCoat(1) > wrapClearCoat(2) && wrapClearCoat(2) == 0.0f);
    for (int i = 0; i < kSkinCount; ++i) CHECK(skinRoughness(kWeaponSkins[i]) >= 0.12f && skinRoughness(kWeaponSkins[i]) <= 0.85f);
    CHECK(skinRoughness(kWeaponSkins[skinByName("Gold")]) < skinRoughness(kWeaponSkins[skinByName("Desert Tan")]));
    WeaponWrap defWrap;
    CHECK(defWrap.brightness >= 0.20f && defWrap.brightness <= 1.0f);
}

static void testSprayClimbs() {
    GameState s = liveMatch();
    Player& p = human(s);
    parkEveryoneElse(s, p.id, -1);
    p.pos = {36.0f, 0.0f, 30.0f};
    p.primary = WeaponId::Ak47;
    p.primaryMag = 30;
    p.activeSlot = WeaponSlot::Primary;
    PlayerInput in = idle(p);
    in.yaw = 0.0f;
    in.fire = true;
    for (int i = 0; i < 64; ++i) tickMatch(s, 1.0f / 64.0f, in);
    CHECK(p.primaryMag <= 21);
    CHECK(p.aimPunchPitch > 0.025f);
    in.fire = false;
    for (int i = 0; i < 128; ++i) tickMatch(s, 1.0f / 64.0f, in);
    CHECK(p.aimPunchPitch < 0.01f);
    CHECK(p.recoilShots == 0);
}

static void plantAt(GameState& s, Player& p, float x, float y, float z) {
    p.pos = {x, y, z};
    p.hasC4 = true;
    s.bomb.state = BombState::Carried;
    s.bomb.carrierId = p.id;
    PlayerInput in = idle(p);
    in.use = true;
    for (float t = 0.0f; t < MatchConfig::kPlantTime + 0.3f; t += 1.0f / 64.0f) {
        tickMatch(s, 1.0f / 64.0f, in);
    }
}

static void testPlantOutsideSiteFails() {
    GameState s = liveMatch();
    Player& p = human(s);
    plantAt(s, p, 36.0f, 0.0f, 20.0f);
    CHECK(s.bomb.state == BombState::Carried);
    CHECK(s.scoreT == 0);
}

static void testPlantAndDetonate() {
    const GameMap& map = getGameMap();
    for (const auto& site : map.sites) {
        GameState s = liveMatch();
        Player& p = human(s);
        plantAt(s, p, site.x, site.y, site.z);
        CHECK(s.bomb.state == BombState::Planted);
        CHECK(s.bomb.siteLabel == site.label);
        CHECK(p.money == MatchConfig::kStartMoney + MatchConfig::kPlantPlayerBonus);
        for (auto& o : s.players) {
            if (o.team == Team::T) o.alive = false;
        }
        s.bomb.fuse = 0.02f;
        tickMatch(s, 0.05f, idle(p));
        CHECK(s.phase == Phase::Post);
        CHECK(s.scoreT == 1);
        CHECK(!s.roundHistory.empty() && s.roundHistory.back().reason == RoundEndReason::BombExploded);
    }
}

static void testDefuseWithKit() {
    const GameMap& map = getGameMap();
    GameState s = liveMatch(Team::CT);
    Player& p = human(s);
    const auto& site = map.sites[0];
    p.pos = {site.x, site.y, site.z};
    p.defuseKit = true;
    s.bomb = BombInfo{};
    s.bomb.state = BombState::Planted;
    s.bomb.pos = {site.x + 0.5f, site.y, site.z};
    s.bomb.fuse = 40.0f;
    PlayerInput in = idle(p);
    in.use = true;
    for (float t = 0.0f; t < MatchConfig::kDefuseKitTime - 0.5f; t += 1.0f / 64.0f) tickMatch(s, 1.0f / 64.0f, in);
    CHECK(s.phase == Phase::Live);
    for (float t = 0.0f; t < 1.0f; t += 1.0f / 64.0f) tickMatch(s, 1.0f / 64.0f, in);
    CHECK(s.phase == Phase::Post);
    CHECK(s.scoreCT == 1);
    CHECK(s.roundHistory.back().reason == RoundEndReason::BombDefused);
}

static void testTimeRunsOutForCT() {
    GameState s = liveMatch();
    s.phaseTime = 0.02f;
    tickMatch(s, 0.05f, idle(human(s)));
    CHECK(s.scoreCT == 1);
    CHECK(s.roundHistory.back().reason == RoundEndReason::TimeExpired);
}

static void testDeathStripsLoadoutAndDropsGun() {
    GameState s = liveMatch();
    Player& p = human(s);
    Player& e = firstEnemy(s);
    parkEveryoneElse(s, p.id, e.id);
    e.pos = {36.0f, 0.0f, 30.0f};
    p.pos = {36.0f, 0.0f, 40.0f};
    p.primary = WeaponId::Ak47;
    p.primaryMag = 30;
    p.armor = 100.0f;
    p.helmet = true;
    e.primary = WeaponId::Awp;
    e.primaryMag = 5;
    e.activeSlot = WeaponSlot::Primary;
    e.scopeLevel = 1;
    // Let the enemy fire with manual input by swapping who is human.
    p.human = false;
    e.human = true;
    PlayerInput in = idle(e);
    in.yaw = 0.0f;
    in.pitch = pitchTo(e, p, MatchConfig::kStandHeight - MatchConfig::kHeadRadius - 0.02f);
    in.fire = true;
    tickMatch(s, 1.0f / 64.0f, in);
    CHECK(!p.alive);
    bool akOnFloor = false;
    for (const auto& d : s.drops) akOnFloor = akOnFloor || d.weapon == WeaponId::Ak47;
    CHECK(akOnFloor);
    p.human = true;
    e.human = false;

    s.phaseTime = 0.01f;
    tickMatch(s, 0.05f, idle(p));
    s.phaseTime = 0.01f;
    tickMatch(s, 0.05f, idle(p));
    CHECK(s.phase == Phase::Freeze);
    CHECK(p.alive);
    CHECK(p.primary == WeaponId::None);
    CHECK(p.secondary == WeaponId::UspS); // the only pistol in play, on both sides
    CHECK(p.armor == 0.0f);
    CHECK(s.drops.empty());
}

static void testEconomyLossBonusLadder() {
    GameState s = createMatch(Team::T, 7, 3);
    s.pauseBots = true;
    int expected[] = {1900, 2400, 2900, 3400, 3400};
    for (int round = 0; round < 5; ++round) {
        for (auto& p : s.players) p.money = 0;
        s.phase = Phase::Live;
        s.phaseTime = 0.01f;
        for (auto& p : s.players) if (p.team == Team::T) p.alive = false;
        tickMatch(s, 0.05f, idle(human(s)));
        CHECK(s.phase == Phase::Post);
        CHECK(human(s).money == expected[round]);
        s.phaseTime = 0.01f;
        tickMatch(s, 0.05f, idle(human(s)));
    }
}

static void testBuyWindowAndZone() {
    GameState s = createMatch(Team::CT, 7, 5);
    s.pauseBots = true;
    Player& p = human(s);
    p.money = 5000;
    CHECK(tryBuyWeapon(s, p, WeaponId::M4A1S));
    CHECK(!tryBuyWeapon(s, p, WeaponId::Ak47));
    CHECK(tryBuyGear(s, p, 2));
    CHECK(p.helmet && p.armor == 100.0f);
    CHECK(tryBuyGear(s, p, 3));
    CHECK(p.money == 5000 - 2900 - 1000 - 400);
    CHECK(trySellWeapon(s, p, WeaponId::M4A1S));
    CHECK(p.money == 5000 - 1000 - 400);

    s.phase = Phase::Live;
    s.roundElapsed = 5.0f;
    CHECK(tryBuyWeapon(s, p, WeaponId::Famas));
    p.pos = {36.0f, 0.0f, 30.0f};
    CHECK(!tryBuyWeapon(s, p, WeaponId::Mp9));
    p.pos = {getGameMap().spawnsCT[0].x, 0.0f, getGameMap().spawnsCT[0].z};
    s.roundElapsed = MatchConfig::kBuyTime + 1.0f;
    CHECK(!tryBuyWeapon(s, p, WeaponId::Mp9));
}

static void testHalftimeSwap() {
    GameState s = createMatch(Team::T, 7, 9);
    s.pauseBots = true;
    s.phase = Phase::Post;
    s.phaseTime = 0.01f;
    s.scoreT = 4;
    s.scoreCT = 2;
    human(s).primary = WeaponId::Ak47;
    tickMatch(s, 0.05f, idle(human(s)));
    CHECK(s.halftimeDone);
    CHECK(human(s).team == Team::CT);
    CHECK(s.scoreCT == 4 && s.scoreT == 2);
    CHECK(human(s).primary == WeaponId::None);
    CHECK(human(s).secondary == WeaponId::UspS);
    CHECK(human(s).money == MatchConfig::kStartMoney);
}

static void testSmokeBlocksSight() {
    std::vector<SmokeCloud> smokes{{{36.0f, 1.2f, 35.0f}, 3.8f, 10.0f, 18.0f}};
    CHECK(sightBlockedBySmoke({36.0f, 1.6f, 28.0f}, {36.0f, 1.6f, 42.0f}, smokes));
    CHECK(!sightBlockedBySmoke({30.0f, 1.6f, 28.0f}, {30.0f, 1.6f, 42.0f}, smokes));
}

static void testHeGrenadeDamages() {
    GameState s = liveMatch();
    Player& p = human(s);
    Player& e = firstEnemy(s);
    parkEveryoneElse(s, p.id, e.id);
    p.pos = {36.0f, 0.0f, 30.0f};
    e.pos = {36.0f, 0.0f, 38.0f};
    p.grenades = {WeaponId::HeGrenade};
    p.activeSlot = WeaponSlot::Grenade;
    PlayerInput in = idle(p);
    in.yaw = 0.0f;
    in.pitch = 0.0f;
    in.altFire = true; // underhand lob
    tickMatch(s, 1.0f / 64.0f, in);
    in.altFire = false;
    for (int i = 0; i < 64 * 3; ++i) tickMatch(s, 1.0f / 64.0f, in);
    CHECK(s.grenades.empty());
    CHECK(e.health < 100.0f);
}

static void testFullBotMatchFinishes() {
    for (Team team : {Team::T, Team::CT}) {
        GameState s = createMatch(team, 7, team == Team::T ? 42u : 77u);
        s.autopilotHuman = true;
        int bombRounds = 0;
        float simTime = 0.0f;
        const float dt = 1.0f / 64.0f;
        int lastRound = 0;
        bool sane = true;
        while (s.phase != Phase::MatchOver && simTime < 60.0f * 45.0f) {
            Player& h = human(s);
            PlayerInput in = idle(h);
            tickMatch(s, dt, in);
            s.events.clear();
            simTime += dt;
            if (s.round != lastRound) {
                lastRound = s.round;
                if (s.bombPlantedThisRound) ++bombRounds;
            }
            if (s.bomb.state == BombState::Planted && s.phase == Phase::Live && s.bombPlantedThisRound) {
                bombRounds = std::max(bombRounds, 1);
            }
            for (const auto& p : s.players) {
                if (!std::isfinite(p.pos.x) || !std::isfinite(p.pos.z) || p.pos.x < 1.0f || p.pos.x > 71.0f ||
                    p.pos.z < 1.0f || p.pos.z > 83.0f || p.pos.y < -0.01f || p.pos.y > 4.3f) { // highest top: A double stack 3.15 m, plus a jump
                    if (sane)
                        std::printf("    out of bounds: player %d at (%.2f, %.2f, %.2f) round %d, %.1fs into it\n", p.id, p.pos.x,
                                    p.pos.y, p.pos.z, s.round, s.roundElapsed);
                    sane = false;
                }
            }
        }
        int reasons[6] = {};
        for (const auto& r : s.roundHistory) reasons[static_cast<int>(r.reason)]++;
        std::printf("    %s side: %d-%d (T-CT) after %d rounds, %.0fs simulated | elim T:%d CT:%d bomb:%d defuse:%d time:%d\n",
                    team == Team::T ? "T" : "CT", s.scoreT, s.scoreCT, static_cast<int>(s.roundHistory.size()), simTime,
                    reasons[static_cast<int>(RoundEndReason::TEliminated)], reasons[static_cast<int>(RoundEndReason::CTEliminated)],
                    reasons[static_cast<int>(RoundEndReason::BombExploded)], reasons[static_cast<int>(RoundEndReason::BombDefused)],
                    reasons[static_cast<int>(RoundEndReason::TimeExpired)]);
        CHECK(sane);
        CHECK(s.phase == Phase::MatchOver);
        int kills = 0;
        for (const auto& p : s.players) kills += p.kills;
        CHECK(kills > 20);
        int decided = 0;
        for (const auto& r : s.roundHistory) {
            if (r.reason != RoundEndReason::TimeExpired) ++decided;
        }
        CHECK(decided * 2 > static_cast<int>(s.roundHistory.size()));
    }
}

static void testSideBalance() {
    int sideWins[2] = {};
    int reasons[6] = {};
    const float dt = 1.0f / 64.0f;
    for (uint32_t seed = 100; seed < 108; ++seed) {
        GameState s = createMatch(seed % 2 ? Team::CT : Team::T, 7, seed);
        s.autopilotHuman = true;
        float simTime = 0.0f;
        while (s.phase != Phase::MatchOver && simTime < 60.0f * 45.0f) {
            tickMatch(s, dt, idle(human(s)));
            s.events.clear();
            simTime += dt;
        }
        for (const auto& r : s.roundHistory) {
            sideWins[r.winner == Team::T ? 0 : 1]++;
            reasons[static_cast<int>(r.reason)]++;
        }
    }
    int total = sideWins[0] + sideWins[1];
    std::printf("    8 matches, %d rounds: T side won %d (%.0f%%), CT side won %d | elim T:%d CT:%d bomb:%d defuse:%d time:%d\n",
                total, sideWins[0], 100.0f * sideWins[0] / std::max(1, total), sideWins[1],
                reasons[static_cast<int>(RoundEndReason::TEliminated)], reasons[static_cast<int>(RoundEndReason::CTEliminated)],
                reasons[static_cast<int>(RoundEndReason::BombExploded)], reasons[static_cast<int>(RoundEndReason::BombDefused)],
                reasons[static_cast<int>(RoundEndReason::TimeExpired)]);
    CHECK(sideWins[0] * 4 >= total);
    CHECK(sideWins[1] * 4 >= total);
}

static int countSlot(WeaponSlot slot) { // among the guns in play
    int n = 0;
    for (WeaponId w : kArsenalGuns)
        if (getWeaponSpec(w).slot == slot) ++n;
    return n;
}

static void testFreeArsenal() {
    GameState s = liveMatch(Team::CT);
    enableFreeArsenal(s);
    Player& p = human(s);
    int money = p.money;
    CHECK(p.arsenal);
    // Every player carries ONLY their 1 chosen rifle, 1 chosen handgun, knife, and grenades.
    CHECK(p.ownedPrimaries.size() == 1 && p.ownedSecondaries.size() == 1 && p.hasKnife);
    // The player starts with the M4 in hand, on either side.
    CHECK(p.primary == WeaponId::M4A1S && p.secondary == WeaponId::UspS && p.activeSlot == WeaponSlot::Primary);
    CHECK(p.primaryMag == getWeaponSpec(WeaponId::M4A4).magSize);
    CHECK(p.grenades.size() == 3 && p.grenades[0] == WeaponId::HeGrenade && p.grenades[1] == WeaponId::Flashbang &&
          p.grenades[2] == WeaponId::SmokeGrenade);
    CHECK(p.helmet && p.armor >= 100.0f && p.defuseKit);
    CHECK(countSlot(WeaponSlot::Primary) == 8 && countSlot(WeaponSlot::Secondary) == 4);
    int kinds = 0;
    bool seen[static_cast<int>(WeaponId::Count)] = {};
    for (const Player& o : s.players) {
        // Everyone carries exactly 1 primary rifle, 1 handgun, knife, and their grenades.
        CHECK(o.arsenal && inArsenal(o.primary) && getWeaponSpec(o.primary).slot == WeaponSlot::Primary);
        CHECK(inArsenal(o.secondary) && getWeaponSpec(o.secondary).slot == WeaponSlot::Secondary);
        CHECK(o.ownedPrimaries.size() == 1 && o.ownedSecondaries.size() == 1);
        CHECK(o.grenades.size() == (o.human ? 3u : 2u) && o.hasKnife);
        if (!o.human && !seen[static_cast<int>(o.primary)]) {
            seen[static_cast<int>(o.primary)] = true;
            ++kinds;
        }
    }
    CHECK(kinds >= 4);
    {
        GameState t = liveMatch(Team::T);
        enableFreeArsenal(t);
        CHECK(human(t).primary == WeaponId::M4A1S && human(t).ownedPrimaries.size() == 1 && human(t).ownedSecondaries.size() == 1);
        // Dying does not lose it: the next round starts with it again.
        human(t).alive = false;
        human(t).primary = WeaponId::None;
        t.phase = Phase::Post;
        t.phaseTime = 0.0f;
        for (int i = 0; i < 4 && t.phase != Phase::Freeze; ++i) tickMatch(t, 1.0f / 64.0f, idle(human(t)));
        CHECK(t.phase == Phase::Freeze && human(t).alive && human(t).primary == WeaponId::M4A1S);
    }
    {
        // The weapon menu (B, or the main menu's pick at match start): the chosen rifle and handgun replace their single
        // slots and come back after a death. Works any time while alive - nothing is bought.
        GameState t = liveMatch(Team::T);
        enableFreeArsenal(t);
        int cash = human(t).money;
        CHECK(tryBuyWeapon(t, human(t), WeaponId::Sg553));
        CHECK(tryBuyWeapon(t, human(t), WeaponId::Deagle));
        CHECK(human(t).loadoutPrimary == WeaponId::Sg553 && human(t).primary == WeaponId::Sg553);
        CHECK(human(t).loadoutSecondary == WeaponId::Deagle && human(t).secondary == WeaponId::Deagle);
        CHECK(human(t).ownedPrimaries.size() == 1 && human(t).ownedSecondaries.size() == 1 && human(t).money == cash);
        t.roundElapsed = 100.0f;
        CHECK(!canPlayerBuy(t, human(t)) && canChooseWeapons(t, human(t)));
        human(t).alive = false;
        human(t).primary = WeaponId::None;
        human(t).secondary = WeaponId::None;
        CHECK(!canChooseWeapons(t, human(t)));
        t.phase = Phase::Post;
        t.phaseTime = 0.0f;
        for (int i = 0; i < 4 && t.phase != Phase::Freeze; ++i) tickMatch(t, 1.0f / 64.0f, idle(human(t)));
        CHECK(t.phase == Phase::Freeze && human(t).alive && human(t).primary == WeaponId::Sg553 &&
              human(t).secondary == WeaponId::Deagle);
        CHECK(human(t).armor >= 100.0f && human(t).helmet && human(t).grenades.size() == 3); // armour is never bought
        CHECK(human(t).ownedPrimaries.size() == 1 && human(t).ownedSecondaries.size() == 1);
        // Without the free arsenal the menu is the buy menu: only while buying is allowed.
        GameState b = liveMatch(Team::T);
        b.roundElapsed = 100.0f;
        CHECK(!canChooseWeapons(b, human(b)));
    }

    // Pressing 1 again keeps the single chosen rifle (does not cycle through unchosen rifles).
    p.primaryMag = 7;
    PlayerInput in = idle(p);
    in.selectSlot = 1;
    tickMatch(s, 1.0f / 64.0f, in);
    CHECK(p.primary == WeaponId::M4A1S && p.primaryMag == 7 && p.ownedPrimaries.size() == 1);

    {   // A Strike match started with the menu's pick: only that rifle and chosen handgun are carried.
        GameState g = createStrikeMatch(1, 4u);
        enableFreeArsenal(g);
        CHECK(tryBuyWeapon(g, human(g), WeaponId::P250));
        CHECK(tryBuyWeapon(g, human(g), WeaponId::M4A1S));
        for (int i = 0; i < 64 * 5; ++i) tickMatch(g, 1.0f / 64.0f, idle(human(g)));
        CHECK(human(g).primary == WeaponId::M4A1S && human(g).secondary == WeaponId::P250 &&
              human(g).activeSlot == WeaponSlot::Primary &&
              human(g).ownedPrimaries.size() == 1 && human(g).ownedSecondaries.size() == 1);
        createMatch(Team::T, 7, 1u); // (classic team names back)
    }

    // Switching by gun name only selects guns the player actually carries (chosen rifle or chosen handgun).
    in = idle(p);
    in.selectGun = WeaponId::Awp; // not carried!
    tickMatch(s, 1.0f / 64.0f, in);
    CHECK(p.primary == WeaponId::M4A1S && p.activeSlot == WeaponSlot::Primary);
    in = idle(p);
    in.selectSlot = 3;
    tickMatch(s, 1.0f / 64.0f, in);
    CHECK(p.activeSlot == WeaponSlot::Knife);
    in = idle(p);
    in.selectGun = WeaponId::UspS;
    tickMatch(s, 1.0f / 64.0f, in);
    CHECK(p.activeWeapon() == WeaponId::UspS && p.activeSlot == WeaponSlot::Secondary);
    in = idle(p);
    in.selectGun = WeaponId::M4A1S;
    tickMatch(s, 1.0f / 64.0f, in);
    CHECK(p.activeWeapon() == WeaponId::M4A1S && p.activeSlot == WeaponSlot::Primary);

    // Taking a new rifle in the loadout window replaces the single rifle slot (never hoards multiple rifles).
    CHECK(tryBuyWeapon(s, p, WeaponId::Sg553));
    CHECK(p.primary == WeaponId::Sg553 && p.ownedPrimaries.size() == 1 && p.ownedSecondaries.size() == 1);
    CHECK(p.money == money);

    // Dropping the single rifle leaves the primary slot empty and automatically switches to the chosen handgun.
    in = idle(p);
    in.drop = true;
    tickMatch(s, 1.0f / 64.0f, in);
    CHECK(p.ownedPrimaries.empty() && p.primary == WeaponId::None && p.activeSlot == WeaponSlot::Secondary &&
          p.activeWeapon() == WeaponId::UspS);
    CHECK(!s.drops.empty());
}

// Changing weapons is quick: the wheel's next weapon (or a number key's) can fire kWeaponSwitchTime after the switch,
// not before.
static void testQuickWeaponSwitch() {
    const float dt = 1.0f / 64.0f;
    CHECK(kWeaponSwitchTime >= 0.08f && kWeaponSwitchTime <= 0.2f);
    GameState s = liveMatch();
    Player& p = human(s);
    parkEveryoneElse(s, p.id, -1);
    p.pos = {36.0f, 0.0f, 30.0f};
    p.primary = WeaponId::M4A4;
    p.primaryMag = 30;
    p.secondary = WeaponId::UspS;
    p.secondaryMag = 12;
    p.activeSlot = WeaponSlot::Primary;
    p.shootCooldown = 0.0f;
    PlayerInput in = idle(p);
    in.selectSlot = 2;
    tickMatch(s, dt, in);
    CHECK(p.activeSlot == WeaponSlot::Secondary && p.shootCooldown > 0.0f && p.shootCooldown <= kWeaponSwitchTime);
    auto shots = [&](int ticks) {
        int n = 0;
        for (int i = 0; i < ticks; ++i) {
            PlayerInput f = idle(p);
            f.fire = (i % 2) == 0; // a semi-automatic pistol: press, release
            s.events.clear();
            tickMatch(s, dt, f);
            for (const SimEvent& e : s.events) n += e.kind == SimEventKind::Shot ? 1 : 0;
        }
        return n;
    };
    const int early = static_cast<int>(kWeaponSwitchTime / dt) - 3;
    CHECK(shots(early) == 0);  // still coming up
    CHECK(shots(12) >= 1);     // ready a moment later
}

// Shift sprints, otherwise the player walks; the gun is down while sprinting and takes a moment to come up.
static void testSprintAndWalk() {
    const float dt = 1.0f / 64.0f;
    auto planar = [](const Player& q) { return std::hypot(q.vel.x, q.vel.z); };
    auto run = [&](GameState& g, PlayerInput in, float secs) {
        for (float t = 0.0f; t < secs; t += dt) {
            in.yaw = human(g).yaw;
            tickMatch(g, dt, in);
            g.events.clear();
        }
    };
    const float m4 = getWeaponSpec(WeaponId::M4A4).runSpeed;
    {
        GameState s = liveMatch(Team::CT);
        enableFreeArsenal(s);
        Player& p = human(s);
        PlayerInput in = idle(p);
        in.forward = 1.0f;
        run(s, in, 0.8f);
        std::printf("    walk %.2f m/s, ", planar(p));
        CHECK(!p.sprinting && std::fabs(planar(p) - m4 * kWalkSpeedMul) < 0.15f);
        in.sprint = true;
        run(s, in, 0.6f);
        std::printf("sprint %.2f m/s\n", planar(p));
        CHECK(p.sprinting && std::fabs(planar(p) - m4 * kSprintSpeedMul) < 0.2f);
        CHECK(planar(p) > 2.4f * m4 * kWalkSpeedMul);

        // Firing while sprinting ends the sprint; the shot waits until the gun is up.
        const int mag = p.primaryMag;
        in.fire = true;
        run(s, in, dt);
        CHECK(!p.sprinting && p.sprintRecover > 0.0f && p.primaryMag == mag);
        run(s, in, kSprintOutTime + 0.05f);
        CHECK(p.primaryMag < mag);
    }
    {
        // No sprint backwards, crouched or aiming.
        GameState s = liveMatch(Team::CT);
        enableFreeArsenal(s);
        Player& p = human(s);
        PlayerInput in = idle(p);
        in.forward = -1.0f;
        in.sprint = true;
        run(s, in, 0.3f);
        CHECK(!p.sprinting);
        in.forward = 1.0f;
        in.crouch = true;
        run(s, in, 0.3f);
        CHECK(!p.sprinting);
        in.crouch = false;
        run(s, in, 0.5f);
        CHECK(p.sprinting);
        p.scopeLevel = 1;
        run(s, in, dt);
        CHECK(!p.sprinting);
    }
    {
        // Bots sprint between places.
        GameState s = createMatch(Team::T, 7, 9u);
        s.autopilotHuman = true;
        bool sawSprint = false;
        for (float t = 0.0f; t < 30.0f && !sawSprint; t += dt) {
            tickMatch(s, dt, idle(human(s)));
            s.events.clear();
            for (const Player& q : s.players) sawSprint = sawSprint || (q.alive && q.sprinting && planar(q) > 5.0f);
        }
        CHECK(sawSprint);
    }
    {
        // Each grenade is its own stop: choosing the smoke while holding the HE takes the smoke out (it used to step
        // past it back to the HE).
        GameState s = liveMatch(Team::CT);
        enableFreeArsenal(s);
        Player& p = human(s);
        PlayerInput in = idle(p);
        in.selectGrenade = WeaponId::HeGrenade;
        tickMatch(s, dt, in);
        CHECK(p.activeWeapon() == WeaponId::HeGrenade);
        in.selectGrenade = WeaponId::SmokeGrenade;
        tickMatch(s, dt, in);
        CHECK(p.activeWeapon() == WeaponId::SmokeGrenade);
        in.selectGrenade = WeaponId::None;
        in.selectSlot = 4; // 4 again: wraps directly from smoke back to HE
        tickMatch(s, dt, in);
        CHECK(p.activeWeapon() == WeaponId::HeGrenade);
    }
}

// Weapon skins (loadout window): the factory finish first, unique names that read back, colours in range.
static void testWeaponSkins() {
    CHECK(kSkinCount >= 10 && kWeaponSkins[0].pattern == 0 && std::string(kWeaponSkins[0].name) == "Factory");
    bool ok = true;
    for (int i = 0; i < kSkinCount; ++i) {
        const WeaponSkin& k = kWeaponSkins[i];
        ok = ok && skinByName(k.name) == i && k.pattern <= 5 && k.metal >= 0.0f && k.metal <= 1.0f;
        for (int c = 0; c < 4; ++c)
            for (int ch = 0; ch < 3; ++ch) ok = ok && k.c[c][ch] >= 0.0f && k.c[c][ch] <= 1.0f;
        if (k.pattern >= 2 && k.pattern <= 4) ok = ok && k.scale > 1.0f; // patterns need a size
    }
    CHECK(ok);
    CHECK(skinByName("No such finish") == -1 && clampSkin(99) == 0 && clampSkin(-3) == 0);
    // Players carry a finish per gun; it is cosmetic, so a new player starts with the factory finish everywhere.
    Player p;
    bool factory = true;
    for (uint8_t v : p.weaponSkin) factory = factory && v == 0;
    CHECK(factory);
}

static void testRedDotAimDownSights() {
    GameState s = liveMatch();
    Player& p = human(s);
    p.primary = WeaponId::Ak47;
    p.primaryMag = 30;
    p.activeSlot = WeaponSlot::Primary;
    p.grounded = true;
    p.speed = 0.0f;
    CHECK(hasRedDot(getWeaponSpec(WeaponId::Ak47)));
    CHECK(!hasRedDot(getWeaponSpec(WeaponId::Awp)));
    float hip = computeWeaponSpread(p);

    PlayerInput in = idle(p);
    in.altFire = true;
    tickMatch(s, 1.0f / 64.0f, in);
    CHECK(p.scopeLevel == 1);
    p.speed = 0.0f;
    p.grounded = true;
    CHECK(computeWeaponSpread(p) < hip * 0.7f);

    // Holding the button does not flicker; a second click lowers the sights.
    tickMatch(s, 1.0f / 64.0f, in);
    CHECK(p.scopeLevel == 1);
    tickMatch(s, 1.0f / 64.0f, idle(p));
    tickMatch(s, 1.0f / 64.0f, in);
    CHECK(p.scopeLevel == 0);

    // Quick peek: holding past a tap and releasing lowers the scope again.
    tickMatch(s, 1.0f / 64.0f, idle(p));
    for (int i = 0; i < 32; ++i) tickMatch(s, 1.0f / 64.0f, in); // 0.5 s held
    CHECK(p.scopeLevel == 1);
    tickMatch(s, 1.0f / 64.0f, idle(p));
    CHECK(p.scopeLevel == 0);

    // With hold mode switched off the same long press just toggles.
    PlayerInput toggleOnly = in;
    toggleOnly.aimHold = false;
    PlayerInput release = idle(p);
    release.aimHold = false;
    for (int i = 0; i < 32; ++i) tickMatch(s, 1.0f / 64.0f, toggleOnly);
    tickMatch(s, 1.0f / 64.0f, release);
    CHECK(p.scopeLevel == 1);
}

static void testLevelFileRoundTrip() {
    LevelData a = makeStarterLevel();
    a.name = "roundtrip test";
    Brush st;
    st.type = BrushType::Stairs;
    st.mat = SurfaceMat::DevGrey;
    st.mn = {5, 0, 5};
    st.mx = {7, 2, 9};
    st.dir = RiseDir::NegX;
    st.group = 3;
    a.brushes.push_back(st);
    std::string path = "build\\roundtrip_test.lvl";
    std::string err;
    CHECK(saveLevelFile(path, a, &err));
    LevelData b;
    CHECK(loadLevelFile(path, b, &err));
    CHECK(b.name == a.name);
    CHECK(b.brushes.size() == a.brushes.size());
    CHECK(b.spawnsT.size() == a.spawnsT.size() && b.spawnsCT.size() == a.spawnsCT.size());
    CHECK(b.hasSite[0] && b.hasSite[1]);
    CHECK(std::fabs(b.width - a.width) < 1e-3f && b.ground == a.ground);
    const Brush& bs = b.brushes.back();
    CHECK(bs.type == BrushType::Stairs && bs.dir == RiseDir::NegX && bs.group == 3 && bs.mat == SurfaceMat::DevGrey);
    CHECK(std::fabs(bs.mx.y - 2.0f) < 1e-3f);
    CHECK(std::fabs(b.spawnsCT[0].yaw - a.spawnsCT[0].yaw) < 0.01f);
    CHECK(validateLevel(b).empty());
    LevelData empty;
    CHECK(validateLevel(empty).size() == 4);
    std::remove(path.c_str());
}

static void testStairsAreClimbableAndSolid() {
    LevelData L;
    L.width = L.depth = 20.0f;
    Brush st;
    st.type = BrushType::Stairs;
    st.mn = {5, 0, 5};
    st.mx = {7, 2, 9};
    st.dir = RiseDir::PosZ;
    L.brushes.push_back(st);
    GameMap m = buildGameMap(L);
    CHECK(m.boxes.size() == 8); // 2 m rise in 0.25 m steps
    // Walking up the middle: every step is within step height of the previous one, ending on top.
    float y = 0.0f;
    bool climbable = true;
    for (float z = 4.5f; z <= 9.2f; z += 0.05f) {
        float sup = sampleSupportY(m, 6.0f, z, MatchConfig::kPlayerRadius, y);
        if (sup < y - 1e-3f && z < 9.0f) climbable = false;
        y = std::max(y, sup);
    }
    CHECK(climbable);
    CHECK(std::fabs(y - 2.0f) < 1e-3f);
    // The side of the tall end blocks someone standing on the floor beside it.
    CHECK(circleHitsWorld(m, 7.3f, 8.6f, 0.0f, MatchConfig::kStandHeight, MatchConfig::kPlayerRadius));
    // Nav sees the steps as terrain (the floor rises along them).
    CHECK(sampleTerrainY(m, 6.0f, 8.8f) > 1.7f);
}

// The editor's Road tool where roads meet: a crossing and a T-junction come out as one surface (nothing doubled to
// flicker), with each road's sidewalks opened where the other's asphalt runs.
static void testRoadJunctions() {
    auto overlapping = [](const std::vector<Brush>& bs) {
        int n = 0;
        for (size_t i = 0; i < bs.size(); ++i)
            for (size_t j = i + 1; j < bs.size(); ++j) {
                const Brush &a = bs[i], &b = bs[j];
                if (std::min(a.mx.x, b.mx.x) - std::max(a.mn.x, b.mn.x) > 1e-3f && std::min(a.mx.z, b.mx.z) - std::max(a.mn.z, b.mn.z) > 1e-3f &&
                    std::min(a.mx.y, b.mx.y) - std::max(a.mn.y, b.mn.y) > 1e-4f)
                    ++n;
            }
        return n;
    };
    auto under = [](const std::vector<Brush>& bs, float x, float z, SurfaceMat m) { // how many of that surface at (x, z)
        int n = 0;
        for (const Brush& b : bs) n += b.mat == m && x > b.mn.x && x < b.mx.x && z > b.mn.z && z < b.mx.z;
        return n;
    };
    auto area = [](const std::vector<Brush>& bs, SurfaceMat m) {
        float a = 0.0f;
        for (const Brush& b : bs) a += b.mat == m ? (b.mx.x - b.mn.x) * (b.mx.z - b.mn.z) : 0.0f;
        return a;
    };
    // A crossing: along x at z 20, then along z at x 20 laid across it.
    std::vector<Brush> level = roadBrushes(true, 0.0f, 40.0f, 20.0f, 0.0f);
    CHECK(overlapping(level) == 0);
    std::vector<Brush> road = roadBrushes(false, 0.0f, 40.0f, 20.0f, 0.0f);
    joinRoads(level, road);
    level.insert(level.end(), road.begin(), road.end());
    CHECK(overlapping(level) == 0);
    CHECK(std::fabs(area(level, SurfaceMat::Asphalt) - (2 * 40.0f * 7.0f - 49.0f)) < 0.01f);
    CHECK(under(level, 20.0f, 20.0f, SurfaceMat::Asphalt) == 1 && under(level, 20.0f, 20.0f, SurfaceMat::Sidewalk) == 0);
    CHECK(under(level, 20.0f, 15.25f, SurfaceMat::Asphalt) == 1 && under(level, 20.0f, 15.25f, SurfaceMat::Sidewalk) == 0); // through the first one's sidewalk
    CHECK(under(level, 15.25f, 20.0f, SurfaceMat::Asphalt) == 1 && under(level, 15.25f, 20.0f, SurfaceMat::Sidewalk) == 0); // and the second's
    CHECK(under(level, 15.25f, 15.25f, SurfaceMat::Sidewalk) == 1);                                                        // a corner, once
    CHECK(under(level, 20.0f, 20.0f, SurfaceMat::LineYellow) == 0 && under(level, 16.8f, 20.0f, SurfaceMat::LineWhite) == 0);
    CHECK(under(level, 5.0f, 16.825f, SurfaceMat::LineWhite) == 1 && under(level, 20.0f, 5.0f, SurfaceMat::Sidewalk) == 0);
    // A T-junction: a side street from the first road's middle going north at x 34.
    road = roadBrushes(false, 20.0f, 40.0f, 34.0f, 0.0f);
    joinRoads(level, road);
    level.insert(level.end(), road.begin(), road.end());
    CHECK(overlapping(level) == 0);
    CHECK(under(level, 34.0f, 24.75f, SurfaceMat::Asphalt) == 1 && under(level, 34.0f, 24.75f, SurfaceMat::Sidewalk) == 0);
    CHECK(under(level, 34.0f, 15.25f, SurfaceMat::Sidewalk) == 1); // the far side's sidewalk stays
    CHECK(under(level, 34.0f, 30.0f, SurfaceMat::Asphalt) == 1);
    // Drawn again exactly over a road: nothing more is laid.
    road = roadBrushes(true, 0.0f, 40.0f, 20.0f, 0.0f);
    const size_t before = level.size();
    joinRoads(level, road);
    CHECK(road.empty() && level.size() == before);
}

static void testEditorPlacesAndUndoes() {
    LevelEditor ed;
    size_t before = ed.level().brushes.size();
    ed.setTool(EdTool::Box);
    // Look straight down from above the middle so the centre of the view hits the floor.
    ed.camPos = {24.0f, 20.0f, 30.0f};
    ed.camYaw = 0.0f;
    ed.camPitch = -1.5f;
    LevelEditor::Keys k;
    ed.update(0.016f, k, 640.0f, 360.0f, 1280, 720);
    CHECK(ed.cursorValid());
    ed.mouseDown(640.0f, 360.0f, false, false);
    ed.mouseUp(640.0f, 360.0f);
    CHECK(ed.level().brushes.size() == before + 1);
    CHECK(ed.level().brushes.back().kind == BoxKind::Crate);
    ed.undo();
    CHECK(ed.level().brushes.size() == before);
    ed.redo();
    CHECK(ed.level().brushes.size() == before + 1);
    // A room is four walls (one with a doorway: two pieces and a lintel) and a ceiling, grouped.
    ed.setTool(EdTool::Room);
    ed.camPos = {24.0f, 30.0f, 10.0f};
    ed.update(0.016f, k, 640.0f, 360.0f, 1280, 720);
    ed.mouseDown(640.0f, 360.0f, false, false);
    ed.mouseUp(640.0f, 360.0f);
    CHECK(ed.level().brushes.size() == before + 1 + 7);
    CHECK(ed.level().brushes.back().group > 0);
    CHECK(validateLevel(ed.level()).empty());
}

static void testDevTestroomPlaysToTheEnd() {
    LevelData L;
    std::string err;
    bool ok = loadLevelFile(levelsDirectory() + "vp_testroom.lvl", L, &err);
    CHECK(ok);
    if (!ok) {
        std::printf("    %s\n", err.c_str());
        return;
    }
    CHECK(validateLevel(L).empty());
    setActiveMap(buildGameMap(L));
    const GameMap& m = getGameMap();
    for (const auto& sp : m.spawnsT) CHECK(!circleHitsWorld(m, sp.x, sp.z, sp.y, MatchConfig::kStandHeight, MatchConfig::kPlayerRadius));
    for (const auto& sp : m.spawnsCT) CHECK(!circleHitsWorld(m, sp.x, sp.z, sp.y, MatchConfig::kStandHeight, MatchConfig::kPlayerRadius));
    for (const auto& site : m.sites) {
        for (const auto& sp : m.spawnsT) CHECK(findNavPath(m, {sp.x, sp.y, sp.z}, {site.x, site.y, site.z}).size() > 1);
        for (const auto& sp : m.spawnsCT) CHECK(findNavPath(m, {sp.x, sp.y, sp.z}, {site.x, site.y, site.z}).size() > 1);
    }
    GameState s = createMatch(Team::T, 7, 9001u);
    s.autopilotHuman = true;
    const float dt = 1.0f / 64.0f;
    float simTime = 0.0f;
    bool sane = true;
    while (s.phase != Phase::MatchOver && simTime < 60.0f * 45.0f) {
        tickMatch(s, dt, idle(human(s)));
        s.events.clear();
        simTime += dt;
        for (const auto& p : s.players)
            if (!std::isfinite(p.pos.x) || p.pos.x < 0.5f || p.pos.x > m.width - 0.5f || p.pos.z < 0.5f || p.pos.z > m.depth - 0.5f ||
                p.pos.y < -0.01f || p.pos.y > 4.0f)
                sane = false;
    }
    int kills = 0, planted = 0;
    for (const auto& p : s.players) kills += p.kills;
    for (const auto& r : s.roundHistory)
        if (r.reason == RoundEndReason::BombExploded || r.reason == RoundEndReason::BombDefused) ++planted;
    std::printf("    dev_testroom: %d-%d (T-CT) in %d rounds, %.0fs simulated, %d kills, %d bomb rounds\n", s.scoreT, s.scoreCT,
                static_cast<int>(s.roundHistory.size()), simTime, kills, planted);
    CHECK(sane);
    CHECK(s.phase == Phase::MatchOver);
    CHECK(kills > 20);
    setActiveMap(makeDustyardMap()); // leave the default map active for anything after this
}

// The backrooms (tools/mapbuild.cpp from models/maps/backrooms): the game's map list holds only our own levels, the
// level draws its model and plays on its boxes, every spawn stands clear and reaches both sites, the bake lights its
// closed interior from the ceiling lamps, and a full bot match plays out on it.
// The editor's placeable objects (models/props/catalog.txt from tools/propbuild.cpp): every model is on disk, buildings
// collide as boxes turned with the object, lamps and trees as thin poles, lamps light the street, the rail track is
// walked through, and objects survive saving and loading by name.
static void testPropObjects() {
    const auto& cat = propModels();
    CHECK(cat.size() >= 100);
    std::printf("    objects: %zu in %zu categories\n", cat.size(), propModelCategories().size());
    int missing = 0;
    for (const PropModelDef& d : cat) {
        std::ifstream f(levelsDirectory() + "..\\models\\" + d.path);
        if (!f) ++missing;
        CHECK(d.hi.y > d.lo.y && d.hi.x > d.lo.x && d.hi.z > d.lo.z && std::fabs(d.lo.y) < 0.01f);
    }
    CHECK(missing == 0);
    const int taxi = propModelIndex("car_taxi"), lamp = propModelIndex("street_lamp"), track = propModelIndex("rail_track"),
              office = propModelIndex("downtown_brownstone_office_1");
    CHECK(taxi >= 0 && lamp >= 0 && track >= 0 && office >= 0);
    if (taxi < 0 || lamp < 0 || track < 0 || office < 0) return;
    // A car faces +Z: longer than it is wide; turned a quarter, its box turns with it.
    MapProp car;
    car.type = PropType::Model;
    car.variant = taxi;
    car.x = 10.0f;
    car.z = 20.0f;
    MapBox a = propCollider(car);
    CHECK(a.maxZ - a.minZ > 2.0f * (a.maxX - a.minX) && a.minY == 0.0f && a.maxY > 1.4f && a.maxY < 2.0f);
    car.yaw = kPi * 0.5f;
    MapBox b = propCollider(car);
    CHECK(std::fabs((b.maxX - b.minX) - (a.maxZ - a.minZ)) < 0.01f && std::fabs((b.maxZ - b.minZ) - (a.maxX - a.minX)) < 0.01f);
    // A lamp: a thin cylinder at its foot, and a light up in its head.
    MapProp lp = car;
    lp.variant = lamp;
    lp.yaw = 0.0f;
    MapBox c = propCollider(lp);
    CHECK(c.shape == BoxShape::Cylinder && c.maxX - c.minX < 0.5f && c.maxY > 6.0f);
    MapProp tr = car;
    tr.variant = track;
    CHECK(!propSolid(tr) && propSolid(lp));
    LevelData L = makeStarterLevel();
    L.props.clear();
    L.props.push_back(car);
    L.props.push_back(lp);
    L.props.push_back(tr);
    L.sounds.push_back({AmbientKind::Train, {5.0f, 1.0f, 6.0f}, 40.0f, 0.8f});
    const GameMap m = buildGameMap(L);
    CHECK(m.sounds.size() == 1 && m.sounds[0].kind == AmbientKind::Train);
    int colliders = 0;
    for (const MapBox& x : m.boxes) colliders += x.prop ? 1 : 0;
    CHECK(colliders == 2); // the track has none
    bool lampLight = false;
    for (const MapLight& l : m.lights) lampLight |= std::fabs(l.pos.y - 6.0f) < 1.0f && std::fabs(l.pos.x - lp.x) < 1.5f;
    CHECK(lampLight);
    const std::string path = levelsDirectory() + "cache\\_objects_test.lvl";
    std::string err;
    LevelData back;
    CHECK(saveLevelFile(path, L, &err) && loadLevelFile(path, back, &err));
    std::remove(path.c_str());
    CHECK(back.sounds.size() == 1 && back.sounds[0].kind == AmbientKind::Train && std::fabs(back.sounds[0].radius - 40.0f) < 0.01f &&
          std::fabs(back.sounds[0].volume - 0.8f) < 0.01f);
    CHECK(back.props.size() == 3 && back.props[0].type == PropType::Model && back.props[0].variant == taxi && back.props[1].variant == lamp &&
          std::fabs(back.props[0].yaw - kPi * 0.5f) < 0.01f);
}

// The editor's New map towns: every size with one and two storeys is ready to play (spawns clear, no prop on a spawn),
// both teams reach both sites and each other, the buildings have doors and the streets lamps and cars; and a robots
// match runs on the medium town without anyone leaving the map.
static void testNewMapTowns() {
    for (int size = 0; size < 3; ++size)
        for (int storeys = 1; storeys <= 2; ++storeys) {
            const LevelData L = makeTownLevel(size, storeys, 7u);
            const std::vector<std::string> issues = validateLevel(L);
            for (const std::string& s : issues) std::printf("    town %d/%d: %s\n", size, storeys, s.c_str());
            CHECK(issues.empty());
            int doors = 0, lamps = 0, cars = 0, stairs = 0;
            for (const MapProp& p : L.props) {
                doors += p.type == PropType::Door;
                if (const PropModelDef* d = propModelOf(p)) {
                    lamps += d->lamp;
                    cars += d->category == "Vehicles";
                }
            }
            for (const Brush& b : L.brushes) stairs += b.type == BrushType::Stairs;
            CHECK(doors >= 2 && lamps >= 4 && cars >= 2 && L.spawnsT.size() == 5 && L.spawnsCT.size() == 5);
            CHECK(storeys == 1 ? stairs == 0 : stairs >= 1);
            setActiveMap(buildGameMap(L));
            const GameMap& m = getGameMap();
            for (const auto& sp : m.spawnsT) CHECK(!circleHitsWorld(m, sp.x, sp.z, sp.y, MatchConfig::kStandHeight, MatchConfig::kPlayerRadius));
            for (const auto& sp : m.spawnsCT) CHECK(!circleHitsWorld(m, sp.x, sp.z, sp.y, MatchConfig::kStandHeight, MatchConfig::kPlayerRadius));
            const SpawnPoint& t0 = m.spawnsT[0];
            const SpawnPoint& c0 = m.spawnsCT[0];
            CHECK(findNavPath(m, {t0.x, t0.y, t0.z}, {c0.x, c0.y, c0.z}).size() > 1);
            for (const auto& site : m.sites) {
                const bool fromT = findNavPath(m, {t0.x, t0.y, t0.z}, {site.x, site.y, site.z}).size() > 1;
                const bool fromCT = findNavPath(m, {c0.x, c0.y, c0.z}, {site.x, site.y, site.z}).size() > 1;
                if (!fromT || !fromCT) std::printf("    town %d/%d: site %c at %.1f %.1f %.1f not reached\n", size, storeys, site.label, site.x, site.y, site.z);
                CHECK(fromT && fromCT);
            }
            int doorsWalked = 0; // bots walk through the buildings' doors (both sides reachable)
            for (const MapProp& p : m.props)
                if (p.type == PropType::Door) {
                    const float ax = std::sin(p.yaw), az = std::cos(p.yaw);
                    doorsWalked += findNavPath(m, {t0.x, t0.y, t0.z}, {p.x + ax, p.y + 0.05f, p.z + az}).size() > 1 &&
                                   findNavPath(m, {t0.x, t0.y, t0.z}, {p.x - ax, p.y + 0.05f, p.z - az}).size() > 1;
                }
            if (doorsWalked != doors) std::printf("    town %d/%d: %d of %d doors walked through\n", size, storeys, doorsWalked, doors);
            CHECK(doorsWalked == doors);
            std::printf("    town %s, %d storey%s: %zu brushes, %zu props (%d doors, %d lamps, %d cars), %zu lights\n",
                        size == 0 ? "small" : size == 1 ? "medium" : "large", storeys, storeys > 1 ? "s" : "", L.brushes.size(), L.props.size(),
                        doors, lamps, cars, m.lights.size());
        }
    // A full robots match on the medium town: everyone stays on the map.
    setActiveMap(buildGameMap(makeTownLevel(1, 2, 7u)));
    const GameMap& m = getGameMap();
    GameState s = createStrikeMatch(2, 4242u, false);
    s.autopilotHuman = true;
    const float dt = 1.0f / 64.0f;
    bool sane = true;
    for (float t = 0.0f; t < 120.0f && s.phase != Phase::MatchOver; t += dt) {
        tickMatch(s, dt, idle(human(s)));
        s.events.clear();
        for (const auto& p : s.players)
            if (!std::isfinite(p.pos.x) || p.pos.x < 0.4f || p.pos.x > m.width - 0.4f || p.pos.z < 0.4f || p.pos.z > m.depth - 0.4f ||
                p.pos.y < -0.01f || p.pos.y > 12.0f)
                sane = false;
    }
    CHECK(sane);
    setActiveMap(makeDustyardMap());
}

static void testBackroomsPlaysToTheEnd() {
    bool dust = false, backrooms = false;
    for (const LevelEntry& e : listLevels()) {
        dust |= e.name == "vp_dustyard" || e.path.empty();
        backrooms |= e.name == "vp_backrooms";
    }
    CHECK(!dust && backrooms);
    LevelData L;
    std::string err;
    bool ok = loadLevelFile(levelsDirectory() + "vp_backrooms.lvl", L, &err);
    CHECK(ok);
    if (!ok) {
        std::printf("    %s\n", err.c_str());
        return;
    }
    CHECK(validateLevel(L).empty());
    CHECK(L.model == "maps\\backrooms\\game\\backrooms.gltf");
    {
        std::ifstream mf(levelsDirectory() + "..\\models\\" + L.model);
        CHECK(static_cast<bool>(mf));
    }
    setActiveMap(buildGameMap(L));
    const GameMap& m = getGameMap();
    CHECK(m.visualModel == L.model && m.lights.size() >= 40 && m.spawnsT.size() == 5 && m.spawnsCT.size() == 5);
    for (const auto& sp : m.spawnsT) CHECK(!circleHitsWorld(m, sp.x, sp.z, sp.y, MatchConfig::kStandHeight, MatchConfig::kPlayerRadius));
    for (const auto& sp : m.spawnsCT) CHECK(!circleHitsWorld(m, sp.x, sp.z, sp.y, MatchConfig::kStandHeight, MatchConfig::kPlayerRadius));
    {
        // Its boxes are the model's (marked "model": played on, not drawn); a box added in the editor is drawn over the
        // model, and the mark survives saving and loading.
        int modelBrushes = 0;
        for (const Brush& b : L.brushes) if (b.inModel) ++modelBrushes;
        CHECK(modelBrushes > 0);
        int baseDrawn = 0;
        for (const BakeFace& f : flatLighting(m).faces) baseDrawn += f.inModel ? 0 : 1;
        LevelData added = L;
        Brush extra;
        extra.mn = {10.0f, 0.0f, 10.0f};
        extra.mx = {11.0f, 1.0f, 11.0f};
        added.brushes.push_back(extra);
        const std::string path = levelsDirectory() + "cache\\_inmodel_test.lvl";
        LevelData back;
        CHECK(saveLevelFile(path, added, &err) && loadLevelFile(path, back, &err));
        std::remove(path.c_str());
        CHECK(back.brushes.size() == added.brushes.size() && back.brushes.front().inModel && !back.brushes.back().inModel);
        const GameMap am = buildGameMap(back);
        CHECK(!am.boxes.empty() && !am.boxes.back().inModel && am.boxes.front().inModel);
        int drawn = 0;
        for (const BakeFace& f : flatLighting(am).faces) drawn += f.inModel ? 0 : 1;
        CHECK(drawn == baseDrawn + 5); // the added box's top and four sides (it stands on the floor: no underside)
    }
    for (const auto& site : m.sites) {
        for (const auto& sp : m.spawnsT) CHECK(findNavPath(m, {sp.x, sp.y, sp.z}, {site.x, site.y, site.z}).size() > 1);
        for (const auto& sp : m.spawnsCT) CHECK(findNavPath(m, {sp.x, sp.y, sp.z}, {site.x, site.y, site.z}).size() > 1);
    }
    // Lit by its lamps, not the sun: a floor point in the east hall gets light but no sunlight.
    {
        BakeSettings bs;
        LightBake b = bakeLighting(m, bs);
        Vec3 ind;
        float vis = 1.0f;
        CHECK(b.sample({47.0f, 0.0f, 12.0f}, {0.0f, 1.0f, 0.0f}, ind, vis));
        CHECK(vis < 0.05f && (ind.x + ind.y + ind.z) > 0.05f);
        std::printf("    backrooms bake: %dx%d atlas, %zu lights, %.2f s; hall floor light %.2f, sun %.2f\n", b.atlasW, b.atlasH,
                    m.lights.size(), b.seconds, ind.x + ind.y + ind.z, vis);
    }
    // Jumping under the low ceiling: the head stops under it and the player stays where it jumped (the ceiling once
    // shoved a jumping player sideways out past its edge, outside the map).
    {
        GameState j = createMatch(Team::T, 7, 77u);
        j.phase = Phase::Live;
        Player& p = human(j);
        parkEveryoneElse(j, p.id, -1);
        p.pos = p.prevPos = {47.0f, 0.0f, 14.0f}; // open floor in the east hall
        p.vel = {};
        p.grounded = true;
        float top = 0.0f;
        for (int t = 0; t < 64; ++t) {
            PlayerInput in = idle(p);
            in.jump = t < 2;
            tickMatch(j, 1.0f / 64.0f, in);
            top = std::max(top, p.pos.y);
        }
        CHECK(std::fabs(p.pos.x - 47.0f) < 0.05f && std::fabs(p.pos.z - 14.0f) < 0.05f && p.pos.y < 0.01f);
        CHECK(top > 0.3f && top + MatchConfig::kStandHeight <= 2.67f);
    }
    GameState s = createMatch(Team::T, 7, 4242u);
    s.autopilotHuman = true;
    const float dt = 1.0f / 64.0f;
    float simTime = 0.0f;
    bool sane = true;
    while (s.phase != Phase::MatchOver && simTime < 60.0f * 45.0f) {
        tickMatch(s, dt, idle(human(s)));
        s.events.clear();
        simTime += dt;
        for (const auto& p : s.players)
            if (!std::isfinite(p.pos.x) || p.pos.x < 0.5f || p.pos.x > m.width - 0.5f || p.pos.z < 0.5f || p.pos.z > m.depth - 0.5f ||
                p.pos.y < -0.01f || p.pos.y > 2.6f)
                sane = false;
    }
    int kills = 0, planted = 0;
    for (const auto& p : s.players) kills += p.kills;
    for (const auto& r : s.roundHistory)
        if (r.reason == RoundEndReason::BombExploded || r.reason == RoundEndReason::BombDefused) ++planted;
    std::printf("    backrooms: %d-%d (T-CT) in %d rounds, %.0fs simulated, %d kills, %d bomb rounds\n", s.scoreT, s.scoreCT,
                static_cast<int>(s.roundHistory.size()), simTime, kills, planted);
    CHECK(sane);
    CHECK(s.phase == Phase::MatchOver);
    CHECK(kills > 20);
    setActiveMap(makeDustyardMap()); // leave the test fixture map active for anything after this
}

// Vectorpoint vs Humanoids: teams, stations, batteries, respawns, the flag, and a full AI match on the backrooms.
static void aimInputAt(const Player& p, Vec3 target, PlayerInput& in) {
    const Vec3 d = target - playerEyePos(p);
    in.yaw = std::atan2(d.x, d.z);
    in.pitch = std::atan2(d.y, std::hypot(d.x, d.z));
}

static void benchEveryoneBut(GameState& s, int keepA, int keepB) { // out of the match for good
    for (auto& p : s.players) {
        if (p.id == keepA || p.id == keepB) continue;
        p.alive = false;
        p.respawnTimer = -1.0f;
        p.pos = {2.0f, 0.0f, 2.0f};
    }
}

static int countEvents(const GameState& s, SimEventKind k) {
    int n = 0;
    for (const auto& e : s.events) n += e.kind == k ? 1 : 0;
    return n;
}

// Robot dogs: one of each squad member's three robots, with its own hit shape, gun height and loadout; its body turns to
// its travel while its turret aims.
static void testRobotDogs() {
    {   // off for now: a default match has none
        GameState none = createStrikeMatch(2, 30u);
        for (const Player& p : none.players) CHECK(!p.dog);
    }
    GameState s = createStrikeMatch(2, 31u, true);
    std::vector<const Player*> dogs;
    for (const Player& p : s.players)
        if (p.dog) dogs.push_back(&p);
    CHECK(dogs.size() == 2);
    for (const Player* d : dogs) {
        CHECK(d->team == Team::CT && d->stationId >= 0);
        CHECK(d->name == "Hound" || d->name == "Jackal");
        CHECK(d->primary == WeaponId::M4A4 && d->grenades.empty() && !d->hasKnife);
        CHECK(std::fabs(playerEyePos(*d).y - (d->pos.y + StrikeConfig::kDogEye)) < 1e-4f);
        CHECK(std::fabs(wrapAngle(d->bodyYaw - s.strike.stations[d->stationId].yaw)) < 1e-3f); // docked facing out
    }
    GameState big = createStrikeMatch(4, 32u, true);
    int bigDogs = 0;
    for (const Player& p : big.players) bigDogs += p.dog ? 1 : 0;
    CHECK(bigDogs == 4 && big.players.size() == 16);

    // Hit shape (facing +z): its body is the chest, the gun on its turret the head, under the body the legs; a shot over
    // its back or between its front and back legs misses.
    {
        GameMap empty;
        std::vector<PlayerHitbox> hb{{7, Team::CT, true, 0.0f, 0.0f, 0.0f, StrikeConfig::kDogHeight, 0.0f, true}};
        auto shoot = [&](Vec3 from, Vec3 dir) { return raycastWorld(empty, from, normalize(dir), 5.0f, hb, -1); };
        RayHit body = shoot({2.0f, 0.45f, -0.3f}, {-1.0f, 0.0f, 0.0f});
        CHECK(body.hitPlayer && body.playerId == 7 && body.hitGroup == HitChest);
        RayHit gun = shoot({0.0f, 0.78f, 3.0f}, {0.0f, 0.0f, -1.0f});
        CHECK(gun.hitPlayer && gun.hitGroup == HitHead);
        RayHit leg = shoot({2.0f, 0.2f, 0.3f}, {-1.0f, 0.0f, 0.0f});
        CHECK(leg.hitPlayer && leg.hitGroup == HitLegs);
        CHECK(!shoot({2.0f, 0.95f, -0.3f}, {-1.0f, 0.0f, 0.0f}).hitPlayer);
        CHECK(!shoot({2.0f, 0.2f, -0.02f}, {-1.0f, 0.0f, 0.0f}).hitPlayer);
        // Turned 90 degrees (facing +x) the long body lies across x.
        hb[0].yaw = kPi * 0.5f;
        CHECK(shoot({0.4f, 0.45f, 2.0f}, {0.0f, 0.0f, -1.0f}).hitPlayer);
        CHECK(!shoot({0.0f, 0.45f, 0.4f + 2.0f}, {1.0f, 0.0f, 0.0f}).hitPlayer);
    }

    // In play: the dogs never crouch or jump, and walking their bodies line up with the way they go (or its reverse).
    s.phase = Phase::Live;
    s.phaseTime = StrikeConfig::kMatchTime;
    const float dt = 1.0f / 64.0f;
    int moving = 0, aligned = 0, shots = 0;
    for (int t = 0; t < 64 * 40; ++t) {
        tickMatch(s, dt, PlayerInput{});
        for (const SimEvent& e : s.events)
            if (e.kind == SimEventKind::Shot)
                if (const Player* sh = findPlayer(s, e.sourceId); sh && sh->dog) ++shots;
        s.events.clear();
        for (const Player& p : s.players) {
            if (!p.dog || !p.alive) continue;
            CHECK(p.duck == 0.0f && !p.crouch);
            const float v = std::hypot(p.vel.x, p.vel.z);
            if (v > 1.5f) {
                ++moving;
                const float off = std::fabs(wrapAngle(std::atan2(p.vel.x, p.vel.z) - p.bodyYaw));
                if (off < 0.6f || off > kPi - 0.6f) ++aligned;
            }
        }
    }
    CHECK(moving > 50);
    CHECK(aligned > moving * 7 / 10);
    CHECK(shots > 0); // and their turrets fight
    std::printf("         robot dogs: %d moving samples, %d lined up, %d shots\n", moving, aligned, shots);
}

// Robot tactics: call-outs to nearby robots, cover out of the enemy's sight, flank points off to the target's side, and
// all of it actually happening in AI matches.
static void testRobotTactics() {
    const GameMap& map = getGameMap();
    // Call-outs: a robot fighting the player tells the idle robots closeBy it, not the farOff ones or ones already fighting.
    {
        GameState s = createStrikeMatch(2, 51u);
        s.phase = Phase::Live;
        std::vector<Player*> robots;
        for (Player& p : s.players)
            if (p.team == Team::CT) robots.push_back(&p);
        Player* me = humanPlayer(s);
        CHECK(robots.size() >= 4 && me);
        Player& a = *robots[0];
        Player& closeBy = *robots[1];
        Player& farOff = *robots[2];
        Player& busy = *robots[3];
        closeBy.pos = a.pos + Vec3{6.0f, 0.0f, 0.0f};
        farOff.pos = a.pos + Vec3{40.0f, 0.0f, 0.0f};
        busy.pos = a.pos + Vec3{0.0f, 0.0f, 5.0f};
        for (Player* r : robots) r->bot.threatTimer = 0.0f;
        a.bot.targetId = me->id;
        a.bot.seeTime = 1.0f;
        busy.bot.targetId = me->id;
        busy.bot.seeTime = 0.2f;
        strikeCallouts(s, 1.0f / 64.0f);
        CHECK(closeBy.bot.threatTimer > 3.0f && closeBy.bot.threatId == me->id && distXZ(closeBy.bot.threatPos, me->pos) < 0.01f);
        CHECK(farOff.bot.threatTimer == 0.0f);
        CHECK(busy.bot.threatTimer == 0.0f);
    }
    // Cover and flank points round each robot's station: the enemy six metres in front of it.
    {
        GameState s = createStrikeMatch(4, 52u);
        int coverFound = 0, coverChecked = 0, flankFound = 0, flankChecked = 0;
        for (const Player& r : s.players) {
            if (r.team != Team::CT) continue;
            const ChargeStation& st = s.strike.stations[r.stationId];
            Player enemy = *humanPlayer(s);
            enemy.pos = r.pos + anglesToDir(st.yaw, 0.0f) * 6.0f;
            enemy.pos.y = sampleTerrainY(map, enemy.pos.x, enemy.pos.z);
            if (circleHitsWorld(map, enemy.pos.x, enemy.pos.z, enemy.pos.y + 0.05f, 1.7f, MatchConfig::kPlayerRadius)) continue;
            const Vec3 eye = playerEyePos(enemy);
            Vec3 c;
            ++coverChecked;
            if (strikeFindCover(s, r, eye, c)) {
                ++coverFound;
                CHECK(distXZ(c, eye) > 3.0f && distXZ(c, r.pos) <= 8.6f);            // close by, not on top of it
                CHECK(segmentWalkable(map, r.pos.x, r.pos.z, c.x, c.z, MatchConfig::kPlayerRadius * 0.85f));
            }
            Vec3 f;
            ++flankChecked;
            if (strikeFlankPoint(s, r, enemy, f)) {
                ++flankFound;
                CHECK(!wallBetween(map, f + Vec3{0.0f, MatchConfig::kStandEye, 0.0f}, eye)); // can shoot from there
                const float d = distXZ(f, enemy.pos);
                CHECK(d > 4.0f && d < 10.0f);
                const Vec3 a = normalize(Vec3{r.pos.x - enemy.pos.x, 0.0f, r.pos.z - enemy.pos.z});
                const Vec3 b = normalize(Vec3{f.x - enemy.pos.x, 0.0f, f.z - enemy.pos.z});
                CHECK(dot(a, b) < 0.65f); // a different angle on it (over ~50 degrees round)
            }
        }
        CHECK(coverChecked >= 6 && coverFound * 2 >= coverChecked);
        CHECK(flankChecked >= 6 && flankFound * 2 >= flankChecked);
        std::printf("         tactics: cover found %d of %d, flank points %d of %d\n", coverFound, coverChecked, flankFound,
                    flankChecked);
    }
    // In AI matches the robots really do take cover, flank and answer call-outs - and the matches still play out.
    {
        int coverTicks = 0, flankTicks = 0, alerted = 0, finished = 0;
        for (uint32_t seed : {61u, 62u}) {
            GameState s = createStrikeMatch(3, seed);
            s.autopilotHuman = true;
            enableFreeArsenal(s);
            for (int t = 0; t < 64 * 240 && s.phase != Phase::MatchOver; ++t) {
                tickMatch(s, 1.0f / 64.0f, PlayerInput{});
                s.events.clear();
                for (const Player& p : s.players) {
                    if (p.team != Team::CT || !p.alive) continue;
                    if (p.bot.coverTimer > 0.0f) ++coverTicks;
                    if (p.bot.flankTarget >= 0) ++flankTicks;
                    if (p.bot.threatTimer > 3.9f && p.bot.targetId <= 0) ++alerted;
                }
            }
            finished += s.phase == Phase::MatchOver ? 1 : 0;
        }
        CHECK(coverTicks > 0);
        CHECK(flankTicks > 0);
        CHECK(alerted > 0);
        std::printf("         tactics in play: cover %d ticks, flanking %d ticks, alerted %d ticks, %d of 2 matches over in 4 min\n",
                    coverTicks, flankTicks, alerted, finished);
    }
}

// TEST PLAY: the robots patrol and look but never attack, for walking the map and looking at them.
static void testHoldFire() {
    for (bool hold : {false, true}) {
        GameState s = createStrikeMatch(2, 41u);
        s.enemyHoldFire = hold;
        enableFreeArsenal(s);
        s.phase = Phase::Live;
        s.phaseTime = StrikeConfig::kMatchTime;
        int robotAttacks = 0, squadShots = 0;
        float hurt = 0.0f;
        for (int t = 0; t < 64 * 60; ++t) {
            tickMatch(s, 1.0f / 64.0f, PlayerInput{});
            for (const SimEvent& e : s.events) {
                const Player* src = findPlayer(s, e.sourceId);
                if (!src) continue;
                const bool attack = e.kind == SimEventKind::Shot || e.kind == SimEventKind::GrenadeThrow || e.kind == SimEventKind::KnifeSwing;
                if (attack && src->team == Team::CT) ++robotAttacks;
                if (e.kind == SimEventKind::Shot && src->team == Team::T) ++squadShots;
            }
            s.events.clear();
        }
        for (const Player& p : s.players)
            if (p.team == Team::T) hurt += 100.0f - p.health + p.deaths * 100.0f;
        if (hold) {
            CHECK(robotAttacks == 0);
            CHECK(hurt == 0.0f);
            CHECK(squadShots > 0); // the AI soldier still fights
        } else {
            CHECK(robotAttacks > 0);
        }
        std::printf("         hold fire %s: robot attacks %d, squad shots %d\n", hold ? "on" : "off", robotAttacks, squadShots);
    }
}

static void testStrikeMode() {
    const float dt = 1.0f / 64.0f;
    // Teams: the player and an AI soldier against six robots, each robot with its own charging station.
    {
        GameState s = createStrikeMatch(2, 11u);
        CHECK(s.mode == GameMode::Strike && s.roundsToWin == 1 && s.freeArsenal);
        int us = 0, robots = 0;
        for (const auto& p : s.players) (p.team == Team::T ? us : robots) += 1;
        CHECK(us == 2 && robots == 6 && s.strike.stations.size() == 6 && strikeStationsLeft(s) == 6);
        CHECK(std::string(teamName(Team::T)) == "Vectorpoint" && std::string(teamName(Team::CT)) == "Humanoids");
        const GameMap& m = getGameMap();
        for (const auto& p : s.players) {
            if (p.team != Team::CT) continue;
            CHECK(p.stationId >= 0 && s.strike.stations[p.stationId].robotId == p.id);
            CHECK(p.battery > 0.5f && p.battery <= 1.0f);
            CHECK(!circleHitsWorld(m, p.pos.x, p.pos.z, p.pos.y + 0.05f, MatchConfig::kStandHeight - 0.1f, MatchConfig::kPlayerRadius));
        }
        for (size_t i = 0; i < s.strike.stations.size(); ++i)
            for (size_t j = i + 1; j < s.strike.stations.size(); ++j)
                CHECK(distXZ(s.strike.stations[i].pos, s.strike.stations[j].pos) > 1.5f);
        CHECK(s.strike.shieldUp && s.strike.respawnsLeft == 2 * StrikeConfig::kRespawnsPerMember);
        GameState big = createStrikeMatch(9, 12u); // clamped: 4 members, 12 robots (16 players at most)
        CHECK(big.players.size() == 16 && big.strike.stations.size() == 12);
        GameState classic = createMatch(Team::T, 7, 5u);
        CHECK(std::string(teamName(Team::T)) == "Team A");
    }
    // Gunfire wears a station down: several hits, then it is destroyed (robots' shots do nothing to it).
    {
        GameState s = createStrikeMatch(1, 21u);
        s.phase = Phase::Live;
        s.phaseTime = StrikeConfig::kMatchTime;
        Player& p = human(s);
        ChargeStation& st = s.strike.stations[0];
        benchEveryoneBut(s, p.id, -1);
        const Vec3 f = anglesToDir(st.yaw, 0.0f);
        p.pos = p.prevPos = {st.pos.x + f.x * 5.0f, st.pos.y, st.pos.z + f.z * 5.0f};
        int hits = 0, shots = 0;
        for (int t = 0; t < 64 * 20 && !st.destroyed; ++t) {
            PlayerInput in = idle(p);
            aimInputAt(p, st.pos + Vec3{0.0f, 1.0f, 0.0f}, in);
            in.fire = (t % 16) == 0;
            shots += in.fire ? 1 : 0;
            tickMatch(s, dt, in);
            hits += countEvents(s, SimEventKind::StationHit);
            s.events.clear();
            if (p.primaryMag == 0) p.primaryMag = 30;
        }
        std::printf("    station: destroyed by %d rifle hits (%d shots)\n", hits, shots);
        CHECK(st.destroyed && hits >= 15 && hits <= 40 && strikeStationsLeft(s) == 2 && s.strike.shieldUp);
    }
    // An HE grenade thrown at a station destroys it.
    {
        GameState s = createStrikeMatch(1, 22u);
        s.phase = Phase::Live;
        s.phaseTime = StrikeConfig::kMatchTime;
        Player& p = human(s);
        ChargeStation& st = s.strike.stations[1];
        benchEveryoneBut(s, p.id, -1);
        const Vec3 f = anglesToDir(st.yaw, 0.0f);
        p.pos = p.prevPos = {st.pos.x + f.x * 6.0f, st.pos.y, st.pos.z + f.z * 6.0f};
        bool thrown = false;
        for (int t = 0; t < 64 * 5; ++t) {
            PlayerInput in = idle(p);
            aimInputAt(p, st.pos + Vec3{0.0f, 0.9f, 0.0f}, in);
            if (t == 2) in.selectGrenade = WeaponId::HeGrenade;
            in.fire = t > 40 && !thrown;
            const size_t before = p.grenades.size();
            tickMatch(s, dt, in);
            thrown |= p.grenades.size() < before;
            s.events.clear();
        }
        CHECK(thrown && st.destroyed && strikeStationsLeft(s) == 2);
    }
    // Batteries: a low robot walks to its station and charges; a flat one far away shuts down and is rebuilt there.
    {
        GameState s = createStrikeMatch(1, 23u);
        s.phase = Phase::Live;
        s.phaseTime = StrikeConfig::kMatchTime;
        Player* r = nullptr;
        for (auto& p : s.players)
            if (p.team == Team::CT && !r) r = &p;
        benchEveryoneBut(s, r->id, -1);
        human(s).respawnTimer = 1e6f; // (down, but the squad is not out)
        const ChargeStation& st = s.strike.stations[r->stationId];
        r->battery = 0.2f;
        // Start it a few metres off its station on open floor.
        const Vec3 f = anglesToDir(st.yaw, 0.0f);
        r->pos = r->prevPos = {st.pos.x + f.x * 4.0f, st.pos.y, st.pos.z + f.z * 4.0f};
        float lowest = 1.0f, highest = 0.0f;
        for (int t = 0; t < 64 * 20; ++t) {
            tickMatch(s, dt, idle(human(s)));
            s.events.clear();
            lowest = std::min(lowest, r->battery);
            if (lowest < 0.198f) highest = std::max(highest, r->battery);
        }
        std::printf("    battery: low robot charged from %.2f to %.2f\n", lowest, highest);
        CHECK(r->alive && highest > 0.99f);
        r->battery = 0.0005f;
        int downs = 0;
        for (int t = 0; t < 8; ++t) {
            tickMatch(s, dt, idle(human(s)));
            downs += countEvents(s, SimEventKind::RobotPowerDown);
            s.events.clear();
        }
        CHECK(downs == 1 && !r->alive && r->respawnTimer > 10.0f);
        CHECK(!s.killFeed.empty() && s.killFeed.back().attacker == "Battery");
        for (int t = 0; t < 64 * 16 && !r->alive; ++t) {
            tickMatch(s, dt, idle(human(s)));
            s.events.clear();
        }
        CHECK(r->alive && r->battery > 0.95f && distXZ(r->pos, st.pos) < 2.0f);
    }
    // Respawns: a downed squad member comes back at a spawn after the delay, from the shared pool; robots never take the flag.
    {
        GameState s = createStrikeMatch(1, 24u);
        s.phase = Phase::Live;
        s.phaseTime = StrikeConfig::kMatchTime;
        s.pauseBots = true;
        Player& p = human(s);
        const int pool = s.strike.respawnsLeft;
        p.health = 1.0f;
        p.armor = 0.0f;
        Player* r = nullptr;
        for (auto& o : s.players)
            if (o.team == Team::CT && !r) r = &o;
        // A molotov at the player's feet finishes them.
        s.fires.push_back({p.pos, 3.4f, 7.0f, r->id, Team::CT, 0.3f});
        for (int t = 0; t < 32 && p.alive; ++t) tickMatch(s, dt, idle(p));
        CHECK(!p.alive && s.strike.respawnsLeft == pool - 1 && p.respawnTimer > 5.0f);
        s.fires.clear();
        for (int t = 0; t < 64 * 7; ++t) tickMatch(s, dt, idle(p));
        bool atSpawn = false;
        for (const auto& sp : getGameMap().spawnsT) atSpawn |= distXZ(p.pos, {sp.x, sp.y, sp.z}) < 0.5f;
        CHECK(p.alive && p.health == 100.0f && atSpawn && s.phase == Phase::Live);
        // Out of respawns with nobody else up: the squad is wiped and the Humanoids win.
        s.strike.respawnsLeft = 0;
        p.health = 1.0f;
        p.armor = 0.0f;
        s.fires.push_back({p.pos, 3.4f, 7.0f, r->id, Team::CT, 0.3f});
        for (int t = 0; t < 64 && s.phase == Phase::Live; ++t) tickMatch(s, dt, idle(p));
        CHECK(s.phase == Phase::Post && s.scoreCT == 1 && !s.roundHistory.empty() &&
              s.roundHistory.back().reason == RoundEndReason::SquadWiped);
    }
    // The flag: shielded while any station stands; then the player takes it, a carrier's death drops it, a robot returns
    // it, and carrying it to the extraction point wins.
    {
        GameState s = createStrikeMatch(1, 25u);
        s.phase = Phase::Live;
        s.phaseTime = StrikeConfig::kMatchTime;
        s.pauseBots = true;
        Player& p = human(s);
        auto teleport = [](Player& q, Vec3 at) {
            q.pos = q.prevPos = at;
            q.vel = {};
        };
        teleport(p, s.strike.flagHome);
        for (int t = 0; t < 8; ++t) tickMatch(s, dt, idle(p));
        CHECK(s.strike.flagCarrier == -1); // shield up
        for (auto& st : s.strike.stations) st.destroyed = true;
        s.strike.shieldUp = false;
        for (int t = 0; t < 4; ++t) tickMatch(s, dt, idle(p));
        CHECK(s.strike.flagCarrier == p.id);
        // A robot shoots the carrier down: the flag drops where they fell.
        Player* r = nullptr;
        for (auto& o : s.players)
            if (o.team == Team::CT && !r) r = &o;
        teleport(*r, {2.0f, 0.0f, 2.0f});
        p.health = 1.0f;
        p.armor = 0.0f;
        s.fires.push_back({p.pos, 3.4f, 7.0f, r->id, Team::CT, 0.3f});
        for (int t = 0; t < 32 && p.alive; ++t) tickMatch(s, dt, idle(p));
        s.fires.clear();
        CHECK(!p.alive && s.strike.flagCarrier == -1 && s.strike.flagDropped);
        teleport(*r, s.strike.flagPos);
        tickMatch(s, dt, idle(p));
        CHECK(!s.strike.flagDropped && distXZ(s.strike.flagPos, s.strike.flagHome) < 0.01f);
        for (int t = 0; t < 64 * 7 && !p.alive; ++t) tickMatch(s, dt, idle(p));
        CHECK(p.alive);
        teleport(*r, {2.0f, 0.0f, 2.0f});
        teleport(p, s.strike.flagHome);
        tickMatch(s, dt, idle(p));
        CHECK(s.strike.flagCarrier == p.id);
        teleport(p, s.strike.extract);
        tickMatch(s, dt, idle(p));
        CHECK(s.phase == Phase::Post && s.scoreT == 1 && s.roundHistory.back().reason == RoundEndReason::FlagCaptured);
        for (int t = 0; t < 64 * 6; ++t) tickMatch(s, dt, idle(p));
        CHECK(s.phase == Phase::MatchOver && s.matchWinner == Team::T);
    }

    // A full match on the backrooms, every member of the squad AI-driven: robots patrol and charge, the squad takes the
    // stations down, and the match ends with a result.
    LevelData L;
    std::string err;
    if (!loadLevelFile(levelsDirectory() + "vp_backrooms.lvl", L, &err)) {
        CHECK(false);
        return;
    }
    CHECK(L.stationSpots.size() == 12 && L.hasFlag && L.hasExtract);
    setActiveMap(buildGameMap(L));
    const GameMap& m = getGameMap();
    // US_STRIKE_SEEDS=n plays n matches per squad size (balance checks).
    const int runs = testEnv("US_STRIKE_SEEDS") ? std::max(1, std::atoi(testEnv("US_STRIKE_SEEDS"))) : 1;
    std::vector<std::pair<int, uint32_t>> matches;
    for (int run = 0; run < runs; ++run)
        for (int squad : {2, 4}) matches.push_back({squad, 900u + squad + 17u * run});
    for (const auto& [squad, seed] : matches) {
        GameState s = createStrikeMatch(squad, seed);
        s.autopilotHuman = true;
        for (const auto& st : s.strike.stations) {
            const bool clear = !circleHitsWorld(m, st.pos.x, st.pos.z, st.pos.y + 0.1f, 1.8f, 0.35f);
            if (!clear) std::printf("    station %d at %.2f %.2f overlaps the level\n", st.id, st.pos.x, st.pos.z);
            CHECK(clear);
            CHECK(findNavPath(m, strikeStationDock(st), {m.spawnsT[0].x, m.spawnsT[0].y, m.spawnsT[0].z}).size() > 1);
        }
        CHECK(findNavPath(m, s.strike.flagHome, s.strike.extract).size() > 1);
        float simTime = 0.0f;
        bool sane = true;
        int charges = 0, downs = 0, respawns = 0, nades = 0;
        bool wasCharging[16] = {};
        while (s.phase != Phase::MatchOver && simTime < StrikeConfig::kMatchTime + 30.0f) {
            tickMatch(s, dt, idle(human(s)));
            downs += countEvents(s, SimEventKind::RobotPowerDown);
            respawns += countEvents(s, SimEventKind::Respawn);
            if (testEnv("US_STRIKE_LOG"))
                for (const auto& e : s.events) {
                    const char* what = e.kind == SimEventKind::StationDestroyed ? "station destroyed"
                                       : e.kind == SimEventKind::ShieldDown     ? "shield down"
                                       : e.kind == SimEventKind::FlagTaken      ? "flag taken"
                                       : e.kind == SimEventKind::FlagDropped    ? "flag dropped"
                                       : e.kind == SimEventKind::FlagReturned   ? "flag returned"
                                                                                : nullptr;
                    if (what) std::printf("      %5.0fs %s (%.1f, %.1f)\n", simTime, what, e.pos.x, e.pos.z);
                }
            for (const auto& e : s.events) nades += (e.kind == SimEventKind::GrenadeThrow && e.weapon == WeaponId::HeGrenade) ? 1 : 0;
            s.events.clear();
            simTime += dt;
            if (testEnv("US_STRIKE_LOG") && std::fmod(simTime, 15.0f) < dt && s.strike.flagCarrier >= 0) {
                const Player* c = findPlayer(s, s.strike.flagCarrier);
                std::printf("      %5.0fs carrier %s at %.1f %.1f %.1f path %zu idx %zu speed %.2f hp %.0f\n", simTime, c->name.c_str(), c->pos.x, c->pos.y, c->pos.z,
                            c->bot.path.size(), c->bot.pathIdx, c->speed, c->health);
            }
            for (const auto& st : s.strike.stations) {
                const bool c = st.charging > 0.5f;
                charges += (c && !wasCharging[st.id]) ? 1 : 0;
                wasCharging[st.id] = c;
            }
            for (const auto& p : s.players)
                if (p.alive && (!std::isfinite(p.pos.x) || p.pos.x < 0.5f || p.pos.x > m.width - 0.5f || p.pos.z < 0.5f ||
                                p.pos.z > m.depth - 0.5f || p.pos.y < -0.01f || p.pos.y > 2.6f)) {
                    if (sane) std::printf("    out of bounds: %s at %.2f %.2f %.2f, %.0fs\n", p.name.c_str(), p.pos.x, p.pos.y, p.pos.z, simTime);
                    sane = false;
                }
        }
        int kills = 0;
        for (const auto& p : s.players) kills += p.kills;
        const RoundEndReason why = s.roundHistory.empty() ? RoundEndReason::None : s.roundHistory.back().reason;
        std::printf("    strike x%d: %s (%s) after %.0fs; stations left %d/%zu, %d kills, %d robot charges, %d power-downs, "
                    "%d respawns, %d HE at stations/robots, respawns left %d\n",
                    squad, s.phase == Phase::MatchOver ? teamName(s.matchWinner) : "unfinished",
                    why == RoundEndReason::FlagCaptured ? "flag captured" : why == RoundEndReason::SquadWiped ? "squad wiped" : "time",
                    simTime, strikeStationsLeft(s), s.strike.stations.size(), kills, charges, downs, respawns, nades,
                    s.strike.respawnsLeft);
        CHECK(sane);
        CHECK(s.phase == Phase::MatchOver);
        CHECK(kills > 5 && charges > 0 && respawns > 0);
        CHECK(strikeStationsLeft(s) < static_cast<int>(s.strike.stations.size())); // the squad got some stations
    }
    createMatch(Team::T, 7, 1u); // (classic team names back)
    setActiveMap(makeDustyardMap());
}

// Versus: soldiers against soldiers, up to twelve a side, two respawns each, three objectives.
static void versusToLive(GameState& s, float dt) {
    for (int i = 0; i < 64 * 20 && s.phase == Phase::Freeze; ++i) {
        tickMatch(s, dt, idle(human(s)));
        s.events.clear();
    }
}

static void versusIdle(GameState& s, float dt, float seconds) {
    for (int i = 0; i < static_cast<int>(seconds / dt); ++i) {
        tickMatch(s, dt, idle(human(s)));
        s.events.clear();
    }
}

// The human shoots this player down from a few metres (bots paused).
static bool versusShootDown(GameState& s, int victimId, float dt) {
    Player* v = findPlayer(s, victimId);
    Player& h = human(s);
    if (!v) return false;
    v->pos = h.pos + anglesToDir(h.yaw, 0.0f) * 3.0f;
    v->pos.y = h.pos.y;
    v->prevPos = v->pos;
    for (int i = 0; i < 64 * 8; ++i) {
        v = findPlayer(s, victimId);
        if (!v->alive) return true;
        PlayerInput in = idle(human(s));
        aimInputAt(human(s), playerChestPos(*v), in);
        in.fire = i % 2 == 0; // (semi-automatic guns need the trigger released)
        tickMatch(s, dt, in);
        s.events.clear();
    }
    return !findPlayer(s, victimId)->alive;
}

static Player* versusEnemy(GameState& s) {
    for (Player& p : s.players)
        if (p.team != human(s).team) return &p;
    return nullptr;
}

static void placeAt(Player& p, Vec3 c) {
    p.pos = p.prevPos = c;
    p.vel = {};
}

static void testVersusRules() {
    const float dt = 1.0f / 64.0f;
    setActiveMap(makeDustyardMap());
    {   // twelve a side: soldiers only, unique ids, two respawns each, a clear spawn each
        GameState s = createVersusMatch(Objective::Points, 12, 1u);
        CHECK(s.mode == GameMode::Versus && s.players.size() == 24);
        int t = 0, ct = 0, humans = 0;
        bool idsOk = true;
        for (size_t i = 0; i < s.players.size(); ++i) {
            const Player& p = s.players[i];
            t += p.team == Team::T;
            ct += p.team == Team::CT;
            humans += p.human;
            idsOk = idsOk && p.id == static_cast<int>(i) + 1 && p.id < kMaxPlayerSlots;
            CHECK(p.respawnsLeft == 2 && p.alive && !p.dog && p.stationId < 0);
            CHECK(!circleHitsWorld(getGameMap(), p.pos.x, p.pos.z, p.pos.y + 0.02f, MatchConfig::kStandHeight, MatchConfig::kPlayerRadius));
            for (size_t j = 0; j < i; ++j) CHECK(distXZ(p.pos, s.players[j].pos) > 0.9f);
        }
        CHECK(t == 12 && ct == 12 && humans == 1 && idsOk);
        CHECK(std::string(teamName(Team::T)) != "Vectorpoint");
        GameState big = createVersusMatch(Objective::Flag, 40, 2u);
        CHECK(big.players.size() == 24);
        GameState one = createVersusMatch(Objective::Bomb, 0, 3u);
        CHECK(one.players.size() == 2);
    }
    {   // a kill's points: wiping out every life of the other team always reaches 100
        CHECK(VersusConfig::killPoints(1) == 34 && VersusConfig::killPoints(5) == 7 && VersusConfig::killPoints(12) == 3);
        for (int n = 1; n <= VersusConfig::kMaxTeam; ++n) CHECK(VersusConfig::killPoints(n) * n * 3 >= VersusConfig::kPointsToWin);
    }
    {   // team points, one on one: two respawns, then out, and the third kill reaches 100
        GameState s = createVersusMatch(Objective::Points, 1, 4u);
        s.pauseBots = true;
        versusToLive(s, dt);
        const int enemy = versusEnemy(s)->id;
        CHECK(versusShootDown(s, enemy, dt));
        CHECK(findPlayer(s, enemy)->respawnsLeft == 1 && findPlayer(s, enemy)->respawnTimer > 0.0f && s.scoreT == 34);
        versusIdle(s, dt, VersusConfig::kRespawnDelay + 0.1f);
        CHECK(findPlayer(s, enemy)->alive && findPlayer(s, enemy)->health == 100.0f);
        CHECK(versusShootDown(s, enemy, dt));
        CHECK(findPlayer(s, enemy)->respawnsLeft == 0 && s.scoreT == 68);
        versusIdle(s, dt, VersusConfig::kRespawnDelay + 0.1f);
        CHECK(findPlayer(s, enemy)->alive);
        CHECK(versusShootDown(s, enemy, dt));
        CHECK(findPlayer(s, enemy)->outOfLives && s.scoreT == 102);
        versusIdle(s, dt, MatchConfig::kPostTime + 1.0f);
        CHECK(s.phase == Phase::MatchOver && s.matchWinner == Team::T && !s.matchDraw);
        CHECK(!findPlayer(s, enemy)->alive);
    }
    {   // the clock: the higher score wins
        GameState s = createVersusMatch(Objective::Points, 2, 5u);
        s.pauseBots = true;
        versusToLive(s, dt);
        s.scoreCT = 12;
        s.phaseTime = 0.05f;
        versusIdle(s, dt, MatchConfig::kPostTime + 1.0f);
        CHECK(s.phase == Phase::MatchOver && s.matchWinner == Team::CT && !s.matchDraw);
        GameState level = createVersusMatch(Objective::Points, 2, 6u);
        level.pauseBots = true;
        versusToLive(level, dt);
        level.phaseTime = 0.05f;
        versusIdle(level, dt, MatchConfig::kPostTime + 1.0f);
        CHECK(level.phase == Phase::MatchOver && level.matchDraw);
    }
    {   // capture the flag: take it, stand in your own base circle for 7 seconds, three captures win
        GameState s = createVersusMatch(Objective::Flag, 1, 7u);
        s.pauseBots = true;
        versusToLive(s, dt);
        for (int cap = 1; cap <= VersusConfig::kCapturesToWin; ++cap) {
            placeAt(human(s), s.versus.flags[1].home);
            versusIdle(s, dt, 0.05f);
            CHECK(s.versus.flags[1].carrier == human(s).id);
            placeAt(human(s), s.versus.flags[0].home);
            versusIdle(s, dt, 2.0f);
            CHECK(s.scoreT == cap - 1 && s.versus.flags[1].captureProgress > 1.5f); // not captured before 7 s
            versusIdle(s, dt, VersusConfig::kCaptureHoldTime - 1.5f);
            CHECK(s.scoreT == cap && s.versus.flags[1].carrier == -1);
            if (cap < VersusConfig::kCapturesToWin) CHECK(distXZ(s.versus.flags[1].pos, s.versus.flags[1].home) < 0.01f);
        }
        versusIdle(s, dt, MatchConfig::kPostTime + 1.0f);
        CHECK(s.phase == Phase::MatchOver && s.matchWinner == Team::T);
    }
    {   // a carrier shot down drops the flag; its own team returns it; left alone it goes home by itself
        GameState s = createVersusMatch(Objective::Flag, 1, 8u, Team::CT);
        s.pauseBots = true;
        versusToLive(s, dt);
        Player& thief = *versusEnemy(s);
        const int thiefId = thief.id;
        placeAt(human(s), s.versus.flags[1].home + Vec3{6.0f, 0.0f, 0.0f});
        placeAt(thief, s.versus.flags[1].home);
        versusIdle(s, dt, 0.05f);
        CHECK(s.versus.flags[1].carrier == thiefId);
        CHECK(versusShootDown(s, thiefId, dt));
        CHECK(s.versus.flags[1].carrier == -1 && s.versus.flags[1].dropped);
        const Vec3 fell = s.versus.flags[1].pos;
        CHECK(distXZ(fell, s.versus.flags[1].home) > 0.5f);
        placeAt(human(s), fell);
        versusIdle(s, dt, 0.05f);
        CHECK(!s.versus.flags[1].dropped && distXZ(s.versus.flags[1].pos, s.versus.flags[1].home) < 0.01f);
        s.versus.flags[1].dropped = true;
        s.versus.flags[1].pos = fell + Vec3{20.0f, 0.0f, 0.0f};
        s.versus.flags[1].returnIn = 0.5f;
        versusIdle(s, dt, 0.6f);
        CHECK(!s.versus.flags[1].dropped && distXZ(s.versus.flags[1].pos, s.versus.flags[1].home) < 0.01f);
    }
    {   // bomb: a planted bomb wins the round, respawns carry over to the next round, sides swap after two rounds
        GameState s = createVersusMatch(Objective::Bomb, 1, 9u);
        s.pauseBots = true;
        versusToLive(s, dt);
        CHECK(human(s).hasC4 && s.roundsToWin == VersusConfig::kBombRoundsToWin);
        const int enemy = versusEnemy(s)->id;
        CHECK(versusShootDown(s, enemy, dt));
        CHECK(findPlayer(s, enemy)->respawnsLeft == 1 && s.phase == Phase::Live); // not the end of the round: it comes back
        versusIdle(s, dt, VersusConfig::kRespawnDelay + 0.1f);
        CHECK(findPlayer(s, enemy)->alive);
        const BombSite& site = getGameMap().sites[0];
        placeAt(human(s), {site.x, site.y, site.z});
        for (int i = 0; i < static_cast<int>((MatchConfig::kPlantTime + 0.3f) / dt); ++i) {
            PlayerInput in = idle(human(s));
            in.use = true;
            tickMatch(s, dt, in);
            s.events.clear();
        }
        CHECK(s.bomb.state == BombState::Planted);
        placeAt(*findPlayer(s, enemy), {2.0f, 0.0f, 2.0f});
        for (int i = 0; i < 64 * 60 && s.round == 1; ++i) {
            tickMatch(s, dt, idle(human(s)));
            s.events.clear();
        }
        CHECK(s.round == 2 && s.scoreT == 1);
        CHECK(findPlayer(s, enemy)->alive && findPlayer(s, enemy)->respawnsLeft == 1);
    }
    {   // bomb: a player out of respawns sits out the next rounds, and a team with nobody left loses the match
        GameState s = createVersusMatch(Objective::Bomb, 2, 10u);
        s.pauseBots = true;
        versusToLive(s, dt);
        std::vector<int> enemies;
        for (const Player& p : s.players)
            if (p.team == Team::CT) enemies.push_back(p.id);
        findPlayer(s, enemies[0])->respawnsLeft = 0;
        CHECK(versusShootDown(s, enemies[0], dt));
        CHECK(findPlayer(s, enemies[0])->outOfLives && s.phase == Phase::Live);
        findPlayer(s, enemies[1])->respawnsLeft = 0;
        CHECK(versusShootDown(s, enemies[1], dt));
        versusIdle(s, dt, MatchConfig::kPostTime + 1.0f);
        CHECK(s.phase == Phase::MatchOver && s.matchWinner == Team::T);
    }
    {   // the teams are Team A and Team B, and the names stay with the players when the bomb's sides swap
        GameState s = createVersusMatch(Objective::Bomb, 2, 77u, std::vector<VersusSlot>{});
        CHECK(std::string(teamName(Team::T)) == "Team A" && std::string(teamName(Team::CT)) == "Team B");
        for (Player& p : s.players) p.team = p.team == Team::T ? Team::CT : Team::T;
        syncTeamNames(s);
        CHECK(std::string(teamName(Team::CT)) == "Team A" && std::string(teamName(Team::T)) == "Team B");
    }
    createMatch(Team::T, 7, 1u); // (classic state back)
    CHECK(std::string(teamName(Team::T)) == "Team A");
}

// Full AI matches of every objective on both real maps, small and full teams.
static void testVersusMatches() {
    const float dt = 1.0f / 64.0f;
    const int runs = testEnv("US_VERSUS_SEEDS") ? std::max(1, std::atoi(testEnv("US_VERSUS_SEEDS"))) : 1;
    int captures = 0, plants = 0, defuses = 0, wins[2] = {0, 0};
    // Balance: who wins, counted the ways that matter (the bomb's sides swap, so a match's "T" is not the team that began as T).
    struct Balance {
        int startedT = 0, startedCT = 0, draws = 0, wiped = 0, objective = 0, timedOut = 0;
        int roundsT = 0, roundsCT = 0, bombed = 0, defused = 0, plantedRounds = 0, flagTaken = 0, flagReturned = 0, flagCaps[2] = {0, 0};
        float seconds = 0.0f;
        int matches = 0;
    } balance[2][3];
    for (const char* level : {"vp_downtown", "vp_backrooms"}) {
        LevelData L;
        std::string err;
        const bool ok = loadLevelFile(levelsDirectory() + level + ".lvl", L, &err);
        CHECK(ok);
        if (!ok) continue;
        if (testEnv("US_VERSUS_SWAP")) { // the teams trade ends of the map: an edge that stays with the team is in the code
            std::swap(L.spawnsT, L.spawnsCT);
            std::swap(L.flagSpot, L.extractSpot);
        }
        setActiveMap(buildGameMap(L));
        const GameMap& m = getGameMap();
        for (int run = 0; run < runs; ++run)
            for (Objective obj : {Objective::Flag, Objective::Bomb, Objective::Points})
                for (int size : {2, 12}) {
                    const uint32_t seed = 500u + static_cast<uint32_t>(obj) * 7u + size + 31u * run;
                    // (all AI: a human slot carries the full arsenal, which would favour its team)
                    GameState s = createVersusMatch(obj, size, seed, std::vector<VersusSlot>{});
                    enableFreeArsenal(s);
                    CHECK(findNavPath(m, s.versus.flags[0].home, s.versus.flags[1].home).size() > 1);
                    float simTime = 0.0f;
                    bool sane = true;
                    int respawned = 0, spent = 0;
                    const float limit = obj == Objective::Bomb ? 900.0f : VersusConfig::kMatchTime + 40.0f;
                    while (s.phase != Phase::MatchOver && simTime < limit) {
                        tickMatch(s, dt, PlayerInput{});
                        captures += countEvents(s, SimEventKind::FlagCaptured);
                        plants += countEvents(s, SimEventKind::BombPlanted);
                        defuses += countEvents(s, SimEventKind::BombDefused);
                        respawned += countEvents(s, SimEventKind::Respawn);
                        {
                            Balance& b = balance[level[0] == 'd' ? 0 : 1][static_cast<int>(obj)];
                            b.plantedRounds += countEvents(s, SimEventKind::BombPlanted);
                            b.flagTaken += countEvents(s, SimEventKind::FlagTaken);
                            b.flagReturned += countEvents(s, SimEventKind::FlagReturned);
                            for (const auto& e : s.events)
                                if (e.kind == SimEventKind::FlagCaptured) ++b.flagCaps[e.team == Team::T ? 0 : 1];
                        }
                        if (testEnv("US_VERSUS_LOG")) { // the objective's timeline, and where everyone is every 30 s
                            for (const auto& e : s.events) {
                                const char* what = e.kind == SimEventKind::FlagTaken      ? "flag taken"
                                                   : e.kind == SimEventKind::FlagDropped  ? "flag dropped"
                                                   : e.kind == SimEventKind::FlagReturned ? "flag returned"
                                                   : e.kind == SimEventKind::FlagCaptured ? "flag captured"
                                                   : e.kind == SimEventKind::BombPlanted  ? "bomb planted"
                                                   : e.kind == SimEventKind::BombDefused  ? "bomb defused"
                                                                                          : nullptr;
                                if (what) std::printf("      %5.0fs %s by %d at %.1f %.1f\n", simTime, what, e.sourceId, e.pos.x, e.pos.z);
                            }
                            if (std::fmod(simTime, 30.0f) < dt)
                                for (const Player& p : s.players)
                                    if (p.alive)
                                        std::printf("      %5.0fs %s %-8s role %2d at %6.1f %5.2f %6.1f goal %6.1f %6.1f path %zu/%zu speed %.1f target %d\n", simTime,
                                                    teamShort(p.team), p.name.c_str(), p.bot.role, p.pos.x, p.pos.y, p.pos.z, p.bot.goal.x, p.bot.goal.z,
                                                    p.bot.pathIdx, p.bot.path.size(), p.speed, p.bot.targetId);
                        }
                        s.events.clear();
                        simTime += dt;
                        for (const Player& p : s.players)
                            if (p.alive && (!std::isfinite(p.pos.x) || p.pos.x < 0.5f || p.pos.x > m.width - 0.5f || p.pos.z < 0.5f || p.pos.z > m.depth - 0.5f))
                                sane = false;
                    }
                    int kills = 0;
                    for (const Player& p : s.players) {
                        kills += p.kills;
                        spent += VersusConfig::kRespawns - p.respawnsLeft;
                        CHECK(p.respawnsLeft >= 0 && p.respawnsLeft <= VersusConfig::kRespawns);
                    }
                    static const char* kNames[3] = {"flag", "bomb", "points"};
                    std::printf("    versus %s %s %dv%d: %s after %.0fs, %d - %d, %d kills, %d respawns\n", level,
                                kNames[static_cast<int>(obj)], size, size,
                                s.phase != Phase::MatchOver ? "UNFINISHED" : s.matchDraw ? "draw" : teamShort(s.matchWinner), simTime,
                                s.scoreT, s.scoreCT, kills, respawned);
                    CHECK(sane);
                    CHECK(s.phase == Phase::MatchOver);
                    CHECK(kills > 0);
                    CHECK(respawned <= spent); // nobody came back more often than their two respawns allow
                    if (s.phase == Phase::MatchOver && !s.matchDraw) ++wins[s.matchWinner == Team::T ? 0 : 1];
                    {
                        Balance& b = balance[level[0] == 'd' ? 0 : 1][static_cast<int>(obj)];
                        ++b.matches;
                        b.seconds += simTime;
                        if (s.matchDraw) ++b.draws;
                        else {
                            bool beganT = false; // (the first half of the ids began as T)
                            for (const Player& p : s.players)
                                if (p.team == s.matchWinner) {
                                    beganT = p.id <= size;
                                    break;
                                }
                            ++(beganT ? b.startedT : b.startedCT);
                        }
                        for (const auto& r : s.roundHistory) {
                            if (obj == Objective::Bomb) {
                                ++(r.winner == Team::T ? b.roundsT : b.roundsCT);
                                b.bombed += r.reason == RoundEndReason::BombExploded;
                                b.defused += r.reason == RoundEndReason::BombDefused;
                            } else if (r.reason == RoundEndReason::TimeExpired) ++b.timedOut;
                            else if (r.reason == RoundEndReason::CTEliminated || r.reason == RoundEndReason::TEliminated) ++b.wiped;
                            else ++b.objective;
                        }
                    }
                }
    }
    std::printf("    versus totals: T %d wins, CT %d wins, %d flag captures, %d bombs planted, %d defused\n", wins[0], wins[1], captures, plants, defuses);
    for (int l = 0; l < 2; ++l)
        for (int o = 0; o < 3; ++o) {
            static const char* kLevels[2] = {"vp_downtown", "vp_backrooms"};
            static const char* kObj[3] = {"flag", "bomb", "points"};
            const Balance& b = balance[l][o];
            std::printf("    balance %-9s %-6s: began-T %d, began-CT %d, draws %d, avg %.0fs", kLevels[l], kObj[o], b.startedT, b.startedCT, b.draws,
                        b.seconds / std::max(1, b.matches));
            if (o == 1) std::printf(" | rounds T %d CT %d, planted %d, exploded %d, defused %d\n", b.roundsT, b.roundsCT, b.plantedRounds, b.bombed, b.defused);
            else if (o == 0) std::printf(" | ended: objective %d, wiped %d, time %d | taken %d, returned %d, captures T %d CT %d\n", b.objective, b.wiped, b.timedOut, b.flagTaken, b.flagReturned, b.flagCaps[0], b.flagCaps[1]);
            else std::printf(" | ended: score %d, wiped %d, time %d\n", b.objective, b.wiped, b.timedOut);
        }
    CHECK(captures > 0);
    CHECK(plants > 0);
    createMatch(Team::T, 7, 1u);
    setActiveMap(makeDustyardMap());
}

// Multiplayer: what comes off the network is checked; a host and clients on this PC play a whole match over real UDP,
// with packet loss and delay.
static void netPump(std::vector<NetSession*> sessions, double& now, int steps) {
    for (int i = 0; i < steps; ++i) {
        now += 1.0 / 64.0;
        for (NetSession* n : sessions) n->update(now);
    }
}

static void testNetCodec() {
    {   // an input survives the trip; nonsense is clamped to what a player could press
        PlayerInput in;
        in.yaw = 1.25f;
        in.pitch = -0.5f;
        in.forward = 1.0f;
        in.strafe = -1.0f;
        in.fire = in.sprint = in.use = in.prone = true;
        in.selectSlot = 3;
        in.selectGun = WeaponId::M4A4;
        in.buyItem = WeaponId::Sg553;
        net::Writer w;
        writeNetInput(w, in);
        net::Reader r(w.data(), w.size());
        PlayerInput out;
        CHECK(readNetInput(r, out) && r.left() == 0);
        CHECK(std::fabs(out.yaw - 1.25f) < 1e-4f && std::fabs(out.pitch + 0.5f) < 1e-4f && out.forward == 1.0f && out.strafe == -1.0f);
        CHECK(out.fire && out.sprint && out.use && out.prone && !out.jump && out.selectSlot == 3 && out.selectGun == WeaponId::M4A4 && out.buyItem == WeaponId::Sg553);
        for (size_t cut = 0; cut < w.size(); ++cut) {
            net::Reader shortR(w.data(), cut);
            PlayerInput ignored;
            CHECK(!readNetInput(shortR, ignored));
        }
        net::Writer bad;
        bad.f32(1e8f);
        bad.f32(99.0f);
        bad.u8(255);
        bad.u8(255);
        bad.u16(0xFFFF);
        bad.u8(255);
        bad.u8(200);
        bad.u8(200);
        bad.u8(200);
        bad.u8(static_cast<uint8_t>(WeaponId::C4));
        bad.u8(0xFF);
        bad.u8(0xFF);
        net::Reader badR(bad.data(), bad.size());
        CHECK(readNetInput(badR, out));
        CHECK(std::fabs(out.yaw) <= kPi + 1e-3f && out.pitch <= 1.42f && out.forward <= 1.0f && out.strafe <= 1.0f && out.hipAimDrop <= 0.2f);
        CHECK(out.selectSlot == -1 && out.selectGun == WeaponId::None && out.buyItem == WeaponId::None);
        CHECK(out.callStreak >= 0 && out.callStreak <= 3 && out.squadOrder >= 0 && out.squadOrder <= 5);
        const float nan = std::nanf("");
        net::Writer nanW;
        nanW.f32(nan);
        net::Reader nanR(nanW.data(), nanW.size());
        CHECK(nanR.f32() == 0.0f && !nanR.ok());
    }
    {   // names and level names from other PCs
        CHECK(netCleanName("  Sam_01 ") == "Sam_01" && netCleanName("\x01\x02<>") == "Player" && netCleanName(std::string(40, 'x')).size() == 16);
        CHECK(netCleanLevel("downtown") == "downtown" && netCleanLevel("zz_town-2") == "zz_town-2");
        for (const char* evil : {"..\\..\\secret", "../x", "C:\\x", "a/b", "A", "a b", ""}) CHECK(netCleanLevel(evil).empty());
        const std::string code = netMakeCode();
        CHECK(code.size() == static_cast<size_t>(kNetCodeLength) && code != netMakeCode());
    }
    {   // the keyed hash matches the published SipHash-2-4 vector
        uint8_t key[16], msg[15];
        for (int i = 0; i < 16; ++i) key[i] = static_cast<uint8_t>(i);
        for (int i = 0; i < 15; ++i) msg[i] = static_cast<uint8_t>(i);
        CHECK(net::sipHash(key, msg, 15) == 0xa129ca6149be45e5ull);
    }
    net::Address a;
    std::string err;
    CHECK(net::parseAddress("127.0.0.1:1234", a, &err) && a.port == 1234 && a.text() == "127.0.0.1:1234");
    CHECK(net::parseAddress("127.0.0.1", a, &err) && a.port == net::kDefaultPort);
    CHECK(!net::parseAddress("127.0.0.1:99999", a, &err) && !net::parseAddress("", a, &err));
}

static void testNetLobby() {
    setActiveMap(makeDustyardMap());
    double now = 100.0;
    std::string err;
    NetSession host;
    CHECK(host.host(0, "Hosty", true, &err));
    CHECK(host.status() == NetStatus::Lobby && host.code().size() == static_cast<size_t>(kNetCodeLength) && host.port() != 0);
    const std::string addr = "127.0.0.1:" + std::to_string(host.port());

    {   // the wrong room code is refused
        NetSession wrong;
        CHECK(wrong.join(addr, "NOPE00", "Mallory", true, &err));
        for (int i = 0; i < 64 && wrong.status() == NetStatus::Connecting; ++i) netPump({&host, &wrong}, now, 1);
        CHECK(wrong.status() == NetStatus::Failed && wrong.error() == "Wrong room code");
        CHECK(host.lobby().players.size() == 1);
    }
    {   // garbage from anywhere changes nothing and crashes nothing
        net::UdpSocket attacker;
        CHECK(attacker.open(0, true, &err));
        net::Address to;
        net::parseAddress(addr, to, &err);
        Rng rng(77u);
        uint8_t junk[net::kMaxPacket];
        for (int i = 0; i < 4000; ++i) {
            const size_t n = 1 + rng.nextU32() % sizeof(junk);
            for (size_t k = 0; k < n; ++k) junk[k] = static_cast<uint8_t>(rng.nextU32());
            if (i % 2) { // a valid header and packet type, then junk
                junk[0] = 0x55;
                junk[1] = 0x53;
                junk[2] = static_cast<uint8_t>(1 + rng.nextU32() % 12);
            }
            attacker.send(to, junk, n);
            if (i % 64 == 0) netPump({&host}, now, 1);
        }
        netPump({&host}, now, 8);
        CHECK(host.status() == NetStatus::Lobby && host.lobby().players.size() == 1);
    }
    NetSession c1, c2;
    CHECK(c1.join(addr, host.code(), "Ana", true, &err));
    CHECK(c2.join(addr, host.code(), "Ben", true, &err));
    for (int i = 0; i < 128 && (c1.status() != NetStatus::Lobby || c2.status() != NetStatus::Lobby); ++i) netPump({&host, &c1, &c2}, now, 1);
    CHECK(c1.status() == NetStatus::Lobby && c2.status() == NetStatus::Lobby);
    netPump({&host, &c1, &c2}, now, 40);
    CHECK(host.lobby().players.size() == 3 && c1.lobby().players.size() == 3 && c2.lobby().players.size() == 3);
    CHECK(c1.localKey() != c2.localKey());
    host.setMatchOptions(Objective::Bomb, 7, "downtown", 123u);
    c1.requestTeam(Team::CT);
    c2.requestTeam(Team::CT);
    netPump({&host, &c1, &c2}, now, 60);
    CHECK(c1.localTeam() == Team::CT && c2.localTeam() == Team::CT && c1.lobby().teamSize == 7 && c2.lobby().objective == Objective::Bomb);
    CHECK(c2.lobby().level == "downtown" && c2.lobby().levelHash == 123u);
    {   // the host can't be joined once a match is running
        CHECK(host.startMatch(5u));
        NetSession late;
        CHECK(late.join(addr, host.code(), "Late", true, &err));
        for (int i = 0; i < 128 && late.status() == NetStatus::Connecting; ++i) netPump({&host, &late}, now, 1);
        CHECK(late.status() == NetStatus::Failed && late.error() == "That match has already started");
        host.returnToLobby();
    }
    c1.leave();
    netPump({&host, &c2}, now, 8);
    CHECK(host.lobby().players.size() == 2);
    host.leave();
    netPump({&c2}, now, 8);
    CHECK(c2.status() == NetStatus::Failed && c2.error() == "The host closed the game");
}

static void testNetMatch() {
    const float dt = 1.0f / 64.0f;
    setActiveMap(makeDustyardMap());
    for (const NetConditions& bad : {NetConditions{}, NetConditions{5.0f, 45.0f, 15.0f}}) {
        double now = 200.0;
        std::string err;
        NetSession host, c1, c2;
        CHECK(host.host(0, "Hosty", true, &err));
        const std::string addr = "127.0.0.1:" + std::to_string(host.port());
        CHECK(c1.join(addr, host.code(), "Ana", true, &err));
        CHECK(c2.join(addr, host.code(), "Ben", true, &err));
        for (int i = 0; i < 128 && (c1.status() != NetStatus::Lobby || c2.status() != NetStatus::Lobby); ++i) netPump({&host, &c1, &c2}, now, 1);
        host.setMatchOptions(Objective::Points, 3, "test", 1u);
        c1.requestTeam(Team::CT);
        netPump({&host, &c1, &c2}, now, 40);
        host.setConditions(bad);
        c1.setConditions(bad);
        c2.setConditions(bad);
        CHECK(host.startMatch(4242u));
        CHECK(host.takeMatchStart());
        for (int i = 0; i < 256 && !(c1.status() == NetStatus::Match && c2.status() == NetStatus::Match); ++i) netPump({&host, &c1, &c2}, now, 1);
        CHECK(c1.takeMatchStart() && c2.takeMatchStart());
        GameState hs = host.buildMatch(), s1 = c1.buildMatch(), s2 = c2.buildMatch();
        CHECK(hs.players.size() == 6 && s1.players.size() == 6 && s2.players.size() == 6);
        CHECK(s1.localId != s2.localId && s1.localId != hs.localId && findPlayer(hs, s1.localId)->name == "Ana" && findPlayer(hs, s2.localId)->name == "Ben");
        CHECK(findPlayer(hs, s1.localId)->team == Team::CT && findPlayer(hs, s1.localId)->human);
        enableFreeArsenal(hs);

        // Ana walks forward for a while once the round is live; everyone else idles, the bots fight.
        const auto inputOf = [&](const GameState& g) {
            PlayerInput in;
            const Player* me = findPlayer(g, g.localId);
            in.yaw = me ? me->yaw : 0.0f;
            in.pitch = me ? me->pitch : 0.0f;
            return in;
        };
        const auto step = [&](bool walkAna) {
            now += dt;
            PlayerInput a = inputOf(s1);
            if (walkAna) a.forward = 1.0f;
            host.hostTick(hs, inputOf(hs), dt, now);
            c1.clientTick(s1, a, dt, now);
            c2.clientTick(s2, inputOf(s2), dt, now);
            hs.events.clear();
        };
        int clientKillEvents = 0;
        {   // Ana's rifle choice goes out while the host is still loading the match: it must not be lost in the backlog
            PlayerInput pick = inputOf(s1);
            pick.buyItem = WeaponId::Awp;
            for (int i = 0; i < 40; ++i) {
                now += dt;
                c1.clientTick(s1, i == 0 ? pick : inputOf(s1), dt, now);
            }
            netPump({&c1, &c2}, now, 8);
            s1.events.clear();
        }
        for (int i = 0; i < 64 && hs.phase == Phase::Freeze; ++i) {
            step(false);
            s1.events.clear();
            s2.events.clear();
        }
        CHECK(findPlayer(hs, s1.localId)->primary == WeaponId::Awp);
        CHECK(findPlayer(s1, s1.localId)->primary == WeaponId::Awp);
        for (int i = 0; i < 64 * 8 && hs.phase == Phase::Freeze; ++i) {
            step(false);
            s1.events.clear();
            s2.events.clear();
        }
        CHECK(hs.phase == Phase::Live);
        for (int i = 0; i < 64; ++i) {
            step(false);
            s1.events.clear();
            s2.events.clear();
        }
        hs.pauseBots = true; // (a clean measurement of movement)
        const Vec3 startPos = findPlayer(hs, s1.localId)->pos;
        for (int i = 0; i < 64 * 2; ++i) {
            step(findPlayer(hs, s1.localId)->alive);
            s1.events.clear();
            s2.events.clear();
        }
        for (int i = 0; i < 32; ++i) {
            step(false);
            s1.events.clear();
            s2.events.clear();
        }
        const Player& anaOnHost = *findPlayer(hs, s1.localId);
        const Player& anaOnClient = *findPlayer(s1, s1.localId);
        const Player& anaOnOther = *findPlayer(s2, s1.localId);
        CHECK(distXZ(anaOnHost.pos, startPos) > 1.0f); // the host moved them, from what they pressed
        CHECK(distXZ(anaOnHost.pos, startPos) < 2.0f * 7.2f);
        const float own = distXZ(anaOnHost.pos, anaOnClient.pos), other = distXZ(anaOnHost.pos, anaOnOther.pos);
        std::printf("    net (loss %.0f%%, %.0f ms): Ana's position error %.3f m on their PC, %.3f m on the other client\n", bad.lossPercent, bad.latencyMs, own, other);
        CHECK(own < 0.25f && other < 0.35f);
        hs.pauseBots = false;

        // Play the match out: the clients see the same score, deaths and result as the host.
        int guard = 0;
        while (hs.phase != Phase::MatchOver && guard++ < 64 * 960) {
            step(false);
            for (const SimEvent& e : s1.events) clientKillEvents += e.kind == SimEventKind::PlayerKill;
            s1.events.clear();
            s2.events.clear();
        }
        CHECK(hs.phase == Phase::MatchOver);
        for (int i = 0; i < 64 * 2; ++i) {
            step(false);
            for (const SimEvent& e : s1.events) clientKillEvents += e.kind == SimEventKind::PlayerKill;
            s1.events.clear();
            s2.events.clear();
        }
        int hostKills = 0;
        for (const Player& p : hs.players) hostKills += p.deaths;
        std::printf("    net match: host %d - %d, client %d - %d; %d deaths on the host, %d kill events reached a client\n", hs.scoreT, hs.scoreCT,
                    s1.scoreT, s1.scoreCT, hostKills, clientKillEvents);
        CHECK(s1.phase == Phase::MatchOver && s2.phase == Phase::MatchOver);
        CHECK(s1.scoreT == hs.scoreT && s1.scoreCT == hs.scoreCT && s2.scoreT == hs.scoreT && s1.matchWinner == hs.matchWinner);
        CHECK(clientKillEvents >= hostKills - 1 && clientKillEvents <= hostKills); // (the first second's kills all arrive once)
        for (size_t i = 0; i < hs.players.size(); ++i) {
            CHECK(s2.players[i].kills == hs.players[i].kills && s2.players[i].deaths == hs.players[i].deaths);
            CHECK(s2.players[i].alive == hs.players[i].alive);
        }
        // Someone dropping out mid-match: an AI soldier takes their place.
        const int benId = s2.localId;
        c2.leave();
        for (int i = 0; i < 64; ++i) {
            now += dt;
            host.hostTick(hs, inputOf(hs), dt, now);
            hs.events.clear();
        }
        CHECK(!findPlayer(hs, benId)->human);
        host.leave();
        c1.leave();
    }
    {   // what a full 12-a-side match costs the host per connected player
        double now = 400.0;
        std::string err;
        NetSession host, client;
        CHECK(host.host(0, "Hosty", true, &err));
        CHECK(client.join("127.0.0.1:" + std::to_string(host.port()), host.code(), "Ana", true, &err));
        for (int i = 0; i < 128 && client.status() != NetStatus::Lobby; ++i) netPump({&host, &client}, now, 1);
        host.setMatchOptions(Objective::Points, 12, "test", 1u);
        netPump({&host, &client}, now, 20);
        CHECK(host.startMatch(99u) && host.takeMatchStart());
        for (int i = 0; i < 256 && client.status() != NetStatus::Match; ++i) netPump({&host, &client}, now, 1);
        CHECK(client.takeMatchStart());
        GameState hs = host.buildMatch(), cs = client.buildMatch();
        enableFreeArsenal(hs);
        hs.phase = Phase::Live;
        hs.phaseTime = 600.0f;
        const uint64_t before = host.bytesSent();
        const int ticks = 64 * 20;
        for (int i = 0; i < ticks; ++i) {
            now += dt;
            PlayerInput idleHost;
            idleHost.yaw = findPlayer(hs, hs.localId)->yaw;
            host.hostTick(hs, idleHost, dt, now);
            PlayerInput idleClient;
            idleClient.yaw = findPlayer(cs, cs.localId)->yaw;
            client.clientTick(cs, idleClient, dt, now);
            hs.events.clear();
            cs.events.clear();
        }
        const double kbps = static_cast<double>(host.bytesSent() - before) * 8.0 / 1000.0 / (ticks / 64.0);
        std::printf("    net: 12v12 host upload %.0f kbit/s per connected player (32 snapshots/s; 21/s above 8 players)\n", kbps);
        CHECK(kbps > 10.0 && kbps < 600.0);
    }
    createMatch(Team::T, 7, 1u);
}

// Downtown, the finished town map (levels\downtown.lvl): it loads and validates, its spawns, sites, flag, extraction and
// all twelve stations are clear and reachable on foot, and full robot matches on it play to the end with everyone in
// the streets.
static void testDowntown() {
    LevelData L;
    std::string err;
    const bool ok = loadLevelFile(levelsDirectory() + "vp_downtown.lvl", L, &err);
    CHECK(ok);
    if (!ok) {
        std::printf("    %s\n", err.c_str());
        return;
    }
    const std::vector<std::string> issues = validateLevel(L);
    for (const std::string& s : issues) std::printf("    downtown: %s\n", s.c_str());
    CHECK(issues.empty());
    CHECK(L.name == "vp_downtown" && L.model.empty() && L.stationSpots.size() == 12 && L.hasFlag && L.hasExtract);
    CHECK(L.spawnsT.size() >= 5 && L.spawnsCT.size() >= 5 && L.hasSite[0] && L.hasSite[1] && L.callouts.size() >= 10);
    {   // what the town is made of
        int doors = 0, lamps = 0, cars = 0, buildings = 0, trains = 0;
        for (const MapProp& p : L.props) {
            doors += p.type == PropType::Door;
            if (const PropModelDef* d = propModelOf(p)) {
                lamps += d->lamp;
                cars += d->category == "Vehicles";
                trains += d->category == "Rail" && d->solid;
                buildings += d->category == "Buildings" || d->category == "Townhouses" || d->category == "Shops" || d->category == "Industrial";
            }
        }
        std::printf("    downtown: %zu brushes, %zu props (%d doors, %d lamps, %d cars, %d train cars, %d buildings), %zu sounds\n",
                    L.brushes.size(), L.props.size(), doors, lamps, cars, trains, buildings, L.sounds.size());
        CHECK(doors >= 8 && lamps >= 20 && cars >= 10 && trains >= 6 && buildings >= 20 && !L.sounds.empty());
    }
    setActiveMap(buildGameMap(L));
    const GameMap& m = getGameMap();
    for (const auto& sp : m.spawnsT) CHECK(!circleHitsWorld(m, sp.x, sp.z, sp.y, MatchConfig::kStandHeight, MatchConfig::kPlayerRadius));
    for (const auto& sp : m.spawnsCT) CHECK(!circleHitsWorld(m, sp.x, sp.z, sp.y, MatchConfig::kStandHeight, MatchConfig::kPlayerRadius));
    const Vec3 tSpawn{m.spawnsT[0].x, m.spawnsT[0].y, m.spawnsT[0].z}, ctSpawn{m.spawnsCT[0].x, m.spawnsCT[0].y, m.spawnsCT[0].z};
    CHECK(findNavPath(m, tSpawn, ctSpawn).size() > 1);
    for (const auto& site : m.sites) {
        const bool reached = findNavPath(m, tSpawn, {site.x, site.y, site.z}).size() > 1 && findNavPath(m, ctSpawn, {site.x, site.y, site.z}).size() > 1;
        if (!reached) std::printf("    downtown: site %c not reached\n", site.label);
        CHECK(reached);
    }
    CHECK(findNavPath(m, m.flagSpot, m.extractSpot).size() > 1);

    GameState s = createStrikeMatch(4, 77u);
    CHECK(s.strike.stations.size() == 12);
    for (const auto& st : s.strike.stations) {
        const Vec3 dock = strikeStationDock(st);
        const bool clear = !circleHitsWorld(m, st.pos.x, st.pos.z, st.pos.y + 0.1f, 1.8f, 0.35f) &&
                           !circleHitsWorld(m, dock.x, dock.z, dock.y + 0.1f, 1.6f, MatchConfig::kPlayerRadius);
        const bool reached = findNavPath(m, tSpawn, dock).size() > 1;
        if (!clear || !reached)
            std::printf("    downtown: station %d at %.2f %.2f %s\n", st.id, st.pos.x - 20.0f, st.pos.z - 20.0f, clear ? "not reached" : "overlaps the level");
        CHECK(clear && reached);
    }
    for (const MapProp& p : m.props) { // bots walk through every door: both sides of it are reachable
        if (p.type != PropType::Door) continue;
        const float ax = std::sin(p.yaw), az = std::cos(p.yaw); // across the wall
        for (float side : {-1.0f, 1.0f}) {
            const Vec3 q{p.x + ax * side * 1.0f, p.y + 0.05f, p.z + az * side * 1.0f};
            const bool reached = findNavPath(m, tSpawn, q).size() > 1;
            if (!reached) std::printf("    downtown: door at %.2f %.2f not walked through\n", p.x - 20.0f, p.z - 20.0f);
            CHECK(reached);
        }
    }

    // Full matches, a solo squad and a full one: they finish, the squad gets stations, nobody leaves the streets.
    // US_STRIKE_SEEDS=n plays n matches per squad size (1, 2 and 4) for a balance look.
    const float dt = 1.0f / 64.0f;
    const int runs = testEnv("US_STRIKE_SEEDS") ? std::max(1, std::atoi(testEnv("US_STRIKE_SEEDS"))) : 0;
    std::vector<std::pair<int, uint32_t>> matches{{1, 501u}, {4, 504u}};
    for (int run = 0; run < runs; ++run)
        for (int squad : {1, 2, 4}) matches.push_back({squad, 600u + squad + 31u * run});
    for (const auto& [squad, seed] : matches) {
        GameState g = createStrikeMatch(squad, seed);
        g.autopilotHuman = true;
        float t = 0.0f;
        bool sane = true;
        int kills = 0;
        while (g.phase != Phase::MatchOver && t < StrikeConfig::kMatchTime + 30.0f) {
            tickMatch(g, dt, idle(human(g)));
            g.events.clear();
            t += dt;
            for (const auto& p : g.players)
                if (p.alive && (!std::isfinite(p.pos.x) || p.pos.x < 16.5f || p.pos.x > m.width - 16.5f || p.pos.z < 16.5f ||
                                p.pos.z > m.depth - 16.5f || p.pos.y < -0.01f || p.pos.y > 7.5f)) {
                    if (sane) std::printf("    out of bounds: %s at %.2f %.2f %.2f, %.0fs\n", p.name.c_str(), p.pos.x, p.pos.y, p.pos.z, t);
                    sane = false;
                }
        }
        for (const auto& p : g.players) kills += p.kills;
        const RoundEndReason why = g.roundHistory.empty() ? RoundEndReason::None : g.roundHistory.back().reason;
        std::printf("    downtown x%d: %s (%s) after %.0fs; stations left %d/%zu, %d kills, respawns left %d\n", squad,
                    g.phase == Phase::MatchOver ? teamName(g.matchWinner) : "unfinished",
                    why == RoundEndReason::FlagCaptured ? "flag captured" : why == RoundEndReason::SquadWiped ? "squad wiped" : "time", t,
                    strikeStationsLeft(g), g.strike.stations.size(), kills, g.strike.respawnsLeft);
        CHECK(sane);
        CHECK(g.phase == Phase::MatchOver);
        CHECK(kills > 3 && strikeStationsLeft(g) < static_cast<int>(g.strike.stations.size()));
    }
    createMatch(Team::T, 7, 1u); // (classic team names back)
    setActiveMap(makeDustyardMap());
}

static GameMap bakeTestMap(bool lightInRoom) {
    LevelData L;
    L.width = L.depth = 24.0f;
    L.ground = SurfaceMat::DevFloor;
    auto box = [&](float x0, float y0, float z0, float x1, float y1, float z1, SurfaceMat m) {
        Brush b;
        b.mn = {x0, y0, z0};
        b.mx = {x1, y1, z1};
        b.mat = m;
        L.brushes.push_back(b);
    };
    box(5, 0, 2, 6, 3, 20, SurfaceMat::Brick);       // a free-standing brick wall (for red colour-bleeding check)
    // A sealed room (no openings) at x 14..20, z 4..10.
    box(14, 0, 4, 20, 3, 4.3f, SurfaceMat::DevGrey);
    box(14, 0, 9.7f, 20, 3, 10, SurfaceMat::DevGrey);
    box(14, 0, 4.3f, 14.3f, 3, 9.7f, SurfaceMat::DevGrey);
    box(19.7f, 0, 4.3f, 20, 3, 9.7f, SurfaceMat::DevGrey);
    box(14, 3, 4, 20, 3.3f, 10, SurfaceMat::DevDark);
    if (lightInRoom) {
        MapLight l;
        l.pos = {17.0f, 2.4f, 7.0f};
        l.intensity = 8.0f;
        l.range = 8.0f;
        L.lights.push_back(l);
    }
    return buildGameMap(L);
}

static void testLightBake() {
    BakeSettings bs;
    GameMap dark = bakeTestMap(false);
    LightBake b = bakeLighting(dark, bs);
    std::printf("    test scene: %dx%d atlas, %zu faces, %lld rays, %.2f s\n", b.atlasW, b.atlasH, b.faces.size(), b.rays, b.seconds);
    bool finite = true;
    for (float v : b.texels)
        if (!std::isfinite(v) || v < 0.0f) finite = false;
    CHECK(finite);
    Vec3 ind;
    float vis = 0.0f;
    const Vec3 up{0, 1, 0};
    // Open ground: full sun and plenty of sky light.
    CHECK(b.sample({2.0f, 0.0f, 12.0f}, up, ind, vis));
    CHECK(vis > 0.95f);
    CHECK(ind.y > 0.2f);
    // Just behind the wall (the sun is toward -X/-Z): in its shadow.
    CHECK(b.sample({6.4f, 0.0f, 12.0f}, up, ind, vis));
    CHECK(vis < 0.3f);
    // Inside the sealed room: no sun and almost no light.
    Vec3 roomInd;
    CHECK(b.sample({17.0f, 0.0f, 7.0f}, up, roomInd, vis));
    CHECK(vis < 0.05f);
    CHECK(roomInd.x + roomInd.y + roomInd.z < 0.05f);
    // Colour bleeding: the floor beside the orange wall is redder than open floor.
    Vec3 nearWall, farFloor;
    CHECK(b.sample({4.6f, 0.0f, 12.0f}, up, nearWall, vis));
    CHECK(b.sample({10.5f, 0.0f, 18.0f}, up, farFloor, vis));
    CHECK(nearWall.x / std::max(1e-4f, nearWall.z) > farFloor.x / std::max(1e-4f, farFloor.z) * 1.1f);
    // Probes: outside bright from above, inside the room dark.
    Vec3 cube[6];
    b.ambientAt({2.0f, 1.0f, 12.0f}, cube);
    CHECK(cube[2].y > 0.2f);
    b.ambientAt({17.0f, 1.0f, 7.0f}, cube);
    CHECK(cube[2].x + cube[2].y + cube[2].z < 0.1f);

    // A light inside the room lights its floor and the probes.
    LightBake lit = bakeLighting(bakeTestMap(true), bs);
    CHECK(lit.sample({17.0f, 0.0f, 7.0f}, up, roomInd, vis));
    CHECK(roomInd.y > 0.3f);
    lit.ambientAt({17.0f, 1.0f, 7.0f}, cube);
    CHECK(cube[3].y > 0.05f || cube[2].y > 0.2f);
}

static void testDevTestroomBakes() {
    LevelData L;
    std::string err;
    CHECK(loadLevelFile(levelsDirectory() + "vp_testroom.lvl", L, &err));
    GameMap m = buildGameMap(L);
    BakeSettings bs;
    LightBake b = bakeLighting(m, bs);
    std::printf("    dev_testroom bake: %dx%d atlas, %zu faces, %zu lights, %lld rays, %.2f s\n", b.atlasW, b.atlasH, b.faces.size(),
                m.lights.size(), b.rays, b.seconds);
    bool finite = true;
    for (float v : b.texels)
        if (!std::isfinite(v) || v < 0.0f) finite = false;
    CHECK(finite);
    CHECK(b.seconds < 60.0);
    CHECK(!m.lights.empty()); // light panels generate lights
    // The mid corridor floor (under its ceiling) gets no sun but is lit by its panels.
    Vec3 ind;
    float vis = 1.0f;
    CHECK(b.sample({32.0f, 0.0f, 28.0f}, {0, 1, 0}, ind, vis));
    std::printf("    mid corridor floor: indirect %.3f %.3f %.3f  sun %.2f\n", ind.x, ind.y, ind.z, vis);
    CHECK(vis < 0.1f);
    CHECK(ind.y > 0.15f);
}

static void testBakeCache() {
    char tmp[MAX_PATH];
    GetTempPathA(MAX_PATH, tmp);
    // A fresh folder per run, removed afterwards.
    std::string dir = std::string(tmp) + "us_bake_cache_test_" + std::to_string(GetCurrentProcessId()) + "_" +
                      std::to_string(GetTickCount64()) + "\\";
    BakeSettings bs;
    bs.gatherRays = 16;
    bs.bounceRays = 4;
    bs.probeRays = 6;
    GameMap m = bakeTestMap(true);
    bool cached = true;
    LightBake a = bakeLightingCached(m, bs, dir, &cached);
    bool firstWasCached = cached;
    LightBake b = bakeLightingCached(m, bs, dir, &cached);
    CHECK(cached);
    CHECK(b.baked && b.atlasW == a.atlasW && b.atlasH == a.atlasH);
    CHECK(b.texels == a.texels);
    CHECK(b.probes.size() == a.probes.size());
    // Moving the light invalidates the cache.
    m.lights[0].pos.x += 0.5f;
    bakeLightingCached(m, bs, dir, &cached);
    CHECK(!cached);
    CHECK(!firstWasCached);
    std::printf("    cache reload %.3f s (bake %.3f s)\n", b.seconds, a.seconds);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((dir + "*.lmc").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do DeleteFileA((dir + fd.cFileName).c_str());
        while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryA(dir.c_str());
}

// ---------------------------------------------------------------------------------------------------------
// Audio
// ---------------------------------------------------------------------------------------------------------

static std::vector<uint8_t> makeWav(int fmtTag, int ch, int rate, int bits, const std::vector<uint8_t>& data, bool extensible = false) {
    std::vector<uint8_t> b;
    auto put32 = [&](uint32_t v) {
        for (int i = 0; i < 4; ++i) b.push_back(static_cast<uint8_t>(v >> (8 * i)));
    };
    auto put16 = [&](uint16_t v) {
        b.push_back(static_cast<uint8_t>(v));
        b.push_back(static_cast<uint8_t>(v >> 8));
    };
    auto tag = [&](const char* t) { b.insert(b.end(), t, t + 4); };
    uint32_t fmtLen = extensible ? 40 : 16;
    tag("RIFF");
    put32(static_cast<uint32_t>(4 + 8 + fmtLen + 8 + data.size()));
    tag("WAVE");
    tag("fmt ");
    put32(fmtLen);
    put16(static_cast<uint16_t>(extensible ? 0xFFFE : fmtTag));
    put16(static_cast<uint16_t>(ch));
    put32(static_cast<uint32_t>(rate));
    put32(static_cast<uint32_t>(rate * ch * bits / 8));
    put16(static_cast<uint16_t>(ch * bits / 8));
    put16(static_cast<uint16_t>(bits));
    if (extensible) {
        put16(22);
        put16(static_cast<uint16_t>(bits));
        put32(3);
        put16(static_cast<uint16_t>(fmtTag)); // the sub-format GUID starts with the format tag
        for (int i = 0; i < 14; ++i) b.push_back(0);
    }
    tag("data");
    put32(static_cast<uint32_t>(data.size()));
    b.insert(b.end(), data.begin(), data.end());
    return b;
}

static void testWavDecode() {
    auto approx = [](float a, float b) { return std::fabs(a - b) < 1e-3f; };
    {
        std::vector<uint8_t> d = {0, 0, 0x00, 0x40, 0x00, 0xC0, 0xFF, 0x7F}; // 0, 0.5, -0.5, ~1
        SoundClip c;
        CHECK(decodeWav(makeWav(1, 1, 22050, 16, d), c));
        CHECK(c.channels == 1 && c.rate == 22050 && c.frames() == 4);
        CHECK(c.frames() == 4 && approx(c.data[0], 0.0f) && approx(c.data[1], 0.5f) && approx(c.data[2], -0.5f) && c.data[3] > 0.99f);
    }
    {
        std::vector<uint8_t> d = {0x00, 0x00, 0x40, 0x00, 0x00, 0xC0}; // one stereo frame: L 0.5, R -0.5 (24-bit)
        SoundClip c;
        CHECK(decodeWav(makeWav(1, 2, 48000, 24, d), c));
        CHECK(c.channels == 2 && c.frames() == 1);
        CHECK(c.data.size() == 2 && approx(c.data[0], 0.5f) && approx(c.data[1], -0.5f));
    }
    {
        float f[2] = {0.25f, -0.75f};
        std::vector<uint8_t> d(sizeof(f));
        std::memcpy(d.data(), f, sizeof(f));
        SoundClip c;
        CHECK(decodeWav(makeWav(3, 1, 44100, 32, d), c));
        CHECK(c.frames() == 2 && approx(c.data[0], 0.25f) && approx(c.data[1], -0.75f));
        SoundClip e;
        CHECK(decodeWav(makeWav(3, 1, 44100, 32, d, true), e)); // WAVE_FORMAT_EXTENSIBLE float
        CHECK(e.frames() == 2 && approx(e.data[1], -0.75f));
    }
    {
        SoundClip c;
        std::vector<uint8_t> bad = makeWav(1, 1, 44100, 16, {0, 0});
        bad[0] = 'X';
        CHECK(!decodeWav(bad, c));
        CHECK(!decodeWav(makeWav(2, 1, 44100, 4, {0, 0}), c)); // ADPCM: not supported
        CHECK(!decodeWav({}, c));
    }
}

static void testSoundBankVariations() {
    char tmp[MAX_PATH];
    GetTempPathA(MAX_PATH, tmp);
    std::string dir = std::string(tmp) + "us_snd_" + std::to_string(GetCurrentProcessId()) + "_" + std::to_string(GetTickCount()) + "\\";
    CreateDirectoryA(dir.c_str(), nullptr);
    std::vector<uint8_t> wav = makeWav(1, 1, 44100, 16, {0, 0, 0, 0x40, 0, 0, 0, 0});
    const char* files[] = {"test_shot_01.wav", "test_shot_02.wav", "Hit.wav", "notes_v2.wav", "broken.wav"};
    for (const char* f : files) {
        FILE* fp = nullptr;
        if (fopen_s(&fp, (dir + f).c_str(), "wb") == 0 && fp) {
            if (std::string(f) == "broken.wav") std::fputs("this is not a wav file", fp);
            else std::fwrite(wav.data(), 1, wav.size(), fp);
            std::fclose(fp);
        }
    }
    SoundBank bank;
    CHECK(bank.loadDirectory(dir) == 4); // the broken file is skipped
    CHECK(bank.variations("test_shot") == 2);
    CHECK(bank.has("hit"));      // names are case-insensitive
    CHECK(bank.has("notes_v2")); // only a purely numeric suffix marks a variation
    uint32_t rng = 7;
    const SoundClip* last = nullptr;
    bool repeated = false;
    std::vector<const SoundClip*> seen;
    for (int i = 0; i < 20; ++i) {
        const SoundClip* c = bank.pick("test_shot", rng);
        if (c == last) repeated = true;
        if (std::find(seen.begin(), seen.end(), c) == seen.end()) seen.push_back(c);
        last = c;
    }
    CHECK(!repeated);
    CHECK(seen.size() == 2);
    const SoundClip* hit = bank.pick({"missing_sound", "hit"}, rng);
    CHECK(hit != nullptr && hit->name == "hit");
    CHECK(bank.pick({"missing_sound"}, rng) == nullptr);
    for (const char* f : files) DeleteFileA((dir + f).c_str());
    RemoveDirectoryA(dir.c_str());
}

static std::vector<float> renderMix(AudioMixer& m, float seconds) {
    int frames = static_cast<int>(seconds * kAudioRate);
    std::vector<float> out(static_cast<size_t>(frames) * 2);
    for (int i = 0; i < frames; i += 512) m.render(out.data() + static_cast<size_t>(i) * 2, std::min(512, frames - i));
    return out;
}

static float rmsChannel(const std::vector<float>& b, int ch, float t0, float t1) {
    int i0 = static_cast<int>(t0 * kAudioRate), i1 = std::min(static_cast<int>(t1 * kAudioRate), static_cast<int>(b.size() / 2));
    double s = 0.0;
    for (int i = i0; i < i1; ++i) s += double(b[i * 2 + ch]) * b[i * 2 + ch];
    return i1 > i0 ? static_cast<float>(std::sqrt(s / (i1 - i0))) : 0.0f;
}

// Share of the signal's energy in its fast changes (a rough "brightness").
static float brightness(const std::vector<float>& b, int ch, float t0, float t1) {
    int i0 = static_cast<int>(t0 * kAudioRate) + 1, i1 = std::min(static_cast<int>(t1 * kAudioRate), static_cast<int>(b.size() / 2));
    double e = 1e-12, d = 0.0;
    for (int i = i0; i < i1; ++i) {
        float x = b[i * 2 + ch], p = b[(i - 1) * 2 + ch];
        e += double(x) * x;
        d += double(x - p) * (x - p);
    }
    return static_cast<float>(d / e);
}

static void quietMixer(AudioMixer& m, float yaw = 0.0f) {
    m.setVolumes(1.0f, 1.0f, 1.0f, false);
    ListenerState l;
    l.pos = {0.0f, 1.7f, 0.0f};
    l.yaw = yaw;
    l.valid = true;
    m.setListener(l);
    Environment e;
    e.wet = 0.0f;
    e.early = 0.0f;
    m.setEnvironment(e);
}

static VoiceDesc noiseAt(const Vec3& pos, float dur = 0.4f) {
    VoiceDesc d;
    d.synth.kind = 0;
    d.synth.dur = dur;
    d.synth.filterAlpha = 1.0f; // white noise
    d.synth.gainL = d.synth.gainR = 0.25f;
    d.synth.rng = 99;
    d.spatial = true;
    d.pos = pos;
    d.refDist = 6.0f;
    d.reverbSend = 0.0f;
    return d;
}

// Zero crossings per second of one channel: a rough pitch for a tone.
static float crossingRate(const std::vector<float>& b, float t0, float t1) {
    int i0 = static_cast<int>(t0 * kAudioRate) + 1, i1 = std::min(static_cast<int>(t1 * kAudioRate), static_cast<int>(b.size() / 2));
    int n = 0;
    for (int i = i0; i < i1; ++i) n += (b[i * 2] >= 0.0f) != (b[(i - 1) * 2] >= 0.0f) ? 1 : 0;
    return i1 > i0 ? n / ((i1 - i0) / static_cast<float>(kAudioRate)) : 0.0f;
}

// The robots' synthesized sounds: a power-down falls in pitch and dies away, a hum holds steady, a clank strikes and
// rings out; nothing blows up.
static void testRobotSounds() {
    auto play = [](const AudioVoice& v, float seconds) {
        AudioMixer m;
        quietMixer(m);
        VoiceDesc d;
        d.synth = v;
        d.spatial = false;
        d.reverbSend = 0.0f;
        m.play(d);
        return renderMix(m, seconds);
    };
    auto finite = [](const std::vector<float>& b) {
        for (float x : b)
            if (!std::isfinite(x) || std::fabs(x) > 4.0f) return false;
        return true;
    };
    std::vector<float> down = play(servoVoice(2, 1.4f, 640.0f, 45.0f, 0.0f, 7u, 0.3f), 1.6f);
    CHECK(finite(down));
    CHECK(rmsChannel(down, 0, 0.05f, 0.3f) > rmsChannel(down, 0, 1.0f, 1.3f) * 3.0f);
    CHECK(crossingRate(down, 0.05f, 0.3f) > crossingRate(down, 0.8f, 1.1f) * 2.0f);
    CHECK(rmsChannel(down, 0, 1.45f, 1.6f) < 1e-4f);
    std::vector<float> hum = play(servoVoice(1, 1.35f, 105.0f, 106.0f, 0.0f, 9u, 0.05f), 1.35f);
    CHECK(finite(hum));
    const float h1 = rmsChannel(hum, 0, 0.4f, 0.6f), h2 = rmsChannel(hum, 0, 0.75f, 0.95f);
    CHECK(h1 > 1e-3f && std::fabs(h1 - h2) < 0.2f * h1);
    CHECK(rmsChannel(hum, 0, 0.0f, 0.02f) < h1 * 0.5f); // fades in (no click)
    std::vector<float> clank = play(clankVoice(5, 0.08f, 640.0f, 0.1f, 1.2f, 1.0f, 11u, 0.4f), 1.5f);
    CHECK(finite(clank));
    CHECK(rmsChannel(clank, 0, 0.0f, 0.15f) > 1e-3f);
    CHECK(rmsChannel(clank, 0, 0.0f, 0.15f) > rmsChannel(clank, 0, 1.2f, 1.5f) * 10.0f);
}

static void testSpatialAudio() {
    { // to the right: louder in the right ear
        AudioMixer m;
        quietMixer(m);
        m.play(noiseAt({4.0f, 1.7f, 0.0f}));
        auto b = renderMix(m, 0.3f);
        CHECK(rmsChannel(b, 1, 0.0f, 0.3f) > rmsChannel(b, 0, 0.0f, 0.3f) * 1.8f);
        // ...and the right ear hears it first (time difference between the ears).
        int bestLag = 0;
        double best = -1e30;
        for (int lag = -40; lag <= 40; ++lag) {
            double s = 0.0;
            for (int i = 2000; i < 10000; ++i) s += double(b[i * 2]) * b[(i - lag) * 2 + 1];
            if (s > best) {
                best = s;
                bestLag = lag;
            }
        }
        CHECK(bestLag >= 10 && bestLag <= 35);
    }
    { // turned around, the same sound is on the left
        AudioMixer m;
        quietMixer(m, kPi);
        m.play(noiseAt({4.0f, 1.7f, 0.0f}));
        auto b = renderMix(m, 0.3f);
        CHECK(rmsChannel(b, 0, 0.0f, 0.3f) > rmsChannel(b, 1, 0.0f, 0.3f) * 1.8f);
    }
    { // behind sounds duller than in front, both centred
        AudioMixer mf, mb;
        quietMixer(mf);
        quietMixer(mb);
        mf.play(noiseAt({0.0f, 1.7f, 4.0f}));
        mb.play(noiseAt({0.0f, 1.7f, -4.0f}));
        auto f = renderMix(mf, 0.3f), b = renderMix(mb, 0.3f);
        CHECK(brightness(b, 0, 0.0f, 0.3f) < brightness(f, 0, 0.0f, 0.3f) * 0.85f);
        CHECK(std::fabs(rmsChannel(f, 0, 0.0f, 0.3f) - rmsChannel(f, 1, 0.0f, 0.3f)) < rmsChannel(f, 0, 0.0f, 0.3f) * 0.05f);
    }
    { // through a wall: quieter and muffled
        AudioMixer mo, mc;
        quietMixer(mo);
        quietMixer(mc);
        VoiceDesc d = noiseAt({0.0f, 1.7f, 5.0f});
        mc.play(d);
        d.occlusion = 1.0f;
        mo.play(d);
        auto c = renderMix(mc, 0.3f), o = renderMix(mo, 0.3f);
        CHECK(rmsChannel(o, 0, 0.0f, 0.3f) < rmsChannel(c, 0, 0.0f, 0.3f) * 0.4f);
        CHECK(brightness(o, 0, 0.0f, 0.3f) < brightness(c, 0, 0.0f, 0.3f) * 0.3f);
    }
    { // distance: further is quieter
        AudioMixer mn, mfar;
        quietMixer(mn);
        quietMixer(mfar);
        mn.play(noiseAt({0.0f, 1.7f, 5.0f}));
        mfar.play(noiseAt({0.0f, 1.7f, 30.0f}));
        auto n = renderMix(mn, 0.3f), fr = renderMix(mfar, 0.3f);
        CHECK(rmsChannel(fr, 0, 0.0f, 0.3f) < rmsChannel(n, 0, 0.0f, 0.3f) * 0.35f);
    }
    { // scheduled start (speed of sound): silent until it arrives
        AudioMixer m;
        quietMixer(m);
        VoiceDesc d = noiseAt({0.0f, 1.7f, 5.0f});
        d.startDelay = 0.1f;
        m.play(d);
        auto b = renderMix(m, 0.25f);
        CHECK(rmsChannel(b, 0, 0.0f, 0.095f) < 1e-6f);
        CHECK(rmsChannel(b, 0, 0.11f, 0.2f) > 0.01f);
    }
}

static void testReverbLimiterAndCancel() {
    { // a room keeps ringing after the sound stops; a dry space does not
        auto tail = [](float wet) {
            AudioMixer m;
            quietMixer(m);
            Environment e;
            e.wet = wet;
            e.reverbTime = 1.5f;
            e.early = 0.3f;
            e.earlyDelay = 0.02f;
            m.setEnvironment(e);
            VoiceDesc d = noiseAt({0.0f, 1.7f, 3.0f}, 0.05f);
            d.reverbSend = 0.5f;
            m.play(d);
            auto b = renderMix(m, 0.7f);
            return rmsChannel(b, 0, 0.3f, 0.6f);
        };
        CHECK(tail(0.4f) > 1e-3f);
        CHECK(tail(0.0f) < 1e-5f);
    }
    { // forty explosions at once: loud, but never past full scale and never NaN
        AudioMixer m;
        quietMixer(m);
        for (int i = 0; i < 40; ++i) {
            VoiceDesc d;
            d.synth = AudioVoice{3, 0.0f, 0.6f, 115.0f, 32.0f, 0.9f, 0.9f, 0.14f};
            d.synth.rng = 1000u + i;
            d.gain = 3.0f;
            d.reverbSend = 0.5f;
            m.play(d);
        }
        auto b = renderMix(m, 0.5f);
        float peak = 0.0f;
        bool finite = true;
        for (float x : b) {
            finite = finite && std::isfinite(x);
            peak = std::max(peak, std::fabs(x));
        }
        CHECK(finite);
        CHECK(peak <= 1.0f);
        CHECK(peak > 0.5f);
    }
    { // an interrupted reload: its clicks that have not started yet never play
        AudioMixer m;
        quietMixer(m);
        VoiceDesc d = noiseAt({0.0f, 1.7f, 2.0f}, 0.05f);
        d.startDelay = 0.2f;
        d.tag = 1003;
        m.play(d);
        renderMix(m, 0.05f);
        m.cancelTag(1003);
        auto b = renderMix(m, 0.4f);
        CHECK(rmsChannel(b, 0, 0.0f, 0.4f) < 1e-6f);
        CHECK(m.activeVoices() == 0);
    }
    { // muted: silence
        AudioMixer m;
        quietMixer(m);
        m.setVolumes(1.0f, 1.0f, 1.0f, true);
        m.play(noiseAt({0.0f, 1.7f, 2.0f}));
        auto b = renderMix(m, 0.1f);
        CHECK(rmsChannel(b, 0, 0.0f, 0.1f) == 0.0f);
    }
}

static void testAcoustics() {
    GameMap m;
    m.boxes.clear();
    m.ramps.clear();
    m.boxes.push_back({-0.5f, 0.5f, 0.0f, 4.0f, -5.0f, 5.0f, BoxKind::Wall, SurfaceMat::Concrete});
    const Vec3 ear{-3.0f, 1.7f, 0.0f};
    CHECK(soundOcclusion(m, ear, {3.0f, 1.7f, 0.0f}) >= 0.6f);  // straight through the wall
    CHECK(soundOcclusion(m, ear, {-3.0f, 1.7f, 3.0f}) == 0.0f); // same side
    CHECK(std::fabs(solidAlongSegment(m, ear, {3.0f, 1.7f, 0.0f}) - 1.0f) < 0.01f);

    GameMap shortWall = m;
    shortWall.boxes[0].minZ = -1.0f;
    shortWall.boxes[0].maxZ = 1.0f;
    float corner = soundOcclusion(shortWall, ear, {3.0f, 1.7f, 0.0f});
    CHECK(corner > 0.2f && corner < 0.6f); // heard around the end of the wall

    GameMap cover = m;
    cover.boxes[0].maxY = 1.0f;
    float over = soundOcclusion(cover, {-3.0f, 1.2f, 0.0f}, {3.0f, 0.5f, 0.0f});
    CHECK(over > 0.3f && over < 0.4f); // over the top of low cover

    GameMap open;
    open.boxes.clear();
    GameMap room;
    room.boxes = {
        {-0.3f, 0.0f, 0.0f, 4.0f, 0.0f, 10.0f, BoxKind::Wall, SurfaceMat::Concrete},
        {10.0f, 10.3f, 0.0f, 4.0f, 0.0f, 10.0f, BoxKind::Wall, SurfaceMat::Concrete},
        {0.0f, 10.0f, 0.0f, 4.0f, -0.3f, 0.0f, BoxKind::Wall, SurfaceMat::Concrete},
        {0.0f, 10.0f, 0.0f, 4.0f, 10.0f, 10.3f, BoxKind::Wall, SurfaceMat::Concrete},
        {-0.3f, 10.3f, 4.0f, 4.3f, -0.3f, 10.3f, BoxKind::Wall, SurfaceMat::Concrete},
    };
    Environment eo = probeAcousticSpace(open, {5.0f, 1.7f, 5.0f});
    Environment er = probeAcousticSpace(room, {5.0f, 1.7f, 5.0f});
    CHECK(eo.enclosure < 0.05f);
    CHECK(er.enclosure > 0.9f);
    CHECK(er.wet > eo.wet * 1.5f);
    CHECK(er.early > eo.early);

    GameMap floors;
    floors.boxes = {
        {2.0f, 3.0f, 0.0f, 1.0f, 2.0f, 3.0f, BoxKind::Crate, SurfaceMat::WoodCrate},
        {5.0f, 6.0f, 0.0f, 0.5f, 5.0f, 6.0f, BoxKind::Platform, SurfaceMat::DevMetal},
    };
    CHECK(surfaceUnderFeet(floors, {2.5f, 1.0f, 2.5f}) == SurfWood);
    CHECK(surfaceUnderFeet(floors, {5.5f, 0.5f, 5.5f}) == SurfMetal);
    CHECK(surfaceUnderFeet(floors, {8.0f, 0.0f, 8.0f}) == SurfDirt); // sand ground
    floors.ground = SurfaceMat::DevFloor;
    CHECK(surfaceUnderFeet(floors, {8.0f, 0.0f, 8.0f}) == SurfTile);
}

// ---------------------------------------------------------------------------------------------------------
// Ragdoll
// ---------------------------------------------------------------------------------------------------------

static void standingJoints(Vec3* j, float x0 = 0.0f, float z0 = 0.0f) {
    const Vec3 pose[RjCount] = {
        {0.0f, 1.00f, 0.0f},                                                                // pelvis
        {0.0f, 1.42f, 0.0f},                                                                // chest
        {0.0f, 1.68f, 0.02f},                                                               // head
        {-0.20f, 1.44f, 0.0f}, {-0.26f, 1.18f, 0.02f}, {-0.28f, 0.94f, 0.04f},              // left arm
        {0.20f, 1.44f, 0.0f},  {0.26f, 1.18f, 0.02f},  {0.28f, 0.94f, 0.04f},               // right arm
        {-0.10f, 0.95f, 0.0f}, {-0.10f, 0.52f, 0.04f}, {-0.10f, 0.09f, 0.0f},               // left leg
        {0.10f, 0.95f, 0.0f},  {0.10f, 0.52f, 0.04f},  {0.10f, 0.09f, 0.0f},                // right leg
    };
    for (int i = 0; i < RjCount; ++i) j[i] = pose[i] + Vec3{x0, 0.0f, z0};
}

static void testRagdollFallsAndSettles() {
    GameMap open;
    open.boxes.clear();
    Vec3 j[RjCount];
    standingJoints(j);
    Ragdoll r;
    r.start(j, j, 1.0f / 60.0f);
    r.push(RjChest, {0.0f, 0.0f, 3.0f});
    r.push(RjKneeL, {0.0f, 0.0f, 0.9f});
    r.push(RjKneeR, {0.0f, 0.0f, 0.9f});
    for (int f = 0; f < 60 * 5; ++f) r.step(open, 1.0f / 60.0f);
    bool finite = true, above = true;
    for (int i = 0; i < RjCount; ++i) {
        const Vec3& p = r.joint(i);
        finite = finite && std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
        above = above && p.y > 0.03f;
    }
    CHECK(finite);
    CHECK(above);                         // nothing sinks into the ground
    CHECK(r.joint(RjPelvis).y < 0.35f);   // the body ends up lying down
    CHECK(r.joint(RjHead).y < 0.40f);
    CHECK(r.joint(RjChest).z > 0.3f);     // and fell the way it was pushed
    CHECK(r.asleep());                    // then stops simulating
    float worst = 0.0f;
    for (int k = 0; k < r.linkCount(); ++k) worst = std::max(worst, std::fabs(r.linkError(k)));
    CHECK(worst < 0.06f);                 // bones keep their length
}

static float distToBox(const MapBox& b, const Vec3& p) {
    float dx = std::max({b.minX - p.x, 0.0f, p.x - b.maxX});
    float dy = std::max({b.minY - p.y, 0.0f, p.y - b.maxY});
    float dz = std::max({b.minZ - p.z, 0.0f, p.z - b.maxZ});
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

static void testLevelDetail() {
    GameMap m = makeDustyardMap();
    LevelDetail d = buildLevelDetail(m);
    // The dressing only adds to a visual copy; the level the game collides with is untouched.
    CHECK(d.visual.boxes.size() == m.boxes.size() + d.addedBoxes.size());
    bool samePrefix = true;
    for (size_t i = 0; i < m.boxes.size(); ++i) {
        const MapBox &a = d.visual.boxes[i], &b = m.boxes[i];
        samePrefix = samePrefix && a.minX == b.minX && a.maxX == b.maxX && a.minY == b.minY && a.maxY == b.maxY && a.minZ == b.minZ &&
                     a.maxZ == b.maxZ && a.mat == b.mat;
    }
    CHECK(samePrefix);
    CHECK(d.windows >= 20);
    CHECK(d.doors >= 3);
    CHECK(d.doorways >= 4);
    CHECK(!d.cables.empty());
    // Same level, same dressing.
    LevelDetail again = buildLevelDetail(m);
    bool same = again.addedBoxes.size() == d.addedBoxes.size() && again.cables.size() == d.cables.size();
    for (size_t i = 0; same && i < d.addedBoxes.size(); ++i)
        same = again.addedBoxes[i].minX == d.addedBoxes[i].minX && again.addedBoxes[i].maxY == d.addedBoxes[i].maxY &&
               again.addedBoxes[i].mat == d.addedBoxes[i].mat;
    CHECK(same);
    // Nothing to walk into: below head height no dressing reaches more than 10 cm from the level's own walls.
    float worst = 0.0f;
    for (const MapBox& b : d.addedBoxes) {
        if (b.minY > 2.0f) continue;
        for (int i = 0; i <= 2; ++i)
            for (int j = 0; j <= 2; ++j)
                for (int k = 0; k <= 2; ++k) {
                    Vec3 p{b.minX + (b.maxX - b.minX) * i * 0.5f, b.minY + (std::min(b.maxY, 2.0f) - b.minY) * j * 0.5f,
                           b.minZ + (b.maxZ - b.minZ) * k * 0.5f};
                    float nearest = 1e9f;
                    for (const MapBox& w : m.boxes) nearest = std::min(nearest, distToBox(w, p));
                    worst = std::max(worst, nearest);
                }
    }
    CHECK(worst <= 0.10f);
    // Cables hang clear of everything, above head height.
    bool cablesHigh = true;
    for (const DetailCable& c : d.cables) {
        std::vector<Vec3> pts = cablePoints(c, 16);
        for (size_t i = 1; i + 1 < pts.size(); ++i) cablesHigh = cablesHigh && pts[i].y > sampleTerrainY(m, pts[i].x, pts[i].z) + 2.5f;
    }
    CHECK(cablesHigh);
    // A level built from dev materials is left alone.
    GameMap dev;
    dev.boxes = {{0.0f, 4.0f, 0.0f, 4.0f, 0.0f, 1.0f, BoxKind::Wall, SurfaceMat::DevOrange}};
    CHECK(buildLevelDetail(dev).addedBoxes.empty());
}

// Nav cells reachable from a start cell (4-neighbour flood over open cells).
static std::vector<uint8_t> navReach(const NavGrid& g, int si, int sj) {
    std::vector<uint8_t> seen(g.blocked.size(), 0);
    std::vector<int> stack;
    auto push = [&](int i, int j) {
        if (i < 0 || j < 0 || i >= g.cols || j >= g.rows) return;
        int k = j * g.cols + i;
        if (seen[k] || g.blocked[k]) return;
        seen[k] = 1;
        stack.push_back(k);
    };
    push(si, sj);
    while (!stack.empty()) {
        int k = stack.back();
        stack.pop_back();
        int i = k % g.cols, j = k / g.cols;
        push(i + 1, j);
        push(i - 1, j);
        push(i, j + 1);
        push(i, j - 1);
    }
    return seen;
}

static float boxDistXZ(const MapBox& b, float x, float z) {
    float dx = std::max({b.minX - x, 0.0f, x - b.maxX}), dz = std::max({b.minZ - z, 0.0f, z - b.maxZ});
    return std::sqrt(dx * dx + dz * dz);
}

static void testProps() {
    GameMap m = makeDustyardMap();
    CHECK(m.props.size() >= 30);
    // One collision stand-in per prop, inside the map, not cutting into the level or into each other.
    std::vector<const MapBox*> stand;
    for (const MapBox& b : m.boxes)
        if (b.prop) stand.push_back(&b);
    CHECK(stand.size() == m.props.size());
    bool inside = true, clearOfLevel = true, clearOfProps = true;
    auto pen = [](const MapBox& a, const MapBox& b) {
        float ox = std::min(a.maxX, b.maxX) - std::max(a.minX, b.minX);
        float oy = std::min(a.maxY, b.maxY) - std::max(a.minY, b.minY);
        float oz = std::min(a.maxZ, b.maxZ) - std::max(a.minZ, b.minZ);
        return std::min({ox, oy, oz});
    };
    for (const MapBox* a : stand) {
        inside = inside && a->minX >= 1.0f && a->maxX <= m.width - 1.0f && a->minZ >= 1.0f && a->maxZ <= m.depth - 1.0f;
        for (const MapBox& b : m.boxes) {
            if (&b == a) continue;
            // Props rest on platforms (their top is the prop's floor), so only sideways overlap counts.
            if (b.kind == BoxKind::Platform && b.maxY <= a->minY + 0.01f) continue;
            float d = pen(*a, b);
            if (d > 0.01f) {
                if (b.prop) clearOfProps = clearOfProps && a->shape == BoxShape::Cylinder && b.shape == BoxShape::Cylinder &&
                                           std::hypot((a->minX + a->maxX - b.minX - b.maxX) * 0.5f, (a->minZ + a->maxZ - b.minZ - b.maxZ) * 0.5f) >= 0.59f;
                else clearOfLevel = false;
            }
        }
    }
    CHECK(inside);
    CHECK(clearOfLevel);
    CHECK(clearOfProps);
    // Props stand on the floor beneath them.
    bool grounded = true;
    for (const MapProp& pr : m.props) grounded = grounded && std::fabs(pr.y - sampleTerrainY(m, pr.x, pr.z)) < 0.02f;
    CHECK(grounded);
    // Spawns and the bomb plant zones stay clear.
    bool spawnsClear = true, sitesClear = true;
    for (const MapBox* a : stand) {
        for (const auto* list : {&m.spawnsT, &m.spawnsCT})
            for (const SpawnPoint& sp : *list) spawnsClear = spawnsClear && boxDistXZ(*a, sp.x, sp.z) > 2.0f;
        for (const BombSite& site : m.sites) sitesClear = sitesClear && boxDistXZ(*a, site.x, site.z) > site.radius;
    }
    CHECK(spawnsClear);
    CHECK(sitesClear);
    // Nothing gets cut off: every place the bots could reach before the props, they still can (unless a prop now
    // stands on it), and both teams still reach both sites.
    GameMap bare = m;
    bare.props.clear();
    addPropColliders(bare);
    bare.nav = buildNavGrid(bare);
    const SpawnPoint& t0 = m.spawnsT[0];
    int si = static_cast<int>(t0.x / m.nav.cell), sj = static_cast<int>(t0.z / m.nav.cell);
    std::vector<uint8_t> before = navReach(bare.nav, si, sj), after = navReach(m.nav, si, sj);
    int lost = 0;
    for (size_t k = 0; k < before.size(); ++k)
        if (before[k] && !after[k] && !m.nav.blocked[k]) ++lost;
    CHECK(lost == 0);
    for (const BombSite& site : m.sites) {
        for (const auto& sp : m.spawnsT) CHECK(findNavPath(m, {sp.x, sp.y, sp.z}, {site.x, site.y, site.z}).size() > 1);
        for (const auto& sp : m.spawnsCT) CHECK(findNavPath(m, {sp.x, sp.y, sp.z}, {site.x, site.y, site.z}).size() > 1);
    }
    // Round drums collide as cylinders: pushed out radially, rays past the box corner miss, rays at the middle hit
    // with an outward normal, and you can stand on the lid but not on the empty corner beside it.
    const MapBox* drum = nullptr;
    for (const MapBox* a : stand)
        if (a->shape == BoxShape::Cylinder && a->minY == 0.0f) {
            drum = a;
            break;
        }
    CHECK(drum != nullptr);
    if (drum) {
        float cx = (drum->minX + drum->maxX) * 0.5f, cz = (drum->minZ + drum->maxZ) * 0.5f, r = (drum->maxX - drum->minX) * 0.5f;
        GameMap one;
        one.boxes = {*drum};
        float pr = MatchConfig::kPlayerRadius;
        Vec2 out = resolvePlayerXZ(one, cx + 0.3f, cz + 0.2f, 0.0f, MatchConfig::kStandHeight, pr);
        CHECK(std::fabs(std::hypot(out.x - cx, out.z - cz) - (r + pr)) < 0.01f);
        // Diagonally off the corner: inside the box's padded footprint but clear of the round side.
        float diag = (r + pr) * 0.80f;
        CHECK(!circleHitsWorld(one, cx + diag, cz + diag, 0.0f, MatchConfig::kStandHeight, pr));
        std::vector<PlayerHitbox> none;
        Vec3 from{cx + 2.0f, 0.5f, cz + 2.0f};
        RayHit corner = raycastWorld(one, from + Vec3{0.25f, 0.0f, -0.25f}, normalize(Vec3{-1.0f, 0.0f, -1.0f}), 4.0f, none, -1);
        CHECK(!corner.hit);
        RayHit mid = raycastWorld(one, from, normalize(Vec3{-1.0f, 0.0f, -1.0f}), 4.0f, none, -1);
        CHECK(mid.hit && mid.mat == SurfaceMat::MetalDoor);
        CHECK(mid.hit && std::fabs(std::hypot(mid.point.x - cx, mid.point.z - cz) - r) < 0.01f && mid.normal.x > 0.6f && mid.normal.z > 0.6f);
        CHECK(sampleSupportY(one, cx, cz, pr, 0.6f) == drum->maxY);
        CHECK(sampleSupportY(one, cx + diag, cz + diag, pr, 0.6f) == 0.0f);
    }
    // Meshes: sane numbers, unit normals and tangents, and every vertex close to its prop's stand-in.
    PropMeshes pm = buildPropMeshes(m);
    CHECK(pm.vertexCount() > 20000 && pm.vertexCount() < 300000);
    bool finite = true, unit = true, closeToOwn = true, indices = true;
    for (int k = 0; k < kPropMaterials; ++k) {
        CHECK(!pm.verts[k].empty());
        for (const PropVertex& v : pm.verts[k]) {
            finite = finite && std::isfinite(v.pos.x) && std::isfinite(v.pos.y) && std::isfinite(v.pos.z) && std::isfinite(v.u) && std::isfinite(v.v);
            unit = unit && std::fabs(length(v.nrm) - 1.0f) < 1e-3f && std::fabs(length(v.tan) - 1.0f) < 1e-3f && std::fabs(dot(v.nrm, v.tan)) < 1e-3f;
            const MapBox* own = nullptr;
            for (const MapBox* a : stand)
                if (a->prop == v.prop) own = a;
            Vec3 c{std::clamp(v.pos.x, own ? own->minX : 0.0f, own ? own->maxX : 0.0f), std::clamp(v.pos.y, own ? own->minY : 0.0f, own ? own->maxY : 0.0f),
                   std::clamp(v.pos.z, own ? own->minZ : 0.0f, own ? own->maxZ : 0.0f)};
            closeToOwn = closeToOwn && own && length(v.pos - c) < 0.12f;
        }
        for (uint32_t i : pm.inds[k]) indices = indices && i < pm.verts[k].size();
        CHECK(pm.inds[k].size() % 3 == 0);
    }
    CHECK(finite);
    CHECK(unit);
    CHECK(closeToOwn);
    CHECK(indices);
    // Same map, same props.
    PropMeshes again = buildPropMeshes(m);
    CHECK(again.vertexCount() == pm.vertexCount() && again.verts[PropBurlap][123].pos.x == pm.verts[PropBurlap][123].pos.x);
    // Lighting: the stand-ins get no lightmap faces, and the dressing ignores them.
    GameMap noProps = m;
    noProps.boxes.erase(std::remove_if(noProps.boxes.begin(), noProps.boxes.end(), [](const MapBox& b) { return b.prop != 0; }), noProps.boxes.end());
    CHECK(buildBakeFaces(m).size() == buildBakeFaces(noProps).size());
    CHECK(buildLevelDetail(m).addedBoxes.size() == buildLevelDetail(noProps).addedBoxes.size());
    // Sun on prop points: the T spawn drums stand in the south wall's shadow, the Mid drums in the open; a point on
    // a drum isn't shaded by its own stand-in.
    LightBake flat = flatLighting(m);
    const Vec3 sun = normalize(Vec3{-0.38f, 0.80f, -0.46f});
    std::vector<Vec3> pts, nrm;
    std::vector<uint16_t> owner;
    for (size_t i = 0; i < m.props.size(); ++i) {
        const MapProp& pr = m.props[i];
        if (pr.type != PropType::Drum) continue;
        if (!((pr.x > 44.0f && pr.x < 46.0f && pr.z < 3.0f) || (pr.x > 43.0f && pr.x < 44.0f && pr.z > 17.0f && pr.z < 19.0f))) continue;
        pts.push_back({pr.x - 0.25f, pr.y + 0.6f, pr.z - 0.1f}); // the side towards the sun
        nrm.push_back(normalize(Vec3{-1.0f, 0.0f, -0.4f}));
        owner.push_back(static_cast<uint16_t>(i + 1));
    }
    std::vector<float> lit;
    lightPoints(m, flat, sun, pts, nrm, owner, 8, lit);
    int shaded = 0, sunny = 0;
    for (size_t i = 0; i < pts.size(); ++i) {
        if (pts[i].z < 3.0f) shaded += lit[i * 4 + 3] < 0.01f ? 1 : 0;
        else sunny += lit[i * 4 + 3] > 0.99f ? 1 : 0;
    }
    CHECK(shaded == 3);
    CHECK(sunny == 3);
}

// Sideways overlap (m) of a prop's stand-in with anything solid in the level at its height.
static float propCutsInto(const LevelData& L, size_t i) {
    MapBox c = propCollider(L.props[i]);
    float worst = 0.0f;
    auto against = [&](float x0, float x1, float y0, float y1, float z0, float z1) {
        if (y1 <= c.minY + 0.05f || y0 >= c.maxY - 0.02f) return;
        float ox = std::min(c.maxX, x1) - std::max(c.minX, x0), oz = std::min(c.maxZ, z1) - std::max(c.minZ, z0);
        worst = std::max(worst, std::min(ox, oz));
    };
    for (const Brush& b : L.brushes) against(b.mn.x, b.mx.x, b.mn.y, b.mx.y, b.mn.z, b.mx.z);
    for (size_t j = 0; j < L.props.size(); ++j) {
        if (j == i) continue;
        MapBox o = propCollider(L.props[j]);
        if (c.shape == BoxShape::Cylinder && o.shape == BoxShape::Cylinder) {
            float d = std::hypot(L.props[i].x - L.props[j].x, L.props[i].z - L.props[j].z);
            if (o.maxY > c.minY + 0.05f && o.minY < c.maxY - 0.02f) worst = std::max(worst, 2.0f * prop::kDrumCollide - d);
            continue;
        }
        against(o.minX, o.maxX, o.minY, o.maxY, o.minZ, o.maxZ);
    }
    return worst;
}

static void testLevelProps() {
    // ---- the level file keeps every prop setting
    LevelData a = makeStarterLevel();
    MapProp d;
    d.type = PropType::Drum;
    d.x = 30.0f, d.z = 40.0f, d.variant = 3, d.seed = 77;
    MapProp pl;
    pl.type = PropType::PalletStack;
    pl.x = 12.5f, pl.z = 20.25f, pl.yaw = kPi * 0.5f, pl.count = 6, pl.variant = 2, pl.seed = 4000000000u;
    MapProp sb;
    sb.type = PropType::Sandbags;
    sb.x = 24.0f, sb.y = 1.2f, sb.z = 30.0f, sb.length = 3.2f, sb.count = 7, sb.seed = 5;
    a.props = {d, pl, sb};
    std::string path = "build\\props_roundtrip_test.lvl", err;
    CHECK(saveLevelFile(path, a, &err));
    LevelData b;
    CHECK(loadLevelFile(path, b, &err));
    CHECK(b.props.size() == 3);
    if (b.props.size() == 3) {
        bool same = true;
        for (int i = 0; i < 3; ++i) {
            const MapProp &x = a.props[i], &y = b.props[i];
            same = same && x.type == y.type && std::fabs(x.x - y.x) < 1e-3f && std::fabs(x.y - y.y) < 1e-3f && std::fabs(x.z - y.z) < 1e-3f &&
                   std::fabs(x.yaw - y.yaw) < 1e-3f && std::fabs(x.length - y.length) < 1e-3f && x.count == y.count && x.variant == y.variant &&
                   x.seed == y.seed;
        }
        CHECK(same);
    }
    std::remove(path.c_str());
    // Out-of-range settings are clamped, a missing seed is fine, and a broken prop line is an error.
    {
        std::FILE* f = nullptr;
        fopen_s(&f, path.c_str(), "w");
        std::fputs("vectorpoint-level 1\nprop pallets 5 0 5 0 0 99 -3\nprop sandbags 9 0 9 90 50 0 0 12\n", f);
        std::fclose(f);
        LevelData c;
        CHECK(loadLevelFile(path, c, &err));
        CHECK(c.props.size() == 2 && c.props[0].count == prop::kMaxPalletStack && c.props[0].variant == 0 && c.props[0].seed == 0);
        CHECK(c.props.size() == 2 && c.props[1].length == prop::kBagMaxLength && c.props[1].count == 1 && c.props[1].seed == 12);
        fopen_s(&f, path.c_str(), "w");
        std::fputs("vectorpoint-level 1\nprop drum 5 0\n", f);
        std::fclose(f);
        CHECK(!loadLevelFile(path, c, &err));
        std::remove(path.c_str());
    }

    // ---- compiled into the runtime map as solid stand-ins
    GameMap m = buildGameMap(a);
    int standIns = 0;
    bool indexed = true;
    for (const MapBox& bx : m.boxes)
        if (bx.prop) {
            ++standIns;
            indexed = indexed && bx.prop <= m.props.size() && (bx.shape == BoxShape::Cylinder) == (m.props[bx.prop - 1].type == PropType::Drum);
        }
    CHECK(standIns == 3 && m.props.size() == 3);
    CHECK(indexed);
    CHECK(circleHitsWorld(m, 30.0f, 40.0f, 0.0f, MatchConfig::kStandHeight, MatchConfig::kPlayerRadius));
    CHECK(sampleSupportY(m, 30.0f, 40.0f, MatchConfig::kPlayerRadius, 0.9f) == prop::kDrumHeight);
    // Turned 90 degrees, the pallet stack is 0.8 m along X and 1.2 m along Z.
    MapBox pb = propCollider(pl);
    CHECK(std::fabs(pb.maxX - pb.minX - prop::kPalletWidth) < 1e-4f && std::fabs(pb.maxZ - pb.minZ - prop::kPalletLength) < 1e-4f);
    // A prop on a spawn makes the level unplayable until it moves.
    LevelData blocked = a;
    MapProp onSpawn = d;
    onSpawn.x = blocked.spawnsT[2].x + 0.3f;
    onSpawn.z = blocked.spawnsT[2].z;
    blocked.props.push_back(onSpawn);
    std::vector<std::string> issues = validateLevel(blocked);
    CHECK(issues.size() == 1 && issues[0] == "a prop blocks Vectorpoint spawn 3");
    CHECK(validateLevel(a).empty());

    // ---- opening de_dustyard in the editor keeps its props as props (not as grey boxes), looking the same
    GameMap dust = makeDustyardMap();
    LevelData copy = levelFromGameMap(dust);
    size_t levelBoxes = 0;
    for (const MapBox& bx : dust.boxes) levelBoxes += bx.prop ? 0 : 1;
    CHECK(copy.brushes.size() == levelBoxes + dust.ramps.size());
    CHECK(copy.props.size() == dust.props.size());
    GameMap again = buildGameMap(copy);
    CHECK(again.boxes.size() == dust.boxes.size());
    PropMeshes pmA = buildPropMeshes(dust), pmB = buildPropMeshes(again);
    CHECK(pmA.vertexCount() == pmB.vertexCount() && pmA.verts[PropPaintedMetal][500].pos.x == pmB.verts[PropPaintedMetal][500].pos.x &&
          pmA.verts[PropBurlap][777].pos.y == pmB.verts[PropBurlap][777].pos.y);
    // Deleting one prop doesn't change how the others look.
    LevelData fewer = copy;
    fewer.props.erase(fewer.props.begin());
    PropMeshes pmC = buildPropMeshes(buildGameMap(fewer));
    CHECK(!pmC.verts[PropBurlap].empty() && pmC.verts[PropBurlap].back().pos.x == pmA.verts[PropBurlap].back().pos.x);

    // ---- the editor's Prop tool
    LevelEditor ed; // the starter level: perimeter walls 0.5 m thick, a dividing wall along z 27.5..28.5 from x 0.5 to 18
    LevelEditor::Keys k;
    ed.setTool(EdTool::Prop);
    ed.setPropType(PropType::PalletStack);
    // Looking north at the dividing wall: the pallets go flush against its south face, long side along it.
    ed.camPos = {9.0f, 1.5f, 20.0f};
    ed.camYaw = 0.0f;
    ed.camPitch = -std::atan(1.0f / 7.5f);
    ed.update(0.016f, k, 640.0f, 360.0f, 1280, 720);
    MapProp ghost;
    CHECK(ed.previewProp(ghost));
    ed.mouseDown(640.0f, 360.0f, false, false);
    ed.mouseUp(640.0f, 360.0f);
    CHECK(ed.level().props.size() == 1);
    if (ed.level().props.size() == 1) {
        const MapProp& p = ed.level().props[0];
        CHECK(p.type == PropType::PalletStack && p.count == 4 && p.y == 0.0f && std::fabs(std::sin(p.yaw)) < 0.01f);
        CHECK(std::fabs(p.z - (27.5f - prop::kPalletWidth * 0.5f - 0.06f)) < 1e-3f && std::fabs(p.x - 9.0f) < 0.26f);
        CHECK(p.seed != 0);
        CHECK(ed.selection().kind == EdSelKind::Prop && ed.selection().index == 0);
    }
    // Settings change the selected prop and carry over to the next one.
    ed.adjust(EdProp::PropCount, 1);
    CHECK(ed.level().props[0].count == 5 && ed.propTemplate().count == 5);
    // Looking west at the perimeter wall: a sandbag wall runs along it (turned to Z), flush with its face.
    ed.setPropType(PropType::Sandbags);
    CHECK(ed.level().props[0].type == PropType::Sandbags); // with a prop selected, the type buttons change it
    ed.undo();
    CHECK(ed.level().props[0].type == PropType::PalletStack);
    ed.setTool(EdTool::Prop); // clears the selection
    ed.setPropType(PropType::Sandbags);
    ed.camPos = {6.0f, 1.5f, 12.0f};
    ed.camYaw = -kPi * 0.5f;
    ed.camPitch = -std::atan(1.0f / 5.5f);
    ed.update(0.016f, k, 640.0f, 360.0f, 1280, 720);
    ed.mouseDown(640.0f, 360.0f, false, false);
    ed.mouseUp(640.0f, 360.0f);
    CHECK(ed.level().props.size() == 2);
    if (ed.level().props.size() == 2) {
        const MapProp& p = ed.level().props[1];
        CHECK(p.type == PropType::Sandbags && std::fabs(std::sin(p.yaw)) > 0.99f);
        MapBox c = propCollider(p);
        CHECK(std::fabs(c.minX - (0.5f + 0.06f)) < 1e-3f);
    }
    // A second drum dropped right beside the first ends up next to it, not inside it; one clicked on its lid
    // stands on top of it.
    ed.setPropType(PropType::Drum);
    ed.camPos = {36.0f, 20.0f, 14.0f};
    ed.camYaw = 0.0f;
    ed.camPitch = -1.565f; // looking straight down
    for (float px : {640.0f, 652.0f}) { // 12 px is about 0.4 m: past the first drum's lid, onto the floor beside it
        ed.update(0.016f, k, px, 360.0f, 1280, 720);
        ed.mouseDown(px, 360.0f, false, false);
        ed.mouseUp(px, 360.0f);
    }
    CHECK(ed.level().props.size() == 4);
    if (ed.level().props.size() == 4) {
        const MapProp &d0 = ed.level().props[2], &d1 = ed.level().props[3];
        float dist = std::hypot(d0.x - d1.x, d0.z - d1.z);
        CHECK(dist > 2.0f * prop::kDrumCollide - 1e-3f && dist < 2.0f * prop::kDrumCollide + 0.1f);
        CHECK(d0.seed != d1.seed && d0.y == 0.0f && d1.y == 0.0f);
    }
    ed.update(0.016f, k, 640.0f, 360.0f, 1280, 720);
    ed.mouseDown(640.0f, 360.0f, false, false);
    ed.mouseUp(640.0f, 360.0f);
    CHECK(ed.level().props.size() == 5 && ed.level().props.back().y == prop::kDrumHeight);
    ed.undo();
    // Select tool: a click on a prop selects it without moving it; dragging moves it along the floor.
    ed.setTool(EdTool::Select);
    ed.camPos = {9.0f, 20.0f, 27.04f}; // above the pallets, still looking straight down
    ed.update(0.016f, k, 640.0f, 360.0f, 1280, 720);
    MapProp before = ed.level().props[0];
    ed.mouseDown(640.0f, 360.0f, false, false);
    ed.update(0.016f, k, 641.0f, 360.0f, 1280, 720);
    ed.mouseUp(641.0f, 360.0f);
    CHECK(ed.selection().kind == EdSelKind::Prop && ed.selection().index == 0);
    CHECK(ed.level().props[0].x == before.x && ed.level().props[0].z == before.z);
    ed.mouseDown(640.0f, 360.0f, false, false);
    ed.update(0.016f, k, 640.0f, 560.0f, 1280, 720); // down the screen = south, away from the wall
    CHECK(ed.previewProp(ghost));
    ed.mouseUp(640.0f, 560.0f);
    CHECK(ed.level().props[0].z < before.z - 1.0f);
    // Turning it and duplicating it keep everything clear of walls and other props.
    ed.rotateSelection();
    CHECK(std::fabs(std::sin(ed.level().props[0].yaw)) > 0.99f);
    ed.duplicateSelection();
    CHECK(ed.level().props.size() == 5 && ed.selection().index == 4 && ed.level().props[4].seed != ed.level().props[0].seed);
    bool clear = true;
    for (size_t i = 0; i < ed.level().props.size(); ++i) clear = clear && propCutsInto(ed.level(), i) < 0.005f;
    CHECK(clear);
    ed.deleteSelection();
    CHECK(ed.level().props.size() == 4);
    ed.undo();
    CHECK(ed.level().props.size() == 5);
    CHECK(validateLevel(ed.level()).empty());
}

static void testRagdollStopsAtWalls() {
    GameMap m;
    m.boxes.clear();
    m.boxes.push_back({-3.0f, 3.0f, 0.0f, 3.0f, 0.6f, 0.9f, BoxKind::Wall, SurfaceMat::Concrete}); // wall just ahead
    Vec3 j[RjCount];
    standingJoints(j);
    Ragdoll r;
    r.start(j, j, 1.0f / 60.0f);
    for (int k = 0; k < RjCount; ++k) r.push(k, {0.0f, 1.0f, 9.0f}); // thrown hard at it
    for (int f = 0; f < 60 * 4; ++f) r.step(m, 1.0f / 60.0f);
    bool through = false;
    for (int i = 0; i < RjCount; ++i) through = through || r.joint(i).z > 0.6f;
    CHECK(!through);
}

// ---- Editable humans (humans/human.bin from tools/humanbuild.cpp) -----------------------------------------------

static const HumanBuild::Part* humanPart(const HumanBuild& b, const char* name) {
    for (const auto& p : b.parts)
        if (p.name == name) return &p;
    return nullptr;
}

static int humanBone(const HumanBuild& b, const char* name) {
    for (size_t i = 0; i < b.bones.size(); ++i)
        if (b.bones[i].name == name) return static_cast<int>(i);
    return -1;
}

// How far the front of the torso reaches (+Z) within a height band, ignoring the arms.
static float humanBellyAt(const HumanBuild& b, float y0, float y1) {
    const HumanBuild::Part* body = humanPart(b, "body");
    float front = -1e9f;
    if (!body) return 0.0f;
    for (size_t i = 0; i < body->pos.size(); i += 3)
        if (body->pos[i + 1] >= y0 && body->pos[i + 1] <= y1 && std::fabs(body->pos[i]) < 0.10f)
            front = std::max(front, body->pos[i + 2]);
    return front;
}

static void testHumans() {
    HumanLibrary lib;
    bool loaded = lib.load("humans\\human.bin") || lib.load("..\\humans\\human.bin");
    CHECK(loaded);
    if (!loaded) return;
    CHECK(lib.baseVertexCount() == 19158);
    CHECK(lib.skins().size() >= 20);
    CHECK(lib.assets("hair").size() >= 10);
    CHECK(lib.assets("clothes").size() >= 19);
    CHECK(lib.assets("eyebrows").size() >= 12);
    CHECK(lib.modifiers().size() >= 200);
    CHECK(lib.hasModifier("nose-scale-horiz-decr-incr"));

    // A default man: every part present, soles on the ground, a plausible height and skeleton.
    HumanLook man;
    HumanBuild b;
    CHECK(lib.build(man, b));
    for (const char* part : {"body", "eyes", "eyebrows/eyebrow001", "eyelashes/eyelashes01", "hair/short02"})
        CHECK(humanPart(b, part) != nullptr);
    CHECK(b.bones.size() == 53);
    CHECK(std::fabs(b.minY) < 1e-4f);
    float height = b.maxY - b.minY;
    CHECK(height > 1.65f && height < 1.95f);
    for (size_t i = 0; i < b.bones.size(); ++i) CHECK(b.bones[i].parent < static_cast<int>(i));
    int pelvis = humanBone(b, "pelvis"), head = humanBone(b, "head"), neck = humanBone(b, "neck_01");
    int footL = humanBone(b, "foot_l"), footR = humanBone(b, "foot_r"), handL = humanBone(b, "hand_l");
    int handR = humanBone(b, "hand_r"), shoulderL = humanBone(b, "upperarm_l"), thighL = humanBone(b, "thigh_l");
    CHECK(pelvis >= 0 && head >= 0 && neck >= 0 && footL >= 0 && footR >= 0 && handL >= 0 && handR >= 0);
    if (pelvis >= 0 && head >= 0 && neck >= 0 && footL >= 0 && footR >= 0 && handL >= 0 && handR >= 0 && shoulderL >= 0 &&
        thighL >= 0) {
        const auto& B = b.bones;
        CHECK(B[pelvis].head.y > 0.85f && B[pelvis].head.y < 1.15f);
        CHECK(B[head].head.y > B[neck].head.y && B[neck].head.y > B[pelvis].head.y);
        CHECK(B[head].head.y > 1.45f && B[head].head.y < height);
        CHECK(B[footL].head.y < 0.15f && B[footR].head.y < 0.15f);
        CHECK(B[handL].head.x > 0.15f && B[handR].head.x < -0.15f); // +X is the character's left
        CHECK(B[handL].head.y < B[shoulderL].head.y && B[thighL].head.x > 0.0f);
        CHECK(std::fabs(B[handL].head.x + B[handR].head.x) < 0.01f); // symmetric
    }

    // Vertex data: unit normals, weights that sum to one on real bones, indices in range.
    bool sane = true;
    for (const auto& part : b.parts) {
        size_t n = part.pos.size() / 3;
        sane &= part.nrm.size() == n * 3 && part.uv.size() == n * 2 && part.joints.size() == n * 4 && part.weights.size() == n * 4;
        for (size_t v = 0; v < n && sane; ++v) {
            float l = std::sqrt(part.nrm[v * 3] * part.nrm[v * 3] + part.nrm[v * 3 + 1] * part.nrm[v * 3 + 1] +
                                part.nrm[v * 3 + 2] * part.nrm[v * 3 + 2]);
            float ws = part.weights[v * 4] + part.weights[v * 4 + 1] + part.weights[v * 4 + 2] + part.weights[v * 4 + 3];
            sane &= std::fabs(l - 1.0f) < 1e-3f && std::fabs(ws - 1.0f) < 1e-3f;
            for (int k = 0; k < 4; ++k) sane &= part.joints[v * 4 + k] >= 0.0f && part.joints[v * 4 + k] < b.bones.size();
        }
        for (uint32_t i : part.idx) sane &= i < n;
        sane &= part.idx.size() % 3 == 0;
    }
    CHECK(sane);

    // Sliders: taller, heavier, female, older all change the body the right way.
    HumanLook tall = man, shortL = man;
    tall.height = 1.0f;
    shortL.height = 0.0f;
    HumanBuild bt, bs;
    CHECK(lib.build(tall, bt) && lib.build(shortL, bs));
    CHECK((bt.maxY - bt.minY) > (bs.maxY - bs.minY) + 0.15f);
    if (head >= 0) CHECK(bt.bones[head].head.y > bs.bones[head].head.y + 0.12f); // the skeleton grows with the body
    HumanLook heavy = man, thin = man;
    heavy.weight = 1.0f;
    thin.weight = 0.0f;
    HumanBuild bh, bth;
    CHECK(lib.build(heavy, bh) && lib.build(thin, bth));
    float bellyHeavy = humanBellyAt(bh, 0.95f, 1.15f), bellyThin = humanBellyAt(bth, 0.95f, 1.15f);
    std::printf("         belly front: heavy %.3f m, thin %.3f m\n", bellyHeavy, bellyThin);
    CHECK(bellyHeavy > bellyThin + 0.01f); // MakeHuman weight moves the belly 2-3 cm
    HumanLook woman = man;
    woman.gender = 0.0f;
    HumanBuild bw;
    CHECK(lib.build(woman, bw));
    CHECK((bw.maxY - bw.minY) < height - 0.05f);

    // A shape modifier moves only its own feature: the nose widens, the feet stay put.
    HumanLook nose = man;
    nose.shape.push_back({"nose-scale-horiz-decr-incr", 1.0f});
    HumanBuild bn;
    CHECK(lib.build(nose, bn));
    const HumanBuild::Part* b0 = humanPart(b, "body");
    const HumanBuild::Part* b1 = humanPart(bn, "body");
    CHECK(b0 && b1 && b0->pos.size() == b1->pos.size());
    if (b0 && b1 && b0->pos.size() == b1->pos.size()) {
        int moved = 0, movedLow = 0;
        for (size_t i = 0; i < b0->pos.size(); i += 3) {
            float dx = b1->pos[i] - b0->pos[i], dy = b1->pos[i + 1] - b0->pos[i + 1], dz = b1->pos[i + 2] - b0->pos[i + 2];
            if (dx * dx + dy * dy + dz * dz > 1e-8f) {
                ++moved;
                if (b0->pos[i + 1] < 1.4f) ++movedLow;
            }
        }
        CHECK(moved > 20);
        CHECK(movedLow == 0);
    }

    // Clothes fit the body and hide the skin they cover.
    HumanLook dressed = man;
    dressed.clothes = {"male_worksuit01", "shoes03"};
    HumanBuild bd;
    CHECK(lib.build(dressed, bd));
    const HumanBuild::Part* suit = humanPart(bd, "clothes/male_worksuit01");
    const HumanBuild::Part* shoes = humanPart(bd, "clothes/shoes03");
    const HumanBuild::Part* skinDressed = humanPart(bd, "body");
    CHECK(suit && shoes && skinDressed && b0);
    if (suit && shoes && skinDressed && b0) {
        CHECK(skinDressed->idx.size() < b0->idx.size() * 3 / 4);
        float lo = 1e9f, hi = -1e9f, sx = 0.0f;
        for (size_t i = 0; i < suit->pos.size(); i += 3) {
            lo = std::min(lo, suit->pos[i + 1]);
            hi = std::max(hi, suit->pos[i + 1]);
            sx = std::max(sx, std::fabs(suit->pos[i]));
        }
        CHECK(lo > -0.01f && hi < bd.maxY && sx < 0.9f); // on the body, not floating off it
        float shoeTop = -1e9f, shoeBottom = 1e9f;
        for (size_t i = 0; i < shoes->pos.size(); i += 3) {
            shoeTop = std::max(shoeTop, shoes->pos[i + 1]);
            shoeBottom = std::min(shoeBottom, shoes->pos[i + 1]);
        }
        CHECK(shoeBottom > -0.03f && shoeBottom < 0.03f && shoeTop < 0.35f);
    }

    // Random people: deterministic per seed, varied across seeds, always buildable, adult sized, textures on disk.
    HumanLook r1 = lib.randomLook(1234u, true), r2 = lib.randomLook(1234u, true), r3 = lib.randomLook(98765u, false);
    CHECK(r1.skin == r2.skin && r1.hair == r2.hair && r1.height == r2.height && r1.shape.size() == r2.shape.size());
    CHECK(r1.skin != r3.skin || r1.height != r3.height || r1.hair != r3.hair);
    int built = 0, sizedOk = 0, femaleCount = 0, texturesOk = 0, textureCount = 0;
    std::vector<std::string> skinsSeen;
    LARGE_INTEGER f0, t0, t1;
    QueryPerformanceFrequency(&f0);
    QueryPerformanceCounter(&t0);
    for (uint32_t seed = 1; seed <= 24; ++seed) {
        HumanLook L = lib.randomLook(seed * 2654435761u, seed % 2 == 0);
        HumanBuild hb;
        if (!lib.build(L, hb)) continue;
        ++built;
        float h = hb.maxY - hb.minY;
        if (h > 1.48f && h < 2.0f) ++sizedOk;
        else std::printf("         seed %u: %.2f m tall (gender %.2f, height %.2f)\n", seed, h, L.gender, L.height);
        if (L.gender < 0.5f) ++femaleCount;
        if (std::find(skinsSeen.begin(), skinsSeen.end(), L.skin) == skinsSeen.end()) skinsSeen.push_back(L.skin);
        for (const std::string& t : lib.textures(L)) {
            ++textureCount;
            FILE* tf = nullptr;
            if (fopen_s(&tf, (lib.folder() + t).c_str(), "rb") == 0 && tf) {
                ++texturesOk;
                std::fclose(tf);
            }
        }
    }
    QueryPerformanceCounter(&t1);
    double ms = 1000.0 * double(t1.QuadPart - t0.QuadPart) / double(f0.QuadPart) / 24.0;
    std::printf("         24 random people built, %.1f ms each, %zu different skins, %d women\n", ms, skinsSeen.size(), femaleCount);
    CHECK(built == 24);
    CHECK(sizedOk == 24);
    CHECK(skinsSeen.size() >= 4);
    CHECK(textureCount > 0 && (texturesOk == 0 || texturesOk == textureCount));
    CHECK(ms < 150.0);
}

static void testCharacterCreator() {
    HumanLibrary lib;
    bool loaded = lib.load("humans\\human.bin") || lib.load("..\\humans\\human.bin");
    CHECK(loaded);
    if (!loaded) return;

    // Starting characters: two people, one per team, custom characters on.
    CharacterCreator cr;
    cr.setLibrary(&lib);
    CHECK(cr.count() == 2);
    CHECK(cr.teamProfile(Team::T) == 0 && cr.teamProfile(Team::CT) == 1);
    CHECK(cr.useCustom());

    // Body sliders map onto the MakeHuman values and read back.
    uint32_t rev = cr.revision();
    cr.setSliderPos(CrTab::Body, 1, 0.0f); // age
    CHECK(std::fabs(cr.look().age - 0.5f) < 1e-5f);
    CHECK(cr.sliderText(CrTab::Body, 1) == "25 years");
    CHECK(cr.revision() != rev);
    rev = cr.revision();
    cr.setSliderPos(CrTab::Body, 1, 0.0f); // no change, no rebuild
    CHECK(cr.revision() == rev);
    cr.setSliderPos(CrTab::Body, 4, 1.0f); // height: top of a real adult range, not MakeHuman's 2.2 m+
    CHECK(cr.look().height > 0.65f && cr.look().height < 0.75f);
    CHECK(std::fabs(cr.sliderPos(CrTab::Body, 4) - 1.0f) < 1e-4f);
    cr.setSliderPos(CrTab::Body, 0, 0.0f);
    CHECK(cr.sliderText(CrTab::Body, 0) == "Female");

    // Shape sliders: two-sided runs -1..1 with a neutral snap; one-sided runs 0..1.
    const auto& face = CharacterCreator::sliders(CrTab::Face);
    CHECK(face.size() >= 12);
    bool allKnown = true;
    for (CrTab t : {CrTab::Build, CrTab::Face, CrTab::Features})
        for (const CrSliderDef& d : CharacterCreator::sliders(t)) allKnown &= d.macro >= 0 || lib.hasModifier(d.modifier);
    CHECK(allKnown);
    cr.setSliderPos(CrTab::Face, 0, 1.0f);
    float v = 0.0f;
    for (const auto& kv : cr.look().shape)
        if (kv.first == face[0].modifier) v = kv.second;
    CHECK(std::fabs(v - 1.0f) < 1e-5f);
    CHECK(cr.sliderText(CrTab::Face, 0) == "+100");
    cr.setSliderPos(CrTab::Face, 0, 0.505f); // snaps back to neutral and drops out of the look
    bool still = false;
    for (const auto& kv : cr.look().shape) still |= kv.first == face[0].modifier;
    CHECK(!still);
    int oval = -1;
    for (size_t i = 0; i < face.size(); ++i)
        if (face[i].oneSided) oval = static_cast<int>(i);
    CHECK(oval >= 0);
    if (oval >= 0) {
        cr.setSliderPos(CrTab::Face, oval, 0.4f);
        CHECK(std::fabs(cr.sliderPos(CrTab::Face, oval) - 0.4f) < 1e-4f);
    }

    // Choices cycle through the catalogue and wrap; the outfit keeps the shoes.
    std::string hair0 = cr.look().hair;
    int hairOptions = static_cast<int>(lib.assets("hair").size()) + 1; // + shaved
    bool sawShaved = false;
    for (int i = 0; i < hairOptions; ++i) {
        cr.cycle(CrChoice::Hair, 1);
        sawShaved |= cr.look().hair.empty();
    }
    CHECK(sawShaved);
    CHECK(cr.look().hair == hair0);
    cr.cycle(CrChoice::Shoes, 1);
    cr.cycle(CrChoice::Outfit, 1);
    CHECK(cr.look().clothes.size() == 2);
    CHECK(cr.choiceText(CrChoice::Shoes) != "Barefoot");
    std::string skin0 = cr.look().skin;
    cr.cycle(CrChoice::Skin, 1);
    CHECK(cr.look().skin != skin0 && cr.look().skin.find("toon") == std::string::npos);

    // Profiles: add, copy, team assignment survives deletes, the last one can't go.
    cr.addNew(42u);
    CHECK(cr.count() == 3 && cr.current() == 2);
    cr.duplicate();
    CHECK(cr.count() == 4 && cr.profile(3).name.find("copy") != std::string::npos);
    cr.setTeamProfile(Team::CT, 3);
    cr.setTeamProfile(Team::T, 2);
    cr.select(3);
    cr.remove();
    CHECK(cr.count() == 3 && cr.teamProfile(Team::CT) == 0 && cr.teamProfile(Team::T) == 2);
    cr.select(0);
    cr.remove();
    CHECK(cr.teamProfile(Team::T) == 1); // shifted down with the list
    while (cr.count() > 1) cr.remove();
    cr.remove();
    CHECK(cr.count() == 1);

    // Renaming by typing: Enter keeps, Esc cancels, backspace edits, length is capped.
    cr.startRename();
    for (int i = 0; i < 40; ++i) cr.charInput(L'x');
    CHECK(cr.renameText().size() == CharacterCreator::kMaxName);
    for (int i = 0; i < 40; ++i) cr.charInput(8);
    for (wchar_t c : std::wstring(L"Ghost  ")) cr.charInput(c);
    cr.charInput(13);
    CHECK(!cr.renaming() && cr.profile(0).name == "Ghost");
    cr.startRename();
    cr.charInput(L'Z');
    cr.charInput(27);
    CHECK(cr.profile(0).name == "Ghost");

    // Random and reset.
    cr.addNew(7u);
    cr.select(1);
    cr.randomize(1234567u);
    HumanLook before = cr.look();
    cr.setSliderPos(CrTab::Build, 0, 0.9f);
    cr.reset();
    CHECK(cr.look().shape.empty() && cr.look().muscle == 0.5f && cr.look().skin == before.skin &&
          cr.look().clothes == before.clothes);

    // File round trip.
    cr.setUseCustom(false);
    cr.setTeamProfile(Team::CT, 1);
    cr.select(1);
    cr.setSliderPos(CrTab::Features, 2, 0.8f);
    char tmp[MAX_PATH];
    GetTempPathA(MAX_PATH, tmp);
    std::string path = std::string(tmp) + "us_characters_test.txt";
    CHECK(cr.save(path));
    CharacterCreator back;
    CHECK(back.load(path));
    back.setLibrary(&lib); // keeps the loaded list
    CHECK(back.count() == cr.count());
    CHECK(!back.useCustom() && back.teamProfile(Team::CT) == 1 && back.teamProfile(Team::T) == cr.teamProfile(Team::T));
    bool same = back.count() == cr.count();
    for (int i = 0; same && i < cr.count(); ++i) {
        const HumanLook& a = cr.profile(i).look;
        const HumanLook& b = back.profile(i).look;
        same &= back.profile(i).name == cr.profile(i).name && a.skin == b.skin && a.hair == b.hair && a.eyes == b.eyes &&
                a.eyebrows == b.eyebrows && a.clothes == b.clothes && a.shape.size() == b.shape.size() &&
                std::fabs(a.gender - b.gender) < 1e-3f && std::fabs(a.age - b.age) < 1e-3f &&
                std::fabs(a.height - b.height) < 1e-3f && std::fabs(a.caucasian - b.caucasian) < 1e-3f;
        for (size_t k = 0; same && k < a.shape.size(); ++k)
            same &= a.shape[k].first == b.shape[k].first && std::fabs(a.shape[k].second - b.shape[k].second) < 1e-3f;
    }
    CHECK(same);
    // Every saved character builds.
    bool builds = true;
    for (int i = 0; i < back.count(); ++i) {
        HumanBuild hb;
        builds &= lib.build(back.profile(i).look, hb);
    }
    CHECK(builds);
    // A broken file is refused and leaves the characters alone.
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "w") == 0 && f) {
        std::fputs("nonsense\nmore nonsense\n", f);
        std::fclose(f);
    }
    int n = back.count();
    CHECK(!back.load(path));
    CHECK(back.count() == n);
    DeleteFileA(path.c_str());

    CHECK(CharacterCreator::skinLabel("young_caucasian_male2") == "Young European male B");
    CHECK(CharacterCreator::skinLabel("middleage_african_female") == "Middle-aged African female");
    CHECK(CharacterCreator::hairLabel("") == "Shaved");
}

static float humanExtentX(const HumanBuild::Part* p) {
    if (!p) return 0.0f;
    float lo = 1e9f, hi = -1e9f;
    for (size_t i = 0; i < p->pos.size(); i += 3) {
        lo = std::min(lo, p->pos[i]);
        hi = std::max(hi, p->pos[i]);
    }
    return hi - lo;
}

// Average distance from a part's vertices to the nearest vertex of another part (sampled).
static float humanStandoff(const HumanBuild::Part* a, const HumanBuild::Part* b, float* minOut = nullptr) {
    if (!a || !b || a->pos.empty() || b->pos.empty()) return 0.0f;
    double sum = 0.0;
    int n = 0;
    float mn = 1e9f;
    for (size_t i = 0; i < a->pos.size(); i += 3 * 7) {
        float best = 1e9f;
        for (size_t j = 0; j < b->pos.size(); j += 3) {
            float dx = a->pos[i] - b->pos[j], dy = a->pos[i + 1] - b->pos[j + 1], dz = a->pos[i + 2] - b->pos[j + 2];
            best = std::min(best, dx * dx + dy * dy + dz * dz);
        }
        best = std::sqrt(best);
        mn = std::min(mn, best);
        sum += best;
        ++n;
    }
    if (minOut) *minOut = mn;
    return n ? static_cast<float>(sum / n) : 0.0f;
}

static void testTeamGear() {
    HumanLibrary lib;
    bool loaded = lib.load("humans\\human.bin") || lib.load("..\\humans\\human.bin");
    CHECK(loaded);
    if (!loaded) return;

    // Full kit on both sides: each piece exists once per team and is tagged with it; the person is shared.
    HumanLook man;
    for (HumanGear& g : man.gear) g = HumanGear{true, true, true, true, true};
    HumanBuild b;
    CHECK(lib.build(man, b));
    for (const char* piece : {"vest", "plates", "pouches", "belt", "helmet", "helmet_fittings", "gloves", "kneepads"}) {
        for (int team = 0; team < 2; ++team) {
            std::string name = std::string("gear/") + piece + (team == 0 ? "_t" : "_ct");
            const HumanBuild::Part* part = humanPart(b, name.c_str());
            CHECK(part != nullptr);
            if (part) {
                CHECK(part->team == team);
                CHECK(part->mat.diffuse.size() > 1 && part->mat.diffuse[0] == '@');
            }
        }
    }
    CHECK(humanPart(b, "body") && humanPart(b, "body")->team == -1);
    const HumanBuild::Part* hair = humanPart(b, "hair/short02");
    CHECK(hair && hair->team == -1);

    // Vertex data on the gear is as sane as on the body.
    bool sane = true;
    for (const auto& part : b.parts) {
        if (part.name.rfind("gear/", 0) != 0) continue;
        size_t n = part.pos.size() / 3;
        sane &= n > 0 && part.nrm.size() == n * 3 && part.uv.size() == n * 2 && part.weights.size() == n * 4 && part.idx.size() % 3 == 0;
        for (size_t v = 0; v < n && sane; ++v) {
            float ws = part.weights[v * 4] + part.weights[v * 4 + 1] + part.weights[v * 4 + 2] + part.weights[v * 4 + 3];
            float l = std::sqrt(part.nrm[v * 3] * part.nrm[v * 3] + part.nrm[v * 3 + 1] * part.nrm[v * 3 + 1] + part.nrm[v * 3 + 2] * part.nrm[v * 3 + 2]);
            sane &= std::fabs(ws - 1.0f) < 1e-3f && std::fabs(l - 1.0f) < 1e-3f && std::isfinite(part.pos[v * 3 + 1]);
        }
        for (uint32_t i : part.idx) sane &= i < n;
    }
    CHECK(sane);

    // The vest stands off the body (no skin poking through) and sits round the chest.
    const HumanBuild::Part* body = humanPart(b, "body");
    const HumanBuild::Part* vest = humanPart(b, "gear/vest_t");
    float vestMin = 0.0f;
    float vestAvg = humanStandoff(vest, body, &vestMin);
    std::printf("         vest stand-off from the body: average %.3f m, closest %.3f m\n", vestAvg, vestMin);
    CHECK(vestMin > 0.010f && vestAvg > 0.025f && vestAvg < 0.07f);
    if (vest) {
        float lo = 1e9f, hi = -1e9f;
        for (size_t i = 1; i < vest->pos.size(); i += 3) {
            lo = std::min(lo, vest->pos[i]);
            hi = std::max(hi, vest->pos[i]);
        }
        CHECK(lo > 0.95f && hi < 1.60f && hi - lo > 0.25f); // lower ribs to the collar
    }
    // The helmet is above the eyes; the gloves hug the hands.
    const HumanBuild::Part* helmet = humanPart(b, "gear/helmet_t");
    const HumanBuild::Part* eyes = humanPart(b, "eyes");
    if (helmet && eyes) {
        float helmetLow = 1e9f, eyeTop = -1e9f, helmetTop = -1e9f;
        for (size_t i = 1; i < helmet->pos.size(); i += 3) {
            helmetLow = std::min(helmetLow, helmet->pos[i]);
            helmetTop = std::max(helmetTop, helmet->pos[i]);
        }
        for (size_t i = 1; i < eyes->pos.size(); i += 3) eyeTop = std::max(eyeTop, eyes->pos[i]);
        CHECK(helmetLow > eyeTop - 0.06f); // the back dips lower, the front stays over the brow
        CHECK(helmetTop > b.maxY + 0.01f);
        // Hair is pressed under the helmet: none of it pokes out of the top.
        if (hair) {
            float hairTop = -1e9f;
            for (size_t i = 1; i < hair->pos.size(); i += 3) hairTop = std::max(hairTop, hair->pos[i]);
            CHECK(hairTop < helmetTop);
        }
    }
    float gloveMin = 0.0f;
    float gloveAvg = humanStandoff(humanPart(b, "gear/gloves_t"), body, &gloveMin);
    CHECK(gloveAvg > 0.002f && gloveAvg < 0.012f);

    // Gear follows the body the sliders make.
    HumanLook big = man, slim = man;
    big.weight = big.muscle = 1.0f;
    slim.weight = slim.muscle = 0.0f;
    HumanBuild bb, bs;
    CHECK(lib.build(big, bb) && lib.build(slim, bs));
    CHECK(humanExtentX(humanPart(bb, "gear/vest_t")) > humanExtentX(humanPart(bs, "gear/vest_t")) + 0.02f);

    // Over a jacket the vest moves out to clear it.
    HumanLook jacket = man, tee = man;
    jacket.clothes = {"male_casualsuit05", "shoes03"};
    tee.clothes = {"male_casualsuit06", "shoes03"};
    HumanBuild bj, bt;
    CHECK(lib.build(jacket, bj) && lib.build(tee, bt));
    float clearJ = 0.0f, clearT = 0.0f;
    humanStandoff(humanPart(bj, "gear/vest_t"), humanPart(bj, "clothes/male_casualsuit05"), &clearJ);
    humanStandoff(humanPart(bt, "gear/vest_t"), humanPart(bt, "clothes/male_casualsuit06"), &clearT);
    std::printf("         vest clearance over clothes: jacket %.3f m, T-shirt %.3f m\n", clearJ, clearT);
    CHECK(clearJ > 0.002f && clearT > 0.002f); // nothing worn underneath pokes through

    // Choices: a helmet on one side only splits the hair into a flattened and a free copy; pieces switched off
    // are gone.
    HumanLook mixed = man;
    mixed.gear[1].helmet = false;
    mixed.gear[1].kneePads = false;
    mixed.gear[0].vest = false;
    HumanBuild bm;
    CHECK(lib.build(mixed, bm));
    CHECK(humanPart(bm, "gear/helmet_t") && !humanPart(bm, "gear/helmet_ct") && !humanPart(bm, "gear/kneepads_ct"));
    CHECK(!humanPart(bm, "gear/vest_t") && humanPart(bm, "gear/vest_ct"));
    int hairCopies = 0, hairT = 0, hairCT = 0;
    for (const auto& part : bm.parts)
        if (part.name == "hair/short02") {
            ++hairCopies;
            hairT += part.team == 0;
            hairCT += part.team == 1;
        }
    CHECK(hairCopies == 2 && hairT == 1 && hairCT == 1);

    // Bots: counter-terrorists always wear a carrier; every random person builds with their kit.
    int ctVests = 0;
    for (uint32_t seed = 1; seed <= 12; ++seed) {
        HumanLook L = lib.randomLook(seed * 977u, true);
        ctVests += L.gear[1].vest;
        HumanBuild hb;
        CHECK(lib.build(L, hb));
    }
    CHECK(ctVests == 12);

    // The character screen toggles and saves gear.
    CharacterCreator cr;
    cr.setLibrary(&lib);
    bool before = cr.gearOn(1, 0);
    uint32_t rev = cr.revision();
    cr.toggleGear(1, 0);
    CHECK(cr.gearOn(1, 0) != before && cr.revision() != rev && cr.previewTeam == 1);
    cr.toggleGear(0, 3);
    char tmp[MAX_PATH];
    GetTempPathA(MAX_PATH, tmp);
    std::string path = std::string(tmp) + "us_gear_test.txt";
    CHECK(cr.save(path));
    CharacterCreator back;
    CHECK(back.load(path));
    CHECK(back.profile(0).look.gear[0] == cr.profile(0).look.gear[0] && back.profile(0).look.gear[1] == cr.profile(0).look.gear[1]);
    DeleteFileA(path.c_str());
}

// Where a foot is on the ground (world frame) if the body travels `along` metres in `dir` (capture axes).
static Vec3 motionFootWorld(const MotionPose& mp, int side, const Vec3& dir, float along) {
    return mp.ankle[side] + dir * along;
}

static void testMotionCapture() {
    MotionLibrary ml;
    bool loaded = ml.load("mocap\\motion.bin") || ml.load("..\\mocap\\motion.bin");
    CHECK(loaded);
    if (!loaded) return;
    CHECK(ml.clipCount() == 19);
    CHECK(ml.legLength() > 0.80f && ml.legLength() < 0.95f);
    CHECK(ml.restPos(MjHips).y > 0.9f && ml.restPos(MjHips).y < 1.05f);
    // Standing still (armed) is upright: hips within 3 cm of the straight-legged rest height (the old tactical idle
    // stood 3.7 cm lower with the knees bent 34 degrees), and the chest over the hips.
    CHECK(ml.standPos(MjHips).y > ml.restPos(MjHips).y - 0.03f);
    {
        const Vec3 trunk = ml.standPos(MjNeck) - ml.standPos(MjHips);
        CHECK(std::fabs(std::atan2(trunk.z, trunk.y)) < 0.10f); // under 6 degrees forward or back
    }

    // Timing: faster means longer strides and less time on the ground; the stance never needs more than a leg can
    // sweep; a full run lands at a runner's cadence; crouched steps are shorter.
    const Vec3 fwd{0, 0, 1};
    float lastCycle = 0.0f, lastBeta = 1.0f;
    bool monotonic = true, reachable = true;
    for (float v = 0.5f; v <= 6.8f; v += 0.25f) {
        GaitTiming t = ml.timing(v, 0.0f, fwd);
        monotonic &= t.cycle >= lastCycle - 1e-4f && t.beta <= lastBeta + 1e-4f;
        reachable &= t.cycle * t.beta <= ml.legLength() * 1.16f;
        lastCycle = t.cycle;
        lastBeta = t.beta;
    }
    CHECK(monotonic);
    CHECK(reachable);
    GaitTiming run = ml.timing(6.0f, 0.0f, fwd), jog = ml.timing(3.3f, 0.0f, fwd), walk = ml.timing(1.1f, 0.0f, fwd);
    float cadence = 6.0f / run.cycle;
    std::printf("         gait: walk 1.1 m/s %.2f m %.2f Hz stance %.2f | jog 3.3 m/s %.2f m %.2f Hz stance %.2f | run 6 m/s %.2f m %.2f Hz stance %.2f\n",
                walk.cycle, 1.1f / walk.cycle, walk.beta, jog.cycle, 3.3f / jog.cycle, jog.beta, run.cycle, cadence, run.beta);
    CHECK(cadence > 1.35f && cadence < 2.0f && run.beta < 0.32f && walk.beta > 0.45f && run.jog > 0.99f && walk.jog < 0.05f);
    CHECK(ml.timing(2.2f, 1.0f, fwd).cycle < ml.timing(2.2f, 0.0f, fwd).cycle);
    {
        // The game's walk (2.5 m/s, not sprinting) stays a walking gait: feet down over half the cycle, no flight; the
        // same speed while sprinting would be a jog.
        GaitTiming brisk = ml.timing(2.5f, 0.0f, fwd, walkGaitTop(0.0f)), jogging = ml.timing(2.5f, 0.0f, fwd, walkGaitTop(1.0f));
        std::printf("         walk 2.5 m/s: %.2f m %.2f Hz stance %.2f (as a jog: stance %.2f)\n", brisk.cycle, 2.5f / brisk.cycle,
                    brisk.beta, jogging.beta);
        CHECK(brisk.jog < 0.05f && brisk.beta > 0.45f && jogging.jog > 0.5f && 2.5f / brisk.cycle < 1.6f);
    }

    // Feet stay planted: with the body moving at the speed the phase advance assumed, a foot on the ground does
    // not move in the world, for every direction, speed and stance.
    struct Case {
        float speed, duck;
        Vec3 dir;
    };
    const float d = 0.70710678f;
    const Case cases[] = {{1.1f, 0.0f, {0, 0, 1}},  {3.3f, 0.0f, {0, 0, 1}},  {6.0f, 0.0f, {0, 0, 1}},  {6.0f, 0.0f, {1, 0, 0}},
                          {6.0f, 0.0f, {-1, 0, 0}}, {3.3f, 0.0f, {0, 0, -1}}, {6.0f, 0.0f, {d, 0, d}},  {6.0f, 0.0f, {-d, 0, -d}},
                          {2.2f, 1.0f, {0, 0, 1}},  {2.2f, 1.0f, {1, 0, 0}},  {2.2f, 1.0f, {0, 0, -1}}, {2.2f, 1.0f, {-d, 0, d}}};
    float worstSlide = 0.0f, worstJump = 0.0f, minLift = 1.0f;
    bool sane = true;
    for (const Case& c : cases) {
        GaitTiming t = ml.timing(c.speed, c.duck, c.dir);
        MotionInput in;
        in.speed = c.speed;
        in.dir = c.dir;
        in.gait = 1.0f;
        in.duck = c.duck;
        in.cycle = t.cycle;
        const int N = 240;
        Vec3 anchor[2]{};
        bool down[2] = {false, false};
        Vec3 prevAnkle[2]{};
        float lift[2] = {0.0f, 0.0f};
        for (int i = 0; i <= N; ++i) {
            in.phase = static_cast<float>(i) / N;
            MotionPose mp;
            ml.sample(in, mp);
            float along = in.phase * t.cycle;
            for (int s = 0; s < 2; ++s) {
                Vec3 w = motionFootWorld(mp, s, c.dir, along);
                bool planted = mp.planted[s] > 0.999f;
                // Horizontal only: the ankle rises as the heel lifts before push-off.
                if (planted && down[s]) worstSlide = std::max(worstSlide, std::hypot(w.x - anchor[s].x, w.z - anchor[s].z));
                if (planted && !down[s]) anchor[s] = w;
                down[s] = planted;
                if (i > 0) worstJump = std::max(worstJump, length(mp.ankle[s] - prevAnkle[s]));
                prevAnkle[s] = mp.ankle[s];
                lift[s] = std::max(lift[s], mp.ankle[s].y - ml.restPos(MjAnkleL).y);
            }
            for (int j = 0; j < MjCount; ++j) {
                const Quat& q = mp.rot[j];
                sane &= std::fabs(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w - 1.0f) < 1e-3f;
            }
            sane &= mp.pos[MjHips].y > 0.6f && mp.pos[MjHips].y < 1.1f;
        }
        minLift = std::min({minLift, lift[0], lift[1]});
    }
    std::printf("         planted feet: worst slide %.1f mm over 12 gaits; largest frame-to-frame foot step %.1f cm; lowest swing %.1f cm\n",
                worstSlide * 1000.0f, worstJump * 100.0f, minLift * 100.0f);
    CHECK(sane);
    CHECK(worstSlide < 0.015f);
    CHECK(worstJump < 0.05f); // 240 samples per cycle: no pops, including across the loop seam
    CHECK(minLift > 0.03f);   // every gait lifts its feet

    // A run lifts the feet higher than a walk, and the runner's heel kicks up.
    auto peakLift = [&](float v) {
        MotionInput in;
        in.speed = v;
        in.gait = 1.0f;
        in.cycle = ml.timing(v, 0.0f, fwd).cycle;
        float peak = 0.0f;
        for (int i = 0; i < 100; ++i) {
            in.phase = i / 100.0f;
            MotionPose mp;
            ml.sample(in, mp);
            peak = std::max(peak, mp.ankle[1].y);
        }
        return peak;
    };
    CHECK(peakLift(6.0f) > peakLift(1.1f) + 0.10f);

    // Standing still: both feet down, the idle breathes and shifts (the pose changes over time), both stances.
    for (float duck : {0.0f, 1.0f}) {
        MotionInput in;
        in.duck = duck;
        MotionPose a, b;
        in.idleTime = 0.5f;
        ml.sample(in, a);
        in.idleTime = 2.5f;
        ml.sample(in, b);
        CHECK(a.planted[0] > 0.999f && a.planted[1] > 0.999f);
        CHECK(length(a.pos[MjHead] - b.pos[MjHead]) > 0.002f);
        CHECK(std::fabs(a.ankle[0].y - ml.restPos(MjAnkleL).y) < 0.03f);
    }

    // Sideways is mirrored: stepping left and stepping right put the feet on opposite sides of the travel.
    MotionInput l, r;
    l.speed = r.speed = 3.3f;
    l.gait = r.gait = 1.0f;
    l.dir = {1, 0, 0};
    r.dir = {-1, 0, 0};
    l.cycle = ml.timing(3.3f, 0.0f, l.dir).cycle;
    r.cycle = ml.timing(3.3f, 0.0f, r.dir).cycle;
    float meanL = 0.0f, meanR = 0.0f;
    for (int i = 0; i < 50; ++i) {
        l.phase = r.phase = i / 50.0f;
        MotionPose pl, pr;
        ml.sample(l, pl);
        ml.sample(r, pr);
        meanL += pl.pos[MjHips].x + pl.ankle[0].x + pl.ankle[1].x;
        meanR += pr.pos[MjHips].x + pr.ankle[0].x + pr.ankle[1].x;
    }
    CHECK(std::fabs(meanL + meanR) < 0.25f * 50.0f);

    // Upright human posture and narrow midline foot placement while walking (2.5 m/s) and sprinting (6.0 m/s):
    // no hunched forward stoop and no wide A-pose straddle.
    auto checkHumanForm = [&](float spd, float maxPitchDeg, float maxFootSepM) {
        MotionInput in;
        in.speed = spd;
        in.gait = 1.0f;
        in.walkUpTo = walkGaitTop(0.0f);
        in.cycle = ml.timing(spd, 0.0f, fwd, in.walkUpTo).cycle;
        float worstPitch = 0.0f, worstSep = 0.0f;
        for (int i = 0; i < 40; ++i) {
            in.phase = i / 40.0f;
            MotionPose mp;
            ml.sample(in, mp);
            Vec3 tr = mp.pos[MjNeck] - mp.pos[MjHips];
            float pDeg = std::atan2(tr.z, std::max(0.05f, tr.y)) * (180.0f / kPi);
            worstPitch = std::max(worstPitch, pDeg);
            worstSep = std::max(worstSep, std::fabs(mp.ankle[0].x - mp.ankle[1].x));
        }
        CHECK(worstPitch < maxPitchDeg);
        CHECK(worstSep < maxFootSepM);
    };
    checkHumanForm(2.5f, 6.0f, 0.16f);  // upright walk (< 6 deg pitch, < 16 cm foot spacing)
    checkHumanForm(6.0f, 10.5f, 0.12f); // athletic upright sprint (< 10.5 deg pitch, < 12 cm midline spacing)
}

// Rotates v by the rotation vector r (axis * radians, engine axes) the way the renderer applies hit reactions.
static Vec3 rotateByVector(const Vec3& v, const Vec3& r) {
    float a = length(r);
    if (a < 1e-7f) return v;
    Vec3 k = r / a;
    return v * std::cos(a) + cross(k, v) * std::sin(a) + k * (dot(k, v) * (1.0f - std::cos(a)));
}

static void testHitReactions() {
    // At rest nothing moves.
    HitReaction rest;
    CHECK(!rest.active());
    CHECK(length(rest.pose().torso) < 1e-6f && length(rest.pose().pelvis) < 1e-6f);

    auto peakAfter = [](HitReaction& r, float seconds, auto&& measure) {
        float peak = 0.0f;
        for (float t = 0.0f; t < seconds; t += 1.0f / 120.0f) {
            r.update(1.0f / 120.0f);
            peak = std::max(peak, measure(r.pose()));
        }
        return peak;
    };
    const Vec3 chest{0.05f, 1.36f, 0.13f};
    const Vec3 shoulderTop{0.0f, 0.42f, 0.0f}; // the upper chest, relative to the waist

    // A rifle round in the chest from the front: the upper body is pushed back along the shot, the hips go back,
    // and the head lags (whiplash) - then everything rings back to rest within a second and a half.
    {
        HitReaction r;
        r.hit({chest, {0.0f, 0.0f, -1.0f}, 0.9f, HitChest});
        float moved = 0.0f, hipsBack = 0.0f;
        for (int i = 0; i < 12; ++i) {
            r.update(1.0f / 120.0f);
            HitPose hp = r.pose();
            moved = std::min(moved, rotateByVector(shoulderTop, hp.torso).z - shoulderTop.z);
            hipsBack = std::min(hipsBack, hp.pelvis.z);
        }
        CHECK(moved < -0.02f);   // the chest goes back (more than 2 cm at the shoulders within 0.1 s)
        CHECK(hipsBack < -0.003f);
        CHECK(r.active());
        for (int i = 0; i < 180; ++i) r.update(1.0f / 120.0f);
        HitPose settled = r.pose();
        CHECK(length(settled.torso) < 0.01f && length(settled.pelvis) < 0.002f && length(settled.head) < 0.01f);
        CHECK(!r.active());
    }

    // Pushed along the shot whichever way it comes: from the character's left the chest goes right, from behind forward.
    for (const Vec3& d : {Vec3{1.0f, 0.0f, 0.0f}, Vec3{-1.0f, 0.0f, 0.0f}, Vec3{0.0f, 0.0f, 1.0f}}) {
        HitReaction r;
        r.hit({Vec3{0.0f, 1.36f, 0.0f}, d, 0.9f, HitChest});
        for (int i = 0; i < 10; ++i) r.update(1.0f / 120.0f);
        Vec3 delta = rotateByVector(shoulderTop, r.pose().torso) - shoulderTop;
        CHECK(dot(delta, d) > 0.015f);
    }

    // A hit high on the right shoulder from the front turns the body so that shoulder goes back, and throws that arm.
    {
        HitReaction r;
        r.hit({{0.20f, 1.42f, 0.04f}, {0.0f, 0.0f, -1.0f}, 0.9f, HitChest});
        for (int i = 0; i < 12; ++i) r.update(1.0f / 120.0f);
        HitPose hp = r.pose();
        Vec3 rs = Vec3{0.20f, 0.42f, 0.0f}, ls = Vec3{-0.20f, 0.42f, 0.0f};
        CHECK(rotateByVector(rs, hp.torso).z < rotateByVector(ls, hp.torso).z);
        CHECK(hp.arm[1] > 0.05f && hp.arm[0] == 0.0f);
    }

    // A headshot snaps the head (along the shot at the crown) far more than a chest hit moves it.
    {
        HitReaction head, body;
        head.hit({{0.0f, 1.66f, 0.09f}, {0.0f, 0.0f, -1.0f}, 0.9f, HitHead});
        body.hit({chest, {0.0f, 0.0f, -1.0f}, 0.9f, HitChest});
        float headPeak = peakAfter(head, 0.3f, [](const HitPose& p) { return length(p.head); });
        float bodyPeak = peakAfter(body, 0.3f, [](const HitPose& p) { return length(p.head); });
        CHECK(headPeak > 0.2f && headPeak > 2.0f * bodyPeak);
        HitReaction h2;
        h2.hit({{0.0f, 1.66f, 0.09f}, {0.0f, 0.0f, -1.0f}, 0.9f, HitHead});
        for (int i = 0; i < 8; ++i) h2.update(1.0f / 120.0f);
        CHECK(rotateByVector(Vec3{0.0f, 0.2f, 0.0f}, h2.pose().head).z < -0.01f);
    }

    // A leg hit buckles that knee (only that one) and drops the hips.
    {
        HitReaction r;
        r.hit({{0.11f, 0.62f, 0.06f}, {0.0f, 0.0f, -1.0f}, 0.9f, HitLegs});
        float kneeR = peakAfter(r, 0.3f, [](const HitPose& p) { return p.knee[1]; });
        HitReaction r2;
        r2.hit({{0.11f, 0.62f, 0.06f}, {0.0f, 0.0f, -1.0f}, 0.9f, HitLegs});
        float kneeL = peakAfter(r2, 0.3f, [](const HitPose& p) { return p.knee[0]; });
        HitReaction r3;
        r3.hit({{0.11f, 0.62f, 0.06f}, {0.0f, 0.0f, -1.0f}, 0.9f, HitLegs});
        float drop = peakAfter(r3, 0.3f, [](const HitPose& p) { return -p.pelvis.y; });
        CHECK(kneeR > 0.1f && kneeL == 0.0f && drop > 0.01f);
    }

    // Heavier rounds knock harder; a long burst piles up but stays within a believable range.
    {
        HitReaction pistol, sniper;
        pistol.hit({chest, {0.0f, 0.0f, -1.0f}, 0.6f, HitChest});
        sniper.hit({chest, {0.0f, 0.0f, -1.0f}, 2.5f, HitChest});
        auto torso = [](const HitPose& p) { return length(p.torso); };
        CHECK(peakAfter(sniper, 0.4f, torso) > 1.5f * peakAfter(pistol, 0.4f, torso));
        HitReaction burst;
        float worstT = 0.0f, worstH = 0.0f, worstP = 0.0f;
        bool finite = true;
        for (int i = 0; i < 240; ++i) {
            if (i % 6 == 0) burst.hit({chest + Vec3{0.02f * (i % 5), 0.0f, 0.0f}, {0.1f, 0.0f, -1.0f}, 2.5f, i % 12 ? HitChest : HitHead});
            burst.update(1.0f / 120.0f);
            HitPose hp = burst.pose();
            worstT = std::max(worstT, length(hp.torso));
            worstH = std::max(worstH, length(hp.head));
            worstP = std::max(worstP, length(hp.pelvis));
            finite &= std::isfinite(hp.torso.x) && std::isfinite(hp.head.y) && std::isfinite(hp.pelvis.z);
        }
        std::printf("         hit reaction: rifle chest hit, burst of 40 sniper rounds: torso <= %.2f rad, head <= %.2f rad, hips <= %.1f cm\n",
                    worstT, worstH, worstP * 100.0f);
        CHECK(finite && worstT <= 0.5001f && worstH <= 0.8001f && worstP <= 0.18f);
    }

    // The game reports what was struck: bullets striking players carry the victim, hit group and travel direction.
    {
        GameState s = createMatch(Team::T, 7, 99u);
        s.autopilotHuman = true;
        int seen = 0;
        bool good = true;
        for (float t = 0.0f; t < 240.0f && seen < 20; t += 1.0f / 64.0f) {
            Player& h = human(s);
            tickMatch(s, 1.0f / 64.0f, idle(h));
            for (const SimEvent& ev : s.events) {
                if (ev.kind != SimEventKind::BulletImpact || !ev.flag) continue;
                ++seen;
                const Player* victim = findPlayer(s, ev.targetId);
                const Player* shooter = findPlayer(s, ev.sourceId);
                good &= victim && shooter && victim != shooter;
                good &= ev.group >= HitHead && ev.group <= HitLegs;
                good &= std::fabs(length(ev.dir) - 1.0f) < 1e-3f;
                if (shooter) good &= dot(ev.pos - shooter->pos, ev.dir) > 0.0f;
            }
            s.events.clear();
        }
        CHECK(seen > 0);
        CHECK(good);
    }
}

static void testCustomRifle() {
    // The spec table lines up with the ids (the AR-15 was appended after C4).
    bool aligned = true;
    for (int i = 0; i < static_cast<int>(WeaponId::Count); ++i) aligned &= getWeaponSpec(static_cast<WeaponId>(i)).id == static_cast<WeaponId>(i);
    CHECK(aligned);
    // Out of play now (not in kArsenalGuns), but still a rifle for both sides that aims through its own green-dot sight.
    CHECK(!inArsenal(WeaponId::Ar15));
    const WeaponSpec& ar = getWeaponSpec(WeaponId::Ar15);
    CHECK(ar.category == WeaponCategory::Rifle && ar.slot == WeaponSlot::Primary && ar.automatic);
    CHECK(weaponAllowedForTeam(WeaponId::Ar15, Team::T) && weaponAllowedForTeam(WeaponId::Ar15, Team::CT));
    CHECK(ownSights(WeaponId::Ar15) && canAimDownSights(ar) && !ar.hasScope);
    CHECK(ar.magSize == 30 && ar.price > getWeaponSpec(WeaponId::M4A4).price);
    // Either side can buy it.
    for (Team t : {Team::T, Team::CT}) {
        GameState g = createMatch(t, 7, 5);
        g.pauseBots = true;
        Player& p = human(g);
        p.money = 5000;
        CHECK(tryBuyWeapon(g, p, WeaponId::Ar15));
        CHECK(p.primary == WeaponId::Ar15 && p.money == 5000 - ar.price);
    }
    // Its model (built once in Blender) is on disk with its textures.
    int found = 0;
    for (const char* d : {"models@weapons@models@ar15_custom@", "..@models@weapons@models@ar15_custom@"}) {
        std::string dir(d);
        for (char& c : dir)
            if (c == '@') c = '\\';
        for (const char* f : {"weapon_rif_ar15_custom.gltf", "weapon_rif_ar15_custom.bin", "ar15_receiver.png", "ar15_furniture.png",
                              "ar15_optic.png", "ar15_lens.png"}) {
            FILE* fp = nullptr;
            if (fopen_s(&fp, (dir + f).c_str(), "rb") == 0 && fp) {
                std::fclose(fp);
                ++found;
            }
        }
    }
    CHECK(found == 6);
}

static void testOperators() {
    // Only human soldiers are in the roster (no humanoid robots or removed Rifleman): 7 on Team A (including Stormtrooper & Nomad)
    // and 7 on Team B (including Cricketer & Specter Customize Character), all distinct and rigged on disk.
    std::vector<std::string> files = operatorFiles();
    CHECK(operatorCount(Team::T) == 7 && operatorCount(Team::CT) == 7);
    const int trooperIdx = findOperator(Team::T, "stormtrooper");
    CHECK(trooperIdx >= 0 && std::strcmp(operatorDef(Team::T, trooperIdx).name, "Stormtrooper") == 0);
    const int cricketerIdx = findOperator(Team::CT, "cricketer");
    CHECK(cricketerIdx >= 0 && std::strcmp(operatorDef(Team::CT, cricketerIdx).name, "Cricketer") == 0);
    CHECK(findOperator(Team::T, "rifleman") == -1 && findOperator(Team::CT, "rifleman") == -1);
    for (const char* robot : {"robot", "robot2", "robot3", "robot4"})
        CHECK(findOperator(Team::CT, robot) == -1 && findOperator(Team::T, robot) == -1);
    CHECK(OperatorChoice{}.forSide(Team::CT) == 0);
    CHECK(findOperator(Team::CT, "nightops") == 0 && findOperator(Team::CT, "arctic") >= 0);
    const int nomadIdx = findOperator(Team::T, "elite_a");
    const int specterIdx = findOperator(Team::CT, "elite_b");
    CHECK(nomadIdx >= 0 && operatorDef(Team::T, nomadIdx).modular);
    CHECK(specterIdx >= 0 && operatorDef(Team::CT, specterIdx).modular);
    CHECK(std::strcmp(operatorDef(Team::T, nomadIdx).faction, "CUSTOMIZE CHARACTER") == 0);
    CHECK(std::strcmp(operatorDef(Team::CT, specterIdx).faction, "CUSTOMIZE CHARACTER") == 0);
    CHECK(!operatorDef(Team::T, 0).modular && !operatorDef(Team::CT, 0).modular);
    CHECK(files.size() == static_cast<size_t>(operatorCount(Team::T) + operatorCount(Team::CT)));
    std::vector<std::string> names;
    bool complete = true, grouped = true, keys = true;
    for (Team t : {Team::T, Team::CT}) {
        std::vector<std::string> seenFactions;
        for (int i = 0; i < operatorCount(t); ++i) {
            const OperatorDef& d = operatorDef(t, i);
            complete &= d.name && *d.name && d.role && *d.role && d.about && std::strlen(d.about) > 20 && d.file && *d.file &&
                        d.faction && *d.faction;
            names.push_back(d.name);
            // Each faction's operators sit together (the list draws one header per faction).
            if (i == 0 || std::strcmp(operatorDef(t, i - 1).faction, d.faction) != 0) {
                grouped &= std::find(seenFactions.begin(), seenFactions.end(), d.faction) == seenFactions.end();
                seenFactions.push_back(d.faction);
            }
            keys &= findOperator(t, operatorKey(d)) == i;
            // Rows are laid out top to bottom.
            if (i > 0) grouped &= operatorRowTop(t, i) >= operatorRowTop(t, i - 1) + kOpListRow;
        }
        CHECK(operatorListHeight(t) > operatorRowTop(t, operatorCount(t) - 1));
    }
    CHECK(complete);
    CHECK(grouped);
    CHECK(keys);
    CHECK(findOperator(Team::T, "ctm_sas") == -1 && findOperator(Team::CT, "no_such_model") == -1);
    std::vector<std::string> sortedFiles = files, sortedNames = names;
    std::sort(sortedFiles.begin(), sortedFiles.end());
    std::sort(sortedNames.begin(), sortedNames.end());
    CHECK(std::adjacent_find(sortedFiles.begin(), sortedFiles.end()) == sortedFiles.end());
    CHECK(std::adjacent_find(sortedNames.begin(), sortedNames.end()) == sortedNames.end());
    // Every model is on disk (tools\charbuild.cpp writes them), rigged with the skeleton the loader drives.
    std::string dir;
    for (const char* d : {"models\\characters\\soldiers\\", "..\\models\\characters\\soldiers\\"}) {
        FILE* f = nullptr;
        if (fopen_s(&f, (std::string(d) + files[0]).c_str(), "rb") == 0 && f) {
            std::fclose(f);
            dir = d;
            break;
        }
    }
    CHECK(!dir.empty());
    int found = 0, rigged = 0;
    for (const std::string& file : files) {
        std::ifstream f(dir + file);
        if (!f) continue;
        ++found;
        std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        bool ok = text.find("_thirdperson\"") != std::string::npos;
        for (const char* j : {"\"pelvis\"", "\"spine_3\"", "\"head_0\"", "\"arm_upper_L\"", "\"hand_R\"", "\"finger_index_0_L\"",
                              "\"finger_pinky_2_R\"", "\"leg_lower_L\"", "\"ankle_R\"", "\"ball_L\"", "\"eyeball_l\""})
            ok &= text.find(j) != std::string::npos;
        rigged += ok ? 1 : 0;
    }
    std::printf("         operators: %d of %d models found in %s, %d rigged\n", found, static_cast<int>(files.size()), dir.c_str(),
                rigged);
    CHECK(found == static_cast<int>(files.size()));
    CHECK(rigged == static_cast<int>(files.size()));
    // Standard roster operators use shared gloved view arms; Modular Elite operators carry their own rigged human arms + camos.
    {
        std::ifstream df(dir + operatorDef(Team::T, 0).file);
        std::string dt((std::istreambuf_iterator<char>(df)), std::istreambuf_iterator<char>());
        CHECK(!dt.empty() && dt.find("viewArms") == std::string::npos);
        std::ifstream cf(dir + operatorDef(Team::CT, 0).file);
        std::string ct((std::istreambuf_iterator<char>(cf)), std::istreambuf_iterator<char>());
        CHECK(!ct.empty() && ct.find("viewArms") == std::string::npos);
        for (const char* modFile : {operatorDef(Team::T, nomadIdx).file, operatorDef(Team::CT, specterIdx).file}) {
            std::ifstream mf(dir + modFile);
            std::string mt((std::istreambuf_iterator<char>(mf)), std::istreambuf_iterator<char>());
            CHECK(!mt.empty());
            CHECK(mt.find("\"viewArms\": \"human\"") != std::string::npos);
            CHECK(mt.find("\"modular\": true") != std::string::npos);
            CHECK(mt.find("\"camos\"") != std::string::npos);
            CHECK(mt.find("\"arm_lower_L_TWIST\"") != std::string::npos && mt.find("\"arm_lower_R_TWIST\"") != std::string::npos);
        }
        // Stormtrooper operator carries full 60-bone rig + own armored first-person view arms.
        {
            std::ifstream af(dir + operatorDef(Team::T, trooperIdx).file);
            std::string at((std::istreambuf_iterator<char>(af)), std::istreambuf_iterator<char>());
            CHECK(!at.empty());
            CHECK(at.find("\"viewArms\": \"human\"") != std::string::npos);
            CHECK(at.find("\"stormtrooper_thirdperson\"") != std::string::npos);
            CHECK(at.find("\"arm_lower_L_TWIST\"") != std::string::npos && at.find("\"arm_lower_R_TWIST\"") != std::string::npos);
            CHECK(at.find("\"finger_thumb_2_R\"") != std::string::npos && at.find("\"finger_index_2_L\"") != std::string::npos);
        }
        // Stylized Cricketer operator carries full 60-bone rig + own gloved first-person view arms.
        {
            std::ifstream cf2(dir + operatorDef(Team::CT, cricketerIdx).file);
            std::string ct2((std::istreambuf_iterator<char>(cf2)), std::istreambuf_iterator<char>());
            CHECK(!ct2.empty());
            CHECK(ct2.find("\"viewArms\": \"human\"") != std::string::npos);
            CHECK(ct2.find("\"cricketer_thirdperson\"") != std::string::npos);
            CHECK(ct2.find("\"arm_lower_L_TWIST\"") != std::string::npos && ct2.find("\"arm_lower_R_TWIST\"") != std::string::npos);
            CHECK(ct2.find("\"finger_thumb_2_R\"") != std::string::npos && ct2.find("\"finger_index_2_L\"") != std::string::npos);
        }
    }

    // Modular loadout cycling, randomization, and operators.txt round-trip persistence.
    {
        for (int s = 0; s < kModSlotCount; ++s) {
            CHECK(modSlotLabel(static_cast<ModSlot>(s)) != nullptr);
            CHECK(modOptionCount(static_cast<ModSlot>(s)) >= 2);
            CHECK(modOptionName(static_cast<ModSlot>(s), 0) != nullptr);
        }
        ModularLoadout ml = ModularLoadout::defaultFor(Team::T);
        const int origCamo = ml.slot[0];
        cycleModOption(ml, ModSlot::Camo, +1);
        CHECK(ml.slot[0] == (origCamo + 1) % modOptionCount(ModSlot::Camo));
        cycleModOption(ml, ModSlot::Camo, -1);
        CHECK(ml.slot[0] == origCamo);
        randomizeModLoadout(ml, 0x12345678u);
        for (int s = 0; s < kModSlotCount; ++s)
            CHECK(ml.slot[s] >= 0 && ml.slot[s] < modOptionCount(static_cast<ModSlot>(s)));
    }

    // The pick per side (plus modular gear) is saved by model name and read back, and out-of-range picks are clamped.
    OperatorChoice c;
    c.set(Team::T, 3);
    c.set(Team::CT, 420);
    c.modular[0] = ModularLoadout::defaultFor(Team::T);
    c.modular[0].slot[static_cast<int>(ModSlot::Camo)] = 6;
    c.modular[0].slot[static_cast<int>(ModSlot::Nvg)] = 3;
    c.modular[1] = ModularLoadout::defaultFor(Team::CT);
    c.modular[1].slot[static_cast<int>(ModSlot::Backpack)] = 2;
    CHECK(c.forSide(Team::T) == 3 && c.forSide(Team::CT) == operatorCount(Team::CT) - 1);
    const std::string path = "operators_test.txt";
    CHECK(c.save(path));
    OperatorChoice back;
    CHECK(back.load(path));
    CHECK(back.forSide(Team::T) == 3 && back.forSide(Team::CT) == operatorCount(Team::CT) - 1);
    CHECK(back.modular[0].slot[static_cast<int>(ModSlot::Camo)] == 6);
    CHECK(back.modular[0].slot[static_cast<int>(ModSlot::Nvg)] == 3);
    CHECK(back.modular[1].slot[static_cast<int>(ModSlot::Backpack)] == 2);
    // Older files named removed robot models or saved an index: the side's first human soldier stands in.
    {
        FILE* f = nullptr;
        CHECK(fopen_s(&f, path.c_str(), "w") == 0 && f);
        if (f) {
            std::fputs("operator T tm_phoenix\noperator CT robot4\n", f);
            std::fclose(f);
        }
        OperatorChoice old;
        CHECK(old.load(path));
        CHECK(old.forSide(Team::T) == 0 && old.forSide(Team::CT) == 0);
        CHECK(operatorKey(operatorDef(Team::T, 0)) == "desert" && operatorKey(operatorDef(Team::CT, 0)) == "nightops");
    }
    // Older files with a Team B soldier listed under T carry over cleanly to CT.
    {
        FILE* f = nullptr;
        CHECK(fopen_s(&f, path.c_str(), "w") == 0 && f);
        if (f) {
            std::fputs("operator T arctic\noperator CT robot4\n", f);
            std::fclose(f);
        }
        OperatorChoice moved;
        CHECK(moved.load(path));
        CHECK(moved.forSide(Team::T) == 0 && moved.forSide(Team::CT) == findOperator(Team::CT, "arctic"));
        CHECK(fopen_s(&f, path.c_str(), "w") == 0 && f);
        if (f) {
            std::fputs("operator T medic\noperator CT nightops\n", f);
            std::fclose(f);
        }
        OperatorChoice kept;
        CHECK(kept.load(path));
        CHECK(kept.forSide(Team::T) == findOperator(Team::T, "medic") && kept.forSide(Team::CT) == findOperator(Team::CT, "nightops"));
    }
    std::remove(path.c_str());
    OperatorChoice missing;
    CHECK(!missing.load("no_such_operators_file.txt"));
    CHECK(missing.forSide(Team::T) == 0 && missing.forSide(Team::CT) == 0);

    // The screen starts with nothing loaded, and scrolls to keep the shown operator in view.
    OperatorScreen os;
    CHECK(static_cast<int>(os.slot[0].size()) == operatorCount(Team::T) && os.slot[1][0] == OperatorScreen::kNotLoaded);
    os.listView = 300.0f;
    os.side = Team::T;
    os.shown = operatorCount(Team::T) - 1;
    os.scrollToShown();
    CHECK(os.scrollTarget + os.listView >= operatorRowTop(Team::T, os.shown) + kOpListRow - 0.01f);
    os.shown = 0;
    os.scrollToShown();
    CHECK(os.scrollTarget == 0.0f);
}

// VectorpointTests.exe [text]: only the tests whose name contains the text.
static void testRealismUpgrades() {
    // 1. Raycasts hit ramps and report map.ground on y = 0.
    {
        GameMap m;
        m.ground = SurfaceMat::SandGround;
        m.boxes.clear();
        m.ramps.clear();
        m.ramps.push_back({4.0f, 8.0f, 4.0f, 8.0f, 0.0f, 2.0f, false, SurfaceMat::Concrete});
        std::vector<PlayerHitbox> none;
        RayHit gHit = raycastWorld(m, {2.0f, 2.0f, 2.0f}, {0.0f, -1.0f, 0.0f}, 20.0f, none, -1);
        CHECK(gHit.hit && gHit.mat == SurfaceMat::SandGround);
        RayHit rHit = raycastWorld(m, {6.0f, 3.0f, 6.0f}, {0.0f, -1.0f, 0.0f}, 20.0f, none, -1);
        CHECK(rHit.hit && rHit.mat == SurfaceMat::Concrete && std::fabs(rHit.point.y - 1.0f) < 0.05f);
        CHECK(rHit.normal.y > 0.8f && rHit.normal.z < -0.3f);
    }

    // 2. Tactical reload (+1 chambered round, faster) vs dry reload (empty chamber).
    {
        GameState s = liveMatch();
        Player& p = human(s);
        p.primary = WeaponId::M4A4;
        p.primaryMag = 10;
        p.primaryReserve = 90;
        p.activeSlot = WeaponSlot::Primary;
        const WeaponSpec& m4 = getWeaponSpec(WeaponId::M4A4);
        PlayerInput in = idle(p);
        in.reload = true;
        tickMatch(s, 1.0f / 64.0f, in);
        CHECK(!p.dryReload && p.reloadLeft > 0.0f && p.reloadLeft < m4.reloadTime * 0.85f);
        in.reload = false;
        for (int i = 0; i < 200 && p.reloadLeft > 0.0f; ++i) tickMatch(s, 1.0f / 64.0f, in);
        CHECK(p.primaryMag == m4.magSize + 1); // +1 chambered!

        // Dry reload from 0 fills to magSize and takes full reloadTime.
        p.primaryMag = 0;
        in.reload = true;
        tickMatch(s, 1.0f / 64.0f, in);
        CHECK(p.dryReload && p.reloadLeft > m4.reloadTime * 0.90f);
        in.reload = false;
        for (int i = 0; i < 260 && p.reloadLeft > 0.0f; ++i) tickMatch(s, 1.0f / 64.0f, in);
        CHECK(p.primaryMag == m4.magSize);

        // Staged tactical reload: once the fresh mag is seated (reloadMagSeated), a fresh fire click immediately
        // completes the reload and fires with full ammo; before seating, firing aborts to shoot chambered rounds.
        p.primaryMag = 12;
        p.primaryReserve = 60;
        in.reload = true;
        tickMatch(s, 1.0f / 64.0f, in);
        in.reload = false;
        CHECK(!p.dryReload && p.reloadLeft > 0.0f && !p.reloadMagSeated);
        // Emergency abort early during tactical reload: preserves chambered rounds and shoots immediately.
        for (int i = 0; i < 10; ++i) tickMatch(s, 1.0f / 64.0f, in);
        CHECK(p.reloadLeft > 0.0f && !p.reloadMagSeated);
        in.fire = true;
        tickMatch(s, 1.0f / 64.0f, in);
        in.fire = false;
        CHECK(p.reloadLeft == 0.0f && p.primaryMag == 11);

        // Staged finish after mag-seat checkpoint: completes the reload to magSize+1 and fires 1 round (-> magSize).
        in.reload = true;
        tickMatch(s, 1.0f / 64.0f, in);
        in.reload = false;
        for (int i = 0; i < 150 && !p.reloadMagSeated; ++i) tickMatch(s, 1.0f / 64.0f, in);
        CHECK(p.reloadMagSeated && p.reloadLeft > 0.0f);
        in.fire = true;
        tickMatch(s, 1.0f / 64.0f, in);
        in.fire = false;
        CHECK(p.reloadLeft == 0.0f && p.primaryMag == m4.magSize);
    }

    // 3. Bullet penetration: rifle punches through thin wood crate (attenuated) while thick concrete stops it.
    {
        GameMap m = makeDustyardMap();
        m.boxes.clear();
        m.ramps.clear();
        m.props.clear();
        m.boxes.push_back({9.0f, 11.0f, 0.0f, 2.5f, 14.8f, 15.15f, BoxKind::Crate, SurfaceMat::WoodCrate}); // 35 cm wood
        m.boxes.push_back({19.0f, 21.0f, 0.0f, 2.5f, 14.5f, 15.5f, BoxKind::Wall, SurfaceMat::Concrete});   // 1 m concrete
        setActiveMap(m);
        GameState s = liveMatch();
        Player& p = human(s);
        Player& e = firstEnemy(s);
        parkEveryoneElse(s, p.id, e.id);
        p.primary = WeaponId::M4A4;
        p.primaryMag = 30;
        p.activeSlot = WeaponSlot::Primary;
        // Through thin wood crate: target takes reduced damage.
        p.pos = {10.0f, 0.0f, 10.0f};
        e.pos = {10.0f, 0.0f, 18.0f};
        e.health = 100.0f;
        e.armor = 0.0f;
        PlayerInput in = idle(p);
        in.yaw = 0.0f;
        in.pitch = pitchTo(p, e, 1.25f);
        in.fire = true;
        tickMatch(s, 1.0f / 64.0f, in);
        CHECK(e.health < 100.0f && e.health > 70.0f);
        // Through 1 m concrete wall: zero damage.
        p.pos = {20.0f, 0.0f, 10.0f};
        e.pos = {20.0f, 0.0f, 18.0f};
        e.health = 100.0f;
        p.shootCooldown = 0.0f;
        p.aimPunchPitch = p.aimPunchYaw = 0.0f;
        p.recoilShots = 0;
        tickMatch(s, 1.0f / 64.0f, in);
        CHECK(e.health == 100.0f);

        // 4. Grenade rests on elevated 2nd-floor platform instead of falling through to y = 0.
        m.boxes.push_back({4.0f, 8.0f, 2.8f, 3.0f, 4.0f, 8.0f, BoxKind::Platform, SurfaceMat::Concrete});
        setActiveMap(m);
        s.grenades.clear();
        ActiveGrenade g;
        g.id = 999;
        g.type = WeaponId::SmokeGrenade;
        g.pos = {6.0f, 3.6f, 6.0f};
        g.vel = {0.0f, -1.0f, 0.0f};
        g.fuse = 5.0f;
        s.grenades.push_back(g);
        in.fire = false;
        for (int i = 0; i < 64; ++i) tickMatch(s, 1.0f / 64.0f, in);
        CHECK(!s.grenades.empty() && s.grenades[0].pos.y >= 3.0f && s.grenades[0].pos.y < 3.4f);

        setActiveMap(makeDustyardMap());
    }

    // 5. Ragdoll blast impulse wakes a sleeping ragdoll and launches it outward.
    {
        GameMap open;
        open.boxes.clear();
        Vec3 j[RjCount];
        standingJoints(j);
        Ragdoll r;
        r.start(j, j, 1.0f / 60.0f, false);
        r.push(RjChest, {0.0f, 0.0f, 2.5f});
        for (int f = 0; f < 60 * 5; ++f) r.step(open, 1.0f / 60.0f);
        CHECK(r.asleep());
        Vec3 before = r.joint(RjPelvis);
        r.pushBlast(before - Vec3{0.0f, 0.0f, 1.5f}, 8.0f, 7.0f);
        CHECK(!r.asleep());
        for (int f = 0; f < 20; ++f) r.step(open, 1.0f / 60.0f);
        CHECK(r.joint(RjPelvis).z > before.z + 0.15f);
    }

    // 6. True human running physics: SLIP ballistic flight bounce + counter-rotating pelvis/thorax.
    {
        MotionLibrary& ml = gameMotion();
        if (!ml.ok()) ml.load("mocap/motion.bin");
        if (ml.ok()) {
            const Vec3 fwd{0.0f, 0.0f, 1.0f};
            GaitTiming tm = ml.timing(6.0f, 0.0f, fwd);
            MotionInput in;
            in.speed = 6.0f;
            in.dir = fwd;
            in.gait = 1.0f;
            in.cycle = tm.cycle;
            MotionPose stanceMid{}, flightMid{}, strike{};
            in.phase = tm.beta * 0.5f;
            ml.sample(in, stanceMid);
            in.phase = tm.beta + 0.5f * (0.5f - tm.beta);
            ml.sample(in, flightMid);
            in.phase = 0.0f;
            ml.sample(in, strike);
            // Mid-flight CoM bounces higher than mid-stance spring compression trough (> 4 cm).
            CHECK(flightMid.pos[MjHips].y > stanceMid.pos[MjHips].y + 0.04f);
            // Pelvis and thorax counter-rotate at stride extremes.
            CHECK(strike.pelvisYaw * strike.spineYaw < -1e-4f);
        }
    }

    // 7. Human movement physics: uphill/downhill ramp speed, sharp-cut braking traction, and high-drop fall damage.
    {
        GameMap m = makeDustyardMap();
        m.boxes.clear();
        m.ramps.clear();
        m.props.clear();
        // 22-degree ramp climbing from y=0 at z=6 to y=4 at z=16.
        m.ramps.push_back({6.0f, 14.0f, 6.0f, 16.0f, 0.0f, 4.0f, false, SurfaceMat::Concrete});
        setActiveMap(m);
        GameState s = liveMatch();
        Player& p = human(s);
        parkEveryoneElse(s, p.id, -1);
        p.primary = WeaponId::M4A4;
        p.activeSlot = WeaponSlot::Primary;

        // Uphill sprint (+Z) vs downhill sprint (-Z) on the same ramp.
        auto runRamp = [&](float z0, float y0, float yaw) {
            p.pos = {10.0f, y0, z0};
            p.vel = {};
            p.grounded = true;
            p.stamina = 0.0f;
            PlayerInput in = idle(p);
            in.yaw = yaw;
            in.forward = 1.0f;
            in.sprint = true;
            for (int i = 0; i < 45; ++i) tickMatch(s, 1.0f / 64.0f, in);
            return std::hypot(p.vel.x, p.vel.z);
        };
        float upSpd = runRamp(7.0f, 0.4f, 0.0f);
        float dnSpd = runRamp(15.0f, 3.6f, kPi);
        CHECK(upSpd < dnSpd - 0.5f);

        // Normal jump takes zero fall damage; a 6 m vertical drop deals leg damage.
        p.pos = {20.0f, 0.0f, 20.0f};
        p.vel = {};
        p.grounded = true;
        p.health = 100.0f;
        p.armor = 100.0f;
        PlayerInput jumpIn = idle(p);
        jumpIn.jump = true;
        tickMatch(s, 1.0f / 64.0f, jumpIn);
        jumpIn.jump = false;
        for (int i = 0; i < 90; ++i) tickMatch(s, 1.0f / 64.0f, jumpIn);
        CHECK(p.health == 100.0f);

        p.pos = {20.0f, 6.0f, 20.0f};
        p.vel = {};
        p.grounded = false;
        for (int i = 0; i < 120; ++i) tickMatch(s, 1.0f / 64.0f, jumpIn);
        CHECK(p.grounded && p.health < 90.0f && p.armor == 100.0f); // leg damage bypasses vest armor

        setActiveMap(makeDustyardMap());
    }

    // 8. Tier 3: multi-capsule silhouette hitboxes, OBB rotated props, breakable glass, solid penetrable doors, tipping drums.
    {
        GameMap m = makeDustyardMap();
        m.boxes.clear();
        m.ramps.clear();
        m.props.clear();
        // Breakable glass window at z=14 between shooter (z=10) and target (z=18).
        m.boxes.push_back({9.0f, 11.0f, 0.0f, 2.5f, 13.95f, 14.05f, BoxKind::Wall, SurfaceMat::Glass});
        // 45-degree rotated OBB sandbag wall at (20, 0, 20), length 3.0 m.
        MapProp sb;
        sb.type = PropType::Sandbags;
        sb.x = 20.0f;
        sb.y = 0.0f;
        sb.z = 20.0f;
        sb.yaw = kPi * 0.25f;
        sb.length = 3.0f;
        sb.count = 4;
        m.props.push_back(sb);
        // Solid wood door at (30, 0, 14), yaw 0 (runs along X, blocks Z).
        MapProp door;
        door.type = PropType::Door;
        door.x = 30.0f;
        door.y = 0.0f;
        door.z = 14.0f;
        door.yaw = 0.0f;
        door.length = 1.4f;
        door.count = 220;
        door.variant = 0; // wood
        m.props.push_back(door);
        // Steel oil drum at (40, 0, 14).
        MapProp drum;
        drum.type = PropType::Drum;
        drum.x = 40.0f;
        drum.y = 0.0f;
        drum.z = 14.0f;
        m.props.push_back(drum);
        addPropColliders(m);
        setActiveMap(m);

        // OBB check: 45-deg sandbag is BoxShape::Obb; its empty world AABB corner is NOT solid while its centre IS solid.
        const MapBox* sbBox = nullptr;
        for (const MapBox& b : getGameMap().boxes)
            if (b.shape == BoxShape::Obb) sbBox = &b;
        CHECK(sbBox != nullptr);
        if (sbBox) {
            float bt = 0.0f;
            Vec3 bn{};
            // Ray through the rotated bar centre hits.
            CHECK(rayMapBox(*sbBox, {20.0f, 0.4f, 15.0f}, {0.0f, 0.0f, 1.0f}, 20.0f, bt, bn));
            // Ray grazing the empty corner of the world AABB misses!
            CHECK(!rayMapBox(*sbBox, {sbBox->minX + 0.08f, 0.4f, sbBox->minZ - 2.0f}, {0.0f, 0.0f, 1.0f}, 2.5f, bt, bn));
        }

        // Multi-capsule hitbox silhouette check: ray 26 cm beside a standing player at knee height misses (old cylinder hit!).
        {
            PlayerHitbox hb{2, Team::CT, true, 10.0f, 0.0f, 18.0f, MatchConfig::kStandHeight, 0.0f, false};
            std::vector<PlayerHitbox> one{hb};
            RayHit sideMiss = raycastWorld(getGameMap(), {10.26f, 0.45f, 15.0f}, {0.0f, 0.0f, 1.0f}, 10.0f, one, 1);
            CHECK(!sideMiss.hitPlayer);
            RayHit shoulderHit = raycastWorld(getGameMap(), {10.24f, 1.32f, 15.0f}, {0.0f, 0.0f, 1.0f}, 10.0f, one, 1);
            CHECK(shoulderHit.hitPlayer && shoulderHit.hitGroup == HitChest);
        }

        GameState s = liveMatch();
        Player& p = human(s);
        Player& e = firstEnemy(s);
        parkEveryoneElse(s, p.id, e.id);
        p.primary = WeaponId::M4A4;
        p.primaryMag = 30;
        p.activeSlot = WeaponSlot::Primary;

        // Shoot through glass: shatters the glass pane AND hits the enemy behind it.
        p.pos = {10.0f, 0.0f, 10.0f};
        e.pos = {10.0f, 0.0f, 18.0f};
        e.health = 100.0f;
        e.armor = 0.0f;
        PlayerInput in = idle(p);
        in.yaw = 0.0f;
        in.pitch = pitchTo(p, e, 1.25f);
        in.fire = true;
        tickMatch(s, 1.0f / 64.0f, in);
        CHECK(getGameMap().boxes[0].broken);
        CHECK(e.health < 100.0f);

        // Shoot closed wood door: M4A4 penetrates with attenuation and nudges the door open.
        p.pos = {30.0f, 0.0f, 10.0f};
        e.pos = {30.0f, 0.0f, 18.0f};
        e.health = 100.0f;
        p.shootCooldown = 0.0f;
        p.aimPunchPitch = p.aimPunchYaw = 0.0f;
        p.recoilShots = 0;
        in.pitch = pitchTo(p, e, 1.25f);
        in.fire = true;
        tickMatch(s, 1.0f / 64.0f, in);
        CHECK(!s.doors.empty() && s.doors[0].open > 0.05f);
        CHECK(e.health < 100.0f && e.health > 70.0f);

        // Shoot steel drum: drum tips over with physics and clears its upright collider.
        p.pos = {40.0f, 0.0f, 10.0f};
        p.shootCooldown = 0.0f;
        p.aimPunchPitch = p.aimPunchYaw = 0.0f;
        p.recoilShots = 0;
        in.pitch = std::atan2(0.45f - playerEyePos(p).y, 4.0f);
        in.fire = true;
        tickMatch(s, 1.0f / 64.0f, in);
        in.fire = false;
        for (int i = 0; i < 60; ++i) tickMatch(s, 1.0f / 64.0f, in);
        CHECK(!s.drums.empty() && s.drums[0].tipped && s.drums[0].tilt > 1.0f);

        setActiveMap(makeDustyardMap());
    }

    // 9. AAA Level Editor: preset camera views, top-down XZ panning, multi-storey floor work-plane & wall presets.
    {
        LevelEditor ed;
        LevelEditor::Keys k;
        ed.setCamPreset(EdCamPreset::TopFloor);
        for (int i = 0; i < 30; ++i) ed.update(1.0f / 60.0f, k, 640.0f, 360.0f, 1280, 720);
        CHECK(ed.camPreset() == EdCamPreset::TopFloor && ed.camPitch < -1.45f);
        float yBefore = ed.camPos.y, zBefore = ed.camPos.z;
        k.fwd = true;
        ed.update(0.2f, k, 640.0f, 360.0f, 1280, 720);
        k.fwd = false;
        // In Top-Down floor plan mode, W pans cleanly north (+Z) without diving into the floor.
        CHECK(ed.camPos.z > zBefore + 1.0f && std::fabs(ed.camPos.y - yBefore) < 0.01f);

        ed.setCamPreset(EdCamPreset::Wall34);
        for (int i = 0; i < 30; ++i) ed.update(1.0f / 60.0f, k, 640.0f, 360.0f, 1280, 720);
        CHECK(ed.camPreset() == EdCamPreset::Wall34 && std::fabs(ed.camYaw - 0.7854f) < 0.05f);

        ed.stepWorkFloor(1);
        CHECK(std::fabs(ed.workY() - 3.5f) < 0.01f && ed.floorLevel() == 2);
        ed.setCamPreset(EdCamPreset::EyeLevel);
        for (int i = 0; i < 30; ++i) ed.update(1.0f / 60.0f, k, 640.0f, 360.0f, 1280, 720);
        CHECK(std::fabs(ed.camPos.y - (3.5f + 1.62f)) < 0.05f && std::fabs(ed.camPitch) < 0.05f);

        // Wall height & thickness presets apply cleanly on Floor 2 (workY = 3.5 m).
        ed.setTool(EdTool::Wall);
        ed.setToolHeightPreset(3.5f);
        ed.setWallThickness(0.50f);
        ed.setCamPreset(EdCamPreset::TopFloor);
        for (int i = 0; i < 30; ++i) ed.update(1.0f / 60.0f, k, 640.0f, 360.0f, 1280, 720);
        size_t beforeB = ed.level().brushes.size();
        ed.mouseDown(640.0f, 360.0f, false, false);
        ed.mouseUp(640.0f, 360.0f);
        CHECK(ed.level().brushes.size() == beforeB + 1);
        if (ed.level().brushes.size() == beforeB + 1) {
            const Brush& wb = ed.level().brushes.back();
            CHECK(std::fabs(wb.mn.y - 3.5f) < 0.05f && std::fabs((wb.mx.y - wb.mn.y) - 3.5f) < 0.05f);
            CHECK(std::fabs((wb.mx.z - wb.mn.z) - 0.50f) < 0.05f || std::fabs((wb.mx.x - wb.mn.x) - 0.50f) < 0.05f);
        }
    }
}

static void testTacticalCombatPhase1() {
    // Build a clean test arena with a waist-high mantle crate (1.05 m tall) and a tall wall for lean clamping.
    GameMap m;
    m.width = 40.0f;
    m.depth = 40.0f;
    m.spawnsT = {{10.0f, 0.0f, 10.0f, 0.0f}};
    m.spawnsCT = {{10.0f, 0.0f, 26.0f, kPi}};
    m.sites[0] = {'A', 20.0f, 0.0f, 20.0f, 3.0f};
    m.sites[1] = {'B', 30.0f, 0.0f, 20.0f, 3.0f};
    // Waist-high crate at z = 11.4..13.2, y = 0..1.05
    m.boxes.push_back({8.0f, 12.0f, 0.0f, 1.05f, 11.4f, 13.2f, BoxKind::Crate, SurfaceMat::WoodCrate});
    // Tall wall immediately to the right of (20, 0, 10) at x = 20.22..21.0
    m.boxes.push_back({20.22f, 21.0f, 0.0f, 3.0f, 8.0f, 12.0f, BoxKind::Wall, SurfaceMat::Concrete});
    setActiveMap(m);

    GameState st = createMatch(Team::T, 7, 4242);
    st.phase = Phase::Live;
    st.pauseBots = true;
    Player* me = humanPlayer(st);
    CHECK(me != nullptr);
    if (!me) {
        setActiveMap(makeDustyardMap());
        return;
    }

    // 1. Tactical corner lean shifts eye position & head hitbox laterally without moving feet.
    me->pos = me->prevPos = {15.0f, 0.0f, 15.0f};
    me->yaw = 0.0f;
    me->pitch = 0.0f;
    Vec3 eyeCenter = playerEyePos(*me);
    PlayerInput in;
    in.yaw = 0.0f;
    in.lean = 1.0f; // lean right (+X when yaw == 0)
    for (int i = 0; i < 30; ++i) tickMatch(st, 1.0f / 64.0f, in);
    Vec3 eyeRight = playerEyePos(*me);
    CHECK(me->lean > 0.85f);
    CHECK(eyeRight.x - eyeCenter.x > 0.28f);
    CHECK(eyeRight.y < eyeCenter.y - 0.02f);

    // Hitbox tracks leaned head: ray aimed at leaned head hits HitHead; ray at unleaned center misses head.
    std::vector<PlayerHitbox> hbs = {{me->id, me->team, me->alive, me->pos.x, me->pos.y, me->pos.z,
                                      MatchConfig::kStandHeight, me->yaw, false, me->lean}};
    RayHit hitLeaned = raycastWorld(getGameMap(), {eyeRight.x, eyeRight.y, eyeRight.z - 3.0f}, {0, 0, 1}, 6.0f, hbs, -1);
    RayHit hitOldCenter = raycastWorld(getGameMap(), {eyeCenter.x, eyeCenter.y, eyeCenter.z - 3.0f}, {0, 0, 1}, 6.0f, hbs, -1);
    CHECK(hitLeaned.hit && hitLeaned.hitPlayer && hitLeaned.hitGroup == HitHead);
    CHECK(!hitOldCenter.hit || hitOldCenter.hitGroup != HitHead);

    // 2. Wall-clamped lean: leaning right next to a solid wall clamps lean so the eye stays outside the wall.
    me->pos = me->prevPos = {19.90f, 0.0f, 10.0f}; // 0.32 m left of wall at x = 20.22
    me->lean = 0.0f;
    in.lean = 1.0f;
    for (int i = 0; i < 30; ++i) tickMatch(st, 1.0f / 64.0f, in);
    CHECK(playerEyePos(*me).x < 20.18f);

    // 3. Ledge mantling: pressing Space while walking into the 1.05 m crate climbs smoothly onto the top!
    me->pos = me->prevPos = {10.0f, 0.0f, 10.88f};
    me->vel = {};
    me->lean = 0.0f;
    me->grounded = true;
    me->jumpLatch = false;
    PlayerInput mIn;
    mIn.yaw = 0.0f;
    mIn.forward = 1.0f;
    mIn.jump = true;
    bool sawMantleEvent = false;
    for (int i = 0; i < 36; ++i) {
        tickMatch(st, 1.0f / 64.0f, mIn);
        for (const auto& ev : st.events)
            if (ev.kind == SimEventKind::Mantle && ev.sourceId == me->id) sawMantleEvent = true;
        mIn.jump = false;
    }
    CHECK(sawMantleEvent);
    CHECK(!me->mantling && me->grounded && me->pos.y > 0.98f && me->pos.y < 1.15f);

    // 4. Weapon inspect starts 2.4 s inspect timer and cancels immediately when firing or sprinting.
    PlayerInput iIn;
    iIn.inspect = true;
    tickMatch(st, 1.0f / 64.0f, iIn);
    CHECK(me->inspectTimer > 2.0f);
    iIn.inspect = false;
    iIn.sprint = true;
    iIn.forward = 1.0f;
    tickMatch(st, 1.0f / 64.0f, iIn);
    CHECK(me->inspectTimer == 0.0f);

    // 5. Near-miss suppression: enemy rifle shot snapping past head raises suppression without hitting.
    Player* enemy = nullptr;
    for (auto& pl : st.players)
        if (pl.team != me->team) { enemy = &pl; break; }
    CHECK(enemy != nullptr);
    if (enemy) {
        me->pos = me->prevPos = {15.0f, 0.0f, 18.0f};
        me->health = 100.0f;
        me->suppression = 0.0f;
        enemy->pos = enemy->prevPos = {15.0f, 0.0f, 30.0f};
        enemy->alive = true;
        enemy->human = true; // controlled via perPlayer for deterministic shot test
        enemy->primary = WeaponId::Ak47;
        enemy->primaryMag = 30;
        enemy->activeSlot = WeaponSlot::Primary;
        // Aim ~0.75 m to the side of the human's head so it snaps right past without striking.
        Vec3 targetPt = playerEyePos(*me) + Vec3{0.75f, 0.0f, 0.0f};
        Vec3 d = normalize(targetPt - playerEyePos(*enemy));
        PlayerInput eIn;
        eIn.yaw = std::atan2(d.x, d.z);
        eIn.pitch = std::asin(clampf(d.y, -1.0f, 1.0f));
        eIn.fire = true;
        std::vector<PlayerInput> per(st.players.size());
        for (size_t i = 0; i < st.players.size(); ++i)
            if (st.players[i].id == enemy->id) per[i] = eIn;
        tickMatch(st, 1.0f / 64.0f, PlayerInput{}, &per);
        CHECK(me->health == 100.0f);
        CHECK(me->suppression > 0.25f);
    }

    setActiveMap(makeDustyardMap());
}

static void testSquadAiAndPingsPhase4() {
    setActiveMap(makeDustyardMap());
    GameState st = createVersusMatch(Objective::Points, 3, 7777, Team::T);
    st.phase = Phase::Live;
    Player* me = humanPlayer(st);
    CHECK(me != nullptr);
    if (!me) return;

    // Place human, friendly bot, and visible enemy in open mid corridor.
    Player* ally = nullptr;
    Player* enemy = nullptr;
    for (auto& pl : st.players) {
        if (pl.id == me->id) continue;
        if (pl.team == me->team && !ally) ally = &pl;
        if (pl.team != me->team && !enemy) enemy = &pl;
    }
    CHECK(ally != nullptr && enemy != nullptr);
    if (!ally || !enemy) return;

    // Place human, friendly bot, and visible enemy with guaranteed unobstructed sightline in T spawn yard.
    me->pos = me->prevPos = {34.0f, 0.0f, 10.0f};
    ally->pos = ally->prevPos = {36.0f, 0.0f, 10.0f};
    ally->bot.threatTimer = 0.0f;
    enemy->pos = enemy->prevPos = {34.0f, 0.0f, 16.0f};

    // 1. Aiming at enemy and pressing ping creates an Enemy ping and immediately alerts friendly bots!
    Vec3 toE = normalize(playerChestPos(*enemy) - playerEyePos(*me));
    PlayerInput in;
    in.yaw = std::atan2(toE.x, toE.z);
    in.pitch = std::asin(clampf(toE.y, -1.0f, 1.0f));
    in.ping = true;
    tickMatch(st, 1.0f / 64.0f, in);
    CHECK(st.pings.size() == 1);
    if (!st.pings.empty()) {
        CHECK(st.pings[0].kind == PingKind::Enemy);
        CHECK(st.pings[0].ttl > 7.5f);
    }
    CHECK(ally->bot.threatTimer > 4.0f);

    // 2. Aiming at open floor replaces with a Move ping; friendly bot moves toward ping!
    in.ping = false;
    tickMatch(st, 1.0f / 64.0f, in);
    in.yaw = kPi * 0.5f;
    in.pitch = -0.35f;
    in.ping = true;
    tickMatch(st, 1.0f / 64.0f, in);
    CHECK(st.pings.size() == 1 && st.pings[0].kind == PingKind::Move);

    // 3. Ping ages and expires cleanly.
    in.ping = false;
    for (int i = 0; i < 250; ++i) tickMatch(st, 0.05f, in);
    CHECK(st.pings.empty());
}

static void testDestructionPhase5() {
    GameMap m;
    m.width = 40.0f;
    m.depth = 40.0f;
    m.spawnsT = {{10.0f, 0.0f, 10.0f, 0.0f}};
    m.spawnsCT = {{10.0f, 0.0f, 30.0f, kPi}};
    m.sites[0] = {'A', 20.0f, 0.0f, 20.0f, 3.0f};
    m.sites[1] = {'B', 30.0f, 0.0f, 20.0f, 3.0f};
    // Destructible wooden crate right in front of T spawn
    m.boxes.push_back({9.4f, 10.6f, 0.0f, 1.2f, 14.0f, 15.2f, BoxKind::Crate, SurfaceMat::WoodCrate});
    // Shootable ceiling/wall light
    m.lights.push_back({{14.0f, 2.2f, 14.0f}, {1.0f, 0.95f, 0.85f}, 6.0f, 10.0f});
    setActiveMap(m);

    GameState st = createMatch(Team::T, 7, 5555);
    st.phase = Phase::Live;
    st.pauseBots = true;
    Player* me = humanPlayer(st);
    CHECK(me != nullptr);
    if (!me) {
        setActiveMap(makeDustyardMap());
        return;
    }
    bool keptEnemy = false;
    for (auto& pl : st.players) {
        if (pl.id == me->id) continue;
        if (!keptEnemy && pl.team != me->team) {
            keptEnemy = true;
            pl.pos = pl.prevPos = {35.0f, 0.0f, 35.0f};
        } else {
            pl.alive = false;
        }
    }
    me->pos = me->prevPos = {10.0f, 0.0f, 10.0f};
    me->primary = WeaponId::Ak47;
    me->primaryMag = 30;
    me->activeSlot = WeaponSlot::Primary;

    // 1. Shootable light: firing directly at the lamp shatters it and emits LightBreak.
    Vec3 toL = normalize(Vec3{14.0f, 2.2f, 14.0f} - playerEyePos(*me));
    PlayerInput in;
    in.yaw = std::atan2(toL.x, toL.z);
    in.pitch = std::asin(clampf(toL.y, -1.0f, 1.0f));
    in.fire = true;
    bool lightBroke = false;
    tickMatch(st, 1.0f / 64.0f, in);
    for (const auto& ev : st.events)
        if (ev.kind == SimEventKind::LightBreak) lightBroke = true;
    CHECK(lightBroke);
    CHECK(!st.brokenLights.empty() && st.brokenLights[0] == 1);

    // 2. Splintering wooden crate: sustained rifle fire breaks the crate and emits CrateBreak!
    Vec3 toC = normalize(Vec3{10.0f, 0.7f, 14.6f} - playerEyePos(*me));
    in.yaw = std::atan2(toC.x, toC.z);
    in.pitch = std::asin(clampf(toC.y, -1.0f, 1.0f));
    bool crateBroke = false;
    for (int i = 0; i < 60 && !crateBroke; ++i) {
        in.fire = true;
        tickMatch(st, 0.05f, in);
        for (const auto& ev : st.events)
            if (ev.kind == SimEventKind::CrateBreak) crateBroke = true;
    }
    CHECK(crateBroke);
    CHECK(getGameMap().boxes[0].broken);

    // 3. Bullet-reactive downed ragdoll: hitRay strikes settled ragdoll and push wakes it cleanly!
    Vec3 joints[RjCount];
    for (int i = 0; i < RjCount; ++i) joints[i] = {20.0f, 1.0f + (i == RjHead ? 0.6f : 0.0f), 20.0f + i * 0.03f};
    Ragdoll rag;
    rag.start(joints, joints, 1.0f / 60.0f, false);
    for (int i = 0; i < 360; ++i) rag.step(getGameMap(), 1.0f / 60.0f);
    int hitJ = -1;
    Vec3 hitP{};
    Vec3 rTarget = rag.joint(RjChest);
    Vec3 rOrig = rTarget + Vec3{0.0f, 1.5f, -2.0f};
    Vec3 rDir = normalize(rTarget - rOrig);
    CHECK(rag.hitRay(rOrig, rDir, 10.0f, hitJ, hitP));
    CHECK(hitJ >= 0 && hitJ < RjCount);
    Vec3 beforeP = rag.joint(hitJ);
    rag.push(hitJ, rDir * 6.0f + Vec3{0.0f, 2.0f, 0.0f});
    CHECK(!rag.asleep());
    rag.step(getGameMap(), 1.0f / 60.0f);
    rag.step(getGameMap(), 1.0f / 60.0f);
    CHECK(length(rag.joint(hitJ) - beforeP) > 0.02f);

    setActiveMap(makeDustyardMap());
}

static void testKillcamAndDamageReportPhase6() {
    GameMap gm;
    gm.name = "phase6_arena";
    gm.width = 40.0f;
    gm.depth = 40.0f;
    gm.spawnsT = {{10.0f, 0.0f, 10.0f, 0.0f}};
    gm.spawnsCT = {{10.0f, 0.0f, 20.0f, kPi}};
    gm.sites[0] = {'A', 20.0f, 0.0f, 20.0f, 3.0f};
    gm.sites[1] = {'B', 30.0f, 0.0f, 30.0f, 3.0f};
    setActiveMap(gm);

    GameState st = createMatch(Team::T, 7, 606);
    st.phase = Phase::Live;
    st.pauseBots = true;
    Player* me = humanPlayer(st);
    CHECK(me != nullptr);
    Player* killer = nullptr;
    Player* ally = nullptr;
    Player* spareAlly = nullptr;
    Player* spareEnemy = nullptr;
    for (auto& pl : st.players) {
        if (pl.id == me->id) continue;
        if (pl.team != me->team && !killer) {
            killer = &pl;
        } else if (pl.team != me->team && !spareEnemy) {
            spareEnemy = &pl;
        } else if (pl.team == me->team && !ally) {
            ally = &pl;
        } else if (pl.team == me->team && !spareAlly) {
            spareAlly = &pl;
        } else {
            pl.alive = false;
        }
    }
    CHECK(killer != nullptr && ally != nullptr && spareAlly != nullptr && spareEnemy != nullptr);
    me->pos = me->prevPos = {10.0f, 0.0f, 10.0f};
    me->health = 100.0f;
    me->armor = 100.0f;
    me->helmet = true;
    me->primary = WeaponId::Ak47;
    me->primaryMag = 30;
    me->activeSlot = WeaponSlot::Primary;

    killer->pos = killer->prevPos = {10.0f, 0.0f, 19.0f};
    killer->human = true;
    killer->health = 100.0f;
    killer->armor = 0.0f;
    killer->primary = WeaponId::Ak47;
    killer->primaryMag = 30;
    killer->activeSlot = WeaponSlot::Primary;

    ally->pos = ally->prevPos = {14.0f, 0.0f, 10.0f};
    ally->human = true;
    ally->health = 100.0f;
    ally->armor = 0.0f;
    spareAlly->pos = spareAlly->prevPos = {35.0f, 0.0f, 5.0f};
    spareAlly->human = true;
    spareEnemy->pos = spareEnemy->prevPos = {35.0f, 0.0f, 35.0f};
    spareEnemy->human = true;

    size_t meIdx = 0, killerIdx = 0, allyIdx = 0;
    for (size_t i = 0; i < st.players.size(); ++i) {
        if (&st.players[i] == me) meIdx = i;
        else if (&st.players[i] == killer) killerIdx = i;
        else if (&st.players[i] == ally) allyIdx = i;
    }

    std::vector<PlayerInput> inputs(st.players.size());
    // 1. Local player fires one chest shot at killer before dying so 'dealt' breakdown is populated.
    {
        Vec3 toChest = normalize((killer->pos + Vec3{0.0f, 1.28f, 0.0f}) - playerEyePos(*me));
        PlayerInput inMe;
        inMe.yaw = std::atan2(toChest.x, toChest.z);
        inMe.pitch = std::asin(clampf(toChest.y, -1.0f, 1.0f));
        inMe.fire = true;
        inputs[meIdx] = inMe;
        tickMatch(st, 1.0f / 64.0f, {}, &inputs);
    }
    CHECK(killer->health < 100.0f && killer->health > 50.0f);

    // 2. Killer lands one chest shot, then a lethal headshot on local player.
    {
        Vec3 toMeChest = normalize((me->pos + Vec3{0.0f, 1.28f, 0.0f}) - playerEyePos(*killer));
        PlayerInput inK;
        inK.yaw = std::atan2(toMeChest.x, toMeChest.z);
        inK.pitch = std::asin(clampf(toMeChest.y, -1.0f, 1.0f));
        inK.fire = true;
        inputs[meIdx] = {};
        inputs[killerIdx] = inK;
        tickMatch(st, 1.0f / 64.0f, {}, &inputs);
        inputs[killerIdx].fire = false;
        for (int i = 0; i < 30; ++i) tickMatch(st, 1.0f / 64.0f, {}, &inputs);

        Vec3 toMeHead = normalize((me->pos + Vec3{0.0f, 1.66f, 0.0f}) - playerEyePos(*killer));
        inK.yaw = std::atan2(toMeHead.x, toMeHead.z);
        inK.pitch = std::asin(clampf(toMeHead.y, -1.0f, 1.0f));
        inK.fire = true;
        inputs[killerIdx] = inK;
        tickMatch(st, 1.0f / 64.0f, {}, &inputs);
    }
    CHECK(!me->alive);
    CHECK(me->deathReport.valid);
    CHECK(me->deathReport.killerId == killer->id);
    CHECK(me->deathReport.killerName == killer->name);
    CHECK(me->deathReport.weapon == WeaponId::Ak47);
    CHECK(me->deathReport.headshot);
    CHECK(me->deathReport.distanceM > 8.5f && me->deathReport.distanceM < 9.5f);
    CHECK(me->deathReport.killerHpLeft > 50.0f && me->deathReport.killerHpLeft < 100.0f);
    CHECK(me->deathReport.taken[HitChest].hits >= 1);
    CHECK(me->deathReport.taken[HitHead].hits >= 1);
    CHECK(me->deathReport.dealt[HitChest].hits >= 1 && me->deathReport.dealt[HitChest].dmg > 20.0f);
    CHECK(me->deathReport.killcamT > 3.2f);
    CHECK(me->deathReport.reportT > 3.9f && me->deathReport.reportT <= 4.0f);
    CHECK(killer->multiKillCount == 1);

    // 3. Killer eliminates ally within the 4.5s window -> multiKillCount reaches 2, and killcamT/reportT decay.
    inputs[killerIdx].fire = false;
    for (int i = 0; i < 32; ++i) tickMatch(st, 1.0f / 64.0f, {}, &inputs);
    CHECK(me->deathReport.killcamT < 3.2f && me->deathReport.killcamT > 2.5f);
    CHECK(me->deathReport.reportT < 3.6f && me->deathReport.reportT > 3.3f);
    {
        Vec3 toAllyHead = normalize((ally->pos + Vec3{0.0f, 1.66f, 0.0f}) - playerEyePos(*killer));
        PlayerInput inK;
        inK.yaw = std::atan2(toAllyHead.x, toAllyHead.z);
        inK.pitch = std::asin(clampf(toAllyHead.y, -1.0f, 1.0f));
        inK.fire = true;
        inputs[killerIdx] = inK;
        tickMatch(st, 1.0f / 64.0f, {}, &inputs);
    }
    CHECK(!ally->alive);
    CHECK(killer->multiKillCount == 2);
    CHECK(killer->multiKillTimer > 4.0f);

    // 4. After > 4.5 s, killcamT and the 4s ELIMINATED reportT hit 0 and multiKillCount resets cleanly.
    inputs[killerIdx].fire = false;
    for (int i = 0; i < 320; ++i) tickMatch(st, 1.0f / 64.0f, {}, &inputs);
    CHECK(me->deathReport.killcamT == 0.0f);
    CHECK(me->deathReport.reportT == 0.0f);
    CHECK(killer->multiKillCount == 0);
    (void)allyIdx;

    setActiveMap(makeDustyardMap());
}

static void testKeybindings() {
    KeyBinds kb;
    // 1. All default bindings are valid, named, and unique.
    for (int i = 0; i < kBindCount; ++i) {
        CHECK(isBindableKey(kb.keys[i]));
        CHECK(!keyName(kb.keys[i]).empty());
        CHECK(KeyBinds::findById(kBindMeta[i].id) == i);
        for (int j = i + 1; j < kBindCount; ++j) CHECK(kb.keys[i] != kb.keys[j]);
    }
    CHECK(keyName(VK_LBUTTON) == "LMB" && keyName(VK_RBUTTON) == "RMB" && keyName(VK_MBUTTON) == "MMB");
    CHECK(keyName(VK_XBUTTON1) == "MOUSE4" && keyName(VK_XBUTTON2) == "MOUSE5" && keyName(VK_SPACE) == "SPACE");

    // 2. Rebinding to free keyboard & side mouse keys works.
    CHECK(kb.setKey(BindAction::Jump, 'X'));
    CHECK(kb.key(BindAction::Jump) == 'X');
    CHECK(kb.setKey(BindAction::LeanLeft, VK_XBUTTON1));
    CHECK(kb.setKey(BindAction::LeanRight, VK_XBUTTON2));
    CHECK(kb.key(BindAction::LeanLeft) == VK_XBUTTON1 && kb.key(BindAction::LeanRight) == VK_XBUTTON2);

    // 3. Conflict resolution auto-swaps instead of creating duplicate or unbound actions.
    CHECK(kb.setKey(BindAction::LeanLeft, 'Q'));
    CHECK(kb.key(BindAction::LeanLeft) == 'Q');
    CHECK(kb.key(BindAction::QuickSwitch) == VK_XBUTTON1);
    for (int i = 0; i < kBindCount; ++i)
        for (int j = i + 1; j < kBindCount; ++j) CHECK(kb.keys[i] != kb.keys[j]);

    // 4. Reserved / invalid keys are rejected without corrupting state.
    CHECK(!kb.setKey(BindAction::Fire, VK_ESCAPE));
    CHECK(!kb.setKey(BindAction::Fire, VK_F11));
    CHECK(!kb.setKey(BindAction::Fire, 0));
    CHECK(kb.key(BindAction::Fire) == VK_LBUTTON);

    // 5. Persistence round-trip helper (setById) & resetDefaults.
    CHECK(kb.setById("ping", VK_MBUTTON));
    CHECK(kb.key(BindAction::Ping) == VK_MBUTTON && kb.isBound(VK_MBUTTON));
    CHECK(!kb.setById("unknown_action", 'K'));
    kb.resetDefaults();
    CHECK(kb.key(BindAction::Jump) == VK_SPACE && kb.key(BindAction::Prone) == 'X' && kb.key(BindAction::LeanLeft) == 'Z' &&
          kb.key(BindAction::QuickSwitch) == 'Q');
    CHECK(kb.key(BindAction::Ping) == 'V' && !kb.isBound(VK_MBUTTON));
}

static void testMovementProneAndSniper() {
    const float dt = 1.0f / 64.0f;
    auto planar = [](const Player& q) { return std::hypot(q.vel.x, q.vel.z); };
    auto run = [&](GameState& g, PlayerInput in, float secs) {
        for (float t = 0.0f; t < secs; t += dt) {
            in.yaw = human(g).yaw;
            tickMatch(g, dt, in);
            g.events.clear();
        }
    };

    // 1. Faster sprint speed (~8.8 m/s with M4) and much faster unscoped left/right strafe (~7.3 m/s).
    {
        GameState s = liveMatch(Team::CT);
        enableFreeArsenal(s);
        Player& p = human(s);
        const Vec3 startPos = p.pos;
        const float startYaw = p.yaw;
        PlayerInput in = idle(p);
        in.strafe = 1.0f;
        run(s, in, 0.45f);
        const float hipStrafe = planar(p);
        CHECK(hipStrafe > 6.5f);

        p.pos = startPos;
        p.yaw = startYaw;
        p.vel = {};
        in.strafe = 0.0f;
        in.forward = 1.0f;
        in.sprint = true;
        run(s, in, 0.8f);
        CHECK(p.sprinting && planar(p) > 8.2f);
    }

    // 2. Scoped side-to-side strafe is much faster than scoped forward walk (~6.0 m/s vs ~1.6 m/s).
    {
        GameState s = liveMatch(Team::CT);
        enableFreeArsenal(s);
        Player& p = human(s);
        const Vec3 startPos = p.pos;
        const float startYaw = p.yaw;
        p.primary = WeaponId::Awp;
        p.activeSlot = WeaponSlot::Primary;
        p.scopeLevel = 1;
        PlayerInput in = idle(p);
        in.forward = 1.0f;
        run(s, in, 0.8f);
        const float fwdScoped = planar(p);

        p.pos = startPos;
        p.yaw = startYaw;
        p.vel = {};
        in.forward = 0.0f;
        in.strafe = 1.0f;
        run(s, in, 0.8f);
        const float strafeScoped = planar(p);
        std::printf("    scoped fwd %.2f m/s, scoped strafe %.2f m/s\n", fwdScoped, strafeScoped);
        CHECK(fwdScoped > 1.40f && fwdScoped < 1.80f);
        CHECK(strafeScoped > 5.50f && strafeScoped > fwdScoped * 3.3f);
    }

    // 3. Prone stance: toggle down, low eye/hull, tighter spread, reduced recoil, prone hitbox, crouch/jump/sprint exit.
    {
        GameState s = liveMatch(Team::CT);
        enableFreeArsenal(s);
        Player& p = human(s);
        p.pos = {36.0f, 0.0f, 30.0f};
        p.yaw = 0.0f;
        p.primary = WeaponId::M4A4;
        p.activeSlot = WeaponSlot::Primary;
        const float standEye = playerEyePos(p).y;
        const float standSpread = computeWeaponSpread(p);

        PlayerInput in = idle(p);
        in.prone = true;
        tickMatch(s, dt, in);
        in.prone = false;
        run(s, in, 0.45f);
        CHECK(p.isProne && p.prone == 1.0f);
        CHECK(playerEyePos(p).y < 0.50f && playerEyePos(p).y < standEye - 1.0f);
        CHECK(computeWeaponSpread(p) < standSpread * 0.65f);

        // Prone horizontal hitbox: a shot at standing chest height (y = 1.2 m) misses cleanly; a low shot at y = 0.28 m hits.
        PlayerHitbox phb{p.id, p.team, true, p.pos.x, p.pos.y, p.pos.z, MatchConfig::kProneHeight, p.yaw, false, 0.0f, p.prone};
        std::vector<PlayerHitbox> one{phb};
        RayHit hi = raycastWorld(getGameMap(), {p.pos.x, 1.20f, p.pos.z + 5.0f}, {0, 0, -1}, 12.0f, one, -1, nullptr, true);
        RayHit lo = raycastWorld(getGameMap(), {p.pos.x, 0.28f, p.pos.z + 5.0f}, {0, 0, -1}, 12.0f, one, -1, nullptr, true);
        CHECK(!hi.hitPlayer);
        CHECK(lo.hitPlayer && lo.playerId == p.id);

        // Prone crawl moves smoothly along the ground (slow tactical crawl, not stuck).
        in.strafe = 1.0f;
        run(s, in, 0.6f);
        const float crawlSpd = planar(p);
        CHECK(crawlSpd > 0.70f && crawlSpd < 3.20f);
        in.strafe = 0.0f;
        run(s, in, 0.3f);

        // Prone recoil kick is lower than standing recoil kick.
        p.aimPunchPitch = 0.0f;
        in.fire = true;
        tickMatch(s, dt, in);
        const float proneKick = p.aimPunchPitch;
        in.fire = false;

        // Pressing Crouch transitions smoothly from prone into crouch; pressing Jump while prone stands up without jumping.
        in.crouch = true;
        run(s, in, 0.50f);
        CHECK(!p.isProne && p.prone == 0.0f && p.crouch);
        in.crouch = false;
        run(s, in, 0.35f);
        CHECK(!p.crouch && p.duck == 0.0f);

        // Compare standing recoil kick against prone kick.
        p.recoilShots = 0;
        p.shootCooldown = 0.0f;
        p.aimPunchPitch = 0.0f;
        in.fire = true;
        tickMatch(s, dt, in);
        const float standKick = p.aimPunchPitch;
        CHECK(proneKick > 0.0f && proneKick < standKick * 0.70f);
        in.fire = false;

        // Toggle back prone, then press Jump -> stands up cleanly while staying grounded.
        in.prone = true;
        tickMatch(s, dt, in);
        in.prone = false;
        run(s, in, 0.45f);
        CHECK(p.isProne);
        in.jump = true;
        tickMatch(s, dt, in);
        CHECK(p.grounded && !p.wantProne);
        in.jump = false;
        run(s, in, 0.45f);
        CHECK(!p.isProne && p.prone == 0.0f);
    }

    // 4. Quick sniper reload & bolt cycle, auto-rescope after each scoped shot, and no car/traffic sounds on downtown.
    {
        const WeaponSpec& awp = getWeaponSpec(WeaponId::Awp);
        CHECK(boltAction(awp) && awp.cycleTime <= 0.95f && awp.reloadTime <= 1.50f);
        GameState s = liveMatch(Team::CT);
        enableFreeArsenal(s);
        Player& p = human(s);
        p.primary = WeaponId::Awp;
        p.activeSlot = WeaponSlot::Primary;
        p.primaryMag = 5;
        p.primaryReserve = 15;

        // Scoped shot at zoom level 2: drops out during bolt cycle, then returns automatically to zoom level 2.
        p.scopeLevel = 2;
        PlayerInput in = idle(p);
        in.fire = true;
        tickMatch(s, dt, in);
        in.fire = false;
        CHECK(p.scopeLevel == 0 && p.reScopeLevel == 2 && p.shootCooldown > 0.5f);
        run(s, in, awp.cycleTime + 0.05f);
        CHECK(p.scopeLevel == 2 && p.reScopeLevel == 0);

        // Unscoped hip-fire stays unscoped after bolt cycle.
        p.scopeLevel = 0;
        in.fire = true;
        tickMatch(s, dt, in);
        in.fire = false;
        run(s, in, awp.cycleTime + 0.05f);
        CHECK(p.scopeLevel == 0);

        // Quick dry reload (<= 1.5 s) and tactical reload (< 1.2 s).
        p.primaryMag = 0;
        in.reload = true;
        tickMatch(s, dt, in);
        CHECK(p.dryReload && p.reloadLeft > 0.0f && p.reloadLeft <= 1.50f);
        in.reload = false;
        run(s, in, 1.55f);
        CHECK(p.reloadLeft == 0.0f && p.primaryMag == awp.magSize);

        p.primaryMag = 2;
        in.reload = true;
        tickMatch(s, dt, in);
        CHECK(!p.dryReload && p.reloadLeft > 0.0f && p.reloadLeft < 1.20f);

        // Downtown level has no car/traffic ambient emitters.
        LevelData dtGen = makeDowntownLevel();
        for (const MapSound& ms : dtGen.sounds) CHECK(ms.kind != AmbientKind::Traffic);
        LevelData dtDisk;
        std::string err;
        CHECK(loadLevelFile("levels/vp_downtown.lvl", dtDisk, &err));
        for (const MapSound& ms : dtDisk.sounds) CHECK(ms.kind != AmbientKind::Traffic);
    }

    // 5. Walking over a killed enemy automatically collects their ammo and grenades.
    {
        GameState s = liveMatch(Team::CT);
        enableFreeArsenal(s);
        Player& me = human(s);
        Player* enemy = nullptr;
        for (auto& q : s.players) {
            if (q.team != me.team) { enemy = &q; break; }
        }
        CHECK(enemy != nullptr);
        parkEveryoneElse(s, me.id, enemy->id);
        me.pos = {36.0f, 0.0f, 30.0f};
        me.yaw = 0.0f;
        me.pitch = 0.0f;
        me.primary = WeaponId::Awp;
        me.activeSlot = WeaponSlot::Primary;
        me.scopeLevel = 1;
        me.primaryMag = 5;
        me.primaryReserve = 5;   // low reserve (max 30)
        me.secondaryReserve = 4; // low pistol reserve (max 24)
        me.grenades.clear();

        enemy->pos = {36.0f, 0.0f, 35.0f};
        enemy->health = 50.0f;
        enemy->armor = 0.0f;
        enemy->primary = WeaponId::M4A4;
        enemy->primaryMag = 20;
        enemy->primaryReserve = 40;
        enemy->secondaryMag = 10;
        enemy->secondaryReserve = 12;
        enemy->grenades = {WeaponId::HeGrenade, WeaponId::SmokeGrenade};

        // Kill enemy with sniper shot.
        PlayerInput in = idle(me);
        in.fire = true;
        tickMatch(s, dt, in);
        in.fire = false;
        CHECK(!enemy->alive && !s.corpseLoot.empty());

        // Run over the fallen enemy's position and verify ammo + grenades are collected automatically.
        me.pos = {36.0f, 0.0f, 34.4f};
        s.events.clear();
        tickMatch(s, dt, in);
        bool sawLootEv = false;
        for (const SimEvent& ev : s.events)
            if (ev.kind == SimEventKind::LootPickup && ev.sourceId == me.id) sawLootEv = true;
        CHECK(sawLootEv);
        CHECK(me.primaryReserve == getWeaponSpec(WeaponId::Awp).reserveMax);
        CHECK(me.secondaryReserve == std::min(getWeaponSpec(me.secondary).reserveMax, 4 + 10 + 12));
        CHECK(me.grenades.size() == 2);
    }
}

static void testKnifeModelAndStabDamage() {
    const float dt = 1.0f / 64.0f;

    // 1. Verify the updated knife glTF asset and its PBR textures on disk.
    {
        std::string kdir;
        for (const char* d : {"models\\weapons\\models\\knife_tac\\", "..\\models\\weapons\\models\\knife_tac\\"}) {
            if (std::ifstream(std::string(d) + "knife_tac.gltf")) {
                kdir = d;
                break;
            }
        }
        CHECK(!kdir.empty());
        std::ifstream kf(kdir + "knife_tac.gltf");
        std::string kt((std::istreambuf_iterator<char>(kf)), std::istreambuf_iterator<char>());
        CHECK(kt.find("\"weapon_hand_r\"") != std::string::npos);
        CHECK(kt.find("knife_tac_albedo.png") != std::string::npos);
        CHECK(kt.find("knife_tac_n.png") != std::string::npos);
        CHECK(kt.find("knife_tac_orm.png") != std::string::npos);
        CHECK(static_cast<bool>(std::ifstream(kdir + "knife_tac.bin")));
        CHECK(static_cast<bool>(std::ifstream(kdir + "knife_tac_albedo.png")));
        CHECK(static_cast<bool>(std::ifstream(kdir + "knife_tac_n.png")));
        CHECK(static_cast<bool>(std::ifstream(kdir + "knife_tac_orm.png")));
    }

    // 2. Light slash (left click) damages an enemy even while sprinting and emits impact + hit confirm.
    {
        GameState s = liveMatch(Team::CT);
        Player& me = human(s);
        Player* enemy = nullptr;
        for (auto& q : s.players) {
            if (q.team != me.team) { enemy = &q; break; }
        }
        CHECK(enemy != nullptr);
        parkEveryoneElse(s, me.id, enemy->id);
        me.pos = {36.0f, 0.0f, 30.0f};
        me.yaw = 0.0f;
        me.pitch = 0.0f;
        me.activeSlot = WeaponSlot::Knife;
        me.shootCooldown = 0.0f;
        me.sprinting = true;

        enemy->pos = {36.0f, 0.0f, 31.6f};
        enemy->yaw = kPi; // facing us
        enemy->health = 100.0f;
        enemy->armor = 100.0f;

        PlayerInput in = idle(me);
        in.fire = true;
        in.forward = 1.0f;
        in.sprint = true;
        s.events.clear();
        tickMatch(s, dt, in);
        CHECK(enemy->alive && enemy->health < 70.0f);
        bool sawSwing = false, sawImpact = false, sawConfirm = false;
        for (const SimEvent& ev : s.events) {
            if (ev.kind == SimEventKind::KnifeSwing && ev.sourceId == me.id && !ev.flag) sawSwing = true;
            if (ev.kind == SimEventKind::BulletImpact && ev.weapon == WeaponId::Knife && ev.flag && ev.targetId == enemy->id) sawImpact = true;
            if (ev.kind == SimEventKind::HitConfirm && ev.sourceId == me.id && ev.targetId == enemy->id) sawConfirm = true;
        }
        CHECK(sawSwing && sawImpact && sawConfirm);
    }

    // 3. Heavy stab (right click) kills an armored enemy in one stab.
    {
        GameState s = liveMatch(Team::CT);
        Player& me = human(s);
        Player* enemy = nullptr;
        for (auto& q : s.players) {
            if (q.team != me.team) { enemy = &q; break; }
        }
        CHECK(enemy != nullptr);
        parkEveryoneElse(s, me.id, enemy->id);
        me.pos = {36.0f, 0.0f, 30.0f};
        me.yaw = 0.0f;
        me.pitch = 0.0f;
        me.activeSlot = WeaponSlot::Knife;
        me.shootCooldown = 0.0f;

        enemy->pos = {36.0f, 0.0f, 31.7f};
        enemy->yaw = kPi;
        enemy->health = 100.0f;
        enemy->armor = 100.0f;

        PlayerInput in = idle(me);
        in.altFire = true;
        s.events.clear();
        tickMatch(s, dt, in);
        CHECK(!enemy->alive);
        bool sawHeavySwing = false, sawKillImpact = false;
        for (const SimEvent& ev : s.events) {
            if (ev.kind == SimEventKind::KnifeSwing && ev.sourceId == me.id && ev.flag) sawHeavySwing = true;
            if (ev.kind == SimEventKind::BulletImpact && ev.weapon == WeaponId::Knife && ev.flag && ev.flag2) sawKillImpact = true;
        }
        CHECK(sawHeavySwing && sawKillImpact);
    }

    // 4. Stabbing a prone enemy at close range connects reliably.
    {
        GameState s = liveMatch(Team::CT);
        Player& me = human(s);
        Player* enemy = nullptr;
        for (auto& q : s.players) {
            if (q.team != me.team) { enemy = &q; break; }
        }
        CHECK(enemy != nullptr);
        parkEveryoneElse(s, me.id, enemy->id);
        me.pos = {36.0f, 0.0f, 30.0f};
        me.yaw = 0.0f;
        me.pitch = -0.65f; // looking down at prone target
        me.activeSlot = WeaponSlot::Knife;
        me.shootCooldown = 0.0f;

        enemy->pos = {36.0f, 0.0f, 31.3f};
        enemy->yaw = kPi;
        enemy->prone = true;
        enemy->isProne = true;
        enemy->health = 100.0f;
        enemy->armor = 0.0f;

        PlayerInput in = idle(me);
        in.altFire = true;
        tickMatch(s, dt, in);
        CHECK(!enemy->alive);
    }
}

static void testFn502PistolDotSight() {
    const float dt = 1.0f / 64.0f;

    // 1. Verify the FN 502 Tactical glTF model, PBR maps, joints, and sight/eject markers on disk.
    {
        std::string pdir;
        for (const char* d : {"models\\weapons\\models\\pistol_tac\\", "..\\models\\weapons\\models\\pistol_tac\\"}) {
            if (std::ifstream(std::string(d) + "pistol_tac.gltf")) {
                pdir = d;
                break;
            }
        }
        CHECK(!pdir.empty());
        std::ifstream pf(pdir + "pistol_tac.gltf");
        std::string pt((std::istreambuf_iterator<char>(pf)), std::istreambuf_iterator<char>());
        for (const char* tok : {"\"slide\"", "\"magazine\"", "\"weapon_hand_r\"", "\"iron_rear\"", "\"iron_front\"", "\"shell_eject\"",
                                "pistol_tac_albedo.png", "pistol_tac_n.png", "pistol_tac_orm.png"})
            CHECK(pt.find(tok) != std::string::npos);
        CHECK(static_cast<bool>(std::ifstream(pdir + "pistol_tac.bin")));
        CHECK(static_cast<bool>(std::ifstream(pdir + "pistol_tac_albedo.png")));
        CHECK(static_cast<bool>(std::ifstream(pdir + "pistol_tac_n.png")));
        CHECK(static_cast<bool>(std::ifstream(pdir + "pistol_tac_orm.png")));
    }

    // 2. Verify FN 502 Tactical spec supports Green/Red Dot ADS and tightens spread when aiming down sights.
    {
        const WeaponSpec& sp = getWeaponSpec(WeaponId::UspS);
        CHECK(std::string(sp.name) == "FN 502 Tactical");
        CHECK(hasRedDot(sp) && ownSights(WeaponId::UspS) && canAimDownSights(sp));

        GameState s = liveMatch(Team::CT);
        Player& me = human(s);
        me.secondary = WeaponId::UspS;
        me.activeSlot = WeaponSlot::Secondary;
        me.scopeLevel = 0;
        me.shootCooldown = 0.0f;
        float hipSpread = computeWeaponSpread(me);

        PlayerInput in = idle(me);
        in.altFire = true;
        tickMatch(s, dt, in);
        CHECK(me.scopeLevel == 1);
        float adsSpread = computeWeaponSpread(me);
        CHECK(adsSpread < hipSpread * 0.80f);
    }
}

static void testCtfAndBombGameplayE2E() {
    const float dt = 1.0f / 64.0f;
    auto runFor = [&](GameState& s, const PlayerInput& in, float sec) {
        int steps = static_cast<int>(sec / dt) + 1;
        for (int i = 0; i < steps; ++i) tickMatch(s, dt, in);
    };

    // 1. Versus Capture the Flag: steal, drop on death, return by owner, and 3 captures win the match.
    {
        setActiveMap(makeDustyardMap());
        GameState s = createVersusMatch(Objective::Flag, 2, 1337, Team::T);
        s.pauseBots = true;
        Player& me = human(s);
        // Advance past start hold into Live.
        runFor(s, idle(me), VersusConfig::kStartTime + 0.1f);
        CHECK(s.phase == Phase::Live);

        TeamFlag& ownFlag = s.versus.flags[0];
        TeamFlag& enemyFlag = s.versus.flags[1];
        Player* ctEnemy = nullptr;
        for (auto& q : s.players) {
            if (q.team == Team::CT) { ctEnemy = &q; break; }
        }
        CHECK(ctEnemy != nullptr);
        parkEveryoneElse(s, me.id, ctEnemy->id);

        // Steal enemy flag by stepping onto CT's flag stand.
        me.pos = enemyFlag.home;
        s.events.clear();
        tickMatch(s, dt, idle(me));
        CHECK(enemyFlag.carrier == me.id && !enemyFlag.dropped);

        // Drop enemy flag when CT touches it after carrier dies (simulate enemy killing carrier).
        ctEnemy->pos = me.pos + Vec3{1.5f, 0.0f, 0.0f};
        me.health = 1.0f;
        me.armor = 0.0f;
        ctEnemy->yaw = std::atan2(me.pos.x - ctEnemy->pos.x, me.pos.z - ctEnemy->pos.z);
        ctEnemy->pitch = 0.0f;
        // Let enemy kill carrier via direct damage event or knife -> test drop & return flow.
        s.pauseBots = false;
        ctEnemy->activeSlot = WeaponSlot::Knife;
        ctEnemy->shootCooldown = 0.0f;
        me.alive = false;
        // Trigger flag drop detection via versusFlags on next tick.
        tickMatch(s, dt, idle(me));
        CHECK(enemyFlag.carrier < 0 && enemyFlag.dropped);
        s.pauseBots = true;

        // Owner team touching its own dropped flag returns it straight home.
        ctEnemy->pos = enemyFlag.pos;
        s.events.clear();
        tickMatch(s, dt, idle(me));
        CHECK(!enemyFlag.dropped && length(enemyFlag.pos - enemyFlag.home) < 0.05f);

        // Revive human and verify 7-second circle hold (leaving resets progress; holding 7s scores; 3 captures win).
        me.alive = true;
        me.health = 100.0f;
        ctEnemy->pos = {1.5f, 0.0f, 1.5f};
        for (int cap = 1; cap <= VersusConfig::kCapturesToWin; ++cap) {
            me.pos = enemyFlag.home;
            tickMatch(s, dt, idle(me));
            CHECK(enemyFlag.carrier == me.id);
            me.pos = ownFlag.home;
            runFor(s, idle(me), 2.5f);
            CHECK(s.scoreT == cap - 1 && enemyFlag.captureProgress > 2.0f);
            if (cap == 1) {
                // Stepping outside the circle resets capture progress back to 0.
                me.pos = ownFlag.home + Vec3{VersusConfig::kBaseRadius + 2.0f, 0.0f, 0.0f};
                tickMatch(s, dt, idle(me));
                CHECK(enemyFlag.captureProgress == 0.0f && s.scoreT == 0);
                me.pos = ownFlag.home;
                runFor(s, idle(me), VersusConfig::kCaptureHoldTime + 0.1f);
            } else {
                runFor(s, idle(me), VersusConfig::kCaptureHoldTime - 2.0f);
            }
            CHECK(s.scoreT == cap);
            CHECK(enemyFlag.carrier < 0 && !enemyFlag.dropped && enemyFlag.captureProgress == 0.0f);
        }
        CHECK(s.phase == Phase::Post && s.versus.finished && s.matchWinner == Team::T);
    }

    // 2. Versus Bomb: intentional C4 drop with G respects cooldown, teammate pickup works, plant via E & LMB, and CT defuse.
    {
        setActiveMap(makeDustyardMap());
        GameState s = createVersusMatch(Objective::Bomb, 2, 2026, Team::T);
        s.pauseBots = true;
        Player& me = human(s);
        runFor(s, idle(me), VersusConfig::kStartTime + 0.1f);
        CHECK(s.phase == Phase::Live);
        CHECK(me.hasC4 && s.bomb.state == BombState::Carried && s.bomb.carrierId == me.id);

        Player* tMate = nullptr;
        Player* ctDefuser = nullptr;
        for (auto& q : s.players) {
            if (q.id != me.id && q.team == Team::T && !tMate) tMate = &q;
            if (q.team == Team::CT && !ctDefuser) ctDefuser = &q;
        }
        CHECK(tMate != nullptr && ctDefuser != nullptr);
        tMate->pos = {2.0f, 0.0f, 2.0f};
        ctDefuser->pos = {4.0f, 0.0f, 4.0f};

        // Toss C4 with G: human should NOT immediately re-grab it on the next tick.
        me.pos = {36.0f, 0.0f, 30.0f};
        me.yaw = 0.0f;
        me.activeSlot = WeaponSlot::Bomb;
        PlayerInput dropIn = idle(me);
        dropIn.drop = true;
        tickMatch(s, dt, dropIn);
        CHECK(!me.hasC4 && s.bomb.state == BombState::Dropped && s.bomb.dropCooldown > 0.5f);
        tickMatch(s, dt, idle(me));
        CHECK(!me.hasC4 && s.bomb.state == BombState::Dropped); // still dropped, not instantly re-grabbed!

        // Teammate can pick up the dropped C4 right away.
        tMate->pos = s.bomb.pos;
        tickMatch(s, dt, idle(me));
        CHECK(tMate->hasC4 && s.bomb.state == BombState::Carried && s.bomb.carrierId == tMate->id);

        // Give C4 back to human and plant at Site A using Hold E (use).
        tMate->hasC4 = false;
        me.hasC4 = true;
        s.bomb.state = BombState::Carried;
        s.bomb.carrierId = me.id;
        const BombSite& siteA = getGameMap().sites[0];
        me.pos = {siteA.x, siteA.y, siteA.z};
        PlayerInput plantIn = idle(me);
        plantIn.use = true;
        runFor(s, plantIn, MatchConfig::kPlantTime + 0.15f);
        CHECK(s.bomb.state == BombState::Planted && !me.hasC4 && s.bomb.siteLabel == siteA.label);

        // Let CT defuse the planted bomb using Hold E (use).
        ctDefuser->pos = s.bomb.pos;
        ctDefuser->defuseKit = true;
        ctDefuser->human = true; // feed explicit defuse input
        PlayerInput defIn = idle(*ctDefuser);
        defIn.use = true;
        for (int step = 0; step < static_cast<int>((MatchConfig::kDefuseKitTime + 0.25f) / dt); ++step) {
            std::vector<PlayerInput> allIn(s.players.size());
            for (size_t i = 0; i < s.players.size(); ++i) {
                allIn[i] = (s.players[i].id == ctDefuser->id) ? defIn : idle(s.players[i]);
            }
            tickMatch(s, dt, idle(me), &allIn);
            if (s.phase == Phase::Post) break;
        }
        CHECK(s.phase == Phase::Post && s.scoreCT == 1);
    }
}

static void testSection1MovementPhysics() {
    const float dt = 1.0f / 64.0f;
    setActiveMap(makeDustyardMap());

    // 1. Counter-strafing stops significantly faster than releasing keys.
    {
        auto measureStopTicks = [&](bool counterStrafe) {
            GameState s = liveMatch(Team::CT);
            enableFreeArsenal(s);
            Player& p = human(s);
            p.pos = {36.0f, 0.0f, 30.0f};
            p.yaw = 0.0f;
            PlayerInput in = idle(p);
            in.strafe = 1.0f;
            for (int i = 0; i < 35; ++i) tickMatch(s, dt, in);
            CHECK(p.speed > 5.0f);
            in.strafe = counterStrafe ? -1.0f : 0.0f;
            int ticks = 0;
            for (; ticks < 40; ++ticks) {
                tickMatch(s, dt, in);
                if (p.vel.x <= 0.2f) break;
            }
            return ticks;
        };
        int coastTicks = measureStopTicks(false);
        int counterTicks = measureStopTicks(true);
        std::printf("    counter-strafe stop: %d ticks vs coast %d ticks\n", counterTicks, coastTicks);
        CHECK(counterTicks > 0 && counterTicks < coastTicks - 4);
        CHECK(counterTicks <= 10);
    }

    // 2. Anti-crouch-spam fatigue slows repeated rapid crouch taps and recovers.
    {
        GameState s = liveMatch(Team::CT);
        Player& p = human(s);
        p.pos = {36.0f, 0.0f, 30.0f};
        PlayerInput in = idle(p);
        for (int tap = 0; tap < 5; ++tap) {
            in.crouch = true;
            for (int i = 0; i < 5; ++i) tickMatch(s, dt, in);
            in.crouch = false;
            for (int i = 0; i < 3; ++i) tickMatch(s, dt, in);
        }
        CHECK(p.duckSpeed < 0.70f);
        // Pause standing: crouch speed recovers back to 1.0.
        in.crouch = false;
        for (int i = 0; i < 64; ++i) tickMatch(s, dt, in);
        CHECK(p.duckSpeed > 0.98f);
    }

    // 3. Jump buffer pressed just before landing executes jump on touchdown.
    {
        GameState s = liveMatch(Team::CT);
        Player& p = human(s);
        p.pos = {36.0f, 0.25f, 30.0f};
        p.vel = {0.0f, -6.0f, 0.0f};
        p.grounded = false;
        p.jumpLatch = false;
        PlayerInput in = idle(p);
        in.jump = true;
        tickMatch(s, dt, in);
        CHECK(p.jumpBuffer > 0.0f);
        in.jump = false;
        bool jumped = false;
        for (int i = 0; i < 8; ++i) {
            tickMatch(s, dt, in);
            if (!p.grounded && p.vel.y > 4.0f) {
                jumped = true;
                break;
            }
        }
        CHECK(jumped);
    }

    // 4. Stair step-up engages stepSmooth and decays smoothly back to 0.
    {
        LevelData L;
        L.width = L.depth = 20.0f;
        L.spawnsT.push_back({2.0f, 0.0f, 2.0f, 0.0f});
        L.spawnsCT.push_back({18.0f, 0.0f, 18.0f, 0.0f});
        Brush st;
        st.type = BrushType::Stairs;
        st.mn = {5, 0, 5};
        st.mx = {7, 2, 9};
        st.dir = RiseDir::PosZ;
        L.brushes.push_back(st);
        setActiveMap(buildGameMap(L));
        GameState s = liveMatch(Team::CT);
        Player& p = human(s);
        p.pos = {6.0f, 0.0f, 4.6f};
        p.yaw = 0.0f;
        PlayerInput in = idle(p);
        in.forward = 1.0f;
        bool sawSmooth = false;
        for (int i = 0; i < 50; ++i) {
            tickMatch(s, dt, in);
            if (p.stepSmooth < -0.04f) sawSmooth = true;
        }
        CHECK(sawSmooth);
        in.forward = 0.0f;
        for (int i = 0; i < 40; ++i) tickMatch(s, dt, in);
        CHECK(std::fabs(p.stepSmooth) < 0.005f);
        setActiveMap(makeDustyardMap());
    }

    // 5. Damage tagging scales with damage and immediately damps planar speed.
    {
        GameState s = liveMatch(Team::CT);
        Player& me = human(s);
        Player& e = firstEnemy(s);
        parkEveryoneElse(s, me.id, e.id);
        me.pos = {36.0f, 0.0f, 30.0f};
        me.yaw = 0.0f;
        me.primary = WeaponId::M4A4;
        me.primaryMag = 30;
        me.activeSlot = WeaponSlot::Primary;
        e.pos = {36.0f, 0.0f, 37.0f};
        e.vel = {5.5f, 0.0f, 0.0f};
        e.grounded = true;
        e.armor = 0.0f;
        PlayerInput in = idle(me);
        in.pitch = pitchTo(me, e, 1.30f);
        in.fire = true;
        tickMatch(s, dt, in);
        CHECK(e.tagTimer >= 0.35f && e.tagStrength >= 0.45f);
        CHECK(std::fabs(e.vel.x) < 5.0f);
    }
}

static void testSection2ShootingPhysics() {
    const float dt = 1.0f / 64.0f;
    setActiveMap(makeDustyardMap());

    // 1. Distinct per-weapon deterministic spray patterns (AK vs M4 vs SG553 vs MP7).
    {
        float akVsM4 = 0.0f, sgVsM4 = 0.0f;
        float akEarlyYaw = 0.0f, m4EarlyYaw = 0.0f;
        for (int i = 0; i < 30; ++i) {
            RecoilOffset ak = getWeaponRecoilStep(WeaponId::Ak47, i);
            RecoilOffset m4 = getWeaponRecoilStep(WeaponId::M4A4, i);
            RecoilOffset sg = getWeaponRecoilStep(WeaponId::Sg553, i);
            CHECK(ak.pitch == getWeaponRecoilStep(WeaponId::Ak47, i).pitch);
            akVsM4 += std::fabs(ak.yaw - m4.yaw);
            sgVsM4 += std::fabs(sg.yaw - m4.yaw);
            if (i >= 5 && i <= 8) {
                akEarlyYaw += ak.yaw;
                m4EarlyYaw += m4.yaw;
            }
        }
        CHECK(akVsM4 > 0.15f && sgVsM4 > 0.04f);
        CHECK(akEarlyYaw < -0.01f && m4EarlyYaw > 0.01f); // AK sweeps left while M4 sweeps right
        CHECK(getWeaponRecoveryTime(WeaponId::Ak47, true) < getWeaponRecoveryTime(WeaponId::Ak47, false));
        CHECK(getWeaponRecoveryTime(WeaponId::Deagle, false) > getWeaponRecoveryTime(WeaponId::UspS, false));
    }

    // 2. Continuous firing inaccuracy blooms per shot and recovers faster when crouched than standing.
    {
        auto fireAndRecover = [&](bool crouched) {
            GameState s = liveMatch(Team::CT);
            Player& p = human(s);
            p.pos = {36.0f, 0.0f, 30.0f};
            p.primary = WeaponId::Ak47;
            p.primaryMag = 30;
            p.activeSlot = WeaponSlot::Primary;
            PlayerInput in = idle(p);
            in.crouch = crouched;
            if (crouched) {
                for (int i = 0; i < 16; ++i) tickMatch(s, dt, in);
                CHECK(p.crouch);
            }
            p.fireInaccuracy = 0.020f;
            for (int i = 0; i < 16; ++i) tickMatch(s, dt, in); // 0.25 s recovery
            return p.fireInaccuracy;
        };
        float standLeft = fireAndRecover(false);
        float crouchLeft = fireAndRecover(true);
        std::printf("    fireInaccuracy after 0.25s: stand %.4f, crouch %.4f\n", standLeft, crouchLeft);
        CHECK(standLeft < 0.020f && crouchLeft < standLeft * 0.88f);
    }

    // 3. Landing from a jump spikes landInaccuracy and decays smoothly.
    {
        GameState s = liveMatch(Team::CT);
        Player& p = human(s);
        p.pos = {36.0f, 0.0f, 30.0f};
        p.primary = WeaponId::M4A4;
        p.activeSlot = WeaponSlot::Primary;
        float baseSpread = computeWeaponSpread(p);
        PlayerInput in = idle(p);
        in.jump = true;
        tickMatch(s, dt, in);
        in.jump = false;
        for (int i = 0; i < 120 && !p.grounded; ++i) tickMatch(s, dt, in);
        CHECK(p.grounded && p.landInaccuracy > 0.015f);
        float landSpread = computeWeaponSpread(p);
        CHECK(landSpread > baseSpread + 0.014f);
        for (int i = 0; i < 32; ++i) tickMatch(s, dt, in); // 0.5 s settle
        CHECK(p.landInaccuracy < 0.002f);
    }

    // 4. Shotgun pellets form a stratified center + balanced ring pattern across quadrants.
    {
        GameState s = liveMatch(Team::CT);
        Player& p = human(s);
        parkEveryoneElse(s, p.id, -1);
        p.pos = {36.0f, 0.0f, 20.0f};
        p.yaw = 0.0f;
        p.pitch = 0.0f;
        p.primary = WeaponId::Nova;
        p.primaryMag = 8;
        p.activeSlot = WeaponSlot::Primary;
        PlayerInput in = idle(p);
        in.fire = true;
        s.events.clear();
        tickMatch(s, dt, in);
        int qMask = 0;
        int impacts = 0;
        Vec3 eye = playerEyePos(p);
        for (const SimEvent& ev : s.events) {
            if (ev.kind != SimEventKind::BulletImpact) continue;
            ++impacts;
            float dx = ev.dir.x;
            float dy = ev.dir.y;
            int q = (dx >= 0.0f ? 1 : 0) | (dy >= 0.0f ? 2 : 0);
            qMask |= (1 << q);
        }
        CHECK(impacts >= 9);
        CHECK(qMask == 0xF); // pellets spread across all 4 quadrants around the aim line
        (void)eye;
    }
}

static void testSection3VolumetricSmoke() {
    const float dt = 1.0f / 64.0f;

    // 1. Flood-fill conforms to geometry: stops at solid walls (no bleed-through into adjacent room).
    {
        LevelData L;
        L.width = 24.0f;
        L.depth = 24.0f;
        L.spawnsT.push_back({4.0f, 0.0f, 4.0f, 0.0f});
        L.spawnsCT.push_back({20.0f, 0.0f, 20.0f, 0.0f});
        // Solid dividing wall at x = 12.0 spanning the full map
        Brush wall;
        wall.type = BrushType::Box;
        wall.kind = BoxKind::Wall;
        wall.mat = SurfaceMat::Concrete;
        wall.mn = {11.8f, 0.0f, 0.0f};
        wall.mx = {12.2f, 4.5f, 24.0f};
        L.brushes.push_back(wall);
        GameMap map = buildGameMap(L);

        SmokeCloud sc;
        sc.center = {10.5f, 0.8f, 12.0f}; // 1.3m from wall on left side
        sc.radius = 3.8f;
        sc.ttl = 15.0f;
        sc.maxTtl = 18.0f; // age = 3s (fully bloomed)
        buildSmokeVolume(map, sc);
        CHECK(sc.built && sc.voxels.size() >= 20);

        bool leakedThroughWall = false;
        for (const SmokeVoxel& v : sc.voxels) {
            if (v.pos.x >= 11.8f) leakedThroughWall = true;
        }
        CHECK(!leakedThroughWall);

        // Sight line on left side through smoke is blocked; sight line on right side of wall is NOT blocked.
        std::vector<SmokeCloud> list{sc};
        CHECK(sightBlockedBySmoke({10.5f, 1.4f, 6.0f}, {10.5f, 1.4f, 18.0f}, list));
        CHECK(!sightBlockedBySmoke({13.0f, 1.4f, 6.0f}, {13.0f, 1.4f, 18.0f}, list));
    }

    // 2. Bullets carve temporary tunnels and HE blasts temporarily disperse volumetric smoke, then refill over time.
    {
        setActiveMap(makeDustyardMap());
        GameState s = liveMatch(Team::CT);
        Player& p = human(s);
        parkEveryoneElse(s, p.id, -1);

        SmokeCloud sc;
        sc.center = {36.0f, 0.6f, 35.0f};
        sc.radius = 3.8f;
        sc.ttl = 15.0f;
        sc.maxTtl = 18.0f;
        buildSmokeVolume(getGameMap(), sc);
        s.smokes.push_back(std::move(sc));
        CHECK(sightBlockedBySmoke({36.0f, 1.4f, 28.0f}, {36.0f, 1.4f, 42.0f}, s.smokes));

        // Fire a few sniper/rifle rounds through the smoke center -> drops voxel density along ray.
        float avgBefore = 0.0f;
        for (const SmokeVoxel& v : s.smokes[0].voxels) avgBefore += v.density;
        carveSmokeRay(s.smokes, {36.0f, 1.4f, 28.0f}, {36.0f, 1.4f, 42.0f}, 0.95f);
        float avgAfterBullet = 0.0f;
        for (const SmokeVoxel& v : s.smokes[0].voxels) avgAfterBullet += v.density;
        CHECK(avgAfterBullet < avgBefore - 2.0f);

        // HE grenade blast clears a wide sightline straight through the smoke!
        disperseSmokeBlast(s.smokes, {36.0f, 1.2f, 35.0f}, 4.5f);
        CHECK(!sightBlockedBySmoke({36.0f, 1.4f, 28.0f}, {36.0f, 1.4f, 42.0f}, s.smokes));

        // After ~2.5 seconds of simulation ticks, the smoke billows back in and blocks sight again.
        PlayerInput in = idle(p);
        for (int i = 0; i < 160; ++i) tickMatch(s, dt, in);
        CHECK(!s.smokes.empty());
        CHECK(sightBlockedBySmoke({36.0f, 1.4f, 28.0f}, {36.0f, 1.4f, 42.0f}, s.smokes));
    }
}

static void testSection4PracticeBotsAndServer() {
    const float dt = 1.0f / 64.0f;
    setActiveMap(makeDustyardMap());

    // 1. Practice mode: infinite ammo & grenades, grenade trajectory prediction, rethrow, and bot placement.
    {
        GameState s = createVersusMatch(Objective::Points, 2, 777u, Team::CT);
        enableFreeArsenal(s);
        enablePracticeMode(s);
        s.phase = Phase::Live;
        s.phaseTime = 600.0f;
        s.pauseBots = true;
        Player& me = human(s);
        me.pos = {36.0f, 0.0f, 30.0f};
        me.yaw = 0.0f;
        me.pitch = 0.15f;
        me.activeSlot = WeaponSlot::Grenade;
        me.grenades = {WeaponId::SmokeGrenade};
        me.activeGrenadeIdx = 0;

        std::vector<Vec3> arc = predictGrenadeTrajectory(getGameMap(), me, false);
        CHECK(arc.size() >= 10);

        // Throw smoke grenade: replenished automatically and recorded for rethrow!
        PlayerInput in = idle(me);
        in.pitch = 0.15f;
        in.fire = true;
        tickMatch(s, dt, in);
        in.fire = false;
        CHECK(s.grenades.size() == 1);
        CHECK(me.grenades.size() == 1 && me.grenades[0] == WeaponId::SmokeGrenade);
        CHECK(s.practice.hasLastThrow && s.practice.lastThrowType == WeaponId::SmokeGrenade);

        // Let thrown grenade land & pop, verify it matches predicted landing spot closely.
        for (int i = 0; i < 120 && s.smokes.empty(); ++i) tickMatch(s, dt, in);
        CHECK(!s.smokes.empty());
        CHECK(distXZ(s.smokes[0].center, arc.back()) < 1.5f);

        // Rethrow replays the exact recorded grenade even from a new position.
        me.pos = {30.0f, 0.0f, 22.0f};
        CHECK(rethrowLastGrenade(s, me));
        CHECK(s.grenades.size() == 1);
        CHECK(length(s.grenades.back().pos - s.practice.lastThrowPos) < 0.01f);

        // Place practice bot at crosshair aim point.
        me.pos = {36.0f, 0.0f, 30.0f};
        me.yaw = 0.0f;
        me.pitch = -0.08f;
        CHECK(placePracticeBot(s, me));
        bool foundPlaced = false;
        for (const Player& q : s.players) {
            if (!q.human && q.team != me.team && q.alive && distXZ(q.pos, me.pos) < 26.0f && q.pos.z > me.pos.z + 2.0f) {
                foundPlaced = true;
            }
        }
        CHECK(foundPlaced);

        // Infinite reserve ammo during firing in practice mode.
        me.activeSlot = WeaponSlot::Primary;
        me.shootCooldown = 0.0f;
        me.fireLatch = false;
        me.primaryMag = 30;
        me.primaryReserve = 5;
        in.fire = true;
        tickMatch(s, dt, in);
        CHECK(me.primaryReserve == getWeaponSpec(me.primary).reserveMax);
    }

    // 2. Dedicated headless server mode + sub-tick lag compensation + NetStats telemetry over UDP.
    {
        double now = 500.0;
        std::string err;
        NetSession server, c1, c2;
        CHECK(server.hostDedicated(0, true, &err));
        CHECK(server.isDedicated() && server.lobby().players.empty());
        const std::string addr = "127.0.0.1:" + std::to_string(server.port());
        CHECK(c1.join(addr, server.code(), "Alpha", true, &err));
        CHECK(c2.join(addr, server.code(), "Bravo", true, &err));
        for (int i = 0; i < 128 && (c1.status() != NetStatus::Lobby || c2.status() != NetStatus::Lobby); ++i)
            netPump({&server, &c1, &c2}, now, 1);
        CHECK(server.lobby().players.size() == 2);

        server.setMatchOptions(Objective::Points, 2, "test", 1u);
        server.setConditions({2.0f, 30.0f, 12.0f});
        c1.setConditions({2.0f, 30.0f, 12.0f});
        c2.setConditions({2.0f, 30.0f, 12.0f});
        CHECK(server.startMatch(999u));
        CHECK(server.takeMatchStart());
        for (int i = 0; i < 256 && !(c1.status() == NetStatus::Match && c2.status() == NetStatus::Match); ++i)
            netPump({&server, &c1, &c2}, now, 1);
        CHECK(c1.takeMatchStart() && c2.takeMatchStart());

        GameState hs = server.buildMatch();
        GameState s1 = c1.buildMatch();
        GameState s2 = c2.buildMatch();
        hs.phase = Phase::Live;
        hs.phaseTime = VersusConfig::kMatchTime;
        CHECK(hs.localId == -1); // headless dedicated server has no local player slot
        CHECK(s1.localId > 0 && s2.localId > 0 && s1.localId != s2.localId);
        enableFreeArsenal(hs);

        for (int t = 0; t < 160; ++t) {
            now += dt;
            PlayerInput in1, in2;
            if (const Player* p1 = findPlayer(s1, s1.localId)) in1 = idle(*p1);
            if (const Player* p2 = findPlayer(s2, s2.localId)) in2 = idle(*p2);
            in1.forward = 1.0f;
            server.hostTick(hs, PlayerInput{}, dt, now);
            c1.clientTick(s1, in1, dt, now);
            c2.clientTick(s2, in2, dt, now);
        }

        const NetStats srvStats = server.stats();
        const NetStats c1Stats = c1.stats();
        std::printf("    dedicated server: rtt %dms, jitter %.1fms; client1: interp %.1fms, loss %.1f%%\n",
                    srvStats.rttMs, srvStats.jitterMs, c1Stats.interpDelayMs, c1Stats.lossPct);
        CHECK(srvStats.dedicated && srvStats.tickRateHz == 64);
        CHECK(c1Stats.interpDelayMs >= 75.0f && c1Stats.interpDelayMs <= 160.0f);
        CHECK(hs.hitHistory.size() == 48);
        // Verify client 1 moved on the dedicated server.
        const Player* srvP1 = findPlayer(hs, s1.localId);
        const Player* cliP1 = findPlayer(s1, s1.localId);
        CHECK(srvP1 != nullptr && cliP1 != nullptr);
        if (srvP1 && cliP1) CHECK(distXZ(srvP1->pos, cliP1->pos) < 1.2f);
    }
}

static void testSection6MapGraphics() {
    // 1. Upgraded BakeSettings (8-sample sun penumbras + bilateral edge-preserving GI filter):
    //    crisp shadows, zero light leak in sealed rooms, bright outdoor bounce, finite texels, cache round-trip.
    BakeSettings bs;
    CHECK(bs.sunSamples >= 8);
    GameMap dark = bakeTestMap(false);
    LightBake b = bakeLighting(dark, bs);
    CHECK(b.baked && b.atlasW >= 64 && b.atlasH >= 64);
    bool finite = true;
    for (float v : b.texels)
        if (!std::isfinite(v) || v < 0.0f) finite = false;
    CHECK(finite);

    Vec3 openInd{}, roomInd{};
    float openVis = 0.0f, roomVis = 1.0f;
    CHECK(b.sample({2.0f, 0.0f, 12.0f}, {0, 1, 0}, openInd, openVis));
    CHECK(openVis > 0.95f && openInd.y > 0.20f);
    CHECK(b.sample({17.0f, 0.0f, 7.0f}, {0, 1, 0}, roomInd, roomVis));
    CHECK(roomVis < 0.05f && (roomInd.x + roomInd.y + roomInd.z) < 0.05f);

    // 2. Architectural map dressing remains deterministic and clear of spawns.
    GameMap dust = makeDustyardMap();
    LevelDetail det = buildLevelDetail(dust);
    CHECK(!det.addedBoxes.empty());
    CHECK(det.doorways > 0);
}

static void testEditorEscAndCornerResize() {
    LevelEditor ed;
    ed.setLevel(makeEmptyLevel(0), "");
    ed.camPos = {20.0f, 10.0f, 10.0f};
    ed.camYaw = 0.0f;
    ed.camPitch = -0.55f;
    const int W = 1280, H = 720;
    LevelEditor::Keys noKeys{};
    ed.update(0.016f, noKeys, W * 0.5f, H * 0.5f, W, H);

    auto findHandle = [&](EdHandle want, Vec3& outPos) {
        std::vector<std::pair<EdHandle, Vec3>> hs;
        if (!ed.selectionHandles(hs)) return false;
        for (const auto& [h, p] : hs) {
            if (h == want) {
                outPos = p;
                return true;
            }
        }
        return false;
    };

    // 1. Placing a Box then pressing Esc automatically switches to Select tool while keeping the box selected.
    ed.setTool(EdTool::Box);
    const size_t brushesBefore = ed.level().brushes.size();
    ed.mouseDown(W * 0.5f, H * 0.5f, false, false);
    ed.mouseUp(W * 0.5f, H * 0.5f);
    CHECK(ed.level().brushes.size() == brushesBefore + 1);
    CHECK(ed.selection().kind == EdSelKind::Brush);
    CHECK(ed.tool() == EdTool::Box);

    CHECK(ed.keyPress(VK_ESCAPE, false, false));
    CHECK(ed.tool() == EdTool::Select);
    CHECK(ed.selection().kind == EdSelKind::Brush); // kept selected for immediate resize/move/raise

    // Verify all 11 gizmo handles (8 corners + Red X / Green Y / Blue Z axis arrows) exist for the selected brush.
    std::vector<std::pair<EdHandle, Vec3>> handles;
    CHECK(ed.selectionHandles(handles));
    CHECK(handles.size() == 11);

    // 2. Dragging bottom corner (Corner101 = maxX, minY, maxZ) enlarges brush XZ while anchoring minX/minZ.
    const int bIdx = ed.selection().index;
    const Brush bOrig = ed.level().brushes[bIdx];
    Vec3 hPos{};
    CHECK(findHandle(EdHandle::Corner101, hPos));
    float sx0 = 0.0f, sy0 = 0.0f, sx1 = 0.0f, sy1 = 0.0f;
    CHECK(ed.worldToView(hPos, sx0, sy0));
    CHECK(ed.worldToView(hPos + Vec3{2.0f, 0.0f, 2.0f}, sx1, sy1));
    ed.mouseDown(sx0, sy0, false, false);
    CHECK(ed.activeHandle() == EdHandle::Corner101);
    ed.mouseMove(sx1, sy1);
    ed.mouseUp(sx1, sy1);
    const Brush bAfterXZ = ed.level().brushes[bIdx];
    CHECK(bAfterXZ.mx.x > bOrig.mx.x + 1.0f);
    CHECK(bAfterXZ.mx.z > bOrig.mx.z + 1.0f);
    CHECK(std::fabs(bAfterXZ.mn.x - bOrig.mn.x) < 1e-4f);
    CHECK(std::fabs(bAfterXZ.mn.z - bOrig.mn.z) < 1e-4f);

    // 3. Dragging top corner (Corner111 = maxX, maxY, maxZ) raises top height AND enlarges.
    CHECK(findHandle(EdHandle::Corner111, hPos));
    CHECK(ed.worldToView(hPos, sx0, sy0));
    CHECK(ed.worldToView(hPos + Vec3{1.5f, 2.0f, 0.0f}, sx1, sy1));
    ed.mouseDown(sx0, sy0, false, false);
    CHECK(ed.activeHandle() == EdHandle::Corner111);
    ed.mouseMove(sx1, sy1);
    ed.mouseUp(sx1, sy1);
    const Brush bAfterTop = ed.level().brushes[bIdx];
    CHECK(bAfterTop.mx.y > bAfterXZ.mx.y + 1.0f);
    CHECK(bAfterTop.mx.x > bAfterXZ.mx.x + 0.5f);

    // 4. Dragging ElevateY handle raises and lowers the whole brush while preserving height.
    const float hBeforeElev = bAfterTop.mx.y - bAfterTop.mn.y;
    CHECK(findHandle(EdHandle::ElevateY, hPos));
    CHECK(ed.worldToView(hPos, sx0, sy0));
    CHECK(ed.worldToView(hPos + Vec3{0.0f, 2.0f, 0.0f}, sx1, sy1));
    ed.mouseDown(sx0, sy0, false, false);
    CHECK(ed.activeHandle() == EdHandle::ElevateY);
    ed.mouseMove(sx1, sy1);
    ed.mouseUp(sx1, sy1);
    const Brush bRaised = ed.level().brushes[bIdx];
    CHECK(bRaised.mn.y > bAfterTop.mn.y + 1.0f);
    CHECK(std::fabs((bRaised.mx.y - bRaised.mn.y) - hBeforeElev) < 1e-3f);

    // Lower it back down via ElevateY handle.
    CHECK(findHandle(EdHandle::ElevateY, hPos));
    CHECK(ed.worldToView(hPos, sx0, sy0));
    CHECK(ed.worldToView(hPos + Vec3{0.0f, -1.5f, 0.0f}, sx1, sy1));
    ed.mouseDown(sx0, sy0, false, false);
    ed.mouseMove(sx1, sy1);
    ed.mouseUp(sx1, sy1);
    CHECK(ed.level().brushes[bIdx].mn.y < bRaised.mn.y - 0.5f);

    // Undo restores the raised elevation cleanly.
    ed.undo();
    CHECK(std::fabs(ed.level().brushes[bIdx].mn.y - bRaised.mn.y) < 1e-3f);

    // Second Esc while already in Select tool clears selection.
    CHECK(ed.keyPress(VK_ESCAPE, false, false));
    CHECK(ed.tool() == EdTool::Select);
    CHECK(!ed.selection().valid());

    // 5. Placing a Prop then pressing Esc switches to Select, and corner/elevate handles resize/raise/lower it.
    ed.setTool(EdTool::Prop);
    int smallModel = -1;
    for (size_t i = 0; i < propModels().size(); ++i) {
        const PropModelDef& d = propModels()[i];
        if (!d.pole && (d.hi.x - d.lo.x) >= 0.6f && (d.hi.x - d.lo.x) <= 5.0f && (d.hi.y - d.lo.y) >= 0.6f && (d.hi.y - d.lo.y) <= 4.0f) {
            smallModel = static_cast<int>(i);
            break;
        }
    }
    if (smallModel >= 0) {
        ed.setPropType(PropType::Model);
        ed.setPropModel(smallModel);
    } else {
        ed.setPropType(PropType::PalletStack);
    }
    const size_t propsBefore = ed.level().props.size();
    ed.mouseDown(W * 0.55f, H * 0.55f, false, false);
    ed.mouseUp(W * 0.55f, H * 0.55f);
    CHECK(ed.level().props.size() == propsBefore + 1);
    CHECK(ed.selection().kind == EdSelKind::Prop);
    const int pIdx = ed.selection().index;

    // Pressing Esc unselects the active asset/prop WITHOUT closing the Asset Library / Props tool!
    CHECK(ed.keyPress(VK_ESCAPE, false, false));
    CHECK(ed.tool() == EdTool::Prop);
    CHECK(!ed.selection().valid());
    CHECK(!ed.propArmed());
    if (smallModel >= 0) {
        CHECK(ed.propType() == PropType::Model);
        CHECK(ed.propTemplate().variant == -1);
    }

    // Re-select the placed prop with Select tool to verify corner/elevate handles still work cleanly.
    ed.setTool(EdTool::Select);
    const MapBox pBox = propCollider(ed.level().props[pIdx]);
    const Vec3 pMid{(pBox.minX + pBox.maxX) * 0.5f, (pBox.minY + pBox.maxY) * 0.5f, (pBox.minZ + pBox.maxZ) * 0.5f};
    float psx = 0.0f, psy = 0.0f;
    CHECK(ed.worldToView(pMid, psx, psy));
    ed.mouseDown(psx, psy, false, false);
    ed.mouseUp(psx, psy);
    CHECK(ed.selection().kind == EdSelKind::Prop && ed.selection().index == pIdx);
    const MapProp pOrig = ed.level().props[pIdx];
    const MapBox cOrig = propCollider(pOrig);
    CHECK(findHandle(EdHandle::Corner111, hPos));
    CHECK(ed.worldToView(hPos, sx0, sy0));
    CHECK(ed.worldToView(hPos + Vec3{1.5f, 1.5f, 1.5f}, sx1, sy1));
    ed.mouseDown(sx0, sy0, false, false);
    CHECK(ed.activeHandle() == EdHandle::Corner111);
    ed.mouseMove(sx1, sy1);
    ed.mouseUp(sx1, sy1);
    const MapProp pScaled = ed.level().props[pIdx];
    const MapBox cScaled = propCollider(pScaled);
    CHECK(pScaled.scaleX > pOrig.scaleX + 0.05f);
    CHECK(pScaled.scaleY > pOrig.scaleY + 0.05f);
    CHECK((cScaled.maxX - cScaled.minX) > (cOrig.maxX - cOrig.minX) + 0.05f);
    CHECK((cScaled.maxY - cScaled.minY) > (cOrig.maxY - cOrig.minY) + 0.05f);

    // Raise prop via ElevateY handle, then lower it back down.
    CHECK(findHandle(EdHandle::ElevateY, hPos));
    CHECK(ed.worldToView(hPos, sx0, sy0));
    CHECK(ed.worldToView(hPos + Vec3{0.0f, 1.5f, 0.0f}, sx1, sy1));
    ed.mouseDown(sx0, sy0, false, false);
    CHECK(ed.activeHandle() == EdHandle::ElevateY);
    ed.mouseMove(sx1, sy1);
    ed.mouseUp(sx1, sy1);
    const float pRaisedY = ed.level().props[pIdx].y;
    CHECK(pRaisedY > pScaled.y + 0.5f);

    CHECK(findHandle(EdHandle::ElevateY, hPos));
    CHECK(ed.worldToView(hPos, sx0, sy0));
    CHECK(ed.worldToView(hPos + Vec3{0.0f, -1.0f, 0.0f}, sx1, sy1));
    ed.mouseDown(sx0, sy0, false, false);
    ed.mouseMove(sx1, sy1);
    ed.mouseUp(sx1, sy1);
    CHECK(ed.level().props[pIdx].y < pRaisedY - 0.25f);

    // Pressing Esc while a placed 3D model prop is selected unselects it and keeps the Asset Library open.
    if (smallModel >= 0) {
        CHECK(ed.keyPress(VK_ESCAPE, false, false));
        CHECK(!ed.selection().valid());
        CHECK(ed.tool() == EdTool::Prop && ed.propType() == PropType::Model && ed.propTemplate().variant == -1);
    }

    // Also verify Drum uniform radial scaling + procedural mesh generation on scaled props.
    ed.setTool(EdTool::Prop);
    ed.setPropType(PropType::Drum);
    ed.mouseDown(W * 0.42f, H * 0.55f, false, false);
    ed.mouseUp(W * 0.42f, H * 0.55f);
    CHECK(ed.selection().kind == EdSelKind::Prop);
    const int drumIdx = ed.selection().index;
    ed.adjust(EdProp::PropScale, 2);
    CHECK(ed.level().props[drumIdx].scaleX > 1.2f && std::fabs(ed.level().props[drumIdx].scaleX - ed.level().props[drumIdx].scaleZ) < 1e-4f);
    GameMap gm = buildGameMap(ed.level());
    PropMeshes pm = buildPropMeshes(gm, true);
    CHECK(pm.vertexCount() > 0 && pm.triangleCount() > 0);

    // 6. Scaled props round-trip losslessly through saveLevelFile / loadLevelFile, and deleteLevelFile cleans up .lvl + cache.
    const std::string tmpPath = levelsDirectory() + "_test_scaled_props.lvl";
    std::string err;
    CHECK(saveLevelFile(tmpPath, ed.level(), &err));
    LevelData reloaded;
    CHECK(loadLevelFile(tmpPath, reloaded, &err));
    CHECK(reloaded.props.size() == ed.level().props.size());
    for (int idx : {pIdx, drumIdx}) {
        const MapProp& rp = reloaded.props[idx];
        const MapProp& ep = ed.level().props[idx];
        CHECK(std::fabs(rp.scaleX - ep.scaleX) < 1e-2f);
        CHECK(std::fabs(rp.scaleY - ep.scaleY) < 1e-2f);
        CHECK(std::fabs(rp.scaleZ - ep.scaleZ) < 1e-2f);
        CHECK(std::fabs(rp.y - ep.y) < 1e-2f);
    }
    const std::string cacheDir = levelsDirectory() + "cache\\";
    CreateDirectoryA(cacheDir.c_str(), nullptr);
    const std::string tmpBrain = cacheDir + "_test_scaled_props.botbrain";
    {
        std::ofstream bf(tmpBrain);
        bf << "stats 1 1\n";
    }
    CHECK(!deleteLevelFile(LevelEntry{"vp_builtin", ""}, &err));
    CHECK(deleteLevelFile(LevelEntry{"_test_scaled_props", tmpPath}, &err));
    CHECK(GetFileAttributesA(tmpPath.c_str()) == INVALID_FILE_ATTRIBUTES);
    CHECK(GetFileAttributesA(tmpBrain.c_str()) == INVALID_FILE_ATTRIBUTES);
}

static void testMapBotLearning() {
    // 1. Topology learning on Dustyard discovers hold spots, chokes, and flank waypoints.
    setActiveMap(makeDustyardMap());
    const GameMap& dy = getGameMap();
    CHECK(!dy.intel.holdSite[0].empty());
    CHECK(!dy.intel.holdSite[1].empty());
    CHECK(!dy.intel.chokes.empty());
    CHECK(!dy.intel.flankWaypoints.empty());

    // 2. Danger & stuck heatmaps persist via .botbrain round-trip and influence A* pathfinding.
    const Vec3 midPt = dy.intel.chokes[0].pos;
    GameMap testMap = dy;
    testMap.name = "_test_botbrain_tmp";
    // Baseline path across mid
    Vec3 startPos = {dy.spawnsT[0].x, dy.spawnsT[0].y, dy.spawnsT[0].z};
    Vec3 endPos = {dy.sites[0].x, dy.sites[0].y, dy.sites[0].z};
    auto basePath = findNavPath(testMap, startPos, endPos, Team::T, 0.0f);
    CHECK(basePath.size() >= 2);

    // Penalize a cell on the baseline path and verify danger/stuck learning saves & reloads cleanly.
    const Vec3 midWp = basePath[basePath.size() / 2];
    setActiveMap(testMap);
    recordMapDanger(Team::T, midWp, 6.0f);
    recordMapStuck(midWp, 6.0f);
    recordMapEngagement(midWp);
    CHECK(getGameMap().intel.samplesLearned >= 2);
    CHECK(!getGameMap().intel.hotspots.empty());

    const std::string tmpPath = mapIntelPath("_test_botbrain_tmp");
    CHECK(saveMapIntel(getGameMap(), tmpPath));
    GameMap reloaded = dy;
    reloaded.name = "_test_botbrain_tmp";
    std::fill(reloaded.intel.dangerT.begin(), reloaded.intel.dangerT.end(), 0.0f);
    std::fill(reloaded.intel.stuck.begin(), reloaded.intel.stuck.end(), 0.0f);
    reloaded.intel.hotspots.clear();
    CHECK(loadMapIntel(reloaded, tmpPath));
    CHECK(reloaded.intel.samplesLearned >= 2);
    CHECK(!reloaded.intel.hotspots.empty());
    int ci = std::clamp(static_cast<int>(midWp.x / reloaded.intel.cell), 0, reloaded.intel.cols - 1);
    int cj = std::clamp(static_cast<int>(midWp.z / reloaded.intel.cell), 0, reloaded.intel.rows - 1);
    CHECK(reloaded.intel.dangerT[cj * reloaded.intel.cols + ci] > 1.0f);
    CHECK(reloaded.intel.stuck[cj * reloaded.intel.cols + ci] > 1.0f);
    std::remove(tmpPath.c_str());

    // 3. Imported VPK map (vp_dust2.lvl) automatically learns topology and supports live bot combat!
    LevelData d2;
    if (loadLevelFile(levelPathForName("vp_dust2"), d2)) {
        setActiveMap(buildGameMap(d2));
        const GameMap& m2 = getGameMap();
        CHECK(!m2.intel.holdSite[0].empty());
        CHECK(!m2.intel.holdSite[1].empty());
        CHECK(!m2.intel.chokes.empty());
        CHECK(!m2.intel.flankWaypoints.empty());
        std::printf("    vp_dust2 topology: holdA=%zu holdB=%zu chokes=%zu flanks=%zu\n",
                    m2.intel.holdSite[0].size(), m2.intel.holdSite[1].size(),
                    m2.intel.chokes.size(), m2.intel.flankWaypoints.size());
    }
    // 4. Custom desert map vp_kasbah + Blender Desert Kit assets in Map Builder catalog
    {
        int desertCount = 0;
        for (const PropModelDef& def : propModels())
            if (def.category == "Desert") ++desertCount;
        CHECK(desertCount >= 14);
        LevelData kasbah;
        CHECK(loadLevelFile(levelPathForName("vp_kasbah"), kasbah));
        auto issues = validateLevel(kasbah);
        if (!issues.empty()) std::printf("    vp_kasbah validation issue: %s\n", issues[0].c_str());
        CHECK(issues.empty());
        // Verify every listed map uses the vp_ game naming convention
        for (const LevelEntry& e : listLevels()) {
            CHECK(e.name.rfind("vp_", 0) == 0);
        }
        setActiveMap(buildGameMap(kasbah));
        const GameMap& mk = getGameMap();
        CHECK(!mk.intel.holdSite[0].empty());
        CHECK(!mk.intel.holdSite[1].empty());
        CHECK(!mk.intel.chokes.empty());
        CHECK(!mk.intel.flankWaypoints.empty());
        std::printf("    vp_kasbah: %d Desert catalog assets, %zu props, holdA=%zu holdB=%zu chokes=%zu flanks=%zu\n",
                    desertCount, mk.props.size(), mk.intel.holdSite[0].size(), mk.intel.holdSite[1].size(),
                    mk.intel.chokes.size(), mk.intel.flankWaypoints.size());
    }
    setActiveMap(makeDustyardMap());
}

static void testAutoCornerSlice() {
    // Build a test arena with:
    //  - Left building corner: wall at x in [6.0, 10.0], z in [6.0, 12.0] (corner at x=10, z=12)
    //  - Right building corner: wall at x in [20.0, 24.0], z in [6.0, 12.0] (corner at x=20, z=12)
    //  - Long flat wall on left: x in [0.0, 2.0], z in [20.0, 36.0] (no corner nearby)
    //  - Narrow corridor: walls at x in [29.0, 30.0] and x in [31.2, 32.2], z in [20.0, 30.0] (1.2 m wide)
    GameMap m;
    m.width = 40.0f;
    m.depth = 40.0f;
    m.spawnsT = {{15.0f, 0.0f, 4.0f, 0.0f}};
    m.spawnsCT = {{15.0f, 0.0f, 34.0f, kPi}};
    m.sites[0] = {'A', 15.0f, 0.0f, 20.0f, 3.0f};
    m.sites[1] = {'B', 25.0f, 0.0f, 20.0f, 3.0f};
    m.boxes.push_back({6.0f, 10.0f, 0.0f, 3.2f, 6.0f, 12.0f, BoxKind::Wall, SurfaceMat::Concrete});
    m.boxes.push_back({20.0f, 24.0f, 0.0f, 3.2f, 6.0f, 12.0f, BoxKind::Wall, SurfaceMat::Concrete});
    m.boxes.push_back({0.0f, 2.0f, 0.0f, 3.2f, 20.0f, 36.0f, BoxKind::Wall, SurfaceMat::Concrete});
    m.boxes.push_back({29.0f, 30.0f, 0.0f, 3.2f, 20.0f, 30.0f, BoxKind::Wall, SurfaceMat::Concrete});
    m.boxes.push_back({31.2f, 32.2f, 0.0f, 3.2f, 20.0f, 30.0f, BoxKind::Wall, SurfaceMat::Concrete});
    setActiveMap(m);

    GameState st = createMatch(Team::T, 7, 7777);
    st.phase = Phase::Live;
    st.pauseBots = true;
    Player* me = humanPlayer(st);
    CHECK(me != nullptr);
    if (!me) {
        setActiveMap(makeDustyardMap());
        return;
    }
    me->primary = WeaponId::M4A4;
    me->primaryMag = 30;
    me->activeSlot = WeaponSlot::Primary;

    auto resetAt = [&](float x, float z, float yaw) {
        me->pos = me->prevPos = {x, 0.0f, z};
        me->vel = {};
        me->speed = 0.0f;
        me->yaw = yaw;
        me->pitch = 0.0f;
        me->lean = me->prevLean = 0.0f;
        me->cornerSlice = me->prevCornerSlice = 0.0f;
        me->activeSlot = WeaponSlot::Primary;
        me->reloadLeft = 0.0f;
    };

    // 1. Moving around LEFT corner (wall ends at z=12 on left): auto-leans & slices RIGHT (+).
    resetAt(10.60f, 11.45f, 0.0f);
    PlayerInput in;
    in.yaw = 0.0f;
    in.forward = 0.4f;
    in.cornerSlice = true;
    for (int i = 0; i < 24; ++i) {
        me->pos.z = 11.45f; // keep right at the corner edge while walking
        tickMatch(st, 1.0f / 64.0f, in);
    }
    CHECK(me->cornerSlice > 0.55f);
    CHECK(me->lean > 0.30f);

    // 2. Moving around RIGHT corner (wall ends at z=12 on right): auto-leans & slices LEFT (-).
    resetAt(19.40f, 11.45f, 0.0f);
    for (int i = 0; i < 24; ++i) {
        me->pos.z = 11.45f;
        tickMatch(st, 1.0f / 64.0f, in);
    }
    CHECK(me->cornerSlice < -0.55f);
    CHECK(me->lean < -0.30f);

    // 3. Walking parallel along a long flat wall with NO corner: gun stays upright.
    resetAt(2.58f, 24.0f, 0.0f);
    for (int i = 0; i < 24; ++i) {
        me->pos.z = 24.0f;
        tickMatch(st, 1.0f / 64.0f, in);
    }
    CHECK(std::fabs(me->cornerSlice) < 0.05f);
    CHECK(std::fabs(me->lean) < 0.05f);

    // 4. Moving through a narrow symmetric corridor (walls on both sides): gun stays upright.
    resetAt(30.60f, 24.0f, 0.0f);
    for (int i = 0; i < 24; ++i) {
        me->pos.z = 24.0f;
        tickMatch(st, 1.0f / 64.0f, in);
    }
    CHECK(std::fabs(me->cornerSlice) < 0.05f);

    // 5. Knife equipped at corner does NOT corner-slice (firearms only).
    resetAt(10.60f, 11.45f, 0.0f);
    me->activeSlot = WeaponSlot::Knife;
    for (int i = 0; i < 24; ++i) {
        me->pos.z = 11.45f;
        tickMatch(st, 1.0f / 64.0f, in);
    }
    CHECK(std::fabs(me->cornerSlice) < 0.05f);

    // 6. Disabling Corner Slice in settings turns off auto-lean cleanly.
    resetAt(10.60f, 11.45f, 0.0f);
    in.cornerSlice = false;
    for (int i = 0; i < 24; ++i) {
        me->pos.z = 11.45f;
        tickMatch(st, 1.0f / 64.0f, in);
    }
    CHECK(std::fabs(me->cornerSlice) < 0.05f);
    CHECK(std::fabs(me->lean) < 0.05f);

    setActiveMap(makeDustyardMap());
}

static void testMovementSpecUpgrades() {
    // Open flat test arena so sprint, Tactical Sprint, and Tactical Slide have plenty of runway.
    GameMap m;
    m.width = 48.0f;
    m.depth = 48.0f;
    m.spawnsT = {{6.0f, 0.0f, 24.0f, kPi * 0.5f}};
    m.spawnsCT = {{42.0f, 0.0f, 24.0f, -kPi * 0.5f}};
    m.sites[0] = {'A', 12.0f, 0.0f, 12.0f, 3.0f};
    m.sites[1] = {'B', 36.0f, 0.0f, 36.0f, 3.0f};
    setActiveMap(m);

    GameState st = liveMatch(Team::T);
    st.pauseBots = true;
    Player& p = human(st);
    p.pos = p.prevPos = {6.0f, 0.0f, 24.0f};
    p.yaw = kPi * 0.5f; // +X direction
    p.pitch = 0.0f;
    p.vel = {};
    p.activeSlot = WeaponSlot::Primary;
    p.primary = WeaponId::M4A4;
    p.primaryMag = 30;

    const float dt = 1.0f / 64.0f;
    auto stepFor = [&](const PlayerInput& in, float sec) {
        int n = std::max(1, static_cast<int>(std::round(sec / dt)));
        for (int i = 0; i < n; ++i) tickMatch(st, dt, in);
    };

    PlayerInput in = idle(p);
    stepFor(in, 0.05f);
    CHECK(p.moveState == CombatMovementState::Idle);

    // 1. Walking state
    in.forward = 1.0f;
    stepFor(in, 0.35f);
    CHECK(p.moveState == CombatMovementState::Walking);
    CHECK(!p.sprinting && !p.tacSprint);

    // 2. Normal Sprint state
    in.sprint = true;
    stepFor(in, 0.50f);
    const float normSprintSpd = std::hypot(p.vel.x, p.vel.z);
    CHECK(p.sprinting && !p.tacSprint);
    CHECK(p.moveState == CombatMovementState::Sprinting);

    // 3. Double-tap Shift engages Tactical Sprint with +12% burst speed, stamina drain & longer sprint-out recovery
    in.sprint = false;
    stepFor(in, dt * 2.0f);
    in.sprint = true; // second tap within 0.32 s window!
    stepFor(in, 0.45f);
    const float tacSprintSpd = std::hypot(p.vel.x, p.vel.z);
    CHECK(p.sprinting && p.tacSprint);
    CHECK(p.moveState == CombatMovementState::TacticalSprint);
    CHECK(tacSprintSpd > normSprintSpd * 1.08f);
    CHECK(p.tacStamina < 0.92f);

    // Stopping Tactical Sprint imposes longer sprint-out recovery (> kSprintOutTime)
    in.sprint = false;
    stepFor(in, dt);
    CHECK(!p.tacSprint && p.sprintRecover > kSprintOutTime + 0.03f);
    // Stamina regenerates cleanly while walking/standing
    const float stamBefore = p.tacStamina;
    in.forward = 0.0f;
    stepFor(in, 0.5f);
    CHECK(p.tacStamina > stamBefore + 0.08f);

    // 4. Tactical Slide: crouch while sprinting -> high-speed low-friction slide -> smooth crouch transition
    p.pos = p.prevPos = {6.0f, 0.0f, 24.0f};
    p.vel = {};
    in = idle(p);
    in.forward = 1.0f;
    in.sprint = true;
    stepFor(in, 0.55f);
    const float preSlideSpd = std::hypot(p.vel.x, p.vel.z);
    CHECK(preSlideSpd > 6.5f);

    in.crouch = true;
    stepFor(in, dt * 3.0f);
    const float slidePeakSpd = std::hypot(p.vel.x, p.vel.z);
    CHECK(p.sliding && p.moveState == CombatMovementState::Sliding);
    CHECK(slidePeakSpd >= preSlideSpd * 0.95f); // burst + low friction keeps speed high
    CHECK(p.duck > 0.7f);

    // Let slide bleed down naturally -> transitions cleanly into Crouching with cooldown
    stepFor(in, 0.85f);
    CHECK(!p.sliding && p.crouch && p.moveState == CombatMovementState::Crouching);
    CHECK(p.slideCooldown > 0.0f);

    // 5. Jump cancels a slide immediately into Airborne
    p.pos = p.prevPos = {6.0f, 0.0f, 24.0f};
    p.vel = {};
    p.slideCooldown = 0.0f;
    in = idle(p);
    stepFor(in, 0.30f); // uncrouch fully
    in.forward = 1.0f;
    in.sprint = true;
    stepFor(in, 0.55f);
    in.crouch = true;
    stepFor(in, dt * 3.0f);
    CHECK(p.sliding);
    in.jump = true;
    stepFor(in, dt * 2.0f);
    CHECK(!p.sliding && !p.grounded && p.moveState == CombatMovementState::Airborne);

    setActiveMap(makeDustyardMap());
}

static void testMapPresetsAndDestructibles() {
    // 1. Per-map Lighting Mood & Weather presets save/load cleanly and round-trip through GameMap & LevelEditor.
    {
        LevelData L = makeStarterLevel();
        CHECK(L.defaultMood == -1 && L.defaultWeather == -1);
        L.defaultMood = 3;    // Night Ops
        L.defaultWeather = 1; // Rain & Puddles
        const std::string tmpPath = levelsDirectory() + "_test_presets_tmp.lvl";
        std::string err;
        CHECK(saveLevelFile(tmpPath, L, &err));
        LevelData loaded;
        CHECK(loadLevelFile(tmpPath, loaded, &err));
        CHECK(loaded.defaultMood == 3 && loaded.defaultWeather == 1);
        GameMap gm = buildGameMap(loaded);
        CHECK(gm.defaultMood == 3 && gm.defaultWeather == 1);
        LevelData back = levelFromGameMap(gm);
        CHECK(back.defaultMood == 3 && back.defaultWeather == 1);

        // Unset (-1 Auto) stays backward-compatible when saved & reloaded.
        L.defaultMood = -1;
        L.defaultWeather = -1;
        CHECK(saveLevelFile(tmpPath, L, &err));
        LevelData loadedAuto;
        CHECK(loadLevelFile(tmpPath, loadedAuto, &err));
        CHECK(loadedAuto.defaultMood == -1 && loadedAuto.defaultWeather == -1);
        DeleteFileA(tmpPath.c_str());

        // Editor cycle + undo/redo.
        LevelEditor ed;
        ed.setLevel(L, "");
        CHECK(ed.level().defaultMood == -1 && ed.level().defaultWeather == -1);
        ed.cycleMood(1);
        CHECK(ed.level().defaultMood == 0); // Daylight
        ed.cycleMood(-1);
        CHECK(ed.level().defaultMood == -1); // Auto
        ed.cycleMood(-1);
        CHECK(ed.level().defaultMood == 3); // Night Ops
        ed.cycleWeather(1);
        ed.cycleWeather(1);
        CHECK(ed.level().defaultWeather == 1); // Rain & Puddles
        ed.undo();
        CHECK(ed.level().defaultWeather == 0);
        ed.redo();
        CHECK(ed.level().defaultWeather == 1);

        // Map Builder UX: colliders OFF by default, filter, drop-to-floor, selectObject/deleteObject + undo.
        CHECK(!ed.showColliders && ed.showMarkers);
        LevelData ml = makeStarterLevel();
        ml.model = "maps\\test_model.gltf";
        Brush mb;
        mb.type = BrushType::Box;
        mb.kind = BoxKind::Wall;
        mb.mat = SurfaceMat::Concrete;
        mb.mn = {4.0f, 0.0f, 4.0f};
        mb.mx = {6.0f, 3.0f, 6.0f};
        mb.inModel = true;
        ml.brushes.push_back(mb);
        MapProp pr;
        pr.type = PropType::Drum;
        pr.x = 12.0f;
        pr.y = 4.5f;
        pr.z = 12.0f;
        ml.props.push_back(pr);
        ed.setLevel(ml, "");
        ed.selectObject({EdSelKind::Prop, 0}, false);
        CHECK(ed.selection().kind == EdSelKind::Prop && ed.selection().index == 0);
        CHECK(!ed.describeSel(ed.selection()).empty());
        ed.dropSelectionToFloor();
        CHECK(std::fabs(ed.level().props[0].y) < 0.05f);
        ed.setSelFilter(EdSelFilter::Brushes);
        CHECK(!ed.selection().valid()); // prop deselected when switching pick filter strictly to Brushes
        ed.setSelFilter(EdSelFilter::All);
        ed.deleteObject({EdSelKind::Prop, 0});
        CHECK(ed.level().props.empty());
        ed.undo();
        CHECK(ed.level().props.size() == 1);
    }

    // 2. Destructible crates & breakable lights tag BakeFace::boxIndex cleanly so visual meshes hide when broken.
    {
        LevelData L = makeStarterLevel();
        Brush cr;
        cr.type = BrushType::Box;
        cr.kind = BoxKind::Crate;
        cr.mat = SurfaceMat::WoodCrate;
        cr.mn = {10.0f, 0.0f, 10.0f};
        cr.mx = {11.2f, 1.2f, 11.2f};
        L.brushes.push_back(cr);
        Brush lp;
        lp.type = BrushType::Box;
        lp.kind = BoxKind::Wall;
        lp.mat = SurfaceMat::DevLight;
        lp.mn = {12.0f, 3.0f, 10.0f};
        lp.mx = {13.0f, 3.15f, 11.0f};
        L.brushes.push_back(lp);
        GameMap gm = buildGameMap(L);
        int crateIdx = -1, lightIdx = -1;
        for (size_t i = 0; i < gm.boxes.size(); ++i) {
            if (isDestructibleCrateBox(gm.boxes[i]) && std::fabs(gm.boxes[i].minX - 10.0f) < 0.05f) crateIdx = static_cast<int>(i);
            if (gm.boxes[i].mat == SurfaceMat::DevLight && std::fabs(gm.boxes[i].minX - 12.0f) < 0.05f) lightIdx = static_cast<int>(i);
        }
        CHECK(crateIdx >= 0 && lightIdx >= 0);
        std::vector<BakeFace> faces = buildBakeFaces(gm);
        int crateFaces = 0, lightFaces = 0;
        for (const BakeFace& f : faces) {
            if (f.boxIndex == crateIdx) ++crateFaces;
            if (f.boxIndex == lightIdx) ++lightFaces;
        }
        CHECK(crateFaces >= 5 && lightFaces >= 5);
    }

    // 3. Spatial weather audio synthesis: rain bed, indoor muffle attenuation, sandstorm wind, thunder, and puddle splashes.
    {
        auto renderRms = [](AudioVoice v, int frames) {
            AudioMixer mx;
            VoiceDesc vd;
            vd.synth = v;
            vd.gain = 1.0f;
            vd.spatial = false;
            mx.play(vd);
            std::vector<float> buf(static_cast<size_t>(frames) * 2, 0.0f);
            mx.render(buf.data(), frames);
            double e = 0.0;
            bool ok = true;
            for (float s : buf) {
                if (!std::isfinite(s)) ok = false;
                e += static_cast<double>(s) * s;
            }
            return std::make_pair(ok, std::sqrt(e / std::max(1, frames * 2)));
        };
        auto [okOut, rmsOut] = renderRms(weatherVoice(0, 1.5f, 0.0f, 101u, 0.35f), 22050);
        auto [okIn, rmsIn] = renderRms(weatherVoice(0, 1.5f, 1.0f, 101u, 0.35f), 22050);
        auto [okWind, rmsWind] = renderRms(weatherVoice(1, 1.5f, 0.0f, 202u, 0.35f), 22050);
        auto [okTh, rmsTh] = renderRms(weatherVoice(2, 2.0f, 0.0f, 303u, 0.45f), 22050);
        auto [okSpl, rmsSpl] = renderRms(weatherVoice(3, 0.2f, 0.0f, 404u, 0.35f), 8820);
        CHECK(okOut && okIn && okWind && okTh && okSpl);
        CHECK(rmsOut > 0.005 && rmsIn > 0.001 && rmsIn < rmsOut); // indoor roof muffle measurably quieter/duller
        CHECK(rmsWind > 0.005 && rmsTh > 0.01 && rmsSpl > 0.005);
    }
    setActiveMap(makeDustyardMap());
}

static void testWeatherAiAndFlashlights() {
    GameMap gm;
    gm.width = 90.0f;
    gm.depth = 90.0f;
    gm.boxes.push_back({-1.0f, 91.0f, -1.0f, 0.0f, -1.0f, 91.0f, BoxKind::Platform, SurfaceMat::Concrete});
    // Place a clear glass window at z=20 and a destructible wood crate at z=20 (offset x=18) for sight-through checks.
    gm.boxes.push_back({8.0f, 12.0f, 0.0f, 3.0f, 19.9f, 20.1f, BoxKind::Wall, SurfaceMat::Glass});
    gm.boxes.push_back({24.0f, 26.0f, 0.0f, 1.68f, 19.2f, 20.8f, BoxKind::Crate, SurfaceMat::WoodCrate});
    gm.boxes.push_back({38.0f, 42.0f, 0.0f, 3.0f, 19.5f, 20.5f, BoxKind::Wall, SurfaceMat::Concrete});
    gm.spawnsT = {{10.0f, 0.0f, 10.0f, 0.0f}};
    gm.spawnsCT = {{10.0f, 0.0f, 52.0f, kPi}};
    gm.sites[0] = {'A', 10.0f, 0.0f, 10.0f, 2.0f};
    gm.sites[1] = {'B', 10.0f, 0.0f, 52.0f, 2.0f};
    gm.nav = buildNavGrid(gm);
    setActiveMap(gm);

    GameState st = createMatch(Team::T, 7, 777);
    st.phase = Phase::Live;
    st.players.resize(2);
    Player& bot = st.players[1];
    Player& target = st.players[0];
    bot.human = false;
    bot.team = Team::CT;
    bot.alive = true;
    target.human = true;
    target.team = Team::T;
    target.alive = true;
    target.flashlightOn = false;
    target.muzzleAlertTimer = 0.0f;
    bot.flashlightOn = false;

    // 1. Base visual range drops realistically in Night Ops, Sandstorm, Mist, and Rain.
    st.lightingMood = 0; st.weatherMode = 0;
    CHECK(botVisualRange(st, bot, target, 0.60f) > 59.0f);
    st.lightingMood = 3; st.weatherMode = 0;
    CHECK(botVisualRange(st, bot, target, 0.60f) < 35.0f);
    st.lightingMood = 0; st.weatherMode = 2; // Sandstorm
    CHECK(botVisualRange(st, bot, target, 0.60f) < 37.0f);
    st.lightingMood = 0; st.weatherMode = 3; // Mist
    CHECK(botVisualRange(st, bot, target, 0.60f) < 41.0f);
    st.lightingMood = 0; st.weatherMode = 1; // Rain
    CHECK(botVisualRange(st, bot, target, 0.60f) < 49.0f);

    // 2. Active flashlight or recent unsuppressed gunfire restores full spotting distance in Night Ops.
    st.lightingMood = 3; st.weatherMode = 0;
    target.flashlightOn = true;
    CHECK(botVisualRange(st, bot, target, 0.60f) >= 57.5f);
    target.flashlightOn = false;
    target.muzzleAlertTimer = 1.5f;
    CHECK(botVisualRange(st, bot, target, 0.60f) >= 53.5f);
    target.muzzleAlertTimer = 0.0f;

    // 3. Bot's own Night Ops flashlight extends sight inside its forward cone (cosAng > 0.88), not in periphery.
    bot.flashlightOn = true;
    CHECK(botVisualRange(st, bot, target, 0.95f) >= 47.5f);
    CHECK(botVisualRange(st, bot, target, 0.60f) < 35.0f);

    // 4. In live Night Ops ticks, bots automatically turn their weapon flashlight ON; glass & splintered crates don't hide targets.
    st.lightingMood = 3;
    st.weatherMode = 0;
    st.localFlashlightOn = false;
    bot.pos = {10.0f, 0.0f, 14.0f};
    bot.yaw = 0.0f; bot.pitch = 0.0f;
    target.pos = {10.0f, 0.0f, 26.0f}; // directly across clear glass wall at z=20 (dist=12m)
    PlayerInput idle{};
    tickMatch(st, 1.0f / 64.0f, idle);
    CHECK(bot.flashlightOn);
    CHECK(bot.bot.targetId == target.id); // sees enemy through clear glass window!

    // Move behind concrete wall at x=40: bot must NOT see enemy through solid concrete.
    bot.pos = {40.0f, 0.0f, 14.0f};
    bot.yaw = 0.0f;
    target.pos = {40.0f, 0.0f, 26.0f};
    tickMatch(st, 1.0f / 64.0f, idle);
    CHECK(bot.bot.targetId != target.id);

    // Move behind destructible wood crate at x=25: intact crate hides target; damaged splintered crate (<95 HP) lets bot spot & fire!
    bot.pos = {25.0f, 0.0f, 15.0f};
    bot.yaw = 0.0f;
    target.pos = {25.0f, 0.0f, 25.0f};
    st.boxHealth.assign(gm.boxes.size(), 0.0f);
    st.boxHealth[2] = 115.0f; // intact crate
    tickMatch(st, 1.0f / 64.0f, idle);
    CHECK(bot.bot.targetId != target.id);
    st.boxHealth[2] = 60.0f;  // splintered crate
    tickMatch(st, 1.0f / 64.0f, idle);
    CHECK(bot.bot.targetId == target.id);

    setActiveMap(makeDustyardMap());
}

static void testBarrelsDoorsAndFlares() {
    GameMap gm;
    gm.width = 70.0f;
    gm.depth = 70.0f;
    gm.boxes.push_back({-1.0f, 71.0f, -1.0f, 0.0f, -1.0f, 71.0f, BoxKind::Platform, SurfaceMat::Concrete});
    gm.spawnsT = {{10.0f, 0.0f, 10.0f, 0.0f}};
    gm.spawnsCT = {{10.0f, 0.0f, 55.0f, kPi}};
    gm.sites[0] = {'A', 10.0f, 0.0f, 10.0f, 2.0f};
    gm.sites[1] = {'B', 10.0f, 0.0f, 55.0f, 2.0f};

    // Prop 0 & 1: Two adjacent explosive red fuel drums (variant == 2) -> chain reaction!
    MapProp red1{}; red1.type = PropType::Drum; red1.x = 10.0f; red1.y = 0.0f; red1.z = 16.0f; red1.variant = 2;
    MapProp red2{}; red2.type = PropType::Drum; red2.x = 11.4f; red2.y = 0.0f; red2.z = 16.0f; red2.variant = 2;
    // Prop 2: Non-explosive olive drum (variant == 0)
    MapProp olive{}; olive.type = PropType::Drum; olive.x = 30.0f; olive.y = 0.0f; olive.z = 16.0f; olive.variant = 0;
    // Prop 3: Breachable wooden door (variant == 0)
    MapProp wDoor{}; wDoor.type = PropType::Door; wDoor.x = 20.0f; wDoor.y = 0.0f; wDoor.z = 13.0f; wDoor.length = 1.2f; wDoor.count = 220; wDoor.variant = 0;
    // Prop 4: Indestructible metal door (variant == 1)
    MapProp mDoor{}; mDoor.type = PropType::Door; mDoor.x = 26.0f; mDoor.y = 0.0f; mDoor.z = 13.0f; mDoor.length = 1.2f; mDoor.count = 220; mDoor.variant = 1;
    gm.props = {red1, red2, olive, wDoor, mDoor};
    addPropColliders(gm);
    gm.nav = buildNavGrid(gm);
    setActiveMap(gm);

    GameState st = createMatch(Team::T, 7, 888);
    st.phase = Phase::Live;
    st.players.resize(2);
    Player& p = st.players[0];
    Player& enemy = st.players[1];
    p.human = true; p.team = Team::T; p.alive = true;
    enemy.human = false; enemy.team = Team::CT; enemy.alive = true;
    enemy.pos = {10.0f, 0.0f, 55.0f};
    p.pos = {10.0f, 0.0f, 11.0f};
    p.yaw = 0.0f; p.pitch = -0.24f; // aimed dead-centre at red fuel drum #1 (5m ahead, height 0.88m)
    p.primary = WeaponId::Ak47; p.primaryMag = 30; p.primaryReserve = 90;
    p.activeSlot = WeaponSlot::Primary;

    // 1. Shoot red fuel drum #1: punctures/explodes, spawns FireZone, clears collider, and chain-detonates adjacent red drum #2!
    PlayerInput fire{}; fire.yaw = 0.0f; fire.pitch = -0.24f; fire.fire = true;
    bool gotHeEvent = false;
    for (int t = 0; t < 75; ++t) {
        st.events.clear();
        tickMatch(st, 1.0f / 64.0f, (t < 15 && t % 7 == 0) ? fire : PlayerInput{0.0f, 0.0f, 0.0f, -0.24f});
        for (const auto& ev : st.events) if (ev.kind == SimEventKind::HeExplode) gotHeEvent = true;
    }
    CHECK(st.drums.size() == 3);
    CHECK(st.drums[0].explosive && st.drums[0].exploded);
    CHECK(st.drums[1].explosive && st.drums[1].exploded); // chain reaction!
    CHECK(!st.drums[2].explosive && !st.drums[2].exploded); // olive drum far away unaffected
    CHECK(gotHeEvent);
    CHECK(!st.fires.empty()); // burning fuel pool spawned!

    // 2. Point-blank shotgun blast breaches wooden door (variant == 0) off its hinges while metal door (variant == 1) survives!
    p.primary = WeaponId::Nova; p.primaryMag = 8; p.primaryReserve = 32;
    p.activeSlot = WeaponSlot::Primary;
    p.pos = {20.0f, 0.0f, 10.6f};
    p.shootCooldown = 0.0f;
    PlayerInput breach{}; breach.yaw = 0.0f; breach.pitch = -0.10f; breach.fire = true;
    st.events.clear();
    tickMatch(st, 1.0f / 64.0f, breach);
    bool gotCrateBreak = false;
    for (const auto& ev : st.events) if (ev.kind == SimEventKind::CrateBreak) gotCrateBreak = true;
    CHECK(st.doors.size() == 2);
    CHECK(st.doors[0].broken);
    CHECK(gotCrateBreak);

    // Shoot metal door point-blank with shotgun: must NOT break!
    p.pos = {26.0f, 0.0f, 10.6f};
    p.shootCooldown = 0.0f;
    tickMatch(st, 1.0f / 64.0f, breach);
    CHECK(!st.doors[1].broken);

    // 3. Night Ops tactical road flare: [H] quick-toss spawns bouncing burning flare that illuminates targets in darkness!
    p.pos = {40.0f, 0.0f, 10.0f};
    p.flares = 2;
    p.flareLatch = false;
    PlayerInput toss{}; toss.yaw = 0.0f; toss.pitch = 0.05f; toss.tossFlare = true;
    tickMatch(st, 1.0f / 64.0f, toss);
    CHECK(p.flares == 1);
    CHECK(st.flares.size() == 1);
    for (int t = 0; t < 160; ++t) tickMatch(st, 1.0f / 64.0f, PlayerInput{});
    CHECK(st.flares.size() == 1 && st.flares[0].settled && st.flares[0].ttl > 15.0f);

    // Verify burning flare reveals an unlit enemy in Night Ops!
    st.lightingMood = 3;
    st.weatherMode = 0;
    enemy.flashlightOn = false;
    enemy.muzzleAlertTimer = 0.0f;
    enemy.pos = st.flares[0].pos + Vec3{2.0f, 0.0f, 0.0f};
    p.flashlightOn = false;
    CHECK(botVisualRange(st, p, enemy, 0.60f) >= 53.5f);

    setActiveMap(makeDustyardMap());
}

static void testAttachmentsSlowMoAndHitHud() {
    GameMap gm;
    gm.width = 60.0f;
    gm.depth = 60.0f;
    gm.boxes.push_back({-1.0f, 61.0f, -1.0f, 0.0f, -1.0f, 61.0f, BoxKind::Platform, SurfaceMat::Concrete});
    gm.spawnsT = {{10.0f, 0.0f, 10.0f, 0.0f}};
    gm.spawnsCT = {{10.0f, 0.0f, 20.0f, kPi}};
    gm.sites[0] = {'A', 10.0f, 0.0f, 10.0f, 2.0f};
    gm.sites[1] = {'B', 10.0f, 0.0f, 20.0f, 2.0f};
    gm.nav = buildNavGrid(gm);
    setActiveMap(gm);

    GameState st = createMatch(Team::T, 7, 999);
    st.phase = Phase::Live;
    st.players.resize(2);
    Player& p = st.players[0];
    Player& enemy = st.players[1];
    p.human = true; p.team = Team::T; p.alive = true;
    enemy.human = false; enemy.team = Team::CT; enemy.alive = true;
    p.pos = {10.0f, 0.0f, 10.0f};
    enemy.pos = {10.0f, 0.0f, 20.0f};
    p.primary = WeaponId::Ak47; p.primaryMag = 30; p.primaryReserve = 90;
    p.activeSlot = WeaponSlot::Primary;

    // 1. Live suppressor toggle ([K]): starts unsuppressed on AK-47, attaches cleanly, lowers recoil & muzzle signature.
    CHECK(!p.isSuppressed());
    PlayerInput fireUn{}; fireUn.yaw = 0.0f; fireUn.pitch = -0.05f; fireUn.fire = true;
    st.events.clear();
    tickMatch(st, 1.0f / 64.0f, fireUn);
    const float recoilUnsup = std::fabs(p.aimPunchPitch);
    const float alertUnsup = p.muzzleAlertTimer;
    bool shotSilenced0 = true;
    for (const auto& ev : st.events) if (ev.kind == SimEventKind::Shot) shotSilenced0 = ev.flag;
    CHECK(!shotSilenced0);
    CHECK(alertUnsup > 1.8f);

    // Toggle suppressor ON via [K]
    p.aimPunchPitch = 0.0f; p.aimPunchYaw = 0.0f; p.recoilShots = 0; p.shootCooldown = 0.0f; p.muzzleAlertTimer = 0.0f;
    PlayerInput tog{}; tog.toggleSuppressor = true;
    tickMatch(st, 1.0f / 64.0f, tog);
    CHECK(p.isSuppressed());
    st.events.clear();
    tickMatch(st, 1.0f / 64.0f, fireUn);
    const float recoilSup = std::fabs(p.aimPunchPitch);
    bool shotSilenced1 = false;
    for (const auto& ev : st.events) if (ev.kind == SimEventKind::Shot) shotSilenced1 = ev.flag;
    CHECK(shotSilenced1);
    CHECK(recoilSup < recoilUnsup);          // 10% suppressor recoil stabilization
    CHECK(p.muzzleAlertTimer < 0.6f);        // stealth muzzle flash suppression

    // Shotguns reject suppressor cleanly.
    p.primary = WeaponId::Nova;
    CHECK(!p.isSuppressed());
    p.primary = WeaponId::Ak47;
    CHECK(p.isSuppressed());

    // 2. Kevlar armor hit & armor-break HitConfirm feedback + Round-Winning Slow-Mo Killcam trigger!
    p.shootCooldown = 0.0f; p.recoilShots = 0; p.aimPunchPitch = 0.0f; p.aimPunchYaw = 0.0f;
    enemy.pos = {10.0f, 0.0f, 18.0f};
    enemy.health = 100.0f; enemy.armor = 50.0f; enemy.helmet = false;
    PlayerInput aimChest{}; aimChest.yaw = 0.0f; aimChest.pitch = -0.055f; aimChest.fire = true;
    st.events.clear();
    tickMatch(st, 1.0f / 64.0f, aimChest);
    int armorMat1 = -1;
    for (const auto& ev : st.events) if (ev.kind == SimEventKind::HitConfirm) armorMat1 = ev.mat;
    CHECK(armorMat1 == 1); // Kevlar absorbed part of the hit

    // Low armor (3 pts) shatters to 0 -> ev.mat == 2 (Kevlar cracked!)
    p.shootCooldown = 0.0f; p.recoilShots = 0; p.aimPunchPitch = 0.0f; p.aimPunchYaw = 0.0f;
    enemy.health = 100.0f; enemy.armor = 3.0f;
    st.events.clear();
    tickMatch(st, 1.0f / 64.0f, aimChest);
    int armorMat2 = -1;
    for (const auto& ev : st.events) if (ev.kind == SimEventKind::HitConfirm) armorMat2 = ev.mat;
    CHECK(armorMat2 == 2); // Kevlar shattered!

    // Final elimination triggers smooth 0.32x slow-motion round-winning killcam!
    p.shootCooldown = 0.0f; p.recoilShots = 0; p.aimPunchPitch = 0.0f; p.aimPunchYaw = 0.0f;
    enemy.health = 10.0f; enemy.armor = 0.0f;
    CHECK(simTimeScale(st) > 0.99f);
    tickMatch(st, 1.0f / 64.0f, aimChest);
    CHECK(!enemy.alive);
    CHECK(st.slowMoTimer > 2.0f);
    CHECK(st.slowMoHeadline == "ROUND WINNING KILL");
    for (int t = 0; t < 16; ++t) tickMatch(st, 1.0f / 64.0f, PlayerInput{});
    CHECK(simTimeScale(st) < 0.40f); // smoothly dilated down to ~0.32x!
    for (int t = 0; t < 180; ++t) tickMatch(st, 1.0f / 64.0f, PlayerInput{});
    CHECK(st.slowMoTimer <= 0.0f && simTimeScale(st) > 0.99f); // eased back to 1.0x!

    setActiveMap(makeDustyardMap());
}

static void testTruePovReplayKillcam() {
    GameMap gm;
    gm.width = 60.0f;
    gm.depth = 60.0f;
    gm.boxes.push_back({-1.0f, 61.0f, -1.0f, 0.0f, -1.0f, 61.0f, BoxKind::Platform, SurfaceMat::Concrete});
    gm.spawnsT = {{10.0f, 0.0f, 10.0f, 0.0f}};
    gm.spawnsCT = {{10.0f, 0.0f, 18.0f, kPi}};
    gm.sites[0] = {'A', 10.0f, 0.0f, 10.0f, 2.0f};
    gm.sites[1] = {'B', 10.0f, 0.0f, 18.0f, 2.0f};
    gm.nav = buildNavGrid(gm);
    setActiveMap(gm);

    GameState st = createMatch(Team::T, 7, 1024);
    st.phase = Phase::Live;
    st.players.resize(2);
    Player& p = st.players[0];
    Player& enemy = st.players[1];
    p.human = true; p.team = Team::T; p.alive = true;
    enemy.human = false; enemy.team = Team::CT; enemy.alive = true;
    p.pos = {10.0f, 0.0f, 10.0f};
    enemy.pos = {10.0f, 0.0f, 18.0f};
    p.primary = WeaponId::Ak47; p.primaryMag = 30; p.primaryReserve = 90;
    p.activeSlot = WeaponSlot::Primary;
    st.pauseBots = true;

    // 1. Run 1.5 seconds of live ticks -> replayRing populates at 32 Hz (~48 frames) and caps at 128 frames.
    for (int t = 0; t < 96; ++t) {
        PlayerInput mv{};
        mv.yaw = 0.0f; mv.pitch = -0.055f;
        mv.strafe = (t < 30) ? 0.4f : 0.0f;
        tickMatch(st, 1.0f / 64.0f, mv);
    }
    CHECK(st.replayRing.size() >= 40 && st.replayRing.size() <= 128);

    // 2. Eliminate the final enemy -> triggers true POV Final Killcam clip with recorded fatal shot!
    p.pos = {10.0f, 0.0f, 10.0f};
    enemy.pos = {10.0f, 0.0f, 18.0f};
    enemy.health = 10.0f; enemy.armor = 0.0f;
    p.shootCooldown = 0.0f; p.recoilShots = 0; p.aimPunchPitch = 0.0f; p.aimPunchYaw = 0.0f;
    PlayerInput lethal{}; lethal.yaw = 0.0f; lethal.pitch = -0.055f; lethal.fire = true;
    tickMatch(st, 1.0f / 64.0f, lethal);
    CHECK(!enemy.alive);
    CHECK(st.killcam.active);
    CHECK(st.killcam.isFinalKill);
    CHECK(st.killcam.killerId == p.id && st.killcam.victimId == enemy.id);
    CHECK(st.killcam.clip.size() >= 20);
    CHECK(st.killcam.duration > 1.0f);

    // 3. Sampling & advancing replay enters 0.30x slow-mo across hitTime, interpolates cleanly, and finishes cleanly!
    ReplayFrame rf;
    float spd = 1.0f;
    CHECK(sampleKillcamFrame(st.killcam, rf, spd));
    CHECK(rf.players.size() == 2);
    st.killcam.cursor = st.killcam.hitTime;
    advanceKillcamReplay(st, 0.016f);
    CHECK(st.killcam.speedScale < 0.40f); // smooth 0.30x slow-motion right across the kill shot!
    bool foundLethalShot = false;
    sampleKillcamFrame(st.killcam, rf, spd);
    for (const ReplayShot& sh : rf.shots) if (sh.shooterId == p.id) foundLethalShot = true;
    CHECK(foundLethalShot);
    for (int f = 0; f < 300 && st.killcam.active; ++f) advanceKillcamReplay(st, 0.03f);
    CHECK(!st.killcam.active); // cleanly exits once replay finishes!

    setActiveMap(makeDustyardMap());
}

static void testAaaCombatAudioVoices() {
    auto evalVoice = [](int variant, int frames) {
        AudioMixer mx;
        mx.setVolumes(1.0f, 1.0f, 1.0f, false);
        VoiceDesc vd;
        vd.synth = tacticalVoice(variant, 7001u + variant * 131u, 0.40f);
        vd.gain = 1.0f;
        vd.spatial = false;
        mx.play(vd);
        std::vector<float> buf(static_cast<size_t>(frames) * 2, 0.0f);
        mx.render(buf.data(), frames);
        double energy = 0.0, tailEnergy = 0.0;
        float peak = 0.0f;
        bool finite = true;
        int half = frames / 2;
        for (int i = 0; i < frames * 2; ++i) {
            float s = buf[i];
            if (!std::isfinite(s)) finite = false;
            peak = std::max(peak, std::fabs(s));
            energy += static_cast<double>(s) * s;
            if (i >= half * 2) tailEnergy += static_cast<double>(s) * s;
        }
        return std::tuple<bool, float, double, double>{finite, peak, std::sqrt(energy / std::max(1, frames * 2)),
                                                       std::sqrt(tailEnergy / std::max(1, (frames - half) * 2))};
    };
    // Verify all 7 AAA combat foley voices synthesize cleanly, stay within [-1, 1], and have expected acoustic profiles.
    for (int v = 0; v < 7; ++v) {
        int n = (v == 3) ? 30000 : (v == 6 ? 16000 : 10000);
        auto [fin, pk, rms, tailRms] = evalVoice(v, n);
        CHECK(fin);
        CHECK(pk <= 1.0f && pk > 0.01f);
        CHECK(rms > 0.004);
        if (v == 3) CHECK(tailRms > 0.002); // outdoor slapback echo sustains distinct tail energy past 0.34 s!
    }
    // Stress-test limiter with 24 simultaneous combat foley voices: zero clipping (> 1.0) and zero NaNs.
    AudioMixer stress;
    stress.setVolumes(1.0f, 1.0f, 1.0f, false);
    for (int k = 0; k < 24; ++k) {
        VoiceDesc vd;
        vd.synth = tacticalVoice(k % 7, 100u + k * 37u, 0.85f);
        vd.gain = 1.4f;
        vd.spatial = false;
        stress.play(vd);
    }
    std::vector<float> sbuf(22050 * 2, 0.0f);
    stress.render(sbuf.data(), 22050);
    float sPeak = 0.0f;
    bool sFin = true;
    for (float x : sbuf) { sFin = sFin && std::isfinite(x); sPeak = std::max(sPeak, std::fabs(x)); }
    CHECK(sFin && sPeak <= 1.0f && sPeak > 0.4f);
}

static void testCompassRadialAndPodium() {
    // 1. Magnetic bearing math & cardinal labels
    CHECK(std::fabs(yawToBearingDeg(0.0f) - 0.0f) < 0.01f);
    CHECK(std::fabs(yawToBearingDeg(kPi * 0.5f) - 90.0f) < 0.05f);
    CHECK(std::fabs(yawToBearingDeg(kPi) - 180.0f) < 0.05f);
    CHECK(std::fabs(yawToBearingDeg(-kPi * 0.5f) - 270.0f) < 0.05f);
    CHECK(std::fabs(bearingDeltaDeg(10.0f, 350.0f) - 20.0f) < 0.05f);
    CHECK(std::fabs(bearingDeltaDeg(350.0f, 10.0f) + 20.0f) < 0.05f);
    CHECK(std::strcmp(cardinalLabel(0), "N") == 0);
    CHECK(std::strcmp(cardinalLabel(45), "NE") == 0);
    CHECK(std::strcmp(cardinalLabel(270), "W") == 0);
    CHECK(cardinalLabel(30) == nullptr);

    // 2. Tactical Radial Quick-Wheel: center deadzone + all 8 clockwise wedges (0=Top..7=Top-Left)
    CHECK(radialSectorFromOffset(0.0f, 0.0f) == -1);
    CHECK(radialSectorFromOffset(10.0f, -10.0f) == -1);
    CHECK(radialSectorFromOffset(0.0f, -80.0f) == 0);    // Top: HE
    CHECK(radialSectorFromOffset(60.0f, -60.0f) == 1);   // Top-Right: Smoke
    CHECK(radialSectorFromOffset(80.0f, 0.0f) == 2);     // Right: Flashbang
    CHECK(radialSectorFromOffset(60.0f, 60.0f) == 3);    // Bottom-Right: Road Flare
    CHECK(radialSectorFromOffset(0.0f, 80.0f) == 4);     // Bottom: Suppressor
    CHECK(radialSectorFromOffset(-60.0f, 60.0f) == 5);   // Bottom-Left: Optic Color
    CHECK(radialSectorFromOffset(-80.0f, 0.0f) == 6);    // Left: Flashlight
    CHECK(radialSectorFromOffset(-60.0f, -60.0f) == 7);  // Top-Left: Laser / NVG

    // 3. Post-Match 3D MVP Squad Podium ranking & tactical awards
    GameState s = createMatch(Team::T, 3, 42);
    s.phase = Phase::MatchOver;
    s.matchWinner = Team::T;
    s.matchDraw = false;
    int tIdx = 0;
    int expectedTopId = -1, expectedSecondId = -1;
    for (Player& p : s.players) {
        if (p.team == Team::T) {
            if (tIdx == 0) { p.score = 1200; p.kills = 4; p.assists = 1; p.deaths = 2; expectedSecondId = p.id; }
            else if (tIdx == 1) { p.score = 2600; p.kills = 9; p.assists = 2; p.deaths = 1; expectedTopId = p.id; }
            else { p.score = 400 + tIdx * 50; p.kills = 1; p.assists = 0; p.deaths = 0; }
            ++tIdx;
        } else {
            p.score = 9999; // Losing team's top scorer must NOT take winning squad's podium slots!
            p.kills = 20;
        }
    }
    std::vector<PodiumEntry> pod = rankMatchPodium(s);
    CHECK(pod.size() == 3);
    CHECK(pod[0].playerId == expectedTopId);
    CHECK(std::strcmp(pod[0].award, "MATCH MVP") == 0);
    CHECK(pod[1].playerId == expectedSecondId);
    CHECK(std::strcmp(pod[1].award, "SHARPSHOOTER") == 0);
    CHECK(pod[2].rank == 2);
}

static void testGunsmithModularAttachments() {
    // 1. Stock attachments preserve exact factory stats (zero unintended drift!)
    WeaponAttachments stock;
    CHECK(stock.isStock());
    const WeaponSpec& m4 = getWeaponSpec(WeaponId::M4A4);
    CHECK(std::fabs(attachmentRecoilMul(stock) - 1.0f) < 1e-5f);
    CHECK(std::fabs(attachmentReloadMul(stock) - 1.0f) < 1e-5f);
    CHECK(attachmentMagSize(m4, stock) == m4.magSize);
    CHECK(std::fabs(attachmentSpreadMul(stock, false) - 1.0f) < 1e-5f);
    CHECK(std::fabs(attachmentAdsSpeedMul(stock) - 1.0f) < 1e-5f);
    CHECK(!attachmentHidesFlash(stock));

    // 2. Compensator + Vertical Grip reduce recoil & spread; Angled Grip speeds up ADS
    WeaponAttachments ctrl;
    ctrl.muzzle = 1;      // Compensator (-14%)
    ctrl.underbarrel = 1; // Vertical Grip (-12% recoil, -8% spread)
    CHECK(attachmentRecoilMul(ctrl) < 0.78f);
    CHECK(attachmentSpreadMul(ctrl, true) < 0.94f);

    WeaponAttachments snap;
    snap.underbarrel = 2; // Angled Grip (+25% ADS)
    snap.optic = 1;       // Micro Reflex (+8% ADS)
    CHECK(attachmentAdsSpeedMul(snap) > 1.30f);

    WeaponAttachments laser;
    laser.underbarrel = 3; // PEQ-15 (-15% hip spread)
    CHECK(attachmentSpreadMul(laser, false) < 0.86f);
    CHECK(std::fabs(attachmentSpreadMul(laser, true) - 1.0f) < 1e-5f);

    // 3. Fast Mag cuts reload time by 22%; Extended Mag boosts capacity +30% in live simulation
    GameState s = createMatch(Team::T, 3, 77);
    s.phase = Phase::Live;
    s.phaseTime = 90.0f;
    Player* me = humanPlayer(s);
    CHECK(me != nullptr);
    me->primary = WeaponId::M4A4;
    me->activeSlot = WeaponSlot::Primary;

    // Fast Mag reload timing check
    me->attachments[static_cast<int>(WeaponId::M4A4)] = WeaponAttachments{};
    me->attachments[static_cast<int>(WeaponId::M4A4)].magazine = 1; // Fast Mag
    me->primaryMag = 0;
    me->primaryReserve = 90;
    me->reloadLeft = 0.0f;
    PlayerInput rel;
    rel.reload = true;
    const float dt64 = 1.0f / 64.0f;
    tickMatch(s, dt64, rel);
    CHECK(me->reloadLeft > 0.0f);
    CHECK(me->reloadLeft < m4.reloadTime * 0.82f);

    // Extended Mag reload fills past factory magSize (+30% -> 39 rounds on 30-rd M4A4!)
    me->reloadLeft = 0.0f;
    me->attachments[static_cast<int>(WeaponId::M4A4)].magazine = 2; // Extended Mag
    const int extCap = me->effectiveMagSize(WeaponId::M4A4);
    CHECK(extCap > m4.magSize + 5);
    me->primaryMag = 0;
    me->primaryReserve = 90;
    tickMatch(s, dt64, rel);
    for (int t = 0; t < 320 && me->reloadLeft > 0.0f; ++t) tickMatch(s, dt64, PlayerInput{});
    CHECK(me->primaryMag == extCap);

    // 4. Gunsmith Suppressor integrates cleanly with isSuppressed() AND live [K] override
    me->suppressorOverride = -1;
    me->attachments[static_cast<int>(WeaponId::M4A4)].muzzle = 3; // Suppressor
    CHECK(me->isSuppressed());
    CHECK(attachmentHidesFlash(me->activeAttachments()));
    me->suppressorOverride = 0; // player detaches live via [K]
    CHECK(!me->isSuppressed());
}

static void testFootIkAndGadgetAnimations() {
    // 1. Flat ground: zero pelvis drop, symmetric knee flexion, zero NaNs
    FootIkSolution flat = computeFootIkGroundAdjustment(0.0f, 0.0f);
    CHECK(std::isfinite(flat.pelvisDrop) && std::fabs(flat.pelvisDrop) < 1e-5f);
    CHECK(std::fabs(flat.footDeltaY[0]) < 1e-5f && std::fabs(flat.footDeltaY[1]) < 1e-5f);
    CHECK(std::fabs(flat.kneeBendRad[0] - flat.kneeBendRad[1]) < 1e-4f);
    CHECK(flat.kneeBendRad[0] >= 0.0f && flat.kneeBendRad[0] < kPi);

    // 2. Stair step-up (left boot on +0.24 m upper step, right boot on 0.0 m lower tread):
    //    left knee bends significantly more than right knee while pelvis stays steady!
    FootIkSolution up = computeFootIkGroundAdjustment(0.24f, 0.0f);
    CHECK(std::fabs(up.pelvisDrop) < 1e-5f);
    CHECK(std::fabs(up.footDeltaY[0] - 0.24f) < 1e-4f);
    CHECK(up.kneeBendRad[0] > up.kneeBendRad[1] + 0.35f);

    // 3. Stair straddle / curb drop (left boot on +0.18 m upper tread, right boot down -0.22 m lower tread):
    //    pelvis drops by 0.22 m so lower leg never hyperextends, while upper foot bends deeply!
    FootIkSolution straddle = computeFootIkGroundAdjustment(0.18f, -0.22f);
    CHECK(std::fabs(straddle.pelvisDrop - 0.22f) < 1e-4f);
    CHECK(straddle.kneeBendRad[0] > straddle.kneeBendRad[1] + 0.40f);
    CHECK(std::isfinite(straddle.kneeBendRad[0]) && std::isfinite(straddle.kneeBendRad[1]));

    // 4. Extreme cliff/ledge edge (-3.0 m drop under right foot): safely clamped to maxStepM = 0.36 m, zero NaNs!
    FootIkSolution cliff = computeFootIkGroundAdjustment(0.0f, -3.0f, 0.44f, 0.43f, 0.36f);
    CHECK(std::fabs(cliff.footDeltaY[1] + 0.36f) < 1e-4f);
    CHECK(std::fabs(cliff.pelvisDrop - 0.36f) < 1e-4f);
    CHECK(std::isfinite(cliff.kneeBendRad[0]) && std::isfinite(cliff.kneeBendRad[1]));
    CHECK(cliff.kneeBendRad[0] > 0.0f && cliff.kneeBendRad[1] >= 0.0f);
}

static void testProMapBuilderTools() {
    LevelEditor ed;
    ed.newLevel();
    LevelData lv = ed.level();
    // Add 3 clean props & 2 boxes to test gizmos, multi-select, group ops, Undo, and search!
    lv.brushes.clear();
    lv.props.clear();
    Brush b1; b1.mn = {6.0f, 0.0f, 6.0f}; b1.mx = {8.0f, 2.0f, 8.0f}; b1.mat = SurfaceMat::Concrete;
    Brush b2; b2.mn = {10.0f, 1.5f, 6.0f}; b2.mx = {12.0f, 3.5f, 8.0f}; b2.mat = SurfaceMat::WoodCrate;
    lv.brushes.push_back(b1);
    lv.brushes.push_back(b2);
    MapProp p1; p1.type = PropType::Drum; p1.x = 14.0f; p1.y = 2.0f; p1.z = 8.0f; p1.variant = 2;
    MapProp p2; p2.type = PropType::PalletStack; p2.x = 16.0f; p2.y = 1.8f; p2.z = 8.0f; p2.count = 3;
    lv.props.push_back(p1);
    lv.props.push_back(p2);
    ed.setLevel(lv, "");
    ed.camPos = {11.0f, 6.0f, 1.0f};
    ed.camYaw = 0.0f;
    ed.camPitch = -0.45f;
    ed.update(0.016f, LevelEditor::Keys{}, 800.0f, 450.0f, 1600, 900);

    // 1. 3D X / Y / Z Transform Axis Gizmo handles exposed on selection
    ed.selectObject({EdSelKind::Brush, 0}, false);
    std::vector<std::pair<EdHandle, Vec3>> handles;
    CHECK(ed.selectionHandles(handles));
    bool hasX = false, hasY = false, hasZ = false;
    Vec3 xTip{};
    for (const auto& [h, hp] : handles) {
        if (h == EdHandle::AxisX) { hasX = true; xTip = hp; }
        if (h == EdHandle::ElevateY) hasY = true;
        if (h == EdHandle::AxisZ) hasZ = true;
    }
    CHECK(hasX && hasY && hasZ);
    CHECK(xTip.x > 8.2f); // Red +X arrow extends strictly outside brush maxX!

    // 2. Multi-Select (Shift+Click toggleMultiSelect) + Group Floor-Snap (G) + Group Duplicate + Group Delete + Undo!
    ed.selectObject({EdSelKind::Prop, 0}, false);
    ed.toggleMultiSelect({EdSelKind::Prop, 1});
    ed.toggleMultiSelect({EdSelKind::Brush, 1});
    CHECK(ed.multiSelection().size() == 3);
    CHECK(ed.isSelected({EdSelKind::Prop, 0}) && ed.isSelected({EdSelKind::Prop, 1}) && ed.isSelected({EdSelKind::Brush, 1}));

    // Drop entire multi-selected group to floor (y == 0.0) in one undoable step!
    ed.dropSelectionToFloor();
    CHECK(std::fabs(ed.level().props[0].y) < 0.02f);
    CHECK(std::fabs(ed.level().props[1].y) < 0.02f);
    CHECK(std::fabs(ed.level().brushes[1].mn.y) < 0.02f);

    // Duplicate entire 3-asset group!
    const size_t propsBefore = ed.level().props.size();
    const size_t brushesBefore = ed.level().brushes.size();
    ed.duplicateSelection();
    CHECK(ed.level().props.size() == propsBefore + 2);
    CHECK(ed.level().brushes.size() == brushesBefore + 1);
    CHECK(ed.multiSelection().size() == 3);

    // Delete newly duplicated 3-asset group in one step, then Undo restores all 3!
    ed.deleteSelection();
    CHECK(ed.level().props.size() == propsBefore);
    CHECK(ed.level().brushes.size() == brushesBefore);
    ed.undo();
    CHECK(ed.level().props.size() == propsBefore + 2);
    CHECK(ed.level().brushes.size() == brushesBefore + 1);

    // 3. Live case-insensitive text search filter
    CHECK(LevelEditor::matchesSearch("Explosive Red Drum (#1)", "drum"));
    CHECK(LevelEditor::matchesSearch("Street Lamp Post", "LAMP"));
    CHECK(!LevelEditor::matchesSearch("Wooden Crate", "car"));
    ed.focusSearch(true);
    CHECK(ed.searching());
    ed.charInput(L'L');
    ed.charInput(L'a');
    ed.charInput(L'm');
    ed.charInput(L'p');
    CHECK(ed.searchQuery() == "Lamp");
    ed.clearSearch();
    CHECK(ed.searchQuery().empty());
}

static void testFiringRangeAndTelemetry() {
    GameMap gm = makeFiringRangeMap();
    CHECK(gm.name == "vp_firing_range");
    CHECK(!gm.spawnsT.empty() && gm.spawnsCT.size() >= 6);
    CHECK(!gm.props.empty());
    setActiveMap(std::move(gm));

    GameState st = createFiringRangeMatch(2026);
    CHECK(st.firingRange);
    CHECK(st.phase == Phase::Live);
    CHECK(st.practice.enabled && st.practice.infiniteAmmo);
    CHECK(st.rangeTargets.size() == 6);

    Player* me = humanPlayer(st);
    CHECK(me != nullptr && me->alive);
    me->primary = WeaponId::Ak47;
    me->primaryMag = 30;
    me->primaryReserve = 90;
    me->activeSlot = WeaponSlot::Primary;

    // 1. Strafing target moves smoothly laterally while static target holds position!
    Player* tStatic = findPlayer(st, st.rangeTargets[0].playerId);
    Player* tStrafe = findPlayer(st, st.rangeTargets[3].playerId);
    CHECK(tStatic != nullptr && tStrafe != nullptr);
    const float staticX0 = tStatic->pos.x;
    const float strafeX0 = tStrafe->pos.x;
    const float dt64 = 1.0f / 64.0f;
    for (int i = 0; i < 40; ++i) tickMatch(st, dt64, PlayerInput{});
    CHECK(std::fabs(tStatic->pos.x - staticX0) < 0.01f);
    CHECK(std::fabs(tStrafe->pos.x - strafeX0) > 0.35f);

    // 2. Aim straight at 10m Unarmored target's chest & fire until eliminated -> telemetry & 1.2s auto-respawn!
    const Vec3 eye = playerEyePos(*me);
    const Vec3 aimPt = tStatic->pos + Vec3{0.0f, 1.25f, 0.0f};
    const Vec3 d = aimPt - eye;
    const float yaw = std::atan2(d.x, d.z);
    const float pitch = std::atan2(d.y, std::hypot(d.x, d.z));
    for (int i = 0; i < 48 && tStatic->alive; ++i) {
        me->aimPunchPitch = 0.0f;
        me->aimPunchYaw = 0.0f;
        me->recoilShots = 0;
        PlayerInput fire{};
        fire.yaw = yaw;
        fire.pitch = pitch;
        fire.fire = true;
        tickMatch(st, dt64, fire);
    }
    CHECK(!tStatic->alive);
    CHECK(st.rangeStats.shotsFired >= 1);
    CHECK(st.rangeStats.shotsHit >= 1);
    CHECK(st.rangeStats.kills >= 1);
    CHECK(st.rangeStats.lastDmg > 15.0f);
    CHECK(st.rangeStats.lastDistM > 8.0f && st.rangeStats.lastDistM < 20.0f);
    CHECK(st.rangeStats.dps > 20.0f);
    CHECK(st.phase == Phase::Live); // range never ends on target kills!
    CHECK(me->primaryReserve == getWeaponSpec(WeaponId::Ak47).reserveMax); // infinite reserve refill!

    // 3. After ~1.35 s, eliminated target auto-respawns cleanly at full 100 HP!
    for (int i = 0; i < 90; ++i) tickMatch(st, dt64, PlayerInput{});
    CHECK(tStatic->alive);
    CHECK(tStatic->health >= 99.5f);

    setActiveMap(makeDustyardMap());
}

static void testTacticalScorestreaks() {
    GameMap gm;
    gm.width = 70.0f;
    gm.depth = 70.0f;
    gm.boxes.push_back({-1.0f, 71.0f, -1.0f, 0.0f, -1.0f, 71.0f, BoxKind::Platform, SurfaceMat::Concrete});
    gm.spawnsT = {{15.0f, 0.0f, 15.0f, 0.0f}};
    gm.spawnsCT = {{15.0f, 0.0f, 35.0f, kPi}, {25.0f, 0.0f, 35.0f, kPi}, {35.0f, 0.0f, 35.0f, kPi},
                   {45.0f, 0.0f, 35.0f, kPi}, {55.0f, 0.0f, 35.0f, kPi}, {15.0f, 0.0f, 45.0f, kPi},
                   {25.0f, 0.0f, 45.0f, kPi}, {35.0f, 0.0f, 45.0f, kPi}};
    gm.sites[0] = {'A', 15.0f, 0.0f, 15.0f, 2.0f};
    gm.sites[1] = {'B', 35.0f, 0.0f, 45.0f, 2.0f};
    gm.nav = buildNavGrid(gm);
    setActiveMap(gm);

    GameState st = createVersusMatch(Objective::Points, 8, 5150, Team::T);
    st.phase = Phase::Live;
    st.phaseTime = 300.0f;
    st.pauseBots = true;
    Player* me = humanPlayer(st);
    CHECK(me != nullptr);
    me->pos = me->prevPos = {15.0f, 0.0f, 15.0f};
    me->primary = WeaponId::Ak47;
    me->primaryMag = 30;
    me->primaryReserve = 90;
    me->activeSlot = WeaponSlot::Primary;

    // Collect 8 enemy bots for sequential streak kills and move all other players cleanly out of the test lane.
    std::vector<Player*> enemies;
    for (Player& p : st.players) {
        if (p.id == me->id) continue;
        if (p.team != me->team) {
            enemies.push_back(&p);
            p.pos = p.prevPos = {60.0f, 0.0f, 60.0f};
        } else {
            p.pos = p.prevPos = {5.0f, 0.0f, 5.0f};
        }
    }
    CHECK(enemies.size() >= 8);

    const float dt64 = 1.0f / 64.0f;
    // 1. Score 7 sequential kills -> unlock UAV (3), Supply Drop (5), Precision Artillery (7)!
    for (int k = 0; k < 7; ++k) {
        Player* tgt = enemies[k];
        tgt->pos = tgt->prevPos = {15.0f, 0.0f, 21.0f};
        tgt->health = 10.0f;
        tgt->armor = 0.0f;
        me->shootCooldown = 0.0f;
        me->fireLatch = false;
        me->recoilShots = 0;
        me->aimPunchPitch = 0.0f;
        me->aimPunchYaw = 0.0f;
        PlayerInput f{};
        f.yaw = 0.0f;
        f.pitch = -0.06f;
        f.fire = true;
        tickMatch(st, dt64, f);
        CHECK(!tgt->alive);
        CHECK(me->killStreak == k + 1);
        if (k + 1 == 3) CHECK(me->uavReady);
        if (k + 1 == 5) CHECK(me->supplyReady);
        if (k + 1 == 7) CHECK(me->artilleryReady);
    }

    // 2. Call [6] Recon UAV -> 18s active sweep timer for Team T!
    PlayerInput uavIn{};
    uavIn.callStreak = 1;
    tickMatch(st, dt64, uavIn);
    CHECK(!me->uavReady);
    CHECK(st.uavTimer[0] > 17.5f);
    CHECK(st.uavTimer[1] <= 0.0f);

    // 3. Call [7] Supply Drop -> descends from sky, lands, and resupplies damaged/low-ammo player!
    me->health = 35.0f;
    me->armor = 10.0f;
    me->helmet = false;
    me->primaryMag = 2;
    me->primaryReserve = 5;
    me->flares = 0;
    me->grenades.clear();
    PlayerInput supIn{};
    supIn.yaw = 0.0f;
    supIn.pitch = -0.35f;
    supIn.callStreak = 2;
    tickMatch(st, dt64, supIn);
    CHECK(!me->supplyReady);
    CHECK(st.supplyCrates.size() == 1);
    if (!st.supplyCrates.empty()) {
        CHECK(!st.supplyCrates[0].landed);
        const Vec3 crateXZ = st.supplyCrates[0].pos;
        for (int t = 0; t < 260 && !st.supplyCrates.empty() && !st.supplyCrates[0].landed; ++t) {
            tickMatch(st, dt64, PlayerInput{});
        }
        CHECK(!st.supplyCrates.empty() && st.supplyCrates[0].landed);
        // Walk up to landed crate -> instant full resupply!
        me->pos = me->prevPos = {crateXZ.x, 0.0f, crateXZ.z};
        tickMatch(st, dt64, PlayerInput{});
        CHECK(st.supplyCrates.empty()); // consumed!
        CHECK(me->health >= 99.5f);
        CHECK(me->armor >= 99.5f && me->helmet);
        CHECK(me->primaryMag == me->effectiveMagSize(WeaponId::Ak47));
        CHECK(me->flares >= 3);
        CHECK(me->grenades.size() >= 3);
    }

    // 4. Call [8] Precision Artillery onto final enemy at (15, 0, 35) -> 5 staggered shells eliminate target!
    me->pos = me->prevPos = {15.0f, 0.0f, 15.0f};
    Player* artyVictim = enemies[7];
    artyVictim->alive = true;
    artyVictim->health = 100.0f;
    artyVictim->armor = 50.0f;
    artyVictim->pos = artyVictim->prevPos = {15.0f, 0.0f, 35.0f};
    PlayerInput artyIn{};
    artyIn.yaw = 0.0f;
    artyIn.pitch = -0.075f; // hits ground right near z=35!
    artyIn.callStreak = 3;
    tickMatch(st, dt64, artyIn);
    CHECK(!me->artilleryReady);
    CHECK(st.artilleryStrikes.size() == 1);
    int blasts = 0;
    for (int t = 0; t < 260; ++t) {
        st.events.clear();
        tickMatch(st, dt64, PlayerInput{});
        for (const auto& ev : st.events) if (ev.kind == SimEventKind::HeExplode) ++blasts;
    }
    CHECK(blasts == 5);
    CHECK(!artyVictim->alive);
    CHECK(st.artilleryStrikes.empty());

    setActiveMap(makeDustyardMap());
}

static void testCareerRanksMedalsAndMastery() {
    // 1. 25 military ranks strictly monotonic XP thresholds & weapon mastery tiers
    for (int r = 1; r < kMilitaryRankCount; ++r) {
        CHECK(xpThresholdForRank(r) > xpThresholdForRank(r - 1));
        CHECK(militaryRankName(r)[0] != '\0');
    }
    CHECK(weaponMasteryTier(0) == 0);
    CHECK(weaponMasteryTier(10) == 1);  // Bronze
    CHECK(weaponMasteryTier(30) == 2);  // Silver
    CHECK(weaponMasteryTier(75) == 3);  // Gold
    CHECK(weaponMasteryTier(150) == 4); // Obsidian

    // 2. CareerProfile records kills, headshots, medals, longest kill, rank-up, and round-trips cleanly via save/load!
    CareerProfile prof;
    MatchXpSummary sum;
    sum.reset(prof.rankIndex());
    CHECK(prof.rankIndex() == 0);
    for (int i = 0; i < 12; ++i) prof.recordKill(WeaponId::M4A4, (i % 3) == 0, 18.0f + i * 2.5f, &sum);
    prof.awardMedal(MedalKind::FirstBlood, &sum);
    prof.awardMedal(MedalKind::TripleKill, &sum);
    prof.awardMedal(MedalKind::Longshot, &sum);
    prof.recordMatchEnd(true, false, 18, &sum);
    CHECK(prof.kills == 12 && prof.headshots == 4 && prof.wins == 1 && prof.matchesPlayed == 1);
    CHECK(prof.longestKillM > 45.0f);
    CHECK(prof.weapons[static_cast<int>(WeaponId::M4A4)].kills == 12);
    CHECK(weaponMasteryTier(prof.weapons[static_cast<int>(WeaponId::M4A4)].kills) == 1); // Bronze unlocked!
    CHECK(prof.rankIndex() >= 3);
    CHECK(sum.matchXp > 2000 && sum.newRank > sum.prevRank);

    const std::string tmpProf = levelsDirectory() + "..\\_test_profile_tmp.txt";
    CHECK(prof.save(tmpProf));
    CareerProfile loaded;
    CHECK(loaded.load(tmpProf));
    DeleteFileA(tmpProf.c_str());
    CHECK(loaded.totalXp == prof.totalXp);
    CHECK(loaded.kills == prof.kills && loaded.wins == prof.wins);
    CHECK(loaded.medalCounts[static_cast<int>(MedalKind::TripleKill)] == 1);
    CHECK(loaded.weapons[static_cast<int>(WeaponId::M4A4)].kills == 12);

    // 3. Live simulation emits FirstBlood, Longshot (>=32m), Headhunter, DoubleKill, TripleKill & StreakStopper!
    GameMap gm;
    gm.width = 70.0f;
    gm.depth = 70.0f;
    gm.boxes.push_back({-1.0f, 71.0f, -1.0f, 0.0f, -1.0f, 71.0f, BoxKind::Platform, SurfaceMat::Concrete});
    gm.spawnsT = {{15.0f, 0.0f, 10.0f, 0.0f}};
    gm.spawnsCT = {{15.0f, 0.0f, 50.0f, kPi}, {25.0f, 0.0f, 50.0f, kPi}, {35.0f, 0.0f, 50.0f, kPi}};
    gm.sites[0] = {'A', 15.0f, 0.0f, 10.0f, 2.0f};
    gm.sites[1] = {'B', 35.0f, 0.0f, 50.0f, 2.0f};
    gm.nav = buildNavGrid(gm);
    setActiveMap(gm);

    GameState st = createVersusMatch(Objective::Points, 3, 9090, Team::T);
    st.phase = Phase::Live;
    st.phaseTime = 300.0f;
    st.pauseBots = true;
    Player* me = humanPlayer(st);
    CHECK(me != nullptr);
    me->pos = me->prevPos = {15.0f, 0.0f, 10.0f};
    me->primary = WeaponId::Awp;
    me->primaryMag = 10;
    me->primaryReserve = 30;
    me->activeSlot = WeaponSlot::Primary;
    me->scopeLevel = 2;

    std::vector<Player*> enemies;
    for (Player& p : st.players) {
        if (p.id == me->id) continue;
        if (p.team != me->team) { enemies.push_back(&p); p.pos = p.prevPos = {60.0f, 0.0f, 60.0f}; }
        else p.pos = p.prevPos = {5.0f, 0.0f, 5.0f};
    }
    CHECK(enemies.size() >= 3);
    enemies[0]->killStreak = 4; // eliminating them triggers StreakStopper!

    bool gotFB = false, gotLong = false, gotDouble = false, gotTriple = false, gotStop = false;
    const float dt64 = 1.0f / 64.0f;
    for (int k = 0; k < 3; ++k) {
        Player* tgt = enemies[k];
        tgt->pos = tgt->prevPos = {15.0f, 0.0f, 48.0f}; // 38m away -> Longshot!
        tgt->health = 50.0f;
        tgt->armor = 0.0f;
        me->shootCooldown = 0.0f;
        me->fireLatch = false;
        me->recoilShots = 0;
        me->aimPunchPitch = 0.0f;
        me->aimPunchYaw = 0.0f;
        me->scopeLevel = 2;
        PlayerInput f{};
        f.yaw = 0.0f;
        f.pitch = -0.012f;
        f.fire = true;
        st.events.clear();
        tickMatch(st, dt64, f);
        CHECK(!tgt->alive);
        for (const SimEvent& ev : st.events) {
            if (ev.kind != SimEventKind::MedalEarned || ev.sourceId != me->id) continue;
            const MedalKind mk = static_cast<MedalKind>(ev.mat);
            if (mk == MedalKind::FirstBlood) gotFB = true;
            if (mk == MedalKind::Longshot) gotLong = true;
            if (mk == MedalKind::DoubleKill) gotDouble = true;
            if (mk == MedalKind::TripleKill) gotTriple = true;
            if (mk == MedalKind::StreakStopper) gotStop = true;
        }
    }
    CHECK(gotFB && gotLong && gotDouble && gotTriple && gotStop);

    setActiveMap(makeDustyardMap());
}

static void testDominationAndGunGameModes() {
    GameMap gm = makeDustyardMap();
    setActiveMap(gm);
    const float dt64 = 1.0f / 64.0f;

    // 1. DOMINATION: auto-placed walkable A/B/C zones, capture, contested freeze, ticket scoring & 150-pt win!
    {
        GameState st = createVersusMatch(Objective::Domination, 4, 4141, Team::T);
        st.phase = Phase::Live;
        st.phaseTime = 600.0f;
        st.pauseBots = true;
        CHECK(st.versus.objective == Objective::Domination);
        CHECK(st.versus.domZones[0].label == 'A' && st.versus.domZones[1].label == 'B' && st.versus.domZones[2].label == 'C');
        Player* me = humanPlayer(st);
        CHECK(me != nullptr && me->respawnsLeft >= 50);
        // Move everyone else far from Zone A
        Player* enemy = nullptr;
        for (Player& p : st.players) {
            if (p.id == me->id) continue;
            p.pos = p.prevPos = st.versus.domZones[2].pos;
            if (p.team != me->team && !enemy) enemy = &p;
        }
        CHECK(enemy != nullptr);
        // Stand inside Zone A -> captures cleanly to Team T (owner == 0) in ~4.6 s!
        me->pos = me->prevPos = st.versus.domZones[0].pos;
        for (int t = 0; t < 310; ++t) tickMatch(st, dt64, PlayerInput{});
        CHECK(st.versus.domZones[0].owner == 0);
        CHECK(st.versus.domZones[0].progress >= 0.99f);
        CHECK(st.scoreT >= 1); // held flag generates domination points!

        // Move enemy into Zone A too -> becomes CONTESTED and progress freezes!
        const float progBefore = st.versus.domZones[0].progress;
        enemy->pos = enemy->prevPos = st.versus.domZones[0].pos;
        tickMatch(st, dt64, PlayerInput{});
        CHECK(st.versus.domZones[0].contested);
        CHECK(std::fabs(st.versus.domZones[0].progress - progBefore) < 0.001f);

        // Reaching 150 points wins the Domination match cleanly!
        enemy->pos = enemy->prevPos = st.versus.domZones[2].pos;
        st.scoreT = VersusConfig::kDomPointsToWin - 1;
        for (int t = 0; t < 120 && st.phase == Phase::Live; ++t) tickMatch(st, dt64, PlayerInput{});
        CHECK(st.phase == Phase::Post && st.matchWinner == Team::T);
    }

    // 2. GUN GAME: 14-weapon escalation ladder, instant upgrade on kill, knife demotion & Tier 14 win!
    {
        GameMap flat;
        flat.width = 60.0f; flat.depth = 60.0f;
        flat.boxes.push_back({-1.0f, 61.0f, -1.0f, 0.0f, -1.0f, 61.0f, BoxKind::Platform, SurfaceMat::Concrete});
        flat.spawnsT = {{15.0f, 0.0f, 15.0f, 0.0f}};
        flat.spawnsCT = {{15.0f, 0.0f, 25.0f, kPi}, {25.0f, 0.0f, 25.0f, kPi}, {35.0f, 0.0f, 25.0f, kPi}};
        flat.sites[0] = {'A', 15.0f, 0.0f, 15.0f, 2.0f};
        flat.sites[1] = {'B', 35.0f, 0.0f, 25.0f, 2.0f};
        flat.nav = buildNavGrid(flat);
        setActiveMap(flat);

        GameState st = createVersusMatch(Objective::GunGame, 3, 4242, Team::T);
        enableFreeArsenal(st); // must preserve Gun Game ladder weapon!
        st.phase = Phase::Live;
        st.phaseTime = 600.0f;
        st.pauseBots = true;
        Player* me = humanPlayer(st);
        CHECK(me != nullptr);
        CHECK(me->gunGameTier == 0);
        CHECK(me->activeWeapon() == kGunGameLadder[0]);

        Player* enemy = nullptr;
        for (Player& p : st.players) {
            if (p.id == me->id) continue;
            if (p.team != me->team && !enemy) enemy = &p;
            else p.pos = p.prevPos = {50.0f, 0.0f, 50.0f};
        }
        CHECK(enemy != nullptr);
        me->pos = me->prevPos = {15.0f, 0.0f, 15.0f};
        enemy->pos = enemy->prevPos = {15.0f, 0.0f, 20.0f};
        enemy->health = 10.0f; enemy->armor = 0.0f;
        PlayerInput f{}; f.yaw = 0.0f; f.pitch = -0.06f; f.fire = true;
        tickMatch(st, dt64, f);
        CHECK(!enemy->alive);
        CHECK(me->gunGameTier == 1);
        CHECK(me->activeWeapon() == kGunGameLadder[1]); // auto-upgraded to Tier 2 weapon!
        CHECK(st.scoreT == 1);

        // Final Knife Tier (13 -> 14): knife kill wins Gun Game and demotes victim!
        me->gunGameTier = VersusConfig::kGunGameTiers - 1;
        me->activeSlot = WeaponSlot::Knife;
        me->shootCooldown = 0.0f;
        me->fireLatch = false;
        enemy->alive = true;
        enemy->gunGameTier = 5;
        enemy->health = 10.0f; enemy->armor = 0.0f;
        enemy->pos = enemy->prevPos = {15.0f, 0.0f, 16.3f}; // within knife reach!
        tickMatch(st, dt64, f);
        CHECK(!enemy->alive);
        CHECK(enemy->gunGameTier == 4); // knife humiliation demoted victim!
        CHECK(me->gunGameTier == VersusConfig::kGunGameTiers);
        CHECK(st.phase == Phase::Post && st.matchWinner == Team::T);
    }

    setActiveMap(makeDustyardMap());
}

static void testSquadOrdersAndFireteamAi() {
    GameMap gm;
    gm.width = 70.0f; gm.depth = 70.0f;
    gm.boxes.push_back({-1.0f, 71.0f, -1.0f, 0.0f, -1.0f, 71.0f, BoxKind::Platform, SurfaceMat::Concrete});
    gm.spawnsT = {{15.0f, 0.0f, 15.0f, 0.0f}, {18.0f, 0.0f, 15.0f, 0.0f}};
    gm.spawnsCT = {{55.0f, 0.0f, 55.0f, kPi}, {58.0f, 0.0f, 55.0f, kPi}};
    gm.sites[0] = {'A', 15.0f, 0.0f, 25.0f, 4.0f};
    gm.sites[1] = {'B', 55.0f, 0.0f, 55.0f, 4.0f};
    // Add a closed breachable wooden door at (15, 0, 22)
    MapProp door{}; door.type = PropType::Door; door.x = 15.0f; door.y = 0.0f; door.z = 22.0f;
    door.length = 1.4f; door.count = 220; door.variant = 0;
    gm.props.push_back(door);
    addPropColliders(gm);
    gm.nav = buildNavGrid(gm);
    setActiveMap(gm);

    GameState st = createVersusMatch(Objective::Points, 2, 5050, Team::T);
    st.phase = Phase::Live;
    st.phaseTime = 300.0f;
    Player* me = humanPlayer(st);
    CHECK(me != nullptr);
    Player* ally = nullptr;
    for (Player& p : st.players) {
        if (p.id != me->id && p.team == me->team) ally = &p;
        if (p.team != me->team) p.pos = p.prevPos = {60.0f, 0.0f, 60.0f};
    }
    CHECK(ally != nullptr);
    me->pos = me->prevPos = {15.0f, 0.0f, 15.0f};
    ally->pos = ally->prevPos = {28.0f, 0.0f, 15.0f};

    const float dt64 = 1.0f / 64.0f;
    // 1. Issue [F2] HoldHere order -> sets squadOrder, emits SquadCommand & triggers ally radio acknowledgement!
    PlayerInput ord{};
    ord.yaw = 0.0f; ord.pitch = -0.15f; ord.squadOrder = 2; // HoldHere
    bool gotCmdEvent = false;
    st.events.clear();
    tickMatch(st, dt64, ord);
    for (const auto& ev : st.events) if (ev.kind == SimEventKind::SquadCommand) gotCmdEvent = true;
    CHECK(gotCmdEvent);
    CHECK(st.squadOrders[0].kind == SquadOrderKind::HoldHere && st.squadOrders[0].ttl > 20.0f);
    CHECK(st.radioFeed.size() >= 2); // commander command + ally acknowledgement!

    // Ally bot actively moves toward the HoldHere mark!
    const float dist0 = distXZ(ally->pos, st.squadOrders[0].pos);
    for (int t = 0; t < 160; ++t) tickMatch(st, dt64, PlayerInput{});
    const float dist1 = distXZ(ally->pos, st.squadOrders[0].pos);
    CHECK(dist1 < dist0 - 2.0f);

    // 2. Issue [F4] Breach & Clear near the closed wooden door -> ally bot breaches the door open!
    ally->pos = ally->prevPos = {15.0f, 0.0f, 18.5f};
    ally->primary = WeaponId::Ak47; ally->primaryMag = 30; ally->primaryReserve = 90;
    ally->activeSlot = WeaponSlot::Primary;
    ally->grenades.clear(); // verify direct rifle door-breach
    st.squadOrders[0] = {SquadOrderKind::BreachClear, me->id, me->team, {15.0f, 0.0f, 22.0f}, 20.0f, 24.0f, "Door"};
    for (int t = 0; t < 140 && !st.doors.empty() && !st.doors[0].broken; ++t) tickMatch(st, dt64, PlayerInput{});
    CHECK(!st.doors.empty() && st.doors[0].broken);

    setActiveMap(makeDustyardMap());
}

static void testClaymoreStimAndExplodableCars() {
    GameMap gm;
    gm.width = 70.0f; gm.depth = 70.0f;
    gm.boxes.push_back({-1.0f, 71.0f, -1.0f, 0.0f, -1.0f, 71.0f, BoxKind::Platform, SurfaceMat::Concrete});
    gm.spawnsT = {{15.0f, 0.0f, 15.0f, 0.0f}};
    gm.spawnsCT = {{15.0f, 0.0f, 40.0f, kPi}};
    gm.sites[0] = {'A', 15.0f, 0.0f, 15.0f, 2.0f};
    gm.sites[1] = {'B', 15.0f, 0.0f, 40.0f, 2.0f};
    // Place an explodable parked vehicle (if catalog loaded) at (30, 0, 22)
    const int carIdx = propModelIndex("car_fairheaven");
    if (carIdx >= 0) {
        MapProp car{};
        car.type = PropType::Model;
        car.x = 30.0f; car.y = 0.0f; car.z = 22.0f;
        car.variant = carIdx;
        gm.props.push_back(car);
        addPropColliders(gm);
    }
    gm.nav = buildNavGrid(gm);
    setActiveMap(gm);

    GameState st = createVersusMatch(Objective::Points, 2, 6060, Team::T);
    st.phase = Phase::Live;
    st.phaseTime = 300.0f;
    st.pauseBots = true;
    Player* me = humanPlayer(st);
    CHECK(me != nullptr);
    Player* enemy = nullptr;
    for (Player& p : st.players) {
        if (p.id == me->id) continue;
        if (p.team != me->team && !enemy) enemy = &p;
        else p.pos = p.prevPos = {55.0f, 0.0f, 55.0f};
    }
    CHECK(enemy != nullptr);
    me->pos = me->prevPos = {15.0f, 0.0f, 15.0f};
    enemy->pos = enemy->prevPos = {50.0f, 0.0f, 50.0f};
    const float dt64 = 1.0f / 64.0f;

    // 1. Med-Stim Syringe ([M]): heals +45 HP, triggers StimInject event & activates 3.8s Adrenaline speed boost!
    me->health = 40.0f;
    me->medStims = 1;
    PlayerInput stim{}; stim.useStim = true;
    bool gotStimEv = false;
    st.events.clear();
    tickMatch(st, dt64, stim);
    for (const auto& ev : st.events) if (ev.kind == SimEventKind::StimInject) gotStimEv = true;
    CHECK(gotStimEv);
    CHECK(me->medStims == 0);
    CHECK(me->adrenalineTimer > 3.5f);
    for (int t = 0; t < 80; ++t) tickMatch(st, dt64, PlayerInput{});
    CHECK(me->health >= 84.0f); // healed ~+45 HP!

    // 2. Laser-Tripwire Claymore ([J]): plants, arms in 0.7s, detonates when enemy enters front laser cone!
    me->claymores = 1;
    PlayerInput plant{}; plant.yaw = 0.0f; plant.plantClaymore = true;
    tickMatch(st, dt64, plant);
    CHECK(me->claymores == 0 && st.claymores.size() == 1 && !st.claymores[0].armed);
    for (int t = 0; t < 52; ++t) tickMatch(st, dt64, PlayerInput{});
    CHECK(st.claymores.size() == 1 && st.claymores[0].armed);
    // Enemy steps into the twin crimson laser beams 1.5m ahead of the mine -> instant detonation & elimination!
    enemy->pos = enemy->prevPos = st.claymores[0].pos + Vec3{0.0f, 0.0f, 1.5f};
    enemy->health = 80.0f; enemy->armor = 0.0f;
    bool gotBlast = false;
    st.events.clear();
    tickMatch(st, dt64, PlayerInput{});
    for (const auto& ev : st.events) if (ev.kind == SimEventKind::HeExplode) gotBlast = true;
    CHECK(gotBlast);
    CHECK(!enemy->alive);
    CHECK(st.claymores.empty());

    // 3. Shoot-to-disarm / counter-detonate an active Claymore with rifle fire!
    me->claymores = 1; me->claymoreLatch = false;
    tickMatch(st, dt64, plant);
    CHECK(st.claymores.size() == 1);
    const Vec3 minePos = st.claymores[0].pos;
    me->pos = me->prevPos = minePos - Vec3{0.0f, 0.0f, 4.0f};
    me->primary = WeaponId::Ak47; me->primaryMag = 30; me->activeSlot = WeaponSlot::Primary;
    me->shootCooldown = 0.0f; me->fireLatch = false; me->recoilShots = 0; me->aimPunchPitch = 0.0f;
    const Vec3 toM = (minePos + Vec3{0.0f, 0.14f, 0.0f}) - playerEyePos(*me);
    PlayerInput shootM{}; shootM.yaw = std::atan2(toM.x, toM.z); shootM.pitch = std::atan2(toM.y, std::hypot(toM.x, toM.z)); shootM.fire = true;
    tickMatch(st, dt64, shootM);
    CHECK(st.claymores.empty()); // shot clean!

    // 4. Explodable Parked Vehicle: gunfire ignites engine fire -> violent detonation + burning FireZone!
    if (carIdx >= 0) {
        me->pos = me->prevPos = {30.0f, 0.0f, 16.0f};
        me->primary = WeaponId::Ak47; me->primaryMag = 30; me->primaryReserve = 90; me->activeSlot = WeaponSlot::Primary;
        bool carExploded = false;
        for (int t = 0; t < 240 && !carExploded; ++t) {
            me->aimPunchPitch = 0.0f; me->aimPunchYaw = 0.0f; me->recoilShots = 0;
            PlayerInput sf{}; sf.yaw = 0.0f; sf.pitch = -0.14f; sf.fire = (t % 7 == 0);
            tickMatch(st, dt64, sf);
            if (!st.vehicles.empty() && st.vehicles[0].exploded) carExploded = true;
        }
        CHECK(!st.vehicles.empty() && st.vehicles[0].exploded);
        CHECK(!st.fires.empty()); // burning wreckage pool spawned!
    }

    setActiveMap(makeDustyardMap());
}

static void testMultiplayerAaaParity() {
    // 1. Input codec round-trip: every new Wave 2/3 tactical input survives serialization cleanly.
    {
        PlayerInput src{};
        src.yaw = 1.25f;
        src.pitch = -0.35f;
        src.forward = 1.0f;
        src.strafe = -1.0f;
        src.ping = true;
        src.tossFlare = true;
        src.toggleSuppressor = true;
        src.plantClaymore = true;
        src.useStim = true;
        src.cornerSlice = true;
        src.callStreak = 3;
        src.squadOrder = 4;

        net::Writer w(64);
        writeNetInput(w, src);
        net::Reader r(w.data(), w.size());
        PlayerInput dst{};
        CHECK(readNetInput(r, dst));
        CHECK(dst.ping && dst.tossFlare && dst.toggleSuppressor);
        CHECK(dst.plantClaymore && dst.useStim && dst.cornerSlice);
        CHECK(dst.callStreak == 3 && dst.squadOrder == 4);
    }

    // 2. Full UDP loopback Host + Client Domination match replicating AAA own-player & world state!
    {
        setActiveMap(makeDustyardMap());
        const float dt = 1.0f / 64.0f;
        double now = 700.0;
        std::string err;
        NetSession host, client;
        CHECK(host.host(0, "HostCmdr", true, &err));
        const std::string addr = "127.0.0.1:" + std::to_string(host.port());
        CHECK(client.join(addr, host.code(), "ClientSpec", true, &err));
        for (int i = 0; i < 128 && client.status() != NetStatus::Lobby; ++i)
            netPump({&host, &client}, now, 1);
        CHECK(client.status() == NetStatus::Lobby);

        host.setMatchOptions(Objective::Domination, 2, "dustyard", 12345u);
        CHECK(host.startMatch(4242u));
        CHECK(host.takeMatchStart());
        for (int i = 0; i < 256 && client.status() != NetStatus::Match; ++i)
            netPump({&host, &client}, now, 1);
        CHECK(client.status() == NetStatus::Match);
        CHECK(client.takeMatchStart());
        CHECK(client.lobby().objective == Objective::Domination);

        GameState hs = host.buildMatch();
        GameState cs = client.buildMatch();
        hs.phase = Phase::Live;
        hs.phaseTime = VersusConfig::kMatchTime;
        hs.pauseBots = true;

        // Populate AAA world state on host: UAV, Night+Rain mood/weather, Domination Zone A captured,
        // Zone B genuinely contested by a T and CT player, active Flare, armed Claymore, Supply Crate & Artillery!
        hs.uavTimer[0] = 14.5f;
        hs.uavTimer[1] = 8.2f;
        hs.lightingMood = 2; // Night Ops
        hs.weatherMode = 1;  // Rain
        hs.localFlashlightOn = true;
        hs.versus.domZones[0].owner = 0;
        hs.versus.domZones[0].progress = 1.0f;
        hs.versus.domZones[0].contested = false;
        hs.versus.domZones[1].owner = -1;
        hs.versus.domZones[1].progress = 0.42f;
        // Park one T and one CT inside Zone B so the live simulation contests it continuously.
        bool parkedT = false, parkedCT = false;
        for (Player& p : hs.players) {
            if (p.team == Team::T && !parkedT) { p.pos = p.prevPos = hs.versus.domZones[1].pos; parkedT = true; }
            else if (p.team == Team::CT && !parkedCT) { p.pos = p.prevPos = hs.versus.domZones[1].pos + Vec3{0.8f, 0.0f, 0.0f}; parkedCT = true; }
            else { p.pos = p.prevPos = {5.0f, 0.0f, 5.0f}; }
        }
        {
            TacticalFlare fl{};
            fl.id = 77; fl.team = Team::T; fl.pos = {20.0f, 0.2f, 20.0f}; fl.ttl = 15.0f; fl.maxTtl = 20.0f; fl.settled = true;
            hs.flares.push_back(fl);
            GameState::ClaymoreMine cm{};
            cm.id = 88; cm.team = Team::CT; cm.pos = {24.0f, 0.0f, 22.0f}; cm.yaw = 0.8f; cm.armed = true; cm.armTimer = 0.0f;
            hs.claymores.push_back(cm);
            GameState::SupplyCrate cr{};
            cr.id = 99; cr.team = Team::T; cr.pos = {28.0f, 0.0f, 25.0f}; cr.landY = 0.0f; cr.landed = true; cr.ttl = 25.0f;
            hs.supplyCrates.push_back(cr);
            GameState::ArtilleryStrike ar{};
            ar.id = 101; ar.team = Team::CT; ar.target = {34.0f, 0.0f, 30.0f}; ar.shellsFired = 2; ar.totalShells = 5; ar.elapsed = 1.5f; ar.nextShellAt = 9.0f;
            hs.artilleryStrikes.push_back(ar);
        }

        // Populate AAA own-player state for the remote client on host!
        Player* srvClient = findPlayer(hs, cs.localId);
        CHECK(srvClient != nullptr);
        if (srvClient) {
            srvClient->killStreak = 5;
            srvClient->uavReady = true;
            srvClient->supplyReady = true;
            srvClient->artilleryReady = false;
            srvClient->gunGameTier = 7;
            srvClient->flares = 2;
            srvClient->claymores = 1;
            srvClient->medStims = 1;
            srvClient->adrenalineTimer = 3.2f;
            srvClient->suppressorOverride = 1;
        }
        // Set flashlight & suppressor on the host player (with rifle active) so client verifies remote moveBits too.
        Player* srvHost = findPlayer(hs, hs.localId);
        if (srvHost) {
            srvHost->primary = WeaponId::M4A4;
            srvHost->activeSlot = WeaponSlot::Primary;
            srvHost->flashlightOn = true;
            srvHost->suppressorOverride = 1;
        }

        // Run ~16 ticks so PPlayers & PWorld snapshots arrive and apply on client.
        for (int t = 0; t < 16; ++t) {
            now += dt;
            // Keep synthetic timers alive during test pumping
            hs.uavTimer[0] = 14.5f;
            hs.uavTimer[1] = 8.2f;
            if (srvClient) srvClient->adrenalineTimer = 3.2f;
            if (srvHost) srvHost->flashlightOn = true;
            PlayerInput hin{}, cin{};
            if (const Player* p = findPlayer(hs, hs.localId)) hin = idle(*p);
            if (const Player* p = findPlayer(cs, cs.localId)) cin = idle(*p);
            host.hostTick(hs, hin, dt, now);
            client.clientTick(cs, cin, dt, now);
        }

        // Verify Client received ALL AAA world state!
        CHECK(cs.uavTimer[0] > 13.0f && cs.uavTimer[1] > 7.0f);
        CHECK(cs.lightingMood == 2 && cs.weatherMode == 1);
        CHECK(cs.versus.domZones[0].owner == 0 && cs.versus.domZones[0].progress > 0.95f && !cs.versus.domZones[0].contested);
        CHECK(cs.versus.domZones[1].contested && cs.versus.domZones[1].progress > 0.35f);
        CHECK(cs.flares.size() == 1 && cs.flares[0].id == 77);
        CHECK(cs.claymores.size() == 1 && cs.claymores[0].id == 88 && cs.claymores[0].armed);
        CHECK(cs.supplyCrates.size() == 1 && cs.supplyCrates[0].id == 99 && cs.supplyCrates[0].landed);
        CHECK(cs.artilleryStrikes.size() == 1 && cs.artilleryStrikes[0].id == 101 && cs.artilleryStrikes[0].shellsFired == 2);

        // Verify Client received ALL AAA own-player & remote-player state!
        const Player* cliMe = findPlayer(cs, cs.localId);
        const Player* cliHost = findPlayer(cs, hs.localId);
        CHECK(cliMe != nullptr && cliHost != nullptr);
        if (cliMe) {
            CHECK(cliMe->killStreak == 5 && cliMe->uavReady && cliMe->supplyReady && !cliMe->artilleryReady);
            CHECK(cliMe->gunGameTier == 7);
            CHECK(cliMe->flares == 2 && cliMe->claymores == 1 && cliMe->medStims == 1);
            CHECK(cliMe->adrenalineTimer > 2.5f && cliMe->suppressorOverride == 1);
        }
        if (cliHost) {
            CHECK(cliHost->flashlightOn && cliHost->suppressorOverride == 1);
        }

        client.leave();
        host.leave();
    }
}

static void testMultiplayerQolLanChatAndSpectator() {
    // 1. LAN beacon codec round-trip and malformed-packet rejection.
    {
        net::Writer w(128);
        writeLanBeacon(w, "CmdrAlpha", "K7M4P2", "vp_downtown", Objective::Domination, 4, 10, 27960, true);
        net::Reader r(w.data(), w.size());
        LanServerEntry e;
        uint16_t port = 0;
        CHECK(readLanBeacon(r, e, port));
        CHECK(e.hostName == "CmdrAlpha" && e.code == "K7M4P2" && e.level == "vp_downtown");
        CHECK(e.objective == Objective::Domination && e.players == 4 && e.maxPlayers == 10 && port == 27960 && e.inMatch);

        uint8_t junk[6] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
        net::Reader jr(junk, sizeof(junk));
        CHECK(!readLanBeacon(jr, e, port));
    }

    // 2. Chat feed sanitization, max-history cap, and TTL decay in GameState.
    {
        GameState st = createVersusMatch(Objective::Points, 2, 1234, Team::T);
        st.phase = Phase::Live;
        st.pauseBots = true;
        pushChatMessage(st, "Alpha", Team::T, false, "   Push \x01\x02Site A!  ");
        CHECK(st.chatFeed.size() == 1 && st.chatFeed[0].text == "Push Site A!" && !st.chatFeed[0].teamOnly);
        pushChatMessage(st, "Alpha", Team::T, true, "   "); // empty after trim -> ignored
        CHECK(st.chatFeed.size() == 1);
        for (int i = 0; i < 10; ++i) pushChatMessage(st, "Alpha", Team::T, true, "Line " + std::to_string(i));
        CHECK(st.chatFeed.size() == 7); // capped at 7 lines
        const float ttl0 = st.chatFeed.back().ttl;
        tickMatch(st, 1.0f / 64.0f, PlayerInput{});
        CHECK(st.chatFeed.back().ttl < ttl0);
    }

    // 3. Live UDP loopback: LAN Auto-Discovery Browser + All/Team Chat isolation across 2 clients!
    {
        double now = 900.0;
        std::string err;
        LanBrowser browser;
        CHECK(browser.start(true, 0)); // ephemeral loopback discovery port
        const uint16_t discPort = browser.port();
        CHECK(discPort != 0);

        NetSession host, cAlly, cEnemy;
        host.setLanDiscoveryPort(discPort);
        CHECK(host.host(0, "LanHost", true, &err));
        host.setMatchOptions(Objective::Domination, 4, "vp_downtown", 98765u);

        // Pump host & browser -> browser discovers host automatically!
        for (int i = 0; i < 8 && browser.servers().empty(); ++i) {
            now += 0.25;
            host.update(now);
            browser.update(now);
            Sleep(5);
        }
        CHECK(browser.servers().size() == 1);
        if (!browser.servers().empty()) {
            const LanServerEntry& s = browser.servers()[0];
            CHECK(s.hostName == "LanHost" && s.code == host.code() && s.level == "vp_downtown");
            CHECK(s.objective == Objective::Domination && s.maxPlayers == 8 && !s.inMatch);
        }

        // Join via discovered address + code!
        const std::string addr = !browser.servers().empty() ? browser.servers()[0].address : ("127.0.0.1:" + std::to_string(host.port()));
        const std::string code = !browser.servers().empty() ? browser.servers()[0].code : host.code();
        CHECK(cAlly.join(addr, code, "AllySpec", true, &err));
        CHECK(cEnemy.join(addr, code, "EnemySpec", true, &err));
        for (int i = 0; i < 128 && (cAlly.status() != NetStatus::Lobby || cEnemy.status() != NetStatus::Lobby); ++i)
            netPump({&host, &cAlly, &cEnemy}, now, 1);
        CHECK(cAlly.status() == NetStatus::Lobby && cEnemy.status() == NetStatus::Lobby);

        // Put Ally on Team T (same as Host) and Enemy on Team CT!
        cAlly.requestTeam(Team::T);
        cEnemy.requestTeam(Team::CT);
        netPump({&host, &cAlly, &cEnemy}, now, 40);
        CHECK(cAlly.localTeam() == Team::T && cEnemy.localTeam() == Team::CT);

        // ALL chat from Enemy reaches Host, Ally, and Enemy!
        cEnemy.sendChat("GL HF everyone!", false, now);
        netPump({&host, &cAlly, &cEnemy}, now, 12);
        auto hAll = host.takeChat();
        auto aAll = cAlly.takeChat();
        auto eAll = cEnemy.takeChat();
        CHECK(hAll.size() == 1 && hAll[0].sender == "EnemySpec" && hAll[0].text == "GL HF everyone!" && !hAll[0].teamOnly);
        CHECK(aAll.size() == 1 && aAll[0].text == "GL HF everyone!");
        CHECK(eAll.size() == 1 && eAll[0].text == "GL HF everyone!");

        // TEAM chat from Ally reaches Host & Ally (Team T), NEVER Enemy (Team CT)!
        cAlly.sendChat("Secret B rush!", true, now);
        netPump({&host, &cAlly, &cEnemy}, now, 12);
        auto hTeam = host.takeChat();
        auto aTeam = cAlly.takeChat();
        auto eTeam = cEnemy.takeChat();
        CHECK(hTeam.size() == 1 && hTeam[0].teamOnly && hTeam[0].text == "Secret B rush!");
        CHECK(aTeam.size() == 1 && aTeam[0].teamOnly && aTeam[0].text == "Secret B rush!");
        CHECK(eTeam.empty()); // Team chat strictly isolated!

        // Host leaves -> drain any last queued beacon, then browser expires stale entry after timeout!
        cAlly.leave();
        cEnemy.leave();
        host.leave();
        browser.update(now);
        browser.update(now + 10.0);
        CHECK(browser.servers().empty());
        browser.stop();
    }
}

static void testXInputGamepadAimAssistAndRumble() {
    // 1. Radial deadzone elimination & monotonic curved stick shaping.
    {
        float ox = 0.0f, oy = 0.0f;
        shapeGamepadStick(0.10f, -0.08f, 0.16f, 1.85f, ox, oy);
        CHECK(ox == 0.0f && oy == 0.0f); // strictly zero inside radial deadzone!

        float midX = 0.0f, midY = 0.0f, fullX = 0.0f, fullY = 0.0f;
        shapeGamepadStick(0.58f, 0.0f, 0.16f, 1.85f, midX, midY);
        shapeGamepadStick(1.0f, 0.0f, 0.16f, 1.85f, fullX, fullY);
        CHECK(midX > 0.15f && midX < 0.50f && std::fabs(midY) < 1e-5f);
        CHECK(fullX > 0.99f && fullX <= 1.0f);
    }

    // 2. Controller-only ADS slowdown & subtle rotational tracking — blocked cleanly by walls & smoke!
    {
        GameMap gm;
        gm.width = 60.0f; gm.depth = 60.0f;
        gm.boxes.push_back({-1.0f, 61.0f, -1.0f, 0.0f, -1.0f, 61.0f, BoxKind::Platform, SurfaceMat::Concrete});
        gm.boxes.push_back({28.0f, 34.0f, 0.0f, 4.0f, 24.0f, 25.0f, BoxKind::Wall, SurfaceMat::Concrete}); // solid dividing wall
        gm.spawnsT = {{15.0f, 0.0f, 15.0f, 0.0f}};
        gm.spawnsCT = {{15.0f, 0.0f, 30.0f, kPi}};
        gm.sites[0] = {'A', 15.0f, 0.0f, 15.0f, 2.0f};
        gm.sites[1] = {'B', 15.0f, 0.0f, 30.0f, 2.0f};
        gm.nav = buildNavGrid(gm);
        setActiveMap(gm);

        GameState st = createVersusMatch(Objective::Points, 2, 7070, Team::T);
        st.phase = Phase::Live;
        st.pauseBots = true;
        Player* me = humanPlayer(st);
        CHECK(me != nullptr);
        Player* enemy = nullptr;
        for (Player& p : st.players) {
            if (p.id == me->id) continue;
            if (p.team != me->team && !enemy) enemy = &p;
            else p.pos = p.prevPos = {55.0f, 0.0f, 55.0f};
        }
        CHECK(enemy != nullptr);
        me->pos = me->prevPos = {15.0f, 0.0f, 15.0f};
        enemy->pos = enemy->prevPos = {16.2f, 0.0f, 30.0f}; // slightly right of yaw=0 (~4.6 deg off center)

        // Clear LOS + ADS + engaged -> strong sticky slowdown & gentle rightward rotational pull!
        AimAssistResult aa = computeGamepadAimAssist(st, *me, 0.0f, -0.02f, 1.0f / 60.0f, true, true);
        CHECK(aa.hasTarget && aa.targetId == enemy->id);
        CHECK(aa.lookSlowdown < 0.85f && aa.lookSlowdown >= 0.45f);
        CHECK(aa.pullYaw > 0.0f && aa.pullYaw < 0.04f);

        // Not engaged (idle sticks) -> slowdown ready, zero unsolicited pull!
        AimAssistResult idleAa = computeGamepadAimAssist(st, *me, 0.0f, -0.02f, 1.0f / 60.0f, true, false);
        CHECK(idleAa.hasTarget && idleAa.pullYaw == 0.0f && idleAa.pullPitch == 0.0f);

        // Volumetric smoke between player and enemy -> ZERO aim assist through smoke!
        SmokeCloud sm{};
        sm.center = {15.5f, 0.8f, 22.0f};
        sm.radius = 4.0f;
        sm.ttl = 15.0f;
        sm.maxTtl = 18.0f;
        buildSmokeVolume(gm, sm);
        st.smokes.push_back(std::move(sm));
        AimAssistResult smokeAa = computeGamepadAimAssist(st, *me, 0.0f, -0.02f, 1.0f / 60.0f, true, true);
        CHECK(!smokeAa.hasTarget && smokeAa.lookSlowdown == 1.0f && smokeAa.pullYaw == 0.0f);
        st.smokes.clear();

        // Solid concrete wall between player and enemy -> ZERO aim assist through wall!
        me->pos = me->prevPos = {31.0f, 0.0f, 18.0f};
        enemy->pos = enemy->prevPos = {31.0f, 0.0f, 30.0f};
        AimAssistResult wallAa = computeGamepadAimAssist(st, *me, 0.0f, 0.0f, 1.0f / 60.0f, true, true);
        CHECK(!wallAa.hasTarget && wallAa.lookSlowdown == 1.0f);

        setActiveMap(makeDustyardMap());
    }

    // 3. Dual-motor haptic rumble calibration, decay, and vibration-off safety.
    {
        GamepadManager gm;
        std::vector<SimEvent> evs;
        SimEvent shot{SimEventKind::Shot};
        shot.sourceId = 1; shot.weapon = WeaponId::Awp; shot.flag = false;
        evs.push_back(shot);
        gm.triggerSimRumble(evs, 1, false); // vibration disabled -> zero rumble
        CHECK(gm.lowMotor() == 0.0f && gm.highMotor() == 0.0f);

        gm.triggerSimRumble(evs, 1, true);
        CHECK(gm.lowMotor() > 0.50f && gm.highMotor() > 0.65f && gm.rumbleRemaining() > 0.10f);

        // Explosion overrides with heavy bass rumble!
        SimEvent boom{SimEventKind::HeExplode};
        gm.triggerSimRumble({boom}, 1, true);
        CHECK(gm.lowMotor() > 0.80f && gm.rumbleRemaining() > 0.25f);

        // Decays smoothly to zero over time.
        for (int i = 0; i < 40; ++i) gm.poll(0.02f, true, true);
        CHECK(gm.lowMotor() == 0.0f && gm.highMotor() == 0.0f && gm.rumbleRemaining() == 0.0f);
    }
}

static void testFirstPersonImmersionMath() {
    // 1. 7-segment LED bitmask validation for 3D Receiver Stat-Tracker digits 0..9 + out-of-range safety.
    {
        CHECK(statTrackerSevenSeg(0) == 0x3F);
        CHECK(statTrackerSevenSeg(1) == 0x06);
        CHECK(statTrackerSevenSeg(8) == 0x7F); // all 7 segments lit!
        CHECK(statTrackerSevenSeg(-1) == 0 && statTrackerSevenSeg(10) == 0);
        // Every digit 0..9 has a distinct 7-segment glyph mask.
        for (int a = 0; a < 10; ++a)
            for (int b = a + 1; b < 10; ++b)
                CHECK(statTrackerSevenSeg(a) != statTrackerSevenSeg(b));
    }

    // 2. Supersonic bullet near-miss detector: left/right side classification, range & radius gating.
    {
        const Vec3 eye{10.0f, 1.6f, 10.0f};
        const Vec3 camR{1.0f, 0.0f, 0.0f};
        // Round passes 0.9m to the right of the viewer's head -> detected on right (+1)!
        NearMissSample rightNm = computeBulletNearMiss({10.9f, 1.6f, 0.0f}, {10.9f, 1.6f, 25.0f}, eye, camR, 2.2f);
        CHECK(rightNm.hit && rightNm.side > 0.0f && std::fabs(rightNm.dist - 0.9f) < 0.02f);

        // Round passes 1.4m to the left -> detected on left (-1)!
        NearMissSample leftNm = computeBulletNearMiss({8.6f, 1.6f, 0.0f}, {8.6f, 1.6f, 25.0f}, eye, camR, 2.2f);
        CHECK(leftNm.hit && leftNm.side < 0.0f && std::fabs(leftNm.dist - 1.4f) < 0.02f);

        // Far round (5m away) -> no near-miss!
        NearMissSample farNm = computeBulletNearMiss({15.0f, 1.6f, 0.0f}, {15.0f, 1.6f, 25.0f}, eye, camR, 2.2f);
        CHECK(!farNm.hit);

        // Short shot stopping well before the player -> no near-miss!
        NearMissSample shortNm = computeBulletNearMiss({10.5f, 1.6f, 0.0f}, {10.5f, 1.6f, 5.0f}, eye, camR, 2.2f);
        CHECK(!shortNm.hit);
    }
}

static void testWatchAiSpectatorMatch() {
    setActiveMap(makeDustyardMap());
    // Pure AI-vs-AI spectator match (0 humans, 5v5 bots) across Points & Domination.
    for (Objective obj : {Objective::Points, Objective::Domination}) {
        GameState s = createVersusMatch(obj, 5, 1337u, std::vector<VersusSlot>{});
        CHECK(humanPlayer(s) == nullptr);
        CHECK(s.localId == -1);
        CHECK(s.players.size() == 10);
        int cntT = 0, cntCT = 0;
        for (const Player& p : s.players) {
            CHECK(!p.human);
            if (p.team == Team::T) ++cntT;
            else ++cntCT;
        }
        CHECK(cntT == 5 && cntCT == 5);
        std::vector<Vec3> startPos;
        for (const Player& p : s.players) startPos.push_back(p.pos);
        // Simulate 14 seconds of live AI combat with empty human input; bots must navigate & engage cleanly.
        s.phase = Phase::Live;
        s.phaseTime = 120.0f;
        const float dt = 1.0f / 60.0f;
        int movedBots = 0;
        bool anyShots = false;
        for (int step = 0; step < 60 * 14; ++step) {
            tickMatch(s, dt, PlayerInput{});
            for (const SimEvent& ev : s.events) {
                if (ev.kind == SimEventKind::Shot) anyShots = true;
            }
            s.events.clear();
        }
        for (size_t i = 0; i < s.players.size(); ++i) {
            if (length(s.players[i].pos - startPos[i]) > 2.5f) ++movedBots;
        }
        CHECK(movedBots >= 6);
        CHECK(anyShots);
    }
}

static void testAiNavigationAndFireDiscipline() {
    const float dt = 1.0f / 64.0f;

    // 1. No random blind shooting at closed doors (nor through solid walls) without an explicit BreachClear order!
    {
        GameMap gm;
        gm.width = 60.0f; gm.depth = 60.0f;
        gm.boxes.push_back({-1.0f, 61.0f, -1.0f, 0.0f, -1.0f, 61.0f, BoxKind::Platform, SurfaceMat::Concrete});
        // Solid wall dividing bot from a closed wooden door + a second visible closed wooden door beside the walkway.
        gm.boxes.push_back({16.0f, 16.5f, 0.0f, 4.0f, 10.0f, 30.0f, BoxKind::Wall, SurfaceMat::Concrete});
        // Sealed room at (45..52, 45..52) for unreachable-goal navmesh check.
        gm.boxes.push_back({45.0f, 52.0f, 0.0f, 4.0f, 45.0f, 45.5f, BoxKind::Wall, SurfaceMat::Concrete});
        gm.boxes.push_back({45.0f, 52.0f, 0.0f, 4.0f, 51.5f, 52.0f, BoxKind::Wall, SurfaceMat::Concrete});
        gm.boxes.push_back({45.0f, 45.5f, 0.0f, 4.0f, 45.0f, 52.0f, BoxKind::Wall, SurfaceMat::Concrete});
        gm.boxes.push_back({51.5f, 52.0f, 0.0f, 4.0f, 45.0f, 52.0f, BoxKind::Wall, SurfaceMat::Concrete});
        // Waist-high cover barrier (1.28 m tall: blocks enemy chest, leaves head exposed!) at z=24, x=26..34.
        gm.boxes.push_back({26.0f, 34.0f, 0.0f, 1.28f, 23.6f, 24.4f, BoxKind::Crate, SurfaceMat::Concrete});
        gm.spawnsT = {{14.0f, 0.0f, 14.0f, 0.0f}, {12.0f, 0.0f, 14.0f, 0.0f}};
        gm.spawnsCT = {{56.0f, 0.0f, 56.0f, kPi}, {54.0f, 0.0f, 56.0f, kPi}};
        gm.sites[0] = {'A', 14.0f, 0.0f, 35.0f, 3.0f};
        gm.sites[1] = {'B', 55.0f, 0.0f, 55.0f, 3.0f};
        MapProp behindWallDoor{}; behindWallDoor.type = PropType::Door; behindWallDoor.x = 17.4f; behindWallDoor.y = 0.0f; behindWallDoor.z = 16.5f;
        behindWallDoor.length = 1.4f; behindWallDoor.count = 220; behindWallDoor.variant = 0;
        MapProp sidewalkDoor{}; sidewalkDoor.type = PropType::Door; sidewalkDoor.x = 13.0f; sidewalkDoor.y = 0.0f; sidewalkDoor.z = 16.8f;
        sidewalkDoor.length = 1.4f; sidewalkDoor.count = 220; sidewalkDoor.variant = 0;
        gm.props = {behindWallDoor, sidewalkDoor};
        addPropColliders(gm);
        gm.nav = buildNavGrid(gm);
        setActiveMap(gm);

        // Unreachable goal inside sealed room must return EMPTY (not a straight line through the wall!).
        CHECK(findNavPath(getGameMap(), {14.0f, 0.0f, 14.0f}, {48.5f, 0.0f, 48.5f}).empty());

        GameState st = createVersusMatch(Objective::Points, 2, 777u, std::vector<VersusSlot>{});
        st.phase = Phase::Live;
        st.phaseTime = 180.0f;
        // Keep enemies far behind walls so bots only walk past the two closed wooden doors.
        st.players[0].pos = st.players[0].prevPos = {14.2f, 0.0f, 14.5f};
        st.players[0].yaw = 0.0f;
        st.players[1].pos = st.players[1].prevPos = {8.0f, 0.0f, 14.5f};
        st.players[2].pos = st.players[2].prevPos = {56.0f, 0.0f, 56.0f};
        st.players[3].pos = st.players[3].prevPos = {54.0f, 0.0f, 56.0f};
        int randomDoorShots = 0;
        for (int t = 0; t < 96; ++t) {
            tickMatch(st, dt, PlayerInput{});
            for (const SimEvent& ev : st.events) {
                if (ev.kind == SimEventKind::Shot && ev.sourceId == st.players[0].id) ++randomDoorShots;
            }
            st.events.clear();
        }
        CHECK(randomDoorShots == 0);

        // 2. Friendly-fire discipline: ally stands directly between shooter and enemy -> shooter holds fire & sidesteps!
        st.players[0].pos = st.players[0].prevPos = {30.0f, 0.0f, 10.0f};
        st.players[0].yaw = 0.0f; st.players[0].pitch = 0.0f; st.players[0].vel = {};
        st.players[0].primary = WeaponId::M4A4; st.players[0].primaryMag = 30; st.players[0].activeSlot = WeaponSlot::Primary;
        st.players[0].bot.seeTime = 1.0f; st.players[0].bot.reaction = 0.05f;
        st.players[1].pos = st.players[1].prevPos = {30.0f, 0.0f, 14.0f}; // teammate directly blocking muzzle!
        st.players[1].yaw = 0.0f; st.players[1].vel = {};
        st.players[2].pos = st.players[2].prevPos = {30.0f, 0.0f, 20.0f}; // visible enemy beyond ally
        st.players[2].yaw = kPi; st.players[2].vel = {};
        st.players[3].alive = false; st.players[3].outOfLives = true;
        int shotsWhileBlocked = 0;
        for (int t = 0; t < 6; ++t) {
            st.players[1].pos = st.players[1].prevPos = {30.0f, 0.0f, 14.0f}; // pin teammate directly in front
            st.players[0].pos = st.players[0].prevPos = {30.0f, 0.0f, 10.0f};
            tickMatch(st, dt, PlayerInput{});
            for (const SimEvent& ev : st.events) {
                if (ev.kind == SimEventKind::Shot && ev.sourceId == st.players[0].id) ++shotsWhileBlocked;
            }
            st.events.clear();
        }
        CHECK(shotsWhileBlocked == 0);

        // 3. Multi-point head-peek perception over 1.28 m concrete barrier (chest blocked, head exposed -> aimHead == true!).
        st.players[1].alive = false; st.players[1].outOfLives = true;
        st.players[0].pos = st.players[0].prevPos = {30.0f, 0.0f, 18.0f};
        st.players[0].yaw = 0.0f; st.players[0].pitch = 0.0f; st.players[0].vel = {};
        st.players[2].pos = st.players[2].prevPos = {30.0f, 0.0f, 25.2f}; // standing right behind 1.28 m wall
        st.players[2].yaw = kPi; st.players[2].duck = 0.0f; st.players[2].vel = {};
        tickMatch(st, dt, PlayerInput{});
        CHECK(st.players[0].bot.targetId == st.players[2].id && st.players[0].bot.aimHead);
    }

    // 4. Quantitative 5v5 AI soak test on vp_downtown: zero chronically stuck bots & active real combat!
    {
        LevelData L;
        std::string err;
        if (loadLevelFile(levelsDirectory() + "vp_downtown.lvl", L, &err)) {
            setActiveMap(buildGameMap(L));
            GameState s = createVersusMatch(Objective::Points, 5, 2026u, std::vector<VersusSlot>{});
            s.phase = Phase::Live;
            s.phaseTime = 300.0f;
            float maxStuckSeen = 0.0f;
            int totalShots = 0;
            std::vector<Vec3> startP;
            for (const Player& p : s.players) startP.push_back(p.pos);
            for (int step = 0; step < 64 * 24; ++step) {
                tickMatch(s, dt, PlayerInput{});
                for (const Player& p : s.players) {
                    if (p.alive) maxStuckSeen = std::max(maxStuckSeen, p.bot.stuckTimer);
                }
                for (const SimEvent& ev : s.events) {
                    if (ev.kind == SimEventKind::Shot) ++totalShots;
                }
                s.events.clear();
            }
            int activeMovers = 0;
            for (size_t i = 0; i < s.players.size(); ++i) {
                if (length(s.players[i].pos - startP[i]) > 4.0f) ++activeMovers;
            }
            std::printf("    downtown 5v5 AI soak (24s): activeMovers=%d/10, totalShots=%d, maxStuck=%.2fs\n",
                        activeMovers, totalShots, maxStuckSeen);
            CHECK(activeMovers >= 8);
            CHECK(totalShots > 0);
            CHECK(maxStuckSeen < 2.0f);
        }
    }

    setActiveMap(makeDustyardMap());
}

static void testAllMapsAiAndCollisions() {
    // 1. Composite colliders on walk-through architectural props (archways & shade pergolas):
    //    piers/posts/lintels MUST be solid while center passage stays completely walkable!
    {
        for (const PropModelDef& d : propModels()) {
            if (d.key != "rail_track") CHECK(d.solid);
        }
        LevelData L = makeEmptyLevel(0);
        const int archIdx = propModelIndex("desert_arch_gate");
        const int pergIdx = propModelIndex("desert_shade_pergola");
        CHECK(archIdx >= 0 && pergIdx >= 0);

        MapProp arch{};
        arch.type = PropType::Model;
        arch.variant = archIdx;
        arch.x = 20.0f; arch.y = 0.0f; arch.z = 20.0f; arch.yaw = 0.0f;
        CHECK(propSolid(arch));
        auto archBoxes = propColliders(arch);
        CHECK(archBoxes.size() == 3); // left pier, right pier, top lintel

        MapProp perg{};
        perg.type = PropType::Model;
        perg.variant = pergIdx;
        perg.x = 40.0f; perg.y = 0.0f; perg.z = 20.0f; perg.yaw = 0.0f;
        CHECK(propSolid(perg));
        auto pergBoxes = propColliders(perg);
        CHECK(pergBoxes.size() == 5); // 4 corner posts + overhead canopy

        L.props.push_back(arch);
        L.props.push_back(perg);
        GameMap m = buildGameMap(L);
        // Arch center (20,20) open; left pier (18,20) & right pier (22,20) solid!
        CHECK(!circleHitsWorld(m, 20.0f, 20.0f, 0.0f, MatchConfig::kStandHeight, MatchConfig::kPlayerRadius));
        CHECK(circleHitsWorld(m, 18.0f, 20.0f, 0.0f, MatchConfig::kStandHeight, MatchConfig::kPlayerRadius));
        CHECK(circleHitsWorld(m, 22.0f, 20.0f, 0.0f, MatchConfig::kStandHeight, MatchConfig::kPlayerRadius));
        // Pergola center (40,20) open; all 4 corner posts solid!
        CHECK(!circleHitsWorld(m, 40.0f, 20.0f, 0.0f, MatchConfig::kStandHeight, MatchConfig::kPlayerRadius));
        for (float sx : {-2.4f, 2.4f})
            for (float sz : {-1.55f, 1.55f})
                CHECK(circleHitsWorld(m, 40.0f + sx, 20.0f + sz, 0.0f, MatchConfig::kStandHeight, MatchConfig::kPlayerRadius));
    }

    // 2. Map creation, modification, auto-repair & .botbrain cache invalidation guarantees!
    {
        CHECK(auditLevelAiPlayability(makeStarterLevel()).ok);
        CHECK(auditLevelAiPlayability(makeEmptyLevel(0)).ok);
        CHECK(auditLevelAiPlayability(makeTownLevel(0, 1, 42u)).ok);
        CHECK(auditLevelAiPlayability(makeTownLevel(1, 2, 99u)).ok);

        // Modify a map by dropping a solid wall on Team A spawn #1 and a container prop on Team B spawn #1
        LevelData mod = makeStarterLevel();
        mod.name = "_test_ai_autorepair";
        Brush wallOnSpawn{};
        wallOnSpawn.kind = BoxKind::Wall;
        wallOnSpawn.mn = {mod.spawnsT[0].x - 1.0f, 0.0f, mod.spawnsT[0].z - 1.0f};
        wallOnSpawn.mx = {mod.spawnsT[0].x + 1.0f, 3.0f, mod.spawnsT[0].z + 1.0f};
        mod.brushes.push_back(wallOnSpawn);
        const int contIdx = propModelIndex("shipping_container");
        if (contIdx >= 0) {
            MapProp c{};
            c.type = PropType::Model; c.variant = contIdx;
            c.x = mod.spawnsCT[0].x; c.y = 0.0f; c.z = mod.spawnsCT[0].z;
            mod.props.push_back(c);
        }
        CHECK(!validateLevel(mod).empty());

        // Editor save must automatically repair blocked spawns, pass AI audit, and delete stale .botbrain cache!
        const std::string brainPath = mapIntelPath("_test_ai_autorepair");
        {
            GameMap m0 = buildGameMap(mod);
            m0.nav = buildNavGrid(m0);
            learnMapTopology(m0);
            CHECK(saveMapIntel(m0, brainPath));
            // Geometry-hash guard: changing geometry invalidates loading the stale .botbrain!
            LevelData mod2 = mod;
            Brush extra{};
            extra.kind = BoxKind::Wall;
            extra.mn = {20.0f, 0.0f, 12.0f}; extra.mx = {22.0f, 3.0f, 14.0f};
            mod2.brushes.push_back(extra);
            GameMap m2 = buildGameMap(mod2);
            m2.nav = buildNavGrid(m2);
            learnMapTopology(m2);
            CHECK(!loadMapIntel(m2, brainPath));
        }
        LevelEditor ed;
        ed.setLevel(mod, "");
        CHECK(ed.save());
        CHECK(validateLevel(ed.level()).empty());
        CHECK(auditLevelAiPlayability(ed.level()).ok);
        CHECK(GetFileAttributesA(brainPath.c_str()) == INVALID_FILE_ATTRIBUTES);
        std::string delErr;
        deleteLevelFile(LevelEntry{ed.level().name, ed.path()}, &delErr);

        // Sealed dividing wall must be caught as unplayable for AI!
        LevelData sealed = makeStarterLevel();
        Brush sealWall{};
        sealWall.kind = BoxKind::Wall;
        sealWall.mn = {0.5f, 0.0f, 27.5f};
        sealWall.mx = {sealed.width - 0.5f, 4.0f, 28.5f};
        sealed.brushes.push_back(sealWall);
        AiPlayabilityReport srep = auditLevelAiPlayability(sealed);
        CHECK(!srep.ok);
        CHECK(!srep.teamAToTeamB);
    }

    // 3. Full audit across EVERY .lvl map in levels/: validation, AI nav reachability, colliders, callouts & live bots!
    const auto levels = listLevels();
    CHECK(levels.size() >= 9);
    const float dt = 1.0f / 64.0f;
    for (const LevelEntry& entry : levels) {
        if (entry.path.empty()) continue;
        LevelData L;
        std::string err;
        CHECK(loadLevelFile(entry.path, L, &err));
        const auto issues = validateLevel(L);
        if (!issues.empty())
            std::printf("    [%s] validateLevel issue: %s\n", entry.name.c_str(), issues[0].c_str());
        CHECK(issues.empty());

        const AiPlayabilityReport rep = auditLevelAiPlayability(L);
        if (!rep.ok) {
            std::printf("    [%s] AI audit FAILED: walkable=%d blockedT=%d blockedCT=%d T->CT=%d A=(%d,%d) B=(%d,%d) flag=%d ext=%d warn=%s\n",
                        entry.name.c_str(), rep.walkableCells, rep.blockedSpawnsT, rep.blockedSpawnsCT,
                        rep.teamAToTeamB, rep.teamAToSiteA, rep.teamBToSiteA, rep.teamAToSiteB, rep.teamBToSiteB,
                        rep.flagReachable, rep.extractReachable, rep.warnings.empty() ? "(none)" : rep.warnings[0].c_str());
        }
        CHECK(rep.ok);

        // Every placed solid prop must produce valid finite non-zero collider(s)
        for (const MapProp& p : L.props) {
            if (!propSolid(p)) continue;
            auto cols = propColliders(p);
            CHECK(!cols.empty());
            for (const MapBox& b : cols) {
                CHECK(b.maxX > b.minX && b.maxY > b.minY && b.maxZ > b.minZ);
            }
        }
        // Maps with authored callouts must parse real valid zones
        if (entry.name == "vp_comic_mall" || entry.name == "vp_dust2" || entry.name == "vp_de_train") {
            CHECK(L.callouts.size() >= 7);
        }

        // Live 3v3 AI-vs-AI match check (12s) verifying bots navigate cleanly without getting stuck
        setActiveMap(buildGameMap(L));
        const GameMap& gm = getGameMap();
        CHECK(!gm.intel.flankWaypoints.empty());
        GameState s = createVersusMatch(Objective::Points, 3, 777u, std::vector<VersusSlot>{});
        s.phase = Phase::Live;
        s.phaseTime = 300.0f;
        std::vector<Vec3> startP;
        for (const Player& p : s.players) startP.push_back(p.pos);
        float maxStuck = 0.0f;
        int shots = 0;
        for (int step = 0; step < 64 * 12; ++step) {
            tickMatch(s, dt, PlayerInput{});
            for (const Player& p : s.players) {
                if (p.alive) maxStuck = std::max(maxStuck, p.bot.stuckTimer);
            }
            for (const SimEvent& ev : s.events)
                if (ev.kind == SimEventKind::Shot) ++shots;
            s.events.clear();
        }
        int movers = 0;
        for (size_t i = 0; i < s.players.size(); ++i) {
            if (length(s.players[i].pos - startP[i]) > 3.0f) ++movers;
        }
        std::printf("    [%s] AI OK | boxes=%zu props=%zu callouts=%zu walkable=%d | 3v3 12s: movers=%d/6 shots=%d maxStuck=%.2fs\n",
                    entry.name.c_str(), gm.boxes.size(), gm.props.size(), gm.callouts.size(), rep.walkableCells, movers, shots, maxStuck);
        CHECK(movers >= 4);
        CHECK(maxStuck < 2.2f);
    }

    setActiveMap(makeDustyardMap());
}

static void testGunsmithPrecisionModels() {
    auto readAll = [](const std::string& p) -> std::string {
        std::ifstream f(p, std::ios::binary);
        if (!f) return {};
        return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    };
    auto fileExists = [](const std::string& p) -> bool {
        std::ifstream f(p, std::ios::binary);
        return f.good();
    };

    // 1. All 3 custom precision handguns exist, are distinct rigged PBR glTFs (not low-poly placeholders!),
    //    carry explicit muzzle_tip & rail_top rig markers, slide & magazine joints, and full Albedo/Normal/ORM maps.
    const char* customPistols[] = {"glock18", "p250", "deagle"};
    for (const char* slug : customPistols) {
        const std::string dir = std::string("models\\weapons\\models\\") + slug + "\\";
        const std::string gltf = readAll(dir + slug + ".gltf");
        CHECK(!gltf.empty());
        CHECK(fileExists(dir + slug + ".bin"));
        CHECK(gltf.find("\"slide\"") != std::string::npos);
        CHECK(gltf.find("\"magazine\"") != std::string::npos);
        CHECK(gltf.find("\"muzzle_tip\"") != std::string::npos);
        CHECK(gltf.find("\"rail_top\"") != std::string::npos);
        CHECK(gltf.find("normalTexture") != std::string::npos);
        CHECK(gltf.find("metallicRoughnessTexture") != std::string::npos);
        CHECK(fileExists(dir + "slide_metal_albedo.png"));
        CHECK(fileExists(dir + "slide_metal_normal.png"));
        CHECK(fileExists(dir + "slide_metal_orm.png"));
        CHECK(fileExists(dir + "slide_decal_albedo.png"));
        CHECK(fileExists(dir + "grip_stipple_normal.png"));
    }

    // 2. Restored Original Tactical M4 (suppressed, built-in holo & vertical foregrip) + Silver Strike Estoc (built-in tactical scope)
    {
        const std::string tdir = "models\\weapons\\models\\tacm4\\";
        const std::string tgltf = readAll(tdir + "tacm4.gltf");
        CHECK(!tgltf.empty() && fileExists(tdir + "tacm4.bin"));
        CHECK(tgltf.find("\"charging_handle\"") != std::string::npos);
        CHECK(tgltf.find("\"magazine\"") != std::string::npos);
        CHECK(tgltf.find("\"optic_rear\"") != std::string::npos);
        CHECK(tgltf.find("\"optic_front\"") != std::string::npos);
        CHECK(tgltf.find("\"optic_holo\"") != std::string::npos);
        CHECK(tgltf.find("tacm4_silencer") != std::string::npos);
        CHECK(tgltf.find("tacm4_holo") != std::string::npos);
        CHECK(tgltf.find("tacm4_foregrip") != std::string::npos);
        CHECK(getWeaponSpec(WeaponId::M4A1S).silenced);
        CHECK(fileExists(tdir + "tacm4_handguard_orm.png"));

        const std::string sdir = "models\\weapons\\models\\silver_strike\\";
        const std::string sgltf = readAll(sdir + "silver_strike.gltf");
        CHECK(!sgltf.empty() && fileExists(sdir + "silver_strike.bin"));
        CHECK(sgltf.find("\"charging_handle\"") != std::string::npos);
        CHECK(sgltf.find("\"magazine\"") != std::string::npos);
        CHECK(sgltf.find("\"optic_rear\"") != std::string::npos);
        CHECK(sgltf.find("\"optic_front\"") != std::string::npos);
        CHECK(sgltf.find("\"optic_lens_edge\"") != std::string::npos);
        CHECK(sgltf.find("silver_strike_lens_rear") != std::string::npos);
        CHECK(sgltf.find("silver_strike_lens_front") != std::string::npos);
        CHECK(getWeaponSpec(WeaponId::SilverStrike).silenced);
    }

    // 3. All 18 modular Gunsmith accessory glTFs (14 universal + 4 CV9-K custom attachments) & PBR maps.
    const char* attachSlugs[] = {
        "muzzle_comp",     "muzzle_flash",   "muzzle_supp",
        "under_vgrip",     "under_afg",      "under_peq15",
        "mag_fast",        "mag_ext",
        "optic_reflex",    "optic_micro_t2", "optic_acro",
        "optic_sro",       "optic_holo",     "optic_mag",
        "cv9k_muzzle_comp","cv9k_optic_rd1", "cv9k_foregrip", "cv9k_light_lumo",
    };
    for (const char* slug : attachSlugs) {
        const std::string base = std::string("models\\weapons\\attachments\\") + slug;
        const std::string gltf = readAll(base + ".gltf");
        CHECK(!gltf.empty());
        CHECK(fileExists(base + ".bin"));
        CHECK(gltf.find("\"POSITION\"") != std::string::npos);
        CHECK(gltf.find("normalTexture") != std::string::npos);
        CHECK(gltf.find("metallicRoughnessTexture") != std::string::npos);
    }
    // 4. Modular CV9-K base weapon (no welded attachments, mechanical folding/deploying BUIS, exact socket markers)
    {
        const std::string cv = readAll("models\\weapons\\models\\cv9k\\cv9k.gltf");
        CHECK(!cv.empty());
        CHECK(fileExists("models\\weapons\\models\\cv9k\\cv9k.bin"));
        CHECK(cv.find("\"charging_handle\"") != std::string::npos);
        CHECK(cv.find("\"magazine\"") != std::string::npos);
        CHECK(cv.find("\"muzzle_tip\"") != std::string::npos);
        CHECK(cv.find("\"rail_top\"") != std::string::npos);
        CHECK(cv.find("\"rail_under\"") != std::string::npos);
        CHECK(cv.find("folded_buis") != std::string::npos);
        CHECK(cv.find("ironsight") != std::string::npos);
        CHECK(cv.find("optic_rear") == std::string::npos); // VOSS RD-1 is separate in Gunsmith, not welded!
        const std::string rd1 = readAll("models\\weapons\\attachments\\cv9k_optic_rd1.gltf");
        CHECK(rd1.find("_lens_front") != std::string::npos);
        CHECK(rd1.find("_lens_rear") != std::string::npos);
        const std::string lumo = readAll("models\\weapons\\attachments\\cv9k_light_lumo.gltf");
        CHECK(lumo.find("_lens_front") != std::string::npos);
    }
    const char* texSets[] = {
        "anodized_black", "machined_steel", "fde_cerakote", "polymer_stipple",
        "cordura_wrap",   "rubber_armor",   "knurled_metal", "bronze_accent",
        "optic_lens",     "laser_emerald",
    };
    for (const char* ts : texSets) {
        const std::string pre = std::string("models\\weapons\\attachments\\textures\\") + ts;
        CHECK(fileExists(pre + "_albedo.png"));
        CHECK(fileExists(pre + "_normal.png"));
        CHECK(fileExists(pre + "_orm.png"));
    }
    // All 6 universal optic & small-sight models carry front & rear tinted AR lens glass materials for Renderer::drawLensGlass
    for (const char* opt : {"optic_reflex", "optic_micro_t2", "optic_acro", "optic_sro", "optic_holo", "optic_mag"}) {
        const std::string gltf = readAll(std::string("models\\weapons\\attachments\\") + opt + ".gltf");
        CHECK(gltf.find("att_lens_front") != std::string::npos);
        CHECK(gltf.find("att_lens_rear") != std::string::npos);
    }
    // Verify small-sight & combined underbarrel stat helpers
    for (uint8_t oi = 1; oi < kOpticAttachCount; ++oi) {
        WeaponAttachments wa;
        wa.optic = oi;
        CHECK(attachmentAdsSpeedMul(wa) >= 1.0f && attachmentSpreadMul(wa, true) <= 1.0f);
    }
    {
        WeaponAttachments combo;
        combo.underbarrel = 4; // Grip + Light/Laser
        CHECK(attachmentRecoilMul(combo) < 1.0f && attachmentSpreadMul(combo, false) < 1.0f);
    }
    std::printf("    Gunsmith precision assets verified: modular Tactical M4 + modular CV9-K + 3 handguns + 18 modular PBR accessories\n");
}

static void testQuixelSampleMap() {
    auto readAll = [](const std::string& p) -> std::string {
        std::ifstream f(p, std::ios::binary);
        if (!f) return {};
        return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    };
    auto fileExists = [](const std::string& p) -> bool {
        std::ifstream f(p, std::ios::binary);
        return f.good();
    };

    // 1. Verify Quixel Megascans 2K glTF asset & material extras (POM displacement, puddles, wind, subsurface, COLOR_0)
    const std::string dir = "models\\maps\\timber_yard\\game\\";
    const std::string gltf = readAll(dir + "timber_yard.gltf");
    CHECK(!gltf.empty());
    CHECK(fileExists(dir + "timber_yard.bin"));
    CHECK(gltf.find("\"lit\": true") != std::string::npos);
    CHECK(gltf.find("\"COLOR_0\"") != std::string::npos);
    CHECK(gltf.find("\"hasHeight\": true") != std::string::npos);
    CHECK(gltf.find("\"pomDepth\"") != std::string::npos);
    CHECK(gltf.find("\"puddleLevel\"") != std::string::npos);
    CHECK(gltf.find("\"windAmp\"") != std::string::npos);
    CHECK(gltf.find("\"subsurface\"") != std::string::npos);
    for (const char* qx : {"mud", "gravel", "concrete", "moss", "bark"}) {
        CHECK(fileExists(dir + "tex\\qx_" + qx + "_albedo.png"));
        CHECK(fileExists(dir + "tex\\qx_" + qx + "_normal.png"));
        CHECK(fileExists(dir + "tex\\qx_" + qx + "_ormh.png"));
    }

    // 2. Verify level loads cleanly, passes full AI reachability & solid collider coverage
    LevelData L{};
    CHECK(loadLevelFile("levels\\vp_timber_yard.lvl", L));
    CHECK(L.brushes.size() >= 40);
    CHECK(L.spawnsT.size() >= 8 && L.spawnsCT.size() >= 8);
    CHECK(L.callouts.size() >= 8);
    const AiPlayabilityReport rep = auditLevelAiPlayability(L);
    CHECK(rep.ok);
    CHECK(rep.walkableCells >= 5000);
    std::printf("    vp_timber_yard Quixel sample map verified: 5x2K Quixel sets + POM/puddles/wind + %zu colliders + %d walkable cells\n",
                L.brushes.size(), rep.walkableCells);
}

static void testCs2UpgradesSuite() {
    auto makeOpenTestMap = []() {
        GameMap m = makeDustyardMap();
        m.boxes.clear();
        m.ramps.clear();
        m.props.clear();
        return m;
    };
    // 1. CS2 3-tier grenade throws (overhand / medium lob / underhand), jump-throw inheritance & roll-to-rest smoke detonation.
    {
        GameMap open = makeOpenTestMap();
        setActiveMap(open);

        auto throwArc = [&](bool underhand, bool medium, Vec3 pVel) {
            Player p{};
            p.id = 1;
            p.alive = true;
            p.pos = {10.0f, 0.0f, 10.0f};
            p.vel = pVel;
            p.yaw = 0.0f;
            p.pitch = 0.28f;
            p.grenades = {WeaponId::HeGrenade};
            p.activeSlot = WeaponSlot::Grenade;
            auto pts = predictGrenadeTrajectory(open, p, underhand, medium);
            CHECK(pts.size() >= 4);
            return pts.back();
        };
        const Vec3 endOver = throwArc(false, false, {0.0f, 0.0f, 0.0f});
        const Vec3 endMed = throwArc(false, true, {0.0f, 0.0f, 0.0f});
        const Vec3 endUnder = throwArc(true, false, {0.0f, 0.0f, 0.0f});
        const Vec3 endJumpRun = throwArc(false, false, {0.0f, 4.5f, 5.5f});
        CHECK(endOver.z > endMed.z + 2.0f);
        CHECK(endMed.z > endUnder.z + 2.0f);
        CHECK(endJumpRun.z > endOver.z + 3.0f); // jump-throw + run inheritance goes noticeably farther

        // Live 3-tier throw & roll-to-rest smoke detonation (pops well before 3.6s safety fuse).
        GameState s = createMatch(Team::T, false, 77u);
        s.phase = Phase::Live;
        s.phaseTime = 120.0f;
        Player& p = human(s);
        benchEveryoneBut(s, p.id, -1);
        p.pos = p.prevPos = {10.0f, 0.0f, 10.0f};
        p.vel = {0.0f, 0.0f, 0.0f};
        p.yaw = 0.0f;
        p.pitch = -0.35f; // toss gently toward floor so smoke settles quickly
        p.grenades = {WeaponId::SmokeGrenade};
        p.activeSlot = WeaponSlot::Grenade;
        p.shootCooldown = 0.0f;
        PlayerInput in = idle(p);
        in.altFire = true; // underhand lob
        tickMatch(s, 1.0f / 64.0f, in);
        CHECK(s.grenades.size() == 1);
        in.altFire = false;
        bool poppedEarly = false;
        for (int t = 0; t < 64 * 2; ++t) { // within 2.0 s (< 3.6 s safety fuse)
            tickMatch(s, 1.0f / 64.0f, in);
            if (!s.smokes.empty()) {
                poppedEarly = true;
                break;
            }
        }
        CHECK(poppedEarly);
        setActiveMap(makeDustyardMap());
    }

    // 2. CS2 per-surface wallbang penetration (penDistMod/dmgRetention + fine thin-wall exit refinement).
    {
        const SurfacePhys spGlass = surfacePhys(SurfaceMat::Glass);
        const SurfacePhys spWood = surfacePhys(SurfaceMat::WoodCrate);
        const SurfacePhys spConc = surfacePhys(SurfaceMat::Concrete);
        CHECK(spGlass.penDistMod > spWood.penDistMod);
        CHECK(spWood.penDistMod > spConc.penDistMod);

        GameMap m = makeOpenTestMap();
        // Thin 6 cm concrete drywall partition between shooter and target -> fine 0.025m probe + binary exit penetrates!
        m.boxes.push_back({18.0f, 22.0f, 0.0f, 3.0f, 14.00f, 14.06f, BoxKind::Wall, SurfaceMat::Concrete});
        setActiveMap(m);
        GameState s = createMatch(Team::T, false, 78u);
        s.phase = Phase::Live;
        s.phaseTime = 120.0f;
        Player& p = human(s);
        Player* e = nullptr;
        for (auto& pl : s.players)
            if (pl.team != p.team) { e = &pl; break; }
        CHECK(e != nullptr);
        benchEveryoneBut(s, p.id, e->id);
        p.primary = WeaponId::Ak47;
        p.activeSlot = WeaponSlot::Primary;
        p.primaryMag = 30;
        p.shootCooldown = 0.0f;
        p.pos = p.prevPos = {20.0f, 0.0f, 10.0f};
        e->pos = e->prevPos = {20.0f, 0.0f, 16.0f};
        e->health = 100.0f;
        e->armor = 0.0f;
        PlayerInput in = idle(p);
        in.yaw = 0.0f;
        in.pitch = -0.02f;
        in.fire = true;
        tickMatch(s, 1.0f / 64.0f, in);
        CHECK(e->health < 100.0f); // penetrated thin 6 cm concrete wall!
        setActiveMap(makeDustyardMap());
    }

    // 3. CS2 crouch-spam fatigue curve + weapon-drop toss velocity inheritance.
    {
        GameMap open = makeOpenTestMap();
        setActiveMap(open);
        GameState s = createMatch(Team::T, false, 79u);
        s.phase = Phase::Live;
        s.phaseTime = 120.0f;
        Player& p = human(s);
        Player* farEnemy = nullptr;
        for (auto& pl : s.players)
            if (pl.team != p.team) { farEnemy = &pl; break; }
        CHECK(farEnemy != nullptr);
        benchEveryoneBut(s, p.id, farEnemy->id);
        farEnemy->pos = farEnemy->prevPos = {75.0f, 0.0f, 75.0f};
        p.pos = p.prevPos = {15.0f, 0.0f, 15.0f};
        p.vel = {0.0f, 0.0f, 0.0f};
        // Rapidly toggle crouch 6 times to engage exponential fatigue curve.
        PlayerInput in = idle(p);
        for (int cycle = 0; cycle < 6; ++cycle) {
            in.crouch = true;
            for (int t = 0; t < 3; ++t) tickMatch(s, 1.0f / 64.0f, in);
            in.crouch = false;
            for (int t = 0; t < 3; ++t) tickMatch(s, 1.0f / 64.0f, in);
        }
        CHECK(p.duckSpeed < 0.55f);

        // Running forward weapon drop inherits horizontal toss velocity!
        p.arsenal = false;
        p.primary = WeaponId::Ak47;
        p.activeSlot = WeaponSlot::Primary;
        p.vel = {0.0f, 0.0f, 0.0f};
        p.yaw = 0.0f;
        in = idle(p);
        in.drop = true;
        tickMatch(s, 1.0f / 64.0f, in);
        CHECK(!s.drops.empty());
        const float standDropVz = s.drops.empty() ? 0.0f : s.drops.back().vel.z;
        p.primary = WeaponId::Ak47;
        p.activeSlot = WeaponSlot::Primary;
        p.dropLatch = false;
        p.vel = {0.0f, 2.5f, 6.0f};
        tickMatch(s, 1.0f / 64.0f, in);
        CHECK(s.drops.size() >= 2);
        const float runDropVz = s.drops.size() >= 2 ? s.drops.back().vel.z : 0.0f;
        const float runDropVy = s.drops.size() >= 2 ? s.drops.back().vel.y : 0.0f;
        CHECK(runDropVz > standDropVz + 3.0f);
        CHECK(runDropVy > 2.2f);
        setActiveMap(makeDustyardMap());
    }

    // 4. CS2 Tactical AI: smoke return-fire, HE landing-zone evasion, sound-memory perception.
    {
        GameMap open = makeOpenTestMap();
        setActiveMap(open);
        GameState s = createMatch(Team::T, false, 80u);
        s.phase = Phase::Live;
        s.phaseTime = 120.0f;
        Player* tBot = nullptr;
        Player* ctBot = nullptr;
        for (auto& pl : s.players) {
            if (!pl.human && pl.team == Team::T && !tBot) tBot = &pl;
            if (!pl.human && pl.team == Team::CT && !ctBot) ctBot = &pl;
        }
        CHECK(tBot != nullptr && ctBot != nullptr);
        benchEveryoneBut(s, tBot->id, ctBot->id);
        tBot->pos = tBot->prevPos = {15.0f, 0.0f, 10.0f};
        ctBot->pos = ctBot->prevPos = {15.0f, 0.0f, 22.0f};
        ctBot->yaw = kPi; // facing T
        tBot->yaw = 0.0f;

        // Place volumetric smoke between them & verify sound memory + smoke return-fire perception.
        SmokeCloud sm{};
        sm.center = {15.0f, 0.0f, 16.0f};
        sm.radius = 3.8f;
        sm.ttl = sm.maxTtl = 12.0f;
        s.smokes.push_back(sm);
        tBot->primary = WeaponId::Ak47;
        tBot->activeSlot = WeaponSlot::Primary;
        tBot->primaryMag = 30;
        tBot->shootCooldown = 0.0f;
        tBot->muzzleAlertTimer = 0.55f;
        tickMatch(s, 1.0f / 64.0f, idle(human(s)));
        CHECK(ctBot->bot.soundMemTimer > 2.0f);
        CHECK(distXZ(ctBot->bot.soundMemPos, tBot->pos) < 1.5f);

        // Human shoots ctBot through smoke -> ctBot arms smokeReturnTimer & smokeReturnBurst!
        {
            Player& shooter = human(s);
            shooter.alive = true;
            shooter.team = Team::T;
            shooter.pos = shooter.prevPos = {15.0f, 0.0f, 8.5f};
            tBot->pos = tBot->prevPos = {12.0f, 0.0f, 10.0f};
            shooter.primary = WeaponId::Ak47;
            shooter.activeSlot = WeaponSlot::Primary;
            shooter.primaryMag = 30;
            shooter.shootCooldown = 0.0f;
            ctBot->health = 100.0f;
            ctBot->armor = 100.0f;
            PlayerInput sin = idle(shooter);
            sin.yaw = 0.0f;
            sin.pitch = -0.02f;
            sin.fire = true;
            tickMatch(s, 1.0f / 64.0f, sin);
            CHECK(ctBot->health < 100.0f);
            CHECK(ctBot->bot.smokeReturnTimer > 1.0f && ctBot->bot.smokeReturnBurst > 0);
            shooter.alive = false;
        }

        // HE grenade rolling straight toward ctBot -> ctBot sprints away from predicted landing zone!
        s.smokes.clear();
        ctBot->vel = {};
        ctBot->bot.evadeTimer = 0.0f;
        ActiveGrenade he{};
        he.id = 444;
        he.ownerId = tBot->id;
        he.type = WeaponId::HeGrenade;
        he.pos = {15.0f, 0.5f, 18.0f};
        he.vel = {0.0f, 0.0f, 6.0f};
        he.fuse = 0.85f;
        s.grenades.push_back(he);
        const Vec3 beforePos = ctBot->pos;
        for (int t = 0; t < 32; ++t) tickMatch(s, 1.0f / 64.0f, idle(human(s)));
        CHECK(distXZ(ctBot->pos, beforePos) > 0.6f);
        setActiveMap(makeDustyardMap());
    }

    // 5. Sub-tick shot timestamping (PlayerInput::shotSubtick) lossless wire-size round-trip.
    {
        PlayerInput a{};
        a.fire = true;
        a.yaw = 1.23f;
        a.pitch = -0.15f;
        for (float frac : {0.0f, 0.25f, 0.50f, 0.75f, 0.93f}) {
            a.shotSubtick = frac;
            net::Writer w;
            writeNetInput(w, a);
            CHECK(w.size() == 19); // zero wire-size bloat!
            net::Reader r(w.data(), w.size());
            PlayerInput b{};
            CHECK(readNetInput(r, b) && r.left() == 0);
            CHECK(std::fabs(b.shotSubtick - frac) < 0.08f);
        }
    }

    // 6. Multi-band wall sound transmission (Glass > Wood > Concrete) & dynamic AudioMixer ducking.
    {
        GameMap mGlass, mWood, mConc;
        mGlass.boxes.clear();
        mWood.boxes.clear();
        mConc.boxes.clear();
        mGlass.boxes.push_back({-5.0f, 5.0f, 0.0f, 4.0f, 4.0f, 4.2f, BoxKind::Wall, SurfaceMat::Glass});
        mWood.boxes.push_back({-5.0f, 5.0f, 0.0f, 4.0f, 4.0f, 4.2f, BoxKind::Wall, SurfaceMat::WoodCrate});
        mConc.boxes.push_back({-5.0f, 5.0f, 0.0f, 4.0f, 4.0f, 4.2f, BoxKind::Wall, SurfaceMat::Concrete});
        const Vec3 ear{0.0f, 1.5f, 0.0f};
        const Vec3 src{0.0f, 1.5f, 8.0f};
        const WallTransmission tGlass = soundTransmission(mGlass, ear, src);
        const WallTransmission tWood = soundTransmission(mWood, ear, src);
        const WallTransmission tConc = soundTransmission(mConc, ear, src);
        CHECK(tGlass.highCutHz > tWood.highCutHz);
        CHECK(tWood.highCutHz > tConc.highCutHz);
        CHECK(tGlass.lowGain > tConc.lowGain);

        // AudioMixer dynamic explosion ducking lowers simultaneous ambient bed RMS cleanly!
        AudioMixer mix;
        quietMixer(mix);
        SoundClip bed, boom;
        bed.rate = kAudioRate;
        bed.data.assign(4800, 0.35f);
        boom.rate = kAudioRate;
        boom.data.assign(2400, 0.0f); // silent trigger voice so output reflects pure ducked bed energy!
        VoiceDesc vpBed{};
        vpBed.clip = &bed;
        vpBed.gain = 0.6f;
        vpBed.duckable = true;
        vpBed.spatial = false;
        mix.play(vpBed);
        std::vector<float> dry = renderMix(mix, 0.04f);
        const float rmsNormal = rmsChannel(dry, 0, 0.005f, 0.035f);

        VoiceDesc vpTrig{};
        vpTrig.clip = &boom;
        vpTrig.gain = 1.0f;
        vpTrig.duckTrigger = 1.0f;
        vpTrig.spatial = false;
        mix.play(vpTrig);
        std::vector<float> ducked = renderMix(mix, 0.04f);
        const float rmsDucked = rmsChannel(ducked, 0, 0.005f, 0.035f);
        CHECK(rmsNormal > 0.05f && rmsDucked < rmsNormal * 0.72f);
    }

    std::printf("    CS2 upgrades suite verified: 3-tier grenades, wallbang, crouch/drop, AI smoke/HE/sound, sub-tick, wall transmission & ducking\n");
}

static void testOptions345UpgradesSuite() {
    // 1. Physical shell-casing surface clink audio synthesis (metal/concrete bright ring > dirt dull tap + shotgun hull).
    {
        AudioMixer mMet, mDirt, mShot;
        quietMixer(mMet);
        quietMixer(mDirt);
        quietMixer(mShot);
        VoiceDesc vm{}, vd{}, vs{};
        vm.synth = shellClinkVoice(SurfMetal, false, 101u, 1.0f);
        vd.synth = shellClinkVoice(SurfDirt, false, 101u, 1.0f);
        vs.synth = shellClinkVoice(SurfConcrete, true, 101u, 1.0f);
        vm.gain = vd.gain = vs.gain = 0.8f;
        mMet.play(vm);
        mDirt.play(vd);
        mShot.play(vs);
        const auto bufMet = renderMix(mMet, 0.14f);
        const auto bufDirt = renderMix(mDirt, 0.14f);
        const auto bufShot = renderMix(mShot, 0.14f);
        const float rmsMet = rmsChannel(bufMet, 0, 0.0f, 0.12f);
        const float rmsDirt = rmsChannel(bufDirt, 0, 0.0f, 0.12f);
        const float rmsShot = rmsChannel(bufShot, 0, 0.0f, 0.12f);
        const float brMet = brightness(bufMet, 0, 0.0f, 0.10f);
        const float brDirt = brightness(bufDirt, 0, 0.0f, 0.10f);
        CHECK(rmsMet > 0.02f && rmsDirt > 0.005f && rmsShot > 0.01f);
        CHECK(brMet > brDirt * 1.4f); // brass on steel rings much brighter than brass on dirt!
    }

    // 2. Post-match 2D Tactical Minimap Replay telemetry log (frame recording, kill/nade marks & interpolation).
    {
        GameMap m = makeDustyardMap();
        m.boxes.clear();
        m.ramps.clear();
        m.props.clear();
        setActiveMap(m);
        GameState s = createMatch(Team::T, false, 901u);
        s.phase = Phase::Live;
        s.phaseTime = 120.0f;
        Player& p = human(s);
        Player* e = nullptr;
        for (auto& pl : s.players)
            if (pl.team != p.team) { e = &pl; break; }
        CHECK(e != nullptr);
        benchEveryoneBut(s, p.id, e->id);
        p.pos = p.prevPos = {10.0f, 0.0f, 10.0f};
        e->pos = e->prevPos = {20.0f, 0.0f, 20.0f};
        PlayerInput in = idle(p);
        in.forward = 1.0f;
        // Run 1.2 s so at least 3 replay frames (0.0, 0.5, 1.0 s) are captured!
        for (int t = 0; t < 80; ++t) tickMatch(s, 1.0f / 64.0f, in);
        CHECK(s.replayLog.frames.size() >= 3);
        CHECK(s.replayLog.duration >= 0.9f);
        // Interpolate mid-way between frame 0 and frame 1!
        const float tMid = 0.5f * (s.replayLog.frames[0].time + s.replayLog.frames[1].time);
        std::vector<GameState::MatchReplayLog::PlayerSample> interp;
        CHECK(sampleMatchReplay(s.replayLog, tMid, interp));
        CHECK(!interp.empty());
        // Verify grenade detonation & kill recording into replayLog.
        ActiveGrenade g{};
        g.id = 777;
        g.ownerId = p.id;
        g.type = WeaponId::SmokeGrenade;
        g.pos = {15.0f, 0.2f, 15.0f};
        g.fuse = 0.01f;
        s.grenades.push_back(g);
        tickMatch(s, 1.0f / 64.0f, idle(p));
        CHECK(!s.replayLog.nades.empty() && s.replayLog.nades.back().type == WeaponId::SmokeGrenade);
        setActiveMap(makeDustyardMap());
    }

    // 3. In-game .glb Weapon Calibration overrides: clamping, save/load round-trip & factory reset.
    {
        WeaponCalibration c{};
        c.scale = 1.12f;
        c.gripOff = {0.004f, -0.006f, 0.010f};
        c.muzzleOff = {0.0f, 0.005f, 0.035f};
        c.scopeOff = {-0.002f, 0.008f, -0.014f};
        setWeaponCalibration(WeaponId::SilverStrike, c);
        const WeaponCalibration& got = weaponCalibration(WeaponId::SilverStrike);
        CHECK(got.active);
        CHECK(std::fabs(got.scale - 1.12f) < 1e-4f);
        CHECK(std::fabs(got.scopeOff.y - 0.008f) < 1e-4f);

        const std::string tmpPath = "tmp_weapon_cal_test.txt";
        CHECK(saveWeaponCalibrations(tmpPath));
        resetWeaponCalibration(WeaponId::SilverStrike);
        CHECK(!weaponCalibration(WeaponId::SilverStrike).active);
        CHECK(loadWeaponCalibrations(tmpPath));
        const WeaponCalibration& loaded = weaponCalibration(WeaponId::SilverStrike);
        CHECK(loaded.active && std::fabs(loaded.scale - 1.12f) < 1e-4f &&
              std::fabs(loaded.gripOff.z - 0.010f) < 1e-4f && std::fabs(loaded.muzzleOff.z - 0.035f) < 1e-4f &&
              std::fabs(loaded.scopeOff.z + 0.014f) < 1e-4f);
        resetWeaponCalibration(WeaponId::SilverStrike);
        DeleteFileA(tmpPath.c_str());
    }

    // 4. Out-of-bullets auto-pickup: walking/running over a loaded dropped gun swaps automatically when empty.
    {
        GameMap m = makeDustyardMap();
        m.boxes.clear();
        m.ramps.clear();
        m.props.clear();
        setActiveMap(m);
        GameState s = createMatch(Team::T, false, 902u);
        s.phase = Phase::Live;
        s.phaseTime = 120.0f;
        Player& p = human(s);
        Player* e = nullptr;
        for (auto& pl : s.players)
            if (pl.team != p.team) { e = &pl; break; }
        CHECK(e != nullptr);
        benchEveryoneBut(s, p.id, e->id);
        e->pos = e->prevPos = {75.0f, 0.0f, 75.0f};
        p.pos = p.prevPos = {15.0f, 0.0f, 15.0f};
        p.primary = WeaponId::M4A1S;
        p.primaryMag = 15;
        p.primaryReserve = 30;
        p.activeSlot = WeaponSlot::Primary;

        // 4a. Player WITH ammo walking over another loaded rifle keeps their own rifle.
        DroppedItem loadedAk{};
        loadedAk.id = s.nextEntityId++;
        loadedAk.weapon = WeaponId::Ak47;
        loadedAk.mag = 24;
        loadedAk.reserve = 60;
        loadedAk.pos = {15.3f, 0.14f, 15.0f};
        loadedAk.pickupCooldown = 0.0f;
        s.drops.push_back(loadedAk);
        tickMatch(s, 1.0f / 64.0f, idle(p));
        CHECK(p.primary == WeaponId::M4A1S);
        CHECK(s.drops.size() == 1);

        // 4b. Out of bullets walking over an EMPTY dropped rifle does NOT swap.
        p.primaryMag = 0;
        p.primaryReserve = 0;
        s.drops[0].mag = 0;
        s.drops[0].reserve = 0;
        tickMatch(s, 1.0f / 64.0f, idle(p));
        CHECK(p.primary == WeaponId::M4A1S);

        // 4c. Out of bullets walking/running over a LOADED dropped rifle automatically picks it up!
        s.drops[0].mag = 24;
        s.drops[0].reserve = 60;
        s.events.clear();
        tickMatch(s, 1.0f / 64.0f, idle(p));
        CHECK(p.primary == WeaponId::Ak47 && p.primaryMag == 24 && p.primaryReserve == 60);
        CHECK(p.activeSlot == WeaponSlot::Primary);
        bool hadLootEvt = false;
        for (const auto& ev : s.events)
            if (ev.kind == SimEventKind::LootPickup && ev.sourceId == p.id) hadLootEvt = true;
        CHECK(hadLootEvt);
        // Old empty M4A1-S was left on the floor with 0 ammo.
        bool oldEmptyOnFloor = false;
        for (const auto& d : s.drops)
            if (d.weapon == WeaponId::M4A1S && d.mag == 0 && d.reserve == 0) oldEmptyOnFloor = true;
        CHECK(oldEmptyOnFloor);

        // 4d. Out of bullets in BOTH primary & secondary walking over a loaded pistol picks it up and draws it!
        s.drops.clear();
        p.primaryMag = 0;
        p.primaryReserve = 0;
        p.secondary = WeaponId::UspS;
        p.secondaryMag = 0;
        p.secondaryReserve = 0;
        p.activeSlot = WeaponSlot::Primary;
        DroppedItem loadedDeagle{};
        loadedDeagle.id = s.nextEntityId++;
        loadedDeagle.weapon = WeaponId::Deagle;
        loadedDeagle.mag = 7;
        loadedDeagle.reserve = 28;
        loadedDeagle.pos = {15.2f, 0.14f, 15.0f};
        loadedDeagle.pickupCooldown = 0.0f;
        s.drops.push_back(loadedDeagle);
        tickMatch(s, 1.0f / 64.0f, idle(p));
        CHECK(p.secondary == WeaponId::Deagle && p.secondaryMag == 7 && p.secondaryReserve == 28);
        CHECK(p.activeSlot == WeaponSlot::Secondary);
        setActiveMap(makeDustyardMap());
    }

    std::printf("    Options 3/4/5 upgrades verified: shell-clink audio, 2D match replay log/interpolation, GLB weapon calibration & empty-gun auto-pickup\n");
}

static void testShootThroughGlassWindowsSuite() {
    // 1. Visual LOS sees through multiple intact glass windows; physical raycast still hits them.
    {
        GameMap m = makeDustyardMap();
        m.boxes.clear();
        m.ramps.clear();
        m.props.clear();
        // Two consecutive intact glass windows at z=14 and z=18 between shooter (z=10) and enemy (z=22).
        m.boxes.push_back({8.0f, 12.0f, 0.9f, 2.4f, 13.97f, 14.03f, BoxKind::Wall, SurfaceMat::Glass});
        m.boxes.push_back({8.0f, 12.0f, 0.9f, 2.4f, 17.97f, 18.03f, BoxKind::Wall, SurfaceMat::Glass});
        // Solid concrete wall off to the side at x=20..24, z=14 for control check.
        m.boxes.push_back({20.0f, 24.0f, 0.0f, 3.0f, 13.8f, 14.2f, BoxKind::Wall, SurfaceMat::Concrete});
        setActiveMap(m);

        const GameMap& gm = getGameMap();
        CHECK(wallBetween(gm, {10.0f, 1.5f, 10.0f}, {10.0f, 1.5f, 22.0f}, false));  // physical ray hits glass
        CHECK(!wallBetween(gm, {10.0f, 1.5f, 10.0f}, {10.0f, 1.5f, 22.0f}, true));  // visual LOS passes through both panes!
        CHECK(wallBetween(gm, {22.0f, 1.5f, 10.0f}, {22.0f, 1.5f, 22.0f}, true));   // visual LOS still blocked by concrete!

        // 2. Single bullet through TWO consecutive intact glass windows shatters BOTH, extends tracer past glass, and hits enemy behind!
        GameState s = liveMatch();
        Player& p = human(s);
        Player& e = firstEnemy(s);
        parkEveryoneElse(s, p.id, e.id);
        p.pos = {10.0f, 0.0f, 10.0f};
        e.pos = {10.0f, 0.0f, 22.0f};
        e.health = 100.0f;
        e.armor = 0.0f;
        p.primary = WeaponId::M4A4;
        p.primaryMag = 30;
        p.activeSlot = WeaponSlot::Primary;

        // First tick without firing: human spots enemy on radar through BOTH unbroken glass panes!
        PlayerInput look = idle(p);
        look.yaw = 0.0f;
        look.pitch = pitchTo(p, e, 1.25f);
        e.spottedTimer = 0.0f;
        tickMatch(s, 1.0f / 64.0f, look);
        CHECK(e.spottedTimer > 0.5f);

        // Now fire 1 round straight through both panes at the enemy behind them.
        look.fire = true;
        tickMatch(s, 1.0f / 64.0f, look);
        CHECK(getGameMap().boxes[0].broken);
        CHECK(getGameMap().boxes[1].broken);
        CHECK(e.health < 100.0f);
        int glassImpacts = 0;
        float tracerEndZ = 0.0f;
        for (const SimEvent& ev : s.events) {
            if (ev.kind == SimEventKind::BulletImpact && !ev.flag && ev.mat == static_cast<uint8_t>(SurfaceMat::Glass))
                ++glassImpacts;
            if (ev.kind == SimEventKind::Shot) tracerEndZ = ev.endPos.z;
        }
        CHECK(glassImpacts == 2);
        CHECK(tracerEndZ > 21.0f); // tracer streaks past both shattered windows to the enemy at z=22!

        // 3. Round reset restores shattered glass intact; knife slash shatters glass cleanly.
        resetActiveMapBroken();
        CHECK(!getGameMap().boxes[0].broken && !getGameMap().boxes[1].broken);
        p.pos = {10.0f, 0.0f, 12.6f}; // within 1.4m knife reach of window at z=14
        p.activeSlot = WeaponSlot::Knife;
        p.shootCooldown = 0.0f;
        p.fireLatch = false;
        PlayerInput slash = idle(p);
        slash.yaw = 0.0f;
        slash.pitch = 0.0f;
        slash.fire = true;
        tickMatch(s, 1.0f / 64.0f, slash);
        CHECK(getGameMap().boxes[0].broken);

        // 4. Fast thrown grenade smashes straight through intact glass window instead of bouncing back!
        resetActiveMapBroken();
        CHECK(!getGameMap().boxes[0].broken);
        p.pos = {10.0f, 0.0f, 11.5f};
        p.grenades = {WeaponId::HeGrenade};
        p.activeGrenadeIdx = 0;
        p.activeSlot = WeaponSlot::Grenade;
        p.shootCooldown = 0.0f;
        p.fireLatch = false;
        PlayerInput toss = idle(p);
        toss.yaw = 0.0f;
        toss.pitch = 0.02f;
        toss.fire = true;
        tickMatch(s, 1.0f / 64.0f, toss);
        CHECK(!s.grenades.empty());
        bool passedThroughGlass = false;
        for (int i = 0; i < 40; ++i) {
            tickMatch(s, 1.0f / 64.0f, idle(p));
            if (!s.grenades.empty() && s.grenades[0].pos.z > 15.0f) {
                passedThroughGlass = true;
                break;
            }
        }
        CHECK(getGameMap().boxes[0].broken);
        CHECK(passedThroughGlass);

        // 5. Shotgun blast through intact glass shatters it and connects pellets onto the enemy behind.
        resetActiveMapBroken();
        p.pos = {10.0f, 0.0f, 11.5f};
        e.pos = {10.0f, 0.0f, 16.5f};
        e.health = 100.0f;
        e.armor = 0.0f;
        p.primary = WeaponId::Nova;
        p.primaryMag = 8;
        p.activeSlot = WeaponSlot::Primary;
        p.shootCooldown = 0.0f;
        p.fireLatch = false;
        PlayerInput blast = idle(p);
        blast.yaw = 0.0f;
        blast.pitch = pitchTo(p, e, 1.25f);
        blast.fire = true;
        tickMatch(s, 1.0f / 64.0f, blast);
        CHECK(getGameMap().boxes[0].broken);
        CHECK(e.health < 75.0f);
    }

    // 6. Real playable maps (vp_dustyard & vp_downtown) include shootable SurfaceMat::Glass windows!
    {
        GameMap dy = makeDustyardMap();
        int dyGlass = 0;
        for (const MapBox& b : dy.boxes)
            if (b.mat == SurfaceMat::Glass) ++dyGlass;
        CHECK(dyGlass >= 1);

        LevelData dt;
        std::string err;
        CHECK(loadLevelFile(levelsDirectory() + "vp_downtown.lvl", dt, &err));
        int dtGlass = 0;
        for (const Brush& br : dt.brushes)
            if (br.mat == SurfaceMat::Glass) ++dtGlass;
        CHECK(dtGlass >= 20);
        setActiveMap(dy);
    }

    // 7. Realistic 3-phase glass shatter audio synthesis: crack/modes (0), mid-air shard cascade (1), floor tinkle (2).
    {
        for (int phase = 0; phase < 3; ++phase) {
            AudioVoice gv = glassShatterVoice(phase, 0xCAFE1234u + static_cast<uint32_t>(phase * 97), 0.85f);
            CHECK(gv.kind == 16 && gv.variant == phase && gv.dur >= 0.25f);
            AudioMixer mx;
            mx.setVolumes(1.0f, 1.0f, 1.0f, false);
            VoiceDesc vd;
            vd.synth = gv;
            mx.play(vd);
            std::vector<float> pcm(44100 * 2, 0.0f);
            mx.render(pcm.data(), 22050);
            float peak = 0.0f;
            for (float v : pcm) peak = std::max(peak, std::fabs(v));
            CHECK(peak > 0.05f && peak <= 1.25f);
        }
    }

    std::printf("    Shoot-through glass windows verified: multi-pane ballistics/tracers, visual LOS, shotgun, grenade smash, knife break, 3-phase shatter audio & Downtown/Dustyard panes\n");
}

static void testMilestoneACs2PhysicsSuite() {
    // 1) Two-stage tap-vs-spray recovery & crouch-Deagle massive recovery speedup.
    const float akTap = getWeaponRecoveryTime(WeaponId::Ak47, false, 1);
    const float akSpray = getWeaponRecoveryTime(WeaponId::Ak47, false, 6);
    const float akCrouch = getWeaponRecoveryTime(WeaponId::Ak47, true, 1);
    CHECK(akTap < akSpray);
    CHECK(akCrouch < akTap);
    const float deagleStand = getWeaponRecoveryTime(WeaponId::Deagle, false, 1);
    const float deagleCrouch = getWeaponRecoveryTime(WeaponId::Deagle, true, 1);
    CHECK(deagleCrouch < deagleStand * 0.65f);

    // 2) Jump-apex sqrt(|vel.y|) air accuracy curve & 34% runSpeed counter-strafe sweet spot.
    setActiveMap(makeDustyardMap());
    Player p;
    p.human = true;
    p.alive = true;
    p.primary = WeaponId::Ak47;
    p.activeSlot = WeaponSlot::Primary;
    p.grounded = true;
    p.speed = 0.0f;
    const float akStand = computeWeaponSpread(p);
    p.speed = getWeaponSpec(WeaponId::Ak47).runSpeed * 0.30f; // inside 34% counter-strafe deadzone
    const float akSlowPeek = computeWeaponSpread(p);
    CHECK(std::fabs(akSlowPeek - akStand) < 1e-5f);
    p.speed = getWeaponSpec(WeaponId::Ak47).runSpeed * 0.90f;
    const float akRun = computeWeaponSpread(p);
    CHECK(akRun > akStand + 0.01f);

    p.grounded = false;
    p.speed = 0.0f;
    p.vel = {0.0f, 0.05f, 0.0f}; // right at peak jump apex
    const float akApex = computeWeaponSpread(p);
    p.vel = {0.0f, -5.5f, 0.0f}; // falling fast
    const float akFall = computeWeaponSpread(p);
    CHECK(akApex < akFall * 0.65f);

    // 3) Continuous fractional recoilIndex decay (no binary cliff) & sub-0.04 m/s stop snap.
    GameState st = createMatch(Team::T, 7, 4123u);
    st.phase = Phase::Live;
    st.pauseBots = true;
    Player* me = humanPlayer(st);
    CHECK(me != nullptr);
    me->primary = WeaponId::Ak47;
    me->primaryMag = 30;
    me->primaryReserve = 90;
    me->activeSlot = WeaponSlot::Primary;
    me->pos = {18.0f, 0.0f, 18.0f};
    me->vel = {0.025f, 0.0f, 0.0f};
    me->grounded = true;
    PlayerInput idle{};
    idle.yaw = me->yaw;
    idle.pitch = 0.0f;
    tickMatch(st, 1.0f / 64.0f, idle);
    CHECK(std::hypot(me->vel.x, me->vel.z) == 0.0f);

    // Fire 5 shots and verify recoilIndex climbs to 5 and then decays smoothly (fractional intermediate value) after hold.
    PlayerInput fire{};
    fire.yaw = me->yaw;
    fire.pitch = 0.0f;
    fire.fire = true;
    for (int t = 0; t < 40 && me->recoilShots < 5; ++t) {
        tickMatch(st, 1.0f / 64.0f, fire);
        st.events.clear();
    }
    CHECK(me->recoilShots >= 4);
    const float idxPeak = me->recoilIndex;
    // Wait past cycleTime + 1/64s hold + ~0.18s continuous decay: should decay smoothly between 0 and idxPeak.
    for (int t = 0; t < 18; ++t) {
        tickMatch(st, 1.0f / 64.0f, idle);
        st.events.clear();
    }
    CHECK(me->recoilIndex > 0.1f && me->recoilIndex < idxPeak * 0.85f);
    for (int t = 0; t < 90; ++t) {
        tickMatch(st, 1.0f / 64.0f, idle);
        st.events.clear();
    }
    CHECK(me->recoilIndex == 0.0f && me->recoilShots == 0);

    // 4) Weapon-weighted tagging & armored vs unarmored aim-punch flinch.
    CHECK(getWeaponTagging(WeaponId::Ak47, false) > getWeaponTagging(WeaponId::Ak47, true));
    CHECK(getWeaponTagging(WeaponId::Awp, false) > getWeaponTagging(WeaponId::Glock18, false));

    // 5) Sub-tick flick angle capture: even if in.yaw is facing away, hasShotAngles fires along shotYaw!
    Player* target = nullptr;
    for (Player& pl : st.players) {
        if (pl.team != me->team && pl.alive) { target = &pl; break; }
    }
    CHECK(target != nullptr);
    me->pos = {18.0f, 0.0f, 18.0f};
    me->vel = {};
    me->shootCooldown = 0.0f;
    me->fireInaccuracy = 0.0f;
    me->aimPunchPitch = me->aimPunchYaw = 0.0f;
    target->pos = {18.0f, 0.0f, 26.0f};
    target->vel = {};
    target->health = 100.0f;
    target->armor = 0.0f;
    target->helmet = false;
    PlayerInput flick{};
    flick.yaw = kPi * 0.5f;   // camera moved away after click
    flick.pitch = 0.0f;
    flick.fire = true;
    flick.hasShotAngles = true;
    flick.shotYaw = 0.0f;     // exact click aimed straight at target (+Z)
    flick.shotPitch = 0.0f;
    tickMatch(st, 1.0f / 64.0f, flick);
    CHECK(target->health < 100.0f);
    CHECK(target->aimPunchPitch > 0.01f); // unarmored hit applies aim-punch flinch

    std::printf("    Milestone A CS2 physics verified: 2-stage recovery, jump-apex air curve, 34%% deadzone, continuous recoilIndex, tagging/aim-punch & sub-tick flick angles\n");
}

static void testMilestoneBRealisticBotsAndPracticeSuite() {
    // 1) Per-bot personality profiles & 4-tier skill scaling.
    const BotProfile pEasy = getBotProfile(1, 0);
    const BotProfile pNorm = getBotProfile(1, 1);
    const BotProfile pHard = getBotProfile(1, 2);
    const BotProfile pSpec = getBotProfile(1, 3);
    CHECK(pEasy.attackDelay > pNorm.attackDelay && pNorm.attackDelay > pHard.attackDelay && pHard.attackDelay > pSpec.attackDelay);
    CHECK(pEasy.aimFocusInitRad > pSpec.aimFocusInitRad * 3.0f);
    CHECK(pEasy.aimFocusDecay > pSpec.aimFocusDecay);
    CHECK(pSpec.crouchChance > pEasy.crouchChance);
    const BotProfile pEntry = getBotProfile(0, 2);
    const BotProfile pAnchor = getBotProfile(1, 2);
    CHECK(std::strcmp(pEntry.archetype, pAnchor.archetype) != 0);
    CHECK(pEntry.aggression > pAnchor.aggression);

    // 2) Shrinking Aim Focus Cone + ShortTermAttackMemory (0.7s) + LongTermMemory (10s).
    GameMap open{};
    open.name = "open_bot_test";
    open.width = 36.0f;
    open.depth = 36.0f;
    open.spawnsT = {{15.0f, 0.0f, 6.0f, 0.0f}};
    open.spawnsCT = {{15.0f, 0.0f, 30.0f, kPi}};
    open.sites[0] = {'A', 10.0f, 0.0f, 24.0f, 3.0f};
    open.sites[1] = {'B', 26.0f, 0.0f, 24.0f, 3.0f};
    buildNavGrid(open);
    setActiveMap(open);
    GameState st = createMatch(Team::T, 7, 5123u);
    st.phase = Phase::Live;
    st.botSkill = 1; // Veteran
    Player* me = humanPlayer(st);
    Player* ctBot = nullptr;
    for (Player& pl : st.players) {
        if (!pl.human && pl.team == Team::CT) { ctBot = &pl; break; }
    }
    CHECK(me != nullptr && ctBot != nullptr);
    benchEveryoneBut(st, me->id, ctBot->id);
    me->pos = me->prevPos = {15.0f, 0.0f, 10.0f};
    ctBot->pos = ctBot->prevPos = {15.0f, 0.0f, 24.0f};
    ctBot->yaw = ctBot->prevYaw = kPi; // facing me
    ctBot->pitch = 0.0f;
    const BotProfile ctProf = getBotProfile(ctBot->id, st.botSkill);
    st.enemyHoldFire = true; // observe pure tracking & focus cone convergence without killing me
    for (int t = 0; t < 75; ++t) {
        tickMatch(st, 1.0f / 64.0f, idle(*me));
        st.events.clear();
    }
    CHECK(ctBot->bot.aimFocusRad < ctProf.aimFocusInitRad * 0.72f);
    CHECK(ctBot->bot.shortTermAttackMem > 0.50f);
    CHECK(ctBot->bot.longTermMemTimer > 9.0f);

    // 3) Two-tier acoustic perception: bot hears nearby enemy reload even facing away!
    ctBot->bot.soundMemTimer = 0.0f;
    ctBot->bot.soundMemPriority = 0.0f;
    ctBot->bot.longTermMemTimer = 0.0f;
    ctBot->yaw = ctBot->prevYaw = 0.0f; // facing away from me
    me->pos = me->prevPos = {15.0f, 0.0f, 18.0f};
    me->primary = WeaponId::Ak47;
    me->activeSlot = WeaponSlot::Primary;
    me->primaryMag = 10;
    me->primaryReserve = 60;
    PlayerInput relIn = idle(*me);
    relIn.reload = true;
    tickMatch(st, 1.0f / 64.0f, relIn);
    tickMatch(st, 1.0f / 64.0f, idle(*me));
    CHECK(ctBot->bot.soundMemTimer > 2.5f);
    CHECK(ctBot->bot.longTermMemTimer > 9.0f);

    // 4) Practice Mode: 3D impact recording, live accuracy/HS%/kills stats, unlimited fast warmup respawn.
    GameState pr = createVersusMatch(Objective::Points, 3, 6234u);
    enablePracticeMode(pr);
    pr.phase = Phase::Live;
    Player* pMe = humanPlayer(pr);
    Player* pBot = nullptr;
    for (Player& pl : pr.players) {
        if (!pl.human && pl.team != pMe->team) { pBot = &pl; break; }
    }
    CHECK(pMe != nullptr && pBot != nullptr);
    benchEveryoneBut(pr, pMe->id, pBot->id);
    pMe->pos = pMe->prevPos = {15.0f, 0.0f, 10.0f};
    pBot->pos = pBot->prevPos = {15.0f, 0.0f, 18.0f};
    pBot->respawnsLeft = 0; // even with 0 normal respawns, Practice warmup respawns fast!
    pBot->health = 10.0f;
    pBot->armor = 0.0f;
    pMe->primary = WeaponId::Ak47;
    pMe->primaryMag = 30;
    pMe->activeSlot = WeaponSlot::Primary;
    pMe->shootCooldown = 0.0f;
    PlayerInput shot = idle(*pMe);
    shot.yaw = 0.0f;
    shot.pitch = -0.02f;
    shot.fire = true;
    tickMatch(pr, 1.0f / 64.0f, shot);
    CHECK(pr.practice.shotsFired >= 1);
    CHECK(pr.practice.shotsHit >= 1);
    CHECK(pr.practice.kills >= 1);
    CHECK(!pr.practice.impacts.empty());
    CHECK(!pBot->alive && pBot->respawnTimer > 0.0f && pBot->respawnTimer <= 2.0f && !pBot->outOfLives);

    setActiveMap(makeDustyardMap());
    std::printf("    Milestone B realistic bots & Practice mode verified: 5 archetypes, 4-tier skill curves, shrinking focus cone, reload acoustics, 3D impacts & fast warmup respawn\n");
}

int main(int argc, char** argv) {
    struct Test {
        const char* name;
        std::function<void()> fn;
    };
    std::vector<Test> tests = {
        {"spawns and bombsites are walkable", testMapWalkable},
        {"navigation reaches both bombsites from both spawns", testNavReachesBothSites},
        {"walls stop a sprint", testWallsStopSprint},
        {"running and jumping ruin accuracy", testRunningIsInaccurate},
        {"AK-47 headshot kills a helmeted target", testAkHeadshotKillsHelmetedTarget},
        {"armor soaks body shots", testArmorSoaksBodyShots},
        {"hit groups: stomach > chest > legs, legs bypass kevlar", testHitGroups},
        {"crouch blends over ~0.2 s", testDuckTransition},
        {"jump stamina and crouch-jump", testJumpStaminaAndCrouchJump},
        {"air strafing gains speed, holding W does not", testAirStrafeGainsSpeed},
        {"walls stop bullets", testWallStopsBullet},
        {"scoped AWP one-shots an armored body", testScopedAwpOneShotsBody},
        {"user guns: M4 (irons), custom AR-15 (ACOG), Tactical M4 and Fennec (holo), MP7 (irons), sniper (scope), pistol; parts, sights, maps", testUserGunsArsenal},
        {"hip fire goes along the lowered crosshair (centred hold), aiming down sights to the middle", testHipAimDrop},
        {"weapon switching: the new weapon is ready after kWeaponSwitchTime", testQuickWeaponSwitch},
        {"image wraps: wrap skin numbers, coats and finish roughness", testWrapSkins},
        {"spray climbs then recovers", testSprayClimbs},
        {"planting outside a bombsite does nothing", testPlantOutsideSiteFails},
        {"plant and detonate on both sites", testPlantAndDetonate},
        {"defuse with kit", testDefuseWithKit},
        {"time running out awards CT", testTimeRunsOutForCT},
        {"death strips loadout and drops the gun", testDeathStripsLoadoutAndDropsGun},
        {"loss bonus ladder 1900..3400", testEconomyLossBonusLadder},
        {"buy window, buy zone, team restrictions, sellback", testBuyWindowAndZone},
        {"halftime swaps sides and resets", testHalftimeSwap},
        {"smoke blocks sight lines", testSmokeBlocksSight},
        {"HE grenade damages nearby enemy", testHeGrenadeDamages},
        {"full bot match finishes sanely", testFullBotMatchFinishes},
        {"bot matches are roughly side-balanced", testSideBalance},
        {"free arsenal: standard kit (rifle, pistol, knife, HE, smoke), free loadout any time, pick kept after death", testFreeArsenal},
        {"sprint and walk: Shift sprints, walk by default, gun down while sprinting, bots sprint, grenade stops", testSprintAndWalk},
        {"weapon skins: factory first, names read back, colours in range, cosmetic per player", testWeaponSkins},
        {"rifle red dot: right click toggles ADS and tightens spread", testRedDotAimDownSights},
        {"level files save and load losslessly; validation", testLevelFileRoundTrip},
        {"stairs are climbable step by step and solid from the side", testStairsAreClimbableAndSolid},
        {"editor places a box and a room; undo / redo", testEditorPlacesAndUndoes},
        {"editor roads join where they cross: one surface, sidewalks opened, corners once", testRoadJunctions},
        {"dev_testroom level: reachable sites, full bot match", testDevTestroomPlaysToTheEnd},
        {"backrooms level: our maps only, model + boxes, clear spawns, reachable sites, lamp-lit bake, full bot match",
         testBackroomsPlaysToTheEnd},
        {"editor objects: catalogue on disk, box and pole collision, lamp lights, saved by name", testPropObjects},
        {"New map towns: every size and storey count playable, reachable, with doors, lamps and cars; a robots match", testNewMapTowns},
        {"Downtown: the finished town map is playable, its stations clear and reachable, robot matches end", testDowntown},
        {"Vectorpoint vs Humanoids: teams, stations shot / grenaded, batteries, respawns, flag, full AI matches", testStrikeMode},
        {"Versus rules: 12 a side, two respawns, flag, bomb, 100 points", testVersusRules},
        {"Versus matches: every objective on both maps, AI to the end", testVersusMatches},
        {"Network codec: inputs, names, cookie hash, addresses", testNetCodec},
        {"Network lobby: room code, garbage packets, teams, leaving", testNetLobby},
        {"Network match: host and two clients over UDP, with loss and delay", testNetMatch},
        {"robot dogs: one per squad member, hit shape, gun height, loadout, body follows its travel", testRobotDogs},
        {"test play: the robots hold fire (no shots, grenades or knife), the squad still can", testHoldFire},
        {"robot tactics: call-outs, cover out of sight, flank points, and all of it in AI matches", testRobotTactics},
        {"light baking: sun shadows, sky, sealed rooms dark, lights, colour bleed, probes", testLightBake},
        {"dev_testroom bakes in time with lit interiors", testDevTestroomBakes},
        {"light bake cache: reload identical, invalidated by edits", testBakeCache},
        {"audio: WAV files decode (PCM 16/24-bit, float, extensible), bad files rejected", testWavDecode},
        {"audio: sound folder loads variations, never repeats one twice in a row", testSoundBankVariations},
        {"audio: left/right, ear timing, behind duller, walls muffle, distance, delay", testSpatialAudio},
        {"audio: robot sounds (power-down falls and fades, steady hum, clank rings out)", testRobotSounds},
        {"audio: room reverb tail, limiter never clips, interrupted reload, mute", testReverbLimiterAndCancel},
        {"audio: wall occlusion, corners, cover, room probe, surfaces underfoot", testAcoustics},
        {"ragdoll: falls the way it is pushed, rests on the ground, keeps bone lengths, sleeps", testRagdollFallsAndSettles},
        {"ragdoll: a body thrown at a wall does not pass through it", testRagdollStopsAtWalls},
        {"level detail: visual only, deterministic, nothing to walk into, cables overhead", testLevelDetail},
        {"props: solid stand-ins, clear of spawns/sites/paths, round drums, sane meshes, lighting", testProps},
        {"level props: file round trip, stand-ins, dustyard copy keeps props, editor placement", testLevelProps},
        {"humans: body, skeleton, sliders, shape modifiers, clothes, random people", testHumans},
        {"character creator: sliders, choices, profiles, renaming, file round trip", testCharacterCreator},
        {"team gear: per-team pieces, stand-off, fits the body and clothes, helmet hair, choices saved", testTeamGear},
        {"motion capture: clips load, gait timing, planted feet stay put, no pops, idles, mirrored sides", testMotionCapture},
        {"hit reactions: pushed along the shot, shoulder twist, headshot snap, leg buckle, settle, bounded, events", testHitReactions},
        {"operators: the 11 game soldiers and the Patrol Bot, grouped, distinct, rigged on disk, pick saved by name, list scrolls", testOperators},
        {"custom AR-15 (out of play): spec table aligned, own green-dot sight, model kept on disk", testCustomRifle},
        {"realism upgrades: ramp raycasts, +1 tactical reload, wood penetration, 2nd-floor grenades, ragdoll blast", testRealismUpgrades},
        {"tactical combat phase 1: corner lean, wall clamp, lean hitbox, ledge mantle, suppression, inspect", testTacticalCombatPhase1},
        {"squad AI & pings phase 4: 3D move/enemy pings, ally alert response, ping expiry", testSquadAiAndPingsPhase4},
        {"destruction phase 5: shootable lights, splintering crates, bullet-reactive ragdolls", testDestructionPhase5},
        {"killcam & damage report phase 6: itemized hit breakdown, killcam decay, multikill streaks", testKillcamAndDamageReportPhase6},
        {"keybindings: defaults, mouse/keyboard rebind, conflict swap, reserved rejection, reset", testKeybindings},
        {"movement, prone sniping & sniper reload: faster sprint, scoped strafe, prone stance/hitbox/recoil, fast sniper reload",
         testMovementProneAndSniper},
        {"knife model & stab damage: updated combat knife glTF, slash/stab hit detection, prone stab, impact feedback",
         testKnifeModelAndStabDamage},
        {"FN 502 Tactical pistol: glTF model, PBR maps, green/red dot ADS & spread tightening",
         testFn502PistolDotSight},
        {"CTF & bomb gameplay E2E: flag steal/drop/return/3-cap win, C4 drop cooldown, plant & defuse",
         testCtfAndBombGameplayE2E},
        {"Section 1 movement physics: counter-strafe, crouch-spam fatigue, jump buffer, step smoothing, tagging",
         testSection1MovementPhysics},
        {"Section 2 shooting physics: per-weapon spray tables, continuous recovery, landing spread, shotgun ring",
         testSection2ShootingPhysics},
        {"Section 3 volumetric smoke: wall-conforming flood fill, bullet carve, HE dispersion & refill",
         testSection3VolumetricSmoke},
        {"Section 4 practice, bots & server: practice tools, grenade arc, dedicated UDP host & NetStats",
         testSection4PracticeBotsAndServer},
        {"Section 6 map graphics: 8-sample sun penumbras, bilateral GI lightbake, architectural detail",
         testSection6MapGraphics},
        {"editor Esc-to-Select and interactive corner resize / raise / lower / prop scaling",
         testEditorEscAndCornerResize},
        {"per-map bot learning: topology discovery, danger/stuck heatmaps, .botbrain persistence, imported map support",
         testMapBotLearning},
        {"auto corner slice: auto-leans gun around left/right corners, ignores flat walls/corridors/knife",
         testAutoCornerSlice},
        {"movement spec upgrades: CombatMovementState, Tactical Sprint stamina/burst, Tactical Slide & jump-cancel",
         testMovementSpecUpgrades},
        {"map builder lighting/weather presets and destructible crate/light box mapping",
         testMapPresetsAndDestructibles},
        {"enemy flashlights and weather-aware tactical AI",
         testWeatherAiAndFlashlights},
        {"explosive red fuel barrels, breachable wooden doors, and Night Ops tactical flares",
         testBarrelsDoorsAndFlares},
        {"weapon suppressor toggle, slow-mo final killcam, and armor hit HUD feedback",
         testAttachmentsSlowMoAndHitHud},
        {"true POV replay killcam ring buffer, interpolation, and slow-mo playback",
         testTruePovReplayKillcam},
        {"audio: AAA combat foley (Kevlar break, outdoor slapback echo, suppressor, radio, flare)",
         testAaaCombatAudioVoices},
        {"AAA HUD: magnetic compass bearings, 8-way radial quick-wheel, and MVP squad podium",
         testCompassRadialAndPodium},
        {"Gunsmith 3D modular attachments: recoil, spread, ADS, Fast/Extended Mag & suppressor",
         testGunsmithModularAttachments},
        {"Character foot IK grounding: stair step-up, curb straddle pelvis drop & reach clamp",
         testFootIkAndGadgetAnimations},
        {"Pro Map Builder: 3D X/Y/Z axis gizmo, multi-select group ops/Undo & live search",
         testProMapBuilderTools},
        {"Tactical Firing Range: map lanes, strafing targets, auto-respawn & live DPS telemetry",
         testFiringRangeAndTelemetry},
        {"Tactical Scorestreaks: 3/5/7 unlocks, Recon UAV sweep, Supply Drop resupply & 5-shell Artillery",
         testTacticalScorestreaks},
        {"Career Profile: 25 military ranks, weapon mastery tiers, profile.txt persistence & live combat medals",
         testCareerRanksMedalsAndMastery},
        {"New Game Modes: Domination (A/B/C zones, contest, 150-pt win) & Gun Game (14-weapon escalation)",
         testDominationAndGunGameModes},
        {"Tactical Squad Orders: [F1-F5] commands, VHF radio acks, ally obedience & door breach AI",
         testSquadOrdersAndFireteamAi},
        {"Tactical Gear & Destruction: Claymore laser tripwires, Med-Stim heal/adrenaline & explodable cars",
         testClaymoreStimAndExplodableCars},
        {"Multiplayer AAA Parity: tactical inputs, scorestreaks, Domination zones, flares, claymores & crates over UDP",
         testMultiplayerAaaParity},
        {"Multiplayer QoL: LAN auto-discovery browser, All/Team UDP text chat & spectator broadcast",
         testMultiplayerQolLanChatAndSpectator},
        {"XInput Gamepad: radial deadzone/curves, LOS/smoke-safe aim assist & dual-motor haptic rumble",
         testXInputGamepadAimAssistAndRumble},
        {"First-Person Immersion: 3D Stat-Tracker 7-seg digits & supersonic near-miss detection",
         testFirstPersonImmersionMath},
        {"Watch AI Spectator Mode: zero-human AI-vs-AI 5v5 match navigation & live combat",
         testWatchAiSpectatorMatch},
        {"AI Navigation & Fire Discipline: zero blind door shots, friendly-fire hold, head peeks & downtown soak",
         testAiNavigationAndFireDiscipline},
        {"All Maps Audit: AI playability, auto-repair on create/save, .botbrain hash & object collisions",
         testAllMapsAiAndCollisions},
        {"Gunsmith Precision Models: 3 custom PBR handguns & 11 modular 3D glTF accessories",
         testGunsmithPrecisionModels},
        {"Quixel Realistic Sample Map: vp_timber_yard 2K ORMH/POM, puddles, foliage wind & AI colliders",
         testQuixelSampleMap},
        {"CS2 Physics, AI, Netcode & Audio Upgrades: 3-tier grenades, wallbang, crouch/drop, smoke/HE/sound AI, sub-tick & ducking",
         testCs2UpgradesSuite},
        {"Options 3/4/5 Upgrades: shell-clink audio, 2D tactical match replay log & GLB weapon calibration persistence",
         testOptions345UpgradesSuite},
        {"Shoot-Through Glass Windows: multi-pane penetration, tracers, LOS, grenade smash, knife break & map panes",
         testShootThroughGlassWindowsSuite},
        {"Milestone A CS2 Physics: 2-stage recovery, jump-apex spread, 34% deadzone, continuous recoil, tagging & sub-tick flick",
         testMilestoneACs2PhysicsSuite},
        {"Milestone B Realistic Bots & Practice: archetypes, shrinking focus cone, two-tier acoustics, 3D impacts & warmup respawn",
         testMilestoneBRealisticBotsAndPracticeSuite},
    };

    for (const auto& t : tests) {
        if (argc > 1 && std::strstr(t.name, argv[1]) == nullptr) continue;
        int before = gFailures;
        std::printf("[ RUN  ] %s\n", t.name);
        t.fn();
        std::printf("[ %s ] %s\n", gFailures == before ? " OK " : "FAIL", t.name);
    }
    std::printf("\n%d checks, %d failures\n", gChecks, gFailures);
    return gFailures == 0 ? 0 : 1;
}
