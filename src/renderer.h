#pragma once
#include "detail.h"
#include "gltf_model.h"
#include "hitreact.h"
#include "keybinds.h"
#include "operators.h"
#include "lightbake.h"
#include "map.h"
#include "props.h"
#include "sim.h"
#include "skins.h"
#include "vecmath.h"
#include <Windows.h>
#include <d2d1.h>
#include <d3d11.h>
#include <dwrite.h>
#include <functional>
#include "particles.h"
#include <string>
#include <vector>

namespace us {

class LevelEditor;
class CharacterCreator;

enum class ScreenMode : uint8_t {
    MainMenu,
    Playing,
    Paused,
    Editor,
    Characters, // the character editor (hidden for now: --creator)
    Operators,  // choosing an operator for each side
    Loadout,    // the loadout window: weapons, grenades and weapon skins (main menu, or B in a match)
    Multiplayer // host or join a game, and its lobby
};

// What the multiplayer page shows (filled in by main.cpp from the network session).
struct NetScreenPlayer {
    std::string name;
    Team team = Team::T;
    int ping = 0;
    bool host = false;
    bool me = false;
};
struct NetLanRow {
    std::string hostName;
    std::string address;
    std::string code;
    std::string level;
    int objective = 0;
    int players = 1;
    int maxPlayers = 10;
    bool inMatch = false;
};
struct NetScreen {
    bool inSession = false, connecting = false, isHost = false, canStart = false, matchRunning = false;
    int focus = 0; // the text field being typed in: 1 name, 2 address, 3 room code
    std::string name, address, code; // the fields
    std::string status;              // what just went wrong or is happening
    std::string roomCode;            // the host's code
    std::string lanAddress;          // this PC on its local network
    int port = 0;
    std::string level;
    int objective = 0, teamSize = 5;
    std::vector<NetScreenPlayer> players;
    std::vector<NetLanRow> lanServers;
};

enum class SpectateCamMode : uint8_t { FirstPerson = 0, ThirdPerson = 1, FreeCam = 2 };

// A weapon's moving parts as drawn: the magazine's place (weapon space; identity = seated), the bolt / slide / pump
// along the barrel, and the loose shotgun shell (only drawn when given a place).
struct WeaponPose {
    Mat4 mag = Mat4::identity();
    bool magVisible = true;
    float boltOff = 0.0f; // metres along the barrel, negative = back
    bool shellVisible = false;
    Mat4 shell = Mat4::identity();
};

struct UiSettings {
    float sensitivity = 2.5f; // CS-style sensitivity (0.022 deg per count * sens)
    float controllerSens = 1.0f; // XInput right-stick look speed multiplier (0.4..2.5)
    bool controllerAimAssist = true; // controller-only ADS slowdown & subtle rotational assist
    bool controllerVibration = true; // dual-motor XInput haptic rumble on combat events
    int roundsToWin = 7;
    Team chosenTeam = Team::T;
    int objective = 0;        // Versus: 0 capture the flag, 1 bomb, 2 team points
    int teamSize = 5;         // Versus: players a side, 1..12
    bool showFps = true;
    bool scopeHold = true;         // right mouse: tap toggles the rifle scope, holding peeks and releasing lowers it
    bool leaderboardToggle = true; // Tab key: true = press to toggle leaderboard open/closed, false = hold Tab to view
    int levelIndex = 0;       // selected entry of listLevels() for PLAY
    bool ssao = true;         // screen-space ambient occlusion and contact shadows
    bool centredGun = true;   // first person: guns held in the middle (aiming lifts them straight up), else to the right
    bool cornerSlice = true;  // auto-lean / corner-slice guns when moving around corners
    bool followRecoilCrosshair = false; // crosshair follows active weapon recoil punch (CS2 cl_crosshair_recoil)
    bool teammateLabels = true; // overhead "TEAMMATE" indicator above friendly players
    bool enemyLabels = true;    // small overhead "ENEMY" indicator above visible enemies (LOS + no smoke)
    bool gunReflections = false; // light reflections / specular shine on weapon models (false = crisp matte / no reflections)
    bool comicPencilArt = false; // comic mall map: true = monochrome graphite pencil-art sketch mode (no color)
    bool realismFx = true;       // photorealism pipeline: real-time SSGI bounce light, PCSS soft shadows, and AgX filmic grade
    bool playerContrast = true;  // CS2 Boost Player Contrast: silhouette rim, shadow floor & reduced fog on combatants
    bool pipScopes = false;      // Picture-in-Picture optical scopes: zoomed lens pass while periphery stays unzoomed
    int renderScale = 0;      // the 3D scene's resolution in percent of the window's (0 = auto, up to 150% SSAA)
    bool vsync = true;        // wait for the display's refresh (off: frames go out as soon as they are drawn)
    // High-end GPU graphics settings (saved in settings.txt, applied live without restart)
    int graphicsPreset = 2;   // 0 Low, 1 Medium, 2 High, 3 Ultra, -1 Custom
    int shadowQuality = 2;    // 0 Off, 1 Med (1K/8-tap), 2 High (2K/12-tap), 3 Ultra (4K/16-tap -> 8192x4096 atlas)
    int msaa = 4;             // 1 Off, 2 = 2x, 4 = 4x, 8 = 8x (clamped to hardware support)
    int ssaoQuality = 1;      // 0 Off, 1 High (half-res 12-tap), 2 Ultra (full-res 24-tap HBAO + 20-step contact)
    int anisotropy = 16;      // 1 Off, 4 = 4x, 8 = 8x, 16 = 16x anisotropic texture filtering
    int bloomQuality = 2;     // 0 Off, 1 Standard, 2 Cinematic
    int sharpen = 1;          // 0 Off, 1 Low, 2 Medium, 3 High (Contrast-Adaptive Sharpening)
    int effectsQuality = 2;   // 0 Low, 1 Medium, 2 High, 3 Ultra (blood spray, decals, shell casings, dynamic lights, SSR)
    int lightingMood = 0;     // 0 Daylight, 1 Golden Hour, 2 Overcast, 3 Night Ops
    int weather = 0;          // 0 Clear, 1 Rain & Puddles, 2 Sandstorm, 3 Mist
    std::vector<WeaponWrap> wraps; // the player's image wraps (Weapons page); a skin of kWrapSkinBase + i wears wraps[i]
    WeaponId primaryPick = WeaponId::M4A1S;   // the rifle the player carries (default: modular Tactical M4)
    WeaponId secondaryPick = WeaponId::UspS; // the handgun the player carries (loadout window)
    uint8_t skins[static_cast<int>(WeaponId::Count)] = {}; // each gun's finish (skins.h index, 0 = factory)
    uint8_t dotColor[static_cast<int>(WeaponId::Count)] = {}; // each gun's sight dot colour: 0 = green, 1 = red
    WeaponAttachments attachments[static_cast<int>(WeaponId::Count)] = {}; // per-weapon Gunsmith modular attachments
    UiSettings() {
        // CV9-K ships out of the box with its full modular tactical kit (all 4 slots freely swappable in Gunsmith)
        attachments[static_cast<int>(WeaponId::Cv9k)] = {1, 4, 0, 7};
    }
    float volume = 0.65f;        // master volume (0 = sound off)
    float effectsVolume = 1.0f;  // gunfire, footsteps, world
    float uiVolume = 0.8f;       // hit markers, round and buy sounds
    std::string netName = "Player"; // multiplayer: the name others see
    std::string netAddress;         // ... and the last address joined
    KeyBinds binds;                 // customizable keyboard & mouse bindings (saved in settings.txt)
    int botSkill = 1;               // 0 Recruit, 1 Veteran, 2 Elite, 3 Spec Ops
    // Main Menu Design (Settings -> Menu Design) — completely independent of gameplay operator & loadout picks!
    int menuHeroRear = 0;           // global operator index across Team A + Team B (default: first Team A operator)
    int menuHeroFront = -1;         // global operator index across Team A + Team B (-1 resolves to first Team B operator)
    WeaponId menuRearWeapon = WeaponId::M4A4;
    WeaponId menuFrontWeapon = WeaponId::M4A1S;
    int menuRearSkin = 0;           // 0 = Factory Default, else built-in skin or custom wrap index
    int menuFrontSkin = 0;          // 0 = Factory Default, else built-in skin or custom wrap index
    int menuRearPose = 0;           // 0 = Standing, 1 = Crouch, 2 = Aiming, 3 = Hidden
    int menuFrontPose = 1;          // 0 = Standing, 1 = Crouch, 2 = Aiming, 3 = Hidden
    int menuRearYaw = 0;            // -75..+75 deg rotation offset for rear menu character
    int menuFrontYaw = 0;           // -75..+75 deg rotation offset for front menu character
    float menuRearPosX = 0.0f;      // -1.80..+1.40 screen-right offset for rear menu character
    float menuRearPosY = 0.0f;      // -0.85..+0.85 screen-up offset for rear menu character
    float menuRearPosZ = 0.0f;      // -1.50..+1.50 depth/size offset (closer/farther) for rear menu character
    float menuFrontPosX = 0.0f;     // -1.80..+1.40 screen-right offset for front menu character
    float menuFrontPosY = 0.0f;     // -0.85..+0.85 screen-up offset for front menu character
    float menuFrontPosZ = 0.0f;     // -1.50..+1.50 depth/size offset (closer/farther) for front menu character
    std::string menuBgPath;         // empty = default textures\menu_bg.png
    float menuBgBlur = 0.0f;        // 0..1 Gaussian blur strength on menu backdrop
    float menuBgDarkness = 0.35f;   // 0..0.90 darkness dimming on menu backdrop
};

inline void applyGraphicsPreset(UiSettings& s, int preset) {
    s.graphicsPreset = preset;
    switch (preset) {
    case 0: // Low (Laptop / Integrated GPU)
        s.shadowQuality = 0;
        s.msaa = 1;
        s.ssaoQuality = 0;
        s.ssao = false;
        s.anisotropy = 1;
        s.bloomQuality = 0;
        s.sharpen = 0;
        s.effectsQuality = 0;
        s.renderScale = 70;
        s.realismFx = false;
        break;
    case 1: // Medium
        s.shadowQuality = 1;
        s.msaa = 2;
        s.ssaoQuality = 1;
        s.ssao = true;
        s.anisotropy = 8;
        s.bloomQuality = 1;
        s.sharpen = 1;
        s.effectsQuality = 1;
        s.renderScale = 100;
        s.realismFx = true;
        break;
    case 3: // Ultra (High-End GPU)
        s.shadowQuality = 3;
        s.msaa = 8;
        s.ssaoQuality = 2;
        s.ssao = true;
        s.anisotropy = 16;
        s.bloomQuality = 2;
        s.sharpen = 2;
        s.effectsQuality = 3;
        s.renderScale = 100;
        s.realismFx = true;
        break;
    default: // 2 = High
        s.graphicsPreset = 2;
        s.shadowQuality = 2;
        s.msaa = 4;
        s.ssaoQuality = 1;
        s.ssao = true;
        s.anisotropy = 16;
        s.bloomQuality = 2;
        s.sharpen = 1;
        s.effectsQuality = 2;
        s.renderScale = 100;
        s.realismFx = true;
        break;
    }
}

// What a weapon finish is called on screen: a built-in skin's name or the player's wrap's.
inline std::string finishLabel(int skin, const std::vector<WeaponWrap>& wraps) {
    if (skin >= kWrapSkinBase && skin - kWrapSkinBase < static_cast<int>(wraps.size())) return wraps[skin - kWrapSkinBase].name;
    return kWeaponSkins[clampSkin(skin)].name;
}

struct UiAction {
    enum Type {
        None = 0,
        StartMatch,
        StartTestPlay, // the same match with the Humanoids holding fire (to look round the map and at the robots)
        StartWatchAi,  // pure AI-vs-AI broadcast spectator monitor mode (0 humans, watch bots play)
        SelectTeamT,
        SelectTeamCT,
        SelectShort,
        SelectLong,
        SelectObjective, // param: 0 flag, 1 bomb, 2 points
        SelectTeamSize,  // param: 1..12
        QuitGame,
        ResumeGame,
        RestartMatch,
        ReturnToMenu,
        ToggleMute,
        ToggleScopeMode,
        ToggleSsao,
        CycleRenderScale, // AUTO, 50..100%, 125% SSAA, 150% SSAA
        ToggleVsync,
        ToggleFps,
        OpenSettings,
        CloseSettings,
        SettingsTab,      // param: 0 Game & Audio, 1 Graphics, 2 Controls, 3 Menu Design
        StartRebind,      // param: BindAction index to listen for next key/mouse press
        ResetKeybinds,    // restore all keybindings to defaults
        CycleBotSkill,    // 0 Recruit / 1 Veteran / 2 Elite / 3 Spec Ops
        TrainBotsOnMap,   // run headless bot training rounds on the currently selected map
        MenuHeroRear,     // param: -1 prev, +1 next (cycles all operators, decoupled from playable operator)
        MenuHeroFront,    // param: -1 prev, +1 next
        MenuRearWeapon,   // param: -1 prev, +1 next
        MenuFrontWeapon,  // param: -1 prev, +1 next
        MenuRearSkin,     // param: -1 prev, +1 next
        MenuFrontSkin,    // param: -1 prev, +1 next
        MenuRearPose,     // param: 0..3 or -1/+1 cycle (Standing / Crouch / Aiming / Hidden)
        MenuFrontPose,    // param: 0..3 or -1/+1 cycle
        MenuRearYaw,      // param: -15 / +15 deg rotation
        MenuFrontYaw,     // param: -15 / +15 deg rotation
        MenuRearPosX,     // param: -1 / +1 step left/right on screen
        MenuRearPosY,     // param: -1 / +1 step down/up on screen
        MenuRearPosZ,     // param: -1 / +1 step farther/closer
        MenuFrontPosX,    // param: -1 / +1 step left/right on screen
        MenuFrontPosY,    // param: -1 / +1 step down/up on screen
        MenuFrontPosZ,    // param: -1 / +1 step farther/closer
        MenuStageDrag,    // open 3D menu stage area when Menu Design is docked: click-drag to position characters
        MenuBgPick,       // choose custom main menu background image
        MenuBgReset,      // restore default main menu background image
        MenuBgBlur,       // param: -1 less blur, +1 more blur
        MenuBgDark,       // param: -1 brighter, +1 darker
        MenuDesignReset,  // reset all Menu Design settings to default
        CyclePreset,      // Low / Medium / High / Ultra
        CycleShadows,     // Off / Med 1K / High 2K / Ultra 4K
        CycleMsaa,        // Off / 2x / 4x / 8x
        CycleSsao,        // Off / Half-Res / Ultra Full-Res
        CycleAniso,       // Off / 4x / 8x / 16x
        CycleBloom,       // Off / Standard / Cinematic
        CycleSharpen,     // Off / Low / Med / High
        CycleEffects,     // Low / Med / High / Ultra
        CycleLightingMood,// Daylight / Golden Hour / Overcast / Night Ops
        CycleWeather,     // Clear / Rain & Puddles / Sandstorm / Mist
        Volume, // param = channel * 2 + (1 for +): 0 master, 1 effects, 2 interface
        SensDown,
        SensUp,
        CtrlSensDown,
        CtrlSensUp,
        ToggleCtrlAimAssist,
        ToggleCtrlVibration,
        BuyWeapon,
        SellWeapon,
        BuyGear,
        CloseBuy,
        // Main menu
        ToggleMatchSetup,
        ImportVpk,
        LevelPrev,
        LevelNext,
        OpenEditor,
        OpenLoadout,       // the loadout window
        ToggleGunPosition, // first person: centred hold / right hand
        ToggleCornerSlice, // auto-lean / corner-slice guns around corners
        ToggleFollowRecoil,// crosshair tracks live weapon recoil kick (CS2 follow-recoil)
        ToggleTeammateLabels,  // overhead friendly "TEAMMATE" labels on or off
        ToggleEnemyLabels,     // overhead enemy "ENEMY" labels on or off (visible LOS only)
        ToggleGunReflections,  // weapon models: light reflections / specular shine on or off
        ToggleComicPencilArt,  // comic mall map: toggle monochrome graphite pencil-art mode (no color)
        ToggleRealismFx,       // photorealism pipeline (SSGI bounce light, PCSS soft shadows, AgX filmic tonemapping)
        TogglePlayerContrast,  // CS2 Boost Player Contrast (silhouette separation & reduced fog on live combatants)
        TogglePipScopes,       // Picture-in-Picture optical scopes (zoomed inside lens, unzoomed peripheral vision)
        ToggleLeaderboardMode, // Tab leaderboard: press to toggle vs hold to view
        // Level editor
        EdPanel, // clicks on editor panels that are not buttons (keeps them out of the 3D view)
        EdTool,
        EdMat,
        EdKind,
        EdProp,  // param = property * 2 + (1 for +, 0 for -)
        EdRotate,
        EdDelete,
        EdDuplicate,
        EdGround,
        EdMood,
        EdWeather,
        EdGrid,
        EdRename,
        EdNew,
        EdOpen,
        EdOpenPick,
        EdOpenDelete, // param = index in openList (2-step arm -> confirm delete)
        EdOpenPage,   // param = -1 / +1 page in MAPS dialog
        EdOpenCancel,
        EdSwitchMap,  // param = -1 prev map, +1 next map directly from top bar
        EdNewSize,    // new map dialog: param 0..2
        EdNewStoreys, // param 1..2
        EdNewKind,    // param 0 town, 1 empty
        EdNewCreate,
        EdNewCancel,
        EdSave,
        EdUndo,
        EdRedo,
        EdTest,
        EdExit,
        EdLighting,
        EdModelView, // a level with a model: its model or only its boxes
        EdToggleColliders, // toggle model collision box wireframes (OFF by default to prevent line clutter)
        EdToggleMarkers,   // toggle spawn/light/sound marker overlays
        EdSelFilter,       // param: EdSelFilter (0 All, 1 Props, 2 Brushes, 3 Markers)
        EdDropFloor,       // snap selected asset cleanly onto the surface below
        EdOutlinerToggle,  // open/close Scene Asset Outliner drawer
        EdOutlinerTab,     // param: 0 Props, 1 Brushes, 2 Lights, 3 Spawns, 4 Sounds
        EdOutlinerPage,    // param: -1 / +1 page
        EdOutlinerPick,    // param: encoded (kind << 20) | index -> select & focus asset
        EdOutlinerDelete,  // param: encoded (kind << 20) | index -> delete asset directly
        EdSearchFocus,     // focus live search box in Asset Library / Scene Outliner
        EdSearchClear,     // clear live search query
        EdPropType, // param = PropType
        EdObjCat,   // objects browser: param = category index
        EdObjPick,  // param = catalogue index
        EdObjPage,  // param = -1 / +1
        EdImportModel, // import a custom 3D model (.glb/.gltf/.fbx/.obj/.blend) into the Map Builder catalog
        EdImportVpkAssets, // import only the 3D prop/asset models (.vmdl_c) from a Source 2 .vpk into the Asset Library
        EdCamPreset,  // param = EdCamPreset (Free3D, TopFloor, Wall34, ElevNorth, ElevEast, EyeLevel, Focus)
        EdWorkFloor,  // param = -1 / +1 storey, or 0 to reset to ground floor (0 m)
        EdWallThick,  // param = thickness in cm (25, 50, 100)
        EdHeightPreset, // param = height in cm (110, 150, 350, 500)
        // Main menu / character creator
        OpenCharacters,
        CrPanel,   // clicks on creator panels that are not controls
        CrPreview, // the 3D view: drag turns the character
        CrTab,     // param = CrTab
        CrSlider,  // param = tab * 100 + slider (dragged; main.cpp maps the mouse onto the track)
        CrChoice,  // param = choice * 2 + (1 for next, 0 for previous)
        CrProfile, // param = profile index
        CrNew,
        CrCopy,
        CrDelete,
        CrRename,
        CrTeam,    // param 0 = T, 1 = CT: the current character plays on that team
        CrRandom,
        CrReset,
        CrDone,
        CrView,    // param 0 = whole body, 1 = face
        CrCustom,  // param 1 = my characters in matches, 0 = stock soldiers
        CrGear,    // param = team * 8 + item: toggles that piece of team gear
        CrPreviewTeam, // param 0 = preview the T gear, 1 = the CT gear
        OpSide,        // operator screen: param 0 = list the T side, 1 = the CT side
        OpShow,        // param = operator index on the listed side: show it
        OpEquip,       // equip the operator shown for its side
        OpView,        // param 0 = whole body, 1 = face
        OpPreview,     // the 3D view (drag to turn)
        OpPanel,       // a panel's background (swallows the click)
        OpDone,
        OpModCycle,    // modular operator: param = slot * 2 + (1 next, 0 prev)
        OpModRandom,   // randomize modular loadout for the shown side
        OpModReset,    // reset modular loadout to default for the shown side
        LoView,        // loadout window: param = WeaponId to show (a primary is equipped too)
        LoSkin,        // param = skin index for the shown gun
        LoDot,         // param = 0 green dot, 1 red dot for the shown gun
        LoAttach,      // param = slot*8 + choice (slot: 0 muzzle, 1 underbarrel, 2 mag, 3 optic)
        LoZoom,        // param = -1 out, 0 reset view, +1 in
        LoTestRange,   // launch interactive Tactical Firing Range directly from Gunsmith
        LoPreview,     // the turntable (drag to turn)
        LoPanel,       // a panel's background
        LoDone,
        LoTab,         // right panel: param 0 = Gunsmith, 1 = skins, 2 = custom wraps, 3 = 3D GLB calibration
        LoCalStep,     // calibration stepper: param = field*2 + (1 for +, 0 for -) [0 scale, 1..3 grip xyz, 4..6 muzzle xyz, 7..9 scope xyz]
        LoCalSave,     // persist current weapon calibration to weapon_calibrations.txt
        LoCalReset,    // reset current weapon calibration back to factory defaults
        LoWrap,        // param = wrap index: the shown gun wears it
        LoWrapNew,     // make a new wrap (opens the editor and the picture chooser)
        LoWrapEdit,    // param = wrap index: edit it
        WrPick,        // wrap editor: choose the picture
        WrSlider,      // param = 0 size, 1 turn, 2 along, 3 up / down, 4 wear, 5 brightness (dragged; main.cpp maps onto track)
        WrFinish,      // param = 0 gloss, 1 satin, 2 matte
        WrSave,
        WrCancel,
        WrDelete,
        OpenMultiplayer,
        NetField, // param: the text field clicked (1 name, 2 address, 3 room code)
        NetHost,
        NetJoin,
        NetLanJoin, // param: index into NetScreen::lanServers
        NetLeave,
        NetStart,
        NetTeam,  // param: 0 T, 1 CT
        NetBack,
        ToggleScoreboard,   // Post-match MVP podium: toggle full match scoreboard overlay
        ToggleMatchReplay,  // Post-match MVP podium: toggle 2D Tactical Minimap Replay & Heatmap panel
        ReplayPlayPause,    // 2D Tactical Minimap Replay: toggle play / pause
        ReplayToggleHeatmap,// 2D Tactical Minimap Replay: toggle kill-density heatmap layer
        ReplayScrub,        // 2D Tactical Minimap Replay: click/scrub timeline bar
        ReplaySpeed         // 2D Tactical Minimap Replay: cycle playback speed (1x / 2x / 4x)
    };
    Type type = None;
    int param = 0;
};

struct PerfTelemetry {
    bool enabled = false;
    float simMs = 0.0f;
    float renderMs = 0.0f;
    int netRttMs = 0;
    float netJitterMs = 0.0f;
    float netLossPct = 0.0f;
    bool netActive = false;
};

struct FrameParams {
    const GameState* state = nullptr;
    ScreenMode mode = ScreenMode::MainMenu;
    bool buyOpen = false;
    bool scoreboardOpen = false;
    int viewerId = -1;      // player whose eyes we render (local human or spectate target)
    float camYaw = 0.0f;    // latest local look angles (used when viewer is the local human)
    float camPitch = 0.0f;
    float interp = 1.0f;    // fraction between previous and current sim tick
    const UiSettings* settings = nullptr;
    bool muted = false;
    float fps = 0.0f;
    float dt = 0.0f;
    float time = 0.0f;
    POINT mouse{};
    const LevelEditor* editor = nullptr; // set in ScreenMode::Editor
    std::string levelName;               // level picked in the main menu
    std::string botBrainSummary;         // learned bot intelligence summary for the selected map
    bool editorTest = false;             // the match is a test play started from the editor
    const CharacterCreator* creator = nullptr; // set in ScreenMode::Characters
    int creatorSlot = -1;                      // ModelLibrary slot of the character being edited
    const OperatorScreen* operators = nullptr; // set in ScreenMode::Operators
    const ModularLoadout* modLoadout[2] = {nullptr, nullptr}; // per-side modular operator customization ([0] T, [1] CT)
    int loadoutView = 0;                       // ScreenMode::Loadout: the WeaponId on the turntable
    float loadoutYaw = 0.0f;                   // its turn
    float loadoutPitch = -0.10f;               // vertical inspection tilt
    float loadoutZoom = 1.0f;                  // mouse-wheel inspection zoom (0.55..2.60)
    bool loadoutInGame = false;                // opened from a match (which waits meanwhile)
    Team loadoutTeam = Team::T;                // whose versions of the models to show
    int loadoutTab = 0;                        // right panel: 0 skins, 1 custom wraps
    const WeaponWrap* wrapEdit = nullptr;      // the wrap being edited (null: the editor is closed)
    int wrapEditIndex = -1;                    // ... which one (-1: a new one)
    std::string wrapStatus;                    // a line for the editor (e.g. a picture that would not load)
    std::string calStatus;                     // live status line for 3D GLB weapon calibration tab
    int menuHero[2] = {-1, -1};                // main menu stage: ModelLibrary slots of the menu's rear & front characters
    Team menuHeroTeam[2] = {Team::T, Team::CT};// team side of each chosen menu character
    std::string menuHeroName[2];               // ... and their names
    const NetScreen* net = nullptr;            // ScreenMode::Multiplayer
    bool netClient = false;                    // playing in someone else's game: only the host can restart it
    int settingsTab = 0;                       // Pause / Settings panel: 0 Game & Audio, 1 Graphics, 2 Controls
    bool menuSettingsOpen = false;             // Main menu: Graphics, Controls & Audio settings overlay open
    bool menuMatchSetupOpen = false;           // Main menu: inline Match Setup flyout open
    int rebindAction = -1;                     // Controls tab: BindAction index awaiting key/mouse press (-1 = none)
    float keybindScroll = 0.0f;                // Controls tab: vertical scroll offset in px
    bool radialOpen = false;                   // Hold Alt/Y: Tactical Radial Quick-Wheel active
    int radialSector = -1;                     // 0..7 highlighted radial wedge, -1 = center deadzone
    float radialX = 0.0f;                      // virtual radial cursor offset X from center (px)
    float radialY = 0.0f;                      // virtual radial cursor offset Y from center (px)
    const CareerProfile* profile = nullptr;    // persistent Career Profile (25 military ranks & weapon mastery)
    const MatchXpSummary* matchXp = nullptr;   // live match XP & medals earned for Podium progression card
    bool chatOpen = false;                     // In-game text chat bar open
    bool chatTeamOnly = false;                 // false = ALL chat, true = TEAM chat
    std::string chatInput;                     // Current text being typed
    SpectateCamMode spectateCam = SpectateCamMode::FirstPerson;
    bool spectateXray = true;                  // Spectator tactical X-Ray teammate outlines
    Vec3 freeCamPos{};                         // Spectator Free-Cam world position
    float freeCamYaw = 0.0f;
    float freeCamPitch = -0.25f;
    bool watchAi = false;                      // Pure AI-vs-AI spectator monitor mode (all bots, 0 humans)
    bool watchAutoCam = true;                  // Auto-Director camera follows active gunfights automatically
    bool watchTelemetry = true;                // Compact live AI Monitor team roster & brain status panel ([V])
    float watchSpeed = 1.0f;                   // Watch AI simulation speed multiplier (0.25x..4.0x)
    bool watchPaused = false;                  // Watch AI simulation freeze-frame ([P]) while camera stays fluid
    bool gamepadActive = false;                // true when XInput controller was last used (switches HUD prompts to Xbox glyphs)
    bool gamepadConnected = false;             // true when an XInput controller is detected
    PerfTelemetry perf{};                      // Live [F10] / [Ctrl+F3] performance & network telemetry overlay
    bool grenadeHoldL = false;                 // live LMB hold for 3-tier grenade throw-arc preview & pin-pull pose
    bool grenadeHoldR = false;                 // live RMB hold for 3-tier grenade throw-arc preview & pin-pull pose
};

struct UiRect {
    float x, y, w, h;
    UiAction action;
    bool contains(float px, float py) const { return px >= x && px <= x + w && py >= y && py <= y + h; }
};

class Renderer {
public:
    // Surface response used by the lighting shader.
    struct Material {
        float spec = 0.06f;
        float gloss = 12.0f;
        float rim = 0.0f;
        float ambient = 1.0f;
    };

    Renderer();
    ~Renderer();

    bool init(HWND hwnd, int width, int height);
    void resize(int width, int height);
    void shutdown();

    void onSimEvents(const GameState& state, int viewerId);
    void render(const FrameParams& fp);
    UiAction hitTest(float x, float y, bool rightClick) const;
    // The click target under the point (with its rectangle, for sliders), or nullptr.
    const UiRect* hitRect(float x, float y) const;

    // Current vertical field of view (radians) for the given viewer; used for scoped sensitivity.
    static float viewFov(const Player* viewer);
    // Field of view actually on screen this frame, including the scope-in zoom.
    float presentationFov() const;

    // Rebuilds the static world mesh from the active map. bake = sun shadows + ambient occlusion (slower, for
    // play); without it the mesh is a few quads per face, fast enough to rebuild on every editor change.
    void rebuildWorld(bool bake, bool fast = false, LoadProgressFn progress = {});
    void renderLoadingScreen(const char* title, const char* stage, float progress);
    void clearAssetThumbnails() { clearPropThumbs(); }
    void clearAssetCache();
    const LightBake& lighting() const { return bake_; }
    bool isToonLevel() const { return !levelModel_.empty() && levelModel_[0].toon; }
    // Saves the next presented frame (3D view and HUD) to a PNG; screenshotDone() turns true once written.
    void requestScreenshot(const std::wstring& path) { shotPath_ = path; shotDone_ = false; }
    bool screenshotDone() const { return shotDone_; }
    void setBarrelHeat(float h) { barrelHeat_ = clampf(h, 0.0f, 1.0f); }

    // Characters: which model each player wears on each team (a ModelLibrary slot; -1 = that team's stock soldier).
    ModelLibrary& models() { return models_; }
    void setPlayerCharacter(int playerId, Team team, int slot);
    void setViewArms(Team team, int slot) { viewArmsSlot_[team == Team::T ? 0 : 1] = slot; } // first-person arms model
    void clearPlayerCharacters();

    float uiScale() const { return uiScale_; }
    float autoSceneScale() const { return autoScale_; } // the automatic resolution's current scale
    // Operator screen: whether a point is over the scrolling list, and the list's visible height (UI units).
    bool overOperatorList(POINT p) const;
    float operatorListView() const { return opListView_; }
    int width() const { return width_; }
    int height() const { return height_; }
    float breathYaw() const { return breathYaw_; }
    int pickMenuHero(float sx, float sy) const; // 0 = rear, 1 = front, -1 = none visible
    float breathPitch() const { return breathPitch_; }
    void toggleFlashlight() { flashlightOn_ = !flashlightOn_; }
    void setFlashlight(bool on) { flashlightOn_ = on; }
    void toggleLaser() { laserOn_ = !laserOn_; }
    void toggleNvg() { nvgOn_ = !nvgOn_; }
    bool flashlightOn() const { return flashlightOn_; }
    bool laserOn() const { return laserOn_; }
    bool nvgOn() const { return nvgOn_; }
    int lightingMood() const { return lightingMood_; }
    int weather() const { return weatherMode_; }
    void setMapAtmosphereOverride(int mood, int weather) {
        mapMoodOverride_ = (mood >= 0 && mood <= 3) ? mood : -1;
        mapWeatherOverride_ = (weather >= 0 && weather <= 3) ? weather : -1;
    }
    void clearMapMoodOverride() { mapMoodOverride_ = -1; }
    void clearMapWeatherOverride() { mapWeatherOverride_ = -1; }
    void triggerLightningNow() { lightningForce_ = true; }
    void showToast(const std::string& msg, float dur = 1.6f) {
        pickupToastText_ = msg;
        pickupToastT_ = dur;
    }
    void triggerHitPreview(bool head, bool kill, uint8_t armor) {
        hitMarkerT_ = kill ? 0.32f : 0.24f;
        hitMarkerHead_ = head;
        hitMarkerKill_ = kill;
        hitMarkerArmor_ = armor;
    }
    void triggerGadgetPreview(int kind) {
        if (kind == 0) { suppAnimT_ = 0.28f; suppAnimAttach_ = true; }
        else if (kind == 1) { flareAnimT_ = 0.30f; }
        else { pingAnimT_ = 0.20f; }
    }
    void triggerMedalPreview(MedalKind mk) {
        const MedalInfo& mi = medalInfo(mk);
        medalQueue_.push_back({mk, mi.name, mi.desc, mi.xp, 3.2f, 3.2f});
    }
    bool consumePendingThunder(float& delaySec, float& intensity) {
        if (pendingThunderDelay_ < 0.0f) return false;
        delaySec = pendingThunderDelay_;
        intensity = pendingThunderPower_;
        pendingThunderDelay_ = -1.0f;
        return true;
    }
    bool consumePendingShellClink(Vec3& pos, int& surface, bool& shotgun) {
        if (pendingShellClinks_.empty()) return false;
        const ShellClinkEvt e = pendingShellClinks_.back();
        pendingShellClinks_.pop_back();
        pos = e.pos;
        surface = e.surface;
        shotgun = e.shotgun;
        return true;
    }
    // Post-match 2D Tactical Minimap Replay controls
    void setMatchReplayOpen(bool on) {
        matchReplayOpen_ = on;
        if (on) { matchReplayPlaying_ = true; matchReplayTime_ = 0.0f; }
    }
    bool matchReplayOpen() const { return matchReplayOpen_; }
    void toggleMatchReplay() { setMatchReplayOpen(!matchReplayOpen_); }
    void toggleReplayPlay() { matchReplayPlaying_ = !matchReplayPlaying_; }
    void toggleReplayHeatmap() { matchReplayHeatmap_ = !matchReplayHeatmap_; }
    void cycleReplaySpeed() {
        matchReplaySpeed_ = (matchReplaySpeed_ < 1.5f) ? 2.0f : ((matchReplaySpeed_ < 3.0f) ? 4.0f : 1.0f);
    }
    void scrubMatchReplayAtX(float mouseX, float duration) {
        if (replayTimelineRect_.w > 4.0f && duration > 0.01f) {
            const float f = clampf((mouseX - replayTimelineRect_.x) / replayTimelineRect_.w, 0.0f, 1.0f);
            matchReplayTime_ = f * duration;
        }
    }

private:
    enum Tex : int {
        TexSandstone,
        TexConcrete,
        TexCrate,
        TexMetal,
        TexTrim,
        TexTile,
        TexGround,
        TexAsphalt,
        TexSidewalk,
        TexBrick,
        TexPlaster,
        TexRoof,
        TexGrass,
        TexGravel,
        TexLineWhite,
        TexLineYellow,
        TexDevOrange,
        TexDevGrey,
        TexDevFloor,
        TexDevDark,
        TexDevWhite,
        TexDevWood,
        TexDevMetal,
        TexDevLight,
        TexSiteA,
        TexSiteB,
        TexWhite,
        TexCount
    };

    struct Vertex {
        float px, py, pz;
        float nx, ny, nz;
        float u, v;
        float r, g, b, a;
    };

    struct DrawCb {
        float world[16];
        float viewProj[16];
        float normalMat[16]; // inverse-transpose of world (upper 3x3)
        float lightViewProj[16];
        float color[4];
        float camPos[4];   // w = unlit
        float fog[4];      // x start, y end, z use texture, w baked/static shadow factor
        float sunDir[4];   // w = 1 when the dynamic shadow map should be sampled
        float material[4]; // x specular, y gloss exponent, z rim, w ambient boost
        float amb[24];     // ambient cube (6 x float4) from the light probes
        float extra[4];    // x emissive, y unlit brightness, z sun intensity, w read screen-space AO / contact shadows
        float surface[4];  // world only: x material maps bound (t4 normal, t5 roughness/AO), y ground variation, z normal strength
    };

    // Static world vertex: adds lightmap coordinates.
    struct WorldVertex {
        float px, py, pz;
        float nx, ny, nz;
        float u, v;
        float lu, lv;
        float r, g, b, a;
        float hb, ht; // weathering: height above the floor at the face's foot, depth below the face's top (50 = n/a)
    };

    struct Mesh {
        ID3D11Buffer* vb = nullptr;
        ID3D11Buffer* ib = nullptr;
        uint32_t indexCount = 0;
    };

    struct WorldBatch {
        uint32_t startIndex;
        uint32_t indexCount;
        int baseVertex;
        int tex;
        bool alpha;
        bool emissive = false;
        bool inModel = false; // drawn by the level's model instead (shown only when the model is hidden: the editor)
    };

    struct TransientVfx {
        int kind = 0; // 0 tracer, 1 puff, 2 explosion, 3 flash pop, 4 bullet hole, 5 shell casing, 6 muzzle flash, 7 spark, 8 mag, 9 3D debris chunk
        Vec3 a{};
        Vec3 b{};
        Vec3 v{};
        Vec3 size{0.025f, 0.025f, 0.025f};
        float spin = 0.0f;
        float ttl = 0.0f;
        float maxTtl = 0.1f;
        bool flag = false;
    };
    struct SettledShell {
        Vec3 pos{};
        float yaw = 0.0f;
        float ttl = 60.0f;
        bool shotgun = false;
    };
    struct GlassShardVfx {
        Vec3 pos{};
        Vec3 vel{};
        Vec3 rot{};
        Vec3 rotVel{};
        Vec3 size{0.12f, 0.009f, 0.12f};
        Vec3 color{0.76f, 0.90f, 0.96f};
        float delay = 0.0f;      // fracture-wave release delay (seconds) so panes shatter radially from the hit!
        float ttl = 2.6f;
        float maxTtl = 2.6f;
        float glintPhase = 0.0f;
        int variant = 0;         // 0..3 sharp irregular shard mesh variant
    };
    struct SettledShard {
        Vec3 pos{};
        Vec3 size{0.10f, 0.008f, 0.10f};
        float yaw = 0.0f;
        float ttl = 50.0f;
        int variant = 0;
    };

    struct AlphaDraw {
        float dist;
        Mat4 world;
        Vec3 color;
        float alpha;
        bool unlit;
        bool sphere;
        const Mesh* mesh = nullptr; // drawn instead of the cube / sphere
    };

    // Setup
    bool createDevice(HWND hwnd);
    bool createTargets();
    bool createSceneTargets(); // the multisampled colour and depth targets at the scene's resolution
    void releaseTargets();
    // The 3D scene renders at sceneW_ x sceneH_ (the window's size times sceneScale_) and the tone-map pass scales it
    // up to the window, sharpening more the more it is scaled; the HUD is drawn at the window's resolution.
    void applySceneScale(float scale);
    void updateAutoScale(double gpuMs, double frameSec);
    float sceneScale_ = 1.0f;
    int sceneW_ = 1, sceneH_ = 1;
    float autoScale_ = 1.0f;        // automatic resolution: steps down when the GPU frame runs over budget, back up after
    double autoGpuSum_ = 0.0, autoClock_ = 0.0, autoCooldown_ = 0.0;
    int autoGpuCount_ = 0, autoDown_ = 0, autoUp_ = 0;
    // With vsync the GPU idles part of each frame and clocks itself down, so its timings say little about headroom:
    // the frames that miss the display's refresh decide instead, and a step up is tried after a clean spell (backing
    // off for longer each time the try misses).
    long long autoLastFrame_ = 0;
    int autoFrames_ = 0, autoMissed_ = 0;
    double autoClean_ = 0.0, autoProbeWait_ = 6.0, autoProbing_ = -1.0;
    bool vsync_ = true;
    bool profLog_ = false;          // US_GPU_PROFILE: log the per-pass timings
    bool createPipeline();
    void createTextures();
    void loadMaterialTextures();
    void buildWorld(bool bake, bool fast, LoadProgressFn progress = {});
    void postProcess(float dt);
    void setAmbientAt(const Vec3& p) {
        if (isToonLevel()) {
            // Bright, evenly lit overhead comic-mall studio ambient across all wings, shops, and spawns so
            // characters, gloves, and weapons stay vibrant and never go dark indoors.
            ambCube_[0] = {0.72f, 0.72f, 0.75f}; // +X
            ambCube_[1] = {0.62f, 0.65f, 0.73f}; // -X
            ambCube_[2] = {0.96f, 0.95f, 0.96f}; // +Y (overhead skylights & mall ceiling lights)
            ambCube_[3] = {0.56f, 0.54f, 0.52f}; // -Y (warm plaza floor bounce)
            ambCube_[4] = {0.76f, 0.75f, 0.74f}; // +Z
            ambCube_[5] = {0.64f, 0.66f, 0.74f}; // -Z
            return;
        }
        bake_.ambientAt(p, ambCube_);
        if (lightingMood_ == 1) { // Golden Hour: warm amber bounce
            for (Vec3& a : ambCube_) a = {a.x * 1.12f, a.y * 0.90f, a.z * 0.72f};
        } else if (lightingMood_ == 2) { // Overcast: cool muted sky
            for (Vec3& a : ambCube_) a = {a.x * 0.78f, a.y * 0.84f, a.z * 0.92f};
        } else if (lightingMood_ == 3) { // Night Ops: dark nocturnal outdoor mood
            for (Vec3& a : ambCube_) a = {a.x * 0.24f, a.y * 0.29f, a.z * 0.42f};
        }
    }
    bool createPostTargets();
    void releasePostTargets();
    // Depth-only prepass of the opaque scene (drawOpaque), then screen-space ambient occlusion and sun contact
    // shadows from that depth, blurred. Call after setCamera, before the colour pass; it leaves no target bound.
    void renderScreenSpaceAo(const std::function<void()>& drawOpaque);
    Mesh buildMesh(const std::vector<Vertex>& v, const std::vector<uint32_t>& i);

    // 3D drawing
    void setCamera(const Vec3& eye, float yaw, float pitch, float fovY, float zn, float zf, float roll = 0.0f);
    void uploadDraw(const Mat4& world, const Vec3& color, float alpha, bool unlit, int tex, float shadow);
    void uploadDrawTex(const Mat4& world, const Vec3& color, float alpha, bool unlit, ID3D11ShaderResourceView* srv,
                       float shadow, bool textured);
    void drawMesh(const Mesh& m, const Mat4& world, const Vec3& color, float alpha = 1.0f, bool unlit = false,
                  int tex = TexWhite, float shadow = 1.0f);
    // team >= 0 skips parts tagged for the other team (characters' team gear).
    void drawModelParts(const std::vector<ModelPart>& parts, const Mat4& world, const Mat4* bones, int boneCount,
                        float shadow, int team = -1);
    void cube(const Mat4& world, const Vec3& color, float shadow = 1.0f) { drawMesh(cube_, world, color, 1.0f, false, TexWhite, shadow); }
    void setMaterial(const Material& m) { material_ = m; }
    void resetMaterial() { material_ = Material{}; }
    Vec3 testTint(const Vec3& c) const;
    void renderShadowMap(const GameState& s, const FrameParams& fp, int viewerId, bool firstPerson);
    void queueAlpha(const Mat4& world, const Vec3& color, float alpha, bool unlit, bool sphere, const Vec3& at);
    void queueAlphaMesh(const Mesh& mesh, const Mat4& world, const Vec3& color, float alpha, bool unlit, const Vec3& p);
    void flushAlpha();
    float dynamicShadow(const Vec3& p) const;

    void drawWorld();
    void drawPlayers(const GameState& s, const FrameParams& fp, int viewerId, bool firstPerson);
    void drawPlayerModel(const Player& p, const Vec3& pos, bool carryingBomb, float time);
    // Robot dogs (Vectorpoint vs Humanoids; scene.cpp): rigid parts from models\characters\soldiers\robot_dog, legs
    // trotting by two-bone IK, the turret and gun following the aim, folding up when destroyed.
    void drawRobotDog(const Player& p, const Vec3& pos, float time);
    void updateDogAnim(const Player& p, float dt, float interp);
    void drawWeaponModel(WeaponId w, const Mat4& base, float shadow, bool viewmodel, const WeaponPose& pose = {},
                         Team team = Team::CT, int skin = 0, bool suppressFrontSight = false); // skin: kWeaponSkins index (0 = the gun's own finish)
    // Open-hood reflex sight mounted on top of a rifle; the viewmodel also gets the glass and the dot.
    void drawRedDotSight(const wm::Rig& rig, const Mat4& base, float shadow, bool viewmodel, bool redDot);
    // A weapon or optic model's glass parts (WeaponAsset::lenses) as coated, reflective tinted glass.
    void drawLensGlass(const WeaponAsset& optic, const Mat4& m, float shadow, bool viewmodel = false,
                       const Vec3* customTint = nullptr, float customAlpha = -1.0f, bool studioPreview = false);
    bool drawImportedPlayer(const Player& p, const Vec3& pos, bool carryingBomb, float time);
    const wm::Rig& weaponRig(WeaponId w, Team team) const;
    mutable wm::Rig calRigCache_[static_cast<int>(WeaponId::Count)]{};
    // True when this weapon aims down its own iron sights (with the glowing dot insert) instead of a scope.
    bool ironSightAim(WeaponId w, Team team) const { return ownSights(w) && weaponRig(w, team).irons; }
    bool gunUsesRedDot(WeaponId w) const {
        const int i = static_cast<int>(w);
        return i >= 0 && i < static_cast<int>(WeaponId::Count) && dotColor_[i] == 1;
    }
    void drawFrontSightDot(const wm::Rig& rig, const Mat4& base, bool redDot);
    void drawGreenDot(const wm::Rig& rig, const Mat4& base, bool redDot, float dotScale = 1.0f);
    void drawWeaponAttachments(WeaponId w, const Mat4& gunWorld, const WeaponAttachments& att, Team team,
                               bool suppressedOverride = false, float suppSlide = 0.0f, const WeaponPose* pose = nullptr,
                               bool viewmodel = true, bool studioPreview = false);
    void drawEntities(const GameState& s, float time);
    void drawEffects(const GameState& s, float time, float dt);
    void drawViewmodel(const Player& p, const FrameParams& fp, float yaw, float pitch);
    void updateCharacterAnim(const GameState& s, float dt, float time, float interp);
    void limb(const Vec3& a, const Vec3& b, float radius, const Mat4& base, const Vec3& col, float sh);

    // HUD (hud.cpp)
    void beginHud();
    void endHud();
    void drawHud(const FrameParams& fp, const Player* viewer, const Player* local);
    void drawPerfOverlay(const FrameParams& fp);
    void drawCrosshair(const Player& p, bool followRecoil = false);
    void drawHitMarker(const Player& p);
    void drawDamageIndicators(const Player& p);
    void drawKillToast();
    void drawMedalRibbon();
    void drawDeathReport(const GameState& s, const Player& local, float barTopY);
    void drawScopeOverlay(float alpha, bool redDot);
    void drawRedDotScopeOverlay(float alpha, bool redDot); // rifle scope sight picture: round field of view, green/red dot reticle
    void drawAcogOverlay(float alpha, bool redDot);
public:
    // Image wraps: the player's list (main.cpp, from settings.txt) and the one being edited on the Weapons page (null:
    // none). Pictures load once per file; dir is the wraps folder.
    void setWraps(const std::vector<WeaponWrap>& wraps, const std::string& dir);
    void setWrapEdit(const WeaponWrap* wrap);
    // A wrap's thumbnail for the Weapons page (kWrapEditSkin: the one being edited), null if its picture did not load.
    ID2D1Bitmap* wrapThumb(int skin);
    bool wrapPictureOk(int skin) const;
    // Controls tab scrollable keybind list bounds (updated in drawPauseMenu).
    float keybindMaxScroll() const { return keybindMaxScroll_; }
    bool overKeybindList(POINT pt) const {
        return pt.x >= keybindListRect_.x && pt.x <= keybindListRect_.x + keybindListRect_.w &&
               pt.y >= keybindListRect_.y && pt.y <= keybindListRect_.y + keybindListRect_.h;
    }
private:
    void drawHoloReticle(bool redDot);        // holographic sight ring + center dot (holoPx_)
    // Aiming through a scope built into the gun (the custom AR-15's ACOG): the gun stays in view round its eyepiece.
    bool acogAim(WeaponId w, Team team) const {
        return hasRedDot(getWeaponSpec(w)) && !ironSightAim(w, team) && weaponRig(w, team).ownScope;
    }
    void updateAimPresentation(const Player* viewer, float dt);
    void drawTopBar(const GameState& s);
    void drawFiringRangeHud(const GameState& s);
    void drawVersusFlags(const GameState& s, float time);
    void drawVersusBar(const GameState& s);
    void drawVersusMarkers(const GameState& s, const Player* local);
    void drawKillFeed(const GameState& s, int localId);
    void drawRadar(const GameState& s, const Player* viewer, int localId, bool showAllTeams = false,
                   const Vec3* freeCamPos = nullptr, float freeCamYaw = 0.0f);
    void drawWatchAiTelemetry(const GameState& s, const FrameParams& fp, const Player* spec);
    void drawVitals(const Player& p);
    void drawAmmo(const Player& p);
    void drawScorestreaks(const GameState& s, const Player& p);
    void drawPrompts(const GameState& s, const Player& p);
    void drawBuyMenu(const GameState& s, const Player& p, POINT mouse);
    void drawScoreboard(const GameState& s, int localId, bool toggleMode = true);
    void drawMatchOver(const GameState& s, POINT mouse, bool watchAi = false);
    void drawMainMenu(const FrameParams& fp); // menu_render.cpp
    void drawMultiplayer(const FrameParams& fp);
    void renderMenuScene(const FrameParams& fp); // the stage behind it: the player's operator facing a robot
    bool menuButton(float x, float y, float w, float h, const char* label, UiAction action, POINT mouse, int style = 0,
                    IDWriteTextFormat* fmt = nullptr, bool enabled = true); // style 0 glass, 1 primary, 2 chosen
    void glass(float x, float y, float w, float h, float r, float alpha = 0.72f);         // rounded glass panel
    float keyCap(float x, float cy, const std::string& key, IDWriteTextFormat* fmt);      // returns its width
    // A label in a rounded pill centred on (cx, cy), tinted c; returns its width.
    float pill(float cx, float cy, const std::string& s, IDWriteTextFormat* fmt, D2D1_COLOR_F c, float tint = 0.16f);
    struct MenuTag {
        float x = 0.0f, y = 0.0f;
        bool ok = false;
    } menuTag_[2]; // where the stage's name tags go (screen)
    float menuCamX_ = 0.0f, menuCamY_ = 0.0f; // smooth damped mouse parallax on the main menu stage
    void drawPauseMenu(const UiSettings& settings, bool muted, bool editorTest, POINT mouse, bool netClient = false,
                       int settingsTab = 0, bool fromMainMenu = false, int rebindAction = -1, float keybindScroll = 0.0f,
                       const std::string& levelName = "", const std::string& botBrainSummary = "");
    // Character creator
    void renderCreatorScene(const FrameParams& fp);
    // A character on a studio turntable (lit backdrop, floor, contact shadow, post-processing), standing in the screen
    // column centred on freeCentreX pixels; zoom 0 frames the whole body, 1 the face. Leaves the HUD to the caller.
    void renderStudio(int slot, float yaw, float zoom, float freeCentreX, int team, const FrameParams& fp);
    void renderWeaponStudio(WeaponId w, int skin, float yaw, float freeCentreX, Team team, const FrameParams& fp);
    void renderLoadoutScene(const FrameParams& fp);
    void drawLoadoutUi(const FrameParams& fp);
    void drawSkinSwatch(int skin, float x, float y, float w, float h);
    void drawWrapEditor(const FrameParams& fp, float x, float y, float w, float bottom);
    void drawPicture(ID2D1Bitmap* bmp, float x, float y, float w, float h, bool cover);
    void loSlider(float x, float y, float w, float h, float pos, int param, POINT mouse);
    void renderOperatorScene(const FrameParams& fp);
    void drawOperatorUi(const FrameParams& fp);
    void drawCreatorUi(const FrameParams& fp);
    void crSlider(float x, float y, float w, float h, float pos, int param, POINT mouse);
    // Level editor
    void renderEditorScene(const FrameParams& fp);
    void drawEditorUi(const FrameParams& fp);
    void edgeBox(const Vec3& mn, const Vec3& mx, const Vec3& color, float thickness);
    bool worldToScreen(const Vec3& p, float& sx, float& sy) const;
    bool button(float x, float y, float w, float h, const char* label, UiAction action, POINT mouse,
                bool selected = false, bool enabled = true, IDWriteTextFormat* fmt = nullptr);

    void fillRect(float x, float y, float w, float h, D2D1_COLOR_F c);
    void fillRound(float x, float y, float w, float h, float r, D2D1_COLOR_F c);
    void strokeRound(float x, float y, float w, float h, float r, D2D1_COLOR_F c, float width = 1.0f);
    void fillGradient(float x, float y, float w, float h, D2D1_COLOR_F from, D2D1_COLOR_F to, bool vertical);
    void strokeRect(float x, float y, float w, float h, D2D1_COLOR_F c, float width = 1.0f);
    void fillCircle(float x, float y, float r, D2D1_COLOR_F c);
    void line(float x0, float y0, float x1, float y1, D2D1_COLOR_F c, float width = 1.0f);
    void text(const std::string& s, float x, float y, float w, float h, IDWriteTextFormat* fmt, D2D1_COLOR_F c,
              DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT valign = DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    void textS(const std::string& s, float x, float y, float w, float h, IDWriteTextFormat* fmt, D2D1_COLOR_F c,
               DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING);
    float textWidth(const std::string& s, IDWriteTextFormat* fmt);
    float sc(float v) const { return v * uiScale_; }

    HWND hwnd_ = nullptr;
    int width_ = 1280;
    int height_ = 720;
    float uiScale_ = 1.0f;
    float opList_[4] = {0, 0, 0, 0}; // operator list window (x, y, w, h pixels), from the last frame drawn
    float opListView_ = 400.0f;

    ID3D11Device* device_ = nullptr;
    ID3D11DeviceContext* ctx_ = nullptr;
    IDXGISwapChain* swapChain_ = nullptr;
    std::wstring shotPath_;
    bool shotDone_ = false;
    void captureIfRequested();
    bool flipModel_ = false;
    ID3D11Texture2D* backBuffer_ = nullptr;
    ID3D11RenderTargetView* backRtv_ = nullptr;
    ID3D11Texture2D* msaaColor_ = nullptr;
    ID3D11RenderTargetView* msaaRtv_ = nullptr;
    ID3D11Texture2D* depthTex_ = nullptr;
    ID3D11DepthStencilView* dsv_ = nullptr;
    UINT msaaSamples_ = 1;
    UINT msaaQuality_ = 0;
    UINT maxMsaa_ = 4;
    std::string gpuName_;
    int gpuVramMb_ = 0;
    int shadowQuality_ = 2;
    int shadowSize_ = 2048;
    int ssaoQuality_ = 1;
    bool aoFullRes_ = false;
    int anisoLevel_ = 16;
    int bloomQuality_ = 2;
    int sharpenLevel_ = 1;
    int effectsQuality_ = 2;
    void applyGraphicsSettings(const UiSettings& s);
    bool createShadowMapTargets(int size);
    void rebuildSampler(int aniso);

    ID3D11VertexShader* vs_ = nullptr;
    ID3D11VertexShader* vsSkin_ = nullptr;
    ID3D11PixelShader* ps_ = nullptr;
    ID3D11InputLayout* layout_ = nullptr;
    ID3D11InputLayout* layoutSkin_ = nullptr;
    ID3D11Buffer* boneCb_ = nullptr;
    // Characters: their own pixel shader (normal / roughness maps, skin, cloth, hair, eyes), its per-part constants
    // and bone visibility mask, and the tiling skin pore detail.
    ID3D11PixelShader* psChar_ = nullptr;
    ID3D11Buffer* charCb_ = nullptr;
    ID3D11PixelShader* psWeapon_ = nullptr;      // weapon skins (PSWeapon)
    ID3D11PixelShader* psBaked_ = nullptr;       // level models with their lighting in their textures (PSBaked)
    ID3D11VertexShader* vsLevelWind_ = nullptr;  // imported lit 3D maps: GPU hierarchical foliage wind animation (VSLevelWind)
    ID3D11PixelShader* psLevelPbr_ = nullptr;    // imported lit 3D maps: full architectural PBR + 3D irradiance probes (PSLevelPbr)
    ID3D11PixelShader* psCutoutDepth_ = nullptr; // alpha-tested depth/shadow pass for cutout foliage & fences (PSCutoutDepth)
    ID3D11Buffer* levelCb_ = nullptr;            // LevelCb (b6): imported map PBR parameters & 3D probe grid transform
    // 3D volumetric SH-L1 irradiance probe textures (R/G/B) uploaded from LightBake::probes for per-pixel imported map lighting.
    ID3D11Texture3D* probeTex_[3] = {};
    ID3D11ShaderResourceView* probeSrv_[3] = {};
    Vec3 probeOrigin_{};
    Vec3 probeInvStep_{1.0f, 1.0f, 1.0f};
    Vec3 probeInvDim_{1.0f, 1.0f, 1.0f};
    bool hasProbeVol_ = false;
    // The active level's model (GameMap::visualModel), drawn instead of its boxes; hidden in the editor (which edits
    // the boxes).
    std::vector<ModelPart> levelModel_;
    std::string levelModelPath_;
    bool levelModelHidden_ = false;
    void drawLevelModel();
    ID3D11Buffer* skinCb_ = nullptr;
    ID3D11PixelShader* partPs_ = nullptr;   // drawModelParts: pixel shader for unskinned parts instead of ps_
    int finishFilter_ = 0;                  // drawModelParts: 1 only parts that take a finish, 2 only those that keep theirs
    bool hideIronSights_ = false;           // drawModelParts: hides flip-up backup iron sights when an optic is mounted
    ID3D11Buffer* lensCb_ = nullptr;        // LensClip (b4): the viewmodel draws nothing inside the ACOG's eyepiece
    // Image wraps (the Weapons page): the player's wraps and the one being edited, with their pictures on the GPU and
    // thumbnails for the page (Direct2D bitmaps, made again after a resize).
    struct WrapGpu {
        std::string path;
        LoadedImage img;
        ID2D1Bitmap* bmp = nullptr;
    };
    const WeaponAsset* wrapAsset_ = nullptr; // the gun being drawn (its box places a wrap's picture)
    std::vector<WeaponWrap> wrapDefs_;
    std::vector<WrapGpu> wrapGpu_;
    WeaponWrap wrapEditDef_;
    WrapGpu wrapEditGpu_;
    bool wrapEditing_ = false;
    std::string wrapDir_;
    void loadWrapPicture(WrapGpu& g, const std::string& path);
    const WeaponWrap* wrapFor(int skin, const WrapGpu** gpu) const;
    float holoPx_[4] = {0, 0, 0, 0};        // holographic sight this frame: reticle centre x, y (px), fade, window half height (px)
    uint8_t dotColor_[static_cast<int>(WeaponId::Count)] = {}; // active per-gun dot colour (0 = green, 1 = red)
    bool gunReflections_ = false;           // light reflection / specular on weapons (from settings.gunReflections)
    bool pencilActive_ = false;             // per-frame gate: true only during world/editor pass on toon comic mall with Pencil Art ON
    bool realismFx_ = true;                 // photorealism pipeline enabled (from settings.realismFx)
    bool playerContrast_ = true;            // CS2 Boost Player Contrast enabled (from settings.playerContrast)
    bool realismWorld_ = false;             // per-frame gate: true only during realistic world/editor pass (never menu or comic mall)
    bool lensOn_ = false;                   // this frame aims through the ACOG: lensPx_ is its eyepiece on screen
    float lensPx_[3] = {0, 0, 0};           // centre x, y and radius in pixels
    float lensBlur_ = 0.0f;                 // 0..1: how far the view outside the eyepiece is blurred
    float vmFov_ = 0.0f;                    // the viewmodel camera's vertical field of view this frame
    ID2D1StrokeStyle* roundStroke_ = nullptr; // round caps and joins (the ACOG chevron)
    void setSkinSpace(const Mat4& world, int skin); // PSWeapon's constants for a gun drawn at `world`
    ID3D11ShaderResourceView* skinDetail_ = nullptr;
    bool shadowPass_ = false;    // drawing into the sun shadow map (no pixel shader)
    const float* boneMask_ = nullptr; // per-bone visibility for the next drawModelParts (null: all visible)
    ModelLibrary models_;
    ViewArmsPose viewArms_; // first-person arms, posed each frame
    ID3D11Buffer* cb_ = nullptr;
    ID3D11SamplerState* sampler_ = nullptr;
    ID3D11RasterizerState* rs_ = nullptr;
    ID3D11DepthStencilState* dssDefault_ = nullptr;
    ID3D11DepthStencilState* dssNoWrite_ = nullptr;
    ID3D11BlendState* bsOpaque_ = nullptr;
    ID3D11BlendState* bsAlpha_ = nullptr;
    ID3D11ShaderResourceView* textures_[TexCount]{};
    // Photo-scanned materials (textures/*.dds, built by tools/texbuild) for the first seven world textures; when a
    // set is missing the procedural texture stays and the surface is lit flat.
    static constexpr int kPbrMats = 16;
    ID3D11ShaderResourceView* matNormal_[kPbrMats]{};
    ID3D11ShaderResourceView* matRao_[kPbrMats]{};
    bool matPbr_[kPbrMats]{};
    float surface_[4]{};

    Mesh world_;
    // Level dressing (detail.h): its boxes are part of the baked world mesh; impacts snap onto their surfaces.
    std::vector<MapBox> detailBoxes_;
    Mesh cables_;
    Vec3 snapToDetail(const Vec3& p, const Vec3& n, int* mat = nullptr) const;
    // Props (props.h): one mesh per material, lit per vertex from the bake, drawn by drawWorld and into the sun's
    // shadow map. Their collision stand-ins in the map are not drawn.
    struct PropGpuVertex {
        float px, py, pz, nx, ny, nz;
        float tx, ty, tz, tw;
        float u, v;
        float r, g, b, paint;
        float lr, lg, lb, sunVis;
        float rust, ao;
    };
    Mesh props_[kPropMaterials];
    struct DynamicDrumMesh {
        int propIdx = -1;
        Vec3 basePos{};
        float yaw = 0.0f;
        Mesh meshes[kPropMaterials];
    };
    std::vector<DynamicDrumMesh> dynamicDrums_;
    std::vector<DrumState> drumVis_;
    ID3D11ShaderResourceView* propAlbedo_[kPropMaterials]{};
    ID3D11ShaderResourceView* propNormal_[kPropMaterials]{};
    ID3D11ShaderResourceView* propRao_[kPropMaterials]{};
    ID3D11VertexShader* vsProp_ = nullptr;
    ID3D11PixelShader* psProp_ = nullptr;
    ID3D11InputLayout* layoutProp_ = nullptr;
    void drawProps();
    // One placeable object (catalogue index) at world (its own frame: y up, standing on y = 0); pos for lighting / culling.
    void drawPropModelAt(int index, const Mat4& world, const Vec3& pos);
    // The prop whose collision stand-in a world point lies on (within 2 cm), if any.
    const MapProp* propAt(const Vec3& p) const;
    std::vector<WorldBatch> worldBatches_;
    // Baked lighting
    LightBake bake_;
    ID3D11Texture2D* lightmapTex_ = nullptr;
    ID3D11ShaderResourceView* lightmapSrv_ = nullptr;
    ID3D11SamplerState* linearClamp_ = nullptr;
    ID3D11VertexShader* vsWorld_ = nullptr;
    ID3D11PixelShader* psWorld_ = nullptr;
    ID3D11InputLayout* layoutWorld_ = nullptr;
    Vec3 ambCube_[6]{};
    float emissive_ = 0.0f;
    float emissiveScale_ = 1.0f; // drawModelParts: glowing parts' strength (a station's lights pulse, stutter, flash)
    std::vector<ModelPart> stationParts_, stationWreckParts_; // models\props\station (tools/stationbuild.cpp)
    // The editor's placeable objects (PropType::Model), by catalogue index, loaded the first time one is drawn.
    std::vector<std::vector<ModelPart>> propModelParts_;
    std::vector<char> propModelTried_;
    const std::vector<ModelPart>* propModelParts(int index);
    void drawModelProps();
    // Doors (PropType::Door): how far each is open (0..1, by prop index), swing direction (+1 / -1), and breached flag.
    std::vector<float> doorOpen_;
    std::vector<float> doorDir_;
    std::vector<uint8_t> doorBroken_;
    std::vector<float> boxHealthVis_;
    void updateDoors(const GameState* s, float dt);
    void drawDoors();
    void drawDestructibleBoxes();
    void drawGlassBoxes();
    bool stationLoadTried_ = false;
    float stationHitAt_[StrikeConfig::kMaxSquad * StrikeConfig::kRobotsPerMember]{}; // sim time of each station's last hit
    float unlitGain_ = 1.6f;
    // HDR + post
    ID3D11Texture2D* hdrTex_ = nullptr;
    ID3D11RenderTargetView* hdrRtv_ = nullptr;
    ID3D11ShaderResourceView* hdrSrv_ = nullptr;
    // Burned-in flashbang afterimage snapshot (captured from hdrTex_ at peak blind onset).
    ID3D11Texture2D* flashTex_ = nullptr;
    ID3D11RenderTargetView* flashRtv_ = nullptr;
    ID3D11ShaderResourceView* flashSrv_ = nullptr;
    // Picture-in-Picture (PiP) optical scope secondary zoomed render target (half-res HDR + depth).
    ID3D11Texture2D* pipTex_ = nullptr;
    ID3D11RenderTargetView* pipRtv_ = nullptr;
    ID3D11ShaderResourceView* pipSrv_ = nullptr;
    ID3D11Texture2D* pipDepthTex_ = nullptr;
    ID3D11DepthStencilView* pipDsv_ = nullptr;
    int pipW_ = 1, pipH_ = 1;
    bool pipScopes_ = false;
    bool pipEligible_ = false;
    bool pipReady_ = false;
    float pipFov_ = 0.25f;
    float flashBlind_ = 0.0f;
    float flashAfterimage_ = 0.0f;
    float flashPrevBlind_ = 0.0f;
    bool flashCapturePending_ = false;
    bool flashTexValid_ = false;
    // Dynamic sniper scope movement inaccuracy blur & optical tube sway.
    float scopeMoveBlur_ = 0.0f;
    float scopeSwayX_ = 0.0f;
    float scopeSwayY_ = 0.0f;
    static constexpr int kBloomLevels = 5;
    ID3D11Texture2D* bloomTex_[kBloomLevels]{};
    ID3D11RenderTargetView* bloomRtv_[kBloomLevels]{};
    ID3D11ShaderResourceView* bloomSrv_[kBloomLevels]{};
    int bloomW_[kBloomLevels]{}, bloomH_[kBloomLevels]{};
    ID3D11Texture2D* lumTex_ = nullptr;
    ID3D11RenderTargetView* lumRtv_ = nullptr;
    ID3D11ShaderResourceView* lumSrv_ = nullptr;
    ID3D11Texture2D* adaptTex_[2]{};
    ID3D11RenderTargetView* adaptRtv_[2]{};
    ID3D11ShaderResourceView* adaptSrv_[2]{};
    int adaptCur_ = 0;
    bool adaptReset_ = true;
    ID3D11Buffer* postCb_ = nullptr;
    ID3D11Texture2D* giTex_[2]{};
    ID3D11RenderTargetView* giRtv_[2]{};
    ID3D11ShaderResourceView* giSrv_[2]{};
    ID3D11Texture2D* giHistTex_[2]{};
    ID3D11RenderTargetView* giHistRtv_[2]{};
    ID3D11ShaderResourceView* giHistSrv_[2]{};
    ID3D11Texture2D* ssrTex_ = nullptr;
    ID3D11RenderTargetView* ssrRtv_ = nullptr;
    ID3D11ShaderResourceView* ssrSrv_ = nullptr;
    ID3D11Texture2D* ssrHistTex_[2]{};
    ID3D11RenderTargetView* ssrHistRtv_[2]{};
    ID3D11ShaderResourceView* ssrHistSrv_[2]{};
    ID3D11Texture2D* motionTex_ = nullptr;
    ID3D11RenderTargetView* motionRtv_ = nullptr;
    ID3D11ShaderResourceView* motionSrv_ = nullptr;
    ID3D11Texture2D* depthHistTex_[2]{};
    ID3D11RenderTargetView* depthHistRtv_[2]{};
    ID3D11ShaderResourceView* depthHistSrv_[2]{};
    ID3D11Texture2D* taaTex_[2]{};
    ID3D11RenderTargetView* taaRtv_[2]{};
    ID3D11ShaderResourceView* taaSrv_[2]{};
    int giW_ = 1, giH_ = 1;
    int temporalCur_ = 0;
    uint32_t temporalFrame_ = 0;
    bool temporalValid_ = false;
    bool taaJitterActive_ = false;
    Mat4 unjitProj_{};
    Mat4 unjitViewProj_{};
    Mat4 prevViewProj_{};
    Vec3 prevCamPos_{};
    ID3D11PixelShader* psMotion_ = nullptr;      // half-res camera motion vectors (RG16F/RGBA16F) + linear depth history
    ID3D11PixelShader* psGi_ = nullptr;          // half-res Screen-Space Global Illumination (temporally rotated rays)
    ID3D11PixelShader* psGiTemporal_ = nullptr;  // variance-clamped temporal SSGI accumulator
    ID3D11PixelShader* psGiBlur_ = nullptr;      // separable cross-bilateral depth-aware denoiser for SSGI
    ID3D11PixelShader* psSsr_ = nullptr;         // dedicated half-res 16-step temporally jittered SSR + binary refine
    ID3D11PixelShader* psSsrTemporal_ = nullptr; // variance-clamped temporal SSR accumulator & mirror puddle denoiser
    ID3D11PixelShader* psTaa_ = nullptr;         // full-res variance-clamped Halton-jittered Temporal Anti-Aliasing (TAA)
    ID3D11Buffer* giCb_ = nullptr;
    ID3D11PixelShader* psSky_ = nullptr; // procedural sky (sun disc, haze, clouds)
    // Particles: sprites from a generated atlas, soft where they meet geometry (the AO pass depth).
    ParticleSystem particles_;
    std::vector<Particle> frameSprites_; // drawn for one frame: smoke grenade clouds, fire flames
    std::vector<ParticleVertex> partAlphaV_, partAddV_, partFireV_;
    ID3D11ShaderResourceView* particleAtlas_ = nullptr;
    ID3D11ShaderResourceView* fireFlipSrv_ = nullptr; // 4x4 Blender Cycles volumetric fire flipbook
    ID3D11VertexShader* vsPart_ = nullptr;
    ID3D11PixelShader* psPart_ = nullptr;
    ID3D11PixelShader* psPartAdd_ = nullptr;
    ID3D11InputLayout* layoutPart_ = nullptr;
    ID3D11Buffer* partVb_ = nullptr;
    UINT partVbCap_ = 0;
    ID3D11Buffer* partCb_ = nullptr;
    uint32_t fxSeed_ = 0x2545F491u;
    bool poolSpawned_[kMaxPlayerSlots]{};
    bool fxReady() const { return psPart_ && vsPart_ && particleAtlas_; }
    void createParticleResources();
    void drawParticles();
    float fxRand();
    Vec3 fxRandDir();
    Vec3 lightAt(const Vec3& p);
    void fxImpact(const Vec3& p, const Vec3& n, bool flesh, int mat);
    void fxGlassShatter(const Vec3& hitPos, const Vec3& normal, const Vec3& shotDir);
    void fxBlood(const Vec3& hit, const Vec3& n, const Vec3& shotDir = {}, WeaponId weapon = WeaponId::M4A4,
                 int hitGroup = 1, bool isKill = false);
    // Vectorpoint vs Humanoids: a robot shutting down (an electric flash, a spray of sparks, a puff of dark smoke), and
    // its wreck smouldering afterwards (a wisp of smoke, now and then a spark popping).
    void fxMachineDeath(const Vec3& p);
    void fxSmoulder(const Vec3& p);
    float smoulder_[kMaxPlayerSlots]{}; // seconds to each wreck's next wisp
    void fxMuzzle(const Vec3& p, const Vec3& dir);
    void fxExplosion(const Vec3& p, bool big);
    void fxFlash(const Vec3& p);
    void fxFire(const Vec3& p);
    float grainSeed_ = 0.0f;
    ID3D11BlendState* bsAdd_ = nullptr;
    ID3D11BlendState* bsPremul_ = nullptr; // premultiplied emissive blend (ONE + INV_SRC_ALPHA) for Blender volumetric fire
    ID3D11VertexShader* vsFull_ = nullptr;
    ID3D11PixelShader* psBright_ = nullptr;
    ID3D11PixelShader* psDown_ = nullptr;
    ID3D11PixelShader* psUp_ = nullptr;
    ID3D11PixelShader* psLum_ = nullptr;
    ID3D11PixelShader* psAdapt_ = nullptr;
    ID3D11PixelShader* psTone_ = nullptr;
    // Screen-space ambient occlusion and contact shadows, from a single-sampled depth-only prepass.
    ID3D11Texture2D* aoDepthTex_ = nullptr;
    ID3D11DepthStencilView* aoDsv_ = nullptr;
    ID3D11ShaderResourceView* aoDepthSrv_ = nullptr;
    ID3D11Texture2D* aoTex_[2]{};
    ID3D11RenderTargetView* aoRtv_[2]{};
    ID3D11ShaderResourceView* aoSrv_[2]{};
    ID3D11Buffer* aoCb_ = nullptr;
    ID3D11PixelShader* psAo_ = nullptr;
    ID3D11PixelShader* psAoBlur_ = nullptr;
    bool aoEnabled_ = true;   // user setting
    bool aoReady_ = false;    // aoSrv_[0] holds this frame's occlusion (r) and contact shadow (g)
    bool aoUse_ = false;      // the current draws use the world camera, so they may read it
    bool depthOnly_ = false;  // inside the prepass: opaque geometry only, no pixel shader
    Mesh cube_;
    Mesh glassShard_[4]; // 4 distinct razor-sharp irregular 3D polygonal glass shard prism meshes
    Mesh sphere_;
    Mesh sky_;
    void drawSky(const Vec3& eye); // sky dome (and sun) around the camera
    Mesh rbox_;     // rounded box, -0.5..0.5
    Mesh cyl_;      // cylinder along Z, radius 0.5, length 1 (-0.5..0.5)
    Mesh beamCone_; // open-ended tapered volumetric light cone along +Z (z=0..1, r=0.045..1.0, smooth falloff)
    Mesh backdropQuad_; // camera-facing unit quad for blurred menu/studio battlefield backdrop
    LoadedImage menuBg_;
    bool menuBgTried_ = false;
    std::string menuBgLoadedPath_;
    int menuBgLoadedBlur_ = -1;
    void drawMenuBackdrop(float fov, float brightness = 0.85f, const UiSettings* settings = nullptr);
    struct PropThumbCache {
        ID2D1Bitmap* bmp = nullptr;
        bool tried = false;
    };
    std::unordered_map<std::string, PropThumbCache> propThumbs_;
    int propThumbsLoadedThisFrame_ = 0;
    ID2D1Bitmap* propThumb(const std::string& key);
    void clearPropThumbs();
    Material material_{};
    bool orangeTest_ = false;

    // Sun shadow map (2-cascade side-by-side 4096x2048 atlas: near 20m + far 96m) & dynamic local lights
    static constexpr int kMaxDynLights = 16;
    struct DynLight {
        Vec3 pos{};
        float range = 8.0f;
        Vec3 color{};
        float ttl = 0.0f;
        float maxTtl = 0.1f;
    };
    ID3D11Buffer* lightCb_ = nullptr;
    std::vector<DynLight> dynLights_;
    void addDynLight(const Vec3& pos, const Vec3& color, float range, float ttl);
    void uploadLightCb(const GameState* s, float time, float dt);

    ID3D11Texture2D* shadowTex_ = nullptr;
    // 64^3 value noise (the hash lattice of the skin shader's vnoise3), so weapon finishes take one texture read per
    // octave instead of eight hashes.
    ID3D11Texture3D* noiseTex_ = nullptr;
    ID3D11ShaderResourceView* noiseSrv_ = nullptr;
    int aoW_ = 1, aoH_ = 1; // screen-space AO and its depth prepass run at half the screen's resolution
    ID3D11DepthStencilView* shadowDsv_ = nullptr;
    ID3D11ShaderResourceView* shadowSrv_ = nullptr;
    ID3D11Texture2D* spotShadowTex_ = nullptr;
    ID3D11DepthStencilView* spotShadowDsv_ = nullptr;
    ID3D11ShaderResourceView* spotShadowSrv_ = nullptr;
    ID3D11SamplerState* shadowSampler_ = nullptr;
    ID3D11RasterizerState* rsShadow_ = nullptr;
    Mat4 lightViewProj_ = Mat4::identity();
    Mat4 lightViewProjFar_ = Mat4::identity();
    Mat4 spotViewProj_ = Mat4::identity();
    bool spotShadowReady_ = false;
    int spotShadowSize_ = 1024;
    bool shadowMapReady_ = false;
    bool useShadowMap_ = false;
    static constexpr int kShadowSize = 2048;

    Mat4 view_{};
    Mat4 proj_{};
    Mat4 viewProj_{};
    Mat4 camWorld_{};
    Vec3 camPos_{};
    Vec3 sunDir_{};
    float fixedExposure_ = 0.0f; // > 0: post-processing uses this exposure instead of adapting (character screen)
    std::vector<AlphaDraw> alphaDraws_;

    // Direct2D / DirectWrite
    ID2D1Factory* d2dFactory_ = nullptr;
    ID2D1RenderTarget* d2dRt_ = nullptr;
    ID2D1SolidColorBrush* brush_ = nullptr;
    ID2D1RadialGradientBrush* vignette_ = nullptr;
    IDWriteFactory* dwFactory_ = nullptr;
    IDWriteTextFormat* tfTiny_ = nullptr;
    IDWriteTextFormat* tfSmall_ = nullptr;
    IDWriteTextFormat* tfBody_ = nullptr;
    IDWriteTextFormat* tfMed_ = nullptr;
    IDWriteTextFormat* tfLarge_ = nullptr;
    IDWriteTextFormat* tfHuge_ = nullptr;
    IDWriteTextFormat* tfTitle_ = nullptr;
    void createTextFormats();
    void releaseTextFormats();

    // Per-frame visual state
    std::vector<TransientVfx> vfx_;
    std::vector<SettledShell> settledShells_;
    std::vector<GlassShardVfx> glassShards_;
    std::vector<SettledShard> settledShards_;
    float viewKick_ = 0.0f;
    float muzzleFlash_ = 0.0f;
    float scopeBlend_ = 0.0f;    // 0 hip fire, 1 fully inside the scope mask
    int scopeZoom_ = 1;          // last zoom step, held while blending out
    float zoomDeg_ = 90.0f;      // horizontal 4:3 degrees, eased
    float shownFov_ = 0.0f;      // vertical radians, animated
    float recoilPos_ = 0.0f;      // coupled 3-DOF viewmodel recoil: Z shoulder compression spring
    float recoilVel_ = 0.0f;
    float recoilPitch_ = 0.0f;    // muzzle pitch flip spring (peaks slightly after rearward impulse)
    float recoilPitchVel_ = 0.0f;
    float recoilRoll_ = 0.0f;     // rifling/bolt torque roll spring
    float recoilRollVel_ = 0.0f;
    float recoilCamPitch_ = 0.0f; // subtle camera percussion punch + spring settle
    float recoilCamPitchVel_ = 0.0f;
    float slide_ = 0.0f;          // pistol slide / rifle bolt reciprocation, 1 = fully back
    float slideRate_ = 11.0f;     // cycle-synced reciprocation speed (1 / seconds)
    float barrelTuck_ = 0.0f;    // 0..1: weapon pulled back/canted when barrel presses against a wall
    bool sniperBoltPending_ = false; // bolt-action casing ejected when the bolt opens, not on trigger pull
    float breathPhase_ = 0.0f;
    float breathYaw_ = 0.0f;
    float breathPitch_ = 0.0f;
    int aimViewer_ = -999;
    float hurtFlash_ = 0.0f;
    float postShock_ = 0.0f;     // chromatic shock on bullet hits & nearby explosions
    float lowHpDesat_ = 0.0f;    // peripheral desaturation when health < 35
    float sprintFov_ = 0.0f;     // smooth +4.5 deg FOV punch while sprinting
    int lightingMood_ = 0;       // 0 Daylight, 1 Golden Hour, 2 Overcast, 3 Night Ops
    int weatherMode_ = 0;        // 0 Clear, 1 Rain & Puddles, 2 Sandstorm, 3 Mist
    int mapMoodOverride_ = -1;   // per-map lighting preset active for current match (-1 = use user setting)
    int mapWeatherOverride_ = -1;// per-map weather preset active for current match (-1 = use user setting)
    // Cached 13x13 outdoor roof/floor height grid around camera for zero-cost indoor rain occlusion & ground splashes.
    float weatherGridX_ = -1e9f, weatherGridZ_ = -1e9f;
    std::string weatherGridMap_;
    float weatherRoofY_[13 * 13] = {};
    float weatherFloorY_[13 * 13] = {};
    float lightningTimer_ = 9.0f;
    float lightningFlash_ = 0.0f;
    float lightningAz_ = 0.65f;
    float pendingThunderDelay_ = -1.0f;
    float pendingThunderPower_ = 0.85f;
    bool lightningForce_ = false;
    float outdoorRainExposure_ = 0.0f; // smooth 0 indoors .. 1 outdoors in Rain (drives lens droplets & wet sheen)
    void emitWeatherParticles(float time);
    void emitAtmosphereParticles(const GameState* s, float time);
    bool flashlightOn_ = false;  // tactical weapon spotlight (T)
    bool laserOn_ = false;       // visible green laser sight (L)
    bool nvgOn_ = false;         // phosphor-green night vision goggles (N)
    float nvgBlend_ = 0.0f;      // 0..1 smooth NVG activation blend
    Vec3 spotPos_{};             // active tactical flashlight world origin
    Vec3 spotDir_{0, 0, 1};      // active tactical flashlight world direction
    bool spotActive_ = false;
    Vec3 partLightPos_{};        // brightest nearby light for volumetric smoke scattering
    float partLightRange_ = 0.0f;
    Vec3 partLightCol_{};
    float frameTime_ = 0.0f;
    float camRoll_ = 0.0f;       // smooth strafe bank + hit/landing camera roll (rad)
    float camYawRender_ = 0.0f;  // rendered camera yaw (for directional HUD damage arcs)
    float camYawPrev_ = 0.0f;
    float camPitchPrev_ = 0.0f;
    float swayYaw_ = 0.0f;       // critically damped spring-damper mouse-look weapon sway
    float swayPitch_ = 0.0f;
    float swayYawVel_ = 0.0f;
    float swayPitchVel_ = 0.0f;
    float vmAirOff_ = 0.0f;      // vertical weapon momentum on jump launch / landing
    float hitMarkerT_ = 0.0f;
    bool hitMarkerHead_ = false;
    bool hitMarkerKill_ = false;
    uint8_t hitMarkerArmor_ = 0; // 0 flesh, 1 Kevlar hit, 2 Kevlar cracked
    float hitMarkerDmg_ = 0.0f;
    float killToastT_ = 0.0f;
    float killToastMax_ = 2.0f;
    std::string killToastMain_;
    std::string killToastSub_;
    struct MedalBanner {
        MedalKind kind = MedalKind::FirstBlood;
        std::string name;
        std::string desc;
        int xp = 100;
        float ttl = 2.6f;
        float maxTtl = 2.6f;
    };
    std::vector<MedalBanner> medalQueue_;
    bool killToastHead_ = false;
    int killToastStreak_ = 1;
    float pickupToastT_ = 0.0f;
    std::string pickupToastText_;
    struct DamageArc {
        Vec3 sourcePos{};
        float ttl = 0.0f;
        float maxTtl = 1.4f;
        bool hasSource = false;
    };
    std::vector<DamageArc> dmgArcs_;
    struct CompassBlip {
        Vec3 pos{};
        float ttl = 0.0f;
        float maxTtl = 2.2f;
    };
    std::vector<CompassBlip> compassBlips_;
    struct PodiumTag {
        float x = 0.0f, y = 0.0f;
        int playerId = -1;
        int rank = 0;
        const char* award = "";
        bool ok = false;
    };
    PodiumTag podiumTags_[3]{};
    void drawCompass(const GameState& s, const Player& viewer, float camYaw);
    void drawRadialWheel(const GameState& s, const Player& local, int sector, float rx, float ry);
    void renderPodiumScene(const FrameParams& fp, const GameState& s);
    void drawMatchPodiumHud(const GameState& s, POINT mouse, bool scoreboardOpen,
                            const CareerProfile* profile = nullptr, const MatchXpSummary* matchXp = nullptr);
    void drawMatchReplayPanel(const GameState& s, POINT mouse);
    bool matchReplayOpen_ = false;
    bool matchReplayPlaying_ = true;
    bool matchReplayHeatmap_ = true;
    float matchReplayTime_ = 0.0f;
    float matchReplaySpeed_ = 2.0f;
    UiRect replayTimelineRect_{};
    float eyeHeight_ = MatchConfig::kStandEye;
    float smoothStepY_ = 0.0f;   // smooth vertical step-up offset so stairs don't snap the camera
    float landDip_ = 0.0f;       // spring-damped landing camera dip
    float landDipVel_ = 0.0f;
    float prevPosY_ = 0.0f;
    bool prevGroundedCam_ = true;
    float bobPhase_ = 0.0f;
    float bobAmount_ = 0.0f;
    float sprintBlend_ = 0.0f;    // first-person sprint pose 0..1 (eases out over kSprintOutTime)
    float tacSprintBlend_ = 0.0f; // first-person high-ready Tactical Sprint blend 0..1
    float slideBlend_ = 0.0f;     // first-person tactical slide weapon cant blend 0..1
    float drawTimer_ = 0.0f;
    int tracerCounter_ = 0;    // realistic tracer cadence (every 4th rifle/SMG round)
    // Dev frame profiler (US_GPU_PROFILE=1): GPU timestamps around the match frame's passes, read back a few frames
    // later (no stall), averaged and logged every 2 s as "Vectorpoint gpu: ...", with the CPU time render() takes.
    static constexpr int kProfFrames = 4, kProfMarks = 10;
    ID3D11Query* profDisjoint_[kProfFrames] = {};
    ID3D11Query* profStamp_[kProfFrames][kProfMarks] = {};
    const char* profName_[kProfFrames][kProfMarks] = {};
    int profCount_[kProfFrames] = {};
    bool profPending_[kProfFrames] = {};
    int profFrame_ = 0;
    int profState_ = 0; // 0 unknown, 1 on, -1 off
    double profSum_[kProfMarks] = {};
    double profCpuSec_[kProfMarks] = {}; // CPU ms per section (summed)
    long long profCpuMark_[kProfMarks] = {};
    int profCpuCount_ = 0;
    const char* profSumName_[kProfMarks] = {};
    double profCpuSum_ = 0.0, profPresentSum_ = 0.0, profWall_ = 0.0;
    int profSamples_ = 0, profCpuSamples_ = 0;
    long long profCpuStart_ = 0;
    void profBegin();
    void profMark(const char* name); // the section that ends here
    void profEnd();
    void presentFrame(); // Present with the vsync choice (US_NOVSYNC=1 or the setting: no wait for the display)
    WeaponId lastViewWeapon_ = WeaponId::None;
    int lastViewerId_ = -1;
    float knifeSwing_ = 0.0f;
    bool knifeHeavy_ = false;
    float throwAnim_ = 0.0f;
    float suppAnimT_ = 0.0f;      // 1st-person suppressor twist-on/off animation ([K])
    bool suppAnimAttach_ = true;  // true = twisting on, false = unscrewing off
    float flareAnimT_ = 0.0f;     // 1st-person road flare strike & toss animation ([H])
    float pingAnimT_ = 0.0f;      // 1st-person tactical hand point signal ([V]/MMB)
    float specYaw_ = 0.0f;
    float specPitch_ = 0.0f;
    float lastCamYaw_ = 0.0f;
    float lastCamPitch_ = 0.0f;
    float swayX_ = 0.0f;
    float swayY_ = 0.0f;
    float landKick_ = 0.0f;
    bool lastGrounded_ = true;
    int fxCounter_ = 0;

    // Per-player third-person animation state, indexed by player id.
    static constexpr int kMaxAnim = kMaxPlayerSlots;
    int playerChar_[kMaxAnim][2]{}; // ModelLibrary slot + 1 per player and team (0 = stock soldier)
    // Players outside a pass's view (the camera's, or the sun's shadow area) are not drawn in it; one that still needs
    // this frame's joints for a ragdoll is posed but not drawn. A player's skeleton is posed once per frame and reused
    // by the shadow, AO and colour passes.
    bool cullPlayer_ = false;
    std::vector<Mat4> poseCache_; // kMaxAnim * kMaxSkinBones
    int poseCacheCount_[kMaxAnim] = {};
    int poseCacheFrame_[kMaxAnim] = {};
    bool sphereInView(const Vec3& c, float r) const; // against viewProj_ (whichever pass is drawing)
    int charSlot(const Player& p) const;
    int viewArmsSlot_[2] = {-1, -1}; // ModelLibrary::addViewArms per side (-1: the player's own character's arms)
    float deathTime_[kMaxAnim]{};
    bool wasAlive_[kMaxAnim]{};
    float duckVis_[kMaxAnim]{};
    float proneVis_[kMaxAnim]{};
    float gaitPhase_[kMaxAnim]{};
    float gaitAmount_[kMaxAnim]{};
    float fireImpulse_[kMaxAnim]{}; // third-person shot punch, 1 on fire then decays
    float aimPose_[kMaxAnim]{};     // 0 ready, 1 cheek-welded on a scope
    float speedVis_[kMaxAnim]{};    // smoothed horizontal speed
    Vec3 moveDirVis_[kMaxAnim]{};   // smoothed travel direction, character space
    float hipTurn_[kMaxAnim]{};     // hips turned toward the travel (radians, + right), smoothed
    bool hipBack_[kMaxAnim]{};      // the hips line up with a backward travel (backpedalling) rather than a forward one
    float sprintVis_[kMaxAnim]{};    // smoothed sprint carry 0..1
    float tacSprintVis_[kMaxAnim]{}; // smoothed Tactical Sprint high-ready carry 0..1
    float slideVis_[kMaxAnim]{};     // smoothed tactical combat slide pose 0..1
    float airVis_[kMaxAnim]{};      // 0 grounded .. 1 airborne
    float landImpulse_[kMaxAnim]{}; // velocity-scaled spring landing shock-absorption curve
    float landPower_[kMaxAnim]{};   // peak landing impact magnitude (0..1.35)
    float landTime_[kMaxAnim]{};    // seconds since touchdown
    float peakFallVel_[kMaxAnim]{}; // peak downward speed before landing (m/s)
    float jumpLead_[kMaxAnim]{};    // +1 left knee leads jump, -1 right knee leads jump
    float stillTime_[kMaxAnim]{};   // continuous standing-still duration for clean takeoff step reset
    float exertion_[kMaxAnim]{};    // 0..1 recent sprint/combat exertion for realistic breathing cadence
    float slopePitchVis_[kMaxAnim]{}; // smoothed terrain slope pitch under character (rad)
    float turnRate_[kMaxAnim]{};    // smoothed yaw rate
    float lastYaw_[kMaxAnim]{};
    bool wasGrounded_[kMaxAnim]{};
    // Turn in place: feet stay planted at footYaw_ until the body twists far enough, then step around.
    float footYaw_[kMaxAnim]{};
    bool stepping_[kMaxAnim]{};
    float stepT_[kMaxAnim]{};       // 0..1 progress of the current step pair
    float stepFrom_[kMaxAnim]{};
    float stepTo_[kMaxAnim]{};
    bool stepLeadRight_[kMaxAnim]{};
    float turnSettle_[kMaxAnim]{};  // seconds the body has been still while the feet are twisted
    float footGroundVis_[kMaxAnim][2]{};    // smoothed terrain Y offset under left/right foot (m)
    Vec3 footNormalVis_[kMaxAnim][2]{};     // smoothed character-space ground normal under left/right foot
    Vec3 prevVel_[kMaxAnim]{};              // previous horizontal velocity for inertial lean
    bool prevVelValid_[kMaxAnim]{};
    Vec3 accelVis_[kMaxAnim]{};             // smoothed character-space horizontal acceleration (m/s^2)
    bool footPinned_[kMaxAnim][2]{};        // world-space foot pinning state (eliminates start/stop/turn micro-skate)
    Vec3 footPinWorld_[kMaxAnim][2]{};      // world XZ pin point for each foot
    float footPinBlend_[kMaxAnim][2]{};     // 0..1 smooth blend weight per foot
    int footPinFrame_[kMaxAnim]{};          // frame guard so shadow/AO passes share the same pin update
    float footPinTime_[kMaxAnim]{};         // last timestamp of pin update
    float airTime_[kMaxAnim]{};     // continuous time off the ground (ignores single-tick ground flicker)
    float dispYaw_[kMaxAnim]{};     // displayed body yaw / pitch: tick-interpolated, then lightly smoothed
    float dispPitch_[kMaxAnim]{};
    bool dispValid_[kMaxAnim]{};
    float kickVis_[kMaxAnim]{};     // recoil impulse with a short attack instead of a one-frame snap
    // Ragdolls: a dead body falls as physics, starting from its last animated pose and the killing hit.
    Ragdoll rag_[kMaxAnim];
    Vec3 ragJoints_[kMaxAnim][RjCount]{};     // world joints of the last drawn animated frame
    Vec3 ragJointsPrev_[kMaxAnim][RjCount]{}; // and of the frame before (momentum)
    int ragJointFrame_[kMaxAnim]{};
    float ragJointDt_[kMaxAnim]{};
    float ragYaw_[kMaxAnim]{};                 // model -> world placement used to draw the body
    Vec3 ragPos_[kMaxAnim]{};
    HitReaction hitReact_[kMaxAnim];           // bullet hit flinch per player
    float dogPhase_[kMaxAnim]{};               // robot dogs: trot cycle (0..1)
    float dogGait_[kMaxAnim]{};                // 0 standing .. 1 trotting
    float dogStride_[kMaxAnim]{};              // metres per cycle, signed (- backing up)
    float dogBodyVis_[kMaxAnim]{};             // shown body yaw last frame (turning in place steps the feet)
    std::vector<ModelPart> dogParts_, dogOne_;
    std::vector<std::string> dogNames_;
    int dogPart_[11];                          // dogParts_ index of body, turret, gun, then thigh / shin fl fr rl rr
    bool dogLoadTried_ = false;
    Vec3 killHitPoint_[kMaxAnim]{};            // world point the killing bullet struck (ragdoll push there)
    bool killHitValid_[kMaxAnim]{};
    float vmHurt_ = 0.0f, vmHurtSide_ = 0.0f;  // first-person flinch when the viewer is hit
    float shellLoad_ = 0.0f;                   // first-person shotgun loading: 0 hand on the pump .. 1 loading shells
    WeaponId reloadWeapon_ = WeaponId::None;   // weapon the reload pose was last drawn for
    Vec3 killPush_[kMaxAnim]{};                // velocity from the hit that killed the player
    bool killHead_[kMaxAnim]{};
    bool killPending_[kMaxAnim]{};
    int frameIndex_ = 1;
    float frameDt_ = 1.0f / 60.0f;
    void startRagdoll(const Player& p);
    bool drawRagdollPlayer(const Player& p, int id);

    std::vector<UiRect> clickTargets_;
    UiRect keybindListRect_{};
    float keybindMaxScroll_ = 0.0f;
    const KeyBinds* activeBinds_ = nullptr;
    bool gamepadActive_ = false;
    bool gamepadConnected_ = false;
    bool maskLegsOnly_ = false;
    float fpLegsMask_[kMaxSkinBones] = {};
    float barrelHeat_ = 0.0f;
    float barrelSmokeCd_ = 0.0f;
    float grenadePinBlend_ = 0.0f;  // smooth pin-pull viewmodel anticipation when holding throw button
    bool grenadeHoldL_ = false;
    bool grenadeHoldR_ = false;
    bool prevReloadMagSeated_ = false;
    float prevReloadLeft_ = 0.0f;
    struct ShellClinkEvt {
        Vec3 pos{};
        int surface = 0;
        bool shotgun = false;
    };
    std::vector<ShellClinkEvt> pendingShellClinks_;
    float nearMissT_ = 0.0f;
    float nearMissSide_ = 0.0f;
    static constexpr int kPerfHist = 96;
    float frameMsHist_[kPerfHist]{};
    int frameMsHead_ = 0;
    int frameMsCount_ = 0;
    int drawCalls_ = 0;
    int lastDrawCalls_ = 0;
    const ModularLoadout* frameMod_[2] = {nullptr, nullptr};
    const ModularLoadout* activeMod_ = nullptr;
    int activeModSlot_ = -1;
};

} // namespace us
