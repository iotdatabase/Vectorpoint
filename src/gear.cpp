// Team gear built from the shaped body (see gear.h).
#include "gear.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <unordered_map>

namespace us {

namespace {

enum : uint32_t {
    kTorso = 1u << 0,
    kArmL = 1u << 1,
    kArmR = 1u << 2,
    kNeck = 1u << 3,
    kHead = 1u << 4,
    kHandL = 1u << 5,
    kHandR = 1u << 6,
    kLowerArmL = 1u << 7,
    kLowerArmR = 1u << 8,
    kThighL = 1u << 9,
    kThighR = 1u << 10,
    kCalfL = 1u << 11,
    kCalfR = 1u << 12,
    kPelvis = 1u << 13,
};
constexpr uint32_t kArms = kArmL | kArmR | kLowerArmL | kLowerArmR;
constexpr uint32_t kHands = kHandL | kHandR;
constexpr uint32_t kLegs = kThighL | kThighR | kCalfL | kCalfR;

float clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }

// Everything gear needs to know about the body for one build.
struct Ctx {
    const GearBody& b;
    const std::vector<float>& P;
    size_t n;
    float s;                    // body size relative to a 1.75 m adult
    std::vector<uint32_t> mask; // per bone: group bits
    std::unordered_map<std::string, int> bone;

    explicit Ctx(const GearBody& body) : b(body), P(*body.P), n(body.P->size() / 3), s(body.height / 1.75f) {
        const auto& bones = *b.bones;
        mask.assign(bones.size(), 0);
        for (size_t i = 0; i < bones.size(); ++i) {
            const std::string& nm = bones[i].name;
            bone[nm] = static_cast<int>(i);
            bool left = nm.size() > 2 && nm.compare(nm.size() - 2, 2, "_l") == 0;
            bool right = nm.size() > 2 && nm.compare(nm.size() - 2, 2, "_r") == 0;
            uint32_t m = 0;
            if (nm == "spine_01" || nm == "spine_02" || nm == "spine_03" || nm.rfind("clavicle", 0) == 0) m = kTorso;
            else if (nm == "pelvis") m = kPelvis;
            else if (nm == "neck_01") m = kNeck;
            else if (nm == "head") m = kHead;
            else if (nm.rfind("upperarm", 0) == 0) m = left ? kArmL : kArmR;
            else if (nm.rfind("lowerarm", 0) == 0) m = left ? kLowerArmL : kLowerArmR;
            else if (nm.rfind("hand", 0) == 0 || nm.rfind("thumb", 0) == 0 || nm.rfind("index", 0) == 0 ||
                     nm.rfind("middle", 0) == 0 || nm.rfind("ring", 0) == 0 || nm.rfind("pinky", 0) == 0)
                m = left ? kHandL : (right ? kHandR : 0);
            else if (nm.rfind("thigh", 0) == 0) m = left ? kThighL : kThighR;
            else if (nm.rfind("calf", 0) == 0) m = left ? kCalfL : kCalfR;
            mask[i] = m;
        }
    }
    Vec3 pos(uint32_t v) const { return {P[v * 3], P[v * 3 + 1], P[v * 3 + 2]}; }
    float w(uint32_t v, uint32_t groups) const {
        float sum = 0.0f;
        for (int q = 0; q < 4; ++q) {
            uint8_t j = (*b.joints)[v * 4 + q];
            if (j < mask.size() && (mask[j] & groups)) sum += (*b.weights)[v * 4 + q];
        }
        return sum;
    }
    Vec3 at(const char* name) const {
        auto it = bone.find(name);
        return it == bone.end() ? Vec3{} : (*b.bones)[static_cast<size_t>(it->second)].head;
    }
};

HumanMaterial gearMat(const char* base, int team) {
    HumanMaterial m;
    m.diffuse = std::string("@") + base + (team == 0 ? "_t" : "_ct");
    return m;
}

void pushVert(HumanBuild::Part& part, const Vec3& p, const Vec3& nrm, float u, float v, const uint8_t* j, const float* w) {
    part.pos.insert(part.pos.end(), {p.x, p.y, p.z});
    part.nrm.insert(part.nrm.end(), {nrm.x, nrm.y, nrm.z});
    part.uv.insert(part.uv.end(), {u, v});
    for (int q = 0; q < 4; ++q) part.joints.push_back(static_cast<float>(j[q]));
    for (int q = 0; q < 4; ++q) part.weights.push_back(w[q]);
}

// Box mapping: project onto the plane facing the dominant normal axis.
void boxUv(const Vec3& p, int axis, float scale, float& u, float& v) {
    if (axis == 0) {
        u = p.z * scale;
        v = -p.y * scale;
    } else if (axis == 1) {
        u = p.x * scale;
        v = p.z * scale;
    } else {
        u = p.x * scale;
        v = -p.y * scale;
    }
}
int dominantAxis(const Vec3& n) {
    float ax = std::fabs(n.x), ay = std::fabs(n.y), az = std::fabs(n.z);
    return ax > ay && ax > az ? 0 : (ay > az ? 1 : 2);
}

// A shell over the selected body vertices: the surface pushed out by off(v) along the normal, smoothed (Taubin, so it
// does not shrink) so it drapes over the body instead of tracing every muscle, and closed at its edges by a rim
// `thick` deep (drawn from both sides).
void addShell(const Ctx& c, const std::vector<char>& sel, const std::function<float(uint32_t)>& off, float thick,
              float uvScale, HumanBuild::Part& part, int smoothIters = 0) {
    const GearBody& b = c.b;
    std::vector<int> local(c.n, -1);
    std::vector<uint32_t> verts, tri;
    for (size_t t = 0; t + 2 < b.tris.size(); t += 3) {
        uint32_t v0 = b.tris[t], v1 = b.tris[t + 1], v2 = b.tris[t + 2];
        if (!sel[v0] || !sel[v1] || !sel[v2]) continue;
        for (uint32_t v : {v0, v1, v2}) {
            if (local[v] < 0) {
                local[v] = static_cast<int>(verts.size());
                verts.push_back(v);
            }
            tri.push_back(static_cast<uint32_t>(local[v]));
        }
    }
    if (tri.empty()) return;
    size_t nv = verts.size();
    std::vector<Vec3> O(nv);
    for (size_t i = 0; i < nv; ++i) O[i] = c.pos(verts[i]) + b.N[verts[i]] * off(verts[i]);

    // Undirected edges, kept by their lower vertex: the other end, how many triangles use it, and the first
    // direction seen (for the rim's winding).
    struct Edge {
        uint32_t other;
        uint32_t count;
        bool forward; // first seen as low -> high
    };
    std::vector<std::vector<Edge>> edges(nv);
    for (size_t t = 0; t < tri.size(); t += 3)
        for (int k = 0; k < 3; ++k) {
            uint32_t x = tri[t + k], y = tri[t + (k + 1) % 3];
            uint32_t lo = std::min(x, y), hi = std::max(x, y);
            bool found = false;
            for (Edge& e : edges[lo])
                if (e.other == hi) {
                    ++e.count;
                    found = true;
                    break;
                }
            if (!found) edges[lo].push_back({hi, 1, x == lo});
        }
    std::vector<std::vector<uint32_t>> nb(nv), bn(nv); // all neighbours, neighbours along the open edge
    for (uint32_t lo = 0; lo < nv; ++lo)
        for (const Edge& e : edges[lo]) {
            nb[lo].push_back(e.other);
            nb[e.other].push_back(lo);
            if (e.count == 1) {
                bn[lo].push_back(e.other);
                bn[e.other].push_back(lo);
            }
        }

    std::vector<Vec3> tmp(nv);
    for (int it = 0; it < smoothIters; ++it) {
        for (float f : {0.5f, -0.53f}) {
            for (size_t i = 0; i < nv; ++i) {
                if (nb[i].empty()) {
                    tmp[i] = O[i];
                    continue;
                }
                Vec3 avg{};
                for (uint32_t j : nb[i]) avg = avg + O[j];
                tmp[i] = O[i] + (avg / static_cast<float>(nb[i].size()) - O[i]) * f;
            }
            O.swap(tmp);
        }
    }
    // Smooth the outline too: the selection's edge follows the body's triangles in steps.
    for (int it = 0; it < (smoothIters > 0 ? 8 : 0); ++it) {
        tmp = O;
        for (size_t i = 0; i < nv; ++i)
            if (bn[i].size() == 2) tmp[i] = O[i] * 0.5f + (O[bn[i][0]] + O[bn[i][1]]) * 0.25f;
        O.swap(tmp);
    }
    // Never sink below most of the intended stand-off (smoothing pulls hollows outward and bumps in).
    if (smoothIters > 0)
        for (size_t i = 0; i < nv; ++i) {
            uint32_t v = verts[i];
            float want = off(v) * 0.85f, have = dot(O[i] - c.pos(v), b.N[v]);
            if (have < want) O[i] = O[i] + b.N[v] * (want - have);
        }
    // Normals of the shell itself (smooth, without the body's surface detail).
    std::vector<Vec3> SN(nv, Vec3{});
    for (size_t t = 0; t < tri.size(); t += 3) {
        Vec3 fn = cross(O[tri[t + 1]] - O[tri[t]], O[tri[t + 2]] - O[tri[t]]);
        for (int k = 0; k < 3; ++k) SN[tri[t + k]] = SN[tri[t + k]] + fn;
    }
    for (size_t i = 0; i < nv; ++i) {
        float l = length(SN[i]);
        SN[i] = l > 1e-12f ? SN[i] / l : b.N[verts[i]];
    }

    size_t reserveV = part.pos.size() / 3 + nv * 2;
    part.pos.reserve(reserveV * 3);
    part.nrm.reserve(reserveV * 3);
    part.uv.reserve(reserveV * 2);
    part.joints.reserve(reserveV * 4);
    part.weights.reserve(reserveV * 4);
    std::vector<int> vmap(nv * 3, -1);
    auto vert = [&](uint32_t i, int axis) -> uint32_t {
        int& slot = vmap[i * 3 + axis];
        if (slot >= 0) return static_cast<uint32_t>(slot);
        float u, t;
        boxUv(O[i], axis, uvScale, u, t);
        slot = static_cast<int>(part.pos.size() / 3);
        pushVert(part, O[i], SN[i], u, t, &(*b.joints)[verts[i] * 4], &(*b.weights)[verts[i] * 4]);
        return static_cast<uint32_t>(slot);
    };
    for (size_t t = 0; t < tri.size(); t += 3) {
        uint32_t i0 = tri[t], i1 = tri[t + 1], i2 = tri[t + 2];
        int axis = dominantAxis(cross(O[i1] - O[i0], O[i2] - O[i0]));
        part.idx.push_back(vert(i0, axis));
        part.idx.push_back(vert(i1, axis));
        part.idx.push_back(vert(i2, axis));
    }
    // Rim: a band from the shell back toward the body along each open edge.
    for (uint32_t lo = 0; lo < nv; ++lo)
        for (const Edge& e : edges[lo]) {
            if (e.count != 1) continue;
            uint32_t i0 = e.forward ? lo : e.other, i1 = e.forward ? e.other : lo;
            Vec3 oa = O[i0], ob = O[i1];
            Vec3 ia = oa - SN[i0] * thick, ib = ob - SN[i1] * thick;
            Vec3 rn = cross(SN[i0] + SN[i1], ob - oa);
            float l = length(rn);
            rn = l > 1e-9f ? rn / l : SN[i0];
            int axis = dominantAxis(rn);
            uint32_t base = static_cast<uint32_t>(part.pos.size() / 3);
            const Vec3 quad[4] = {oa, ob, ib, ia};
            const uint32_t src[4] = {verts[i0], verts[i1], verts[i1], verts[i0]};
            for (int k = 0; k < 4; ++k) {
                float u, t;
                boxUv(quad[k], axis, uvScale, u, t);
                pushVert(part, quad[k], rn, u, t, &(*b.joints)[src[k] * 4], &(*b.weights)[src[k] * 4]);
            }
            part.idx.insert(part.idx.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
            part.idx.insert(part.idx.end(), {base, base + 2, base + 1, base, base + 3, base + 2});
        }
}

// A box in a local frame (ax, ay, az unit axes; half extents), skinned like body vertex `skin`.
void addBox(const Ctx& c, const Vec3& centre, const Vec3& ax, const Vec3& ay, const Vec3& az, const Vec3& half, uint32_t skin,
            float uvScale, HumanBuild::Part& part) {
    const uint8_t* j = &(*c.b.joints)[skin * 4];
    const float* w = &(*c.b.weights)[skin * 4];
    const Vec3 axes[3] = {ax, ay, az};
    const float hs[3] = {half.x, half.y, half.z};
    for (int f = 0; f < 6; ++f) {
        int k = f / 2;
        float sign = (f % 2) ? -1.0f : 1.0f;
        Vec3 nrm = axes[k] * sign;
        Vec3 u = axes[(k + 1) % 3] * hs[(k + 1) % 3];
        Vec3 v = axes[(k + 2) % 3] * hs[(k + 2) % 3];
        Vec3 fc = centre + nrm * hs[k];
        Vec3 q[4] = {fc - u - v, fc + u - v, fc + u + v, fc - u + v};
        if (sign < 0.0f) std::swap(q[1], q[3]); // keep the winding facing out
        uint32_t base = static_cast<uint32_t>(c.b.P ? part.pos.size() / 3 : 0);
        float lu = 2.0f * hs[(k + 1) % 3] * uvScale, lv = 2.0f * hs[(k + 2) % 3] * uvScale;
        const float uvs[4][2] = {{0, 0}, {lu, 0}, {lu, lv}, {0, lv}};
        for (int i = 0; i < 4; ++i) pushVert(part, q[i], nrm, uvs[i][0], uvs[i][1], j, w);
        part.idx.insert(part.idx.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    }
}

// How far out each selected vertex must sit to clear the clothes over it: the furthest clothing point within a
// couple of centimetres of its normal line, plus `extra`. Zero where no clothes cover the body.
constexpr float kClothCell = 0.03f;
uint64_t clothKey(int x, int y, int z) {
    return (uint64_t(uint32_t(x + 4096)) << 42) | (uint64_t(uint32_t(y + 4096)) << 21) | uint64_t(uint32_t(z + 4096));
}

std::vector<float> clothClearance(const Ctx& c, const std::vector<char>& sel, float extra) {
    std::vector<float> need(c.n, 0.0f);
    const std::vector<Vec3>& cloth = c.b.cloth;
    if (cloth.empty() || c.b.clothGrid.empty()) return need;
    const float lat = 0.025f, reach = 0.10f;
    for (uint32_t v = 0; v < c.n; ++v) {
        if (!sel[v]) continue;
        Vec3 p = c.pos(v), n = c.b.N[v];
        float best = 0.0f;
        // Walk out along the normal and look at the cloth in the cells the line passes through.
        uint64_t last = ~0ull;
        for (float t = 0.005f; t <= reach; t += kClothCell * 0.5f) {
            Vec3 q = p + n * t;
            int cx = static_cast<int>(std::floor(q.x / kClothCell)), cy = static_cast<int>(std::floor(q.y / kClothCell)),
                cz = static_cast<int>(std::floor(q.z / kClothCell));
            uint64_t key = clothKey(cx, cy, cz);
            if (key == last) continue;
            last = key;
            auto it = c.b.clothGrid.find(key);
            if (it == c.b.clothGrid.end()) continue;
            for (uint32_t i : it->second) {
                Vec3 d = cloth[i] - p;
                float along = dot(d, n);
                if (along <= 0.0f || along > reach) continue;
                if (lengthSq(d) - along * along > lat * lat) continue;
                best = std::max(best, along);
            }
        }
        if (best > 0.0f) need[v] = best + extra;
    }
    return need;
}

// The body vertex nearest a point among those passing `ok`.
uint32_t nearestBody(const Ctx& c, const Vec3& p, const std::function<bool(uint32_t)>& ok) {
    uint32_t best = 0;
    float bd = 1e30f;
    for (uint32_t v = 0; v < c.n; ++v) {
        if (!c.b.isBody[v] || !ok(v)) continue;
        float d = lengthSq(c.pos(v) - p);
        if (d < bd) {
            bd = d;
            best = v;
        }
    }
    return best;
}

// The vertex furthest along `dir` within a small window around (x, y) (e.g. the front of the chest at that spot).
bool probe(const Ctx& c, float x, float y, const Vec3& dir, float window, const std::function<bool(uint32_t)>& ok, uint32_t& out) {
    float best = -1e30f;
    bool found = false;
    for (uint32_t v = 0; v < c.n; ++v) {
        if (!c.b.isBody[v] || !ok(v)) continue;
        Vec3 p = c.pos(v);
        if (std::fabs(p.y - y) > window) continue;
        if (std::fabs(dir.x) < 0.5f && std::fabs(p.x - x) > window) continue; // front/back probes stay near x
        float d = dot(p, dir);
        if (d > best) {
            best = d;
            out = v;
            found = true;
        }
    }
    return found;
}

// An upright frame facing a surface normal (flattened to horizontal so pouches hang straight).
void frameFacing(const Vec3& n, Vec3& ax, Vec3& ay, Vec3& az) {
    az = Vec3{n.x, 0.0f, n.z};
    float l = length(az);
    az = l > 1e-4f ? az / l : Vec3{0, 0, 1};
    ay = {0, 1, 0};
    ax = cross(ay, az);
}

} // namespace

void indexCloth(GearBody& b) {
    b.clothGrid.clear();
    for (uint32_t i = 0; i < b.cloth.size(); ++i) {
        const Vec3& q = b.cloth[i];
        b.clothGrid[clothKey(static_cast<int>(std::floor(q.x / kClothCell)), static_cast<int>(std::floor(q.y / kClothCell)),
                             static_cast<int>(std::floor(q.z / kClothCell)))]
            .push_back(i);
    }
}

void prepareGearBody(GearBody& b, const std::vector<uint32_t>& bodyTris) {
    const std::vector<float>& P = *b.P;
    size_t n = P.size() / 3;
    b.tris = bodyTris;
    b.N.assign(n, Vec3{});
    b.isBody.assign(n, 0);
    for (size_t t = 0; t + 2 < bodyTris.size(); t += 3) {
        uint32_t a = bodyTris[t], c1 = bodyTris[t + 1], c2 = bodyTris[t + 2];
        Vec3 pa{P[a * 3], P[a * 3 + 1], P[a * 3 + 2]};
        Vec3 pb{P[c1 * 3], P[c1 * 3 + 1], P[c1 * 3 + 2]};
        Vec3 pc{P[c2 * 3], P[c2 * 3 + 1], P[c2 * 3 + 2]};
        Vec3 fn = cross(pb - pa, pc - pa);
        for (uint32_t v : {a, c1, c2}) {
            b.N[v] = b.N[v] + fn;
            b.isBody[v] = 1;
        }
    }
    for (Vec3& nv : b.N) {
        float l = length(nv);
        if (l > 1e-12f) nv = nv / l;
    }
}

float HelmetFit::edgeAt(float z) const {
    float front = clamp01((z - cz) / (0.07f * s)), back = clamp01((cz - z) / (0.07f * s));
    return headTop - s * (0.100f - 0.022f * front + 0.035f * back);
}

HelmetFit fitHelmet(const GearBody& b) {
    Ctx c(b);
    HelmetFit h;
    h.s = c.s;
    std::vector<uint32_t> head;
    float top = -1e9f, zs = 0.0f;
    for (uint32_t v = 0; v < c.n; ++v) {
        if (!b.isBody[v] || c.w(v, kHead) < 0.6f) continue;
        head.push_back(v);
        top = std::max(top, c.P[v * 3 + 1]);
        zs += c.P[v * 3 + 2];
    }
    if (head.size() < 50) return h;
    h.headTop = top;
    h.cz = zs / static_cast<float>(head.size());
    for (uint32_t v : head)
        if (c.P[v * 3 + 1] > h.edgeAt(c.P[v * 3 + 2])) h.covered.push_back(v);
    h.ok = h.covered.size() > 30;
    return h;
}

void flattenHair(const GearBody& b, const HelmetFit& h, std::vector<float>& pos) {
    if (!h.ok) return;
    Ctx c(b);
    for (size_t i = 0; i + 2 < pos.size(); i += 3) {
        Vec3 p{pos[i], pos[i + 1], pos[i + 2]};
        if (p.y < h.edgeAt(p.z) + 0.004f) continue; // below the helmet's edge: hair shows as it is
        uint32_t best = h.covered[0];
        float bd = 1e30f;
        for (uint32_t v : h.covered) {
            float d = lengthSq(c.pos(v) - p);
            if (d < bd) {
                bd = d;
                best = v;
            }
        }
        if (bd > 0.08f * 0.08f) continue;
        Vec3 n = b.N[best];
        float out = dot(p - c.pos(best), n);
        if (out > h.room) p = p - n * (out - h.room);
        pos[i] = p.x;
        pos[i + 1] = p.y;
        pos[i + 2] = p.z;
    }
}

void buildGear(const GearBody& b, const HumanGear& g, int team, std::vector<HumanBuild::Part>& out) {
    if (!b.P || !b.joints || !b.weights || !b.bones || b.N.empty()) return;
    Ctx c(b);
    const float s = c.s;
    const char* tag = team == 0 ? "_t" : "_ct";
    auto newPart = [&](const char* name, const char* mat) {
        HumanBuild::Part p;
        p.name = std::string("gear/") + name + tag;
        p.mat = gearMat(mat, team);
        p.team = team;
        return p;
    };
    auto flush = [&](HumanBuild::Part& p) {
        if (!p.idx.empty()) out.push_back(std::move(p));
    };
    const Vec3 pelvis = c.at("pelvis"), sp1 = c.at("spine_01"), sp2 = c.at("spine_02"), sp3 = c.at("spine_03");
    const Vec3 neck = c.at("neck_01"), armL = c.at("upperarm_l");

    // ---- Plate carrier: a band round the torso from the lower ribs to the collar, with shoulder straps; raised
    // front and back plates; magazine pouches, an admin pouch and a radio.
    if (g.vest) {
        float yBot = sp1.y + (sp2.y - sp1.y) * 0.5f, yTop = neck.y + 0.05f * s;
        float shoulderX = std::fabs(armL.x) - 0.045f * s;
        std::vector<char> sel(c.n, 0);
        for (uint32_t v = 0; v < c.n; ++v) {
            if (!b.isBody[v]) continue;
            float x = c.P[v * 3], y = c.P[v * 3 + 1];
            if (y < yBot || y > yTop) continue;
            if (c.w(v, kTorso | kPelvis) < 0.55f || c.w(v, kArms) > 0.2f || c.w(v, kNeck | kHead) > 0.15f) continue;
            if (std::fabs(x) > shoulderX && y > sp3.y) continue; // straps stay off the shoulder muscle
            sel[v] = 1;
        }
        // Sit outside whatever is worn underneath (a jacket stands further out than a T-shirt).
        std::vector<float> clear = clothClearance(c, sel, 0.012f + 0.004f);
        auto vestOff = [&](uint32_t v) { return std::max(0.032f, clear[v]); };
        auto plateOff = [&](uint32_t v) { return vestOff(v) + 0.018f; };
        HumanBuild::Part vest = newPart("vest", "vest");
        addShell(c, sel, vestOff, 0.012f, 4.0f, vest, 10);
        flush(vest);

        HumanBuild::Part plates = newPart("plates", "plate");
        for (int side = 0; side < 2; ++side) {
            float zs = side == 0 ? 1.0f : -1.0f;
            float top = neck.y - (side == 0 ? 0.075f : 0.05f) * s;
            std::vector<char> ps(c.n, 0);
            int count = 0;
            for (uint32_t v = 0; v < c.n; ++v) {
                if (!sel[v]) continue;
                float x = c.P[v * 3], y = c.P[v * 3 + 1];
                if (std::fabs(x) > 0.125f * s || y < yBot + 0.025f * s || y > top || b.N[v].z * zs < 0.35f) continue;
                ps[v] = 1;
                ++count;
            }
            if (count > 10) addShell(c, ps, plateOff, 0.018f, 4.0f, plates, 24); // near flat, like a plate
        }
        flush(plates);

        HumanBuild::Part pouches = newPart("pouches", "pouch");
        auto torsoOk = [&](uint32_t v) { return c.w(v, kTorso | kPelvis) > 0.5f && c.w(v, kArms) < 0.2f; };
        Vec3 ax, ay, az;
        uint32_t pv = 0;
        for (int i = -1; i <= 1; ++i) {
            if (!probe(c, i * 0.075f * s, yBot + 0.08f * s, {0, 0, 1}, 0.02f * s, torsoOk, pv)) continue;
            frameFacing(b.N[pv], ax, ay, az);
            Vec3 half{0.032f * s, 0.052f * s, 0.022f};
            addBox(c, c.pos(pv) + az * (plateOff(pv) + half.z), ax, ay, az, half, pv, 4.0f, pouches);
            // a flap on top of each pouch
            addBox(c, c.pos(pv) + az * (plateOff(pv) + half.z) + ay * (half.y + 0.004f), ax, ay, az,
                   {half.x + 0.002f, 0.006f, half.z + 0.003f}, pv, 4.0f, pouches);
        }
        if (probe(c, 0.0f, neck.y - 0.12f * s, {0, 0, 1}, 0.02f * s, torsoOk, pv)) {
            frameFacing(b.N[pv], ax, ay, az);
            addBox(c, c.pos(pv) + az * (plateOff(pv) + 0.016f), ax, ay, az, {0.07f * s, 0.035f * s, 0.016f}, pv, 4.0f, pouches);
        }
        if (probe(c, 0.09f * s, yBot + 0.10f * s, {0, 0, -1}, 0.025f * s, torsoOk, pv)) {
            frameFacing(b.N[pv], ax, ay, az);
            Vec3 half{0.034f * s, 0.065f * s, 0.03f};
            Vec3 centre = c.pos(pv) + az * (vestOff(pv) + half.z);
            addBox(c, centre, ax, ay, az, half, pv, 4.0f, pouches);
            addBox(c, centre + ay * (half.y + 0.07f * s) - ax * (half.x * 0.6f), ax, ay, az, {0.003f, 0.07f * s, 0.003f}, pv, 4.0f,
                   pouches); // radio antenna
        }
        flush(pouches);
    }

    // ---- Belt round the hips, a pouch on the left hip and a holster down the right thigh.
    if (g.belt) {
        float yc = pelvis.y + 0.075f * s, band = 0.022f * s;
        std::vector<char> sel(c.n, 0);
        for (uint32_t v = 0; v < c.n; ++v) {
            if (!b.isBody[v]) continue;
            float y = c.P[v * 3 + 1];
            if (std::fabs(y - yc) > band) continue;
            if (c.w(v, kPelvis | kTorso | kLegs) < 0.6f || c.w(v, kArms | kHands) > 0.05f) continue;
            sel[v] = 1;
        }
        std::vector<float> clear = clothClearance(c, sel, 0.012f + 0.003f);
        auto beltOff = [&](uint32_t v) { return std::max(0.022f, clear[v]); }; // over an untucked shirt too
        HumanBuild::Part belt = newPart("belt", "belt");
        addShell(c, sel, beltOff, 0.012f, 4.0f, belt, 4);
        Vec3 ax, ay, az;
        uint32_t pv = 0;
        auto hipOk = [&](uint32_t v) { return sel[v] != 0; };
        if (probe(c, 0.0f, yc, {1, 0, 0}, band, hipOk, pv)) {
            frameFacing(b.N[pv], ax, ay, az);
            addBox(c, c.pos(pv) + az * (beltOff(pv) + 0.02f), ax, ay, az, {0.03f, 0.045f * s, 0.02f}, pv, 4.0f, belt);
        }
        Vec3 thighR = c.at("thigh_r");
        auto thighOk = [&](uint32_t v) { return c.w(v, kThighR) > 0.6f && c.P[v * 3] < 0.0f; };
        if (probe(c, 0.0f, thighR.y - 0.17f * s, {-1, 0, 0}, 0.03f * s, thighOk, pv)) {
            frameFacing(b.N[pv], ax, ay, az);
            std::vector<char> one(c.n, 0);
            one[pv] = 1;
            float legClear = std::max(0.012f, clothClearance(c, one, 0.003f)[pv]);
            Vec3 centre = c.pos(pv) + az * (legClear + 0.022f);
            addBox(c, centre, ax, ay, az, {0.032f, 0.085f * s, 0.022f}, pv, 4.0f, belt);
            addBox(c, centre + ay * (0.085f * s + 0.025f), ax, ay, az, {0.022f, 0.025f, 0.016f}, pv, 4.0f, belt); // grip
        }
        flush(belt);
    }

    // ---- Helmet: a high-cut shell over the crown, clear of the brow and ears, with side rails and a front mount.
    if (g.helmet) {
        HelmetFit h = fitHelmet(b);
        if (h.ok) {
            std::vector<char> sel(c.n, 0);
            for (uint32_t v : h.covered) sel[v] = 1;
            auto off = [&](uint32_t v) {
                float y = c.P[v * 3 + 1], edge = h.edgeAt(c.P[v * 3 + 2]);
                return h.shell + 0.008f * clamp01((y - edge) / std::max(0.01f, h.headTop - edge));
            };
            HumanBuild::Part helmet = newPart("helmet", "helmet");
            addShell(c, sel, off, 0.010f, 3.0f, helmet, 3);
            flush(helmet);
            HumanBuild::Part fittings = newPart("helmet_fittings", "hard");
            Vec3 ax, ay, az;
            uint32_t pv = 0;
            auto onHelmet = [&](uint32_t v) { return sel[v] != 0; };
            if (probe(c, 0.0f, h.headTop - 0.04f * s, {0, 0, 1}, 0.02f * s, onHelmet, pv)) {
                frameFacing(b.N[pv], ax, ay, az);
                addBox(c, c.pos(pv) + az * (off(pv) + 0.010f), ax, ay, az, {0.022f, 0.018f, 0.010f}, pv, 4.0f, fittings);
            }
            for (int side = 0; side < 2; ++side) {
                Vec3 dir{side == 0 ? 1.0f : -1.0f, 0, 0};
                if (!probe(c, 0.0f, h.headTop - 0.075f * s, dir, 0.012f * s, onHelmet, pv)) continue;
                frameFacing(b.N[pv], ax, ay, az);
                addBox(c, c.pos(pv) + az * (off(pv) + 0.004f), ax, ay, az, {0.045f * s, 0.009f, 0.004f}, pv, 4.0f, fittings);
            }
            flush(fittings);
        }
    }

    // ---- Gloves: a close skin over both hands and up over the wrist.
    if (g.gloves) {
        Vec3 handL = c.at("hand_l"), handR = c.at("hand_r");
        std::vector<char> sel(c.n, 0);
        for (uint32_t v = 0; v < c.n; ++v) {
            if (!b.isBody[v]) continue;
            Vec3 p = c.pos(v);
            bool hand = c.w(v, kHands) > 0.5f;
            bool cuffL = c.w(v, kLowerArmL) > 0.5f && length(p - handL) < 0.055f * s;
            bool cuffR = c.w(v, kLowerArmR) > 0.5f && length(p - handR) < 0.055f * s;
            sel[v] = hand || cuffL || cuffR;
        }
        HumanBuild::Part gloves = newPart("gloves", "glove");
        addShell(c, sel, [&](uint32_t v) { return c.w(v, kHands) > 0.5f ? 0.0020f : 0.0035f; }, 0.0025f, 6.0f, gloves);
        flush(gloves);
    }

    // ---- Knee pads over the front of each knee.
    if (g.kneePads) {
        HumanBuild::Part pads = newPart("kneepads", "pad");
        for (int side = 0; side < 2; ++side) {
            Vec3 knee = c.at(side == 0 ? "calf_l" : "calf_r");
            uint32_t leg = side == 0 ? (kThighL | kCalfL) : (kThighR | kCalfR);
            std::vector<char> sel(c.n, 0);
            for (uint32_t v = 0; v < c.n; ++v) {
                if (!b.isBody[v]) continue;
                Vec3 p = c.pos(v);
                if (c.w(v, leg) < 0.8f || b.N[v].z < 0.3f) continue;
                Vec3 d = p - knee;
                float e = (d.x * d.x) / (0.06f * 0.06f * s * s) + (d.y * d.y) / (0.075f * 0.075f * s * s);
                if (e > 1.0f || d.z < 0.0f) continue;
                sel[v] = 1;
            }
            std::vector<float> clear = clothClearance(c, sel, 0.012f + 0.003f);
            addShell(c, sel, [&](uint32_t v) { return std::max(0.022f, clear[v]); }, 0.012f, 4.0f, pads, 4);
        }
        flush(pads);
    }
}

} // namespace us
