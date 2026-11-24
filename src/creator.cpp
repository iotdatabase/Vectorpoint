// Character creator state and the characters.txt file.
#include "creator.h"
#include "level.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace us {

namespace {

float clamp01(float v) { return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.5f; }

// Macro track ranges: age covers 25..70 years, height a real adult range (MakeHuman's slider goes far wider).
constexpr float kAgeLo = 0.5f, kAgeSpan = 0.35f;
constexpr float kHeightLo = 0.30f, kHeightSpan = 0.42f;

float* macroField(HumanLook& L, int m) {
    switch (m) {
    case 0: return &L.gender;
    case 1: return &L.age;
    case 2: return &L.muscle;
    case 3: return &L.weight;
    case 4: return &L.height;
    case 5: return &L.proportions;
    case 6: return &L.african;
    case 7: return &L.asian;
    case 8: return &L.caucasian;
    default: return nullptr;
    }
}

float modifierValue(const HumanLook& L, const char* name) {
    for (const auto& kv : L.shape)
        if (kv.first == name) return kv.second;
    return 0.0f;
}

void setModifier(HumanLook& L, const char* name, float v) {
    for (size_t i = 0; i < L.shape.size(); ++i)
        if (L.shape[i].first == name) {
            if (std::fabs(v) < 0.005f) L.shape.erase(L.shape.begin() + static_cast<long>(i));
            else L.shape[i].second = v;
            return;
        }
    if (std::fabs(v) >= 0.005f) L.shape.push_back({name, v});
}

bool isShoes(const std::string& id) { return id.rfind("shoes", 0) == 0; }
bool isHat(const std::string& id) { return id.find("fedora") != std::string::npos; }

template <class T> int indexOf(const std::vector<T>& v, const T& x) {
    auto it = std::find(v.begin(), v.end(), x);
    return it == v.end() ? -1 : static_cast<int>(it - v.begin());
}

std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

} // namespace

// ---- Slider tables ----------------------------------------------------------------------------------------------

const std::vector<CrSliderDef>& CharacterCreator::sliders(CrTab tab) {
    static const std::vector<CrSliderDef> body = {
        {"Sex", 0, "", false},         {"Age", 1, "", false},   {"Muscle", 2, "", false},
        {"Weight", 3, "", false},      {"Height", 4, "", false}, {"Proportions", 5, "", false},
        {"African", 6, "", false},     {"Asian", 7, "", false},  {"European", 8, "", false},
    };
    static const std::vector<CrSliderDef> build = {
        {"Shoulders", -1, "measure-shoulder-dist-decr-incr", false}, {"Chest", -1, "torso-muscle-pectoral-decr-incr", false},
        {"V shape", -1, "torso-vshape-decr-incr", false},            {"Waist", -1, "measure-waist-circ-decr-incr", false},
        {"Belly", -1, "stomach-pregnant-decr-incr", false},          {"Hips", -1, "hip-scale-horiz-decr-incr", false},
        {"Neck", -1, "measure-neck-circ-decr-incr", false},          {"Upper arms", -1, "upperarm-muscle-decr-incr", false},
        {"Forearms", -1, "lowerarm-muscle-decr-incr", false},        {"Thighs", -1, "upperleg-muscle-decr-incr", false},
        {"Calves", -1, "lowerleg-muscle-decr-incr", false},
    };
    static const std::vector<CrSliderDef> face = {
        {"Head width", -1, "head-scale-horiz-decr-incr", false}, {"Head length", -1, "head-scale-vert-decr-incr", false},
        {"Fullness", -1, "head-fat-decr-incr", false},           {"Oval", -1, "head-oval", true},
        {"Square", -1, "head-square", true},                     {"Round", -1, "head-round", true},
        {"Forehead", -1, "forehead-scale-vert-decr-incr", false}, {"Brow height", -1, "eyebrows-trans-down-up", false},
        {"Cheekbones", -1, "cheek-bones-decr-incr", false},      {"Cheeks", -1, "cheek-volume-decr-incr", false},
        {"Jaw", -1, "chin-bones-decr-incr", false},              {"Chin width", -1, "chin-width-decr-incr", false},
        {"Chin height", -1, "chin-height-decr-incr", false},     {"Chin forward", -1, "chin-prominent-decr-incr", false},
        {"Face age", -1, "head-age-decr-incr", false},
    };
    static const std::vector<CrSliderDef> features = {
        {"Eye size", -1, "eye-scale-decr-incr", false},           {"Eye height", -1, "eye-trans-down-up", false},
        {"Eye spacing", -1, "eye-trans-in-out", false},           {"Eye tilt", -1, "eye-corner1-down-up", false},
        {"Eyelids", -1, "eye-eyefold-down-up", false},            {"Eye bags", -1, "eye-bag-decr-incr", false},
        {"Nose width", -1, "nose-scale-horiz-decr-incr", false},  {"Nose length", -1, "nose-scale-vert-decr-incr", false},
        {"Nose depth", -1, "nose-scale-depth-decr-incr", false},  {"Nose hump", -1, "nose-hump-decr-incr", false},
        {"Nose tip", -1, "nose-point-down-up", false},            {"Mouth width", -1, "mouth-scale-horiz-decr-incr", false},
        {"Upper lip", -1, "mouth-upperlip-volume-decr-incr", false}, {"Lower lip", -1, "mouth-lowerlip-volume-decr-incr", false},
        {"Mouth corners", -1, "mouth-angles-down-up", false},     {"Ear size", -1, "ear-scale-decr-incr", false},
        {"Ears out", -1, "ear-flap-decr-incr", false},
    };
    static const std::vector<CrSliderDef> none;
    switch (tab) {
    case CrTab::Body: return body;
    case CrTab::Build: return build;
    case CrTab::Face: return face;
    case CrTab::Features: return features;
    default: return none;
    }
}

// ---- Profiles ---------------------------------------------------------------------------------------------------

void CharacterCreator::setLibrary(const HumanLibrary* lib) {
    lib_ = lib;
    if (profiles_.empty() && lib_) {
        profiles_.push_back({"Character 1", lib_->randomLook(0xC0FFEEu, true)});
        profiles_.push_back({"Character 2", lib_->randomLook(0xBADA55u, false)});
        teamT_ = 0;
        teamCT_ = 1;
        current_ = 0;
        useCustom_ = true;
        changed();
    }
}

void CharacterCreator::select(int i) {
    if (i < 0 || i >= count() || i == current_) return;
    endRename(true);
    current_ = i;
    if (teamT_ == i) previewTeam = 0;
    else if (teamCT_ == i) previewTeam = 1;
    changed();
}

void CharacterCreator::addNew(uint32_t seed) {
    if (count() >= kMaxProfiles) return;
    endRename(true);
    HumanLook L = lib_ ? lib_->randomLook(seed, (seed & 1u) != 0) : HumanLook{};
    char name[32];
    std::snprintf(name, sizeof(name), "Character %d", count() + 1);
    profiles_.push_back({name, L});
    current_ = count() - 1;
    changed();
}

void CharacterCreator::duplicate() {
    if (count() >= kMaxProfiles || profiles_.empty()) return;
    endRename(true);
    CharacterProfile p = profiles_[static_cast<size_t>(current_)];
    p.name = p.name.substr(0, kMaxName - 5) + " copy";
    profiles_.push_back(p);
    current_ = count() - 1;
    changed();
}

void CharacterCreator::remove() {
    if (count() <= 1) return;
    endRename(false);
    int gone = current_;
    profiles_.erase(profiles_.begin() + gone);
    auto fix = [&](int& t) {
        if (t == gone) t = 0;
        else if (t > gone) --t;
    };
    fix(teamT_);
    fix(teamCT_);
    current_ = std::min(gone, count() - 1);
    changed();
}

void CharacterCreator::setTeamProfile(Team t, int i) {
    if (i < 0 || i >= count()) return;
    (t == Team::T ? teamT_ : teamCT_) = i;
}

// ---- Editing ----------------------------------------------------------------------------------------------------

void CharacterCreator::setTab(CrTab t) {
    if (static_cast<int>(t) < 0 || t >= CrTab::Count) return;
    tab_ = t;
    // Face work wants the camera on the face.
    if (t == CrTab::Face || t == CrTab::Features) {
        zoomTarget = 1.0f;
        autoTurn = false;
        yawGoal = 0.35f; // a three-quarter view of the face
    } else if (t == CrTab::Body || t == CrTab::Build) {
        zoomTarget = 0.0f;
        yawGoal = -1.0f;
        autoTurn = true;
    }
}

float CharacterCreator::sliderPos(CrTab tab, int i) const {
    const auto& defs = sliders(tab);
    if (i < 0 || i >= static_cast<int>(defs.size()) || profiles_.empty()) return 0.5f;
    const CrSliderDef& d = defs[static_cast<size_t>(i)];
    const HumanLook& L = look();
    if (d.macro >= 0) {
        float v = *macroField(const_cast<HumanLook&>(L), d.macro);
        if (d.macro == 1) return clamp01((v - kAgeLo) / kAgeSpan);
        if (d.macro == 4) return clamp01((v - kHeightLo) / kHeightSpan);
        return clamp01(v);
    }
    float v = modifierValue(L, d.modifier);
    return d.oneSided ? clamp01(v) : clamp01((v + 1.0f) * 0.5f);
}

void CharacterCreator::setSliderPos(CrTab tab, int i, float t) {
    const auto& defs = sliders(tab);
    if (i < 0 || i >= static_cast<int>(defs.size()) || profiles_.empty()) return;
    const CrSliderDef& d = defs[static_cast<size_t>(i)];
    t = clamp01(t);
    HumanLook& L = editLook();
    if (d.macro >= 0) {
        float v = t;
        if (d.macro == 1) v = kAgeLo + t * kAgeSpan;
        if (d.macro == 4) v = kHeightLo + t * kHeightSpan;
        float* f = macroField(L, d.macro);
        if (*f == v) return;
        *f = v;
        if (d.macro >= 6 && L.african + L.asian + L.caucasian < 0.01f) *f = 0.01f; // never all zero
    } else {
        float v = d.oneSided ? t : t * 2.0f - 1.0f;
        if (std::fabs(v) < 0.03f) v = 0.0f; // snap to neutral around the middle
        if (modifierValue(L, d.modifier) == v) return;
        setModifier(L, d.modifier, v);
    }
    changed();
}

std::string CharacterCreator::sliderText(CrTab tab, int i) const {
    const auto& defs = sliders(tab);
    if (i < 0 || i >= static_cast<int>(defs.size()) || profiles_.empty()) return {};
    const CrSliderDef& d = defs[static_cast<size_t>(i)];
    const HumanLook& L = look();
    char buf[32];
    if (d.macro == 0) return L.gender < 0.5f ? (L.gender < 0.15f ? "Female" : "Mostly female")
                                             : (L.gender > 0.85f ? "Male" : "Mostly male");
    if (d.macro == 1) {
        std::snprintf(buf, sizeof(buf), "%d years", static_cast<int>(std::lround(kHumanYearsAt(L.age))));
        return buf;
    }
    if (d.macro == 4) {
        if (shownHeight <= 0.0f) return "";
        std::snprintf(buf, sizeof(buf), "%.2f m", shownHeight);
        return buf;
    }
    if (d.macro >= 6) {
        float sum = std::max(0.01f, L.african + L.asian + L.caucasian);
        float v = *macroField(const_cast<HumanLook&>(L), d.macro);
        std::snprintf(buf, sizeof(buf), "%d%%", static_cast<int>(std::lround(100.0f * v / sum)));
        return buf;
    }
    if (d.macro >= 0) {
        std::snprintf(buf, sizeof(buf), "%d%%", static_cast<int>(std::lround(100.0f * sliderPos(tab, i))));
        return buf;
    }
    float v = modifierValue(L, d.modifier);
    if (d.oneSided) std::snprintf(buf, sizeof(buf), "%d%%", static_cast<int>(std::lround(100.0f * v)));
    else if (v == 0.0f) std::snprintf(buf, sizeof(buf), "0");
    else std::snprintf(buf, sizeof(buf), "%+d", static_cast<int>(std::lround(100.0f * v)));
    return buf;
}

std::vector<std::string> CharacterCreator::outfits() const {
    std::vector<std::string> out;
    if (!lib_) return out;
    for (const std::string& c : lib_->assets("clothes"))
        if (!isShoes(c) && !isHat(c)) out.push_back(c);
    return out;
}

std::vector<std::string> CharacterCreator::shoes() const {
    std::vector<std::string> out;
    if (!lib_) return out;
    for (const std::string& c : lib_->assets("clothes"))
        if (isShoes(c)) out.push_back(c);
    return out;
}

void CharacterCreator::cycle(CrChoice c, int dir) {
    if (!lib_ || profiles_.empty()) return;
    HumanLook& L = editLook();
    auto step = [&](const std::vector<std::string>& opts, const std::string& cur) -> std::string {
        if (opts.empty()) return cur;
        int n = static_cast<int>(opts.size());
        int i = indexOf(opts, cur);
        i = i < 0 ? (dir > 0 ? 0 : n - 1) : (i + (dir > 0 ? 1 : -1) + n) % n;
        return opts[static_cast<size_t>(i)];
    };
    std::string outfit, shoe;
    for (const std::string& cl : L.clothes) {
        if (isShoes(cl)) shoe = cl;
        else if (!isHat(cl)) outfit = cl;
    }
    switch (c) {
    case CrChoice::Skin: {
        std::vector<std::string> skins;
        for (const std::string& s : lib_->skins())
            if (s.find("toon") == std::string::npos && s.find("special") == std::string::npos) skins.push_back(s);
        L.skin = step(skins, L.skin);
        break;
    }
    case CrChoice::Eyes: L.eyes = step(lib_->eyeColours(), L.eyes); break;
    case CrChoice::Eyebrows: L.eyebrows = step(lib_->assets("eyebrows"), L.eyebrows); break;
    case CrChoice::Hair: {
        std::vector<std::string> hair = lib_->assets("hair");
        hair.insert(hair.begin(), std::string()); // shaved
        L.hair = step(hair, L.hair);
        break;
    }
    case CrChoice::Outfit: outfit = step(outfits(), outfit); break;
    case CrChoice::Shoes: shoe = step(shoes(), shoe); break;
    default: return;
    }
    if (c == CrChoice::Outfit || c == CrChoice::Shoes) {
        L.clothes.clear();
        if (!outfit.empty()) L.clothes.push_back(outfit);
        if (!shoe.empty()) L.clothes.push_back(shoe);
    }
    changed();
}

std::string CharacterCreator::choiceText(CrChoice c) const {
    if (profiles_.empty()) return {};
    const HumanLook& L = look();
    switch (c) {
    case CrChoice::Skin: return skinLabel(L.skin);
    case CrChoice::Eyes: {
        std::string e = L.eyes;
        if (!e.empty()) e[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(e[0])));
        if (e == "Brownlight") e = "Light brown";
        if (e == "Bluegreen") e = "Blue-green";
        if (e == "Deepblue") e = "Deep blue";
        if (e == "Lightblue") e = "Light blue";
        return e;
    }
    case CrChoice::Eyebrows: {
        std::string b = L.eyebrows;
        size_t k = b.find_first_of("0123456789");
        return k == std::string::npos ? b : "Style " + std::to_string(std::atoi(b.c_str() + k));
    }
    case CrChoice::Hair: return hairLabel(L.hair);
    case CrChoice::Outfit:
        for (const std::string& cl : L.clothes)
            if (!isShoes(cl) && !isHat(cl)) return clothesLabel(cl);
        return "None";
    case CrChoice::Shoes:
        for (const std::string& cl : L.clothes)
            if (isShoes(cl)) return clothesLabel(cl);
        return "Barefoot";
    default: return {};
    }
}

const char* CharacterCreator::gearItemName(int item) {
    static const char* names[kGearItems] = {"HELMET", "VEST", "GLOVES", "KNEES", "BELT"};
    return item >= 0 && item < kGearItems ? names[item] : "";
}

static bool* gearField(HumanGear& g, int item) {
    switch (item) {
    case 0: return &g.helmet;
    case 1: return &g.vest;
    case 2: return &g.gloves;
    case 3: return &g.kneePads;
    case 4: return &g.belt;
    default: return nullptr;
    }
}

bool CharacterCreator::gearOn(int team, int item) const {
    if (profiles_.empty() || team < 0 || team > 1) return false;
    bool* f = gearField(const_cast<HumanLook&>(look()).gear[team], item);
    return f && *f;
}

void CharacterCreator::toggleGear(int team, int item) {
    if (profiles_.empty() || team < 0 || team > 1) return;
    bool* f = gearField(editLook().gear[team], item);
    if (!f) return;
    *f = !*f;
    previewTeam = team;
    changed();
}

void CharacterCreator::randomize(uint32_t seed) {
    if (!lib_ || profiles_.empty()) return;
    editLook() = lib_->randomLook(seed, (seed & 1u) != 0);
    changed();
}

void CharacterCreator::reset() {
    if (profiles_.empty()) return;
    HumanLook& L = editLook();
    L.age = 0.56f;
    L.muscle = 0.5f;
    L.weight = 0.5f;
    L.height = 0.5f;
    L.proportions = 0.5f;
    L.shape.clear();
    changed();
}

void CharacterCreator::update(float dt) {
    if (autoTurn) yaw = std::fmod(yaw + dt * 0.30f, 6.2831853f);
    if (yawGoal >= 0.0f) {
        float d = std::remainder(yawGoal - yaw, 6.2831853f);
        yaw += d * (1.0f - std::exp(-dt * 5.0f));
    }
    zoom += (zoomTarget - zoom) * (1.0f - std::exp(-dt * 6.0f));
}

// ---- Renaming ---------------------------------------------------------------------------------------------------

void CharacterCreator::startRename() {
    if (profiles_.empty()) return;
    renaming_ = true;
    renameText_ = profiles_[static_cast<size_t>(current_)].name;
}

void CharacterCreator::charInput(wchar_t c) {
    if (!renaming_) return;
    if (c == 8) {
        if (!renameText_.empty()) renameText_.pop_back();
    } else if (c == 13) {
        endRename(true);
    } else if (c == 27) {
        endRename(false);
    } else if (c >= 32 && c < 127 && renameText_.size() < kMaxName) {
        renameText_.push_back(static_cast<char>(c));
    }
}

void CharacterCreator::endRename(bool keep) {
    if (!renaming_) return;
    renaming_ = false;
    std::string n = trim(renameText_);
    if (keep && !n.empty() && !profiles_.empty()) profiles_[static_cast<size_t>(current_)].name = n;
}

// ---- Labels -----------------------------------------------------------------------------------------------------

std::string CharacterCreator::skinLabel(const std::string& id) {
    std::string age = id.rfind("young", 0) == 0 ? "Young" : id.rfind("middleage", 0) == 0 ? "Middle-aged"
                                                          : id.rfind("old", 0) == 0     ? "Old"
                                                                                        : "";
    // ("caucasian" contains "asian", so it is tested first)
    std::string anc = id.find("caucasian") != std::string::npos ? "European"
                      : id.find("african") != std::string::npos ? "African"
                      : id.find("asian") != std::string::npos   ? "Asian"
                                                                : "";
    std::string sex = id.find("female") != std::string::npos ? "female" : id.find("male") != std::string::npos ? "male" : "";
    if (age.empty() || anc.empty()) return id;
    std::string s = age + " " + anc + " " + sex;
    if (!id.empty() && id.back() == '2') s += " B";
    return s;
}

std::string CharacterCreator::hairLabel(const std::string& id) {
    if (id.empty()) return "Shaved";
    static const std::pair<const char*, const char*> names[] = {
        {"short01", "Short 1"}, {"short02", "Short 2"}, {"short03", "Short 3"}, {"short04", "Short 4"},
        {"afro01", "Afro"},     {"bob01", "Bob 1"},     {"bob02", "Bob 2"},     {"braid01", "Braid"},
        {"long01", "Long"},     {"ponytail01", "Ponytail"},
    };
    for (const auto& n : names)
        if (id == n.first) return n.second;
    return id;
}

std::string CharacterCreator::clothesLabel(const std::string& id) {
    static const std::pair<const char*, const char*> names[] = {
        {"male_casualsuit01", "Denim shirt, jeans"},     {"male_casualsuit02", "Long-sleeve top, jeans"},
        {"male_casualsuit03", "Striped shirt, jeans"},   {"male_casualsuit04", "T-shirt, jeans"},
        {"male_casualsuit05", "Field jacket, jeans"},    {"male_casualsuit06", "White T-shirt, jeans"},
        {"male_elegantsuit01", "Dark suit"},             {"male_worksuit01", "Work overalls"},
        {"female_casualsuit01", "T-shirt, jeans (W)"},    {"female_casualsuit02", "T-shirt, shorts (W)"},
        {"female_elegantsuit01", "Blouse, skirt (W)"},    {"female_sportsuit01", "Sports top, leggings (W)"},
        {"shoes01", "Brown leather shoes"},              {"shoes02", "Trail trainers"},
        {"shoes03", "Black boots"},                      {"shoes04", "Black shoes"},
        {"shoes05", "White trainers"},                   {"shoes06", "Navy trainers"},
    };
    for (const auto& n : names)
        if (id == n.first) return n.second;
    return id;
}

// ---- File -------------------------------------------------------------------------------------------------------

std::string CharacterCreator::defaultPath() { return levelsDirectory() + "..\\characters.txt"; }

bool CharacterCreator::save(const std::string& path) const {
    std::ofstream f(path, std::ios::trunc);
    if (!f) return false;
    f << "# Vectorpoint characters (written by the game's character screen)\n";
    f << "custom " << (useCustom_ ? 1 : 0) << "\n";
    f << "team T " << teamT_ << "\n";
    f << "team CT " << teamCT_ << "\n";
    char buf[160];
    for (const CharacterProfile& p : profiles_) {
        const HumanLook& L = p.look;
        f << "\ncharacter " << p.name << "\n";
        std::snprintf(buf, sizeof(buf), "body %.4f %.4f %.4f %.4f %.4f %.4f\n", L.gender, L.age, L.muscle, L.weight, L.height,
                      L.proportions);
        f << buf;
        std::snprintf(buf, sizeof(buf), "ancestry %.4f %.4f %.4f\n", L.african, L.asian, L.caucasian);
        f << buf;
        f << "skin " << L.skin << "\n";
        f << "eyes " << L.eyes << "\n";
        f << "eyebrows " << L.eyebrows << "\n";
        f << "eyelashes " << L.eyelashes << "\n";
        f << "hair " << (L.hair.empty() ? "-" : L.hair) << "\n";
        f << "clothes";
        for (const std::string& c : L.clothes) f << " " << c;
        f << "\n";
        for (int t = 0; t < 2; ++t) {
            const HumanGear& g = L.gear[t];
            f << "gear " << (t == 0 ? "T" : "CT") << " " << g.helmet << " " << g.vest << " " << g.gloves << " " << g.kneePads << " "
              << g.belt << "\n";
        }
        for (const auto& kv : L.shape) {
            std::snprintf(buf, sizeof(buf), "shape %s %.4f\n", kv.first.c_str(), kv.second);
            f << buf;
        }
        f << "end\n";
    }
    return static_cast<bool>(f);
}

bool CharacterCreator::load(const std::string& path) {
    std::ifstream f(path);
    if (!f) return false;
    std::vector<CharacterProfile> list;
    int teamT = 0, teamCT = 0;
    bool custom = useCustom_;
    CharacterProfile* cur = nullptr;
    std::string line;
    bool first = true;
    while (std::getline(f, line)) {
        if (first && line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF &&
            static_cast<unsigned char>(line[1]) == 0xBB && static_cast<unsigned char>(line[2]) == 0xBF)
            line.erase(0, 3); // UTF-8 byte order mark (Notepad adds one)
        first = false;
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        std::istringstream in(line);
        std::string key;
        in >> key;
        if (key == "character") {
            if (static_cast<int>(list.size()) >= kMaxProfiles) break;
            list.push_back({});
            cur = &list.back();
            cur->look = HumanLook{};
            cur->look.shape.clear();
            cur->look.clothes.clear();
            std::string name = trim(line.substr(9));
            cur->name = name.empty() ? "Character" : name.substr(0, kMaxName);
        } else if (key == "custom") {
            int v = 0;
            if (in >> v) custom = v != 0;
        } else if (key == "team") {
            std::string t;
            int i = 0;
            if (in >> t >> i) (t == "T" ? teamT : teamCT) = i;
        } else if (key == "end") {
            cur = nullptr;
        } else if (cur) {
            HumanLook& L = cur->look;
            if (key == "body") {
                float v[6];
                if (in >> v[0] >> v[1] >> v[2] >> v[3] >> v[4] >> v[5]) {
                    L.gender = clamp01(v[0]);
                    L.age = std::clamp(clamp01(v[1]), 0.5f, 1.0f);
                    L.muscle = clamp01(v[2]);
                    L.weight = clamp01(v[3]);
                    L.height = clamp01(v[4]);
                    L.proportions = clamp01(v[5]);
                }
            } else if (key == "ancestry") {
                float a = 0, b = 0, c = 1;
                if (in >> a >> b >> c) {
                    L.african = clamp01(a);
                    L.asian = clamp01(b);
                    L.caucasian = clamp01(c);
                    if (L.african + L.asian + L.caucasian < 0.01f) L.caucasian = 1.0f;
                }
            } else if (key == "skin") in >> L.skin;
            else if (key == "eyes") in >> L.eyes;
            else if (key == "eyebrows") in >> L.eyebrows;
            else if (key == "eyelashes") in >> L.eyelashes;
            else if (key == "hair") {
                in >> L.hair;
                if (L.hair == "-") L.hair.clear();
            } else if (key == "clothes") {
                std::string c;
                while (in >> c && L.clothes.size() < 8) L.clothes.push_back(c);
            } else if (key == "gear") {
                std::string side;
                int h = 1, v = 1, gl = 1, k = 0, b = 1;
                if (in >> side >> h >> v >> gl >> k >> b) {
                    HumanGear& g = L.gear[side == "T" ? 0 : 1];
                    g.helmet = h != 0;
                    g.vest = v != 0;
                    g.gloves = gl != 0;
                    g.kneePads = k != 0;
                    g.belt = b != 0;
                }
            } else if (key == "shape") {
                std::string name;
                float v = 0.0f;
                if (in >> name >> v && std::isfinite(v) && L.shape.size() < 300) L.shape.push_back({name, std::clamp(v, -1.0f, 1.0f)});
            }
        }
    }
    if (list.empty()) return false;
    profiles_ = std::move(list);
    int n = count();
    teamT_ = (teamT >= 0 && teamT < n) ? teamT : 0;
    teamCT_ = (teamCT >= 0 && teamCT < n) ? teamCT : 0;
    useCustom_ = custom;
    current_ = 0;
    renaming_ = false;
    changed();
    return true;
}

} // namespace us
