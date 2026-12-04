#pragma once
#include "weapons.h"
#include <array>
#include <cstdint>
#include <string>

namespace us {

enum class MedalKind : uint8_t {
    FirstBlood = 0,
    DoubleKill,
    TripleKill,
    Headhunter,
    Longshot,
    StreakStopper,
    Breacher,
    Clutch,
    Count
};

struct MedalInfo {
    const char* name;
    const char* desc;
    int xp;
};

inline constexpr int kMedalCount = static_cast<int>(MedalKind::Count);
inline constexpr int kMilitaryRankCount = 25;

const MedalInfo& medalInfo(MedalKind m);
const char* militaryRankName(int rankIdx);
int xpThresholdForRank(int rankIdx); // cumulative XP required to reach rankIdx (0..24)

// Weapon mastery tier from cumulative career kills with that firearm.
// 0 = Factory (<10), 1 = Bronze (10+), 2 = Silver (30+), 3 = Gold (75+), 4 = Obsidian (150+)
int weaponMasteryTier(int kills);
const char* weaponMasteryName(int tier);
int weaponMasteryNextTarget(int kills);

struct WeaponMastery {
    int kills = 0;
    int headshots = 0;
};

struct MatchXpSummary {
    int matchXp = 0;
    int killsXp = 0;
    int medalsXp = 0;
    int winXp = 0;
    int prevRank = 0;
    int newRank = 0;
    int medalCounts[kMedalCount]{};
    bool committed = false;

    void reset(int startRank) {
        *this = {};
        prevRank = newRank = startRank;
    }
};

struct CareerProfile {
    int totalXp = 0;
    int kills = 0;
    int deaths = 0;
    int assists = 0;
    int headshots = 0;
    int matchesPlayed = 0;
    int wins = 0;
    float longestKillM = 0.0f;
    int medalCounts[kMedalCount]{};
    WeaponMastery weapons[static_cast<int>(WeaponId::Count)]{};

    int rankIndex() const;       // 0..24
    const char* rankName() const { return militaryRankName(rankIndex()); }
    float rankProgress() const;  // 0..1 progress within current rank
    int xpToNextRank() const;    // remaining XP to next rank (0 at max rank)
    float kdRatio() const { return deaths > 0 ? float(kills) / float(deaths) : float(kills); }

    int recordKill(WeaponId w, bool headshot, float distM, MatchXpSummary* summary = nullptr);
    int awardMedal(MedalKind m, MatchXpSummary* summary = nullptr);
    int recordMatchEnd(bool won, bool draw, int scorePoints, MatchXpSummary* summary = nullptr);

    bool save(const std::string& path) const;
    bool load(const std::string& path);
};

} // namespace us
