#pragma once

#include <Windows.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <string>

namespace us {

enum class BindAction : int {
    // Movement
    MoveForward = 0,
    MoveBack,
    MoveLeft,
    MoveRight,
    Jump,
    Crouch,
    Prone,
    Sprint,
    // Combat & Leaning
    Fire,
    Aim,
    Reload,
    LeanLeft,
    LeanRight,
    Use,
    QuickSwitch,
    DropWeapon,
    Inspect,
    // Tactical Gear & Interface
    Flashlight,
    Laser,
    NightVision,
    Ping,
    Loadout,
    Scoreboard,
    LightingMood,
    Weather,
    // Weapon Slots
    Slot1,
    Slot2,
    Slot3,
    Slot4,
    Slot5,
    Count
};

constexpr int kBindCount = static_cast<int>(BindAction::Count);

struct BindMeta {
    BindAction action;
    const char* id;
    const char* label;
    const char* group;
    int defaultVk;
};

inline constexpr BindMeta kBindMeta[kBindCount] = {
    {BindAction::MoveForward,  "move_forward",  "Move Forward",         "MOVEMENT",          'W'},
    {BindAction::MoveBack,     "move_back",     "Move Backward",        "MOVEMENT",          'S'},
    {BindAction::MoveLeft,     "move_left",     "Move Left",            "MOVEMENT",          'A'},
    {BindAction::MoveRight,    "move_right",    "Move Right",           "MOVEMENT",          'D'},
    {BindAction::Jump,         "jump",          "Jump / Mantle",        "MOVEMENT",          VK_SPACE},
    {BindAction::Crouch,       "crouch",        "Crouch",               "MOVEMENT",          VK_CONTROL},
    {BindAction::Prone,        "prone",         "Prone / Lay Down",     "MOVEMENT",          'X'},
    {BindAction::Sprint,       "sprint",        "Sprint",               "MOVEMENT",          VK_SHIFT},

    {BindAction::Fire,         "fire",          "Fire",                 "COMBAT & LEANING",  VK_LBUTTON},
    {BindAction::Aim,          "aim",           "Aim / Scope",          "COMBAT & LEANING",  VK_RBUTTON},
    {BindAction::Reload,       "reload",        "Reload",               "COMBAT & LEANING",  'R'},
    {BindAction::LeanLeft,     "lean_left",     "Lean Left",            "COMBAT & LEANING",  'Z'},
    {BindAction::LeanRight,    "lean_right",    "Lean Right",           "COMBAT & LEANING",  'C'},
    {BindAction::Use,          "use",           "Use / Plant / Defuse", "COMBAT & LEANING",  'E'},
    {BindAction::QuickSwitch,  "quick_switch",  "Last Weapon",          "COMBAT & LEANING",  'Q'},
    {BindAction::DropWeapon,   "drop",          "Drop Weapon",          "COMBAT & LEANING",  'G'},
    {BindAction::Inspect,      "inspect",       "Inspect Weapon",       "COMBAT & LEANING",  'F'},

    {BindAction::Flashlight,   "flashlight",    "Flashlight",           "TACTICAL & UI",     'T'},
    {BindAction::Laser,        "laser",         "Laser Sight",          "TACTICAL & UI",     'L'},
    {BindAction::NightVision,  "nvg",           "Night Vision (NVG)",   "TACTICAL & UI",     'N'},
    {BindAction::Ping,         "ping",          "Tactical Ping",        "TACTICAL & UI",     'V'},
    {BindAction::Loadout,      "loadout",       "Weapons / Buy Menu",   "TACTICAL & UI",     'B'},
    {BindAction::Scoreboard,   "scoreboard",    "Leaderboard",          "TACTICAL & UI",     VK_TAB},
    {BindAction::LightingMood, "lighting_mood", "Cycle Lighting Mood",  "TACTICAL & UI",     VK_F8},
    {BindAction::Weather,      "weather",       "Cycle Weather",        "TACTICAL & UI",     VK_F9},

    {BindAction::Slot1,        "slot_1",        "Primary Rifle",        "WEAPON SLOTS",      '1'},
    {BindAction::Slot2,        "slot_2",        "Secondary Pistol",     "WEAPON SLOTS",      '2'},
    {BindAction::Slot3,        "slot_3",        "Tactical Knife",       "WEAPON SLOTS",      '3'},
    {BindAction::Slot4,        "slot_4",        "Grenades",             "WEAPON SLOTS",      '4'},
    {BindAction::Slot5,        "slot_5",        "C4 Bomb",              "WEAPON SLOTS",      '5'},
};

inline bool isBindableKey(int vk) {
    if (vk <= 0 || vk >= 255) return false;
    if (vk == VK_ESCAPE || vk == VK_F11 || vk == VK_LWIN || vk == VK_RWIN || vk == VK_APPS || vk == VK_SNAPSHOT) return false;
    if (vk == VK_LBUTTON || vk == VK_RBUTTON || vk == VK_MBUTTON || vk == VK_XBUTTON1 || vk == VK_XBUTTON2) return true;
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) return true;
    if (vk >= VK_F1 && vk <= VK_F12) return true;
    if (vk >= VK_NUMPAD0 && vk <= VK_DIVIDE) return true;
    if (vk >= VK_PRIOR && vk <= VK_DOWN) return true;
    if (vk == VK_SPACE || vk == VK_TAB || vk == VK_RETURN || vk == VK_BACK || vk == VK_SHIFT || vk == VK_CONTROL ||
        vk == VK_MENU || vk == VK_CAPITAL || vk == VK_INSERT || vk == VK_DELETE)
        return true;
    if (vk >= VK_OEM_1 && vk <= VK_OEM_7) return true;
    return false;
}

inline std::string keyName(int vk) {
    if (vk >= 'A' && vk <= 'Z') return std::string(1, static_cast<char>(vk));
    if (vk >= '0' && vk <= '9') return std::string(1, static_cast<char>(vk));
    if (vk >= VK_F1 && vk <= VK_F12) return "F" + std::to_string(vk - VK_F1 + 1);
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return "NUM " + std::to_string(vk - VK_NUMPAD0);
    switch (vk) {
    case VK_LBUTTON:  return "LMB";
    case VK_RBUTTON:  return "RMB";
    case VK_MBUTTON:  return "MMB";
    case VK_XBUTTON1: return "MOUSE4";
    case VK_XBUTTON2: return "MOUSE5";
    case VK_SPACE:    return "SPACE";
    case VK_SHIFT:    return "SHIFT";
    case VK_CONTROL:  return "CTRL";
    case VK_MENU:     return "ALT";
    case VK_TAB:      return "TAB";
    case VK_CAPITAL:  return "CAPS";
    case VK_RETURN:   return "ENTER";
    case VK_BACK:     return "BKSP";
    case VK_INSERT:   return "INS";
    case VK_DELETE:   return "DEL";
    case VK_HOME:     return "HOME";
    case VK_END:      return "END";
    case VK_PRIOR:    return "PGUP";
    case VK_NEXT:     return "PGDN";
    case VK_LEFT:     return "LEFT";
    case VK_RIGHT:    return "RIGHT";
    case VK_UP:       return "UP";
    case VK_DOWN:     return "DOWN";
    case VK_MULTIPLY: return "NUM *";
    case VK_ADD:      return "NUM +";
    case VK_SUBTRACT: return "NUM -";
    case VK_DECIMAL:  return "NUM .";
    case VK_DIVIDE:   return "NUM /";
    case VK_OEM_1:      return ";";
    case VK_OEM_PLUS:   return "=";
    case VK_OEM_COMMA:  return ",";
    case VK_OEM_MINUS:  return "-";
    case VK_OEM_PERIOD: return ".";
    case VK_OEM_2:      return "/";
    case VK_OEM_3:      return "`";
    case VK_OEM_4:      return "[";
    case VK_OEM_5:      return "\\";
    case VK_OEM_6:      return "]";
    case VK_OEM_7:      return "'";
    default: {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "KEY %d", vk);
        return buf;
    }
    }
}

struct KeyBinds {
    std::array<int, kBindCount> keys{};

    KeyBinds() { resetDefaults(); }

    void resetDefaults() {
        for (int i = 0; i < kBindCount; ++i) keys[i] = kBindMeta[i].defaultVk;
    }

    int key(BindAction a) const {
        const int idx = static_cast<int>(a);
        return (idx >= 0 && idx < kBindCount) ? keys[idx] : 0;
    }

    bool isBound(int vk) const {
        for (int k : keys)
            if (k == vk) return true;
        return false;
    }

    static int findById(const std::string& id) {
        for (int i = 0; i < kBindCount; ++i)
            if (id == kBindMeta[i].id) return i;
        return -1;
    }

    // Rebinds an action; if another action already uses `vk`, swaps their keys cleanly so nothing becomes unbound.
    bool setKey(BindAction a, int vk) {
        const int idx = static_cast<int>(a);
        if (idx < 0 || idx >= kBindCount || !isBindableKey(vk)) return false;
        const int prev = keys[idx];
        if (prev == vk) return true;
        for (int i = 0; i < kBindCount; ++i) {
            if (i != idx && keys[i] == vk) {
                keys[i] = prev;
                break;
            }
        }
        keys[idx] = vk;
        return true;
    }

    bool setById(const std::string& id, int vk) {
        const int idx = findById(id);
        return idx >= 0 && setKey(static_cast<BindAction>(idx), vk);
    }
};

} // namespace us
