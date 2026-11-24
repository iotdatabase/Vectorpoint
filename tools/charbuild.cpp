// Turns the soldier models in models\characters\NN_Name (static Tripo meshes in A-pose: OBJ + PBR textures, or vertex
// colours) and the robots in models\characters\robots into rigged, game-ready characters:
// models\characters\soldiers\<key>\<key>.gltf.
//
//   build\tools\charbuild.exe check [key ...]   rig + posed test renders only (seconds)
//   build\tools\charbuild.exe build [key ...]   rig, bake, texture and export
//   options: --chars <characters dir> (default models\characters), --renders <dir> (default build\charbuild),
//            --out <dir> (default <characters dir>\soldiers)
//
// The skeleton uses the bone names and layout the game's character loader and pose code expect (gltf_model.cpp:
// pelvis, spine_0..3, neck_0, head_0, clavicle/arm_upper/arm_lower/hand, finger_<name>_<0..2>, leg_upper/leg_lower/
// ankle/ball, eyeball_l/r), and the body is scaled to the same model height (1.98 units, facing glTF +Z) as the
// characters the procedural pose and weapon hold were tuned on. Joints are found from the mesh itself: legs and arms
// from slice centroids, the arm axis by a line fit, the crotch and armpits from where the gaps between the limbs close.
// Skin weights come from bone heat on a closed voxel copy of the body (the source meshes are loose parts), carried
// back to the real mesh, then cleaned: small loose parts move rigidly, four influences per vertex. A machine of
// separate rigid parts is weighted by geometry instead. Everything is worked in Blender's frame (z up, facing -y), as
// the tool was first written, and turned to glTF's (y up, facing +z) on export.
#include "common/bake.h"
#include "common/gltf.h"
#include "common/heat.h"
#include "common/image.h"
#include "common/json.h"
#include "common/mesh.h"
#include "common/raster.h"
#include "common/toolkit.h"
#include "ufbx/ufbx.h"
#include "xatlas/xatlas.h"

#include <chrono>
#include <functional>
#include <optional>
#include <set>
#include <unordered_map>

using namespace tk;

namespace {

const double HEIGHT = 1.98;  // model units, feet to crown (the loader fits this to the game's player height)
const char* FINGERS[5] = {"thumb", "index", "middle", "ring", "pinky"};

// ---------------------------------------------------------------- the models
struct APose { int axis = 0; double out = 0, pivotY = 0, pivotZ = 0, angle = 0; };
struct Recolor {
    std::vector<std::string> whiten, declutter;
    std::map<std::string, std::array<double, 3>> colors, faceColors;
    std::optional<double> metal;
};
struct Model {
    std::string key, folder;
    bool vcol = false, mechanical = false, greenDown = false, posed = false, bakeMats = false, weld = true, whole = false;
    std::string obj = "*.obj", base, normal;  // soldier sources: OBJ pattern, texture overrides (globs)
    std::string fbx, glb, convert;            // robot sources
    std::vector<std::string> parts;           // FBX: one texture set per material
    std::map<std::string, std::string> tex;   // FBX: one set given outright (base, normal, rough, metal, ao)
    int triangles = 0, thinMin = 96, faceTex = 0, texSize = 2048;
    std::vector<std::string> drop, dropMats;
    double armsOut = 0, tone = 1.0;
    std::optional<APose> apose;
    std::optional<Recolor> recolor;
};

std::vector<Model> models() {
    std::vector<Model> M;
    auto soldier = [&](const char* key, const char* folder, bool vcol = false) {
        Model m;
        m.key = key;
        m.folder = folder;
        m.vcol = vcol;
        M.push_back(m);
        return &M.back();
    };
    soldier("desert", "04_Desert", true);
    soldier("engineer", "02_Engineer");
    soldier("medic", "03_Medic", true)->obj = "tripo_convert_38293fe0*.obj";
    soldier("sniper", "05_Sniper");
    soldier("ghillie", "07_Ghillie_B");
    soldier("rifleman", "09_Gear_A", true);
    soldier("arctic", "01_Arctic");
    {
        Model* e = soldier("exo", "10_Exo");
        e->base = "Preview/tripo_image_*_0.jpg";
        e->normal = "Preview/tripo_image_*_2.jpg";
    }
    soldier("nightops", "11_Gear_B");
    soldier("support", "12_Support");
    soldier("armor", "08_Armor");
    {
        // The robot (models\characters\robots\robot_1): an FBX of 117 hard-surface parts in a T-pose with four PBR
        // texture sets (torso, legs, arms, head; 4096 px, DirectX normal maps, ambient occlusion included). Each set
        // stays its own material at 2048 px, the source's occlusion is used instead of a bake, and the parts are
        // thinned from 436k to about 60k triangles (small parts keep at least 96). T-pose to the soldiers' A-pose:
        // every part out past the shoulder balls (source metres: arms along +-Y at 1.468 m, the balls 0.21 m out)
        // swings 50 degrees down about its ball.
        Model m;
        m.key = "robot";
        m.folder = "robots/robot_1";
        m.fbx = "source/Textured Bot final.fbx";
        m.parts = {"TorsoMat", "LegsMat", "Arms_Mat", "Head_Mat"};
        m.greenDown = true;
        m.triangles = 60000;
        m.mechanical = true;
        m.apose = APose{1, 0.205, 0.21, 1.468, 50.0};
        M.push_back(m);
    }
    {
        // The second robot (robots\robot_2, "Strut"): one mesh of 108 rigid parts on its own rig, with one texture set
        // (T2 colour, N normal, R roughness, M metallic, AO occlusion; 4096 px). Its rest shape holds the forearms
        // straight out in front; the pose stored in the FBX hangs the arms straight down, so that is baked in (posed)
        // and the arms then swing 40 degrees out about the shoulder balls (0.463 m out, 1.761 m up) into the A-pose.
        Model m;
        m.key = "robot2";
        m.folder = "robots/robot_2";
        m.fbx = "source/Bot.fbx";
        m.parts = {"Bot"};
        m.tex = {{"base", "T2.png"}, {"normal", "N.png"}, {"rough", "R.png"}, {"metal", "M.png"}, {"ao", "AO.png"}};
        m.posed = true;
        m.mechanical = true;
        m.apose = APose{0, 0.40, 0.463, 1.761, -40.0};
        M.push_back(m);
    }
    {
        // The third robot (robots\g1_robot, "Chrome"): a GLB of 50 rigid links on a 43-joint rig, plain material
        // colours, posed in a dance. The links are taken at the rig's rest, stood up, the maker's chest lettering
        // (logo_link) and a stray sphere dropped, the arms hung 40 degrees out from the sides and each material's
        // colour, roughness and metal turned into vertex colours for the bake; 629k triangles thinned to about 60k.
        Model m;
        m.key = "robot3";
        m.folder = "robots/g1_robot";
        m.glb = "source/Unitree_G1_Brooklyn_Uprock.glb";
        m.vcol = true;
        m.mechanical = true;
        m.triangles = 60000;
        m.drop = {"logo_link", "Icosphere"};
        m.armsOut = 40.0;
        m.tone = 0.5;
        M.push_back(m);
    }
    {
        // The fourth robot (robots\humanoid_robot, the Patrol Bot; the Humanoids' default frame): an ASCII FBX of 673
        // rigid parts, ten Arnold materials - two with colour / roughness / metal textures, the rest plain - baked down
        // to one texture set, the head on its own. Its label decals (whose texture is missing) are left out; its arms
        // hang at its sides, so they swing 40 degrees out about the shoulder joints (source units: 68.5 out, 397 up);
        // 438k triangles thinned to about 30k. All white with a few small labels: the source's dark core texture
        // becomes white panels keeping their label marks (whiten), and its dark metal, plastic and rubber parts turn
        // white or a pale grey; on the head the eyes stay a deep black.
        Model m;
        m.key = "robot4";
        m.folder = "robots/humanoid_robot";
        m.convert = "simple_robot.fbx";
        m.mechanical = true;
        m.bakeMats = true;
        m.triangles = 30000;
        m.thinMin = 24;
        m.dropMats = {"aiS_lables"};
        m.tone = 0.62;
        m.weld = false;
        m.whole = true;
        m.faceTex = 2048;
        Recolor r;
        r.whiten = {"aiSt_base_2"};
        r.declutter = {"aiS_mat_plastic_base"};
        r.colors = {{"aiS_black_plast", {0.80, 0.80, 0.80}}, {"aiSt_rubber", {0.70, 0.70, 0.70}}, {"aiS_metall_1", {0.85, 0.85, 0.86}},
                    {"lable1_lable1_aiS_METALL_3", {0.75, 0.75, 0.76}}};
        r.metal = 0.15;
        r.faceColors = {{"aiS_black_plast", {0.008, 0.008, 0.009}}, {"aiSt_glass", {0.004, 0.004, 0.005}}, {"aiSt_rubber", {0.01, 0.01, 0.011}},
                        {"lambert1", {0.01, 0.01, 0.011}}};
        m.recolor = r;
        m.apose = APose{0, 58.0, 68.5, 397.0, -40.0};
        M.push_back(m);
    }
    return M;
}

// (name, parent) in parent-first order.
std::vector<std::pair<std::string, std::string>> boneList() {
    std::vector<std::pair<std::string, std::string>> b = {{"root_motion", ""}, {"pelvis", "root_motion"}, {"spine_0", "pelvis"}, {"spine_1", "spine_0"},
                                                          {"spine_2", "spine_1"}, {"spine_3", "spine_2"}, {"neck_0", "spine_3"}, {"head_0", "neck_0"},
                                                          {"eyeball_l", "head_0"}, {"eyeball_r", "head_0"}};
    for (const char* S : {"L", "R"}) {
        const std::string s = S;
        b.push_back({"clavicle_" + s, "spine_3"});
        b.push_back({"arm_upper_" + s, "clavicle_" + s});
        b.push_back({"arm_lower_" + s, "arm_upper_" + s});
        b.push_back({"hand_" + s, "arm_lower_" + s});
        for (const char* f : FINGERS) {
            const std::string F = f;
            b.push_back({"finger_" + F + "_0_" + s, "hand_" + s});
            b.push_back({"finger_" + F + "_1_" + s, "finger_" + F + "_0_" + s});
            b.push_back({"finger_" + F + "_2_" + s, "finger_" + F + "_1_" + s});
        }
        b.push_back({"leg_upper_" + s, "pelvis"});
        b.push_back({"leg_lower_" + s, "leg_upper_" + s});
        b.push_back({"ankle_" + s, "leg_lower_" + s});
        b.push_back({"ball_" + s, "ankle_" + s});
    }
    return b;
}
bool nonDeform(const std::string& n) { return n == "root_motion" || n == "eyeball_l" || n == "eyeball_r"; }

std::vector<std::string> LOG;
std::string KEY;
void log(const std::string& s) {
    std::printf("[charbuild] %s %s\n", KEY.c_str(), s.c_str());
    std::fflush(stdout);
}

// ---------------------------------------------------------------- sources
// Files matching a glob pattern (one '*' wildcard per path part allowed), sorted.
bool wildMatch(const std::string& pat, const std::string& s) {
    size_t p = 0, i = 0, star = std::string::npos, mark = 0;
    while (i < s.size()) {
        if (p < pat.size() && (pat[p] == s[i] || pat[p] == '?')) ++p, ++i;
        else if (p < pat.size() && pat[p] == '*') star = p++, mark = i;
        else if (star != std::string::npos) p = star + 1, i = ++mark;
        else return false;
    }
    while (p < pat.size() && pat[p] == '*') ++p;
    return p == pat.size();
}
std::string findOne(const fs::path& folder, const std::string& pattern) {
    fs::path pat = u8path(pattern);
    fs::path dir = folder / pat.parent_path();
    std::vector<std::string> hits;
    for (const std::string& f : listDir(dir))
        if (wildMatch(pathStr(pat.filename()), f)) hits.push_back(pathStr(dir / u8path(f)));
    std::sort(hits.begin(), hits.end());
    return hits.empty() ? "" : hits[0];
}
std::string findTex(const fs::path& folder, const std::string& word) {
    for (const char* sub : {"Textures", "Preview", "Model"})
        for (const std::string& f : listDir(folder / sub)) {
            const std::string n = lower(f);
            if (n.find(word) != std::string::npos && (endsWith(n, ".jpg") || endsWith(n, ".jpeg") || endsWith(n, ".png")))
                return pathStr(folder / sub / u8path(f));
        }
    return "";
}

struct TexSet { std::string base, normal, rough, metal, ao; };
struct Sources {
    fs::path folder;
    std::string obj;
    std::string base, normal, rough, metal;
    std::vector<std::pair<std::string, TexSet>> parts;  // FBX: material -> its texture set
};

Sources sources(const Model& m, const fs::path& root) {
    Sources s;
    s.folder = root / u8path(m.folder);
    if (!m.fbx.empty()) {
        const fs::path p = s.folder / u8path(m.fbx);
        s.obj = fs::exists(p) ? pathStr(p) : "";
        const fs::path td = s.folder / "textures";
        for (auto& mat : m.parts) {
            TexSet t;
            if (!m.tex.empty()) {
                auto get = [&](const char* k) { return m.tex.count(k) ? findOne(td, m.tex.at(k)) : std::string(); };
                t = {get("base"), get("normal"), get("rough"), get("metal"), get("ao")};
            } else {
                t = {findOne(td, mat + "_Base_color.png"), findOne(td, mat + "_Normal.png"), findOne(td, mat + "_Roughness.png"),
                     findOne(td, mat + "_Metallic.png"), findOne(td, mat + "_Mixed_AO.png")};
            }
            s.parts.push_back({mat, t});
        }
        s.base = s.parts.empty() ? "" : s.parts[0].second.base;
        return s;
    }
    if (!m.convert.empty()) {  // an ASCII FBX (kept gzipped in the repository: the raw file is over GitHub's limit)
        fs::path p = s.folder / u8path(m.convert);
        if (!fs::exists(p)) p += ".gz";
        s.obj = fs::exists(p) ? pathStr(p) : "";
        return s;
    }
    if (!m.glb.empty()) {
        const fs::path p = s.folder / u8path(m.glb);
        s.obj = fs::exists(p) ? pathStr(p) : "";
        return s;
    }
    s.obj = findOne(s.folder, "Model/" + m.obj);
    if (!m.vcol) {
        s.base = !m.base.empty() ? findOne(s.folder, m.base) : findTex(s.folder, "basecolor");
        s.normal = !m.normal.empty() ? findOne(s.folder, m.normal) : findTex(s.folder, "normal");
        s.rough = findTex(s.folder, "roughness");
        s.metal = findTex(s.folder, "metallic");
    }
    return s;
}

// ---------------------------------------------------------------- loading
size_t triCount(const PolyMesh& m, int obj = -1) {
    size_t n = 0;
    for (int f = 0; f < m.nf(); ++f)
        if (obj < 0 || m.fobj[f] == obj) n += m.fsize(f) - 2;
    return n;
}

// Decimates each part toward m.triangles in all, small parts keeping at least m.thinMin triangles.
void thin(const Model& m, PolyMesh& pm) {
    const size_t total = triCount(pm);
    if (!m.triangles || total <= (size_t)m.triangles) return;
    const double r = (double)m.triangles / total;
    std::vector<size_t> tris(pm.objNames.size(), 0);
    for (int f = 0; f < pm.nf(); ++f) tris[pm.fobj[f]] += pm.fsize(f) - 2;
    std::vector<double> want(pm.objNames.size(), 0.0);
    for (size_t o = 0; o < tris.size(); ++o) {
        const double n = (double)tris[o];
        if (n <= 0) continue;
        const double w = std::max(r * n, std::min(n, (double)m.thinMin));
        if (w / n > 0.98) continue;
        want[o] = w;
    }
    decimateParts(pm, want);
    log(format("thinned %zu -> %zu triangles over %zu parts", total, triCount(pm), pm.objNames.size()));
}

std::string ustr(ufbx_string s) { return std::string(s.data, s.length); }

// An FBX through ufbx, every mesh in world space. Blender's frame (z up, -y forward, metres) or the file's own
// (units and axes as stored: what the ASCII converter wrote for the Patrol Bot, read as an OBJ - y up -> z up).
PolyMesh loadFbx(const std::string& path, bool fileFrame, bool posed, const fs::path& texRoot) {
    std::vector<uint8_t> bytes = readMaybeGz(u8path(path));
    ufbx_load_opts o = {};
    if (!fileFrame) {
        o.target_axes = ufbx_axes_right_handed_z_up;
        o.target_unit_meters = 1.0f;
    }
    ufbx_error err;
    ufbx_scene* sc = ufbx_load_memory(bytes.data(), bytes.size(), &o, &err);
    if (!sc) fail("%s: %s", path.c_str(), err.description.data);
    PolyMesh pm;
    std::map<const ufbx_material*, int> matIndex;
    auto matOf = [&](const ufbx_material* mt) {
        auto it = matIndex.find(mt);
        if (it != matIndex.end()) return it->second;
        Material m;
        m.name = mt ? ustr(mt->name) : "none";
        for (char& ch : m.name)  // (as the OBJ conversion named them: namespaces and spaces with underscores)
            if (ch == ':' || ch == ' ') ch = '_';
        if (mt) {
            // Arnold (aiStandardSurface) keeps its look in Maya|* properties; plain FBX materials in Diffuse*.
            auto prop = [&](const char* name) { return ufbx_find_prop(&mt->props, name); };
            const ufbx_prop* c = prop("Maya|baseColor");
            if (!c) c = prop("DiffuseColor");
            if (!c) c = prop("Diffuse");
            if (c) m.color[0] = c->value_vec3.x, m.color[1] = c->value_vec3.y, m.color[2] = c->value_vec3.z;
            else m.color[0] = m.color[1] = m.color[2] = 1.0;
            if (const ufbx_prop* r = prop("Maya|specularRoughness")) m.rough = r->value_real;
            if (const ufbx_prop* r = prop("Maya|metalness")) m.metal = r->value_real;
            for (size_t i = 0; i < mt->textures.count; ++i) {
                const ufbx_material_texture& t = mt->textures.data[i];
                const std::string pn = ustr(t.material_prop);
                std::string file = t.texture ? ustr(t.texture->relative_filename) : "";
                if (file.empty() && t.texture) file = ustr(t.texture->filename);
                if (file.empty()) continue;
                fs::path fp = texRoot / u8path(file);
                if (!fs::exists(fp) && t.texture) fp = u8path(ustr(t.texture->filename));
                if (!fs::exists(fp)) continue;  // (a texture the source no longer has is left out)
                const std::string full = pathStr(fp.lexically_normal());
                if (pn == "Maya|baseColor" || pn == "DiffuseColor" || pn == "base_color" || pn == "baseColor") m.colorTex = full;
                else if (pn == "Maya|normalCamera" || pn == "NormalMap" || pn == "Bump") m.normalTex = full;
                else if (pn == "Maya|specularRoughness" || pn == "specular_roughness") m.roughTex = full;
                else if (pn == "Maya|metalness" || pn == "metalness") m.metalTex = full;
            }
        }
        pm.mats.push_back(m);
        return matIndex[mt] = (int)pm.mats.size() - 1;
    };
    std::vector<uint32_t> tri;
    for (size_t ni = 0; ni < sc->nodes.count; ++ni) {
        const ufbx_node* node = sc->nodes.data[ni];
        const ufbx_mesh* me = node->mesh;
        if (!me) continue;
        pm.objNames.push_back(ustr(node->name));
        const int obj = (int)pm.objNames.size() - 1;
        const int vb = (int)pm.v.size();
        const ufbx_skin_deformer* skin = posed && me->skin_deformers.count ? me->skin_deformers.data[0] : nullptr;
        std::vector<ufbx_matrix> vm(me->vertices.count);
        for (size_t v = 0; v < me->vertices.count; ++v) {
            vm[v] = skin ? ufbx_get_skin_vertex_matrix(skin, v, &node->geometry_to_world) : node->geometry_to_world;
            ufbx_vec3 p = ufbx_transform_position(&vm[v], me->vertices.data[v]);
            V3 q{p.x, p.y, p.z};
            pm.v.push_back(fileFrame ? V3{q.x, -q.z, q.y} : q);
        }
        for (size_t f = 0; f < me->faces.count; ++f) {
            const ufbx_face face = me->faces.data[f];
            if (face.num_indices < 3) continue;
            const ufbx_material* mt = nullptr;
            if (me->face_material.count) {
                const uint32_t mi = me->face_material.data[f];
                if (mi < node->materials.count) mt = node->materials.data[mi];
                else if (mi < me->materials.count) mt = me->materials.data[mi];
            }
            std::vector<int> vs;
            std::vector<std::array<double, 2>> uv;
            std::vector<V3> nn;
            for (uint32_t k = 0; k < face.num_indices; ++k) {
                const uint32_t ix = face.index_begin + k;
                const uint32_t v = me->vertex_indices.data[ix];
                vs.push_back(vb + (int)v);
                if (me->vertex_uv.exists) {
                    const ufbx_vec2 t = ufbx_get_vertex_vec2(&me->vertex_uv, ix);
                    uv.push_back({t.x, t.y});
                } else {
                    uv.push_back({0, 0});
                }
                V3 n{0, 0, 1};
                if (me->vertex_normal.exists) {
                    const ufbx_matrix nmx = ufbx_matrix_for_normals(&vm[v]);
                    const ufbx_vec3 q = ufbx_transform_direction(&nmx, ufbx_get_vertex_vec3(&me->vertex_normal, ix));
                    n = normalized(V3{q.x, q.y, q.z});
                    if (fileFrame) n = {n.x, -n.z, n.y};
                }
                nn.push_back(n);
            }
            pm.addFace(vs, matOf(mt), obj, &uv, &nn);
        }
    }
    ufbx_free_scene(sc);
    std::vector<char> keep(pm.nf(), 1);
    pm.keepFaces(keep);
    return pm;
}

// A robot made of rigid links on its own rig (GLB): the links at the rig's rest in the rig's space (Blender's axes),
// arms hanging m.armsOut degrees out from the sides, each material's colour, roughness and metal as vertex colours.
PolyMesh prepLinks(const Model& m, const std::string& path) {
    const GltfFile f = GltfFile::load(path);
    const Json& J = f.j;
    const auto world = f.worldMatrices();
    // The links are stored where they stood when bound; the rig's root node leans the robot. Stood up: the root's
    // rotation undone (its translation only shifts everything, which the framing removes).
    M3 upright;
    for (size_t ni = 0; ni < J["nodes"].size(); ++ni)
        if (J["nodes"][ni].has("mesh")) {
            M3 r;
            for (int i = 0; i < 3; ++i)
                for (int k = 0; k < 3; ++k) r[i][k] = world[ni].at(i, k);
            for (int k = 0; k < 3; ++k) {  // normalise the columns (drop scale)
                const double l = std::sqrt(r[0][k] * r[0][k] + r[1][k] * r[1][k] + r[2][k] * r[2][k]);
                for (int i = 0; i < 3; ++i) r[i][k] /= l;
            }
            upright = transpose(r);
            break;
        }
    auto toB = [&](V3 p) {
        p = upright * p;
        return V3{p.x, -p.z, p.y};
    };
    // Joint rest positions: the inverse bind matrices' translations.
    std::map<std::string, V3> joint;
    for (auto& sk : J["skins"].a) {
        const auto ibm = f.read((int)sk["inverseBindMatrices"].integer());
        for (size_t k = 0; k < sk["joints"].size(); ++k) {
            M4 b;
            for (int i = 0; i < 16; ++i) b.m[i] = ibm[k * 16 + i];
            const M4 rest = inverse(b);
            joint[J["nodes"][sk["joints"][k].integer()]["name"].str()] = toB({rest.at(0, 3), rest.at(1, 3), rest.at(2, 3)});
        }
    }
    PolyMesh pm;
    for (size_t ni = 0; ni < J["nodes"].size(); ++ni) {
        const Json& node = J["nodes"][ni];
        if (!node.has("mesh")) continue;
        const std::string name = node["name"].str();
        bool dropIt = false;
        for (auto& d : m.drop) dropIt |= name.find(d) != std::string::npos;
        if (dropIt) continue;
        // Skinned links are stored in the rig's space; unskinned ones by their node.
        const M4 mw = node.has("skin") ? M4{} : world[ni];
        const Json& mesh = J["meshes"][node["mesh"].integer()];
        for (auto& prim : mesh["primitives"].a) {
            PolyMesh part;
            part.objNames.push_back(name);
            const auto p = f.read((int)prim["attributes"]["POSITION"].integer());
            std::vector<double> n;
            if (prim["attributes"].has("NORMAL")) n = f.read((int)prim["attributes"]["NORMAL"].integer());
            for (size_t i = 0; i < p.size(); i += 3) part.v.push_back(toB(transformPoint(mw, {p[i], p[i + 1], p[i + 2]})));
            auto idx = prim.has("indices") ? f.readIndices((int)prim["indices"].integer()) : std::vector<uint32_t>();
            if (idx.empty())
                for (uint32_t k = 0; k < part.v.size(); ++k) idx.push_back(k);
            // Material colour, roughness and metal as vertex colours (the material itself goes).
            // (the link's first material colours all of it, as Blender's active material did)
            const Json& first = mesh["primitives"][0];
            double col[3] = {0.5, 0.5, 0.5}, rough = 0.6, metal = 0.0;
            if (first.has("material")) {
                const Json& pbr = J["materials"][first["material"].integer()]["pbrMetallicRoughness"];
                if (pbr.has("baseColorFactor")) for (int k = 0; k < 3; ++k) col[k] = pbr["baseColorFactor"][k].num();
                else col[0] = col[1] = col[2] = 1.0;
                rough = pbr["roughnessFactor"].num(1.0);
                metal = pbr["metallicFactor"].num(1.0);
            }
            for (double& c : col) c *= m.tone;  // (presentation colours read too bright in the game)
            part.vcol.assign(part.v.size(), {(float)col[0], (float)col[1], (float)col[2], 1.0f});
            part.vrm.assign(part.v.size(), {(float)rough, (float)metal, 0.0f, 1.0f});
            Material mt;
            mt.name = "none";
            part.mats.push_back(mt);
            for (size_t k = 0; k + 2 < idx.size(); k += 3) {
                std::vector<V3> nn;
                for (int j = 0; j < 3; ++j)
                    nn.push_back(n.empty() ? V3{0, 0, 1} : normalized(toB(transformDir(mw, {n[idx[k + j] * 3], n[idx[k + j] * 3 + 1], n[idx[k + j] * 3 + 2]}))));
                part.addFace({(int)idx[k], (int)idx[k + 1], (int)idx[k + 2]}, 0, 0, nullptr, n.empty() ? nullptr : &nn);
            }
            std::vector<char> keep(part.nf(), 1);
            part.keepFaces(keep);
            pm.append(part);
        }
    }
    // Arms: everything past each shoulder's pitch motor turns about the shoulder until the arm (shoulder to palm)
    // hangs down and out.
    for (auto [side, out] : {std::pair{"left", 1.0}, std::pair{"right", -1.0}}) {
        const V3 sh = joint.at(std::string(side) + "_shoulder_pitch_link");
        const V3 arm = joint.at(std::string(side) + "_hand_palm_link") - sh;
        const double a = m.armsOut * kPi / 180;
        const V3 want = normalized(V3{0.0, out * std::sin(a), -std::cos(a)});
        // Rotation taking arm onto want (shortest arc).
        const V3 u = normalized(arm), axis = cross(u, want);
        const double s = norm(axis), c = dot(u, want);
        M3 R;
        if (s > 1e-12) {
            const V3 k = axis / s;
            const double ang = std::atan2(s, c), cs = std::cos(ang), sn = std::sin(ang), t = 1 - cs;
            R[0][0] = t * k.x * k.x + cs, R[0][1] = t * k.x * k.y - sn * k.z, R[0][2] = t * k.x * k.z + sn * k.y;
            R[1][0] = t * k.x * k.y + sn * k.z, R[1][1] = t * k.y * k.y + cs, R[1][2] = t * k.y * k.z - sn * k.x;
            R[2][0] = t * k.x * k.z - sn * k.y, R[2][1] = t * k.y * k.z + sn * k.x, R[2][2] = t * k.z * k.z + cs;
        }
        std::vector<char> move(pm.v.size(), 0);
        for (int fc = 0; fc < pm.nf(); ++fc) {
            std::string n = pm.objNames[pm.fobj[fc]];
            if (n.find('|') != std::string::npos) n = strip(n.substr(n.rfind('|') + 1));
            bool hit = startsWith(n, side);
            bool part = false;
            for (const char* k : {"shoulder_roll", "shoulder_yaw", "elbow", "wrist", "hand"}) part |= n.find(k) != std::string::npos;
            if (!(hit && part)) continue;
            for (int c = pm.fstart[fc]; c < pm.fstart[fc + 1]; ++c) {
                move[pm.cv[c]] = 1;
                if (!pm.cn.empty()) pm.cn[c] = R * pm.cn[c];
            }
        }
        for (size_t i = 0; i < pm.v.size(); ++i)
            if (move[i]) pm.v[i] = R * (pm.v[i] - sh) + sh;
    }
    thin(m, pm);
    return pm;
}

// ---------------------------------------------------------------- recolouring (the Patrol Bot)
// The textures the bake reads, by file; a recolour replaces one with its edited copy (values as stored, sRGB for
// colour maps).
struct Tex { Image img; };
std::map<std::string, Image> TEX;  // path (or "path#tag") -> pixels
const Image& texture(const std::string& key) {
    auto it = TEX.find(key);
    if (it != TEX.end()) return it->second;
    return TEX[key] = loadImage(key);
}

std::vector<float> boxMean(const std::vector<uint8_t>& mask, int w, int h, int r) {
    // Mean over a (2r+1)^2 window, edges extended (an integral image).
    const int n = 2 * r + 1, W = w + 2 * (r + 1), H = h + 2 * (r + 1);
    std::vector<double> c((size_t)(W + 1) * (H + 1), 0.0);
    auto at = [&](int x, int y) { return (double)mask[(size_t)std::clamp(y - (r + 1), 0, h - 1) * w + std::clamp(x - (r + 1), 0, w - 1)]; };
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) c[(size_t)(y + 1) * (W + 1) + x + 1] = at(x, y) + c[(size_t)y * (W + 1) + x + 1] + c[(size_t)(y + 1) * (W + 1) + x] - c[(size_t)y * (W + 1) + x];
    std::vector<float> out((size_t)w * h);
    auto C = [&](int x, int y) { return c[(size_t)y * (W + 1) + x]; };
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) out[(size_t)y * w + x] = (float)((C(x + n, y + n) - C(x, y + n) - C(x + n, y) + C(x, y)) / (n * n));
    return out;
}

void recolor(const Model& m, PolyMesh& pm) {
    const Recolor& rc = *m.recolor;
    auto has = [](const std::vector<std::string>& v, const std::string& s) { return std::find(v.begin(), v.end(), s) != v.end(); };
    std::string done;
    for (Material& mt : pm.mats) {
        const std::string base = mt.name.substr(0, mt.name.find('.'));
        bool hit = false;
        if (has(rc.whiten, base)) {
            if (!mt.colorTex.empty()) {
                // Only the coloured labels (yellow chevrons, red marks) stay; pale print and the panel's grain go.
                Image img = texture(mt.colorTex);
                if (img.w > 2048) img = resizeBox(img, 2048, 2048);
                for (size_t i = 0; i < img.px.size(); i += 4) {
                    float c[3];
                    for (int k = 0; k < 3; ++k) c[k] = img.px[i + k] / 255.0f;
                    const float sat = std::max({c[0], c[1], c[2]}) - std::min({c[0], c[1], c[2]});
                    const float mark = std::clamp((sat - 0.12f) / 0.15f, 0.0f, 1.0f);
                    for (int k = 0; k < 3; ++k) img.px[i + k] = (uint8_t)std::clamp((int)std::lround((0.9f * (1 - mark) + c[k] * mark) * 255.0f), 0, 255);
                }
                mt.colorTex += "#white";
                TEX[mt.colorTex] = img;
            } else {
                mt.color[0] = mt.color[1] = mt.color[2] = 0.9;
            }
            hit = true;
        }
        if (has(rc.declutter, base) && !mt.colorTex.empty()) {
            const Image& orig = texture(mt.colorTex);
            Image work = orig.w > 2048 ? resizeBox(orig, 2048, 2048) : orig;
            const int w = work.w, h = work.h;
            std::vector<float> lum((size_t)w * h), sat((size_t)w * h);
            std::vector<double> rs, gs, bs;
            for (int i = 0; i < w * h; ++i) {
                const float r = work.px[i * 4] / 255.0f, g = work.px[i * 4 + 1] / 255.0f, b = work.px[i * 4 + 2] / 255.0f;
                lum[i] = r * 0.2126f + g * 0.7152f + b * 0.0722f;
                sat[i] = std::max({r, g, b}) - std::min({r, g, b});
                rs.push_back(r), gs.push_back(g), bs.push_back(b);
            }
            const float baseCol[3] = {(float)median(rs), (float)median(gs), (float)median(bs)};
            const float blum = baseCol[0] * 0.2126f + baseCol[1] * 0.7152f + baseCol[2] * 0.0722f;
            // Thin printed text (fine dark strokes that blur into smudges once baked down) goes; bold marks stay.
            std::vector<uint8_t> ink((size_t)w * h), bold((size_t)w * h);
            for (int i = 0; i < w * h; ++i) ink[i] = std::fabs(lum[i] - blum) > 0.18f && sat[i] < 0.15f;
            auto b1 = boxMean(ink, w, h, 3);
            for (int i = 0; i < w * h; ++i) bold[i] = b1[i] > 0.6f;  // wide strokes survive a 7 px window
            auto keep = boxMean(bold, w, h, 4);                      // (and the edges round them)
            size_t gone = 0;
            for (int i = 0; i < w * h; ++i)
                if (ink[i] && !(keep[i] > 0.0f)) {
                    for (int k = 0; k < 3; ++k) work.px[i * 4 + k] = (uint8_t)std::lround(baseCol[k] * 255.0f);
                    ++gone;
                }
            // The face's version: the original at full size with its soft grey weathering evened out to the panel
            // colour; strong ink (barcode, triangles, rings) and coloured labels stay.
            Image face = orig;
            for (size_t i = 0; i < face.px.size(); i += 4) {
                const float r = face.px[i] / 255.0f, g = face.px[i + 1] / 255.0f, b = face.px[i + 2] / 255.0f;
                const float fl = r * 0.2126f + g * 0.7152f + b * 0.0722f, fs = std::max({r, g, b}) - std::min({r, g, b});
                const float k = std::max(std::clamp((std::fabs(fl - blum) - 0.22f) / 0.1f, 0.0f, 1.0f), std::clamp((fs - 0.15f) / 0.1f, 0.0f, 1.0f));
                const float c[3] = {r, g, b};
                for (int j = 0; j < 3; ++j) face.px[i + j] = (uint8_t)std::clamp((int)std::lround((c[j] * k + baseCol[j] * (1 - k)) * 255.0f), 0, 255);
            }
            TEX[mt.colorTex + "#face"] = face;
            TEX[mt.colorTex + "#clean"] = work;
            mt.colorTex += "#clean";
            log(format("%s: %.2f %% of the texture was fine print, cleared", base.c_str(), 100.0 * gone / (w * h)));
        }
        if (rc.colors.count(base)) {
            const auto c = rc.colors.at(base);
            for (int k = 0; k < 3; ++k) mt.color[k] = c[k];
            mt.colorTex.clear();
            hit = true;
        }
        if (hit && rc.metal) {
            mt.metalTex.clear();
            mt.metal = std::min(mt.metal, *rc.metal);
        }
    }
    for (auto& w : rc.whiten) done += (done.empty() ? "" : ", ") + w;
    for (auto& [k, v] : rc.colors) done += (done.empty() ? "" : ", ") + k;
    log("recoloured materials: " + done);
}

PolyMesh loadBody(const Model& m, const Sources& src) {
    PolyMesh pm;
    const std::string lo = lower(src.obj);
    if (!m.fbx.empty()) {
        pm = loadFbx(src.obj, false, m.posed, src.folder);
        thin(m, pm);
    } else if (!m.glb.empty()) {
        pm = prepLinks(m, src.obj);
    } else {
        if (!m.convert.empty()) pm = loadFbx(src.obj, true, false, src.folder);
        else pm = loadObj(src.obj);
        if (!m.dropMats.empty() || m.triangles) {
            std::vector<char> keep(pm.nf(), 1);
            for (int f = 0; f < pm.nf(); ++f) {
                const std::string base = pm.mats[pm.fmat[f]].name.substr(0, pm.mats[pm.fmat[f]].name.find('.'));
                if (std::find(m.dropMats.begin(), m.dropMats.end(), base) != m.dropMats.end()) keep[f] = 0;
            }
            pm.keepFaces(keep);
            thin(m, pm);
        }
        if (std::getenv("CHARBUILD_DEBUG"))
            for (auto& mt : pm.mats)
                log(format("material %s colour (%.3f %.3f %.3f) rough %.3f metal %.3f tex [%s] [%s] [%s] [%s]", mt.name.c_str(), mt.color[0], mt.color[1],
                           mt.color[2], mt.rough, mt.metal, mt.colorTex.c_str(), mt.roughTex.c_str(), mt.metalTex.c_str(), mt.normalTex.c_str()));
        if (m.recolor) recolor(m, pm);
    }
    // Some exports split every vertex along its UV seams: weld them so the skin cannot crack open there (UVs and
    // normals are kept per face corner). (weld false: parts that only touch stay apart, so a machine's separate parts
    // stay separately rigid.)
    const size_t n0 = pm.v.size();
    if (m.weld) {
        weld(pm, 2e-5);
        smoothFans(pm);
    }
    log(format("welded %zu -> %zu vertices", n0, pm.v.size()));
    return pm;
}

// ---------------------------------------------------------------- pose and frame
// Lowers T-pose arms: each loose part whose centre lies out past apose.out along the arm axis turns `angle` degrees
// down about the shoulder ball on its side (rigidly, so the parts stay whole). Tags each vertex: 0 left alone, 2 swung.
void toAPose(const Model& m, PolyMesh& pm) {
    const APose a = *m.apose;
    const auto lab = islands(pm);
    std::map<int, std::vector<int>> parts;
    for (size_t i = 0; i < lab.size(); ++i) parts[lab[i]].push_back((int)i);
    pm.vtag.assign(pm.v.size(), 0);
    std::vector<char> movedV(pm.v.size(), 0);
    std::vector<M3> rot(pm.v.size());
    int moved = 0;
    const int ax = a.axis;
    for (auto& [r, idx] : parts) {
        V3 c{0, 0, 0};
        for (int i : idx) c += pm.v[i];
        c = c / (double)idx.size();
        if (std::fabs(c[ax]) < a.out) continue;
        const double sgn = c[ax] > 0 ? 1.0 : -1.0, th = a.angle * kPi / 180;
        // down and out: the arm's far end drops toward the hip
        M3 R;  // in the (axis, z) plane
        R[ax][ax] = std::cos(th), R[ax][2] = sgn * std::sin(th), R[2][ax] = -sgn * std::sin(th), R[2][2] = std::cos(th);
        for (int i : idx) {
            const double y = pm.v[i][ax] - sgn * a.pivotY, z = pm.v[i].z - a.pivotZ;
            pm.v[i][ax] = sgn * a.pivotY + y * std::cos(th) + sgn * z * std::sin(th);
            pm.v[i].z = a.pivotZ - sgn * y * std::sin(th) + z * std::cos(th);
            pm.vtag[i] = 2;
            movedV[i] = 1;
            rot[i] = R;
        }
        ++moved;
    }
    // The corner normals turn with their part.
    if (!pm.cn.empty())
        for (size_t c = 0; c < pm.cv.size(); ++c)
            if (movedV[pm.cv[c]]) pm.cn[c] = normalized(rot[pm.cv[c]] * pm.cn[c]);
    log(format("A-pose: %d arm parts lowered %.0f degrees, 0 vertices kept over the shoulders", moved, a.angle));
}

M3 rotZ(double a) {
    M3 m;
    m[0][0] = std::cos(a), m[0][1] = -std::sin(a), m[1][0] = std::sin(a), m[1][1] = std::cos(a);
    return m;
}

// Arms along X, facing -Y (glTF +Z), feet on z = 0, HEIGHT tall, centred.
void normalizeBody(PolyMesh& pm) {
    auto zr = [&](double& z0, double& z1) {
        z0 = 1e30, z1 = -1e30;
        for (auto& p : pm.v) z0 = std::min(z0, p.z), z1 = std::max(z1, p.z);
    };
    double z0, z1;
    zr(z0, z1);
    const double H0 = z1 - z0;
    {
        double xl = 1e30, xh = -1e30, yl = 1e30, yh = -1e30;
        for (auto& p : pm.v)
            if (p.z > z0 + 0.55 * H0 && p.z < z0 + 0.75 * H0) xl = std::min(xl, p.x), xh = std::max(xh, p.x), yl = std::min(yl, p.y), yh = std::max(yh, p.y);
        if (yh - yl > xh - xl) pm.transform(rotZ(kPi / 2));
    }
    auto meanY = [&](double a, double b) {
        double s = 0;
        size_t n = 0;
        for (auto& p : pm.v)
            if (p.z > a && p.z < b) s += p.y, ++n;
        return n ? s / n : 0.0;
    };
    {
        double s = 0;
        size_t n = 0;
        for (auto& p : pm.v)
            if (p.z < z0 + 0.03 * H0) s += p.y, ++n;
        if ((n ? s / n : 0.0) > meanY(z0 + 0.07 * H0, z0 + 0.12 * H0)) pm.transform(rotZ(kPi));  // toes point +Y: facing away
    }
    const double s = HEIGHT / H0;
    double xl = 1e30, xh = -1e30;
    for (auto& p : pm.v) xl = std::min(xl, p.x), xh = std::max(xh, p.x);
    const double cx = 0.5 * (xl + xh), cy = meanY(z0 + 0.07 * H0, z0 + 0.12 * H0);
    for (auto& p : pm.v) p = V3{p.x - cx, p.y - cy, p.z - z0} * s;
}

// ---------------------------------------------------------------- joints from the mesh
using Joints = std::map<std::string, V3>;
struct Info { double crotch, hipZ, shZ, top; };

std::vector<double> arangeNp(double a, double b, double s) {
    std::vector<double> v;
    const long long n = (long long)std::ceil((b - a) / s);
    const double d = (a + s) - a;
    for (long long i = 0; i < n; ++i) v.push_back(i == 0 ? a : i == 1 ? a + s : a + i * d);
    return v;
}

// The principal direction of points (the first right singular vector of the centred points).
V3 principal(const std::vector<V3>& P, V3 c0) {
    double C[3][3] = {};
    for (auto& p : P) {
        const V3 d = p - c0;
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) C[i][j] += d[i] * d[j];
    }
    V3 v{0.3, 0.5, 0.8};  // power iteration (the top eigenvalue dominates for a limb)
    for (int it = 0; it < 200; ++it) {
        V3 w{C[0][0] * v.x + C[0][1] * v.y + C[0][2] * v.z, C[1][0] * v.x + C[1][1] * v.y + C[1][2] * v.z, C[2][0] * v.x + C[2][1] * v.y + C[2][2] * v.z};
        v = normalized(w);
    }
    return v;
}

Joints landmarks(const std::vector<V3>& V, Info& info) {
    const double H = HEIGHT;
    const size_t n = V.size();
    Joints J;
    auto slab = [&](size_t i, double a, double b) { return V[i].z >= a * H && V[i].z < b * H; };
    // Crotch: scanning up from the knees, the last slice where the legs are still apart (an empty band round x = 0),
    // ignoring short interruptions (straps, pouches hanging between the legs).
    std::optional<double> crotch;
    int miss = 0;
    for (double z : arangeNp(0.30, 0.56, 0.005)) {
        size_t cnt = 0;
        for (size_t i = 0; i < n; ++i) cnt += slab(i, z, z + 0.012) && std::fabs(V[i].x) < 0.008 * H;
        if (cnt == 0) {
            crotch = z;
            miss = 0;
        } else {
            ++miss;
            if (crotch && miss > 6) break;
        }
    }
    const double cr = crotch ? *crotch : 0.465;
    const double hipZ = std::clamp(cr + 0.03, 0.48, 0.52) * H;
    // Legs: slice centroids (medians resist thigh pouches and holsters).
    for (auto [S, s] : {std::pair{"L", 1.0}, std::pair{"R", -1.0}}) {
        auto side = [&](size_t i) { return s * V[i].x > 0.004 * H; };
        auto c = [&](double a, double b) {
            std::vector<double> xs, ys;
            for (size_t i = 0; i < n; ++i)
                if (slab(i, a, b) && side(i)) xs.push_back(V[i].x), ys.push_back(V[i].y);
            return std::pair{median(xs), median(ys)};
        };
        auto [ax_, ay] = c(0.07, 0.10);
        auto [kx, ky] = c(0.25, 0.29);
        auto [tx, ty] = c(hipZ / H - 0.09, hipZ / H - 0.05);
        const double hx = s * std::clamp(s * tx, 0.035 * H, 0.060 * H);
        const std::string ss = S;
        J["ankle_" + ss] = {ax_, ay, 0.055 * H};
        J["leg_lower_" + ss] = {kx, ky, 0.27 * H};
        J["leg_upper_" + ss] = {hx, ty, hipZ};
        double toe = 1e30;
        for (size_t i = 0; i < n; ++i)
            if (slab(i, 0.0, 0.025) && side(i)) toe = std::min(toe, V[i].y);
        std::vector<double> fx;
        for (size_t i = 0; i < n; ++i)
            if (slab(i, 0.0, 0.025) && side(i) && V[i].y < ay - 0.3 * (ay - toe)) fx.push_back(V[i].x);
        J["ball_" + ss] = {fx.empty() ? ax_ : median(fx), ay + 0.68 * (toe - ay), 0.0165 * H};
    }
    // Arms: per slice, the torso edge (first gap outward) and the arm cluster beyond it.
    struct Arm { V3 c, d, tip; double armpit, edge; };
    std::map<std::string, Arm> arm;
    for (auto [S, s] : {std::pair{"L", 1.0}, std::pair{"R", -1.0}}) {
        std::vector<V3> pts;
        std::vector<std::pair<double, double>> edges;
        std::optional<double> armpit;
        for (double z : arangeNp(0.40, 0.86, 0.01)) {
            std::vector<double> xs;
            std::vector<size_t> sel;
            for (size_t i = 0; i < n; ++i)
                if (slab(i, z, z + 0.012) && s * V[i].x > 0) sel.push_back(i), xs.push_back(s * V[i].x);
            // gaps: sorted |x| from 0.03 H outward, the first gap wider than 0.010 H.
            std::vector<double> g;
            for (double x : xs)
                if (x >= 0.03 * H) g.push_back(x);
            std::sort(g.begin(), g.end());
            if (g.size() < 2) continue;
            int k0 = -1;
            for (size_t k = 0; k + 1 < g.size(); ++k)
                if (g[k + 1] - g[k] > 0.010 * H) { k0 = (int)k; break; }
            if (k0 < 0) continue;
            const double edge = g[k0], beyond = g[k0 + 1];
            // In the A-pose the arm is the outermost thing at every height: past the torso there can also be hip
            // pouches or a thigh holster, so take the outermost cluster.
            std::vector<double> all = xs;
            std::sort(all.begin(), all.end());
            int br = -1;
            for (size_t k = 0; k + 1 < all.size(); ++k)
                if (all[k + 1] - all[k] > 0.010 * H) br = (int)k;
            const double outer = br >= 0 ? all[br + 1] : beyond;
            if (outer < 0.10 * H && z < 0.62) continue;  // only hip gear out there at this height
            V3 sum{0, 0, 0};
            int cnt = 0;
            for (size_t i : sel)
                if (s * V[i].x >= outer - 1e-6) sum += V[i], ++cnt;
            if (cnt < 4) continue;
            pts.push_back({sum.x / cnt, sum.y / cnt, z * H + 0.006 * H});
            edges.push_back({z, edge});
            armpit = !armpit || z > *armpit ? z : *armpit;
        }
        if (pts.size() < 6) fail("%s: arm %s not found", KEY.c_str(), S);
        // Keep the arm proper: the run of slices whose centroids continue the trend (drop pouches near the hips).
        auto fit = [&](std::vector<V3>& P, V3& c0, V3& d) {
            c0 = {0, 0, 0};
            for (auto& p : P) c0 += p;
            c0 = c0 / (double)P.size();
            d = principal(P, c0);
            if (d.z > 0) d = -d;  // down the arm
        };
        V3 c0, d;
        fit(pts, c0, d);
        std::vector<double> res;
        for (auto& p : pts) res.push_back(norm((p - c0) - d * dot(p - c0, d)));
        const double lim = std::max(0.03 * H, 2.5 * median(res));
        std::vector<V3> kept;
        for (size_t k = 0; k < pts.size(); ++k)
            if (res[k] < lim) kept.push_back(pts[k]);
        fit(kept, c0, d);
        // Fingertip: the far end of the arm along its line (only points near the line, above the knees).
        double best = -1e30;
        V3 tip;
        int cand = 0;
        for (size_t i = 0; i < n; ++i) {
            const V3 rel = V[i] - c0;
            const double along = dot(rel, d), perp = norm(rel - d * along);
            if (s * V[i].x > 0.10 * H && V[i].z > 0.30 * H && V[i].z < *armpit * H && perp < 0.07 * H) {
                ++cand;
                if (along > best) best = along, tip = V[i];
            }
        }
        if (cand < 10) fail("%s: hand %s not found", KEY.c_str(), S);
        std::vector<double> es;
        for (auto& [z, e] : edges)
            if (z < *armpit - 0.04) es.push_back(e);
        const double torsoEdge = edges.size() > 3 && !es.empty() ? median(es) : 0.12 * H;
        arm[S] = {c0, d, tip, *armpit * H, torsoEdge};
    }
    double shZ = 0.5 * (arm["L"].armpit + arm["R"].armpit) + 0.035 * H;
    shZ = std::clamp(shZ, 0.74 * H, 0.82 * H);
    for (auto [S, s] : {std::pair{"L", 1.0}, std::pair{"R", -1.0}}) {
        const std::string ss = S;
        const Arm& a = arm[S];
        const double t = (shZ - a.c.z) / a.d.z;
        V3 sh = a.c + a.d * t;
        sh.x = s * std::clamp(s * sh.x, 0.075 * H, 0.105 * H);
        const V3 T = a.tip;
        // Along the line shoulder -> fingertip: elbow and wrist at the reference skeleton's proportions.
        V3 E = sh + (T - sh) * 0.385, W = sh + (T - sh) * 0.745;
        const V3 axis = normalized(T - sh);
        auto centre = [&](V3 p, double r, double half) {
            V3 q{0, 0, 0};
            int cnt = 0;
            for (size_t i = 0; i < n; ++i) {
                const V3 rel = V[i] - p;
                const double along = dot(rel, axis);
                if (std::fabs(along) < half && norm(rel - axis * along) < r && s * V[i].x > 0) q += V[i], ++cnt;
            }
            if (cnt < 6) return p;
            q = q / (double)cnt;
            return p + ((q - p) - axis * dot(q - p, axis));
        };
        E = centre(E, 0.06 * H, 0.015 * H);
        W = centre(W, 0.045 * H, 0.015 * H);
        E.y += 0.012 * H;  // a slight bend at the elbow (behind the straight line) so the hinge is defined
        J["arm_upper_" + ss] = sh;
        J["arm_lower_" + ss] = E;
        J["hand_" + ss] = W;
        J["clavicle_" + ss] = {s * 0.016 * H, sh.y - 0.04 * H, shZ + 0.016 * H};
        // Hand: wrist to fingertip, palm toward the body's midline, index finger in front (-Y).
        const double L = norm(T - W);
        const V3 al = (T - W) / L;
        V3 nn{-s, 0.0, 0.0};
        nn = normalized(nn - al * dot(nn, al));
        V3 ac = cross(nn, al);
        if (ac.y > 0) ac = -ac;
        const std::pair<const char*, double> spread[4] = {{"index", 0.21}, {"middle", 0.07}, {"ring", -0.07}, {"pinky", -0.21}};
        // The fingers are modelled relaxed, already curled toward the palm: each finger's joints follow an arc from its
        // knuckle (tangent to the hand) to its fingertip (the finger's farthest point from the knuckle).
        std::vector<double> A(n), N(n), C(n);
        std::vector<char> handV(n);
        for (size_t i = 0; i < n; ++i) {
            const V3 rel = V[i] - W;
            A[i] = dot(rel, al), N[i] = dot(rel, nn), C[i] = dot(rel, ac);
            handV[i] = A[i] > 0.15 * L && A[i] < 1.35 * L && std::fabs(C[i]) < 0.45 * L && N[i] > -0.3 * L && N[i] < 0.7 * L && s * V[i].x > 0.05 * H;
        }
        const double Ak = 0.52 * L;
        for (auto [f, o] : spread) {
            std::vector<double> kn;
            for (size_t i = 0; i < n; ++i)
                if (handV[i] && std::fabs(C[i] - o * L) < 0.07 * L && std::fabs(A[i] - Ak) < 0.06 * L) kn.push_back(N[i]);
            const double Nk = kn.size() >= 3 ? median(kn) : 0.0;
            double xt = 0.48 * L, yt = 0.04 * L;
            int cnt = 0;
            double bd = -1;
            size_t bi = 0;
            const double off = (std::string(f) == "index" ? 0.14 : 0.05) * L;  // the index slab also holds the thumb's tip
            for (size_t i = 0; i < n; ++i)
                if (handV[i] && std::fabs(C[i] - o * L) < 0.07 * L && A[i] > Ak + off) {
                    ++cnt;
                    const double d2 = (A[i] - Ak) * (A[i] - Ak) + (N[i] - Nk) * (N[i] - Nk);
                    if (d2 > bd) bd = d2, bi = i;
                }
            if (cnt >= 5) {
                xt = A[bi] - Ak, yt = N[bi] - Nk;
                const double dl = std::hypot(xt, yt), pull = std::min(0.045 * L, 0.3 * dl);  // far surface -> centre line
                xt -= xt / dl * pull, yt -= yt / dl * pull;
            }
            std::function<std::pair<double, double>(double)> arcf;
            double st;
            if (yt > 0.02 * L) {
                const double kap = 2.0 * yt / (xt * xt + yt * yt);
                st = 2.0 * std::atan2(yt, xt) / kap;
                arcf = [kap](double sv) { return std::pair{std::sin(kap * sv) / kap, (1.0 - std::cos(kap * sv)) / kap}; };
            } else {
                st = std::hypot(xt, yt);
                arcf = [xt, yt, st](double sv) { return std::pair{xt * sv / st, yt * sv / st}; };
            }
            const double fr[4] = {0.0, 0.45, 0.75, 1.0};
            for (int k = 0; k < 4; ++k) {
                auto [px, py] = arcf(fr[k] * st);
                const V3 p = W + al * (Ak + px) + nn * (Nk + py) + ac * (o * L);
                J[k < 3 ? format("finger_%s_%d_%s", f, k, S) : format("_ftip_%s_%s", f, S)] = p;
            }
        }
        const double th[3][3] = {{0.14, 0.16, 0.10}, {0.30, 0.26, 0.16}, {0.44, 0.31, 0.19}};
        for (int k = 0; k < 3; ++k) J[format("finger_thumb_%d_%s", k, S)] = W + al * (th[k][0] * L) + ac * (th[k][1] * L) + nn * (th[k][2] * L);
        J["_tip_" + ss] = T;
    }
    // Spine and head from the hips and shoulders (reference skeleton spacing), depth from the limbs.
    const double hipY = 0.5 * (J["leg_upper_L"].y + J["leg_upper_R"].y), shY = 0.5 * (J["arm_upper_L"].y + J["arm_upper_R"].y);
    const double pelZ = hipZ + 0.048 * H, s0 = pelZ + 0.012 * H, neckZ = shZ + 0.046 * H;
    J["pelvis"] = {0.0, hipY + 0.012 * H, pelZ};
    for (auto [name, f] : {std::pair{"spine_0", 0.0}, std::pair{"spine_1", 0.188}, std::pair{"spine_2", 0.41}, std::pair{"spine_3", 0.698}}) {
        const double z = s0 + (neckZ - s0) * f;
        const double y = (hipY + 0.012 * H) + (shY - (hipY + 0.012 * H)) * std::min(1.0, f / 0.698);
        J[name] = {0.0, y, z};
    }
    J["neck_0"] = {0.0, shY, neckZ};
    J["head_0"] = {0.0, shY - 0.022 * H, shZ + 0.117 * H};
    const double eyeZ = shZ + 0.148 * H;
    double front = 1e30;
    bool any = false;
    double zmax = -1e30;
    for (size_t i = 0; i < n; ++i) {
        zmax = std::max(zmax, V[i].z);
        if (slab(i, eyeZ / H - 0.01, eyeZ / H + 0.01) && std::fabs(V[i].x) < 0.02 * H) front = std::min(front, V[i].y), any = true;
    }
    if (!any) front = shY - 0.07 * H;
    const double eyeY = std::clamp(front + 0.010 * H, J["head_0"].y - 0.06 * H, J["head_0"].y - 0.02 * H);
    J["eyeball_l"] = {0.017 * H, eyeY, eyeZ};
    J["eyeball_r"] = {-0.017 * H, eyeY, eyeZ};
    J["root_motion"] = {0.0, 0.0, 0.0};
    info = {cr, hipZ / H, shZ / H, zmax / H};
    return J;
}

V3 tailFor(const std::string& name, const Joints& J) {
    const double H = HEIGHT;
    static std::map<std::string, std::string> nxt;
    if (nxt.empty()) {
        nxt = {{"root_motion", "pelvis"}, {"pelvis", "spine_0"}, {"spine_0", "spine_1"}, {"spine_1", "spine_2"}, {"spine_2", "spine_3"}, {"spine_3", "neck_0"}, {"neck_0", "head_0"}};
        for (std::string S : {"L", "R"}) {
            nxt["clavicle_" + S] = "arm_upper_" + S;
            nxt["arm_upper_" + S] = "arm_lower_" + S;
            nxt["arm_lower_" + S] = "hand_" + S;
            nxt["hand_" + S] = "finger_middle_0_" + S;
            nxt["leg_upper_" + S] = "leg_lower_" + S;
            nxt["leg_lower_" + S] = "ankle_" + S;
            nxt["ankle_" + S] = "ball_" + S;
            for (const char* f : FINGERS) {
                nxt[format("finger_%s_0_%s", f, S.c_str())] = format("finger_%s_1_%s", f, S.c_str());
                nxt[format("finger_%s_1_%s", f, S.c_str())] = format("finger_%s_2_%s", f, S.c_str());
            }
        }
    }
    const V3 h = J.at(name);
    if (nxt.count(name)) {
        const V3 t = J.at(nxt[name]);
        if (norm(t - h) > 0.004 * H) return t;
        return h + V3{0, 0, 0.01 * H};
    }
    if (name == "head_0") return h + V3{0, 0, 0.08 * H};
    if (startsWith(name, "eyeball")) return h + V3{0, -0.02 * H, 0};
    if (startsWith(name, "ball")) return h + V3{0, -0.03 * H, 0};
    if (startsWith(name, "finger") && name[name.size() - 3] == '2') {
        const std::string f = name.substr(7, name.find('_', 7) - 7), S = name.substr(name.size() - 1);
        const std::string tip = "_ftip_" + f + "_" + S;
        if (J.count(tip)) return J.at(tip);
        const V3 p = J.at(name.substr(0, name.size() - 3) + "1" + name.substr(name.size() - 2));
        return h + (h - p);
    }
    return h + V3{0, 0, 0.02 * H};
}

// Blender's bone matrix (roll 0): Y along the bone, X and Z by Blender's vec_roll_to_mat3 (float precision kept).
M4 boneMatrix(V3 head, V3 tail) {
    V3 nor = normalized(tail - head);
    const float x = (float)nor.x, y = (float)nor.y, z = (float)nor.z;
    const float SAFE = 6.1e-3f, CRIT = 2.5e-4f;
    float theta = 1.0f + y;
    const float alt = x * x + z * z;
    float b[3][3];  // b[column][row]
    if (theta > SAFE || alt > CRIT * CRIT) {
        b[0][1] = -x, b[1][0] = x, b[1][1] = y, b[1][2] = z, b[2][1] = -z;
        if (theta <= SAFE) theta = alt * 0.5f + alt * alt * 0.125f;
        b[0][0] = 1 - x * x / theta;
        b[2][2] = 1 - z * z / theta;
        b[2][0] = b[0][2] = -x * z / theta;
    } else {
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) b[i][j] = i == j ? 1.0f : 0.0f;
        b[0][0] = b[1][1] = -1.0f;
    }
    M4 m;
    for (int c = 0; c < 3; ++c)
        for (int r = 0; r < 3; ++r) m.at(r, c) = b[c][r];
    m.at(0, 3) = head.x, m.at(1, 3) = head.y, m.at(2, 3) = head.z;
    return m;
}

struct Bone { std::string name, parent; V3 head, tail; M4 mat; bool deform; };

std::vector<Bone> makeArmature(const Joints& J) {
    std::vector<Bone> out;
    for (auto& [n, p] : boneList()) out.push_back({n, p, J.at(n), tailFor(n, J), boneMatrix(J.at(n), tailFor(n, J)), !nonDeform(n)});
    return out;
}

double segDist(V3 p, V3 a, V3 b) {
    const V3 ab = b - a;
    const double t = std::clamp(dot(p - a, ab) / std::max(dot(ab, ab), 1e-12), 0.0, 1.0);
    return norm(p - (a + ab * t));
}

}  // namespace

namespace {

// A texture set's short name: the material in lower case without "mat" (TorsoMat -> torso, Arms_Mat -> arms).
std::string partShort(const std::string& mat) {
    std::string sh = lower(mat);
    for (const char* cut : {"_mat", "mat"})
        for (size_t p; (p = sh.find(cut)) != std::string::npos;) sh.erase(p, std::strlen(cut));
    while (!sh.empty() && sh.front() == '_') sh.erase(0, 1);
    while (!sh.empty() && sh.back() == '_') sh.pop_back();
    return sh;
}

// ---------------------------------------------------------------- skin weights
using WMat = std::vector<std::vector<double>>;  // vertices x bones

std::vector<std::pair<int, int>> uniqueEdges(const PolyMesh& pm) {
    std::set<std::pair<int, int>> s;
    for (int f = 0; f < pm.nf(); ++f) {
        const int a0 = pm.fstart[f], n = pm.fsize(f);
        for (int k = 0; k < n; ++k) {
            int a = pm.cv[a0 + k], b = pm.cv[a0 + (k + 1) % n];
            if (a > b) std::swap(a, b);
            if (a != b) s.insert({a, b});
        }
    }
    return std::vector<std::pair<int, int>>(s.begin(), s.end());
}

// Generated A-pose meshes are often fused where the inner arm touches the vest: lifting the arm would stretch that
// strip into a sheet. Cut the surface along the arm / torso boundary below the armpits, then each side follows only its
// own bones (the shoulders above the armpits still blend).
void splitArms(PolyMesh& pm, WMat& W, WMat& D, const std::vector<std::string>& names, double armpit, const Joints& J) {
    const double H = HEIGHT;
    const size_t nv = pm.v.size(), nb = names.size();
    std::vector<std::vector<int>> chains(2);
    for (int c = 0; c < 2; ++c) {
        const std::string S = c == 0 ? "_L" : "_R";
        for (size_t k = 0; k < nb; ++k)
            if (endsWith(names[k], S) && (startsWith(names[k], "arm_") || startsWith(names[k], "hand") || startsWith(names[k], "finger"))) chains[c].push_back((int)k);
    }
    std::vector<int> cls(nv, 0);  // 0 torso, 1 left arm, 2 right arm
    std::vector<double> radii;
    const auto e = uniqueEdges(pm);
    auto smoothGraph = [&](std::vector<double> a) {
        for (int it = 0; it < 6; ++it) {
            std::vector<double> s(nv, 0.0), cnt(nv, 0.0);
            for (auto [x, y] : e) s[x] += a[y], s[y] += a[x], cnt[x] += 1, cnt[y] += 1;
            for (size_t i = 0; i < nv; ++i)
                if (cnt[i] > 0) a[i] = 0.5 * a[i] + 0.5 * s[i] / std::max(cnt[i], 1.0);
        }
        return a;
    };
    std::vector<std::vector<double>> dArms(2, std::vector<double>(nv));
    for (int c = 0; c < 2; ++c) {
        const std::string S = c == 0 ? "L" : "R";
        const V3 sh = J.at("arm_upper_" + S), el = J.at("arm_lower_" + S), wr = J.at("hand_" + S), tp = J.at("_tip_" + S);
        std::vector<double> armw(nv, 0.0);
        for (size_t i = 0; i < nv; ++i) {
            dArms[c][i] = std::min({segDist(pm.v[i], sh, el), segDist(pm.v[i], el, wr), segDist(pm.v[i], wr, tp)});
            for (int k : chains[c]) armw[i] += W[i][k];
        }
        armw = smoothGraph(armw);  // coherent regions, no speckles
        // The sleeve's own radius (from vertices surely on the arm): vest scraps fused to the arm lie further out.
        std::vector<double> sure;
        for (size_t i = 0; i < nv; ++i)
            if (armw[i] > 0.9 && pm.v[i].z < armpit - 0.03 * H && segDist(pm.v[i], wr, tp) > 0.03 * H) sure.push_back(dArms[c][i]);
        const double r = sure.size() > 20 ? median(sure) : 0.03 * H;
        radii.push_back(r);
        for (size_t i = 0; i < nv; ++i)
            if (armw[i] > 0.5 && dArms[c][i] < std::max(1.7 * r, 0.035 * H)) cls[i] = c + 1;
    }
    const auto lab0 = islands(pm);
    std::unordered_map<int, int> size0;
    for (int l : lab0) size0[l]++;
    // Faces take their corners' majority class; edges between faces of different classes below the armpits are cut.
    std::vector<int> fcls(pm.nf());
    for (int f = 0; f < pm.nf(); ++f) {
        int cnt[3] = {0, 0, 0};
        std::vector<int> order;
        for (int c = pm.fstart[f]; c < pm.fstart[f + 1]; ++c) cnt[cls[pm.cv[c]]]++, order.push_back(cls[pm.cv[c]]);
        // max(set(c), key=c.count): the largest count, ties to the smallest class (Python's set order for small ints)
        int best = -1;
        for (int k = 0; k < 3; ++k)
            if (cnt[k] && (best < 0 || cnt[k] > cnt[best])) best = k;
        fcls[f] = best;
    }
    std::map<std::pair<int, int>, std::vector<int>> edgeFaces;
    for (int f = 0; f < pm.nf(); ++f) {
        const int a0 = pm.fstart[f], n = pm.fsize(f);
        for (int k = 0; k < n; ++k) {
            int a = pm.cv[a0 + k], b = pm.cv[a0 + (k + 1) % n];
            if (a > b) std::swap(a, b);
            edgeFaces[{a, b}].push_back(f);
        }
    }
    std::vector<std::pair<int, int>> cut;
    for (auto& [ed, fs] : edgeFaces)
        if (fs.size() == 2 && fcls[fs[0]] != fcls[fs[1]] && std::max(pm.v[ed.first].z, pm.v[ed.second].z) < armpit) cut.push_back(ed);
    const std::vector<int> o = splitEdges(pm, cut);
    const size_t n2 = pm.v.size();
    // Each vertex's side: the one class all its faces share, else -1.
    std::vector<int> side(n2, -2);
    for (int f = 0; f < pm.nf(); ++f)
        for (int c = pm.fstart[f]; c < pm.fstart[f + 1]; ++c) {
            int& s = side[pm.cv[c]];
            s = s == -2 ? fcls[f] : (s == fcls[f] ? s : -1);
        }
    for (int& s : side)
        if (s == -2) s = -1;
    WMat W2(n2), D2(n2);
    for (size_t i = 0; i < n2; ++i) W2[i] = W[o[i]], D2[i] = D[o[i]];
    std::vector<char> low(n2);
    for (size_t i = 0; i < n2; ++i) low[i] = pm.v[i].z < armpit;
    // Small pieces the cut left on the wrong side (a patch of inner sleeve counted as torso stays behind in the air; a
    // vest scrap counted as arm flies with it): the whole piece goes to the side it lies on.
    const auto lab = islands(pm);
    std::map<int, std::vector<int>> pieces;
    for (size_t i = 0; i < n2; ++i) pieces[lab[i]].push_back((int)i);
    size_t big = 0;
    for (auto& [l, idx] : pieces) big = std::max(big, idx.size());
    int moved = 0;
    for (auto& [l, idx] : pieces) {
        bool anyLow = false;
        for (int i : idx) anyLow |= low[i] != 0;
        if (idx.size() > 0.03 * big || !anyLow) continue;
        double d[2] = {0, 0};
        for (int c = 0; c < 2; ++c) {
            for (int i : idx) d[c] += dArms[c][o[i]];
            d[c] /= idx.size();
        }
        const int c = d[1] < d[0] ? 1 : 0;
        const bool shard = idx.size() < 0.02 * size0[lab0[o[idx[0]]]];
        const int want = d[c] < (shard ? 2.5 : 1.2) * radii[c] ? c + 1 : 0;
        int cnt[3] = {0, 0, 0};
        for (int i : idx) cnt[std::max(side[i], 0)]++;
        const int cur = cnt[1] > cnt[0] ? (cnt[2] > cnt[1] ? 2 : 1) : (cnt[2] > cnt[0] ? 2 : 0);
        if (want != cur) {
            for (int i : idx) side[i] = want;
            ++moved;
        }
    }
    for (int c = 0; c < 2; ++c) {
        std::set<int> chain(chains[c].begin(), chains[c].end());
        for (size_t i = 0; i < n2; ++i) {
            if (!(low[i] && side[i] == c + 1)) continue;
            double s = 0;
            for (size_t k = 0; k < nb; ++k) {
                if (!chain.count((int)k)) W2[i][k] = 0.0;
                s += W2[i][k];
            }
            if (s < 1e-4) {
                int bk = chains[c][0];
                for (int k : chains[c])
                    if (D2[i][k] < D2[i][bk]) bk = k;
                W2[i][bk] = 1.0;
            }
        }
    }
    std::set<int> armBones(chains[0].begin(), chains[0].end());
    armBones.insert(chains[1].begin(), chains[1].end());
    for (size_t i = 0; i < n2; ++i) {
        if (!(low[i] && side[i] == 0)) continue;
        double s = 0;
        for (int k : armBones) W2[i][k] = 0.0;
        for (size_t k = 0; k < nb; ++k) s += W2[i][k];
        if (s < 1e-4) {
            int bk = -1;
            for (size_t k = 0; k < nb; ++k)
                if (!armBones.count((int)k) && (bk < 0 || D2[i][k] < D2[i][bk])) bk = (int)k;
            W2[i][bk] = 1.0;
        }
    }
    LOG.push_back(format("arm/torso cut: %zu edges, %zu -> %zu vertices, sleeve radius %.3f / %.3f, %d pieces reassigned", cut.size(), nv, n2, radii[0],
                         radii[1], moved));
    W = std::move(W2);
    D = std::move(D2);
}

// Heat weights on a closed voxel copy, carried to the body, then cleaned up.
WMat skin(PolyMesh& pm, const std::vector<Bone>& bones, const Joints& J, const Info& info, bool mechanical, bool whole, std::vector<std::string>& names) {
    const double H = HEIGHT;
    names.clear();
    std::vector<BoneSeg> segs;
    for (auto& b : bones)
        if (b.deform) names.push_back(b.name), segs.push_back({b.name, b.head, b.tail});
    const size_t nb = names.size();
    auto idxOf = [&](const std::string& n) { return (int)(std::find(names.begin(), names.end(), n) - names.begin()); };
    WMat W(pm.v.size(), std::vector<double>(nb, 0.0));
    if (!mechanical) {
        std::vector<std::array<int, 3>> ct;
        std::vector<int> tf;
        triangulate(pm, ct, tf);
        std::vector<std::array<int, 3>> vt;
        for (auto& t : ct) vt.push_back({pm.cv[t[0]], pm.cv[t[1]], pm.cv[t[2]]});
        // (Blender's voxel remesh at 11 mm hugs thin parts - a ghillie's strands stay apart; voxels half that size
        // with one light smoothing pass do the same here, then the copy is simplified to Blender's 60k-face cap.)
        TriMesh proxy = voxelRemesh(pm.v, vt, 0.0055, 1);
        const size_t nf0 = proxy.t.size() / 2;  // (Blender counts the remesh's quads)
        if (nf0 > 60000) simplifyTris(proxy, 120000);
        int pieces = 0;
        const int dropped = dropSmallPieces(proxy, 0.02, &pieces);
        LOG.push_back(format("proxy faces %zu -> %zu, pieces %d (dropped %d small)", nf0, proxy.t.size() / 2, pieces, dropped));
        const auto t0 = std::chrono::steady_clock::now();
        std::vector<std::vector<float>> pw;
        std::string msg;
        if (!boneHeat(proxy, segs, pw, &msg)) LOG.push_back(msg);
        LOG.push_back(format("heat weights %.1f s on %zu proxy vertices", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), proxy.v.size()));
        auto tw = transferWeights(proxy, pw, pm.v);
        for (size_t i = 0; i < pm.v.size(); ++i)
            for (size_t k = 0; k < nb; ++k) W[i][k] = tw[i][k];
    }
    const size_t nv = pm.v.size();
    // Distance to each bone (for vertices heat missed, and to keep limbs apart).
    WMat D(nv, std::vector<double>(nb));
    for (size_t i = 0; i < nv; ++i)
        for (size_t k = 0; k < nb; ++k) D[i][k] = segDist(pm.v[i], segs[k].head, segs[k].tail);
    if (mechanical) {
        // Each vertex to the bone it lies nearest (the hand standing in for its fingers, which the finger pass below
        // shares out); a clavicle only takes what lies out past the chest, so the chest plates ride the spine.
        const double sh = 0.5 * (std::fabs(J.at("arm_upper_L").x) + std::fabs(J.at("arm_upper_R").x));
        for (size_t i = 0; i < nv; ++i) {
            int best = -1;
            for (size_t k = 0; k < nb; ++k) {
                double d = D[i][k];
                if (startsWith(names[k], "finger_")) continue;
                if (startsWith(names[k], "clavicle_") && std::fabs(pm.v[i].x) < 0.6 * sh) continue;
                if (best < 0 || d < D[i][best]) best = (int)k;
            }
            std::fill(W[i].begin(), W[i].end(), 0.0);
            W[i][best] = 1.0;
        }
    }
    int empty = 0;
    for (size_t i = 0; i < nv; ++i) {
        double s = 0;
        for (double w : W[i]) s += w;
        if (s < 1e-4) {
            ++empty;
            W[i][std::min_element(D[i].begin(), D[i].end()) - D[i].begin()] = 1.0;
        }
    }
    LOG.push_back(format("unweighted after transfer: %d of %zu", empty, nv));
    // A side's limbs never move the other side's vertices.
    for (size_t k = 0; k < nb; ++k)
        for (size_t i = 0; i < nv; ++i) {
            if (endsWith(names[k], "_L") && pm.v[i].x < -0.02 * H) W[i][k] = 0.0;
            if (endsWith(names[k], "_R") && pm.v[i].x > 0.02 * H) W[i][k] = 0.0;
        }
    // In the A-pose the hands hang beside the hip pouches and the arms run close to the vest, so heat leaks between
    // them: arm bones only move what lies near the arm, the hand only what lies near the hand, and the hand and
    // forearm are moved by the arm alone.
    const double armpit = info.shZ * H - 0.035 * H;
    if (!mechanical) {
        for (std::string S : {"L", "R"}) {
            const V3 sh = J.at("arm_upper_" + S), el = J.at("arm_lower_" + S), wr = J.at("hand_" + S), tp = J.at("_tip_" + S);
            std::vector<int> chain, handB;
            for (size_t k = 0; k < nb; ++k) {
                const std::string& n = names[k];
                if (!endsWith(n, "_" + S)) continue;
                if (startsWith(n, "clavicle") || startsWith(n, "arm_") || startsWith(n, "hand") || startsWith(n, "finger")) chain.push_back((int)k);
                if (startsWith(n, "hand") || startsWith(n, "finger")) handB.push_back((int)k);
            }
            const int clav = idxOf("clavicle_" + S), lower = idxOf("arm_lower_" + S);
            std::set<int> chainSet(chain.begin(), chain.end());
            for (size_t i = 0; i < nv; ++i) {
                const V3 p = pm.v[i];
                const double dArm = std::min({segDist(p, sh, el), segDist(p, el, wr), segDist(p, wr, tp)});
                const double dHand = segDist(p, wr, tp), dFore = std::min(segDist(p, el, wr), dHand);
                const bool nearArm = dArm < 0.07 * H || (p.z > armpit - 0.01 * H && dArm < 0.11 * H);
                if (!nearArm)
                    for (int k : chain) W[i][k] = 0.0;
                if (p.z < armpit - 0.03 * H) W[i][clav] = 0.0;
                if (dHand > 0.045 * H)
                    for (int k : handB) W[i][k] = 0.0;
                const bool inArm = dFore < 0.035 * H && dot(p - el, wr - el) > 0.3 * dot(wr - el, wr - el);
                if (inArm) {
                    double s = 0;
                    for (size_t k = 0; k < nb; ++k) {
                        if (!chainSet.count((int)k)) W[i][k] = 0.0;
                        s += W[i][k];
                    }
                    if (s < 1e-4) W[i][lower] = 1.0;
                }
            }
        }
        splitArms(pm, W, D, names, armpit, J);
    }
    const size_t n2 = pm.v.size();
    // Small loose parts (pouches, pads, buckles) move rigidly with what they hang on.
    const auto lab = islands(pm);
    std::map<int, std::vector<int>> parts;
    for (size_t i = 0; i < n2; ++i) parts[lab[i]].push_back((int)i);
    std::vector<int> hands;
    for (size_t k = 0; k < nb; ++k)
        if (startsWith(names[k], "hand") || startsWith(names[k], "finger") || startsWith(names[k], "ball") || startsWith(names[k], "ankle")) hands.push_back((int)k);
    int rigid = 0;
    const bool hasKept = !pm.vtag.empty();
    const double left = J.at("clavicle_L").x > 0 ? 1.0 : -1.0;
    auto setOnly = [&](const std::vector<int>& idx, int k) {
        for (int i : idx) {
            std::fill(W[i].begin(), W[i].end(), 0.0);
            W[i][k] = 1.0;
        }
    };
    auto leadBone = [&](const std::vector<int>& idx, int& top, int& topCount) {
        std::map<int, int> cnt;
        for (int i : idx) cnt[(int)(std::max_element(W[i].begin(), W[i].end()) - W[i].begin())]++;
        top = -1, topCount = 0;
        for (auto& [k, c] : cnt)
            if (c > topCount) top = k, topCount = c;
    };
    for (auto& [r, idx] : parts) {
        if (idx.size() < 3) continue;
        if (mechanical && hasKept) {
            // The A-pose swung the arms' parts out: those must follow the arm, and what it left in place (the torso's
            // shoulder sockets and the plates round them) must stay with the chest.
            int cnt[3] = {0, 0, 0};
            double mx = 0;
            for (int i : idx) cnt[std::clamp(pm.vtag[i], 0, 2)]++, mx += pm.v[i].x;
            const int state = cnt[1] > cnt[0] ? (cnt[2] > cnt[1] ? 2 : 1) : (cnt[2] > cnt[0] ? 2 : 0);
            const std::string side = mx / idx.size() * left > 0 ? "L" : "R";
            int top, tc;
            leadBone(idx, top, tc);
            const bool armish = startsWith(names[top], "arm_") || startsWith(names[top], "hand") || startsWith(names[top], "finger");
            std::string pin;
            if (state == 1 || (state == 0 && armish)) pin = "spine_3";  // (the chest, not a clavicle)
            else if (state == 2 && !armish) pin = "arm_upper_" + side;
            if (!pin.empty()) {
                setOnly(idx, idxOf(pin));
                ++rigid;
                continue;
            }
        }
        if (mechanical) {
            // A machine's parts are rigid: a part moves wholly with the bone that holds most of it when that bone holds
            // 80 % of it, or when it is a torso bone; a limb part across a joint splits at the joint so both ends stay
            // on (unless whole). Hand parts go to the finger pass below.
            int top, tc;
            leadBone(idx, top, tc);
            if (names[top] == "neck_0") {
                double mz = 0;
                for (int i : idx) mz += pm.v[i].z;
                if (mz / idx.size() > J.at("neck_0").z + 0.6 * (J.at("head_0").z - J.at("neck_0").z)) top = idxOf("head_0");
            }
            const std::string& tn = names[top];
            const bool torso = startsWith(tn, "pelvis") || startsWith(tn, "spine") || startsWith(tn, "neck") || startsWith(tn, "head") || startsWith(tn, "clavicle");
            if (startsWith(tn, "hand") || startsWith(tn, "finger") || (tc < 0.8 * idx.size() && !torso && !whole)) continue;
            setOnly(idx, top);
            ++rigid;
            continue;
        }
        V3 lo{1e30, 1e30, 1e30}, hi{-1e30, -1e30, -1e30};
        for (int i : idx) lo = vmin(lo, pm.v[i]), hi = vmax(hi, pm.v[i]);
        if (norm(hi - lo) > 0.10 * H) continue;
        std::vector<double> avg(nb, 0.0);
        for (int i : idx)
            for (size_t k = 0; k < nb; ++k) avg[k] += W[i][k];
        for (double& a : avg) a /= idx.size();
        double hs = 0;
        for (int k : hands) hs += avg[k];
        if (hs > 0.3) continue;
        for (int i : idx) W[i] = avg;
        ++rigid;
    }
    LOG.push_back(format("rigid parts %d", rigid));
    // Fingers: heat bleeds between fingers that sit a centimetre apart, so the hand's share of each vertex is handed out
    // by geometry instead - to the finger whose bones run nearest (blending across its joints), the palm and the back of
    // the hand to the hand bone. The thumb stays with the hand (it barely closes in the game's grips).
    for (std::string S : {"L", "R"}) {
        const int hk = idxOf("hand_" + S);
        std::vector<int> handB = {hk};
        for (size_t k = 0; k < nb; ++k)
            if (startsWith(names[k], "finger_") && endsWith(names[k], "_" + S)) handB.push_back((int)k);
        const double far = 0.35 * norm(J.at("_tip_" + S) - J.at("hand_" + S));
        for (size_t i = 0; i < n2; ++i) {
            double share = 0;
            for (int k : handB) share += W[i][k];
            if (!(share > 0.5)) continue;
            const V3 P = pm.v[i];
            double best = 1e30;
            std::vector<double> prop(nb, 0.0);
            for (const char* f : FINGERS) {
                V3 pts[4];
                for (int k = 0; k < 3; ++k) pts[k] = J.at(format("finger_%s_%d_%s", f, k, S.c_str()));
                const std::string tipName = format("_ftip_%s_%s", f, S.c_str());
                pts[3] = J.count(tipName) ? J.at(tipName) : tailFor(format("finger_%s_2_%s", f, S.c_str()), J);
                int bonesF[3];
                for (int k = 0; k < 3; ++k) bonesF[k] = idxOf(format("finger_%s_%d_%s", f, k, S.c_str()));
                for (int sg = 0; sg < 3; ++sg) {
                    const V3 a = pts[sg], ab = pts[sg + 1] - a;
                    const double tr = dot(P - a, ab) / std::max(dot(ab, ab), 1e-12);
                    const double d = norm(P - (a + ab * std::clamp(tr, 0.0, 1.0)));
                    if (!(d < best)) continue;
                    best = d;
                    std::fill(prop.begin(), prop.end(), 0.0);
                    if (std::string(f) == "thumb") {
                        prop[hk] = 1.0;
                        continue;
                    }
                    const int prev = sg == 0 ? hk : bonesF[sg - 1];
                    const double lo = sg == 0 ? -0.25 : -0.15, hi = sg == 0 ? 0.25 : 0.15;
                    const double t = std::clamp((tr - lo) / (hi - lo), 0.0, 1.0), w = t * t * (3.0 - 2.0 * t);
                    prop[bonesF[sg]] = w;
                    prop[prev] += 1.0 - w;
                }
            }
            if (best > far) {
                std::fill(prop.begin(), prop.end(), 0.0);
                prop[hk] = 1.0;
            }
            for (int k : handB) W[i][k] = prop[k] * share;
        }
    }
    if (mechanical && whole)  // (whole) hand pieces too move in one piece, with the finger bone that holds most of each
        for (auto& [r, idx] : parts) {
            if (idx.size() < 3) continue;
            int top, tc;
            leadBone(idx, top, tc);
            if (startsWith(names[top], "hand") || startsWith(names[top], "finger")) setOnly(idx, top);
        }
    // Four influences, normalised, tiny weights dropped.
    for (size_t i = 0; i < n2; ++i) {
        auto& w = W[i];
        for (double& x : w)
            if (x < 0.01) x = 0.0;
        if (nb > 4) {
            std::vector<double> s = w;
            std::nth_element(s.begin(), s.begin() + (nb - 4), s.end());
            const double cut = s[nb - 4];
            for (double& x : w)
                if (x < cut) x = 0.0;
        }
        double sum = 0;
        for (double x : w) sum += x;
        if (sum < 1e-6) {
            w[std::min_element(D[i].begin(), D[i].end()) - D[i].begin()] = 1.0;
            sum = 1.0;
        }
        for (double& x : w) x /= sum;
    }
    int used = 0;
    for (size_t k = 0; k < nb; ++k) {
        bool any = false;
        for (size_t i = 0; i < n2 && !any; ++i) any = W[i][k] > 0;
        used += any;
    }
    LOG.push_back(format("bones with weights %d of %zu", used, nb));
    return W;
}

// ---------------------------------------------------------------- textures
// A float RGB image (values as stored), rows top to bottom.
struct FImg {
    int w = 0, h = 0;
    std::vector<float> px;  // 3 per texel
    float* at(int x, int y) { return &px[((size_t)y * w + x) * 3]; }
};

FImg toF(const Image& im) {
    FImg f;
    f.w = im.w, f.h = im.h;
    f.px.resize((size_t)im.w * im.h * 3);
    for (size_t i = 0; i < (size_t)im.w * im.h; ++i)
        for (int c = 0; c < 3; ++c) f.px[i * 3 + c] = im.px[i * 4 + c] / 255.0f;
    return f;
}

// The image at res x res (Blender's Image.scale: the box filter down, bilinear up).
FImg loadPx(const std::string& path, int res) {
    Image im = texture(path);
    if (im.w != res || im.h != res) {
        if (im.w >= res && im.h >= res) im = resizeBox(im, res, res);
        else {
            Image out;
            out.w = out.h = res;
            out.px.resize((size_t)res * res * 4);
            for (int y = 0; y < res; ++y)
                for (int x = 0; x < res; ++x) {
                    const double sx = (x + 0.5) * im.w / res - 0.5, sy = (y + 0.5) * im.h / res - 0.5;
                    const int x0 = std::clamp((int)std::floor(sx), 0, im.w - 1), y0 = std::clamp((int)std::floor(sy), 0, im.h - 1);
                    const int x1 = std::min(x0 + 1, im.w - 1), y1 = std::min(y0 + 1, im.h - 1);
                    const double fx = std::clamp(sx - x0, 0.0, 1.0), fy = std::clamp(sy - y0, 0.0, 1.0);
                    for (int c = 0; c < 4; ++c)
                        out.px[((size_t)y * res + x) * 4 + c] = (uint8_t)std::lround(
                            (im.at(x0, y0)[c] * (1 - fx) + im.at(x1, y0)[c] * fx) * (1 - fy) + (im.at(x0, y1)[c] * (1 - fx) + im.at(x1, y1)[c] * fx) * fy);
                }
            im = out;
        }
    }
    return toF(im);
}

void saveF(const FImg& f, const std::string& path) {
    Image im;
    im.w = f.w, im.h = f.h;
    im.px.resize((size_t)f.w * f.h * 4);
    for (size_t i = 0; i < (size_t)f.w * f.h; ++i) {
        for (int c = 0; c < 3; ++c) {
            const float v = f.px[i * 3 + c];
            im.px[i * 4 + c] = v <= 0 ? 0 : v > 1.0f - 0.5f / 255.0f ? 255 : (uint8_t)(255.0f * v + 0.5f);
        }
        im.px[i * 4 + 3] = 255;
    }
    savePng(path, im, 3);
}

// Texels of an atlas: the mesh's triangles through a UV set (glTF convention: v down), image rows top to bottom.
BakeMesh bakeMesh(const PolyMesh& pm, const std::vector<std::array<double, 2>>& uvCorner, const std::vector<char>* faceMask = nullptr) {
    BakeMesh bm;
    std::vector<std::array<int, 3>> ct;
    std::vector<int> tf;
    triangulate(pm, ct, tf);
    for (size_t t = 0; t < ct.size(); ++t) {
        if (faceMask && !(*faceMask)[tf[t]]) continue;
        const uint32_t b = (uint32_t)bm.pos.size();
        for (int k = 0; k < 3; ++k) {
            const int c = ct[t][k];
            bm.pos.push_back(pm.v[pm.cv[c]]);
            bm.nrm.push_back(pm.cn.empty() ? V3{0, 0, 1} : pm.cn[c]);
            bm.uv.push_back({uvCorner[c][0], 1.0 - uvCorner[c][1]});
        }
        bm.tris.push_back({b, b + 1, b + 2});
    }
    if (pm.cn.empty()) bm.nrm.clear();
    return bm;
}

// The triangle each texel lies in maps back to (face, barycentric) for sampling the source.
struct TexelSrc { int face, c0, c1, c2; double w0, w1, w2; };

// Smart UV projection + packing (xatlas): new corner UVs (Blender convention, v up) for the faces in mask (all when
// none), scaled up evenly to fill the square with a `margin` border.
std::vector<std::array<double, 2>> unwrap(const PolyMesh& pm, int res, const std::vector<char>* mask, double margin) {
    std::vector<std::array<double, 2>> uv(pm.cv.size(), {0, 0});
    std::vector<std::array<int, 3>> ct;
    std::vector<int> tf;
    triangulate(pm, ct, tf);
    std::vector<float> pos;
    std::vector<uint32_t> idx;
    std::vector<int> corner;  // xatlas vertex (one per corner) -> corner
    for (size_t t = 0; t < ct.size(); ++t) {
        if (mask && !(*mask)[tf[t]]) continue;
        for (int k = 0; k < 3; ++k) {
            const int c = ct[t][k];
            idx.push_back((uint32_t)corner.size());
            corner.push_back(c);
            const V3 p = pm.v[pm.cv[c]];
            pos.insert(pos.end(), {(float)p.x, (float)p.y, (float)p.z});
        }
    }
    if (idx.empty()) return uv;
    // Corners at the same vertex weld for charting (xatlas finds shared edges by position).
    xatlas::Atlas* atlas = xatlas::Create();
    xatlas::MeshDecl md;
    md.vertexCount = (uint32_t)corner.size();
    md.vertexPositionData = pos.data();
    md.vertexPositionStride = 12;
    md.indexCount = (uint32_t)idx.size();
    md.indexData = idx.data();
    md.indexFormat = xatlas::IndexFormat::UInt32;
    if (xatlas::AddMesh(atlas, md) != xatlas::AddMeshError::Success) fail("xatlas: cannot add the mesh");
    xatlas::ChartOptions co;
    co.maxIterations = 1;
    xatlas::PackOptions po;
    po.resolution = (uint32_t)res;
    po.padding = 2;
    po.bilinear = true;
    po.bruteForce = false;
    xatlas::Generate(atlas, co, po);
    const xatlas::Mesh& am = atlas->meshes[0];
    double lo[2] = {1e30, 1e30}, hi[2] = {-1e30, -1e30};
    std::vector<std::array<double, 2>> raw(corner.size());
    for (uint32_t i = 0; i < am.indexCount; ++i) {
        const xatlas::Vertex& v = am.vertexArray[am.indexArray[i]];
        raw[i] = {v.uv[0] / atlas->width, 1.0 - v.uv[1] / atlas->height};
        for (int a = 0; a < 2; ++a) lo[a] = std::min(lo[a], raw[i][a]), hi[a] = std::max(hi[a], raw[i][a]);
    }
    xatlas::Destroy(atlas);
    const double k = (1.0 - 2 * margin) / std::max(std::max(hi[0] - lo[0], hi[1] - lo[1]), 1e-6);
    for (size_t i = 0; i < corner.size(); ++i) uv[corner[i]] = {(raw[i][0] - lo[0]) * k + margin, (raw[i][1] - lo[1]) * k + margin};
    return uv;
}

// Per texel of an atlas: (face, corners, barycentric) of the triangle under it.
std::vector<std::pair<std::pair<int, int>, TexelSrc>> texelSources(const PolyMesh& pm, const std::vector<std::array<double, 2>>& uv, int res, const std::vector<char>* mask) {
    std::vector<std::pair<std::pair<int, int>, TexelSrc>> out;
    std::vector<std::array<int, 3>> ct;
    std::vector<int> tf;
    triangulate(pm, ct, tf);
    std::vector<char> owner((size_t)res * res, 0);
    for (size_t t = 0; t < ct.size(); ++t) {
        if (mask && !(*mask)[tf[t]]) continue;
        double ux[3], uy[3];
        for (int k = 0; k < 3; ++k) ux[k] = uv[ct[t][k]][0] * res, uy[k] = (1.0 - uv[ct[t][k]][1]) * res;
        const double area = (ux[1] - ux[0]) * (uy[2] - uy[0]) - (ux[2] - ux[0]) * (uy[1] - uy[0]);
        if (std::fabs(area) < 1e-12) continue;
        const int x0 = std::max(0, (int)std::floor(std::min({ux[0], ux[1], ux[2]}))), x1 = std::min(res - 1, (int)std::ceil(std::max({ux[0], ux[1], ux[2]})));
        const int y0 = std::max(0, (int)std::floor(std::min({uy[0], uy[1], uy[2]}))), y1 = std::min(res - 1, (int)std::ceil(std::max({uy[0], uy[1], uy[2]})));
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                const double px = x + 0.5, py = y + 0.5;
                const double w0 = ((ux[1] - px) * (uy[2] - py) - (ux[2] - px) * (uy[1] - py)) / area;
                const double w1 = ((ux[2] - px) * (uy[0] - py) - (ux[0] - px) * (uy[2] - py)) / area;
                const double w2 = 1 - w0 - w1;
                if (w0 < -1e-9 || w1 < -1e-9 || w2 < -1e-9) continue;
                char& o = owner[(size_t)y * res + x];
                if (o) continue;
                o = 1;
                out.push_back({{x, y}, {tf[t], ct[t][0], ct[t][1], ct[t][2], w0, w1, w2}});
            }
    }
    return out;
}

// Bilinear sample (repeat) of a texture at a UV (Blender convention: v up), values as stored.
std::array<float, 3> sample(const Image& im, double u, double v) {
    const double x = (u - std::floor(u)) * im.w - 0.5, y = (1.0 - (v - std::floor(v))) * im.h - 0.5;
    const int x0 = (int)std::floor(x), y0 = (int)std::floor(y);
    const double fx = x - x0, fy = y - y0;
    auto px = [&](int xx, int yy) { return im.at(((xx % im.w) + im.w) % im.w, ((yy % im.h) + im.h) % im.h); };
    std::array<float, 3> o;
    for (int c = 0; c < 3; ++c)
        o[c] = (float)(((px(x0, y0)[c] * (1 - fx) + px(x0 + 1, y0)[c] * fx) * (1 - fy) + (px(x0, y0 + 1)[c] * (1 - fx) + px(x0 + 1, y0 + 1)[c] * fx) * fy) / 255.0);
    return o;
}

// Fills the texels no triangle covers within `px` of covered ones (the bake margin).
void margin(FImg& f, std::vector<uint8_t>& mask, int px) {
    Image im;
    im.w = f.w, im.h = f.h;
    im.px.resize((size_t)f.w * f.h * 4);
    // (float -> 16-bit-ish precision through two bytes is not needed: dilate float data directly)
    for (int it = 0; it < px; ++it) {
        std::vector<uint8_t> nm = mask;
        FImg out = f;
        for (int y = 0; y < f.h; ++y)
            for (int x = 0; x < f.w; ++x) {
                if (mask[(size_t)y * f.w + x]) continue;
                float s[3] = {0, 0, 0};
                int n = 0;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int xx = x + dx, yy = y + dy;
                        if (xx < 0 || yy < 0 || xx >= f.w || yy >= f.h || !mask[(size_t)yy * f.w + xx]) continue;
                        for (int c = 0; c < 3; ++c) s[c] += f.at(xx, yy)[c];
                        ++n;
                    }
                if (!n) continue;
                for (int c = 0; c < 3; ++c) out.at(x, y)[c] = s[c] / n;
                nm[(size_t)y * f.w + x] = 1;
            }
        f = std::move(out);
        mask = std::move(nm);
    }
}

FImg newF(int res, float v = 0.0f) {
    FImg f;
    f.w = f.h = res;
    f.px.assign((size_t)res * res * 3, v);
    return f;
}

// Ambient occlusion (32 samples, 0.25 units) through a UV set into res x res, margins filled; 1 where nothing covers.
FImg bakeAOImg(const PolyMesh& pm, const std::vector<std::array<double, 2>>& uv, int res, const std::vector<char>* mask = nullptr) {
    BakeMesh scene = bakeMesh(pm, uv), target = bakeMesh(pm, uv, mask);
    Bvh bvh;
    bvh.build(scene.pos, scene.tris);
    const auto texels = coverTexels(target, res);
    const auto ao = bakeAO(texels, bvh, 32, 0.25);
    FImg f = newF(res, 0.0f);
    std::vector<uint8_t> m((size_t)res * res, 0);
    for (size_t i = 0; i < texels.size(); ++i) {
        float* p = f.at(texels[i].x, texels[i].y);
        p[0] = p[1] = p[2] = ao[i];
        m[(size_t)texels[i].y * res + texels[i].x] = 1;
    }
    margin(f, m, 8);
    return f;
}

FImg resizeF(const FImg& f, int res) {  // bilinear
    if (f.w == res) return f;
    FImg o = newF(res);
    for (int y = 0; y < res; ++y)
        for (int x = 0; x < res; ++x) {
            const double sx = (x + 0.5) * f.w / res - 0.5, sy = (y + 0.5) * f.h / res - 0.5;
            const int x0 = std::clamp((int)std::floor(sx), 0, f.w - 1), y0 = std::clamp((int)std::floor(sy), 0, f.h - 1);
            const int x1 = std::min(x0 + 1, f.w - 1), y1 = std::min(y0 + 1, f.h - 1);
            const double fx = std::clamp(sx - x0, 0.0, 1.0), fy = std::clamp(sy - y0, 0.0, 1.0);
            for (int c = 0; c < 3; ++c) {
                auto g = [&](int xx, int yy) { return f.px[((size_t)yy * f.w + xx) * 3 + c]; };
                o.at(x, y)[c] = (float)((g(x0, y0) * (1 - fx) + g(x1, y0) * fx) * (1 - fy) + (g(x0, y1) * (1 - fx) + g(x1, y1) * fx) * fy);
            }
        }
    return o;
}

FImg ormOf(const FImg& ao, const FImg* rough, float roughConst, const FImg* metal, float metalConst, int res) {
    FImg o = newF(res);
    for (int i = 0; i < res * res; ++i) {
        o.px[i * 3] = 1.0f - 0.85f * (1.0f - std::clamp(ao.px[i * 3], 0.0f, 1.0f));
        o.px[i * 3 + 1] = std::clamp(rough ? rough->px[i * 3] : roughConst, 0.05f, 1.0f);
        o.px[i * 3 + 2] = std::clamp(metal ? metal->px[i * 3] : metalConst, 0.0f, 1.0f);
    }
    return o;
}

struct Files { std::string albedo, orm, normal; };
using FileSets = std::vector<std::pair<std::string, Files>>;  // material / part -> files ("" = the whole body)

// A channel of every material (its texture, else its value) baked through a new UV set. channel 0 colour (linear),
// 1 roughness, 2 metal.
FImg bakeChannel(const PolyMesh& pm, const std::vector<std::array<double, 2>>& uv, int res, int channel, const std::vector<char>* mask,
                 const std::vector<std::string>& colorTexOverride) {
    FImg f = newF(res);
    std::vector<uint8_t> m((size_t)res * res, 0);
    for (auto& [xy, s] : texelSources(pm, uv, res, mask)) {
        const Material& mt = pm.mats[pm.fmat[s.face]];
        std::string tex = channel == 0 ? (colorTexOverride.empty() ? mt.colorTex : colorTexOverride[pm.fmat[s.face]]) : channel == 1 ? mt.roughTex : mt.metalTex;
        std::array<float, 3> v;
        if (!tex.empty()) {
            const double su = pm.cuv[s.c0][0] * s.w0 + pm.cuv[s.c1][0] * s.w1 + pm.cuv[s.c2][0] * s.w2;
            const double sv = pm.cuv[s.c0][1] * s.w0 + pm.cuv[s.c1][1] * s.w1 + pm.cuv[s.c2][1] * s.w2;
            v = sample(texture(tex), su, sv);
            // A colour map from a file is sRGB; the recoloured copies (whitened, decluttered, the face's) were float
            // images in Blender, whose values its bake read as they are.
            if (channel == 0 && tex.find('#') == std::string::npos)
                for (float& x : v) x = (float)srgbToLinear(x);
        } else if (channel == 0) {
            v = {(float)mt.color[0], (float)mt.color[1], (float)mt.color[2]};
        } else {
            const float c = (float)(channel == 1 ? mt.rough : mt.metal);
            v = {c, c, c};
        }
        float* p = f.at(xy.first, xy.second);
        for (int c = 0; c < 3; ++c) p[c] = v[c];
        m[(size_t)xy.second * res + xy.first] = 1;
    }
    margin(f, m, 8);
    return f;
}

// The head: the faces whose every vertex the head bone moves the most.
std::vector<char> headFaces(const PolyMesh& pm, const WMat& W, int head) {
    std::vector<char> out(pm.nf(), 0);
    for (int f = 0; f < pm.nf(); ++f) {
        bool all = true;
        for (int c = pm.fstart[f]; c < pm.fstart[f + 1] && all; ++c) {
            const auto& w = W[pm.cv[c]];
            all = std::max_element(w.begin(), w.end()) - w.begin() == head && w[head] > 0;
        }
        out[f] = all;
    }
    return out;
}

FileSets textures(const Model& m, const Sources& src, PolyMesh& pm, const WMat& W, const std::vector<std::string>& names, const fs::path& outDir,
                  std::vector<char>& faceSplit) {
    const std::string key = m.key;
    FileSets out;
    if (!src.parts.empty()) {
        // Per-material albedo / normal / orm images (the source's own occlusion).
        for (auto& [mat, t] : src.parts) {
            const int res = std::min(m.texSize, t.base.empty() ? 1024 : texture(t.base).w);
            const FImg albedo = loadPx(t.base, res);
            std::optional<FImg> rough, metal, ao;
            if (!t.rough.empty()) rough = loadPx(t.rough, res);
            if (!t.metal.empty()) metal = loadPx(t.metal, res);
            FImg aoI = t.ao.empty() ? newF(res, 1.0f) : loadPx(t.ao, res);
            const FImg orm = ormOf(aoI, rough ? &*rough : nullptr, 0.6f, metal ? &*metal : nullptr, 0.0f, res);
            const std::string sh = partShort(mat);
            Files fs{format("%s_%s_albedo.png", key.c_str(), sh.c_str()), format("%s_%s_orm.png", key.c_str(), sh.c_str()), ""};
            saveF(albedo, pathStr(outDir / fs.albedo));
            saveF(orm, pathStr(outDir / fs.orm));
            if (!t.normal.empty()) {
                FImg nm = loadPx(t.normal, res);
                if (m.greenDown)  // DirectX: the game's maps point green up
                    for (int i = 0; i < res * res; ++i) nm.px[i * 3 + 1] = 1.0f - nm.px[i * 3 + 1];
                fs.normal = format("%s_%s_normal.png", key.c_str(), sh.c_str());
                saveF(nm, pathStr(outDir / fs.normal));
            }
            out.push_back({mat, fs});
            LOG.push_back(format("%s textures %d px", mat.c_str(), res));
        }
        return out;
    }
    const auto t0 = std::chrono::steady_clock::now();
    if (m.bakeMats) {
        // A body of many materials (textured and plain) baked onto new atlases: the head on its own texture (faceTex
        // px), its materials reading the source's uncleaned textures (so its labels stay) with the eyes' own colours.
        const int head = (int)(std::find(names.begin(), names.end(), "head_0") - names.begin());
        faceSplit = m.faceTex ? headFaces(pm, W, head) : std::vector<char>(pm.nf(), 0);
        std::vector<char> body(pm.nf());
        for (int f = 0; f < pm.nf(); ++f) body[f] = !faceSplit[f];
        const int res = m.texSize, fres = m.faceTex ? m.faceTex : res;
        // UV sets: the body's and the head's own (each fills its square).
        const auto uvB = unwrap(pm, res, &body, 0.004), uvF = unwrap(pm, fres, &faceSplit, 0.004);
        std::vector<std::array<double, 2>> newUv(pm.cv.size());
        for (int f = 0; f < pm.nf(); ++f)
            for (int c = pm.fstart[f]; c < pm.fstart[f + 1]; ++c) newUv[c] = faceSplit[f] ? uvF[c] : uvB[c];
        // The head's materials: the face versions of the textures, the face colours.
        std::vector<Material> faceMats = pm.mats;
        std::vector<std::string> faceTex(pm.mats.size());
        for (size_t i = 0; i < pm.mats.size(); ++i) {
            std::string t = pm.mats[i].colorTex;
            if (endsWith(t, "#clean")) t = t.substr(0, t.size() - 6) + "#face";
            faceTex[i] = t;
            const std::string base = pm.mats[i].name.substr(0, pm.mats[i].name.find('.'));
            if (m.recolor && m.recolor->faceColors.count(base)) {
                const auto c = m.recolor->faceColors.at(base);
                for (int k = 0; k < 3; ++k) faceMats[i].color[k] = c[k];
                faceMats[i].colorTex.clear();
                faceTex[i].clear();
                faceMats[i].metal = 0.0;  // (black, not a mirror for bright light)
                faceMats[i].metalTex.clear();
                faceMats[i].rough = 0.45;
                faceMats[i].roughTex.clear();
            }
        }
        struct Part { const char* name; std::vector<char>* mask; int res; };
        Part partsP[2] = {{"body", &body, res}, {"face", &faceSplit, fres}};
        for (auto& P : partsP) {
            if (!m.faceTex && std::string(P.name) == "face") continue;
            PolyMesh view = pm;
            if (std::string(P.name) == "face") view.mats = faceMats;
            const auto& texOv = std::string(P.name) == "face" ? faceTex : std::vector<std::string>();
            const FImg col = bakeChannel(view, newUv, P.res, 0, P.mask, texOv);
            const FImg rough = bakeChannel(view, newUv, P.res, 1, P.mask, {});
            const FImg metal = bakeChannel(view, newUv, P.res, 2, P.mask, {});
            const FImg ao = bakeAOImg(pm, newUv, P.res, P.mask);
            FImg albedo = newF(P.res);
            for (size_t i = 0; i < albedo.px.size(); ++i) albedo.px[i] = (float)linearToSrgb(std::clamp(col.px[i] * m.tone, 0.0, 1.0));
            const FImg orm = ormOf(ao, &rough, 0, &metal, 0, P.res);
            const std::string prefix = m.faceTex ? format("%s_%s", key.c_str(), P.name) : key;
            Files fs{prefix + "_albedo.png", prefix + "_orm.png", ""};
            saveF(albedo, pathStr(outDir / fs.albedo));
            saveF(orm, pathStr(outDir / fs.orm));
            out.push_back({m.faceTex ? P.name : "", fs});
        }
        pm.cuv = newUv;
        size_t nface = 0;
        for (char c : faceSplit) nface += c;
        LOG.push_back(format("material bake %.1f s, body %d px, face %d px (%zu faces)", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(),
                             res, fres, nface));
        return out;
    }
    int res;
    FImg albedo;
    std::optional<FImg> normal, rough, metal;
    float roughC = 0.82f, metalC = 0.0f;
    if (m.vcol) {
        if (pm.vcol.empty()) fail("%s: no vertex colours", key.c_str());
        res = 2048;
        pm.cuv = unwrap(pm, res, nullptr, 0.004);
        // Colours per vertex (linear) through the new atlas, back to sRGB.
        auto bakeV = [&](const std::vector<std::array<float, 4>>& vc) {
            FImg f = newF(res);
            std::vector<uint8_t> msk((size_t)res * res, 0);
            for (auto& [xy, s] : texelSources(pm, pm.cuv, res, nullptr)) {
                float* p = f.at(xy.first, xy.second);
                for (int c = 0; c < 3; ++c)
                    p[c] = (float)(vc[pm.cv[s.c0]][c] * s.w0 + vc[pm.cv[s.c1]][c] * s.w1 + vc[pm.cv[s.c2]][c] * s.w2);
                msk[(size_t)xy.second * res + xy.first] = 1;
            }
            margin(f, msk, 8);
            return f;
        };
        FImg col = bakeV(pm.vcol);
        albedo = newF(res);
        for (size_t i = 0; i < col.px.size(); ++i) albedo.px[i] = (float)linearToSrgb(col.px[i]);
        if (!pm.vrm.empty()) {  // per-material roughness (r) and metal (g)
            const FImg rm = bakeV(pm.vrm);
            rough = newF(res), metal = newF(res);
            for (int i = 0; i < res * res; ++i)
                for (int c = 0; c < 3; ++c) rough->px[i * 3 + c] = rm.px[i * 3], metal->px[i * 3 + c] = rm.px[i * 3 + 1];
        }
    } else {
        res = std::min(2048, std::max(512, texture(src.base).w));
        albedo = loadPx(src.base, res);
        if (!src.normal.empty()) normal = loadPx(src.normal, res);
        if (!src.rough.empty()) rough = loadPx(src.rough, res);
        else roughC = 0.75f;
        if (!src.metal.empty()) metal = loadPx(src.metal, res);
    }
    const FImg ao = resizeF(bakeAOImg(pm, pm.cuv, 1024), res);
    LOG.push_back(format("ao bake %.1f s, texture %d px", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), res));
    const FImg orm = ormOf(ao, rough ? &*rough : nullptr, roughC, metal ? &*metal : nullptr, metalC, res);
    Files fs{key + "_albedo.png", key + "_orm.png", ""};
    saveF(albedo, pathStr(outDir / fs.albedo));
    saveF(orm, pathStr(outDir / fs.orm));
    if (normal) {
        fs.normal = key + "_normal.png";
        saveF(*normal, pathStr(outDir / fs.normal));
    }
    out.push_back({"", fs});
    return out;
}

// ---------------------------------------------------------------- export
M4 axisChange() {  // Blender (x, y, z) -> glTF (x, z, -y)
    M4 c;
    c.at(1, 1) = 0, c.at(1, 2) = 1, c.at(2, 1) = -1, c.at(2, 2) = 0;
    return c;
}

void decompose(const M4& m, V3& t, Q4& r, V3& s) {
    t = {m.at(0, 3), m.at(1, 3), m.at(2, 3)};
    V3 cols[3];
    for (int c = 0; c < 3; ++c) cols[c] = {m.at(0, c), m.at(1, c), m.at(2, c)};
    s = {norm(cols[0]), norm(cols[1]), norm(cols[2])};
    M3 R;
    for (int c = 0; c < 3; ++c)
        for (int rr = 0; rr < 3; ++rr) R[rr][c] = cols[c][rr] / s[c];
    r = matToQuat(R);
    if (r.w < 0) r = {-r.x, -r.y, -r.z, -r.w};
}

void exportGltf(const Model& m, const PolyMesh& pm, const std::vector<Bone>& bones, const WMat& W, const std::vector<std::string>& names, const FileSets& files,
                const std::vector<char>& faceSplit, const fs::path& outDir) {
    const std::string key = m.key;
    const M4 C = axisChange();
    // Bone tree: children in name order; joints listed depth first (pre-order), nodes post-order.
    std::map<std::string, std::vector<std::string>> kids;
    std::map<std::string, const Bone*> byName;
    for (auto& b : bones) byName[b.name] = &b;
    for (auto& b : bones)
        if (!b.parent.empty()) kids[b.parent].push_back(b.name);
    for (auto& [p, k] : kids) std::sort(k.begin(), k.end());
    std::vector<std::string> pre, post;
    std::function<void(const std::string&)> walk = [&](const std::string& n) {
        pre.push_back(n);
        for (auto& c : kids[n]) walk(c);
        post.push_back(n);
    };
    walk("root_motion");
    std::map<std::string, int> nodeOf, jointOf;
    for (size_t i = 0; i < post.size(); ++i) nodeOf[post[i]] = (int)i;
    for (size_t i = 0; i < pre.size(); ++i) jointOf[pre[i]] = (int)i;
    std::map<std::string, M4> worldG;
    for (auto& b : bones) worldG[b.name] = C * b.mat;
    Json nodes = Json::array();
    for (auto& n : post) {
        const Bone& b = *byName[n];
        const M4 local = b.parent.empty() ? worldG[n] : inverse(worldG[b.parent]) * worldG[n];
        V3 t, s;
        Q4 r;
        decompose(local, t, r, s);
        Json nd = Json::object();
        if (!kids[n].empty()) {
            Json ch = Json::array();
            for (auto& c : kids[n]) ch.push(nodeOf[c]);
            nd["children"] = ch;
        }
        nd["name"] = n;
        Json jr = Json::array();
        for (double v : {r.x, r.y, r.z, r.w}) jr.push((double)(float)v);
        nd["rotation"] = jr;
        if (std::fabs(s.x - 1) > 1e-6 || std::fabs(s.y - 1) > 1e-6 || std::fabs(s.z - 1) > 1e-6) {
            Json js = Json::array();
            for (double v : {s.x, s.y, s.z}) js.push((double)(float)v);
            nd["scale"] = js;
        }
        if (norm(t) > 0) {
            Json jt = Json::array();
            for (double v : {t.x, t.y, t.z}) jt.push((double)(float)v);
            nd["translation"] = jt;
        }
        nodes.push(nd);
    }
    // The mesh: one primitive per material (part), vertices per distinct corner.
    GltfWriter G;
    std::vector<int> boneJoint(names.size());
    for (size_t k = 0; k < names.size(); ++k) boneJoint[k] = jointOf[names[k]];
    std::vector<std::array<int, 3>> ct;
    std::vector<int> tf;
    triangulate(pm, ct, tf);
    // Which material slot each face exports with: one set for everything, body / face, or a set per source material.
    const int nslots = (int)files.size();
    std::vector<int> faceSlot(pm.nf(), 0);
    if (nslots > 1 && !faceSplit.empty() && files[0].first == "body") {
        for (int f = 0; f < pm.nf(); ++f) faceSlot[f] = faceSplit[f] ? 1 : 0;
    } else if (nslots > 1 || (nslots == 1 && !files[0].first.empty())) {
        for (int f = 0; f < pm.nf(); ++f) {
            const std::string mn = pm.mats[pm.fmat[f]].name.substr(0, pm.mats[pm.fmat[f]].name.find('.'));
            int s = 0;
            for (int k = 0; k < nslots; ++k)
                if (files[k].first == mn) s = k;
            faceSlot[f] = s;
        }
    }
    Json prims = Json::array();
    for (int slot = 0; slot < nslots; ++slot) {
        struct VKey {
            int v;
            float nx, ny, nz, u, w;
            bool operator<(const VKey& o) const { return std::tie(v, nx, ny, nz, u, w) < std::tie(o.v, o.nx, o.ny, o.nz, o.u, o.w); }
        };
        std::map<VKey, uint32_t> vix;
        std::vector<float> P, N, T, Wt;
        std::vector<uint8_t> Jt;
        std::vector<uint32_t> idx;
        for (size_t t = 0; t < ct.size(); ++t) {
            if (faceSlot[tf[t]] != slot) continue;
            for (int k = 0; k < 3; ++k) {
                const int c = ct[t][k], v = pm.cv[c];
                V3 n = pm.cn.empty() ? normalized(cross(pm.v[pm.cv[ct[t][1]]] - pm.v[pm.cv[ct[t][0]]], pm.v[pm.cv[ct[t][2]]] - pm.v[pm.cv[ct[t][0]]])) : pm.cn[c];
                const std::array<double, 2> uv = pm.cuv.empty() ? std::array<double, 2>{0, 0} : pm.cuv[c];
                VKey kk{v, (float)n.x, (float)n.y, (float)n.z, (float)uv[0], (float)(1.0 - uv[1])};
                auto it = vix.find(kk);
                if (it == vix.end()) {
                    it = vix.emplace(kk, (uint32_t)(P.size() / 3)).first;
                    const V3 p = transformPoint(C, pm.v[v]), nn = transformDir(C, n);
                    P.insert(P.end(), {(float)p.x, (float)p.y, (float)p.z});
                    N.insert(N.end(), {(float)nn.x, (float)nn.y, (float)nn.z});
                    T.insert(T.end(), {kk.u, kk.w});
                    std::vector<std::pair<double, int>> inf;
                    for (size_t b = 0; b < names.size(); ++b)
                        if (W[v][b] > 0) inf.push_back({W[v][b], boneJoint[b]});
                    std::sort(inf.begin(), inf.end(), [](auto& a, auto& b) { return a.first > b.first; });
                    inf.resize(std::min<size_t>(inf.size(), 4));
                    double s = 0;
                    for (auto& x : inf) s += x.first;
                    for (int q = 0; q < 4; ++q) {
                        Jt.push_back(q < (int)inf.size() ? (uint8_t)inf[q].second : 0);
                        Wt.push_back(q < (int)inf.size() ? (float)(inf[q].first / s) : 0.0f);
                    }
                }
                idx.push_back(it->second);
            }
        }
        const size_t nvx = P.size() / 3;
        Json at = Json::object();
        at["POSITION"] = G.addFloats(P, 3, "VEC3", 34962, true);
        at["NORMAL"] = G.addFloats(N, 3, "VEC3", 34962);
        at["TEXCOORD_0"] = G.addFloats(T, 2, "VEC2", 34962);
        at["JOINTS_0"] = G.add(Jt.data(), nvx, 4, 5121, "VEC4", 34962);
        at["WEIGHTS_0"] = G.addFloats(Wt, 4, "VEC4", 34962);
        Json pr = Json::object();
        pr["attributes"] = at;
        if (nvx < 65536) {
            std::vector<uint16_t> i16(idx.begin(), idx.end());
            pr["indices"] = G.add(i16.data(), i16.size(), 1, 5123, "SCALAR", 34963);
        } else {
            pr["indices"] = G.add(idx.data(), idx.size(), 1, 5125, "SCALAR", 34963);
        }
        pr["material"] = slot;
        prims.push(pr);
    }
    std::vector<float> ibm;
    for (auto& n : pre) {
        const M4 inv = inverse(worldG[n]);
        for (int i = 0; i < 16; ++i) ibm.push_back((float)inv.m[i]);
    }
    const int ibmAcc = G.addFloats(ibm, 16, "MAT4", 0);
    // Materials: albedo, orm (as metallicRoughness: the game reads occlusion from its red), normal map.
    Json mats = Json::array(), images = Json::array(), texs = Json::array();
    auto image = [&](const std::string& f) {
        Json im = Json::object();
        im["mimeType"] = "image/png";
        im["name"] = f.substr(0, f.size() - 4);
        im["uri"] = f;
        images.push(im);
        Json t = Json::object();
        t["sampler"] = 0;
        t["source"] = (int)images.size() - 1;
        texs.push(t);
        return (int)texs.size() - 1;
    };
    for (auto& [mat, fs] : files) {
        Json j = Json::object();
        j["doubleSided"] = true;
        j["name"] = mat.empty() ? key : key + "_" + partShort(mat);
        if (!fs.normal.empty()) j["normalTexture"]["index"] = image(fs.normal);
        j["pbrMetallicRoughness"]["baseColorTexture"]["index"] = image(fs.albedo);
        j["pbrMetallicRoughness"]["metallicRoughnessTexture"]["index"] = image(fs.orm);
        mats.push(j);
    }
    const int meshNode = (int)nodes.size();
    {
        Json nd = Json::object();
        nd["mesh"] = 0;
        nd["name"] = key + "_thirdperson";
        nd["skin"] = 0;
        nodes.push(nd);
        Json rig = Json::object();
        Json ch = Json::array();
        ch.push(meshNode);
        ch.push(nodeOf["root_motion"]);
        rig["children"] = ch;
        rig["name"] = key + "_rig";
        nodes.push(rig);
    }
    Json gl = Json::object();
    gl["asset"]["generator"] = "Vectorpoint tools/charbuild.cpp";
    gl["asset"]["version"] = "2.0";
    if (m.mechanical) gl["asset"]["extras"]["viewArms"] = "own";  // the game shows this one's own arms in first person
    gl["scene"] = 0;
    Json sc = Json::object();
    sc["name"] = "Scene";
    sc["nodes"].push(meshNode + 1);
    gl["scenes"].push(sc);
    gl["nodes"] = nodes;
    gl["materials"] = mats;
    Json mesh = Json::object();
    mesh["name"] = key + "_thirdperson";
    mesh["primitives"] = prims;
    gl["meshes"].push(mesh);
    gl["textures"] = texs;
    gl["images"] = images;
    Json skinJ = Json::object();
    skinJ["inverseBindMatrices"] = ibmAcc;
    Json js = Json::array();
    for (auto& n : pre) js.push(nodeOf[n]);
    skinJ["joints"] = js;
    skinJ["name"] = key + "_rig";
    gl["skins"].push(skinJ);
    gl["accessors"] = G.accessors;
    gl["bufferViews"] = G.views;
    Json smp = Json::object();
    smp["magFilter"] = 9729;
    smp["minFilter"] = 9987;
    gl["samplers"].push(smp);
    Json b = Json::object();
    b["byteLength"] = G.bin.size();
    b["uri"] = key + ".bin";
    gl["buffers"].push(b);
    writeBytes(outDir / (key + ".bin"), G.bin);
    writeText(outDir / (key + ".gltf"), gl.dump(1));
    LOG.push_back("exported " + pathStr(outDir / (key + ".gltf")));
}

}  // namespace

namespace {

// ---------------------------------------------------------------- check renders
M4 eulerXYZ4(V3 deg) {
    const double x = deg.x * kPi / 180, y = deg.y * kPi / 180, z = deg.z * kPi / 180;
    M4 rx, ry, rz;
    rx.at(1, 1) = std::cos(x), rx.at(1, 2) = -std::sin(x), rx.at(2, 1) = std::sin(x), rx.at(2, 2) = std::cos(x);
    ry.at(0, 0) = std::cos(y), ry.at(0, 2) = std::sin(y), ry.at(2, 0) = -std::sin(y), ry.at(2, 2) = std::cos(y);
    rz.at(0, 0) = std::cos(z), rz.at(0, 1) = -std::sin(z), rz.at(1, 0) = std::sin(z), rz.at(1, 1) = std::cos(z);
    return rz * ry * rx;
}

// Skin matrices for a pose: per bone, rotations (XYZ Euler degrees) in the bone's own rest frame.
std::map<std::string, M4> poseMatrices(const std::vector<Bone>& bones, const std::map<std::string, V3>& pose) {
    std::map<std::string, M4> P, S, rest;
    for (auto& b : bones) rest[b.name] = b.mat;
    for (auto& b : bones) {  // parents come first
        const M4 R = pose.count(b.name) ? eulerXYZ4(pose.at(b.name)) : M4{};
        P[b.name] = b.parent.empty() ? b.mat * R : P[b.parent] * (inverse(rest[b.parent]) * b.mat) * R;
        S[b.name] = P[b.name] * inverse(b.mat);
    }
    return S;
}

void previews(const Model& m, const PolyMesh& pm, const std::vector<Bone>& bones, const Joints& J, const WMat* W, const std::vector<std::string>& names,
              const fs::path& rdir, const FileSets* files, const fs::path& outDir) {
    // Colours: the albedo at each triangle's middle (built), the vertex colours, or the materials'.
    std::optional<Image> albedo;
    if (files && !files->empty()) albedo = loadImage(pathStr(outDir / (*files)[0].second.albedo), true);
    std::vector<std::array<int, 3>> ct;
    std::vector<int> tf;
    triangulate(pm, ct, tf);
    auto colourOf = [&](size_t t) -> std::array<float, 3> {
        const int c0 = ct[t][0], c1 = ct[t][1], c2 = ct[t][2];
        if (albedo && !albedo->empty() && !pm.cuv.empty()) {
            const double u = (pm.cuv[c0][0] + pm.cuv[c1][0] + pm.cuv[c2][0]) / 3, v = (pm.cuv[c0][1] + pm.cuv[c1][1] + pm.cuv[c2][1]) / 3;
            auto s = sample(*albedo, u, v);
            return {(float)srgbToLinear(s[0]), (float)srgbToLinear(s[1]), (float)srgbToLinear(s[2])};
        }
        if (!pm.vcol.empty()) {
            std::array<float, 3> o{};
            for (int k = 0; k < 3; ++k) o[k] = (pm.vcol[pm.cv[c0]][k] + pm.vcol[pm.cv[c1]][k] + pm.vcol[pm.cv[c2]][k]) / 3;
            return o;
        }
        const Material& mt = pm.mats[pm.fmat[tf[t]]];
        return {(float)mt.color[0], (float)mt.color[1], (float)mt.color[2]};
    };
    auto shoot = [&](const std::string& name, const char* view, const std::map<std::string, V3>& pose, bool markers) {
        std::vector<RTri> tris;
        std::map<std::string, M4> S;
        if (W) S = poseMatrices(bones, pose);
        std::vector<V3> P(pm.v.size());
        for (size_t i = 0; i < pm.v.size(); ++i) {
            if (!W) {
                P[i] = pm.v[i];
                continue;
            }
            V3 q{0, 0, 0};
            for (size_t k = 0; k < names.size(); ++k)
                if ((*W)[i][k] > 0) q += transformPoint(S[names[k]], pm.v[i]) * (*W)[i][k];
            P[i] = q;
        }
        for (size_t t = 0; t < ct.size(); ++t) tris.push_back({{P[pm.cv[ct[t][0]]], P[pm.cv[ct[t][1]]], P[pm.cv[ct[t][2]]]}, colourOf(t)});
        if (markers)  // joints: small red octahedra, drawn last and nearest so they show through
            for (auto& [n, p] : J) {
                if (n[0] == '_' || n == "root_motion") continue;
                const double r = n.find("finger") != std::string::npos ? 0.012 : 0.022;
                const V3 ax[6] = {{r, 0, 0}, {-r, 0, 0}, {0, r, 0}, {0, -r, 0}, {0, 0, r}, {0, 0, -r}};
                for (int a = 0; a < 2; ++a)
                    for (int b = 2; b < 4; ++b)
                        for (int c = 4; c < 6; ++c) tris.push_back({{p + ax[a], p + ax[b], p + ax[c]}, {1.0f, 0.1f, 0.05f}});
            }
        RCamera cam;
        cam.orthoScale = 2.25;
        cam.width = 560;
        cam.height = 900;
        if (!std::strcmp(view, "front")) cam.location = {0.0, -6.0, 1.0}, cam.rotationDeg = {90, 0, 0};
        else if (!std::strcmp(view, "side")) cam.location = {6.0, 0.0, 1.0}, cam.rotationDeg = {90, 0, 90};
        else cam.location = {4.2, -4.2, 1.1}, cam.rotationDeg = {90, 0, 45};
        savePng(pathStr(rdir / (m.key + "_" + name + ".png")), render(tris, cam), 3);
    };
    shoot("joints_front", "front", {}, true);
    shoot("joints_side", "side", {}, true);
    std::map<std::string, V3> pose = {{"arm_upper_R", {0, 0, -55}}, {"arm_lower_R", {-70, 0, 0}}, {"arm_upper_L", {75, 0, 30}}, {"arm_lower_L", {-45, 0, 0}},
                                      {"leg_upper_L", {-40, 0, 0}}, {"leg_lower_L", {60, 0, 0}},  {"leg_upper_R", {20, 0, 0}}, {"leg_lower_R", {25, 0, 0}},
                                      {"spine_2", {10, 15, 0}},     {"head_0", {0, 25, 0}},       {"ankle_L", {-20, 0, 0}}};
    for (const char* f : FINGERS)
        for (int k = 0; k < 3; ++k) pose[format("finger_%s_%d_L", f, k)] = {std::string(f) != "thumb" ? 50.0 : 25.0, 0, 0};
    shoot("pose_front", "front", pose, false);
    shoot("pose_34", "three", pose, false);
}

// ---------------------------------------------------------------- one model
void run(const Model& m, const fs::path& root, const fs::path& outRoot, const fs::path& rdir, bool build) {
    KEY = m.key;
    LOG.clear();
    TEX.clear();
    const auto t0 = std::chrono::steady_clock::now();
    const Sources src = sources(m, root);
    if (src.obj.empty()) fail("%s: source model missing", m.key.c_str());
    if (!m.vcol && !m.bakeMats && src.base.empty()) fail("%s: base colour texture missing", m.key.c_str());
    PolyMesh pm = loadBody(m, src);
    if (m.apose) toAPose(m, pm);
    auto bounds = [&](const char* what) {
        if (!std::getenv("CHARBUILD_DEBUG")) return;
        V3 lo{1e30, 1e30, 1e30}, hi{-1e30, -1e30, -1e30};
        for (auto& p : pm.v) lo = vmin(lo, p), hi = vmax(hi, p);
        log(format("%s: %zu vertices, bounds (%.3f %.3f %.3f) .. (%.3f %.3f %.3f)", what, pm.v.size(), lo.x, lo.y, lo.z, hi.x, hi.y, hi.z));
    };
    bounds("loaded");
    normalizeBody(pm);
    bounds("normalised");
    Info info;
    Joints J = landmarks(pm.v, info);
    // Shoulders at the reference depth (the weapon hold assumes them there).
    const double dy = 0.085 - 0.5 * (J["arm_upper_L"].y + J["arm_upper_R"].y);
    for (auto& p : pm.v) p.y += dy;
    for (auto& [n, p] : J)
        if (n != "root_motion") p.y += dy;
    LOG.push_back(format("crotch %.3f hip %.3f shoulder %.3f top %.3f", info.crotch, info.hipZ, info.shZ, info.top));
    const std::vector<Bone> bones = makeArmature(J);
    std::vector<std::string> names;
    const WMat W = skin(pm, bones, J, info, m.mechanical, m.whole, names);
    fs::create_directories(rdir);
    if (build) {
        const fs::path outDir = outRoot / m.key;
        fs::create_directories(outDir);
        std::vector<char> faceSplit;
        const FileSets files = textures(m, src, pm, W, names, outDir, faceSplit);
        exportGltf(m, pm, bones, W, names, files, faceSplit, outDir);
        previews(m, pm, bones, J, &W, names, rdir, &files, outDir);
    } else {
        previews(m, pm, bones, J, &W, names, rdir, nullptr, {});
    }
    LOG.push_back(format("%.1f s", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count()));
    for (auto& l : LOG) log(l);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2 || (std::strcmp(argv[1], "check") && std::strcmp(argv[1], "build")))
        fail("usage: charbuild check|build [key ...] [--chars <dir>] [--renders <dir>] [--out <dir>]");
    const bool build = !std::strcmp(argv[1], "build");
    const fs::path proj = projectRoot();
    const fs::path root = u8path(argValue(argc, argv, "--chars", pathStr(proj / "models" / "characters").c_str()));
    const fs::path rdir = u8path(argValue(argc, argv, "--renders", pathStr(proj / "build" / "charbuild").c_str()));
    const fs::path outRoot = u8path(argValue(argc, argv, "--out", pathStr(root / "soldiers").c_str()));
    std::vector<std::string> keys;
    for (int i = 2; i < argc; ++i) {
        if (argv[i][0] == '-') {
            ++i;
            continue;
        }
        keys.push_back(argv[i]);
    }
    for (auto& m : models())
        if (keys.empty() || std::find(keys.begin(), keys.end(), m.key) != keys.end()) run(m, root, outRoot, rdir, build);
    for (auto& k : keys) {
        bool known = false;
        for (auto& m : models()) known |= m.key == k;
        if (!known) fail("unknown model %s", k.c_str());
    }
    return 0;
}
