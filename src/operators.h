#pragma once
// The operators players choose from: the game's soldier models (models\characters\soldiers), grouped by faction, each
// with a name, a role and a short dossier; and the player's pick for each side (operators.txt in the project folder,
// next to levels\). Models load on demand (ModelLibrary::addCharacterFiles) - when the operator screen shows one, and
// at match start for whoever wears it.
#include "weapons.h"
#include <string>
#include <vector>

namespace us {

struct OperatorDef {
    const char* name;    // "Recon"
    const char* role;    // one line under the name
    const char* about;   // the dossier
    const char* file;    // character glTF, relative to the character folder
    const char* faction; // the group it is listed under
};

inline int sideIndex(Team t) { return t == Team::T ? 0 : 1; }

int operatorCount(Team side);
const OperatorDef& operatorDef(Team side, int index); // index 0 .. operatorCount-1 (clamped)
std::string operatorKey(const OperatorDef& d);        // the model's file name without folder or extension
int findOperator(Team side, const std::string& key);  // by operatorKey, -1 if not on that side
std::vector<std::string> operatorFiles();             // all of them: the T side's, then the CT side's

// The operator list's layout in UI units (before scaling): a header above each faction, then its operators' rows.
constexpr float kOpListHeader = 40.0f, kOpListRow = 62.0f, kOpListGap = 6.0f;
float operatorRowTop(Team side, int index); // top of the operator's row, from the top of the list
float operatorListHeight(Team side);

struct OperatorChoice {
    int pick[2] = {0, 0}; // chosen operator per side: [0] T, [1] CT
    int forSide(Team t) const { return pick[sideIndex(t)]; }
    void set(Team t, int index);

    static std::string defaultPath();
    bool load(const std::string& path); // picks are saved by operatorKey (unknown names keep the first operator)
    bool save(const std::string& path) const;
};

// The operator screen's state (main.cpp owns it, the renderer draws it).
struct OperatorScreen {
    static constexpr int kNotLoaded = -1, kMissing = -2;
    Team side = Team::T;                 // which side's operators are listed
    int shown = 0;                       // the one in the preview (index on that side)
    std::vector<int> slot[2];            // ModelLibrary slot of each operator ([0] T, [1] CT), or kNotLoaded / kMissing
    std::vector<int> recent;             // operators loaded for the screen, most recently shown last (side * 1000 + index)
    const OperatorChoice* choice = nullptr;
    float yaw = 0.35f;                   // turntable
    bool autoTurn = true;                // sway gently to and fro facing the camera until the player turns it
    float swayT = 0.0f;
    float zoom = 0.0f, zoomTarget = 0.0f; // 0 whole body .. 1 face
    float scroll = 0.0f, scrollTarget = 0.0f; // the list's scroll offset (UI units)
    float listView = 400.0f;             // visible height of the list (UI units; the renderer reports it)
    int loadWait = 0;                    // frames the shown operator has waited to load (one frame shows "loading")
    OperatorScreen() {
        for (Team t : {Team::T, Team::CT}) slot[sideIndex(t)].assign(operatorCount(t), kNotLoaded);
    }
    int shownSlot() const;
    void scrollBy(float units);
    void scrollToShown(); // brings the shown operator's row into view
    void update(float dt);
};

} // namespace us
