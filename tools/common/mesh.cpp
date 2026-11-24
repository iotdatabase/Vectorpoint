#include "mesh.h"

#include <cmath>
#include <functional>
#include <map>
#include <numeric>
#include <unordered_map>

#include "meshoptimizer/meshoptimizer.h"

namespace tk {

double srgbToLinear(double c) { return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); }
double linearToSrgb(double c) {
    c = std::clamp(c, 0.0, 1.0);
    return c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1.0 / 2.4) - 0.055;
}

void PolyMesh::addFace(const std::vector<int>& verts, int mat, int obj, const std::vector<std::array<double, 2>>* uv, const std::vector<V3>* n) {
    for (size_t k = 0; k < verts.size(); ++k) {
        cv.push_back(verts[k]);
        if (uv) cuv.push_back((*uv)[k]);
        if (n) cn.push_back((*n)[k]);
    }
    fstart.push_back((int)cv.size());
    fmat.push_back(mat);
    fobj.push_back(obj);
}

void PolyMesh::transform(const M3& m, V3 t) {
    for (auto& p : v) p = m * p + t;
    // Normals by the inverse transpose (rotations and uniform scales: the matrix itself, renormalised).
    for (auto& n : cn) n = normalized(m * n);
}

void PolyMesh::append(const PolyMesh& o) {
    const int vb = (int)v.size(), mb = (int)mats.size(), ob = (int)objNames.size();
    const bool hadCol = !vcol.empty() || v.empty(), hadRm = !vrm.empty() || v.empty(), hadTag = !vtag.empty() || v.empty();
    const bool hadUv = !cuv.empty() || cv.empty(), hadN = !cn.empty() || cv.empty();
    if (!o.vcol.empty() || !vcol.empty()) {
        if (vcol.empty() && !hadCol) vcol.assign(v.size(), {1, 1, 1, 1});
        if (o.vcol.empty()) vcol.insert(vcol.end(), o.v.size(), {1, 1, 1, 1});
        else vcol.insert(vcol.end(), o.vcol.begin(), o.vcol.end());
    }
    if (!o.vrm.empty() || !vrm.empty()) {
        if (vrm.empty() && !hadRm) vrm.assign(v.size(), {0.5f, 0, 0, 1});
        if (o.vrm.empty()) vrm.insert(vrm.end(), o.v.size(), {0.5f, 0, 0, 1});
        else vrm.insert(vrm.end(), o.vrm.begin(), o.vrm.end());
    }
    if (!o.vtag.empty() || !vtag.empty()) {
        if (vtag.empty() && !hadTag) vtag.assign(v.size(), 0);
        if (o.vtag.empty()) vtag.insert(vtag.end(), o.v.size(), 0);
        else vtag.insert(vtag.end(), o.vtag.begin(), o.vtag.end());
    }
    if (!o.cuv.empty() || !cuv.empty()) {
        if (cuv.empty() && !hadUv) cuv.assign(cv.size(), {0, 0});
        if (o.cuv.empty()) cuv.insert(cuv.end(), o.cv.size(), {0, 0});
        else cuv.insert(cuv.end(), o.cuv.begin(), o.cuv.end());
    }
    if (!o.cn.empty() || !cn.empty()) {
        if (cn.empty() && !hadN) cn.assign(cv.size(), {0, 0, 1});
        if (o.cn.empty()) cn.insert(cn.end(), o.cv.size(), {0, 0, 1});
        else cn.insert(cn.end(), o.cn.begin(), o.cn.end());
    }
    v.insert(v.end(), o.v.begin(), o.v.end());
    const int cb = (int)cv.size();
    for (int c : o.cv) cv.push_back(c + vb);
    for (int f = 0; f < o.nf(); ++f) {
        fstart.push_back(o.fstart[f + 1] + cb);
        fmat.push_back(o.fmat[f] + mb);
        fobj.push_back(o.fobj[f] + ob);
    }
    mats.insert(mats.end(), o.mats.begin(), o.mats.end());
    objNames.insert(objNames.end(), o.objNames.begin(), o.objNames.end());
}

std::vector<int> PolyMesh::keepFaces(const std::vector<char>& keep) {
    PolyMesh out;
    out.mats = mats;
    out.objNames = objNames;
    std::vector<int> remap(v.size(), -1);
    std::vector<char> used(v.size(), 0);
    for (int f = 0; f < nf(); ++f)
        if (keep[f])
            for (int c = fstart[f]; c < fstart[f + 1]; ++c) used[cv[c]] = 1;
    for (size_t i = 0; i < v.size(); ++i) {
        if (!used[i]) continue;
        remap[i] = (int)out.v.size();
        out.v.push_back(v[i]);
        if (!vcol.empty()) out.vcol.push_back(vcol[i]);
        if (!vrm.empty()) out.vrm.push_back(vrm[i]);
        if (!vtag.empty()) out.vtag.push_back(vtag[i]);
    }
    for (int f = 0; f < nf(); ++f) {
        if (!keep[f]) continue;
        for (int c = fstart[f]; c < fstart[f + 1]; ++c) {
            out.cv.push_back(remap[cv[c]]);
            if (!cuv.empty()) out.cuv.push_back(cuv[c]);
            if (!cn.empty()) out.cn.push_back(cn[c]);
        }
        out.fstart.push_back((int)out.cv.size());
        out.fmat.push_back(fmat[f]);
        out.fobj.push_back(fobj[f]);
    }
    *this = std::move(out);
    return remap;
}

// ---------------------------------------------------------------- OBJ
static std::vector<std::string> lines(const std::string& text) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < text.size()) {
        size_t j = text.find('\n', i);
        if (j == std::string::npos) j = text.size();
        std::string l = text.substr(i, j - i);
        if (!l.empty() && l.back() == '\r') l.pop_back();
        out.push_back(l);
        i = j + 1;
    }
    return out;
}

static std::vector<Material> loadMtl(const fs::path& path) {
    std::vector<Material> out;
    if (!fs::exists(path)) return out;
    const fs::path dir = path.parent_path();
    for (const std::string& l : lines(readText(path))) {
        const std::string s = strip(l);
        if (s.empty() || s[0] == '#') continue;
        const size_t sp = s.find_first_of(" \t");
        const std::string key = s.substr(0, sp), rest = sp == std::string::npos ? "" : strip(std::string_view(s).substr(sp));
        if (key == "newmtl") {
            out.push_back({});
            out.back().name = rest;
            out.back().color[0] = out.back().color[1] = out.back().color[2] = 0.8;
            continue;
        }
        if (out.empty()) continue;
        Material& m = out.back();
        auto t = splitWs(rest);
        auto file = [&] { return pathStr((dir / u8path(rest)).lexically_normal()); };
        if (key == "Kd" && t.size() >= 3) for (int k = 0; k < 3; ++k) m.color[k] = toDouble(t[k]);
        else if (key == "Pr" && !t.empty()) m.rough = toDouble(t[0]);
        else if (key == "Pm" && !t.empty()) m.metal = toDouble(t[0]);
        else if (key == "map_Kd") m.colorTex = file();
        else if (key == "map_Pr") m.roughTex = file();
        else if (key == "map_Pm") m.metalTex = file();
        else if (key == "map_Bump" || key == "bump" || key == "norm") m.normalTex = file();
    }
    return out;
}

PolyMesh loadObj(const std::string& path) {
    PolyMesh m;
    const fs::path p = u8path(path);
    std::vector<V3> vt3;
    std::vector<std::array<double, 2>> vts;
    std::vector<V3> vns;
    std::vector<std::array<float, 4>> cols;
    bool anyCol = false;
    int curMat = -1, curObj = -1;
    std::map<std::string, int> matIndex;
    auto objectNamed = [&](const std::string& n) {
        m.objNames.push_back(n);
        curObj = (int)m.objNames.size() - 1;
    };
    std::vector<Material> lib;
    bool anyUv = false, anyN = false;
    struct F { std::vector<int> v, t, n; int mat, obj; };
    std::vector<F> faces;
    for (const std::string& l : lines(readText(p))) {
        if (l.size() < 2) continue;
        if (l[0] == 'v' && l[1] == ' ') {
            auto t = splitWs(l);
            const double x = toDouble(t[1]), y = toDouble(t[2]), z = toDouble(t[3]);
            vt3.push_back({x, -z, y});
            if (t.size() >= 7) {
                anyCol = true;
                cols.push_back({(float)srgbToLinear(toDouble(t[4])), (float)srgbToLinear(toDouble(t[5])), (float)srgbToLinear(toDouble(t[6])), 1.0f});
            } else {
                cols.push_back({1, 1, 1, 1});
            }
        } else if (l[0] == 'v' && l[1] == 't') {
            auto t = splitWs(l);
            vts.push_back({toDouble(t[1]), t.size() > 2 ? toDouble(t[2]) : 0.0});
        } else if (l[0] == 'v' && l[1] == 'n') {
            auto t = splitWs(l);
            vns.push_back(normalized(V3{toDouble(t[1]), -toDouble(t[3]), toDouble(t[2])}));
        } else if (startsWith(l, "o ") || startsWith(l, "g ")) {
            const std::string n = strip(std::string_view(l).substr(2));
            if (curObj < 0 || m.objNames[curObj] != n) objectNamed(n);
        } else if (startsWith(l, "mtllib")) {
            auto more = loadMtl(p.parent_path() / u8path(strip(std::string_view(l).substr(6))));
            lib.insert(lib.end(), more.begin(), more.end());
        } else if (startsWith(l, "usemtl")) {
            const std::string n = strip(std::string_view(l).substr(6));
            auto it = matIndex.find(n);
            if (it == matIndex.end()) {
                Material mt;
                mt.name = n;
                for (auto& x : lib)
                    if (x.name == n) mt = x;
                m.mats.push_back(mt);
                it = matIndex.emplace(n, (int)m.mats.size() - 1).first;
            }
            curMat = it->second;
        } else if (l[0] == 'f' && l[1] == ' ') {
            if (curObj < 0) objectNamed(pathStr(p.stem()));
            F f{{}, {}, {}, curMat, curObj};
            auto toks = splitWs(l);
            for (size_t k = 1; k < toks.size(); ++k) {
                int idx[3] = {0, 0, 0};
                size_t a = 0;
                for (int c = 0; c < 3; ++c) {
                    size_t b = toks[k].find('/', a);
                    std::string part = toks[k].substr(a, b == std::string::npos ? std::string::npos : b - a);
                    if (!part.empty()) {
                        const int n = c == 0 ? (int)vt3.size() : c == 1 ? (int)vts.size() : (int)vns.size();
                        const int i = (int)toInt(part);
                        idx[c] = i > 0 ? i : n + i + 1;
                    }
                    if (b == std::string::npos) break;
                    a = b + 1;
                }
                f.v.push_back(idx[0] - 1);
                f.t.push_back(idx[1] - 1);
                f.n.push_back(idx[2] - 1);
                anyUv |= idx[1] > 0;
                anyN |= idx[2] > 0;
            }
            faces.push_back(std::move(f));
        }
    }
    if (m.mats.empty() || std::any_of(faces.begin(), faces.end(), [](auto& f) { return f.mat < 0; })) {
        Material d;
        d.name = "Material";
        m.mats.push_back(d);
        for (auto& f : faces)
            if (f.mat < 0) f.mat = (int)m.mats.size() - 1;
    }
    m.v = vt3;
    if (anyCol) m.vcol = cols;
    for (auto& f : faces) {
        std::vector<std::array<double, 2>> uv;
        std::vector<V3> nn;
        for (size_t k = 0; k < f.v.size(); ++k) {
            uv.push_back(f.t[k] >= 0 && f.t[k] < (int)vts.size() ? vts[f.t[k]] : std::array<double, 2>{0, 0});
            nn.push_back(f.n[k] >= 0 && f.n[k] < (int)vns.size() ? vns[f.n[k]] : V3{0, 0, 1});
        }
        m.addFace(f.v, f.mat, f.obj, anyUv ? &uv : nullptr, anyN ? &nn : nullptr);
    }
    std::vector<char> keep(m.nf(), 1);
    m.keepFaces(keep);  // (Blender keeps only the vertices faces use)
    return m;
}

// ---------------------------------------------------------------- smooth fans
void smoothFans(PolyMesh& m) {
    if (m.cn.empty()) return;
    // Corners at one vertex join when their faces share an edge through it (no edge is marked sharp).
    const int nc = (int)m.cv.size();
    std::vector<int> par(nc);
    std::iota(par.begin(), par.end(), 0);
    std::function<int(int)> find = [&](int i) {
        while (par[i] != i) i = par[i] = par[par[i]];
        return i;
    };
    std::unordered_map<uint64_t, std::vector<int>> edgeCorners;
    auto ekey = [](int a, int b) { return a < b ? ((uint64_t)a << 32) | (uint32_t)b : ((uint64_t)b << 32) | (uint32_t)a; };
    for (int f = 0; f < m.nf(); ++f) {
        const int s = m.fstart[f], n = m.fsize(f);
        for (int k = 0; k < n; ++k) {
            const int c = s + k, c2 = s + (k + 1) % n;
            auto& e = edgeCorners[ekey(m.cv[c], m.cv[c2])];
            e.push_back(c);
            e.push_back(c2);
        }
    }
    for (auto& [k, cs] : edgeCorners)
        for (size_t i = 0; i < cs.size(); ++i)
            for (size_t j = i + 1; j < cs.size(); ++j)
                if (m.cv[cs[i]] == m.cv[cs[j]]) {
                    const int a = find(cs[i]), b = find(cs[j]);
                    if (a != b) par[a] = b;
                }
    std::unordered_map<int, V3> sum;
    for (int c = 0; c < nc; ++c) sum[find(c)] += m.cn[c];
    for (int c = 0; c < nc; ++c) m.cn[c] = normalized(sum[find(c)]);
}

// ---------------------------------------------------------------- weld, islands
size_t weld(PolyMesh& m, double dist) {
    const size_t n = m.v.size();
    std::vector<int> target(n);
    std::iota(target.begin(), target.end(), 0);
    std::unordered_map<uint64_t, std::vector<int>> grid;
    const double cell = std::max(dist, 1e-12);
    auto key = [](int64_t x, int64_t y, int64_t z) { return ((uint64_t)(x & 0x1FFFFF) << 42) | ((uint64_t)(y & 0x1FFFFF) << 21) | (uint64_t)(z & 0x1FFFFF); };
    for (size_t i = 0; i < n; ++i) {
        const V3 p = m.v[i];
        const int64_t cx = (int64_t)std::floor(p.x / cell), cy = (int64_t)std::floor(p.y / cell), cz = (int64_t)std::floor(p.z / cell);
        int found = -1;
        for (int dx = -1; dx <= 1 && found < 0; ++dx)
            for (int dy = -1; dy <= 1 && found < 0; ++dy)
                for (int dz = -1; dz <= 1 && found < 0; ++dz) {
                    auto it = grid.find(key(cx + dx, cy + dy, cz + dz));
                    if (it == grid.end()) continue;
                    for (int j : it->second)
                        if (norm(m.v[j] - p) <= dist) {
                            found = j;
                            break;
                        }
                }
        if (found >= 0) target[i] = found;
        else grid[key(cx, cy, cz)].push_back((int)i);
    }
    for (int& c : m.cv) c = target[c];
    // Faces: drop repeated corners; faces under 3 corners go.
    PolyMesh out = m;
    out.cv.clear();
    out.cuv.clear();
    out.cn.clear();
    out.fstart = {0};
    out.fmat.clear();
    out.fobj.clear();
    for (int f = 0; f < m.nf(); ++f) {
        std::vector<int> vs;
        std::vector<std::array<double, 2>> uv;
        std::vector<V3> nn;
        for (int c = m.fstart[f]; c < m.fstart[f + 1]; ++c) {
            if (!vs.empty() && vs.back() == m.cv[c]) continue;
            vs.push_back(m.cv[c]);
            if (!m.cuv.empty()) uv.push_back(m.cuv[c]);
            if (!m.cn.empty()) nn.push_back(m.cn[c]);
        }
        while (vs.size() > 1 && vs.back() == vs.front()) {
            vs.pop_back();
            if (!uv.empty()) uv.pop_back();
            if (!nn.empty()) nn.pop_back();
        }
        if (vs.size() < 3) continue;
        out.addFace(vs, m.fmat[f], m.fobj[f], m.cuv.empty() ? nullptr : &uv, m.cn.empty() ? nullptr : &nn);
    }
    std::vector<char> keep(out.nf(), 1);
    out.keepFaces(keep);  // drops the merged-away vertices
    m = std::move(out);
    return m.v.size();
}

std::vector<int> islands(const PolyMesh& m) {
    std::vector<int> par(m.v.size());
    std::iota(par.begin(), par.end(), 0);
    std::function<int(int)> find = [&](int i) {
        while (par[i] != i) i = par[i] = par[par[i]];
        return i;
    };
    for (int f = 0; f < m.nf(); ++f)
        for (int c = m.fstart[f] + 1; c < m.fstart[f + 1]; ++c) {
            const int a = find(m.cv[c - 1]), b = find(m.cv[c]);
            if (a != b) par[a] = b;
        }
    std::vector<int> lab(m.v.size());
    for (size_t i = 0; i < m.v.size(); ++i) lab[i] = find((int)i);
    return lab;
}

void triangulate(const PolyMesh& m, std::vector<std::array<int, 3>>& tris, std::vector<int>& triFace) {
    tris.clear();
    triFace.clear();
    for (int f = 0; f < m.nf(); ++f)
        for (int c = m.fstart[f] + 1; c + 1 < m.fstart[f + 1]; ++c) {
            tris.push_back({m.fstart[f], c, c + 1});
            triFace.push_back(f);
        }
}

// ---------------------------------------------------------------- decimation
void decimateParts(PolyMesh& m, const std::vector<double>& want) {
    PolyMesh out;
    out.mats = m.mats;
    out.objNames = m.objNames;
    out.vcol.clear();
    // Faces per part.
    std::vector<std::vector<int>> partFaces(m.objNames.size());
    for (int f = 0; f < m.nf(); ++f) partFaces[m.fobj[f]].push_back(f);
    std::vector<int> vmap(m.v.size(), -1);
    auto copyVertex = [&](int i) {
        if (vmap[i] < 0) {
            vmap[i] = (int)out.v.size();
            out.v.push_back(m.v[i]);
            if (!m.vcol.empty()) out.vcol.push_back(m.vcol[i]);
            if (!m.vrm.empty()) out.vrm.push_back(m.vrm[i]);
            if (!m.vtag.empty()) out.vtag.push_back(m.vtag[i]);
        }
        return vmap[i];
    };
    for (size_t part = 0; part < partFaces.size(); ++part) {
        const auto& faces = partFaces[part];
        size_t ntri = 0;
        for (int f : faces) ntri += m.fsize(f) - 2;
        const bool touch = part < want.size() && want[part] > 0 && want[part] < ntri;
        if (!touch) {
            for (int f : faces) {
                std::vector<int> vs;
                std::vector<std::array<double, 2>> uv;
                std::vector<V3> nn;
                for (int c = m.fstart[f]; c < m.fstart[f + 1]; ++c) {
                    vs.push_back(copyVertex(m.cv[c]));
                    if (!m.cuv.empty()) uv.push_back(m.cuv[c]);
                    if (!m.cn.empty()) nn.push_back(m.cn[c]);
                }
                out.addFace(vs, m.fmat[f], m.fobj[f], m.cuv.empty() ? nullptr : &uv, m.cn.empty() ? nullptr : &nn);
            }
            continue;
        }
        // One vertex per distinct corner (position + UV + normal + material); the simplifier keeps seams where
        // corners share a position.
        struct Key { int v, mat; double u, w; float nx, ny, nz; bool operator<(const Key& o) const { return std::tie(v, mat, u, w, nx, ny, nz) < std::tie(o.v, o.mat, o.u, o.w, o.nx, o.ny, o.nz); } };
        std::map<Key, uint32_t> cornerIndex;
        std::vector<Key> keys;
        std::vector<uint32_t> idx;
        for (int f : faces)
            for (int c = m.fstart[f] + 1; c + 1 < m.fstart[f + 1]; ++c)
                for (int cc : {m.fstart[f], c, c + 1}) {
                    Key k{m.cv[cc], m.fmat[f], m.cuv.empty() ? 0.0 : m.cuv[cc][0], m.cuv.empty() ? 0.0 : m.cuv[cc][1],
                          m.cn.empty() ? 0.f : (float)m.cn[cc].x, m.cn.empty() ? 0.f : (float)m.cn[cc].y, m.cn.empty() ? 0.f : (float)m.cn[cc].z};
                    auto it = cornerIndex.find(k);
                    if (it == cornerIndex.end()) {
                        it = cornerIndex.emplace(k, (uint32_t)keys.size()).first;
                        keys.push_back(k);
                    }
                    idx.push_back(it->second);
                }
        std::vector<float> pos, attr;
        for (auto& k : keys) {
            pos.insert(pos.end(), {(float)m.v[k.v].x, (float)m.v[k.v].y, (float)m.v[k.v].z});
            attr.insert(attr.end(), {k.nx, k.ny, k.nz, (float)k.u, (float)k.w});
        }
        // Normals and UVs count toward the error, so curved surfaces keep their shading and the texture its layout.
        const float attrW[5] = {0.5f, 0.5f, 0.5f, 0.25f, 0.25f};
        std::vector<uint32_t> outIdx(idx.size());
        const size_t target = std::max<size_t>(3, (size_t)std::llround(want[part]) * 3);
        float err = 0;
        // (permissive: collapses may cross UV seams, as Blender's decimate does, else seam-heavy parts stay dense)
        const size_t n = meshopt_simplifyWithAttributes(outIdx.data(), idx.data(), idx.size(), pos.data(), keys.size(), sizeof(float) * 3,
                                                        attr.data(), sizeof(float) * 5, attrW, 5, nullptr, target, 1e9f,
                                                        meshopt_SimplifyPermissive, &err);
        outIdx.resize(n);
        for (size_t t = 0; t + 2 < outIdx.size(); t += 3) {
            std::vector<int> vs;
            std::vector<std::array<double, 2>> uv;
            std::vector<V3> nn;
            for (int k = 0; k < 3; ++k) {
                const Key& key = keys[outIdx[t + k]];
                vs.push_back(copyVertex(key.v));
                uv.push_back({key.u, key.w});
                nn.push_back(V3{key.nx, key.ny, key.nz});
            }
            out.addFace(vs, keys[outIdx[t]].mat, (int)part, m.cuv.empty() ? nullptr : &uv, m.cn.empty() ? nullptr : &nn);
        }
    }
    m = std::move(out);
}

// ---------------------------------------------------------------- edge splits
std::vector<int> splitEdges(PolyMesh& m, const std::vector<std::pair<int, int>>& edges) {
    auto ekey = [](int a, int b) { return a < b ? ((uint64_t)a << 32) | (uint32_t)b : ((uint64_t)b << 32) | (uint32_t)a; };
    std::unordered_map<uint64_t, char> cut;
    for (auto& e : edges) cut[ekey(e.first, e.second)] = 1;
    // Around each vertex, corners are joined when their faces share an uncut edge through that vertex.
    const int nc = (int)m.cv.size();
    std::vector<int> par(nc);
    std::iota(par.begin(), par.end(), 0);
    std::function<int(int)> find = [&](int i) {
        while (par[i] != i) i = par[i] = par[par[i]];
        return i;
    };
    std::vector<int> cornerFace(nc);
    for (int f = 0; f < m.nf(); ++f)
        for (int c = m.fstart[f]; c < m.fstart[f + 1]; ++c) cornerFace[c] = f;
    // Directed edge (v, w) -> corner at v of the face containing it.
    std::unordered_map<uint64_t, std::vector<int>> edgeCorners;  // undirected edge -> corners at both ends
    for (int f = 0; f < m.nf(); ++f) {
        const int s = m.fstart[f], n = m.fsize(f);
        for (int k = 0; k < n; ++k) {
            const int c = s + k, c2 = s + (k + 1) % n;
            edgeCorners[ekey(m.cv[c], m.cv[c2])].push_back(c);
            edgeCorners[ekey(m.cv[c], m.cv[c2])].push_back(c2);
        }
    }
    for (auto& [k, cs] : edgeCorners) {
        if (cut.count(k)) continue;
        // Join corners on the same vertex across the faces sharing this edge.
        for (size_t i = 0; i < cs.size(); ++i)
            for (size_t j = i + 1; j < cs.size(); ++j)
                if (m.cv[cs[i]] == m.cv[cs[j]]) {
                    const int a = find(cs[i]), b = find(cs[j]);
                    if (a != b) par[a] = b;
                }
    }
    // One vertex per (vertex, corner group); the first group keeps the original index.
    std::vector<int> origin(m.v.size());
    std::iota(origin.begin(), origin.end(), 0);
    std::unordered_map<int, int> groupVertex;
    std::vector<int> firstGroup(m.v.size(), -1);
    for (int c = 0; c < nc; ++c) {
        const int v = m.cv[c], g = find(c);
        auto it = groupVertex.find(g);
        if (it != groupVertex.end()) {
            m.cv[c] = it->second;
            continue;
        }
        int nv;
        if (firstGroup[v] < 0) {
            firstGroup[v] = g;
            nv = v;
        } else {
            nv = (int)m.v.size();
            m.v.push_back(m.v[v]);
            origin.push_back(origin[v]);
            if (!m.vcol.empty()) m.vcol.push_back(m.vcol[v]);
            if (!m.vrm.empty()) m.vrm.push_back(m.vrm[v]);
            if (!m.vtag.empty()) m.vtag.push_back(m.vtag[v]);
        }
        groupVertex[g] = nv;
        m.cv[c] = nv;
    }
    return origin;
}

}  // namespace tk
