// nadebuild: the grenade models (models/weapons/models/nade_*), from free Sketchfab GLBs (CC BY, see
// models/weapons/CREDITS.txt). Each one is brought into the game's weapon frame, sized to the real grenade, and written as
// a .gltf + .bin with its colour, normal and occlusion / roughness / metal maps (PNG, at most 1024 px).
//
//     build\tools\nadebuild.exe --src <folder with the GLBs> [--only <key>] [--info]
//
//   - Frame: glTF axes as the game's weapons use them (+X the grenade's left, +Y up, +Z away from the thrower), metres,
//     the origin at the middle of the body; a `weapon_hand_r` marker where the hand closes round it (the game's grip).
//   - `rot` turns the source (degrees about X, then Y, then Z) so its top is up and its lever / label face the right way;
//     `keep` names the source nodes that make the grenade (a file may show several, or a lit flame): empty = all.
//   - `height`: the real grenade's height with its fuze (M67 89 mm, M84 135 mm, M18 145 mm, a bottle 240 mm).
//   - --info lists each file's nodes (name, triangles, bounds) to choose `keep` and `rot` from.
#include "common/gltf.h"
#include "common/image.h"
#include "common/json.h"
#include "common/toolkit.h"

#include <map>

using namespace tk;

namespace {

struct Nade {
    const char* key;     // output folder / file: models/weapons/models/<key>/<key>.gltf
    const char* file;    // source GLB name (a substring of it, lower case)
    std::vector<const char*> keep; // node name fragments (lower case); empty: everything
    std::vector<const char*> drop; // and fragments that leave a node out (the other copies a file shows)
    double rot[3];       // degrees about X, Y, Z
    double height;       // metres
    double gripAt;       // where the hand closes, as a fraction of the height from the bottom
    bool upright;        // first stand its long axis up (a bottle modelled leaning)
};

const Nade kNades[] = {
    // The M67 file shows two: the safe one (pin in) and one with its lever flying off.
    {"nade_frag", "m67", {"m67_"}, {".001"}, {0, 0, 0}, 0.089, 0.30, false},
    {"nade_flash", "m84", {}, {}, {0, 0, 0}, 0.135, 0.30, false},
    // Three in the M18 file: standing, small, lying down.
    {"nade_smoke", "m18", {}, {".001", ".002"}, {0, 0, 0}, 0.145, 0.30, false},
    // The bottle without the flame pictures, stood up.
    {"nade_molotov", "molotov", {"defaultmaterial"}, {}, {0, 180, 0}, 0.240, 0.32, true}, // (its rag away from the eye)
};

struct Vtx {
    float p[3], n[3], t[4], uv[2];
};
struct Prim {
    std::vector<Vtx> v;
    std::vector<uint32_t> idx;
};

M4 rotationXYZ(const double deg[3]) {
    auto rx = [](double a) { M4 m; m.at(1, 1) = std::cos(a); m.at(1, 2) = -std::sin(a); m.at(2, 1) = std::sin(a); m.at(2, 2) = std::cos(a); return m; };
    auto ry = [](double a) { M4 m; m.at(0, 0) = std::cos(a); m.at(0, 2) = std::sin(a); m.at(2, 0) = -std::sin(a); m.at(2, 2) = std::cos(a); return m; };
    auto rz = [](double a) { M4 m; m.at(0, 0) = std::cos(a); m.at(0, 1) = -std::sin(a); m.at(1, 0) = std::sin(a); m.at(1, 1) = std::cos(a); return m; };
    const double k = 3.14159265358979 / 180.0;
    return rz(deg[2] * k) * ry(deg[1] * k) * rx(deg[0] * k);
}

bool dropped(const Nade& n, std::string name) {
    name = lower(name);
    for (const char* k : n.drop)
        if (name.find(k) != std::string::npos) return true;
    return false;
}

bool kept(const Nade& n, std::string name) {
    if (n.keep.empty()) return true;
    name = lower(name);
    for (const char* k : n.keep)
        if (name.find(k) != std::string::npos) return true;
    return false;
}

// Image index behind a material's texture slot (-1 none).
int texImage(const GltfFile& g, const Json* slot) {
    if (!slot) return -1;
    const int t = (int)(*slot)["index"].integer(-1);
    if (t < 0) return -1;
    return (int)g.j["textures"][t]["source"].integer(-1);
}

Image fit(Image im, int maxDim) {
    if (im.w > maxDim || im.h > maxDim) {
        const double k = (double)maxDim / std::max(im.w, im.h);
        im = resizeBox(im, std::max(4, (int)std::lround(im.w * k)), std::max(4, (int)std::lround(im.h * k)));
    }
    return im;
}

void build(const Nade& N, const fs::path& src, bool info) {
    const GltfFile g = GltfFile::load(pathStr(src));
    const std::vector<M4> world = g.worldMatrices();
    const Json& nodes = g.j["nodes"];
    if (info) {
        std::printf("%s (%s): %zu nodes, %zu materials\n", N.key, pathStr(src.filename()).c_str(), nodes.size(), g.j["materials"].size());
        for (size_t i = 0; i < nodes.size(); ++i) {
            if (!nodes[i].has("mesh")) continue;
            V3 lo{1e30, 1e30, 1e30}, hi{-1e30, -1e30, -1e30};
            size_t tris = 0;
            for (const Json& pr : g.j["meshes"][(int)nodes[i]["mesh"].integer()]["primitives"].a) {
                const std::vector<double> pos = g.read((int)pr["attributes"]["POSITION"].integer());
                for (size_t k = 0; k + 2 < pos.size(); k += 3) {
                    const V3 p = transformPoint(world[i], {pos[k], pos[k + 1], pos[k + 2]});
                    lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
                    hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
                }
                tris += (pr.has("indices") ? g.count((int)pr["indices"].integer()) : pos.size() / 3) / 3;
            }
            std::printf("  %-40s %6zu tris  x %.3f..%.3f  y %.3f..%.3f  z %.3f..%.3f  material %lld\n", nodes[i]["name"].str().c_str(), tris,
                        lo.x, hi.x, lo.y, hi.y, lo.z, hi.z,
                        (long long)g.j["meshes"][(int)nodes[i]["mesh"].integer()]["primitives"][0]["material"].integer(-1));
        }
        return;
    }
    // Gather the kept geometry, turned upright, per source material.
    const M4 R = rotationXYZ(N.rot);
    std::map<int, Prim> prims;
    const std::vector<int> parent = g.parents();
    for (size_t i = 0; i < nodes.size(); ++i) {
        if (!nodes[i].has("mesh")) continue;
        // A node is kept when it or one of its parents is named in `keep`.
        bool keep = kept(N, nodes[i]["name"].str());
        for (int p = parent[i]; !keep && p >= 0; p = parent[p]) keep = !N.keep.empty() && kept(N, nodes[p]["name"].str());
        if (!keep || dropped(N, nodes[i]["name"].str())) continue;
        const M4 W = R * world[i];
        const M4 Nm = transpose(inverse(W));
        const double det = W.at(0, 0) * (W.at(1, 1) * W.at(2, 2) - W.at(1, 2) * W.at(2, 1)) -
                           W.at(0, 1) * (W.at(1, 0) * W.at(2, 2) - W.at(1, 2) * W.at(2, 0)) +
                           W.at(0, 2) * (W.at(1, 0) * W.at(2, 1) - W.at(1, 1) * W.at(2, 0));
        for (const Json& pr : g.j["meshes"][(int)nodes[i]["mesh"].integer()]["primitives"].a) {
            if (pr["mode"].integer(4) != 4) continue;
            const Json& at = pr["attributes"];
            const std::vector<double> pos = g.read((int)at["POSITION"].integer());
            std::vector<double> nrm, tan, uv;
            if (at.has("NORMAL")) nrm = g.read((int)at["NORMAL"].integer());
            if (at.has("TANGENT")) tan = g.read((int)at["TANGENT"].integer());
            if (at.has("TEXCOORD_0")) uv = g.read((int)at["TEXCOORD_0"].integer());
            const size_t nv = pos.size() / 3;
            std::vector<uint32_t> idx;
            if (pr.has("indices")) idx = g.readIndices((int)pr["indices"].integer());
            else
                for (size_t k = 0; k < nv; ++k) idx.push_back((uint32_t)k);
            Prim& P = prims[(int)pr["material"].integer(-1)];
            const uint32_t base = (uint32_t)P.v.size();
            for (size_t k = 0; k < nv; ++k) {
                Vtx v{};
                const V3 p = transformPoint(W, {pos[k * 3], pos[k * 3 + 1], pos[k * 3 + 2]});
                V3 q = nrm.size() >= pos.size() ? transformDir(Nm, {nrm[k * 3], nrm[k * 3 + 1], nrm[k * 3 + 2]}) : V3{0, 1, 0};
                const double ql = std::max(1e-12, std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z));
                v.p[0] = (float)p.x, v.p[1] = (float)p.y, v.p[2] = (float)p.z;
                v.n[0] = (float)(q.x / ql), v.n[1] = (float)(q.y / ql), v.n[2] = (float)(q.z / ql);
                if (tan.size() >= nv * 4) {
                    V3 t = transformDir(W, {tan[k * 4], tan[k * 4 + 1], tan[k * 4 + 2]});
                    const double tl = std::max(1e-12, std::sqrt(t.x * t.x + t.y * t.y + t.z * t.z));
                    v.t[0] = (float)(t.x / tl), v.t[1] = (float)(t.y / tl), v.t[2] = (float)(t.z / tl);
                    v.t[3] = (float)(tan[k * 4 + 3] * (det < 0 ? -1.0 : 1.0));
                }
                if (uv.size() >= nv * 2) v.uv[0] = (float)uv[k * 2], v.uv[1] = (float)uv[k * 2 + 1];
                P.v.push_back(v);
            }
            for (size_t t = 0; t + 2 < idx.size(); t += 3) {
                if (det < 0) P.idx.insert(P.idx.end(), {base + idx[t], base + idx[t + 2], base + idx[t + 1]});
                else P.idx.insert(P.idx.end(), {base + idx[t], base + idx[t + 1], base + idx[t + 2]});
            }
        }
    }
    if (prims.empty()) fail("%s: nothing kept", N.key);
    if (N.upright) { // the long axis (the vertices' widest spread) turned onto +Y, its higher end up
        double m[3] = {}, C[3][3] = {};
        size_t cnt = 0;
        for (auto& kv : prims)
            for (const Vtx& v : kv.second.v) {
                for (int a = 0; a < 3; ++a) m[a] += v.p[a];
                ++cnt;
            }
        for (double& x : m) x /= std::max<size_t>(1, cnt);
        for (auto& kv : prims)
            for (const Vtx& v : kv.second.v)
                for (int a = 0; a < 3; ++a)
                    for (int b = 0; b < 3; ++b) C[a][b] += (v.p[a] - m[a]) * (v.p[b] - m[b]);
        double e[3] = {0, 1, 0};
        for (int it = 0; it < 100; ++it) {
            double f[3] = {};
            for (int a = 0; a < 3; ++a)
                for (int b = 0; b < 3; ++b) f[a] += C[a][b] * e[b];
            const double l = std::max(1e-30, std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]));
            for (int a = 0; a < 3; ++a) e[a] = f[a] / l;
        }
        if (e[1] < 0)
            for (double& x : e) x = -x;
        // Rodrigues: the rotation taking e onto +Y.
        const double kx = -e[2], kz = e[0], s = std::sqrt(kx * kx + kz * kz), c = e[1];
        if (s > 1e-9) {
            const double ux = kx / s, uz = kz / s;
            const double R[3][3] = {{c + ux * ux * (1 - c), -uz * s, ux * uz * (1 - c)},
                                    {uz * s, c, -ux * s},
                                    {uz * ux * (1 - c), ux * s, c + uz * uz * (1 - c)}};
            auto rot = [&](float* q, const double* about) {
                const double d[3] = {q[0] - about[0], q[1] - about[1], q[2] - about[2]};
                for (int a = 0; a < 3; ++a) q[a] = (float)(about[a] + R[a][0] * d[0] + R[a][1] * d[1] + R[a][2] * d[2]);
            };
            const double zero[3] = {};
            for (auto& kv : prims)
                for (Vtx& v : kv.second.v) {
                    rot(v.p, m);
                    rot(v.n, zero);
                    rot(v.t, zero);
                }
            std::printf("  %-14s stood up: its long axis was %.0f degrees off vertical\n", N.key, std::acos(c) * 57.2958);
        }
    }
    // Size and centre: the real height, the body's middle at the origin.
    V3 lo{1e30, 1e30, 1e30}, hi{-1e30, -1e30, -1e30};
    for (auto& kv : prims)
        for (const Vtx& v : kv.second.v) {
            lo = {std::min(lo.x, (double)v.p[0]), std::min(lo.y, (double)v.p[1]), std::min(lo.z, (double)v.p[2])};
            hi = {std::max(hi.x, (double)v.p[0]), std::max(hi.y, (double)v.p[1]), std::max(hi.z, (double)v.p[2])};
        }
    const double s = N.height / std::max(1e-9, hi.y - lo.y);
    const V3 c{(lo.x + hi.x) * 0.5, (lo.y + hi.y) * 0.5, (lo.z + hi.z) * 0.5};
    for (auto& kv : prims)
        for (Vtx& v : kv.second.v) {
            v.p[0] = (float)((v.p[0] - c.x) * s);
            v.p[1] = (float)((v.p[1] - c.y) * s);
            v.p[2] = (float)((v.p[2] - c.z) * s);
        }
    const fs::path outDir = projectRoot() / "models" / "weapons" / "models" / N.key;
    fs::create_directories(outDir);
    // Materials: colour, normal, and occlusion (R) / roughness (G) / metal (B) packed from whatever the source has.
    GltfWriter w;
    Json mats = Json::array(), texs = Json::array(), imgs = Json::array(), primsJ = Json::array();
    auto addImage = [&](const Image& im, const std::string& name, int channels) {
        savePng(pathStr(outDir / name), im, channels);
        Json ij = Json::object();
        ij["uri"] = name;
        imgs.push(ij);
        Json tj = Json::object();
        tj["source"] = (int)imgs.size() - 1;
        texs.push(tj);
        return (int)texs.size() - 1;
    };
    size_t tris = 0;
    int mi = 0;
    for (auto& kv : prims) {
        const Prim& P = kv.second;
        tris += P.idx.size() / 3;
        std::vector<float> pos, nrm, tan, uv;
        bool haveTan = false;
        for (const Vtx& v : P.v) {
            pos.insert(pos.end(), v.p, v.p + 3);
            nrm.insert(nrm.end(), v.n, v.n + 3);
            tan.insert(tan.end(), v.t, v.t + 4);
            uv.insert(uv.end(), v.uv, v.uv + 2);
            haveTan = haveTan || v.t[3] != 0.0f;
        }
        Json prim = Json::object(), at = Json::object();
        at["POSITION"] = w.addFloats(pos, 3, "VEC3", 34962, true);
        at["NORMAL"] = w.addFloats(nrm, 3, "VEC3");
        if (haveTan) at["TANGENT"] = w.addFloats(tan, 4, "VEC4");
        at["TEXCOORD_0"] = w.addFloats(uv, 2, "VEC2");
        prim["attributes"] = at;
        prim["indices"] = w.add(P.idx.data(), P.idx.size(), 1, 5125, "SCALAR", 34963);
        prim["material"] = mi;
        primsJ.push(prim);

        Json m = Json::object(), pbr = Json::object();
        m["name"] = format("%s_%d", N.key, mi);
        double metal = 0.0, rough = 0.6;
        if (kv.first >= 0) {
            const Json& sm = g.j["materials"][kv.first];
            const Json* sp = sm.find("pbrMetallicRoughness");
            if (sp) {
                metal = (*sp)["metallicFactor"].num(1.0);
                rough = (*sp)["roughnessFactor"].num(1.0);
                if (const Json* f = sp->find("baseColorFactor")) pbr["baseColorFactor"] = *f;
                const int ci = texImage(g, sp->find("baseColorTexture"));
                if (ci >= 0) {
                    Json bt = Json::object();
                    bt["index"] = addImage(fit(g.image(ci), 1024), format("%s_%d_color.png", N.key, mi), 4);
                    pbr["baseColorTexture"] = bt;
                }
            }
            const int ni = texImage(g, sm.find("normalTexture"));
            if (ni >= 0) {
                Json nt = Json::object();
                nt["index"] = addImage(fit(g.image(ni), 1024), format("%s_%d_normal.png", N.key, mi), 3);
                m["normalTexture"] = nt;
            }
            const int mr = sp ? texImage(g, sp->find("metallicRoughnessTexture")) : -1;
            const int oi = texImage(g, sm.find("occlusionTexture"));
            if (mr >= 0 || oi >= 0) {
                Image a = mr >= 0 ? fit(g.image(mr), 1024) : Image{};
                Image o = oi >= 0 ? fit(g.image(oi), 1024) : Image{};
                Image orm;
                orm.w = a.w ? a.w : o.w;
                orm.h = a.w ? a.h : o.h;
                if (o.w && (o.w != orm.w || o.h != orm.h)) o = resizeBox(o, orm.w, orm.h);
                orm.px.assign((size_t)orm.w * orm.h * 4, 255);
                for (int y = 0; y < orm.h; ++y)
                    for (int x = 0; x < orm.w; ++x) {
                        uint8_t* d = orm.at(x, y);
                        d[0] = o.w ? o.at(x, y)[0] : 255;
                        d[1] = (uint8_t)std::lround(std::clamp((a.w ? a.at(x, y)[1] : 255) * rough, 0.0, 255.0));
                        d[2] = (uint8_t)std::lround(std::clamp((a.w ? a.at(x, y)[2] : 255) * metal, 0.0, 255.0));
                    }
                Json mt = Json::object();
                mt["index"] = addImage(orm, format("%s_%d_orm.png", N.key, mi), 3);
                pbr["metallicRoughnessTexture"] = mt;
                metal = rough = 1.0; // (folded into the map)
            }
            if (const std::string am = sm["alphaMode"].isNull() ? std::string() : sm["alphaMode"].str(); am == "BLEND" || am == "MASK") {
                m["alphaMode"] = "MASK";
                m["alphaCutoff"] = 0.5;
            }
        }
        pbr["metallicFactor"] = pyRound(metal, 3);
        pbr["roughnessFactor"] = pyRound(rough, 3);
        m["pbrMetallicRoughness"] = pbr;
        mats.push(m);
        ++mi;
    }
    // Nodes: the mesh and the hand marker. (Turned upright and facing +Z, a glTF model already has its left along +X, as
    // the game's weapon files want: no mirroring.)
    Json nodesJ = Json::array(), sceneNodes = Json::array();
    {
        Json n = Json::object();
        n["name"] = N.key;
        n["mesh"] = 0;
        nodesJ.push(n);
        Json hand = Json::object();
        hand["name"] = "weapon_hand_r";
        Json t = Json::array();
        for (double v : {0.0, pyRound(-N.height * (0.5 - N.gripAt), 4), 0.0}) t.push(v);
        hand["translation"] = t;
        nodesJ.push(hand);
        sceneNodes.push(0);
        sceneNodes.push(1);
    }
    Json doc = Json::object(), asset = Json::object();
    asset["version"] = "2.0";
    asset["generator"] = "Vectorpoint tools/nadebuild.cpp";
    doc["asset"] = asset;
    doc["scene"] = 0;
    Json scene = Json::object();
    scene["nodes"] = sceneNodes;
    Json scenes = Json::array();
    scenes.push(scene);
    doc["scenes"] = scenes;
    doc["nodes"] = nodesJ;
    Json mesh = Json::object();
    mesh["name"] = N.key;
    mesh["primitives"] = primsJ;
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
    buf["uri"] = std::string(N.key) + ".bin";
    Json bufs = Json::array();
    bufs.push(buf);
    doc["buffers"] = bufs;
    doc["bufferViews"] = w.views;
    doc["accessors"] = w.accessors;
    writeText(outDir / (std::string(N.key) + ".gltf"), doc.dump(1) + "\n");
    writeBytes(outDir / (std::string(N.key) + ".bin"), w.bin);
    std::printf("  %-14s %6zu tris, %d materials, %.0f x %.0f x %.0f mm (from %s)\n", N.key, tris, mi, (hi.x - lo.x) * s * 1000,
                (hi.y - lo.y) * s * 1000, (hi.z - lo.z) * s * 1000, pathStr(src.filename()).c_str());
}

}  // namespace

int main(int argc, char** argv) {
    const char* src = argValue(argc, argv, "--src");
    if (!src) fail("usage: nadebuild --src <folder with the GLBs> [--only <key>] [--info]");
    const char* only = argValue(argc, argv, "--only");
    bool info = false;
    for (int i = 1; i < argc; ++i) info = info || std::string(argv[i]) == "--info";
    for (const Nade& n : kNades) {
        if (only && std::string(only) != n.key) continue;
        fs::path found;
        for (const auto& e : fs::directory_iterator(fs::path(src))) {
            const std::string name = lower(pathStr(e.path().filename()));
            if (e.path().extension() == ".glb" && name.find(n.file) != std::string::npos) found = e.path();
        }
        if (found.empty()) {
            std::printf("  %-14s no GLB with '%s' in its name\n", n.key, n.file);
            continue;
        }
        build(n, found, info);
    }
    return 0;
}
