// Builds the Humanoids' robot dog (Vectorpoint vs Humanoids) from models/characters/robots/robot_dog.
//
//     build\tools\dogbuild.exe [--render <dir>] [--out <dir>]
//
// The source is one static mesh (a four-legged robot with a rifle turret on its back) with one PBR texture set. The
// game moves it as rigid parts, so this splits it into a body, the turret (its post, turning about a vertical axis),
// the gun (pitching where it meets the post) and each leg's thigh and shin (the foot rides on the shin), and writes
// models/characters/soldiers/robot_dog/robot_dog.gltf with one mesh per part, named dog_<part>, plus the colour,
// normal and occlusion / roughness / metal maps beside it (robot_dog_b / _n / _orm.png).
//
// The game reads mesh vertices as they are (no node transforms), so the parts are written in the dog's own space:
// centred on its body, feet on y = 0, facing +z, scaled to SCALE of the source. The joint pivots the game turns the
// parts about are printed at the end (they are the kDog* constants in scene.cpp); with --render it also draws the parts
// in colours, standing and with the legs bent about those pivots (a check that the pivots sit in the joints).
#include "common/gltf.h"
#include "common/image.h"
#include "common/raster.h"
#include "common/toolkit.h"

#include <functional>
#include <set>
#include <unordered_map>

using namespace tk;

namespace {

const double SCALE = 0.85;  // the source is about 1.4 m long; the game's dog is a little smaller
const int TEX = 2048;

// Joints in source space (Blender's frame: metres; x right, y forward, z up). Legs sit at x = +-LEG_X; each leg's hip
// turns on its motor at the body's side, its knee points back, its foot is a ring under the hip.
const double LEG_X = 0.252;
struct Leg { char name; double hy, ky, fy; };
const Leg LEGS[] = {{'f', 0.513, 0.142, 0.555}, {'r', -0.273, -0.644, -0.231}};
const double HIP_Z = 0.512, KNEE_Z = 0.296;
const double TURRET[2] = {0.009, 0.218};  // x, y of the turret's vertical axis
const double GUN_Z = 0.870;               // where the gun pitches on the post
const double MUZZLE[2] = {0.635, 0.909};  // y, z of the gun's front end

void log(const std::string& s) {
    std::printf("[dogbuild] %s\n", s.c_str());
    std::fflush(stdout);
}

double segDist(double px, double py, double ax, double ay, double bx, double by) {
    const double abx = bx - ax, aby = by - ay;
    const double t = std::clamp(((px - ax) * abx + (py - ay) * aby) / (abx * abx + aby * aby), 0.0, 1.0);
    return std::hypot(px - (ax + abx * t), py - (ay + aby * t));
}

// Part name of a loose piece from its centre and bounds (source space).
std::string classify(V3 c, V3 lo, V3 hi) {
    const double x = c.x, y = c.y, z = c.z;
    if (z >= 0.84 && -0.13 < y && y < 0.65 && std::fabs(x) < 0.07) return "gun";
    if (0.70 <= z && z < 0.84 && -0.12 < x && x < 0.09 && 0.03 < y && y < 0.30) return "turret";
    if (std::min(std::fabs(lo.x), std::fabs(hi.x)) > 0.19 && lo.x * hi.x > 0 && z < 0.58) {
        const char side = x > 0 ? 'l' : 'r';
        const Leg& L = y > -0.05 ? LEGS[0] : LEGS[1];
        const double dThigh = segDist(y, z, L.hy, HIP_Z, L.ky, KNEE_Z);
        const double dShin = segDist(y, z, L.ky, KNEE_Z, L.fy, 0.038);
        return std::string(dThigh < dShin ? "thigh_" : "shin_") + L.name + side;
    }
    return "body";
}

struct Mesh {
    std::vector<V3> pos, nrm;           // Blender frame
    std::vector<std::array<double, 2>> uv;  // glTF convention
    std::vector<std::array<uint32_t, 3>> tris;
};

struct Part { std::string name; std::vector<V3> pos, nrm; std::vector<std::array<double, 2>> uv; std::vector<uint32_t> idx; };

M4 translate(V3 t) {
    M4 m;
    m.at(0, 3) = t.x, m.at(1, 3) = t.y, m.at(2, 3) = t.z;
    return m;
}
M4 rotate(double deg, char axis) {
    const double a = deg * kPi / 180, c = std::cos(a), s = std::sin(a);
    M4 m;
    if (axis == 'X') m.at(1, 1) = c, m.at(1, 2) = -s, m.at(2, 1) = s, m.at(2, 2) = c;
    else m.at(0, 0) = c, m.at(0, 1) = -s, m.at(1, 0) = s, m.at(1, 1) = c;
    return m;
}

// Parts in colours, standing and with every leg bent about its pivots (Blender's frame, after the export turn).
void check(const std::vector<Part>& parts, const std::function<V3(double, double, double)>& g, const fs::path& dir) {
    const double pal[4][3] = {{0.1, 0.4, 0.9}, {0.1, 0.8, 0.3}, {0.7, 0.2, 0.8}, {0.1, 0.8, 0.8}};
    const char* legs[4] = {"fl", "fr", "rl", "rr"};
    auto colour = [&](const std::string& n) -> std::array<float, 3> {
        if (n == "body") return {0.5f, 0.5f, 0.5f};
        if (n == "turret") return {0.9f, 0.6f, 0.1f};
        if (n == "gun") return {0.9f, 0.2f, 0.1f};
        const std::string l = n.substr(n.size() - 2);
        int k = 0;
        while (l != legs[k]) ++k;
        const bool shin = startsWith(n, "shin");
        return {(float)(shin ? 0.5 + 0.5 * pal[k][0] : pal[k][0]), (float)(shin ? 0.5 + 0.5 * pal[k][1] : pal[k][1]),
                (float)(shin ? 0.5 + 0.5 * pal[k][2] : pal[k][2])};
    };
    auto b = [](V3 p) { return V3{p.x, -p.z, p.y}; };  // game -> Blender after the exporter's turn
    std::map<std::string, M4> pose;
    auto shot = [&](const std::string& name) {
        std::vector<RTri> tris;
        for (auto& p : parts) {
            const M4 m = pose.count(p.name) ? pose[p.name] : M4{};
            for (size_t t = 0; t < p.idx.size(); t += 3) {
                RTri r;
                for (int k = 0; k < 3; ++k) r.p[k] = transformPoint(m, b(p.pos[p.idx[t + k]]));
                r.color = colour(p.name);
                tris.push_back(r);
            }
        }
        struct View { const char* name; V3 loc, rot; } views[2] = {{"side", {4, 0, 0.45}, {90, 0, 90}}, {"three", {3, -3, 2.2}, {65, 0, 45}}};
        for (auto& v : views) {
            RCamera cam;
            cam.location = v.loc;
            cam.rotationDeg = v.rot;
            cam.orthoScale = 1.5;
            cam.width = 800;
            cam.height = 560;
            savePng(pathStr(dir / ("dog_" + name + "_" + v.name + ".png")), render(tris, cam), 3);
        }
    };
    shot("rest");
    for (const Leg& L : LEGS)
        for (char side : {'l', 'r'}) {
            const double sx = side == 'l' ? LEG_X : -LEG_X;
            const V3 hip = b(g(sx, L.hy, HIP_Z)), knee = b(g(sx, L.ky, KNEE_Z));
            const M4 th = translate(hip) * rotate(25, 'X') * translate(-hip);
            const V3 knee2 = transformPoint(th, knee);
            const M4 sh = translate(knee2) * rotate(-35, 'X') * translate(-knee2) * th;
            pose[std::string("thigh_") + L.name + side] = th;
            pose[std::string("shin_") + L.name + side] = sh;
        }
    const V3 tur = b(g(TURRET[0], TURRET[1], 0.0));
    pose["turret"] = translate(tur) * rotate(40, 'Z') * translate(-tur);
    const V3 piv = b(g(TURRET[0], TURRET[1], GUN_Z));
    pose["gun"] = pose["turret"] * translate(piv) * rotate(-15, 'X') * translate(-piv);
    shot("bent");
    log("check renders in " + pathStr(dir));
}

}  // namespace

int main(int argc, char** argv) {
    const fs::path root = projectRoot();
    const fs::path src = root / "models" / "characters" / "robots" / "robot_dog";
    const fs::path out = u8path(argValue(argc, argv, "--out", pathStr(root / "models" / "characters" / "soldiers" / "robot_dog").c_str()));
    const char* renderDir = argValue(argc, argv, "--render");

    // The source mesh in Blender's frame (glTF (x, y, z) -> (x, -z, y)), its transforms applied.
    const GltfFile f = GltfFile::load(pathStr(src / "source" / "jixiegounologo.glb"));
    const auto world = f.worldMatrices();
    int node = -1;
    std::function<void(int)> visit = [&](int i) {
        if (node < 0 && f.j["nodes"][i].has("mesh")) node = i;
        for (auto& c : f.j["nodes"][i]["children"].a) visit((int)c.integer());
    };
    for (auto& r : f.j["scenes"][(size_t)f.j["scene"].integer(0)]["nodes"].a) visit((int)r.integer());
    if (node < 0) fail("no mesh in the robot dog source");
    Mesh me;
    {
        M4 toB;
        toB.at(1, 1) = 0, toB.at(1, 2) = -1, toB.at(2, 1) = 1, toB.at(2, 2) = 0;
        const M4 mw = toB * world[node], nm = transpose(inverse(mw));
        for (auto& prim : f.j["meshes"][f.j["nodes"][node]["mesh"].integer()]["primitives"].a) {
            const Json& at = prim["attributes"];
            const auto p = f.read((int)at["POSITION"].integer());
            const auto n = at.has("NORMAL") ? f.read((int)at["NORMAL"].integer()) : std::vector<double>();
            const auto t = at.has("TEXCOORD_0") ? f.read((int)at["TEXCOORD_0"].integer()) : std::vector<double>();
            auto idx = prim.has("indices") ? f.readIndices((int)prim["indices"].integer()) : std::vector<uint32_t>();
            if (idx.empty())
                for (uint32_t k = 0; k < p.size() / 3; ++k) idx.push_back(k);
            // Only the vertices the primitive uses, in index order (as the importer keeps them).
            std::vector<uint32_t> used(idx);
            std::sort(used.begin(), used.end());
            used.erase(std::unique(used.begin(), used.end()), used.end());
            std::unordered_map<uint32_t, uint32_t> remap;
            const uint32_t base = (uint32_t)me.pos.size();
            for (uint32_t u : used) {
                remap[u] = (uint32_t)me.pos.size();
                me.pos.push_back(transformPoint(mw, {p[u * 3], p[u * 3 + 1], p[u * 3 + 2]}));
                me.nrm.push_back(n.empty() ? V3{0, 0, 1} : normalized(transformDir(nm, {n[u * 3], n[u * 3 + 1], n[u * 3 + 2]})));
                me.uv.push_back(t.empty() ? std::array<double, 2>{0, 0} : std::array<double, 2>{t[u * 2], t[u * 2 + 1]});
            }
            (void)base;
            for (size_t k = 0; k + 2 < idx.size(); k += 3) me.tris.push_back({remap[idx[k]], remap[idx[k + 1]], remap[idx[k + 2]]});
        }
    }

    // Loose pieces from a welded copy (the source splits every vertex along its UV seams): vertices within 0.1 mm
    // merge, then pieces are what the triangles' edges connect.
    const size_t nv = me.pos.size();
    std::vector<uint32_t> weld(nv);
    {
        const double eps = 1e-4;
        std::unordered_map<uint64_t, std::vector<uint32_t>> grid;
        auto cellOf = [&](double v) { return (int64_t)std::floor(v / eps); };
        auto key = [](int64_t x, int64_t y, int64_t z) { return ((uint64_t)(x & 0x1FFFFF) << 42) | ((uint64_t)(y & 0x1FFFFF) << 21) | (uint64_t)(z & 0x1FFFFF); };
        for (uint32_t i = 0; i < nv; ++i) {
            const V3 p = me.pos[i];
            const int64_t cx = cellOf(p.x), cy = cellOf(p.y), cz = cellOf(p.z);
            uint32_t found = i;
            for (int dx = -1; dx <= 1 && found == i; ++dx)
                for (int dy = -1; dy <= 1 && found == i; ++dy)
                    for (int dz = -1; dz <= 1 && found == i; ++dz) {
                        auto it = grid.find(key(cx + dx, cy + dy, cz + dz));
                        if (it == grid.end()) continue;
                        for (uint32_t j : it->second)
                            if (norm(me.pos[j] - p) <= eps) {
                                found = weld[j];
                                break;
                            }
                    }
            weld[i] = found;
            if (found == i) grid[key(cx, cy, cz)].push_back(i);
        }
    }
    std::vector<uint32_t> par(nv);
    std::iota(par.begin(), par.end(), 0u);
    std::function<uint32_t(uint32_t)> find = [&](uint32_t i) {
        while (par[i] != i) i = par[i] = par[par[i]];
        return i;
    };
    for (auto& t : me.tris)
        for (int k = 0; k < 3; ++k) {
            const uint32_t a = find(weld[t[k]]), b = find(weld[t[(k + 1) % 3]]);
            if (a != b) par[a] = b;
        }
    // Each piece classified from its welded vertices (each merged spot once).
    struct Acc { V3 sum, lo{1e30, 1e30, 1e30}, hi{-1e30, -1e30, -1e30}; size_t n = 0; };
    std::map<uint32_t, Acc> pieces;
    for (uint32_t i = 0; i < nv; ++i) {
        if (weld[i] != i) continue;
        Acc& a = pieces[find(i)];
        a.sum += me.pos[i];
        a.lo = vmin(a.lo, me.pos[i]);
        a.hi = vmax(a.hi, me.pos[i]);
        ++a.n;
    }
    std::map<uint32_t, std::string> partOfRoot;
    for (auto& [r, a] : pieces) partOfRoot[r] = classify(a.sum / (double)a.n, a.lo, a.hi);
    std::vector<std::string> vpart(nv);
    for (uint32_t i = 0; i < nv; ++i) vpart[i] = partOfRoot[find(weld[i])];
    std::set<std::string> names(vpart.begin(), vpart.end());
    {
        std::string s;
        for (auto& n : names) s += format("%s'%s': %zu", s.empty() ? "" : ", ", n.c_str(), (size_t)std::count(vpart.begin(), vpart.end(), n));
        log("parts {" + s + "}");
    }

    // Dog space: facing +z, centred, feet on the floor, scaled. Blender (x, y, z) turned half round Z, lifted by
    // -zmin and scaled, then written y up: (0.85 (-x), 0.85 (z - zmin), 0.85 y).
    double zmin = 1e30;
    for (auto& t : me.tris)
        for (uint32_t v : t) zmin = std::min(zmin, me.pos[v].z);
    auto toGame = [&](V3 p) { return V3{-p.x * SCALE, (p.z - zmin) * SCALE, p.y * SCALE}; };
    std::vector<Part> parts;
    for (const std::string& n : names) {
        Part p;
        p.name = n;
        // Faces go by their first vertex; the part keeps its vertices in their original order.
        std::vector<int64_t> local(nv, -1);
        std::vector<char> used(nv, 0);
        std::vector<std::array<uint32_t, 3>> faces;
        for (auto& t : me.tris)
            if (vpart[t[0]] == n) {
                faces.push_back(t);
                for (uint32_t v : t) used[v] = 1;
            }
        for (uint32_t v = 0; v < nv; ++v) {
            if (!used[v]) continue;
            local[v] = (int64_t)p.pos.size();
            p.pos.push_back(toGame(me.pos[v]));
            const V3 nn = me.nrm[v];
            p.nrm.push_back({-nn.x, nn.z, nn.y});
            p.uv.push_back(me.uv[v]);
        }
        for (auto& t : faces)
            for (uint32_t v : t) p.idx.push_back((uint32_t)local[v]);
        parts.push_back(std::move(p));
    }

    // The texture maps at TEX px.
    fs::create_directories(out);
    for (const char* file : {"T_jixiegou_B_2.png", "T_jixiegou_ORM_3.png", "T_jixiegou_N_1.png"}) {
        Image img = loadImage(pathStr(src / "textures" / file));
        if (img.w > TEX) img = resizeBox(img, TEX, TEX);
        std::string tag = file;
        tag = lower(tag.substr(11, tag.find('_', 11) - 11));  // B, ORM, N
        bool opaque = true;
        for (size_t k = 3; k < img.px.size(); k += 4) opaque &= img.px[k] == 255;
        savePng(pathStr(out / ("robot_dog_" + tag + ".png")), img, opaque ? 3 : 4);
    }

    // One mesh per part, all with the one material (the game finds the maps beside the model).
    GltfWriter W;
    Json nodes = Json::array(), meshes = Json::array(), sceneNodes = Json::array();
    size_t tris = 0;
    for (auto& p : parts) {
        std::vector<float> pos, nrm, uv;
        for (size_t i = 0; i < p.pos.size(); ++i) {
            pos.insert(pos.end(), {(float)p.pos[i].x, (float)p.pos[i].y, (float)p.pos[i].z});
            nrm.insert(nrm.end(), {(float)p.nrm[i].x, (float)p.nrm[i].y, (float)p.nrm[i].z});
            uv.insert(uv.end(), {(float)p.uv[i][0], (float)p.uv[i][1]});
        }
        Json at = Json::object();
        at["POSITION"] = W.addFloats(pos, 3, "VEC3", 34962, true);
        at["NORMAL"] = W.addFloats(nrm, 3, "VEC3", 34962);
        at["TEXCOORD_0"] = W.addFloats(uv, 2, "VEC2", 34962);
        Json pr = Json::object();
        pr["attributes"] = at;
        if (p.pos.size() < 65536) {
            std::vector<uint16_t> i16(p.idx.begin(), p.idx.end());
            pr["indices"] = W.add(i16.data(), i16.size(), 1, 5123, "SCALAR", 34963);
        } else {
            pr["indices"] = W.add(p.idx.data(), p.idx.size(), 1, 5125, "SCALAR", 34963);
        }
        pr["material"] = 0;
        Json m = Json::object();
        m["name"] = "dog_" + p.name;
        m["primitives"].push(pr);
        Json n = Json::object();
        n["mesh"] = (int)meshes.size();
        n["name"] = "dog_" + p.name;
        sceneNodes.push((int)nodes.size());
        nodes.push(n);
        meshes.push(m);
        tris += p.idx.size() / 3;
    }
    Json gl = Json::object();
    gl["asset"]["generator"] = "Vectorpoint tools/dogbuild.cpp";
    gl["asset"]["version"] = "2.0";
    gl["scene"] = 0;
    {
        Json sc = Json::object();
        sc["name"] = "Scene";
        sc["nodes"] = sceneNodes;
        gl["scenes"].push(sc);
    }
    gl["nodes"] = nodes;
    {
        Json m = Json::object();
        m["doubleSided"] = true;
        m["name"] = "robot_dog";
        Json bc = Json::array();
        for (double c : {0.800000011920929, 0.800000011920929, 0.800000011920929, 1.0}) bc.push(c);
        m["pbrMetallicRoughness"]["baseColorFactor"] = bc;
        gl["materials"].push(m);
    }
    gl["meshes"] = meshes;
    gl["accessors"] = W.accessors;
    gl["bufferViews"] = W.views;
    {
        Json b = Json::object();
        b["byteLength"] = W.bin.size();
        b["uri"] = "robot_dog.bin";
        gl["buffers"].push(b);
    }
    writeBytes(out / "robot_dog.bin", W.bin);
    writeText(out / "robot_dog.gltf", gl.dump(1));
    log(format("exported %s %zu triangles", pathStr(out / "robot_dog.gltf").c_str(), tris));

    // Pivots in game space (x = -source x, y up, z = source y): what scene.cpp turns the parts about.
    auto g = [&](double x, double y, double z) { return V3{-x * SCALE, (z - zmin) * SCALE, y * SCALE}; };
    log(format("kDogLegX %.4f", LEG_X * SCALE));
    for (const Leg& L : LEGS)
        log(format("leg %c hip (y %.4f z %.4f) knee (y %.4f z %.4f) foot (y %.4f z %.4f)", L.name, g(0, L.hy, HIP_Z).y, g(0, L.hy, HIP_Z).z,
                   g(0, L.ky, KNEE_Z).y, g(0, L.ky, KNEE_Z).z, g(0, L.fy, zmin).y, g(0, L.fy, zmin).z));
    log(format("turret x %.4f z %.4f, gun pivot y %.4f, muzzle y %.4f z %.4f", g(TURRET[0], 0, 0).x, g(0, TURRET[1], 0).z, g(0, 0, GUN_Z).y,
               g(0, 0, MUZZLE[1]).y, g(0, MUZZLE[0], 0).z));
    if (renderDir) check(parts, g, u8path(renderDir));
    return 0;
}
