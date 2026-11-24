// Turns a map model (models/maps/<key>/source) into a playable level: the model for the renderer and a .lvl of
// collision boxes, lights, spawns and bomb sites for the game.
//
//     build\tools\mapbuild.exe [key] [--plan] [--out-level <file>] [--out-model <dir>]
//
// 1. The model in the game's frame: models/maps/<key>/game/<key>.gltf (+ .bin + textures at most tex_max px) - x east,
//    y up with the floor at 0, z north, the whole model in the positive quadrant a metre in from the origin.
// 2. The floor plan: the model's surfaces are sliced at several heights and the walkable space is flood-filled from a
//    point inside; what the fill cannot reach is solid. A spot solid at every height is wall (a box up to the ceiling);
//    one solid only low down is furniture (a box up to its height). Neighbouring cells of a kind merge into boxes.
//    Solid further than a metre from the walkable space (the outside of the outer walls) gets no boxes.
// 3. Lights at the model's ceiling lamps, a ceiling slab over everything (the bake then sees a closed interior), and
//    the spawns and bomb sites from the map's entry below (each spawn checked for room round it).
// Writes levels/<key>.lvl with a `model` line: the game draws the model and plays on the boxes (collision, bots, the
// light bake for the players' lighting). `--plan` also writes models/maps/<key>/game/_plan.png (walls dark, furniture
// by height, walkable light, spawns and sites marked).
#include "common/gltf.h"
#include "common/image.h"
#include "common/json.h"
#include "common/toolkit.h"

#include <deque>
#include <functional>

using namespace tk;

namespace {

struct Station { double x, z, yaw; };
struct MapCfg {
    std::string key, source;
    double floor = 0, ceiling = 2.7;
    int texMax = 2048;
    double seedX = 0, seedZ = 0;
    std::vector<std::string> lamps;
    double lightColor[3] = {1, 1, 1}, lightIntensity = 1, lightRange = 5;
    std::string ground, wall;
    double spawnsT[4] = {}, spawnsTYaw = 0, spawnsCT[4] = {}, spawnsCTYaw = 0;
    double siteA[3] = {}, siteB[3] = {};
    std::vector<Station> stations;
    bool hasFlag = false, hasExtract = false;
    double flag[2] = {}, extract[3] = {};
};

std::vector<MapCfg> maps() {
    // The backrooms: yellow wallpapered rooms, damp carpet and buzzing ceiling panels (a free model, lighting baked
    // into its textures). Rooms about 52 x 19 m in all with a 24 m corridor and a side room off the east end;
    // ceilings 2.7 m.
    MapCfg m;
    m.key = "backrooms";
    m.source = "source/514401d.glb";
    m.floor = -0.12;
    m.ceiling = 2.66;  // lowest ceiling: 2.54 in the model
    m.texMax = 2048;
    m.seedX = 12.0;  // a point inside the walkable space (game x, z)
    m.seedZ = 11.0;
    m.lamps = {"Ceiling_Lamp"};  // materials whose clusters are the ceiling lights
    m.lightColor[0] = 1.0, m.lightColor[1] = 0.93, m.lightColor[2] = 0.74;
    m.lightIntensity = 5.0;
    m.lightRange = 7.0;
    m.ground = "floor";  // box materials (bake albedo; the model is what is seen)
    m.wall = "sandstone";
    const double sT[4] = {8.5, 4.0, 17.5, 17.5}, sCT[4] = {70.0, 9.8, 82.0, 12.7};  // x0, z0, x1, z1 (game metres)
    std::memcpy(m.spawnsT, sT, sizeof sT);
    m.spawnsTYaw = 90.0;  // facing east
    std::memcpy(m.spawnsCT, sCT, sizeof sCT);
    m.spawnsCTYaw = -90.0;  // the far end of the east corridor, facing west
    const double a[3] = {47.0, 17.0, 3.2}, b[3] = {32.0, 3.5, 3.2};  // east hall north end; the south room past the middle
    std::memcpy(m.siteA, a, sizeof a);
    std::memcpy(m.siteB, b, sizeof b);
    // Vectorpoint vs Humanoids: the robots' charging stations (x, z, facing yaw) in the order squads of 1, 2, 3, 4
    // use them (3 per member), the robots' flag in the side room off the corridor, the squad's extraction point.
    m.stations = {{50.0, 20.4, 180}, {66.0, 9.95, 0}, {77.4, 16.5, -90},   // east hall north, corridor, side room
                  {52.0, 2.0, 0},    {58.2, 17.0, -90}, {32.3, 20.4, 180}, // hall south, hall east strip, middle north
                  {81.9, 11.5, -90}, {39.6, 14.0, 90}, {45.5, 2.0, 0},     // corridor end, hall west, hall south-west
                  {44.0, 20.4, 180}, {36.0, 20.4, 180}, {54.4, 5.0, -90}}; // hall north-west, middle north-east, partition
    m.hasFlag = true;
    m.flag[0] = 75.5, m.flag[1] = 15.8;
    m.hasExtract = true;  // x, z, radius: the west room's north-west corner
    m.extract[0] = 8.5, m.extract[1] = 18.5, m.extract[2] = 3.0;
    return {m};
}

const double CELL = 0.05;
const double HEIGHTS[] = {0.15, 0.45, 0.75, 1.05, 1.35, 1.65, 1.95, 2.25};

void log(const std::string& s) {
    std::printf("[mapbuild] %s\n", s.c_str());
    std::fflush(stdout);
}

// A boolean / float grid, rows z, columns x.
template <class T> struct Grid {
    int nz = 0, nx = 0;
    std::vector<T> v;
    Grid() = default;
    Grid(int z, int x, T init = T()) : nz(z), nx(x), v((size_t)z * x, init) {}
    T& operator()(int z, int x) { return v[(size_t)z * nx + x]; }
    T operator()(int z, int x) const { return v[(size_t)z * nx + x]; }
};
using Mask = Grid<uint8_t>;

Mask notM(const Mask& m) {
    Mask o = m;
    for (auto& x : o.v) x = !x;
    return o;
}
Mask andM(const Mask& a, const Mask& b) {
    Mask o = a;
    for (size_t i = 0; i < o.v.size(); ++i) o.v[i] = a.v[i] && b.v[i];
    return o;
}
bool any(const Mask& m) { return std::find(m.v.begin(), m.v.end(), 1) != m.v.end(); }

// The triangles (game coordinates) and each one's material.
struct Tri { V3 p[3]; int mat; };

// Cells the model's surface crosses at height h.
Mask sliceMask(const std::vector<Tri>& G, double h, int nx, int nz) {
    Mask m(nz, nx, 0);
    for (const Tri& t : G) {
        int cnt = 0;
        for (auto& p : t.p) cnt += p.y > h;
        if (cnt == 0 || cnt == 3) continue;
        std::vector<V3> pts;
        for (auto [a, b] : {std::pair{0, 1}, std::pair{1, 2}, std::pair{2, 0}}) {
            const double ya = t.p[a].y, yb = t.p[b].y;
            if ((ya > h) != (yb > h)) pts.push_back(t.p[a] + (t.p[b] - t.p[a]) * ((h - ya) / (yb - ya)));
        }
        if (pts.size() < 2) continue;
        const V3 p = pts[0], q = pts[1];
        const int n = (int)std::ceil(std::hypot(q.x - p.x, q.z - p.z) / (CELL * 0.5)) + 1;
        const double step = n > 1 ? 1.0 / (n - 1) : 0.0;
        for (int i = 0; i < n; ++i) {
            const double s = i == n - 1 && n > 1 ? 1.0 : i * step;  // np.linspace(0, 1, n)
            const int xs = std::clamp((int)((p.x + (q.x - p.x) * s) / CELL), 0, nx - 1);
            const int zs = std::clamp((int)((p.z + (q.z - p.z) * s) / CELL), 0, nz - 1);
            m(zs, xs) = 1;
        }
    }
    return m;
}

Mask flood(const Mask& blocked, int sz, int sx) {
    Mask free(blocked.nz, blocked.nx, 0);
    std::deque<std::pair<int, int>> q{{sz, sx}};
    free(sz, sx) = 1;
    while (!q.empty()) {
        auto [z, x] = q.front();
        q.pop_front();
        for (auto [dz, dx] : {std::pair{1, 0}, std::pair{-1, 0}, std::pair{0, 1}, std::pair{0, -1}}) {
            const int a = z + dz, b = x + dx;
            if (a >= 0 && a < blocked.nz && b >= 0 && b < blocked.nx && !blocked(a, b) && !free(a, b)) {
                free(a, b) = 1;
                q.push_back({a, b});
            }
        }
    }
    return free;
}

// Connected regions (4-neighbour) of a mask: label image (0 = none) and sizes (sizes[0] = 0).
void components(const Mask& mask, Grid<int>& lab, std::vector<long long>& sizes) {
    lab = Grid<int>(mask.nz, mask.nx, 0);
    sizes = {0};
    for (int z0 = 0; z0 < mask.nz; ++z0)
        for (int x0 = 0; x0 < mask.nx; ++x0) {
            if (!mask(z0, x0) || lab(z0, x0)) continue;
            const int k = (int)sizes.size();
            lab(z0, x0) = k;
            std::deque<std::pair<int, int>> q{{z0, x0}};
            long long n = 0;
            while (!q.empty()) {
                auto [z, x] = q.front();
                q.pop_front();
                ++n;
                for (auto [dz, dx] : {std::pair{1, 0}, std::pair{-1, 0}, std::pair{0, 1}, std::pair{0, -1}}) {
                    const int a = z + dz, b = x + dx;
                    if (a >= 0 && a < mask.nz && b >= 0 && b < mask.nx && mask(a, b) && !lab(a, b)) {
                        lab(a, b) = k;
                        q.push_back({a, b});
                    }
                }
            }
            sizes.push_back(n);
        }
}

struct Rect { int z0, z1, x0, x1; };

// Covers a mask with the largest rectangles that fit, one after another (each the biggest left, by area), so walls
// come out as a few solid blocks rather than strips. A rectangle thinner than min_side cells is kept only when it is
// large (a genuinely thin wall); smaller ones are noise on a wall's face.
std::vector<Rect> largestRects(Mask m, int minSide) {
    std::vector<Rect> out;
    const int nz = m.nz, nx = m.nx;
    Grid<int> H(nz, nx, 0);
    while (any(m)) {
        for (int x = 0; x < nx; ++x) H(0, x) = m(0, x);
        for (int z = 1; z < nz; ++z)
            for (int x = 0; x < nx; ++x) H(z, x) = m(z, x) ? H(z - 1, x) + 1 : 0;
        long long bestA = 0;
        int bz0 = 0, bz1 = 0, bx0 = 0, bx1 = 0;
        std::vector<std::pair<int, int>> stack;
        for (int z = 0; z < nz; ++z) {
            int rowMax = 0;
            for (int x = 0; x < nx; ++x) rowMax = std::max(rowMax, H(z, x));
            if ((long long)rowMax * nx <= bestA) continue;
            stack.clear();
            for (int x = 0; x <= nx; ++x) {
                const int h = x < nx ? H(z, x) : 0;
                int start = x;
                while (!stack.empty() && stack.back().second >= h) {
                    auto [s0, sh] = stack.back();
                    stack.pop_back();
                    const long long area = (long long)sh * (x - s0);
                    if (area > bestA) bestA = area, bz0 = z - sh + 1, bz1 = z + 1, bx0 = s0, bx1 = x;
                    start = s0;
                }
                stack.push_back({start, h});
            }
        }
        if (bestA == 0) break;
        for (int z = bz0; z < bz1; ++z)
            for (int x = bx0; x < bx1; ++x) m(z, x) = 0;
        if (std::min(bz1 - bz0, bx1 - bx0) >= minSide || bestA >= 40) out.push_back({bz0, bz1, bx0, bx1});
    }
    return out;
}

// Grows a mask by r cells: a diamond (4 neighbours) or, square, a square (corners stay square).
Mask dilate(const Mask& mask, int r, bool square = false) {
    Mask out = mask;
    const int nz = mask.nz, nx = mask.nx;
    for (int it = 0; it < r; ++it) {
        Mask o = out;
        for (int z = 0; z < nz; ++z)
            for (int x = 0; x < nx; ++x) {
                if (o(z, x)) continue;
                bool v = (z > 0 && out(z - 1, x)) || (z + 1 < nz && out(z + 1, x)) || (x > 0 && out(z, x - 1)) || (x + 1 < nx && out(z, x + 1));
                if (!v && square)
                    v = (z > 0 && x > 0 && out(z - 1, x - 1)) || (z > 0 && x + 1 < nx && out(z - 1, x + 1)) ||
                        (z + 1 < nz && x > 0 && out(z + 1, x - 1)) || (z + 1 < nz && x + 1 < nx && out(z + 1, x + 1));
                o(z, x) = v;
            }
        out = std::move(o);
    }
    return out;
}

Mask erode(const Mask& mask, int r) { return notM(dilate(notM(mask), r, true)); }

// ---------------------------------------------------------------- the model in the game's frame
// Reads the GLB, bakes each mesh's world transform in with the game mapping (glTF (x, y, z) -> (x - ox, y - floor,
// -z - oz): one axis mirrored, so the faces' winding is turned back), writes the .gltf / .bin / images and returns the
// triangles for the analysis.
std::vector<Tri> exportModel(const MapCfg& cfg, const fs::path& src, const fs::path& outDir, std::vector<std::string>& names,
                             double& oxOut, double& ozOut) {
    const double margin = 1.0;
    const GltfFile f = GltfFile::load(pathStr(src));
    const Json& J = f.j;
    const auto world = f.worldMatrices();
    std::vector<int> meshNodes;  // depth first from the scene's roots (the importer's object order)
    std::function<void(int)> visit = [&](int i) {
        if (J["nodes"][i].has("mesh")) meshNodes.push_back(i);
        for (auto& c : J["nodes"][i]["children"].a) visit((int)c.integer());
    };
    for (auto& r : J["scenes"][(size_t)J["scene"].integer(0)]["nodes"].a) visit((int)r.integer());
    // World positions as Blender held them (float), in its frame: (x, -z, y).
    struct MeshData { int node; std::vector<std::vector<float>> pos, nrm; };
    std::vector<MeshData> md;
    double minBx = 1e30, minBy = 1e30;
    for (int ni : meshNodes) {
        MeshData d{ni, {}, {}};
        const M4& w = world[ni];
        const M4 nm = transpose(inverse(w));
        for (auto& prim : J["meshes"][J["nodes"][ni]["mesh"].integer()]["primitives"].a) {
            const auto p = f.read((int)prim["attributes"]["POSITION"].integer());
            std::vector<float> wp(p.size());
            for (size_t i = 0; i < p.size(); i += 3) {
                const V3 q = transformPoint(w, {p[i], p[i + 1], p[i + 2]});
                wp[i] = (float)q.x, wp[i + 1] = (float)q.y, wp[i + 2] = (float)q.z;
                minBx = std::min(minBx, (double)wp[i]);
                minBy = std::min(minBy, (double)(float)-q.z);
            }
            d.pos.push_back(wp);
            std::vector<float> wn;
            if (prim["attributes"].has("NORMAL")) {
                const auto n = f.read((int)prim["attributes"]["NORMAL"].integer());
                wn.resize(n.size());
                for (size_t i = 0; i < n.size(); i += 3) {
                    const V3 q = normalized(transformDir(nm, {n[i], n[i + 1], n[i + 2]}));
                    wn[i] = (float)q.x, wn[i + 1] = (float)q.y, wn[i + 2] = (float)-q.z;
                }
            }
            d.nrm.push_back(wn);
        }
        md.push_back(std::move(d));
    }
    const double ox = minBx - margin, oz = minBy - margin, floor = cfg.floor;
    oxOut = ox;
    ozOut = oz;

    fs::create_directories(outDir);
    GltfWriter W;
    Json nodes = Json::array(), meshes = Json::array(), sceneNodes = Json::array();
    std::vector<Tri> tris;
    for (auto& d : md) {
        const Json& node = J["nodes"][d.node];
        const Json& mesh = J["meshes"][node["mesh"].integer()];
        Json prims = Json::array();
        for (size_t pi = 0; pi < mesh["primitives"].size(); ++pi) {
            const Json& prim = mesh["primitives"][pi];
            std::vector<float>& pos = d.pos[pi];
            for (size_t i = 0; i < pos.size(); i += 3) {
                const float bx = pos[i], by = -pos[i + 2], bz = pos[i + 1];
                pos[i] = (float)(bx - ox);
                pos[i + 1] = (float)(bz - floor);
                pos[i + 2] = (float)(by - oz);
            }
            std::vector<uint32_t> idx;
            if (prim.has("indices")) idx = f.readIndices((int)prim["indices"].integer());
            else for (uint32_t k = 0; k < pos.size() / 3; ++k) idx.push_back(k);
            for (size_t t = 0; t + 2 < idx.size(); t += 3) std::swap(idx[t + 1], idx[t + 2]);
            int mat = -1;
            std::string mname = "none";
            if (prim.has("material")) {
                mat = (int)prim["material"].integer();
                mname = J["materials"][mat]["name"].str();
            }
            int nameId = (int)(std::find(names.begin(), names.end(), mname) - names.begin());
            if (nameId == (int)names.size()) names.push_back(mname);
            for (size_t t = 0; t + 2 < idx.size(); t += 3) {
                Tri tr;
                for (int k = 0; k < 3; ++k) tr.p[k] = {pos[idx[t + k] * 3], pos[idx[t + k] * 3 + 1], pos[idx[t + k] * 3 + 2]};
                // Blender's faces were reversed by turning them over at their first corner.
                std::swap(tr.p[1], tr.p[2]);
                tr.mat = nameId;
                tris.push_back(tr);
            }
            Json at = Json::object();
            at["POSITION"] = W.addFloats(pos, 3, "VEC3", 34962, true);
            if (!d.nrm[pi].empty()) at["NORMAL"] = W.addFloats(d.nrm[pi], 3, "VEC3", 34962);
            if (prim["attributes"].has("TEXCOORD_0")) {
                const auto uv = f.read((int)prim["attributes"]["TEXCOORD_0"].integer());
                std::vector<float> uvf(uv.size());
                for (size_t i = 0; i < uv.size(); ++i) uvf[i] = (float)uv[i];
                at["TEXCOORD_0"] = W.addFloats(uvf, 2, "VEC2", 34962);
            }
            Json p = Json::object();
            p["attributes"] = at;
            p["indices"] = W.add(idx.data(), idx.size(), 1, 5125, "SCALAR", 34963);
            if (mat >= 0) p["material"] = mat;
            prims.push(p);
        }
        Json m = Json::object();
        m["name"] = mesh["name"].isNull() ? node["name"] : mesh["name"];
        m["primitives"] = prims;
        Json n = Json::object();
        n["mesh"] = (int)meshes.size();
        n["name"] = node["name"];
        sceneNodes.push((int)nodes.size());
        nodes.push(n);
        meshes.push(m);
    }
    // Images: the textures packed in the model as PNG files, no larger than tex_max.
    Json images = Json::array();
    for (size_t i = 0; i < J["images"].size(); ++i) {
        const Json& im = J["images"][i];
        Image img = f.image((int)i);
        if (img.w > cfg.texMax || img.h > cfg.texMax) {
            const double s = cfg.texMax / (double)std::max(img.w, img.h);
            img = resizeBox(img, std::max(1, (int)(img.w * s)), std::max(1, (int)(img.h * s)));
        }
        const std::string name = im["name"].isNull() ? format("Image_%zu", i) : im["name"].str();
        bool opaque = true;
        for (size_t k = 3; k < img.px.size(); k += 4) opaque &= img.px[k] == 255;
        savePng(pathStr(outDir / (name + ".png")), img, opaque ? 3 : 4);
        Json o = Json::object();
        o["mimeType"] = "image/png";
        o["name"] = name;
        o["uri"] = name + ".png";
        images.push(o);
    }
    Json gl = Json::object();
    gl["asset"]["generator"] = "Vectorpoint tools/mapbuild.cpp";
    gl["asset"]["version"] = "2.0";
    if (J.has("extensionsUsed")) gl["extensionsUsed"] = J["extensionsUsed"];
    gl["scene"] = 0;
    Json sc = Json::object();
    sc["name"] = "Scene";
    sc["nodes"] = sceneNodes;
    gl["scenes"].push(sc);
    gl["nodes"] = nodes;
    gl["materials"] = J["materials"];
    gl["meshes"] = meshes;
    if (J.has("textures")) gl["textures"] = J["textures"];
    gl["images"] = images;
    gl["accessors"] = W.accessors;
    gl["bufferViews"] = W.views;
    if (J.has("samplers")) gl["samplers"] = J["samplers"];
    Json b = Json::object();
    b["byteLength"] = W.bin.size();
    b["uri"] = cfg.key + ".bin";
    gl["buffers"].push(b);
    writeBytes(outDir / (cfg.key + ".bin"), W.bin);
    writeText(outDir / (cfg.key + ".gltf"), gl.dump(1));
    log(format("exported %s: %zu meshes, %zu triangles, offset x %.3f z %.3f", pathStr(outDir / (cfg.key + ".gltf")).c_str(), md.size(),
               tris.size(), ox, oz));
    Json fr = Json::object();
    fr["ox"] = ox;
    fr["oz"] = oz;
    fr["floor"] = floor;
    // Python's json.dump spacing.
    writeText(outDir / "_frame.json", format("{\"ox\": %s, \"oz\": %s, \"floor\": %s}", pyFloat(ox).c_str(), pyFloat(oz).c_str(), pyFloat(floor).c_str()));
    return tris;
}

// ---------------------------------------------------------------- build
void build(const MapCfg& cfg, bool plan, const fs::path& root, const char* outLevel, const char* outModel) {
    const fs::path mdir = root / "models" / "maps" / cfg.key;
    const fs::path gdir = outModel ? u8path(outModel) : mdir / "game";
    std::vector<std::string> names;
    double ox, oz;
    std::vector<Tri> G = exportModel(cfg, mdir / u8path(cfg.source), gdir, names, ox, oz);
    double mx = -1e30, mz = -1e30;
    for (auto& t : G)
        for (auto& p : t.p) mx = std::max(mx, p.x), mz = std::max(mz, p.z);
    const double W = std::ceil(mx + 1.0), D = std::ceil(mz + 1.0);
    const int nx = (int)std::ceil(W / CELL), nz = (int)std::ceil(D / CELL);
    log(format("area %.1f x %.1f m, %zu triangles", W, D, G.size()));

    // Floor plan: per slice the walkable space flood-filled from the seed; a cell's solid height is the top of the
    // slices it is solid in, counting up from the floor.
    const int seedZ0 = (int)(cfg.seedZ / CELL), seedX0 = (int)(cfg.seedX / CELL);
    Grid<double> solidH(nz, nx, 0.0);
    Mask walk;
    for (int k = 0; k < 8; ++k) {
        const double h = HEIGHTS[k];
        const Mask m = dilate(sliceMask(G, h, nx, nz), 1);  // close tessellation cracks
        int sz = seedZ0, sx = seedX0;
        if (m(sz, sx)) {
            long long best = -1;
            for (int z = 0; z < nz; ++z)
                for (int x = 0; x < nx; ++x)
                    if (!m(z, x)) {
                        const long long d = (long long)(z - seedZ0) * (z - seedZ0) + (long long)(x - seedX0) * (x - seedX0);
                        if (best < 0 || d < best) best = d, sz = z, sx = x;
                    }
        }
        const Mask free = flood(m, sz, sx);
        if (k == 0) {
            walk = free;
            for (size_t i = 0; i < free.v.size(); ++i)
                if (!free.v[i]) solidH.v[i] = h + 0.15;
        } else {
            for (size_t i = 0; i < free.v.size(); ++i)
                if (!free.v[i] && solidH.v[i] >= HEIGHTS[k - 1] + 0.15 - 1e-6) solidH.v[i] = h + 0.15;
        }
    }
    const double full = HEIGHTS[7] + 0.15;
    Mask solid(nz, nx, 0);
    for (size_t i = 0; i < solid.v.size(); ++i) solid.v[i] = solidH.v[i] > 0;
    // Only what borders the walkable space (a metre's depth of wall) gets boxes.
    const Mask near = dilate(walk, (int)(1.0 / CELL), true);  // square: wall corners are not cut into steps
    solid = andM(solid, near);
    auto partial = [&](const Mask& s) {
        Mask o = s;
        for (size_t i = 0; i < o.v.size(); ++i) o.v[i] = s.v[i] && solidH.v[i] < full - 1e-6;
        return o;
    };
    // Large regions that are solid only part way up are closed-off space (behind doors, under fittings): wall.
    {
        const Mask mid = partial(solid);
        Grid<int> lab;
        std::vector<long long> sizes;
        components(mid, lab, sizes);
        for (size_t i = 0; i < mid.v.size(); ++i)
            if (mid.v[i] && sizes[lab.v[i]] * CELL * CELL > 3.0) solidH.v[i] = full;
    }
    // Specks smaller than a hand do not block anything.
    {
        Grid<int> lab;
        std::vector<long long> sizes;
        components(partial(solid), lab, sizes);
        for (size_t i = 0; i < solid.v.size(); ++i)
            if (lab.v[i] > 0 && sizes[lab.v[i]] * CELL * CELL < 0.02) solid.v[i] = 0;
    }

    struct Box { std::string kind; double a, b, c, d, e, g; };
    std::vector<Box> boxes;
    auto isWall = [&](const Mask& s) {
        Mask o = s;
        for (size_t i = 0; i < o.v.size(); ++i) o.v[i] = s.v[i] && solidH.v[i] >= full - 1e-6;
        return o;
    };
    Mask wall = isWall(solid);
    // Walls as solid blocks: a 25 cm closing fills the notches and steps along their faces (and the hairline gaps
    // between a wall and its trim), so no box is a sliver - the collision pushes a player out of a thin box along its
    // length, which carried one through a wall.
    const int kc = (int)(0.25 / CELL);
    {
        const Mask full0 = isWall(solid);
        wall = andM(erode(dilate(wall, kc, true), kc), near);
        for (size_t i = 0; i < wall.v.size(); ++i) wall.v[i] = wall.v[i] || full0.v[i];
    }
    for (size_t i = 0; i < solid.v.size(); ++i) {
        solid.v[i] = solid.v[i] || wall.v[i];
        if (wall.v[i]) solidH.v[i] = full;
    }
    const double ceilY = cfg.ceiling;
    // Walls: the largest rectangles on a 10 cm grid (a coarse cell is wall when half its cells are).
    const int c2 = 2, nz2 = nz / c2, nx2 = nx / c2;
    Mask w2(nz2, nx2, 0);
    for (int z = 0; z < nz2; ++z)
        for (int x = 0; x < nx2; ++x) w2(z, x) = wall(2 * z, 2 * x) + wall(2 * z, 2 * x + 1) + wall(2 * z + 1, 2 * x) + wall(2 * z + 1, 2 * x + 1) >= 2;
    const double C2 = CELL * c2;
    for (const Rect& r : largestRects(w2, 2)) boxes.push_back({"wall", r.x0 * C2, 0.0, r.z0 * C2, r.x1 * C2, ceilY, r.z1 * C2});
    // Furniture: each piece one box over its whole footprint, as high as its top.
    Mask furn(nz, nx, 0);
    for (size_t i = 0; i < furn.v.size(); ++i) furn.v[i] = solid.v[i] && !wall.v[i];
    {
        Grid<int> lab;
        std::vector<long long> sizes;
        components(furn, lab, sizes);
        struct Ext { int z0 = 1 << 30, z1 = -1, x0 = 1 << 30, x1 = -1; double top = -1e30; };
        std::vector<Ext> ext(sizes.size());
        for (int z = 0; z < nz; ++z)
            for (int x = 0; x < nx; ++x) {
                const int l = lab(z, x);
                if (!l) continue;
                Ext& e = ext[l];
                e.z0 = std::min(e.z0, z), e.z1 = std::max(e.z1, z), e.x0 = std::min(e.x0, x), e.x1 = std::max(e.x1, x);
                e.top = std::max(e.top, solidH(z, x));
            }
        for (size_t k = 1; k < sizes.size(); ++k) {
            if (sizes[k] * CELL * CELL < 0.02) continue;
            const Ext& e = ext[k];
            boxes.push_back({"crate", e.x0 * CELL, 0.0, e.z0 * CELL, (e.x1 + 1) * CELL, pyRound(e.top, 2), (e.z1 + 1) * CELL});
        }
    }
    // The ceiling over everything.
    boxes.push_back({"wall", 0.0, ceilY, 0.0, W, ceilY + 0.3, D});
    int nWall = 0, nCrate = 0;
    for (auto& b : boxes) (b.kind == "wall" ? nWall : nCrate)++;
    log(format("%zu boxes (%d wall, %d furniture)", boxes.size(), nWall, nCrate));

    // Ceiling lights: clusters of the lamp material's faces on a 1.2 m grid, merged when closer than a metre.
    std::vector<V3> lights;
    {
        std::vector<std::pair<std::pair<int, int>, std::vector<V3>>> cells;  // insertion order
        for (const Tri& t : G) {
            if (std::find(cfg.lamps.begin(), cfg.lamps.end(), names[t.mat]) == cfg.lamps.end()) continue;
            const V3 p{(t.p[0].x + t.p[1].x + t.p[2].x) / 3.0, (t.p[0].y + t.p[1].y + t.p[2].y) / 3.0, (t.p[0].z + t.p[1].z + t.p[2].z) / 3.0};
            const std::pair<int, int> key{(int)(p.x / 1.2), (int)(p.z / 1.2)};
            auto it = std::find_if(cells.begin(), cells.end(), [&](auto& c) { return c.first == key; });
            if (it == cells.end()) cells.push_back({key, {p}});
            else it->second.push_back(p);
        }
        for (auto& [k, v] : cells) {
            if (v.size() < 4) continue;
            V3 c;
            for (auto& p : v) c += p;
            c = c / (double)v.size();
            bool ok = true;
            for (auto& q : lights) ok &= std::hypot(c.x - q.x, c.z - q.z) > 1.0;
            if (ok) lights.push_back(c);
        }
    }
    log(format("%zu ceiling lights", lights.size()));

    // Spawns: points a metre and a half apart with half a metre clear round them, nearest the middle first.
    const Mask clear = dilate(solid, (int)(0.55 / CELL));
    auto arange = [](double a, double b, double s) {
        std::vector<double> v;
        const long long n = (long long)std::ceil((b - a) / s);
        const double d = (a + s) - a;
        for (long long i = 0; i < n; ++i) v.push_back(i == 0 ? a : i == 1 ? a + s : a + i * d);
        return v;
    };
    auto spawns = [&](const double* r) {
        std::vector<std::pair<double, double>> cand;
        for (double x : arange(r[0], r[2], 0.5))
            for (double z : arange(r[1], r[3], 0.5))
                if (!clear((int)(z / CELL), (int)(x / CELL)) && walk((int)(z / CELL), (int)(x / CELL))) cand.push_back({x, z});
        const double cx = (r[0] + r[2]) / 2, cz = (r[1] + r[3]) / 2;
        std::stable_sort(cand.begin(), cand.end(), [&](auto& a, auto& b) {
            return (a.first - cx) * (a.first - cx) + (a.second - cz) * (a.second - cz) < (b.first - cx) * (b.first - cx) + (b.second - cz) * (b.second - cz);
        });
        std::vector<std::pair<double, double>> out;
        for (auto& p : cand) {
            bool ok = true;
            for (auto& q : out) ok &= std::hypot(p.first - q.first, p.second - q.second) >= 1.5;
            if (ok) out.push_back(p);
            if (out.size() == 5) break;
        }
        if (out.size() < 5) fail("only %zu spawns fit in (%.1f, %.1f, %.1f, %.1f)", out.size(), r[0], r[1], r[2], r[3]);
        return out;
    };
    const auto sT = spawns(cfg.spawnsT), sCT = spawns(cfg.spawnsCT);
    for (auto [nm, s] : {std::pair{"A", cfg.siteA}, std::pair{"B", cfg.siteB}})
        if (clear((int)(s[1] / CELL), (int)(s[0] / CELL)) || !walk((int)(s[1] / CELL), (int)(s[0] / CELL)))
            fail("site %s centre (%.1f, %.1f) is not on clear floor", nm, s[0], s[1]);

    const fs::path lvl = outLevel ? u8path(outLevel) : root / "levels" / (cfg.key + ".lvl");
    std::string o;
    o += "vectorpoint-level 1\n";
    o += format("name %s\n", cfg.key.c_str());
    o += format("size %.3f %.3f\n", W, D);
    o += format("ground %s\n", cfg.ground.c_str());
    o += format("# Built by tools/mapbuild.cpp from models/maps/%s: the model is drawn, these boxes are what is played on.\n", cfg.key.c_str());
    o += format("model maps\\%s\\game\\%s.gltf\n", cfg.key.c_str(), cfg.key.c_str());
    for (auto& b : boxes)
        o += format("brush box %s %s %.3f %.3f %.3f %.3f %.3f %.3f +z 0 model\n", b.kind.c_str(), cfg.wall.c_str(), b.a, b.b, b.c, b.d, b.e, b.g);
    for (auto& c : lights)
        o += format("light %.3f %.3f %.3f %.3f %.3f %.3f %.2f %.2f\n", c.x, ceilY - 0.25, c.z, cfg.lightColor[0], cfg.lightColor[1], cfg.lightColor[2],
                    cfg.lightIntensity, cfg.lightRange);
    for (auto& [x, z] : sT) o += format("spawn T %.3f 0.000 %.3f %.1f\n", x, z, cfg.spawnsTYaw);
    for (auto& [x, z] : sCT) o += format("spawn CT %.3f 0.000 %.3f %.1f\n", x, z, cfg.spawnsCTYaw);
    o += format("site A %.3f 0.000 %.3f %.2f\n", cfg.siteA[0], cfg.siteA[1], cfg.siteA[2]);
    o += format("site B %.3f 0.000 %.3f %.2f\n", cfg.siteB[0], cfg.siteB[1], cfg.siteB[2]);
    for (auto& s : cfg.stations) o += format("station %.3f 0.000 %.3f %.1f\n", s.x, s.z, s.yaw);
    if (cfg.hasFlag) o += format("flag %.3f 0.000 %.3f\n", cfg.flag[0], cfg.flag[1]);
    if (cfg.hasExtract) o += format("extract %.3f 0.000 %.3f %.2f\n", cfg.extract[0], cfg.extract[1], cfg.extract[2]);
    writeText(lvl, o);
    log("wrote " + pathStr(lvl));

    if (plan) {
        Image img;
        img.w = nx;
        img.h = nz;
        img.px.resize((size_t)nx * nz * 4);
        auto set = [&](int z, int x, int r, int g, int b) {
            uint8_t* q = img.at(x, nz - 1 - z);  // north up
            q[0] = (uint8_t)r, q[1] = (uint8_t)g, q[2] = (uint8_t)b, q[3] = 255;
        };
        for (int z = 0; z < nz; ++z)
            for (int x = 0; x < nx; ++x) {
                if (wall(z, x)) set(z, x, 60, 60, 60);
                else if (furn(z, x)) set(z, x, 200, 150, 60);
                else if (walk(z, x)) set(z, x, 225, 215, 170);
                else set(z, x, 30, 30, 34);
            }
        auto dot = [&](double x, double z, int r, int g, int b, int rad = 6) {
            const int zi = (int)(z / CELL), xi = (int)(x / CELL);
            for (int a = std::max(0, zi - rad); a < std::min(nz, zi + rad); ++a)
                for (int c = std::max(0, xi - rad); c < std::min(nx, xi + rad); ++c) set(a, c, r, g, b);
        };
        for (auto& [x, z] : sT) dot(x, z, 220, 120, 40);
        for (auto& [x, z] : sCT) dot(x, z, 40, 90, 220);
        for (auto& c : lights) dot(c.x, c.z, 255, 255, 255, 3);
        for (auto [s, col] : {std::pair{cfg.siteA, 0}, std::pair{cfg.siteB, 1}})
            for (int z = 0; z < nz; ++z)
                for (int x = 0; x < nx; ++x)
                    if (std::fabs(std::hypot(x * CELL - s[0], z * CELL - s[1]) - s[2]) < 0.08) set(z, x, 220, 40, col ? 200 : 40);
        savePng(pathStr(gdir / "_plan.png"), img, 3);
        log("plan " + pathStr(gdir / "_plan.png"));
    }
}

}  // namespace

int main(int argc, char** argv) {
    const fs::path root = projectRoot();
    std::vector<std::string> want;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--out-level") || !std::strcmp(argv[i], "--out-model")) {
            ++i;
            continue;
        }
        if (argv[i][0] != '-') want.push_back(argv[i]);
    }
    for (auto& m : maps())
        if (want.empty() || std::find(want.begin(), want.end(), m.key) != want.end())
            build(m, hasArg(argc, argv, "--plan"), root, argValue(argc, argv, "--out-level"), argValue(argc, argv, "--out-model"));
    return 0;
}
