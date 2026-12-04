#include "props.h"
#include "level.h"
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace us {
namespace {

uint32_t mix(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

// Stable random numbers per prop (same map -> same props).
float rnd(uint32_t seed, uint32_t k) { return (mix(seed * 0x9E3779B1u + k * 0x85EBCA77u + 0x165667B1u) & 0xFFFFFF) / float(0x1000000); }
float rndS(uint32_t seed, uint32_t k) { return rnd(seed, k) * 2.0f - 1.0f; }

float smooth01(float e0, float e1, float x) {
    float t = clampf((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

float latticeHash(int x, int y, int z, uint32_t seed) {
    uint32_t h = mix(static_cast<uint32_t>(x) * 73856093u ^ static_cast<uint32_t>(y) * 19349663u ^ static_cast<uint32_t>(z) * 83492791u ^ seed);
    return (h & 0xFFFFFF) / float(0x1000000);
}

// Smooth value noise in [0, 1).
float vnoise3(const Vec3& p, uint32_t seed) {
    int ix = static_cast<int>(std::floor(p.x)), iy = static_cast<int>(std::floor(p.y)), iz = static_cast<int>(std::floor(p.z));
    float fx = p.x - ix, fy = p.y - iy, fz = p.z - iz;
    fx = fx * fx * (3.0f - 2.0f * fx);
    fy = fy * fy * (3.0f - 2.0f * fy);
    fz = fz * fz * (3.0f - 2.0f * fz);
    float c[2][2][2];
    for (int a = 0; a < 2; ++a)
        for (int b = 0; b < 2; ++b)
            for (int d = 0; d < 2; ++d) c[a][b][d] = latticeHash(ix + a, iy + b, iz + d, seed);
    auto l = [](float a, float b, float t) { return a + (b - a) * t; };
    return l(l(l(c[0][0][0], c[1][0][0], fx), l(c[0][1][0], c[1][1][0], fx), fy), l(l(c[0][0][1], c[1][0][1], fx), l(c[0][1][1], c[1][1][1], fx), fy),
             fz);
}

// Yaw rotation plus scale and translation (local +X turns towards -Z as yaw grows).
struct Xform {
    Vec3 o{};
    float c = 1.0f, s = 0.0f;
    Vec3 sc{1.0f, 1.0f, 1.0f};
    Xform() = default;
    Xform(const Vec3& origin, float yaw, Vec3 scale = {1.0f, 1.0f, 1.0f}) : o(origin), c(std::cos(yaw)), s(std::sin(yaw)), sc(scale) {}
    Vec3 dir(const Vec3& d) const {
        Vec3 ds{d.x * sc.x, d.y * sc.y, d.z * sc.z};
        return {ds.x * c + ds.z * s, ds.y, -ds.x * s + ds.z * c};
    }
    Vec3 nrm(const Vec3& n) const {
        Vec3 ns{n.x / std::max(0.01f, sc.x), n.y / std::max(0.01f, sc.y), n.z / std::max(0.01f, sc.z)};
        Vec3 r{ns.x * c + ns.z * s, ns.y, -ns.x * s + ns.z * c};
        return lengthSq(r) > 1e-12f ? normalize(r) : Vec3{0, 1, 0};
    }
    Vec3 point(const Vec3& p) const { return o + dir(p); }
};

bool sideways(float yaw) { return std::fabs(std::sin(yaw)) > 0.70710678f; }

// Fills in tangents from the texture coordinates (per triangle dP/du and dP/dv, accumulated per vertex).
void computeTangents(std::vector<PropVertex>& v, const std::vector<uint32_t>& idx, size_t firstVertex, size_t firstIndex) {
    std::vector<Vec3> tu(v.size() - firstVertex), tv(v.size() - firstVertex);
    for (size_t i = firstIndex; i + 2 < idx.size(); i += 3) {
        const PropVertex &a = v[idx[i]], &b = v[idx[i + 1]], &c = v[idx[i + 2]];
        Vec3 e1 = b.pos - a.pos, e2 = c.pos - a.pos;
        float du1 = b.u - a.u, dv1 = b.v - a.v, du2 = c.u - a.u, dv2 = c.v - a.v;
        float det = du1 * dv2 - du2 * dv1;
        if (std::fabs(det) < 1e-12f) continue;
        float r = 1.0f / det;
        Vec3 sdir = (e1 * dv2 - e2 * dv1) * r;
        Vec3 tdir = (e2 * du1 - e1 * du2) * r;
        for (int k = 0; k < 3; ++k) {
            tu[idx[i + k] - firstVertex] += sdir;
            tv[idx[i + k] - firstVertex] += tdir;
        }
    }
    for (size_t i = firstVertex; i < v.size(); ++i) {
        PropVertex& p = v[i];
        Vec3 t = tu[i - firstVertex] - p.nrm * dot(p.nrm, tu[i - firstVertex]);
        if (lengthSq(t) < 1e-12f) t = cross(std::fabs(p.nrm.y) < 0.9f ? Vec3{0, 1, 0} : Vec3{1, 0, 0}, p.nrm);
        p.tan = normalize(t);
        p.tanSign = dot(cross(p.nrm, p.tan), tv[i - firstVertex]) < 0.0f ? -1.0f : 1.0f;
    }
}

// A rows x cols vertex grid (row-major, already appended at `first`) as triangles.
void gridIndices(std::vector<uint32_t>& idx, uint32_t first, int rows, int cols) {
    for (int r = 0; r + 1 < rows; ++r)
        for (int c = 0; c + 1 < cols; ++c) {
            uint32_t a = first + r * cols + c, b = a + 1, d = a + cols, e = d + 1;
            idx.insert(idx.end(), {a, d, e, a, e, b});
        }
}

// ---------------------------------------------------------------------------------------------
// Oil drum: a lathed shell (rolled rims at both ends, two rolling hoops), a lid with two bung caps, dents.
// ---------------------------------------------------------------------------------------------

void buildDrum(PropMeshes& m, const MapProp& pr, uint16_t id) {
    auto& V = m.verts[PropPaintedMetal];
    auto& I = m.inds[PropPaintedMetal];
    const size_t v0 = V.size(), i0 = I.size();
    const uint32_t seed = mix((pr.seed ? pr.seed : id) * 7919u + 0x51u);
    const float R = prop::kDrumRadius, H = prop::kDrumHeight;
    const float circ = kTwoPi * R; // the texture wraps exactly once around
    const Vec3 base{pr.x, pr.y, pr.z};

    // Profile (radius, height): bottom rim, body with two hoops, top rim curling over into the lid recess.
    std::vector<std::pair<float, float>> key = {{0.283f, 0.000f}, {0.293f, 0.004f}, {0.2995f, 0.012f}, {0.2985f, 0.021f}, {0.2925f, 0.028f}, {R, 0.036f}};
    for (float hy : {0.293f, 0.587f}) {
        key.push_back({R, hy - 0.024f});
        key.push_back({R + 0.0045f, hy - 0.011f});
        key.push_back({R + 0.0085f, hy});
        key.push_back({R + 0.0045f, hy + 0.011f});
        key.push_back({R, hy + 0.024f});
    }
    const float lidY = 0.866f;
    for (auto p : std::initializer_list<std::pair<float, float>>{{R, 0.844f}, {0.2945f, 0.853f}, {0.2995f, 0.862f}, {0.2995f, 0.872f},
                                                                 {0.2945f, 0.879f}, {0.2875f, 0.880f}, {0.2830f, 0.875f}, {0.2815f, lidY}})
        key.push_back(p);
    std::vector<std::pair<float, float>> prof;
    for (size_t k = 0; k < key.size(); ++k) {
        if (k > 0) {
            float dr = key[k].first - key[k - 1].first, dy = key[k].second - key[k - 1].second;
            int sub = static_cast<int>(std::sqrt(dr * dr + dy * dy) / 0.055f);
            for (int s = 1; s <= sub; ++s) {
                float t = s / float(sub + 1);
                prof.push_back({key[k - 1].first + dr * t, key[k - 1].second + dy * t});
            }
        }
        prof.push_back(key[k]);
    }

    const int segs = 32;
    const int rings = static_cast<int>(prof.size());
    const float spin = rnd(seed, 1) * kTwoPi; // where the dents and bungs fall
    const float uOff = rnd(seed, 2), vOff = rnd(seed, 3);
    struct Dent {
        float a, y, rad, depth;
    };
    std::vector<Dent> dents;
    int nd = rnd(seed, 4) < 0.6f ? (rnd(seed, 5) < 0.35f ? 2 : 1) : 0;
    for (int d = 0; d < nd; ++d)
        dents.push_back({rnd(seed, 10 + d) * kTwoPi, 0.12f + 0.62f * rnd(seed, 20 + d), 0.05f + 0.06f * rnd(seed, 30 + d), 0.007f + 0.013f * rnd(seed, 40 + d)});
    const int paint = std::clamp(pr.variant, 0, 5);
    const float rustBase = paint == 5 ? 0.62f : 0.08f + 0.22f * rnd(seed, 6);
    const float shade = 0.93f + 0.12f * rnd(seed, 7);

    std::vector<Vec3> P(static_cast<size_t>(rings) * (segs + 1));
    for (int i = 0; i < rings; ++i) {
        float r = prof[i].first, y = prof[i].second;
        bool body = y > 0.04f && y < 0.84f;
        for (int k = 0; k <= segs; ++k) {
            float a = (k % segs) * kTwoPi / segs;
            float rr = r;
            if (body) {
                rr += 0.0012f * (vnoise3({std::cos(a) * 3.0f, y * 5.0f, std::sin(a) * 3.0f}, seed) - 0.5f);
                for (const Dent& d : dents) {
                    float da = std::remainder(a - d.a, kTwoPi) * R, dy = y - d.y;
                    rr -= d.depth * std::exp(-(da * da + dy * dy) / (d.rad * d.rad));
                }
            }
            P[static_cast<size_t>(i) * (segs + 1) + k] = {std::cos(a) * rr, y, std::sin(a) * rr};
        }
    }
    auto at = [&](int i, int k) -> const Vec3& { return P[static_cast<size_t>(i) * (segs + 1) + k]; };
    const uint32_t shellFirst = static_cast<uint32_t>(V.size());
    for (int i = 0; i < rings; ++i) {
        for (int k = 0; k <= segs; ++k) {
            int kp = k == segs ? 1 : k + 1, km = k == 0 ? segs - 1 : k - 1;
            Vec3 ta = at(i, kp) - at(i, km);
            Vec3 tv = at(std::min(i + 1, rings - 1), k) - at(std::max(i - 1, 0), k);
            Vec3 n = normalize(cross(tv, ta));
            PropVertex pv;
            pv.pos = base + at(i, k);
            pv.nrm = n;
            pv.u = k / float(segs) + uOff;
            pv.v = (H - prof[i].second) / circ + vOff;
            pv.tint = {shade, shade, shade};
            float y = prof[i].second;
            pv.ao = 1.0f - 0.32f * std::max(0.0f, -n.y);                 // under the hoops and rims
            if (y > 0.86f && prof[i].first < R - 0.004f) pv.ao *= 0.78f; // inside the top rim
            pv.paint = static_cast<float>(paint);
            pv.rust = clampf(rustBase + 0.30f * (1.0f - smooth01(0.0f, 0.10f, y)) + 0.15f * smooth01(0.84f, 0.88f, y), 0.0f, 1.0f);
            pv.prop = id;
            V.push_back(pv);
        }
    }
    gridIndices(I, shellFirst, rings, segs + 1);

    // Lid: a flat disc in the rim's recess.
    const float lidR[] = {0.2815f, 0.255f, 0.215f, 0.16f, 0.10f, 0.045f, 0.0f};
    const int lr = static_cast<int>(sizeof(lidR) / sizeof(lidR[0]));
    const uint32_t lidFirst = static_cast<uint32_t>(V.size());
    for (int i = 0; i < lr; ++i) {
        for (int k = 0; k <= segs; ++k) {
            float a = (k % segs) * kTwoPi / segs;
            PropVertex pv;
            pv.pos = base + Vec3{std::cos(a) * lidR[i], lidY, std::sin(a) * lidR[i]};
            pv.nrm = {0, 1, 0};
            pv.u = std::cos(a) * lidR[i] / circ + uOff * 0.37f;
            pv.v = std::sin(a) * lidR[i] / circ + vOff * 0.53f;
            pv.tint = {shade, shade, shade};
            pv.ao = 0.72f + 0.28f * smooth01(0.2815f, 0.225f, lidR[i]);
            pv.paint = static_cast<float>(paint);
            pv.rust = clampf(rustBase + 0.25f * (1.0f - smooth01(0.20f, 0.27f, lidR[i])), 0.0f, 1.0f);
            pv.prop = id;
            V.push_back(pv);
        }
    }
    gridIndices(I, lidFirst, lr, segs + 1);

    // Bung caps (a 2-inch and a 3/4-inch plug) near the rim.
    const float bungR[2] = {0.029f, 0.017f};
    const float bungA[2] = {spin, spin + 2.4f + 0.5f * rnd(seed, 8)};
    for (int b = 0; b < 2; ++b) {
        Vec3 c{std::cos(bungA[b]) * 0.212f, lidY, std::sin(bungA[b]) * 0.212f};
        const int bs = 12;
        const float h = 0.009f;
        uint32_t first = static_cast<uint32_t>(V.size());
        for (int ring = 0; ring < 3; ++ring) {
            for (int k = 0; k <= bs; ++k) {
                float a = (k % bs) * kTwoPi / bs;
                float rr = ring == 2 ? bungR[b] * 0.55f : bungR[b];
                float yy = ring == 0 ? 0.0f : h;
                PropVertex pv;
                pv.pos = base + c + Vec3{std::cos(a) * rr, yy, std::sin(a) * rr};
                pv.nrm = ring == 0 ? Vec3{std::cos(a), 0.0f, std::sin(a)} : normalize(Vec3{std::cos(a) * (ring == 1 ? 0.6f : 0.0f), 1.0f, std::sin(a) * (ring == 1 ? 0.6f : 0.0f)});
                pv.u = (c.x + std::cos(a) * rr) / circ + 0.21f;
                pv.v = (c.z + std::sin(a) * rr) / circ + 0.13f + yy;
                pv.tint = {shade * 0.9f, shade * 0.9f, shade * 0.9f};
                pv.ao = ring == 0 ? 0.7f : 1.0f;
                pv.paint = static_cast<float>(paint);
                pv.rust = clampf(rustBase + 0.2f, 0.0f, 1.0f);
                pv.prop = id;
                V.push_back(pv);
            }
        }
        gridIndices(I, first, 3, bs + 1);
        uint32_t centre = static_cast<uint32_t>(V.size());
        PropVertex pv = V[first + 2 * (bs + 1)];
        pv.pos = base + c + Vec3{0.0f, h, 0.0f};
        pv.nrm = {0, 1, 0};
        V.push_back(pv);
        for (int k = 0; k < bs; ++k) I.insert(I.end(), {centre, first + 2 * (bs + 1) + k + 1, first + 2 * (bs + 1) + k});
    }
    const float sx = std::max(0.1f, pr.scaleX), sy = std::max(0.1f, pr.scaleY), sz = std::max(0.1f, pr.scaleZ);
    if (std::fabs(sx - 1.0f) > 1e-4f || std::fabs(sy - 1.0f) > 1e-4f || std::fabs(sz - 1.0f) > 1e-4f) {
        for (size_t vi = v0; vi < V.size(); ++vi) {
            Vec3 rel = V[vi].pos - base;
            V[vi].pos = base + Vec3{rel.x * sx, rel.y * sy, rel.z * sz};
            Vec3 nn{V[vi].nrm.x / sx, V[vi].nrm.y / sy, V[vi].nrm.z / sz};
            V[vi].nrm = lengthSq(nn) > 1e-12f ? normalize(nn) : Vec3{0, 1, 0};
        }
    }
    computeTangents(V, I, v0, i0);
}

// ---------------------------------------------------------------------------------------------
// Pallets: EUR-style, every board and block a separate box cut from its own strip of the boards texture.
// ---------------------------------------------------------------------------------------------

constexpr int kBoardStrips = 8;       // the boards texture holds 8 joint-free boards, one above the other
constexpr float kBoardStripLen = 1.25f; // metres of board along u = 0..1

struct BoardLook {
    int strip = 0;
    float uOff = 0.0f;
    Vec3 tint{1, 1, 1};
};

// One board or block: local centre c, half extents h, grain along X (0) or Z (2). ao[6] per face: -X +X -Y +Y -Z +Z.
void addBoard(PropMeshes& m, const Xform& X, const Vec3& c, const Vec3& h, int grain, const BoardLook& look, const float ao[6], uint16_t id) {
    auto& V = m.verts[PropWood];
    auto& I = m.inds[PropWood];
    const float stripH = 1.0f / kBoardStrips;
    const float sv0 = look.strip * stripH + 0.004f, sv1 = (look.strip + 1) * stripH - 0.004f;
    const float len = grain == 0 ? 2.0f * h.x : 2.0f * h.z;
    const float width = grain == 0 ? 2.0f * h.z : 2.0f * h.x;
    for (int f = 0; f < 6; ++f) {
        int axis = f / 2;
        float sgn = (f % 2) ? 1.0f : -1.0f;
        Vec3 n{axis == 0 ? sgn : 0.0f, axis == 1 ? sgn : 0.0f, axis == 2 ? sgn : 0.0f};
        // Two in-plane axes.
        int a1 = axis == 0 ? 2 : 0, a2 = axis == 1 ? 2 : 1;
        uint32_t first = static_cast<uint32_t>(V.size());
        for (int corner = 0; corner < 4; ++corner) {
            float s1 = (corner == 1 || corner == 2) ? 1.0f : -1.0f;
            float s2 = (corner >= 2) ? 1.0f : -1.0f;
            float lp[3] = {0, 0, 0};
            const float hh[3] = {h.x, h.y, h.z};
            lp[axis] = sgn * hh[axis];
            lp[a1] = s1 * hh[a1];
            lp[a2] = s2 * hh[a2];
            Vec3 local{c.x + lp[0], c.y + lp[1], c.z + lp[2]};
            float along = (grain == 0 ? lp[0] : lp[2]) + len * 0.5f;          // 0..len
            float across = (grain == 0 ? lp[2] : lp[0]) / std::max(width, 1e-4f) + 0.5f; // 0..1
            float up = lp[1] / std::max(2.0f * h.y, 1e-4f) + 0.5f;            // 0..1
            PropVertex pv;
            pv.pos = X.point(local);
            pv.nrm = X.nrm(n);
            if (axis == 1) { // top / bottom: the board's face
                pv.u = (along / kBoardStripLen) + look.uOff;
                pv.v = sv0 + (sv1 - sv0) * across;
            } else if (axis != grain) { // long edges: a band through the middle of the strip
                pv.u = (along / kBoardStripLen) + look.uOff;
                pv.v = sv0 + (sv1 - sv0) * (0.42f + 0.16f * up);
            } else { // end grain
                pv.u = look.uOff + 0.035f * across;
                pv.v = sv0 + (sv1 - sv0) * (0.40f + 0.20f * up);
            }
            pv.tint = axis == grain ? look.tint * 0.72f : look.tint;
            pv.ao = ao[f];
            pv.prop = id;
            V.push_back(pv);
        }
        // Wind so the face is front-facing from outside (the renderer doesn't cull, but keep it consistent).
        Vec3 e1 = V[first + 1].pos - V[first].pos, e2 = V[first + 2].pos - V[first].pos;
        if (dot(cross(e1, e2), V[first].nrm) < 0.0f) I.insert(I.end(), {first, first + 1, first + 2, first, first + 2, first + 3});
        else I.insert(I.end(), {first, first + 2, first + 1, first, first + 3, first + 2});
    }
}

void buildPalletStack(PropMeshes& m, const MapProp& pr, uint16_t id) {
    auto& V = m.verts[PropWood];
    auto& I = m.inds[PropWood];
    const size_t v0 = V.size(), i0 = I.size();
    const uint32_t seed = mix((pr.seed ? pr.seed : id) * 104729u + 0x77u);
    const int n = std::max(1, pr.count);
    const float weather = clampf(0.25f * pr.variant + 0.35f * rnd(seed, 1), 0.0f, 1.0f);
    const Vec3 fresh{1.0f, 0.96f, 0.90f}, grey{0.80f, 0.78f, 0.74f};
    const float hx = prop::kPalletLength * 0.5f, hz = prop::kPalletWidth * 0.5f;
    int part = 0;
    for (int j = 0; j < n; ++j) {
        uint32_t ps = mix(seed + j * 977u);
        // Each pallet sits a little off square on the one below.
        Vec3 off{rndS(ps, 1) * 0.014f, j * prop::kPalletHeight, rndS(ps, 2) * 0.014f};
        const Vec3 sc{pr.scaleX, pr.scaleY, pr.scaleZ};
        Xform stack(Vec3{pr.x, pr.y, pr.z}, pr.yaw, sc);
        Xform X(stack.point(off), pr.yaw + rndS(ps, 3) * 0.022f, sc);
        float w = clampf(weather + rndS(ps, 4) * 0.2f, 0.0f, 1.0f);
        Vec3 palletTint = fresh + (grey - fresh) * w;
        const bool top = j == n - 1;
        auto look = [&](float len) {
            uint32_t s = mix(ps * 31u + static_cast<uint32_t>(part++));
            BoardLook L;
            L.strip = static_cast<int>(rnd(s, 1) * kBoardStrips) % kBoardStrips;
            L.uOff = rnd(s, 2) * std::max(0.0f, 1.0f - len / kBoardStripLen);
            float b = 0.88f + 0.2f * rnd(s, 3);
            L.tint = palletTint * b;
            return L;
        };
        auto outer = [&](float coord, float half, float limit) { return std::fabs(std::fabs(coord) + half - limit) < 0.012f; };
        // Bottom deck boards (along X).
        for (float zc : {-hz + 0.0725f, 0.0f, hz - 0.0725f}) {
            Vec3 c{0.0f, 0.011f, zc}, h{hx, 0.011f, 0.0725f};
            float ao[6] = {0.8f, 0.8f, 0.4f, 0.58f, outer(zc, h.z, hz) && zc < 0 ? 0.82f : 0.6f, outer(zc, h.z, hz) && zc > 0 ? 0.82f : 0.6f};
            addBoard(m, X, c, h, 0, look(2.0f * hx), ao, id);
        }
        // Blocks.
        for (float xc : {-hx + 0.0725f, 0.0f, hx - 0.0725f})
            for (float zc : {-hz + 0.0725f, 0.0f, hz - 0.0725f}) {
                Vec3 c{xc, 0.061f, zc}, h{0.0725f, 0.039f, 0.0725f};
                float ao[6] = {outer(xc, h.x, hx) && xc < 0 ? 0.78f : 0.52f, outer(xc, h.x, hx) && xc > 0 ? 0.78f : 0.52f, 0.4f, 0.45f,
                               outer(zc, h.z, hz) && zc < 0 ? 0.78f : 0.52f, outer(zc, h.z, hz) && zc > 0 ? 0.78f : 0.52f};
                addBoard(m, X, c, h, 0, look(0.145f), ao, id);
            }
        // Stringer boards (along Z) on the blocks.
        for (float xc : {-hx + 0.0725f, 0.0f, hx - 0.0725f}) {
            Vec3 c{xc, 0.111f, 0.0f}, h{0.0725f, 0.011f, hz};
            float ao[6] = {outer(xc, h.x, hx) && xc < 0 ? 0.8f : 0.55f, outer(xc, h.x, hx) && xc > 0 ? 0.8f : 0.55f, 0.45f, 0.5f, 0.75f, 0.75f};
            addBoard(m, X, c, h, 2, look(2.0f * hz), ao, id);
        }
        // Top deck boards (along X): wide boards at the edges and centre, narrow ones between.
        const float widths[5] = {0.145f, 0.10f, 0.145f, 0.10f, 0.145f};
        const float centres[5] = {-hz + 0.0725f, -0.1625f, 0.0f, 0.1625f, hz - 0.0725f};
        for (int k = 0; k < 5; ++k) {
            Vec3 c{rndS(ps, 40 + k) * 0.004f, 0.133f, centres[k]}, h{hx, 0.011f, widths[k] * 0.5f};
            float ao[6] = {0.88f, 0.88f, 0.5f, top ? 1.0f : 0.6f, k == 0 ? 0.9f : 0.62f, k == 4 ? 0.9f : 0.62f};
            addBoard(m, X, c, h, 0, look(2.0f * hx), ao, id);
        }
    }
    computeTangents(V, I, v0, i0);
}

// ---------------------------------------------------------------------------------------------
// Sandbags: filled bags (rounded, fatter in the middle, one end tied off, lumpy), laid in courses that alternate
// two rows along the wall with one row across it, each course stepping in slightly.
// ---------------------------------------------------------------------------------------------

constexpr float kBurlapTile = 0.30f; // metres per repeat of the burlap texture

struct BagSpec {
    Vec3 centre{};   // in the wall's frame
    float yaw = 0.0f; // the bag's length axis relative to the wall's X
    float len = 0.56f, width = 0.28f, height = 0.15f;
    bool pressedTop = true; // another course sits on it
    int tied = 1;           // which end is tied off (+1 / -1 along the bag)
    float aoScale = 1.0f;
    Vec3 tint{1, 1, 1};
    uint32_t seed = 0;
};

void addBag(PropMeshes& m, const Xform& wall, const BagSpec& bs, uint16_t id) {
    auto& V = m.verts[PropBurlap];
    auto& I = m.inds[PropBurlap];
    const int G = 6;
    const float a = bs.len * 0.5f, b = bs.height * 0.5f, cz = bs.width * 0.5f;
    const float pX = 4.0f, pY = 2.6f;
    const float perim = 2.0f * (bs.width + bs.height);
    const float uOff = rnd(bs.seed, 1), vOff = rnd(bs.seed, 2);
    Xform bag(wall.point(bs.centre), 0.0f);
    const float cy = std::cos(bs.yaw), sy = std::sin(bs.yaw);
    const float tilt = rndS(bs.seed, 3) * 0.03f;
    auto shape = [&](Vec3 q) -> Vec3 {
        Vec3 d = normalize(q);
        float fx = std::pow(std::fabs(d.x / a), pX) + std::pow(std::fabs(d.z / cz), pX);
        float F = std::pow(std::pow(fx, pY / pX) + std::pow(std::fabs(d.y / b), pY), 1.0f / pY);
        Vec3 p = d / std::max(F, 1e-6f);
        float s = 1.0f - (p.x / a) * (p.x / a);
        p.z *= 1.0f + 0.07f * s;
        p.y *= 1.0f + 0.12f * s;
        float e = smooth01(0.50f * a, 1.0f * a, p.x * bs.tied);
        p.y *= 1.0f - 0.42f * e;
        p.z *= 1.0f - 0.28f * e;
        p.x += bs.tied * 0.035f * e;
        if (p.y < -0.70f * b) p.y = -0.70f * b + (p.y + 0.70f * b) * 0.15f;
        if (bs.pressedTop && p.y > 0.76f * b) p.y = 0.76f * b + (p.y - 0.76f * b) * 0.35f;
        float lump = (vnoise3(p * 9.0f + Vec3{17.0f, 3.0f, 5.0f}, bs.seed) - 0.5f) * 0.012f + (vnoise3(p * 31.0f, bs.seed ^ 0xABCDu) - 0.5f) * 0.003f;
        float phi = std::atan2(p.z / cz, p.y / b);
        lump += 0.004f * std::sin(phi * 9.0f + p.x * 40.0f) * e;
        p += d * lump;
        return p;
    };
    // Five faces of the cube parametrisation (the bottom is never seen).
    struct FaceDef {
        int axis;
        float sgn;
    };
    const FaceDef faces[5] = {{0, 1.0f}, {0, -1.0f}, {1, 1.0f}, {2, 1.0f}, {2, -1.0f}};
    const uint32_t bagFirst = static_cast<uint32_t>(V.size());
    std::vector<Vec3> local;
    for (const FaceDef& f : faces) {
        int a1 = f.axis == 0 ? 2 : 0, a2 = f.axis == 1 ? 2 : 1;
        uint32_t first = static_cast<uint32_t>(V.size());
        for (int i = 0; i <= G; ++i)
            for (int j = 0; j <= G; ++j) {
                float q[3];
                q[f.axis] = f.sgn;
                q[a1] = -1.0f + 2.0f * i / G;
                q[a2] = -1.0f + 2.0f * j / G;
                Vec3 p = shape({q[0], q[1], q[2]});
                local.push_back(p);
                PropVertex pv;
                // Bag frame -> wall frame (length axis turned by yaw, a slight roll) -> world.
                Vec3 r{p.x, p.y + p.z * tilt, p.z};
                Vec3 w{r.x * cy + r.z * sy, r.y, -r.x * sy + r.z * cy};
                pv.pos = bag.o + wall.dir(w);
                if (f.axis == 0) { // tied / folded ends: planar
                    pv.u = p.z / kBurlapTile + uOff;
                    pv.v = -p.y / kBurlapTile + vOff;
                } else {
                    float phi = std::atan2(p.z / cz, p.y / b);
                    pv.u = p.x / kBurlapTile + uOff;
                    pv.v = phi / kTwoPi * perim / kBurlapTile + vOff;
                }
                float yn = p.y / b;
                float contact = bs.pressedTop ? smooth01(-0.95f, 0.25f, yn) : smooth01(-0.95f, 0.05f, yn);
                float endShade = 0.78f + 0.22f * smooth01(1.0f, 0.72f, std::fabs(p.x) / a);
                pv.ao = bs.aoScale * (0.5f + 0.5f * contact) * endShade;
                if (bs.pressedTop && yn > 0.6f) pv.ao *= 0.82f; // under the course above
                pv.tint = bs.tint;
                pv.prop = id;
                V.push_back(pv);
            }
        // Orientation: outward normals come from cross(d/dj, d/di) or its opposite; fix the winding per face.
        Vec3 c0 = V[first].pos, c1 = V[first + 1].pos, c2 = V[first + (G + 1)].pos;
        Vec3 centre = bag.o;
        bool flip = dot(cross(c1 - c0, c2 - c0), c0 - centre) < 0.0f;
        for (int i = 0; i < G; ++i)
            for (int j = 0; j < G; ++j) {
                uint32_t p00 = first + i * (G + 1) + j, p01 = p00 + 1, p10 = p00 + (G + 1), p11 = p10 + 1;
                if (!flip) I.insert(I.end(), {p00, p01, p11, p00, p11, p10});
                else I.insert(I.end(), {p00, p11, p01, p00, p10, p11});
            }
    }
    // Smooth normals, shared across the cube-face seams (same bag-space position -> same normal).
    std::unordered_map<uint64_t, Vec3> acc;
    auto keyOf = [&](const Vec3& p) {
        auto qz = [](float v) { return static_cast<uint64_t>(static_cast<int64_t>(std::lround(v * 20000.0f)) & 0x1FFFFF); };
        return qz(p.x) | (qz(p.y) << 21) | (qz(p.z) << 42);
    };
    const size_t bagIdx0 = I.size() - static_cast<size_t>(5 * G * G * 6);
    for (size_t t = bagIdx0; t + 2 < I.size(); t += 3) {
        Vec3 fn = cross(V[I[t + 1]].pos - V[I[t]].pos, V[I[t + 2]].pos - V[I[t]].pos);
        for (int k = 0; k < 3; ++k) acc[keyOf(local[I[t + k] - bagFirst])] += fn;
    }
    for (size_t vi = bagFirst; vi < V.size(); ++vi) {
        Vec3 n = acc[keyOf(local[vi - bagFirst])];
        V[vi].nrm = lengthSq(n) > 1e-20f ? normalize(n) : Vec3{0, 1, 0};
    }
}

void buildSandbagWall(PropMeshes& m, const MapProp& pr, uint16_t id) {
    auto& V = m.verts[PropBurlap];
    auto& I = m.inds[PropBurlap];
    const size_t v0 = V.size(), i0 = I.size();
    const uint32_t seed = mix((pr.seed ? pr.seed : id) * 15485863u + 0x3Bu);
    const Xform wall(Vec3{pr.x, pr.y, pr.z}, pr.yaw, {pr.scaleX, pr.scaleY, pr.scaleZ});
    const int n = std::max(1, pr.count);
    const float L = std::max(0.6f, pr.length);
    const float bagH = 0.15f;
    int bagNo = 0;
    auto spec = [&](float x, float y, float z, float yaw, float len, float width, bool pressed, int course) {
        uint32_t s = mix(seed + static_cast<uint32_t>(bagNo++) * 2654435761u);
        BagSpec b;
        b.seed = s;
        b.centre = {x + rndS(s, 11) * 0.012f, y + rndS(s, 12) * 0.005f, z + rndS(s, 13) * 0.010f};
        b.yaw = yaw + rndS(s, 14) * 0.05f;
        b.len = len * (1.0f + rndS(s, 15) * 0.03f);
        b.width = width * (1.0f + rndS(s, 16) * 0.04f);
        b.height = bagH * (1.0f + rndS(s, 17) * 0.06f);
        b.pressedTop = pressed;
        b.tied = rnd(s, 18) < 0.5f ? -1 : 1;
        float bright = 0.86f + 0.20f * rnd(s, 19);
        Vec3 tint = rnd(s, 20) < 0.18f ? Vec3{0.86f, 0.92f, 0.70f} : Vec3{1.0f, 0.97f + 0.05f * rnd(s, 21), 0.94f + 0.08f * rnd(s, 22)};
        // Lower courses carry ground dust and splash.
        float dirt = 1.0f - smooth01(0.0f, 0.4f, course * prop::kBagCourse);
        Vec3 dirtTint{0.80f, 0.70f, 0.58f};
        b.tint = (tint + (Vec3{tint.x * dirtTint.x, tint.y * dirtTint.y, tint.z * dirtTint.z} - tint) * dirt) * bright;
        b.aoScale = 0.92f + 0.08f * smooth01(0.0f, 0.5f, course * prop::kBagCourse);
        return b;
    };
    for (int c = 0; c < n; ++c) {
        const float inset = c * prop::kBagBatter;
        const float halfT = prop::kBagWall * 0.5f - inset;
        const float halfL = L * 0.5f - inset;
        const float y = 0.70f * bagH * 0.5f + c * prop::kBagCourse;
        const bool pressed = c + 1 < n;
        if (c % 2 == 0) {
            // Stretchers: two rows of bags lying along the wall.
            int nb = std::max(1, static_cast<int>(std::lround(2.0f * halfL / 0.56f)));
            float Lb = 2.0f * halfL / nb;
            bool shifted = (c / 2) % 2 == 1 && nb > 1;
            for (int row : {-1, 1}) {
                float z = row * halfT * 0.5f;
                if (!shifted) {
                    for (int j = 0; j < nb; ++j) addBag(m, wall, spec(-halfL + Lb * (j + 0.5f), y, z, 0.0f, Lb * 1.05f, halfT * 1.08f, pressed, c), id);
                } else {
                    for (int j = 0; j + 1 < nb; ++j) addBag(m, wall, spec(-halfL + Lb * (j + 1.0f), y, z, 0.0f, Lb * 1.05f, halfT * 1.08f, pressed, c), id);
                }
            }
            if (shifted) // the half-bag gaps at the ends take one bag laid across
                for (float sgn : {-1.0f, 1.0f})
                    addBag(m, wall, spec(sgn * (halfL - Lb * 0.25f), y, 0.0f, kPi * 0.5f, 2.0f * halfT * 1.03f, Lb * 0.5f * 1.08f, pressed, c), id);
        } else {
            // Headers: one row of bags laid across the wall.
            int nh = std::max(1, static_cast<int>(std::lround(2.0f * halfL / 0.28f)));
            float Wb = 2.0f * halfL / nh;
            for (int j = 0; j < nh; ++j)
                addBag(m, wall, spec(-halfL + Wb * (j + 0.5f), y, 0.0f, kPi * 0.5f, 2.0f * halfT * 1.03f, Wb * 1.08f, pressed, c), id);
        }
    }
    computeTangents(V, I, v0, i0);
}

MapProp drum(float x, float z, int paint, float y = 0.0f) {
    MapProp p;
    p.type = PropType::Drum;
    p.x = x;
    p.y = y;
    p.z = z;
    p.variant = paint;
    return p;
}

MapProp pallets(float x, float z, bool alongZ, int count, int weather, float y = 0.0f) {
    MapProp p;
    p.type = PropType::PalletStack;
    p.x = x;
    p.y = y;
    p.z = z;
    p.yaw = alongZ ? kPi * 0.5f : 0.0f;
    p.count = count;
    p.variant = weather;
    return p;
}

MapProp sandbags(float x, float z, bool alongZ, float length, int courses, float y = 0.0f) {
    MapProp p;
    p.type = PropType::Sandbags;
    p.x = x;
    p.y = y;
    p.z = z;
    p.yaw = alongZ ? kPi * 0.5f : 0.0f;
    p.length = length;
    p.count = courses;
    return p;
}

} // namespace

size_t PropMeshes::vertexCount() const {
    size_t n = 0;
    for (const auto& v : verts) n += v.size();
    return n;
}

size_t PropMeshes::triangleCount() const {
    size_t n = 0;
    for (const auto& i : inds) n += i.size() / 3;
    return n;
}

std::vector<MapProp> dustyardProps() {
    // Drum paints: 0 olive, 1 blue, 2 red, 3 yellow, 4 black, 5 rusted through. Props keep ~6-8 cm off the walls so
    // the dressing on them (door frames, base course) never cuts into a prop.
    enum { Olive = 0, Blue = 1, Red = 2, Yellow = 3, Black = 4, Rusty = 5 };
    return {
        // T spawn, against the south wall.
        drum(44.70f, 1.38f, Blue), drum(45.34f, 1.40f, Blue), drum(45.03f, 1.95f, Rusty),
        pallets(47.40f, 1.46f, false, 5, 1),
        // Road to Long Doors, against the east wall.
        pallets(70.54f, 15.20f, true, 4, 2),
        drum(70.62f, 16.40f, Red), drum(70.62f, 17.03f, Red), drum(70.05f, 16.72f, Olive),
        // Outside Tunnels, south-west corner.
        pallets(1.46f, 1.66f, true, 6, 3), pallets(2.56f, 1.46f, false, 3, 0),
        drum(1.38f, 2.66f, Olive),
        sandbags(5.60f, 1.34f, false, 3.0f, 5),
        // Upper Tunnels.
        drum(1.38f, 40.00f, Rusty), drum(1.38f, 40.64f, Olive), drum(1.95f, 40.32f, Rusty),
        pallets(17.54f, 30.00f, true, 5, 2),
        // B Site: drums in the back corner, pallets by the divider, a sandbag wall beside the back crate.
        drum(1.38f, 82.62f, Yellow), drum(2.02f, 82.62f, Rusty), drum(1.38f, 81.98f, Yellow),
        pallets(23.34f, 82.54f, false, 7, 1),
        sandbags(4.00f, 77.10f, false, 2.8f, 9),
        // CT Mid.
        drum(26.38f, 63.00f, Blue), drum(26.38f, 63.64f, Blue),
        pallets(39.54f, 68.40f, true, 4, 3),
        // Mid: against the West Building and the East Building.
        pallets(28.46f, 30.50f, true, 3, 2), drum(28.38f, 31.80f, Olive),
        drum(43.62f, 17.50f, Red), drum(43.62f, 18.14f, Red), drum(43.05f, 17.82f, Rusty),
        // Long A.
        drum(52.38f, 45.00f, Olive), drum(52.38f, 45.64f, Rusty),
        pallets(70.54f, 30.20f, true, 6, 1),
        // A Site (on the raised platform): drums in the corner, sandbags in front of the double stack.
        drum(70.62f, 82.62f, Blue, 1.0f), drum(69.98f, 82.62f, Blue, 1.0f),
        sandbags(57.20f, 69.00f, true, 2.4f, 9, 1.0f),
        // CT Spawn, along the north wall.
        pallets(26.46f, 82.34f, true, 6, 2), drum(27.28f, 82.62f, Blue), drum(27.92f, 82.62f, Yellow),
        sandbags(40.30f, 82.66f, false, 2.8f, 6),
    };
}

// ---------------------------------------------------------------------------------------------
// Placeable objects (the catalogue)
// ---------------------------------------------------------------------------------------------

namespace {
std::string trimmed(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}
std::vector<PropModelDef> loadCatalog() {
    std::vector<PropModelDef> out;
    std::ifstream f(levelsDirectory() + "..\\models\\props\\catalog.txt");
    std::string line;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::vector<std::string> cols;
        size_t start = 0;
        for (size_t i = 0; i <= line.size(); ++i)
            if (i == line.size() || line[i] == '|') {
                cols.push_back(trimmed(line.substr(start, i - start)));
                start = i + 1;
            }
        if (cols.size() < 8) continue;
        PropModelDef d;
        d.key = cols[0];
        d.label = cols[1];
        d.category = cols[2];
        d.path = cols[3];
        std::istringstream b(cols[4]);
        b >> d.lo.x >> d.lo.y >> d.lo.z >> d.hi.x >> d.hi.y >> d.hi.z;
        if (b.fail()) continue;
        std::istringstream c(cols[5]);
        std::string kind;
        c >> kind;
        d.solid = kind != "none";
        d.pole = kind == "pole";
        if (d.pole) c >> d.radius;
        // Walk-through architectural props get exact multi-part colliders (solid piers/posts + overhead lintels,
        // open walkable passage underneath) instead of either blocking the doorway or being completely walk-through.
        if (d.key == "desert_arch_gate") {
            d.solid = true;
            d.subBoxes = {
                {{-2.54f, 0.00f, -0.59f}, {-1.56f, 4.44f, 0.59f}, BoxKind::Wall}, // left sandstone pier
                {{ 1.56f, 0.00f, -0.59f}, { 2.54f, 4.44f, 0.59f}, BoxKind::Wall}, // right sandstone pier
                {{-2.56f, 3.16f, -0.62f}, { 2.56f, 4.44f, 0.62f}, BoxKind::Wall}, // top arch lintel & canopy
            };
        } else if (d.key == "desert_shade_pergola") {
            d.solid = true;
            d.subBoxes = {
                {{-2.58f, 0.00f, -1.73f}, {-2.22f, 3.49f, -1.37f}, BoxKind::Wall},     // SW stone-footed post
                {{-2.58f, 0.00f,  1.37f}, {-2.22f, 3.49f,  1.73f}, BoxKind::Wall},     // NW stone-footed post
                {{ 2.22f, 0.00f, -1.73f}, { 2.58f, 3.49f, -1.37f}, BoxKind::Wall},     // SE stone-footed post
                {{ 2.22f, 0.00f,  1.37f}, { 2.58f, 3.49f,  1.73f}, BoxKind::Wall},     // NE stone-footed post
                {{-2.68f, 3.20f, -1.82f}, { 2.68f, 3.49f,  1.82f}, BoxKind::Platform}, // overhead timber canopy
            };
        }
        if (cols[6] != "-") {
            std::istringstream l(cols[6]);
            l >> d.light.x >> d.light.y >> d.light.z;
            d.lamp = !l.fail();
        }
        d.tris = std::atoi(cols[7].c_str());
        out.push_back(std::move(d));
    }
    return out;
}
} // namespace

static std::vector<PropModelDef>& propModelsStore() {
    static std::vector<PropModelDef> catalog = loadCatalog();
    return catalog;
}

const std::vector<PropModelDef>& propModels() {
    return propModelsStore();
}

void reloadPropModels() {
    propModelsStore() = loadCatalog();
}

int propModelIndex(const std::string& key) {
    const auto& c = propModels();
    for (size_t i = 0; i < c.size(); ++i)
        if (c[i].key == key) return static_cast<int>(i);
    return -1;
}

std::vector<std::string> propModelCategories() {
    std::vector<std::string> out;
    for (const PropModelDef& d : propModels())
        if (std::find(out.begin(), out.end(), d.category) == out.end()) out.push_back(d.category);
    return out;
}

const PropModelDef* propModelOf(const MapProp& p) {
    if (p.type != PropType::Model) return nullptr;
    const auto& c = propModels();
    return p.variant >= 0 && p.variant < static_cast<int>(c.size()) ? &c[p.variant] : nullptr;
}

bool propSolid(const MapProp& p) {
    if (p.type == PropType::Door) return false;
    if (p.type != PropType::Model) return true;
    const PropModelDef* d = propModelOf(p);
    return d && d->solid;
}

MapBox propCollider(const MapProp& p) {
    MapBox b{};
    b.kind = BoxKind::Crate;
    const float sx = std::max(0.25f, p.scaleX), sy = std::max(0.25f, p.scaleY), sz = std::max(0.25f, p.scaleZ);
    float hx = 0.0f, hz = 0.0f, h = 0.0f;
    if (p.type == PropType::Door) { // the closed leaf (for selecting it; doors are not solid)
        const float hw = std::max(0.3f, p.length) * 0.5f * sx, ht = 0.06f * sz;
        const bool side = sideways(p.yaw);
        b.kind = BoxKind::Wall;
        b.mat = SurfaceMat::WoodCrate;
        b.minX = p.x - (side ? ht : hw);
        b.maxX = p.x + (side ? ht : hw);
        b.minZ = p.z - (side ? hw : ht);
        b.maxZ = p.z + (side ? hw : ht);
        b.minY = p.y;
        b.maxY = p.y + std::max(1.0f, p.count / 100.0f) * sy;
        return b;
    }
    if (p.type == PropType::Model) {
        // The object's bounds turned to the nearest 90 degrees (poles: a cylinder round the origin).
        const PropModelDef* d = propModelOf(p);
        if (!d) return {p.x, p.x, p.y, p.y, p.z, p.z, BoxKind::Crate, SurfaceMat::Concrete};
        b.mat = d->category == "Vehicles" || d->category == "Rail" ? SurfaceMat::MetalDoor
                : d->category == "Nature"                         ? SurfaceMat::WoodCrate
                                                                   : SurfaceMat::Concrete;
        if (d->pole) {
            const float sr = std::max(sx, sz);
            b.shape = BoxShape::Cylinder;
            b.kind = BoxKind::Wall;
            b.minX = p.x - d->radius * sr;
            b.maxX = p.x + d->radius * sr;
            b.minZ = p.z - d->radius * sr;
            b.maxZ = p.z + d->radius * sr;
            b.minY = p.y;
            b.maxY = p.y + d->hi.y * sy;
            return b;
        }
        const bool axisAligned = std::fabs(std::sin(2.0f * p.yaw)) < 0.05f;
        const Vec3 lo{d->lo.x * sx, d->lo.y * sy, d->lo.z * sz};
        const Vec3 hi{d->hi.x * sx, d->hi.y * sy, d->hi.z * sz};
        b.kind = hi.y > 2.5f ? BoxKind::Wall : BoxKind::Crate;
        b.minY = p.y + lo.y;
        b.maxY = p.y + hi.y;
        if (axisAligned) {
            const int q = static_cast<int>(std::lround(p.yaw / (kPi * 0.5f))) & 3; // quarter turns
            float x0 = lo.x, x1 = hi.x, z0 = lo.z, z1 = hi.z;
            for (int k = 0; k < q; ++k) { // a quarter turn about +Y: (x, z) -> (z, -x)
                const float nx0 = z0, nx1 = z1, nz0 = -x1, nz1 = -x0;
                x0 = nx0, x1 = nx1, z0 = nz0, z1 = nz1;
            }
            b.minX = p.x + x0;
            b.maxX = p.x + x1;
            b.minZ = p.z + z0;
            b.maxZ = p.z + z1;
        } else {
            // Arbitrary yaw: true oriented bounding box (OBB) with tight world AABB envelope.
            float lcx = (lo.x + hi.x) * 0.5f, lcz = (lo.z + hi.z) * 0.5f;
            float lhx = (hi.x - lo.x) * 0.5f, lhz = (hi.z - lo.z) * 0.5f;
            float c = std::cos(p.yaw), s = std::sin(p.yaw);
            float wcx = p.x + lcx * c + lcz * s;
            float wcz = p.z - lcx * s + lcz * c;
            float ex = std::fabs(c) * lhx + std::fabs(s) * lhz;
            float ez = std::fabs(s) * lhx + std::fabs(c) * lhz;
            b.shape = BoxShape::Obb;
            b.yaw = p.yaw;
            b.hx = lhx;
            b.hz = lhz;
            b.minX = wcx - ex;
            b.maxX = wcx + ex;
            b.minZ = wcz - ez;
            b.maxZ = wcz + ez;
        }
        return b;
    }
    switch (p.type) {
    case PropType::Drum:
        hx = hz = prop::kDrumCollide * std::max(sx, sz);
        h = prop::kDrumHeight * sy;
        b.mat = SurfaceMat::MetalDoor;
        b.shape = BoxShape::Cylinder;
        break;
    case PropType::PalletStack:
        hx = prop::kPalletLength * 0.5f * sx;
        hz = prop::kPalletWidth * 0.5f * sz;
        h = std::max(1, p.count) * prop::kPalletHeight * sy;
        b.mat = SurfaceMat::WoodCrate;
        break;
    case PropType::Sandbags:
        hx = std::max(prop::kBagMinLength, p.length) * 0.5f * sx;
        hz = (prop::kBagWall * 0.5f - 0.02f) * sz; // between the base and the stepped-in top
        h = (std::max(1, p.count) * prop::kBagCourse + 0.01f) * sy;
        b.mat = SurfaceMat::SandGround;
        break;
    default: break;
    }
    if (p.type != PropType::Drum && std::fabs(std::sin(2.0f * p.yaw)) >= 0.05f) {
        float c = std::cos(p.yaw), s = std::sin(p.yaw);
        float ex = std::fabs(c) * hx + std::fabs(s) * hz;
        float ez = std::fabs(s) * hx + std::fabs(c) * hz;
        b.shape = BoxShape::Obb;
        b.yaw = p.yaw;
        b.hx = hx;
        b.hz = hz;
        b.minX = p.x - ex;
        b.maxX = p.x + ex;
        b.minZ = p.z - ez;
        b.maxZ = p.z + ez;
        b.minY = p.y;
        b.maxY = p.y + h;
        return b;
    }
    if (p.type != PropType::Drum && sideways(p.yaw)) std::swap(hx, hz);
    b.minX = p.x - hx;
    b.maxX = p.x + hx;
    b.minZ = p.z - hz;
    b.maxZ = p.z + hz;
    b.minY = p.y;
    b.maxY = p.y + h;
    return b;
}

static MapBox transformPropLocalBox(const MapProp& p, const Vec3& rawLo, const Vec3& rawHi, BoxKind kind, SurfaceMat mat) {
    MapBox b{};
    b.kind = kind;
    b.mat = mat;
    const float sx = std::max(0.25f, p.scaleX), sy = std::max(0.25f, p.scaleY), sz = std::max(0.25f, p.scaleZ);
    const Vec3 lo{rawLo.x * sx, rawLo.y * sy, rawLo.z * sz};
    const Vec3 hi{rawHi.x * sx, rawHi.y * sy, rawHi.z * sz};
    b.minY = p.y + lo.y;
    b.maxY = p.y + hi.y;
    const bool axisAligned = std::fabs(std::sin(2.0f * p.yaw)) < 0.05f;
    if (axisAligned) {
        const int q = static_cast<int>(std::lround(p.yaw / (kPi * 0.5f))) & 3; // quarter turns
        float x0 = lo.x, x1 = hi.x, z0 = lo.z, z1 = hi.z;
        for (int k = 0; k < q; ++k) { // a quarter turn about +Y: (x, z) -> (z, -x)
            const float nx0 = z0, nx1 = z1, nz0 = -x1, nz1 = -x0;
            x0 = nx0, x1 = nx1, z0 = nz0, z1 = nz1;
        }
        b.minX = p.x + x0;
        b.maxX = p.x + x1;
        b.minZ = p.z + z0;
        b.maxZ = p.z + z1;
    } else {
        // Arbitrary yaw: true oriented bounding box (OBB) with tight world AABB envelope.
        float lcx = (lo.x + hi.x) * 0.5f, lcz = (lo.z + hi.z) * 0.5f;
        float lhx = (hi.x - lo.x) * 0.5f, lhz = (hi.z - lo.z) * 0.5f;
        float c = std::cos(p.yaw), s = std::sin(p.yaw);
        float wcx = p.x + lcx * c + lcz * s;
        float wcz = p.z - lcx * s + lcz * c;
        float ex = std::fabs(c) * lhx + std::fabs(s) * lhz;
        float ez = std::fabs(s) * lhx + std::fabs(c) * lhz;
        b.shape = BoxShape::Obb;
        b.yaw = p.yaw;
        b.hx = lhx;
        b.hz = lhz;
        b.minX = wcx - ex;
        b.maxX = wcx + ex;
        b.minZ = wcz - ez;
        b.maxZ = wcz + ez;
    }
    return b;
}

std::vector<MapBox> propColliders(const MapProp& p) {
    if (!propSolid(p)) return {};
    if (p.type == PropType::Model) {
        const PropModelDef* d = propModelOf(p);
        if (!d) return {};
        if (!d->subBoxes.empty()) {
            const SurfaceMat mat = d->category == "Vehicles" || d->category == "Rail" ? SurfaceMat::MetalDoor
                                   : d->category == "Nature"                          ? SurfaceMat::WoodCrate
                                                                                      : SurfaceMat::Concrete;
            std::vector<MapBox> out;
            out.reserve(d->subBoxes.size());
            for (const PropSubBox& sb : d->subBoxes)
                out.push_back(transformPropLocalBox(p, sb.lo, sb.hi, sb.kind, mat));
            return out;
        }
    }
    return {propCollider(p)};
}

void addPropColliders(GameMap& map) {
    map.boxes.erase(std::remove_if(map.boxes.begin(), map.boxes.end(), [](const MapBox& b) { return b.prop != 0; }), map.boxes.end());
    for (size_t i = 0; i < map.props.size() && i < prop::kMaxProps; ++i) {
        if (!propSolid(map.props[i])) continue;
        std::vector<MapBox> parts = propColliders(map.props[i]);
        for (MapBox& b : parts) {
            b.prop = static_cast<uint16_t>(i + 1);
            map.boxes.push_back(b);
        }
    }
}

const char* propTypeName(PropType t) {
    switch (t) {
    case PropType::Drum: return "drum";
    case PropType::PalletStack: return "pallets";
    case PropType::Sandbags: return "sandbags";
    case PropType::Model: return "model";
    case PropType::Door: return "door";
    }
    return "drum";
}

PropType propTypeFromName(const std::string& s) {
    if (s == "pallets") return PropType::PalletStack;
    if (s == "sandbags") return PropType::Sandbags;
    if (s == "model") return PropType::Model;
    if (s == "door") return PropType::Door;
    return PropType::Drum;
}

const char* propLabel(PropType t) {
    switch (t) {
    case PropType::Drum: return "Drum";
    case PropType::PalletStack: return "Pallets";
    case PropType::Sandbags: return "Sandbags";
    case PropType::Model: return "Objects";
    case PropType::Door: return "Door";
    }
    return "?";
}

const char* drumPaintLabel(int paint) {
    static const char* names[] = {"Olive", "Blue", "Red", "Yellow", "Black", "Rusted"};
    return names[std::clamp(paint, 0, 5)];
}

const char* palletWeatherLabel(int weather) {
    static const char* names[] = {"New", "Used", "Old", "Grey"};
    return names[std::clamp(weather, 0, 3)];
}

void clampProp(MapProp& p) {
    p.yaw = std::isfinite(p.yaw) ? p.yaw : 0.0f;
    p.y = std::max(0.0f, p.y);
    p.scaleX = std::isfinite(p.scaleX) ? clampf(p.scaleX, 0.25f, 8.0f) : 1.0f;
    p.scaleY = std::isfinite(p.scaleY) ? clampf(p.scaleY, 0.25f, 8.0f) : 1.0f;
    p.scaleZ = std::isfinite(p.scaleZ) ? clampf(p.scaleZ, 0.25f, 8.0f) : 1.0f;
    switch (p.type) {
    case PropType::Model:
        p.variant = std::clamp(p.variant, 0, std::max(0, static_cast<int>(propModels().size()) - 1));
        p.count = 1;
        p.length = 0.0f;
        if (const PropModelDef* d = propModelOf(p); d && d->pole) p.scaleZ = p.scaleX;
        break;
    case PropType::Door:
        p.variant = std::clamp(p.variant, 0, 1); // 0 wood, 1 metal
        p.count = std::clamp(p.count, 150, 400);
        p.length = std::clamp(p.length, 0.6f, 3.0f);
        break;
    case PropType::Drum:
        p.variant = std::clamp(p.variant, 0, prop::kDrumPaints - 1);
        p.count = 1;
        p.length = 0.0f;
        p.scaleZ = p.scaleX;
        break;
    case PropType::PalletStack:
        p.variant = std::clamp(p.variant, 0, prop::kPalletWeathers - 1);
        p.count = std::clamp(p.count, 1, prop::kMaxPalletStack);
        p.length = 0.0f;
        break;
    case PropType::Sandbags:
        p.variant = 0;
        p.count = std::clamp(p.count, 1, prop::kMaxBagCourses);
        p.length = clampf(p.length, prop::kBagMinLength, prop::kBagMaxLength);
        break;
    }
}

const MapProp* propOf(const GameMap& map, const MapBox& b) {
    if (b.prop == 0 || b.prop > map.props.size()) return nullptr;
    return &map.props[b.prop - 1];
}

PropMeshes buildPropMeshes(const GameMap& map, bool includeDrums) {
    PropMeshes m;
    for (size_t i = 0; i < map.props.size() && i < prop::kMaxProps; ++i) {
        const MapProp& p = map.props[i];
        uint16_t id = static_cast<uint16_t>(i + 1);
        switch (p.type) {
        case PropType::Drum: if (includeDrums) buildDrum(m, p, id); break;
        case PropType::PalletStack: buildPalletStack(m, p, id); break;
        case PropType::Sandbags: buildSandbagWall(m, p, id); break;
        default: break; // objects are drawn from their models
        }
    }
    return m;
}

PropMeshes buildSingleDrumMesh(const MapProp& p, uint16_t propId) {
    PropMeshes m;
    MapProp local = p;
    local.x = 0.0f;
    local.y = 0.0f;
    local.z = 0.0f;
    buildDrum(m, local, propId);
    return m;
}

} // namespace us
