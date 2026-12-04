#include "profile.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>

namespace us {

namespace {
constexpr MedalInfo kMedals[kMedalCount] = {
    {"FIRST BLOOD",    "First elimination of the round",   150},
    {"DOUBLE KILL",    "Two rapid eliminations",           200},
    {"TRIPLE KILL",    "Three rapid eliminations",         350},
    {"HEADHUNTER",     "Precision headshot elimination",   100},
    {"LONGSHOT",       "Elimination beyond 32 metres",     150},
    {"STREAK STOPPER", "Ended an enemy killstreak",        200},
    {"BREACHER",       "Destructive breach or explosion",  100},
    {"CLUTCH",         "Elimination as last survivor",     250},
};

constexpr const char* kRankNames[kMilitaryRankCount] = {
    "Private",
    "Private First Class",
    "Corporal",
    "Sergeant",
    "Staff Sergeant",
    "Gunnery Sergeant",
    "Master Sergeant",
    "First Sergeant",
    "Sergeant Major",
    "Warrant Officer",
    "Second Lieutenant",
    "First Lieutenant",
    "Captain",
    "Major",
    "Lieutenant Colonel",
    "Colonel",
    "Brigadier General",
    "Major General",
    "Lieutenant General",
    "General",
    "Shadow Operator",
    "Vanguard Commander",
    "Apex Specialist",
    "Ghost Marshal",
    "Vectorpoint Legend",
};
} // namespace

const MedalInfo& medalInfo(MedalKind m) {
    const int idx = std::clamp(static_cast<int>(m), 0, kMedalCount - 1);
    return kMedals[idx];
}

const char* militaryRankName(int rankIdx) {
    return kRankNames[std::clamp(rankIdx, 0, kMilitaryRankCount - 1)];
}

int xpThresholdForRank(int rankIdx) {
    const int r = std::clamp(rankIdx, 0, kMilitaryRankCount - 1);
    // Smooth progression: Rank 2 at 500 XP, Rank 5 at 2,800 XP, Rank 13 (Captain) at 17,400 XP, Rank 25 at 72,000 XP.
    return r * 400 + r * r * 110;
}

int weaponMasteryTier(int kills) {
    if (kills >= 150) return 4; // Obsidian
    if (kills >= 75) return 3;  // Gold
    if (kills >= 30) return 2;  // Silver
    if (kills >= 10) return 1;  // Bronze
    return 0;                   // Factory
}

const char* weaponMasteryName(int tier) {
    switch (std::clamp(tier, 0, 4)) {
    case 1: return "BRONZE";
    case 2: return "SILVER";
    case 3: return "GOLD";
    case 4: return "OBSIDIAN";
    default: return "STANDARD";
    }
}

int weaponMasteryNextTarget(int kills) {
    if (kills < 10) return 10;
    if (kills < 30) return 30;
    if (kills < 75) return 75;
    if (kills < 150) return 150;
    return 150;
}

int CareerProfile::rankIndex() const {
    int r = 0;
    for (int i = 1; i < kMilitaryRankCount; ++i) {
        if (totalXp >= xpThresholdForRank(i)) r = i;
        else break;
    }
    return r;
}

float CareerProfile::rankProgress() const {
    const int r = rankIndex();
    if (r >= kMilitaryRankCount - 1) return 1.0f;
    const int lo = xpThresholdForRank(r);
    const int hi = xpThresholdForRank(r + 1);
    return std::clamp(float(totalXp - lo) / float(std::max(1, hi - lo)), 0.0f, 1.0f);
}

int CareerProfile::xpToNextRank() const {
    const int r = rankIndex();
    if (r >= kMilitaryRankCount - 1) return 0;
    return std::max(0, xpThresholdForRank(r + 1) - totalXp);
}

int CareerProfile::recordKill(WeaponId w, bool headshot, float distM, MatchXpSummary* summary) {
    ++kills;
    if (headshot) ++headshots;
    if (distM > longestKillM) longestKillM = distM;
    const int wi = static_cast<int>(w);
    if (wi >= 0 && wi < static_cast<int>(WeaponId::Count)) {
        weapons[wi].kills += 1;
        if (headshot) weapons[wi].headshots += 1;
    }
    const int xp = 100 + (headshot ? 35 : 0);
    totalXp += xp;
    if (summary) {
        summary->killsXp += xp;
        summary->matchXp += xp;
        summary->newRank = rankIndex();
    }
    return xp;
}

int CareerProfile::awardMedal(MedalKind m, MatchXpSummary* summary) {
    const int idx = std::clamp(static_cast<int>(m), 0, kMedalCount - 1);
    medalCounts[idx] += 1;
    const int xp = kMedals[idx].xp;
    totalXp += xp;
    if (summary) {
        summary->medalCounts[idx] += 1;
        summary->medalsXp += xp;
        summary->matchXp += xp;
        summary->newRank = rankIndex();
    }
    return xp;
}

int CareerProfile::recordMatchEnd(bool won, bool draw, int scorePoints, MatchXpSummary* summary) {
    ++matchesPlayed;
    if (won && !draw) ++wins;
    const int xp = (won && !draw ? 500 : (draw ? 300 : 200)) + std::clamp(scorePoints * 15, 0, 600);
    totalXp += xp;
    if (summary) {
        summary->winXp += xp;
        summary->matchXp += xp;
        summary->newRank = rankIndex();
        summary->committed = true;
    }
    return xp;
}

bool CareerProfile::save(const std::string& path) const {
    std::ofstream f(path, std::ios::trunc);
    if (!f) return false;
    f << "# Vectorpoint career profile\n";
    f << "xp " << totalXp << "\n";
    f << "kills " << kills << "\n";
    f << "deaths " << deaths << "\n";
    f << "assists " << assists << "\n";
    f << "headshots " << headshots << "\n";
    f << "matches " << matchesPlayed << "\n";
    f << "wins " << wins << "\n";
    f << "longest_kill " << longestKillM << "\n";
    for (int i = 0; i < kMedalCount; ++i) {
        if (medalCounts[i] > 0) f << "medal " << i << " " << medalCounts[i] << "\n";
    }
    for (int i = 0; i < static_cast<int>(WeaponId::Count); ++i) {
        if (weapons[i].kills > 0 || weapons[i].headshots > 0) {
            f << "weapon " << i << " " << weapons[i].kills << " " << weapons[i].headshots << "\n";
        }
    }
    return true;
}

bool CareerProfile::load(const std::string& path) {
    std::ifstream f(path);
    if (!f) return false;
    *this = {};
    std::string line;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream ss(line);
        std::string key;
        ss >> key;
        if (key == "xp") ss >> totalXp;
        else if (key == "kills") ss >> kills;
        else if (key == "deaths") ss >> deaths;
        else if (key == "assists") ss >> assists;
        else if (key == "headshots") ss >> headshots;
        else if (key == "matches") ss >> matchesPlayed;
        else if (key == "wins") ss >> wins;
        else if (key == "longest_kill") ss >> longestKillM;
        else if (key == "medal") {
            int idx = -1, cnt = 0;
            if ((ss >> idx >> cnt) && idx >= 0 && idx < kMedalCount) medalCounts[idx] = std::max(0, cnt);
        } else if (key == "weapon") {
            int wid = -1, k = 0, hs = 0;
            if ((ss >> wid >> k >> hs) && wid >= 0 && wid < static_cast<int>(WeaponId::Count)) {
                weapons[wid].kills = std::max(0, k);
                weapons[wid].headshots = std::max(0, hs);
            }
        }
    }
    totalXp = std::max(0, totalXp);
    return true;
}

} // namespace us
