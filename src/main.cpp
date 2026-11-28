#include "audio.h"
#include "creator.h"
#include "motion.h"
#include "editor.h"
#include "human.h"
#include "level.h"
#include "props.h"
#include "skins.h"
#include "renderer.h"
#include "sim.h"
#include <Windows.h>
#include <windowsx.h>
#include <mmsystem.h>
#include <shobjidl.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <deque>
#include <fstream>
#include <memory>
#include <sstream>
#include <thread>

using namespace us;

#include "netgame.h"

// Autopilot frame-time breakdown (the perf log): simulation and render+present time, summed since the last log.
static double gPerfSimMs = 0.0, gPerfRenderMs = 0.0;

namespace {

constexpr float kTickDt = 1.0f / 64.0f;

struct App {
    HWND hwnd = nullptr;
    Renderer renderer;
    AudioEngine audio;
    std::unique_ptr<GameState> game;
    ScreenMode mode = ScreenMode::MainMenu;
    UiSettings settings;
    bool running = true;
    bool active = true;
    bool isLoading = false; // true while loading a map/match (keeps WM_PAINT/window alive, drops gameplay clicks)
    bool captured = false;
    bool buyOpen = false;
    bool fullscreen = false;
    bool muted = false;
    int settingsTab = 1;             // Settings panel tab: 0 Game & Audio, 1 Graphics, 2 Controls
    bool menuSettingsOpen = false;   // Main menu Settings overlay open
    bool menuMatchSetupOpen = false; // Main menu Match Setup flyout open
    int rebindAction = -1;         // Controls tab: BindAction index currently listening for a key/mouse press
    float keybindScroll = 0.0f;    // Controls tab: vertical scroll offset
    WINDOWPLACEMENT placement{sizeof(WINDOWPLACEMENT)};

    bool keys[256]{};
    bool keyPressed[256]{};        // edge latch for bound keys & mouse buttons (cleared each sim tick)
    bool lmb = false, rmb = false;
    bool lmbPressed = false, rmbPressed = false, mmbPressed = false;
    int pendingSlot = -1;
    int wheelDelta = 0;      // mouse wheel travel not yet turned into weapon switches (WHEEL_DELTA = one notch)
    float wheelIdle = 0.0f;  // seconds since the wheel last moved (a stale part-notch is dropped)
    std::deque<PlayerInput> buyQueue;
    POINT mouse{};

    float camYaw = 0.0f;
    float camPitch = 0.0f;
    int spectateId = -1;
    bool autopilot = false;
    // --ragdoll-demo (dev aid): bots stand still and, every few seconds, one is placed in front of the camera
    // and shot, so death physics can be watched up close.
    bool ragdollDemo = false;
    bool fxDemo = false; // --fx-demo (dev aid): cycles impacts, blood, grenades and fire in front of the camera
    // --hit-demo (dev aid): an enemy stands in front of the camera and is struck (without damage) in the chest, head,
    // stomach, a leg and each shoulder in turn, then killed, so the hit reactions can be watched.
    bool hitDemo = false;
    // --motion-demo (dev aid): bots frozen; one stands, walks, sprints, strafes, backpedals and crouch-walks back and
    // forth in front of the camera so the movement can be watched up close. --motion-demo=N starts at stage N.
    bool motionDemo = false;
    float demoAlong = 0.0f, demoSign = 1.0f, demoYaw = 0.0f;
    bool demoYawSet = false;
    Vec3 demoLastPos{};
    int fxStage = 0;
    int demoStage = 0;
    float demoTimer = 0.0f;
    int demoTarget = -1;
    int demoKills = 0;
    // --view x,z,yawDeg[,pitchDeg] (dev aid): bots frozen, the camera stands at that spot looking that way.
    bool viewMode = false;
    float viewX = 0.0f, viewZ = 0.0f, viewYaw = 0.0f, viewPitch = 0.0f;

    // Levels and the editor
    LevelEditor editor;
    std::vector<LevelEntry> levels;
    std::string activeLevelKey; // which level the runtime map / world mesh hold (empty until a match/editor loads one)
    bool editorTest = false;   // the running match is a test play launched from the editor
    bool testPlay = false;     // the running match was started with TEST PLAY: the robots hold fire
    bool edLook = false;       // right mouse held in the editor: mouse look
    POINT edLookPos{};

    // Character creator
    CharacterCreator creator;
    int creatorSlot = -1;      // ModelLibrary slot showing the character being edited
    uint32_t creatorBuilt = 0; // creator revision that slot shows
    int crDrag = -1;           // slider being dragged (its UiAction param), -1 = none
    UiRect crDragRect{};
    bool crTurning = false;    // dragging in the 3D view turns the character
    int crLastX = 0;
    bool forceHumans = false;  // --humans: random people even if the player picked stock soldiers
    bool forceStock = false;   // --stock: the stock soldiers even if the player picked their own characters
    bool classic = false;      // --classic: the old 5v5 bomb rounds with money
    OperatorChoice opChoice;   // the player's operator for each side (operators.txt)
    OperatorScreen opScreen;   // the operator screen
    int menuLoadWait = 0;      // frames the main menu's stage has waited to load its two models
    bool opTurning = false;    // dragging in the operator screen's 3D view turns the operator
    int opLastX = 0;
    // Loadout window
    WeaponId loadoutView = WeaponId::M4A4;          // what is on the turntable
    float loadoutYaw = kPi * 0.5f;                   // its turn (pi/2 = right side, muzzle to the right)
    bool loadoutAuto = true;                         // swings gently until dragged
    bool loadoutTurning = false;
    int loadoutLastX = 0;
    ScreenMode loadoutReturn = ScreenMode::MainMenu; // where Done goes back to
    int loadoutTab = 0;                              // finishes panel: 0 skins, 1 custom wraps
    bool wrapEditing = false;                        // the wrap editor is open
    int wrapEditIndex = -1;                          // the wrap it edits (-1: a new one)
    WeaponWrap wrapEdit;                             // its settings as they are being changed (previewed live)
    std::string wrapStatus;
    int wrapDrag = -1;                               // editor slider being dragged
    UiRect wrapDragRect{};
    std::vector<int> matchSlots; // operator models the players of this match wear (kept loaded)
    uint32_t matchCount = 0;
    // Multiplayer
    NetSession net;
    NetScreen netUi;
    WeaponId netPick = WeaponId::None;          // the rifle last asked of the host
    WeaponId netSecondaryPick = WeaponId::None; // the handgun last asked of the host
    std::string netHashPath;            // the level file netHash was read from
    uint64_t netHash = 0;
    bool netLoopback = false;           // dev: US_NET_LOOPBACK=1 stays on 127.0.0.1 (no firewall prompt)
    int netAutoStart = 0;               // dev: --net-auto=<n> starts the match once n players are in
    float qHoldTime = 0.0f;             // smart Q: tap quick-switches, hold leans left
    float eHoldTime = 0.0f;             // smart E: press uses/defuses, hold leans right
    bool qQuickTap = false;
    std::string netAutoJoin;            // dev: --net-join <address>
};

App* gApp = nullptr;

Player* localPlayer() { return gApp->game ? humanPlayer(*gApp->game) : nullptr; }

std::string levelKey(const LevelEntry& e) { return e.path.empty() ? "builtin:vp_dustyard" : e.path; }

void refreshLevels() {
    App& a = *gApp;
    std::string keep = a.levels.empty() ? std::string() : levelKey(a.levels[std::clamp(a.settings.levelIndex, 0, int(a.levels.size()) - 1)]);
    if (keep.empty()) keep = levelsDirectory() + "vp_downtown.lvl"; // the default map (the first in the list when it is missing)
    a.levels = listLevels();
    a.settings.levelIndex = 0;
    for (size_t i = 0; i < a.levels.size(); ++i)
        if (levelKey(a.levels[i]) == keep) a.settings.levelIndex = static_cast<int>(i);
}

const LevelEntry& selectedLevel() {
    App& a = *gApp;
    if (a.levels.empty()) refreshLevels();
    a.settings.levelIndex = std::clamp(a.settings.levelIndex, 0, int(a.levels.size()) - 1);
    return a.levels[a.settings.levelIndex];
}

// Pumps Windows messages and redraws the loading progress bar so heavy maps (e.g. imported VPK maps) never trigger
// "Not Responding" while decoding textures, building navgrids, or baking lighting.
static void pumpLoadingScreen(const char* mapTitle, float frac, const char* stage, bool force = false) {
    App& a = *gApp;
    static ULONGLONG lastDraw = 0;
    static std::string lastStage;
    const ULONGLONG now = GetTickCount64();
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            a.running = false;
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    const std::string st = stage ? stage : "";
    if (!force && frac > 0.02f && frac < 0.99f && st == lastStage && (now - lastDraw) < 28) return;
    lastDraw = now;
    lastStage = st;
    a.renderer.renderLoadingScreen(mapTitle, st.c_str(), frac);
}

// Loads, compiles and bakes a level into the runtime map. Fails (with the reason) when the file is missing
// or the level is not playable yet.
bool activateLevel(const LevelEntry& e, std::string* err) {
    App& a = *gApp;
    if (levelKey(e) == a.activeLevelKey) return true;
    const bool prevLoading = a.isLoading;
    a.isLoading = true;
    const char* title = e.name.empty() ? "MAP" : e.name.c_str();
    pumpLoadingScreen(title, 0.03f, "Loading level file...", true);
    GameMap m;
    if (e.path.empty()) {
        m = makeDustyardMap();
    } else {
        LevelData d;
        if (!loadLevelFile(e.path, d, err)) {
            a.isLoading = prevLoading;
            return false;
        }
        std::vector<std::string> issues = validateLevel(d);
        if (!issues.empty()) {
            if (err) *err = e.name + " " + issues[0];
            a.isLoading = prevLoading;
            return false;
        }
        pumpLoadingScreen(title, 0.08f, "Compiling map collision & spawns...", true);
        m = buildGameMap(d);
    }
    pumpLoadingScreen(title, 0.14f, "Building navigation grid & bot map intelligence...", true);
    setActiveMap(std::move(m));
    a.renderer.rebuildWorld(true, false, [&](float f, const char* st) {
        pumpLoadingScreen(title, 0.18f + 0.68f * clampf(f, 0.0f, 1.0f), st);
    });
    a.activeLevelKey = levelKey(e);
    a.isLoading = prevLoading;
    return true;
}

void enterEditor(const LevelEntry& e) {
    App& a = *gApp;
    a.game.reset();
    a.editorTest = false;
    a.editor.openLevel(e);
    a.editor.worldDirty = true;
    a.mode = ScreenMode::Editor;
}

void leaveEditorToMenu() {
    App& a = *gApp;
    a.mode = ScreenMode::MainMenu;
    a.edLook = false;
    refreshLevels();
    a.activeLevelKey.clear(); // menu uses its studio stage; next match activates the selected level on demand
}

void startMatch();
void savePrefs(const UiSettings& s);

void testFromEditor() {
    App& a = *gApp;
    std::vector<std::string> issues = a.editor.issues();
    if (!issues.empty()) {
        std::string msg = "Can't test yet: ";
        for (size_t i = 0; i < issues.size(); ++i) msg += (i ? ", " : "") + issues[i];
        a.editor.flash(msg);
        return;
    }
    setActiveMap(buildGameMap(a.editor.level()));
    a.renderer.rebuildWorld(true);
    a.activeLevelKey = "editor";
    a.editorTest = true;
    startMatch();
}

// Loads these operators' models in one batch (shared textures decode once) and records their slots. Models load on
// demand because the roster is long: the operator screen loads the one it shows, a match the ones its players wear.
static void loadOperators(App& a, const std::vector<std::pair<Team, int>>& ops) {
    ModelLibrary& ml = a.renderer.models();
    std::vector<std::string> files;
    std::vector<std::pair<Team, int>> todo;
    for (const auto& [side, index] : ops) {
        const int sl = a.opScreen.slot[sideIndex(side)][index];
        if (sl == OperatorScreen::kMissing || (sl >= 0 && ml.hasCharacter(sl))) continue;
        if (std::find(todo.begin(), todo.end(), std::make_pair(side, index)) != todo.end()) continue;
        files.push_back(operatorDef(side, index).file);
        todo.push_back({side, index});
    }
    if (files.empty()) return;
    a.creatorSlot = -1; // loading frees the editable humans, the creator's preview with them
    a.creatorBuilt = 0;
    std::vector<int> got = ml.addCharacterFiles(files);
    for (size_t k = 0; k < todo.size(); ++k)
        a.opScreen.slot[sideIndex(todo[k].first)][todo[k].second] = got[k] >= 0 ? got[k] : OperatorScreen::kMissing;
}

// Frees operator models nobody is wearing or looking at (the slots stay reserved, so they load back the same way).
static void unloadOperators(App& a, const std::vector<int>& keep) {
    ModelLibrary& ml = a.renderer.models();
    for (Team side : {Team::T, Team::CT}) {
        std::vector<int>& slots = a.opScreen.slot[sideIndex(side)];
        for (int i = 0; i < static_cast<int>(slots.size()); ++i) {
            const int sl = slots[i];
            if (sl < 2 || std::find(keep.begin(), keep.end(), sl) != keep.end()) continue; // 0/1: the stock soldiers
            ml.unloadCharacter(sl);
            slots[i] = OperatorScreen::kNotLoaded;
            auto& rec = a.opScreen.recent;
            rec.erase(std::remove(rec.begin(), rec.end(), sideIndex(side) * 1000 + i), rec.end());
        }
    }
}

// Everyone's operator: the player wears their pick for each side, and the bots draw from that side's other operators
// in a shuffled order, so no two players on a team look alike. Each team plays a side for one half, so both teams draw
// the same few models for it (the next match draws new ones), keeping the models loaded per match to about a dozen.
// Versus: everyone is a human soldier. Team A wears Strike Company & Recon (Team::T roster), Team B wears the
// Special Actions Group & Mountain Detachment (Team::CT roster). The player wears their chosen operator for each side.
static void assignVersusOperators(App& a, uint32_t seed) {
    auto rnd = [&seed]() {
        seed = seed * 1664525u + 1013904223u;
        return seed >> 8;
    };
    const Player* me = localPlayer();
    std::vector<int> pool[2];
    for (Team side : {Team::T, Team::CT}) {
        const int si = sideIndex(side);
        const int mine = a.opChoice.forSide(side);
        for (int i = 0; i < operatorCount(side); ++i)
            if (i != mine) pool[si].push_back(i);
        for (size_t i = pool[si].size(); i > 1; --i) std::swap(pool[si][i - 1], pool[si][rnd() % i]);
        if (pool[si].empty()) pool[si].push_back(mine);
    }
    struct Wear {
        int id;
        Team side;
        int op;
    };
    std::vector<Wear> wear;
    std::vector<std::pair<Team, int>> need;
    int place[2] = {0, 0};
    for (const Player& p : a.game->players) {
        const int n = place[sideIndex(p.team)]++;
        for (Team side : {Team::T, Team::CT}) {
            const int si = sideIndex(side);
            const int op = me && p.id == me->id ? a.opChoice.forSide(side) : pool[si][static_cast<size_t>(n) % pool[si].size()];
            wear.push_back({p.id, side, op});
            need.push_back({side, op});
        }
    }
    loadOperators(a, need);
    a.matchSlots.clear();
    for (const Wear& w : wear) {
        const int slot = a.opScreen.slot[sideIndex(w.side)][w.op];
        if (slot < 0) continue;
        a.renderer.setPlayerCharacter(w.id, w.side, slot);
        a.matchSlots.push_back(slot);
    }
    unloadOperators(a, a.matchSlots);
}

static void assignOperators(App& a) {
    if (a.game && a.game->mode == GameMode::Versus) {
        assignVersusOperators(a, 0x85EBCA6Bu * static_cast<uint32_t>(++a.matchCount) ^ static_cast<uint32_t>(GetTickCount64()));
        return;
    }
    const Player* me = localPlayer();
    uint32_t seed = 0x85EBCA6Bu * static_cast<uint32_t>(++a.matchCount) ^ static_cast<uint32_t>(GetTickCount64());
    auto rnd = [&seed]() {
        seed = seed * 1664525u + 1013904223u;
        return seed >> 8;
    };
    std::vector<int> group[2]; // players by the team they start on
    for (const Player& p : a.game->players) group[sideIndex(p.team)].push_back(p.id);
    struct Wear {
        int id;
        Team side;
        int op;
    };
    std::vector<Wear> wear;
    std::vector<std::pair<Team, int>> need;
#pragma warning(suppress : 4996)
    const char* devPick = std::getenv("US_OPERATOR"); // dev: the player wears this operator (model name, either side)
#pragma warning(suppress : 4996)
    const char* devAll = std::getenv("US_OPERATOR_ALL"); // dev: everyone on that model's side wears it
    for (Team side : {Team::T, Team::CT}) { // what everyone wears while playing that side
        int mine = me ? a.opChoice.forSide(side) : -1;
        if (me && devPick && findOperator(side, devPick) >= 0) mine = findOperator(side, devPick);
        std::vector<int> others;
        const int forced = devAll ? findOperator(side, devAll) : -1;
        if (forced >= 0) mine = forced, others.push_back(forced);
        for (int i = 0; i < operatorCount(side) && forced < 0; ++i)
            if (i != mine) others.push_back(i);
        for (size_t i = others.size(); i > 1; --i) std::swap(others[i - 1], others[rnd() % i]);
        for (const std::vector<int>& ids : group) {
            size_t next = 0;
            for (int id : ids) {
                int op = (me && id == me->id) ? mine : (others.empty() ? 0 : others[next++ % others.size()]);
                wear.push_back({id, side, op});
                need.push_back({side, op});
            }
        }
    }
    const ULONGLONG t0 = GetTickCount64();
    loadOperators(a, need);
    a.matchSlots.clear();
    int assigned = 0;
    for (const Wear& w : wear) {
        int slot = a.opScreen.slot[sideIndex(w.side)][w.op];
        if (slot < 0) continue; // did not load: the stock soldier stands in
        a.renderer.setPlayerCharacter(w.id, w.side, slot);
        a.matchSlots.push_back(slot);
        ++assigned;
    }
    unloadOperators(a, a.matchSlots); // last match's bots and anything browsed on the operator screen
    char msg[128];
    std::snprintf(msg, sizeof(msg), "Vectorpoint operators: %d player outfits assigned (%.2f s)\n", assigned,
                  (GetTickCount64() - t0) / 1000.0);
    OutputDebugStringA(msg);
}

// The operator screen shows this operator: load it if needed, and keep only the last few it showed loaded (besides
// what the match's players wear).
static void showOperatorModel(App& a) {
    OperatorScreen& os = a.opScreen;
    loadOperators(a, {{os.side, os.shown}});
    const int key = sideIndex(os.side) * 1000 + os.shown;
    os.recent.erase(std::remove(os.recent.begin(), os.recent.end(), key), os.recent.end());
    os.recent.push_back(key);
    constexpr size_t kKeep = 6;
    if (os.recent.size() > kKeep) {
        std::vector<int> keep = a.matchSlots;
        for (size_t i = os.recent.size() - kKeep; i < os.recent.size(); ++i) {
            int k = os.recent[i];
            keep.push_back(os.slot[k / 1000][k % 1000]);
        }
        unloadOperators(a, keep);
    }
}

static void browseOperators(App& a, int step) {
    OperatorScreen& os = a.opScreen;
    os.shown = std::clamp(os.shown + step, 0, operatorCount(os.side) - 1);
    os.scrollToShown();
}

// Who wears what this match: the operators, or with --humans the player's characters and a random person for every
// bot (the character editor is hidden for now; --creator opens it).
static void assignMatchCharacters(App& a) {
    ModelLibrary& ml = a.renderer.models();
    a.renderer.clearPlayerCharacters();
    ml.clearHumans();
    a.creatorSlot = -1; // the creator's preview went with them; it is rebuilt when the screen opens
    a.creatorBuilt = 0;
    const HumanLibrary* hl = ml.humans();
    if (!a.game || a.forceStock) return;
    if (!hl || !a.forceHumans || a.creator.count() == 0) { // operators (random editable people only with --humans)
        assignOperators(a);
        return;
    }
    ULONGLONG t0 = GetTickCount64();
    const Player* me = localPlayer();
    uint32_t seed = 0x9E3779B9u * (++a.matchCount) ^ static_cast<uint32_t>(t0);
    struct Wear {
        int id;
        int team; // 0 T, 1 CT, 2 both (bots keep the same person when the teams swap)
    };
    std::vector<HumanLook> looks;
    std::vector<Wear> who;
    if (me) {
        int pt = a.creator.teamProfile(Team::T), pct = a.creator.teamProfile(Team::CT);
        looks.push_back(a.creator.profile(pt).look);
        who.push_back({me->id, pt == pct ? 2 : 0});
        if (pt != pct) {
            looks.push_back(a.creator.profile(pct).look);
            who.push_back({me->id, 1});
        }
    }
    for (const Player& p : a.game->players) {
        if (me && p.id == me->id) continue;
        looks.push_back(hl->randomLook(seed + static_cast<uint32_t>(p.id) * 7919u, p.team == Team::T));
        who.push_back({p.id, 2});
    }
    ml.prefetchHumans(looks);
    int built = 0;
    for (size_t i = 0; i < looks.size(); ++i) {
        int slot = ml.addHuman(looks[i]);
        if (slot < 0) continue;
        ++built;
        if (who[i].team != 1) a.renderer.setPlayerCharacter(who[i].id, Team::T, slot);
        if (who[i].team != 0) a.renderer.setPlayerCharacter(who[i].id, Team::CT, slot);
    }
    char msg[120];
    std::snprintf(msg, sizeof(msg), "Vectorpoint humans: %d built for the match (%.2f s)\n", built, (GetTickCount64() - t0) / 1000.0);
    OutputDebugStringA(msg);
}

void enterCharacters() {
    App& a = *gApp;
    if (!a.renderer.models().humans()) return; // humans/human.bin missing: nothing to edit
    a.mode = ScreenMode::Characters;
    if (a.creator.teamProfile(Team::T) == a.creator.current()) a.creator.previewTeam = 0;
    else if (a.creator.teamProfile(Team::CT) == a.creator.current()) a.creator.previewTeam = 1;
    a.creatorBuilt = 0;
    a.crDrag = -1;
    a.crTurning = false;
}

void leaveCharacters() {
    App& a = *gApp;
    a.creator.endRename(true);
    a.creator.save(CharacterCreator::defaultPath());
    a.mode = ScreenMode::MainMenu;
    a.crDrag = -1;
    a.crTurning = false;
    ReleaseCapture();
}

// The loadout window, from the main menu or (B) from a match, which waits while it is open.
void openLoadout() {
    App& a = *gApp;
    if (a.mode == ScreenMode::Loadout) return;
    a.loadoutReturn = a.mode == ScreenMode::Playing ? ScreenMode::Playing : ScreenMode::MainMenu;
    a.mode = ScreenMode::Loadout;
    a.loadoutView = a.settings.primaryPick;
    a.loadoutAuto = true;
    a.loadoutTurning = false;
    a.buyOpen = false;
}

void endWrapEdit();

void closeLoadout() {
    App& a = *gApp;
    if (a.mode != ScreenMode::Loadout) return;
    if (a.wrapEditing) endWrapEdit();
    if (a.loadoutTurning) ReleaseCapture();
    a.loadoutTurning = false;
    savePrefs(a.settings);
    a.mode = a.loadoutReturn == ScreenMode::Playing && a.game ? ScreenMode::Playing : ScreenMode::MainMenu;
}

// The local player's weapon finishes (from the loadout window) and a random set for every bot.
static void applySkins(App& a) {
    if (!a.game) return;
    for (Player& p : a.game->players) {
        for (WeaponId w : kArsenalGuns) {
            int sk = 0;
            if (&p == localPlayer()) {
                sk = a.settings.skins[static_cast<int>(w)];
                if (isWrapSkin(sk) && sk - kWrapSkinBase >= static_cast<int>(a.settings.wraps.size())) sk = 0;
                if (isWrapSkin(sk)) {
                    p.weaponSkin[static_cast<int>(w)] = static_cast<uint8_t>(sk);
                    continue;
                }
            } else {
                uint32_t h = static_cast<uint32_t>(p.id) * 2654435761u ^ static_cast<uint32_t>(w) * 40503u ^ a.matchCount * 97u;
                h = (h ^ (h >> 15)) * 2246822519u;
                h ^= h >> 13;
                sk = (h % 100u) < 45u ? 0 : 1 + static_cast<int>((h >> 8) % static_cast<uint32_t>(kSkinCount - 1));
            }
            p.weaponSkin[static_cast<int>(w)] = static_cast<uint8_t>(clampSkin(sk));
        }
    }
}

void enterOperators() {
    App& a = *gApp;
    a.mode = ScreenMode::Operators;
    a.opScreen.side = Team::T; // Vectorpoint: the side the player plays
    a.opScreen.shown = a.opChoice.forSide(a.opScreen.side);
    a.opScreen.autoTurn = true;
    a.opScreen.listView = a.renderer.operatorListView();
    a.opScreen.scrollTarget = 0.0f;
    a.opScreen.scrollToShown();
    a.opScreen.scroll = a.opScreen.scrollTarget;
    a.opTurning = false;
#pragma warning(suppress : 4996)
    if (const char* y = std::getenv("US_OP_YAW")) { // dev: hold the turntable at this angle (degrees; 90 = side view)
        a.opScreen.yaw = static_cast<float>(std::atof(y)) * kPi / 180.0f;
        a.opScreen.autoTurn = false;
    }
#pragma warning(suppress : 4996)
    if (const char* k = std::getenv("US_OP_SHOW")) { // dev: show this operator (model name) on its side
        for (Team t : {Team::T, Team::CT})
            if (findOperator(t, k) >= 0) {
                a.opScreen.side = t;
                a.opScreen.shown = findOperator(t, k);
            }
    }
}

void leaveOperators() {
    App& a = *gApp;
    a.opChoice.save(OperatorChoice::defaultPath());
    a.mode = ScreenMode::MainMenu;
    if (a.opTurning) ReleaseCapture();
    a.opTurning = false;
}

void creatorSliderTo(float x) {
    App& a = *gApp;
    if (a.crDrag < 0) return;
    float m = 10.0f * a.renderer.uiScale();
    float w = std::max(1.0f, a.crDragRect.w - 2.0f * m);
    a.creator.setSliderPos(static_cast<CrTab>(a.crDrag / 100), a.crDrag % 100, (x - a.crDragRect.x - m) / w);
}

// The player's primary, weapon finishes and image wraps (Weapons page) and gun position (pause menu), kept between runs
// in settings.txt in the project folder. Lines are "key value"; weapon names may contain spaces, so a skin line is
// "skin <weapon>|<finish>" (a wrap: "skin <weapon>|wrap:<name>"), and a wrap
// "wrap <name>|<picture file>|<size>|<turn>|<along>|<up>|<wear>|<coat 0 gloss 1 satin 2 matte>". Wrap pictures are
// copied into the wraps folder beside it.
std::string prefsPath() { return levelsDirectory() + "..\\settings.txt"; }
std::string wrapsDirectory() { return levelsDirectory() + "..\\wraps\\"; }

void loadPrefs(UiSettings& s) {
    std::ifstream f(prefsPath());
    std::string line;
    std::vector<std::pair<std::string, std::string>> wrapSkins; // gun, wrap name
    auto matchesGunName = [](WeaponId id, const std::string& nm) {
        if (nm == getWeaponSpec(id).name) return true;
        if (id == WeaponId::UspS && nm == "USP-S") return true; // legacy settings migration
        return false;
    };
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t sp = line.find(' ');
        if (line.empty() || line[0] == '#' || sp == std::string::npos) continue;
        std::string key = line.substr(0, sp), value = line.substr(sp + 1);
        if (key == "primary") {
            for (WeaponId id : kArsenalGuns)
                if (getWeaponSpec(id).slot == WeaponSlot::Primary && matchesGunName(id, value)) s.primaryPick = id;
        } else if (key == "secondary") {
            for (WeaponId id : kArsenalGuns)
                if (getWeaponSpec(id).slot == WeaponSlot::Secondary && matchesGunName(id, value)) s.secondaryPick = id;
        } else if (key == "gun_position") {
            s.centredGun = value != "right";
        } else if (key == "corner_slice") {
            s.cornerSlice = value != "off";
        } else if (key == "enemy_labels") {
            s.enemyLabelMode = (value == "off" || value == "0") ? 0 : ((value == "always" || value == "2") ? 2 : 1);
        } else if (key == "gun_reflections") {
            s.gunReflections = value != "off";
        } else if (key == "render_scale") {
            s.renderScale = value == "auto" ? 0 : std::clamp(std::atoi(value.c_str()), 40, 150);
        } else if (key == "vsync") {
            s.vsync = value != "off";
        } else if (key == "show_fps") {
            s.showFps = value != "off";
        } else if (key == "graphics_preset") {
            s.graphicsPreset = std::clamp(std::atoi(value.c_str()), -1, 3);
        } else if (key == "shadows") {
            s.shadowQuality = std::clamp(std::atoi(value.c_str()), 0, 3);
        } else if (key == "msaa") {
            s.msaa = std::clamp(std::atoi(value.c_str()), 1, 8);
        } else if (key == "ssao") {
            int v = std::clamp(std::atoi(value.c_str()), 0, 2);
            s.ssao = v > 0;
            s.ssaoQuality = v;
        } else if (key == "anisotropy") {
            s.anisotropy = std::clamp(std::atoi(value.c_str()), 1, 16);
        } else if (key == "bloom") {
            s.bloomQuality = std::clamp(std::atoi(value.c_str()), 0, 2);
        } else if (key == "sharpen") {
            s.sharpen = std::clamp(std::atoi(value.c_str()), 0, 3);
        } else if (key == "effects") {
            s.effectsQuality = std::clamp(std::atoi(value.c_str()), 0, 3);
        } else if (key == "mood") {
            s.lightingMood = std::clamp(std::atoi(value.c_str()), 0, 3);
        } else if (key == "bind") {
            size_t sp2 = value.find(' ');
            if (sp2 != std::string::npos) {
                s.binds.setById(value.substr(0, sp2), std::atoi(value.substr(sp2 + 1).c_str()));
            }
        } else if (key == "net_name") {
            s.netName = netCleanName(value);
        } else if (key == "net_address") {
            s.netAddress = value.substr(0, 64);
        } else if (key == "objective") {
            s.objective = value == "bomb" ? 1 : (value == "points" ? 2 : 0);
        } else if (key == "team_size") {
            s.teamSize = std::clamp(std::atoi(value.c_str()), 1, VersusConfig::kMaxTeam);
        } else if (key == "bot_skill") {
            s.botSkill = std::clamp(std::atoi(value.c_str()), 0, 3);
        } else if (key == "menu_hero_rear") {
            const int v = std::atoi(value.c_str());
            s.menuHeroRear = v >= 0 ? std::clamp(v, 0, std::max(0, totalOperatorCount() - 1)) : 0;
        } else if (key == "menu_hero_front") {
            const int v = std::atoi(value.c_str());
            s.menuHeroFront = v >= 0 ? std::clamp(v, 0, std::max(0, totalOperatorCount() - 1)) : -1;
        } else if (key == "menu_rear_weapon" || key == "menu_front_weapon") {
            WeaponId& dst = (key == "menu_rear_weapon") ? s.menuRearWeapon : s.menuFrontWeapon;
            if (value == "None" || value == "Unarmed") dst = WeaponId::None;
            else if (value == "Knife" || value == getWeaponSpec(WeaponId::Knife).name) dst = WeaponId::Knife;
            else {
                for (WeaponId id : kArsenalGuns)
                    if (matchesGunName(id, value)) dst = id;
            }
        } else if (key == "menu_rear_skin") {
            s.menuRearSkin = std::clamp(std::atoi(value.c_str()), 0, 255);
        } else if (key == "menu_front_skin") {
            s.menuFrontSkin = std::clamp(std::atoi(value.c_str()), 0, 255);
        } else if (key == "menu_rear_pose") {
            s.menuRearPose = std::clamp(std::atoi(value.c_str()), 0, 3);
        } else if (key == "menu_front_pose") {
            s.menuFrontPose = std::clamp(std::atoi(value.c_str()), 0, 3);
        } else if (key == "menu_rear_yaw") {
            s.menuRearYaw = std::clamp(std::atoi(value.c_str()), -75, 75);
        } else if (key == "menu_front_yaw") {
            s.menuFrontYaw = std::clamp(std::atoi(value.c_str()), -75, 75);
        } else if (key == "menu_bg_path") {
            s.menuBgPath = value;
        } else if (key == "menu_bg_blur") {
            s.menuBgBlur = std::clamp(static_cast<float>(std::atof(value.c_str())), 0.0f, 1.0f);
        } else if (key == "menu_bg_darkness") {
            s.menuBgDarkness = std::clamp(static_cast<float>(std::atof(value.c_str())), 0.0f, 0.90f);
        } else if (key == "dot") {
            size_t bar = value.find('|');
            if (bar == std::string::npos) continue;
            const std::string gun = value.substr(0, bar), col = value.substr(bar + 1);
            const uint8_t dc = (col == "red" || col == "1") ? 1u : 0u;
            for (WeaponId id : kArsenalGuns)
                if (matchesGunName(id, gun)) s.dotColor[static_cast<int>(id)] = dc;
        } else if (key == "skin") {
            size_t bar = value.find('|');
            if (bar == std::string::npos) continue;
            const std::string gun = value.substr(0, bar), finish = value.substr(bar + 1);
            int sk = skinByName(finish.c_str());
            if (finish.rfind("wrap:", 0) == 0) {
                wrapSkins.push_back({gun, finish.substr(5)}); // after every wrap is read
                continue;
            }
            for (WeaponId id : kArsenalGuns)
                if (matchesGunName(id, gun) && sk >= 0) s.skins[static_cast<int>(id)] = static_cast<uint8_t>(sk);
        } else if (key == "wrap" && static_cast<int>(s.wraps.size()) < kMaxWraps) {
            std::vector<std::string> f;
            size_t at = 0;
            while (true) {
                size_t bar = value.find('|', at);
                f.push_back(value.substr(at, bar == std::string::npos ? std::string::npos : bar - at));
                if (bar == std::string::npos) break;
                at = bar + 1;
            }
            if (f.size() < 2 || f[0].empty() || f[1].empty()) continue;
            WeaponWrap wr;
            wr.name = f[0];
            wr.file = f[1];
            auto num = [&](size_t i, float def) { return i < f.size() ? static_cast<float>(std::atof(f[i].c_str())) : def; };
            wr.size = std::clamp(num(2, 1.0f), 0.25f, 4.0f);
            wr.rotate = std::clamp(num(3, 0.0f), -180.0f, 180.0f);
            wr.moveX = std::clamp(num(4, 0.0f), -0.5f, 0.5f);
            wr.moveY = std::clamp(num(5, 0.0f), -0.5f, 0.5f);
            wr.wear = std::clamp(num(6, 0.1f), 0.0f, 1.0f);
            wr.finish = std::clamp(static_cast<int>(num(7, 1.0f)), 0, 2);
            wr.brightness = std::clamp(num(8, 0.85f), 0.20f, 1.50f);
            s.wraps.push_back(wr);
        }
    }
    for (const auto& ws : wrapSkins)
        for (size_t i = 0; i < s.wraps.size(); ++i)
            if (s.wraps[i].name == ws.second)
                for (WeaponId id : kArsenalGuns)
                    if (matchesGunName(id, ws.first)) s.skins[static_cast<int>(id)] = static_cast<uint8_t>(kWrapSkinBase + i);
}

void savePrefs(const UiSettings& s) {
    std::ofstream f(prefsPath(), std::ios::trunc);
    if (!f) return;
    f << "# Vectorpoint settings (written by the game)\n";
    f << "primary " << getWeaponSpec(s.primaryPick).name << "\n";
    f << "secondary " << getWeaponSpec(s.secondaryPick).name << "\n";
    f << "gun_position " << (s.centredGun ? "centre" : "right") << "\n";
    f << "corner_slice " << (s.cornerSlice ? "on" : "off") << "\n";
    f << "enemy_labels " << (s.enemyLabelMode == 0 ? "off" : (s.enemyLabelMode == 2 ? "always" : "aim")) << "\n";
    f << "gun_reflections " << (s.gunReflections ? "on" : "off") << "\n";
    f << "render_scale ";
    if (s.renderScale > 0) f << s.renderScale << "\n";
    else f << "auto\n";
    f << "vsync " << (s.vsync ? "on" : "off") << "\n";
    f << "show_fps " << (s.showFps ? "on" : "off") << "\n";
    f << "graphics_preset " << s.graphicsPreset << "\n";
    f << "shadows " << s.shadowQuality << "\n";
    f << "msaa " << s.msaa << "\n";
    f << "ssao " << (s.ssao ? std::clamp(s.ssaoQuality, 1, 2) : 0) << "\n";
    f << "anisotropy " << s.anisotropy << "\n";
    f << "bloom " << s.bloomQuality << "\n";
    f << "sharpen " << s.sharpen << "\n";
    f << "effects " << s.effectsQuality << "\n";
    f << "mood " << s.lightingMood << "\n";
    for (int i = 0; i < kBindCount; ++i) {
        if (s.binds.keys[i] != kBindMeta[i].defaultVk) f << "bind " << kBindMeta[i].id << " " << s.binds.keys[i] << "\n";
    }
    f << "objective " << (s.objective == 1 ? "bomb" : (s.objective == 2 ? "points" : "flag")) << "\n";
    f << "team_size " << s.teamSize << "\n";
    f << "bot_skill " << std::clamp(s.botSkill, 0, 3) << "\n";
    f << "menu_hero_rear " << s.menuHeroRear << "\n";
    if (s.menuHeroFront >= 0) f << "menu_hero_front " << s.menuHeroFront << "\n";
    f << "menu_rear_weapon " << (s.menuRearWeapon == WeaponId::None ? "None" : getWeaponSpec(s.menuRearWeapon).name) << "\n";
    f << "menu_front_weapon " << (s.menuFrontWeapon == WeaponId::None ? "None" : getWeaponSpec(s.menuFrontWeapon).name) << "\n";
    f << "menu_rear_skin " << std::max(0, s.menuRearSkin) << "\n";
    f << "menu_front_skin " << std::max(0, s.menuFrontSkin) << "\n";
    f << "menu_rear_pose " << std::clamp(s.menuRearPose, 0, 3) << "\n";
    f << "menu_front_pose " << std::clamp(s.menuFrontPose, 0, 3) << "\n";
    f << "menu_rear_yaw " << std::clamp(s.menuRearYaw, -75, 75) << "\n";
    f << "menu_front_yaw " << std::clamp(s.menuFrontYaw, -75, 75) << "\n";
    if (!s.menuBgPath.empty()) f << "menu_bg_path " << s.menuBgPath << "\n";
    f << "menu_bg_blur " << s.menuBgBlur << "\n";
    f << "menu_bg_darkness " << s.menuBgDarkness << "\n";
    f << "net_name " << s.netName << "\n";
    if (!s.netAddress.empty()) f << "net_address " << s.netAddress << "\n";
    for (const WeaponWrap& w : s.wraps)
        f << "wrap " << w.name << "|" << w.file << "|" << w.size << "|" << w.rotate << "|" << w.moveX << "|" << w.moveY << "|"
          << w.wear << "|" << w.finish << "|" << w.brightness << "\n";
    for (WeaponId id : kArsenalGuns) {
        const uint8_t dc = s.dotColor[static_cast<int>(id)];
        if (dc != 0) f << "dot " << getWeaponSpec(id).name << "|red\n";
    }
    for (WeaponId id : kArsenalGuns) {
        const int sk = s.skins[static_cast<int>(id)];
        if (sk <= 0) continue;
        if (isWrapSkin(sk)) {
            if (sk - kWrapSkinBase < static_cast<int>(s.wraps.size()))
                f << "skin " << getWeaponSpec(id).name << "|wrap:" << s.wraps[sk - kWrapSkinBase].name << "\n";
        } else {
            f << "skin " << getWeaponSpec(id).name << "|" << kWeaponSkins[clampSkin(sk)].name << "\n";
        }
    }
}

// ---- Image wraps (Weapons page) ----

// The Windows picture chooser. Returns the chosen file, or empty.
static std::wstring choosePicture(HWND owner) {
    std::wstring out;
    const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    struct ComScope {
        HRESULT hr;
        ~ComScope() {
            if (SUCCEEDED(hr)) CoUninitialize();
        }
    } scope{co};
    IFileOpenDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(FileOpenDialog), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) || !dlg) return out;
    const COMDLG_FILTERSPEC types[] = {{L"Pictures", L"*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.tif;*.tiff;*.webp"}, {L"All files", L"*.*"}};
    dlg->SetFileTypes(2, types);
    dlg->SetTitle(L"Choose a picture for the wrap");
    if (SUCCEEDED(dlg->Show(owner))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dlg->GetResult(&item)) && item) {
            PWSTR p = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)) && p) {
                out = p;
                CoTaskMemFree(p);
            }
            item->Release();
        }
    }
    dlg->Release();
    return out;
}

// Windows file picker for Source 2 VPK maps (*.vpk). Returns chosen path, or empty.
static std::wstring chooseVpkFile(HWND owner) {
    std::wstring out;
    const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    struct ComScope {
        HRESULT hr;
        ~ComScope() {
            if (SUCCEEDED(hr)) CoUninitialize();
        }
    } scope{co};
    IFileOpenDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(FileOpenDialog), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) || !dlg) return out;
    const COMDLG_FILTERSPEC types[] = {{L"Source 2 VPK Maps (*.vpk)", L"*.vpk"}, {L"All files", L"*.*"}};
    dlg->SetFileTypes(2, types);
    dlg->SetTitle(L"Import Source 2 VPK Map");
    if (SUCCEEDED(dlg->Show(owner))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dlg->GetResult(&item)) && item) {
            PWSTR p = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)) && p) {
                out = p;
                CoTaskMemFree(p);
            }
            item->Release();
        }
    }
    dlg->Release();
    return out;
}

static std::string sanitizeVpkKey(const std::wstring& vpkPath) {
    size_t slash = vpkPath.find_last_of(L"\\/");
    std::wstring base = slash == std::wstring::npos ? vpkPath : vpkPath.substr(slash + 1);
    size_t dot = base.find_last_of(L'.');
    std::wstring stem = dot == std::wstring::npos ? base : base.substr(0, dot);
    std::string key;
    bool prevUnd = false;
    for (wchar_t ch : stem) {
        if ((ch >= L'a' && ch <= L'z') || (ch >= L'0' && ch <= L'9')) {
            key.push_back(static_cast<char>(ch));
            prevUnd = false;
        } else if (ch >= L'A' && ch <= L'Z') {
            key.push_back(static_cast<char>(ch - L'A' + L'a'));
            prevUnd = false;
        } else if (!key.empty() && !prevUnd) {
            key.push_back('_');
            prevUnd = true;
        }
    }
    while (!key.empty() && key.back() == '_') key.pop_back();
    return key.empty() ? "imported_vpk" : key;
}

static bool importVpkMap(App& a, std::wstring vpkPath, bool showUi) {
    if (vpkPath.empty()) vpkPath = chooseVpkFile(a.hwnd);
    if (vpkPath.empty()) return false;

    const std::string key = sanitizeVpkKey(vpkPath);
    // Resolve Vectorpoint root from levelsDirectory() (which ends with "\levels\").
    std::string root = levelsDirectory();
    if (root.size() >= 7) root = root.substr(0, root.size() - 7); // strip "levels\"
    while (!root.empty() && (root.back() == '\\' || root.back() == '/')) root.pop_back();
    std::wstring wroot(root.begin(), root.end());
    std::wstring script = wroot + L"\\tools\\vpk_import.py";
    std::wstring cmd = L"python \"" + script + L"\" \"" + vpkPath + L"\" --name \"" + std::wstring(key.begin(), key.end()) +
                       L"\" --out-root \"" + wroot + L"\"";

    SetWindowTextW(a.hwnd, L"Vectorpoint  \x2014  Importing VPK map...");
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back(L'\0');
    const DWORD flags = showUi ? CREATE_NEW_CONSOLE : CREATE_NO_WINDOW;
    const BOOL ok = CreateProcessW(nullptr, cmdBuf.data(), nullptr, nullptr, FALSE, flags, nullptr, wroot.c_str(), &si, &pi);
    DWORD exitCode = 1;
    if (ok) {
        WaitForSingleObject(pi.hProcess, INFINITE);
        GetExitCodeProcess(pi.hProcess, &exitCode);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    SetWindowTextW(a.hwnd, L"Vectorpoint");

    if (!ok || exitCode != 0) {
        if (showUi) {
            MessageBoxW(a.hwnd,
                        L"Failed to import the selected VPK map.\n\nMake sure Python (with numpy & pillow) and tools\\vrf\\Source2Viewer-CLI.exe are available, and that the VPK contains a compiled Source 2 world (.vwrld_c).",
                        L"VPK Import Failed", MB_OK | MB_ICONERROR);
        }
        return false;
    }

    refreshLevels();
    for (size_t i = 0; i < a.levels.size(); ++i) {
        if (_stricmp(a.levels[i].name.c_str(), key.c_str()) == 0) {
            a.settings.levelIndex = static_cast<int>(i);
            break;
        }
    }
    savePrefs(a.settings);
    if (a.mode == ScreenMode::Editor) enterEditor(selectedLevel());
    return true;
}

// Windows file picker for custom 3D prop models (.glb/.gltf/.fbx/.obj/.blend/.stl/.ply).
static std::wstring choose3dModelFile(HWND owner) {
    std::wstring out;
    const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    struct ComScope {
        HRESULT hr;
        ~ComScope() {
            if (SUCCEEDED(hr)) CoUninitialize();
        }
    } scope{co};
    IFileOpenDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(FileOpenDialog), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) || !dlg) return out;
    const COMDLG_FILTERSPEC types[] = {
        {L"3D Models (*.glb;*.gltf;*.fbx;*.obj;*.blend;*.stl;*.ply)", L"*.glb;*.gltf;*.fbx;*.obj;*.blend;*.stl;*.ply"},
        {L"All files", L"*.*"},
    };
    dlg->SetFileTypes(2, types);
    dlg->SetTitle(L"Import 3D Model into Vectorpoint Asset Library");
    if (SUCCEEDED(dlg->Show(owner))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dlg->GetResult(&item)) && item) {
            PWSTR p = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)) && p) {
                out = p;
                CoTaskMemFree(p);
            }
            item->Release();
        }
    }
    dlg->Release();
    return out;
}

static bool importCustom3dModel(App& a) {
    std::wstring modelPath = choose3dModelFile(a.hwnd);
    if (modelPath.empty()) return false;

    std::string root = levelsDirectory();
    if (root.size() >= 7) root = root.substr(0, root.size() - 7);
    while (!root.empty() && (root.back() == '\\' || root.back() == '/')) root.pop_back();
    std::wstring wroot(root.begin(), root.end());
    std::wstring script = wroot + L"\\tools\\prop_import.py";
    std::wstring cmd = L"python \"" + script + L"\" \"" + modelPath + L"\" --out-root \"" + wroot + L"\"";

    a.isLoading = true;
    pumpLoadingScreen("3D ASSET IMPORT", 0.18f, "Converting 3D model via Blender & auto-configuring PBR / collision...", true);

    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE hRead = nullptr, hWrite = nullptr;
    CreatePipe(&hRead, &hWrite, &sa, 0);
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = hWrite;
    si.hStdError = hWrite;
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back(L'\0');
    const BOOL ok = CreateProcessW(nullptr, cmdBuf.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, wroot.c_str(), &si, &pi);
    CloseHandle(hWrite);

    std::string output;
    DWORD exitCode = 1;
    if (ok) {
        float pct = 0.22f;
        while (WaitForSingleObject(pi.hProcess, 40) == WAIT_TIMEOUT) {
            DWORD avail = 0;
            if (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                char tmp[1024];
                DWORD got = 0;
                if (ReadFile(hRead, tmp, std::min<DWORD>(avail, sizeof(tmp) - 1), &got, nullptr) && got > 0)
                    output.append(tmp, got);
            }
            pct = std::min(0.90f, pct + 0.015f);
            pumpLoadingScreen("3D ASSET IMPORT", pct, "Auto-categorizing, building thumbnail & packing PBR textures...");
        }
        DWORD avail = 0;
        while (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            char tmp[1024];
            DWORD got = 0;
            if (ReadFile(hRead, tmp, std::min<DWORD>(avail, sizeof(tmp) - 1), &got, nullptr) && got > 0)
                output.append(tmp, got);
        }
        GetExitCodeProcess(pi.hProcess, &exitCode);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    CloseHandle(hRead);
    a.isLoading = false;

    if (!ok || exitCode != 0) {
        MessageBoxW(a.hwnd, L"Could not import 3D model.\nMake sure Blender and Python (numpy + Pillow) are installed and the file contains valid 3D mesh geometry.",
                    L"3D Model Import Failed", MB_OK | MB_ICONERROR);
        return false;
    }

    // Parse RESULT_KEY & RESULT_CATEGORY from stdout
    std::string newKey, newCat, newLabel;
    std::istringstream iss(output);
    std::string ln;
    while (std::getline(iss, ln)) {
        if (!ln.empty() && ln.back() == '\r') ln.pop_back();
        if (ln.rfind("RESULT_KEY=", 0) == 0) newKey = ln.substr(11);
        else if (ln.rfind("RESULT_CATEGORY=", 0) == 0) newCat = ln.substr(16);
        else if (ln.rfind("RESULT_LABEL=", 0) == 0) newLabel = ln.substr(13);
    }

    reloadPropModels();
    a.renderer.clearAssetThumbnails();
    const int idx = propModelIndex(newKey);
    if (idx >= 0) {
        const auto cats = propModelCategories();
        for (size_t ci = 0; ci < cats.size(); ++ci) {
            if (cats[ci] == newCat) {
                a.editor.setObjectCategory(static_cast<int>(ci));
                break;
            }
        }
        a.editor.setPropType(PropType::Model);
        a.editor.setPropModel(idx);
        a.editor.flash("Imported '" + (newLabel.empty() ? newKey : newLabel) + "' -> " + newCat);
    }
    return true;
}

static std::string summarizeBotBrain(const std::string& mapName) {
    if (mapName.empty()) return "";
    std::ifstream f(mapIntelPath(mapName));
    if (!f) return "Not yet trained \xE2\x80\x94 click TRAIN BOTS to teach lanes, cover & killzones";
    std::string line;
    uint32_t matches = 0, samples = 0;
    int hotspots = 0, danger = 0, stuck = 0;
    while (std::getline(f, line)) {
        if (line.rfind("stats ", 0) == 0) {
            std::istringstream ss(line.substr(6));
            ss >> matches >> samples;
        } else if (line.rfind("hot ", 0) == 0) ++hotspots;
        else if (line.rfind("dt ", 0) == 0 || line.rfind("dc ", 0) == 0) ++danger;
        else if (line.rfind("st ", 0) == 0) ++stuck;
    }
    char buf[160];
    std::snprintf(buf, sizeof(buf), "Trained: %u run%s \xC2\xB7 %d hotspots \xC2\xB7 %d danger",
                  matches, matches == 1 ? "" : "s", hotspots, danger);
    return buf;
}

static void trainBotsInteractive(App& a, int rounds) {
    const LevelEntry entry = selectedLevel();
    const std::string title = entry.name.empty() ? "MAP" : entry.name;
    const bool prevLoading = a.isLoading;
    a.isLoading = true;
    pumpLoadingScreen(title.c_str(), 0.04f, "Loading map & navigation grid for bot training...", true);

    GameMap trainMap;
    if (entry.path.empty()) {
        trainMap = makeDustyardMap();
    } else {
        LevelData lf;
        std::string err;
        if (!loadLevelFile(entry.path, lf, &err)) {
            a.isLoading = prevLoading;
            return;
        }
        trainMap = buildGameMap(lf);
    }
    setActiveMap(std::move(trainMap));
    const int nRounds = std::clamp(rounds, 1, 16);
    int totalKills = 0;
    for (int r = 0; r < nRounds && a.running; ++r) {
        const Objective obj = (r % 2 == 0) ? Objective::Bomb : Objective::Points;
        GameState s = createVersusMatch(obj, 5, GetTickCount() + static_cast<uint32_t>(r * 137));
        s.autopilotHuman = true;
        s.botSkill = a.settings.botSkill;
        s.phase = Phase::Live;
        s.phaseTime = 60.0f;
        const int maxTicks = 64 * 40;
        for (int t = 0; t < maxTicks && s.phase != Phase::MatchOver && a.running; ++t) {
            tickMatch(s, kTickDt, PlayerInput{});
            s.events.clear();
            if (s.phase == Phase::Freeze) s.phaseTime = std::min(s.phaseTime, 0.05f);
            if (s.phase == Phase::Post) break;
            if ((t & 255) == 0) {
                float frac = 0.08f + 0.86f * (static_cast<float>(r) + static_cast<float>(t) / maxTicks) / nRounds;
                char msg[128];
                std::snprintf(msg, sizeof(msg), "Training bots on %s (Round %d / %d \xC2\xB7 %d kills learned)...",
                              title.c_str(), r + 1, nRounds, totalKills);
                pumpLoadingScreen(title.c_str(), frac, msg);
            }
        }
        for (const Player& p : s.players) totalKills += p.kills;
    }
    saveActiveMapIntel(true);
    char doneMsg[128];
    std::snprintf(doneMsg, sizeof(doneMsg), "Saved learned tactics (%d kills across %d rounds)!", totalKills, nRounds);
    pumpLoadingScreen(title.c_str(), 1.0f, doneMsg, true);
    a.isLoading = prevLoading;
}

void setGunFinish(WeaponId w, int skin) {
    App& a = *gApp;
    if (!inArsenal(w)) return;
    a.settings.skins[static_cast<int>(w)] = static_cast<uint8_t>(skin);
    if (a.game)
        if (Player* me = humanPlayer(*a.game)) me->weaponSkin[static_cast<int>(w)] = static_cast<uint8_t>(skin);
}

void beginWrapEdit(int index);

void pickWrapPicture() {
    App& a = *gApp;
    const std::wstring src = choosePicture(a.hwnd);
    if (src.empty()) return;
    // A copy goes into the wraps folder (the wrap keeps working if the original moves), under a plain file name.
    const size_t slash = src.find_last_of(L"\\/");
    std::wstring base = slash == std::wstring::npos ? src : src.substr(slash + 1);
    const size_t dot = base.find_last_of(L'.');
    std::wstring ext = dot == std::wstring::npos ? L".png" : base.substr(dot);
    std::wstring stem = dot == std::wstring::npos ? base : base.substr(0, dot);
    std::string plain;
    for (wchar_t c : stem) plain += (c < 128 && (std::isalnum(static_cast<int>(c)) || c == L'-' || c == L'_')) ? static_cast<char>(c) : '_';
    if (plain.empty()) plain = "wrap";
    if (plain.size() > 40) plain.resize(40);
    std::string extA;
    for (wchar_t c : ext) extA += (c < 128 && std::isalnum(static_cast<int>(c))) || c == L'.' ? static_cast<char>(std::tolower(static_cast<int>(c))) : '_';
    const std::string dir = wrapsDirectory();
    CreateDirectoryA(dir.c_str(), nullptr);
    std::string file = plain + extA;
    for (int n = 2; GetFileAttributesA((dir + file).c_str()) != INVALID_FILE_ATTRIBUTES && n < 1000; ++n)
        file = plain + "_" + std::to_string(n) + extA;
    std::wstring dstW;
    for (char c : dir + file) dstW += static_cast<wchar_t>(static_cast<unsigned char>(c));
    if (!CopyFileW(src.c_str(), dstW.c_str(), TRUE)) {
        a.wrapStatus = "That picture could not be copied.";
        return;
    }
    a.wrapEdit.file = file;
    // Named after the picture (a name the list does not have yet).
    std::string name;
    for (char c : plain) name += c == '_' ? ' ' : c;
    if (name.size() > 22) name.resize(22);
    std::string unique = name;
    for (int n = 2;; ++n) {
        bool taken = false;
        for (size_t i = 0; i < a.settings.wraps.size(); ++i)
            if (static_cast<int>(i) != a.wrapEditIndex && a.settings.wraps[i].name == unique) taken = true;
        if (!taken) break;
        unique = name + " " + std::to_string(n);
    }
    a.wrapEdit.name = unique;
    a.renderer.setWrapEdit(&a.wrapEdit);
    a.wrapStatus = a.renderer.wrapPictureOk(kWrapEditSkin) ? std::string() : std::string("That picture could not be read.");
}

void beginWrapEdit(int index) {
    App& a = *gApp;
    a.wrapEditing = true;
    a.wrapEditIndex = index >= 0 && index < static_cast<int>(a.settings.wraps.size()) ? index : -1;
    a.wrapEdit = a.wrapEditIndex >= 0 ? a.settings.wraps[a.wrapEditIndex] : WeaponWrap{};
    a.wrapStatus.clear();
    a.loadoutTab = 1;
    a.renderer.setWrapEdit(&a.wrapEdit);
    if (a.wrapEditIndex < 0) pickWrapPicture(); // a new wrap starts with its picture
}

void endWrapEdit() {
    App& a = *gApp;
    a.wrapEditing = false;
    a.wrapDrag = -1;
    a.wrapStatus.clear();
    a.renderer.setWrapEdit(nullptr);
}

void saveWrapEdit() {
    App& a = *gApp;
    if (a.wrapEdit.file.empty() || !a.renderer.wrapPictureOk(kWrapEditSkin)) return;
    int index = a.wrapEditIndex;
    if (index < 0) {
        if (static_cast<int>(a.settings.wraps.size()) >= kMaxWraps) {
            a.wrapStatus = "The wrap list is full: delete one first.";
            return;
        }
        a.settings.wraps.push_back(a.wrapEdit);
        index = static_cast<int>(a.settings.wraps.size()) - 1;
    } else {
        a.settings.wraps[index] = a.wrapEdit;
    }
    a.renderer.setWraps(a.settings.wraps, wrapsDirectory());
    setGunFinish(a.loadoutView, kWrapSkinBase + index);
    savePrefs(a.settings);
    endWrapEdit();
}

void deleteWrap(int index) {
    App& a = *gApp;
    if (index < 0 || index >= static_cast<int>(a.settings.wraps.size())) return;
    a.settings.wraps.erase(a.settings.wraps.begin() + index);
    // Guns wearing it go back to the factory finish; later wraps move up one.
    auto fix = [&](uint8_t& sk) {
        if (!isWrapSkin(sk) || sk == kWrapEditSkin) return;
        const int i = sk - kWrapSkinBase;
        sk = static_cast<uint8_t>(i == index ? 0 : i > index ? sk - 1 : sk);
    };
    for (uint8_t& sk : a.settings.skins) fix(sk);
    if (a.game)
        if (Player* me = humanPlayer(*a.game))
            for (uint8_t& sk : me->weaponSkin) fix(sk);
    a.renderer.setWraps(a.settings.wraps, wrapsDirectory());
    savePrefs(a.settings);
    endWrapEdit();
}

// An editor slider dragged to mouse x.
void wrapSliderTo(float x) {
    App& a = *gApp;
    if (a.wrapDrag < 0) return;
    const float m = 10.0f * a.renderer.uiScale();
    const float pos = std::clamp((x - a.wrapDragRect.x - m) / std::max(1.0f, a.wrapDragRect.w - 2.0f * m), 0.0f, 1.0f);
    WeaponWrap& e = a.wrapEdit;
    switch (a.wrapDrag) {
    case 0: e.size = std::round(0.25f * std::pow(16.0f, pos) * 100.0f) / 100.0f; break;
    case 1: e.rotate = std::round((-180.0f + 360.0f * pos) / 5.0f) * 5.0f; break;
    case 2: e.moveX = std::round((pos - 0.5f) * 100.0f) / 100.0f; break;
    case 3: e.moveY = std::round((pos - 0.5f) * 100.0f) / 100.0f; break;
    case 4: e.wear = std::round(pos * 100.0f) / 100.0f; break;
    case 5: e.brightness = std::round((0.20f + pos * 1.30f) * 100.0f) / 100.0f; break;
    default: break;
    }
    a.renderer.setWrapEdit(&e);
}

// Dev: US_OBJECTIVE=flag|bomb|points and US_TEAM=<1..12> play that match without touching the saved settings.
static Objective devObjective(int picked) {
#pragma warning(suppress : 4996)
    if (const char* v = std::getenv("US_OBJECTIVE")) picked = !std::strcmp(v, "bomb") ? 1 : (!std::strcmp(v, "points") ? 2 : 0);
    return picked == 1 ? Objective::Bomb : (picked == 2 ? Objective::Points : Objective::Flag);
}

static int devTeamSize(int size) {
#pragma warning(suppress : 4996)
    if (const char* v = std::getenv("US_TEAM")) size = std::atoi(v);
    return std::clamp(size, 1, VersusConfig::kMaxTeam);
}

static void enterMatch(App& a);

void startMatch() {
    App& a = *gApp;
    const std::string mapTitle = selectedLevel().name.empty() ? "MAP" : selectedLevel().name;
    a.isLoading = true;
    if (a.activeLevelKey.empty()) {
        std::string err;
        if (!activateLevel(selectedLevel(), &err)) {
            if (!a.levels.empty()) {
                a.settings.levelIndex = 0;
                activateLevel(selectedLevel(), &err);
            }
        }
    }
    pumpLoadingScreen(mapTitle.c_str(), 0.88f, "Spawning teams & loading loadouts...", true);
    // Soldiers against soldiers; the dev demos (and --classic) play classic bomb rounds.
    const bool classic = a.classic || a.ragdollDemo || a.fxDemo || a.motionDemo || a.hitDemo;
    a.game = std::make_unique<GameState>(
        classic ? createMatch(a.settings.chosenTeam, a.settings.roundsToWin, GetTickCount())
                : createVersusMatch(devObjective(a.settings.objective), devTeamSize(a.settings.teamSize), GetTickCount(), a.settings.chosenTeam));
    a.game->autopilotHuman = a.autopilot;
    a.game->enemyHoldFire = a.testPlay;
    a.game->botSkill = std::clamp(a.settings.botSkill, 0, 3);
    if (a.testPlay) enablePracticeMode(*a.game);
    if (a.ragdollDemo || a.fxDemo || a.viewMode || a.motionDemo || a.hitDemo) {
        a.game->pauseBots = true;
        a.game->phase = Phase::Live;
        a.game->phaseTime = 600.0f;
        if (!a.motionDemo) a.demoStage = 0; // the motion demo may start at a chosen stage
        a.demoTimer = 0.0f;
    }
    enableFreeArsenal(*a.game); // the standard kit for everyone: one rifle, a pistol, the knife, an HE and a smoke grenade
    // The rifle and handgun picked in the loadout: equipped at the start and restored after every respawn.
    if (Player* me = humanPlayer(*a.game)) {
        if (inArsenal(a.settings.secondaryPick)) tryBuyWeapon(*a.game, *me, a.settings.secondaryPick);
        if (inArsenal(a.settings.primaryPick)) tryBuyWeapon(*a.game, *me, a.settings.primaryPick);
        me->activeSlot = WeaponSlot::Primary;
    }
    // Dev: everyone holds this weapon (a WeaponId number), for looking at a gun in first and third person.
#pragma warning(suppress : 4996)
    if (const char* gw = std::getenv("US_GIVE_WEAPON")) {
        int id = std::atoi(gw);
        const WeaponId w = static_cast<WeaponId>(id);
        if (id > 0 && id < static_cast<int>(WeaponId::Count))
            for (Player& p : a.game->players) {
                if (isGrenadeWeapon(w)) { // a grenade in hand
                    p.grenades = {w};
                    p.activeGrenadeIdx = 0;
                    p.activeSlot = WeaponSlot::Grenade;
                } else {
                    tryBuyWeapon(*a.game, p, w);
                }
            }
    }
    enterMatch(a);
}

// Everything a new match needs, however it was created: who wears what, first-person arms, the camera.
static void enterMatch(App& a) {
    const std::string title = getGameMap().name.empty() ? "MAP" : getGameMap().name;
    if (a.isLoading) pumpLoadingScreen(title.c_str(), 0.93f, "Loading operators & weapons...", true);
    assignMatchCharacters(a);
    applySkins(a);
    // First-person arms: gloved hands in the side's camo sleeves (built after the operators, which free humans).
    for (Team side : {Team::T, Team::CT}) a.renderer.setViewArms(side, a.renderer.models().addViewArms(side));
    if (a.isLoading) pumpLoadingScreen(title.c_str(), 1.0f, "Deploying...", true);
    a.isLoading = false;
    a.mode = ScreenMode::Playing;
    a.buyOpen = false;
    a.buyQueue.clear();
    a.spectateId = -1;
    if (Player* p = localPlayer()) {
        a.camYaw = p->yaw;
        a.camPitch = 0.0f;
    }
    if (a.game->hasLookReset) {
        a.camYaw = a.game->lookResetYaw;
        a.camPitch = a.game->lookResetPitch;
        a.game->hasLookReset = false;
    }
    if (a.viewMode) {
        if (Player* p = localPlayer()) {
            p->pos = {a.viewX, sampleTerrainY(getGameMap(), a.viewX, a.viewZ), a.viewZ};
            p->prevPos = p->pos;
            p->vel = {};
        }
        a.camYaw = a.viewYaw * kPi / 180.0f;
        a.camPitch = a.viewPitch * kPi / 180.0f;
    }
}

void toggleFullscreen() {
    App& a = *gApp;
    DWORD style = GetWindowLong(a.hwnd, GWL_STYLE);
    if (!a.fullscreen) {
        MONITORINFO mi{sizeof(mi)};
        if (GetWindowPlacement(a.hwnd, &a.placement) &&
            GetMonitorInfo(MonitorFromWindow(a.hwnd, MONITOR_DEFAULTTOPRIMARY), &mi)) {
            SetWindowLong(a.hwnd, GWL_STYLE, style & ~WS_OVERLAPPEDWINDOW);
            SetWindowPos(a.hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                         mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
            a.fullscreen = true;
        }
    } else {
        SetWindowLong(a.hwnd, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
        SetWindowPlacement(a.hwnd, &a.placement);
        SetWindowPos(a.hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        a.fullscreen = false;
    }
}

bool wantsCapture() {
    App& a = *gApp;
    return a.active && !a.autopilot && a.mode == ScreenMode::Playing && a.game && !a.buyOpen &&
           a.game->phase != Phase::MatchOver;
}

void updateCapture() {
    App& a = *gApp;
    bool want = wantsCapture();
    if (want == a.captured) {
        if (want) {
            RECT rc;
            GetClientRect(a.hwnd, &rc);
            MapWindowPoints(a.hwnd, nullptr, reinterpret_cast<POINT*>(&rc), 2);
            ClipCursor(&rc);
        }
        return;
    }
    a.captured = want;
    RECT rc;
    GetClientRect(a.hwnd, &rc);
    POINT center{(rc.left + rc.right) / 2, (rc.top + rc.bottom) / 2};
    ClientToScreen(a.hwnd, &center);
    if (want) {
        MapWindowPoints(a.hwnd, nullptr, reinterpret_cast<POINT*>(&rc), 2);
        ClipCursor(&rc);
        SetCursor(nullptr);
    } else {
        ClipCursor(nullptr);
        SetCursorPos(center.x, center.y);
        SetCursor(LoadCursor(nullptr, IDC_ARROW));
        a.lmb = a.rmb = false;
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Multiplayer
// ---------------------------------------------------------------------------------------------------------------------

static double netNow() {
    static const double period = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return 1.0 / static_cast<double>(f.QuadPart);
    }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return static_cast<double>(t.QuadPart) * period;
}

static const LevelEntry* netFindLevel(App& a, const std::string& name) {
    for (const LevelEntry& e : a.levels)
        if (!e.path.empty() && e.name == name) return &e;
    return nullptr;
}

static uint64_t netLevelHash(App& a, const std::string& path) {
    if (path != a.netHashPath) {
        a.netHashPath = path;
        a.netHash = net::fileHash(path);
    }
    return a.netHash;
}

static void netBackToPage(App& a, const std::string& note) {
    a.net.detachMatch();
    a.game.reset();
    a.buyOpen = false;
    a.netUi.status = note;
    a.mode = ScreenMode::Multiplayer;
}

// The host started a match: load its map if needed and go in.
static void netEnterMatch(App& a) {
    const NetLobby& L = a.net.lobby();
    const LevelEntry* e = netFindLevel(a, L.level);
    std::string err;
    if (!e || net::fileHash(e->path) != L.levelHash) {
        a.net.leave();
        netBackToPage(a, "You don't have the host's version of the map \"" + L.level + "\". Update the game on both PCs.");
        return;
    }
    if (!activateLevel(*e, &err)) {
        a.net.leave();
        netBackToPage(a, "Could not load the map: " + err);
        return;
    }
    a.game = std::make_unique<GameState>(a.net.buildMatch());
    enableFreeArsenal(*a.game);
    a.netPick = WeaponId::None;          // (the rifle and handgun picked in the menu are requested on the first ticks)
    a.netSecondaryPick = WeaponId::None;
    enterMatch(a);
}

// Each frame: the session, the page's view of it, and moving between the lobby and the match.
static void netFrame(App& a) {
    NetScreen& ui = a.netUi;
    if (a.net.role() == NetRole::None && a.mode != ScreenMode::Multiplayer) return;
    if (a.net.role() != NetRole::None) {
        a.net.update(netNow());
        if (a.net.status() == NetStatus::Failed) {
            const std::string why = a.net.error();
            const bool inGame = a.game != nullptr;
            a.net.leave();
            if (inGame || a.mode == ScreenMode::Multiplayer) netBackToPage(a, why);
        }
    }
    const NetLobby& L = a.net.lobby();
    if (a.net.role() == NetRole::Host && a.net.status() == NetStatus::Lobby) {
        const LevelEntry& e = selectedLevel();
        const std::string clean = netCleanLevel(e.name);
        const Objective obj = a.settings.objective == 1 ? Objective::Bomb : (a.settings.objective == 2 ? Objective::Points : Objective::Flag);
        a.net.setMatchOptions(obj, a.settings.teamSize, clean, e.path.empty() ? 0 : netLevelHash(a, e.path));
        if (clean.empty() && a.mode == ScreenMode::Multiplayer) ui.status = "This map's name can't be sent: use lower-case letters, digits, - or _";
        if (a.netAutoStart > 0 && static_cast<int>(L.players.size()) >= a.netAutoStart && a.net.canStart())
            a.net.startMatch(GetTickCount());
    }
    if (a.net.role() == NetRole::Client && a.net.status() == NetStatus::Lobby && !L.level.empty()) {
        // Load the map while waiting, so a first-time lighting bake doesn't hold everyone up at the start.
        const LevelEntry* e = netFindLevel(a, L.level);
        if (!e) {
            ui.status = "You don't have the map \"" + L.level + "\"";
        } else if (netLevelHash(a, e->path) != L.levelHash) {
            ui.status = "Your copy of the map \"" + L.level + "\" differs from the host's";
        } else {
            if (ui.status.rfind("You don't have", 0) == 0 || ui.status.rfind("Your copy", 0) == 0) ui.status.clear();
            std::string err;
            activateLevel(*e, &err);
        }
    }
    if (a.net.status() == NetStatus::Match && a.net.takeMatchStart()) netEnterMatch(a);
    // The host went back to the lobby: so does everyone still looking at the old match.
    if (a.net.role() == NetRole::Client && a.net.status() == NetStatus::Lobby && a.game) netBackToPage(a, "");

    ui.inSession = a.net.role() != NetRole::None;
    ui.connecting = a.net.status() == NetStatus::Connecting;
    ui.isHost = a.net.role() == NetRole::Host;
    ui.canStart = a.net.canStart();
    ui.matchRunning = a.net.status() == NetStatus::Match || (L.matchId != 0 && a.net.role() == NetRole::Client);
    ui.roomCode = a.net.code();
    ui.port = a.net.port();
    ui.level = L.level.empty() && !a.levels.empty() ? selectedLevel().name : L.level;
    ui.objective = static_cast<int>(L.objective);
    ui.teamSize = L.teamSize;
    ui.players.clear();
    for (const NetPlayerInfo& p : L.players) ui.players.push_back({p.name, p.team, p.pingMs, p.host, p.key == a.net.localKey()});
    if (ui.connecting) ui.status = "Connecting to the host...";
    else if (ui.status == "Connecting to the host...") ui.status.clear();
}

static void netOpenPage(App& a) {
    a.netUi.name = a.settings.netName;
    a.netUi.address = a.settings.netAddress;
    a.netUi.focus = 0;
    a.netUi.status.clear();
    const std::vector<std::string> mine = net::localAddresses();
    a.netUi.lanAddress = mine.empty() ? std::string() : mine[0];
    a.mode = ScreenMode::Multiplayer;
}

static void netSaveFields(App& a) {
    a.settings.netName = netCleanName(a.netUi.name);
    a.settings.netAddress = a.netUi.address;
    savePrefs(a.settings);
}

static void netHostGame(App& a) {
    netSaveFields(a);
    std::string err;
    if (!activateLevel(selectedLevel(), &err)) {
        a.netUi.status = "Can't host this map: " + err;
        return;
    }
    if (a.net.host(net::kDefaultPort, a.settings.netName, a.netLoopback, &err)) {
#pragma warning(suppress : 4996)
        if (const char* c = std::getenv("US_NET_CODE")) a.net.setCode(c);
        a.netUi.status.clear();
    } else {
        a.netUi.status = err;
    }
}

static void netJoinGame(App& a) {
    netSaveFields(a);
    std::string err;
    if (!a.net.join(a.netUi.address, a.netUi.code, a.settings.netName, a.netLoopback, &err)) a.netUi.status = err;
    else a.netUi.status = "Connecting to the host...";
}

static void netType(App& a, wchar_t c) {
    NetScreen& ui = a.netUi;
    std::string* field = ui.focus == 1 ? &ui.name : (ui.focus == 2 ? &ui.address : (ui.focus == 3 ? &ui.code : nullptr));
    if (c == L'\t') {
        ui.focus = ui.focus % 3 + 1;
        return;
    }
    if (c == L'\r') {
        if (!ui.inSession && ui.focus >= 2) netJoinGame(a);
        return;
    }
    if (!field) return;
    if (c == L'\b') {
        if (!field->empty()) field->pop_back();
        return;
    }
    if (c < 32 || c > 126) return;
    const size_t limit = ui.focus == 1 ? 16 : (ui.focus == 2 ? 64 : kNetCodeLength);
    if (field->size() >= limit) return;
    char ch = static_cast<char>(c);
    if (ui.focus == 3 && ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
    field->push_back(ch);
}

static void netPaste(App& a, HWND hwnd) {
    if (!OpenClipboard(hwnd)) return;
    if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
        if (const auto* text = static_cast<const wchar_t*>(GlobalLock(h))) {
            for (int i = 0; text[i] && i < 80; ++i)
                if (text[i] >= 32) netType(a, text[i]);
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
}

void handleUi(const UiAction& act) {
    App& a = *gApp;
    switch (act.type) {
    case UiAction::OpenMultiplayer: netOpenPage(a); break;
    case UiAction::NetField: a.netUi.focus = act.param; break;
    case UiAction::NetHost: netHostGame(a); break;
    case UiAction::NetJoin: netJoinGame(a); break;
    case UiAction::NetLeave:
        a.net.leave();
        netBackToPage(a, "");
        break;
    case UiAction::NetStart:
        if (a.net.canStart()) a.net.startMatch(GetTickCount());
        break;
    case UiAction::NetTeam: a.net.requestTeam(act.param == 0 ? Team::T : Team::CT); break;
    case UiAction::NetBack:
        netSaveFields(a);
        a.net.leave();
        a.mode = ScreenMode::MainMenu;
        break;
    case UiAction::StartMatch:
    case UiAction::StartTestPlay: {
        std::string err;
        if (!activateLevel(selectedLevel(), &err)) {
            // Not playable yet: open it in the editor and say what is missing.
            enterEditor(selectedLevel());
            a.editor.flash("Can't play: " + err);
            break;
        }
        a.editorTest = false;
        a.testPlay = act.type == UiAction::StartTestPlay;
        startMatch();
        break;
    }
    case UiAction::LevelPrev:
    case UiAction::LevelNext: {
        if (a.levels.empty()) refreshLevels();
        int n = static_cast<int>(a.levels.size());
        a.settings.levelIndex = (a.settings.levelIndex + (act.type == UiAction::LevelNext ? 1 : -1) + n) % n;
        savePrefs(a.settings);
        break;
    }
    case UiAction::OpenEditor: enterEditor(selectedLevel()); break;
    case UiAction::OpenCharacters: enterOperators(); break;
    case UiAction::OpSide:
        a.opScreen.side = act.param ? Team::CT : Team::T;
        a.opScreen.shown = a.opChoice.forSide(a.opScreen.side);
        a.opScreen.scrollTarget = 0.0f;
        a.opScreen.scrollToShown();
        a.opScreen.scroll = a.opScreen.scrollTarget; // a different list: jump, don't glide
        break;
    case UiAction::OpShow:
        a.opScreen.shown = std::clamp(act.param, 0, operatorCount(a.opScreen.side) - 1);
        a.opScreen.scrollToShown();
        break;
    case UiAction::OpEquip:
        a.opChoice.set(a.opScreen.side, a.opScreen.shown);
        a.opChoice.save(OperatorChoice::defaultPath());
        break;
    case UiAction::OpView: a.opScreen.zoomTarget = act.param ? 1.0f : 0.0f; break;
    case UiAction::OpModCycle: {
        const ModSlot ms = static_cast<ModSlot>(act.param / 2);
        const int dir = (act.param % 2) ? 1 : -1;
        cycleModOption(a.opChoice.modularFor(a.opScreen.side), ms, dir);
        a.opChoice.save(OperatorChoice::defaultPath());
        break;
    }
    case UiAction::OpModRandom:
        randomizeModLoadout(a.opChoice.modularFor(a.opScreen.side), static_cast<uint32_t>(GetTickCount()) ^ 0x5A3C19F1u);
        a.opChoice.save(OperatorChoice::defaultPath());
        break;
    case UiAction::OpModReset:
        a.opChoice.modularFor(a.opScreen.side) = ModularLoadout::defaultFor(a.opScreen.side);
        a.opChoice.save(OperatorChoice::defaultPath());
        break;
    case UiAction::OpPreview:
    case UiAction::OpPanel: break; // drags are handled in wndProc; panel backgrounds swallow clicks
    case UiAction::OpDone: leaveOperators(); break;
    case UiAction::CrPanel:
    case UiAction::CrPreview:
    case UiAction::CrSlider: break; // handled as drags in wndProc
    case UiAction::CrTab: a.creator.setTab(static_cast<CrTab>(act.param)); break;
    case UiAction::CrChoice: a.creator.cycle(static_cast<CrChoice>(act.param / 2), act.param % 2 ? 1 : -1); break;
    case UiAction::CrProfile:
        if (!(a.creator.renaming() && act.param == a.creator.current())) a.creator.select(act.param);
        break;
    case UiAction::CrNew: a.creator.addNew(static_cast<uint32_t>(GetTickCount64()) * 2654435761u); break;
    case UiAction::CrCopy: a.creator.duplicate(); break;
    case UiAction::CrDelete: a.creator.remove(); break;
    case UiAction::CrRename:
        if (a.creator.renaming()) a.creator.endRename(true);
        else a.creator.startRename();
        break;
    case UiAction::CrTeam: a.creator.setTeamProfile(act.param == 0 ? Team::T : Team::CT, a.creator.current()); break;
    case UiAction::CrRandom: a.creator.randomize(static_cast<uint32_t>(GetTickCount64()) * 2246822519u + 1u); break;
    case UiAction::CrReset: a.creator.reset(); break;
    case UiAction::CrDone: leaveCharacters(); break;
    case UiAction::CrView: a.creator.zoomTarget = act.param ? 1.0f : 0.0f; break;
    case UiAction::CrCustom: a.creator.setUseCustom(act.param != 0); break;
    case UiAction::CrGear: a.creator.toggleGear(act.param / 8, act.param % 8); break;
    case UiAction::CrPreviewTeam: a.creator.previewTeam = act.param ? 1 : 0; break;
    case UiAction::EdPanel: break;
    case UiAction::EdTool: a.editor.setTool(static_cast<EdTool>(act.param)); break;
    case UiAction::EdMat: a.editor.setMaterial(static_cast<SurfaceMat>(act.param)); break;
    case UiAction::EdKind:
        a.editor.setKind(act.param == 0 ? BoxKind::Wall : (act.param == 1 ? BoxKind::Crate : BoxKind::Platform));
        break;
    case UiAction::EdProp: a.editor.adjust(static_cast<EdProp>(act.param / 2), (act.param % 2) ? 1 : -1); break;
    case UiAction::EdRotate: a.editor.rotateSelection(); break;
    case UiAction::EdDelete: a.editor.deleteSelection(); break;
    case UiAction::EdDuplicate: a.editor.duplicateSelection(); break;
    case UiAction::EdGround: a.editor.cycleGround(); break;
    case UiAction::EdGrid: a.editor.cycleGrid(act.param); break;
    case UiAction::EdRename: a.editor.beginRename(); break;
    case UiAction::EdNew: a.editor.showNewDialog(); break;
    case UiAction::EdNewSize: a.editor.newSize = std::clamp(act.param, 0, 2); break;
    case UiAction::EdNewStoreys: a.editor.newStoreys = std::clamp(act.param, 1, 2); break;
    case UiAction::EdNewKind: a.editor.newKind = act.param ? 1 : 0; break;
    case UiAction::EdNewCreate: a.editor.createNewLevel(); break;
    case UiAction::EdNewCancel: a.editor.newDialog = false; break;
    case UiAction::EdOpen: a.editor.showOpenDialog(); break;
    case UiAction::EdOpenPick:
        if (act.param >= 0 && act.param < static_cast<int>(a.editor.openList.size())) a.editor.openLevel(a.editor.openList[act.param]);
        break;
    case UiAction::EdOpenCancel: a.editor.openDialog = false; break;
    case UiAction::EdSave:
        if (a.editor.save()) refreshLevels();
        break;
    case UiAction::EdUndo: a.editor.undo(); break;
    case UiAction::EdRedo: a.editor.redo(); break;
    case UiAction::EdTest: testFromEditor(); break;
    case UiAction::EdLighting: a.editor.toggleLightingPreview(); break;
    case UiAction::EdModelView: a.editor.toggleModelView(); break;
    case UiAction::EdPropType: a.editor.setPropType(static_cast<PropType>(std::clamp(act.param, 0, 3))); break;
    case UiAction::EdObjCat: a.editor.setObjectCategory(act.param); break;
    case UiAction::EdObjPick: a.editor.setPropModel(act.param); break;
    case UiAction::EdObjPage: a.editor.pageObjects(act.param); break;
    case UiAction::EdCamPreset: a.editor.setCamPreset(static_cast<EdCamPreset>(std::clamp(act.param, 0, static_cast<int>(EdCamPreset::Count) - 1))); break;
    case UiAction::EdWorkFloor:
        if (act.param == 0) a.editor.setWorkY(0.0f);
        else a.editor.stepWorkFloor(act.param);
        break;
    case UiAction::EdWallThick: a.editor.setWallThickness(act.param / 100.0f); break;
    case UiAction::EdHeightPreset: a.editor.setToolHeightPreset(act.param / 100.0f); break;
    case UiAction::EdExit:
        if (a.editor.dirty() && !a.editor.exitArmed) {
            a.editor.exitArmed = true;
            a.editor.flash("Unsaved changes: SAVE first, or click DISCARD? to leave without saving");
        } else {
            leaveEditorToMenu();
        }
        break;
    case UiAction::SelectTeamT: a.settings.chosenTeam = Team::T; break;
    case UiAction::SelectTeamCT: a.settings.chosenTeam = Team::CT; break;
    case UiAction::SelectShort: a.settings.roundsToWin = 7; break;
    case UiAction::SelectLong: a.settings.roundsToWin = 13; break;
    case UiAction::SelectObjective:
        a.settings.objective = std::clamp(act.param, 0, 2);
        savePrefs(a.settings);
        break;
    case UiAction::SelectTeamSize:
        a.settings.teamSize = std::clamp(act.param, 1, VersusConfig::kMaxTeam);
        savePrefs(a.settings);
        break;
    case UiAction::QuitGame: a.running = false; break;
    case UiAction::ResumeGame:
        a.rebindAction = -1;
        a.mode = ScreenMode::Playing;
        break;
    case UiAction::RestartMatch:
        a.rebindAction = -1;
        if (a.net.role() != NetRole::None) { // back to the lobby: only the host can start the next match
            if (a.net.role() == NetRole::Client && a.game && a.game->phase != Phase::MatchOver) break;
            if (a.net.role() == NetRole::Host) a.net.returnToLobby();
            netBackToPage(a, "");
            break;
        }
        startMatch();
        break;
    case UiAction::ReturnToMenu:
        if (a.game && getGameMap().intel.samplesLearned > 0) saveActiveMapIntel(false);
        a.rebindAction = -1;
        if (a.net.role() != NetRole::None) a.net.leave();
        a.net.detachMatch();
        a.game.reset();
        a.buyOpen = false;
        if (a.editorTest) {
            // Back to editing the level that was being tested.
            a.editorTest = false;
            a.mode = ScreenMode::Editor;
            a.editor.worldDirty = true;
        } else {
            a.mode = ScreenMode::MainMenu;
            a.menuMatchSetupOpen = false;
            refreshLevels();
        }
        break;
    case UiAction::ToggleMute:
        a.muted = !a.muted;
        a.audio.setMuted(a.muted);
        break;
    case UiAction::ToggleScopeMode: a.settings.scopeHold = !a.settings.scopeHold; break;
    case UiAction::ToggleSsao:
        a.settings.ssao = !a.settings.ssao;
        a.settings.ssaoQuality = a.settings.ssao ? std::max(1, a.settings.ssaoQuality) : 0;
        a.settings.graphicsPreset = -1;
        savePrefs(a.settings);
        break;
    case UiAction::ToggleMatchSetup:
        a.menuMatchSetupOpen = !a.menuMatchSetupOpen;
        if (a.menuMatchSetupOpen) a.menuSettingsOpen = false;
        break;
    case UiAction::ImportVpk:
        importVpkMap(a, L"", true);
        break;
    case UiAction::OpenSettings:
        a.menuSettingsOpen = true;
        a.menuMatchSetupOpen = false;
        a.settingsTab = 1;
        a.rebindAction = -1;
        break;
    case UiAction::CloseSettings:
        a.menuSettingsOpen = false;
        a.rebindAction = -1;
        savePrefs(a.settings);
        break;
    case UiAction::SettingsTab:
        a.settingsTab = std::clamp(act.param, 0, 3);
        a.rebindAction = -1;
        break;
    case UiAction::CycleBotSkill:
        a.settings.botSkill = (a.settings.botSkill + 1) % 4;
        if (a.game) a.game->botSkill = a.settings.botSkill;
        savePrefs(a.settings);
        break;
    case UiAction::TrainBotsOnMap:
        trainBotsInteractive(a, 6);
        break;
    case UiAction::MenuHeroRear:
    case UiAction::MenuHeroFront: {
        const int total = totalOperatorCount();
        if (total > 0) {
            const bool isFront = act.type == UiAction::MenuHeroFront;
            int& cur = isFront ? a.settings.menuHeroFront : a.settings.menuHeroRear;
            Team s = Team::T;
            int idx = 0;
            resolveMenuOperator(cur, isFront, s, idx);
            int g = (s == Team::T) ? idx : (operatorCount(Team::T) + idx);
            g = (g + (act.param >= 0 ? 1 : -1) + total) % total;
            cur = g;
            a.menuLoadWait = 2;
            savePrefs(a.settings);
        }
        break;
    }
    case UiAction::MenuRearWeapon:
    case UiAction::MenuFrontWeapon: {
        WeaponId& w = (act.type == UiAction::MenuRearWeapon) ? a.settings.menuRearWeapon : a.settings.menuFrontWeapon;
        std::vector<WeaponId> list;
        for (WeaponId id : kArsenalGuns) list.push_back(id);
        list.push_back(WeaponId::Knife);
        list.push_back(WeaponId::None);
        int pos = 0;
        for (size_t i = 0; i < list.size(); ++i)
            if (list[i] == w) { pos = static_cast<int>(i); break; }
        pos = (pos + (act.param >= 0 ? 1 : -1) + static_cast<int>(list.size())) % static_cast<int>(list.size());
        w = list[pos];
        savePrefs(a.settings);
        break;
    }
    case UiAction::MenuRearSkin:
    case UiAction::MenuFrontSkin: {
        int& sk = (act.type == UiAction::MenuRearSkin) ? a.settings.menuRearSkin : a.settings.menuFrontSkin;
        std::vector<int> choices;
        for (int i = 0; i < static_cast<int>(std::size(kWeaponSkins)); ++i) choices.push_back(i);
        for (size_t i = 0; i < a.settings.wraps.size(); ++i) choices.push_back(kWrapSkinBase + static_cast<int>(i));
        int pos = 0;
        for (size_t i = 0; i < choices.size(); ++i)
            if (choices[i] == sk) { pos = static_cast<int>(i); break; }
        pos = (pos + (act.param >= 0 ? 1 : -1) + static_cast<int>(choices.size())) % static_cast<int>(choices.size());
        sk = choices[pos];
        savePrefs(a.settings);
        break;
    }
    case UiAction::MenuRearPose:
        a.settings.menuRearPose = std::clamp(act.param, 0, 3);
        savePrefs(a.settings);
        break;
    case UiAction::MenuFrontPose:
        a.settings.menuFrontPose = std::clamp(act.param, 0, 3);
        savePrefs(a.settings);
        break;
    case UiAction::MenuRearYaw:
        a.settings.menuRearYaw = std::clamp(a.settings.menuRearYaw + act.param, -75, 75);
        savePrefs(a.settings);
        break;
    case UiAction::MenuFrontYaw:
        a.settings.menuFrontYaw = std::clamp(a.settings.menuFrontYaw + act.param, -75, 75);
        savePrefs(a.settings);
        break;
    case UiAction::MenuBgPick: {
        std::wstring pic = choosePicture(a.hwnd);
        if (!pic.empty()) {
            // Copy into textures\menu_bg_custom.<ext> or store direct UTF-8 path cleanly
            std::string utf8;
            int n = WideCharToMultiByte(CP_UTF8, 0, pic.c_str(), -1, nullptr, 0, nullptr, nullptr);
            if (n > 1) {
                utf8.resize(n - 1);
                WideCharToMultiByte(CP_UTF8, 0, pic.c_str(), -1, utf8.data(), n, nullptr, nullptr);
                a.settings.menuBgPath = utf8;
                savePrefs(a.settings);
            }
        }
        break;
    }
    case UiAction::MenuBgReset:
        a.settings.menuBgPath.clear();
        savePrefs(a.settings);
        break;
    case UiAction::MenuBgBlur:
        a.settings.menuBgBlur = std::clamp(a.settings.menuBgBlur + (act.param >= 0 ? 0.10f : -0.10f), 0.0f, 1.0f);
        savePrefs(a.settings);
        break;
    case UiAction::MenuBgDark:
        a.settings.menuBgDarkness = std::clamp(a.settings.menuBgDarkness + (act.param >= 0 ? 0.08f : -0.08f), 0.0f, 0.90f);
        savePrefs(a.settings);
        break;
    case UiAction::MenuDesignReset:
        a.settings.menuHeroRear = 0;
        a.settings.menuHeroFront = operatorCount(Team::T);
        a.settings.menuRearWeapon = WeaponId::M4A4;
        a.settings.menuFrontWeapon = WeaponId::M4A1S;
        a.settings.menuRearSkin = 0;
        a.settings.menuFrontSkin = 0;
        a.settings.menuRearPose = 0;
        a.settings.menuFrontPose = 1;
        a.settings.menuRearYaw = 0;
        a.settings.menuFrontYaw = 0;
        a.settings.menuBgPath.clear();
        a.settings.menuBgBlur = 0.0f;
        a.settings.menuBgDarkness = 0.35f;
        a.menuLoadWait = 2;
        savePrefs(a.settings);
        break;
    case UiAction::EdImportModel:
        importCustom3dModel(a);
        break;
    case UiAction::StartRebind:
        a.rebindAction = (act.param >= 0 && act.param < kBindCount) ? act.param : -1;
        break;
    case UiAction::ResetKeybinds:
        a.settings.binds.resetDefaults();
        a.rebindAction = -1;
        savePrefs(a.settings);
        break;
    case UiAction::CyclePreset: {
        int next = (a.settings.graphicsPreset >= 0 && a.settings.graphicsPreset <= 3) ? ((a.settings.graphicsPreset + 1) % 4) : 3;
        applyGraphicsPreset(a.settings, next);
        savePrefs(a.settings);
        break;
    }
    case UiAction::CycleShadows:
        a.settings.shadowQuality = (a.settings.shadowQuality + 1) % 4;
        a.settings.graphicsPreset = -1;
        savePrefs(a.settings);
        break;
    case UiAction::CycleMsaa: {
        static const int kMsaa[] = {1, 2, 4, 8};
        int k = 0;
        for (int i = 0; i < 4; ++i)
            if (kMsaa[i] == a.settings.msaa) k = i;
        a.settings.msaa = kMsaa[(k + 1) % 4];
        a.settings.graphicsPreset = -1;
        savePrefs(a.settings);
        break;
    }
    case UiAction::CycleSsao: {
        int cur = a.settings.ssao ? std::clamp(a.settings.ssaoQuality, 1, 2) : 0;
        int next = (cur + 1) % 3;
        a.settings.ssao = next > 0;
        a.settings.ssaoQuality = next;
        a.settings.graphicsPreset = -1;
        savePrefs(a.settings);
        break;
    }
    case UiAction::CycleAniso: {
        static const int kAniso[] = {1, 4, 8, 16};
        int k = 3;
        for (int i = 0; i < 4; ++i)
            if (kAniso[i] == a.settings.anisotropy) k = i;
        a.settings.anisotropy = kAniso[(k + 1) % 4];
        a.settings.graphicsPreset = -1;
        savePrefs(a.settings);
        break;
    }
    case UiAction::CycleBloom:
        a.settings.bloomQuality = (a.settings.bloomQuality + 1) % 3;
        a.settings.graphicsPreset = -1;
        savePrefs(a.settings);
        break;
    case UiAction::CycleSharpen:
        a.settings.sharpen = (a.settings.sharpen + 1) % 4;
        a.settings.graphicsPreset = -1;
        savePrefs(a.settings);
        break;
    case UiAction::CycleEffects:
        a.settings.effectsQuality = (a.settings.effectsQuality + 1) % 4;
        a.settings.graphicsPreset = -1;
        savePrefs(a.settings);
        break;
    case UiAction::CycleLightingMood:
        a.settings.lightingMood = (a.settings.lightingMood + 1) % 4;
        savePrefs(a.settings);
        break;
    case UiAction::CycleRenderScale: {
        static const int kScales[] = {0, 100, 125, 150, 85, 75, 67, 50}; // 0 = auto; 125/150 = SSAA
        int k = 0;
        for (int i = 0; i < 8; ++i)
            if (kScales[i] == a.settings.renderScale) k = i;
        a.settings.renderScale = kScales[(k + 1) % 8];
        savePrefs(a.settings);
        break;
    }
    case UiAction::ToggleVsync:
        a.settings.vsync = !a.settings.vsync;
        savePrefs(a.settings);
        break;
    case UiAction::ToggleFps:
        a.settings.showFps = !a.settings.showFps;
        savePrefs(a.settings);
        break;
    case UiAction::ToggleGunPosition:
        a.settings.centredGun = !a.settings.centredGun;
        savePrefs(a.settings);
        break;
    case UiAction::ToggleCornerSlice:
        a.settings.cornerSlice = !a.settings.cornerSlice;
        savePrefs(a.settings);
        break;
    case UiAction::CycleEnemyLabels:
        a.settings.enemyLabelMode = (a.settings.enemyLabelMode + 1) % 3;
        savePrefs(a.settings);
        break;
    case UiAction::ToggleGunReflections:
        a.settings.gunReflections = !a.settings.gunReflections;
        savePrefs(a.settings);
        break;
    case UiAction::OpenLoadout: openLoadout(); break;
    case UiAction::LoDone: closeLoadout(); break;
    case UiAction::LoView: {
        const WeaponId w = static_cast<WeaponId>(act.param);
        a.loadoutView = w;
        // Clicking a rifle or handgun equips it right away (and swaps it live during a match).
        if (inArsenal(w)) {
            const WeaponSlot slot = getWeaponSpec(w).slot;
            if (slot == WeaponSlot::Primary && a.settings.primaryPick != w) {
                a.settings.primaryPick = w;
                if (a.game && a.loadoutReturn == ScreenMode::Playing)
                    if (Player* me = localPlayer(); me && canChooseWeapons(*a.game, *me)) tryBuyWeapon(*a.game, *me, w);
            } else if (slot == WeaponSlot::Secondary && a.settings.secondaryPick != w) {
                a.settings.secondaryPick = w;
                if (a.game && a.loadoutReturn == ScreenMode::Playing)
                    if (Player* me = localPlayer(); me && canChooseWeapons(*a.game, *me)) tryBuyWeapon(*a.game, *me, w);
            }
        }
        break;
    }
    case UiAction::LoSkin: setGunFinish(a.loadoutView, clampSkin(act.param)); break;
    case UiAction::LoDot:
        if (inArsenal(a.loadoutView)) {
            a.settings.dotColor[static_cast<int>(a.loadoutView)] = act.param == 1 ? 1u : 0u;
            savePrefs(a.settings);
        }
        break;
    case UiAction::LoTab: a.loadoutTab = act.param == 1 ? 1 : 0; break;
    case UiAction::LoWrap:
        if (act.param >= 0 && act.param < static_cast<int>(a.settings.wraps.size())) {
            setGunFinish(a.loadoutView, kWrapSkinBase + act.param);
            savePrefs(a.settings);
        }
        break;
    case UiAction::LoWrapNew: beginWrapEdit(-1); break;
    case UiAction::LoWrapEdit: beginWrapEdit(act.param); break;
    case UiAction::WrPick: pickWrapPicture(); break;
    case UiAction::WrSlider: break; // handled as drags in wndProc
    case UiAction::WrFinish:
        a.wrapEdit.finish = std::clamp(act.param, 0, 2);
        a.renderer.setWrapEdit(&a.wrapEdit);
        break;
    case UiAction::WrSave: saveWrapEdit(); break;
    case UiAction::WrCancel: endWrapEdit(); break;
    case UiAction::WrDelete: deleteWrap(a.wrapEditIndex); break;
    case UiAction::Volume: {
        float* vol[3] = {&a.settings.volume, &a.settings.effectsVolume, &a.settings.uiVolume};
        int ch = std::clamp(act.param / 2, 0, 2);
        float step = (act.param & 1) ? 0.05f : -0.05f;
        *vol[ch] = std::clamp(std::round((*vol[ch] + step) * 20.0f) / 20.0f, 0.0f, 1.0f);
        if (ch == 0 && step > 0.0f && a.muted) { // turning the volume up unmutes
            a.muted = false;
            a.audio.setMuted(false);
        }
        a.audio.setVolume(a.settings.volume);
        a.audio.setEffectsVolume(a.settings.effectsVolume);
        a.audio.setUiVolume(a.settings.uiVolume);
        break;
    }
    case UiAction::SensDown: a.settings.sensitivity = std::max(0.2f, a.settings.sensitivity - 0.1f); break;
    case UiAction::SensUp: a.settings.sensitivity = std::min(10.0f, a.settings.sensitivity + 0.1f); break;
    case UiAction::BuyWeapon: {
        PlayerInput in;
        in.buyItem = static_cast<WeaponId>(act.param);
        a.buyQueue.push_back(in);
        break;
    }
    case UiAction::SellWeapon: {
        PlayerInput in;
        in.sellItem = static_cast<WeaponId>(act.param);
        a.buyQueue.push_back(in);
        break;
    }
    case UiAction::BuyGear: {
        PlayerInput in;
        in.buyGear = act.param;
        a.buyQueue.push_back(in);
        break;
    }
    case UiAction::CloseBuy: a.buyOpen = false; break;
    default: break;
    }
}

void cycleSpectate(int dir) {
    App& a = *gApp;
    Player* me = localPlayer();
    if (!me || !a.game) return;
    std::vector<int> ids;
    for (const Player& p : a.game->players) {
        if (p.alive && p.team == me->team && p.id != me->id) ids.push_back(p.id);
    }
    if (ids.empty()) {
        for (const Player& p : a.game->players) {
            if (p.alive && p.id != me->id) ids.push_back(p.id);
        }
    }
    if (ids.empty()) {
        a.spectateId = -1;
        return;
    }
    int idx = -1;
    for (size_t i = 0; i < ids.size(); ++i) {
        if (ids[i] == a.spectateId) idx = static_cast<int>(i);
    }
    idx = idx < 0 ? 0 : (idx + dir + static_cast<int>(ids.size())) % static_cast<int>(ids.size());
    a.spectateId = ids[idx];
}

int viewerId() {
    App& a = *gApp;
    Player* me = localPlayer();
    if (!me) return -1;
    if (me->alive) {
        a.spectateId = -1;
        return me->id;
    }
    // Hold on the dead player's camera for the live Killcam until it expires or the user clicks to spectate.
    if (me->deathReport.valid && me->deathReport.killcamT > 0.0f && a.spectateId < 0) return me->id;
    const Player* spec = a.game ? findPlayer(*a.game, a.spectateId) : nullptr;
    if (!spec || !spec->alive) {
        cycleSpectate(1);
        spec = findPlayer(*a.game, a.spectateId);
    }
    return spec ? spec->id : me->id;
}

bool settingsOverlayOpen(const App& a) {
    return a.mode == ScreenMode::Paused || (a.mode == ScreenMode::MainMenu && a.menuSettingsOpen);
}

void commitRebind(App& a, int vk) {
    if (a.rebindAction < 0 || a.rebindAction >= kBindCount) {
        a.rebindAction = -1;
        return;
    }
    if (vk == VK_ESCAPE) {
        a.rebindAction = -1;
        return;
    }
    if (a.settings.binds.setKey(static_cast<BindAction>(a.rebindAction), vk)) {
        a.rebindAction = -1;
        savePrefs(a.settings);
    }
}

void onKeyPress(int vk) {
    App& a = *gApp;
    if (settingsOverlayOpen(a) && a.rebindAction >= 0) {
        commitRebind(a, vk);
        return;
    }
    const KeyBinds& kb = a.settings.binds;
    if (a.mode == ScreenMode::Multiplayer) {
        if (vk == VK_ESCAPE) handleUi({a.net.role() != NetRole::None ? UiAction::NetLeave : UiAction::NetBack, 0});
        else if (vk == VK_F11) toggleFullscreen();
        else if (vk == 'V' && (GetKeyState(VK_CONTROL) & 0x8000)) netPaste(a, a.hwnd);
        return;
    }
    if (a.mode == ScreenMode::Loadout) {
        if (a.wrapEditing && vk == VK_ESCAPE) endWrapEdit(); // Esc cancels the wrap editor first
        else if (vk == VK_ESCAPE || (vk == kb.key(BindAction::Loadout) && !a.wrapEditing)) closeLoadout();
        else if (vk == VK_F11) toggleFullscreen();
        return;
    }
    if (a.mode == ScreenMode::Operators) {
        if (vk == VK_ESCAPE) leaveOperators();
        else if (vk == VK_F11) toggleFullscreen();
        else if (vk == VK_UP || vk == 'W') browseOperators(a, -1);
        else if (vk == VK_DOWN || vk == 'S') browseOperators(a, 1);
        else if (vk == VK_RETURN && a.opScreen.shownSlot() >= 0) handleUi({UiAction::OpEquip, 0});
        return;
    }
    if (a.mode == ScreenMode::Characters) {
        if (a.creator.renaming()) return; // typing: Enter / Esc / Backspace arrive as WM_CHAR
        if (vk == VK_ESCAPE) leaveCharacters();
        else if (vk == VK_F11) toggleFullscreen();
        return;
    }
    if (a.mode == ScreenMode::Editor) {
        bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        if (vk == VK_F11) toggleFullscreen();
        else if (vk == VK_F5 && !a.editor.renaming()) testFromEditor();
        else a.editor.keyPress(vk, ctrl, shift);
        return;
    }
    if (vk == VK_ESCAPE) {
        if (a.mode == ScreenMode::MainMenu && a.menuSettingsOpen) {
            a.menuSettingsOpen = false;
            a.rebindAction = -1;
            savePrefs(a.settings);
        } else if (a.mode == ScreenMode::MainMenu && a.menuMatchSetupOpen) {
            a.menuMatchSetupOpen = false;
        } else if (a.mode == ScreenMode::Playing) {
            if (a.buyOpen) a.buyOpen = false;
            else if (a.game && a.game->phase != Phase::MatchOver) a.mode = ScreenMode::Paused;
        } else if (a.mode == ScreenMode::Paused) {
            a.rebindAction = -1;
            a.mode = ScreenMode::Playing;
        }
        return;
    }
    if (vk == VK_F11) {
        toggleFullscreen();
        return;
    }
    if (vk == kb.key(BindAction::LightingMood)) {
        a.settings.lightingMood = (a.settings.lightingMood + 1) % 4;
        savePrefs(a.settings);
        return;
    }
    if (a.mode != ScreenMode::Playing) return;
    if (vk == kb.key(BindAction::Flashlight)) a.renderer.toggleFlashlight();
    else if (vk == kb.key(BindAction::Laser)) a.renderer.toggleLaser();
    else if (vk == kb.key(BindAction::NightVision)) a.renderer.toggleNvg();
    else if (vk == kb.key(BindAction::Loadout) && a.game) {
        Player* me = localPlayer();
        if (a.buyOpen) a.buyOpen = false;
        else if (me && a.game->freeArsenal && canChooseWeapons(*a.game, *me)) openLoadout();
        else if (me && canChooseWeapons(*a.game, *me)) a.buyOpen = true;
    } else if (vk == kb.key(BindAction::Slot1)) a.pendingSlot = 1;
    else if (vk == kb.key(BindAction::Slot2)) a.pendingSlot = 2;
    else if (vk == kb.key(BindAction::Slot3)) a.pendingSlot = 3;
    else if (vk == kb.key(BindAction::Slot4)) a.pendingSlot = 4;
    else if (vk == kb.key(BindAction::Slot5)) a.pendingSlot = 5;
}

PlayerInput buildInput() {
    App& a = *gApp;
    PlayerInput in;
    // Feed visual breathing sway into simulation aim so shots land exactly where the swaying sight points.
    in.yaw = wrapAngle(a.camYaw + a.renderer.breathYaw());
    in.pitch = clampf(a.camPitch + a.renderer.breathPitch(), -1.42f, 1.42f);
    in.hipAimDrop = a.settings.centredGun ? kHipAimDropDeg * kPi / 180.0f : 0.0f; // crosshair just over the centred gun
    Player* me = localPlayer();
    if (a.mode == ScreenMode::Playing && a.active) {
        const KeyBinds& kb = a.settings.binds;
        auto held = [&](BindAction act) { return a.keys[kb.key(act)]; };
        auto edge = [&](BindAction act) { return a.keyPressed[kb.key(act)]; };
        in.forward = (held(BindAction::MoveForward) ? 1.0f : 0.0f) - (held(BindAction::MoveBack) ? 1.0f : 0.0f);
        in.strafe = (held(BindAction::MoveRight) ? 1.0f : 0.0f) - (held(BindAction::MoveLeft) ? 1.0f : 0.0f);
        in.jump = held(BindAction::Jump);
        in.crouch = held(BindAction::Crouch);
        in.prone = held(BindAction::Prone) || edge(BindAction::Prone);
        in.sprint = held(BindAction::Sprint);
        in.reload = held(BindAction::Reload) || edge(BindAction::Reload);
        in.use = held(BindAction::Use);
        in.drop = held(BindAction::DropWeapon) || edge(BindAction::DropWeapon);
        const bool defaultQSwitch = kb.key(BindAction::QuickSwitch) == 'Q';
        const bool defaultEUse = kb.key(BindAction::Use) == 'E';
        in.quickSwitch = defaultQSwitch ? a.qQuickTap : (held(BindAction::QuickSwitch) || edge(BindAction::QuickSwitch));
        a.qQuickTap = false;
        in.inspect = held(BindAction::Inspect) || edge(BindAction::Inspect);
        in.ping = held(BindAction::Ping) || edge(BindAction::Ping) || (!kb.isBound(VK_MBUTTON) && a.mmbPressed);
        a.mmbPressed = false;
        // Tactical corner lean: bound LeanLeft/LeanRight lean immediately; default Q/E also lean when held > 0.16 s,
        // except when holding E to plant or defuse the bomb so the camera stays steady during bomb interactions.
        bool busyWithBomb = false;
        if (a.game && a.game->phase == Phase::Live && me && me->alive) {
            char siteLbl = 'A';
            if (me->hasC4 && isPlayerInBombSite(getGameMap(), *me, siteLbl)) busyWithBomb = true;
            if (me->team == Team::CT && a.game->bomb.state == BombState::Planted &&
                length(me->pos - a.game->bomb.pos) <= MatchConfig::kUseRadius)
                busyWithBomb = true;
        }
        const bool holdQLean = defaultQSwitch && a.keys['Q'] && a.qHoldTime > 0.16f;
        const bool holdELean = defaultEUse && !busyWithBomb && a.keys['E'] && a.eHoldTime > 0.16f;
        float leanL = (held(BindAction::LeanLeft) || holdQLean) ? 1.0f : 0.0f;
        float leanR = (held(BindAction::LeanRight) || holdELean) ? 1.0f : 0.0f;
        in.lean = leanR - leanL;
        in.cornerSlice = a.settings.cornerSlice;
        bool alive = me && me->alive;
        if (a.captured && alive) {
            in.fire = held(BindAction::Fire) || edge(BindAction::Fire);
            in.altFire = held(BindAction::Aim) || edge(BindAction::Aim);
            in.aimHold = a.settings.scopeHold;
        }
        if (alive && me) {
            if (a.pendingSlot == 4 && me->activeSlot == WeaponSlot::Grenade && me->grenades.size() > 1) {
                int next = (me->activeGrenadeIdx + 1) % static_cast<int>(me->grenades.size());
                in.selectGrenade = me->grenades[next];
            } else if (a.pendingSlot > 0) {
                in.selectSlot = a.pendingSlot;
            } else if (int notches = a.wheelDelta / WHEEL_DELTA; notches != 0) {
                // One weapon per notch (high-resolution and smooth-scrolling wheels send many small messages per notch,
                // which used to switch once per message and skip through the list). Down = next, up = previous; every
                // gun carried and each grenade is its own stop.
                a.wheelDelta -= notches * WHEEL_DELTA;
                struct Stop {
                    int slot;
                    WeaponId w; // the gun (slots 1 and 2) or grenade (4)
                };
                std::vector<Stop> stops;
                auto guns = [&](int slot, const std::vector<WeaponId>& owned, WeaponId held) {
                    if (owned.empty() && held != WeaponId::None) stops.push_back({slot, held});
                    for (WeaponId w : owned) stops.push_back({slot, w});
                };
                guns(1, me->ownedPrimaries, me->primary);
                guns(2, me->ownedSecondaries, me->secondary);
                if (me->hasKnife) stops.push_back({3, WeaponId::None});
                for (WeaponId g : me->grenades) {
                    bool dup = false;
                    for (const Stop& st : stops) dup = dup || st.w == g;
                    if (!dup) stops.push_back({4, g});
                }
                if (me->hasC4) stops.push_back({5, WeaponId::None});
                const int cur = static_cast<int>(me->activeSlot) + 1;
                const WeaponId held = me->activeWeapon();
                int idx = 0;
                for (size_t i = 0; i < stops.size(); ++i)
                    if (stops[i].slot == cur && (stops[i].w == WeaponId::None || stops[i].w == held)) idx = static_cast<int>(i);
                if (!stops.empty()) {
                    const int n = static_cast<int>(stops.size());
                    const Stop& to = stops[((idx - notches) % n + n) % n];
                    if (to.slot == 4) in.selectGrenade = to.w;
                    else if (to.slot <= 2) in.selectGun = to.w;
                    else in.selectSlot = to.slot;
                }
            }
        }
    }
    if (!a.buyQueue.empty()) {
        const PlayerInput& b = a.buyQueue.front();
        in.buyItem = b.buyItem;
        in.buyGear = b.buyGear;
        in.sellItem = b.sellItem;
        a.buyQueue.pop_front();
    }
    a.lmbPressed = a.rmbPressed = false;
    std::fill(std::begin(a.keyPressed), std::end(a.keyPressed), false);
    a.pendingSlot = -1;
    a.wheelIdle += kTickDt;
    if (a.wheelIdle > 0.6f || !(me && me->alive)) a.wheelDelta = 0;
    return in;
}

static void ragdollDemoTick(GameState& s) {
    App& a = *gApp;
    Player* me = humanPlayer(s);
    if (!me || !me->alive) return;
    a.demoTimer += kTickDt;
    if (a.demoStage == 0 && a.demoTimer > 1.2f) {
        a.demoTarget = -1;
        for (Player& p : s.players)
            if (!p.human && p.alive && p.team != me->team) {
                a.demoTarget = p.id;
                break;
            }
        if (Player* p = findPlayer(s, a.demoTarget)) {
            Vec3 fwd{std::sin(a.camYaw), 0.0f, std::cos(a.camYaw)};
            Vec3 right{fwd.z, 0.0f, -fwd.x};
            float side = (a.demoKills % 3 - 1) * 0.6f;
            p->pos = me->pos + fwd * 3.2f + right * side;
            p->prevPos = p->pos;
            p->vel = {};
            p->yaw = p->prevYaw = wrapAngle(a.camYaw + kPi + (a.demoKills % 2 ? 0.5f : -0.3f));
            a.demoStage = 1;
            a.demoTimer = 0.0f;
        }
    } else if (a.demoStage == 1 && a.demoTimer > 0.6f) {
        if (Player* p = findPlayer(s, a.demoTarget); p && p->alive) {
            p->alive = false;
            p->health = 0.0f;
            SimEvent kev{SimEventKind::PlayerKill};
            kev.sourceId = me->id;
            kev.targetId = p->id;
            kev.weapon = WeaponId::M4A4;
            kev.flag = a.demoKills % 2 == 1; // every other one is a headshot
            s.events.push_back(kev);
            ++a.demoKills;
        }
        a.demoStage = 0;
        a.demoTimer = -2.5f; // watch the body settle before the next one
    }
}

static void hitDemoTick(GameState& s) {
    App& a = *gApp;
    Player* me = humanPlayer(s);
    if (!me || !me->alive) return;
    Player* p = findPlayer(s, a.demoTarget);
    if (!p || !p->alive) {
        a.demoTimer += kTickDt;
        if (a.demoTimer < 0.0f) return; // the last one is still falling
        p = nullptr;
        for (Player& q : s.players)
            if (!q.human && q.alive && q.team != me->team) {
                p = &q;
                break;
            }
        if (!p) return;
        a.demoTarget = p->id;
        a.demoStage = 0;
        a.demoTimer = 0.0f;
    }
    // Stand it in front of the camera, turned a little so the body is seen three-quarter on.
    Vec3 fwd{std::sin(a.camYaw), 0.0f, std::cos(a.camYaw)};
    Vec3 right{fwd.z, 0.0f, -fwd.x};
    p->pos = me->pos + fwd * 2.3f - right * 0.65f; // left of the weapon in view
    p->prevPos = p->pos;
    p->vel = {};
    p->yaw = p->prevYaw = wrapAngle(a.camYaw + kPi - 0.6f);
    p->health = 100.0f;
    a.demoTimer += kTickDt;
    if (a.demoTimer < 1.1f) return;
    a.demoTimer = 0.0f;
    struct Spot {
        Vec3 local; // character space: +X right, +Y up, +Z forward (metres)
        int group;
    };
    static const Spot spots[] = {{{0.04f, 1.36f, 0.13f}, HitChest},     {{0.0f, 1.66f, 0.09f}, HitHead},
                                 {{-0.05f, 1.04f, 0.13f}, HitStomach}, {{0.11f, 0.62f, 0.06f}, HitLegs},
                                 {{-0.20f, 1.42f, 0.04f}, HitChest},   {{0.20f, 1.42f, 0.04f}, HitChest},
                                 {{0.04f, 1.36f, 0.13f}, HitChest}};
    const int n = static_cast<int>(sizeof(spots) / sizeof(spots[0]));
    const Spot& sp = spots[a.demoStage % n];
    float c = std::cos(p->yaw), sn = std::sin(p->yaw);
    Vec3 world = p->pos + Vec3{sp.local.x * c + sp.local.z * sn, sp.local.y, -sp.local.x * sn + sp.local.z * c};
    Vec3 eye = me->pos + Vec3{0.0f, MatchConfig::kStandEye, 0.0f};
    Vec3 dir = normalize(world - eye);
    SimEvent imp{SimEventKind::BulletImpact};
    imp.pos = world;
    imp.endPos = dir * -1.0f;
    imp.dir = dir;
    imp.flag = true;
    imp.weapon = WeaponId::M4A4;
    imp.sourceId = me->id;
    imp.targetId = p->id;
    imp.group = static_cast<uint8_t>(sp.group);
    s.events.push_back(imp);
    if (a.demoStage % n == n - 1) { // the last one kills: the body falls from where the bullet struck
        p->alive = false;
        p->health = 0.0f;
        SimEvent kev{SimEventKind::PlayerKill};
        kev.sourceId = me->id;
        kev.targetId = p->id;
        kev.weapon = WeaponId::M4A4;
        s.events.push_back(kev);
        a.demoTarget = -1;
        a.demoTimer = -2.5f;
    }
    ++a.demoStage;
}

static void motionDemoTick(GameState& s) {
    App& a = *gApp;
    Player* me = humanPlayer(s);
    if (!me) return;
    Player* p = findPlayer(s, a.demoTarget);
    if (!p || !p->alive) {
        p = nullptr;
        for (Player& q : s.players)
            if (!q.human && q.alive && q.team != me->team) {
                p = &q;
                break;
            }
        if (!p) return;
        a.demoTarget = p->id;
        a.demoLastPos = p->pos;
    }
    // mode 0 stand (turning on the spot now and then), 1 across facing the way it goes, 2 across facing the
    // camera (strafing), 3 toward and away facing the camera (backpedalling)
    struct Stage {
        float dur, speed;
        int mode;
        bool crouch;
    };
    // The game's speeds: walk 2.5 m/s (the default), sprint 6.8 (Shift, forward only), crouch-walk 1.8.
    static const Stage kStages[] = {{6.0f, 0.0f, 0, false}, {6.0f, 2.5f, 1, false}, {6.0f, 6.8f, 1, false},
                                    {6.0f, 2.5f, 2, false}, {6.0f, 2.5f, 3, false}, {6.0f, 1.8f, 1, true},
                                    {5.0f, 0.0f, 0, true},  {6.0f, 1.2f, 1, false}};
    const int ns = static_cast<int>(sizeof(kStages) / sizeof(kStages[0]));
    a.demoTimer += kTickDt;
    if (a.demoTimer > kStages[a.demoStage % ns].dur) {
        a.demoTimer = 0.0f;
        ++a.demoStage;
        a.demoAlong = 0.0f;
        a.demoSign = 1.0f;
    }
    const Stage& st = kStages[a.demoStage % ns];
    if (!a.demoYawSet) {
        a.demoYaw = a.camYaw;
        a.demoYawSet = true;
    }
    Vec3 fwd{std::sin(a.demoYaw), 0.0f, std::cos(a.demoYaw)};
    Vec3 right{fwd.z, 0.0f, -fwd.x};
    float lim = st.mode == 3 ? 2.0f : 3.0f;
    a.demoAlong += a.demoSign * st.speed * kTickDt;
    if (a.demoAlong > lim) {
        a.demoAlong = lim;
        a.demoSign = -1.0f;
    } else if (a.demoAlong < -lim) {
        a.demoAlong = -lim;
        a.demoSign = 1.0f;
    }
    Vec3 axis = st.mode == 3 ? fwd : right;
    Vec3 pos = me->pos + fwd * (st.mode == 3 ? 4.6f : 3.6f) + axis * a.demoAlong;
    Vec3 vel = st.speed > 0.0f ? axis * (a.demoSign * st.speed) : Vec3{};
    float face = wrapAngle(a.demoYaw + kPi);
    float yaw = face;
    if (st.mode == 1) yaw = std::atan2(vel.x, vel.z);
    if (st.mode == 0) yaw = wrapAngle(face + (static_cast<int>(a.demoTimer / 2.0f) % 2 ? 0.9f : 0.0f));
    p->prevPos = a.demoLastPos;
    p->pos = pos;
    a.demoLastPos = pos;
    p->vel = vel;
    p->prevYaw = p->yaw;
    p->yaw = yaw;
    p->pitch = 0.0f;
    p->duck = st.crouch ? 1.0f : 0.0f;
    p->crouch = st.crouch;
    p->walking = st.speed > 0.0f && st.speed < 4.0f;
    p->sprinting = st.speed >= 4.0f && st.mode == 1;
    p->grounded = true;
    // The camera follows the character (centred, looking slightly down at it).
    Vec3 to = pos - me->pos;
    a.camYaw = std::atan2(to.x, to.z);
    a.camPitch = -0.20f;
}

static void fxDemoTick(GameState& s) {
    App& a = *gApp;
    Player* me = humanPlayer(s);
    if (!me) return;
    a.demoTimer += kTickDt;
    if (a.demoTimer < 3.0f) return;
    a.demoTimer = 0.0f;
    const GameMap& map = getGameMap();
    Vec3 eye = playerEyePos(*me);
    Vec3 fwd{std::sin(a.camYaw), 0.0f, std::cos(a.camYaw)};
    Vec3 right{fwd.z, 0.0f, -fwd.x};
    std::vector<PlayerHitbox> none;
    switch (a.fxStage++ % 6) {
    case 0: // a spray of bullet impacts on whatever is ahead
        for (int k = 0; k < 10; ++k) {
            Vec3 dir = normalize(fwd * 0.55f - right * 0.85f + right * ((k % 5) * 0.05f) + Vec3{0.0f, (k / 5) * 0.06f - 0.02f, 0.0f});
            RayHit h = raycastWorld(map, eye, dir, 60.0f, none, -1);
            if (!h.hit) continue;
            SimEvent imp{SimEventKind::BulletImpact};
            imp.pos = h.point;
            imp.endPos = h.normal;
            imp.mat = static_cast<uint8_t>(h.mat);
            s.events.push_back(imp);
        }
        break;
    case 1: // hits on a body standing in front
        for (Player& p : s.players)
            if (!p.human && p.alive && p.team != me->team) {
                p.pos = me->pos + fwd * 3.0f;
                p.prevPos = p.pos;
                p.yaw = p.prevYaw = wrapAngle(a.camYaw + kPi);
                for (int k = 0; k < 3; ++k) {
                    SimEvent imp{SimEventKind::BulletImpact};
                    imp.pos = p.pos + Vec3{(k - 1) * 0.12f, 1.2f + k * 0.1f, 0.0f} - fwd * 0.2f;
                    imp.endPos = fwd * -1.0f;
                    imp.flag = true;
                    s.events.push_back(imp);
                }
                break;
            }
        break;
    case 2: { // HE grenade
        SimEvent e{SimEventKind::HeExplode};
        e.pos = me->pos + fwd * 7.0f + right * 1.0f;
        s.events.push_back(e);
        break;
    }
    case 3: // smoke grenade
        s.smokes.push_back({me->pos + fwd * 8.0f + Vec3{0, 1.2f, 0}, 3.8f, 10.0f, 10.0f});
        break;
    case 4: { // molotov
        SimEvent e{SimEventKind::MolotovBurst};
        e.pos = me->pos + fwd * 6.0f - right * 1.5f;
        s.events.push_back(e);
        s.fires.push_back({e.pos, 3.4f, 5.0f, -1, Team::T, 0.0f});
        break;
    }
    default: { // flashbang
        SimEvent e{SimEventKind::FlashExplode};
        e.pos = me->pos + fwd * 6.0f + Vec3{0, 1.5f, 0};
        s.events.push_back(e);
        break;
    }
    }
}

void simTick() {
    App& a = *gApp;
    GameState& s = *a.game;
    PlayerInput in = buildInput();
    if (a.net.status() == NetStatus::Match) {
        // The rifle and handgun picked in the menu or Weapons page go to the host, which is the one that hands them out.
        if (a.netPick != a.settings.primaryPick && inArsenal(a.settings.primaryPick)) {
            in.buyItem = a.settings.primaryPick;
            a.netPick = a.settings.primaryPick;
        } else if (a.netSecondaryPick != a.settings.secondaryPick && inArsenal(a.settings.secondaryPick)) {
            in.buyItem = a.settings.secondaryPick;
            a.netSecondaryPick = a.settings.secondaryPick;
        }
        if (a.net.role() == NetRole::Host) a.net.hostTick(s, in, kTickDt, netNow());
        else a.net.clientTick(s, in, kTickDt, netNow());
        if (!a.game) return;
    } else if (a.net.role() == NetRole::None) {
        tickMatch(s, kTickDt, in);
    }
    if (a.ragdollDemo) ragdollDemoTick(s);
    if (a.fxDemo) fxDemoTick(s);
    if (a.motionDemo) motionDemoTick(s);
    if (a.hitDemo) hitDemoTick(s);
    if (s.hasLookReset) {
        a.camYaw = s.lookResetYaw;
        a.camPitch = s.lookResetPitch;
        s.hasLookReset = false;
    }
    if (a.autopilot) {
        if (const Player* me = localPlayer(); me && me->alive) {
            a.camYaw = me->yaw;
            a.camPitch = me->pitch;
        }
    }
    int vid = viewerId();
    a.renderer.onSimEvents(s, vid);
    const Player* listener = findPlayer(s, vid);
    a.audio.update(s, listener, kTickDt);
    s.events.clear();

    Player* me = localPlayer();
    if (a.buyOpen && (!me || !canChooseWeapons(s, *me))) a.buyOpen = false;
}

void onMouseDelta(LONG dx, LONG dy) {
    App& a = *gApp;
    if (a.mode == ScreenMode::Editor) {
        if (a.edLook) a.editor.look(static_cast<float>(dx), static_cast<float>(dy));
        return;
    }
    if (!a.captured) return;
    const Player* me = localPlayer();
    float base = Renderer::viewFov(nullptr);
    float cur = a.renderer.presentationFov();
    float zoom = std::tan(cur * 0.5f) / std::tan(base * 0.5f);
    float radPerCount = a.settings.sensitivity * 0.022f * kPi / 180.0f * zoom;
    a.camYaw = wrapAngle(a.camYaw + dx * radPerCount);
    a.camPitch = clampf(a.camPitch - dy * radPerCount, -1.42f, 1.42f);
}

LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    App* a = gApp;
    if (!a) return DefWindowProcW(hwnd, msg, wp, lp);
    switch (msg) {
    case WM_INPUT: {
        RAWINPUT raw{};
        UINT size = sizeof(raw);
        if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lp), RID_INPUT, &raw, &size, sizeof(RAWINPUTHEADER)) != UINT(-1) &&
            raw.header.dwType == RIM_TYPEMOUSE && !(raw.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)) {
            onMouseDelta(raw.data.mouse.lLastX, raw.data.mouse.lLastY);
        }
        break;
    }
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN: {
        int vk = static_cast<int>(wp) & 0xFF;
        if (msg == WM_SYSKEYDOWN && vk == VK_F4) break;
        if (!(lp & (1 << 30))) {
            a->keyPressed[vk] = true;
            onKeyPress(vk);
        }
        a->keys[vk] = true;
        return 0;
    }
    case WM_KEYUP:
    case WM_SYSKEYUP:
        a->keys[static_cast<int>(wp) & 0xFF] = false;
        if (msg == WM_SYSKEYUP) return 0;
        break;
    case WM_CHAR:
        if (a->mode == ScreenMode::Multiplayer) {
            netType(*a, static_cast<wchar_t>(wp));
            return 0;
        }
        if (a->mode == ScreenMode::Characters) {
            a->creator.charInput(static_cast<wchar_t>(wp));
            return 0;
        }
        if (a->mode == ScreenMode::Editor) {
            a->editor.charInput(static_cast<wchar_t>(wp));
            return 0;
        }
        break;
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN: {
        if (a->isLoading) return 0;
        bool left = msg == WM_LBUTTONDOWN;
        if (a->mode == ScreenMode::Loadout) {
            float x = float(GET_X_LPARAM(lp)), y = float(GET_Y_LPARAM(lp));
            if (!left) return 0;
            const UiRect* r = a->renderer.hitRect(x, y);
            if (r && r->action.type == UiAction::LoPreview) {
                a->loadoutTurning = true;
                a->loadoutAuto = false;
                a->loadoutLastX = static_cast<int>(x);
                SetCapture(hwnd);
            } else if (r && r->action.type == UiAction::WrSlider) {
                a->wrapDrag = r->action.param;
                a->wrapDragRect = *r;
                wrapSliderTo(x);
                SetCapture(hwnd);
            } else if (r) {
                UiAction act = r->action;
                handleUi(act);
            }
            return 0;
        }
        if (a->mode == ScreenMode::Operators) {
            float x = float(GET_X_LPARAM(lp)), y = float(GET_Y_LPARAM(lp));
            if (!left) return 0;
            const UiRect* r = a->renderer.hitRect(x, y);
            if (r && r->action.type == UiAction::OpPreview) {
                a->opTurning = true;
                a->opLastX = static_cast<int>(x);
                a->opScreen.autoTurn = false;
                SetCapture(hwnd);
            } else if (r) {
                UiAction act = r->action;
                handleUi(act);
            }
            return 0;
        }
        if (a->mode == ScreenMode::Characters) {
            float x = float(GET_X_LPARAM(lp)), y = float(GET_Y_LPARAM(lp));
            if (!left) return 0;
            const UiRect* r = a->renderer.hitRect(x, y);
            if (r && r->action.type == UiAction::CrSlider) {
                a->crDrag = r->action.param;
                a->crDragRect = *r;
                creatorSliderTo(x);
                SetCapture(hwnd);
            } else if (r && r->action.type == UiAction::CrPreview) {
                a->crTurning = true;
                a->crLastX = static_cast<int>(x);
                a->creator.autoTurn = false;
                a->creator.yawGoal = -1.0f;
                SetCapture(hwnd);
            } else if (r) {
                UiAction act = r->action;
                handleUi(act);
            }
            return 0;
        }
        if (a->mode == ScreenMode::Editor) {
            float x = float(GET_X_LPARAM(lp)), y = float(GET_Y_LPARAM(lp));
            if (left) {
                UiAction act = a->renderer.hitTest(x, y, false);
                if (act.type != UiAction::None) {
                    handleUi(act);
                } else {
                    a->editor.mouseDown(x, y, (wp & MK_SHIFT) != 0, (wp & MK_CONTROL) != 0);
                    SetCapture(hwnd);
                }
            } else {
                a->edLook = true;
                GetCursorPos(&a->edLookPos);
                SetCapture(hwnd);
                SetCursor(nullptr);
            }
            return 0;
        }
        if (a->captured) {
            Player* me = localPlayer();
            if (me && !me->alive) {
                if (left) cycleSpectate(1);
                else cycleSpectate(-1);
            } else {
                const int mvk = left ? VK_LBUTTON : VK_RBUTTON;
                if (left) a->lmb = a->lmbPressed = true;
                else a->rmb = a->rmbPressed = true;
                a->keys[mvk] = a->keyPressed[mvk] = true;
                onKeyPress(mvk);
            }
        } else if (settingsOverlayOpen(*a) && a->rebindAction >= 0) {
            if (!left) {
                commitRebind(*a, VK_RBUTTON);
            } else {
                UiAction act = a->renderer.hitTest(float(GET_X_LPARAM(lp)), float(GET_Y_LPARAM(lp)), false);
                if (act.type == UiAction::StartRebind && act.param != a->rebindAction) {
                    a->rebindAction = act.param;
                } else if (act.type != UiAction::None && act.type != UiAction::StartRebind) {
                    a->rebindAction = -1;
                    handleUi(act);
                } else {
                    commitRebind(*a, VK_LBUTTON);
                }
            }
        } else {
            UiAction act = a->renderer.hitTest(float(GET_X_LPARAM(lp)), float(GET_Y_LPARAM(lp)), !left);
            handleUi(act);
        }
        return 0;
    }
    case WM_MBUTTONDOWN:
        if (settingsOverlayOpen(*a) && a->rebindAction >= 0) {
            commitRebind(*a, VK_MBUTTON);
        } else if (a->mode == ScreenMode::Playing && a->captured) {
            a->mmbPressed = true;
            a->keys[VK_MBUTTON] = a->keyPressed[VK_MBUTTON] = true;
            onKeyPress(VK_MBUTTON);
        }
        return 0;
    case WM_MBUTTONUP:
        a->keys[VK_MBUTTON] = false;
        return 0;
    case WM_XBUTTONDOWN: {
        const int xvk = (GET_XBUTTON_WPARAM(wp) == XBUTTON1) ? VK_XBUTTON1 : VK_XBUTTON2;
        if (settingsOverlayOpen(*a) && a->rebindAction >= 0) {
            commitRebind(*a, xvk);
        } else if (a->mode == ScreenMode::Playing && a->captured) {
            a->keys[xvk] = a->keyPressed[xvk] = true;
            onKeyPress(xvk);
        }
        return TRUE;
    }
    case WM_XBUTTONUP: {
        const int xvk = (GET_XBUTTON_WPARAM(wp) == XBUTTON1) ? VK_XBUTTON1 : VK_XBUTTON2;
        a->keys[xvk] = false;
        return TRUE;
    }
    case WM_LBUTTONUP:
        a->lmb = false;
        a->keys[VK_LBUTTON] = false;
        if (a->mode == ScreenMode::Loadout && (a->loadoutTurning || a->wrapDrag >= 0)) {
            a->loadoutTurning = false;
            a->wrapDrag = -1;
            ReleaseCapture();
        }
        if (a->mode == ScreenMode::Operators && a->opTurning) {
            a->opTurning = false;
            ReleaseCapture();
        }
        if (a->mode == ScreenMode::Characters && (a->crDrag >= 0 || a->crTurning)) {
            a->crDrag = -1;
            a->crTurning = false;
            ReleaseCapture();
        }
        if (a->mode == ScreenMode::Editor) {
            if (a->editor.dragging()) a->editor.mouseUp(float(GET_X_LPARAM(lp)), float(GET_Y_LPARAM(lp)));
            if (!a->edLook) ReleaseCapture();
        }
        return 0;
    case WM_RBUTTONUP:
        a->rmb = false;
        a->keys[VK_RBUTTON] = false;
        if (a->mode == ScreenMode::Editor && a->edLook) {
            a->edLook = false;
            ReleaseCapture();
            SetCursorPos(a->edLookPos.x, a->edLookPos.y);
            SetCursor(LoadCursor(nullptr, IDC_ARROW));
        }
        return 0;
    case WM_MOUSEWHEEL:
        if (settingsOverlayOpen(*a) && a->settingsTab == 2) {
            const float notches = GET_WHEEL_DELTA_WPARAM(wp) / float(WHEEL_DELTA);
            a->keybindScroll = clampf(a->keybindScroll - notches * 72.0f, 0.0f, a->renderer.keybindMaxScroll());
            return 0;
        }
        if (a->mode == ScreenMode::Operators) {
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}; // the wheel message carries screen coordinates
            ScreenToClient(hwnd, &pt);
            float notches = GET_WHEEL_DELTA_WPARAM(wp) / float(WHEEL_DELTA);
            if (a->renderer.overOperatorList(pt)) a->opScreen.scrollBy(-notches * 2.0f * (kOpListRow + kOpListGap));
            else a->opScreen.zoomTarget = clampf(a->opScreen.zoomTarget + (notches > 0 ? 0.25f : -0.25f), 0.0f, 1.0f);
        }
        else if (a->mode == ScreenMode::Characters)
            a->creator.zoomTarget = clampf(a->creator.zoomTarget + (GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 0.25f : -0.25f), 0.0f, 1.0f);
        else if (a->mode == ScreenMode::Editor) a->editor.wheel(GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 1 : -1);
        else if (a->captured) {
            const int d = GET_WHEEL_DELTA_WPARAM(wp);
            if ((d > 0) != (a->wheelDelta > 0) && a->wheelDelta != 0) a->wheelDelta = 0; // turned back: start afresh
            a->wheelDelta += d;
            a->wheelIdle = 0.0f;
        }
        return 0;
    case WM_MOUSEMOVE:
        a->mouse.x = GET_X_LPARAM(lp);
        a->mouse.y = GET_Y_LPARAM(lp);
        if (a->mode == ScreenMode::Operators && a->opTurning) {
            a->opScreen.yaw += (a->mouse.x - a->opLastX) * 0.012f;
            a->opLastX = a->mouse.x;
        }
        if (a->mode == ScreenMode::Loadout && a->loadoutTurning) {
            a->loadoutYaw += (a->mouse.x - a->loadoutLastX) * 0.012f;
            a->loadoutLastX = a->mouse.x;
        }
        if (a->mode == ScreenMode::Loadout && a->wrapDrag >= 0) wrapSliderTo(float(a->mouse.x));
        if (a->mode == ScreenMode::Characters) {
            if (a->crDrag >= 0) creatorSliderTo(float(a->mouse.x));
            if (a->crTurning) {
                a->creator.yaw += (a->mouse.x - a->crLastX) * 0.012f;
                a->crLastX = a->mouse.x;
            }
        }
        break;
    case WM_SETCURSOR:
        if ((a->captured || (a->mode == ScreenMode::Editor && a->edLook)) && LOWORD(lp) == HTCLIENT) {
            SetCursor(nullptr);
            return TRUE;
        }
        break;
    case WM_SIZE:
        if (wp != SIZE_MINIMIZED) a->renderer.resize(LOWORD(lp), HIWORD(lp));
        break;
    case WM_ACTIVATE:
        a->active = LOWORD(wp) != WA_INACTIVE;
        if (!a->active) {
            std::fill(std::begin(a->keys), std::end(a->keys), false);
            std::fill(std::begin(a->keyPressed), std::end(a->keyPressed), false);
            a->lmb = a->rmb = false;
            a->rebindAction = -1;
            a->edLook = false;
            if (a->mode == ScreenMode::Playing && a->game && a->game->phase != Phase::MatchOver && !a->autopilot && !a->viewMode) {
                a->mode = ScreenMode::Paused;
            }
        }
        break;
    case WM_CLOSE:
        a->running = false;
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default: break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmdLine, int show) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    timeBeginPeriod(1);

    App app;
    gApp = &app;
    std::wstring args = cmdLine ? cmdLine : L"";
    app.autopilot = args.find(L"--autopilot") != std::wstring::npos;
    app.ragdollDemo = args.find(L"--ragdoll-demo") != std::wstring::npos;
    app.hitDemo = args.find(L"--hit-demo") != std::wstring::npos;
    app.fxDemo = args.find(L"--fx-demo") != std::wstring::npos;
    if (size_t md = args.find(L"--motion-demo"); md != std::wstring::npos) {
        app.motionDemo = true;
        if (args.size() > md + 14 && args[md + 13] == L'=') app.demoStage = _wtoi(args.c_str() + md + 14);
    }
    if (args.find(L"--procedural-gait") != std::wstring::npos) setMocapEnabled(false);
    if (size_t vw = args.find(L"--view "); vw != std::wstring::npos) {
        app.viewMode = swscanf_s(args.c_str() + vw + 7, L"%f,%f,%f,%f", &app.viewX, &app.viewZ, &app.viewYaw, &app.viewPitch) >= 3;
    }
    if (args.find(L"--ct") != std::wstring::npos) app.settings.chosenTeam = Team::CT;
    if (args.find(L"--no-ssao") != std::wstring::npos) app.settings.ssao = false;
    if (args.find(L"--mute") != std::wstring::npos) app.muted = true;
    if (args.find(L"--write-downtown") != std::wstring::npos) { // dev: (re)writes levels\vp_downtown.lvl from makeDowntownLevel
        std::string err;
        return saveLevelFile(levelPathForName("vp_downtown"), makeDowntownLevel(), &err) ? 0 : 1;
    }
    if (size_t tm = args.find(L"--train-map "); tm != std::wstring::npos) {
        // Headless bot training pass: load imported/custom map, run fast AI rounds so bots learn topology,
        // killzones, hotspots, and snag/stuck spots, and persist levels\cache\<map>.botbrain.
        auto writeOut = [](const std::string& msg) {
            OutputDebugStringA(msg.c_str());
            HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
            if (h && h != INVALID_HANDLE_VALUE) {
                DWORD written = 0;
                WriteFile(h, msg.c_str(), static_cast<DWORD>(msg.size()), &written, nullptr);
            }
        };
        std::wstring wname = args.substr(tm + 12);
        while (!wname.empty() && (wname.front() == L' ' || wname.front() == L'"')) wname.erase(wname.begin());
        size_t endPos = wname.find_first_of(L" \"");
        if (endPos != std::wstring::npos) wname = wname.substr(0, endPos);
        std::string mapName;
        for (wchar_t c : wname) mapName += static_cast<char>(c);
        int rounds = 4;
        if (size_t tr = args.find(L"--train-rounds "); tr != std::wstring::npos) {
            rounds = std::clamp(_wtoi(args.c_str() + tr + 15), 1, 20);
        }
        LevelData lf;
        std::string err;
        std::string path = levelPathForName(mapName);
        if (!loadLevelFile(path, lf, &err)) {
            writeOut("[train-map] ERROR: could not load " + path + ": " + err + "\n");
            return 1;
        }
        setActiveMap(buildGameMap(lf));
        int totalKills = 0;
        for (int r = 0; r < rounds; ++r) {
            const Objective obj = (r % 2 == 0) ? Objective::Bomb : Objective::Points;
            GameState s = createVersusMatch(obj, 5, 9001u + static_cast<uint32_t>(r * 137));
            s.autopilotHuman = true;
            s.phase = Phase::Live;
            s.phaseTime = 60.0f;
            const int maxTicks = 64 * 45;
            for (int t = 0; t < maxTicks && s.phase != Phase::MatchOver; ++t) {
                tickMatch(s, kTickDt, PlayerInput{});
                s.events.clear();
                if (s.phase == Phase::Freeze) s.phaseTime = std::min(s.phaseTime, 0.05f);
                if (s.phase == Phase::Post) break;
            }
            for (const Player& p : s.players) totalKills += p.kills;
        }
        saveActiveMapIntel(true);
        const GameMap& gm = getGameMap();
        const MapIntel& in = gm.intel;
        int stuckCells = 0, dangerCells = 0;
        for (float v : in.stuck)
            if (v >= 0.05f) ++stuckCells;
        for (size_t i = 0; i < in.dangerT.size(); ++i)
            if (in.dangerT[i] >= 0.05f || (i < in.dangerCT.size() && in.dangerCT[i] >= 0.05f)) ++dangerCells;
        char summary[512];
        std::snprintf(summary, sizeof(summary),
                      "[train-map] Learned %s: %d rounds, %d kills | holdA=%zu holdB=%zu chokes=%zu flanks=%zu hotspots=%zu danger=%d stuck=%d -> %s\n",
                      gm.name.c_str(), rounds, totalKills, in.holdSite[0].size(), in.holdSite[1].size(),
                      in.chokes.size(), in.flankWaypoints.size(), in.hotspots.size(), dangerCells, stuckCells,
                      mapIntelPath(gm.name).c_str());
        writeOut(summary);
        return 0;
    }

    WNDCLASSEXW wc{sizeof(wc)};
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hIcon = LoadIcon(nullptr, IDI_APPLICATION);
    wc.lpszClassName = L"VectorpointWindow";
    RegisterClassExW(&wc);

    RECT work;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int cw = 1600, ch = 900;
    int maxW = static_cast<int>((work.right - work.left) * 0.92f);
    int maxH = static_cast<int>((work.bottom - work.top) * 0.92f);
    if (cw > maxW || ch > maxH) {
        float s = std::min(maxW / float(cw), maxH / float(ch));
        cw = static_cast<int>(cw * s);
        ch = static_cast<int>(ch * s);
    }
    RECT r{0, 0, cw, ch};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    int ww = r.right - r.left, wh = r.bottom - r.top;
    int wx = work.left + ((work.right - work.left) - ww) / 2;
    int wy = work.top + ((work.bottom - work.top) - wh) / 2;
    app.hwnd = CreateWindowExW(0, wc.lpszClassName, L"Vectorpoint", WS_OVERLAPPEDWINDOW, wx, wy, ww, wh, nullptr, nullptr, inst, nullptr);
    if (!app.hwnd) return 1;

    const ULONGLONG tBoot = GetTickCount64();
    loadPrefs(app.settings); // rifle, handgun, weapon skins, wraps and gun position
    app.audio.setVolume(app.settings.volume);
    app.audio.setEffectsVolume(app.settings.effectsVolume);
    app.audio.setUiVolume(app.settings.uiVolume);
    app.audio.setMuted(app.muted);
    // --record-audio: save the first 60 s of the game's sound to audio_capture.wav (for checking the mix).
    if (args.find(L"--record-audio") != std::wstring::npos) app.audio.recordTo("audio_capture.wav", 60.0f);
    // Initialise audio (WAV bank + XAudio2) on a background thread while D3D11, shaders and models load.
    std::thread audioThread([&]() { app.audio.init(); });

    RECT client;
    GetClientRect(app.hwnd, &client);
    if (!app.renderer.init(app.hwnd, client.right - client.left, client.bottom - client.top)) {
        if (audioThread.joinable()) audioThread.join();
        MessageBoxW(app.hwnd, L"Failed to initialise Direct3D 11.", L"Vectorpoint", MB_ICONERROR);
        return 1;
    }
    {
        bool had = app.creator.load(CharacterCreator::defaultPath());
        char msg[160];
        std::snprintf(msg, sizeof(msg), "Vectorpoint characters: %s%s", had ? "loaded " : "none saved yet, made starting ones",
                      had ? std::to_string(app.creator.count()).c_str() : "");
        OutputDebugStringA((std::string(msg) + (had ? " from characters.txt" : "") + std::string(1, 10)).c_str());
    }
    app.creator.setLibrary(app.renderer.models().humans());
    {
        // The operators players choose from. Their models load when needed (the operator screen, match start).
        app.opChoice.load(OperatorChoice::defaultPath());
        app.opScreen.choice = &app.opChoice;
    }
    app.renderer.setWraps(app.settings.wraps, wrapsDirectory());
    // Dev: every gun wears this finish (a skins.h index), for looking at skins in the loadout window and in a match.
#pragma warning(suppress : 4996)
    if (const char* e = std::getenv("US_SKIN"))
        for (WeaponId id : kArsenalGuns) app.settings.skins[static_cast<int>(id)] = static_cast<uint8_t>(clampSkin(std::atoi(e)));
#pragma warning(suppress : 4996)
    if (const char* e = std::getenv("US_WRAP")) {
        // Dev: US_WRAP="<picture>|size|turn|along|up|wear|coat" puts a wrap of that picture on every gun (not saved).
        std::string v = e;
        std::vector<std::string> f;
        size_t at = 0;
        while (true) {
            size_t bar = v.find('|', at);
            f.push_back(v.substr(at, bar == std::string::npos ? std::string::npos : bar - at));
            if (bar == std::string::npos) break;
            at = bar + 1;
        }
        WeaponWrap wr;
        wr.name = "dev";
        wr.file = f[0];
        auto num = [&](size_t i, float d) { return i < f.size() ? static_cast<float>(std::atof(f[i].c_str())) : d; };
        wr.size = num(1, 1.0f);
        wr.rotate = num(2, 0.0f);
        wr.moveX = num(3, 0.0f);
        wr.moveY = num(4, 0.0f);
        wr.wear = num(5, 0.1f);
        wr.finish = static_cast<int>(num(6, 1.0f));
        app.settings.wraps = {wr};
        app.renderer.setWraps(app.settings.wraps, "");
        for (WeaponId id : kArsenalGuns) app.settings.skins[static_cast<int>(id)] = static_cast<uint8_t>(kWrapSkinBase);
    }
    app.forceHumans = args.find(L"--humans") != std::wstring::npos;
    app.forceStock = args.find(L"--stock") != std::wstring::npos;
    app.classic = args.find(L"--classic") != std::wstring::npos;
#pragma warning(suppress : 4996)
    app.netLoopback = std::getenv("US_NET_LOOPBACK") != nullptr;
    if (args.find(L"--characters") != std::wstring::npos) enterOperators(); // dev aid: open the operator screen
    if (args.find(L"--loadout") != std::wstring::npos) {
        openLoadout(); // dev aid: open the loadout window
        // Dev: US_LO_GUN=<WeaponId number> puts that gun on the turntable, US_LO_YAW=<degrees> holds it at that turn.
#pragma warning(suppress : 4996)
        if (const char* g = std::getenv("US_LO_GUN")) app.loadoutView = static_cast<WeaponId>(std::atoi(g));
#pragma warning(suppress : 4996)
        if (const char* y = std::getenv("US_LO_YAW")) {
            app.loadoutAuto = false;
            app.loadoutYaw = static_cast<float>(std::atof(y)) * kPi / 180.0f;
        }
    }
    if (args.find(L"--creator") != std::wstring::npos) enterCharacters();   // the hidden character editor
    if (size_t st = args.find(L"--settings-tab="); st != std::wstring::npos) {
        app.menuSettingsOpen = true;
        app.settingsTab = std::clamp(_wtoi(args.c_str() + st + 15), 0, 3);
    }
    if (audioThread.joinable()) audioThread.join();
    ShowWindow(app.hwnd, show);
    UpdateWindow(app.hwnd);
    {
        char msg[128];
        std::snprintf(msg, sizeof(msg), "Vectorpoint startup: menu ready in %.2f s\n", (GetTickCount64() - tBoot) / 1000.0);
        OutputDebugStringA(msg);
    }

    RAWINPUTDEVICE rid{0x01, 0x02, 0, app.hwnd};
    RegisterRawInputDevices(&rid, 1, sizeof(rid));
    refreshLevels();
    // --level <name>: pick a level from levels\ (by name);  --editor: open it in the level editor.
    // The main menu uses its own studio stage, so the selected map is only loaded/baked when entering a match or editor.
    size_t lv = args.find(L"--level ");
    if (lv != std::wstring::npos) {
        std::wstring w = args.substr(lv + 8);
        w = w.substr(0, w.find(L' '));
        std::string want;
        for (wchar_t c : w) want += static_cast<char>(c);
        for (size_t i = 0; i < app.levels.size(); ++i)
            if (app.levels[i].name == want) app.settings.levelIndex = static_cast<int>(i);
    }
    if (args.find(L"--editor") != std::wstring::npos) {
        enterEditor(selectedLevel());
        if (args.find(L"--editor-assets") != std::wstring::npos) {
            app.editor.setTool(EdTool::Prop);
            app.editor.setPropType(PropType::Model);
            const auto cats = propModelCategories();
            for (size_t ci = 0; ci < cats.size(); ++ci)
                if (cats[ci] == "Desert") app.editor.setObjectCategory(static_cast<int>(ci));
        }
        if (args.find(L"--baked") != std::wstring::npos) app.editor.toggleLightingPreview(); // open with baked lighting on
        // --edcam x,y,z,yawDeg,pitchDeg (dev aid): where the editor camera starts.
        if (size_t ec = args.find(L"--edcam "); ec != std::wstring::npos) {
            float c[5] = {};
            if (swscanf_s(args.c_str() + ec + 8, L"%f,%f,%f,%f,%f", &c[0], &c[1], &c[2], &c[3], &c[4]) == 5) {
                app.editor.camPos = {c[0], c[1], c[2]};
                app.editor.camYaw = c[3] * kPi / 180.0f;
                app.editor.camPitch = c[4] * kPi / 180.0f;
            }
        }
    } else if (app.autopilot || app.ragdollDemo || app.fxDemo || app.viewMode || app.motionDemo || app.hitDemo) startMatch();
    // Dev: --net-host [--net-auto=<players>] hosts straight away; --net-join <address> joins it (US_NET_CODE: the room code).
    if (args.find(L"--net-host") != std::wstring::npos || args.find(L"--net-join ") != std::wstring::npos) {
        netOpenPage(app);
        if (size_t at = args.find(L"--net-auto="); at != std::wstring::npos) app.netAutoStart = _wtoi(args.c_str() + at + 11);
        if (args.find(L"--net-host") != std::wstring::npos) {
            netHostGame(app);
        } else {
            const size_t at = args.find(L"--net-join ") + 11;
            const std::wstring who = args.substr(at, args.find(L' ', at) == std::wstring::npos ? std::wstring::npos : args.find(L' ', at) - at);
            app.netUi.address.assign(who.begin(), who.end());
#pragma warning(suppress : 4996)
            if (const char* c = std::getenv("US_NET_CODE")) app.netUi.code = c;
            app.netUi.name = "Joiner";
            netJoinGame(app);
        }
    }

    // --shot <file.png> [--shot-delay <seconds>]: save one rendered frame and quit (for checking visuals).
    std::wstring shotPath;
    float shotDelay = 5.0f;
    if (size_t sp = args.find(L"--shot "); sp != std::wstring::npos) {
        shotPath = args.substr(sp + 7);
        shotPath = shotPath.substr(0, shotPath.find(L' '));
    }
    if (size_t sd = args.find(L"--shot-delay "); sd != std::wstring::npos) shotDelay = static_cast<float>(_wtof(args.c_str() + sd + 13));
    bool shotRequested = false;

    LARGE_INTEGER freq, last, now;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&last);
    float acc = 0.0f;
    float wallTime = 0.0f;
    float fps = 60.0f;

    while (app.running) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) app.running = false;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!app.running) break;

        QueryPerformanceCounter(&now);
        float dt = static_cast<float>(now.QuadPart - last.QuadPart) / static_cast<float>(freq.QuadPart);
        last = now;
        dt = std::min(dt, 0.25f);
        wallTime += dt;
        if (dt > 0.0f) fps = lerpf(fps, 1.0f / dt, 0.05f);
        if (app.autopilot) {
            // Autopilot runs log frame pacing every 10 s (a verification aid for rendering changes).
            static double perfTime = 0.0;
            static int perfFrames = 0, perfSlow = 0;
            static float perfWorst = 0.0f;
            perfTime += dt;
            ++perfFrames;
            perfWorst = std::max(perfWorst, dt);
            if (dt > 0.020f) ++perfSlow;
            if (perfTime >= 10.0) {
                char msg[160];
                std::snprintf(msg, sizeof(msg),
                              "Vectorpoint perf: %.1f fps average, worst frame %.1f ms, %d of %d frames over 20 ms; sim %.2f ms, "
                              "render+present %.2f ms per frame\n",
                              perfFrames / perfTime, perfWorst * 1000.0f, perfSlow, perfFrames, gPerfSimMs / perfFrames,
                              gPerfRenderMs / perfFrames);
                gPerfSimMs = gPerfRenderMs = 0.0;
                OutputDebugStringA(msg);
                perfTime = 0.0;
                perfFrames = perfSlow = 0;
                perfWorst = 0.0f;
            }
        }

        updateCapture();
        if (app.mode == ScreenMode::Playing && app.active) {
            const KeyBinds& kb = app.settings.binds;
            if (kb.key(BindAction::QuickSwitch) == 'Q' && app.keys['Q']) app.qHoldTime += dt;
            else {
                if (kb.key(BindAction::QuickSwitch) == 'Q' && app.qHoldTime > 0.0f && app.qHoldTime <= 0.16f) app.qQuickTap = true;
                app.qHoldTime = 0.0f;
            }
            if (kb.key(BindAction::Use) == 'E' && app.keys['E']) app.eHoldTime += dt;
            else app.eHoldTime = 0.0f;
        } else {
            app.qHoldTime = app.eHoldTime = 0.0f;
            app.qQuickTap = false;
        }
        if (app.mode == ScreenMode::Editor) {
            LevelEditor::Keys k;
            bool typing = app.editor.renaming() || app.editor.openDialog || app.editor.newDialog || (GetKeyState(VK_CONTROL) & 0x8000);
            if (app.active && !typing) {
                k.fwd = app.keys['W'];
                k.back = app.keys['S'];
                k.left = app.keys['A'];
                k.right = app.keys['D'];
                k.up = app.keys['E'];
                k.down = app.keys['Q'];
                k.fast = app.keys[VK_SHIFT];
            }
            app.editor.update(dt, k, float(app.mouse.x), float(app.mouse.y), app.renderer.width(), app.renderer.height());
            if (app.editor.worldDirty) {
                // Live rebuild of the runtime map and an unbaked world mesh (fast) after every edit.
                setActiveMap(buildGameMap(app.editor.level()));
                app.renderer.rebuildWorld(app.editor.bakedPreview, true);
                app.activeLevelKey = "editor";
                app.editor.worldDirty = false;
            }
        }
        netFrame(app);
        if (app.mode == ScreenMode::MainMenu || app.mode == ScreenMode::Multiplayer) {
            // The menu's stage: strictly driven by Menu Design settings (never changes when choosing a playable operator).
            Team s0 = Team::T, s1 = Team::CT;
            int i0 = 0, i1 = 0;
            resolveMenuOperator(app.settings.menuHeroRear, false, s0, i0);
            resolveMenuOperator(app.settings.menuHeroFront, true, s1, i1);
            const std::pair<Team, int> hero[2] = {{s0, i0}, {s1, i1}};
            bool waiting = false;
            for (const auto& [side, index] : hero) waiting |= app.opScreen.slot[sideIndex(side)][index] == OperatorScreen::kNotLoaded;
            if (waiting && app.menuLoadWait++ >= 2) {
                loadOperators(app, {hero[0], hero[1]});
                app.menuLoadWait = 0;
            }
        }
        if (app.mode == ScreenMode::Operators) {
            app.opScreen.listView = app.renderer.operatorListView();
            app.opScreen.update(dt);
            // A model not loaded yet: one frame shows "loading", the next loads it.
            if (app.opScreen.shownSlot() == OperatorScreen::kNotLoaded) {
                if (app.opScreen.loadWait++ >= 1) {
                    showOperatorModel(app);
                    app.opScreen.loadWait = 0;
                }
            } else {
                app.opScreen.loadWait = 0;
            }
        }
        if (app.mode == ScreenMode::Characters) {
            app.creator.update(dt);
            if (app.creator.revision() != app.creatorBuilt) {
                ModelLibrary& ml = app.renderer.models();
                if (app.creatorSlot < 0 || !ml.replaceHuman(app.creatorSlot, app.creator.look()))
                    app.creatorSlot = ml.addHuman(app.creator.look());
                app.creatorBuilt = app.creator.revision();
                app.creator.shownHeight = ml.characterHeight(app.creatorSlot);
            }
        }
        if (app.game && app.mode == ScreenMode::Playing && app.active) {
            float turn = 2.4f * dt * app.renderer.presentationFov() / Renderer::viewFov(nullptr);
            if (app.keys[VK_LEFT]) app.camYaw = wrapAngle(app.camYaw - turn);
            if (app.keys[VK_RIGHT]) app.camYaw = wrapAngle(app.camYaw + turn);
            if (app.keys[VK_UP]) app.camPitch = clampf(app.camPitch + turn * 0.6f, -1.42f, 1.42f);
            if (app.keys[VK_DOWN]) app.camPitch = clampf(app.camPitch - turn * 0.6f, -1.42f, 1.42f);
        }
        // (a network match keeps running behind the pause menu and the Weapons page: nobody else has stopped)
        if (app.game && (app.mode == ScreenMode::Playing ||
                         (app.net.status() == NetStatus::Match && (app.mode == ScreenMode::Paused || app.mode == ScreenMode::Loadout)))) {
            acc += dt;
            int steps = 0;
            LARGE_INTEGER s0, s1;
            QueryPerformanceCounter(&s0);
            while (acc >= kTickDt && steps < 8 && app.game) {
                simTick();
                acc -= kTickDt;
                ++steps;
            }
            QueryPerformanceCounter(&s1);
            gPerfSimMs += double(s1.QuadPart - s0.QuadPart) * 1000.0 / double(freq.QuadPart);
            if (steps == 8) acc = 0.0f;
        } else {
            acc = 0.0f;
        }

        if (IsIconic(app.hwnd)) {
            Sleep(10);
            continue;
        }

        FrameParams fp;
        fp.state = app.game.get();
        fp.mode = app.mode;
        fp.buyOpen = app.buyOpen;
        fp.scoreboardOpen = app.keys[app.settings.binds.key(BindAction::Scoreboard)];
        fp.viewerId = app.game ? viewerId() : -1;
        fp.camYaw = app.camYaw;
        fp.camPitch = app.camPitch;
        fp.interp = clampf(acc / kTickDt, 0.0f, 1.0f);
        fp.settings = &app.settings;
        fp.muted = app.muted;
        fp.fps = fps;
        fp.dt = app.mode == ScreenMode::Paused ? 0.0f : dt;
        fp.time = wallTime;
        fp.mouse = app.mouse;
        fp.editor = app.mode == ScreenMode::Editor ? &app.editor : nullptr;
        fp.creator = app.mode == ScreenMode::Characters ? &app.creator : nullptr;
        fp.operators = app.mode == ScreenMode::Operators ? &app.opScreen : nullptr;
        fp.modLoadout[0] = &app.opChoice.modular[0];
        fp.modLoadout[1] = &app.opChoice.modular[1];
        if (app.mode == ScreenMode::Loadout) {
            if (app.loadoutAuto) app.loadoutYaw = kPi * 0.5f + 0.45f * std::sin(wallTime * 0.55f);
            fp.loadoutView = static_cast<int>(app.loadoutView);
            fp.loadoutYaw = app.loadoutYaw;
            fp.loadoutInGame = app.loadoutReturn == ScreenMode::Playing && app.game != nullptr;
            const Player* me = app.game ? localPlayer() : nullptr;
            fp.loadoutTeam = me ? me->team : app.settings.chosenTeam;
            fp.loadoutTab = app.loadoutTab;
            fp.wrapEdit = app.wrapEditing ? &app.wrapEdit : nullptr;
            fp.wrapEditIndex = app.wrapEditIndex;
            fp.wrapStatus = app.wrapStatus;
        }
        fp.creatorSlot = app.creatorSlot;
        fp.editorTest = app.editorTest;
        fp.net = &app.netUi;
        fp.netClient = app.net.role() == NetRole::Client;
        fp.settingsTab = app.settingsTab;
        fp.menuSettingsOpen = app.menuSettingsOpen;
        fp.menuMatchSetupOpen = app.menuMatchSetupOpen;
        fp.rebindAction = app.rebindAction;
        fp.keybindScroll = app.keybindScroll;
        fp.levelName = app.levels.empty() ? std::string("vp_backrooms") : selectedLevel().name;
        {
            static std::string sBrainMap, sBrainTxt;
            static ULONGLONG sBrainAt = 0;
            const ULONGLONG nowMs = GetTickCount64();
            if (fp.levelName != sBrainMap || (nowMs - sBrainAt) > 1500) {
                sBrainMap = fp.levelName;
                sBrainTxt = summarizeBotBrain(fp.levelName);
                sBrainAt = nowMs;
            }
            fp.botBrainSummary = sBrainTxt;
        }
        if (app.mode == ScreenMode::MainMenu || app.mode == ScreenMode::Multiplayer)
            for (int i = 0; i < 2; ++i) {
                Team side = i == 0 ? Team::T : Team::CT;
                int pick = 0;
                resolveMenuOperator(i == 0 ? app.settings.menuHeroRear : app.settings.menuHeroFront, i == 1, side, pick);
                fp.menuHero[i] = app.opScreen.slot[sideIndex(side)][pick];
                fp.menuHeroTeam[i] = side;
                fp.menuHeroName[i] = operatorDef(side, pick).name;
            }
        LARGE_INTEGER r0, r1;
        QueryPerformanceCounter(&r0);
        app.renderer.render(fp);
        QueryPerformanceCounter(&r1);
        gPerfRenderMs += double(r1.QuadPart - r0.QuadPart) * 1000.0 / double(freq.QuadPart);
        if (!shotPath.empty()) {
            if (!shotRequested && wallTime >= shotDelay) {
                app.renderer.requestScreenshot(shotPath);
                shotRequested = true;
            } else if (shotRequested) {
                app.running = false; // the frame was captured during the render just done
            }
        } else {
            // Laptop / thermal-friendly frame pacing: cap to 60 FPS on Low graphics or in menus
            // so the GPU never sits pegged at 100% utilization and stutters from thermal throttling.
#pragma warning(suppress : 4996)
            static const bool kNoCap = std::getenv("US_NOVSYNC") != nullptr;
            const bool cap60 = !kNoCap && (app.settings.graphicsPreset == 0 || app.mode != ScreenMode::Playing);
            if (cap60) {
                constexpr double kTargetSec = 1.0 / 60.0;
                LARGE_INTEGER fEnd;
                QueryPerformanceCounter(&fEnd);
                double elapsed = double(fEnd.QuadPart - now.QuadPart) / double(freq.QuadPart);
                if (elapsed < kTargetSec) {
                    const double remMs = (kTargetSec - elapsed) * 1000.0;
                    if (remMs > 1.5) Sleep(static_cast<DWORD>(remMs - 1.0));
                    while (true) {
                        QueryPerformanceCounter(&fEnd);
                        if (double(fEnd.QuadPart - now.QuadPart) / double(freq.QuadPart) >= kTargetSec) break;
                        SwitchToThread();
                    }
                }
            }
        }
    }

    ClipCursor(nullptr);
    app.audio.shutdown();
    app.renderer.shutdown();
    DestroyWindow(app.hwnd);
    timeEndPeriod(1);
    gApp = nullptr;
    return 0;
}
