#include "audio.h"
#include "creator.h"
#include "gamepad.h"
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
    bool scoreboardToggled = false; // in-match Tab leaderboard toggle state (when settings.leaderboardToggle is true)
    bool fullscreen = false;
    bool muted = false;
    int settingsTab = 1;             // Settings panel tab: 0 Game & Audio, 1 Graphics, 2 Controls, 3 Menu Design
    bool menuSettingsOpen = false;   // Main menu Settings overlay open
    bool menuMatchSetupOpen = false; // Main menu Match Setup flyout open
    int menuDragHero = -1;           // Menu Design live stage drag: 0 rear, 1 front, -1 none
    bool menuDragZ = false;          // right-drag adjusts Z depth/scale
    POINT menuDragLast{};
    int rebindAction = -1;         // Controls tab: BindAction index currently listening for a key/mouse press
    float keybindScroll = 0.0f;    // Controls tab: vertical scroll offset
    WINDOWPLACEMENT placement{sizeof(WINDOWPLACEMENT)};

    bool keys[256]{};
    bool keyPressed[256]{};        // edge latch for bound keys & mouse buttons (cleared each sim tick)
    bool lmb = false, rmb = false;
    bool lmbPressed = false, rmbPressed = false, mmbPressed = false;
    float lmbSubtick = 0.0f;
    bool lmbHasShotAngles = false;
    float lmbShotYaw = 0.0f;
    float lmbShotPitch = 0.0f;
    float tickSubFrac = 0.0f;
    int pendingSlot = -1;
    int wheelDelta = 0;      // mouse wheel travel not yet turned into weapon switches (WHEEL_DELTA = one notch)
    float wheelIdle = 0.0f;  // seconds since the wheel last moved (a stale part-notch is dropped)
    std::deque<PlayerInput> buyQueue;
    POINT mouse{};

    float camYaw = 0.0f;
    float camPitch = 0.0f;
    int spectateId = -1;
    SpectateCamMode spectateCam = SpectateCamMode::FirstPerson;
    bool spectateXray = true;
    Vec3 freeCamPos{};
    bool watchAi = false;             // pure AI-vs-AI spectator monitor mode (0 humans, watch bots play)
    bool watchAutoCam = true;         // Auto-Director automatically switches to active combat / objectives
    bool watchTelemetry = true;       // live AI Monitor team roster & brain status overlay ([V])
    int watchSpeedIdx = 2;            // index into {0.25x, 0.5x, 1.0x, 2.0x, 4.0x}
    bool watchPaused = false;         // simulation freeze-frame ([P]) while Free-Cam / orbit stays responsive
    float watchSwitchCooldown = 0.0f; // minimum hold time before Auto-Director switches bots
    float watchDeadHold = 0.0f;       // short beat when watched bot dies before Auto-Director cuts away
    bool chatOpen = false;
    bool chatTeamOnly = false;
    bool chatSkipNextChar = false;
    std::string chatInput;
    bool lanDemo = false;
    GamepadManager gamepad;
    bool gamepadActive = false;
    bool controllerDemo = false;
    bool perfOverlay = false;
    bool perfDemoNet = false;
    float lastSimMs = 0.0f;
    float lastRenderMs = 0.0f;
    int gpOrderCycle = 0;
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
    bool cliMoodOverride = false;
    bool cliWeatherOverride = false;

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
    WeaponId loadoutView = WeaponId::M4A1S;          // what is on the turntable (default: modular Tactical M4)
    float loadoutYaw = kPi * 0.5f;                   // its turn (pi/2 = right side, muzzle to the right)
    float loadoutPitch = -0.10f;                     // vertical tilt angle for inspecting top rails/underbarrel
    float loadoutZoom = 1.0f;                        // target mouse-wheel zoom (0.55..2.60)
    float loadoutZoomVis = 1.0f;                     // smoothed rendered zoom
    bool loadoutAuto = true;                         // swings gently until dragged
    bool loadoutTurning = false;
    int loadoutLastX = 0;
    int loadoutLastY = 0;
    ScreenMode loadoutReturn = ScreenMode::MainMenu; // where Done goes back to
    int loadoutTab = 0;                              // finishes panel: 0 Gunsmith, 1 skins, 2 custom wraps
    bool firingRange = false;                        // active session is the Gunsmith Tactical Firing Range
    bool wrapEditing = false;                        // the wrap editor is open
    int wrapEditIndex = -1;                          // the wrap it edits (-1: a new one)
    WeaponWrap wrapEdit;                             // its settings as they are being changed (previewed live)
    std::string wrapStatus;
    std::string calStatus;
    int wrapDrag = -1;                               // editor slider being dragged
    UiRect wrapDragRect{};
    std::vector<int> matchSlots; // operator models the players of this match wear (kept loaded)
    uint32_t matchCount = 0;
    // Multiplayer
    NetSession net;
    LanBrowser lanBrowser;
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
    bool radialOpen = false;            // Hold Alt / Y: Tactical Radial Quick-Wheel
    bool radialDemo = false;            // --radial-demo visual preview
    float radialX = 0.0f;               // virtual selector X from center (px)
    float radialY = 0.0f;               // virtual selector Y from center (px)
    WeaponId pendingGrenade = WeaponId::None;
    bool pendingFlare = false;
    bool pendingSuppressor = false;
    int pendingStreak = 0; // 1=[6] UAV, 2=[7] Supply Drop, 3=[8] Artillery
    int pendingOrder = 0;  // 1..5=[F1..F5] Tactical Squad Orders
    CareerProfile profile;
    MatchXpSummary matchXp;
    bool allowProfileSave = true; // disabled during --shot / --autopilot / demo previews so user profile.txt stays clean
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
        // Automatically ensure spawns & objectives remain unobstructed and AI-navigable (even after external edits).
        if (!d.spawnsT.empty() && !d.spawnsCT.empty()) {
            ensureLevelAiPlayable(d);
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
    const int mapMood = m.defaultMood;
    const int mapWeather = m.defaultWeather;
    setActiveMap(std::move(m));
    a.renderer.setMapAtmosphereOverride(a.cliMoodOverride ? -1 : mapMood, a.cliWeatherOverride ? -1 : mapWeather);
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
    a.watchAi = false;
    a.watchPaused = false;
    a.editor.openLevel(e);
    a.editor.worldDirty = true;
    a.mode = ScreenMode::Editor;
}

void leaveEditorToMenu() {
    App& a = *gApp;
    a.mode = ScreenMode::MainMenu;
    a.edLook = false;
    a.renderer.setMapAtmosphereOverride(-1, -1);
    refreshLevels();
    a.activeLevelKey.clear(); // menu uses its studio stage; next match activates the selected level on demand
}

void startMatch();
void savePrefs(const UiSettings& s);

void testFromEditor() {
    App& a = *gApp;
    std::vector<std::string> fixes;
    AiPlayabilityReport aiRep = a.editor.prepareAiPlayability(&fixes);
    std::vector<std::string> issues = validateLevel(a.editor.level());
    if (!issues.empty()) {
        std::string msg = "Can't test yet: ";
        for (size_t i = 0; i < issues.size(); ++i) msg += (i ? ", " : "") + issues[i];
        a.editor.flash(msg);
        return;
    }
    if (!aiRep.ok && !aiRep.warnings.empty()) {
        a.editor.flash("AI Warning: " + aiRep.warnings[0]);
    } else if (!fixes.empty()) {
        a.editor.flash("AI Ready (" + fixes[0] + ")");
    }
    GameMap gm = buildGameMap(a.editor.level());
    const int mapMood = gm.defaultMood;
    const int mapWeather = gm.defaultWeather;
    setActiveMap(std::move(gm));
    a.renderer.setMapAtmosphereOverride(a.cliMoodOverride ? -1 : mapMood, a.cliWeatherOverride ? -1 : mapWeather);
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
    // Comic map: every player on both teams wears the Stylized Cricketer operator to match the comic-book aesthetic.
    if (a.renderer.isToonLevel() || _stricmp(getGameMap().name.c_str(), "vp_comic_mall") == 0) {
        Team cSide = Team::CT;
        int cIdx = findOperator(Team::CT, "cricketer");
        if (cIdx < 0) {
            cSide = Team::T;
            cIdx = findOperator(Team::T, "cricketer");
        }
        if (cIdx >= 0 && a.game) {
            loadOperators(a, {{cSide, cIdx}});
            const int slot = a.opScreen.slot[sideIndex(cSide)][cIdx];
            a.matchSlots.clear();
            if (slot >= 0) {
                for (const Player& p : a.game->players) {
                    for (Team side : {Team::T, Team::CT}) a.renderer.setPlayerCharacter(p.id, side, slot);
                }
                a.matchSlots.push_back(slot);
                unloadOperators(a, a.matchSlots);
                return;
            }
        }
    }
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
    a.loadoutZoom = 1.0f;
    a.loadoutZoomVis = 1.0f;
    a.loadoutPitch = -0.10f;
    a.buyOpen = false;
    a.scoreboardToggled = false;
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
std::string profilePath() { return levelsDirectory() + "..\\profile.txt"; }
std::string wrapsDirectory() { return levelsDirectory() + "..\\wraps\\"; }

void loadPrefs(UiSettings& s) {
    std::ifstream f(prefsPath());
    std::string line;
    std::vector<std::pair<std::string, std::string>> wrapSkins; // gun, wrap name
    auto matchesGunName = [](WeaponId id, const std::string& nm) {
        if (nm == getWeaponSpec(id).name) return true;
        if (id == WeaponId::UspS && nm == "USP-S") return true; // legacy settings migration
        if (id == WeaponId::Cv9k && nm == "CV9-K") return true; // renamed CV9-K -> VP-9K migration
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
        } else if (key == "follow_recoil") {
            s.followRecoilCrosshair = value == "on";
        } else if (key == "teammate_labels") {
            s.teammateLabels = value != "off";
        } else if (key == "enemy_labels") {
            s.enemyLabels = value != "off";
        } else if (key == "gun_reflections") {
            s.gunReflections = value != "off";
        } else if (key == "realism_fx") {
            s.realismFx = value != "off";
        } else if (key == "player_contrast") {
            s.playerContrast = value != "off";
        } else if (key == "pip_scopes") {
            s.pipScopes = value == "on";
        } else if (key == "comic_pencil_art") {
            s.comicPencilArt = value == "on";
        } else if (key == "leaderboard_mode") {
            s.leaderboardToggle = value != "hold";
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
        } else if (key == "weather") {
            s.weather = std::clamp(std::atoi(value.c_str()), 0, 3);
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
            s.objective = value == "bomb" ? 1 : (value == "points" ? 2 : (value == "domination" ? 3 : (value == "gungame" ? 4 : 0)));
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
        } else if (key == "menu_rear_pos_x") {
            s.menuRearPosX = std::clamp(static_cast<float>(std::atof(value.c_str())), -1.80f, 1.40f);
        } else if (key == "menu_rear_pos_y") {
            s.menuRearPosY = std::clamp(static_cast<float>(std::atof(value.c_str())), -0.85f, 0.85f);
        } else if (key == "menu_rear_pos_z") {
            s.menuRearPosZ = std::clamp(static_cast<float>(std::atof(value.c_str())), -1.50f, 1.50f);
        } else if (key == "menu_front_pos_x") {
            s.menuFrontPosX = std::clamp(static_cast<float>(std::atof(value.c_str())), -1.80f, 1.40f);
        } else if (key == "menu_front_pos_y") {
            s.menuFrontPosY = std::clamp(static_cast<float>(std::atof(value.c_str())), -0.85f, 0.85f);
        } else if (key == "menu_front_pos_z") {
            s.menuFrontPosZ = std::clamp(static_cast<float>(std::atof(value.c_str())), -1.50f, 1.50f);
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
        } else if (key == "controller_sens") {
            s.controllerSens = std::clamp(static_cast<float>(std::atof(value.c_str())), 0.4f, 2.5f);
        } else if (key == "controller_aim_assist") {
            s.controllerAimAssist = (value != "off" && value != "0");
        } else if (key == "controller_vibration") {
            s.controllerVibration = (value != "off" && value != "0");
        } else if (key == "attach") {
            std::vector<std::string> f;
            size_t at = 0;
            while (true) {
                size_t bar = value.find('|', at);
                f.push_back(value.substr(at, bar == std::string::npos ? std::string::npos : bar - at));
                if (bar == std::string::npos) break;
                at = bar + 1;
            }
            if (f.size() >= 5) {
                WeaponAttachments wa;
                wa.muzzle = static_cast<uint8_t>(std::clamp(std::atoi(f[1].c_str()), 0, 3));
                wa.underbarrel = static_cast<uint8_t>(std::clamp(std::atoi(f[2].c_str()), 0, kUnderAttachCount - 1));
                wa.magazine = static_cast<uint8_t>(std::clamp(std::atoi(f[3].c_str()), 0, 2));
                wa.optic = static_cast<uint8_t>(std::clamp(std::atoi(f[4].c_str()), 0, kOpticAttachCount - 1));
                for (WeaponId id : kArsenalGuns)
                    if (matchesGunName(id, f[0])) s.attachments[static_cast<int>(id)] = wa;
            }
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
    f << "follow_recoil " << (s.followRecoilCrosshair ? "on" : "off") << "\n";
    f << "teammate_labels " << (s.teammateLabels ? "on" : "off") << "\n";
    f << "enemy_labels " << (s.enemyLabels ? "on" : "off") << "\n";
    f << "gun_reflections " << (s.gunReflections ? "on" : "off") << "\n";
    f << "realism_fx " << (s.realismFx ? "on" : "off") << "\n";
    f << "player_contrast " << (s.playerContrast ? "on" : "off") << "\n";
    f << "pip_scopes " << (s.pipScopes ? "on" : "off") << "\n";
    f << "comic_pencil_art " << (s.comicPencilArt ? "on" : "off") << "\n";
    f << "leaderboard_mode " << (s.leaderboardToggle ? "toggle" : "hold") << "\n";
    f << "controller_sens " << s.controllerSens << "\n";
    f << "controller_aim_assist " << (s.controllerAimAssist ? "on" : "off") << "\n";
    f << "controller_vibration " << (s.controllerVibration ? "on" : "off") << "\n";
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
    f << "weather " << s.weather << "\n";
    for (int i = 0; i < kBindCount; ++i) {
        if (s.binds.keys[i] != kBindMeta[i].defaultVk) f << "bind " << kBindMeta[i].id << " " << s.binds.keys[i] << "\n";
    }
    static const char* kObjNames[5] = {"flag", "bomb", "points", "domination", "gungame"};
    f << "objective " << kObjNames[std::clamp(s.objective, 0, 4)] << "\n";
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
    f << "menu_rear_pos_x " << std::clamp(s.menuRearPosX, -1.80f, 1.40f) << "\n";
    f << "menu_rear_pos_y " << std::clamp(s.menuRearPosY, -0.85f, 0.85f) << "\n";
    f << "menu_rear_pos_z " << std::clamp(s.menuRearPosZ, -1.50f, 1.50f) << "\n";
    f << "menu_front_pos_x " << std::clamp(s.menuFrontPosX, -1.80f, 1.40f) << "\n";
    f << "menu_front_pos_y " << std::clamp(s.menuFrontPosY, -0.85f, 0.85f) << "\n";
    f << "menu_front_pos_z " << std::clamp(s.menuFrontPosZ, -1.50f, 1.50f) << "\n";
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
        const WeaponAttachments& wa = s.attachments[static_cast<int>(id)];
        if (!wa.isStock() || id == WeaponId::Cv9k) {
            f << "attach " << getWeaponSpec(id).name << "|" << int(wa.muzzle) << "|" << int(wa.underbarrel) << "|"
              << int(wa.magazine) << "|" << int(wa.optic) << "\n";
        }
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

// Windows file picker for Source 2 VPK archives (*.vpk). Returns chosen path, or empty.
static std::wstring chooseVpkFile(HWND owner,
                                  const wchar_t* title = L"Import Source 2 VPK Map",
                                  const wchar_t* filterLabel = L"Source 2 VPK Maps (*.vpk)") {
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
    const COMDLG_FILTERSPEC types[] = {{filterLabel, L"*.vpk"}, {L"All files", L"*.*"}};
    dlg->SetFileTypes(2, types);
    dlg->SetTitle(title);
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
    std::wstring cmd = L"python -u \"" + script + L"\" \"" + vpkPath + L"\" --name \"" + std::wstring(key.begin(), key.end()) +
                       L"\" --out-root \"" + wroot + L"\"";

    SetWindowTextW(a.hwnd, L"Vectorpoint  \x2014  Importing VPK map...");
    const std::string loadTitle = "VPK MAP IMPORT  \xC2\xB7  " + key;
    float pct = 0.03f;
    float softCap = 0.11f;
    std::string stage = "Starting VPK map import...";
    if (showUi) {
        a.isLoading = true;
        pumpLoadingScreen(loadTitle.c_str(), pct, stage.c_str(), true);
    }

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
    size_t parsedPos = 0;
    auto parseProgressLines = [&]() {
        for (;;) {
            const size_t nl = output.find('\n', parsedPos);
            if (nl == std::string::npos) break;
            std::string ln = output.substr(parsedPos, nl - parsedPos);
            parsedPos = nl + 1;
            if (!ln.empty() && ln.back() == '\r') ln.pop_back();
            if (ln.rfind("PROGRESS=", 0) == 0) {
                std::string rest = ln.substr(9);
                const size_t sp = rest.find(' ');
                if (sp != std::string::npos) {
                    const float p = std::strtof(rest.substr(0, sp).c_str(), nullptr);
                    pct = std::max(pct, std::clamp(p, 0.02f, 0.99f));
                    stage = rest.substr(sp + 1);
                    // Allow smooth visual creeping during long external stages (VRF decompile / bot training).
                    if (pct < 0.40f) softCap = 0.40f;
                    else if (pct < 0.65f) softCap = std::min(0.65f, pct + 0.05f);
                    else if (pct < 0.90f) softCap = std::min(0.90f, pct + 0.04f);
                    else softCap = 0.99f;
                }
            }
        }
    };

    DWORD exitCode = 1;
    if (ok) {
        while (WaitForSingleObject(pi.hProcess, 40) == WAIT_TIMEOUT) {
            DWORD avail = 0;
            while (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                char tmp[2048];
                DWORD got = 0;
                if (ReadFile(hRead, tmp, std::min<DWORD>(avail, sizeof(tmp) - 1), &got, nullptr) && got > 0)
                    output.append(tmp, got);
                else
                    break;
            }
            parseProgressLines();
            if (showUi) {
                if (pct < softCap) pct = std::min(softCap, pct + 0.0012f);
                pumpLoadingScreen(loadTitle.c_str(), pct, stage.c_str());
            }
        }
        DWORD avail = 0;
        while (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            char tmp[2048];
            DWORD got = 0;
            if (ReadFile(hRead, tmp, std::min<DWORD>(avail, sizeof(tmp) - 1), &got, nullptr) && got > 0)
                output.append(tmp, got);
            else
                break;
        }
        parseProgressLines();
        GetExitCodeProcess(pi.hProcess, &exitCode);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    CloseHandle(hRead);
    if (showUi) a.isLoading = false;
    SetWindowTextW(a.hwnd, L"Vectorpoint");

    if (!ok || exitCode != 0) {
        if (showUi) {
            std::string errDetail;
            std::istringstream iss(output);
            std::string ln;
            while (std::getline(iss, ln)) {
                if (!ln.empty() && ln.back() == '\r') ln.pop_back();
                if (ln.find("ERROR:") != std::string::npos) errDetail = ln;
            }
            std::wstring msg = L"Failed to import the selected VPK map.\n\nMake sure Python (with numpy & pillow) and tools\\vrf\\Source2Viewer-CLI.exe are available, and that the VPK contains a compiled Source 2 world (.vwrld_c).";
            if (!errDetail.empty()) {
                msg += L"\n\nDetails: ";
                msg += std::wstring(errDetail.begin(), errDetail.end());
            }
            MessageBoxW(a.hwnd, msg.c_str(), L"VPK Import Failed", MB_OK | MB_ICONERROR);
        }
        return false;
    }

    std::string importedName = key;
    {
        std::istringstream iss(output);
        std::string ln;
        while (std::getline(iss, ln)) {
            if (!ln.empty() && ln.back() == '\r') ln.pop_back();
            if (ln.rfind("RESULT_NAME=", 0) == 0) importedName = ln.substr(12);
        }
    }

    // Verify & auto-repair AI playability on the newly imported VPK level (clears any blocked/stranded spawn).
    {
        const std::string impPath = levelPathForName(importedName);
        LevelData impLevel;
        if (loadLevelFile(impPath, impLevel)) {
            std::vector<std::string> fixes;
            ensureLevelAiPlayable(impLevel, &fixes);
            if (!fixes.empty()) saveLevelFile(impPath, impLevel);
        }
    }

    refreshLevels();
    for (size_t i = 0; i < a.levels.size(); ++i) {
        if (_stricmp(a.levels[i].name.c_str(), importedName.c_str()) == 0) {
            a.settings.levelIndex = static_cast<int>(i);
            break;
        }
    }
    savePrefs(a.settings);
    if (a.mode == ScreenMode::Editor) {
        enterEditor(selectedLevel());
        a.editor.flash("Imported VPK map: " + importedName);
    }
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
    a.renderer.clearAssetCache();
    const int idx = propModelIndex(newKey);
    if (idx >= 0) {
        const auto cats = propModelCategories();
        for (size_t ci = 0; ci < cats.size(); ++ci) {
            if (cats[ci] == newCat) {
                a.editor.setObjectCategory(static_cast<int>(ci));
                break;
            }
        }
        a.editor.setTool(EdTool::Prop);
        a.editor.setPropType(PropType::Model);
        a.editor.setPropModel(idx);
        a.editor.flash("Imported '" + (newLabel.empty() ? newKey : newLabel) + "' -> " + newCat);
    }
    return true;
}

static bool importVpkAssets(App& a, std::wstring vpkPath) {
    if (vpkPath.empty()) {
        vpkPath = chooseVpkFile(a.hwnd, L"Import 3D Assets from Source 2 VPK", L"Source 2 VPK Archives (*.vpk)");
    }
    if (vpkPath.empty()) return false;

    std::string root = levelsDirectory();
    if (root.size() >= 7) root = root.substr(0, root.size() - 7);
    while (!root.empty() && (root.back() == '\\' || root.back() == '/')) root.pop_back();
    std::wstring wroot(root.begin(), root.end());
    std::wstring script = wroot + L"\\tools\\vpk_assets_import.py";
    std::wstring cmd = L"python -u \"" + script + L"\" \"" + vpkPath + L"\" --out-root \"" + wroot + L"\"";

    a.isLoading = true;
    float pct = 0.04f;
    std::string stage = "Scanning VPK archive for 3D prop models...";
    pumpLoadingScreen("VPK 3D ASSET IMPORT", pct, stage.c_str(), true);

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
    size_t parsedPos = 0;
    auto parseProgressLines = [&]() {
        for (;;) {
            const size_t nl = output.find('\n', parsedPos);
            if (nl == std::string::npos) break;
            std::string ln = output.substr(parsedPos, nl - parsedPos);
            parsedPos = nl + 1;
            if (!ln.empty() && ln.back() == '\r') ln.pop_back();
            if (ln.rfind("PROGRESS=", 0) == 0) {
                std::string rest = ln.substr(9);
                const size_t sp = rest.find(' ');
                if (sp != std::string::npos) {
                    const float p = std::strtof(rest.substr(0, sp).c_str(), nullptr);
                    pct = std::clamp(p, 0.02f, 0.99f);
                    stage = rest.substr(sp + 1);
                }
            }
        }
    };

    DWORD exitCode = 1;
    if (ok) {
        while (WaitForSingleObject(pi.hProcess, 40) == WAIT_TIMEOUT) {
            DWORD avail = 0;
            while (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                char tmp[2048];
                DWORD got = 0;
                if (ReadFile(hRead, tmp, std::min<DWORD>(avail, sizeof(tmp) - 1), &got, nullptr) && got > 0)
                    output.append(tmp, got);
                else
                    break;
            }
            parseProgressLines();
            pumpLoadingScreen("VPK 3D ASSET IMPORT", pct, stage.c_str());
        }
        DWORD avail = 0;
        while (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            char tmp[2048];
            DWORD got = 0;
            if (ReadFile(hRead, tmp, std::min<DWORD>(avail, sizeof(tmp) - 1), &got, nullptr) && got > 0)
                output.append(tmp, got);
            else
                break;
        }
        parseProgressLines();
        GetExitCodeProcess(pi.hProcess, &exitCode);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    CloseHandle(hRead);
    a.isLoading = false;

    if (!ok || exitCode != 0) {
        std::string errDetail;
        std::istringstream iss(output);
        std::string ln;
        while (std::getline(iss, ln)) {
            if (!ln.empty() && ln.back() == '\r') ln.pop_back();
            if (ln.find("ERROR:") != std::string::npos) errDetail = ln;
        }
        std::wstring msg = L"Could not import 3D asset models from the selected VPK archive.\n\n"
                           L"Make sure Python (with numpy & Pillow) and tools\\vrf\\Source2Viewer-CLI.exe are available, "
                           L"and that the VPK contains compiled Source 2 3D models (.vmdl_c).";
        if (!errDetail.empty()) {
            msg += L"\n\nDetails: ";
            msg += std::wstring(errDetail.begin(), errDetail.end());
        }
        MessageBoxW(a.hwnd, msg.c_str(), L"VPK 3D Asset Import Failed", MB_OK | MB_ICONERROR);
        return false;
    }

    int count = 0;
    std::string firstKey, newCat, packName;
    std::istringstream iss(output);
    std::string ln;
    while (std::getline(iss, ln)) {
        if (!ln.empty() && ln.back() == '\r') ln.pop_back();
        if (ln.rfind("RESULT_COUNT=", 0) == 0) count = std::atoi(ln.substr(13).c_str());
        else if (ln.rfind("RESULT_FIRST_KEY=", 0) == 0) firstKey = ln.substr(17);
        else if (ln.rfind("RESULT_CATEGORY=", 0) == 0) newCat = ln.substr(16);
        else if (ln.rfind("RESULT_PACK=", 0) == 0) packName = ln.substr(12);
    }
    if (newCat.empty()) newCat = "VPK Assets";

    reloadPropModels();
    a.renderer.clearAssetCache();
    a.editor.setTool(EdTool::Prop);
    a.editor.setPropType(PropType::Model);
    const auto cats = propModelCategories();
    for (size_t ci = 0; ci < cats.size(); ++ci) {
        if (cats[ci] == newCat) {
            a.editor.setObjectCategory(static_cast<int>(ci));
            break;
        }
    }
    const int idx = propModelIndex(firstKey);
    if (idx >= 0) a.editor.setPropModel(idx);
    const std::string packTag = packName.empty() ? "" : (" (" + packName + ")");
    char toast[192];
    std::snprintf(toast, sizeof(toast), "Imported %d 3D asset%s%s -> %s",
                  count, count == 1 ? "" : "s",
                  packTag.c_str(),
                  newCat.c_str());
    a.editor.flash(toast);
    return count > 0;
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

// Dev: US_OBJECTIVE=flag|bomb|points|domination|gungame and US_TEAM=<1..12> play that match without touching the saved settings.
static Objective devObjective(int picked) {
#pragma warning(suppress : 4996)
    if (const char* v = std::getenv("US_OBJECTIVE")) {
        picked = !std::strcmp(v, "bomb") ? 1 : (!std::strcmp(v, "points") ? 2 : (!std::strcmp(v, "domination") ? 3 : (!std::strcmp(v, "gungame") ? 4 : 0)));
    }
    return static_cast<Objective>(std::clamp(picked, 0, 4));
}

static int devTeamSize(int size) {
#pragma warning(suppress : 4996)
    if (const char* v = std::getenv("US_TEAM")) size = std::atoi(v);
    return std::clamp(size, 1, VersusConfig::kMaxTeam);
}

static void enterMatch(App& a);

void startFiringRange() {
    App& a = *gApp;
    a.watchAi = false;
    a.watchPaused = false;
    if (a.mode == ScreenMode::Loadout) {
        if (a.wrapEditing) endWrapEdit();
        if (a.loadoutTurning) ReleaseCapture();
        a.loadoutTurning = false;
        savePrefs(a.settings);
    }
    a.isLoading = true;
    pumpLoadingScreen("FIRING RANGE", 0.12f, "Loading Tactical Firing Range...", true);
    if (a.activeLevelKey != "builtin:vp_firing_range") {
        GameMap m = makeFiringRangeMap();
        setActiveMap(std::move(m));
        a.renderer.setMapAtmosphereOverride(a.cliMoodOverride ? -1 : 0, a.cliWeatherOverride ? -1 : 0);
        a.renderer.rebuildWorld(true, false, [&](float f, const char* st) {
            pumpLoadingScreen("FIRING RANGE", 0.18f + 0.68f * clampf(f, 0.0f, 1.0f), st);
        });
        a.activeLevelKey = "builtin:vp_firing_range";
    }
    pumpLoadingScreen("FIRING RANGE", 0.90f, "Spawning targets & equipping Gunsmith kit...", true);
    a.firingRange = true;
    a.testPlay = false;
    a.editorTest = false;
    a.game = std::make_unique<GameState>(createFiringRangeMatch(GetTickCount()));
    if (Player* me = humanPlayer(*a.game)) {
        std::copy(std::begin(a.settings.attachments), std::end(a.settings.attachments), std::begin(me->attachments));
    }
    enableFreeArsenal(*a.game);
    if (Player* me = humanPlayer(*a.game)) {
        std::copy(std::begin(a.settings.attachments), std::end(a.settings.attachments), std::begin(me->attachments));
        if (inArsenal(a.settings.secondaryPick)) tryBuyWeapon(*a.game, *me, a.settings.secondaryPick);
        if (inArsenal(a.settings.primaryPick)) tryBuyWeapon(*a.game, *me, a.settings.primaryPick);
        // If user was inspecting a specific pistol in Gunsmith, equip it ready; otherwise equip primary rifle.
        if (inArsenal(a.loadoutView) && getWeaponSpec(a.loadoutView).slot == WeaponSlot::Secondary) {
            tryBuyWeapon(*a.game, *me, a.loadoutView);
            me->activeSlot = WeaponSlot::Secondary;
        } else {
            me->activeSlot = WeaponSlot::Primary;
        }
        me->flares = 6;
    }
    enterMatch(a);
}

void startMatch() {
    App& a = *gApp;
    a.firingRange = false;
    if (a.activeLevelKey == "builtin:vp_firing_range") a.activeLevelKey.clear();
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
    pumpLoadingScreen(mapTitle.c_str(), 0.88f, "Spawning teams & equipping weapons...", true);
    // Soldiers against soldiers; the dev demos (and --classic) play classic bomb rounds.
    // Watch AI mode spawns 0 humans (pure AI vs AI) so every slot on both teams is an active bot.
    const bool classic = !a.watchAi && (a.classic || a.ragdollDemo || a.fxDemo || a.motionDemo || a.hitDemo);
    a.game = std::make_unique<GameState>(
        a.watchAi ? createVersusMatch(devObjective(a.settings.objective), devTeamSize(a.settings.teamSize), GetTickCount(), std::vector<VersusSlot>{})
        : classic ? createMatch(a.settings.chosenTeam, a.settings.roundsToWin, GetTickCount())
                  : createVersusMatch(devObjective(a.settings.objective), devTeamSize(a.settings.teamSize), GetTickCount(), a.settings.chosenTeam));
    a.game->autopilotHuman = a.autopilot;
    a.game->enemyHoldFire = a.testPlay && !a.watchAi;
    a.game->botSkill = std::clamp(a.settings.botSkill, 0, 3);
    if (a.watchAi) {
        a.spectateCam = SpectateCamMode::FirstPerson;
        a.spectateXray = true;
        a.watchAutoCam = true;
        a.watchTelemetry = true;
        a.watchSpeedIdx = 2;
        a.watchPaused = false;
        a.watchSwitchCooldown = 2.0f;
        a.watchDeadHold = 0.0f;
        const GameMap& gm = getGameMap();
        a.freeCamPos = {gm.width * 0.5f, 14.0f, gm.depth * 0.5f};
    }
    if (a.testPlay) enablePracticeMode(*a.game);
    if (a.ragdollDemo || a.fxDemo || a.viewMode || a.motionDemo || a.hitDemo) {
        a.game->pauseBots = true;
        a.game->phase = Phase::Live;
        a.game->phaseTime = 600.0f;
        if (!a.motionDemo) a.demoStage = 0; // the motion demo may start at a chosen stage
        a.demoTimer = 0.0f;
    }
    if (Player* me = humanPlayer(*a.game)) {
        std::copy(std::begin(a.settings.attachments), std::end(a.settings.attachments), std::begin(me->attachments));
    }
    enableFreeArsenal(*a.game); // standard kit (in Gun Game, enforces exact tier ladder weapon instead!)
    // The rifle and handgun picked in the loadout: equipped at the start and restored after every respawn.
    if (Player* me = humanPlayer(*a.game)) {
        std::copy(std::begin(a.settings.attachments), std::end(a.settings.attachments), std::begin(me->attachments));
        if (!(a.game->mode == GameMode::Versus && a.game->versus.objective == Objective::GunGame)) {
            if (inArsenal(a.settings.secondaryPick)) tryBuyWeapon(*a.game, *me, a.settings.secondaryPick);
            if (inArsenal(a.settings.primaryPick)) tryBuyWeapon(*a.game, *me, a.settings.primaryPick);
            me->activeSlot = WeaponSlot::Primary;
        }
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
    a.scoreboardToggled = false;
    a.buyQueue.clear();
    a.spectateId = -1;
    a.matchXp.reset(a.profile.rankIndex());
    if (Player* p = localPlayer()) {
        a.camYaw = p->yaw;
        a.camPitch = 0.0f;
    } else if (a.watchAi && a.game && !a.game->players.empty()) {
        a.spectateId = a.game->players[0].id;
        a.camYaw = a.game->players[0].yaw;
        a.camPitch = -0.18f;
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
    a.scoreboardToggled = false;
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
    if (a.mode == ScreenMode::Multiplayer && a.net.role() == NetRole::None && !a.lanDemo) {
        if (!a.lanBrowser.active()) a.lanBrowser.start(a.netLoopback);
        a.lanBrowser.update(netNow());
        ui.lanServers.clear();
        for (const LanServerEntry& e : a.lanBrowser.servers()) {
            ui.lanServers.push_back({e.hostName, e.address, e.code, e.level, static_cast<int>(e.objective), e.players, e.maxPlayers, e.inMatch});
        }
    } else if (a.lanBrowser.active()) {
        a.lanBrowser.stop();
    }
    if (a.net.role() == NetRole::None && a.mode != ScreenMode::Multiplayer) return;
    if (a.net.role() != NetRole::None) {
        a.net.update(netNow());
        if (a.game) {
            for (const NetChatItem& ci : a.net.takeChat()) {
                pushChatMessage(*a.game, ci.sender, ci.team, ci.teamOnly, ci.text);
            }
        }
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
        const Objective obj = static_cast<Objective>(std::clamp(a.settings.objective, 0, 4));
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
    a.watchAi = false;
    a.watchPaused = false;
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
    a.watchAi = false;
    a.watchPaused = false;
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
    case UiAction::NetLanJoin:
        if (act.param >= 0 && act.param < static_cast<int>(a.netUi.lanServers.size())) {
            const NetLanRow& srv = a.netUi.lanServers[act.param];
            a.netUi.address = srv.address;
            a.netUi.code = srv.code;
            netJoinGame(a);
        }
        break;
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
        a.lanBrowser.stop();
        a.mode = ScreenMode::MainMenu;
        break;
    case UiAction::StartMatch:
    case UiAction::StartTestPlay:
    case UiAction::StartWatchAi: {
        std::string err;
        if (!activateLevel(selectedLevel(), &err)) {
            // Not playable yet: open it in the editor and say what is missing.
            enterEditor(selectedLevel());
            a.editor.flash("Can't play: " + err);
            break;
        }
        a.editorTest = false;
        a.testPlay = act.type == UiAction::StartTestPlay;
        a.watchAi = act.type == UiAction::StartWatchAi;
        a.menuMatchSetupOpen = false;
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
    case UiAction::EdMood: a.editor.cycleMood(act.param); break;
    case UiAction::EdWeather: a.editor.cycleWeather(act.param); break;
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
        if (act.param >= 0 && act.param < static_cast<int>(a.editor.openList.size())) {
            const LevelEntry target = a.editor.openList[act.param];
            a.editor.deleteArmIndex = -1;
            const bool isCur = (!a.editor.path().empty() && !target.path.empty() && _stricmp(a.editor.path().c_str(), target.path.c_str()) == 0) ||
                               (_stricmp(a.editor.level().name.c_str(), target.name.c_str()) == 0);
            if (isCur && !a.editor.dirty()) {
                a.editor.openDialog = false;
                a.editor.openArmIndex = -1;
                break;
            }
            if (a.editor.dirty() && a.editor.openArmIndex != act.param) {
                a.editor.openArmIndex = act.param;
                a.editor.flash("Unsaved changes: SAVE first, or click the map again to switch");
                break;
            }
            a.editor.openLevel(target);
            refreshLevels();
            for (size_t li = 0; li < a.levels.size(); ++li) {
                if (_stricmp(a.levels[li].name.c_str(), a.editor.level().name.c_str()) == 0) {
                    a.settings.levelIndex = static_cast<int>(li);
                    break;
                }
            }
            savePrefs(a.settings);
        }
        break;
    case UiAction::EdOpenDelete:
        if (act.param >= 0 && act.param < static_cast<int>(a.editor.openList.size())) {
            const LevelEntry target = a.editor.openList[act.param];
            a.editor.openArmIndex = -1;
            if (target.path.empty()) {
                a.editor.flash("Built-in map cannot be deleted");
                break;
            }
            if (a.editor.deleteArmIndex != act.param) {
                a.editor.deleteArmIndex = act.param;
                a.editor.flash("Click CONFIRM? again to permanently delete '" + target.name + "'");
                break;
            }
            const bool deletingCurrent =
                (!a.editor.path().empty() && _stricmp(a.editor.path().c_str(), target.path.c_str()) == 0) ||
                (_stricmp(a.editor.level().name.c_str(), target.name.c_str()) == 0);
            std::string err;
            if (!deleteLevelFile(target, &err)) {
                a.editor.deleteArmIndex = -1;
                a.editor.flash("Delete failed: " + err);
                break;
            }
            const std::string deletedName = target.name;
            a.editor.deleteArmIndex = -1;
            refreshLevels();
            a.editor.openList = listLevels();
            const int pages = std::max(1, (static_cast<int>(a.editor.openList.size()) + 9) / 10);
            a.editor.openPage = std::clamp(a.editor.openPage, 0, pages - 1);
            if (deletingCurrent) {
                if (!a.editor.openList.empty()) {
                    const int nextIdx = std::min(act.param, static_cast<int>(a.editor.openList.size()) - 1);
                    a.editor.openLevel(a.editor.openList[nextIdx]);
                    for (size_t li = 0; li < a.levels.size(); ++li) {
                        if (_stricmp(a.levels[li].name.c_str(), a.editor.level().name.c_str()) == 0) {
                            a.settings.levelIndex = static_cast<int>(li);
                            break;
                        }
                    }
                } else {
                    a.editor.openDialog = false;
                    a.editor.newLevel();
                }
                savePrefs(a.settings);
                a.editor.flash("Deleted '" + deletedName + "' and switched to '" + a.editor.level().name + "'");
            } else {
                savePrefs(a.settings);
                a.editor.flash("Deleted map '" + deletedName + "'");
            }
        }
        break;
    case UiAction::EdOpenPage: {
        const int pages = std::max(1, (static_cast<int>(a.editor.openList.size()) + 9) / 10);
        a.editor.openPage = std::clamp(a.editor.openPage + (act.param >= 0 ? 1 : -1), 0, pages - 1);
        a.editor.deleteArmIndex = -1;
        a.editor.openArmIndex = -1;
        break;
    }
    case UiAction::EdOpenCancel:
        a.editor.openDialog = false;
        a.editor.deleteArmIndex = -1;
        a.editor.openArmIndex = -1;
        break;
    case UiAction::EdSwitchMap: {
        const int dir = act.param >= 0 ? 1 : -1;
        const std::vector<LevelEntry> list = listLevels();
        if (list.size() <= 1) {
            a.editor.flash(list.empty() ? "No saved maps to switch to" : "Only 1 map available");
            break;
        }
        if (a.editor.dirty() && a.editor.switchArmDir != dir) {
            a.editor.switchArmDir = dir;
            a.editor.flash("Unsaved changes: SAVE first, or click arrow again to switch maps");
            break;
        }
        int cur = 0;
        for (size_t i = 0; i < list.size(); ++i) {
            const bool samePath = !a.editor.path().empty() && !list[i].path.empty() && _stricmp(a.editor.path().c_str(), list[i].path.c_str()) == 0;
            const bool sameName = _stricmp(a.editor.level().name.c_str(), list[i].name.c_str()) == 0;
            if (samePath || sameName) {
                cur = static_cast<int>(i);
                break;
            }
        }
        const int next = (cur + dir + static_cast<int>(list.size())) % static_cast<int>(list.size());
        a.editor.openLevel(list[next]);
        refreshLevels();
        for (size_t li = 0; li < a.levels.size(); ++li) {
            if (_stricmp(a.levels[li].name.c_str(), a.editor.level().name.c_str()) == 0) {
                a.settings.levelIndex = static_cast<int>(li);
                break;
            }
        }
        savePrefs(a.settings);
        break;
    }
    case UiAction::EdSave:
        if (a.editor.save()) refreshLevels();
        break;
    case UiAction::EdUndo: a.editor.undo(); break;
    case UiAction::EdRedo: a.editor.redo(); break;
    case UiAction::EdTest: testFromEditor(); break;
    case UiAction::EdLighting: a.editor.toggleLightingPreview(); break;
    case UiAction::EdModelView: a.editor.toggleModelView(); break;
    case UiAction::EdToggleColliders: a.editor.toggleColliders(); break;
    case UiAction::EdToggleMarkers: a.editor.toggleMarkers(); break;
    case UiAction::EdSelFilter: a.editor.setSelFilter(static_cast<EdSelFilter>(std::clamp(act.param, 0, static_cast<int>(EdSelFilter::Count) - 1))); break;
    case UiAction::EdDropFloor: a.editor.dropSelectionToFloor(); break;
    case UiAction::EdOutlinerToggle: a.editor.toggleOutliner(); break;
    case UiAction::EdOutlinerTab: a.editor.setOutlinerTab(act.param); break;
    case UiAction::EdOutlinerPage: a.editor.pageOutliner(act.param); break;
    case UiAction::EdOutlinerPick: {
        EdSel s{static_cast<EdSelKind>((act.param >> 20) & 0xFF), act.param & 0xFFFFF};
        a.editor.selectObject(s, true);
        break;
    }
    case UiAction::EdOutlinerDelete: {
        EdSel s{static_cast<EdSelKind>((act.param >> 20) & 0xFF), act.param & 0xFFFFF};
        a.editor.deleteObject(s);
        break;
    }
    case UiAction::EdSearchFocus: a.editor.focusSearch(act.param != 0); break;
    case UiAction::EdSearchClear: a.editor.clearSearch(); break;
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
        a.settings.objective = std::clamp(act.param, 0, 4);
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
        if (a.firingRange) {
            startFiringRange();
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
        a.scoreboardToggled = false;
        a.watchAi = false;
        a.watchPaused = false;
        a.watchSpeedIdx = 2;
        a.renderer.setMapAtmosphereOverride(-1, -1);
        if (a.firingRange) {
            a.firingRange = false;
            if (a.activeLevelKey == "builtin:vp_firing_range") a.activeLevelKey.clear();
        }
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
        a.settings.botSkill = (act.param >= 1 && act.param <= 4) ? (act.param - 1) : ((a.settings.botSkill + 1) % 4);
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
    case UiAction::MenuRearPosX:
        a.settings.menuRearPosX = std::clamp(a.settings.menuRearPosX + (act.param >= 0 ? 0.10f : -0.10f), -1.80f, 1.40f);
        savePrefs(a.settings);
        break;
    case UiAction::MenuRearPosY:
        a.settings.menuRearPosY = std::clamp(a.settings.menuRearPosY + (act.param >= 0 ? 0.05f : -0.05f), -0.85f, 0.85f);
        savePrefs(a.settings);
        break;
    case UiAction::MenuRearPosZ:
        a.settings.menuRearPosZ = std::clamp(a.settings.menuRearPosZ + (act.param >= 0 ? 0.10f : -0.10f), -1.50f, 1.50f);
        savePrefs(a.settings);
        break;
    case UiAction::MenuFrontPosX:
        a.settings.menuFrontPosX = std::clamp(a.settings.menuFrontPosX + (act.param >= 0 ? 0.10f : -0.10f), -1.80f, 1.40f);
        savePrefs(a.settings);
        break;
    case UiAction::MenuFrontPosY:
        a.settings.menuFrontPosY = std::clamp(a.settings.menuFrontPosY + (act.param >= 0 ? 0.05f : -0.05f), -0.85f, 0.85f);
        savePrefs(a.settings);
        break;
    case UiAction::MenuFrontPosZ:
        a.settings.menuFrontPosZ = std::clamp(a.settings.menuFrontPosZ + (act.param >= 0 ? 0.10f : -0.10f), -1.50f, 1.50f);
        savePrefs(a.settings);
        break;
    case UiAction::MenuStageDrag:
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
        a.settings.menuRearPosX = 0.0f;
        a.settings.menuRearPosY = 0.0f;
        a.settings.menuRearPosZ = 0.0f;
        a.settings.menuFrontPosX = 0.0f;
        a.settings.menuFrontPosY = 0.0f;
        a.settings.menuFrontPosZ = 0.0f;
        a.settings.menuBgPath.clear();
        a.settings.menuBgBlur = 0.0f;
        a.settings.menuBgDarkness = 0.35f;
        a.menuLoadWait = 2;
        savePrefs(a.settings);
        break;
    case UiAction::EdImportModel:
        importCustom3dModel(a);
        break;
    case UiAction::EdImportVpkAssets:
        importVpkAssets(a, L"");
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
        a.renderer.clearMapMoodOverride();
        a.settings.lightingMood = (a.settings.lightingMood + 1) % 4;
        savePrefs(a.settings);
        break;
    case UiAction::CycleWeather:
        a.renderer.clearMapWeatherOverride();
        a.settings.weather = (a.settings.weather + 1) % 4;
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
    case UiAction::ToggleFollowRecoil:
        a.settings.followRecoilCrosshair = !a.settings.followRecoilCrosshair;
        savePrefs(a.settings);
        break;
    case UiAction::ToggleTeammateLabels:
        a.settings.teammateLabels = !a.settings.teammateLabels;
        savePrefs(a.settings);
        break;
    case UiAction::ToggleEnemyLabels:
        a.settings.enemyLabels = !a.settings.enemyLabels;
        savePrefs(a.settings);
        break;
    case UiAction::ToggleGunReflections:
        a.settings.gunReflections = !a.settings.gunReflections;
        savePrefs(a.settings);
        break;
    case UiAction::ToggleRealismFx:
        a.settings.realismFx = !a.settings.realismFx;
        a.settings.graphicsPreset = -1;
        savePrefs(a.settings);
        break;
    case UiAction::TogglePlayerContrast:
        a.settings.playerContrast = !a.settings.playerContrast;
        savePrefs(a.settings);
        break;
    case UiAction::TogglePipScopes:
        a.settings.pipScopes = !a.settings.pipScopes;
        savePrefs(a.settings);
        break;
    case UiAction::ToggleComicPencilArt:
        a.settings.comicPencilArt = !a.settings.comicPencilArt;
        savePrefs(a.settings);
        break;
    case UiAction::ToggleLeaderboardMode:
        a.settings.leaderboardToggle = !a.settings.leaderboardToggle;
        a.scoreboardToggled = false;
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
    case UiAction::LoAttach:
        if (inArsenal(a.loadoutView)) {
            const int slot = act.param / 8;
            const int val = act.param % 8;
            WeaponAttachments& wa = a.settings.attachments[static_cast<int>(a.loadoutView)];
            if (slot == 0) wa.muzzle = static_cast<uint8_t>(std::clamp(val, 0, 3));
            else if (slot == 1) wa.underbarrel = static_cast<uint8_t>(std::clamp(val, 0, kUnderAttachCount - 1));
            else if (slot == 2) wa.magazine = static_cast<uint8_t>(std::clamp(val, 0, 2));
            else if (slot == 3) wa.optic = static_cast<uint8_t>(std::clamp(val, 0, kOpticAttachCount - 1));
            if (a.game) {
                if (Player* me = localPlayer()) {
                    me->attachments[static_cast<int>(a.loadoutView)] = wa;
                    if (slot == 0) me->suppressorOverride = -1; // honor Gunsmith muzzle choice immediately
                    if (slot == 2) {
                        const int cap = me->effectiveMagSize(a.loadoutView);
                        me->stashMag[static_cast<int>(a.loadoutView)] = cap;
                        if (me->primary == a.loadoutView) me->primaryMag = cap;
                        if (me->secondary == a.loadoutView) me->secondaryMag = cap;
                    }
                }
            }
            savePrefs(a.settings);
        }
        break;
    case UiAction::LoZoom:
        if (act.param == 0) {
            a.loadoutZoom = 1.0f;
            a.loadoutPitch = -0.10f;
            a.loadoutYaw = kPi * 0.5f;
            a.loadoutAuto = true;
        } else {
            const float step = act.param > 0 ? 1.22f : (1.0f / 1.22f);
            a.loadoutZoom = std::clamp(a.loadoutZoom * step, 0.55f, 2.60f);
        }
        break;
    case UiAction::LoTestRange:
        startFiringRange();
        break;
    case UiAction::LoTab:
        a.loadoutTab = std::clamp(act.param, 0, 3);
        a.calStatus.clear();
        break;
    case UiAction::LoCalStep: {
        const int field = act.param / 2;
        const float dir = (act.param & 1) ? 1.0f : -1.0f;
        WeaponCalibration c = weaponCalibration(a.loadoutView);
        switch (field) {
        case 0: c.scale += dir * 0.02f; break;
        case 1: c.gripOff.x += dir * 0.002f; break;
        case 2: c.gripOff.y += dir * 0.002f; break;
        case 3: c.gripOff.z += dir * 0.002f; break;
        case 4: c.muzzleOff.x += dir * 0.005f; break;
        case 5: c.muzzleOff.y += dir * 0.005f; break;
        case 6: c.muzzleOff.z += dir * 0.005f; break;
        case 7: c.scopeOff.x += dir * 0.002f; break;
        case 8: c.scopeOff.y += dir * 0.002f; break;
        case 9: c.scopeOff.z += dir * 0.002f; break;
        default: break;
        }
        setWeaponCalibration(a.loadoutView, c);
        a.calStatus = "LIVE PREVIEW UPDATED (CLICK SAVE TO PERSIST)";
        break;
    }
    case UiAction::LoCalSave:
        if (saveWeaponCalibrations(weaponCalibrationPath())) a.calStatus = "SAVED TO weapon_calibrations.txt";
        else a.calStatus = "SAVE FAILED (CHECK PERMISSIONS)";
        break;
    case UiAction::LoCalReset:
        resetWeaponCalibration(a.loadoutView);
        a.calStatus = "RESET TO FACTORY ALIGNMENT";
        break;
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
    case UiAction::CtrlSensDown:
        a.settings.controllerSens = std::max(0.4f, std::round((a.settings.controllerSens - 0.1f) * 10.0f) / 10.0f);
        savePrefs(a.settings);
        break;
    case UiAction::CtrlSensUp:
        a.settings.controllerSens = std::min(2.5f, std::round((a.settings.controllerSens + 0.1f) * 10.0f) / 10.0f);
        savePrefs(a.settings);
        break;
    case UiAction::ToggleCtrlAimAssist:
        a.settings.controllerAimAssist = !a.settings.controllerAimAssist;
        savePrefs(a.settings);
        break;
    case UiAction::ToggleCtrlVibration:
        a.settings.controllerVibration = !a.settings.controllerVibration;
        if (!a.settings.controllerVibration) a.gamepad.stopRumble();
        savePrefs(a.settings);
        break;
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
    case UiAction::ToggleScoreboard:
        a.scoreboardToggled = !a.scoreboardToggled;
        if (a.scoreboardToggled) a.renderer.setMatchReplayOpen(false);
        break;
    case UiAction::ToggleMatchReplay:
        a.renderer.toggleMatchReplay();
        if (a.renderer.matchReplayOpen()) a.scoreboardToggled = false;
        break;
    case UiAction::ReplayPlayPause:
        a.renderer.toggleReplayPlay();
        break;
    case UiAction::ReplayToggleHeatmap:
        a.renderer.toggleReplayHeatmap();
        break;
    case UiAction::ReplaySpeed:
        a.renderer.cycleReplaySpeed();
        break;
    case UiAction::ReplayScrub: {
        POINT pt{};
        GetCursorPos(&pt);
        ScreenToClient(a.hwnd, &pt);
        const float dur = a.game ? std::max(1.0f, a.game->replayLog.duration) : 60.0f;
        a.renderer.scrubMatchReplayAtX(static_cast<float>(pt.x), dur);
        break;
    }
    default: break;
    }
}

static constexpr float kWatchSpeeds[5] = {0.25f, 0.5f, 1.0f, 2.0f, 4.0f};

void cycleSpectate(int dir) {
    App& a = *gApp;
    if (!a.game) return;
    Player* me = localPlayer();
    std::vector<int> ids;
    if (a.watchAi || !me) {
        // Watch AI mode: cycle across ALL alive AI players on both Team A and Team B!
        for (const Player& p : a.game->players) {
            if (p.alive) ids.push_back(p.id);
        }
    } else {
        for (const Player& p : a.game->players) {
            if (p.alive && p.team == me->team && p.id != me->id) ids.push_back(p.id);
        }
        if (ids.empty()) {
            for (const Player& p : a.game->players) {
                if (p.alive && p.id != me->id) ids.push_back(p.id);
            }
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
    if (const Player* sp = findPlayer(*a.game, a.spectateId)) {
        a.camYaw = sp->yaw;
        a.camPitch = clampf(sp->pitch - 0.14f, -0.75f, 0.45f);
    }
}

static void selectWatchSlot(App& a, int slotIdx) {
    if (!a.game || slotIdx < 0 || slotIdx >= static_cast<int>(a.game->players.size())) return;
    const Player& target = a.game->players[slotIdx];
    if (!target.alive) {
        a.renderer.showToast(target.name + " IS ELIMINATED", 1.2f);
        return;
    }
    a.spectateId = target.id;
    a.watchAutoCam = false;
    a.watchSwitchCooldown = 4.0f;
    if (a.spectateCam == SpectateCamMode::FreeCam) a.spectateCam = SpectateCamMode::FirstPerson;
    a.camYaw = target.yaw;
    a.camPitch = clampf(target.pitch - 0.14f, -0.75f, 0.45f);
    a.renderer.showToast("WATCHING " + target.name + "  ·  [R] AUTO-CAM", 1.5f);
}

static void updateWatchAutoDirector(App& a, float dt) {
    if (!a.watchAi || !a.game || a.mode != ScreenMode::Playing || a.game->phase == Phase::MatchOver) return;
    const GameState& s = *a.game;
    a.watchSwitchCooldown = std::max(0.0f, a.watchSwitchCooldown - dt);

    const Player* cur = findPlayer(s, a.spectateId);
    if (!cur || !cur->alive) {
        if (a.watchDeadHold > 0.0f) {
            a.watchDeadHold = std::max(0.0f, a.watchDeadHold - dt);
            return;
        }
    } else {
        a.watchDeadHold = 1.05f; // hold briefly if this bot dies next tick so the elimination reads clearly
    }

    if (a.spectateCam == SpectateCamMode::FreeCam) return;
    if (!a.watchAutoCam && cur && cur->alive) return;

    auto scoreBot = [&](const Player& p) -> float {
        if (!p.alive) return -1e6f;
        float sc = 10.0f;
        if (p.bot.targetId >= 0 && p.bot.seeTime > 0.04f) sc += 62.0f;
        if (p.shootCooldown > 0.0f || p.recoilShots > 0) sc += 44.0f;
        if (p.bot.targetDist < 22.0f) sc += 26.0f * (1.0f - p.bot.targetDist / 22.0f);
        if (p.bot.threatTimer > 2.5f) sc += 14.0f;
        if (p.hasC4 || (s.bomb.state == BombState::Planted && s.bomb.defuserId == p.id)) sc += 32.0f;
        if (s.mode == GameMode::Versus && s.versus.objective == Objective::Flag) {
            for (const TeamFlag& fl : s.versus.flags)
                if (fl.carrier == p.id) sc += 38.0f;
        }
        if (cur && p.id == cur->id) sc += 20.0f; // hysteresis keeps camera steady during ongoing fights
        return sc;
    };

    int bestId = -1;
    float bestScore = -1e9f;
    float curScore = cur ? scoreBot(*cur) : -1e9f;
    for (const Player& p : s.players) {
        if (!p.alive) continue;
        const float sc = scoreBot(p);
        if (sc > bestScore) {
            bestScore = sc;
            bestId = p.id;
        }
    }
    if (bestId < 0) return;
    const bool needImmediate = !cur || !cur->alive;
    if (needImmediate || (bestId != a.spectateId && a.watchSwitchCooldown <= 0.0f && bestScore >= curScore + 22.0f)) {
        a.spectateId = bestId;
        a.watchSwitchCooldown = 3.8f;
        a.watchDeadHold = 1.05f;
        if (const Player* sp = findPlayer(s, bestId)) {
            a.camYaw = sp->yaw;
            a.camPitch = clampf(sp->pitch - 0.14f, -0.75f, 0.45f);
        }
    }
}

int viewerId() {
    App& a = *gApp;
    if (!a.game) return -1;
    Player* me = localPlayer();
    if (a.watchAi || !me) {
        const Player* spec = findPlayer(*a.game, a.spectateId);
        if (!spec || (!spec->alive && a.watchDeadHold <= 0.0f)) {
            cycleSpectate(1);
            spec = findPlayer(*a.game, a.spectateId);
        }
        return spec ? spec->id : (a.game->players.empty() ? -1 : a.game->players[0].id);
    }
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

static void submitGameChat(App& a) {
    const std::string msg = a.chatInput;
    const bool teamOnly = a.chatTeamOnly;
    a.chatOpen = false;
    a.chatInput.clear();
    if (msg.empty() || !a.game) return;
    if (a.net.role() != NetRole::None) {
        a.net.sendChat(msg, teamOnly, netNow());
        for (const NetChatItem& ci : a.net.takeChat()) {
            pushChatMessage(*a.game, ci.sender, ci.team, ci.teamOnly, ci.text);
        }
    } else {
        const Player* me = localPlayer();
        const std::string who = me ? me->name : a.settings.netName;
        const Team tm = me ? me->team : Team::T;
        pushChatMessage(*a.game, who, tm, teamOnly, msg);
        if (teamOnly && me) {
            for (const Player& mate : a.game->players) {
                if (mate.id != me->id && mate.team == me->team && mate.alive && !mate.human) {
                    pushChatMessage(*a.game, mate.name, mate.team, true, "Copy that, moving on your call.");
                    break;
                }
            }
        }
    }
}

void onKeyPress(int vk) {
    App& a = *gApp;
    if (!a.controllerDemo) a.gamepadActive = false;
    if (settingsOverlayOpen(a) && a.rebindAction >= 0) {
        commitRebind(a, vk);
        return;
    }
    if (a.mode == ScreenMode::Playing && a.chatOpen) {
        if (vk == VK_ESCAPE) {
            a.chatOpen = false;
            a.chatInput.clear();
        } else if (vk == VK_RETURN) {
            submitGameChat(a);
        } else if (vk == VK_TAB) {
            a.chatTeamOnly = !a.chatTeamOnly;
        }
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
            else if (a.scoreboardToggled) a.scoreboardToggled = false;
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
        a.renderer.clearMapMoodOverride();
        a.settings.lightingMood = (a.settings.lightingMood + 1) % 4;
        savePrefs(a.settings);
        return;
    }
    if (vk == kb.key(BindAction::Weather)) {
        a.renderer.clearMapWeatherOverride();
        a.settings.weather = (a.settings.weather + 1) % 4;
        savePrefs(a.settings);
        return;
    }
    if (a.mode != ScreenMode::Playing) return;
    if (vk == kb.key(BindAction::Scoreboard) && a.game) {
        if (a.settings.leaderboardToggle || a.game->phase == Phase::MatchOver) {
            a.scoreboardToggled = !a.scoreboardToggled;
            if (a.scoreboardToggled) a.buyOpen = false;
        }
        return;
    }
    // In-Game Text Chat: [Enter] / [Y] = All Chat, [Shift+Enter] / [I] = Team Chat ([Tab] flips channel while typing).
    if ((vk == VK_RETURN || vk == 'Y' || vk == 'I') && a.game && !a.buyOpen) {
        a.chatOpen = true;
        a.chatTeamOnly = (vk == 'I') || (vk == VK_RETURN && (GetKeyState(VK_SHIFT) & 0x8000) != 0);
        a.chatSkipNextChar = (vk == 'Y' || vk == 'I');
        a.chatInput.clear();
        return;
    }
    // Upgraded Spectator Broadcast controls while eliminated OR in Watch AI Monitor Mode:
    // [Space]/[C] camera mode, [X] Tactical X-Ray, plus Watch AI [R] Auto-Cam, [V] Telemetry, [P] Pause Sim, [-/=] Speed, [1..0] Bot Slot!
    if (a.game && a.game->phase != Phase::MatchOver) {
        const Player* me = localPlayer();
        if (a.watchAi || (me && !me->alive)) {
            if (vk == VK_SPACE || vk == 'C') {
                const int nextMode = (static_cast<int>(a.spectateCam) + 1) % 3;
                a.spectateCam = static_cast<SpectateCamMode>(nextMode);
                if (a.spectateCam == SpectateCamMode::FreeCam) {
                    const Player* sp = findPlayer(*a.game, viewerId());
                    if (sp) {
                        const Vec3 fwd = anglesToDir(sp->yaw, 0.0f);
                        a.freeCamPos = sp->pos - fwd * 3.8f + Vec3{0.0f, 3.2f, 0.0f};
                        a.camYaw = sp->yaw;
                        a.camPitch = -0.30f;
                    } else if (me) {
                        a.freeCamPos = me->pos + Vec3{0.0f, 2.3f, 0.0f};
                    }
                }
                const char* mLbl = a.spectateCam == SpectateCamMode::ThirdPerson ? "CAMERA: 3RD PERSON"
                                 : a.spectateCam == SpectateCamMode::FreeCam     ? "CAMERA: FREE-CAM (WASD + E/Q)"
                                                                                 : "CAMERA: 1ST PERSON POV";
                a.renderer.showToast(mLbl, 1.5f);
                return;
            }
            if (vk == 'X') {
                a.spectateXray = !a.spectateXray;
                a.renderer.showToast(a.spectateXray ? "TACTICAL X-RAY: ON" : "TACTICAL X-RAY: OFF", 1.3f);
                return;
            }
            if (a.watchAi) {
                if (vk == 'R') {
                    a.watchAutoCam = !a.watchAutoCam;
                    if (a.watchAutoCam) a.watchSwitchCooldown = 0.0f;
                    a.renderer.showToast(a.watchAutoCam ? "AUTO-DIRECTOR: ON" : "AUTO-DIRECTOR: OFF (MANUAL)", 1.5f);
                    return;
                }
                if (vk == 'V') {
                    a.watchTelemetry = !a.watchTelemetry;
                    return;
                }
                if (vk == 'P') {
                    a.watchPaused = !a.watchPaused;
                    a.renderer.showToast(a.watchPaused ? "SIM PAUSED  ·  FREE-CAM STILL ACTIVE" : "SIM RESUMED", 1.6f);
                    return;
                }
                if (vk == VK_OEM_MINUS || vk == VK_SUBTRACT || vk == VK_OEM_4) {
                    a.watchSpeedIdx = std::max(0, a.watchSpeedIdx - 1);
                    char sbuf[48];
                    std::snprintf(sbuf, sizeof(sbuf), "SIM SPEED: %.2gx", kWatchSpeeds[a.watchSpeedIdx]);
                    a.renderer.showToast(sbuf, 1.3f);
                    return;
                }
                if (vk == VK_OEM_PLUS || vk == VK_ADD || vk == VK_OEM_6) {
                    a.watchSpeedIdx = std::min(4, a.watchSpeedIdx + 1);
                    char sbuf[48];
                    std::snprintf(sbuf, sizeof(sbuf), "SIM SPEED: %.2gx", kWatchSpeeds[a.watchSpeedIdx]);
                    a.renderer.showToast(sbuf, 1.3f);
                    return;
                }
                if (vk >= '1' && vk <= '9') {
                    selectWatchSlot(a, vk - '1');
                    return;
                }
                if (vk == '0') {
                    selectWatchSlot(a, 9);
                    return;
                }
                // Ignore human-only combat/buy/streak keys while in Watch AI observer mode.
                return;
            }
        }
    }
    if (vk == VK_MENU && a.game && a.game->phase != Phase::MatchOver && !a.buyOpen) {
        if (const Player* me = localPlayer(); me && me->alive) {
            a.radialOpen = true;
            a.radialX = 0.0f;
            a.radialY = 0.0f;
        }
        return;
    }
    if (vk == kb.key(BindAction::Flashlight)) a.renderer.toggleFlashlight();
    else if (vk == kb.key(BindAction::Laser)) a.renderer.toggleLaser();
    else if (vk == kb.key(BindAction::NightVision)) a.renderer.toggleNvg();
    else if (vk == 'U') {
        // Live optic reticle color quick-cycle ([U]) without leaving combat!
        static constexpr uint8_t kOpticCols[5][3] = {
            {255, 42,  36},  // Crimson Red
            {46,  255, 82},  // Tactical Green
            {46,  224, 255}, // Cyber Cyan
            {255, 200, 42},  // Amber Gold
            {246, 250, 255}, // Arctic White
        };
        static const char* kOpticNames[5] = {"CRIMSON RED", "TACTICAL GREEN", "CYBER CYAN", "AMBER GOLD", "ARCTIC WHITE"};
        int best = 0;
        int bestD = 999999;
        for (int i = 0; i < 5; ++i) {
            int d = std::abs(int(a.settings.dotColor[0]) - int(kOpticCols[i][0])) +
                    std::abs(int(a.settings.dotColor[1]) - int(kOpticCols[i][1])) +
                    std::abs(int(a.settings.dotColor[2]) - int(kOpticCols[i][2]));
            if (d < bestD) { bestD = d; best = i; }
        }
        int next = (best + 1) % 5;
        a.settings.dotColor[0] = kOpticCols[next][0];
        a.settings.dotColor[1] = kOpticCols[next][1];
        a.settings.dotColor[2] = kOpticCols[next][2];
        a.renderer.showToast(std::string("OPTIC: ") + kOpticNames[next] + " [U]", 1.6f);
    }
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
    else if (vk == '6') a.pendingStreak = 1;
    else if (vk == '7') a.pendingStreak = 2;
    else if (vk == '8') a.pendingStreak = 3;
    else if (vk == VK_F1) a.pendingOrder = 1;
    else if (vk == VK_F2) a.pendingOrder = 2;
    else if (vk == VK_F3) {
        if ((GetKeyState(VK_CONTROL) & 0x8000) != 0) a.perfOverlay = !a.perfOverlay;
        else a.pendingOrder = 3;
    }
    else if (vk == VK_F4) a.pendingOrder = 4;
    else if (vk == VK_F5) a.pendingOrder = 5;
    else if (vk == VK_F6 && a.game && a.game->practice.enabled) {
        a.game->enemyHoldFire = !a.game->enemyHoldFire;
        a.renderer.showToast(a.game->enemyHoldFire ? "PRACTICE: BOTS HOLD FIRE [F6]" : "PRACTICE: BOTS LIVE FIRE [F6]", 1.8f);
    } else if (vk == VK_F7 && a.game && a.game->practice.enabled) {
        a.game->pauseBots = !a.game->pauseBots;
        a.renderer.showToast(a.game->pauseBots ? "PRACTICE: BOTS FROZEN [F7]" : "PRACTICE: BOTS ACTIVE [F7]", 1.8f);
    } else if (vk == 'O' && a.game && a.game->practice.enabled) {
        a.game->practice.showImpacts = !a.game->practice.showImpacts;
        a.renderer.showToast(a.game->practice.showImpacts ? "BULLET IMPACTS: ON [O]" : "BULLET IMPACTS: OFF [O]", 1.6f);
    } else if (vk == 'P' && a.game && a.game->practice.enabled) {
        if (const Player* me = localPlayer(); me && me->alive && placePracticeBot(*a.game, *me)) {
            a.renderer.showToast("BOT PLACED AT CROSSHAIR [P]", 1.5f);
        }
    } else if (vk == 'N' && a.game && a.game->practice.enabled) {
        if (Player* me = localPlayer(); me && me->alive) {
            if (rethrowLastGrenade(*a.game, *me)) a.renderer.showToast("RETHROWING LAST GRENADE [N]", 1.5f);
            else a.renderer.showToast("THROW A GRENADE FIRST TO RETHROW [N]", 1.6f);
        }
    }
    else if (vk == VK_F10) a.perfOverlay = !a.perfOverlay;
}

PlayerInput buildInput() {
    App& a = *gApp;
    PlayerInput in;
    // Feed visual breathing sway into simulation aim so shots land exactly where the swaying sight points.
    in.yaw = wrapAngle(a.camYaw + a.renderer.breathYaw());
    in.pitch = clampf(a.camPitch + a.renderer.breathPitch(), -1.42f, 1.42f);
    in.hipAimDrop = a.settings.centredGun ? kHipAimDropDeg * kPi / 180.0f : 0.0f; // crosshair just over the centred gun
    Player* me = localPlayer();
    if (a.mode == ScreenMode::Playing && a.active && !a.chatOpen) {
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
        in.tossFlare = a.keys['H'] || a.keyPressed['H'] || a.pendingFlare;
        in.toggleSuppressor = a.keys['K'] || a.keyPressed['K'] || a.pendingSuppressor;
        in.plantClaymore = a.keys['J'] || a.keyPressed['J'];
        in.useStim = a.keys['M'] || a.keyPressed['M'];
        in.callStreak = a.pendingStreak;
        in.squadOrder = a.pendingOrder;
        a.pendingFlare = false;
        a.pendingSuppressor = false;
        a.pendingStreak = 0;
        a.pendingOrder = 0;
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
        if (a.captured && alive && !a.radialOpen) {
            in.fire = held(BindAction::Fire) || edge(BindAction::Fire);
            if (in.fire && a.lmbPressed) {
                in.shotSubtick = clampf(a.lmbSubtick, 0.0f, 1.0f);
                if (a.lmbHasShotAngles) {
                    in.hasShotAngles = true;
                    in.shotYaw = a.lmbShotYaw;
                    in.shotPitch = a.lmbShotPitch;
                    a.lmbHasShotAngles = false;
                }
            }
            in.altFire = held(BindAction::Aim) || edge(BindAction::Aim);
            in.aimHold = a.settings.scopeHold;
        }
#pragma warning(suppress : 4996)
        if (a.viewMode && alive && std::getenv("US_VIEW_ADS")) {
            in.altFire = true;
            in.aimHold = true;
        }
        // Merge native XInput controller inputs smoothly alongside keyboard/mouse.
        const GamepadState& gp = a.gamepad.state();
        if (gp.connected) {
            if (std::fabs(gp.moveY) > 0.01f) in.forward = clampf(in.forward + gp.moveY, -1.0f, 1.0f);
            if (std::fabs(gp.moveX) > 0.01f) in.strafe = clampf(in.strafe + gp.moveX, -1.0f, 1.0f);
            if (gp.held(GP_A)) in.jump = true;
            if (gp.held(GP_B) && gp.bHoldSec < 0.32f) in.crouch = true;
            if (gp.held(GP_B) && gp.bHoldSec >= 0.32f) in.prone = true;
            if (gp.held(GP_LSTICK)) in.sprint = true;
            if (gp.edge(GP_X)) in.reload = true;
            if (gp.held(GP_X) && gp.xHoldSec >= 0.18f) in.use = true;
            if (gp.edge(GP_Y)) in.quickSwitch = true;
            if (gp.edge(GP_RSTICK)) in.ping = true;
            if (gp.edge(GP_LB)) in.plantClaymore = true;
            if (gp.edge(GP_RB)) in.useStim = true;
            if (gp.edge(GP_DPAD_UP)) in.callStreak = 1;
            if (gp.edge(GP_DPAD_RIGHT)) in.callStreak = 2;
            if (gp.edge(GP_DPAD_DOWN)) in.callStreak = 3;
            if (gp.edge(GP_DPAD_LEFT)) {
                a.gpOrderCycle = (a.gpOrderCycle % 5) + 1;
                in.squadOrder = a.gpOrderCycle;
            }
            if (alive && !a.radialOpen) {
                if (gp.rightTrigger > 0.25f) in.fire = true;
                if (gp.leftTrigger > 0.25f) {
                    in.altFire = true;
                    in.aimHold = true;
                }
            }
        }
        if (alive && me) {
            if (a.pendingGrenade != WeaponId::None) {
                in.selectGrenade = a.pendingGrenade;
                a.pendingGrenade = WeaponId::None;
            } else if (a.pendingSlot == 4 && me->activeSlot == WeaponSlot::Grenade && me->grenades.size() > 1) {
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
    s.lightingMood = a.renderer.lightingMood();
    s.weatherMode = a.renderer.weather();
    s.localFlashlightOn = a.renderer.flashlightOn();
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
    // Update live Career Profile & Match XP from simulation combat events (skip Firing Range).
    if (!s.firingRange) {
        if (const Player* me = localPlayer()) {
            for (const SimEvent& ev : s.events) {
                if (ev.kind == SimEventKind::PlayerKill) {
                    if (ev.sourceId == me->id && ev.targetId != me->id) {
                        a.profile.recordKill(ev.weapon, ev.flag, ev.scalar, &a.matchXp);
                    } else if (ev.targetId == me->id) {
                        a.profile.deaths += 1;
                    }
                } else if (ev.kind == SimEventKind::MedalEarned && ev.sourceId == me->id) {
                    const MedalKind mk = static_cast<MedalKind>(std::clamp<int>(ev.mat, 0, kMedalCount - 1));
                    a.profile.awardMedal(mk, &a.matchXp);
                }
            }
            if (s.phase == Phase::MatchOver && !a.matchXp.committed) {
                const bool won = !s.matchDraw && me->team == s.matchWinner;
                a.profile.assists += me->assists;
                a.profile.recordMatchEnd(won, s.matchDraw, me->score, &a.matchXp);
                if (a.allowProfileSave) a.profile.save(profilePath());
            }
        }
    }
    a.gamepad.triggerSimRumble(s.events, s.localId, a.settings.controllerVibration && a.gamepadActive);
    a.renderer.onSimEvents(s, vid);
    a.audio.setWeather(a.renderer.weather());
    float thDelay = 0.0f, thPower = 0.0f;
    if (a.renderer.consumePendingThunder(thDelay, thPower)) a.audio.triggerThunder(thDelay, thPower);
    const Player* listener = findPlayer(s, vid);
    Vec3 scPos{};
    int scSurf = 0;
    bool scShotgun = false;
    while (a.renderer.consumePendingShellClink(scPos, scSurf, scShotgun)) {
        a.audio.triggerShellClink(scPos, scSurf, scShotgun, listener);
    }
    a.audio.update(s, listener, kTickDt);
    s.events.clear();

    Player* me = localPlayer();
    if (a.buyOpen && (!me || !canChooseWeapons(s, *me))) a.buyOpen = false;
}

void commitRadialAction(App& a, int sector) {
    if (sector < 0 || sector >= 8) return;
    switch (sector) {
    case 0: a.pendingGrenade = WeaponId::HeGrenade; break;
    case 1: a.pendingGrenade = WeaponId::SmokeGrenade; break;
    case 2: a.pendingGrenade = WeaponId::Flashbang; break;
    case 3: a.pendingFlare = true; break;
    case 4: a.pendingSuppressor = true; break;
    case 5: onKeyPress('U'); break;
    case 6: a.renderer.toggleFlashlight(); break;
    case 7:
        if (a.renderer.lightingMood() == 3) a.renderer.toggleNvg();
        else a.renderer.toggleLaser();
        break;
    default: break;
    }
}

void onMouseDelta(LONG dx, LONG dy) {
    App& a = *gApp;
    if (a.mode == ScreenMode::Editor) {
        if (a.edLook) a.editor.look(static_cast<float>(dx), static_cast<float>(dy));
        return;
    }
    if (!a.captured) return;
    if ((dx != 0 || dy != 0) && !a.controllerDemo) a.gamepadActive = false;
    if (a.radialOpen) {
        a.radialX += static_cast<float>(dx) * 1.15f;
        a.radialY += static_cast<float>(dy) * 1.15f;
        const float r2 = a.radialX * a.radialX + a.radialY * a.radialY;
        constexpr float kMaxR = 155.0f;
        if (r2 > kMaxR * kMaxR) {
            const float inv = kMaxR / std::sqrt(r2);
            a.radialX *= inv;
            a.radialY *= inv;
        }
        return;
    }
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
    case WM_SYSKEYUP: {
        const int vk = static_cast<int>(wp) & 0xFF;
        a->keys[vk] = false;
        if (a->radialOpen && !a->radialDemo && (vk == VK_MENU || vk == 'Y')) {
            const int sec = radialSectorFromOffset(a->radialX, a->radialY, 28.0f * a->renderer.uiScale());
            a->radialOpen = false;
            commitRadialAction(*a, sec);
        }
        if (msg == WM_SYSKEYUP) return 0;
        break;
    }
    case WM_CHAR:
        if (a->mode == ScreenMode::Playing && a->chatOpen) {
            if (a->chatSkipNextChar) {
                a->chatSkipNextChar = false;
                return 0;
            }
            const wchar_t wc = static_cast<wchar_t>(wp);
            if (wc == L'\b') {
                if (!a->chatInput.empty()) a->chatInput.pop_back();
            } else if (wc >= 32 && wc <= 126 && a->chatInput.size() < 96) {
                a->chatInput.push_back(static_cast<char>(wc));
            }
            return 0;
        }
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
                a->loadoutLastY = static_cast<int>(y);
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
            if (a->watchAi || (me && !me->alive)) {
                if (left && a->game && a->game->killcam.active && !a->game->killcam.isFinalKill) {
                    a->game->killcam.active = false;
                }
                if (left) cycleSpectate(1);
                else cycleSpectate(-1);
                if (a->watchAi && a->watchAutoCam) {
                    a->watchAutoCam = false;
                    a->renderer.showToast("MANUAL BOT CAM  ·  [R] AUTO-CAM", 1.5f);
                }
            } else {
                const int mvk = left ? VK_LBUTTON : VK_RBUTTON;
                if (left) {
                    a->lmb = a->lmbPressed = true;
                    a->lmbSubtick = a->tickSubFrac;
                    a->lmbHasShotAngles = true;
                    a->lmbShotYaw = a->camYaw;
                    a->lmbShotPitch = a->camPitch;
                } else {
                    a->rmb = a->rmbPressed = true;
                }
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
            const float mx = float(GET_X_LPARAM(lp)), my = float(GET_Y_LPARAM(lp));
            UiAction act = a->renderer.hitTest(mx, my, !left);
            if (act.type == UiAction::MenuStageDrag && a->mode == ScreenMode::MainMenu && a->menuSettingsOpen && a->settingsTab == 3) {
                const int hero = a->renderer.pickMenuHero(mx, my);
                if (hero >= 0) {
                    a->menuDragHero = hero;
                    a->menuDragZ = !left;
                    a->menuDragLast = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                    SetCapture(hwnd);
                }
            } else {
                handleUi(act);
            }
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
        if (a->mode == ScreenMode::MainMenu && a->menuDragHero >= 0) {
            a->menuDragHero = -1;
            ReleaseCapture();
            savePrefs(a->settings);
        }
        if (a->mode == ScreenMode::Editor) {
            if (a->editor.dragging()) a->editor.mouseUp(float(GET_X_LPARAM(lp)), float(GET_Y_LPARAM(lp)));
            if (!a->edLook) ReleaseCapture();
        }
        return 0;
    case WM_RBUTTONUP:
        a->rmb = false;
        a->keys[VK_RBUTTON] = false;
        if (a->mode == ScreenMode::MainMenu && a->menuDragHero >= 0 && a->menuDragZ) {
            a->menuDragHero = -1;
            a->menuDragZ = false;
            ReleaseCapture();
            savePrefs(a->settings);
        }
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
        if (a->mode == ScreenMode::MainMenu && a->menuSettingsOpen && a->settingsTab == 3) {
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd, &pt);
            UiAction act = a->renderer.hitTest(float(pt.x), float(pt.y), false);
            if (act.type == UiAction::MenuStageDrag) {
                const int hero = a->renderer.pickMenuHero(float(pt.x), float(pt.y));
                if (hero >= 0) {
                    const float step = (GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 0.10f : -0.10f);
                    float& pz = (hero == 0) ? a->settings.menuRearPosZ : a->settings.menuFrontPosZ;
                    pz = std::clamp(pz + step, -1.50f, 1.50f);
                    savePrefs(a->settings);
                }
                return 0;
            }
        }
        if (a->mode == ScreenMode::Loadout) {
            const float notches = GET_WHEEL_DELTA_WPARAM(wp) / float(WHEEL_DELTA);
            a->loadoutZoom = std::clamp(a->loadoutZoom * std::pow(1.16f, notches), 0.55f, 2.60f);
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
        if (a->mode == ScreenMode::MainMenu && a->menuDragHero >= 0) {
            const float dxPx = float(a->mouse.x - a->menuDragLast.x);
            const float dyPx = float(a->mouse.y - a->menuDragLast.y);
            a->menuDragLast = a->mouse;
            const float invW = 1.0f / std::max(1.0f, float(a->renderer.width()));
            const float invH = 1.0f / std::max(1.0f, float(a->renderer.height()));
            float& px = (a->menuDragHero == 0) ? a->settings.menuRearPosX : a->settings.menuFrontPosX;
            float& py = (a->menuDragHero == 0) ? a->settings.menuRearPosY : a->settings.menuFrontPosY;
            float& pz = (a->menuDragHero == 0) ? a->settings.menuRearPosZ : a->settings.menuFrontPosZ;
            if (a->menuDragZ) {
                pz = std::clamp(pz - dyPx * 2.6f * invH, -1.50f, 1.50f);
            } else {
                px = std::clamp(px + dxPx * 3.15f * invW, -1.80f, 1.40f);
                py = std::clamp(py - dyPx * 1.76f * invH, -0.85f, 0.85f);
            }
        }
        if (a->mode == ScreenMode::Operators && a->opTurning) {
            a->opScreen.yaw += (a->mouse.x - a->opLastX) * 0.012f;
            a->opLastX = a->mouse.x;
        }
        if (a->mode == ScreenMode::Loadout && a->loadoutTurning) {
            a->loadoutYaw += (a->mouse.x - a->loadoutLastX) * 0.012f;
            a->loadoutPitch = std::clamp(a->loadoutPitch + (a->mouse.y - a->loadoutLastY) * 0.008f, -0.58f, 0.48f);
            a->loadoutLastX = a->mouse.x;
            a->loadoutLastY = a->mouse.y;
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
            a->menuDragHero = -1;
            a->menuDragZ = false;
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
    wc.hIcon = static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(101), IMAGE_ICON,
                                             GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
    wc.hIconSm = static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(101), IMAGE_ICON,
                                               GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    if (!wc.hIcon) wc.hIcon = LoadIcon(nullptr, IDI_APPLICATION);
    if (!wc.hIconSm) wc.hIconSm = wc.hIcon;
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
    loadWeaponCalibrations(weaponCalibrationPath());
    app.profile.load(profilePath());
    if (args.find(L"--shot ") != std::wstring::npos || args.find(L"--autopilot") != std::wstring::npos ||
        args.find(L"--podium-demo") != std::wstring::npos || args.find(L"--medals-demo") != std::wstring::npos ||
        args.find(L"--replay-demo") != std::wstring::npos) {
        app.allowProfileSave = false;
    }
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
    if (args.find(L"--pencil-art") != std::wstring::npos) app.settings.comicPencilArt = true;
    if (args.find(L"--no-realism") != std::wstring::npos) app.settings.realismFx = false;
    if (args.find(L"--pip-scopes") != std::wstring::npos) app.settings.pipScopes = true;
    if (size_t wt = args.find(L"--weather="); wt != std::wstring::npos) {
        std::wstring wv = args.substr(wt + 10);
        wv = wv.substr(0, wv.find(L' '));
        if (wv == L"clear" || wv == L"0") { app.settings.weather = 0; app.cliWeatherOverride = true; }
        else if (wv == L"rain" || wv == L"1") { app.settings.weather = 1; app.cliWeatherOverride = true; }
        else if (wv == L"sand" || wv == L"sandstorm" || wv == L"2") { app.settings.weather = 2; app.cliWeatherOverride = true; }
        else if (wv == L"mist" || wv == L"3") { app.settings.weather = 3; app.cliWeatherOverride = true; }
    }
    if (size_t mt = args.find(L"--mood="); mt != std::wstring::npos) {
        std::wstring mv = args.substr(mt + 7);
        mv = mv.substr(0, mv.find(L' '));
        if (mv == L"day" || mv == L"daylight" || mv == L"0") { app.settings.lightingMood = 0; app.cliMoodOverride = true; }
        else if (mv == L"golden" || mv == L"sunset" || mv == L"1") { app.settings.lightingMood = 1; app.cliMoodOverride = true; }
        else if (mv == L"overcast" || mv == L"2") { app.settings.lightingMood = 2; app.cliMoodOverride = true; }
        else if (mv == L"night" || mv == L"nightops" || mv == L"3") { app.settings.lightingMood = 3; app.cliMoodOverride = true; }
    }
    if (args.find(L"--flashlight") != std::wstring::npos) app.renderer.setFlashlight(true);
    if (args.find(L"--lightning") != std::wstring::npos) app.renderer.triggerLightningNow();
    if (args.find(L"--mode=domination") != std::wstring::npos) app.settings.objective = 3;
    else if (args.find(L"--mode=gungame") != std::wstring::npos) app.settings.objective = 4;
#pragma warning(suppress : 4996)
    app.netLoopback = std::getenv("US_NET_LOOPBACK") != nullptr;
    if (args.find(L"--characters") != std::wstring::npos) enterOperators(); // dev aid: open the operator screen
    if (args.find(L"--loadout") != std::wstring::npos || args.find(L"--gunsmith") != std::wstring::npos ||
        args.find(L"--calibrate-demo") != std::wstring::npos) {
        openLoadout(); // dev aid: open the loadout window
        if (args.find(L"--calibrate-demo") != std::wstring::npos) {
            app.loadoutView = WeaponId::SilverStrike;
            app.loadoutTab = 3; // 3D GLB CALIBRATE tab
            app.loadoutAuto = false;
            app.loadoutYaw = 1.15f;
        } else if (args.find(L"--gunsmith") != std::wstring::npos) {
            app.loadoutView = WeaponId::M4A4;
            app.loadoutTab = 0; // GUNSMITH tab
            app.loadoutAuto = false;
            app.loadoutYaw = 1.18f; // dynamic 3/4 showcase angle showing muzzle + foregrip + extended mag + small sight!
            WeaponAttachments& demoWa = app.settings.attachments[static_cast<int>(WeaponId::M4A4)];
            demoWa.muzzle = 3;      // Fluted Cordura Suppressor
            demoWa.underbarrel = 1; // Vertical Grip
            demoWa.magazine = 2;    // Extended Mag
            demoWa.optic = 4;       // Aimpoint Micro T-2 Small Sight w/ Tinted AR Lens
        }
        if (size_t gz = args.find(L"--gunsmith-zoom="); gz != std::wstring::npos) {
            const float zv = std::clamp(static_cast<float>(_wtof(args.c_str() + gz + 16)), 0.55f, 2.60f);
            app.loadoutZoom = app.loadoutZoomVis = zv;
        }
        // Dev: US_LO_GUN=<WeaponId number> puts that gun on the turntable, US_LO_YAW=<degrees> holds it at that turn,
        // US_LO_ATT=<m,u,g,o> previews specific attachments on the shown weapon (not saved).
#pragma warning(suppress : 4996)
        if (const char* g = std::getenv("US_LO_GUN")) app.loadoutView = static_cast<WeaponId>(std::atoi(g));
#pragma warning(suppress : 4996)
        if (const char* y = std::getenv("US_LO_YAW")) {
            app.loadoutAuto = false;
            app.loadoutYaw = static_cast<float>(std::atof(y)) * kPi / 180.0f;
        }
#pragma warning(suppress : 4996)
        if (const char* p = std::getenv("US_LO_PITCH")) {
            app.loadoutPitch = std::clamp(static_cast<float>(std::atof(p)) * kPi / 180.0f, -0.58f, 0.48f);
        }
#pragma warning(suppress : 4996)
        if (const char* at = std::getenv("US_LO_ATT")) {
            int m = 0, u = 0, mg = 0, op = 0;
            if (sscanf_s(at, "%d,%d,%d,%d", &m, &u, &mg, &op) >= 1) {
                WeaponAttachments& wa = app.settings.attachments[static_cast<int>(app.loadoutView)];
                wa.muzzle = static_cast<uint8_t>(std::clamp(m, 0, 3));
                wa.underbarrel = static_cast<uint8_t>(std::clamp(u, 0, kUnderAttachCount - 1));
                wa.magazine = static_cast<uint8_t>(std::clamp(mg, 0, 2));
                wa.optic = static_cast<uint8_t>(std::clamp(op, 0, kOpticAttachCount - 1));
            }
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
        if (args.find(L"--editor-maps") != std::wstring::npos) app.editor.showOpenDialog();
        if (args.find(L"--editor-gizmo-demo") != std::wstring::npos) {
            // Select a drum/crate/prop & neighbor to showcase 3D Red/Green/Blue X/Y/Z axis gizmos + live Scene Search!
            const LevelData& lv = app.editor.level();
            int pickIdx = -1;
            for (int i = 0; i < static_cast<int>(lv.props.size()); ++i) {
                if (lv.props[i].type == PropType::Drum || lv.props[i].type == PropType::PalletStack) { pickIdx = i; break; }
            }
            if (pickIdx < 0 && !lv.props.empty()) pickIdx = 0;
            if (pickIdx >= 0) {
                app.editor.selectObject({EdSelKind::Prop, pickIdx}, false);
                if (pickIdx + 1 < static_cast<int>(lv.props.size())) app.editor.toggleMultiSelect({EdSelKind::Prop, pickIdx + 1});
                app.editor.setCamPreset(EdCamPreset::Focus);
            } else if (!lv.brushes.empty()) {
                app.editor.selectObject({EdSelKind::Brush, 0}, true);
            }
            app.editor.toggleOutliner();
            app.editor.setSearchQuery("signal");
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
    } else if (args.find(L"--firing-range") != std::wstring::npos) {
        startFiringRange();
        if (app.game) {
            // Seed sample telemetry only when taking an explicit --range-demo screenshot preview
            if (args.find(L"--range-demo") != std::wstring::npos) {
                auto& rs = app.game->rangeStats;
                rs.shotsFired = 18;
                rs.shotsHit = 15;
                rs.headshots = 4;
                rs.kills = 3;
                rs.lastDmg = 116.0f;
                rs.lastDistM = 25.0f;
                rs.lastHeadshot = true;
                rs.totalDmg = 524.0f;
                rs.dps = 428.0f;
            }
        }
    } else if (args.find(L"--watch-ai") != std::wstring::npos) {
        app.watchAi = true;
        startMatch();
        if (args.find(L"--watch-cam=3p") != std::wstring::npos) app.spectateCam = SpectateCamMode::ThirdPerson;
        else if (args.find(L"--watch-cam=free") != std::wstring::npos) {
            app.spectateCam = SpectateCamMode::FreeCam;
            const GameMap& gm = getGameMap();
            app.freeCamPos = {gm.width * 0.50f, 16.0f, gm.depth * 0.28f};
            app.camYaw = 0.0f;
            app.camPitch = -0.45f;
        }
    } else if (app.autopilot || app.ragdollDemo || app.fxDemo || app.viewMode || app.motionDemo || app.hitDemo) {
        startMatch();
        if (args.find(L"--flare") != std::wstring::npos && app.game) {
            if (const Player* me = localPlayer()) {
                Vec3 dir = anglesToDir(app.camYaw, 0.0f);
                Vec3 fp = me->pos + dir * 4.5f + Vec3{0.0f, 0.12f, 0.0f};
                fp.y = sampleSupportY(getGameMap(), fp.x, fp.z, 0.08f, me->pos.y + 0.5f) + 0.05f;
                TacticalFlare fl;
                fl.id = app.game->nextEntityId++;
                fl.ownerId = me->id;
                fl.team = Team::T; // vivid crimson road flare
                fl.pos = fp;
                fl.ttl = fl.maxTtl = 20.0f;
                fl.settled = true;
                app.game->flares.push_back(fl);
            }
        }
        if (args.find(L"--suppressor") != std::wstring::npos && app.game) {
            if (Player* me = localPlayer()) {
                me->suppressorOverride = 1;
                app.renderer.showToast("SUPPRESSOR ATTACHED [K]", 4.0f);
            }
        }
        if (args.find(L"--gunsmith-play") != std::wstring::npos && app.game) {
            if (Player* me = localPlayer()) {
                WeaponId rw = me->primary != WeaponId::None ? me->primary : WeaponId::M4A1S;
                WeaponAttachments& wa = me->attachments[static_cast<int>(rw)];
                wa.muzzle = 3;      // Tactical Suppressor
                wa.underbarrel = 3; // Side-Rail PEQ-15 Laser Module
                wa.magazine = 2;    // Extended Mag (+30%)
                wa.optic = 4;       // Mini T-2 (tinted AR lens)
#pragma warning(suppress : 4996)
                if (const char* at = std::getenv("US_LO_ATT")) {
                    int m = 0, u = 0, mg = 0, op = 0;
                    if (sscanf_s(at, "%d,%d,%d,%d", &m, &u, &mg, &op) == 4) {
                        wa.muzzle = static_cast<uint8_t>(std::clamp(m, 0, 3));
                        wa.underbarrel = static_cast<uint8_t>(std::clamp(u, 0, kUnderAttachCount - 1));
                        wa.magazine = static_cast<uint8_t>(std::clamp(mg, 0, 2));
                        wa.optic = static_cast<uint8_t>(std::clamp(op, 0, kOpticAttachCount - 1));
                    }
                }
                me->suppressorOverride = -1;
                const int cap = me->effectiveMagSize(rw);
                me->primaryMag = cap;
                me->stashMag[static_cast<int>(rw)] = cap;
                app.renderer.showToast("GUNSMITH KIT: SUPP + PEQ-15 + EXT MAG", 4.0f);
            }
        }
        if (args.find(L"--flare-anim-demo") != std::wstring::npos && app.game) {
            app.renderer.showToast("ROAD FLARE STRIKE & TOSS [H]", 4.0f);
        }
        if (args.find(L"--scorestreaks-demo") != std::wstring::npos && app.game) {
            if (Player* me = localPlayer()) {
                me->killStreak = 7;
                me->uavReady = true;
                me->supplyReady = true;
                me->artilleryReady = true;
                const int ti = me->team == Team::T ? 0 : 1;
                app.game->uavTimer[ti] = 16.0f;
                const Vec3 fwd = anglesToDir(app.camYaw, 0.0f);
                const Vec3 right{fwd.z, 0.0f, -fwd.x};
                const GameMap& map = getGameMap();
                GameState::SupplyCrate cr;
                cr.id = app.game->nextEntityId++;
                cr.ownerId = me->id;
                cr.team = me->team;
                Vec3 cp = me->pos + fwd * 8.5f - right * 2.6f;
                cp.x = clampf(cp.x, 2.5f, map.width - 2.5f);
                cp.z = clampf(cp.z, 2.5f, map.depth - 2.5f);
                cr.landY = sampleSupportY(map, cp.x, cp.z, 0.45f, me->pos.y + 3.0f);
                cr.pos = {cp.x, cr.landY, cp.z};
                cr.landed = true;
                cr.ttl = cr.maxTtl = 40.0f;
                app.game->supplyCrates.push_back(cr);

                GameState::ArtilleryStrike as;
                as.id = app.game->nextEntityId++;
                as.ownerId = me->id;
                as.team = me->team;
                Vec3 ap = me->pos + fwd * 16.0f + right * 3.2f;
                ap.x = clampf(ap.x, 2.5f, map.width - 2.5f);
                ap.z = clampf(ap.z, 2.5f, map.depth - 2.5f);
                ap.y = sampleSupportY(map, ap.x, ap.z, 0.35f, me->pos.y + 3.0f);
                as.target = ap;
                as.elapsed = 0.3f;
                as.shellsFired = 0;
                as.totalShells = 5;
                as.nextShellAt = 4.5f; // hold target laser beacon cleanly for preview
                app.game->artilleryStrikes.push_back(as);
                app.renderer.showToast("RECON UAV ONLINE — 16s", 4.0f);
            }
        }
        if (args.find(L"--slowmo") != std::wstring::npos && app.game) {
            app.game->slowMoTimer = app.game->slowMoMax = 4.0f;
            app.game->slowMoHeadline = "FINAL KILL";
            app.renderer.triggerHitPreview(true, true, 2);
        }
        if (args.find(L"--killcam-demo") != std::wstring::npos && app.game && app.game->players.size() >= 2) {
            // Synthesize a live 3.0 s recorded Killer POV Final Killcam clip for instant visual verification!
            GameState& st = *app.game;
            const Player& killer = st.players[0];
            const Player& victim = st.players[1];
            st.replayRing.clear();
            for (int f = 0; f < 48; ++f) {
                ReplayFrame rf;
                rf.simTime = f * (1.0f / 32.0f);
                const float u = f / 47.0f;
                for (const Player& pl : st.players) {
                    ReplayPlayer rp{pl.id, pl.team, pl.pos, pl.yaw, pl.pitch, pl.bodyYaw, pl.duck, pl.prone, pl.lean,
                                    pl.speed, pl.alive, pl.dog, pl.activeWeapon(), 0, pl.suppressorOverride};
                    if (pl.id == killer.id) {
                        rp.yaw = wrapAngle(app.camYaw + (u - 0.5f) * 0.14f);
                        rp.pitch = -0.02f;
                        rp.weapon = WeaponId::M4A4;
                    }
                    rf.players.push_back(rp);
                }
                if (f == 42) {
                    Vec3 eye = killer.pos + Vec3{0.0f, MatchConfig::kStandEye, 0.0f};
                    Vec3 dir = anglesToDir(app.camYaw, -0.02f);
                    rf.shots.push_back({killer.id, eye + dir * 0.6f, eye + dir * 24.0f, false});
                }
                st.replayRing.push_back(std::move(rf));
            }
            startKillcamReplay(st, killer.id, victim.id, WeaponId::M4A4, true, 24.0f, true);
            st.killcam.cursor = st.killcam.hitTime; // position right inside the 0.3x slow-mo kill window!
            st.killcam.speedScale = 0.30f;
        }
        if (args.find(L"--radial-demo") != std::wstring::npos && app.game) {
            app.radialDemo = true;
            app.radialOpen = true;
            app.radialX = 96.0f;
            app.radialY = -58.0f; // highlights Top-Right (SMOKE) wedge cleanly
            // Also inject a live enemy gunshot & team ping on the compass for visual verification!
            if (Player* me = localPlayer()) {
                Vec3 fwd = anglesToDir(app.camYaw, 0.0f);
                Vec3 right{fwd.z, 0.0f, -fwd.x};
                TacticalPing pg;
                pg.team = me->team;
                pg.kind = PingKind::Enemy;
                pg.pos = me->pos + fwd * 18.0f - right * 7.0f;
                pg.ttl = pg.maxTtl = 8.0f;
                pg.callout = "MID";
                app.game->pings.push_back(pg);
                for (const Player& pl : app.game->players) {
                    if (pl.team != me->team) {
                        SimEvent shot{SimEventKind::Shot};
                        shot.sourceId = pl.id;
                        shot.pos = me->pos + fwd * 22.0f + right * 9.0f;
                        shot.weapon = WeaponId::Ak47;
                        shot.flag = false;
                        app.game->events.push_back(shot);
                        app.renderer.onSimEvents(*app.game, me->id);
                        app.game->events.clear();
                        break;
                    }
                }
            }
        }
        if (args.find(L"--medals-demo") != std::wstring::npos && app.game) {
            app.renderer.triggerMedalPreview(MedalKind::TripleKill);
            app.renderer.triggerMedalPreview(MedalKind::Headhunter);
        }
        if (args.find(L"--squad-demo") != std::wstring::npos && app.game) {
            if (Player* me = localPlayer()) {
                const Vec3 fwd = anglesToDir(app.camYaw, 0.0f);
                const GameMap& map = getGameMap();
                Vec3 mark = me->pos + fwd * 14.0f;
                mark.x = clampf(mark.x, 2.5f, map.width - 2.5f);
                mark.z = clampf(mark.z, 2.5f, map.depth - 2.5f);
                mark.y = sampleSupportY(map, mark.x, mark.z, 0.35f, me->pos.y + 3.0f);
                const int ti = me->team == Team::T ? 0 : 1;
                app.game->squadOrders[ti] = {SquadOrderKind::BreachClear, me->id, me->team, mark, 22.0f, 24.0f, "Plaza"};
                app.game->radioFeed = {
                    {me->name, "Stack up — Breach & Clear!", me->team, 0.2f, 5.0f},
                    {"Viper", "Prep flash — breaching Plaza!", me->team, 0.1f, 5.0f},
                    {"Kestrel", "Contact at Mid! (26m)", me->team, 0.0f, 5.0f},
                };
            }
        }
        if (args.find(L"--gear-demo") != std::wstring::npos && app.game) {
            if (Player* me = localPlayer()) {
                const Vec3 fwd = anglesToDir(app.camYaw, 0.0f);
                const GameMap& map = getGameMap();
                Vec3 cp = me->pos + fwd * 3.4f;
                cp.x = clampf(cp.x, 2.0f, map.width - 2.0f);
                cp.z = clampf(cp.z, 2.0f, map.depth - 2.0f);
                cp.y = sampleSupportY(map, cp.x, cp.z, 0.18f, me->pos.y + 1.0f);
                GameState::ClaymoreMine cm;
                cm.id = app.game->nextEntityId++;
                cm.ownerId = me->id;
                cm.team = me->team;
                cm.pos = cp;
                cm.yaw = app.camYaw;
                cm.armTimer = 0.0f;
                cm.armed = true;
                app.game->claymores.push_back(cm);
                me->adrenalineTimer = 3.5f;
                // Ignite the nearest visible parked vehicle into dramatic flames & dark smoke!
                for (size_t i = 0; i < map.props.size(); ++i) {
                    const MapProp& pr = map.props[i];
                    if (pr.type != PropType::Model) continue;
                    const PropModelDef* pm = propModelOf(pr);
                    if (!pm || pm->category != "Vehicles") continue;
                    const Vec3 toV = Vec3{pr.x, pr.y, pr.z} - me->pos;
                    const float d = std::hypot(toV.x, toV.z);
                    if (d < 45.0f && (toV.x * fwd.x + toV.z * fwd.z) > 0.0f) {
                        app.game->vehicles.push_back({static_cast<int>(i), -1, {pr.x, pr.y, pr.z}, 35.0f, 220.0f, 12.0f, false, me->id});
                    }
                }
                app.renderer.showToast("CLAYMORE ARMED [J]  ·  MED-STIM ACTIVE [M]", 4.0f);
            }
        }
        if ((args.find(L"--podium-demo") != std::wstring::npos || args.find(L"--replay-demo") != std::wstring::npos) && app.game) {
            GameState& st = *app.game;
            Player* me = localPlayer();
            st.matchWinner = me ? me->team : Team::T;
            st.matchDraw = false;
            st.scoreT = st.matchWinner == Team::T ? 3 : 1;
            st.scoreCT = st.matchWinner == Team::CT ? 3 : 1;
            int rankIdx = 0;
            for (Player& pl : st.players) {
                if (pl.team == st.matchWinner) {
                    pl.kills = 14 - rankIdx * 3;
                    pl.assists = 3 + rankIdx;
                    pl.deaths = rankIdx * 2;
                    pl.score = 3200 - rankIdx * 650;
                    if (pl.primary == WeaponId::None) pl.primary = (rankIdx == 0 ? WeaponId::M4A4 : (rankIdx == 1 ? WeaponId::Ak47 : WeaponId::Awp));
                    ++rankIdx;
                }
            }
            // In-memory demo career progression & medals (allowProfileSave is false so profile.txt stays clean).
            app.profile.totalXp = xpThresholdForRank(12) + 920; // Rank 13 · Captain!
            app.profile.kills = 342;
            app.profile.deaths = 168;
            app.profile.wins = 24;
            app.profile.longestKillM = 58.4f;
            app.matchXp.reset(11);
            app.matchXp.newRank = 12;
            app.matchXp.matchXp = 1485;
            app.matchXp.medalCounts[static_cast<int>(MedalKind::FirstBlood)] = 1;
            app.matchXp.medalCounts[static_cast<int>(MedalKind::Headhunter)] = 4;
            app.matchXp.medalCounts[static_cast<int>(MedalKind::TripleKill)] = 1;
            app.matchXp.committed = true;
            st.killcam.active = false;
            st.phase = Phase::MatchOver;
            if (args.find(L"--replay-demo") != std::wstring::npos) {
                const GameMap& gm = getGameMap();
                st.replayLog.clear();
                st.replayLog.duration = 45.0f;
                for (int fi = 0; fi <= 90; ++fi) {
                    const float t = fi * 0.5f;
                    const float u = t / 45.0f;
                    GameState::MatchReplayLog::Frame fr;
                    fr.time = t;
                    for (int pi = 0; pi < 8; ++pi) {
                        const bool isT = pi < 4;
                        const float lane = 0.22f + 0.18f * (pi % 4);
                        const float x = gm.width * (lane + 0.08f * std::sin(u * 6.0f + pi));
                        const float z = gm.depth * (isT ? lerpf(0.18f, 0.72f, u) : lerpf(0.84f, 0.36f, u));
                        fr.players.push_back({pi + 1, isT ? Team::T : Team::CT, true, x, z, isT ? 0.15f : 3.0f});
                    }
                    st.replayLog.frames.push_back(std::move(fr));
                }
                st.replayLog.kills.push_back({14.0f, {gm.width * 0.42f, 0, gm.depth * 0.44f}, {gm.width * 0.54f, 0, gm.depth * 0.56f}, Team::T, WeaponId::M4A1S, true});
                st.replayLog.kills.push_back({18.5f, {gm.width * 0.58f, 0, gm.depth * 0.54f}, {gm.width * 0.46f, 0, gm.depth * 0.48f}, Team::CT, WeaponId::Ak47, false});
                st.replayLog.kills.push_back({22.0f, {gm.width * 0.48f, 0, gm.depth * 0.50f}, {gm.width * 0.56f, 0, gm.depth * 0.62f}, Team::T, WeaponId::SilverStrike, true});
                st.replayLog.kills.push_back({24.5f, {gm.width * 0.36f, 0, gm.depth * 0.52f}, {gm.width * 0.49f, 0, gm.depth * 0.60f}, Team::T, WeaponId::Awp, true});
                st.replayLog.nades.push_back({16.0f, {gm.width * 0.50f, 0, gm.depth * 0.52f}, WeaponId::SmokeGrenade});
                st.replayLog.nades.push_back({21.0f, {gm.width * 0.55f, 0, gm.depth * 0.58f}, WeaponId::HeGrenade});
                app.renderer.setMatchReplayOpen(true);
                app.renderer.scrubMatchReplayAtX(0.0f, 45.0f);
            }
        }
        if (args.find(L"--spectate-demo") != std::wstring::npos && app.game) {
            if (Player* me = localPlayer()) {
                me->alive = false;
                me->health = 0.0f;
                me->respawnTimer = 6.0f;
                me->deathReport.valid = false;
                me->deathReport.killcamT = 0.0f;
                app.spectateCam = SpectateCamMode::ThirdPerson;
                app.spectateXray = true;
                cycleSpectate(1);
                if (const Player* sp = findPlayer(*app.game, app.spectateId)) {
                    app.camYaw = sp->yaw;
                    app.camPitch = -0.14f;
                    // Position a second ally ahead so Tactical X-Ray brackets clearly show in frame!
                    for (Player& mate : app.game->players) {
                        if (mate.id != me->id && mate.id != sp->id && mate.team == sp->team && mate.alive) {
                            const Vec3 fwd = anglesToDir(sp->yaw, 0.0f);
                            const Vec3 rgt{std::cos(sp->yaw), 0.0f, -std::sin(sp->yaw)};
                            mate.pos = mate.prevPos = sp->pos + fwd * 8.5f + rgt * 2.4f;
                            mate.health = 74.0f;
                            break;
                        }
                    }
                }
                pushChatMessage(*app.game, "Viper", Team::T, false, "GGs everyone, watch mid lane!");
                pushChatMessage(*app.game, "Ghost", Team::T, true, "Flanking left alley with smoke ready.");
                app.chatOpen = true;
                app.chatTeamOnly = true;
                app.chatInput = "Hold Site B, rotating now";
            }
        }
    }
    if (args.find(L"--lan-demo") != std::wstring::npos) {
        netOpenPage(app);
        app.lanDemo = true;
        app.netUi.lanServers = {
            {"VanguardHost", "192.168.1.24:27960", "K7M4P2", "vp_downtown", static_cast<int>(Objective::Domination), 4, 10, false},
            {"GhostSquad",   "192.168.1.48:27960", "R9W3X8", "vp_dust2",    static_cast<int>(Objective::GunGame),    6, 12, true},
            {"EchoZero",     "192.168.1.62:27960", "T4N6Q5", "vp_kasbah",   static_cast<int>(Objective::Bomb),       2, 10, false},
        };
    }
    if (args.find(L"--controller-demo") != std::wstring::npos) {
        app.controllerDemo = true;
        app.gamepadActive = true;
    }
    if (args.find(L"--controller-settings-demo") != std::wstring::npos) {
        app.controllerDemo = true;
        app.gamepadActive = true;
        app.mode = ScreenMode::MainMenu;
        app.menuSettingsOpen = true;
        app.settingsTab = 2;
    }
    if (args.find(L"--immersion-demo") != std::wstring::npos && app.game) {
        if (localPlayer()) {
            app.renderer.setBarrelHeat(0.95f);
            app.renderer.showToast("HOT BARREL SMOKE WISPS", 4.0f);
        }
    }
    if (args.find(L"--fire-demo") != std::wstring::npos && app.game) {
        app.autopilot = false;
        app.game->pauseBots = true;
        // Initialize world props (vehicles, drums, doors) immediately so we can ignite a parked vehicle cleanly.
        tickMatch(*app.game, 0.001f, {});
        if (Player* me = localPlayer()) {
            const GameMap& gm = getGameMap();
            static const std::vector<PlayerHitbox> kNoHb;
            Vec3 focus = me->pos + anglesToDir(app.camYaw, 0.0f) * 8.0f;
            if (!app.game->vehicles.empty()) {
                // Pick the closest vehicle to spawn so the scene sits right on the main downtown avenue.
                size_t bestIdx = 0;
                float bestD = 1e9f;
                for (size_t vi = 0; vi < app.game->vehicles.size(); ++vi) {
                    const float d = length(app.game->vehicles[vi].pos - me->pos);
                    if (d < bestD) { bestD = d; bestIdx = vi; }
                }
                auto& v = app.game->vehicles[bestIdx];
                v.health = 12.0f;
                v.burnTimer = 45.0f;
                focus = v.pos + Vec3{0.0f, 1.15f, 0.0f};
                // Pick an unobstructed vantage point ~8.5m away looking squarely at the burning vehicle + adjacent Molotov fire!
                Vec3 camBase = v.pos + Vec3{7.2f, 0.0f, 5.2f};
                for (int ang = 0; ang < 16; ++ang) {
                    const float a = ang * (kTwoPi / 16.0f);
                    Vec3 cand{v.pos.x + std::cos(a) * 8.8f, 0.0f, v.pos.z + std::sin(a) * 8.8f};
                    cand.y = sampleSupportY(gm, cand.x, cand.z, 0.45f, v.pos.y + 1.0f);
                    const Vec3 eyeC = cand + Vec3{0.0f, MatchConfig::kStandEye, 0.0f};
                    const Vec3 toCar = focus - eyeC;
                    const float dist = length(toCar);
                    if (dist > 4.0f && !raycastWorld(gm, eyeC, toCar / dist, dist - 2.6f, kNoHb, -1).hit) {
                        camBase = cand;
                        break;
                    }
                }
                me->pos = me->prevPos = camBase;
                const Vec3 eyeC = camBase + Vec3{0.0f, MatchConfig::kStandEye, 0.0f};
                const Vec3 rightV = normalize(cross(Vec3{0.0f, 1.0f, 0.0f}, normalize(focus - eyeC)));
                Vec3 firePos = v.pos + rightV * 3.8f;
                firePos.y = sampleTerrainY(gm, firePos.x, firePos.z);
                app.game->fires.push_back({firePos, 2.3f, 45.0f, -1, Team::T, 0.0f});
                const Vec3 mid = (focus + firePos + Vec3{0.0f, 0.65f, 0.0f}) * 0.5f;
                const Vec3 look = normalize(mid - eyeC);
                app.camYaw = me->yaw = std::atan2(look.x, look.z);
                app.camPitch = me->pitch = std::asin(clampf(look.y, -0.7f, 0.7f));
            } else {
                const Vec3 fwd = anglesToDir(app.camYaw, 0.0f);
                Vec3 firePos = me->pos + fwd * 6.5f;
                firePos.y = sampleTerrainY(gm, firePos.x, firePos.z);
                app.game->fires.push_back({firePos, 2.6f, 45.0f, -1, Team::T, 0.0f});
            }
        }
    }
    if (args.find(L"--legs-demo") != std::wstring::npos && app.game) {
        app.autopilot = false;
        app.camPitch = -1.08f; // look down at first-person rigged tactical legs & boots!
        app.game->pauseBots = true;
    }
    if (args.find(L"--glass-demo") != std::wstring::npos && app.game) {
        app.autopilot = false;
        app.game->autopilotHuman = false;
        app.game->pauseBots = true;
        app.game->phase = Phase::Live;
        app.game->phaseTime = 120.0f;
        if (Player* me = localPlayer()) {
            // Position right in front of the Downtown Cafe brick storefront (windows at z=97, x=95.4..96.6 & 101.4..102.6).
            me->pos = me->prevPos = {97.4f, 0.0f, 92.6f};
            me->primary = WeaponId::M4A4;
            me->activeSlot = WeaponSlot::Primary;
            me->primaryMag = 30;
            me->shootCooldown = 0.0f;
            me->fireLatch = false;
            const Vec3 winTarget{96.0f, 1.55f, 97.15f};
            const Vec3 look = normalize(winTarget - playerEyePos(*me));
            app.camYaw = me->yaw = std::atan2(look.x, look.z);
            app.camPitch = me->pitch = std::asin(clampf(look.y, -0.7f, 0.7f));
            // Fire 1 live round straight through the left Cafe window so shards explode outward into the room!
            PlayerInput shot{};
            shot.yaw = me->yaw;
            shot.pitch = me->pitch;
            shot.fire = true;
            tickMatch(*app.game, 1.0f / 64.0f, shot);
            app.renderer.onSimEvents(*app.game, me->id);
            app.game->events.clear();
        }
    }
    if (args.find(L"--perf-demo") != std::wstring::npos) {
        app.perfOverlay = true;
        app.perfDemoNet = true;
    }
    // Dev: --net-host [--net-auto=<players>] hosts straight away; --net-join <address> joins it (US_NET_CODE: the room code).
    if (args.find(L"--net-host") != std::wstring::npos || args.find(L"--net-join ") != std::wstring::npos) {
        netOpenPage(app);
        if (size_t at = args.find(L"--net-auto="); at != std::wstring::npos) app.netAutoStart = _wtoi(args.c_str() + at + 11);
        if (args.find(L"--net-host") != std::wstring::npos) {
            netHostGame(app);
        } else {
            const size_t at = args.find(L"--net-join ") + 11;
            const std::wstring who = args.substr(at, args.find(L' ', at) == std::wstring::npos ? std::wstring::npos : args.find(L' ', at) - at);
            app.netUi.address.clear();
            for (wchar_t ch : who) if (ch >= 32 && ch <= 126) app.netUi.address.push_back(static_cast<char>(ch));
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
        app.gamepad.poll(dt, app.active, app.settings.controllerVibration);
        {
            const GamepadState& gp = app.gamepad.state();
            if (gp.anyActivity) app.gamepadActive = true;
            if (gp.connected && app.active) {
                if (gp.edge(GP_START)) {
                    if (app.mode == ScreenMode::Playing) {
                        app.mode = ScreenMode::Paused;
                        app.buyOpen = false;
                        app.chatOpen = false;
                    } else if (app.mode == ScreenMode::Paused) {
                        app.mode = ScreenMode::Playing;
                    }
                }
                if (app.mode == ScreenMode::Playing && app.game) {
                    if (gp.edge(GP_BACK)) app.scoreboardToggled = !app.scoreboardToggled;
                    const Player* me = localPlayer();
                    if (me && !me->alive && app.game->phase != Phase::MatchOver) {
                        if (gp.edge(GP_RB)) cycleSpectate(1);
                        if (gp.edge(GP_LB)) cycleSpectate(-1);
                        if (gp.edge(GP_A)) {
                            const int nm = (static_cast<int>(app.spectateCam) + 1) % 3;
                            app.spectateCam = static_cast<SpectateCamMode>(nm);
                            if (app.spectateCam == SpectateCamMode::FreeCam) {
                                const Player* sp = findPlayer(*app.game, viewerId());
                                app.freeCamPos = (sp ? sp->pos : me->pos) + Vec3{0.0f, 2.3f, 0.0f};
                            }
                        }
                        if (gp.edge(GP_X)) app.spectateXray = !app.spectateXray;
                    }
                    // Right-stick camera look with controller-only ADS slowdown & rotational aim assist!
                    const bool ads = gp.leftTrigger > 0.25f || (me && me->scopeLevel > 0);
                    const bool engaged = (std::fabs(gp.moveX) > 0.08f || std::fabs(gp.moveY) > 0.08f ||
                                          std::fabs(gp.lookX) > 0.06f || std::fabs(gp.lookY) > 0.06f);
                    AimAssistResult aa{};
                    if (me && me->alive && app.settings.controllerAimAssist && app.gamepadActive) {
                        aa = computeGamepadAimAssist(*app.game, *me, app.camYaw, app.camPitch, dt, ads, engaged);
                    }
                    const float zoomScale = std::tan(app.renderer.presentationFov() * 0.5f) / std::tan(Renderer::viewFov(nullptr) * 0.5f);
                    const float yawRate = 3.15f * app.settings.controllerSens * zoomScale * aa.lookSlowdown;
                    const float pitchRate = 2.15f * app.settings.controllerSens * zoomScale * aa.lookSlowdown;
                    app.camYaw = wrapAngle(app.camYaw + gp.lookX * yawRate * dt + aa.pullYaw);
                    app.camPitch = clampf(app.camPitch + gp.lookY * pitchRate * dt + aa.pullPitch, -1.42f, 1.42f);
                }
            }
        }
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
            bool typing = app.editor.renaming() || app.editor.searching() || app.editor.openDialog || app.editor.newDialog ||
                          (GetKeyState(VK_CONTROL) & 0x8000);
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
        if (app.game && app.mode == ScreenMode::Playing && app.active && !app.chatOpen) {
            float turn = 2.4f * dt * app.renderer.presentationFov() / Renderer::viewFov(nullptr);
            if (app.keys[VK_LEFT]) app.camYaw = wrapAngle(app.camYaw - turn);
            if (app.keys[VK_RIGHT]) app.camYaw = wrapAngle(app.camYaw + turn);
            if (app.keys[VK_UP]) app.camPitch = clampf(app.camPitch + turn * 0.6f, -1.42f, 1.42f);
            if (app.keys[VK_DOWN]) app.camPitch = clampf(app.camPitch - turn * 0.6f, -1.42f, 1.42f);
            // Spectator Free-Cam WASD + E/Q + Shift smooth flight (both when eliminated and in Watch AI mode)!
            if (const Player* me = localPlayer(); (app.watchAi || (me && !me->alive)) && app.spectateCam == SpectateCamMode::FreeCam) {
                const float spd = app.keys[VK_SHIFT] ? 18.0f : 8.5f;
                const Vec3 fwd = anglesToDir(app.camYaw, app.camPitch);
                const Vec3 right{std::cos(app.camYaw), 0.0f, -std::sin(app.camYaw)};
                Vec3 mv{};
                if (app.keys['W']) mv += fwd;
                if (app.keys['S']) mv -= fwd;
                if (app.keys['D']) mv += right;
                if (app.keys['A']) mv -= right;
                if (app.keys['E']) mv.y += 1.0f;
                if (app.keys['Q']) mv.y -= 1.0f;
                if (lengthSq(mv) > 1e-4f) app.freeCamPos += normalize(mv) * (spd * dt);
                const GameMap& gm = getGameMap();
                app.freeCamPos.x = clampf(app.freeCamPos.x, 1.0f, gm.width - 1.0f);
                app.freeCamPos.y = clampf(app.freeCamPos.y, 0.5f, 38.0f);
                app.freeCamPos.z = clampf(app.freeCamPos.z, 1.0f, gm.depth - 1.0f);
            }
        }
        if (app.watchAi) updateWatchAutoDirector(app, dt);
        // (a network match keeps running behind the pause menu and the Weapons page: nobody else has stopped)
        const float watchMul = app.watchAi ? (app.watchPaused ? 0.0f : kWatchSpeeds[std::clamp(app.watchSpeedIdx, 0, 4)]) : 1.0f;
        const float tScale = (app.game && app.mode == ScreenMode::Playing) ? (simTimeScale(*app.game) * watchMul) : 1.0f;
        if (app.game && app.mode == ScreenMode::Playing && !app.watchPaused) advanceKillcamReplay(*app.game, dt);
        if (app.game && (app.mode == ScreenMode::Playing ||
                         (app.net.status() == NetStatus::Match && (app.mode == ScreenMode::Paused || app.mode == ScreenMode::Loadout)))) {
            acc += dt * tScale;
            const int maxSteps = watchMul > 1.5f ? 24 : 8;
            int steps = 0;
            LARGE_INTEGER s0, s1;
            QueryPerformanceCounter(&s0);
            while (acc >= kTickDt && steps < maxSteps && app.game) {
                simTick();
                acc -= kTickDt;
                ++steps;
            }
            QueryPerformanceCounter(&s1);
            const double simStepMs = double(s1.QuadPart - s0.QuadPart) * 1000.0 / double(freq.QuadPart);
            gPerfSimMs += simStepMs;
            app.lastSimMs = app.lastSimMs * 0.85f + static_cast<float>(simStepMs) * 0.15f;
            if (steps == maxSteps) acc = 0.0f;
            app.tickSubFrac = clampf(acc / kTickDt, 0.0f, 1.0f);
        } else {
            acc = 0.0f;
            app.tickSubFrac = 0.0f;
        }

        if (IsIconic(app.hwnd)) {
            Sleep(10);
            continue;
        }

        FrameParams fp;
        fp.state = app.game.get();
        fp.mode = app.mode;
        fp.buyOpen = app.buyOpen;
        fp.grenadeHoldL = app.lmb;
        fp.grenadeHoldR = app.rmb;
        {
#pragma warning(suppress : 4996)
            static const bool devLeaderboard = std::getenv("US_LEADERBOARD") != nullptr;
            const int sbKey = app.settings.binds.key(BindAction::Scoreboard);
            fp.scoreboardOpen = app.mode == ScreenMode::Playing &&
                                ((app.settings.leaderboardToggle ? app.scoreboardToggled : app.keys[sbKey]) || devLeaderboard);
        }
        fp.viewerId = app.game ? viewerId() : -1;
        fp.camYaw = app.camYaw;
        fp.camPitch = app.camPitch;
        fp.interp = clampf(acc / kTickDt, 0.0f, 1.0f);
        fp.settings = &app.settings;
        fp.muted = app.muted;
        fp.fps = fps;
        fp.dt = (app.mode == ScreenMode::Paused || app.watchPaused) ? 0.0f : dt * tScale;
        fp.time = wallTime;
        fp.mouse = app.mouse;
        fp.editor = app.mode == ScreenMode::Editor ? &app.editor : nullptr;
        fp.creator = app.mode == ScreenMode::Characters ? &app.creator : nullptr;
        fp.operators = app.mode == ScreenMode::Operators ? &app.opScreen : nullptr;
        fp.modLoadout[0] = &app.opChoice.modular[0];
        fp.modLoadout[1] = &app.opChoice.modular[1];
        if (app.mode == ScreenMode::Loadout) {
            if (app.loadoutAuto) app.loadoutYaw = kPi * 0.5f + 0.45f * std::sin(wallTime * 0.55f);
            const float zBlend = 1.0f - std::exp(-dt * 14.0f);
            app.loadoutZoomVis = lerpf(app.loadoutZoomVis, app.loadoutZoom, clampf(zBlend, 0.0f, 1.0f));
            fp.loadoutView = static_cast<int>(app.loadoutView);
            fp.loadoutYaw = app.loadoutYaw;
            fp.loadoutPitch = app.loadoutPitch;
            fp.loadoutZoom = app.loadoutZoomVis;
            fp.loadoutInGame = app.loadoutReturn == ScreenMode::Playing && app.game != nullptr;
            const Player* me = app.game ? localPlayer() : nullptr;
            fp.loadoutTeam = me ? me->team : app.settings.chosenTeam;
            fp.loadoutTab = app.loadoutTab;
            fp.wrapEdit = app.wrapEditing ? &app.wrapEdit : nullptr;
            fp.wrapEditIndex = app.wrapEditIndex;
            fp.wrapStatus = app.wrapStatus;
            fp.calStatus = app.calStatus;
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
        if (app.radialOpen && !app.radialDemo &&
            (app.mode != ScreenMode::Playing || !app.active || app.buyOpen || (app.game && app.game->phase == Phase::MatchOver))) {
            app.radialOpen = false;
        }
        fp.radialOpen = app.radialOpen;
        fp.radialX = app.radialX;
        fp.radialY = app.radialY;
        fp.radialSector = app.radialOpen ? radialSectorFromOffset(app.radialX, app.radialY, 28.0f * app.renderer.uiScale()) : -1;
        fp.profile = &app.profile;
        fp.matchXp = &app.matchXp;
        fp.chatOpen = app.chatOpen;
        fp.chatTeamOnly = app.chatTeamOnly;
        fp.chatInput = app.chatInput;
        fp.spectateCam = app.spectateCam;
        fp.spectateXray = app.spectateXray;
        fp.freeCamPos = app.freeCamPos;
        fp.freeCamYaw = app.camYaw;
        fp.freeCamPitch = app.camPitch;
        fp.watchAi = app.watchAi;
        fp.watchAutoCam = app.watchAutoCam;
        fp.watchTelemetry = app.watchTelemetry;
        fp.watchSpeed = kWatchSpeeds[std::clamp(app.watchSpeedIdx, 0, 4)];
        fp.watchPaused = app.watchPaused;
        fp.gamepadActive = app.gamepadActive || app.controllerDemo;
        fp.gamepadConnected = app.gamepad.state().connected || app.controllerDemo;
        fp.perf.enabled = app.perfOverlay;
        fp.perf.simMs = app.lastSimMs;
        fp.perf.renderMs = app.lastRenderMs;
        if (app.net.role() != NetRole::None) {
            const NetStats ns = app.net.stats();
            fp.perf.netActive = true;
            fp.perf.netRttMs = ns.rttMs;
            fp.perf.netJitterMs = ns.jitterMs;
            fp.perf.netLossPct = ns.lossPct;
        } else if (app.perfDemoNet) {
            fp.perf.netActive = true;
            fp.perf.netRttMs = 24;
            fp.perf.netJitterMs = 1.8f;
            fp.perf.netLossPct = 0.0f;
        }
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
        const double renStepMs = double(r1.QuadPart - r0.QuadPart) * 1000.0 / double(freq.QuadPart);
        gPerfRenderMs += renStepMs;
        app.lastRenderMs = app.lastRenderMs * 0.85f + static_cast<float>(renStepMs) * 0.15f;
        if (!shotPath.empty()) {
            if (!shotRequested && wallTime >= shotDelay) {
                if (args.find(L"--flare-anim-demo") != std::wstring::npos) app.renderer.triggerGadgetPreview(1);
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
