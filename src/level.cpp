#include "level.h"
#include "props.h"

#include <Windows.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace us {

// ---------------------------------------------------------------------------------------------
// Names
// ---------------------------------------------------------------------------------------------

static const struct {
    SurfaceMat mat;
    const char* name;
    const char* label;
} kMatNames[] = {
    {SurfaceMat::DevOrange, "orange", "Wall Grey"}, {SurfaceMat::DevGrey, "grey", "Grey"},
    {SurfaceMat::DevFloor, "floor", "Floor"},    {SurfaceMat::DevDark, "dark", "Dark"},
    {SurfaceMat::DevWhite, "white", "White"},    {SurfaceMat::DevWood, "wood", "Wood"},
    {SurfaceMat::DevMetal, "metal", "Metal"},    {SurfaceMat::DevLight, "light", "Light panel"},
    {SurfaceMat::Sandstone, "sandstone", "Sandstone"},
    {SurfaceMat::Concrete, "concrete", "Concrete"}, {SurfaceMat::WoodCrate, "crate", "Crate"},
    {SurfaceMat::MetalDoor, "metaldoor", "Paint"}, {SurfaceMat::DarkTrim, "darktrim", "Trim"},
    {SurfaceMat::FloorTile, "tile", "Tiles"},    {SurfaceMat::SandGround, "sand", "Sand"},
    {SurfaceMat::Asphalt, "asphalt", "Asphalt"}, {SurfaceMat::Sidewalk, "sidewalk", "Sidewalk"},
    {SurfaceMat::Brick, "brick", "Brick"},       {SurfaceMat::Plaster, "plaster", "Plaster"},
    {SurfaceMat::Roof, "roof", "Roof tiles"},    {SurfaceMat::Grass, "grass", "Grass"},
    {SurfaceMat::Gravel, "gravel", "Gravel"},    {SurfaceMat::LineWhite, "linewhite", "White line"},
    {SurfaceMat::LineYellow, "lineyellow", "Yellow line"},
    {SurfaceMat::Glass, "glass", "Glass"},
};

const char* ambientName(AmbientKind k) {
    static const char* n[] = {"traffic", "birds", "wind", "train", "hum"};
    return n[std::clamp(static_cast<int>(k), 0, 4)];
}

const char* ambientLabel(AmbientKind k) {
    static const char* n[] = {"Traffic", "Birds", "Wind", "Train", "Lamp hum"};
    return n[std::clamp(static_cast<int>(k), 0, 4)];
}

AmbientKind ambientFromName(const std::string& s) {
    for (int i = 0; i < static_cast<int>(AmbientKind::Count); ++i)
        if (s == ambientName(static_cast<AmbientKind>(i))) return static_cast<AmbientKind>(i);
    return AmbientKind::Birds;
}

const char* materialName(SurfaceMat m) {
    for (const auto& e : kMatNames)
        if (e.mat == m) return e.name;
    return "orange";
}

const char* materialLabel(SurfaceMat m) {
    for (const auto& e : kMatNames)
        if (e.mat == m) return e.label;
    return "?";
}

static SurfaceMat materialFromName(const std::string& s) {
    for (const auto& e : kMatNames)
        if (s == e.name) return e.mat;
    return SurfaceMat::DevOrange;
}

const char* moodPresetName(int mood) {
    static const char* kNames[4] = {"daylight", "golden", "overcast", "night"};
    return (mood >= 0 && mood < 4) ? kNames[mood] : "auto";
}
const char* moodPresetLabel(int mood) {
    static const char* kLabels[5] = {"Auto", "Daylight", "Golden Hour", "Overcast", "Night Ops"};
    return kLabels[std::clamp(mood + 1, 0, 4)];
}
int moodPresetFromName(const std::string& s) {
    if (s == "daylight" || s == "day" || s == "0") return 0;
    if (s == "golden" || s == "sunset" || s == "1") return 1;
    if (s == "overcast" || s == "2") return 2;
    if (s == "night" || s == "nightops" || s == "3") return 3;
    return -1;
}
const char* weatherPresetName(int weather) {
    static const char* kNames[4] = {"clear", "rain", "sandstorm", "mist"};
    return (weather >= 0 && weather < 4) ? kNames[weather] : "auto";
}
const char* weatherPresetLabel(int weather) {
    static const char* kLabels[5] = {"Auto", "Clear", "Rain & Puddles", "Sandstorm", "Mist"};
    return kLabels[std::clamp(weather + 1, 0, 4)];
}
int weatherPresetFromName(const std::string& s) {
    if (s == "clear" || s == "0") return 0;
    if (s == "rain" || s == "1") return 1;
    if (s == "sandstorm" || s == "sand" || s == "2") return 2;
    if (s == "mist" || s == "3") return 3;
    return -1;
}

static const char* kindName(BoxKind k) {
    return k == BoxKind::Wall ? "wall" : (k == BoxKind::Crate ? "crate" : "platform");
}

static BoxKind kindFromName(const std::string& s) {
    if (s == "crate") return BoxKind::Crate;
    if (s == "platform") return BoxKind::Platform;
    return BoxKind::Wall;
}

static const char* dirName(RiseDir d) {
    switch (d) {
    case RiseDir::PosZ: return "+z";
    case RiseDir::NegZ: return "-z";
    case RiseDir::PosX: return "+x";
    case RiseDir::NegX: return "-x";
    }
    return "+z";
}

static RiseDir dirFromName(const std::string& s) {
    if (s == "-z") return RiseDir::NegZ;
    if (s == "+x") return RiseDir::PosX;
    if (s == "-x") return RiseDir::NegX;
    return RiseDir::PosZ;
}

// ---------------------------------------------------------------------------------------------
// Files
// ---------------------------------------------------------------------------------------------

static bool isDir(const std::string& p) {
    DWORD a = GetFileAttributesA(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

std::string levelsDirectory() {
    if (isDir("levels")) return "levels\\";
    char exe[MAX_PATH];
    DWORD n = GetModuleFileNameA(nullptr, exe, MAX_PATH);
    std::string dir = n ? std::string(exe, exe + n) : std::string();
    size_t s = dir.find_last_of("\\/");
    if (s != std::string::npos) dir.resize(s);
    if (isDir(dir + "\\..\\levels")) return dir + "\\..\\levels\\";
    if (isDir(dir + "\\levels")) return dir + "\\levels\\";
    // Next to the models folder (the project root) when the game runs from build\.
    if (isDir(dir + "\\..\\models")) return dir + "\\..\\levels\\";
    return "levels\\";
}

std::string levelPathForName(const std::string& name) {
    std::string clean;
    for (char c : name) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-') clean += c;
        else if (c == ' ') clean += '_';
    }
    if (clean.empty()) clean = "untitled";
    return levelsDirectory() + clean + ".lvl";
}

bool deleteLevelFile(const LevelEntry& entry, std::string* error) {
    if (entry.path.empty()) {
        if (error) *error = "Built-in map cannot be deleted";
        return false;
    }
    if (!DeleteFileA(entry.path.c_str())) {
        if (error) *error = "Could not delete " + entry.path;
        return false;
    }
    // Clean up any associated cached files (lightbake / botbrain) in levels\cache\.
    auto removeCachesFor = [](const std::string& stem) {
        if (stem.empty()) return;
        const std::string cacheDir = levelsDirectory() + "cache\\";
        WIN32_FIND_DATAA fd;
        HANDLE h = FindFirstFileA((cacheDir + stem + ".*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileA((cacheDir + fd.cFileName).c_str());
            } while (FindNextFileA(h, &fd));
            FindClose(h);
        }
    };
    size_t slash = entry.path.find_last_of("\\/");
    std::string file = slash == std::string::npos ? entry.path : entry.path.substr(slash + 1);
    size_t dot = file.find_last_of('.');
    const std::string fileStem = dot == std::string::npos ? file : file.substr(0, dot);
    removeCachesFor(fileStem);
    std::string cleanName;
    for (char c : entry.name) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-') cleanName += c;
        else if (c == ' ') cleanName += '_';
    }
    if (!cleanName.empty() && _stricmp(cleanName.c_str(), fileStem.c_str()) != 0) removeCachesFor(cleanName);
    return true;
}

std::vector<LevelEntry> listLevels() {
    std::vector<LevelEntry> out;
    std::string dir = levelsDirectory();
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((dir + "*.lvl").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        std::vector<LevelEntry> files;
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            std::string file = fd.cFileName;
            LevelEntry e;
            e.path = dir + file;
            e.name = file.substr(0, file.size() - 4);
            // Show the name stored inside the file when it has one.
            std::ifstream in(e.path);
            std::string line;
            while (std::getline(in, line)) {
                if (line.rfind("name ", 0) == 0) {
                    e.name = line.substr(5);
                    break;
                }
            }
            files.push_back(e);
        } while (FindNextFileA(h, &fd));
        FindClose(h);
        std::sort(files.begin(), files.end(), [](const LevelEntry& a, const LevelEntry& b) { return a.name < b.name; });
        out.insert(out.end(), files.begin(), files.end());
    }
    return out;
}

void invalidateLevelBotCache(const std::string& path, const std::string& levelName) {
    const std::string cacheDir = levelsDirectory() + "cache\\";
    auto removeBrain = [&](const std::string& stem) {
        if (stem.empty()) return;
        std::string lower;
        for (char c : stem) {
            if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-') lower.push_back(c);
            else if (c >= 'A' && c <= 'Z') lower.push_back(static_cast<char>(c - 'A' + 'a'));
            else lower.push_back('_');
        }
        if (lower.empty()) return;
        DeleteFileA((cacheDir + lower + ".botbrain").c_str());
        if (_stricmp(lower.c_str(), stem.c_str()) != 0)
            DeleteFileA((cacheDir + stem + ".botbrain").c_str());
    };
    if (!path.empty()) {
        size_t slash = path.find_last_of("\\/");
        std::string file = slash == std::string::npos ? path : path.substr(slash + 1);
        size_t dot = file.find_last_of('.');
        removeBrain(dot == std::string::npos ? file : file.substr(0, dot));
    }
    if (!levelName.empty()) removeBrain(levelName);
}

bool saveLevelFile(const std::string& path, const LevelData& L, std::string* error) {
    size_t slash = path.find_last_of("\\/");
    if (slash != std::string::npos) CreateDirectoryA(path.substr(0, slash).c_str(), nullptr);
    std::ofstream f(path, std::ios::trunc);
    if (!f) {
        if (error) *error = "could not write " + path;
        return false;
    }
    char buf[256];
    f << "vectorpoint-level 1\n";
    f << "name " << L.name << "\n";
    std::snprintf(buf, sizeof(buf), "size %.3f %.3f\n", L.width, L.depth);
    f << buf;
    f << "ground " << materialName(L.ground) << "\n";
    if (L.defaultMood >= 0 && L.defaultMood <= 3) f << "mood " << moodPresetName(L.defaultMood) << "\n";
    if (L.defaultWeather >= 0 && L.defaultWeather <= 3) f << "weather " << weatherPresetName(L.defaultWeather) << "\n";
    if (!L.model.empty()) f << "model " << L.model << "\n";
    for (const SpawnPoint& s : L.stationSpots) {
        std::snprintf(buf, sizeof(buf), "station %.3f %.3f %.3f %.1f\n", s.x, s.y, s.z, s.yaw * 180.0f / kPi);
        f << buf;
    }
    if (L.hasFlag) {
        std::snprintf(buf, sizeof(buf), "flag %.3f %.3f %.3f\n", L.flagSpot.x, L.flagSpot.y, L.flagSpot.z);
        f << buf;
    }
    if (L.hasExtract) {
        std::snprintf(buf, sizeof(buf), "extract %.3f %.3f %.3f %.2f\n", L.extractSpot.x, L.extractSpot.y, L.extractSpot.z, L.extractRadius);
        f << buf;
    }
    f << "# brush <box|ramp|stairs|cylinder> <wall|crate|platform> <material> minX minY minZ maxX maxY maxZ <rises toward> <group> "
         "[model = drawn by the level's model]\n";
    for (const Brush& b : L.brushes) {
        const char* t = b.type == BrushType::Box ? "box" : b.type == BrushType::Ramp ? "ramp" : b.type == BrushType::Cylinder ? "cylinder" : "stairs";
        std::snprintf(buf, sizeof(buf), "brush %s %s %s %.3f %.3f %.3f %.3f %.3f %.3f %s %d%s\n", t, kindName(b.kind),
                      materialName(b.mat), b.mn.x, b.mn.y, b.mn.z, b.mx.x, b.mx.y, b.mx.z, dirName(b.dir), b.group,
                      b.inModel ? " model" : "");
        f << buf;
    }
    for (const SpawnPoint& s : L.spawnsT) {
        std::snprintf(buf, sizeof(buf), "spawn T %.3f %.3f %.3f %.1f\n", s.x, s.y, s.z, s.yaw * 180.0f / kPi);
        f << buf;
    }
    for (const SpawnPoint& s : L.spawnsCT) {
        std::snprintf(buf, sizeof(buf), "spawn CT %.3f %.3f %.3f %.1f\n", s.x, s.y, s.z, s.yaw * 180.0f / kPi);
        f << buf;
    }
    for (int i = 0; i < 2; ++i) {
        if (!L.hasSite[i]) continue;
        const BombSite& s = L.sites[i];
        std::snprintf(buf, sizeof(buf), "site %c %.3f %.3f %.3f %.3f\n", i == 0 ? 'A' : 'B', s.x, s.y, s.z, s.radius);
        f << buf;
    }
    for (const Vec3& p : L.patrolT) {
        std::snprintf(buf, sizeof(buf), "patrol T %.3f %.3f %.3f\n", p.x, p.y, p.z);
        f << buf;
    }
    for (const Vec3& p : L.patrolCT) {
        std::snprintf(buf, sizeof(buf), "patrol CT %.3f %.3f %.3f\n", p.x, p.y, p.z);
        f << buf;
    }
    for (const CalloutZone& c : L.callouts) {
        std::snprintf(buf, sizeof(buf), "callout %.3f %.3f %.3f %.3f ", c.minX, c.minZ, c.maxX, c.maxZ);
        f << buf << c.name << "\n";
    }
    f << "# light x y z  r g b  intensity range\n";
    for (const MapSound& s : L.sounds) {
        std::snprintf(buf, sizeof(buf), "sound %s %.3f %.3f %.3f %.2f %.2f\n", ambientName(s.kind), s.pos.x, s.pos.y, s.pos.z, s.radius, s.volume);
        f << buf;
    }
    for (const MapLight& l : L.lights) {
        std::snprintf(buf, sizeof(buf), "light %.3f %.3f %.3f %.3f %.3f %.3f %.3f %.3f\n", l.pos.x, l.pos.y, l.pos.z, l.color.x,
                      l.color.y, l.color.z, l.intensity, l.range);
        f << buf;
    }
    f << "# prop <drum|pallets|sandbags|model|door> x y z yawDeg length count variant seed [key] [s sx sy sz]\n";
    for (const MapProp& p : L.props) {
        const PropModelDef* d = propModelOf(p);
        if (p.type == PropType::Model && !d) continue;
        std::snprintf(buf, sizeof(buf), "prop %s %.3f %.3f %.3f %.1f %.3f %d %d %u", propTypeName(p.type), p.x, p.y, p.z,
                      p.yaw * 180.0f / kPi, p.length, p.count, p.variant, p.seed);
        f << buf;
        if (d) f << " " << d->key; // objects by name: the catalogue's order may change
        if (std::fabs(p.scaleX - 1.0f) > 1e-3f || std::fabs(p.scaleY - 1.0f) > 1e-3f || std::fabs(p.scaleZ - 1.0f) > 1e-3f) {
            char sbuf[64];
            std::snprintf(sbuf, sizeof(sbuf), " s %.3f %.3f %.3f", p.scaleX, p.scaleY, p.scaleZ);
            f << sbuf;
        }
        f << "\n";
    }
    if (!f) {
        if (error) *error = "write failed for " + path;
        return false;
    }
    f.close();
    // Geometry or spawns may have changed — clear stale .botbrain so bots rebuild topology & routes cleanly.
    invalidateLevelBotCache(path, L.name);
    return true;
}

bool loadLevelFile(const std::string& path, LevelData& out, std::string* error) {
    std::ifstream f(path);
    if (!f) {
        if (error) *error = "could not open " + path;
        return false;
    }
    LevelData L;
    L.brushes.clear();
    std::string line;
    int lineNo = 0;
    bool header = false;
    while (std::getline(f, line)) {
        ++lineNo;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        std::istringstream in(line);
        std::string key;
        in >> key;
        if (key == "vectorpoint-level" || key == "urbanstrike-level") {
            header = true;
        } else if (key == "name") {
            L.name = line.size() > 5 ? line.substr(5) : "untitled";
        } else if (key == "size") {
            in >> L.width >> L.depth;
            L.width = std::clamp(L.width, 8.0f, 512.0f);
            L.depth = std::clamp(L.depth, 8.0f, 512.0f);
        } else if (key == "ground") {
            std::string m;
            in >> m;
            L.ground = materialFromName(m);
        } else if (key == "mood") {
            std::string mv;
            in >> mv;
            L.defaultMood = moodPresetFromName(mv);
        } else if (key == "weather") {
            std::string wv;
            in >> wv;
            L.defaultWeather = weatherPresetFromName(wv);
        } else if (key == "model") {
            in >> L.model;
        } else if (key == "station") {
            SpawnPoint s{};
            float yawDeg = 0.0f;
            in >> s.x >> s.y >> s.z >> yawDeg;
            s.yaw = yawDeg * kPi / 180.0f;
            if (!in.fail()) L.stationSpots.push_back(s);
        } else if (key == "flag") {
            in >> L.flagSpot.x >> L.flagSpot.y >> L.flagSpot.z;
            L.hasFlag = !in.fail();
        } else if (key == "extract") {
            in >> L.extractSpot.x >> L.extractSpot.y >> L.extractSpot.z >> L.extractRadius;
            L.hasExtract = !in.fail();
            if (L.extractRadius < 1.0f) L.extractRadius = 3.0f;
        } else if (key == "brush") {
            std::string t, k, m, d;
            Brush b;
            in >> t >> k >> m >> b.mn.x >> b.mn.y >> b.mn.z >> b.mx.x >> b.mx.y >> b.mx.z >> d >> b.group;
            if (in.fail()) {
                if (error) *error = "bad brush on line " + std::to_string(lineNo);
                return false;
            }
            b.type = t == "ramp" ? BrushType::Ramp : t == "stairs" ? BrushType::Stairs : t == "cylinder" ? BrushType::Cylinder : BrushType::Box;
            b.kind = kindFromName(k);
            b.mat = materialFromName(m);
            b.dir = dirFromName(d);
            std::string flag;
            b.inModel = (in >> flag) && flag == "model";
            for (int a = 0; a < 3; ++a) {
                float* lo = a == 0 ? &b.mn.x : (a == 1 ? &b.mn.y : &b.mn.z);
                float* hi = a == 0 ? &b.mx.x : (a == 1 ? &b.mx.y : &b.mx.z);
                if (*lo > *hi) std::swap(*lo, *hi);
            }
            L.brushes.push_back(b);
        } else if (key == "spawn") {
            std::string team;
            SpawnPoint s{};
            float yawDeg = 0.0f;
            in >> team >> s.x >> s.y >> s.z >> yawDeg;
            s.yaw = yawDeg * kPi / 180.0f;
            (team == "CT" ? L.spawnsCT : L.spawnsT).push_back(s);
        } else if (key == "site") {
            std::string label;
            BombSite s{};
            in >> label >> s.x >> s.y >> s.z >> s.radius;
            int i = label == "B" ? 1 : 0;
            s.label = i == 0 ? 'A' : 'B';
            if (s.radius <= 0.5f) s.radius = 4.5f;
            L.sites[i] = s;
            L.hasSite[i] = true;
        } else if (key == "patrol") {
            std::string team;
            Vec3 p{};
            in >> team >> p.x >> p.y >> p.z;
            (team == "CT" ? L.patrolCT : L.patrolT).push_back(p);
        } else if (key == "callout") {
            CalloutZone c;
            // Support both canonical `callout minX minZ maxX maxZ Name` and legacy `callout Name minX minZ maxX maxZ`.
            if (in >> c.minX >> c.minZ >> c.maxX >> c.maxZ) {
                std::getline(in, c.name);
                while (!c.name.empty() && c.name[0] == ' ') c.name.erase(0, 1);
                if (!c.name.empty() && c.maxX > c.minX && c.maxZ > c.minZ) L.callouts.push_back(c);
            } else {
                in.clear();
                in.str(line);
                std::string k2;
                if ((in >> k2 >> c.name >> c.minX >> c.minZ >> c.maxX >> c.maxZ) && c.maxX > c.minX && c.maxZ > c.minZ) {
                    for (char& ch : c.name)
                        if (ch == '_') ch = ' ';
                    L.callouts.push_back(c);
                }
            }
        } else if (key == "light") {
            MapLight l;
            in >> l.pos.x >> l.pos.y >> l.pos.z >> l.color.x >> l.color.y >> l.color.z >> l.intensity >> l.range;
            if (!in.fail()) {
                l.intensity = std::clamp(l.intensity, 0.0f, 200.0f);
                l.range = std::clamp(l.range, 0.5f, 80.0f);
                L.lights.push_back(l);
            }
        } else if (key == "sound") {
            std::string k;
            MapSound s;
            in >> k >> s.pos.x >> s.pos.y >> s.pos.z >> s.radius >> s.volume;
            if (!in.fail()) {
                s.kind = ambientFromName(k);
                s.radius = std::clamp(s.radius, 2.0f, 200.0f);
                s.volume = std::clamp(s.volume, 0.0f, 4.0f);
                L.sounds.push_back(s);
            }
        } else if (key == "prop") {
            std::string t;
            MapProp p;
            float yawDeg = 0.0f;
            in >> t >> p.x >> p.y >> p.z >> yawDeg >> p.length >> p.count >> p.variant;
            if (in.fail() || !std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
                if (error) *error = "bad prop on line " + std::to_string(lineNo);
                return false;
            }
            if (!(in >> p.seed)) p.seed = 0; // optional
            p.type = propTypeFromName(t);
            if (p.type == PropType::Model) {
                std::string key;
                in.clear();
                in >> key;
                p.variant = propModelIndex(key);
                if (p.variant < 0) continue; // an object this copy of the game does not have
            }
            std::string scaleTag;
            in.clear();
            if (in >> scaleTag && scaleTag == "s") {
                float sx = 1.0f, sy = 1.0f, sz = 1.0f;
                if (in >> sx >> sy >> sz) {
                    p.scaleX = sx;
                    p.scaleY = sy;
                    p.scaleZ = sz;
                }
            }
            p.yaw = yawDeg * kPi / 180.0f;
            clampProp(p);
            if (L.props.size() < prop::kMaxProps) L.props.push_back(p);
        }
    }
    if (!header) {
        if (error) *error = path + " is not a Vectorpoint level";
        return false;
    }
    out = std::move(L);
    return true;
}

// ---------------------------------------------------------------------------------------------
// Compile to the runtime map
// ---------------------------------------------------------------------------------------------

static bool pointBlockedByBox(float x, float y, float z, float r, const MapBox& b) {
    if (y >= b.maxY - 0.30f || y + MatchConfig::kStandHeight <= b.minY) return false;
    if (b.shape == BoxShape::Cylinder) {
        const float cx = (b.minX + b.maxX) * 0.5f;
        const float cz = (b.minZ + b.maxZ) * 0.5f;
        const float rad = std::max(b.maxX - b.minX, b.maxZ - b.minZ) * 0.5f;
        const float dx = x - cx, dz = z - cz;
        return dx * dx + dz * dz < (rad + r) * (rad + r);
    }
    if (b.shape == BoxShape::Obb) {
        const float cx = (b.minX + b.maxX) * 0.5f;
        const float cz = (b.minZ + b.maxZ) * 0.5f;
        const float c = std::cos(b.yaw), s = std::sin(b.yaw);
        const float dx = x - cx, dz = z - cz;
        const float lx = dx * c - dz * s;
        const float lz = dx * s + dz * c;
        const float px = std::clamp(lx, -b.hx, b.hx);
        const float pz = std::clamp(lz, -b.hz, b.hz);
        const float rx = lx - px, rz = lz - pz;
        return rx * rx + rz * rz < r * r;
    }
    return x > b.minX - r && x < b.maxX + r && z > b.minZ - r && z < b.maxZ + r;
}

static bool pointBlockedByBrush(float x, float y, float z, float r, const Brush& br) {
    if (br.kind == BoxKind::Platform) return false;
    if (br.type != BrushType::Box && br.type != BrushType::Cylinder) return false;
    MapBox b{br.mn.x, br.mx.x, br.mn.y, br.mx.y, br.mn.z, br.mx.z, br.kind, br.mat};
    if (br.type == BrushType::Cylinder) b.shape = BoxShape::Cylinder;
    return pointBlockedByBox(x, y, z, r, b);
}

std::vector<std::string> validateLevel(const LevelData& L) {
    std::vector<std::string> issues;
    if (L.spawnsT.empty()) issues.push_back("needs a Vectorpoint spawn");
    if (L.spawnsCT.empty()) issues.push_back("needs a Humanoid spawn");
    if (!L.hasSite[0]) issues.push_back("needs bombsite A");
    if (!L.hasSite[1]) issues.push_back("needs bombsite B");
    // A prop or solid wall standing where a player/bot spawns would trap them in it.
    auto blockedByProp = [&](float x, float y, float z, float r) {
        for (const MapProp& p : L.props) {
            if (!propSolid(p)) continue;
            for (const MapBox& b : propColliders(p))
                if (pointBlockedByBox(x, y, z, r, b)) return true;
        }
        return false;
    };
    auto blockedByBrush = [&](float x, float y, float z, float r) {
        for (const Brush& br : L.brushes)
            if (pointBlockedByBrush(x, y, z, r, br)) return true;
        return false;
    };
    const float r = 0.35f; // player radius clearance
    for (size_t i = 0; i < L.spawnsT.size(); ++i) {
        const SpawnPoint& s = L.spawnsT[i];
        if (s.x < 0.35f || s.x > L.width - 0.35f || s.z < 0.35f || s.z > L.depth - 0.35f)
            issues.push_back("Vectorpoint spawn " + std::to_string(i + 1) + " is outside map bounds");
        else if (blockedByProp(s.x, s.y, s.z, r))
            issues.push_back("a prop blocks Vectorpoint spawn " + std::to_string(i + 1));
        else if (blockedByBrush(s.x, s.y, s.z, r))
            issues.push_back("a solid brush blocks Vectorpoint spawn " + std::to_string(i + 1));
    }
    for (size_t i = 0; i < L.spawnsCT.size(); ++i) {
        const SpawnPoint& s = L.spawnsCT[i];
        if (s.x < 0.35f || s.x > L.width - 0.35f || s.z < 0.35f || s.z > L.depth - 0.35f)
            issues.push_back("Humanoid spawn " + std::to_string(i + 1) + " is outside map bounds");
        else if (blockedByProp(s.x, s.y, s.z, r))
            issues.push_back("a prop blocks Humanoid spawn " + std::to_string(i + 1));
        else if (blockedByBrush(s.x, s.y, s.z, r))
            issues.push_back("a solid brush blocks Humanoid spawn " + std::to_string(i + 1));
    }
    for (int i = 0; i < 2; ++i) {
        if (!L.hasSite[i]) continue;
        const BombSite& s = L.sites[i];
        const std::string lbl = i == 0 ? "bombsite A" : "bombsite B";
        if (s.x < 0.5f || s.x > L.width - 0.5f || s.z < 0.5f || s.z > L.depth - 0.5f)
            issues.push_back(lbl + " is outside map bounds");
    }
    return issues;
}

static void computeNavComponents(const NavGrid& g, std::vector<int>& compId, std::vector<int>& compSize) {
    const int total = g.cols * g.rows;
    compId.assign(total, -1);
    compSize.clear();
    if (total <= 0) return;
    std::vector<int> q;
    q.reserve(total);
    static constexpr int dirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    for (int start = 0; start < total; ++start) {
        if (g.blocked[start] || compId[start] >= 0) continue;
        const int cid = static_cast<int>(compSize.size());
        int count = 0;
        q.clear();
        compId[start] = cid;
        q.push_back(start);
        for (size_t head = 0; head < q.size(); ++head) {
            const int cur = q[head];
            ++count;
            const int ci = cur % g.cols, cj = cur / g.cols;
            const float cy = g.floorY[cur];
            for (const auto& d : dirs) {
                const int ni = ci + d[0], nj = cj + d[1];
                if (ni < 0 || nj < 0 || ni >= g.cols || nj >= g.rows) continue;
                const int nk = nj * g.cols + ni;
                if (g.blocked[nk] || compId[nk] >= 0) continue;
                const float dy = g.floorY[nk] - cy;
                // Require bidirectional reachability (or gentle ledge) so one-way pits don't merge components prematurely.
                if (dy > 0.56f || dy < -0.56f) continue;
                compId[nk] = cid;
                q.push_back(nk);
            }
        }
        compSize.push_back(count);
    }
}

static bool pointCanReach(const GameMap& map, const Vec3& from, const Vec3& to) {
    if (std::hypot(from.x - to.x, from.z - to.z) < map.nav.cell * 1.1f && std::fabs(from.y - to.y) < 1.2f) return true;
    return !findNavPath(map, from, to).empty();
}

static bool findNearestClearNavSpot(const GameMap& map, const std::vector<int>& compId, int wantComp,
                                    float targetX, float targetZ, float prefY,
                                    const std::vector<Vec3>& avoid, float minSpacing, Vec3& out) {
    const NavGrid& g = map.nav;
    if (g.cols <= 0 || g.rows <= 0) return false;
    bool found = false;
    float bestScore = 1e30f;
    const float margin = 0.9f;
    const float clearR = MatchConfig::kPlayerRadius + 0.02f;
    for (int j = 0; j < g.rows; ++j) {
        const float cz = (j + 0.5f) * g.cell;
        if (cz < margin || cz > map.depth - margin) continue;
        for (int i = 0; i < g.cols; ++i) {
            const int k = j * g.cols + i;
            if (g.blocked[k]) continue;
            if (wantComp >= 0 && (k >= static_cast<int>(compId.size()) || compId[k] != wantComp)) continue;
            const float cx = (i + 0.5f) * g.cell;
            if (cx < margin || cx > map.width - margin) continue;
            const float fy = g.floorY[k];
            const float dXZ = std::hypot(cx - targetX, cz - targetZ);
            const float dY = std::fabs(fy - prefY);
            const float score = dXZ + dY * 2.5f;
            if (score >= bestScore) continue;
            bool tooClose = false;
            for (const Vec3& a : avoid) {
                if (std::hypot(cx - a.x, cz - a.z) < minSpacing && std::fabs(fy - a.y) < 1.5f) {
                    tooClose = true;
                    break;
                }
            }
            if (tooClose) continue;
            if (circleHitsWorld(map, cx, cz, fy, MatchConfig::kStandHeight, clearR)) continue;
            bestScore = score;
            out = {cx, fy, cz};
            found = true;
        }
    }
    return found;
}

AiPlayabilityReport auditLevelAiPlayability(const LevelData& L) {
    AiPlayabilityReport r;
    const std::vector<std::string> baseIssues = validateLevel(L);
    for (const std::string& iss : baseIssues) r.warnings.push_back(iss);

    GameMap map = buildGameMap(L);
    map.nav = buildNavGrid(map);
    const NavGrid& g = map.nav;
    for (uint8_t b : g.blocked)
        if (!b) ++r.walkableCells;

    if (r.walkableCells < 8) {
        r.warnings.push_back("not enough walkable floor space for AI bots");
        r.ok = false;
        return r;
    }

    auto spawnBlocked = [&](const SpawnPoint& s) {
        if (s.x < 0.35f || s.x > map.width - 0.35f || s.z < 0.35f || s.z > map.depth - 0.35f) return true;
        return circleHitsWorld(map, s.x, s.z, s.y, MatchConfig::kStandHeight, MatchConfig::kPlayerRadius * 0.92f);
    };
    for (const SpawnPoint& s : map.spawnsT)
        if (spawnBlocked(s)) ++r.blockedSpawnsT;
    for (const SpawnPoint& s : map.spawnsCT)
        if (spawnBlocked(s)) ++r.blockedSpawnsCT;

    if (!map.spawnsT.empty() && !map.spawnsCT.empty()) {
        Vec3 spT{map.spawnsT[0].x, map.spawnsT[0].y, map.spawnsT[0].z};
        Vec3 spCT{map.spawnsCT[0].x, map.spawnsCT[0].y, map.spawnsCT[0].z};
        for (const SpawnPoint& s : map.spawnsT)
            if (!spawnBlocked(s)) { spT = {s.x, s.y, s.z}; break; }
        for (const SpawnPoint& s : map.spawnsCT)
            if (!spawnBlocked(s)) { spCT = {s.x, s.y, s.z}; break; }

        const Vec3 siteA{map.sites[0].x, map.sites[0].y, map.sites[0].z};
        const Vec3 siteB{map.sites[1].x, map.sites[1].y, map.sites[1].z};

        r.teamAToTeamB = pointCanReach(map, spT, spCT) && pointCanReach(map, spCT, spT);
        r.teamAToSiteA = pointCanReach(map, spT, siteA);
        r.teamAToSiteB = pointCanReach(map, spT, siteB);
        r.teamBToSiteA = pointCanReach(map, spCT, siteA);
        r.teamBToSiteB = pointCanReach(map, spCT, siteB);
        if (map.hasFlag) r.flagReachable = pointCanReach(map, spT, map.flagSpot) && pointCanReach(map, spCT, map.flagSpot);
        if (map.hasExtract) r.extractReachable = pointCanReach(map, spT, map.extractSpot) && pointCanReach(map, spCT, map.extractSpot);

        if (!r.teamAToTeamB) r.warnings.push_back("AI bots cannot navigate between Team A and Team B spawns");
        if (!r.teamAToSiteA || !r.teamBToSiteA) r.warnings.push_back("AI bots cannot reach bombsite A from both teams");
        if (!r.teamAToSiteB || !r.teamBToSiteB) r.warnings.push_back("AI bots cannot reach bombsite B from both teams");
        if (!r.flagReachable) r.warnings.push_back("AI bots cannot reach the Flag spot");
        if (!r.extractReachable) r.warnings.push_back("AI bots cannot reach the Extraction zone");
    }

    r.ok = r.warnings.empty() && r.blockedSpawnsT == 0 && r.blockedSpawnsCT == 0 &&
           r.teamAToTeamB && r.teamAToSiteA && r.teamAToSiteB && r.teamBToSiteA && r.teamBToSiteB &&
           r.flagReachable && r.extractReachable;
    return r;
}

AiPlayabilityReport ensureLevelAiPlayable(LevelData& L, std::vector<std::string>* autoFixes) {
    auto note = [&](const std::string& msg) {
        if (autoFixes) autoFixes->push_back(msg);
    };
    L.width = std::clamp(L.width, 12.0f, 512.0f);
    L.depth = std::clamp(L.depth, 12.0f, 512.0f);

    GameMap map = buildGameMap(L);
    map.nav = buildNavGrid(map);
    const NavGrid& g = map.nav;
    std::vector<int> compId, compSize;
    computeNavComponents(g, compId, compSize);

    // Choose the primary navigable component: largest walkable region on the map.
    int mainComp = -1;
    int bestSz = 0;
    for (int cid = 0; cid < static_cast<int>(compSize.size()); ++cid) {
        if (compSize[cid] > bestSz) {
            bestSz = compSize[cid];
            mainComp = cid;
        }
    }

    auto cellCompAt = [&](float x, float z) -> int {
        if (g.cols <= 0 || g.rows <= 0) return -1;
        int i = std::clamp(static_cast<int>(x / g.cell), 0, g.cols - 1);
        int j = std::clamp(static_cast<int>(z / g.cell), 0, g.rows - 1);
        int k = j * g.cols + i;
        return (!g.blocked[k] && k < static_cast<int>(compId.size())) ? compId[k] : -1;
    };

    // Prefer a component that already holds valid spawns from both teams (when big enough), otherwise largest component.
    if (mainComp >= 0 && !L.spawnsT.empty() && !L.spawnsCT.empty()) {
        std::vector<int> hasT(compSize.size(), 0), hasCT(compSize.size(), 0);
        for (const SpawnPoint& s : L.spawnsT) {
            int c = cellCompAt(s.x, s.z);
            if (c >= 0) hasT[c] = 1;
        }
        for (const SpawnPoint& s : L.spawnsCT) {
            int c = cellCompAt(s.x, s.z);
            if (c >= 0) hasCT[c] = 1;
        }
        int bestShared = -1, bestSharedSz = 0;
        for (int cid = 0; cid < static_cast<int>(compSize.size()); ++cid) {
            if (hasT[cid] && hasCT[cid] && compSize[cid] > bestSharedSz) {
                bestSharedSz = compSize[cid];
                bestShared = cid;
            }
        }
        if (bestShared >= 0 && bestSharedSz >= 16) mainComp = bestShared;
    }

    if (mainComp >= 0 && bestSz >= 4) {
        std::vector<Vec3> usedSpawns;
        auto isSpawnClear = [&](const SpawnPoint& s) {
            if (s.x < 0.45f || s.x > map.width - 0.45f || s.z < 0.45f || s.z > map.depth - 0.45f) return false;
            if (circleHitsWorld(map, s.x, s.z, s.y, MatchConfig::kStandHeight, MatchConfig::kPlayerRadius * 0.94f)) return false;
            const float fy = sampleTerrainY(map, s.x, s.z);
            if (std::fabs(fy - s.y) > 0.75f) return false;
            return true;
        };

        // 1. Ensure Team A & Team B have spawns; if missing, place 5 clear spawns on opposite sides of mainComp.
        if (L.spawnsT.empty()) {
            for (int k = 0; k < 5; ++k) {
                Vec3 pt{};
                const float gx = L.width * 0.5f - 6.0f + k * 3.0f;
                const float gz = std::min(L.depth * 0.14f, 8.0f);
                if (findNearestClearNavSpot(map, compId, mainComp, gx, gz, 0.0f, usedSpawns, 1.4f, pt)) {
                    L.spawnsT.push_back({pt.x, pt.y, pt.z, 0.0f});
                    usedSpawns.push_back(pt);
                }
            }
            if (!L.spawnsT.empty()) note("Added missing Team A spawns on clear floor");
        }
        if (L.spawnsCT.empty()) {
            for (int k = 0; k < 5; ++k) {
                Vec3 pt{};
                const float gx = L.width * 0.5f - 6.0f + k * 3.0f;
                const float gz = std::max(L.depth * 0.86f, L.depth - 8.0f);
                if (findNearestClearNavSpot(map, compId, mainComp, gx, gz, 0.0f, usedSpawns, 1.4f, pt)) {
                    L.spawnsCT.push_back({pt.x, pt.y, pt.z, kPi});
                    usedSpawns.push_back(pt);
                }
            }
            if (!L.spawnsCT.empty()) note("Added missing Team B spawns on clear floor");
        }

        // Collect currently valid spawns first so nudged spawns stay spaced cleanly from them.
        for (const SpawnPoint& s : L.spawnsT)
            if (isSpawnClear(s)) usedSpawns.push_back({s.x, s.y, s.z});
        for (const SpawnPoint& s : L.spawnsCT)
            if (isSpawnClear(s)) usedSpawns.push_back({s.x, s.y, s.z});

        // 2. Relocate any spawn trapped inside a wall/prop, floating, out of bounds, or stranded off the main map.
        auto repairSpawns = [&](std::vector<SpawnPoint>& list, const char* teamName) {
            int moved = 0;
            // Reference valid teammate spawn (if any) to verify cross-nav reachability
            Vec3 teamRef{};
            bool hasTeamRef = false;
            for (const SpawnPoint& s : list) {
                if (isSpawnClear(s) && cellCompAt(s.x, s.z) == mainComp) {
                    teamRef = {s.x, s.y, s.z};
                    hasTeamRef = true;
                    break;
                }
            }
            for (SpawnPoint& s : list) {
                const bool clear = isSpawnClear(s);
                const bool stranded = clear && hasTeamRef && !pointCanReach(map, {s.x, s.y, s.z}, teamRef);
                if (clear && !stranded) continue;
                Vec3 pt{};
                const float targetX = stranded ? teamRef.x : s.x;
                const float targetZ = stranded ? teamRef.z : s.z;
                const float prefY = stranded ? teamRef.y : s.y;
                if (findNearestClearNavSpot(map, compId, mainComp, targetX, targetZ, prefY, usedSpawns, 1.25f, pt) ||
                    findNearestClearNavSpot(map, compId, -1, targetX, targetZ, prefY, usedSpawns, 1.0f, pt)) {
                    s.x = pt.x;
                    s.y = pt.y;
                    s.z = pt.z;
                    usedSpawns.push_back(pt);
                    ++moved;
                }
            }
            if (moved > 0)
                note("Auto-cleared " + std::to_string(moved) + " blocked " + teamName + (moved == 1 ? " spawn" : " spawns"));
        };
        repairSpawns(L.spawnsT, "Team A");
        repairSpawns(L.spawnsCT, "Team B");

        // 3. Ensure Bombsites A & B exist and are unobstructed/reachable.
        const Vec3 refT = L.spawnsT.empty() ? Vec3{L.width * 0.5f, 0.0f, 4.0f} : Vec3{L.spawnsT[0].x, L.spawnsT[0].y, L.spawnsT[0].z};
        const Vec3 refCT = L.spawnsCT.empty() ? Vec3{L.width * 0.5f, 0.0f, L.depth - 4.0f} : Vec3{L.spawnsCT[0].x, L.spawnsCT[0].y, L.spawnsCT[0].z};
        std::vector<Vec3> objAvoid;
        for (int i = 0; i < 2; ++i) {
            const char lbl = i == 0 ? 'A' : 'B';
            if (!L.hasSite[i]) {
                Vec3 want{L.width * (i == 0 ? 0.72f : 0.28f), refCT.y, L.depth * 0.60f};
                Vec3 pt{};
                if (findNearestClearNavSpot(map, compId, mainComp, want.x, want.z, want.y, objAvoid, 6.0f, pt)) {
                    L.sites[i] = {lbl, pt.x, pt.y, pt.z, 4.5f};
                    L.hasSite[i] = true;
                    objAvoid.push_back(pt);
                    note(std::string("Placed missing bombsite ") + lbl + " on reachable floor");
                }
            } else {
                BombSite& s = L.sites[i];
                const Vec3 sp{s.x, s.y, s.z};
                const bool oob = s.x < 0.6f || s.x > map.width - 0.6f || s.z < 0.6f || s.z > map.depth - 0.6f;
                const bool unreachable = oob || (!pointCanReach(map, refT, sp) && !pointCanReach(map, refCT, sp));
                if (unreachable) {
                    Vec3 pt{};
                    if (findNearestClearNavSpot(map, compId, mainComp, s.x, s.z, s.y, objAvoid, 4.0f, pt)) {
                        s.x = pt.x; s.y = pt.y; s.z = pt.z;
                        note(std::string("Auto-nudged blocked bombsite ") + lbl + " onto walkable floor");
                    }
                }
                objAvoid.push_back({s.x, s.y, s.z});
            }
        }

        // 4. Ensure Flag & Extract (if placed) are reachable and unobstructed.
        if (L.hasFlag) {
            if (!pointCanReach(map, refT, L.flagSpot) && !pointCanReach(map, refCT, L.flagSpot)) {
                Vec3 pt{};
                if (findNearestClearNavSpot(map, compId, mainComp, L.flagSpot.x, L.flagSpot.z, L.flagSpot.y, {}, 0.0f, pt)) {
                    L.flagSpot = pt;
                    note("Auto-nudged Flag onto reachable floor");
                }
            }
        }
        if (L.hasExtract) {
            if (!pointCanReach(map, refT, L.extractSpot) && !pointCanReach(map, refCT, L.extractSpot)) {
                Vec3 pt{};
                if (findNearestClearNavSpot(map, compId, mainComp, L.extractSpot.x, L.extractSpot.z, L.extractSpot.y, {}, 0.0f, pt)) {
                    L.extractSpot = pt;
                    note("Auto-nudged Extraction zone onto reachable floor");
                }
            }
        }

        // 5. Prune any custom patrol waypoint trapped inside solid geometry after map edits.
        auto prunePatrol = [&](std::vector<Vec3>& pts) {
            pts.erase(std::remove_if(pts.begin(), pts.end(), [&](const Vec3& p) {
                if (p.x < 0.4f || p.x > map.width - 0.4f || p.z < 0.4f || p.z > map.depth - 0.4f) return true;
                const float fy = sampleTerrainY(map, p.x, p.z);
                return circleHitsWorld(map, p.x, p.z, fy, MatchConfig::kStandHeight, MatchConfig::kPlayerRadius * 0.9f);
            }), pts.end());
        };
        prunePatrol(L.patrolT);
        prunePatrol(L.patrolCT);
    }

    return auditLevelAiPlayability(L);
}

static Vec3 centroid(const std::vector<SpawnPoint>& s, Vec3 fallback) {
    if (s.empty()) return fallback;
    Vec3 c{};
    for (const SpawnPoint& p : s) c += Vec3{p.x, p.y, p.z};
    return c / static_cast<float>(s.size());
}

GameMap buildGameMap(const LevelData& L) {
    GameMap m;
    m.name = L.name;
    m.width = L.width;
    m.depth = L.depth;
    m.ground = L.ground;
    m.visualModel = L.model;
    m.sounds = L.sounds;
    m.stationSpots = L.stationSpots;
    m.hasFlag = L.hasFlag;
    m.flagSpot = L.flagSpot;
    m.hasExtract = L.hasExtract;
    m.extractSpot = L.extractSpot;
    m.extractRadius = L.extractRadius;
    m.spawnsT = L.spawnsT;
    m.spawnsCT = L.spawnsCT;
    Vec3 mid{L.width * 0.5f, 0.0f, L.depth * 0.5f};
    for (int i = 0; i < 2; ++i) {
        m.sites[i] = L.sites[i];
        m.sites[i].label = i == 0 ? 'A' : 'B';
        if (!L.hasSite[i]) m.sites[i] = {i == 0 ? 'A' : 'B', mid.x + (i == 0 ? 8.0f : -8.0f), 0.0f, mid.z, 4.5f};
    }

    for (const Brush& b : L.brushes) {
        if (b.type == BrushType::Box || b.type == BrushType::Cylinder) {
            m.boxes.push_back({b.mn.x, b.mx.x, b.mn.y, b.mx.y, b.mn.z, b.mx.z, b.kind, b.mat});
            m.boxes.back().inModel = b.inModel;
            if (b.type == BrushType::Cylinder) m.boxes.back().shape = BoxShape::Cylinder;
        } else if (b.type == BrushType::Ramp) {
            MapRamp r{b.mn.x, b.mx.x, b.mn.z, b.mx.z, b.mn.y, b.mx.y, false, b.mat};
            r.inModel = b.inModel;
            if (b.dir == RiseDir::PosX || b.dir == RiseDir::NegX) r.alongX = true;
            if (b.dir == RiseDir::NegZ || b.dir == RiseDir::NegX) std::swap(r.y0, r.y1);
            m.ramps.push_back(r);
        } else {
            // Stairs: a run of solid steps, each low enough (< step height) to walk straight up. Solid down to the
            // base, so the sides and underside block like a real staircase.
            float h = b.mx.y - b.mn.y;
            bool alongX = b.dir == RiseDir::PosX || b.dir == RiseDir::NegX;
            bool neg = b.dir == RiseDir::NegZ || b.dir == RiseDir::NegX;
            float lo = alongX ? b.mn.x : b.mn.z, hi = alongX ? b.mx.x : b.mx.z;
            float run = hi - lo;
            int n = std::max(1, static_cast<int>(std::ceil(h / 0.25f)));
            float tread = run / n;
            for (int i = 0; i < n; ++i) {
                float a0 = neg ? hi - (i + 1) * tread : lo + i * tread;
                float a1 = a0 + tread;
                float top = b.mn.y + h * (i + 1) / n;
                MapBox s{};
                if (alongX) s = {a0, a1, b.mn.y, top, b.mn.z, b.mx.z, BoxKind::Platform, b.mat};
                else s = {b.mn.x, b.mx.x, b.mn.y, top, a0, a1, BoxKind::Platform, b.mat};
                s.inModel = b.inModel;
                m.boxes.push_back(s);
            }
        }
    }

    // Props: solid stand-ins for the game, detailed meshes for the renderer.
    m.props = L.props;
    if (m.props.size() > prop::kMaxProps) m.props.resize(prop::kMaxProps);
    for (MapProp& p : m.props) clampProp(p);
    addPropColliders(m);

    // Bot patrol routes and callouts, generated when the author didn't place any.
    Vec3 tc = centroid(L.spawnsT, Vec3{mid.x, 0.0f, 4.0f});
    Vec3 cc = centroid(L.spawnsCT, Vec3{mid.x, 0.0f, L.depth - 4.0f});
    m.patrolT = L.patrolT;
    m.patrolCT = L.patrolCT;
    auto onFloor = [&](Vec3 p) {
        p.y = sampleTerrainY(m, p.x, p.z);
        return p;
    };
    for (int i = 0; i < 2; ++i) {
        Vec3 s{m.sites[i].x, m.sites[i].y, m.sites[i].z};
        if (L.patrolT.empty()) {
            m.patrolT.push_back(onFloor((tc + s) * 0.5f));
            m.patrolT.push_back(s);
        }
        if (L.patrolCT.empty()) {
            m.patrolCT.push_back(s);
            m.patrolCT.push_back(onFloor((cc + s) * 0.5f));
        }
    }
    // Lights: the author's, plus one under every glowing light panel (brighter for bigger panels) and one in the head
    // of every street lamp.
    m.lights = L.lights;
    for (const MapProp& p : m.props) {
        const PropModelDef* d = propModelOf(p);
        if (!d || !d->lamp) continue;
        const float c = std::cos(p.yaw), s = std::sin(p.yaw);
        MapLight l;
        l.pos = {p.x + d->light.x * c + d->light.z * s, p.y + d->light.y, p.z - d->light.x * s + d->light.z * c};
        l.color = {1.0f, 0.86f, 0.66f};
        l.intensity = 7.0f;
        l.range = 12.0f;
        m.lights.push_back(l);
    }
    for (const Brush& b : L.brushes) {
        if (b.mat != SurfaceMat::DevLight) continue;
        float area = std::max((b.mx.x - b.mn.x) * (b.mx.z - b.mn.z), 0.2f);
        MapLight l;
        l.pos = {(b.mn.x + b.mx.x) * 0.5f, b.mn.y - 0.35f, (b.mn.z + b.mx.z) * 0.5f};
        if (b.mn.y < 0.5f) l.pos.y = b.mx.y + 0.35f; // a panel on the floor lights upward
        l.color = {1.0f, 0.95f, 0.86f};
        l.intensity = std::clamp(3.0f + 3.0f * area, 3.0f, 18.0f);
        l.range = std::clamp(6.0f + 2.0f * std::sqrt(area), 6.0f, 14.0f);
        m.lights.push_back(l);
    }
    m.callouts = L.callouts;
    m.defaultMood = L.defaultMood;
    m.defaultWeather = L.defaultWeather;
    if (m.callouts.empty()) {
        auto zone = [&](const char* n, Vec3 c, float r) {
            m.callouts.push_back({n, c.x - r, c.x + r, c.z - r, c.z + r});
        };
        zone("A Site", {m.sites[0].x, 0, m.sites[0].z}, 7.0f);
        zone("B Site", {m.sites[1].x, 0, m.sites[1].z}, 7.0f);
        if (!L.spawnsT.empty()) zone("T Spawn", tc, 8.0f);
        if (!L.spawnsCT.empty()) zone("CT Spawn", cc, 8.0f);
        zone("Mid", mid, std::max(L.width, L.depth) * 0.18f);
    }
    return m;
}

LevelData levelFromGameMap(const GameMap& m) {
    LevelData L;
    L.name = m.name;
    L.width = m.width;
    L.depth = m.depth;
    L.ground = m.ground;
    L.defaultMood = m.defaultMood;
    L.defaultWeather = m.defaultWeather;
    L.model = m.visualModel;
    L.sounds = m.sounds;
    L.stationSpots = m.stationSpots;
    L.hasFlag = m.hasFlag;
    L.flagSpot = m.flagSpot;
    L.hasExtract = m.hasExtract;
    L.extractSpot = m.extractSpot;
    L.extractRadius = m.extractRadius;
    for (const MapBox& b : m.boxes) {
        if (b.prop) continue; // a prop's collision stand-in, not part of the level
        Brush br;
        br.type = BrushType::Box;
        br.kind = b.kind;
        br.mat = b.mat;
        br.mn = {b.minX, b.minY, b.minZ};
        br.mx = {b.maxX, b.maxY, b.maxZ};
        br.inModel = b.inModel;
        L.brushes.push_back(br);
    }
    for (const MapRamp& r : m.ramps) {
        Brush br;
        br.type = BrushType::Ramp;
        br.mat = r.mat;
        br.mn = {r.minX, std::min(r.y0, r.y1), r.minZ};
        br.mx = {r.maxX, std::max(r.y0, r.y1), r.maxZ};
        bool up = r.y1 >= r.y0;
        br.dir = r.alongX ? (up ? RiseDir::PosX : RiseDir::NegX) : (up ? RiseDir::PosZ : RiseDir::NegZ);
        br.inModel = r.inModel;
        L.brushes.push_back(br);
    }
    L.spawnsT = m.spawnsT;
    L.spawnsCT = m.spawnsCT;
    for (int i = 0; i < 2; ++i) {
        L.sites[i] = m.sites[i];
        L.hasSite[i] = true;
    }
    L.patrolT = m.patrolT;
    L.patrolCT = m.patrolCT;
    L.callouts = m.callouts;
    L.lights = m.lights;
    // Give each prop its look for keeps, so deleting one in the editor doesn't reshuffle the others.
    L.props = m.props;
    for (size_t i = 0; i < L.props.size(); ++i)
        if (L.props[i].seed == 0) L.props[i].seed = static_cast<uint32_t>(i + 1);
    return L;
}

LevelData makeStarterLevel() {
    LevelData L;
    L.name = "vp_custom";
    L.width = 48.0f;
    L.depth = 56.0f;
    L.ground = SurfaceMat::DevFloor;
    auto box = [&](float x0, float y0, float z0, float x1, float y1, float z1, BoxKind k, SurfaceMat m) {
        Brush b;
        b.kind = k;
        b.mat = m;
        b.mn = {x0, y0, z0};
        b.mx = {x1, y1, z1};
        L.brushes.push_back(b);
    };
    const float W = L.width, D = L.depth, H = 5.0f, t = 0.5f;
    box(0, 0, 0, W, H, t, BoxKind::Wall, SurfaceMat::DevOrange);
    box(0, 0, D - t, W, H, D, BoxKind::Wall, SurfaceMat::DevOrange);
    box(0, 0, 0, t, H, D, BoxKind::Wall, SurfaceMat::DevOrange);
    box(W - t, 0, 0, W, H, D, BoxKind::Wall, SurfaceMat::DevOrange);
    // A dividing wall with a doorway down the middle, and some cover.
    box(t, 0, 27.5f, 18.0f, 3.5f, 28.5f, BoxKind::Wall, SurfaceMat::DevGrey);
    box(30.0f, 0, 27.5f, W - t, 3.5f, 28.5f, BoxKind::Wall, SurfaceMat::DevGrey);
    box(22.5f, 0, 22.0f, 25.5f, 1.2f, 24.0f, BoxKind::Crate, SurfaceMat::DevOrange);
    box(21.0f, 0, 33.0f, 23.0f, 1.2f, 35.0f, BoxKind::Crate, SurfaceMat::DevOrange);
    box(9.0f, 0, 40.0f, 11.0f, 1.2f, 42.0f, BoxKind::Crate, SurfaceMat::DevWhite);
    box(37.0f, 0, 40.0f, 39.0f, 1.2f, 42.0f, BoxKind::Crate, SurfaceMat::DevWhite);
    for (int i = 0; i < 5; ++i) {
        L.spawnsT.push_back({16.0f + i * 4.0f, 0.0f, 4.0f, 0.0f});
        L.spawnsCT.push_back({16.0f + i * 4.0f, 0.0f, D - 4.0f, kPi});
    }
    L.sites[0] = {'A', 38.0f, 0.0f, 44.0f, 4.5f};
    L.sites[1] = {'B', 10.0f, 0.0f, 44.0f, 4.5f};
    L.hasSite[0] = L.hasSite[1] = true;
    L.hasFlag = true;
    L.flagSpot = {W * 0.5f, 0.0f, D - 6.0f};
    L.hasExtract = true;
    L.extractSpot = {W * 0.5f, 0.0f, 6.0f};
    L.extractRadius = 3.5f;
    ensureLevelAiPlayable(L);
    return L;
}

// ---------------------------------------------------------------------------------------------
// Starter maps for the editor's New map: a town of the chosen size, or empty ground
// ---------------------------------------------------------------------------------------------

namespace {

const float kTownSizes[3] = {64.0f, 112.0f, 176.0f};

struct Rect {
    float x0, z0, x1, z1;
    float w() const { return x1 - x0; }
    float d() const { return z1 - z0; }
    float cx() const { return (x0 + x1) * 0.5f; }
    float cz() const { return (z0 + z1) * 0.5f; }
};

struct Town {
    LevelData& L;
    uint32_t rng;
    int group = 1;

    float rnd() {
        rng = rng * 1664525u + 1013904223u;
        return (rng >> 8) / 16777216.0f;
    }
    int pick(int n) { return std::min(n - 1, static_cast<int>(rnd() * n)); }

    void box(float x0, float y0, float z0, float x1, float y1, float z1, BoxKind k, SurfaceMat m, int g = 0,
             BrushType t = BrushType::Box, RiseDir d = RiseDir::PosZ) {
        if (x1 - x0 < 0.02f || y1 - y0 < 0.002f || z1 - z0 < 0.02f) return;
        Brush b;
        b.type = t;
        b.kind = k;
        b.mat = m;
        b.mn = {x0, y0, z0};
        b.mx = {x1, y1, z1};
        b.dir = d;
        b.group = g;
        L.brushes.push_back(b);
    }
    bool prop(const char* key, float x, float y, float z, float yaw) {
        const int i = propModelIndex(key);
        if (i < 0 || L.props.size() >= prop::kMaxProps) return false;
        MapProp p;
        p.type = PropType::Model;
        p.variant = i;
        p.x = x;
        p.y = y;
        p.z = z;
        p.yaw = yaw;
        p.seed = static_cast<uint32_t>(L.props.size() + 1);
        L.props.push_back(p);
        return true;
    }
    void light(float x, float y, float z, float intensity, float range) {
        MapLight l;
        l.pos = {x, y, z};
        l.color = {1.0f, 0.90f, 0.75f};
        l.intensity = intensity;
        l.range = range;
        L.lights.push_back(l);
    }

    // A wall along X (or Z) from a0 to a1, between f0 and f1 across, with door and window openings cut into it; doors
    // get a door that opens by itself.
    struct Opening {
        float c, w, bottom, h;
        bool door;
    };
    void wall(bool alongX, float f0, float f1, float a0, float a1, float y0, float h, SurfaceMat m, std::vector<Opening> ops, int g) {
        std::sort(ops.begin(), ops.end(), [](const Opening& a, const Opening& b) { return a.c < b.c; });
        auto piece = [&](float p0, float p1, float yA, float yB) {
            if (alongX) box(p0, yA, f0, p1, yB, f1, BoxKind::Wall, m, g);
            else box(f0, yA, p0, f1, yB, p1, BoxKind::Wall, m, g);
        };
        float cur = a0;
        for (Opening o : ops) {
            if (o.door) o.c = navDoorCentre(o.c); // (so bots can walk through it)
            const float o0 = o.c - o.w * 0.5f, o1 = o.c + o.w * 0.5f;
            if (o0 < cur + 0.2f || o1 > a1 - 0.2f) continue;
            piece(cur, o0, y0, y0 + h);
            piece(o0, o1, y0 + o.bottom + o.h, y0 + h);
            if (o.bottom > 0.0f) piece(o0, o1, y0, y0 + o.bottom);
            if (o.door && L.props.size() < prop::kMaxProps) {
                MapProp p;
                p.type = PropType::Door;
                p.x = alongX ? o.c : (f0 + f1) * 0.5f;
                p.z = alongX ? (f0 + f1) * 0.5f : o.c;
                p.y = y0;
                p.yaw = alongX ? 0.0f : kPi * 0.5f;
                p.length = o.w;
                p.count = static_cast<int>(std::lround(o.h * 100.0f));
                p.variant = rnd() < 0.3f ? 1 : 0;
                p.seed = static_cast<uint32_t>(L.props.size() + 1);
                L.props.push_back(p);
            } else if (!o.door) {
                // Breakable, shoot-through translucent glass pane centered inside the cut-out window opening.
                const float mid = (f0 + f1) * 0.5f;
                const float halfT = 0.03f;
                if (alongX) box(o0, y0 + o.bottom, mid - halfT, o1, y0 + o.bottom + o.h, mid + halfT, BoxKind::Wall, SurfaceMat::Glass, g);
                else box(mid - halfT, y0 + o.bottom, o0, mid + halfT, y0 + o.bottom + o.h, o1, BoxKind::Wall, SurfaceMat::Glass, g);
            }
            cur = o1;
        }
        piece(cur, a1, y0, y0 + h);
    }

    // Windows every ~3.5 m along a wall, leaving room for a door at doorAt (or none).
    std::vector<Opening> windows(float a0, float a1, float doorAt, bool withDoor) {
        std::vector<Opening> ops;
        if (withDoor) ops.push_back({doorAt, 1.4f, 0.0f, 2.2f, true});
        const float span = a1 - a0;
        const int n = std::max(0, static_cast<int>((span - 1.0f) / 3.5f));
        for (int i = 0; i < n; ++i) {
            const float c = a0 + span * (i + 1) / (n + 1);
            if (withDoor && std::fabs(c - doorAt) < 2.2f) continue;
            ops.push_back({c, 1.2f, 1.0f, 1.2f, false});
        }
        return ops;
    }

    // An enterable building: brick or plaster walls with windows, doors on the sides in `doors` (bit 0 south, 1 north,
    // 2 west, 3 east), a tiled floor, stairs and an upper floor when it has two storeys, and a flat roof to stand on.
    void building(const Rect& r, int storeys, int doors) {
        const float H = 3.2f, t = 0.3f;
        const SurfaceMat m = rnd() < 0.55f ? SurfaceMat::Brick : SurfaceMat::Plaster;
        const int g = group++;
        // Two storeys: the stairs run up inside the west wall; a west door that would open onto them goes east instead.
        if (storeys > 1 && (doors & 4) && navDoorCentre(r.cz()) - 0.7f < r.z0 + t + 1.2f + H * 1.45f + 0.3f) doors = (doors & ~4) | 8;
        box(r.x0 + t, 0.0f, r.z0 + t, r.x1 - t, 0.05f, r.z1 - t, BoxKind::Platform, SurfaceMat::FloorTile, g);
        for (int s = 0; s < storeys; ++s) {
            const float y0 = s * H;
            const bool ground = s == 0;
            wall(true, r.z0, r.z0 + t, r.x0, r.x1, y0, H, m, windows(r.x0, r.x1, r.cx(), ground && (doors & 1)), g);
            wall(true, r.z1 - t, r.z1, r.x0, r.x1, y0, H, m, windows(r.x0, r.x1, r.cx(), ground && (doors & 2)), g);
            wall(false, r.x0, r.x0 + t, r.z0 + t, r.z1 - t, y0, H, m, windows(r.z0 + t, r.z1 - t, r.cz(), ground && (doors & 4)), g);
            wall(false, r.x1 - t, r.x1, r.z0 + t, r.z1 - t, y0, H, m, windows(r.z0 + t, r.z1 - t, r.cz(), ground && (doors & 8)), g);
            light(r.cx(), y0 + H - 0.5f, r.cz(), 4.0f, std::max(r.w(), r.d()) * 0.6f);
            // A crate or two for cover inside.
            // (in a corner quarter, clear of the doorways in the middle of each wall)
            const float cx = rnd() < 0.5f ? r.x0 + t + 2.0f : r.x1 - t - 3.1f;
            const float cz = rnd() < 0.5f ? r.z0 + t + 2.0f + (s == 0 ? 0.0f : 0.0f) : r.z1 - t - 3.1f;
            box(cx, y0, cz, cx + 1.1f, y0 + 1.1f, cz + 1.1f, BoxKind::Crate, SurfaceMat::WoodCrate, g);
        }
        if (storeys > 1) {
            // Stairs up the inside of the west wall, and the upper floor around their opening.
            const float sx0 = r.x0 + t, sx1 = sx0 + 1.3f, sz0 = r.z0 + t + 1.2f, run = H * 1.45f, sz1 = sz0 + run;
            box(sx0, 0.0f, sz0, sx1, H, sz1, BoxKind::Platform, SurfaceMat::Concrete, g, BrushType::Stairs, RiseDir::PosZ);
            const float fy0 = H - 0.2f, fy1 = H;
            box(sx1, fy0, r.z0 + t, r.x1 - t, fy1, r.z1 - t, BoxKind::Platform, SurfaceMat::FloorTile, g);
            box(sx0, fy0, sz1, sx1, fy1, r.z1 - t, BoxKind::Platform, SurfaceMat::FloorTile, g);
            box(sx0, fy0, r.z0 + t, sx1, fy1, sz0, BoxKind::Platform, SurfaceMat::FloorTile, g);
        }
        box(r.x0, storeys * H, r.z0, r.x1, storeys * H + 0.25f, r.z1, BoxKind::Platform, SurfaceMat::Concrete, g);
    }

    // Model buildings from one category in a row along the lot's road side, fronts to the road (side 0 south, 1 north,
    // 2 west, 3 east), as many as fit.
    void row(const Rect& lot, int side, const std::vector<std::string>& categories) {
        std::vector<int> pool;
        const auto& cat = propModels();
        for (size_t i = 0; i < cat.size(); ++i)
            if (std::find(categories.begin(), categories.end(), cat[i].category) != categories.end()) pool.push_back(static_cast<int>(i));
        if (pool.empty()) return;
        const bool alongX = side < 2;
        const float yaw = side == 0 ? kPi : side == 1 ? 0.0f : side == 2 ? -kPi * 0.5f : kPi * 0.5f;
        const float len = alongX ? lot.w() : lot.d(), depth = alongX ? lot.d() : lot.w();
        float cur = 0.0f;
        for (int tries = 0; tries < 40 && cur < len - 4.0f; ++tries) {
            const int idx = pool[pick(static_cast<int>(pool.size()))];
            MapProp p;
            p.type = PropType::Model;
            p.variant = idx;
            p.yaw = yaw;
            const MapBox b = propCollider(p); // at the origin
            const float pw = alongX ? b.maxX - b.minX : b.maxZ - b.minZ, pd = alongX ? b.maxZ - b.minZ : b.maxX - b.minX;
            if (pw > len - cur || pd > depth - 0.5f || pw < 4.0f) continue;
            // Front edge on the lot's road side, left edge at `cur`.
            float x, z;
            if (alongX) {
                x = lot.x0 + cur - b.minX;
                z = side == 0 ? lot.z0 - b.minZ : lot.z1 - b.maxZ;
            } else {
                z = lot.z0 + cur - b.minZ;
                x = side == 2 ? lot.x0 - b.minX : lot.x1 - b.maxX;
            }
            prop(cat[idx].key.c_str(), x, 0.0f, z, yaw);
            cur += pw + 0.6f;
        }
    }

    void park(const Rect& lot) {
        box(lot.x0, 0.0f, lot.cz() - 1.0f, lot.x1, 0.03f, lot.cz() + 1.0f, BoxKind::Platform, SurfaceMat::Gravel);
        box(lot.cx() - 1.0f, 0.0f, lot.z0, lot.cx() + 1.0f, 0.03f, lot.cz() - 1.0f, BoxKind::Platform, SurfaceMat::Gravel);
        box(lot.cx() - 1.0f, 0.0f, lot.cz() + 1.0f, lot.cx() + 1.0f, 0.03f, lot.z1, BoxKind::Platform, SurfaceMat::Gravel);
        static const char* trees[] = {"oak_oak_tree_small", "oak_oak_tree_medium", "oak_oak_tree_large", "bare_tree_bare_tree_1",
                                      "oak_oak_tree_medium"};
        for (int q = 0; q < 4; ++q) { // a tree or two in each quarter
            const float qx = q & 1 ? lot.cx() + 2.0f : lot.x0 + 1.5f, qz = q & 2 ? lot.cz() + 2.0f : lot.z0 + 1.5f;
            const float qw = lot.w() * 0.5f - 3.5f, qd = lot.d() * 0.5f - 3.5f;
            if (qw < 1.0f || qd < 1.0f) continue;
            const int n = 1 + pick(2);
            for (int k = 0; k < n; ++k) prop(trees[pick(5)], qx + rnd() * qw, 0.0f, qz + rnd() * qd, rnd() * kTwoPi);
        }
        prop("park_bench", lot.cx() + 3.0f, 0.03f, lot.cz() - 1.6f, 0.0f);
        prop("park_bench", lot.cx() - 3.0f, 0.03f, lot.cz() + 1.6f, kPi);
        prop("street_props_litter_bin", lot.cx() + 1.6f, 0.03f, lot.cz() - 1.6f, 0.0f);
    }

    void parking(const Rect& lot) {
        box(lot.x0, 0.0f, lot.z0, lot.x1, 0.02f, lot.z1, BoxKind::Platform, SurfaceMat::Asphalt);
        static const char* cars[] = {"car_fairheaven", "car_negotiator", "car_taxi", "car_kiri", "car_police", "car_van"};
        for (float x = lot.x0 + 2.0f; x < lot.x1 - 2.0f; x += 3.2f) {
            box(x - 1.6f, 0.02f, lot.z0 + 0.5f, x - 1.48f, 0.026f, lot.z0 + 5.5f, BoxKind::Platform, SurfaceMat::LineWhite);
            if (rnd() < 0.5f) prop(cars[pick(6)], x, 0.02f, lot.z0 + 3.0f, rnd() < 0.5f ? 0.0f : kPi);
        }
    }

    void yard(const Rect& lot) {
        box(lot.x0, 0.0f, lot.z0, lot.x1, 0.03f, lot.z1, BoxKind::Platform, SurfaceMat::Gravel);
        row(lot, 1, {"Industrial"});
        for (int k = 0; k < 3; ++k)
            prop("shipping_container", lot.x0 + 4.0f + rnd() * std::max(0.1f, lot.w() - 8.0f), 0.03f, lot.z0 + 3.0f + k * 3.4f,
                 rnd() < 0.5f ? kPi * 0.5f : -kPi * 0.5f);
    }
};

} // namespace

LevelData makeEmptyLevel(int size) {
    LevelData L;
    L.name = "vp_custom";
    L.width = L.depth = kTownSizes[std::clamp(size, 0, 2)];
    L.ground = SurfaceMat::Grass;
    const float W = L.width;
    for (int i = 0; i < 5; ++i) {
        L.spawnsT.push_back({W * 0.5f - 6.0f + i * 3.0f, 0.0f, 4.0f, 0.0f});
        L.spawnsCT.push_back({W * 0.5f - 6.0f + i * 3.0f, 0.0f, W - 4.0f, kPi});
    }
    L.sites[0] = {'A', W * 0.72f, 0.0f, W * 0.6f, 4.5f};
    L.sites[1] = {'B', W * 0.28f, 0.0f, W * 0.6f, 4.5f};
    L.hasSite[0] = L.hasSite[1] = true;
    L.hasFlag = true;
    L.flagSpot = {W * 0.5f, 0.0f, W - 6.0f};
    L.hasExtract = true;
    L.extractSpot = {W * 0.5f, 0.0f, 6.0f};
    L.extractRadius = 3.5f;
    return L;
}

LevelData makeTownLevel(int size, int storeys, uint32_t seed) {
    size = std::clamp(size, 0, 2);
    storeys = std::clamp(storeys, 1, 2);
    LevelData L = makeEmptyLevel(size);
    L.spawnsT.clear();
    L.spawnsCT.clear();
    L.name = "vp_town";
    Town T{L, seed * 2654435761u + 12345u};
    const float W = L.width, lane = 3.5f, walk = 2.5f, edge = 1.0f;
    const int N = size + 1, B = N + 1; // roads per direction, blocks per direction

    // Boundary wall.
    const int gw = T.group++;
    T.box(0.0f, 0.0f, 0.0f, W, 3.0f, 0.5f, BoxKind::Wall, SurfaceMat::Concrete, gw);
    T.box(0.0f, 0.0f, W - 0.5f, W, 3.0f, W, BoxKind::Wall, SurfaceMat::Concrete, gw);
    T.box(0.0f, 0.0f, 0.5f, 0.5f, 3.0f, W - 0.5f, BoxKind::Wall, SurfaceMat::Concrete, gw);
    T.box(W - 0.5f, 0.0f, 0.5f, W, 3.0f, W - 0.5f, BoxKind::Wall, SurfaceMat::Concrete, gw);

    // Roads: N along X and N along Z; the Z roads' asphalt stops at the crossings (no overlapping surfaces).
    std::vector<float> roads(N);
    for (int i = 0; i < N; ++i) roads[i] = std::round(W * (i + 1) / (N + 1));
    const int gr = T.group++;
    for (float r : roads) {
        T.box(0.5f, 0.0f, r - lane, W - 0.5f, 0.02f, r + lane, BoxKind::Platform, SurfaceMat::Asphalt, gr);
        float prev = 0.5f;
        for (float c : roads) {
            T.box(r - lane, 0.0f, prev, r + lane, 0.02f, c - lane, BoxKind::Platform, SurfaceMat::Asphalt, gr);
            prev = c + lane;
        }
        T.box(r - lane, 0.0f, prev, r + lane, 0.02f, W - 0.5f, BoxKind::Platform, SurfaceMat::Asphalt, gr);
    }
    // Lane lines between the crossings.
    std::vector<float> stops{0.5f};
    for (float c : roads) {
        stops.push_back(c - lane - walk);
        stops.push_back(c + lane + walk);
    }
    stops.push_back(W - 0.5f);
    for (float r : roads)
        for (size_t s = 0; s + 1 < stops.size(); s += 2) {
            const float a0 = stops[s] + 1.0f, a1 = stops[s + 1] - 1.0f;
            for (float d = a0; d + 3.0f <= a1; d += 7.5f) {
                T.box(d, 0.02f, r - 0.07f, d + 3.0f, 0.026f, r + 0.07f, BoxKind::Platform, SurfaceMat::LineYellow, gr);
                T.box(r - 0.07f, 0.02f, d, r + 0.07f, 0.026f, d + 3.0f, BoxKind::Platform, SurfaceMat::LineYellow, gr);
            }
        }

    // Blocks between the roads, with sidewalks round their road sides; what stands on each lot.
    std::vector<float> lo{0.5f}, hi;
    for (float r : roads) {
        hi.push_back(r - lane);
        lo.push_back(r + lane);
    }
    hi.push_back(W - 0.5f);
    const int tBlock = B / 2, ctBlock = B - 1 - B / 2;
    const int gs = T.group++;
    // The building blocks first (site A goes in the first), then the rest by a fixed plan.
    enum Kind { Building, Shops, Townhouses, Park, Parking, Yard, Plaza };
    for (int j = 0; j < B; ++j)
        for (int i = 0; i < B; ++i) {
            Rect blk{lo[i], lo[j], hi[i], hi[j]};
            const bool roadS = j > 0, roadN = j < B - 1, roadW = i > 0, roadE = i < B - 1;
            if (roadS) T.box(blk.x0, 0.0f, blk.z0, blk.x1, 0.15f, blk.z0 + walk, BoxKind::Platform, SurfaceMat::Sidewalk, gs);
            if (roadN) T.box(blk.x0, 0.0f, blk.z1 - walk, blk.x1, 0.15f, blk.z1, BoxKind::Platform, SurfaceMat::Sidewalk, gs);
            const float wz0 = roadS ? blk.z0 + walk : blk.z0, wz1 = roadN ? blk.z1 - walk : blk.z1;
            if (roadW) T.box(blk.x0, 0.0f, wz0, blk.x0 + walk, 0.15f, wz1, BoxKind::Platform, SurfaceMat::Sidewalk, gs);
            if (roadE) T.box(blk.x1 - walk, 0.0f, wz0, blk.x1, 0.15f, wz1, BoxKind::Platform, SurfaceMat::Sidewalk, gs);
            Rect lot{roadW ? blk.x0 + walk + edge : blk.x0 + edge, roadS ? blk.z0 + walk + edge : blk.z0 + edge,
                     roadE ? blk.x1 - walk - edge : blk.x1 - edge, roadN ? blk.z1 - walk - edge : blk.z1 - edge};
            // Street lamps along the sidewalks (arms over the road), a hydrant now and then.
            auto lamps = [&](bool alongX, float fixed, float a0, float a1, float yaw) {
                for (float a = a0 + 4.0f; a < a1 - 3.0f; a += 18.0f) {
                    T.prop(T.rnd() < 0.7f ? "street_lamp" : "lamp_post", alongX ? a : fixed, 0.15f, alongX ? fixed : a, yaw);
                    if (T.rnd() < 0.3f) T.prop("street_props_fire_hydrant_red", alongX ? a + 1.5f : fixed, 0.15f, alongX ? fixed : a + 1.5f, 0.0f);
                }
            };
            if (roadS) lamps(true, blk.z0 + 0.6f, blk.x0, blk.x1, -kPi * 0.5f);
            if (roadN) lamps(true, blk.z1 - 0.6f, blk.x0, blk.x1, kPi * 0.5f);
            if (roadW) lamps(false, blk.x0 + 0.6f, wz0, wz1, 0.0f);
            if (roadE) lamps(false, blk.x1 - 0.6f, wz0, wz1, kPi);

            Kind kind;
            if (i == tBlock && j == 0) kind = Plaza;
            else if (i == ctBlock && j == B - 1) kind = Plaza;
            else if (i == B - 1 && j == B / 2) kind = Building;               // site A
            else if (i == 0 && j == (B - 1) / 2) kind = Park;                 // site B
            else {
                static const Kind plan[] = {Building, Shops, Townhouses, Parking, Building, Yard, Park, Shops, Townhouses};
                kind = plan[(i * 3 + j * 5) % 9];
            }
            if (kind == Plaza) {
                T.box(lot.x0, 0.0f, lot.z0, lot.x1, 0.15f, lot.z1, BoxKind::Platform, SurfaceMat::Sidewalk, gs);
                const bool south = j == 0;
                const float sz = south ? lot.z0 + 3.0f : lot.z1 - 3.0f;
                for (int k = 0; k < 5; ++k) {
                    SpawnPoint sp{lot.cx() - 6.0f + k * 3.0f, 0.15f, sz, south ? 0.0f : kPi};
                    (south ? L.spawnsT : L.spawnsCT).push_back(sp);
                }
                // Cover in front of the spawns.
                const float cz = south ? sz + 6.0f : sz - 6.0f;
                T.prop("shipping_container", lot.cx() - 7.0f, 0.15f, cz, kPi * 0.5f);
                T.prop("street_props_dumpster", lot.cx() + 5.0f, 0.15f, cz, 0.0f);
                T.prop(T.rnd() < 0.5f ? "car_van" : "car_taxi", lot.cx() + 9.0f, 0.15f, cz + (south ? 2.0f : -2.0f), 0.3f);
                if (!south) {
                    L.hasFlag = true;
                    L.flagSpot = {lot.cx(), 0.15f, lot.z1 - 1.5f};
                } else {
                    L.hasExtract = true;
                    L.extractSpot = {lot.cx(), 0.15f, lot.z0 + 1.5f};
                    L.extractRadius = 3.5f;
                }
            } else if (kind == Building) {
                const float bw = std::min(lot.w(), 22.0f), bd = std::min(lot.d(), 16.0f);
                Rect b{lot.cx() - bw * 0.5f, lot.cz() - bd * 0.5f, lot.cx() + bw * 0.5f, lot.cz() + bd * 0.5f};
                int doors = (roadS ? 1 : 0) | (roadN ? 2 : 0) | (roadW ? 4 : 0) | (roadE ? 8 : 0);
                if (!doors) doors = 1;
                T.building(b, storeys, doors);
                if (i == B - 1 && j == B / 2) L.sites[0] = {'A', b.cx() + 1.5f, 0.05f, b.cz(), 3.5f};
            } else if (kind == Shops) {
                T.row(lot, roadS ? 0 : 1, {"Shops", "Houses"});
            } else if (kind == Townhouses) {
                T.row(lot, roadN ? 1 : 0, {"Townhouses"});
            } else if (kind == Park) {
                T.park(lot);
                if (i == 0 && j == (B - 1) / 2) L.sites[1] = {'B', lot.cx(), 0.03f, lot.cz(), 4.5f};
            } else if (kind == Parking) {
                T.parking(lot);
            } else {
                T.yard(lot);
            }
        }
    // Cars parked along the kerbs.
    static const char* cars[] = {"car_fairheaven", "car_negotiator", "car_taxi", "car_kiri", "car_police", "car_van"};
    for (float r : roads)
        for (size_t s = 0; s + 1 < stops.size(); s += 2)
            for (float a = stops[s] + 4.0f; a < stops[s + 1] - 4.0f; a += 11.0f) {
                if (T.rnd() < 0.35f) T.prop(cars[T.pick(6)], a, 0.02f, r + (T.rnd() < 0.5f ? -1 : 1) * (lane - 1.2f), kPi * 0.5f);
                if (T.rnd() < 0.35f) T.prop(cars[T.pick(6)], r + (T.rnd() < 0.5f ? -1 : 1) * (lane - 1.2f), 0.02f, a, 0.0f);
            }
    for (float a : roads)
        for (float b : roads) L.sounds.push_back({AmbientKind::Traffic, {a, 1.5f, b}, 34.0f, 1.0f});
    if (L.spawnsT.empty()) L.spawnsT = makeEmptyLevel(size).spawnsT;
    if (L.spawnsCT.empty()) L.spawnsCT = makeEmptyLevel(size).spawnsCT;
    // Guarantee every generated town seed has clear, unobstructed spawns and AI-reachable objectives.
    ensureLevelAiPlayable(L);
    return L;
}

// ---------------------------------------------------------------------------------------------
// Downtown: the finished town map. levels\downtown.lvl was written by this once (Vectorpoint.exe --write-downtown);
// from then on the file is the map, opened and changed in the editor like any other.
// ---------------------------------------------------------------------------------------------

LevelData makeDowntownLevel() {
    LevelData L;
    L.name = "vp_downtown";
    // The streets are 128 x 144 m. A 20 m margin round them holds the buildings that close the town off; the edge of
    // play is a wall 3 m into that margin (inside those buildings, so it is only seen in the gaps between them).
    const float O = 20.0f, PW = 128.0f, PD = 144.0f;
    L.width = PW + 2.0f * O;
    L.depth = PD + 2.0f * O;
    L.ground = SurfaceMat::Grass;
    Town T{L, 0x5EED2026u};
    using K = BoxKind;
    using M = SurfaceMat;
    // Everything below is in street coordinates (x 0..128 east, z 0..144 north); these add the margin.
    auto box = [&](float x0, float y0, float z0, float x1, float y1, float z1, K k, M m, int g = 0, BrushType t = BrushType::Box,
                   RiseDir d = RiseDir::PosZ) { T.box(x0 + O, y0, z0 + O, x1 + O, y1, z1 + O, k, m, g, t, d); };
    auto prop = [&](const char* key, float x, float y, float z, float yaw) { T.prop(key, x + O, y, z + O, yaw); };
    auto rect = [&](float x0, float z0, float x1, float z1) { return Rect{x0 + O, z0 + O, x1 + O, z1 + O}; };
    auto spot = [&](float x, float y, float z, float yaw) { return SpawnPoint{x + O, y, z + O, yaw}; };
    auto kit = [&](PropType type, float x, float y, float z, float yaw, int count, int variant, float length = 0.0f) {
        MapProp p;
        p.type = type;
        p.x = x + O;
        p.y = y;
        p.z = z + O;
        p.yaw = yaw;
        p.count = count;
        p.variant = variant;
        p.length = length;
        p.seed = static_cast<uint32_t>(L.props.size() + 1);
        L.props.push_back(p);
    };
    const float E = kPi * 0.5f; // yaw facing east (+x); west -E, north 0, south kPi
    const float lane = 3.5f, walk = 2.5f, kerb = 0.15f;
    const float rz[2] = {34.0f, 96.0f}; // Station Road, Union Avenue (east-west, the whole width)
    const float rx[2] = {34.0f, 94.0f}; // Mill Street, Market Street (north-south, from Station Road to the north edge)

    // ---- The edge of play
    const int gw = T.group++;
    box(-3.5f, 0.0f, -3.5f, PW + 3.5f, 6.0f, -3.0f, K::Wall, M::Brick, gw);
    box(-3.5f, 0.0f, PD + 3.0f, PW + 3.5f, 6.0f, PD + 3.5f, K::Wall, M::Brick, gw);
    box(-3.5f, 0.0f, -3.0f, -3.0f, 6.0f, PD + 3.0f, K::Wall, M::Brick, gw);
    box(PW + 3.0f, 0.0f, -3.0f, PW + 3.5f, 6.0f, PD + 3.0f, K::Wall, M::Brick, gw);

    // ---- Roads: asphalt (the north-south roads stop at the crossings), yellow centre dashes, zebra crossings
    const int gr = T.group++;
    for (float z : rz) box(-3.0f, 0.0f, z - lane, PW + 3.0f, 0.02f, z + lane, K::Platform, M::Asphalt, gr);
    for (float x : rx) {
        box(x - lane, 0.0f, rz[0] + lane, x + lane, 0.02f, rz[1] - lane, K::Platform, M::Asphalt, gr);
        box(x - lane, 0.0f, rz[1] + lane, x + lane, 0.02f, PD + 3.0f, K::Platform, M::Asphalt, gr);
    }
    auto dashes = [&](bool alongX, float c, float a0, float a1) {
        for (float d = a0 + 1.0f; d + 3.0f <= a1 - 1.0f; d += 7.5f) {
            if (alongX) box(d, 0.02f, c - 0.07f, d + 3.0f, 0.026f, c + 0.07f, K::Platform, M::LineYellow, gr);
            else box(c - 0.07f, 0.02f, d, c + 0.07f, 0.026f, d + 3.0f, K::Platform, M::LineYellow, gr);
        }
    };
    const float cw = lane + walk; // a crossing and its zebra
    for (float z : rz) {
        dashes(true, z, 0.0f, rx[0] - cw);
        dashes(true, z, rx[0] + cw, rx[1] - cw);
        dashes(true, z, rx[1] + cw, PW);
    }
    for (float x : rx) {
        dashes(false, x, rz[0] + cw, rz[1] - cw);
        dashes(false, x, rz[1] + cw, PD);
    }
    auto zebra = [&](bool roadAlongX, float c, float a0) { // white bars across a road (centre line c), a0..a0+2.5 along it
        for (float s = c - 2.75f; s + 0.5f <= c + 2.76f; s += 1.0f) {
            if (roadAlongX) box(a0, 0.02f, s, a0 + 2.5f, 0.026f, s + 0.5f, K::Platform, M::LineWhite, gr);
            else box(s, 0.02f, a0, s + 0.5f, 0.026f, a0 + 2.5f, K::Platform, M::LineWhite, gr);
        }
    };
    for (int j = 0; j < 2; ++j)
        for (int i = 0; i < 2; ++i) {
            const float x = rx[i], z = rz[j];
            zebra(true, z, x - lane - 2.8f);
            zebra(true, z, x + lane + 0.3f);
            zebra(false, x, z + lane + 0.3f);
            if (j == 1) zebra(false, x, z - lane - 2.8f);
            // Signals on the corners, their arms over the lanes coming in (the yard side of Station Road has none).
            const float o = lane + 1.0f;
            if (j == 1) prop("street_props_traffic_signal_with_arm", x - o, kerb, z - o, kPi); // northbound
            prop("street_props_traffic_signal_with_arm", x + o, kerb, z + o, 0.0f);              // southbound
            prop("street_props_traffic_signal_with_arm", x - o, kerb, z + o, -E);                // eastbound
            prop("street_props_traffic_signal_with_arm", x + o, kerb, z - o, E);                 // westbound
        }

    // ---- Sidewalks round each block's road sides, street lamps along them (arms over the road)
    const int gs = T.group++;
    auto block = [&](float x0, float z0, float x1, float z1, bool s, bool n, bool w, bool e) {
        if (s) box(x0, 0.0f, z0, x1, kerb, z0 + walk, K::Platform, M::Sidewalk, gs);
        if (n) box(x0, 0.0f, z1 - walk, x1, kerb, z1, K::Platform, M::Sidewalk, gs);
        const float wz0 = s ? z0 + walk : z0, wz1 = n ? z1 - walk : z1;
        if (w) box(x0, 0.0f, wz0, x0 + walk, kerb, wz1, K::Platform, M::Sidewalk, gs);
        if (e) box(x1 - walk, 0.0f, wz0, x1, kerb, wz1, K::Platform, M::Sidewalk, gs);
        auto lamps = [&](bool alongX, float fixed, float a0, float a1, float yaw) {
            for (float a = a0 + 7.0f; a < a1 - 6.0f; a += 16.0f) prop("street_lamp", alongX ? a : fixed, kerb, alongX ? fixed : a, yaw);
        };
        if (s) lamps(true, z0 + 0.6f, x0, x1, -E);
        if (n) lamps(true, z1 - 0.6f, x0, x1, E);
        if (w) lamps(false, x0 + 0.6f, wz0, wz1, 0.0f);
        if (e) lamps(false, x1 - 0.6f, wz0, wz1, kPi);
    };
    const float bz0 = rz[0] + lane, bz1 = rz[1] - lane, bz2 = rz[1] + lane; // 37.5, 92.5, 99.5
    const float bx0 = rx[0] - lane, bx1 = rx[0] + lane, bx2 = rx[1] - lane, bx3 = rx[1] + lane; // 30.5, 37.5, 90.5, 97.5
    block(0.0f, 0.0f, PW, rz[0] - lane, false, true, false, false); // rail yard
    block(0.0f, bz0, bx0, bz1, true, true, false, true);              // freight depot
    block(bx1, bz0, bx2, bz1, true, true, true, true);                // Union Square
    block(bx3, bz0, PW, bz1, true, true, true, false);                // Grand Hotel
    block(0.0f, bz2, bx0, PD, true, false, false, true);              // corner store and shops
    block(bx1, bz2, bx2, PD, true, false, true, true);                // City Hall plaza
    block(bx3, bz2, PW, PD, true, false, true, false);                // apartments and townhouses

    // Cars parked along the kerbs, clear of the crossings.
    static const char* kCars[] = {"car_fairheaven", "car_negotiator", "car_taxi", "car_kiri", "car_police", "car_van"};
    auto kerbCars = [&](bool alongX, float c, float a0, float a1, float chance) {
        for (float a = a0 + 9.0f; a < a1 - 8.0f; a += 10.5f) {
            if (T.rnd() < chance) {
                const float side = T.rnd() < 0.5f ? -1.0f : 1.0f, off = side * (lane - 1.2f);
                const float yaw = alongX ? (side < 0 ? E : -E) : (side < 0 ? kPi : 0.0f); // with the traffic on that side
                prop(kCars[T.pick(6)], alongX ? a : c + off, 0.02f, alongX ? c + off : a, yaw);
            }
        }
    };
    kerbCars(true, rz[0], rx[0] + cw, rx[1] - cw, 0.45f);
    kerbCars(true, rz[1], 0.0f, rx[0] - cw, 0.5f);
    kerbCars(true, rz[1], rx[0] + cw, rx[1] - cw, 0.5f);
    kerbCars(true, rz[1], rx[1] + cw, PW, 0.5f);
    kerbCars(false, rx[0], rz[0] + cw, rz[1] - cw, 0.45f);
    kerbCars(false, rx[1], rz[0] + cw, rz[1] - cw, 0.45f);
    kerbCars(false, rx[0], rz[1] + cw, PD, 0.5f);
    kerbCars(false, rx[1], rz[1] + cw, PD, 0.5f);

    // ---- Rail yard (south): two tracks, freight trains for cover, the Vectorpoint squad's spawn and the extraction
    const int gy = T.group++;
    box(-3.0f, 0.0f, -3.0f, PW + 3.0f, 0.03f, rz[0] - lane - walk, K::Platform, M::Gravel, gy);
    const float tracks[2] = {9.0f, 16.5f}, carY = 0.40f;
    for (float tz : tracks)
        for (float x = -1.0f; x < PW + 1.5f; x += 4.46f) prop("rail_track", x, 0.03f, tz, E);
    auto consist = [&](float tz, float x, std::initializer_list<const char*> cars) {
        for (const char* k : cars) {
            const int i = propModelIndex(k);
            if (i < 0) continue;
            const PropModelDef& d = propModels()[i];
            prop(k, x - d.lo.z, carY, tz, E); // along x: the model's z runs east
            x += d.hi.z - d.lo.z + 1.0f;
        }
    };
    consist(tracks[0], 3.0f, {"train_boxcar", "train_boxcar", "train_flatcar", "train_boxcar", "train_flatcar"});
    consist(tracks[1], 18.0f, {"train_boxcar"});
    consist(tracks[1], 86.0f, {"train_flatcar", "train_boxcar", "train_boxcar"});
    for (float x : {24.0f, 58.0f, 102.0f}) prop("lamp_post", x, 0.03f, 12.75f, 0.0f);
    // Concrete barriers between the yard and Station Road, open at the roads and in front of the spawn.
    for (float x = 1.5f; x < PW - 4.0f; x += 7.0f) {
        const float c = x + 2.0f;
        if (std::fabs(c - rx[0]) < 6.0f || std::fabs(c - rx[1]) < 6.0f || std::fabs(c - 58.0f) < 7.0f) continue;
        box(x, 0.03f, 26.6f, x + 4.0f, 0.98f, 27.4f, K::Crate, M::Concrete, gy);
    }
    prop("shipping_container", 40.0f, 0.03f, 22.5f, 0.0f);
    prop("shipping_container", 86.0f, 0.03f, 22.5f, 0.0f);
    prop("shipping_container", 86.0f, 2.37f, 22.5f, 0.0f);
    prop("industrial_office_trailer_1", 112.0f, 0.03f, 23.5f, 0.0f);
    prop("industrial_tsr_station_1", 13.0f, 0.03f, 23.0f, 0.0f);
    kit(PropType::PalletStack, 44.5f, 0.03f, 24.6f, 0.3f, 4, 1);
    kit(PropType::PalletStack, 91.0f, 0.03f, 21.0f, 0.0f, 6, 2);
    kit(PropType::Drum, 104.5f, 0.03f, 21.2f, 0.0f, 1, 2);
    kit(PropType::Drum, 105.3f, 0.03f, 21.6f, 0.0f, 1, 4);
    L.sounds.push_back({AmbientKind::Hum, {112.0f + O, 1.5f, 23.5f + O}, 9.0f, 0.6f});
    for (int k = 0; k < 7; ++k) L.spawnsT.push_back(spot(48.0f + k * 3.0f, 0.03f, 23.0f, 0.0f));
    L.hasExtract = true;
    L.extractSpot = {76.0f + O, 0.03f, 23.0f + O};
    L.extractRadius = 3.5f;

    // ---- Freight depot (west): a warehouse against the edge, containers and pallets in its yard
    const int gd = T.group++;
    box(-3.0f, 0.0f, bz0 + walk, bx0 - walk, 0.03f, bz1 - walk, K::Platform, M::Gravel, gd);
    prop("industrial_warehouse_1", 6.04f, 0.03f, 72.0f, E);
    prop("industrial_tank_3_walls", 4.0f, 0.03f, 44.0f, 0.0f);
    prop("shipping_container", 20.0f, 0.03f, 46.0f, 0.0f);
    prop("shipping_container", 20.0f, 2.37f, 46.0f, 0.0f);
    prop("shipping_container", 9.0f, 0.03f, 50.0f, E);
    prop("shipping_container", 22.5f, 0.03f, 60.0f, E);
    prop("shipping_container", 18.5f, 0.03f, 66.0f, 0.0f);
    prop("shipping_container", 22.0f, 0.03f, 76.0f, E);
    prop("shipping_container", 22.0f, 2.37f, 76.0f, E);
    prop("industrial_office_trailer_1", 21.0f, 0.03f, 86.0f, 0.0f);
    kit(PropType::PalletStack, 16.0f, 0.03f, 54.0f, 0.0f, 5, 0);
    kit(PropType::PalletStack, 25.0f, 0.03f, 52.0f, 0.4f, 3, 1);
    kit(PropType::Drum, 14.2f, 0.03f, 69.6f, 0.0f, 1, 0);
    kit(PropType::Drum, 14.4f, 0.03f, 70.5f, 0.0f, 1, 1);
    kit(PropType::Drum, 13.9f, 0.03f, 79.0f, 0.0f, 1, 3);

    // ---- Union Square (centre): a park with crossing paths, a statue, a bandstand and a cafe
    const int gp = T.group++;
    const float px0 = bx1 + walk, px1 = bx2 - walk, pz0 = bz0 + walk, pz1 = bz1 - walk; // 40..88 x 40..90
    box(px0, 0.0f, 63.5f, px1, 0.03f, 66.5f, K::Platform, M::Gravel, gp);
    box(62.5f, 0.0f, pz0, 65.5f, 0.03f, 63.5f, K::Platform, M::Gravel, gp);
    box(62.5f, 0.0f, 66.5f, 65.5f, 0.03f, pz1, K::Platform, M::Gravel, gp);
    box(61.5f, 0.0f, 62.5f, 66.5f, 0.5f, 67.5f, K::Crate, M::Concrete, gp);
    box(63.1f, 0.5f, 64.1f, 64.9f, 3.4f, 65.9f, K::Wall, M::Sandstone, gp);
    // The bandstand (site B): a round floor, four columns and a roof.
    box(47.5f, 0.0f, 48.5f, 54.5f, 0.3f, 55.5f, K::Platform, M::Concrete, gp, BrushType::Cylinder);
    for (float cx : {48.9f, 53.1f})
        for (float cz : {49.9f, 54.1f}) box(cx - 0.25f, 0.3f, cz - 0.25f, cx + 0.25f, 3.4f, cz + 0.25f, K::Wall, M::Plaster, gp, BrushType::Cylinder);
    box(47.6f, 3.4f, 48.6f, 54.4f, 3.65f, 55.4f, K::Platform, M::Roof, gp);
    L.sites[1] = {'B', 51.0f + O, 0.3f, 52.0f + O, 5.0f};
    L.hasSite[1] = true;
    // Low brick planter walls to duck behind.
    box(70.0f, 0.0f, 46.0f, 80.0f, 0.9f, 46.4f, K::Crate, M::Brick, gp);
    box(70.0f, 0.0f, 46.4f, 70.4f, 0.9f, 52.0f, K::Crate, M::Brick, gp);
    box(46.0f, 0.0f, 83.6f, 56.0f, 0.9f, 84.0f, K::Crate, M::Brick, gp);
    box(55.6f, 0.0f, 76.0f, 56.0f, 0.9f, 83.6f, K::Crate, M::Brick, gp);
    box(76.0f, 0.0f, 56.0f, 84.0f, 0.9f, 56.4f, K::Crate, M::Brick, gp);
    box(44.0f, 0.0f, 70.0f, 44.4f, 0.9f, 76.0f, K::Crate, M::Brick, gp);
    T.building(rect(73.0f, 77.0f, 85.0f, 86.0f), 1, 1 | 4); // the cafe
    box(76.0f, 0.05f, 83.6f, 81.0f, 1.1f, 84.3f, K::Crate, M::Plaster, gp);  // its counter
    prop("oak_oak_tree_medium", 43.0f, 0.0f, 43.0f, 0.4f);
    prop("oak_oak_tree_large", 58.0f, 0.0f, 44.0f, 2.1f);
    prop("oak_oak_tree_small", 44.0f, 0.0f, 60.0f, 4.0f);
    prop("oak_oak_tree_large", 84.0f, 0.0f, 43.0f, 1.0f);
    prop("oak_oak_tree_medium", 68.5f, 0.0f, 59.5f, 5.2f);
    prop("bare_tree_bare_tree_1", 85.0f, 0.0f, 60.0f, 0.7f);
    prop("oak_oak_tree_large", 46.0f, 0.0f, 70.5f, 3.0f);
    prop("oak_oak_tree_medium", 59.0f, 0.0f, 87.0f, 1.7f);
    prop("oak_oak_tree_small", 50.0f, 0.0f, 77.0f, 0.2f);
    prop("oak_oak_tree_medium", 68.5f, 0.0f, 70.5f, 2.6f);
    prop("oak_oak_tree_small", 86.0f, 0.0f, 70.0f, 4.4f);
    prop("park_bench", 50.0f, 0.03f, 62.8f, 0.0f);
    prop("park_bench", 77.0f, 0.03f, 62.8f, 0.0f);
    prop("park_bench", 46.0f, 0.03f, 67.2f, kPi);
    prop("park_bench", 80.0f, 0.03f, 67.2f, kPi);
    prop("street_props_litter_bin", 60.6f, 0.03f, 62.6f, 0.0f);
    prop("street_props_litter_bin", 67.4f, 0.03f, 67.4f, 0.0f);
    prop("lamp_post", 61.8f, 0.03f, 50.0f, kPi);
    prop("lamp_post", 66.2f, 0.03f, 80.0f, 0.0f);
    prop("lamp_post", 52.0f, 0.03f, 62.8f, E);
    prop("lamp_post", 75.0f, 0.03f, 67.2f, -E);

    // ---- Grand Hotel (east): two storeys you can go into (site A), its car park in front
    T.building(rect(102.0f, 67.0f, 125.0f, 86.0f), 2, 1 | 2 | 4);
    L.sites[0] = {'A', 115.0f + O, 0.05f, 76.5f + O, 3.5f};
    L.hasSite[0] = true;
    {   // Inside: a lobby with columns and a reception counter, a back office in the north-east corner, rooms upstairs.
        const int gh = T.group++;
        const float H = 3.2f, y = 0.05f;
        const float cols[3][2] = {{108.5f, 71.5f}, {108.5f, 77.5f}, {119.5f, 71.5f}};
        for (const auto& c : cols)
            box(c[0] - 0.3f, y, c[1] - 0.3f, c[0] + 0.3f, H - 0.2f, c[1] + 0.3f, K::Wall, M::Plaster, gh, BrushType::Cylinder);
        box(106.0f, y, 82.5f, 112.0f, 1.1f, 83.2f, K::Crate, M::Plaster, gh);
        box(117.0f, y, 79.0f, 120.0f, H - 0.2f, 79.3f, K::Wall, M::Plaster, gh); // office walls, doorways in both
        box(121.5f, y, 79.0f, 124.7f, H - 0.2f, 79.3f, K::Wall, M::Plaster, gh);
        box(117.0f, y, 79.3f, 117.3f, H - 0.2f, 82.0f, K::Wall, M::Plaster, gh);
        box(117.0f, y, 83.4f, 117.3f, H - 0.2f, 85.7f, K::Wall, M::Plaster, gh);
        box(114.0f, H, 67.3f, 114.3f, 2.0f * H, 72.0f, K::Wall, M::Plaster, gh); // upstairs: a wall down the middle
        box(114.0f, H, 73.4f, 114.3f, 2.0f * H, 79.0f, K::Wall, M::Plaster, gh);
        box(114.3f, H, 79.0f, 119.0f, 2.0f * H, 79.3f, K::Wall, M::Plaster, gh);
    }
    T.parking(rect(101.0f, 42.0f, 127.0f, 52.0f));
    T.parking(rect(101.0f, 52.0f, 127.0f, 62.0f));
    box(100.0f, 0.0f, 62.0f, PW, 0.02f, 66.5f, K::Platform, M::Asphalt, T.group++);

    // ---- Corner store and shops (north-west), a service alley behind them
    const int gn = T.group++;
    box(-3.0f, 0.0f, bz2 + walk, 6.0f, 0.02f, PD + 3.0f, K::Platform, M::Asphalt, gn);
    T.building(rect(11.0f, 104.0f, 26.5f, 115.0f), 1, 1 | 8);
    box(14.0f, 0.05f, 107.4f, 21.0f, 1.6f, 108.0f, K::Crate, M::MetalDoor, gn); // shelves
    box(14.0f, 0.05f, 111.0f, 21.0f, 1.6f, 111.6f, K::Crate, M::MetalDoor, gn);
    T.row(rect(6.5f, 117.0f, 27.5f, PD - 0.5f), 3, {"Shops"});
    prop("street_props_dumpster", 3.0f, 0.02f, 112.0f, E);
    prop("street_props_dumpster", 3.0f, 0.02f, 130.0f, E);
    prop("street_props_trash_can", 2.2f, 0.02f, 114.0f, 0.0f);
    prop("street_props_trash_can", 2.2f, 0.02f, 132.0f, 0.0f);
    prop("oak_oak_tree_small", 8.5f, 0.0f, 106.0f, 1.2f);

    // ---- City Hall plaza (north): the robots' ground. A raised terrace with the flag, a fountain, planters.
    const int gc = T.group++;
    box(bx1 + walk, 0.0f, bz2 + walk, bx2 - walk, kerb, PD + 3.0f, K::Platform, M::Sidewalk, gc);
    const float ty = 1.15f;
    box(50.0f, kerb, 132.0f, 78.0f, ty, PD + 3.0f, K::Platform, M::Concrete, gc);
    box(57.0f, kerb, 129.0f, 71.0f, ty, 132.0f, K::Platform, M::Concrete, gc, BrushType::Stairs, RiseDir::PosZ);
    box(50.0f, kerb, 129.0f, 53.0f, ty, 132.0f, K::Platform, M::Concrete, gc, BrushType::Stairs, RiseDir::PosZ);
    box(75.0f, kerb, 129.0f, 78.0f, ty, 132.0f, K::Platform, M::Concrete, gc, BrushType::Stairs, RiseDir::PosZ);
    box(53.0f, ty, 132.0f, 57.0f, ty + 0.8f, 132.4f, K::Crate, M::Sandstone, gc);
    box(71.0f, ty, 132.0f, 75.0f, ty + 0.8f, 132.4f, K::Crate, M::Sandstone, gc);
    L.hasFlag = true;
    L.flagSpot = {64.0f + O, ty, 140.0f + O};
    for (int k = 0; k < 7; ++k) L.spawnsCT.push_back(spot(55.0f + k * 3.0f, ty, 137.0f, kPi));
    box(60.5f, kerb, 112.5f, 67.5f, 0.85f, 119.5f, K::Crate, M::Concrete, gc, BrushType::Cylinder); // fountain
    box(63.4f, 0.85f, 115.4f, 64.6f, 2.6f, 116.6f, K::Wall, M::Sandstone, gc, BrushType::Cylinder);
    for (float x : {44.0f, 81.0f})
        for (float z : {107.4f, 122.0f}) {
            box(x, kerb, z, x + 3.0f, 1.05f, z + 1.2f, K::Crate, M::Brick, gc);
            prop("oak_oak_tree_small", x + 1.5f, 1.05f, z + 0.6f, x + z);
        }
    prop("car_police", 46.0f, kerb, 128.0f, 0.35f);
    prop("car_police", 82.0f, kerb, 126.0f, -0.5f);
    prop("car_van", 72.0f, kerb, 104.8f, E);
    prop("lamp_post", 52.0f, kerb, 112.0f, 0.0f);
    prop("lamp_post", 76.0f, kerb, 112.0f, kPi);

    // ---- Apartments and townhouses (north-east)
    T.building(rect(101.0f, 104.0f, 117.0f, 116.0f), 2, 1 | 4);
    const int ga = T.group++;
    for (float y : {0.05f, 3.2f}) { // a hallway wall on each floor, a doorway in it
        box(107.0f, y, 110.0f, 110.5f, y + 2.95f, 110.3f, K::Wall, M::Plaster, ga);
        box(112.0f, y, 110.0f, 116.7f, y + 2.95f, 110.3f, K::Wall, M::Plaster, ga);
    }
    T.row(rect(100.5f, 118.5f, PW - 0.5f, PD - 0.5f), 2, {"Townhouses"});
    prop("oak_oak_tree_medium", 123.0f, 0.0f, 114.0f, 0.9f);
    prop("shipping_container", 121.5f, 0.0f, 105.0f, 0.0f);

    // ---- The town round the streets: City Hall behind its plaza, towers along the north, warehouses and tanks
    // south of the yard, townhouses and shops down the sides.
    prop("downtown_public_building_1", 64.0f, 0.0f, PD + 0.6f + 17.76f, kPi);
    T.row(rect(-20.0f, PD + 0.6f, 46.0f, PD + 70.0f), 0, {"Buildings"});
    T.row(rect(81.8f, PD + 0.6f, PW + 20.0f, PD + 70.0f), 0, {"Buildings"});
    T.row(rect(-20.0f, -60.0f, PW + 20.0f, -0.6f), 1, {"Industrial"});
    T.row(rect(-60.0f, -0.6f, -0.6f, PD + 0.6f), 3, {"Townhouses"});
    T.row(rect(PW + 0.6f, -0.6f, PW + 60.0f, PD + 0.6f), 2, {"Townhouses", "Shops"});

    // ---- Robots' charging stations, three per squad member in order (the first three are a solo game's).
    const SpawnPoint stations[] = {
        spot(122.4f, 0.05f, 74.0f, -E),      // in the hotel lobby
        spot(14.0f, 0.03f, 59.0f, E),        // depot, against the warehouse
        spot(84.2f, 0.05f, 80.0f, -E),       // in the cafe
        spot(11.8f, 0.05f, 109.5f, E),       // in the corner store
        spot(116.2f, 0.05f, 108.6f, -E),     // in the apartments
        spot(41.6f, kerb, 118.0f, E),        // City Hall plaza, west
        spot(54.8f, 0.0f, 79.0f, -E),        // Union Square, behind a planter
        spot(76.6f, 1.15f, 141.0f, -E),      // the terrace
        spot(106.0f, 0.02f, 64.8f, kPi),     // under the hotel's south wall
        spot(86.4f, kerb, 118.0f, -E),       // City Hall plaza, east
        spot(1.6f, 0.02f, 122.0f, E),        // the alley behind the shops
        spot(125.4f, 0.0f, 110.0f, -E),      // the apartments' yard
    };
    L.stationSpots.assign(std::begin(stations), std::end(stations));

    // ---- Radar callouts
    auto callout = [&](const char* name, float x0, float z0, float x1, float z1) { L.callouts.push_back({name, x0 + O, x1 + O, z0 + O, z1 + O}); };
    callout("Rail Yard", -3.0f, -3.0f, PW + 3.0f, rz[0] - lane);
    callout("Station Road", -3.0f, rz[0] - lane, PW + 3.0f, bz0);
    callout("Freight Depot", -3.0f, bz0, bx0, bz1);
    callout("Union Avenue", -3.0f, bz1, PW + 3.0f, bz2);
    callout("Mill Street", bx0, bz0, bx1, PD + 3.0f);
    callout("Union Square", bx1, bz0, bx2, bz1);
    callout("Market Street", bx2, bz0, bx3, PD + 3.0f);
    callout("Hotel Parking", bx3, bz0, PW + 3.0f, 66.5f);
    callout("Grand Hotel", bx3, 66.5f, PW + 3.0f, bz1);
    callout("Corner Store", -3.0f, bz2, bx0, PD + 3.0f);
    callout("City Hall", bx1, bz2, bx2, PD + 3.0f);
    callout("Apartments", bx3, bz2, PW + 3.0f, PD + 3.0f);
    return L;
}

} // namespace us
