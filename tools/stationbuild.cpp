// Builds the Humanoids' charging station model (Vectorpoint vs Humanoids mode).
//
//     build\tools\stationbuild.exe [--out <dir>] [--render <dir>]
//
// Writes models/props/station/charging_station.gltf (+ .bin, one baked colour texture) and charging_station_wreck.gltf:
// a 0.9 x 0.7 m cabinet just under 2 m tall - the size the game collides with (StrikeConfig::kStationHalfW / HalfD /
// Height) - its front (where its robot docks) facing +z in the game. Lit panels (screen, light strips, the charging
// plug's ring, the beacon) are separate materials named *_Emission, which the game makes glow; everything else shares
// one texture with its colours and ambient occlusion baked in (ray traced, a floor under it for the contact shadow).
// The wreck is the same cabinet burnt out and broken off at about 1.1 m (the height the game keeps solid once a station
// is destroyed), its top lying beside it.
//
// The game reads mesh vertices as they are (no node transforms), so every part is written with its transforms applied
// and the model centred on its base: x across the front, y up, z out of the front. The parts are modelled below in a
// z-up frame with the front facing -y (as first built in Blender) and turned at the end: (x, y, z) -> (x, z, -y).
#include "common/bake.h"
#include "common/gltf.h"
#include "common/image.h"
#include "common/json.h"
#include "common/raster.h"
#include "common/toolkit.h"
#include "xatlas/xatlas.h"

#include <set>

using namespace tk;

namespace {

using C3 = std::array<double, 3>;
// Colours (linear) of the parts that share the baked texture, and the lit ones.
const C3 PAINT = {0.035, 0.045, 0.055};   // cabinet: dark blue-grey gunmetal
const C3 PANEL = {0.11, 0.12, 0.13};      // front panel: lighter grey
const C3 STEEL = {0.018, 0.018, 0.02};    // frame, plinth, vents: near-black steel
const C3 CHROME = {0.45, 0.46, 0.48};
const C3 RUBBER = {0.012, 0.012, 0.012};
const C3 HAZARD = {0.80, 0.50, 0.02};     // hazard stripes
const C3 ACCENT = {0.85, 0.22, 0.02};     // orange trim
const C3 SOOT = {0.012, 0.011, 0.010};
const std::vector<std::pair<std::string, C3>> GLOW = {
    {"Screen", {0.10, 0.75, 1.0}}, {"Strip", {0.05, 0.6, 1.0}}, {"Plug", {0.15, 0.95, 0.85}}, {"Beacon", {1.0, 0.45, 0.05}}, {"Bars", {0.25, 1.0, 0.35}}};

struct Mat { std::string name; C3 color; bool emission = false; };
struct Obj {
    std::string name;
    int mat;
    std::vector<std::vector<V3>> polys;  // flat-shaded faces, counter-clockwise from outside
};

struct Scene {
    std::vector<Mat> mats;
    std::vector<Obj> objs;
    int mat(const std::string& name, C3 color, bool emission = false) {
        for (size_t i = 0; i < mats.size(); ++i)
            if (mats[i].name == name) return (int)i;
        mats.push_back({name, color, emission});
        return (int)mats.size() - 1;
    }
};

// A box (z up, the front facing -y), its edges optionally rounded with two segments.
Obj box(const std::string& name, double x0, double y0, double z0, double x1, double y1, double z1, int mat, double bevel = 0.0) {
    Obj o{name, mat, {}};
    const V3 c{(x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2}, h{(x1 - x0) / 2, (y1 - y0) / 2, (z1 - z0) / 2};
    const double b = std::min({bevel, h.x * 0.999, h.y * 0.999, h.z * 0.999});
    const V3 e = h - V3{b, b, b};  // the inner box the rounding wraps
    const V3 axes[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    auto add = [&](std::vector<V3> p) {
        // Keep the winding outward (from the centre).
        V3 n{0, 0, 0}, m{0, 0, 0};
        for (size_t i = 0; i < p.size(); ++i) n += cross(p[i] - c, p[(i + 1) % p.size()] - c), m += p[i];
        m = m / (double)p.size();
        if (dot(n, m - c) < 0) std::reverse(p.begin(), p.end());
        o.polys.push_back(std::move(p));
    };
    // Faces.
    for (int a = 0; a < 3; ++a)
        for (int s : {-1, 1}) {
            const int u = (a + 1) % 3, v = (a + 2) % 3;
            std::vector<V3> p;
            for (auto [su, sv] : {std::pair{-1, -1}, std::pair{1, -1}, std::pair{1, 1}, std::pair{-1, 1}}) {
                V3 q = c;
                q[a] += s * (e[a] + b);
                q[u] += su * e[u];
                q[v] += sv * e[v];
                p.push_back(q);
            }
            add(p);
        }
    if (b <= 0) return o;
    const double r2 = std::sqrt(0.5), r3 = std::sqrt(1.0 / 3.0);
    // Edges: two-segment arcs between neighbouring faces.
    for (int a = 0; a < 3; ++a) {
        const int u = (a + 1) % 3, v = (a + 2) % 3;
        for (int su : {-1, 1})
            for (int sv : {-1, 1}) {
                const V3 n1 = axes[u] * su, n2 = axes[v] * sv;
                V3 base = c;
                base[u] += su * e[u];
                base[v] += sv * e[v];
                const V3 dirs[3] = {n1, (n1 + n2) * r2, n2};
                for (int k = 0; k < 2; ++k) {
                    V3 p0 = base, p1 = base;
                    p0[a] -= e[a];
                    p1[a] += e[a];
                    add({p0 + dirs[k] * b, p1 + dirs[k] * b, p1 + dirs[k + 1] * b, p0 + dirs[k + 1] * b});
                }
            }
    }
    // Corners: three quads round the corner's centre.
    for (int sx : {-1, 1})
        for (int sy : {-1, 1})
            for (int sz : {-1, 1}) {
                const V3 C{c.x + sx * e.x, c.y + sy * e.y, c.z + sz * e.z};
                const V3 n[3] = {axes[0] * sx, axes[1] * sy, axes[2] * sz};
                const V3 M = C + (n[0] + n[1] + n[2]) * (r3 * b);
                for (int k = 0; k < 3; ++k) {
                    const V3 a1 = n[k], a2 = n[(k + 1) % 3], a3 = n[(k + 2) % 3];
                    add({C + a1 * b, C + (a1 + a2) * (r2 * b), M, C + (a1 + a3) * (r2 * b)});
                }
            }
    return o;
}

// A capped cylinder: along z from z0 to z1 at (x, y), or (axis 'Y') along y from y = z0 to z1 at height y.
Obj cylinder(const std::string& name, double x, double y, double z0, double z1, double r, int mat, char axis = 'Z', int segs = 20) {
    Obj o{name, mat, {}};
    auto P = [&](double ang, double t) {
        const double cx = r * std::cos(ang), cy = r * std::sin(ang);
        return axis == 'Y' ? V3{x + cx, t, y + cy} : V3{x + cx, y + cy, t};
    };
    std::vector<V3> capA, capB;
    for (int i = 0; i < segs; ++i) {
        const double a0 = 2 * kPi * i / segs, a1 = 2 * kPi * (i + 1) / segs;
        o.polys.push_back({P(a0, z0), P(a1, z0), P(a1, z1), P(a0, z1)});
        capA.push_back(P(a0, z0));
        capB.push_back(P(a0, z1));
    }
    std::reverse(capA.begin(), capA.end());
    o.polys.push_back(capA);
    o.polys.push_back(capB);
    // Outward winding: the side quads above face out when z1 > z0 along +axis; flip everything otherwise.
    const V3 n0 = cross(o.polys[0][1] - o.polys[0][0], o.polys[0][2] - o.polys[0][0]);
    const V3 mid = (o.polys[0][0] + o.polys[0][2]) * 0.5;
    const V3 ctr = axis == 'Y' ? V3{x, mid.y, y} : V3{x, y, mid.z};
    if (dot(n0, mid - ctr) < 0)
        for (auto& p : o.polys) std::reverse(p.begin(), p.end());
    return o;
}

void transformObj(Obj& o, const M4& m) {
    for (auto& p : o.polys)
        for (auto& v : p) v = transformPoint(m, v);
}

M4 translate(V3 t) {
    M4 m;
    m.at(0, 3) = t.x, m.at(1, 3) = t.y, m.at(2, 3) = t.z;
    return m;
}
M4 rotate(double deg, char axis) {
    const double a = deg * kPi / 180, c = std::cos(a), s = std::sin(a);
    M4 m;
    if (axis == 'X') m.at(1, 1) = c, m.at(1, 2) = -s, m.at(2, 1) = s, m.at(2, 2) = c;
    else if (axis == 'Y') m.at(0, 0) = c, m.at(0, 2) = s, m.at(2, 0) = -s, m.at(2, 2) = c;
    else m.at(0, 0) = c, m.at(0, 1) = -s, m.at(1, 0) = s, m.at(1, 1) = c;
    return m;
}

C3 scaled(C3 c, double s) { return {c[0] * s, c[1] * s, c[2] * s}; }

Scene build(bool wreck) {
    Scene S;
    const int mPaint = S.mat("Paint", scaled(PAINT, wreck ? 0.35 : 1.0));
    const int mPanel = S.mat("Panel", scaled(PANEL, wreck ? 0.3 : 1.0));
    const int mSteel = S.mat("Steel", STEEL);
    const int mChrome = S.mat("Chrome", scaled(CHROME, wreck ? 0.4 : 1.0));
    const int mRubber = S.mat("Rubber", RUBBER);
    const int mHazard = S.mat("Hazard", scaled(HAZARD, wreck ? 0.5 : 1.0));
    const int mAccent = S.mat("Accent", scaled(ACCENT, wreck ? 0.4 : 1.0));
    const int mSoot = S.mat("Soot", SOOT);
    std::map<std::string, int> glow;
    for (auto& [k, v] : GLOW) glow[k] = wreck ? mSoot : S.mat(k + "_Emission", v, true);
    auto& O = S.objs;

    const double W = 0.45, D = 0.35;  // half width (x), half depth (y)
    const double top = wreck ? 1.10 : 1.78;
    // Plinth with hazard stripes round its front edge.
    O.push_back(box("plinth", -W - 0.04, -D - 0.04, 0.0, W + 0.04, D + 0.04, 0.10, mSteel, 0.01));
    const int n = 9;
    for (int i = 0; i < n; ++i) {
        const double x0 = -W - 0.04 + i * (2 * W + 0.08) / n, x1 = x0 + (2 * W + 0.08) / n;
        O.push_back(box(format("stripe%d", i), x0, -D - 0.05, 0.015, x1, -D - 0.035, 0.085, i % 2 == 0 ? mHazard : mSteel));
    }
    // Cabinet body.
    O.push_back(box("body", -W + 0.03, -D + 0.04, 0.10, W - 0.03, D - 0.02, top, mPaint, 0.025));
    // Corner frame posts.
    for (int sx : {-1, 1})
        for (int sy : {-1, 1}) {
            const double x = sx * (W - 0.035), y = sy > 0 ? sy * (D - 0.04) : -D + 0.05;
            O.push_back(box("post", x - 0.03, y - 0.03, 0.10, x + 0.03, y + 0.03, top + (wreck ? 0.0 : 0.02), mSteel, 0.006));
        }
    // Front panel (inset frame) and the orange trim line under the screen.
    O.push_back(box("panel", -W + 0.07, -D + 0.015, 0.22, W - 0.07, -D + 0.05, std::min(top - 0.06, 1.70), mPanel, 0.01));
    O.push_back(box("trim", -W + 0.07, -D + 0.005, wreck ? 0.9 : 1.22, W - 0.07, -D + 0.02, wreck ? 0.93 : 1.25, mAccent));
    // Side vents.
    for (int sx : {-1, 1})
        for (int k = 0; k < 7; ++k) {
            const double z = 0.45 + k * 0.09;
            if (z > top - 0.1) break;
            O.push_back(box("vent", sx * (W - 0.03) - 0.012, -D + 0.12, z, sx * (W - 0.03) + 0.012, D - 0.12, z + 0.035, mSteel));
        }
    // Back: two power cables down into the floor.
    for (double x : {-0.18, 0.18}) {
        O.push_back(cylinder("cable", x, D + 0.02, 0.05, std::min(top - 0.15, 1.5), 0.035, mRubber));
        O.push_back(box("gland", x - 0.06, D - 0.03, std::min(top - 0.2, 1.45), x + 0.06, D + 0.03, std::min(top - 0.08, 1.57), mSteel, 0.01));
    }
    // The charging arm: a housing out of the front at chest height with the plug on it.
    if (!wreck) {
        O.push_back(box("arm", -0.11, -D - 0.10, 0.98, 0.11, -D + 0.02, 1.14, mSteel, 0.015));
        O.push_back(cylinder("plug", 0.0, 1.06, -D - 0.10, -D - 0.22, 0.045, mChrome, 'Y'));
        O.push_back(cylinder("ring", 0.0, 1.06, -D - 0.205, -D - 0.225, 0.052, glow["Plug"], 'Y'));
    } else {  // torn off: a stub
        O.push_back(box("arm", -0.11, -D - 0.04, 0.78, 0.11, -D + 0.02, 0.92, mSoot, 0.01));
    }
    if (!wreck) {
        // Screen with a battery gauge, and the light strips up the front corners.
        O.push_back(box("bezel", -0.27, -D + 0.005, 1.30, 0.27, -D + 0.02, 1.64, mSteel, 0.006));
        O.push_back(box("screen", -0.24, -D - 0.002, 1.33, 0.24, -D + 0.008, 1.61, glow["Screen"]));
        for (int i = 0; i < 4; ++i)
            O.push_back(box(format("bar%d", i), -0.17 + i * 0.09, -D - 0.006, 1.40, -0.17 + i * 0.09 + 0.07, -D - 0.001, 1.54, glow["Bars"]));
        for (int sx : {-1, 1})
            O.push_back(box("strip", sx * (W - 0.075) - 0.012, -D + 0.005, 0.28, sx * (W - 0.075) + 0.012, -D + 0.018, 1.66, glow["Strip"]));
        // Top cap, heat-sink fins and the beacon.
        O.push_back(box("cap", -W, -D, top, W, D, top + 0.07, mSteel, 0.012));
        for (int k = 0; k < 5; ++k) {
            const double x = -0.24 + k * 0.12;
            O.push_back(box("fin", x - 0.012, -D + 0.08, top + 0.07, x + 0.012, D - 0.08, top + 0.12, mSteel));
        }
        O.push_back(cylinder("beacon_base", 0.30, 0.20, top + 0.07, top + 0.10, 0.06, mSteel));
        O.push_back(cylinder("beacon", 0.30, 0.20, top + 0.10, top + 0.17, 0.045, glow["Beacon"]));
    } else {
        // Broken off: scorched jagged plates round the top, the cap lying on the floor beside the cabinet.
        O.push_back(box("char", -W + 0.04, -D + 0.05, top - 0.02, W - 0.04, D - 0.03, top + 0.01, mSoot));
        const double shards[4][4] = {{-0.3, -0.25, 0.16, 12}, {0.25, -0.26, 0.11, -18}, {0.32, 0.2, 0.19, 8}, {-0.28, 0.22, 0.09, -10}};
        for (int i = 0; i < 4; ++i) {
            const double x = shards[i][0], y = shards[i][1], h = shards[i][2], a = shards[i][3];
            Obj p = box(format("shard%d", i), x - 0.09, y - 0.012, top - 0.03, x + 0.09, y + 0.012, top + h, mPaint);
            transformObj(p, translate({x, y, top}) * rotate(a, 'Y') * translate({-x, -y, -top}));
            O.push_back(p);
        }
        Obj cap = box("cap", -W, -D, 0.0, W, D, 0.07, mSoot, 0.012);
        transformObj(cap, translate({W + 0.55, 0.15, 0.10}) * rotate(64, 'Z') * rotate(9, 'X'));
        O.push_back(cap);
        O.push_back(box("screen_dead", -0.24, -D - 0.002, 0.70, 0.24, -D + 0.008, 0.98, mSoot));
    }
    // Unique object names (a repeated name gets .001, .002 ... as Blender names them).
    std::set<std::string> used;
    for (auto& o : O) {
        std::string nm = o.name;
        for (int k = 1; used.count(nm); ++k) nm = format("%s.%03d", o.name.c_str(), k);
        used.insert(nm);
        o.name = nm;
    }
    return S;
}

V3 toGame(V3 p) { return {p.x, p.z, -p.y}; }

uint8_t srgbByte(double v) {
    v = std::clamp(v, 0.0, 1.0);
    const double s = v <= 0.0031308 ? 12.92 * v : 1.055 * std::pow(v, 1.0 / 2.4) - 0.055;
    return (uint8_t)std::floor(s * 255.0 + 0.5);
}

double f32(double x) { return (double)(float)x; }

void bakeAndExport(const Scene& S, const std::string& name, const fs::path& outDir, const char* renderDir) {
    // Flat-shaded triangles per object, in game space.
    struct Flat { std::vector<V3> pos, nrm; std::vector<uint32_t> idx; std::vector<int> triMat; };
    auto flatten = [&](const std::vector<const Obj*>& objs) {
        Flat f;
        for (const Obj* o : objs)
            for (auto& poly : o->polys) {
                std::vector<V3> p;
                for (auto& v : poly) p.push_back(toGame(v));
                V3 n{0, 0, 0};
                for (size_t i = 1; i + 1 < p.size(); ++i) n += cross(p[i] - p[0], p[i + 1] - p[0]);
                n = normalized(n);
                const uint32_t base = (uint32_t)f.pos.size();
                for (auto& v : p) f.pos.push_back(v), f.nrm.push_back(n);
                for (uint32_t i = 1; i + 1 < p.size(); ++i) {
                    f.idx.insert(f.idx.end(), {base, base + i, base + i + 1});
                    f.triMat.push_back(o->mat);
                }
            }
        return f;
    };
    std::vector<const Obj*> lit, solid;
    for (auto& o : S.objs) (S.mats[o.mat].emission ? lit : solid).push_back(&o);
    Flat body = flatten(solid);

    // UVs: the joined body unwrapped into one atlas (xatlas; the parts' faces as charts, 6 texel margins).
    const int size = 1024;
    xatlas::Atlas* atlas = xatlas::Create();
    std::vector<float> posF, nrmF;
    for (size_t i = 0; i < body.pos.size(); ++i) {
        posF.insert(posF.end(), {(float)body.pos[i].x, (float)body.pos[i].y, (float)body.pos[i].z});
        nrmF.insert(nrmF.end(), {(float)body.nrm[i].x, (float)body.nrm[i].y, (float)body.nrm[i].z});
    }
    xatlas::MeshDecl md;
    md.vertexCount = (uint32_t)body.pos.size();
    md.vertexPositionData = posF.data();
    md.vertexPositionStride = sizeof(float) * 3;
    md.vertexNormalData = nrmF.data();
    md.vertexNormalStride = sizeof(float) * 3;
    md.indexCount = (uint32_t)body.idx.size();
    md.indexData = body.idx.data();
    md.indexFormat = xatlas::IndexFormat::UInt32;
    if (xatlas::AddMesh(atlas, md) != xatlas::AddMeshError::Success) fail("xatlas: cannot add the station mesh");
    xatlas::ChartOptions co;
    xatlas::PackOptions po;
    po.resolution = size;
    po.padding = 6;
    po.bilinear = true;
    xatlas::Generate(atlas, co, po);
    const xatlas::Mesh& am = atlas->meshes[0];
    BakeMesh bm;
    std::vector<int> triMat(am.indexCount / 3);
    for (uint32_t i = 0; i < am.vertexCount; ++i) {
        const xatlas::Vertex& v = am.vertexArray[i];
        bm.pos.push_back(body.pos[v.xref]);
        bm.nrm.push_back(body.nrm[v.xref]);
        bm.uv.push_back({v.uv[0] / atlas->width, v.uv[1] / atlas->height});
    }
    for (uint32_t t = 0; t < am.indexCount / 3; ++t) {
        bm.tris.push_back({am.indexArray[t * 3], am.indexArray[t * 3 + 1], am.indexArray[t * 3 + 2]});
        triMat[t] = body.triMat[t];  // xatlas keeps the faces in order
    }
    xatlas::Destroy(atlas);

    // The scene the occlusion is traced in: every part plus a 6 m floor (for the base's contact shadow).
    std::vector<V3> scenePos = bm.pos;
    std::vector<std::array<uint32_t, 3>> sceneTris = bm.tris;
    Flat glowF = flatten(lit);
    for (size_t i = 0; i + 2 < glowF.idx.size(); i += 3) {
        const uint32_t b0 = (uint32_t)scenePos.size();
        for (int k = 0; k < 3; ++k) scenePos.push_back(glowF.pos[glowF.idx[i + k]]);
        sceneTris.push_back({b0, b0 + 1, b0 + 2});
    }
    {
        const uint32_t b0 = (uint32_t)scenePos.size();
        for (auto [x, z] : {std::pair{-3.0, -3.0}, std::pair{3.0, -3.0}, std::pair{3.0, 3.0}, std::pair{-3.0, 3.0}}) scenePos.push_back({x, 0.0, z});
        sceneTris.push_back({b0, b0 + 1, b0 + 2});
        sceneTris.push_back({b0, b0 + 2, b0 + 3});
    }
    Bvh bvh;
    bvh.build(scenePos, sceneTris);
    const auto texels = coverTexels(bm, size);
    const auto ao = bakeAO(texels, bvh, 64, 10.0);  // Blender's default occlusion distance, 64 samples

    // Colour (each part's own, as an sRGB texture) times the occlusion (also stored sRGB), keeping a quarter of the
    // light in the deepest corners; then a 6 texel margin.
    Image img;
    img.w = img.h = size;
    img.px.assign((size_t)size * size * 4, 0);
    for (size_t i = 3; i < img.px.size(); i += 4) img.px[i] = 255;
    std::vector<uint8_t> mask((size_t)size * size, 0);
    for (size_t i = 0; i < texels.size(); ++i) {
        const Texel& t = texels[i];
        const C3& c = S.mats[triMat[t.tri]].color;
        const float a = srgbByte(ao[i]) / 255.0f;
        uint8_t* q = img.at(t.x, t.y);
        for (int k = 0; k < 3; ++k) {
            const float v = (srgbByte(c[k]) / 255.0f) * (0.25f + 0.75f * a);
            q[k] = v <= 0 ? 0 : v > 1.0f - 0.5f / 255.0f ? 255 : (uint8_t)(255.0f * v + 0.5f);
        }
        mask[(size_t)t.y * size + t.x] = 1;
    }
    dilate(img, mask, 6);
    fs::create_directories(outDir);
    savePng(pathStr(outDir / (name + ".png")), img, 3);

    // glTF: the joined body ("station", textured) and each lit part on its own, nodes sorted by name.
    struct OutMesh { std::string name; std::vector<float> pos, nrm, uv; std::vector<uint32_t> idx; int mat; };
    std::vector<OutMesh> meshes;
    {
        OutMesh m{"station", {}, {}, {}, {}, -1};
        for (size_t i = 0; i < bm.pos.size(); ++i) {
            m.pos.insert(m.pos.end(), {(float)bm.pos[i].x, (float)bm.pos[i].y, (float)bm.pos[i].z});
            m.nrm.insert(m.nrm.end(), {(float)bm.nrm[i].x, (float)bm.nrm[i].y, (float)bm.nrm[i].z});
            m.uv.insert(m.uv.end(), {(float)bm.uv[i][0], (float)bm.uv[i][1]});
        }
        for (auto& t : bm.tris) m.idx.insert(m.idx.end(), t.begin(), t.end());
        meshes.push_back(std::move(m));
    }
    for (const Obj* o : lit) {
        Flat f = flatten({o});
        OutMesh m{o->name, {}, {}, {}, f.idx, o->mat};
        for (size_t i = 0; i < f.pos.size(); ++i) {
            m.pos.insert(m.pos.end(), {(float)f.pos[i].x, (float)f.pos[i].y, (float)f.pos[i].z});
            m.nrm.insert(m.nrm.end(), {(float)f.nrm[i].x, (float)f.nrm[i].y, (float)f.nrm[i].z});
        }
        meshes.push_back(std::move(m));
    }
    std::sort(meshes.begin(), meshes.end(), [](auto& a, auto& b) { return a.name < b.name; });
    // Materials: the lit ones by name, then 'Station' - in name order, as the exporter wrote them.
    std::vector<std::string> matNames;
    for (auto& m : meshes) matNames.push_back(m.mat < 0 ? "Station" : S.mats[m.mat].name);
    std::sort(matNames.begin(), matNames.end());
    matNames.erase(std::unique(matNames.begin(), matNames.end()), matNames.end());
    Json mats = Json::array();
    for (auto& mn : matNames) {
        Json j = Json::object();
        j["doubleSided"] = true;
        if (mn == "Station") {
            j["name"] = mn;
            j["pbrMetallicRoughness"]["baseColorTexture"]["index"] = 0;
            j["pbrMetallicRoughness"]["metallicFactor"] = 0;
            j["pbrMetallicRoughness"]["roughnessFactor"] = 0.5;
        } else {
            C3 c{};
            for (auto& m : S.mats)
                if (m.name == mn) c = m.color;
            // Emission strength 2: the colour scaled to its brightest channel, the rest as the strength.
            const double mx = std::max({c[0] * 2, c[1] * 2, c[2] * 2});
            Json ef = Json::array();
            for (double v : c) ef.push(f32(v * 2) / f32(mx));
            j["emissiveFactor"] = ef;
            j["extensions"]["KHR_materials_emissive_strength"]["emissiveStrength"] = f32(mx);
            j["name"] = mn;
            Json bc = Json::array();
            for (double v : c) bc.push(f32(v));
            bc.push(1);
            j["pbrMetallicRoughness"]["baseColorFactor"] = bc;
            j["pbrMetallicRoughness"]["metallicFactor"] = 0;
            j["pbrMetallicRoughness"]["roughnessFactor"] = f32(0.3);
        }
        mats.push(j);
    }
    GltfWriter W;
    Json nodes = Json::array(), jm = Json::array(), sn = Json::array();
    for (auto& m : meshes) {
        Json at = Json::object();
        at["POSITION"] = W.addFloats(m.pos, 3, "VEC3", 34962, true);
        at["NORMAL"] = W.addFloats(m.nrm, 3, "VEC3", 34962);
        if (!m.uv.empty()) at["TEXCOORD_0"] = W.addFloats(m.uv, 2, "VEC2", 34962);
        Json p = Json::object();
        p["attributes"] = at;
        std::vector<uint16_t> i16(m.idx.begin(), m.idx.end());
        p["indices"] = m.pos.size() / 3 < 65536 ? W.add(i16.data(), i16.size(), 1, 5123, "SCALAR", 34963) : W.add(m.idx.data(), m.idx.size(), 1, 5125, "SCALAR", 34963);
        const std::string mn = m.mat < 0 ? "Station" : S.mats[m.mat].name;
        p["material"] = (int)(std::find(matNames.begin(), matNames.end(), mn) - matNames.begin());
        Json mesh = Json::object();
        mesh["name"] = m.name;
        mesh["primitives"].push(p);
        Json nd = Json::object();
        nd["mesh"] = (int)jm.size();
        nd["name"] = m.name;
        sn.push((int)nodes.size());
        nodes.push(nd);
        jm.push(mesh);
    }
    Json gl = Json::object();
    gl["asset"]["generator"] = "Vectorpoint tools/stationbuild.cpp";
    gl["asset"]["version"] = "2.0";
    if (!lit.empty()) gl["extensionsUsed"].push("KHR_materials_emissive_strength");
    gl["scene"] = 0;
    Json sc = Json::object();
    sc["name"] = "Scene";
    sc["nodes"] = sn;
    gl["scenes"].push(sc);
    gl["nodes"] = nodes;
    gl["materials"] = mats;
    gl["meshes"] = jm;
    Json tex = Json::object();
    tex["sampler"] = 0;
    tex["source"] = 0;
    gl["textures"].push(tex);
    Json im = Json::object();
    im["mimeType"] = "image/png";
    im["name"] = name;
    im["uri"] = name + ".png";
    gl["images"].push(im);
    gl["accessors"] = W.accessors;
    gl["bufferViews"] = W.views;
    Json smp = Json::object();
    smp["magFilter"] = 9729;
    smp["minFilter"] = 9987;
    gl["samplers"].push(smp);
    Json b = Json::object();
    b["byteLength"] = W.bin.size();
    b["uri"] = name + ".bin";
    gl["buffers"].push(b);
    writeBytes(outDir / (name + ".bin"), W.bin);
    writeText(outDir / (name + ".gltf"), gl.dump(1));
    std::printf("[stationbuild] wrote %s %zu objects (%zu texels baked)\n", name.c_str(), meshes.size(), texels.size());

    if (renderDir) {
        // A check picture: the parts in their colours (lit parts bright), three-quarter view.
        std::vector<RTri> tris;
        for (auto& o : S.objs) {
            Flat f = flatten({&o});
            const C3& c = S.mats[o.mat].color;
            const float boost = S.mats[o.mat].emission ? 1.0f : 3.0f;
            for (size_t i = 0; i + 2 < f.idx.size(); i += 3) {
                RTri r;
                for (int k = 0; k < 3; ++k) {
                    const V3 g = f.pos[f.idx[i + k]];
                    r.p[k] = {g.x, -g.z, g.y};
                }
                r.color = {(float)std::min(1.0, c[0] * boost), (float)std::min(1.0, c[1] * boost), (float)std::min(1.0, c[2] * boost)};
                tris.push_back(r);
            }
        }
        RCamera cam;
        cam.location = {1.6, -2.4, 1.6};
        cam.rotationDeg = {68, 0, 34};
        cam.orthoScale = 2.6;
        cam.width = 700;
        cam.height = 800;
        savePng(pathStr(u8path(renderDir) / (name + "_check.png")), render(tris, cam), 3);
    }
}

}  // namespace

int main(int argc, char** argv) {
    const fs::path root = projectRoot();
    const fs::path out = u8path(argValue(argc, argv, "--out", pathStr(root / "models" / "props" / "station").c_str()));
    const char* renderDir = argValue(argc, argv, "--render");
    for (bool wreck : {false, true}) bakeAndExport(build(wreck), wreck ? "charging_station_wreck" : "charging_station", out, renderDir);
    return 0;
}
