#pragma once
// Character creator: the player's saved characters (profiles), which one each team uses, and the editing state
// of the creator screen (tabs, sliders, choices, preview camera). No rendering here; Renderer::renderCreatorScene
// draws it and main.cpp feeds it input.
#include "human.h"
#include "weapons.h"
#include <cstdint>
#include <string>
#include <vector>

namespace us {

struct CharacterProfile {
    std::string name;
    HumanLook look;
};

enum class CrTab : int { Body, Build, Face, Features, Looks, Count };
enum class CrChoice : int { Skin, Eyes, Eyebrows, Hair, Outfit, Shoes, Count };

// One slider on a tab: a body value (macro >= 0) or a shape modifier.
struct CrSliderDef {
    const char* label;
    int macro;            // 0 sex, 1 age, 2 muscle, 3 weight, 4 height, 5 proportions, 6..8 ancestry; -1 = modifier
    const char* modifier; // MakeHuman modifier name when macro < 0
    bool oneSided;        // modifier runs 0..1 (head-oval, ...) instead of -1..1
};

class CharacterCreator {
public:
    static constexpr int kMaxProfiles = 10;
    static constexpr size_t kMaxName = 24;

    // Sets the asset library (for choices and random looks) and makes two starting characters if there are none.
    void setLibrary(const HumanLibrary* lib);
    const HumanLibrary* library() const { return lib_; }

    // characters.txt in the project folder (next to levels\).
    static std::string defaultPath();
    bool load(const std::string& path);
    bool save(const std::string& path) const;

    // Profiles
    int count() const { return static_cast<int>(profiles_.size()); }
    const CharacterProfile& profile(int i) const { return profiles_[static_cast<size_t>(i)]; }
    int current() const { return current_; }
    void select(int i);
    void addNew(uint32_t seed);
    void duplicate();
    void remove();
    int teamProfile(Team t) const { return t == Team::T ? teamT_ : teamCT_; }
    void setTeamProfile(Team t, int i);
    // In matches: true = the player plays as their characters and bots are random people; false = stock soldiers.
    bool useCustom() const { return useCustom_; }
    void setUseCustom(bool on) { useCustom_ = on; }

    // Editing the current profile
    const HumanLook& look() const { return profiles_[static_cast<size_t>(current_)].look; }
    CrTab tab() const { return tab_; }
    void setTab(CrTab t);
    static const std::vector<CrSliderDef>& sliders(CrTab tab);
    float sliderPos(CrTab tab, int i) const;          // handle position on the track, 0..1
    void setSliderPos(CrTab tab, int i, float t);     // t = track position 0..1
    std::string sliderText(CrTab tab, int i) const;   // value shown next to the slider
    void cycle(CrChoice c, int dir);
    std::string choiceText(CrChoice c) const;
    // Team gear: item 0 helmet, 1 vest, 2 gloves, 3 knee pads, 4 belt; team 0 = T, 1 = CT.
    static constexpr int kGearItems = 5;
    static const char* gearItemName(int item);
    bool gearOn(int team, int item) const;
    void toggleGear(int team, int item);
    int previewTeam = 0; // which side's gear the preview wears
    void randomize(uint32_t seed);
    void reset(); // average body and face for the current sex, keeping skin, hair and clothes
    // Bumps on every change to the current look (and on selecting another profile); the preview rebuilds when
    // it moves.
    uint32_t revision() const { return revision_; }
    // The built body's real height (metres), filled in by whoever builds the preview.
    float shownHeight = 0.0f;

    // Preview camera: turntable yaw and zoom (0 whole body .. 1 face).
    float yaw = 0.35f;
    float zoom = 0.0f;
    float zoomTarget = 0.0f;
    bool autoTurn = true;
    float yawGoal = -1.0f; // >= 0: turn to face this way (face tabs), < 0: free
    void update(float dt);

    // Renaming the current profile by typing.
    bool renaming() const { return renaming_; }
    const std::string& renameText() const { return renameText_; }
    void startRename();
    void charInput(wchar_t c);
    void endRename(bool keep);

    // Friendly names for asset ids.
    static std::string skinLabel(const std::string& id);
    static std::string hairLabel(const std::string& id);
    static std::string clothesLabel(const std::string& id);

private:
    HumanLook& editLook() { return profiles_[static_cast<size_t>(current_)].look; }
    void changed() { ++revision_; }
    std::vector<std::string> outfits() const;
    std::vector<std::string> shoes() const;

    const HumanLibrary* lib_ = nullptr;
    std::vector<CharacterProfile> profiles_;
    int current_ = 0;
    int teamT_ = 0, teamCT_ = 0;
    bool useCustom_ = false;
    CrTab tab_ = CrTab::Body;
    uint32_t revision_ = 1;
    bool renaming_ = false;
    std::string renameText_;
};

} // namespace us
