// propbuild: turns the downloaded Sketchfab models (glTF binary, see models/props/CREDITS.txt) into the level editor's
// placeable objects: models\props\<set>\<key>.gltf (+ .bin), one per building / car / tree / street prop, baked into
// metres with +Y up, standing on y = 0 and centred on its footprint (the base of a lamp post, not its arm), plus each
// set's colour textures block-compressed to DDS (BC1, or BC3 where the material is see-through) in <set>\tex\. It also
// writes models\props\catalog.txt, the list the game and the editor read (label, category, bounds, collision, lamp).
//
//   build\tools\propbuild.exe --src <folder with the .glb files> [--only <set>] [--previews <folder>]
//
// The game draws these with their colour texture only (normal and roughness maps are dropped).
#include <cctype>
#include <map>
#include <set>

#include "common/bc.h"
#include "common/gltf.h"
#include "common/image.h"
#include "common/json.h"
#include "common/raster.h"
#include "common/toolkit.h"

using namespace tk;

namespace {

// How a source file becomes objects.
struct Source {
    const char* file;      // in --src
    const char* set;       // output folder and key prefix
    const char* category;  // editor palette tab
    const char* splitNode; // split into the children of the node with this name ("" = the whole file is one object)
    const char* prefix;    // stripped from node names to make labels
    double scale;          // source units to metres (before any fit)
    double rotXDeg;        // turns a Z-up file upright
    double rotYDeg;        // turns it to face +Z (applied after rotXDeg)
    const char* collide;   // default collision: box, pole (thin upright cylinder), none
    const char* credit;    // "title by author"
};

const Source kSources[] = {
    {"downtown_buildings_set_-_low_poly_model.glb", "downtown", "Buildings", "RootNode", "Downtown_", 1.0, 0, 0, "box",
     "Downtown Buildings Set - Low Poly model, by DanielZhabotinsky"},
    {"midcity_buildings_set_-_low_poly_model.glb", "midcity", "Shops", "RootNode", "MidCity_", 1.0, 0, 0, "box",
     "Midcity Buildings Set - Low Poly model, by DanielZhabotinsky"},
    {"brownstone_building_set_-_low_poly_model.glb", "brownstone", "Townhouses", "RootNode", "Brownstone_", 1.0, 0, 0, "box",
     "Brownstone Building Set - Low poly model, by DanielZhabotinsky"},
    {"rural_buildings_set_-_low_poly_models.glb", "rural", "Houses", "RootNode", "Rural_", 1.0, 0, 0, "box",
     "Rural Buildings Set - Low Poly models, by DanielZhabotinsky"},
    {"industrial_buildings_set_-_low_poly_models.glb", "industrial", "Industrial", "RootNode", "Industrial_", 1.0, 0, 0, "box",
     "Industrial Buildings Set - Low poly models, by DanielZhabotinsky"},
    {"fairheaven_lt_80_-_low_poly_model.glb", "car_fairheaven", "Vehicles", "", "", 1.0, 0, -90, "box",
     "Fairheaven LT '80 - Low poly model, by DanielZhabotinsky"},
    {"negotiator_80_-_low_poly_model.glb", "car_negotiator", "Vehicles", "", "", 1.0, 0, -90, "box",
     "Negotiator '80 - Low poly model, by DanielZhabotinsky"},
    {"canyon_75_taxi_-_low_poly_model.glb", "car_taxi", "Vehicles", "", "", 1.0, 0, -90, "box",
     "Canyon '75 Taxi - Low poly model, by DanielZhabotinsky"},
    {"kiri_86_-_low_poly_model.glb", "car_kiri", "Vehicles", "", "", 1.0, 0, -90, "box", "Kiri '86 - Low poly model, by DanielZhabotinsky"},
    {"fairheaven_lt_80_cop_cruiser_-_low_poly_model.glb", "car_police", "Vehicles", "", "", 1.0, 0, -90, "box",
     "Fairheaven LT '80 Cop Cruiser - Low poly model, by DanielZhabotinsky"},
    {"french_delivery_van_-_low_poly_model.glb", "car_van", "Vehicles", "", "", 0.0254, 0, -90, "box",
     "French delivery van - Low poly model, by DanielZhabotinsky"},
    {"street_lamp.glb", "street_lamp", "Street", "", "", 1.0, 0, 0, "pole", "Street Lamp, by bez_glaza"},
    {"low-poly_lamp_post.glb", "lamp_post", "Street", "", "", 0.01, 0, 0, "pole", "Low-Poly Lamp Post, by Memorie"},
    {"street_and_city_props_dumpster_traffic_light.glb", "street_props", "Street", "RootNode", "", 1.0, 0, 0, "pole",
     "Street and City Props Dumpster Traffic Light, by spookyghostboo"},
    {"park_bench.glb", "park_bench", "Street", "", "", 0.01, 0, 0, "box", "Park Bench, by RBG_illustrations"},
    {"classic_shipping_container_freegameready.glb", "shipping_container", "Street", "", "", 1.0, 0, 0, "box",
     "Classic Shipping Container (Free/Gameready), by Sebastian.Hamish.Webster"},
    {"oak_trees.glb", "oak", "Nature", "RootNode", "", 1.0, 0, 0, "pole", "oak trees, by bumstrum"},
    {"trees.glb", "bare_tree", "Nature", "Null", "", 0.01, 0, 0, "pole", "Trees, by bumstrum"},
    {"train_vagon.glb", "train_boxcar", "Rail", "", "", 1.0, 90, 0, "box", "Train_vagon, by Leaf_dev"},
    {"train_vagon_platforma.glb", "train_flatcar", "Rail", "", "", 1.0, 90, 0, "box", "Train_vagon_platforma, by Leaf_dev"},
    {"railway_track_train_route_railway_parts_rail.glb", "rail_track", "Rail", "", "", 1.0, 0, 0, "none",
     "Railway track train route Railway parts rail, by ahmagh2e"},
};

// Per-object settings by set + node name (or set + "" for a whole-file object).
struct Item {
    const char* set;
    const char* node;
    const char* label;  // nullptr: from the node name
    double fit;         // > 0: scale to this size (metres) along fitAxis
    char fitAxis;       // 'h' height, 'x' X extent
    const char* collide; // nullptr: the set's
    double radius;       // pole radius (0: from the footprint)
    bool light;          // a lamp: a light at its head
    bool skip;
};

const Item kItems[] = {
    {"street_lamp", "", "Street lamp", 7.0, 'h', nullptr, 0.14, true, false},
    {"lamp_post", "", "Lamp post", 0, 0, nullptr, 0.14, true, false},
    {"park_bench", "", "Park bench", 0, 0, nullptr, 0, false, false},
    {"shipping_container", "", "Shipping container", 0, 0, nullptr, 0, false, false},
    {"car_fairheaven", "", "Sedan (Fairheaven LT)", 0, 0, nullptr, 0, false, false},
    {"car_negotiator", "", "Sedan (Negotiator)", 0, 0, nullptr, 0, false, false},
    {"car_taxi", "", "Taxi", 0, 0, nullptr, 0, false, false},
    {"car_kiri", "", "Hatchback (Kiri)", 0, 0, nullptr, 0, false, false},
    {"car_police", "", "Police car", 0, 0, nullptr, 0, false, false},
    {"car_van", "", "Delivery van", 0, 0, nullptr, 0, false, false},
    {"oak", "Treesmall", "Oak tree, small", 5.5, 'h', nullptr, 0.18, false, false},
    {"oak", "Treemedium", "Oak tree, medium", 8.0, 'h', nullptr, 0.25, false, false},
    {"oak", "treelarge", "Oak tree, large", 11.0, 'h', nullptr, 0.35, false, false},
    {"bare_tree", "tree1", "Bare tree 1", 0, 0, nullptr, 0.35, false, false},
    {"bare_tree", "tree2", "Bare tree 2", 0, 0, nullptr, 0.35, false, false},
    {"bare_tree", "tree3", "Bare tree 3", 0, 0, nullptr, 0.35, false, false},
    {"train_boxcar", "", "Boxcar", 0, 0, nullptr, 0, false, false},
    {"train_flatcar", "", "Flatcar", 0, 0, nullptr, 0, false, false},
    {"rail_track", "", "Rail track (4.5 m)", 2.6, 'x', nullptr, 0, false, false},
    {"street_props", "metal street props low poly", "Traffic signal with arm", 0, 0, nullptr, 0.16, false, false},
    {"street_props", "metal street props low poly.006", "Dumpster", 0, 0, "box", 0, false, false},
    {"street_props", "metal street props low poly.007", "Trash can", 0, 0, "pole", 0, false, false},
    {"street_props", "metal street props low poly.001", "Litter bin", 0, 0, "pole", 0, false, false},
    {"street_props", "metal street props low poly.002", "Fire hydrant (red)", 0, 0, "pole", 0.16, false, false},
    {"street_props", "metal street props low poly.003", "Fire hydrant (yellow)", 0, 0, "pole", 0.16, false, false},
    {"street_props", "metal street props low poly.005", "Stop sign", 0, 0, nullptr, 0.06, false, false},
    {"street_props", "metal street props low poly.011", "Traffic signal", 0, 0, nullptr, 0.1, false, false},
    {"street_props", "metal street props low poly.012", "Street name sign", 0, 0, nullptr, 0.06, false, false},
    {"street_props", "metal street props low poly.008", "Street light, small", 0, 0, nullptr, 0.1, true, false},
};

const Item* findItem(const std::string& set, const std::string& node) {
    for (const Item& it : kItems)
        if (set == it.set && node == it.node) return &it;
    return nullptr;
}

// "BrownstoneOffice_1" -> "Brownstone Office 1"
std::string labelFrom(std::string n, const char* prefix) {
    if (*prefix && startsWith(n, prefix)) n = n.substr(std::strlen(prefix));
    std::string out;
    for (size_t i = 0; i < n.size(); ++i) {
        char c = n[i];
        if (c == '_' || c == '.' || c == '-') {
            if (!out.empty() && out.back() != ' ') out += ' ';
            continue;
        }
        if (i > 0 && std::isupper((unsigned char)c) && std::islower((unsigned char)n[i - 1]) && !out.empty() && out.back() != ' ') out += ' ';
        out += c;
    }
    return strip(out);
}

std::string keyFrom(const std::string& set, const std::string& label) {
    std::string k = set + "_";
    for (char c : lower(label)) k += std::isalnum((unsigned char)c) ? c : '_';
    std::string out;
    for (char c : k)
        if (!(c == '_' && !out.empty() && out.back() == '_')) out += c;
    while (!out.empty() && out.back() == '_') out.pop_back();
    return out;
}

struct Vtx {
    float p[3], n[3], uv[2];
};

struct Prim {
    int material = -1;
    std::vector<Vtx> v;
    std::vector<uint32_t> idx;
};

struct Obj {
    std::string key, label, node;
    std::map<int, Prim> prims; // by source material
    V3 lo{1e30, 1e30, 1e30}, hi{-1e30, -1e30, -1e30};
    const Item* item = nullptr;
};

// The material's colour texture (metal/roughness or the older specular/glossiness) and colour factor.
int baseTexture(const GltfFile& g, int mat, double factor[4]) {
    factor[0] = factor[1] = factor[2] = factor[3] = 1.0;
    if (mat < 0) return -1;
    const Json& m = g.j["materials"][mat];
    const Json* pbr = m.find("pbrMetallicRoughness");
    const Json* sg = m["extensions"].find("KHR_materials_pbrSpecularGlossiness");
    const Json* tex = nullptr;
    const Json* fac = nullptr;
    if (pbr) {
        tex = pbr->find("baseColorTexture");
        fac = pbr->find("baseColorFactor");
    }
    if (!tex && sg) {
        tex = sg->find("diffuseTexture");
        if (!fac) fac = sg->find("diffuseFactor");
    }
    if (fac)
        for (int k = 0; k < 4 && k < (int)fac->size(); ++k) factor[k] = (*fac)[k].num(1.0);
    if (!tex) return -1;
    const int t = (int)(*tex)["index"].integer(-1);
    if (t < 0) return -1;
    return (int)g.j["textures"][t]["source"].integer(-1);
}

std::string alphaMode(const GltfFile& g, int mat) {
    if (mat < 0) return "OPAQUE";
    const Json& a = g.j["materials"][mat]["alphaMode"];
    return a.isNull() ? "OPAQUE" : a.str();
}

void collect(const GltfFile& g, const std::vector<M4>& world, const M4& fix, int node, Obj& o) {
    const Json& n = g.j["nodes"][node];
    if (n.has("mesh")) {
        const M4 W = fix * world[node];
        const M4 N = transpose(inverse(W));
        for (const Json& pr : g.j["meshes"][(int)n["mesh"].integer()]["primitives"].a) {
            if (pr["mode"].integer(4) != 4) continue;
            const Json& at = pr["attributes"];
            if (!at.has("POSITION")) continue;
            const std::vector<double> pos = g.read((int)at["POSITION"].integer());
            std::vector<double> nrm, uv;
            if (at.has("NORMAL")) nrm = g.read((int)at["NORMAL"].integer());
            if (at.has("TEXCOORD_0")) uv = g.read((int)at["TEXCOORD_0"].integer());
            std::vector<uint32_t> idx;
            const size_t nv = pos.size() / 3;
            if (pr.has("indices")) idx = g.readIndices((int)pr["indices"].integer());
            else
                for (size_t i = 0; i < nv; ++i) idx.push_back((uint32_t)i);
            const int mat = (int)pr["material"].integer(-1);
            Prim& P = o.prims[mat];
            P.material = mat;
            const uint32_t base = (uint32_t)P.v.size();
            for (size_t i = 0; i < nv; ++i) {
                Vtx v{};
                const V3 p = transformPoint(W, {pos[i * 3], pos[i * 3 + 1], pos[i * 3 + 2]});
                V3 q = nrm.size() >= pos.size() ? transformDir(N, {nrm[i * 3], nrm[i * 3 + 1], nrm[i * 3 + 2]}) : V3{0, 1, 0};
                const double ql = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z);
                if (ql > 1e-12) q = {q.x / ql, q.y / ql, q.z / ql};
                v.p[0] = (float)p.x, v.p[1] = (float)p.y, v.p[2] = (float)p.z;
                v.n[0] = (float)q.x, v.n[1] = (float)q.y, v.n[2] = (float)q.z;
                if (uv.size() >= nv * 2) v.uv[0] = (float)uv[i * 2], v.uv[1] = (float)uv[i * 2 + 1];
                P.v.push_back(v);
            }
            // A mirroring transform flips the winding.
            const double det = W.at(0, 0) * (W.at(1, 1) * W.at(2, 2) - W.at(1, 2) * W.at(2, 1)) -
                               W.at(0, 1) * (W.at(1, 0) * W.at(2, 2) - W.at(1, 2) * W.at(2, 0)) +
                               W.at(0, 2) * (W.at(1, 0) * W.at(2, 1) - W.at(1, 1) * W.at(2, 0));
            for (size_t t = 0; t + 2 < idx.size(); t += 3) {
                if (det < 0) P.idx.insert(P.idx.end(), {base + idx[t], base + idx[t + 2], base + idx[t + 1]});
                else P.idx.insert(P.idx.end(), {base + idx[t], base + idx[t + 1], base + idx[t + 2]});
            }
        }
    }
    for (const Json& c : n["children"].a) collect(g, world, fix, (int)c.integer(), o);
}

void bounds(Obj& o) {
    o.lo = {1e30, 1e30, 1e30};
    o.hi = {-1e30, -1e30, -1e30};
    for (auto& kv : o.prims)
        for (const Vtx& v : kv.second.v) {
            o.lo = {std::min(o.lo.x, (double)v.p[0]), std::min(o.lo.y, (double)v.p[1]), std::min(o.lo.z, (double)v.p[2])};
            o.hi = {std::max(o.hi.x, (double)v.p[0]), std::max(o.hi.y, (double)v.p[1]), std::max(o.hi.z, (double)v.p[2])};
        }
}

void transformObj(Obj& o, double s, V3 shift) {
    for (auto& kv : o.prims)
        for (Vtx& v : kv.second.v)
            for (int k = 0; k < 3; ++k) v.p[k] = (float)(v.p[k] * s + (k == 0 ? shift.x : k == 1 ? shift.y : shift.z));
    bounds(o);
}

// Centre of the footprint: what stands within 25 cm of the ground (a lamp's pole, a tree's trunk, a car's wheels).
void footprint(const Obj& o, double& cx, double& cz, double& rx, double& rz) {
    double lx = 1e30, hx = -1e30, lz = 1e30, hz = -1e30;
    const double top = o.lo.y + std::max(0.25, (o.hi.y - o.lo.y) * 0.04);
    for (const auto& kv : o.prims)
        for (const Vtx& v : kv.second.v)
            if (v.p[1] <= top) {
                lx = std::min(lx, (double)v.p[0]);
                hx = std::max(hx, (double)v.p[0]);
                lz = std::min(lz, (double)v.p[2]);
                hz = std::max(hz, (double)v.p[2]);
            }
    if (lx > hx) lx = o.lo.x, hx = o.hi.x, lz = o.lo.z, hz = o.hi.z;
    cx = (lx + hx) / 2, cz = (lz + hz) / 2, rx = (hx - lx) / 2, rz = (hz - lz) / 2;
}

// A lamp's head: the middle of what is in its top 60 cm.
V3 lampHead(const Obj& o) {
    double sx = 0, sy = 0, sz = 0;
    int n = 0;
    for (const auto& kv : o.prims)
        for (const Vtx& v : kv.second.v)
            if (v.p[1] >= o.hi.y - 0.6) sx += v.p[0], sy += v.p[1], sz += v.p[2], ++n;
    return n ? V3{sx / n, sy / n - 0.35, sz / n} : V3{0, o.hi.y - 0.3, 0};
}

struct Catalog {
    std::vector<std::string> lines;
};

// Flat-coloured preview of one object (each triangle the colour of its texture at its middle).
Image preview(const Obj& o, const GltfFile& g, std::map<int, Image>& thumbs) {
    std::vector<RTri> tris;
    for (const auto& kv : o.prims) {
        double fac[4];
        const int img = baseTexture(g, kv.first, fac);
        const Image* tex = nullptr;
        if (img >= 0) {
            auto it = thumbs.find(img);
            if (it == thumbs.end()) {
                Image full = g.image(img);
                it = thumbs.emplace(img, resizeBox(full, std::min(full.w, 128), std::min(full.h, 128))).first;
            }
            tex = &it->second;
        }
        const Prim& P = kv.second;
        for (size_t t = 0; t + 2 < P.idx.size(); t += 3) {
            RTri r;
            float u = 0, v = 0;
            for (int k = 0; k < 3; ++k) {
                const Vtx& q = P.v[P.idx[t + k]];
                r.p[k] = {q.p[0], -q.p[2], q.p[1]}; // to Blender's Z-up frame
                u += q.uv[0] / 3, v += q.uv[1] / 3;
            }
            std::array<float, 3> c{(float)fac[0], (float)fac[1], (float)fac[2]};
            if (tex) {
                const int x = std::clamp((int)((u - std::floor(u)) * tex->w), 0, tex->w - 1);
                const int y = std::clamp((int)((v - std::floor(v)) * tex->h), 0, tex->h - 1);
                const uint8_t* p = tex->at(x, y);
                if (p[3] < 100) continue;
                for (int k = 0; k < 3; ++k) c[k] *= std::pow(p[k] / 255.0f, 2.2f);
            }
            r.color = c;
            tris.push_back(r);
        }
    }
    RCamera cam;
    const double sz = std::max({o.hi.x - o.lo.x, o.hi.y - o.lo.y, o.hi.z - o.lo.z});
    cam.ortho = true;
    cam.orthoScale = sz * 1.5;
    cam.width = 320;
    cam.height = 240;
    const V3 c{(o.lo.x + o.hi.x) / 2, -(o.lo.z + o.hi.z) / 2, (o.lo.y + o.hi.y) / 2};
    cam.location = {c.x + sz * 2.0, c.y - sz * 2.6, c.z + sz * 1.2};
    cam.rotationDeg = {72, 0, 37.6};
    return render(tris, cam);
}

}  // namespace

int main(int argc, char** argv) {
    const fs::path root = projectRoot();
    const char* src = argValue(argc, argv, "--src");
    if (!src) fail("usage: propbuild --src <folder with the downloaded .glb files> [--only <set>] [--previews <folder>]");
    const char* only = argValue(argc, argv, "--only");
    const char* previews = argValue(argc, argv, "--previews");
    const fs::path outRoot = root / "models" / "props";
    std::vector<std::string> catalog;
    // Keep other sets' catalogue lines when rebuilding one.
    if (only && fs::exists(outRoot / "catalog.txt")) {
        for (const std::string& line : [&] {
                 std::vector<std::string> v;
                 std::string t = readText(outRoot / "catalog.txt"), cur;
                 for (char c : t) {
                     if (c == '\n') v.push_back(cur), cur.clear();
                     else if (c != '\r') cur += c;
                 }
                 if (!cur.empty()) v.push_back(cur);
                 return v;
             }()) {
            if (line.empty() || line[0] == '#') continue;
            const size_t a = line.find('|'), b = line.find('|', a + 1), c = line.find('|', b + 1), e = line.find('|', c + 1);
            const std::string path = strip(line.substr(c + 1, e - c - 1)); // the fourth column
            if (path.find(std::string("props\\") + only + "\\") != 0) catalog.push_back(line);
        }
    }
    std::vector<std::string> credits;
    int objects = 0;
    for (const Source& S : kSources) {
        credits.push_back(S.credit);
        if (only && std::string(only) != S.set) continue;
        const fs::path file = fs::path(src) / S.file;
        if (!fs::exists(file)) {
            std::printf("  %-20s MISSING %s\n", S.set, S.file);
            continue;
        }
        const GltfFile g = GltfFile::load(pathStr(file));
        const std::vector<M4> world = g.worldMatrices();
        M4 fix = trs({0, 0, 0}, Q4{}, {S.scale, S.scale, S.scale});
        if (S.rotXDeg != 0) {
            const double a = S.rotXDeg * kPi / 180.0;
            fix = trs({0, 0, 0}, Q4{std::sin(a / 2), 0, 0, std::cos(a / 2)}, {1, 1, 1}) * fix;
        }
        if (S.rotYDeg != 0) {
            const double a = S.rotYDeg * kPi / 180.0;
            fix = trs({0, 0, 0}, Q4{0, std::sin(a / 2), 0, std::cos(a / 2)}, {1, 1, 1}) * fix;
        }
        // The objects: children of the split node, or the whole scene.
        std::vector<std::pair<std::string, std::vector<int>>> groups;
        if (*S.splitNode) {
            for (size_t i = 0; i < g.j["nodes"].size(); ++i)
                if (g.j["nodes"][i]["name"].str() == S.splitNode) {
                    for (const Json& c : g.j["nodes"][i]["children"].a) {
                        const int ci = (int)c.integer();
                        groups.push_back({g.j["nodes"][ci]["name"].str(), {ci}});
                    }
                    break;
                }
        } else {
            std::vector<int> roots;
            for (const Json& r : g.j["scenes"][(int)g.j["scene"].integer(0)]["nodes"].a) roots.push_back((int)r.integer());
            groups.push_back({"", roots});
        }
        const fs::path outDir = outRoot / S.set;
        fs::create_directories(outDir / "tex");
        std::map<int, std::string> texFiles; // source image -> file name in tex\ (written once per set)
        std::map<int, Image> thumbs;
        std::vector<Image> sheet;
        for (auto& [nodeName, nodes] : groups) {
            const Item* it = findItem(S.set, nodeName);
            if (it && it->skip) continue;
            Obj o;
            o.node = nodeName;
            o.item = it;
            for (int nd : nodes) collect(g, world, fix, nd, o);
            size_t tris = 0;
            for (auto& kv : o.prims) tris += kv.second.idx.size() / 3;
            if (tris == 0) continue;
            bounds(o);
            double s = 1.0;
            if (it && it->fit > 0) s = it->fit / std::max(1e-6, it->fitAxis == 'x' ? o.hi.x - o.lo.x : o.hi.y - o.lo.y);
            transformObj(o, s, {0, 0, 0});
            double cx, cz, rx, rz;
            footprint(o, cx, cz, rx, rz);
            transformObj(o, 1.0, {-cx, -o.lo.y, -cz});
            o.label = it && it->label ? it->label : labelFrom(nodeName.empty() ? S.set : nodeName, S.prefix);
            o.key = nodeName.empty() ? std::string(S.set) : keyFrom(S.set, it && it->label ? std::string(it->label) : labelFrom(nodeName, S.prefix));
            // Textures used by this object, compressed once per set.
            for (auto& kv : o.prims) {
                double fac[4];
                const int img = baseTexture(g, kv.first, fac);
                if (img < 0 || texFiles.count(img)) continue;
                Image im = g.image(img);
                // 2K for what is seen up close; car interiors, tyres, plates and badges at 1K.
                const std::string mname = lower(kv.first >= 0 ? g.j["materials"][kv.first]["name"].str() : std::string());
                int maxDim = 2048;
                for (const char* small : {"interior", "tire", "tyre", "badge", "plate", "bottom", "misc"})
                    if (mname.find(small) != std::string::npos) maxDim = 1024;
                if (im.w > maxDim || im.h > maxDim) {
                    const double k = (double)maxDim / std::max(im.w, im.h);
                    im = resizeBox(im, std::max(4, (int)std::lround(im.w * k)), std::max(4, (int)std::lround(im.h * k)));
                }
                bool alpha = false;
                for (size_t i = 3; i < im.px.size() && !alpha; i += 4) alpha = im.px[i] < 250;
                const std::string name = format("%s_%d.dds", S.set, img);
                writeCompressedDds(pathStr(outDir / "tex" / name), im, alpha);
                texFiles[img] = name;
            }
            // glTF: one mesh, a primitive per material.
            GltfWriter w;
            Json mats = Json::array(), texs = Json::array(), imgs = Json::array(), prims = Json::array();
            std::map<int, int> imgIndex;
            for (auto& kv : o.prims) {
                Prim& P = kv.second;
                std::vector<float> pos, nrm, uv;
                for (const Vtx& v : P.v) {
                    pos.insert(pos.end(), v.p, v.p + 3);
                    nrm.insert(nrm.end(), v.n, v.n + 3);
                    uv.insert(uv.end(), v.uv, v.uv + 2);
                }
                Json prim = Json::object();
                Json at = Json::object();
                at["POSITION"] = w.addFloats(pos, 3, "VEC3", 34962, true);
                at["NORMAL"] = w.addFloats(nrm, 3, "VEC3");
                at["TEXCOORD_0"] = w.addFloats(uv, 2, "VEC2");
                prim["attributes"] = at;
                prim["indices"] = w.add(P.idx.data(), P.idx.size(), 1, 5125, "SCALAR", 34963);
                double fac[4];
                const int img = baseTexture(g, kv.first, fac);
                Json m = Json::object();
                m["name"] = kv.first >= 0 ? g.j["materials"][kv.first]["name"].str() : std::string("default");
                Json pbr = Json::object();
                Json bcf = Json::array();
                for (int k = 0; k < 4; ++k) bcf.push(pyRound(fac[k], 4));
                pbr["baseColorFactor"] = bcf;
                if (img >= 0) {
                    if (!imgIndex.count(img)) {
                        imgIndex[img] = (int)imgs.size();
                        Json ij = Json::object();
                        ij["uri"] = "tex/" + texFiles[img];
                        imgs.push(ij);
                        Json tj = Json::object();
                        tj["source"] = imgIndex[img];
                        texs.push(tj);
                    }
                    Json bt = Json::object();
                    bt["index"] = imgIndex[img];
                    pbr["baseColorTexture"] = bt;
                }
                pbr["metallicFactor"] = 0;
                m["pbrMetallicRoughness"] = pbr;
                const std::string am = alphaMode(g, kv.first);
                if (am != "OPAQUE") m["alphaMode"] = am;
                if (am == "MASK") m["alphaCutoff"] = 0.5;
                m["doubleSided"] = true;
                prim["material"] = (int)mats.size();
                mats.push(m);
                prims.push(prim);
            }
            Json doc = Json::object();
            Json asset = Json::object();
            asset["version"] = "2.0";
            asset["generator"] = "Vectorpoint tools/propbuild.cpp";
            doc["asset"] = asset;
            doc["scene"] = 0;
            Json scene = Json::object(), sn = Json::array();
            sn.push(0);
            scene["nodes"] = sn;
            Json scenes = Json::array();
            scenes.push(scene);
            doc["scenes"] = scenes;
            Json node = Json::object();
            node["name"] = o.key;
            node["mesh"] = 0;
            Json nodesJ = Json::array();
            nodesJ.push(node);
            doc["nodes"] = nodesJ;
            Json mesh = Json::object();
            mesh["name"] = o.key;
            mesh["primitives"] = prims;
            Json meshes = Json::array();
            meshes.push(mesh);
            doc["meshes"] = meshes;
            doc["materials"] = mats;
            if (texs.size()) {
                doc["textures"] = texs;
                doc["images"] = imgs;
            }
            Json buf = Json::object();
            buf["byteLength"] = w.bin.size();
            buf["uri"] = o.key + ".bin";
            Json bufs = Json::array();
            bufs.push(buf);
            doc["buffers"] = bufs;
            doc["bufferViews"] = w.views;
            doc["accessors"] = w.accessors;
            writeText(outDir / (o.key + ".gltf"), doc.dump(1) + "\n");
            writeBytes(outDir / (o.key + ".bin"), w.bin);
            // Catalogue line.
            std::string collide = it && it->collide ? it->collide : S.collide;
            if (collide == "pole") {
                double r = it && it->radius > 0 ? it->radius : std::clamp(std::min(rx, rz) * 0.9, 0.06, 0.6);
                collide = format("pole %.2f", r);
            }
            std::string light = "-";
            if (it && it->light) {
                const V3 h = lampHead(o);
                light = format("%.2f %.2f %.2f", h.x, h.y, h.z);
            }
            catalog.push_back(format("%s | %s | %s | props\\%s\\%s.gltf | %.2f %.2f %.2f %.2f %.2f %.2f | %s | %s | %zu", o.key.c_str(),
                                     o.label.c_str(), S.category, S.set, o.key.c_str(), o.lo.x, o.lo.y, o.lo.z, o.hi.x, o.hi.y, o.hi.z,
                                     collide.c_str(), light.c_str(), tris));
            std::printf("  %-44s %-26s %6.1f x %5.1f x %6.1f m  %6zu tris\n", o.key.c_str(), o.label.c_str(), o.hi.x - o.lo.x, o.hi.y - o.lo.y,
                        o.hi.z - o.lo.z, tris);
            if (previews) sheet.push_back(preview(o, g, thumbs));
            ++objects;
        }
        if (previews && !sheet.empty()) {
            const int cols = 6, rows = ((int)sheet.size() + cols - 1) / cols;
            Image big;
            big.w = 320 * cols;
            big.h = 240 * rows;
            big.px.assign((size_t)big.w * big.h * 4, 40);
            for (size_t i = 0; i < sheet.size(); ++i)
                for (int y = 0; y < 240; ++y)
                    for (int x = 0; x < 320; ++x) std::memcpy(big.at((int)(i % cols) * 320 + x, (int)(i / cols) * 240 + y), sheet[i].at(x, y), 4);
            savePng(pathStr(fs::path(previews) / (std::string(S.set) + ".png")), big, 3);
        }
    }
    std::string cat = "# The level editor's placeable objects (written by tools/propbuild.cpp; credits in CREDITS.txt).\n"
                      "# key | label | category | model (models\\ relative) | bounds minX minY minZ maxX maxY maxZ (metres, y up, "
                      "facing +z) | collision: box, pole <radius>, none | lamp light position or - | triangles\n";
    for (const std::string& l : catalog) cat += l + "\n";
    writeText(outRoot / "catalog.txt", cat);
    std::printf("propbuild: %d objects, catalogue of %zu\n", objects, catalog.size());
    return 0;
}
