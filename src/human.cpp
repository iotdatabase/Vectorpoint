// Editable humans: reads humans/human.bin (written by tools/humanbuild.cpp) and builds a person from a HumanLook.
#include "human.h"
#include "gear.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <unordered_map>

namespace us {

namespace {

struct Reader {
    const uint8_t* p = nullptr;
    const uint8_t* end = nullptr;
    bool bad = false;

    template <class T> T get() {
        T v{};
        if (static_cast<size_t>(end - p) < sizeof(T)) {
            bad = true;
            p = end;
            return v;
        }
        std::memcpy(&v, p, sizeof(T));
        p += sizeof(T);
        return v;
    }
    std::string str() {
        uint16_t n = get<uint16_t>();
        if (static_cast<size_t>(end - p) < n) {
            bad = true;
            p = end;
            return {};
        }
        std::string s(reinterpret_cast<const char*>(p), n);
        p += n;
        return s;
    }
    template <class T> bool arr(std::vector<T>& out, size_t n) {
        if (n > (1u << 26)) {
            bad = true;
            return false;
        }
        size_t bytes = n * sizeof(T);
        if (static_cast<size_t>(end - p) < bytes) {
            bad = true;
            p = end;
            return false;
        }
        out.resize(n);
        if (bytes) std::memcpy(out.data(), p, bytes);
        p += bytes;
        return true;
    }
};

// A mesh fitted to the base mesh: each vertex is a weighted mix of three base vertices plus an offset that scales
// with the body (MakeHuman's .mhclo scheme). The body itself is the same with each vertex referring to itself.
struct FitMesh {
    std::vector<uint32_t> ref;  // 3 per vertex
    std::vector<float> wt;      // 3 per vertex
    std::vector<float> off;     // 3 per vertex, metres
    uint32_t sa[3]{}, sb[3]{};  // per axis: offset scale = |v[sa] - v[sb]| along that axis / sden
    float sden[3]{1, 1, 1};
    std::vector<uint32_t> rvVert; // render vertex -> mesh vertex (split at UV seams)
    std::vector<float> rvUv;      // 2 per render vertex
    std::vector<uint32_t> tris;   // render vertex indices
    std::vector<uint32_t> del;    // base vertices this garment covers (body triangles there are hidden)
    HumanMaterial mat;
    int zDepth = 0;
    uint32_t count() const { return static_cast<uint32_t>(ref.size() / 3); }
};

HumanMaterial readMaterial(Reader& r) {
    HumanMaterial m;
    m.diffuse = r.str();
    m.normal = r.str();
    m.ao = r.str();
    m.color.x = r.get<float>();
    m.color.y = r.get<float>();
    m.color.z = r.get<float>();
    m.transparent = r.get<uint8_t>() != 0;
    m.cull = r.get<uint8_t>() != 0;
    return m;
}

bool readFit(Reader& r, uint32_t nbase, FitMesh& m) {
    uint32_t n = r.get<uint32_t>();
    if (!r.arr(m.ref, size_t(n) * 3) || !r.arr(m.wt, size_t(n) * 3) || !r.arr(m.off, size_t(n) * 3)) return false;
    for (int c = 0; c < 3; ++c) {
        m.sa[c] = r.get<uint32_t>();
        m.sb[c] = r.get<uint32_t>();
        m.sden[c] = r.get<float>();
        if (m.sa[c] >= nbase || m.sb[c] >= nbase) return false;
    }
    uint32_t nrv = r.get<uint32_t>();
    if (!r.arr(m.rvVert, nrv) || !r.arr(m.rvUv, size_t(nrv) * 2)) return false;
    uint32_t ntri = r.get<uint32_t>();
    if (!r.arr(m.tris, size_t(ntri) * 3)) return false;
    uint32_t ndel = r.get<uint32_t>();
    if (!r.arr(m.del, ndel)) return false;
    m.mat = readMaterial(r);
    m.zDepth = r.get<int32_t>();
    if (r.bad) return false;
    for (uint32_t v : m.ref)
        if (v >= nbase) return false;
    for (uint32_t v : m.rvVert)
        if (v >= n) return false;
    for (uint32_t t : m.tris)
        if (t >= nrv) return false;
    for (uint32_t v : m.del)
        if (v >= nbase) return false;
    return true;
}

// Splits a 0..1 value into MakeHuman's low/average/high macro weights ("" = no target for that level).
struct Level {
    const char* name;
    float w;
};
void split3(float v, const char* lo, const char* mid, const char* hi, std::vector<Level>& out) {
    v = std::clamp(v, 0.0f, 1.0f);
    out.clear();
    if (v < 0.5f) {
        float l = (0.5f - v) * 2.0f;
        out.push_back({lo, l});
        out.push_back({mid, 1.0f - l});
    } else {
        float h = (v - 0.5f) * 2.0f;
        out.push_back({mid, 1.0f - h});
        out.push_back({hi, h});
    }
}

void fitPositions(const FitMesh& m, const std::vector<float>& P, std::vector<float>& out) {
    float s[3];
    for (int c = 0; c < 3; ++c) {
        float a = P[size_t(m.sa[c]) * 3 + c], b = P[size_t(m.sb[c]) * 3 + c];
        s[c] = m.sden[c] > 1e-9f ? std::fabs(a - b) / m.sden[c] : 1.0f;
    }
    uint32_t n = m.count();
    out.assign(size_t(n) * 3, 0.0f);
    for (uint32_t v = 0; v < n; ++v) {
        for (int c = 0; c < 3; ++c) {
            float acc = 0.0f;
            for (int k = 0; k < 3; ++k) acc += m.wt[v * 3 + k] * P[size_t(m.ref[v * 3 + k]) * 3 + c];
            out[size_t(v) * 3 + c] = acc + m.off[size_t(v) * 3 + c] * s[c];
        }
    }
}

} // namespace

struct HumanLibrary::Data {
    uint32_t nbase = 0;
    std::vector<float> base;
    FitMesh body;
    struct BoneDef {
        std::string name;
        int parent = -1;
        std::vector<uint32_t> head, tail;
        float roll = 0.0f;
    };
    std::vector<BoneDef> bones;
    std::vector<uint8_t> joints;  // 4 per base vertex
    std::vector<float> weights;   // 4 per base vertex
    struct Target {
        std::string name;
        float scale = 1.0f;
        std::vector<uint16_t> idx;
        std::vector<int16_t> d;
    };
    std::vector<Target> targets;
    std::unordered_map<std::string, int> targetIndex;
    struct Modifier {
        std::string group, name;
        std::vector<uint16_t> neg, pos;
    };
    std::vector<Modifier> mods;
    std::unordered_map<std::string, int> modIndex;
    std::vector<std::pair<std::string, HumanMaterial>> skins, eyeMats;
    struct Asset {
        std::string category, name;
        FitMesh mesh;
    };
    std::vector<Asset> assets;

    const Asset* asset(const std::string& cat, const std::string& name) const {
        for (const Asset& a : assets)
            if (a.category == cat && a.name == name) return &a;
        return nullptr;
    }
};

HumanLibrary::HumanLibrary() = default;
HumanLibrary::~HumanLibrary() = default;

bool HumanLibrary::ok() const { return d_ != nullptr; }
int HumanLibrary::baseVertexCount() const { return d_ ? static_cast<int>(d_->nbase) : 0; }

bool HumanLibrary::load(const std::string& path) {
    d_.reset();
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "rb") != 0 || !f) return false;
    std::vector<uint8_t> buf;
    std::fseek(f, 0, SEEK_END);
    long size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (size > 16) {
        buf.resize(static_cast<size_t>(size));
        if (std::fread(buf.data(), 1, buf.size(), f) != buf.size()) buf.clear();
    }
    std::fclose(f);
    if (buf.size() < 16 || std::memcmp(buf.data(), "USHM", 4) != 0) return false;

    auto d = std::make_unique<Data>();
    Reader r{buf.data() + 4, buf.data() + buf.size()};
    if (r.get<uint32_t>() != 1) return false;
    d->nbase = r.get<uint32_t>();
    if (d->nbase == 0 || d->nbase > 65535 || !r.arr(d->base, size_t(d->nbase) * 3)) return false;
    if (!readFit(r, d->nbase, d->body)) return false;

    uint32_t nb = r.get<uint32_t>();
    if (nb == 0 || nb > 255) return false;
    d->bones.resize(nb);
    for (uint32_t i = 0; i < nb; ++i) {
        Data::BoneDef& b = d->bones[i];
        b.name = r.str();
        b.parent = r.get<int32_t>();
        uint32_t nh = r.get<uint32_t>();
        if (!r.arr(b.head, nh)) return false;
        uint32_t nt = r.get<uint32_t>();
        if (!r.arr(b.tail, nt)) return false;
        b.roll = r.get<float>();
        if (b.parent >= static_cast<int>(i) || b.head.empty() || b.tail.empty()) return false;
        for (uint32_t v : b.head)
            if (v >= d->nbase) return false;
        for (uint32_t v : b.tail)
            if (v >= d->nbase) return false;
    }
    if (!r.arr(d->joints, size_t(d->nbase) * 4) || !r.arr(d->weights, size_t(d->nbase) * 4)) return false;
    for (uint8_t j : d->joints)
        if (j >= nb) return false;

    uint32_t nt = r.get<uint32_t>();
    if (nt > 65535) return false;
    d->targets.resize(nt);
    for (uint32_t i = 0; i < nt; ++i) {
        Data::Target& t = d->targets[i];
        t.name = r.str();
        t.scale = r.get<float>();
        uint32_t n = r.get<uint32_t>();
        if (!r.arr(t.idx, n) || !r.arr(t.d, size_t(n) * 3)) return false;
        for (uint16_t v : t.idx)
            if (v >= d->nbase) return false;
        d->targetIndex[t.name] = static_cast<int>(i);
    }

    uint32_t nm = r.get<uint32_t>();
    d->mods.resize(nm);
    for (uint32_t i = 0; i < nm; ++i) {
        Data::Modifier& m = d->mods[i];
        m.group = r.str();
        m.name = r.str();
        uint8_t nn = r.get<uint8_t>();
        if (!r.arr(m.neg, nn)) return false;
        uint8_t np = r.get<uint8_t>();
        if (!r.arr(m.pos, np)) return false;
        for (uint16_t t : m.neg)
            if (t >= nt) return false;
        for (uint16_t t : m.pos)
            if (t >= nt) return false;
        d->modIndex[m.name] = static_cast<int>(i);
    }

    uint32_t ns = r.get<uint32_t>();
    for (uint32_t i = 0; i < ns && !r.bad; ++i) {
        std::string name = r.str();
        d->skins.push_back({name, readMaterial(r)});
    }
    uint32_t ne = r.get<uint32_t>();
    for (uint32_t i = 0; i < ne && !r.bad; ++i) {
        std::string name = r.str();
        d->eyeMats.push_back({name, readMaterial(r)});
    }
    uint32_t na = r.get<uint32_t>();
    d->assets.resize(na);
    for (uint32_t i = 0; i < na; ++i) {
        Data::Asset& a = d->assets[i];
        a.category = r.str();
        a.name = r.str();
        if (!readFit(r, d->nbase, a.mesh)) return false;
    }
    if (r.bad || d->skins.empty()) return false;

    size_t s = path.find_last_of("\\/");
    folder_ = s == std::string::npos ? std::string() : path.substr(0, s + 1);
    d_ = std::move(d);
    return true;
}

std::vector<std::string> HumanLibrary::skins() const {
    std::vector<std::string> out;
    if (d_)
        for (const auto& s : d_->skins) out.push_back(s.first);
    return out;
}

std::vector<std::string> HumanLibrary::eyeColours() const {
    std::vector<std::string> out;
    if (d_)
        for (const auto& s : d_->eyeMats) out.push_back(s.first);
    return out;
}

std::vector<std::string> HumanLibrary::assets(const char* category) const {
    std::vector<std::string> out;
    if (d_)
        for (const auto& a : d_->assets)
            if (a.category == category) out.push_back(a.name);
    return out;
}

std::vector<std::string> HumanLibrary::modifiers() const {
    std::vector<std::string> out;
    if (d_)
        for (const auto& m : d_->mods) out.push_back(m.name);
    return out;
}

std::vector<std::string> HumanLibrary::textures(const HumanLook& look) const {
    std::vector<std::string> out;
    if (!d_) return out;
    auto push = [&](const HumanMaterial& m) {
        for (const std::string* t : {&m.diffuse, &m.normal, &m.ao})
            if (!t->empty() && (*t)[0] != '@' && std::find(out.begin(), out.end(), *t) == out.end()) out.push_back(*t);
    };
    const HumanMaterial* skin = &d_->skins[0].second;
    for (const auto& s : d_->skins)
        if (s.first == look.skin) skin = &s.second;
    push(*skin);
    for (const auto& e : d_->eyeMats)
        if (e.first == look.eyes) push(e.second);
    if (const Data::Asset* a = d_->asset("eyebrows", look.eyebrows)) push(a->mesh.mat);
    if (const Data::Asset* a = d_->asset("eyelashes", look.eyelashes)) push(a->mesh.mat);
    if (const Data::Asset* a = d_->asset("hair", look.hair)) push(a->mesh.mat);
    for (const std::string& c : look.clothes)
        if (const Data::Asset* a = d_->asset("clothes", c)) push(a->mesh.mat);
    return out;
}

bool HumanLibrary::hasModifier(const std::string& name) const { return d_ && d_->modIndex.count(name) != 0; }

bool HumanLibrary::build(const HumanLook& look, HumanBuild& out) const {
    out = HumanBuild{};
    if (!d_) return false;
    const Data& d = *d_;

    // 1. Target weights: the macro blend (sex, age, muscle, weight, height, proportions, ancestry) and the
    //    shape modifiers.
    std::vector<float> tw(d.targets.size(), 0.0f);
    auto add = [&](const std::string& name, float w) {
        if (w < 1e-4f) return;
        auto it = d.targetIndex.find(name);
        if (it != d.targetIndex.end()) tw[it->second] += w;
    };
    float g = std::clamp(look.gender, 0.0f, 1.0f);
    float a = (std::clamp(look.age, 0.5f, 1.0f) - 0.5f) * 2.0f;
    const Level genders[2] = {{"female", 1.0f - g}, {"male", g}};
    const Level ages[2] = {{"young", 1.0f - a}, {"old", a}};
    std::vector<Level> muscles, weights, heights, props;
    split3(look.muscle, "minmuscle", "averagemuscle", "maxmuscle", muscles);
    split3(look.weight, "minweight", "averageweight", "maxweight", weights);
    split3(look.height, "minheight", "", "maxheight", heights);
    split3(look.proportions, "uncommonproportions", "", "idealproportions", props);
    float race[3] = {std::max(0.0f, look.african), std::max(0.0f, look.asian), std::max(0.0f, look.caucasian)};
    float rs = race[0] + race[1] + race[2];
    if (rs < 1e-4f) race[0] = race[1] = race[2] = rs = 1.0f;
    const char* raceNames[3] = {"african", "asian", "caucasian"};
    for (const Level& ge : genders) {
        for (const Level& ag : ages) {
            float ga = ge.w * ag.w;
            if (ga < 1e-4f) continue;
            for (int k = 0; k < 3; ++k)
                add(std::string("macrodetails/") + raceNames[k] + "-" + ge.name + "-" + ag.name, ga * race[k] / rs);
            for (const Level& mu : muscles) {
                for (const Level& we : weights) {
                    float gamw = ga * mu.w * we.w;
                    if (gamw < 1e-4f) continue;
                    std::string mid = std::string(ge.name) + "-" + ag.name + "-" + mu.name + "-" + we.name;
                    add("macrodetails/universal-" + mid, gamw);
                    for (const Level& h : heights)
                        if (*h.name) add("macrodetails/height/" + mid + "-" + h.name, gamw * h.w);
                    for (const Level& p : props)
                        if (*p.name) add("macrodetails/proportions/" + mid + "-" + p.name, gamw * p.w);
                }
            }
        }
    }
    for (const auto& kv : look.shape) {
        auto it = d.modIndex.find(kv.first);
        if (it == d.modIndex.end()) continue;
        const Data::Modifier& m = d.mods[it->second];
        float v = std::clamp(kv.second, -1.0f, 1.0f);
        if (v < 0.0f)
            for (uint16_t t : m.neg) tw[t] += -v;
        else if (v > 0.0f)
            for (uint16_t t : m.pos) tw[t] += v;
    }

    // 2. Shape the base mesh.
    std::vector<float> P = d.base;
    for (size_t i = 0; i < d.targets.size(); ++i) {
        float w = tw[i];
        if (std::fabs(w) < 1e-5f) continue;
        const Data::Target& t = d.targets[i];
        float s = w * t.scale;
        for (size_t k = 0; k < t.idx.size(); ++k) {
            float* p = &P[size_t(t.idx[k]) * 3];
            p[0] += s * t.d[k * 3 + 0];
            p[1] += s * t.d[k * 3 + 1];
            p[2] += s * t.d[k * 3 + 2];
        }
    }

    // MakeHuman's origin is at the hips; the game's characters stand with their soles at y = 0.
    {
        float floorY = 1e9f;
        for (size_t v = 0; v < d.body.ref.size(); v += 3) floorY = std::min(floorY, P[size_t(d.body.ref[v]) * 3 + 1]);
        for (size_t v = 0; v < d.nbase; ++v) P[v * 3 + 1] -= floorY;
    }

    // 3. The skeleton sits on joint helpers that moved with the shape.
    auto mean = [&](const std::vector<uint32_t>& vs) {
        Vec3 c{};
        for (uint32_t v : vs) c = c + Vec3{P[v * 3], P[v * 3 + 1], P[v * 3 + 2]};
        return c / static_cast<float>(std::max<size_t>(1, vs.size()));
    };
    out.bones.resize(d.bones.size());
    for (size_t i = 0; i < d.bones.size(); ++i) {
        out.bones[i].name = d.bones[i].name;
        out.bones[i].parent = d.bones[i].parent;
        out.bones[i].head = mean(d.bones[i].head);
        out.bones[i].tail = mean(d.bones[i].tail);
    }

    // The shaped body as the gear generator sees it (normals, triangles, weights, bones, size).
    GearBody gb;
    gb.P = &P;
    gb.joints = &d.joints;
    gb.weights = &d.weights;
    gb.bones = &out.bones;
    {
        std::vector<uint32_t> bodyTris;
        bodyTris.reserve(d.body.tris.size());
        for (uint32_t t : d.body.tris) bodyTris.push_back(d.body.ref[size_t(d.body.rvVert[t]) * 3]);
        prepareGearBody(gb, bodyTris);
        float top = 0.0f;
        for (size_t v = 0; v < d.body.ref.size(); v += 3) top = std::max(top, P[size_t(d.body.ref[v]) * 3 + 1]);
        gb.height = std::max(1.0f, top);
    }
    HelmetFit helmetFit = fitHelmet(gb);

    // 4. Garments hide the body they cover.
    std::vector<const Data::Asset*> clothes;
    for (const std::string& c : look.clothes)
        if (const Data::Asset* as = d.asset("clothes", c)) clothes.push_back(as);
    std::stable_sort(clothes.begin(), clothes.end(),
                     [](const Data::Asset* x, const Data::Asset* y) { return x->mesh.zDepth < y->mesh.zDepth; });
    std::vector<char> hidden(d.nbase, 0);
    for (const Data::Asset* c : clothes)
        for (uint32_t v : c->mesh.del) hidden[v] = 1;

    // 5. Emit each fitted mesh: positions, smooth normals, UVs and skin weights (garments take theirs from the
    //    body vertices they are fitted to).
    auto emit = [&](const FitMesh& m, const std::string& name, const HumanMaterial& mat, bool isBody, int team = -1,
                    const HelmetFit* flatten = nullptr) {
        HumanBuild::Part part;
        part.name = name;
        part.mat = mat;
        part.zDepth = m.zDepth;
        part.team = team;
        std::vector<float> mp;
        fitPositions(m, P, mp);
        if (flatten) flattenHair(gb, *flatten, mp); // under a helmet
        uint32_t n = m.count();
        std::vector<float> mn(size_t(n) * 3, 0.0f);
        for (size_t t = 0; t + 2 < m.tris.size(); t += 3) {
            uint32_t ia = m.rvVert[m.tris[t]], ib = m.rvVert[m.tris[t + 1]], ic = m.rvVert[m.tris[t + 2]];
            Vec3 pa{mp[ia * 3], mp[ia * 3 + 1], mp[ia * 3 + 2]};
            Vec3 pb{mp[ib * 3], mp[ib * 3 + 1], mp[ib * 3 + 2]};
            Vec3 pc{mp[ic * 3], mp[ic * 3 + 1], mp[ic * 3 + 2]};
            Vec3 fn = cross(pb - pa, pc - pa);
            for (uint32_t v : {ia, ib, ic}) {
                mn[v * 3] += fn.x;
                mn[v * 3 + 1] += fn.y;
                mn[v * 3 + 2] += fn.z;
            }
        }
        std::vector<float> mj(size_t(n) * 4, 0.0f), mw(size_t(n) * 4, 0.0f);
        for (uint32_t v = 0; v < n; ++v) {
            int js[12];
            float ws[12];
            int cnt = 0;
            for (int k = 0; k < 3; ++k) {
                float wk = std::max(0.0f, m.wt[v * 3 + k]);
                if (wk <= 0.0f) continue;
                uint32_t b = m.ref[v * 3 + k];
                for (int q = 0; q < 4; ++q) {
                    float w = d.weights[size_t(b) * 4 + q] * wk;
                    if (w <= 0.0f) continue;
                    int j = d.joints[size_t(b) * 4 + q];
                    int f = 0;
                    while (f < cnt && js[f] != j) ++f;
                    if (f == cnt) {
                        js[cnt] = j;
                        ws[cnt] = 0.0f;
                        ++cnt;
                    }
                    ws[f] += w;
                }
            }
            // keep the four strongest
            for (int q = 0; q < 4 && q < cnt; ++q) {
                int best = q;
                for (int f = q + 1; f < cnt; ++f)
                    if (ws[f] > ws[best]) best = f;
                std::swap(js[q], js[best]);
                std::swap(ws[q], ws[best]);
            }
            float sum = 0.0f;
            for (int q = 0; q < 4 && q < cnt; ++q) sum += ws[q];
            if (sum <= 0.0f) {
                mw[v * 4] = 1.0f;
                continue;
            }
            for (int q = 0; q < 4 && q < cnt; ++q) {
                mj[v * 4 + q] = static_cast<float>(js[q]);
                mw[v * 4 + q] = ws[q] / sum;
            }
        }
        size_t nrv = m.rvVert.size();
        part.pos.resize(nrv * 3);
        part.nrm.resize(nrv * 3);
        part.uv.resize(nrv * 2);
        part.joints.resize(nrv * 4);
        part.weights.resize(nrv * 4);
        for (size_t r = 0; r < nrv; ++r) {
            uint32_t v = m.rvVert[r];
            Vec3 nn{mn[v * 3], mn[v * 3 + 1], mn[v * 3 + 2]};
            float l = length(nn);
            nn = l > 1e-12f ? nn / l : Vec3{0, 1, 0};
            for (int c = 0; c < 3; ++c) part.pos[r * 3 + c] = mp[size_t(v) * 3 + c];
            part.nrm[r * 3] = nn.x;
            part.nrm[r * 3 + 1] = nn.y;
            part.nrm[r * 3 + 2] = nn.z;
            part.uv[r * 2] = m.rvUv[r * 2];
            part.uv[r * 2 + 1] = m.rvUv[r * 2 + 1];
            for (int q = 0; q < 4; ++q) {
                part.joints[r * 4 + q] = mj[size_t(v) * 4 + q];
                part.weights[r * 4 + q] = mw[size_t(v) * 4 + q];
            }
        }
        part.idx.reserve(m.tris.size());
        for (size_t t = 0; t + 2 < m.tris.size(); t += 3) {
            if (isBody) {
                uint32_t a0 = m.ref[m.rvVert[m.tris[t]] * 3], a1 = m.ref[m.rvVert[m.tris[t + 1]] * 3],
                         a2 = m.ref[m.rvVert[m.tris[t + 2]] * 3];
                if (hidden[a0] && hidden[a1] && hidden[a2]) continue;
            }
            part.idx.push_back(m.tris[t]);
            part.idx.push_back(m.tris[t + 1]);
            part.idx.push_back(m.tris[t + 2]);
        }
        if (isBody) {
            out.minY = 1e9f;
            out.maxY = -1e9f;
            for (uint32_t v = 0; v < n; ++v) {
                out.minY = std::min(out.minY, mp[size_t(v) * 3 + 1]);
                out.maxY = std::max(out.maxY, mp[size_t(v) * 3 + 1]);
            }
        }
        if (!part.idx.empty()) out.parts.push_back(std::move(part));
    };

    const HumanMaterial* skin = &d.skins[0].second;
    for (const auto& s : d.skins)
        if (s.first == look.skin) skin = &s.second;
    emit(d.body, "body", *skin, true);

    if (const Data::Asset* eyes = d.asset("eyes", "high-poly")) {
        HumanMaterial em = eyes->mesh.mat;
        const HumanMaterial* colour = nullptr;
        for (const auto& e : d.eyeMats)
            if (e.first == look.eyes || (!colour && e.first == "brown")) colour = &e.second;
        if (colour) em = *colour;
        // The eye mesh carries a clear cornea over the eyeball: drawn opaque it would cover the iris in black.
        em.transparent = true;
        emit(eyes->mesh, "eyes", em, false);
    }
    struct Extra {
        const char* cat;
        const std::string* name;
    };
    const Extra extras[] = {{"eyebrows", &look.eyebrows}, {"eyelashes", &look.eyelashes}};
    for (const Extra& e : extras) {
        if (e.name->empty()) continue;
        if (const Data::Asset* as = d.asset(e.cat, *e.name)) {
            HumanMaterial m = as->mesh.mat;
            m.transparent = true; // brows and lashes are alpha cards
            emit(as->mesh, std::string(e.cat) + "/" + as->name, m, false);
        }
    }
    // Hair is pressed flat where a helmet sits on it; when only one side wears a helmet each side gets its own hair.
    if (const Data::Asset* hair = look.hair.empty() ? nullptr : d.asset("hair", look.hair)) {
        bool helmT = look.gear[0].helmet && helmetFit.ok, helmCT = look.gear[1].helmet && helmetFit.ok;
        std::string name = "hair/" + hair->name;
        if (helmT == helmCT) {
            emit(hair->mesh, name, hair->mesh.mat, false, -1, helmT ? &helmetFit : nullptr);
        } else {
            emit(hair->mesh, name, hair->mesh.mat, false, 0, helmT ? &helmetFit : nullptr);
            emit(hair->mesh, name, hair->mesh.mat, false, 1, helmCT ? &helmetFit : nullptr);
        }
    }
    for (const Data::Asset* c : clothes) emit(c->mesh, "clothes/" + c->name, c->mesh.mat, false);
    // Gear goes over the clothes: let it see where they are.
    for (const HumanBuild::Part& part : out.parts) {
        if (part.name.rfind("clothes/", 0) != 0) continue;
        for (size_t i = 0; i + 2 < part.pos.size(); i += 3) gb.cloth.push_back({part.pos[i], part.pos[i + 1], part.pos[i + 2]});
    }
    indexCloth(gb);
    buildGear(gb, look.gear[0], 0, out.parts);
    buildGear(gb, look.gear[1], 1, out.parts);
    return !out.parts.empty() && out.maxY > out.minY;
}

} // namespace us

namespace us {

namespace {
struct LookRng {
    uint64_t s;
    explicit LookRng(uint32_t seed) : s(0x9E3779B97F4A7C15ull ^ (uint64_t(seed) * 0xBF58476D1CE4E5B9ull)) { next(); }
    uint32_t next() {
        s = s * 6364136223846793005ull + 1442695040888963407ull;
        uint32_t x = static_cast<uint32_t>(((s >> 18) ^ s) >> 27), r = static_cast<uint32_t>(s >> 59);
        return (x >> r) | (x << ((32 - r) & 31));
    }
    float uni() { return (next() >> 8) * (1.0f / 16777216.0f); }
    float range(float a, float b) { return a + (b - a) * uni(); }
    float bell(float spread) { return (uni() + uni() + uni() - 1.5f) * spread; } // roughly normal, +-1.5 spread
    template <class T> const T& pick(const std::vector<T>& v) { return v[next() % v.size()]; }
};
} // namespace

HumanLook HumanLibrary::randomLook(uint32_t seed, bool terrorist) const {
    HumanLook L;
    if (!d_) return L;
    LookRng r(seed);
    bool female = r.uni() < 0.22f;
    L.gender = female ? r.range(0.0f, 0.12f) : r.range(0.88f, 1.0f);
    L.age = r.range(0.5f, 0.70f);                         // 25 .. 51 years
    L.muscle = std::clamp(0.62f + r.bell(0.22f), 0.3f, 0.95f);
    L.weight = std::clamp(0.5f + r.bell(0.18f), 0.3f, 0.75f);
    // MakeHuman's height range is wide (0.8 is over 2.2 m): keep people within real adult heights.
    L.height = female ? std::clamp(0.56f + r.bell(0.10f), 0.42f, 0.70f) : std::clamp(0.5f + r.bell(0.10f), 0.36f, 0.64f);
    L.proportions = r.range(0.5f, 0.85f);

    // Ancestry: mostly one dominant line with some mix.
    int main = static_cast<int>(r.next() % 3);
    float mix[3] = {r.uni() * 0.25f, r.uni() * 0.25f, r.uni() * 0.25f};
    mix[main] = 1.0f;
    L.african = mix[0];
    L.asian = mix[1];
    L.caucasian = mix[2];
    const char* anc[3] = {"african", "asian", "caucasian"};
    const char* ageName = L.age < 0.6f ? "young" : (L.age < 0.8f ? "middleage" : "old");
    std::string base = std::string(ageName) + "_" + anc[main] + "_" + (female ? "female" : "male");
    std::vector<std::string> skinChoices;
    for (const auto& s : d_->skins)
        if (s.first == base || (s.first.rfind(base, 0) == 0 && s.first.size() == base.size() + 1)) // e.g. ..._male2
            skinChoices.push_back(s.first);
    L.skin = skinChoices.empty() ? d_->skins[0].first : r.pick(skinChoices);

    std::vector<std::string> eyes;
    for (const auto& e : d_->eyeMats)
        if (main != 2 ? (e.first == "brown" || e.first == "brownlight") : true) eyes.push_back(e.first);
    if (!eyes.empty()) L.eyes = r.pick(eyes);

    auto have = [&](const char* cat, const char* name) { return d_->asset(cat, name) != nullptr; };
    std::vector<std::string> brows = assets("eyebrows");
    if (!brows.empty()) L.eyebrows = r.pick(brows);
    std::vector<std::string> hair;
    const char* maleHair[] = {"short01", "short02", "short03", "short04"};
    const char* femaleHair[] = {"bob01", "bob02", "ponytail01", "braid01", "short02"};
    if (female)
        for (const char* h : femaleHair) {
            if (have("hair", h)) hair.push_back(h);
        }
    else
        for (const char* h : maleHair) {
            if (have("hair", h)) hair.push_back(h);
        }
    if (!female && main == 0 && have("hair", "afro01")) hair.push_back("afro01");
    L.hair = (!female && r.uni() < 0.15f) || hair.empty() ? std::string() : r.pick(hair);

    // Face: small random departures on many features make every face its own.
    static const char* faceGroups[] = {"nose", "chin", "cheek", "mouth", "eyes", "ears", "head", "forehead", "eyebrows", "neck"};
    for (const auto& m : d_->mods) {
        bool face = false;
        for (const char* g : faceGroups) face |= m.group == g;
        if (!face || r.uni() > 0.4f) continue;
        float v = std::clamp(r.bell(0.45f), -0.45f, 0.45f);
        if (m.neg.empty()) v = std::fabs(v); // one-sided shapes (head-oval, chin-triangle, ...)
        L.shape.push_back({m.name, v});
    }

    // Team gear: counter-terrorists are kitted out alike; terrorists wear what they have.
    for (int t = 0; t < 2; ++t) {
        bool ct = t == 1;
        HumanGear& g = L.gear[t];
        g.vest = r.uni() < (ct ? 1.0f : 0.85f);
        g.helmet = r.uni() < (ct ? 0.9f : 0.45f);
        g.gloves = r.uni() < (ct ? 0.9f : 0.6f);
        g.kneePads = r.uni() < (ct ? 0.6f : 0.3f);
        g.belt = r.uni() < (ct ? 0.9f : 0.7f);
    }

    // Clothes under the gear.
    std::vector<std::vector<const char*>> outfits;
    if (female)
        outfits = {{"female_casualsuit01", "shoes03"}, {"female_elegantsuit01", "shoes04"}, {"female_sportsuit01", "shoes05"}};
    else if (terrorist)
        outfits = {{"male_casualsuit05", "shoes03"}, {"male_casualsuit03", "shoes02"}, {"male_casualsuit01", "shoes03"},
                   {"male_worksuit01", "shoes03"}};
    else
        outfits = {{"male_casualsuit01", "shoes03"}, {"male_casualsuit06", "shoes03"}, {"male_casualsuit02", "shoes06"}};
    for (const char* c : outfits[r.next() % outfits.size()])
        if (have("clothes", c)) L.clothes.push_back(c);
    return L;
}

} // namespace us
