// Packs the editable human into humans/human.bin for the game.
//
// Inputs (all CC0, downloaded into humans/source - see humans/CREDITS.txt):
//   - MakeHuman/MPFB data: base mesh hm08, ~1300 shape targets, the 53-bone "game engine" skeleton and its skin weights
//   - MakeHuman system assets: skins, eyes, eyebrows, eyelashes, hair and clothes fitted to the base mesh (.mhclo)
//
// Usage (from the project folder): build\tools\humanbuild.exe [--out <file>]
// The game only reads the output; run this again only when the sources change.
#include "common/json.h"
#include "common/toolkit.h"

#include <set>
#include <unordered_map>

using namespace tk;

namespace {

constexpr double UNIT = 0.1;  // MakeHuman units are decimetres; the game works in metres
constexpr uint32_t VERSION = 1;
fs::path HUMANS, MPFB, SYS;

// Targets the game never uses: the genital set (and the image previews).
bool skipTargetDir(const std::string& d) { return d == "genitals" || d == "_images"; }

std::string rel(const fs::path& p) { return relPath(p, HUMANS); }

// Lines of a text file (universal newlines).
std::vector<std::string> lines(const std::string& text) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < text.size()) {
        size_t j = text.find_first_of("\r\n", i);
        if (j == std::string::npos) j = text.size();
        out.push_back(text.substr(i, j - i));
        if (j < text.size() && text[j] == '\r' && j + 1 < text.size() && text[j + 1] == '\n') ++j;
        i = j + 1;
    }
    return out;
}

// ---------------------------------------------------------------- writer (u16-length strings)
struct Writer : Bytes {
    void s(const std::string& text) { u16((uint32_t)text.size()); raw(text.data(), text.size()); }
};

// ---------------------------------------------------------------- OBJ
struct Corner { int v, t; };
struct Face { std::string group; std::vector<Corner> corners; };
struct Obj {
    std::vector<V3> verts;
    std::vector<std::array<double, 2>> uvs;
    std::vector<Face> faces;
};

Obj readObj(const fs::path& path) {
    Obj o;
    std::string group;
    for (const std::string& line : lines(readText(path))) {
        if (startsWith(line, "v ")) {
            auto t = splitWs(line);
            o.verts.push_back({toDouble(t[1]), toDouble(t[2]), toDouble(t[3])});
        } else if (startsWith(line, "vt ")) {
            auto t = splitWs(line);
            o.uvs.push_back({toDouble(t[1]), toDouble(t[2])});
        } else if (startsWith(line, "g ")) {
            group = strip(std::string_view(line).substr(2));
        } else if (startsWith(line, "f ")) {
            Face f{group, {}};
            auto t = splitWs(line);
            for (size_t k = 1; k < t.size(); ++k) {
                const std::string& tok = t[k];
                size_t s1 = tok.find('/');
                int v = (int)toInt(tok.substr(0, s1)) - 1, vt = -1;
                if (s1 != std::string::npos) {
                    size_t s2 = tok.find('/', s1 + 1);
                    std::string p1 = tok.substr(s1 + 1, s2 == std::string::npos ? std::string::npos : s2 - s1 - 1);
                    if (!p1.empty()) vt = (int)toInt(p1) - 1;
                }
                f.corners.push_back({v, vt});
            }
            o.faces.push_back(std::move(f));
        }
    }
    return o;
}

// Splits mesh vertices at UV seams: render vertices (vertex, u, v) and triangle indices.
struct RVert { uint32_t v; double u, w; };
void renderMesh(const std::vector<Face>& faces, const std::vector<std::array<double, 2>>& uvs, std::vector<RVert>& rverts,
                std::vector<uint32_t>& tris) {
    std::unordered_map<uint64_t, uint32_t> keyToRv;
    for (const Face& f : faces) {
        std::vector<uint32_t> ids;
        for (const Corner& c : f.corners) {
            const uint64_t key = ((uint64_t)(uint32_t)c.v << 32) | (uint32_t)c.t;
            auto it = keyToRv.find(key);
            uint32_t rv;
            if (it == keyToRv.end()) {
                double u = 0, w = 0;
                if (c.t >= 0 && c.t < (int)uvs.size()) u = uvs[c.t][0], w = uvs[c.t][1];
                rv = (uint32_t)rverts.size();
                keyToRv[key] = rv;
                rverts.push_back({(uint32_t)c.v, u, 1.0 - w});  // OBJ v points up, D3D v points down
            } else {
                rv = it->second;
            }
            ids.push_back(rv);
        }
        for (size_t k = 1; k + 1 < ids.size(); ++k) {  // fan: quads -> two triangles
            tris.push_back(ids[0]);
            tris.push_back(ids[k]);
            tris.push_back(ids[k + 1]);
        }
    }
}

// ---------------------------------------------------------------- materials
struct Mat {
    std::string diffuse, normal, ao;
    double color[3] = {1, 1, 1};
    bool transparent = false, cull = true;
};

Mat readMhmat(const fs::path& path) {
    Mat mat;
    if (path.empty() || !fs::is_regular_file(path)) return mat;
    const fs::path base = path.parent_path();
    auto tex = [&](const std::string& name) -> std::string {
        fs::path p = base / u8path(name);
        if (!fs::is_regular_file(p)) {
            size_t cut = name.find_last_of("/\\");
            p = base / u8path(cut == std::string::npos ? name : name.substr(cut + 1));
        }
        return fs::is_regular_file(p) ? rel(p) : "";
    };
    for (const std::string& line : lines(readText(path))) {
        auto parts = splitWs(line);
        if (parts.size() < 2 || startsWith(parts[0], "#")) continue;
        const std::string& k = parts[0];
        std::string rest;
        for (size_t i = 1; i < parts.size(); ++i) rest += (i > 1 ? " " : "") + parts[i];
        if (k == "diffuseTexture") mat.diffuse = tex(rest);
        else if (k == "normalmapTexture") mat.normal = tex(rest);
        else if (k == "aomapTexture") mat.ao = tex(rest);
        else if (k == "diffuseColor" && parts.size() >= 4)
            for (int i = 0; i < 3; ++i) mat.color[i] = toDouble(parts[1 + i]);
        else if (k == "transparent") mat.transparent = lower(parts[1]) == "true";
        else if (k == "backfaceCull") mat.cull = lower(parts[1]) == "true";
    }
    return mat;
}

void writeMaterial(Writer& w, const Mat& m) {
    w.s(m.diffuse);
    w.s(m.normal);
    w.s(m.ao);
    for (double c : m.color) w.f32(c);
    w.u8(m.transparent ? 1 : 0);
    w.u8(m.cull ? 1 : 0);
}

// ---------------------------------------------------------------- fitted assets
struct Ref { int idx[3]; double wt[3], off[3]; };
struct Scale { uint32_t a = 0, b = 0; double den = 1.0; };
struct Clo {
    std::vector<Ref> refs;
    Scale scale[3];
    std::vector<int> del;
    std::string material, obj, name;
    int zDepth = 50;
};

Clo readMhclo(const fs::path& path) {
    Clo info;
    info.name = pathStr(path.stem());
    enum { None, Verts, Delete } mode = None;
    for (const std::string& line : lines(readText(path))) {
        const std::string s = strip(line);
        if (s.empty() || s[0] == '#') continue;
        auto parts = splitWs(s);
        const std::string& head = parts[0];
        auto rest = [&] {
            std::string r;
            for (size_t i = 1; i < parts.size(); ++i) r += (i > 1 ? " " : "") + parts[i];
            return r;
        };
        if (std::isalpha((unsigned char)head[0])) {
            // Header keys may also follow "verts 0" (e.g. material), so only section keys change the mode.
            if (head == "verts") mode = Verts;
            else if (head == "delete_verts") mode = Delete;
            else if (head == "x_scale" || head == "y_scale" || head == "z_scale")
                info.scale[head[0] - 'x'] = {(uint32_t)toInt(parts[1]), (uint32_t)toInt(parts[2]), toDouble(parts[3])};
            else if (head == "material") info.material = rest();
            else if (head == "obj_file") info.obj = rest();
            else if (head == "z_depth") info.zDepth = (int)toInt(parts[1]);
            else if (head == "name") info.name = rest();
            continue;
        }
        if (mode == Verts) {
            Ref r{};
            if (parts.size() >= 9) {
                for (int k = 0; k < 3; ++k) {
                    r.idx[k] = (int)toInt(parts[k]);
                    r.wt[k] = toDouble(parts[3 + k]);
                    r.off[k] = toDouble(parts[6 + k]);
                }
            } else {
                const int v = (int)toInt(parts[0]);
                r = {{v, v, v}, {1.0, 0.0, 0.0}, {0.0, 0.0, 0.0}};
            }
            info.refs.push_back(r);
        } else if (mode == Delete) {
            for (size_t i = 0; i < parts.size();) {
                if (i + 2 < parts.size() && parts[i + 1] == "-") {
                    for (long long v = toInt(parts[i]); v <= toInt(parts[i + 2]); ++v) info.del.push_back((int)v);
                    i += 3;
                } else {
                    info.del.push_back((int)toInt(parts[i]));
                    ++i;
                }
            }
        }
    }
    return info;
}

// refs: per mesh vertex, 3 base indices, 3 weights, 3 offsets in MakeHuman units.
std::pair<size_t, size_t> writeFittedMesh(Writer& w, const std::vector<Ref>& refs, const Scale* scale,
                                          const std::vector<Face>& faces, const std::vector<std::array<double, 2>>& uvs,
                                          const std::vector<int>& del, const Mat& mat, int zDepth) {
    w.u32((uint32_t)refs.size());
    for (auto& r : refs)
        for (int k : r.idx) w.u32((uint32_t)k);
    for (auto& r : refs)
        for (double x : r.wt) w.f32(x);
    for (auto& r : refs)
        for (double x : r.off) w.f32((float)x * (float)UNIT);  // numpy did this in float32
    for (int a = 0; a < 3; ++a) {  // offset scale per axis = |v[a] - v[b]| (that axis) / den
        w.u32(scale[a].a);
        w.u32(scale[a].b);
        w.f32(scale[a].den * UNIT);
    }
    std::vector<RVert> rverts;
    std::vector<uint32_t> tris;
    renderMesh(faces, uvs, rverts, tris);
    w.u32((uint32_t)rverts.size());
    for (auto& r : rverts) w.u32(r.v);
    for (auto& r : rverts) w.f32(r.u), w.f32(r.w);
    w.u32((uint32_t)(tris.size() / 3));
    for (uint32_t t : tris) w.u32(t);
    std::set<int> uniq(del.begin(), del.end());
    w.u32((uint32_t)del.size());
    for (int d : uniq) w.u32((uint32_t)d);
    writeMaterial(w, mat);
    w.i32(zDepth);
    return {rverts.size(), tris.size() / 3};
}

std::vector<fs::path> assetDirs(const std::string& category) {
    std::vector<fs::path> out;
    const fs::path root = SYS / category;
    for (const std::string& name : listDir(root)) {
        const fs::path d = root / u8path(name);
        if (!fs::is_directory(d)) continue;
        for (const std::string& f : listDir(d, false))
            if (endsWith(f, ".mhclo")) {
                out.push_back(d / u8path(f));
                break;
            }
    }
    return out;
}

}  // namespace

int main(int argc, char** argv) {
    const fs::path root = projectRoot();
    HUMANS = root / "humans";
    MPFB = HUMANS / "source" / "mpfb_data" / "repo" / "src" / "mpfb" / "data";
    SYS = HUMANS / "source" / "makehuman_system" / "extracted";
    const fs::path out = argValue(argc, argv, "--out", (HUMANS / "human.bin").string().c_str());
    if (!fs::is_directory(MPFB)) fail("missing %s (see humans/CREDITS.txt for the downloads)", MPFB.string().c_str());

    Writer w;
    w.str("USHM");
    w.u32(VERSION);

    // Base mesh: every vertex, helpers included (joint cubes place the bones, clothes fit to helpers).
    const Obj base = readObj(MPFB / "3dobjs" / "base.obj");
    const size_t nbase = base.verts.size();
    w.u32((uint32_t)nbase);
    for (const V3& v : base.verts) w.f32(v.x * UNIT), w.f32(v.y * UNIT), w.f32(v.z * UNIT);

    std::map<std::string, std::set<int>> groups;
    for (const Face& f : base.faces)
        for (const Corner& c : f.corners) groups[f.group].insert(c.v);

    {
        const std::set<int>& bodySet = groups.at("body");
        std::vector<int> bodyVerts(bodySet.begin(), bodySet.end());
        std::unordered_map<int, int> remap;
        for (int i = 0; i < (int)bodyVerts.size(); ++i) remap[bodyVerts[i]] = i;
        std::vector<Face> local;
        for (const Face& f : base.faces) {
            if (f.group != "body") continue;
            Face l{f.group, {}};
            for (const Corner& c : f.corners) l.corners.push_back({remap.at(c.v), c.t});
            local.push_back(std::move(l));
        }
        std::vector<Ref> refs;
        for (int v : bodyVerts) refs.push_back({{v, v, v}, {1.0, 0.0, 0.0}, {0.0, 0.0, 0.0}});
        Scale sc[3];
        auto [nrv, ntri] = writeFittedMesh(w, refs, sc, local, base.uvs, {}, Mat{}, 0);
        std::printf("base mesh: %zu vertices, body %zu vertices / %zu render vertices / %zu triangles\n", nbase, bodyVerts.size(),
                    nrv, ntri);
    }

    // Skeleton (game-engine rig, 53 bones), parents first.
    const Json rig = loadJson(pathStr(MPFB / "rigs" / "standard" / "rig.game_engine.json"));
    std::vector<std::string> order;
    std::set<std::string> placed;
    while (order.size() < rig.o.size())
        for (auto& [name, b] : rig.o) {
            if (placed.count(name)) continue;
            if (!b["parent"].truthy() || placed.count(b["parent"].str())) {
                order.push_back(name);
                placed.insert(name);
            }
        }
    std::map<std::string, int> index;
    for (int i = 0; i < (int)order.size(); ++i) index[order[i]] = i;
    auto jointVerts = [&](const Json& end) {
        const std::string& st = end["strategy"].str();
        std::vector<uint32_t> vs;
        if (st == "CUBE") {
            for (int v : groups.at(end["cube_name"].str())) vs.push_back((uint32_t)v);
        } else if (st == "MEAN") {
            for (auto& v : end["vertex_indices"].a) vs.push_back((uint32_t)v.integer());
        } else if (st == "VERTEX") {
            vs.push_back((uint32_t)end["vertex_index"].integer());
        } else {
            fail("unknown joint strategy %s", st.c_str());
        }
        return vs;
    };
    w.u32((uint32_t)order.size());
    for (const std::string& name : order) {
        const Json& b = rig[name];
        w.s(name);
        w.i32(b["parent"].truthy() ? index.at(b["parent"].str()) : -1);
        for (const char* end : {"head", "tail"}) {
            auto vs = jointVerts(b[end]);
            w.u32((uint32_t)vs.size());
            for (uint32_t v : vs) w.u32(v);
        }
        w.f32(b["roll"].num(0.0));
    }

    // Skin weights: four strongest bones per base vertex.
    {
        const Json wj = loadJson(pathStr(MPFB / "rigs" / "standard" / "weights.game_engine.json"));
        std::vector<std::vector<std::pair<double, int>>> per(nbase);
        for (auto& [bone, lst] : wj["weights"].o) {
            const int bi = index.at(bone);
            for (auto& vw : lst.a) per[(size_t)vw[0].integer()].push_back({vw[1].num(), bi});
        }
        std::vector<uint8_t> joints(nbase * 4, 0);
        std::vector<float> weights(nbase * 4, 0.0f);
        size_t unweighted = 0;
        for (size_t v = 0; v < nbase; ++v) {
            auto top = per[v];
            std::sort(top.begin(), top.end(), [](auto& a, auto& b) { return a > b; });
            if (top.size() > 4) top.resize(4);
            double s = 0;
            for (auto& t : top) s += t.first;
            if (s <= 0) {
                ++unweighted;
                continue;
            }
            for (size_t k = 0; k < top.size(); ++k) {
                joints[v * 4 + k] = (uint8_t)top[k].second;
                weights[v * 4 + k] = (float)(top[k].first / s);
            }
        }
        w.raw(joints.data(), joints.size());
        w.raw(weights.data(), weights.size() * 4);
        std::printf("skeleton: %zu bones, %zu weighted vertices (%zu without weights)\n", order.size(), nbase - unweighted, unweighted);
    }

    // Shape targets, stored sparse as int16 deltas with a per-target scale.
    const fs::path tdir = MPFB / "targets";
    std::vector<std::pair<std::string, fs::path>> names;
    for (auto& e : fs::recursive_directory_iterator(tdir)) {
        if (!e.is_regular_file()) continue;
        const std::string reldir = relPath(e.path().parent_path(), tdir);
        if (skipTargetDir(reldir.substr(0, reldir.find('/')))) continue;
        const std::string fn = pathStr(e.path().filename());
        std::string stem;
        if (endsWith(fn, ".target.gz")) stem = fn.substr(0, fn.size() - 10);
        else if (endsWith(fn, ".target")) stem = fn.substr(0, fn.size() - 7);
        else continue;
        if (stem.find("-baby") != std::string::npos || stem.find("-child") != std::string::npos) continue;
        names.push_back({reldir == "." ? stem : reldir + "/" + stem, e.path()});
    }
    std::sort(names.begin(), names.end());
    std::map<std::string, int> tindex;
    for (int i = 0; i < (int)names.size(); ++i) tindex[names[i].first] = i;
    w.u32((uint32_t)names.size());
    size_t total = 0;
    for (auto& [name, path] : names) {
        const auto raw = readMaybeGz(path);
        std::vector<long long> idx;
        std::vector<V3> d;
        for (const std::string& l : lines(std::string(raw.begin(), raw.end()))) {
            if (strip(l).empty() || startsWith(l, "#")) continue;
            auto r = splitWs(l);
            const long long i = toInt(r[0]);
            const V3 v = V3{toDouble(r[1]), toDouble(r[2]), toDouble(r[3])} * UNIT;
            // Drop sub-0.002 mm noise.
            if (std::max({std::fabs(v.x), std::fabs(v.y), std::fabs(v.z)}) > 2e-6 && i < (long long)nbase) {
                idx.push_back(i);
                d.push_back(v);
            }
        }
        double peak = 0;
        for (auto& v : d) peak = std::max({peak, std::fabs(v.x), std::fabs(v.y), std::fabs(v.z)});
        const double sc = peak > 0 ? peak / 32767.0 : 1.0;
        w.s(name);
        w.f32(sc);
        w.u32((uint32_t)idx.size());
        for (long long i : idx) w.u16((uint32_t)(uint16_t)i);
        for (auto& v : d)
            for (int a = 0; a < 3; ++a) w.u16((uint32_t)(uint16_t)(int16_t)std::nearbyint(v[a] / sc));
        total += idx.size();
    }
    std::printf("targets: %zu (%zu vertex offsets)\n", names.size(), total);

    // Modifiers (one slider each, both sides together): negative and positive targets.
    {
        const Json tj = loadJson(pathStr(tdir / "target.json"));
        struct Mod { std::string group, name; std::vector<int> neg, pos; };
        std::vector<Mod> mods;
        for (auto& [group, gv] : tj.o) {
            if (skipTargetDir(group)) continue;
            for (auto& cat : gv["categories"].a) {
                const Json& opp = cat["opposites"];
                auto find = [&](std::initializer_list<const char*> keys) {
                    std::vector<int> out;
                    for (const char* k : keys) {
                        const std::string t = opp[k].type == Json::Str ? opp[k].str() : "";
                        if (!t.empty() && tindex.count(group + "/" + t)) out.push_back(tindex[group + "/" + t]);
                    }
                    return out;
                };
                auto neg = find({"negative-left", "negative-right", "negative-unsided"});
                auto pos = find({"positive-left", "positive-right", "positive-unsided"});
                if (neg.empty() && pos.empty())
                    for (auto& t : cat["targets"].a)
                        if (tindex.count(group + "/" + t.str())) pos.push_back(tindex[group + "/" + t.str()]);
                if (!neg.empty() || !pos.empty()) mods.push_back({group, cat["name"].str(), neg, pos});
            }
        }
        w.u32((uint32_t)mods.size());
        for (auto& m : mods) {
            w.s(m.group);
            w.s(m.name);
            w.u8((uint32_t)m.neg.size());
            for (int t : m.neg) w.u16((uint32_t)t);
            w.u8((uint32_t)m.pos.size());
            for (int t : m.pos) w.u16((uint32_t)t);
        }
        std::printf("modifiers: %zu\n", mods.size());
    }

    // Skins: material only (they texture the body).
    {
        std::vector<std::pair<std::string, Mat>> skins;
        const fs::path sroot = SYS / "skins";
        for (const std::string& name : listDir(sroot)) {
            const fs::path d = sroot / u8path(name);
            if (!fs::is_directory(d)) continue;
            for (const std::string& f : listDir(d, false))
                if (endsWith(f, ".mhmat")) {
                    Mat m = readMhmat(d / u8path(f));
                    if (!m.diffuse.empty()) skins.push_back({name, m});
                    break;
                }
        }
        w.u32((uint32_t)skins.size());
        for (auto& [name, m] : skins) {
            w.s(name);
            writeMaterial(w, m);
        }
        std::printf("skins: %zu\n", skins.size());
    }

    // Eye colours: materials for the eye meshes.
    {
        std::vector<std::pair<std::string, Mat>> eyes;
        const fs::path eroot = SYS / "eyes" / "materials";
        for (const std::string& fn : listDir(eroot))
            if (endsWith(fn, ".mhmat")) {
                Mat m = readMhmat(eroot / u8path(fn));
                if (!m.diffuse.empty()) eyes.push_back({fn.substr(0, fn.size() - 6), m});
            }
        w.u32((uint32_t)eyes.size());
        for (auto& [name, m] : eyes) {
            w.s(name);
            writeMaterial(w, m);
        }
        std::printf("eye colours: %zu\n", eyes.size());
    }

    // Fitted meshes: eyes, eyebrows, eyelashes, hair, clothes.
    std::vector<std::pair<std::string, fs::path>> assets;
    for (const char* cat : {"eyes", "eyebrows", "eyelashes", "hair", "clothes"})
        for (auto& clo : assetDirs(cat)) assets.push_back({cat, clo});
    w.u32((uint32_t)assets.size());
    for (auto& [cat, clo] : assets) {
        const Clo info = readMhclo(clo);
        const fs::path d = clo.parent_path();
        const Obj o = readObj(d / u8path(info.obj));
        if (o.verts.size() != info.refs.size())
            std::printf("warning: %s: %zu obj vertices but %zu fit lines\n", pathStr(clo).c_str(), o.verts.size(), info.refs.size());
        const Mat mat = info.material.empty() ? Mat{} : readMhmat(d / u8path(info.material));
        const std::string key = pathStr(d.filename());
        w.s(cat);
        w.s(key);
        auto [nrv, ntri] = writeFittedMesh(w, info.refs, info.scale, o.faces, o.uvs, info.del, mat, info.zDepth);
        std::printf("  %s/%s: %zu vertices, %zu triangles, hides %zu body vertices\n", cat.c_str(), key.c_str(), info.refs.size(), ntri,
                    std::set<int>(info.del.begin(), info.del.end()).size());
    }

    writeBytes(out, w.b);
    std::printf("wrote %s (%.1f MB)\n", pathStr(out).c_str(), w.size() / 1e6);
    return 0;
}
