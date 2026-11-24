// Turns the weapon models the user adds (models/weapons/urban_strike_weapons/<gun>) into the game's weapon models.
//
//     build\tools\wpnbuild.exe [gun ...] [--grid] [--out <models dir>]     (all guns when none are named)
//
// Each gun below says where its source is and how to read it: OBJ, FBX (read with ufbx: one group per object, the
// colour maps at 2048 px, see-through faces (lenses) tagged from the opacity maps) or GLB (glTF binary: grouped by the
// bone that moves each face, the textures packed in the file, the empties). Surface maps - the normal map and an
// occlusion / roughness / metal map per material - are made from whatever the source provides.
// Output: models/weapons/models/<key>/<key>.gltf + .bin + textures.
//
//   - Frame: the game's weapon frame in glTF axes (+X the gun's left, +Y up, +Z toward the muzzle), metres, the bore axis
//     at y = 0. `axes` says which source axis (and sign) is the gun's left, up and forward, in the frame Blender used
//     for these sources (Z up; FBX and GLB sources are brought into it); `origin` is the source point on the bore that
//     becomes the origin (none: the centre of the muzzle's cross-section, along the bore at the trigger).
//   - Scale: measured against the real gun (magazine and grip widths, overall length).
//   - Moving parts by the model's own groups: the magazine (body, window, rounds) and the charging handle with the bolt
//     carrier (racked on reloads); everything else is the body.
//   - Markers: weapon_hand_r (the pistol grip's centre where the hand closes), shell_eject, and the sights: iron_rear /
//     iron_front (the rear aperture, found as the hole rays along the bore pass through, and the front post's tip) or
//     scope_rear / scope_front (the centres of the scope's eyepiece and objective glass, which become the materials
//     <key>_lens_rear / _lens_front that the game draws as coated glass; the insides of the eyepiece and objective bells
//     become <material>_inner, which keep their black under a skin or wrap).
//   - Finishes (weapon skins and wraps): `finish` lists the materials that take the loadout finish - the whole gun:
//     receiver, handguard, stock, grips, magazine, sights and optics (not their glass), handles, muzzle devices and
//     suppressors, rail parts; only the rounds, triggers, glass, inner parts and electronics keep their own look. Each
//     material carries glTF extras {"finish": bool, "finishRef": typical luminance of its plain (black / grey) texels on
//     the model, "finishRefPaint": of its painted (coloured, e.g. worn tan) texels}, which the game uses to keep the
//     texture's shading at the finish's own brightness - a two-tone worn handguard shows one even finish.
//   - `fix`: texture repairs ('unpink': skin-pink placeholder patches in a source texture painted gun grey).
//   - `maps`: per material, the normal map (`normal`, `greenDown` for DirectX ones) and the occlusion / roughness / metal
//     sources (`ao`, `rough`, `metal`: a channel of an image or a number). GLB sources take theirs from the file.
//   - Holographic sights (`sights` kind 'holo', `mat` the sight's material): the window its hood frames, found by rays
//     along the bore, gives the markers optic_rear / optic_front / optic_lens_edge (window centres and edge) and
//     optic_holo (the game draws a ring-and-dot reticle in it, collimated like a real one).
//   - `--grid <gun>` also writes <key>_side.png in the output folder: the gun from its right side in gun space, 1 px
//     per mm, grid lines every 1 / 5 / 10 cm, origin in red - for reading off sight and grip boxes.
#include "common/gltf.h"
#include "common/image.h"
#include "common/json.h"
#include "common/nprandom.h"
#include "common/toolkit.h"
#include "ufbx/ufbx.h"

#include <cstdarg>
#include <functional>
#include <optional>
#include <set>
#include <tuple>

using namespace tk;

namespace {

fs::path SRC, OUT_ROOT;
bool GRID = false;

void log(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::printf("[wpnbuild] ");
    std::vprintf(fmt, ap);
    std::printf("\n");
    std::fflush(stdout);
    va_end(ap);
}

std::string v3s(V3 v, int d = 4) { return format("[%.*f %.*f %.*f]", d, v.x, d, v.y, d, v.z); }

// ---------------------------------------------------------------- gun descriptions
struct Chan {  // one channel of a surface map: absent, a number, or an image channel (ch -1: luminance)
    enum Kind { None, Num, Tex } kind = None;
    double v = 0;
    std::string src;
    int ch = 0;
    bool invert = false;
    double scale = 1.0, bias = 0.0;
    static Chan num(double v) { Chan c; c.kind = Num; c.v = v; return c; }
    static Chan tex(std::string src, int ch, double scale = 1.0) { Chan c; c.kind = Tex; c.src = std::move(src); c.ch = ch; c.scale = scale; return c; }
    static Chan lum(std::string src) { return tex(std::move(src), -1); }
};

struct Maps {
    std::string normal;
    int normalSize = 1024;
    bool greenDown = false;
    Chan rough, metal, ao;
};

struct Range { double a = 0, b = 0; };
struct Box { Range z, y; double x = 0; };

struct Sights {
    std::string kind;  // irons, scope, scope_group, holo
    bool hasBoxes = false;
    Box rear, front;
    std::vector<std::string> optic;
    std::string group, mat;
};

struct Gun {
    std::string key, source, textures;
    std::vector<std::pair<std::string, std::pair<std::string, std::string>>> fbxTextures;  // material: colour, opacity
    double scale = 1;
    int axes[3][2] = {};
    bool hasOrigin = false;
    V3 origin;
    std::vector<std::string> magazine, charging;
    std::string grip, port;
    bool glbMaterials = false, glbMaps = false;
    std::map<std::string, std::pair<std::string, double>> materials;  // material: (colour texture, opacity)
    std::map<std::string, Maps> maps;
    Sights sights;
    std::vector<std::string> finish;
    std::map<std::string, std::string> fix;
    // split: one material for the whole gun becomes one per part (sharing the texture).
    std::string splitBase, splitDefault;
    std::vector<std::pair<std::string, std::string>> splitGroups;
    bool hasGripBox = false;
    Range gripZ, gripY;
    bool hasEjectAt = false;
    V3 ejectAt;
    std::string ejectEmpty, foregrip;
    std::map<std::string, std::pair<double, double>> surface;  // GLB materials: (roughness, metal)
    std::vector<std::string> magBones;                         // GLB: bone name fragments that carry the magazine
    std::map<std::string, std::string> matGroups;              // GLB without a rig: material -> group
    bool isFinish(const std::string& m) const { return std::find(finish.begin(), finish.end(), m) != finish.end(); }
};

std::vector<Gun> makeGuns() {
    std::vector<Gun> guns;
    {
        // The M4 (exported from Roblox Studio: muzzle toward -X, +Y up, the gun's right toward -Z). 0.131 m per unit
        // makes the PMAG ~30 mm wide, the grip ~32 mm and the A2 flash hider ~22 mm, and the rifle 0.80 m long.
        Gun g;
        g.key = "m4";
        g.source = "m4-ar-15/source/M4.obj";
        g.textures = "m4-ar-15/textures";
        g.scale = 0.131;
        int ax[3][2] = {{2, 1}, {1, 1}, {0, -1}};
        std::memcpy(g.axes, ax, sizeof ax);
        g.hasOrigin = true;
        g.origin = {0.0, 2.595, 0.2595};
        g.magazine = {"Base1", "Bullets1", "Window1"};
        g.charging = {"ChargingHandle1", "ChargingHandleLatchR1", "ChargingHandleLatchL1", "Bolt1"};
        g.grip = "Grip1";
        g.port = "DustCover1";
        const std::vector<std::pair<std::string, std::string>> tex = {
            {"Catch1Mtl", "Catch1_diff.png"}, {"Barrel1Mtl", "Barrel1_diff.png"}, {"Sight1Mtl", "Sight1_diff.png"},
            {"Base1Mtl", "Window1_diff.png"}, {"Window1Mtl", "Window1_diff.png"}, {"Bullets1Mtl", "Bullets1_diff.png"},
            {"Grip1Mtl", "Grip1_diff.png"}, {"Stock1Mtl", "Stock1_diff.png"}, {"FlashHider1Mtl", "FlashHider1_diff.png"}};
        for (auto& [m, t] : tex) {
            g.materials[m] = {t, m == "Window1Mtl" ? 0.55 : 1.0};
            // Roblox surface maps: tangent normals (green up) and a packed map with roughness in g and metal in b.
            auto rep = [&](const char* to) {
                std::string s = t;
                s.replace(s.find("_diff"), 5, to);
                return s;
            };
            Maps mp;
            mp.normal = rep("_nmap");
            mp.rough = Chan::tex(rep("_spec"), 1);
            mp.metal = Chan::tex(rep("_spec"), 2, 0.35);
            g.maps[m] = mp;
        }
        // Where to look for the irons (gun space, metres): the rear flip-up sight on the receiver, the front post at
        // the rail's end.
        g.sights.kind = "irons";
        g.sights.hasBoxes = true;
        g.sights.rear = {{-0.058, -0.034}, {0.044, 0.074}, 0};
        g.sights.front = {{0.392, 0.414}, {0.060, 0.079}, 0.0030};
        // Receiver (Catch1), handguard (Barrel1), PMAG body, grip, stock, the irons (Sight1) and the flash hider take
        // the finish; the rounds and the magazine window keep theirs.
        g.finish = {"Catch1Mtl", "Barrel1Mtl", "Base1Mtl", "Grip1Mtl", "Stock1Mtl", "Sight1Mtl", "FlashHider1Mtl"};
        guns.push_back(g);
    }
    {
        // The custom AR-15: an M4 carbine with an ACOG (FBX: muzzle +Y, the gun's right +X, up +Z, so in the export
        // frame the right is +X, up +Y, the muzzle -Z). 0.132 m per unit: PMAG 30 mm wide, 0.90 m with the stock out.
        Gun g;
        g.key = "ar15c";
        g.source = "custom-ar-15/source/ar style gun.fbx";
        g.textures = "custom-ar-15/textures";
        g.fbxTextures = {{"ar15 1", {"ar15_1_albedo.jpg", ""}}, {"ar 15 2", {"ar_15_2_albedo.jpg", ""}},
                         {"bullets", {"bullets_Base_color.jpg", ""}}, {"gps", {"gps_Base_color.jpg", ""}},
                         {"optic.001", {"acog_Base_color.jpeg", "acog_Opacity.jpeg"}}};
        g.scale = 0.132;
        int ax[3][2] = {{0, -1}, {1, 1}, {2, -1}};
        std::memcpy(g.axes, ax, sizeof ax);
        g.magazine = {"magazine_", "bullets_"};
        g.charging = {"ar15.005_", "bolt_carrier_"};
        g.port = "dust_cover_";
        g.materials = {{"ar15_1", {"ar15_1.png", 1.0}}, {"ar_15_2", {"ar_15_2.png", 1.0}}, {"bullets", {"bullets.png", 1.0}},
                       {"gps", {"gps.png", 1.0}}, {"optic.001", {"optic_001.png", 1.0}}};
        g.sights.kind = "scope";
        g.sights.optic = {"optic.001"};
        // The rifle's two texture sets and the ACOG's housing take the finish (its glass is separate, and its bright
        // fibre-optic strip stays bright); the GPS unit on the stock and the rounds keep theirs.
        g.finish = {"ar15_1", "ar_15_2", "optic.001"};
        // Three skin-pink placeholder patches in this texture show on the receiver beside the ejection port.
        g.fix = {{"ar15_1.png", "unpink"}};
        // Substance-style maps (OpenGL normals, separate roughness / metal / AO images).
        Maps a;
        a.normal = "ar15_1_normal.png";
        a.normalSize = 2048;
        a.rough = Chan::lum("ar15_1_roughness.jpg");
        a.metal = Chan::lum("ar15_1_metallic.jpg");
        a.ao = Chan::lum("ar15_1_AO.jpg");
        g.maps["ar15_1"] = a;
        Maps b;
        b.normal = "ar_15_2_normal.png";
        b.normalSize = 2048;
        b.rough = Chan::lum("ar_15_2_roughness.jpg");
        b.metal = Chan::num(0.0);
        b.ao = Chan::lum("ar_15_2_Mixed_AO.jpeg");
        g.maps["ar_15_2"] = b;
        Maps o;
        o.normal = "acog_Normal_OpenGL.jpeg";
        o.rough = Chan::lum("acog_Roughness.jpeg");
        o.metal = Chan::lum("acog_Metallic.jpeg");
        o.ao = Chan::lum("acog_Mixed_AO.jpeg");
        g.maps["optic.001"] = o;
        Maps gp;
        gp.normal = "gps_Normal_OpenGL.jpg";
        gp.rough = Chan::lum("gps_Roughness.jpg");
        gp.metal = Chan::num(0.0);
        gp.ao = Chan::lum("gps_Mixed_AO.jpg");
        g.maps["gps"] = gp;
        Maps bu;
        bu.rough = Chan::lum("bullets_Roughness.jpg");
        bu.metal = Chan::lum("bullets_Metallic.jpg");
        g.maps["bullets"] = bu;
        guns.push_back(g);
    }
    {
        // Sniper rifle: an Arctic Warfare-style bolt action with a scope, muzzle brake and thumbhole stock (FBX, a free
        // Sketchfab model with one texture set for every part): the left +X, up +Y, the muzzle +Z in the export frame.
        // 0.72 m per unit: 1.21 m long, magazine 29 mm wide.
        Gun g;
        g.key = "sniper";
        g.source = "sniper/source/sniper.fbx";
        g.textures = "sniper/textures";
        g.fbxTextures = {{"sniper", {"sniperColor.png", ""}}};
        g.scale = 0.72;
        int ax[3][2] = {{0, 1}, {1, 1}, {2, 1}};
        std::memcpy(g.axes, ax, sizeof ax);
        g.magazine = {"mag", "bullet"};
        g.charging = {"bolt", "boltback"};
        g.port = "bolt";
        g.materials = {{"sniper", {"sniper.png", 1.0}}};
        // One material for the whole gun: its parts become materials of their own (sharing the texture) so the round
        // and trigger keep their look under a skin or wrap while the body, the scope (not its glass) and the bolt
        // take it.
        g.splitBase = "sniper";
        g.splitDefault = "body";
        g.splitGroups = {{"scope", "scope"}, {"bolt", "bolt"}, {"boltback", "bolt"}, {"bullet", "round"}, {"trigger", "trigger"}, {"release", "trigger"}};
        // The hand closes round the bar between the thumbhole and the trigger guard; shells leave by the port ahead of
        // the bolt handle on the right.
        g.hasGripBox = true;
        g.gripZ = {-0.015, 0.035};
        g.gripY = {-0.13, -0.05};
        g.hasEjectAt = true;
        g.ejectAt = {-0.016, 0.003, 0.15};
        g.sights.kind = "scope_group";
        g.sights.group = "scope";
        g.finish = {"body", "scope", "bolt"};
        Maps s;
        s.normal = "sniperNormal.png";
        s.normalSize = 2048;
        s.rough = Chan::lum("sniperRoughness.png");
        s.metal = Chan::lum("sniperMetallic.png");
        s.ao = Chan::lum("sniperAO.png");
        g.maps["sniper"] = s;
        guns.push_back(g);
    }
    // The three guns below are GLB files (glTF binary; in Blender's frame the muzzle points along -Y, up is +Z and the
    // gun's left +X), free Sketchfab models. Their materials, parts and bones carry plain part names (renamed in the
    // files on 2026-11-19); the magazine (the faces on the magazine's bone, or of the magazine materials) is grouped as
    // 'mag'. Their normal maps come from the files.
    auto glb = [](Gun& g) {
        g.scale = 1.27;
        int ax[3][2] = {{0, 1}, {2, 1}, {1, -1}};
        std::memcpy(g.axes, ax, sizeof ax);
        g.magazine = {"mag"};
        g.charging = {"charging"};
        g.glbMaterials = g.glbMaps = true;
    };
    {
        // MP7 with flip-up irons and a folding stock. 1.27 m per unit (a 4.6 mm PDW: grip 32 mm, about 0.53 m long).
        Gun g;
        g.key = "mp7";
        g.source = "mp7/source/mp7.glb";
        glb(g);
        g.magBones = {"magazine"};
        g.ejectEmpty = "shell";
        g.hasGripBox = true;
        g.gripZ = {-0.025, 0.06};
        g.gripY = {-0.125, -0.035};
        g.sights.kind = "irons";
        g.sights.hasBoxes = true;
        g.sights.rear = {{-0.06, -0.035}, {0.045, 0.078}, 0};
        g.sights.front = {{0.165, 0.19}, {0.045, 0.078}, 0.003};
        g.finish = {"lower", "upper", "mag", "stock", "sights", "muzzle", "frontcap", "mount"};
        g.surface = {{"muzzle", {0.40, 0.6}}, {"sights", {0.45, 0.2}}, {"frontcap", {0.45, 0.3}}, {"mount", {0.45, 0.3}}};
        guns.push_back(g);
    }
    {
        // Fennec .45 (a KRISS Vector-style SMG) with a suppressor, holographic sight, vertical grip, flashlight and drum
        // magazine. ('grip' is the pistol grip with the trigger; 'inner2' a small plate inside the sight's window.)
        Gun g;
        g.key = "fennec";
        g.source = "fennec_45_suppressed/source/fennec45.glb";
        glb(g);
        g.magBones = {"magazine"};
        g.ejectEmpty = "shell";
        g.hasGripBox = true;
        g.gripZ = {0.02, 0.09};
        g.gripY = {-0.085, -0.01};
        g.sights.kind = "holo";
        g.sights.mat = "holo";
        g.foregrip = "foregrip";
        g.finish = {"receiver", "handguard", "stock", "drum", "holo", "suppressor", "irons", "foregrip", "adapter", "buffer",
                    "railcap", "grip", "flashlight"};
        g.surface = {{"suppressor", {0.55, 0.0}}, {"rounds", {0.30, 1.0}}, {"holo", {0.45, 0.1}}, {"irons", {0.45, 0.2}},
                     {"grip", {0.60, 0.0}}, {"flashlight", {0.45, 0.2}}, {"adapter", {0.45, 0.3}}, {"buffer", {0.45, 0.3}},
                     {"railcap", {0.45, 0.3}}, {"stock", {0.62, 0.0}}, {"foregrip", {0.62, 0.0}}};
        guns.push_back(g);
    }
    {
        // Tactical M4: suppressor, holographic sight, vertical grip, laser and a Magpul-style stock. No rig: the
        // magazine by its materials; its empties all sit at the origin, so the ejection port is placed by hand.
        Gun g;
        g.key = "tacm4";
        g.source = "tactical_m4/source/tacm4.glb";
        glb(g);
        g.matGroups = {{"magazine", "mag"}, {"ammo", "mag"}};
        g.hasEjectAt = true;
        g.ejectAt = {-0.017, -0.006, 0.125};
        g.hasGripBox = true;
        g.gripZ = {0.03, 0.115};
        g.gripY = {-0.135, -0.06};
        g.sights.kind = "holo";
        g.sights.mat = "holo";
        g.foregrip = "foregrip";
        g.finish = {"body", "upper", "handguard", "magazine", "pistolgrip", "stock", "holo", "silencer", "foregrip", "laser",
                    "ironsight", "muzzle"};
        g.surface = {{"ammo", {0.30, 1.0}}, {"muzzle", {0.40, 0.6}}, {"silencer", {0.60, 0.0}}, {"ironsight", {0.45, 0.2}},
                     {"holo", {0.50, 0.0}}, {"laser", {0.50, 0.0}}, {"stock", {0.62, 0.0}}, {"foregrip", {0.62, 0.0}},
                     {"pistolgrip", {0.62, 0.0}}, {"magazine", {0.60, 0.0}}, {"upper", {0.45, 0.1}}};
        guns.push_back(g);
    }
    return guns;
}

// ---------------------------------------------------------------- in-memory files (the FBX / GLB textures)
struct VFile { Image img; int channels = 4; };
std::map<std::string, VFile> VFILES;
std::string joinp(const std::string& d, const std::string& f) { return d + "/" + f; }
bool fileExists(const std::string& p) { return VFILES.count(p) || fs::exists(u8path(p)); }
Image loadAny(const std::string& p) {
    auto it = VFILES.find(p);
    if (it != VFILES.end()) return it->second.img;
    return loadImage(p);
}
void copyAny(const std::string& from, const std::string& to) {
    auto it = VFILES.find(from);
    if (it != VFILES.end()) {
        savePng(to, it->second.img, it->second.channels);
        return;
    }
    fs::copy_file(u8path(from), u8path(to), fs::copy_options::overwrite_existing);
}
bool opaque(const Image& img) {
    for (size_t i = 3; i < img.px.size(); i += 4)
        if (img.px[i] != 255) return false;
    return true;
}

// ---------------------------------------------------------------- the source mesh (what Blender's OBJ export held)
const std::string NONE = std::string("\x01none");  // a face before any group
struct Corner {
    int v, t, n;
    bool operator<(const Corner& o) const { return std::tie(v, t, n) < std::tie(o.v, o.t, o.n); }
};
using Tri = std::array<Corner, 3>;
struct Source {
    std::vector<V3> V, VN;
    std::vector<std::array<double, 2>> VT;
    std::vector<Tri> F;
    std::vector<std::string> FG, FM;
};

// Blender writes positions and UVs with 6 decimals and FBX normals with 4; the numbers it measured were those.
double round6(double x) { return toDouble(format("%.6f", x)); }
double round4(double x) { return toDouble(format("%.4f", x)); }

Source readObj(const std::string& path) {
    Source s;
    std::string group = NONE, mtl = NONE;
    const std::string text = readText(u8path(path));
    size_t i = 0;
    while (i < text.size()) {
        size_t j = text.find('\n', i);
        if (j == std::string::npos) j = text.size();
        std::string line = text.substr(i, j - i);
        i = j + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (startsWith(line, "v ")) {
            auto t = splitWs(line);
            s.V.push_back({toDouble(t[1]), toDouble(t[2]), toDouble(t[3])});
        } else if (startsWith(line, "vt ")) {
            auto t = splitWs(line);
            s.VT.push_back({toDouble(t[1]), toDouble(t[2])});
        } else if (startsWith(line, "vn ")) {
            auto t = splitWs(line);
            s.VN.push_back({toDouble(t[1]), toDouble(t[2]), toDouble(t[3])});
        } else if (startsWith(line, "g ") || startsWith(line, "o ")) {
            group = strip(std::string_view(line).substr(2));
        } else if (startsWith(line, "usemtl")) {
            auto sp = line.find_first_of(" \t");
            mtl = strip(std::string_view(line).substr(sp));
        } else if (startsWith(line, "f ")) {
            std::vector<Corner> cs;
            auto toks = splitWs(line);
            for (size_t k = 1; k < toks.size(); ++k) {
                int idx[3] = {-1, -1, -1};
                const int n[3] = {(int)s.V.size(), (int)s.VT.size(), (int)s.VN.size()};
                size_t a = 0;
                for (int c = 0; c < 3; ++c) {
                    size_t b = toks[k].find('/', a);
                    std::string part = a <= toks[k].size() ? toks[k].substr(a, b == std::string::npos ? std::string::npos : b - a) : "";
                    if (!part.empty()) {
                        int v = (int)toInt(part);
                        idx[c] = v > 0 ? v - 1 : n[c] + v;
                    }
                    if (b == std::string::npos) break;
                    a = b + 1;
                }
                cs.push_back({idx[0], idx[1], idx[2]});
            }
            for (size_t k = 1; k + 1 < cs.size(); ++k) {
                s.F.push_back({cs[0], cs[k], cs[k + 1]});
                s.FG.push_back(group);
                s.FM.push_back(mtl);
            }
        }
    }
    return s;
}

// Blender's object / mesh names: unique, a repeated name gets .001, .002 ...
struct Names {
    std::set<std::string> used;
    std::string take(std::string n) {
        if (!used.count(n)) {
            used.insert(n);
            return n;
        }
        for (int k = 1;; ++k) {
            std::string c = format("%s.%03d", n.c_str(), k);
            if (!used.count(c)) {
                used.insert(c);
                return c;
            }
        }
    }
};
std::string underscores(std::string s) {
    for (char& c : s)
        if (c == ' ') c = '_';
    return s;
}
std::string ustr(ufbx_string s) { return std::string(s.data, s.length); }

// An FBX source as Blender imported and exported it: the export frame (+Y up, metres), one group per object
// ("<object>_<mesh>", children before their parents), colour maps at 2048 px and the see-through faces of
// opacity-mapped materials as "GLASS_<material>".
Source loadFbx(const Gun& g, const std::string& virt) {
    const std::string src = pathStr(SRC / u8path(g.source)), texDir = pathStr(SRC / u8path(g.textures));
    const int size = 2048;
    const double below = 0.85;
    for (auto& [mat, files] : g.fbxTextures) {
        Image img = loadImage(joinp(texDir, files.first));
        if (std::max(img.w, img.h) > size) img = resizeBox(img, size, size * img.h / img.w);
        std::string n = mat;
        for (char& c : n)
            if (c == ' ' || c == '.') c = '_';
        const std::string p = joinp(virt, n + ".png");
        VFILES[p] = {img, opaque(img) ? 3 : 4};
        log("  texture %s %s", mat.c_str(), p.c_str());
    }
    ufbx_load_opts o = {};
    o.target_axes = ufbx_axes_right_handed_y_up;
    o.target_unit_meters = 1.0f;
    ufbx_error err;
    ufbx_scene* sc = ufbx_load_file(src.c_str(), &o, &err);
    if (!sc) fail("%s: %s", src.c_str(), err.description.data);
    // Names in creation order (objects in the file's node order, meshes in the file's geometry order).
    Names objNames, meshNames;
    std::map<const ufbx_node*, std::string> objName;
    std::map<const ufbx_mesh*, std::string> meshName;
    for (size_t i = 0; i < sc->nodes.count; ++i)
        if (!sc->nodes.data[i]->is_root) objName[sc->nodes.data[i]] = objNames.take(ustr(sc->nodes.data[i]->name));
    for (size_t i = 0; i < sc->meshes.count; ++i) {
        std::string n = ustr(sc->meshes.data[i]->name);
        meshName[sc->meshes.data[i]] = meshNames.take(n.empty() ? "Mesh" : n);
    }
    std::vector<const ufbx_node*> order;  // post-order: children first
    std::function<void(const ufbx_node*)> visit = [&](const ufbx_node* n) {
        for (size_t i = 0; i < n->children.count; ++i) visit(n->children.data[i]);
        if (!n->is_root) order.push_back(n);
    };
    visit(sc->root_node);
    std::map<std::string, Image> opacity;
    Source s;
    std::vector<uint32_t> tri(64);
    for (const ufbx_node* node : order) {
        const ufbx_mesh* me = node->mesh;
        if (!me) continue;
        const std::string group = underscores(objName[node] + "_" + meshName[me]);
        const ufbx_matrix nm = ufbx_matrix_for_normals(&node->geometry_to_world);
        const int vbase = (int)s.V.size();
        for (size_t v = 0; v < me->vertices.count; ++v) {
            const ufbx_vec3 p = ufbx_transform_position(&node->geometry_to_world, me->vertices.data[v]);
            s.V.push_back({round6(p.x), round6(p.y), round6(p.z)});
        }
        // UVs and normals, each distinct value once per object (as the exporter writes them).
        std::map<std::pair<double, double>, int> uvIndex;
        std::map<std::array<double, 3>, int> nIndex;
        std::map<std::string, int> glassCount;
        for (size_t f = 0; f < me->faces.count; ++f) {
            const ufbx_face face = me->faces.data[f];
            if (face.num_indices < 3) continue;
            const ufbx_material* mat = nullptr;
            if (me->face_material.count) {
                const uint32_t mi = me->face_material.data[f];
                if (mi < node->materials.count) mat = node->materials.data[mi];
                else if (mi < me->materials.count) mat = me->materials.data[mi];
            }
            const std::string mname = mat ? ustr(mat->name) : "none";
            std::string fm = underscores(mname);
            // Glass: a face of an opacity-mapped material whose UV centre is see-through.
            for (auto& [jm, files] : g.fbxTextures) {
                if (jm != mname || files.second.empty() || !me->vertex_uv.exists) continue;
                auto it = opacity.find(files.second);
                if (it == opacity.end()) it = opacity.emplace(files.second, loadImage(joinp(texDir, files.second))).first;
                const Image& op = it->second;
                double cu = 0, cv = 0;
                for (uint32_t k = 0; k < face.num_indices; ++k) {
                    const ufbx_vec2 uv = ufbx_get_vertex_vec2(&me->vertex_uv, face.index_begin + k);
                    cu += uv.x;
                    cv += uv.y;
                }
                cu /= face.num_indices;
                cv /= face.num_indices;
                const int x = std::min(op.w - 1, std::max(0, (int)(pyMod(cu, 1.0) * op.w)));
                const int y = std::min(op.h - 1, std::max(0, (int)(pyMod(cv, 1.0) * op.h)));
                if (op.at(x, op.h - 1 - y)[0] / 255.0f < (float)below) {  // Blender's rows run bottom up
                    fm = "GLASS_" + underscores(mname);
                    glassCount[mname]++;
                }
            }
            // Triangles: quads split along the shorter diagonal, larger polygons by ufbx's ear clipping.
            std::vector<std::array<uint32_t, 3>> tris;
            if (face.num_indices == 3) {
                tris.push_back({face.index_begin, face.index_begin + 1, face.index_begin + 2});
            } else if (face.num_indices == 4) {
                const uint32_t a = face.index_begin, b = a + 1, c = a + 2, d = a + 3;
                auto P = [&](uint32_t ix) {
                    const ufbx_vec3 p = me->vertices.data[me->vertex_indices.data[ix]];
                    return V3{p.x, p.y, p.z};
                };
                const double d1 = dot(P(a) - P(c), P(a) - P(c)), d2 = dot(P(b) - P(d), P(b) - P(d));
                if (d2 < d1) {
                    tris.push_back({b, c, d});
                    tris.push_back({b, d, a});
                } else {
                    tris.push_back({a, b, c});
                    tris.push_back({a, c, d});
                }
            } else {
                tri.resize(face.num_indices * 3);
                const uint32_t nt = ufbx_triangulate_face(tri.data(), tri.size(), me, face);
                for (uint32_t k = 0; k < nt; ++k) tris.push_back({tri[k * 3], tri[k * 3 + 1], tri[k * 3 + 2]});
            }
            for (auto& t : tris) {
                Tri out;
                for (int k = 0; k < 3; ++k) {
                    const uint32_t ix = t[k];
                    Corner c{vbase + (int)me->vertex_indices.data[ix], -1, -1};
                    if (me->vertex_uv.exists) {
                        const ufbx_vec2 uv = ufbx_get_vertex_vec2(&me->vertex_uv, ix);
                        const std::pair<double, double> key{round6(uv.x), round6(uv.y)};
                        auto it = uvIndex.find(key);
                        if (it == uvIndex.end()) {
                            it = uvIndex.emplace(key, (int)s.VT.size()).first;
                            s.VT.push_back({key.first, key.second});
                        }
                        c.t = it->second;
                    }
                    if (me->vertex_normal.exists) {
                        ufbx_vec3 n = ufbx_transform_direction(&nm, ufbx_get_vertex_vec3(&me->vertex_normal, ix));
                        const double ln = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
                        const std::array<double, 3> key{round4(ln > 0 ? n.x / ln : 0), round4(ln > 0 ? n.y / ln : 0), round4(ln > 0 ? n.z / ln : 0)};
                        auto it = nIndex.find(key);
                        if (it == nIndex.end()) {
                            it = nIndex.emplace(key, (int)s.VN.size()).first;
                            s.VN.push_back({key[0], key[1], key[2]});
                        }
                        c.n = it->second;
                    }
                    out[k] = c;
                }
                s.F.push_back(out);
                s.FG.push_back(group);
                s.FM.push_back(fm);
            }
        }
        for (auto& [m, n] : glassCount) log("  glass %s on %s: %d faces", m.c_str(), objName[node].c_str(), n);
    }
    ufbx_free_scene(sc);
    return s;
}

// A GLB source as Blender imported it (Z up: glTF (x, y, z) -> (x, -z, y), the rig at rest), grouped 'mag' (faces on
// the magazine's bone, or of the magazine materials) or 'body'; each material's maps as in-memory PNGs
// (<name>_color / _normal / _mr) and the empties' positions.
struct GlbInfo {
    std::map<std::string, std::map<std::string, std::string>> materials;  // name: {color, normal, mr: file}
    std::map<std::string, V3> empties;
};

Source loadGlb(const Gun& g, const std::string& virt, GlbInfo& info) {
    const GltfFile f = GltfFile::load(pathStr(SRC / u8path(g.source)));
    const Json& J = f.j;
    auto shortName = [](std::string n) {
        for (char& c : n)
            if (c == ' ' || c == '.') c = '_';
        return n;
    };
    const auto world = f.worldMatrices();
    M4 toB;  // glTF -> Blender axes
    toB.at(1, 1) = 0; toB.at(1, 2) = -1; toB.at(2, 1) = 1; toB.at(2, 2) = 0;
    // Materials: the maps the importer links straight into the Principled BSDF (a colour or roughness factor puts a
    // mix node in between, which the original Blender step did not follow).
    for (size_t mi = 0; mi < J["materials"].size(); ++mi) {
        const Json& m = J["materials"][mi];
        const std::string nm = shortName(m["name"].str());
        std::map<std::string, std::string> maps;
        auto texImage = [&](const Json& t) -> int { return t.isNull() ? -1 : (int)J["textures"][t["index"].integer()]["source"].integer(-1); };
        const Json& pbr = m["pbrMetallicRoughness"];
        auto ones = [](const Json& a, size_t n) {
            if (a.isNull()) return true;
            for (size_t k = 0; k < n && k < a.size(); ++k)
                if (a[k].num() != 1.0) return false;
            return true;
        };
        struct { const char* key; int image; } want[3] = {
            {"color", ones(pbr["baseColorFactor"], 4) ? texImage(pbr["baseColorTexture"]) : -1},
            {"normal", texImage(m["normalTexture"])},
            {"mr", -1}};  // (the metal / roughness maps are not used: see mapSpec)
        for (auto& w : want) {
            if (w.image < 0) continue;
            const std::string file = nm + "_" + w.key + ".png";
            VFILES[joinp(virt, file)] = {f.image(w.image), 4};
            maps[w.key] = file;
        }
        log("  material %s -> %s (%zu maps)", m["name"].str().c_str(), nm.c_str(), maps.size());
        info.materials[nm] = maps;
    }
    // Joints (bones) and the nodes that are neither bones nor meshes (empties).
    std::set<int> joints;
    for (auto& sk : J["skins"].a)
        for (auto& jn : sk["joints"].a) joints.insert((int)jn.integer());
    for (size_t i = 0; i < J["nodes"].size(); ++i) {
        const Json& n = J["nodes"][i];
        if (n.has("mesh") || joints.count((int)i)) continue;
        const M4& w = world[i];
        info.empties[n["name"].str()] = {w.at(0, 3), -w.at(2, 3), w.at(1, 3)};
    }
    // Mesh objects in the importer's order: depth first from the scene's roots.
    std::vector<int> meshNodes;
    std::function<void(int)> visit = [&](int i) {
        const Json& n = J["nodes"][i];
        if (n.has("mesh") && !startsWith(n["name"].str(), "Icosphere")) meshNodes.push_back(i);
        for (auto& c : n["children"].a) visit((int)c.integer());
    };
    const int sceneIdx = (int)J["scene"].integer(0);
    for (auto& r : J["scenes"][sceneIdx]["nodes"].a) visit((int)r.integer());
    Source s;
    for (int ni : meshNodes) {
        const Json& node = J["nodes"][ni];
        const Json& mesh = J["meshes"][node["mesh"].integer()];
        const M4 mw = toB * world[ni];
        const M4 nmat = transpose(inverse(mw));
        std::vector<std::string> jointNames;
        if (node.has("skin"))
            for (auto& jn : J["skins"][node["skin"].integer()]["joints"].a) jointNames.push_back(J["nodes"][jn.integer()]["name"].str());
        for (auto& prim : mesh["primitives"].a) {
            const Json& at = prim["attributes"];
            int pc = 0;
            const auto pos = f.read((int)at["POSITION"].integer(), &pc);
            const size_t nv = pos.size() / 3;
            std::vector<uint32_t> idx;
            if (prim.has("indices")) idx = f.readIndices((int)prim["indices"].integer());
            else for (uint32_t k = 0; k < nv; ++k) idx.push_back(k);
            std::vector<double> nrm, uv, jw, jj;
            if (at.has("NORMAL")) nrm = f.read((int)at["NORMAL"].integer());
            if (at.has("TEXCOORD_0")) uv = f.read((int)at["TEXCOORD_0"].integer());
            if (at.has("JOINTS_0") && at.has("WEIGHTS_0")) {
                jj = f.read((int)at["JOINTS_0"].integer());
                jw = f.read((int)at["WEIGHTS_0"].integer());
            }
            // The importer keeps only the vertices this primitive uses, in index order.
            std::vector<uint32_t> used(idx);
            std::sort(used.begin(), used.end());
            used.erase(std::unique(used.begin(), used.end()), used.end());
            std::map<uint32_t, int> remap;
            const int base = (int)s.V.size();
            std::vector<std::string> dom;
            for (uint32_t u : used) {
                remap[u] = (int)s.V.size();
                const V3 p = transformPoint(mw, {pos[u * 3], pos[u * 3 + 1], pos[u * 3 + 2]});
                s.V.push_back({round6(p.x), round6(p.y), round6(p.z)});
                std::string bone;
                if (!jw.empty()) {
                    int best = -1;
                    double bw = 0;
                    for (int k = 0; k < 4; ++k)
                        if (jw[u * 4 + k] > 0 && (best < 0 || jw[u * 4 + k] > bw)) best = k, bw = jw[u * 4 + k];
                    if (best >= 0) bone = jointNames.at((size_t)jj[u * 4 + best]);
                }
                bool mag = false;
                for (auto& b : g.magBones) mag |= bone.find(b) != std::string::npos;
                dom.push_back(mag ? "mag" : "body");
            }
            std::string mname = "none", rawName;
            if (prim.has("material")) {
                rawName = J["materials"][prim["material"].integer()]["name"].str();
                mname = shortName(rawName);
            }
            std::string grp;
            for (size_t t = 0; t + 2 < idx.size(); t += 3) {
                grp = dom[remap[idx[t]] - base];
                if (g.matGroups.count(rawName)) grp = g.matGroups.at(rawName);
                else if (g.matGroups.count(mname)) grp = g.matGroups.at(mname);
                Tri out;
                for (int k = 0; k < 3; ++k) {
                    const uint32_t u = idx[t + k];
                    double tu = 0, tv = 0;
                    if (!uv.empty()) tu = uv[u * 2], tv = (double)(1.0f - (float)uv[u * 2 + 1]);
                    s.VT.push_back({round6(tu), round6(tv)});
                    V3 n{0, 0, 0};
                    if (!nrm.empty()) n = normalized(transformDir(nmat, {nrm[u * 3], nrm[u * 3 + 1], nrm[u * 3 + 2]}));
                    s.VN.push_back({round6(n.x), round6(n.y), round6(n.z)});
                    out[k] = {remap[u], (int)s.VT.size() - 1, (int)s.VN.size() - 1};
                }
                s.F.push_back(out);
                s.FG.push_back(grp);
                s.FM.push_back(mname);
            }
        }
    }
    log("  %zu vertices from the GLB", s.V.size());
    return s;
}

// ---------------------------------------------------------------- geometry searches
bool groupMatch(const std::string& name, const std::vector<std::string>& keys) {
    if (name == NONE || keys.empty()) return false;
    for (auto& k : keys)
        if (name == k || startsWith(name, k)) return true;
    return false;
}

// np.arange(start, stop, step) (numpy's own fill: start + i * ((start + step) - start)).
std::vector<double> arange(double start, double stop, double step) {
    const long long n = (long long)std::ceil((stop - start) / step);
    std::vector<double> v;
    if (n <= 0) return v;
    const double d = (start + step) - start;
    v.push_back(start);
    if (n > 1) v.push_back(start + step);
    for (long long i = 2; i < n; ++i) v.push_back(start + i * d);
    return v;
}

double meanOf(const std::vector<double>& v) { return meanPairwise(v.data(), v.size()); }

// Rays along the bore (+Z) through each (x, y) of a grid: which hit any of the triangles whose centre lies in the
// z range (and near the grid's height).
std::vector<std::vector<bool>> boreHits(const std::vector<V3>& P, const std::vector<std::array<int, 3>>& tris, Range z,
                                        const std::vector<double>& xs, const std::vector<double>& ys) {
    struct T { double v0x, v0y, e1x, e1y, e2x, e2y, det; };
    std::vector<T> ts;
    for (auto& t : tris) {
        const V3 a = P[t[0]], b = P[t[1]], c = P[t[2]];
        const V3 cen{(a.x + b.x + c.x) / 3.0, (a.y + b.y + c.y) / 3.0, (a.z + b.z + c.z) / 3.0};
        if (!(cen.z > z.a && cen.z < z.b && cen.y > ys.front() - 0.02 && cen.y < ys.back() + 0.02)) continue;
        T q{a.x, a.y, b.x - a.x, b.y - a.y, c.x - a.x, c.y - a.y, 0};
        q.det = q.e1x * q.e2y - q.e1y * q.e2x;
        if (std::fabs(q.det) > 1e-14) ts.push_back(q);
    }
    std::vector<std::vector<bool>> hits(ys.size(), std::vector<bool>(xs.size(), false));
    for (size_t i = 0; i < ys.size(); ++i)
        for (size_t j = 0; j < xs.size(); ++j)
            for (const T& q : ts) {
                const double sx = xs[j] - q.v0x, sy = ys[i] - q.v0y;
                const double u = (sx * q.e2y - sy * q.e2x) / q.det, v = (sy * q.e1x - sx * q.e1y) / q.det;
                if (u >= 0 && v >= 0 && u + v <= 1) {
                    hits[i][j] = true;
                    break;
                }
            }
    return hits;
}

// Cells of a ray grid that no ray hit and that the outside cannot reach: each pocket's cells (row, col), in the order
// a depth-first fill visits them.
std::vector<std::vector<std::pair<int, int>>> enclosedPockets(const std::vector<std::vector<bool>>& hit) {
    const int H = (int)hit.size(), W = H ? (int)hit[0].size() : 0;
    std::vector<std::vector<char>> reach(H, std::vector<char>(W, 0));
    std::vector<std::pair<int, int>> st;
    for (int i = 0; i < H; ++i)
        for (int j : {0, W - 1}) st.push_back({i, j});
    for (int j = 0; j < W; ++j)
        for (int i : {0, H - 1}) st.push_back({i, j});
    while (!st.empty()) {
        auto [i, j] = st.back();
        st.pop_back();
        if (i < 0 || j < 0 || i >= H || j >= W || hit[i][j] || reach[i][j]) continue;
        reach[i][j] = 1;
        st.push_back({i + 1, j});
        st.push_back({i - 1, j});
        st.push_back({i, j + 1});
        st.push_back({i, j - 1});
    }
    std::vector<std::vector<int>> lab(H, std::vector<int>(W, -1));
    std::vector<std::vector<std::pair<int, int>>> out;
    for (int i = 0; i < H; ++i)
        for (int j = 0; j < W; ++j) {
            if (hit[i][j] || reach[i][j] || lab[i][j] >= 0) continue;
            std::vector<std::pair<int, int>> cells, s2{{i, j}};
            while (!s2.empty()) {
                auto [a, b] = s2.back();
                s2.pop_back();
                if (a < 0 || b < 0 || a >= H || b >= W || hit[a][b] || reach[a][b] || lab[a][b] >= 0) continue;
                lab[a][b] = (int)out.size();
                cells.push_back({a, b});
                s2.push_back({a + 1, b});
                s2.push_back({a - 1, b});
                s2.push_back({a, b + 1});
                s2.push_back({a, b - 1});
            }
            out.push_back(cells);
        }
    return out;
}

void findIrons(const std::vector<V3>& P, const std::vector<std::array<int, 3>>& tris, const Sights& spec, V3& rearOut, V3& frontOut) {
    const double step = 0.0002;
    const Box &rb = spec.rear, &fb = spec.front;
    auto xs = arange(-0.015, 0.015, step), ys = arange(rb.y.a - 0.01, rb.y.b + 0.01, step);
    for (double& x : xs) x += step / 2;
    for (double& y : ys) y += step / 2;
    const auto hit = boreHits(P, tris, rb.z, xs, ys);
    // Several enclosed pockets can show up (gaps between parts); the aperture is the one nearest the centreline that
    // is a few millimetres across.
    const auto pockets = enclosedPockets(hit);
    size_t holeCells = 0;
    for (auto& p : pockets) holeCells += p.size();
    if (holeCells < 4) fail("no rear aperture found");
    const double ymid = (rb.y.a + rb.y.b) / 2;
    int best = -1;
    double bestKey = 0, hx = 0, hy = 0;
    for (auto& p : pockets) {
        std::vector<double> cx, cy;
        for (auto [a, b] : p) cx.push_back(xs[b]), cy.push_back(ys[a]);
        const double mx = meanOf(cx), my = meanOf(cy);
        log("  rear pocket: %zu cells at x %.4f y %.4f", p.size(), mx, my);
        if (p.size() < 20) continue;
        const double key = std::fabs(mx) + 0.2 * std::fabs(my - ymid);
        if (best < 0 || key < bestKey) best = 1, bestKey = key, hx = mx, hy = my;
    }
    if (best < 0) fail("no rear aperture big enough");
    // Open-top U-notch rear sights (e.g. MP7 flip-up irons) have no enclosed aperture at the top; the enclosed pocket
    // found above can be a hinge/spring gap far underneath the sight blade. If there is a clear notch bounded left and
    // right near the top of the rear sight, use the top of that notch instead so the sight line stays level!
    int topSolidRow = -1;
    for (int r = (int)hit.size() - 1; r >= 0; --r) {
        if (std::find(hit[r].begin(), hit[r].end(), true) != hit[r].end()) { topSolidRow = r; break; }
    }
    if (topSolidRow >= 4 && ys[topSolidRow] - hy > 0.006) {
        int notchRow = std::max(0, topSolidRow - 2);
        int midCol = (int)xs.size() / 2;
        if (!hit[notchRow][midCol]) {
            int lCol = midCol, rCol = midCol;
            while (lCol > 0 && !hit[notchRow][lCol]) --lCol;
            while (rCol + 1 < (int)xs.size() && !hit[notchRow][rCol]) ++rCol;
            if (hit[notchRow][lCol] && hit[notchRow][rCol] && (rCol - lCol) >= 6) {
                hx = 0.5 * (xs[lCol] + xs[rCol]);
                hy = ys[topSolidRow];
                log("  rear open U-notch detected at x %.4f y %.4f", hx, hy);
            }
        }
    }
    std::vector<double> dz;
    for (const V3& p : P)
        if (p.z > rb.z.a && p.z < rb.z.b && std::hypot(p.x - hx, p.y - hy) < 0.004) dz.push_back(p.z);
    const double rearZ = dz.empty() ? (rb.z.a + rb.z.b) / 2 : meanOf(dz);
    auto fys = arange(fb.y.a - 0.004, fb.y.b + 0.004, step);
    for (double& y : fys) y += step / 2;
    std::vector<double> fxs;
    for (double x : xs)
        if (std::fabs(x - hx) < fb.x) fxs.push_back(x);
    const auto fhit = boreHits(P, tris, fb.z, fxs, fys);
    std::vector<int> rows;
    for (int r = 0; r < (int)fhit.size(); ++r)
        if (std::find(fhit[r].begin(), fhit[r].end(), true) != fhit[r].end()) rows.push_back(r);
    if (rows.empty()) fail("no front post found");
    std::vector<double> rowMeans;
    for (int r : rows) {
        if (r < rows.back() - 2) continue;
        std::vector<double> xsr;
        for (size_t j = 0; j < fxs.size(); ++j)
            if (fhit[r][j]) xsr.push_back(fxs[j]);
        rowMeans.push_back(meanOf(xsr));
    }
    const double tipX = meanOf(rowMeans);
    double top = -1e30;
    std::vector<V3> f;
    for (const V3& p : P)
        if (p.z > fb.z.a && p.z < fb.z.b && std::fabs(p.x - tipX) < 0.0015 && p.y > fb.y.a && p.y < fb.y.b + 0.004) {
            f.push_back(p);
            top = std::max(top, p.y);
        }
    std::vector<double> tz;
    for (auto& p : f)
        if (p.y > top - 0.002) tz.push_back(p.z);
    const double tipZ = meanOf(tz);
    const double x = (hx + tipX) / 2;
    log("  irons: aperture x %.4f y %.4f z %.4f, post tip x %.4f y %.4f z %.4f", hx, hy, rearZ, tipX, top, tipZ);
    rearOut = {x, hy, rearZ};
    frontOut = {x, top, tipZ};
}

std::vector<int> uniqueVerts(const std::vector<std::array<int, 3>>& tris) {
    std::vector<int> v;
    for (auto& t : tris) v.insert(v.end(), t.begin(), t.end());
    std::sort(v.begin(), v.end());
    v.erase(std::unique(v.begin(), v.end()), v.end());
    return v;
}

struct Holo { V3 rear, front, edge; double halfW, z0, z1; };

// A holographic sight's window: the opening its hood frames, seen along the bore (rays through the sight's own faces).
Holo findHoloWindow(const std::vector<V3>& P, const Source& s, const std::string& mat) {
    std::vector<std::array<int, 3>> T;
    for (size_t i = 0; i < s.F.size(); ++i)
        if (s.FM[i] == mat) T.push_back({s.F[i][0].v, s.F[i][1].v, s.F[i][2].v});
    if (T.empty()) fail("holographic sight material %s not found", mat.c_str());
    V3 lo{1e30, 1e30, 1e30}, hi{-1e30, -1e30, -1e30};
    for (int v : uniqueVerts(T)) lo = vmin(lo, P[v]), hi = vmax(hi, P[v]);
    const double step = 0.0004;
    auto xs = arange(lo.x - 0.002, hi.x + 0.002, step), ys = arange(lo.y - 0.002, hi.y + 0.002, step);
    for (double& x : xs) x += step / 2;
    for (double& y : ys) y += step / 2;
    const auto hit = boreHits(P, T, {lo.z - 0.001, hi.z + 0.001}, xs, ys);
    const auto pockets = enclosedPockets(hit);
    if (pockets.empty()) fail("holographic sight window not found");
    size_t w = 0;
    for (size_t k = 1; k < pockets.size(); ++k)
        if (pockets[k].size() > pockets[w].size()) w = k;
    double x0 = 1e30, x1 = -1e30, y0 = 1e30, y1 = -1e30;
    for (auto [a, b] : pockets[w]) x0 = std::min(x0, xs[b]), x1 = std::max(x1, xs[b]), y0 = std::min(y0, ys[a]), y1 = std::max(y1, ys[a]);
    const double cx = 0.5 * (x0 + x1), cy = 0.5 * (y0 + y1), half = 0.5 * (y1 - y0), depth = hi.z - lo.z;
    Holo h;
    h.rear = {cx, cy, lo.z + 0.2 * depth};
    h.front = {cx, cy, hi.z - 0.2 * depth};
    h.edge = h.front + V3{0.0, half, 0.0};
    h.halfW = 0.5 * (x1 - x0);
    h.z0 = lo.z;
    h.z1 = hi.z;
    log("  holo window: centre x %.4f y %.4f, %.1f x %.1f mm, hood z %.3f..%.3f", cx, cy, 1000 * (x1 - x0), 1000 * (y1 - y0), lo.z, hi.z);
    return h;
}

struct Disc { V3 c; double r; std::vector<int> faces; };

// Glass faces clustered along the bore into discs, rear first.
std::vector<Disc> glassDiscs(const std::vector<V3>& P, const Source& s, const std::vector<int>& faces) {
    std::vector<Disc> out;
    if (faces.empty()) return out;
    std::vector<double> cz;
    for (int i : faces) cz.push_back((P[s.F[i][0].v].z + P[s.F[i][1].v].z + P[s.F[i][2].v].z) / 3.0);
    std::vector<int> order(faces.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return cz[a] < cz[b]; });
    std::vector<std::vector<int>> clusters{{order[0]}};
    for (size_t k = 1; k < order.size(); ++k) {
        if (cz[order[k]] - cz[order[k - 1]] > 0.01) clusters.push_back({});
        clusters.back().push_back(order[k]);
    }
    for (auto& cl : clusters) {
        Disc d;
        std::vector<std::array<int, 3>> tris;
        for (int i : cl) {
            d.faces.push_back(faces[i]);
            tris.push_back({s.F[faces[i]][0].v, s.F[faces[i]][1].v, s.F[faces[i]][2].v});
        }
        V3 lo{1e30, 1e30, 1e30}, hi{-1e30, -1e30, -1e30};
        const auto vs = uniqueVerts(tris);
        for (int v : vs) lo = vmin(lo, P[v]), hi = vmax(hi, P[v]);
        d.c = (lo + hi) * 0.5;
        d.r = 0;
        for (int v : vs) d.r = std::max(d.r, std::hypot(P[v].x - d.c.x, P[v].y - d.c.y));
        out.push_back(d);
    }
    return out;
}

// ---------------------------------------------------------------- textures
// Skin-pink placeholder patches painted the gun's dark grey, keeping their shading (wear, screws). float32 maths, as
// numpy did it.
float medianF(std::vector<float> v) {
    std::sort(v.begin(), v.end());
    const size_t n = v.size();
    return n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2.0f;
}

void unpink(Image& img) {
    const size_t n = (size_t)img.w * img.h;
    std::vector<char> pink(n), body(n);
    std::vector<float> lum(n);
    size_t npink = 0;
    for (size_t i = 0; i < n; ++i) {
        const float r = img.px[i * 4] / 255.0f, g = img.px[i * 4 + 1] / 255.0f, b = img.px[i * 4 + 2] / 255.0f;
        const float gr = g / std::max(r, 1e-3f), br = b / std::max(r, 1e-3f);
        pink[i] = r > 0.45f && r - b > 0.08f && gr > 0.70f && gr < 0.95f && br > 0.6f;
        npink += pink[i];
        lum[i] = 0.299f * r + 0.587f * g + 0.114f * b;
        body[i] = !pink[i] && lum[i] > 0.03f && lum[i] < 0.4f;
    }
    if (!npink) return;
    float grey[3];
    for (int c = 0; c < 3; ++c) {
        std::vector<float> v;
        for (size_t i = 0; i < n; ++i)
            if (body[i]) v.push_back(img.px[i * 4 + c] / 255.0f);
        grey[c] = medianF(v);
    }
    std::vector<float> pl;
    for (size_t i = 0; i < n; ++i)
        if (pink[i]) pl.push_back(lum[i]);
    const float ref = (float)std::max((double)medianF(pl), 1e-3);
    for (size_t i = 0; i < n; ++i) {
        if (!pink[i]) continue;
        const float rel = lum[i] / ref;
        for (int c = 0; c < 3; ++c) {
            const float o = std::clamp(grey[c] * rel, 0.0f, 1.0f);
            img.px[i * 4 + c] = (uint8_t)(o * 255.0f + 0.5f);
        }
    }
    log("  unpink: %zu texels painted [%.3f %.3f %.3f]", npink, grey[0], grey[1], grey[2]);
}

// 0 plain (black / grey) .. 1 painted (coloured): the same test as PSWeapon in src/renderer.cpp.
float paintWeight(float r, float g, float b) {
    const float mx = std::max({r, g, b}), mn = std::min({r, g, b});
    const float sat = mx > 0.06f ? (mx - mn) / std::max(mx, 1e-3f) : 0.0f;
    const float t = std::clamp((sat - 0.14f) / 0.08f, 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

struct Prim {
    std::string mat, part;
    std::vector<V3> pos, nrm;
    std::vector<std::array<double, 2>> uv;
    std::vector<uint32_t> idx;
};

// Median luminance (sRGB) of the texture as it covers the model, of its plain texels and of its painted ones: points
// sampled over the faces by area.
std::pair<double, double> textureRef(const Image& rgb, const std::vector<const Prim*>& prims) {
    const int h = rgb.h, w = rgb.w;
    NpRng rng(7);
    std::vector<std::array<float, 3>> c;
    for (const Prim* p : prims) {
        const size_t nt = p->idx.size() / 3;
        std::vector<double> a(nt);
        for (size_t t = 0; t < nt; ++t) {
            const V3 v0 = p->pos[p->idx[t * 3]], v1 = p->pos[p->idx[t * 3 + 1]], v2 = p->pos[p->idx[t * 3 + 2]];
            a[t] = 0.5 * norm(cross(v1 - v0, v2 - v0));
        }
        // a / a.sum(), with numpy's pairwise sum.
        std::function<double(const double*, size_t)> pw = [&](const double* x, size_t n) -> double {
            if (n < 8) {
                double r = 0.0;
                for (size_t i = 0; i < n; ++i) r += x[i];
                return r;
            }
            if (n <= 128) {
                double r[8];
                for (int j = 0; j < 8; ++j) r[j] = x[j];
                size_t i = 8;
                for (; i < n - (n % 8); i += 8)
                    for (int j = 0; j < 8; ++j) r[j] += x[i + j];
                double res = ((r[0] + r[1]) + (r[2] + r[3])) + ((r[4] + r[5]) + (r[6] + r[7]));
                for (; i < n; ++i) res += x[i];
                return res;
            }
            size_t n2 = n / 2;
            n2 -= n2 % 8;
            return pw(x, n2) + pw(x + n2, n - n2);
        };
        const double exact = pw(a.data(), a.size());
        if (!(exact > 0)) continue;
        std::vector<double> prob(nt);
        for (size_t t = 0; t < nt; ++t) prob[t] = a[t] / exact;
        const size_t n = 20000;
        const auto pick = rng.choice(prob, n);
        std::vector<double> u1(n), u2(n);
        for (auto& x : u1) x = rng.random();
        for (auto& x : u2) x = rng.random();
        for (size_t k = 0; k < n; ++k) {
            if (u1[k] + u2[k] > 1) u1[k] = 1 - u1[k], u2[k] = 1 - u2[k];
            const size_t t = (size_t)pick[k];
            const auto &q0 = p->uv[p->idx[t * 3]], &q1 = p->uv[p->idx[t * 3 + 1]], &q2 = p->uv[p->idx[t * 3 + 2]];
            const double w0 = 1 - u1[k] - u2[k];
            const double qu = q0[0] * w0 + q1[0] * u1[k] + q2[0] * u2[k];
            const double qv = q0[1] * w0 + q1[1] * u1[k] + q2[1] * u2[k];
            const long long x = (long long)std::floor(qu * w), y = (long long)std::floor(qv * h);
            const int xi = (int)(((x % w) + w) % w), yi = (int)(((y % h) + h) % h);
            const uint8_t* px = rgb.at(xi, yi);
            c.push_back({px[0] / 255.0f, px[1] / 255.0f, px[2] / 255.0f});
        }
    }
    if (c.empty()) return {0.15, 0.15};
    std::vector<float> plain, painted, all;
    for (auto& q : c) {
        const float l = q[0] * 0.299f + q[1] * 0.587f + q[2] * 0.114f;
        all.push_back(l);
        (paintWeight(q[0], q[1], q[2]) > 0.5f ? painted : plain).push_back(l);
    }
    const double fPlain = (double)plain.size() / c.size(), fPaint = (double)painted.size() / c.size();
    const double pl = fPlain > 0.03 ? medianF(plain) : medianF(all);
    const double pa = fPaint > 0.03 ? medianF(painted) : pl;
    return {pl, pa};
}

// Surface maps: a normal map (green up) and an occlusion / roughness / metal map (r, g, b), as 8-bit PNGs.
std::map<std::pair<std::string, int>, Image> loadCache;
const Image& loadScaled(const std::string& path, int size) {
    auto key = std::make_pair(path, size);
    auto it = loadCache.find(key);
    if (it != loadCache.end()) return it->second;
    Image img = loadAny(path);
    if (std::max(img.w, img.h) > size) {
        const double s = size / (double)std::max(img.w, img.h);
        img = resizeBox(img, std::max(1, (int)std::nearbyint(img.w * s)), std::max(1, (int)std::nearbyint(img.h * s)));
    }
    return loadCache[key] = img;
}

uint8_t toByte(float v) { return v <= 0.0f ? 0 : v > 1.0f - 0.5f / 255.0f ? 255 : (uint8_t)(255.0f * v + 0.5f); }

void makeNormal(const std::string& out, const std::string& src, int size, bool greenDown) {
    Image img = loadScaled(src, size);
    for (size_t i = 0; i < img.px.size(); i += 4) {
        if (greenDown) img.px[i + 1] = toByte(1.0f - img.px[i + 1] / 255.0f);
        img.px[i + 3] = 255;
    }
    savePng(out, img, 3);
}

void makeOrm(const std::string& out, int size, const Chan& ao, const Chan& rough, const Chan& metal) {
    int w = 0, h = 0;
    for (const Chan* c : {&rough, &metal, &ao})
        if (c->kind == Chan::Tex) {
            const Image& p = loadScaled(c->src, size);
            if (w == 0 || (long long)p.w * p.h > (long long)w * h) w = p.w, h = p.h;
        }
    if (w == 0) w = h = 4;
    auto channel = [&](const Chan& c, float fallback) {
        std::vector<float> v((size_t)w * h, fallback);
        if (c.kind == Chan::Num) std::fill(v.begin(), v.end(), (float)c.v);
        if (c.kind != Chan::Tex) return v;
        const Image px = resizeNearest(loadScaled(c.src, size), w, h);
        for (size_t i = 0; i < v.size(); ++i) {
            const uint8_t* q = &px.px[i * 4];
            float x = c.ch < 0 ? (q[0] / 255.0f) * 0.299f + (q[1] / 255.0f) * 0.587f + (q[2] / 255.0f) * 0.114f : q[c.ch] / 255.0f;
            if (c.invert) x = 1.0f - x;
            v[i] = std::clamp((float)c.bias + (float)c.scale * x, 0.0f, 1.0f);
        }
        return v;
    };
    const auto a = channel(ao, 1.0f), r = channel(rough.kind == Chan::None ? Chan::num(0.5) : rough, 0.5f),
               m = channel(metal.kind == Chan::None ? Chan::num(0.0) : metal, 0.0f);
    Image img;
    img.w = w;
    img.h = h;
    img.px.resize((size_t)w * h * 4);
    for (size_t i = 0; i < a.size(); ++i) {
        img.px[i * 4] = toByte(a[i]);
        img.px[i * 4 + 1] = toByte(r[i]);
        img.px[i * 4 + 2] = toByte(m[i]);
        img.px[i * 4 + 3] = 255;
    }
    savePng(out, img, 3);
}

// ---------------------------------------------------------------- the side view (--grid)
void sideGrid(const std::string& key, const std::vector<V3>& P, const Source& s, const std::function<std::string(const std::string&)>& partOf) {
    V3 lo{1e30, 1e30, 1e30}, hi{-1e30, -1e30, -1e30};
    for (auto& p : P) lo = vmin(lo, p), hi = vmax(hi, p);
    const double z0 = std::floor(lo.z * 100) / 100 - 0.01, y0 = std::floor(lo.y * 100) / 100 - 0.01;
    const int w = (int)((hi.z - z0) * 1000) + 12, h = (int)((hi.y - y0) * 1000) + 12;
    Image img;
    img.w = w;
    img.h = h;
    img.px.assign((size_t)w * h * 4, 255);
    auto set = [&](int x, int y, int r, int g, int b) {
        uint8_t* q = img.at(x, y);
        q[0] = (uint8_t)r, q[1] = (uint8_t)g, q[2] = (uint8_t)b;
    };
    for (int k = 0; k < w; k += 10) {
        const int v = k % 50 == 0 && k % 100 ? 160 : (k % 100 ? 200 : 120);
        for (int y = 0; y < h; ++y) set(k, y, v, v, v);
    }
    for (int k = 0; k < h; k += 10) {
        const int v = k % 50 == 0 && k % 100 ? 160 : (k % 100 ? 200 : 120);
        for (int x = 0; x < w; ++x) {
            uint8_t* q = img.at(x, h - 1 - k);
            for (int c = 0; c < 3; ++c) q[c] = (uint8_t)std::min<int>(q[c], v);
        }
    }
    // Filled triangles, far side first so the near (right) side ends on top, shaded by how they face.
    std::vector<int> order(s.F.size());
    std::iota(order.begin(), order.end(), 0);
    std::vector<double> cx(s.F.size());
    for (size_t t = 0; t < s.F.size(); ++t) cx[t] = (P[s.F[t][0].v].x + P[s.F[t][1].v].x + P[s.F[t][2].v].x) / 3;
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return cx[a] > cx[b]; });
    for (int t : order) {
        const V3 q[3] = {P[s.F[t][0].v], P[s.F[t][1].v], P[s.F[t][2].v]};
        double zs[3], ys[3];
        for (int k = 0; k < 3; ++k) zs[k] = (q[k].z - z0) * 1000.0, ys[k] = h - 1 - (q[k].y - y0) * 1000.0;
        const V3 n = cross(q[1] - q[0], q[2] - q[0]);
        const double ln = norm(n), shade = ln > 0 ? 0.55 + 0.45 * std::fabs(n.x / ln) : 0.55;
        int col[3];
        const std::string& m = s.FM[t];
        const std::string part = partOf(s.FG[t]);
        if (startsWith(m, "GLASS_")) col[0] = 0, col[1] = 190, col[2] = 210;
        else if (part == "magazine") col[0] = 70, col[1] = 110, col[2] = 230;
        else if (part == "charging_handle") col[0] = 220, col[1] = 60, col[2] = 60;
        else col[0] = col[1] = col[2] = 150;
        const int r = (int)(col[0] * shade), g = (int)(col[1] * shade), b = (int)(col[2] * shade);
        const int x0 = (int)std::max(0.0, std::floor(std::min({zs[0], zs[1], zs[2]}))), x1 = (int)std::min(w - 1.0, std::ceil(std::max({zs[0], zs[1], zs[2]})));
        const int yy0 = (int)std::max(0.0, std::floor(std::min({ys[0], ys[1], ys[2]}))), yy1 = (int)std::min(h - 1.0, std::ceil(std::max({ys[0], ys[1], ys[2]})));
        if (x1 < x0 || yy1 < yy0) continue;
        const double d = (zs[1] - zs[0]) * (ys[2] - ys[0]) - (zs[2] - zs[0]) * (ys[1] - ys[0]);
        if (std::fabs(d) < 1e-9) continue;
        for (int y = yy0; y <= yy1; ++y)
            for (int x = x0; x <= x1; ++x) {
                const double gx = x + 0.5, gy = y + 0.5;
                const double l1 = ((gx - zs[0]) * (ys[2] - ys[0]) - (zs[2] - zs[0]) * (gy - ys[0])) / d;
                const double l2 = ((zs[1] - zs[0]) * (gy - ys[0]) - (gx - zs[0]) * (ys[1] - ys[0])) / d;
                if (l1 >= -0.02 && l2 >= -0.02 && l1 + l2 <= 1.02) set(x, y, r, g, b);
            }
    }
    const int oz = (int)(-z0 * 1000), oy = h - 1 - (int)(-y0 * 1000);
    if (oz >= 0 && oz < w)
        for (int y = 0; y < h; ++y) set(oz, y, 230, 40, 40);
    if (oy >= 0 && oy < h)
        for (int x = 0; x < w; ++x) set(x, oy, 230, 40, 40);
    const std::string out = pathStr(OUT_ROOT / (key + "_side.png"));
    savePng(out, img, 3);
    log("  side grid %s: z from %.2f, y from %.2f (left / bottom edges), 1 px = 1 mm", out.c_str(), z0, y0);
}

// ---------------------------------------------------------------- build
const std::map<std::string, std::array<uint8_t, 4>> GLASS_TINT = {
    {"lens_rear", {10, 14, 20, 140}}, {"lens_front", {10, 14, 20, 140}}, {"lens", {40, 70, 60, 40}}};

Image solid(std::array<uint8_t, 4> c) {
    Image img;
    img.w = img.h = 4;
    for (int i = 0; i < 16; ++i) img.px.insert(img.px.end(), c.begin(), c.end());
    return img;
}

struct MapJob { std::string name; Maps spec; };

// Texture sources for a material's normal / occlusion-roughness-metal maps (full paths), or none.
std::optional<Maps> mapSpec(const Gun& g, const std::string& m, const std::string& texdir, const GlbInfo& glb) {
    if (g.glbMaps) {
        // The normal maps in these files are good; their metal / roughness maps are not (constant fully rough, or gloss
        // values that read as mirror-smooth). Roughness is made from the colour texture instead - brighter, worn
        // texels smoother - around each material's own value (`surface`: (roughness, metal), else (0.5, 0)).
        Maps spec;
        auto it = glb.materials.find(m);
        static const std::map<std::string, std::string> none;
        const auto& info = it == glb.materials.end() ? none : it->second;
        if (info.count("normal")) spec.normal = joinp(texdir, info.at("normal"));
        auto sf = g.surface.count(m) ? g.surface.at(m) : std::make_pair(0.5, 0.0);
        if (info.count("color")) {
            spec.rough = Chan::lum(joinp(texdir, info.at("color")));
            spec.rough.invert = true;
            spec.rough.scale = 0.4;
            spec.rough.bias = sf.first - 0.34;
        } else {
            spec.rough = Chan::num(sf.first);
        }
        spec.metal = Chan::num(sf.second);
        return spec;
    }
    auto it = g.maps.find(m);
    if (it == g.maps.end()) return std::nullopt;
    auto where = [&](const std::string& f) {
        for (const std::string& d : {texdir, g.textures.empty() ? std::string() : pathStr(SRC / u8path(g.textures))})
            if (!d.empty() && fileExists(joinp(d, f))) return joinp(d, f);
        fail("map %s not found", f.c_str());
    };
    Maps out = it->second;
    if (!out.normal.empty()) out.normal = where(out.normal);
    for (Chan* c : {&out.rough, &out.metal, &out.ao})
        if (c->kind == Chan::Tex) c->src = where(c->src);
    return out;
}

void write(const Gun& g, const std::map<std::string, std::pair<std::string, double>>& materials, std::vector<Prim>& prims,
           const std::vector<std::pair<std::string, V3>>& markers, const std::string& texdir, const GlbInfo& glb) {
    const std::string key = g.key;
    const fs::path out = OUT_ROOT / key;
    if (fs::is_directory(out)) fs::remove_all(out);
    fs::create_directories(out);
    auto outp = [&](const std::string& f) { return pathStr(out / f); };
    Json images = Json::array(), mats = Json::array();
    std::map<std::string, int> matIndex, texIndex;
    std::map<int, MapJob> matMaps;  // material index -> its maps
    std::set<std::string> matNames;
    for (auto& p : prims) matNames.insert(p.mat);
    for (const std::string& m : matNames) {
        if (GLASS_TINT.count(m)) {
            // Scope glass (the game draws <key>_lens_rear / _lens_front as coated glass) or a see-through dot-sight lens.
            const std::string name = m == "lens" ? "glass" : m;
            const std::string dst = key + "_" + name + ".png";
            savePng(outp(dst), solid(GLASS_TINT.at(m)), 4);
            texIndex[name] = (int)images.size();
            Json im = Json::object();
            im["uri"] = dst;
            images.push(im);
            Json mat = Json::object();
            mat["name"] = key + "_" + name;
            mat["pbrMetallicRoughness"]["baseColorTexture"]["index"] = texIndex[name];
            mat["pbrMetallicRoughness"]["metallicFactor"] = 0.0;
            mat["pbrMetallicRoughness"]["roughnessFactor"] = 0.05;
            mat["alphaMode"] = "BLEND";
            mat["extras"]["finish"] = false;
            matIndex[m] = (int)mats.size();
            mats.push(mat);
            continue;
        }
        if (!materials.count(m)) {
            // No texture in the source (a tiny bracket): plain dark grey.
            const std::string name = lower(m);
            if (!texIndex.count(name)) {
                const std::string dst = key + "_" + name + ".png";
                savePng(outp(dst), solid({38, 38, 40, 255}), 3);
                texIndex[name] = (int)images.size();
                Json im = Json::object();
                im["uri"] = dst;
                images.push(im);
            }
            matIndex[m] = (int)mats.size();
            Json mat = Json::object();
            mat["name"] = key + "_" + name;
            mat["extras"]["finish"] = false;
            if (g.isFinish(m)) {  // its plain grey is the shading reference
                mat["extras"]["finish"] = true;
                mat["extras"]["finishRef"] = 0.149;
                mat["extras"]["finishRefPaint"] = 0.149;
                log("  finish on %s (untextured)", m.c_str());
            }
            mat["pbrMetallicRoughness"]["baseColorTexture"]["index"] = texIndex[name];
            mat["pbrMetallicRoughness"]["metallicFactor"] = 0.3;
            mat["pbrMetallicRoughness"]["roughnessFactor"] = 0.55;
            mats.push(mat);
            continue;
        }
        const auto [tex, opacity] = materials.at(m);
        std::string name = tex.substr(0, tex.rfind('.') == std::string::npos ? tex.size() : tex.rfind('.'));
        for (const char* cut : {"1_diff", "_color"})
            for (size_t p; (p = name.find(cut)) != std::string::npos;) name.erase(p, std::strlen(cut));
        name = lower(name);
        if (opacity < 1.0) name += "_window";
        const std::string src = joinp(texdir, tex);
        const std::string fix = g.fix.count(tex) ? g.fix.at(tex) : "";
        std::optional<Image> rgb;
        if (!texIndex.count(name)) {
            const std::string dst = key + "_" + name + ".png";
            if (opacity < 1.0) {
                Image img = loadAny(src);
                const uint8_t a = (uint8_t)std::nearbyint(opacity * 255);
                for (size_t i = 3; i < img.px.size(); i += 4) img.px[i] = a;
                savePng(outp(dst), img, 4);
                img = loadAny(src);
                rgb = img;
            } else if (!fix.empty()) {
                Image img = loadAny(src);
                for (size_t i = 3; i < img.px.size(); i += 4) img.px[i] = 255;
                unpink(img);
                savePng(outp(dst), img, 3);
                rgb = img;
            } else {
                copyAny(src, outp(dst));
            }
            texIndex[name] = (int)images.size();
            Json im = Json::object();
            im["uri"] = dst;
            images.push(im);
        }
        const bool finish = g.isFinish(m);
        Json mat = Json::object();
        std::string mn = m;
        if (size_t p = mn.find("1Mtl"); p != std::string::npos) mn.erase(p, 4);
        mat["name"] = key + "_" + lower(mn);
        mat["pbrMetallicRoughness"]["baseColorTexture"]["index"] = texIndex[name];
        mat["pbrMetallicRoughness"]["metallicFactor"] = 0.3;
        mat["pbrMetallicRoughness"]["roughnessFactor"] = 0.55;
        mat["extras"]["finish"] = finish;
        // Surface maps (made once per texture below; the indices are filled in after).
        std::optional<Maps> spec = mapSpec(g, m, texdir, glb);
        if (spec) matMaps[(int)mats.size()] = {name, *spec};
        if (finish) {
            if (!rgb) rgb = loadImage(outp(key + "_" + name + ".png"));
            std::vector<const Prim*> pm;
            for (auto& p : prims)
                if (p.mat == m) pm.push_back(&p);
            auto [ref, refPaint] = textureRef(*rgb, pm);
            mat["extras"]["finishRef"] = pyRound(ref, 4);
            mat["extras"]["finishRefPaint"] = pyRound(refPaint, 4);
            log("  finish on %s (texture luminance %.3f plain, %.3f painted)", m.c_str(), ref, refPaint);
        }
        if (opacity < 1.0) mat["alphaMode"] = "BLEND";
        matIndex[m] = (int)mats.size();
        mats.push(mat);
    }

    // Normal and occlusion / roughness / metal maps, once per texture name.
    std::map<std::string, std::vector<std::pair<std::string, std::string>>> made;  // name -> (kind, file)
    for (auto& [mi, job] : matMaps) {
        if (made.count(job.name)) continue;
        auto& mk = made[job.name];
        const Maps& sp = job.spec;
        if (!sp.normal.empty()) {
            const std::string f = key + "_" + job.name + "_n.png";
            makeNormal(outp(f), sp.normal, sp.normalSize, sp.greenDown);
            mk.push_back({"normal", f});
            log("  normal map %s", f.c_str());
        }
        if (sp.rough.kind != Chan::None || sp.metal.kind != Chan::None || sp.ao.kind != Chan::None) {
            const std::string f = key + "_" + job.name + "_orm.png";
            makeOrm(outp(f), 512, sp.ao, sp.rough, sp.metal);
            mk.push_back({"orm", f});
            log("  orm map %s", f.c_str());
        }
    }
    for (auto& [mi, job] : matMaps) {
        Json& mat = mats.a[mi];
        for (auto& [kind, f] : made[job.name]) {
            if (!fs::exists(out / f)) continue;
            if (!texIndex.count(f)) {
                texIndex[f] = (int)images.size();
                Json im = Json::object();
                im["uri"] = f;
                images.push(im);
            }
            if (kind == "normal") {
                mat["normalTexture"]["index"] = texIndex[f];
            } else {
                mat["pbrMetallicRoughness"]["metallicRoughnessTexture"]["index"] = texIndex[f];
                mat["pbrMetallicRoughness"]["metallicFactor"] = 1.0;
                mat["pbrMetallicRoughness"]["roughnessFactor"] = 1.0;
                mat["occlusionTexture"]["index"] = texIndex[f];
            }
        }
    }

    const std::vector<std::string> parts = {"charging_handle", "magazine"};
    const std::vector<std::string> joints = {"root", "charging_handle", "magazine"};
    GltfWriter W;
    Json gprims = Json::array();
    for (auto& p : prims) {
        const size_t n = p.pos.size();
        std::vector<float> pos, nrm, uv, wt(n * 4, 0.0f);
        std::vector<uint8_t> jt(n * 4, 0);
        const int ji = (int)(std::find(joints.begin(), joints.end(), p.part) - joints.begin());
        for (size_t i = 0; i < n; ++i) {
            pos.insert(pos.end(), {(float)p.pos[i].x, (float)p.pos[i].y, (float)p.pos[i].z});
            nrm.insert(nrm.end(), {(float)p.nrm[i].x, (float)p.nrm[i].y, (float)p.nrm[i].z});
            uv.insert(uv.end(), {(float)p.uv[i][0], (float)p.uv[i][1]});
            jt[i * 4] = (uint8_t)(ji < (int)joints.size() ? ji : 0);
            wt[i * 4] = 1.0f;
        }
        Json at = Json::object();
        at["POSITION"] = W.addFloats(pos, 3, "VEC3", 34962, true);
        at["NORMAL"] = W.addFloats(nrm, 3, "VEC3", 34962);
        at["TEXCOORD_0"] = W.addFloats(uv, 2, "VEC2", 34962);
        at["JOINTS_0"] = W.add(jt.data(), n, 4, 5121, "VEC4", 34962);
        at["WEIGHTS_0"] = W.addFloats(wt, 4, "VEC4", 34962);
        Json pr = Json::object();
        pr["attributes"] = at;
        pr["indices"] = W.add(p.idx.data(), p.idx.size(), 1, 5125, "SCALAR", 34963);
        pr["material"] = matIndex.at(p.mat);
        pr["mode"] = 4;
        gprims.push(pr);
    }
    std::vector<float> ibm;
    for (size_t j = 0; j < joints.size(); ++j)
        for (int k = 0; k < 16; ++k) ibm.push_back(k % 5 == 0 ? 1.0f : 0.0f);
    const int ibmAcc = W.addFloats(ibm, 16, "MAT4", 0);
    Json nodes = Json::array();
    {
        Json n0 = Json::object();
        n0["name"] = key;
        n0["mesh"] = 0;
        n0["skin"] = 0;
        nodes.push(n0);
        Json n1 = Json::object();
        n1["name"] = "root";
        Json ch = Json::array();
        for (size_t k = 0; k < parts.size(); ++k) ch.push((int)(2 + k));
        n1["children"] = ch;
        nodes.push(n1);
        for (auto& p : parts) {
            Json n = Json::object();
            n["name"] = p;
            nodes.push(n);
        }
        for (auto& [name, p] : markers) {
            Json n = Json::object();
            n["name"] = name;
            Json t = Json::array();
            t.push(p.x);
            t.push(p.y);
            t.push(p.z);
            n["translation"] = t;
            nodes.push(n);
        }
    }
    Json gl = Json::object();
    gl["asset"]["version"] = "2.0";
    gl["asset"]["generator"] = "Vectorpoint tools/wpnbuild.cpp";
    gl["scene"] = 0;
    {
        Json sc = Json::object();
        sc["name"] = key;
        Json sn = Json::array();
        sn.push(0);
        sn.push(1);
        for (size_t k = 2 + parts.size(); k < nodes.size(); ++k) sn.push((int)k);
        sc["nodes"] = sn;
        gl["scenes"].push(sc);
    }
    gl["nodes"] = nodes;
    {
        Json m = Json::object();
        m["name"] = key;
        m["primitives"] = gprims;
        gl["meshes"].push(m);
    }
    {
        Json sk = Json::object();
        Json js = Json::array();
        for (size_t k = 1; k < 2 + parts.size(); ++k) js.push((int)k);
        sk["joints"] = js;
        sk["inverseBindMatrices"] = ibmAcc;
        gl["skins"].push(sk);
    }
    gl["materials"] = mats;
    Json texs = Json::array();
    for (size_t i = 0; i < images.size(); ++i) {
        Json t = Json::object();
        t["source"] = (int)i;
        t["sampler"] = 0;
        texs.push(t);
    }
    gl["textures"] = texs;
    gl["images"] = images;
    {
        Json s = Json::object();
        s["magFilter"] = 9729;
        s["minFilter"] = 9987;
        s["wrapS"] = 10497;
        s["wrapT"] = 10497;
        gl["samplers"].push(s);
    }
    gl["accessors"] = W.accessors;
    gl["bufferViews"] = W.views;
    {
        Json b = Json::object();
        b["uri"] = key + ".bin";
        b["byteLength"] = W.bin.size();
        gl["buffers"].push(b);
    }
    writeBytes(out / (key + ".bin"), W.bin);
    writeText(out / (key + ".gltf"), gl.dump(1));
    size_t tris = 0;
    for (auto& p : prims) tris += p.idx.size() / 3;
    std::string mk;
    for (auto& [n, p] : markers) mk += format("%s%s: [%.4f, %.4f, %.4f]", mk.empty() ? "" : ", ", n.c_str(), p.x, p.y, p.z);
    log("  wrote %s (%zu triangles, %zu materials, markers {%s})", pathStr(out / (key + ".gltf")).c_str(), tris, mats.size(), mk.c_str());
}

// Inside a scope's eyepiece and objective bells - the walls facing the optic's axis and the rings round the glass - the
// tube keeps its own black under a skin or wrap, as on a coated real scope (a picture smeared down the inside of the
// tube reads as a hole lit from within). Those faces of finish materials become '<material>_inner', which share the
// material's textures and maps but keep their look. Only the scope's own materials (`optic`) are looked at.
void opticInner(const std::vector<V3>& P, const Source& s, const std::vector<V3>& N, std::vector<std::string>& faceMat, const Gun& g,
                V3 rear, V3 front, double rr, double rf, const std::set<std::string>& optic) {
    std::set<std::string> fin;
    for (auto& f : g.finish)
        if (optic.count(f)) fin.insert(f);
    const V3 axis = front - rear;
    const double length = norm(axis);
    const V3 ax = axis / length;
    int count = 0;
    for (size_t i = 0; i < s.F.size(); ++i) {
        const std::string m = faceMat[i];
        if (!fin.count(m)) continue;
        const V3 q[3] = {P[s.F[i][0].v], P[s.F[i][1].v], P[s.F[i][2].v]};
        const V3 c{(q[0].x + q[1].x + q[2].x) / 3.0, (q[0].y + q[1].y + q[2].y) / 3.0, (q[0].z + q[1].z + q[2].z) / 3.0};
        const double t = dot(c - rear, ax);
        const V3 radial = (c - rear) - ax * t;
        const double rd = norm(radial);
        // Anywhere from 5 cm behind the eyepiece glass to 5 cm ahead of the objective (the tube between them shows
        // through the glass), within the bell's reach of the axis: the face's nearest corner counts, so the long fan
        // triangles of a flared bell are taken whole.
        double rvMin = 1e30, rvMax = -1e30;
        for (auto& p : q) {
            const double tv = dot(p - rear, ax);
            const double rv = norm((p - rear) - ax * tv);
            rvMin = std::min(rvMin, rv);
            rvMax = std::max(rvMax, rv);
        }
        if (!(-0.05 < t && t < length + 0.05)) continue;
        const double r = rr + (rf - rr) * std::min(std::max(t / length, 0.0), 1.0);
        if (rvMin > 1.4 * r) continue;
        const bool eye = t < 0.5 * length;
        const double outd = eye ? -t : t - length;  // past the glass toward the bell's open end
        // The face's own plane (its smoothed corner normals bend toward the outside at a bell's rim), turned to the
        // side its corner normals face.
        V3 nv = cross(q[1] - q[0], q[2] - q[0]);
        const double ln = norm(nv);
        if (ln <= 0) continue;
        nv = nv / ln;
        const int n0 = s.F[i][0].n, n1 = s.F[i][1].n, n2 = s.F[i][2].n;
        if (!N.empty() && std::min({n0, n1, n2}) >= 0) {
            const V3 mean{(N[n0].x + N[n1].x + N[n2].x) / 3.0, (N[n0].y + N[n1].y + N[n2].y) / 3.0, (N[n0].z + N[n1].z + N[n2].z) / 3.0};
            if (dot(nv, mean) < 0.0) nv = -nv;
        }
        const double inward = -dot(nv, radial / std::max(rd, 1e-9));
        const double facingOut = dot(nv, ax) * (eye ? -1.0 : 1.0);
        // Walls facing the axis, and the flat ring round the glass (the eyepiece / objective rim) out to a quarter
        // beyond the glass's radius.
        if (inward > 0.3 || (facingOut > 0.85 && rvMax < 1.25 * r && std::fabs(outd) < 0.025)) {
            faceMat[i] = m + "_inner";
            ++count;
        }
    }
    log("  scope bells: %d inside faces keep their own finish", count);
}

void build(Gun g) {
    log("%s", g.key.c_str());
    const std::string src = pathStr(SRC / u8path(g.source));
    const std::string virt = "<" + g.key + ">";
    Source s;
    std::string texdir;
    GlbInfo glb;
    if (endsWith(lower(src), ".glb")) {
        s = loadGlb(g, virt, glb);
        texdir = virt;
    } else if (endsWith(lower(src), ".fbx")) {
        s = loadFbx(g, virt);
        texdir = virt;
    } else {
        s = readObj(src);
        texdir = pathStr(SRC / u8path(g.textures));
    }
    auto& FG = s.FG;
    auto& FM = s.FM;
    if (!g.splitBase.empty()) {
        for (size_t i = 0; i < FM.size(); ++i) {
            if (FM[i] != g.splitBase) continue;
            std::string part = g.splitDefault;
            for (auto& [k, p] : g.splitGroups)
                if (groupMatch(FG[i], {k})) {
                    part = p;
                    break;
                }
            FM[i] = part;
        }
        std::set<std::string> ps = {g.splitDefault};
        for (auto& [k, p] : g.splitGroups) ps.insert(p);
        for (auto& p : ps) {
            g.materials[p] = g.materials[g.splitBase];
            if (g.maps.count(g.splitBase)) g.maps[p] = g.maps[g.splitBase];
        }
        std::set<std::string> used(FM.begin(), FM.end());
        std::string list;
        for (auto& u : used) list += (list.empty() ? "" : ", ") + u;
        log("  parts as materials: [%s]", list.c_str());
    }
    if (g.glbMaterials) {
        std::set<std::string> used;
        for (auto& m : FM) used.insert(startsWith(m, "GLASS_") ? m.substr(6) : m);
        g.materials.clear();
        std::string missing;
        for (auto& m : used) {
            if (m.empty() || m == NONE) continue;
            auto it = glb.materials.find(m);
            if (it != glb.materials.end() && it->second.count("color")) g.materials[m] = {it->second.at("color"), 1.0};
            else missing += (missing.empty() ? "" : ", ") + m;
        }
        if (!missing.empty()) log("  materials without a colour map (drawn plain): [%s]", missing.c_str());
    }
    // Frame: rotation rows = the gun's left, up, forward in source axes.
    M3 R;
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) R[r][c] = 0;
    for (int r = 0; r < 3; ++r) R[r][g.axes[r][0]] = g.axes[r][1];
    V3 o = g.origin;
    if (!g.hasOrigin) {
        // Bore from the muzzle: the cross-section centre of the front 3 mm; along the bore the origin is at source 0.
        double zmax = -1e30;
        for (auto& v : s.V) zmax = std::max(zmax, (R * v).z);
        V3 lo{1e30, 1e30, 1e30}, hi{-1e30, -1e30, -1e30};
        for (auto& v : s.V) {
            const V3 p = R * v;
            if (p.z > zmax - 0.003 / g.scale) lo = vmin(lo, p), hi = vmax(hi, p);
        }
        const V3 c = (lo + hi) * 0.5;
        o = transpose(R) * V3{c.x, c.y, 0.0};
    }
    const double sc = g.scale;
    std::vector<V3> P(s.V.size()), N(s.VN.size());
    for (size_t i = 0; i < s.V.size(); ++i) P[i] = (R * (s.V[i] - o)) * sc;
    for (size_t i = 0; i < s.VN.size(); ++i) N[i] = R * s.VN[i];
    V3 lo{1e30, 1e30, 1e30}, hi{-1e30, -1e30, -1e30};
    for (auto& p : P) lo = vmin(lo, p), hi = vmax(hi, p);
    log("  %zu positions, %zu triangles; %.3f m wide, %.3f m tall, %.3f m long", P.size(), s.F.size(), hi.x - lo.x, hi.y - lo.y, hi.z - lo.z);

    auto partOf = [&](const std::string& grp) -> std::string {
        return groupMatch(grp, g.magazine) ? "magazine" : groupMatch(grp, g.charging) ? "charging_handle" : "body";
    };
    auto groupPoints = [&](const std::vector<std::string>& keys) {
        std::vector<int> vs;
        for (size_t i = 0; i < s.F.size(); ++i)
            if (groupMatch(FG[i], keys))
                for (auto& c : s.F[i]) vs.push_back(c.v);
        std::sort(vs.begin(), vs.end());
        vs.erase(std::unique(vs.begin(), vs.end()), vs.end());
        std::vector<V3> out;
        for (int v : vs) out.push_back(P[v]);
        return out;
    };
    auto bodyGroups = [&] {
        std::set<std::string> gs;
        for (auto& grp : FG)
            if (partOf(grp) == "body" && grp != NONE) gs.insert(grp);
        return std::vector<std::string>(gs.begin(), gs.end());
    };
    if (GRID) sideGrid(g.key, P, s, partOf);

    // Firing grip: the grip's centre 45 % of the way down it, where the hand closes. Without a grip group: the body
    // under the receiver between the stock and the trigger guard (or inside the gun's grip box, gun space z / y).
    std::vector<V3> G;
    if (g.hasGripBox) {
        for (auto& p : groupPoints(bodyGroups()))
            if (p.z > g.gripZ.a && p.z < g.gripZ.b && p.y > g.gripY.a && p.y < g.gripY.b && std::fabs(p.x) < 0.03) G.push_back(p);
    } else if (!g.grip.empty()) {
        G = groupPoints({g.grip});
    } else {
        const auto trig = groupPoints({"trigger"});
        if (!trig.empty()) {
            std::vector<double> tz;
            for (auto& p : trig) tz.push_back(p.z);
            const double tm = meanOf(tz);
            for (auto& p : groupPoints(bodyGroups()))
                if (p.z < tm - 0.012 && p.z > tm - 0.13 && p.y < -0.050 && std::fabs(p.x) < 0.03) G.push_back(p);
        }
    }
    V3 hand;
    if (G.empty()) {
        hand = {0.0, -0.06, -0.05};
        log("  grip: not found (set a grip box from --grid)");
    } else {
        double y0 = 1e30, y1 = -1e30;
        for (auto& p : G) y0 = std::min(y0, p.y), y1 = std::max(y1, p.y);
        const double y = y1 - 0.45 * (y1 - y0);
        double z0 = 1e30, z1 = -1e30;
        for (auto& p : G)
            if (std::fabs(p.y - y) < 0.004) z0 = std::min(z0, p.z), z1 = std::max(z1, p.z);
        hand = {0.0, y, 0.5 * (z0 + z1)};
        log("  grip centre %s (grip %.3f m tall)", v3s(hand).c_str(), y1 - y0);
    }

    V3 eject;
    if (g.hasEjectAt) {
        eject = g.ejectAt;
    } else if (!g.ejectEmpty.empty()) {
        if (!glb.empties.count(g.ejectEmpty)) fail("no empty %s", g.ejectEmpty.c_str());
        eject = (R * (glb.empties.at(g.ejectEmpty) - o)) * sc;
    } else {
        const auto D = groupPoints({g.port});
        V3 dl{1e30, 1e30, 1e30}, dh{-1e30, -1e30, -1e30};
        for (auto& p : D) dl = vmin(dl, p), dh = vmax(dh, p);
        eject = {dl.x - 0.004, 0.5 * (dl.y + dh.y), 0.5 * (dl.z + dh.z)};
    }
    std::vector<std::pair<std::string, V3>> markers = {{"weapon_hand_r", hand}, {"shell_eject", eject}};
    auto setMarker = [&](const std::string& n, V3 p) {
        for (auto& m : markers)
            if (m.first == n) {
                m.second = p;
                return;
            }
        markers.push_back({n, p});
    };
    // A vertical foregrip (`foregrip`: its material): the centres of its top (just under the rail clamp) and bottom,
    // so the game's support hand closes round it.
    if (!g.foregrip.empty()) {
        std::vector<V3> Q;
        for (size_t i = 0; i < s.F.size(); ++i)
            if (FM[i] == g.foregrip)
                for (auto& c : s.F[i]) Q.push_back(P[c.v]);
        if (!Q.empty()) {
            double y0 = 1e30, y1 = -1e30;
            for (auto& p : Q) y0 = std::min(y0, p.y), y1 = std::max(y1, p.y);
            const double h = y1 - y0;
            V3 bl{1e30, 1e30, 1e30}, bh{-1e30, -1e30, -1e30}, nl{1e30, 1e30, 1e30}, nh{-1e30, -1e30, -1e30};
            for (auto& p : Q) {
                if (p.y < y0 + 0.15 * h) bl = vmin(bl, p), bh = vmax(bh, p);
                // The tube's middle, below the clamp: the top marker sits a fifth of the way down.
                if (std::fabs(p.y - (y1 - 0.2 * h)) < 0.1 * h) nl = vmin(nl, p), nh = vmax(nh, p);
            }
            const V3 ft{0.5 * (nl.x + nh.x), y1 - 0.2 * h, 0.5 * (nl.z + nh.z)};
            const V3 fb{0.5 * (bl.x + bh.x), y0 + 0.03 * h, 0.5 * (bl.z + bh.z)};
            setMarker("foregrip_top", ft);
            setMarker("foregrip_bottom", fb);
            log("  foregrip: top %s bottom %s (%.3f m tall)", v3s(ft).c_str(), v3s(fb).c_str(), h);
        }
    }

    std::vector<std::string> faceMat = FM;
    bool hasLens = false;
    double lensR[2] = {0, 0};
    std::set<std::string> optic;
    const Sights& sight = g.sights;
    std::vector<std::array<int, 3>> tris;
    for (auto& f : s.F) tris.push_back({f[0].v, f[1].v, f[2].v});
    if (sight.kind == "irons") {
        if (!sight.hasBoxes) {
            log("  irons: no search boxes yet (read them off --grid)");
        } else {
            V3 r, f;
            findIrons(P, tris, sight, r, f);
            setMarker("iron_rear", r);
            setMarker("iron_front", f);
        }
    } else if (sight.kind == "scope_group") {
        // A scope modelled as its own part: the eyepiece and objective are the centres of its rear and front ends; the
        // end caps' faces round the axis are the lenses (drawn by the game as coated glass).
        const auto S = groupPoints({sight.group});
        double z0 = 1e30, z1 = -1e30;
        for (auto& p : S) z0 = std::min(z0, p.z), z1 = std::max(z1, p.z);
        auto end = [&](bool rearEnd, V3& c, double& r) {
            V3 l{1e30, 1e30, 1e30}, h{-1e30, -1e30, -1e30};
            for (auto& p : S)
                if (rearEnd ? p.z < z0 + 0.006 : p.z > z1 - 0.006) l = vmin(l, p), h = vmax(h, p);
            c = (l + h) * 0.5;
            r = 0.5 * std::min(h.x - l.x, h.y - l.y);
        };
        V3 cr, cf;
        double rr, rf;
        end(true, cr, rr);
        end(false, cf, rf);
        const V3 rear{cr.x, cr.y, z0}, front{cf.x, cf.y, z1};
        setMarker("scope_rear", rear);
        setMarker("scope_front", front);
        int nRear = 0, nFront = 0;
        for (size_t i = 0; i < s.F.size(); ++i) {
            if (!groupMatch(FG[i], {sight.group})) continue;
            const V3 q[3] = {P[s.F[i][0].v], P[s.F[i][1].v], P[s.F[i][2].v]};
            const V3 c{(q[0].x + q[1].x + q[2].x) / 3.0, (q[0].y + q[1].y + q[2].y) / 3.0, (q[0].z + q[1].z + q[2].z) / 3.0};
            const V3 n = cross(q[1] - q[0], q[2] - q[0]);
            const double ln = norm(n);
            if (ln <= 0 || std::fabs(n.z) / ln < 0.85) continue;
            if (std::fabs(c.z - rear.z) < 0.025 && std::hypot(c.x - rear.x, c.y - rear.y) < 0.8 * rr) faceMat[i] = "lens_rear", ++nRear;
            if (std::fabs(c.z - front.z) < 0.025 && std::hypot(c.x - front.x, c.y - front.y) < 0.8 * rf) faceMat[i] = "lens_front", ++nFront;
        }
        log("  scope: eyepiece %s (r %.1f mm), objective %s (r %.1f mm), lens faces rear %d front %d", v3s(rear).c_str(), 1000 * rr,
            v3s(front).c_str(), 1000 * rf, nRear, nFront);
        hasLens = true;
        lensR[0] = rr;
        lensR[1] = rf;
        for (size_t i = 0; i < s.F.size(); ++i)
            if (groupMatch(FG[i], {sight.group})) optic.insert(faceMat[i]);
    } else if (sight.kind == "holo") {
        const Holo win = findHoloWindow(P, s, sight.mat);
        // Panes modelled in the window (any material) are its glass: see-through, faintly tinted.
        const double halfH = win.edge.y - win.front.y;
        int panes = 0;
        for (size_t i = 0; i < s.F.size(); ++i) {
            const V3 q[3] = {P[s.F[i][0].v], P[s.F[i][1].v], P[s.F[i][2].v]};
            const V3 c{(q[0].x + q[1].x + q[2].x) / 3.0, (q[0].y + q[1].y + q[2].y) / 3.0, (q[0].z + q[1].z + q[2].z) / 3.0};
            const V3 n = cross(q[1] - q[0], q[2] - q[0]);
            const double ln = norm(n);
            if (ln <= 0 || std::fabs(n.z) / ln < 0.7) continue;
            if (std::fabs(c.x - win.front.x) < win.halfW - 0.0005 && std::fabs(c.y - win.front.y) < halfH - 0.0005 && win.z0 < c.z && c.z < win.z1) {
                faceMat[i] = "lens";
                ++panes;
            }
        }
        log("  holo glass: %d faces in the window", panes);
        setMarker("optic_rear", win.rear);
        setMarker("optic_front", win.front);
        setMarker("optic_lens_edge", win.edge);
        setMarker("optic_holo", win.front);
    } else {
        std::vector<int> glass;
        for (size_t i = 0; i < FM.size(); ++i)
            if (startsWith(FM[i], "GLASS_")) glass.push_back((int)i);
        auto discs = glassDiscs(P, s, glass);
        for (auto& d : discs) log("  glass disc at %s r %.4f (%zu faces)", v3s(d.c).c_str(), d.r, d.faces.size());
        // The scope's eyepiece is the rearmost glass on the bore line, its objective the frontmost; anything else (a
        // dot sight on top) is see-through tinted glass.
        std::vector<int> onAxis;
        for (int k = 0; k < (int)discs.size(); ++k)
            if (std::fabs(discs[k].c.x) < 0.01 && discs[k].r > 0.008) onAxis.push_back(k);
        if (onAxis.size() < 2) fail("scope lenses not found");
        const int rear = onAxis.front(), front = onAxis.back();
        setMarker("scope_rear", discs[rear].c);
        setMarker("scope_front", discs[front].c);
        for (int k = 0; k < (int)discs.size(); ++k) {
            const char* tag = k == rear ? "lens_rear" : k == front ? "lens_front" : "lens";
            for (int i : discs[k].faces) faceMat[i] = tag;
        }
        log("  scope: eyepiece %s, objective %s", v3s(discs[rear].c).c_str(), v3s(discs[front].c).c_str());
        hasLens = true;
        lensR[0] = discs[rear].r;
        lensR[1] = discs[front].r;
        optic.insert(sight.optic.begin(), sight.optic.end());
    }
    if (hasLens) {
        V3 rear, front;
        for (auto& m : markers) {
            if (m.first == "scope_rear") rear = m.second;
            if (m.first == "scope_front") front = m.second;
        }
        opticInner(P, s, N, faceMat, g, rear, front, lensR[0], lensR[1], optic);
        std::set<std::string> inner;
        for (auto& m : faceMat)
            if (endsWith(m, "_inner")) inner.insert(m);
        for (auto& m : inner) {
            const std::string base = m.substr(0, m.size() - 6);
            g.materials[m] = g.materials[base];
            if (g.maps.count(base)) g.maps[m] = g.maps[base];
        }
    }

    // Primitives: one per (material, part), vertices in first-use order.
    struct Grp { std::vector<Corner> verts; std::vector<uint32_t> idx; std::map<Corner, uint32_t> lut; };
    std::map<std::pair<std::string, std::string>, Grp> groups;
    for (size_t i = 0; i < s.F.size(); ++i) {
        Grp& gr = groups[{faceMat[i], partOf(FG[i])}];
        for (const Corner& c : s.F[i]) {
            auto it = gr.lut.find(c);
            if (it == gr.lut.end()) {
                it = gr.lut.emplace(c, (uint32_t)gr.verts.size()).first;
                gr.verts.push_back(c);
            }
            gr.idx.push_back(it->second);
        }
    }
    std::vector<Prim> prims;
    for (auto& [k, gr] : groups) {
        Prim p;
        p.mat = k.first;
        p.part = k.second;
        for (const Corner& c : gr.verts) {
            p.pos.push_back(P[c.v]);
            std::array<double, 2> uv{0.0, 0.0};
            if (c.t >= 0) uv = s.VT[c.t];
            else if (!s.VT.empty()) uv = {0.0, 0.0};
            p.uv.push_back({uv[0], 1.0 - uv[1]});
            V3 n = N.empty() ? V3{} : N[std::max(c.n, 0)];
            p.nrm.push_back(n / std::max(norm(n), 1e-9));
        }
        p.idx = gr.idx;
        prims.push_back(std::move(p));
    }
    for (const char* nm : {"magazine", "charging_handle", "body"}) {
        size_t t = 0;
        for (auto& p : prims)
            if (p.part == nm) t += p.idx.size() / 3;
        log("  part %-16s %6zu triangles", nm, t);
    }
    write(g, g.materials, prims, markers, texdir, glb);
    for (auto it = VFILES.begin(); it != VFILES.end();) it = startsWith(it->first, virt) ? VFILES.erase(it) : std::next(it);
    loadCache.clear();
}

}  // namespace

int main(int argc, char** argv) {
    const fs::path root = projectRoot();
    SRC = root / "models" / "weapons" / "urban_strike_weapons";
    OUT_ROOT = u8path(argValue(argc, argv, "--out", pathStr(root / "models" / "weapons" / "models").c_str()));
    GRID = hasArg(argc, argv, "--grid");
    auto guns = makeGuns();
    std::vector<std::string> want;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--out")) {
            ++i;
            continue;
        }
        if (argv[i][0] != '-') want.push_back(argv[i]);
    }
    for (auto& g : guns)
        if (want.empty() || std::find(want.begin(), want.end(), g.key) != want.end()) build(g);
    for (auto& w : want) {
        bool known = false;
        for (auto& g : guns) known |= g.key == w;
        if (!known) fail("unknown gun %s", w.c_str());
    }
    return 0;
}
