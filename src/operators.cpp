#include "operators.h"
#include "level.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <fstream>
#include <iterator>
#include <sstream>

namespace us {

namespace {

// The game's human soldiers (models\characters\soldiers), split into Team A (Strike Company & Recon Platoon) and
// Team B (Special Actions Group & Mountain Detachment). All 12 operators are playable human soldiers.
const OperatorDef kT[] = {
    // Strike company
    {"Dune", "Desert infantry",
     "Tan desert camouflage, goggles on the helmet and a loaded chest rig. At home where the sand meets the city.",
     "desert\\desert.gltf", "STRIKE COMPANY"},
    {"Sapper", "Combat engineer",
     "Olive fatigues and a plate carrier hung with tools and cutters. Clears the obstacles and builds the charges.",
     "engineer\\engineer.gltf", "STRIKE COMPANY"},
    {"Medic", "Combat medic",
     "An olive uniform, a medic's chest rig and a pack full of dressings. Keeps the squad on its feet.",
     "medic\\medic.gltf", "STRIKE COMPANY"},
    // Recon platoon
    {"Marksman", "Recon sniper",
     "A ghillie hood and shaggy camouflage over a plate carrier. Waits for hours for the one shot that matters.",
     "sniper\\sniper.gltf", "RECON PLATOON"},
    {"Ghost", "Recon scout",
     "Draped in a leafy ghillie suit with the face masked. Unseen in the scrub until it is far too late.",
     "ghillie\\ghillie.gltf", "RECON PLATOON"},
    // Customize Character
    {"Nomad", "Customize Character",
     "Fully customizable Special Forces operator: swap 12 camos, helmets, NVGs, masks, eyewear, armor, chest rigs, packs and comms live.",
     "elite_a\\elite_a.gltf", "CUSTOMIZE CHARACTER", true},
};

const OperatorDef kCT[] = {
    // Special actions group
    {"Shadow", "Night operations",
     "All black: a helmet with a night-vision mount, a slick plate carrier and gloves. Owns the dark.",
     "nightops\\nightops.gltf", "SPECIAL ACTIONS GROUP"},
    {"Vanguard", "Assault trooper",
     "Multicam, a plate carrier and a helmet with goggles. First through the breach, every time.",
     "armor\\armor.gltf", "SPECIAL ACTIONS GROUP"},
    {"Bulwark", "Heavy support",
     "Ballistic plates on the arms, legs and chest under a visored helmet. Holds the line so the others can move.",
     "support\\support.gltf", "SPECIAL ACTIONS GROUP"},
    {"Titan", "Exoskeleton trooper",
     "Powered black armour from helmet to boots. Carries what no one else can, and walks through what stops them.",
     "exo\\exo.gltf", "SPECIAL ACTIONS GROUP"},
    // Mountain detachment
    {"Frost", "Arctic warfare",
     "White winter camouflage, a padded jacket, goggles and a face mask. Fights on where others freeze.",
     "arctic\\arctic.gltf", "MOUNTAIN DETACHMENT"},
    // Customize Character
    {"Specter", "Customize Character",
     "Fully customizable tactical operator: swap 12 camos, helmets, NVGs, masks, eyewear, armor, chest rigs, packs and comms live.",
     "elite_b\\elite_b.gltf", "CUSTOMIZE CHARACTER", true},
};

const OperatorDef* roster(Team side) { return side == Team::T ? kT : kCT; }

int clampIndex(Team side, int i) { return std::clamp(i, 0, operatorCount(side) - 1); }

} // namespace

int operatorCount(Team side) {
    return side == Team::T ? static_cast<int>(std::size(kT)) : static_cast<int>(std::size(kCT));
}

const OperatorDef& operatorDef(Team side, int index) { return roster(side)[clampIndex(side, index)]; }

std::string operatorKey(const OperatorDef& d) {
    std::string f = d.file;
    size_t slash = f.find_last_of("\\/");
    if (slash != std::string::npos) f = f.substr(slash + 1);
    size_t dot = f.find_last_of('.');
    if (dot != std::string::npos) f = f.substr(0, dot);
    return f;
}

int findOperator(Team side, const std::string& key) {
    for (int i = 0; i < operatorCount(side); ++i)
        if (_stricmp(operatorKey(roster(side)[i]).c_str(), key.c_str()) == 0) return i;
    return -1;
}

std::vector<std::string> operatorFiles() {
    std::vector<std::string> out;
    for (Team t : {Team::T, Team::CT})
        for (int i = 0; i < operatorCount(t); ++i) out.push_back(roster(t)[i].file);
    return out;
}

std::vector<std::pair<Team, int>> pickRandomMatchOperators(int playerCount, uint32_t seed) {
    std::vector<std::pair<Team, int>> out;
    if (playerCount <= 0) return out;
    std::vector<std::pair<Team, int>> deck;
    deck.reserve(static_cast<size_t>(totalOperatorCount()));
    for (Team t : {Team::T, Team::CT}) {
        for (int i = 0; i < operatorCount(t); ++i) deck.push_back({t, i});
    }
    if (deck.empty()) return out;
    uint32_t x = seed ? seed : 0x9E3779B9u;
    auto next = [&]() {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        return x;
    };
    auto shuffleDeck = [&]() {
        for (size_t i = deck.size(); i > 1; --i) std::swap(deck[i - 1], deck[next() % i]);
    };
    out.reserve(static_cast<size_t>(playerCount));
    size_t cursor = deck.size();
    for (int p = 0; p < playerCount; ++p) {
        if (cursor >= deck.size()) {
            shuffleDeck();
            cursor = 0;
        }
        out.push_back(deck[cursor++]);
    }
    return out;
}

float operatorRowTop(Team side, int index) {
    index = clampIndex(side, index);
    float y = 0.0f;
    const char* faction = nullptr;
    for (int i = 0; i <= index; ++i) {
        if (!faction || std::strcmp(faction, roster(side)[i].faction) != 0) {
            faction = roster(side)[i].faction;
            y += kOpListHeader;
        }
        if (i < index) y += kOpListRow + kOpListGap;
    }
    return y;
}

float operatorListHeight(Team side) { return operatorRowTop(side, operatorCount(side) - 1) + kOpListRow; }

ModularLoadout ModularLoadout::defaultFor(Team side) {
    ModularLoadout m;
    if (side == Team::T) {
        // Multicam Special Forces preset
        m.slot[0] = 0; // Multicam
        m.slot[1] = 1; // Ops-Core Helmet
        m.slot[2] = 1; // Dual NVG Up
        m.slot[3] = 2; // Half Mask
        m.slot[4] = 1; // Tactical Goggles
        m.slot[5] = 0; // Plate Carrier
        m.slot[6] = 0; // Full Assault Rig
        m.slot[7] = 1; // Assault Pack
        m.slot[8] = 0; // Tactical Headset
        m.slot[9] = 0; // Full Tactical
    } else {
        // Black Ops Night Spec preset
        m.slot[0] = 1; // Black Ops
        m.slot[1] = 2; // Recon Helmet
        m.slot[2] = 4; // Quad GPNVG Down
        m.slot[3] = 3; // Balaclava
        m.slot[4] = 0; // None (clean under Quad NVG)
        m.slot[5] = 1; // Heavy Armor
        m.slot[6] = 0; // Full Assault Rig
        m.slot[7] = 0; // None
        m.slot[8] = 1; // Helmet Comms
        m.slot[9] = 0; // Full Tactical
    }
    return m;
}

bool ModularLoadout::operator==(const ModularLoadout& o) const {
    return std::memcmp(slot, o.slot, sizeof(slot)) == 0;
}

const char* modSlotLabel(ModSlot s) {
    static const char* kLabels[kModSlotCount] = {
        "Camo", "Headgear", "NVG", "Face / Mask", "Eyewear",
        "Armor", "Chest Rig", "Backpack", "Comms", "Lower Gear"
    };
    const int i = std::clamp(static_cast<int>(s), 0, kModSlotCount - 1);
    return kLabels[i];
}

int modOptionCount(ModSlot s) {
    static const int kCounts[kModSlotCount] = {12, 6, 5, 6, 3, 3, 3, 3, 3, 3};
    const int i = std::clamp(static_cast<int>(s), 0, kModSlotCount - 1);
    return kCounts[i];
}

const char* modOptionName(ModSlot s, int option) {
    static const char* kCamo[] = {"Multicam", "Black Ops", "Night Multicam", "Desert Digital", "Arid Multicam", "Sandstorm",
                                  "Woodland", "Flecktarn", "Forest EMR", "Arctic Snow", "Urban Digital", "Ranger Green"};
    static const char* kHeadgear[] = {"None", "Ops-Core Helmet", "Recon Helmet", "Tactical Cap", "Boonie Hat", "Beanie"};
    static const char* kNvg[] = {"None", "Dual NVG Up", "Dual NVG Down", "Quad GPNVG Up", "Quad GPNVG Down"};
    static const char* kFace[] = {"Open Face", "Beard", "Half Mask", "Balaclava", "Neck Gaiter", "Gas Mask"};
    static const char* kEyewear[] = {"None", "Tactical Goggles", "Ballistic Glasses"};
    static const char* kArmor[] = {"Plate Carrier", "Heavy Armor", "Light Recon"};
    static const char* kRig[] = {"Full Assault", "Rifleman", "Clean Vest"};
    static const char* kPack[] = {"None", "Assault Pack", "Heavy Pack"};
    static const char* kComms[] = {"Headset", "Helmet Comms", "None"};
    static const char* kLower[] = {"Full Tactical", "Pads & Holster", "Light"};
    static const char* const* kTables[kModSlotCount] = {kCamo, kHeadgear, kNvg, kFace, kEyewear, kArmor, kRig, kPack, kComms, kLower};
    const int si = std::clamp(static_cast<int>(s), 0, kModSlotCount - 1);
    const int n = modOptionCount(s);
    const int oi = std::clamp(option, 0, n - 1);
    return kTables[si][oi];
}

void cycleModOption(ModularLoadout& m, ModSlot s, int dir) {
    const int si = std::clamp(static_cast<int>(s), 0, kModSlotCount - 1);
    const int n = modOptionCount(s);
    m.slot[si] = static_cast<uint8_t>((static_cast<int>(m.slot[si]) + (dir >= 0 ? 1 : n - 1)) % n);
}

void randomizeModLoadout(ModularLoadout& m, uint32_t seed) {
    uint32_t x = seed ? seed : 0x9E3779B9u;
    auto next = [&]() {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        return x;
    };
    for (int i = 0; i < kModSlotCount; ++i) {
        const int n = modOptionCount(static_cast<ModSlot>(i));
        m.slot[i] = static_cast<uint8_t>(next() % static_cast<uint32_t>(n));
    }
    // Only attach NVGs when wearing a helmet.
    if (m.slot[static_cast<int>(ModSlot::Headgear)] != 1 && m.slot[static_cast<int>(ModSlot::Headgear)] != 2)
        m.slot[static_cast<int>(ModSlot::Nvg)] = 0;
}

void OperatorChoice::set(Team t, int index) { pick[sideIndex(t)] = clampIndex(t, index); }

std::string OperatorChoice::defaultPath() { return levelsDirectory() + "..\\operators.txt"; }

bool OperatorChoice::load(const std::string& path) {
    std::ifstream f(path);
    if (!f) return false;
    std::string line;
    bool named[2] = {false, false};
    int carried[2] = {-1, -1};
    while (std::getline(f, line)) {
        std::istringstream in(line);
        std::string key, sideName;
        if (!(in >> key >> sideName)) continue;
        Team side;
        if (sideName == "T") side = Team::T;
        else if (sideName == "CT") side = Team::CT;
        else continue;
        if (key == "modular") {
            ModularLoadout& m = modular[sideIndex(side)];
            for (int i = 0; i < kModSlotCount; ++i) {
                int v = 0;
                if (!(in >> v)) break;
                m.slot[i] = static_cast<uint8_t>(std::clamp(v, 0, modOptionCount(static_cast<ModSlot>(i)) - 1));
            }
            continue;
        }
        std::string value;
        if (key != "operator" || !(in >> value)) continue;
        // Picks are saved by model name; one that is no longer on the roster (older files named other models, or
        // saved an index) leaves the side's first operator. One now on the other side's roster (files from before the
        // sides became Vectorpoint and the Humanoids) moves across unless that side names its own.
        const Team other = side == Team::T ? Team::CT : Team::T;
        if (int index = findOperator(side, value); index >= 0) set(side, index), named[sideIndex(side)] = true;
        else if (int moved = findOperator(other, value); moved >= 0) carried[sideIndex(other)] = moved;
    }
    for (Team t : {Team::T, Team::CT})
        if (!named[sideIndex(t)] && carried[sideIndex(t)] >= 0) set(t, carried[sideIndex(t)]);
    return true;
}

bool OperatorChoice::save(const std::string& path) const {
    std::ofstream f(path, std::ios::trunc);
    if (!f) return false;
    f << "# Vectorpoint operators (written by the game's operator screen)\n";
    f << "operator T " << operatorKey(operatorDef(Team::T, pick[0])) << "\n";
    f << "operator CT " << operatorKey(operatorDef(Team::CT, pick[1])) << "\n";
    for (int s = 0; s < 2; ++s) {
        f << "modular " << (s == 0 ? "T" : "CT");
        for (int i = 0; i < kModSlotCount; ++i) f << " " << static_cast<int>(modular[s].slot[i]);
        f << "\n";
    }
    return static_cast<bool>(f);
}

int OperatorScreen::shownSlot() const {
    const std::vector<int>& s = slot[sideIndex(side)];
    return shown >= 0 && shown < static_cast<int>(s.size()) ? s[shown] : kMissing;
}

void OperatorScreen::scrollBy(float units) {
    float most = std::max(0.0f, operatorListHeight(side) - listView);
    scrollTarget = std::clamp(scrollTarget + units, 0.0f, most);
}

void OperatorScreen::scrollToShown() {
    float top = operatorRowTop(side, shown);
    // Show the faction's header with its first operator.
    if (shown == 0 || std::strcmp(operatorDef(side, shown - 1).faction, operatorDef(side, shown).faction) != 0) top -= kOpListHeader;
    float bottom = operatorRowTop(side, shown) + kOpListRow;
    float most = std::max(0.0f, operatorListHeight(side) - listView);
    if (top < scrollTarget) scrollTarget = top;
    else if (bottom > scrollTarget + listView) scrollTarget = bottom - listView;
    scrollTarget = std::clamp(scrollTarget, 0.0f, most);
}

void OperatorScreen::update(float dt) {
    if (autoTurn) {
        swayT += dt;
        yaw = 0.15f + 0.45f * std::sin(swayT * 0.45f);
    }
    zoom += (zoomTarget - zoom) * (1.0f - std::exp(-dt * 6.0f));
    scrollTarget = std::clamp(scrollTarget, 0.0f, std::max(0.0f, operatorListHeight(side) - listView));
    scroll += (scrollTarget - scroll) * (1.0f - std::exp(-dt * 14.0f));
    if (std::fabs(scrollTarget - scroll) < 0.25f) scroll = scrollTarget;
}

} // namespace us
