#include "lightbake.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <windows.h>
#include <cmath>
#include <cstdint>
#include <functional>
#include <thread>
#include <type_traits>

namespace us {

// ---------------------------------------------------------------------------------------------
// Materials and sky
// ---------------------------------------------------------------------------------------------

Vec3 surfaceAlbedo(SurfaceMat m) {
    // Linear averages of the textures: the photo-scanned sets in textures/ (as tools/texbuild reports them) and
    // the procedural dev textures (sRGB colours raised to 2.2, grid lines included).
    switch (m) {
    case SurfaceMat::DevOrange: return {0.22f, 0.23f, 0.25f};
    case SurfaceMat::DevGrey: return {0.29f, 0.30f, 0.31f};
    case SurfaceMat::DevFloor: return {0.09f, 0.095f, 0.10f};
    case SurfaceMat::DevDark: return {0.025f, 0.024f, 0.023f};
    case SurfaceMat::DevWhite: return {0.72f, 0.72f, 0.70f};
    case SurfaceMat::DevWood: return {0.12f, 0.045f, 0.013f};
    case SurfaceMat::DevMetal: return {0.11f, 0.115f, 0.13f};
    case SurfaceMat::DevLight: return {0.85f, 0.84f, 0.80f};
    case SurfaceMat::Sandstone: return {0.443f, 0.330f, 0.197f};
    case SurfaceMat::Concrete: return {0.299f, 0.271f, 0.196f};
    case SurfaceMat::WoodCrate: return {0.351f, 0.207f, 0.086f};
    case SurfaceMat::MetalDoor: return {0.069f, 0.103f, 0.047f};
    case SurfaceMat::DarkTrim: return {0.087f, 0.067f, 0.047f};
    case SurfaceMat::FloorTile: return {0.522f, 0.351f, 0.180f};
    case SurfaceMat::SandGround: return {0.407f, 0.260f, 0.143f};
    case SurfaceMat::Asphalt: return {0.115f, 0.114f, 0.101f};
    case SurfaceMat::Sidewalk: return {0.221f, 0.181f, 0.138f};
    case SurfaceMat::Brick: return {0.158f, 0.100f, 0.083f};
    case SurfaceMat::Plaster: return {0.347f, 0.267f, 0.191f};
    case SurfaceMat::Roof: return {0.197f, 0.204f, 0.202f};
    case SurfaceMat::Grass: return {0.257f, 0.296f, 0.067f};
    case SurfaceMat::Gravel: return {0.151f, 0.145f, 0.129f};
    case SurfaceMat::Glass: return {0.42f, 0.56f, 0.62f};
    case SurfaceMat::LineWhite: return {0.743f, 0.743f, 0.743f};
    case SurfaceMat::LineYellow: return {0.780f, 0.535f, 0.119f};
    default: return {0.3f, 0.3f, 0.3f};
    }
}

Vec3 surfaceEmission(SurfaceMat m) { return m == SurfaceMat::DevLight ? Vec3{5.0f, 4.8f, 4.4f} : Vec3{}; }

Vec3 skyRadiance(const Vec3& d) {
    float t = std::sqrt(clampf(d.y, 0.0f, 1.0f));
    return skyHorizon() + (skyZenith() - skyHorizon()) * t;
}

static bool isDevMat(SurfaceMat m) { return m >= SurfaceMat::DevOrange && m < SurfaceMat::Count; }

static float hashUnit(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return (x & 0xFFFFFF) / float(0x1000000);
}

// ---------------------------------------------------------------------------------------------
// Faces (shared with the renderer) and atlas packing
// ---------------------------------------------------------------------------------------------

namespace {

struct FaceIndex {
    std::vector<int> boxFace;  // 6 per box: -X, +X, -Y, +Y, -Z, +Z (or -1 when not drawn)
    std::vector<int> rampTop;  // per ramp
    int ground = -1;
    std::vector<float> clipY0, clipY1; // per face: trapezoid top heights at u=0 / u=1 (ramp sides), < 0 = none
};

std::vector<BakeFace> buildFaces(const GameMap& map, FaceIndex& idx) {
    std::vector<BakeFace> faces;
    idx = FaceIndex{};
    auto add = [&](Vec3 p0, Vec3 u, Vec3 v, Vec3 n, SurfaceMat m, float uvs, Vec3 tint) {
        BakeFace f;
        f.p0 = p0;
        f.u = u;
        f.v = v;
        f.n = n;
        f.poly[0] = p0;
        f.poly[1] = p0 + u;
        f.poly[2] = p0 + u + v;
        f.poly[3] = p0 + v;
        f.mat = m;
        f.uvScale = uvs;
        f.tint = tint;
        faces.push_back(f);
        idx.clipY0.push_back(-1.0f);
        idx.clipY1.push_back(-1.0f);
        return static_cast<int>(faces.size()) - 1;
    };
    idx.ground = add({0, 0, 0}, {map.width, 0, 0}, {0, 0, map.depth}, {0, 1, 0}, map.ground, isDevMat(map.ground) ? 2.0f : 4.0f, {1, 1, 1});
    faces[idx.ground].inModel = !map.visualModel.empty(); // a level's model has its own floor

    idx.boxFace.assign(map.boxes.size() * 6, -1);
    for (size_t bi = 0; bi < map.boxes.size(); ++bi) {
        const MapBox& b = map.boxes[bi];
        if (b.prop != 0) continue; // props are drawn as their own meshes; their stand-ins only block light
        float dx = b.maxX - b.minX, dz = b.maxZ - b.minZ, h = b.maxY - b.minY;
        float uvs = (b.kind == BoxKind::Crate) ? std::max(dx, dz) : 2.5f;
        if (isDevMat(b.mat)) uvs = 2.0f;
        Vec3 tint{1, 1, 1};
        if (b.kind == BoxKind::Crate && b.mat == SurfaceMat::WoodCrate) {
            float shade = 0.9f + 0.2f * hashUnit(static_cast<uint32_t>(b.minX * 10) * 73856093u ^ static_cast<uint32_t>(b.minZ * 10) * 19349663u);
            tint = {shade, shade, shade};
        }
        int* bf = &idx.boxFace[bi * 6];
        if (b.shape == BoxShape::Cylinder) { // a pillar: 16 sides and a top cap (light treats it as its box)
            const int N = 16;
            const float cx = (b.minX + b.maxX) * 0.5f, cz = (b.minZ + b.maxZ) * 0.5f;
            const float rx = dx * 0.5f, rz = dz * 0.5f;
            auto at = [&](int k, float y) {
                const float a = k * 6.2831853f / N;
                return Vec3{cx + std::sin(a) * rx, y, cz + std::cos(a) * rz};
            };
            for (int k = 0; k < N; ++k) {
                const Vec3 p0 = at(k, b.minY), p1 = at(k + 1, b.minY);
                const float am = (k + 0.5f) * 6.2831853f / N;
                const Vec3 n = normalize(Vec3{std::sin(am) * rz, 0.0f, std::cos(am) * rx});
                add(p0, p1 - p0, {0, h, 0}, n, b.mat, uvs, tint);
                const Vec3 c{cx, b.maxY, cz}, q0 = at(k, b.maxY), q1 = at(k + 1, b.maxY);
                const int f = add(c, q0 - c, q1 - c, {0, 1, 0}, b.mat, uvs, tint);
                faces[f].poly[0] = c;
                faces[f].poly[1] = q0;
                faces[f].poly[2] = q1;
                faces[f].poly[3] = q1;
            }
            for (int k = 0; k < 6; ++k)
                if (bf[k] >= 0) faces[bf[k]].inModel = b.inModel;
            continue;
        }
        bf[3] = add({b.minX, b.maxY, b.minZ}, {dx, 0, 0}, {0, 0, dz}, {0, 1, 0}, b.mat, uvs, tint);
        if (b.minY > 0.05f) bf[2] = add({b.minX, b.minY, b.minZ}, {dx, 0, 0}, {0, 0, dz}, {0, -1, 0}, b.mat, uvs, tint);
        bf[0] = add({b.minX, b.minY, b.minZ}, {0, 0, dz}, {0, h, 0}, {-1, 0, 0}, b.mat, uvs, tint);
        bf[1] = add({b.maxX, b.minY, b.minZ}, {0, 0, dz}, {0, h, 0}, {1, 0, 0}, b.mat, uvs, tint);
        bf[4] = add({b.minX, b.minY, b.minZ}, {dx, 0, 0}, {0, h, 0}, {0, 0, -1}, b.mat, uvs, tint);
        bf[5] = add({b.minX, b.minY, b.maxZ}, {dx, 0, 0}, {0, h, 0}, {0, 0, 1}, b.mat, uvs, tint);
        for (int k = 0; k < 6; ++k)
            if (bf[k] >= 0) faces[bf[k]].inModel = b.inModel;
    }

    for (const MapRamp& r : map.ramps) {
        const size_t first = faces.size();
        struct MarkRamp { // its top and sides, however the branches below add them
            std::vector<BakeFace>& faces;
            size_t first;
            bool on;
            ~MarkRamp() { for (size_t i = first; i < faces.size(); ++i) faces[i].inModel = on; }
        } mark{faces, first, r.inModel};
        float dx = r.maxX - r.minX, dz = r.maxZ - r.minZ;
        float uvs = isDevMat(r.mat) ? 2.0f : 2.5f;
        Vec3 P0{r.minX, r.y0, r.minZ}, U, V, N;
        if (!r.alongX) {
            U = {dx, 0, 0};
            V = {0, r.y1 - r.y0, dz};
            N = normalize(Vec3{0, dz, -(r.y1 - r.y0)});
        } else {
            U = {dx, r.y1 - r.y0, 0};
            V = {0, 0, dz};
            N = normalize(Vec3{-(r.y1 - r.y0), dx, 0});
        }
        int top = add(P0, U, V, N, r.mat, uvs, {1, 1, 1});
        faces[top].slopedTop = true;
        idx.rampTop.push_back(top);
        float hmax = std::max(r.y0, r.y1);
        if (!r.alongX) {
            for (float x : {r.minX, r.maxX}) {
                int f = add({x, 0, r.minZ}, {0, 0, dz}, {0, hmax, 0}, {x == r.minX ? -1.0f : 1.0f, 0, 0}, r.mat, uvs, {0.85f, 0.85f, 0.85f});
                faces[f].poly[0] = {x, 0, r.minZ};
                faces[f].poly[1] = {x, 0, r.maxZ};
                faces[f].poly[2] = {x, r.y1, r.maxZ};
                faces[f].poly[3] = {x, r.y0, r.minZ};
                idx.clipY0[f] = r.y0;
                idx.clipY1[f] = r.y1;
            }
        } else {
            for (float z : {r.minZ, r.maxZ}) {
                int f = add({r.minX, 0, z}, {dx, 0, 0}, {0, hmax, 0}, {0, 0, z == r.minZ ? -1.0f : 1.0f}, r.mat, uvs, {0.85f, 0.85f, 0.85f});
                faces[f].poly[0] = {r.minX, 0, z};
                faces[f].poly[1] = {r.maxX, 0, z};
                faces[f].poly[2] = {r.maxX, r.y1, z};
                faces[f].poly[3] = {r.minX, r.y0, z};
                idx.clipY0[f] = r.y0;
                idx.clipY1[f] = r.y1;
            }
        }
    }
    return faces;
}

bool packAtlas(std::vector<BakeFace>& faces, float tpm, int& atlasW, int& atlasH) {
    double area = 0.0;
    for (BakeFace& f : faces) {
        f.w = std::clamp(static_cast<int>(std::ceil(length(f.u) * tpm)), 1, 1020);
        f.h = std::clamp(static_cast<int>(std::ceil(length(f.v) * tpm)), 1, 1020);
        area += double(f.w + 2) * double(f.h + 2);
    }
    atlasW = area < 0.75 * 1024.0 * 1024.0 ? 1024 : 2048;
    std::vector<int> order(faces.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = static_cast<int>(i);
    std::sort(order.begin(), order.end(), [&](int a, int b) { return faces[a].h > faces[b].h; });
    int x = 0, y = 0, shelf = 0;
    for (int i : order) {
        BakeFace& f = faces[i];
        if (f.w + 2 > atlasW) return false;
        if (x + f.w + 2 > atlasW) {
            y += shelf;
            x = 0;
            shelf = 0;
        }
        f.x = x + 1;
        f.y = y + 1;
        x += f.w + 2;
        shelf = std::max(shelf, f.h + 2);
    }
    atlasH = 1;
    while (atlasH < y + shelf) atlasH <<= 1;
    return atlasH <= 4096;
}

bool layoutFaces(std::vector<BakeFace>& faces, float tpm, int& aw, int& ah) {
    for (int attempt = 0; attempt < 8; ++attempt) {
        if (packAtlas(faces, tpm, aw, ah)) return true;
        tpm *= 0.75f;
    }
    return false;
}

// ---------------------------------------------------------------------------------------------
// Ray tracing: BVH over the boxes, plus ramp tops and the ground plane
// ---------------------------------------------------------------------------------------------

struct BNode {
    float mn[3], mx[3];
    int left = -1, right = -1, start = 0, count = 0;
};

struct Hit {
    float t = 1e30f;
    int face = -1; // lightmap face hit, or -1 for geometry without a lightmap (e.g. a box bottom on the ground)
    int box = -1;  // box hit (props have no lightmap faces)
};

// A prop's stand-in as a light blocker: a little inside the prop's own outline, so the coarse lightmap texels
// around it (25 cm) don't darken more than the prop really covers.
MapBox occluderOf(const MapBox& b) {
    MapBox o = b;
    float s = b.shape == BoxShape::Cylinder ? 0.04f : 0.06f;
    s = std::min({s, (b.maxX - b.minX) * 0.25f, (b.maxZ - b.minZ) * 0.25f});
    o.minX += s;
    o.maxX -= s;
    o.minZ += s;
    o.maxZ -= s;
    o.maxY = std::max(o.minY + 0.02f, o.maxY - 0.05f);
    return o;
}

// Props have no lightmap: light leaving one is estimated from a typical mix of sun and sky on its surface.
Vec3 propRadiance(SurfaceMat m) {
    Vec3 a = m == SurfaceMat::MetalDoor ? Vec3{0.08f, 0.085f, 0.07f} : (m == SurfaceMat::WoodCrate ? Vec3{0.33f, 0.27f, 0.19f} : Vec3{0.31f, 0.26f, 0.18f});
    Vec3 e = sunTint() * (kSunIntensity * 0.28f) + Vec3{0.50f, 0.55f, 0.62f};
    return {a.x * e.x, a.y * e.y, a.z * e.z};
}

class Scene {
public:
    Scene(const GameMap& map, const FaceIndex& idx) : map_(map), idx_(idx) {
        prim_.resize(map.boxes.size());
        for (size_t i = 0; i < prim_.size(); ++i) prim_[i] = static_cast<int>(i);
        if (!prim_.empty()) build(0, static_cast<int>(prim_.size()));
    }

    // skipProp: 0 = everything blocks, -1 = props don't (sun shadows: the renderer's shadow map draws them sharp),
    // k > 0 = all but prop k (a point on that prop).
    bool trace(const Vec3& o, const Vec3& d, float tmax, Hit& hit, int skipProp = 0) const {
        hit = Hit{};
        hit.t = tmax;
        bool any = false;
        if (!nodes_.empty()) {
            float inv[3] = {1.0f / (std::fabs(d.x) > 1e-9f ? d.x : 1e-9f), 1.0f / (std::fabs(d.y) > 1e-9f ? d.y : 1e-9f),
                            1.0f / (std::fabs(d.z) > 1e-9f ? d.z : 1e-9f)};
            const float oo[3] = {o.x, o.y, o.z};
            int stack[64];
            int sp = 0;
            stack[sp++] = 0;
            while (sp) {
                const BNode& n = nodes_[stack[--sp]];
                float tn, tf;
                if (!slab(oo, inv, n.mn, n.mx, hit.t, tn, tf)) continue;
                if (n.count > 0) {
                    for (int k = n.start; k < n.start + n.count; ++k) {
                        const MapBox& b0 = map_.boxes[prim_[k]];
                        if (b0.prop != 0 && (skipProp < 0 || b0.prop == skipProp)) continue;
                        const MapBox b = b0.prop != 0 ? occluderOf(b0) : b0;
                        if (b.shape == BoxShape::Cylinder) {
                            float tc;
                            Vec3 nc;
                            if (rayMapBox(b, o, d, hit.t, tc, nc) && tc > 1e-4f) {
                                hit.t = tc;
                                hit.face = -1;
                                hit.box = prim_[k];
                                any = true;
                            }
                            continue;
                        }
                        float bmn[3] = {b.minX, b.minY, b.minZ}, bmx[3] = {b.maxX, b.maxY, b.maxZ};
                        float t0, t1;
                        int axis = -1;
                        bool neg = false;
                        if (boxEntry(oo, inv, bmn, bmx, hit.t, t0, t1, axis, neg) && t0 > 1e-4f) {
                            hit.t = t0;
                            int f = axis * 2 + (neg ? 0 : 1);
                            hit.face = idx_.boxFace[prim_[k] * 6 + f];
                            hit.box = prim_[k];
                            any = true;
                        }
                    }
                } else if (sp < 62) {
                    stack[sp++] = n.left;
                    stack[sp++] = n.right;
                }
            }
        }
        for (size_t i = 0; i < map_.ramps.size(); ++i) {
            const MapRamp& r = map_.ramps[i];
            float y0 = r.y0, y1 = r.y1;
            Vec3 p0{r.minX, y0, r.minZ};
            Vec3 n = !r.alongX ? Vec3{0, r.maxZ - r.minZ, -(y1 - y0)} : Vec3{-(y1 - y0), r.maxX - r.minX, 0};
            float dn = dot(n, d);
            if (std::fabs(dn) < 1e-9f) continue;
            float t = dot(n, p0 - o) / dn;
            if (t <= 1e-4f || t >= hit.t) continue;
            Vec3 p = o + d * t;
            if (p.x < r.minX || p.x > r.maxX || p.z < r.minZ || p.z > r.maxZ) continue;
            hit.t = t;
            hit.face = idx_.rampTop[i];
            hit.box = -1;
            any = true;
        }
        if (d.y < -1e-7f) {
            float t = -o.y / d.y;
            if (t > 1e-4f && t < hit.t) {
                hit.t = t;
                hit.face = idx_.ground;
                hit.box = -1;
                any = true;
            }
        }
        return any;
    }

    bool occluded(const Vec3& o, const Vec3& d, float tmax, int skipProp = 0) const {
        Hit h;
        return trace(o, d, tmax, h, skipProp);
    }

    bool insideSolid(const Vec3& p) const {
        if (nodes_.empty()) return false;
        int stack[64];
        int sp = 0;
        stack[sp++] = 0;
        const float pp[3] = {p.x, p.y, p.z};
        while (sp) {
            const BNode& n = nodes_[stack[--sp]];
            bool in = true;
            for (int a = 0; a < 3; ++a)
                if (pp[a] < n.mn[a] || pp[a] > n.mx[a]) in = false;
            if (!in) continue;
            if (n.count > 0) {
                for (int k = n.start; k < n.start + n.count; ++k) {
                    const MapBox& b0 = map_.boxes[prim_[k]];
                    const MapBox b = b0.prop != 0 ? occluderOf(b0) : b0;
                    const float e = 0.004f;
                    if (p.x > b.minX + e && p.x < b.maxX - e && p.y > b.minY + e && p.y < b.maxY - e && p.z > b.minZ + e && p.z < b.maxZ - e) {
                        if (b.shape != BoxShape::Cylinder) return true;
                        // A pillar: inside its round outline, not just its box (else its slanted sides count as buried).
                        // (the 16-sided outline's flats sit at cos(pi/16) of the radius)
                        const float rx = (b.maxX - b.minX) * 0.49f - e, rz = (b.maxZ - b.minZ) * 0.49f - e;
                        const float dx = (p.x - (b.minX + b.maxX) * 0.5f) / rx, dz = (p.z - (b.minZ + b.maxZ) * 0.5f) / rz;
                        if (dx * dx + dz * dz < 1.0f) return true;
                    }
                }
            } else if (sp < 62) {
                stack[sp++] = n.left;
                stack[sp++] = n.right;
            }
        }
        return false;
    }

private:
    static bool slab(const float o[3], const float inv[3], const float mn[3], const float mx[3], float tmax, float& t0, float& t1) {
        t0 = 0.0f;
        t1 = tmax;
        for (int a = 0; a < 3; ++a) {
            float ta = (mn[a] - o[a]) * inv[a], tb = (mx[a] - o[a]) * inv[a];
            if (ta > tb) std::swap(ta, tb);
            t0 = std::max(t0, ta);
            t1 = std::min(t1, tb);
            if (t0 > t1) return false;
        }
        return true;
    }

    static bool boxEntry(const float o[3], const float inv[3], const float mn[3], const float mx[3], float tmax, float& t0, float& t1,
                         int& axis, bool& neg) {
        t0 = -1e30f;
        t1 = tmax;
        for (int a = 0; a < 3; ++a) {
            float ta = (mn[a] - o[a]) * inv[a], tb = (mx[a] - o[a]) * inv[a];
            bool entersMin = true;
            if (ta > tb) {
                std::swap(ta, tb);
                entersMin = false;
            }
            if (ta > t0) {
                t0 = ta;
                axis = a;
                neg = entersMin; // entering through the min side -> the face whose normal is -axis
            }
            t1 = std::min(t1, tb);
            if (t0 > t1) return false;
        }
        return t0 < tmax && axis >= 0;
    }

    int build(int start, int end) {
        BNode n;
        for (int a = 0; a < 3; ++a) {
            n.mn[a] = 1e30f;
            n.mx[a] = -1e30f;
        }
        for (int k = start; k < end; ++k) {
            const MapBox& b = map_.boxes[prim_[k]];
            float bmn[3] = {b.minX, b.minY, b.minZ}, bmx[3] = {b.maxX, b.maxY, b.maxZ};
            for (int a = 0; a < 3; ++a) {
                n.mn[a] = std::min(n.mn[a], bmn[a]);
                n.mx[a] = std::max(n.mx[a], bmx[a]);
            }
        }
        int me = static_cast<int>(nodes_.size());
        nodes_.push_back(n);
        if (end - start <= 4) {
            nodes_[me].start = start;
            nodes_[me].count = end - start;
            return me;
        }
        int axis = 0;
        float ext = -1.0f;
        for (int a = 0; a < 3; ++a)
            if (n.mx[a] - n.mn[a] > ext) {
                ext = n.mx[a] - n.mn[a];
                axis = a;
            }
        int mid = (start + end) / 2;
        auto centre = [&](int i) {
            const MapBox& b = map_.boxes[i];
            return axis == 0 ? b.minX + b.maxX : (axis == 1 ? b.minY + b.maxY : b.minZ + b.maxZ);
        };
        std::nth_element(prim_.begin() + start, prim_.begin() + mid, prim_.begin() + end, [&](int a, int b) { return centre(a) < centre(b); });
        int l = build(start, mid);
        int r = build(mid, end);
        nodes_[me].left = l;
        nodes_[me].right = r;
        return me;
    }

    const GameMap& map_;
    const FaceIndex& idx_;
    std::vector<BNode> nodes_;
    std::vector<int> prim_;
};

void parallelFor(int n, int threads, const std::function<void(int)>& f) {
    int hw = static_cast<int>(std::thread::hardware_concurrency());
    int t = threads > 0 ? threads : std::max(1, hw);
    std::atomic<int> next{0};
    auto worker = [&]() {
        for (;;) {
            int b = next.fetch_add(128);
            if (b >= n) break;
            int e = std::min(n, b + 128);
            for (int i = b; i < e; ++i) f(i);
        }
    };
    std::vector<std::thread> pool;
    for (int i = 1; i < t; ++i) pool.emplace_back(worker);
    worker();
    for (auto& th : pool) th.join();
}

void tangentFrame(const Vec3& n, Vec3& t, Vec3& b) {
    Vec3 a = std::fabs(n.y) < 0.9f ? Vec3{0, 1, 0} : Vec3{1, 0, 0};
    t = normalize(cross(a, n));
    b = cross(n, t);
}

// Cosine-weighted direction k of count around n, with a per-sample random rotation (stratified).
Vec3 cosineDir(const Vec3& n, const Vec3& t, const Vec3& b, int k, int count, float r1, float r2) {
    float u1 = (k + r1) / count;
    float u2 = std::fmod(k * 0.6180339887f + r2, 1.0f);
    float r = std::sqrt(u1), phi = 6.2831853f * u2;
    return normalize(t * (r * std::cos(phi)) + b * (r * std::sin(phi)) + n * std::sqrt(std::max(0.0f, 1.0f - u1)));
}

float lightFalloff(float d, float range) {
    float x = d / range;
    float win = clampf(1.0f - x * x * x * x, 0.0f, 1.0f);
    return win * win / (1.0f + d * d);
}

} // namespace

std::vector<BakeFace> buildBakeFaces(const GameMap& map) {
    FaceIndex idx;
    return buildFaces(map, idx);
}

void lightPoints(const GameMap& map, const LightBake& bake, const Vec3& sunDir, const std::vector<Vec3>& pos, const std::vector<Vec3>& nrm,
                 const std::vector<uint16_t>& skipProp, int rays, std::vector<float>& rgba) {
    const size_t n = pos.size();
    rgba.assign(n * 4, 0.0f);
    if (n == 0) return;
    FaceIndex idx;
    std::vector<BakeFace> faces = buildFaces(map, idx);
    const bool usable = bake.baked && faces.size() == bake.faces.size() && bake.texels.size() >= static_cast<size_t>(bake.atlasW) * bake.atlasH * 4;
    Scene scene(map, idx);
    const Vec3 L = normalize(sunDir);
    const Vec3 sunCol = sunTint() * kSunIntensity;
    const int AW = bake.atlasW;
    rays = std::max(4, rays);
    auto texel = [&](int face, const Vec3& p) -> const float* {
        const BakeFace& f = bake.faces[face];
        Vec3 d = p - f.p0;
        float su = clampf(dot(d, f.u) / std::max(1e-6f, dot(f.u, f.u)), 0.0f, 0.9999f);
        float sv = clampf(dot(d, f.v) / std::max(1e-6f, dot(f.v, f.v)), 0.0f, 0.9999f);
        size_t t = static_cast<size_t>(f.y + static_cast<int>(sv * f.h)) * AW + (f.x + static_cast<int>(su * f.w));
        return &bake.texels[t * 4];
    };
    parallelFor(static_cast<int>(n), 0, [&](int i) {
        Vec3 nn = normalize(nrm[i]);
        Vec3 o = pos[i] + nn * 0.012f;
        int skip = i < static_cast<int>(skipProp.size()) ? skipProp[i] : 0;
        Vec3 sum{0.42f, 0.45f, 0.52f}; // the flat placeholder light when there is no bake
        uint32_t seed = static_cast<uint32_t>(i) * 2654435761u + 0x2545F491u;
        if (usable) {
            sum = {};
            Vec3 tg, bt;
            tangentFrame(nn, tg, bt);
            float r1 = hashUnit(seed), r2 = hashUnit(seed ^ 0x68bc21ebu);
            for (int k = 0; k < rays; ++k) {
                Vec3 d = cosineDir(nn, tg, bt, k, rays, hashUnit(seed + k * 7919u) * 0.999f, r1 + r2);
                Hit h;
                if (scene.trace(o, d, 300.0f, h, skip)) {
                    if (h.face >= 0) {
                        const BakeFace& hf = bake.faces[h.face];
                        const float* tx = texel(h.face, o + d * h.t);
                        Vec3 e = sunCol * (std::max(0.0f, dot(hf.n, L)) * tx[3]) + Vec3{tx[0], tx[1], tx[2]};
                        Vec3 a = surfaceAlbedo(hf.mat);
                        sum += Vec3{a.x * e.x, a.y * e.y, a.z * e.z} + surfaceEmission(hf.mat);
                    } else if (h.box >= 0 && map.boxes[h.box].prop != 0) {
                        sum += propRadiance(map.boxes[h.box].mat);
                    }
                } else {
                    sum += skyRadiance(d);
                }
            }
            sum = sum * (1.0f / rays);
        }
        // Sun visibility past the level (props shade each other through the renderer's shadow map instead).
        Vec3 jt, jb;
        tangentFrame(L, jt, jb);
        int lit = 0;
        const int sunRays = 3;
        for (int k = 0; k < sunRays; ++k) {
            float c = hashUnit(seed * 3u + k * 101u) - 0.5f, e = hashUnit(seed * 7u + k * 211u) - 0.5f;
            Vec3 dir = normalize(L + jt * (c * 0.018f) + jb * (e * 0.018f));
            if (!scene.occluded(o, dir, 400.0f, -1)) ++lit;
        }
        rgba[static_cast<size_t>(i) * 4 + 0] = sum.x;
        rgba[static_cast<size_t>(i) * 4 + 1] = sum.y;
        rgba[static_cast<size_t>(i) * 4 + 2] = sum.z;
        rgba[static_cast<size_t>(i) * 4 + 3] = lit / float(sunRays);
    });
}

// ---------------------------------------------------------------------------------------------
// Baking
// ---------------------------------------------------------------------------------------------

LightBake flatLighting(const GameMap& map, float tpm) {
    LightBake out;
    FaceIndex idx;
    out.faces = buildFaces(map, idx);
    layoutFaces(out.faces, tpm, out.atlasW, out.atlasH);
    out.texels.assign(static_cast<size_t>(out.atlasW) * out.atlasH * 4, 0.0f);
    for (size_t i = 0; i < out.texels.size(); i += 4) {
        out.texels[i] = 0.42f;
        out.texels[i + 1] = 0.45f;
        out.texels[i + 2] = 0.52f;
        out.texels[i + 3] = 1.0f;
    }
    return out;
}

LightBake bakeLighting(const GameMap& map, const BakeSettings& s) {
    auto t0 = std::chrono::steady_clock::now();
    LightBake out;
    FaceIndex idx;
    out.faces = buildFaces(map, idx);
    layoutFaces(out.faces, s.texelsPerMeter, out.atlasW, out.atlasH);
    const int AW = out.atlasW, AH = out.atlasH;
    const size_t N = static_cast<size_t>(AW) * AH;
    Scene scene(map, idx);
    const Vec3 L = normalize(s.sunDir);
    const Vec3 sunCol = sunTint() * kSunIntensity;
    std::atomic<long long> rays{0};

    // Texel records.
    std::vector<int> faceOf(N, -1);
    std::vector<uint8_t> valid(N, 0);
    std::vector<Vec3> pos(N), nrm(N);
    std::vector<int> work; // valid texel indices
    for (size_t fi = 0; fi < out.faces.size(); ++fi) {
        const BakeFace& f = out.faces[fi];
        for (int j = -1; j <= f.h; ++j)
            for (int i = -1; i <= f.w; ++i) faceOf[static_cast<size_t>(f.y + j) * AW + (f.x + i)] = static_cast<int>(fi);
        float vlen = length(f.v);
        for (int j = 0; j < f.h; ++j) {
            for (int i = 0; i < f.w; ++i) {
                float su = (i + 0.5f) / f.w, sv = (j + 0.5f) / f.h;
                Vec3 p = f.p0 + f.u * su + f.v * sv;
                size_t t = static_cast<size_t>(f.y + j) * AW + (f.x + i);
                pos[t] = p;
                nrm[t] = f.n;
                bool ok = !scene.insideSolid(p + f.n * 0.03f);
                if (ok && idx.clipY0[fi] >= 0.0f) ok = sv * vlen <= lerpf(idx.clipY0[fi], idx.clipY1[fi], su) + 0.02f;
                valid[t] = ok ? 1 : 0;
                if (ok) work.push_back(static_cast<int>(t));
            }
        }
    }
    const int W = static_cast<int>(work.size());

    // Pass 1: direct light. Sun visibility with jittered rays; point lights fully (shadowed).
    std::vector<float> sunVis(N, 0.0f);
    std::vector<Vec3> direct(N), point(N);
    parallelFor(W, s.threads, [&](int wi) {
        size_t t = static_cast<size_t>(work[wi]);
        const BakeFace& f = out.faces[faceOf[t]];
        Vec3 p = pos[t], n = nrm[t];
        long long rc = 0;
        float ndl = dot(n, L);
        float vis = 0.0f;
        if (ndl > 0.0f) {
            Vec3 tu = f.u * (1.0f / f.w), tv = f.v * (1.0f / f.h);
            Vec3 jt, jb;
            tangentFrame(L, jt, jb);
            int hits = 0;
            for (int k = 0; k < s.sunSamples; ++k) {
                uint32_t seed = static_cast<uint32_t>(t * 9781u + k * 6271u);
                float a = hashUnit(seed) - 0.5f, b = hashUnit(seed ^ 0x9e3779b9u) - 0.5f;
                float c = hashUnit(seed * 3u + 1u) - 0.5f, e = hashUnit(seed * 7u + 5u) - 0.5f;
                Vec3 o = p + tu * (a * 0.9f) + tv * (b * 0.9f) + n * 0.02f;
                Vec3 dir = normalize(L + jt * (c * 0.018f) + jb * (e * 0.018f)); // ~0.5 deg sun disc
                ++rc;
                if (!scene.occluded(o, dir, 400.0f, -1)) ++hits;
            }
            vis = hits / float(std::max(1, s.sunSamples));
        }
        sunVis[t] = vis;
        Vec3 pl{};
        for (const MapLight& lt : map.lights) {
            Vec3 d = lt.pos - p;
            float dist = length(d);
            if (dist > lt.range || dist < 1e-3f) continue;
            Vec3 dn = d / dist;
            float nl = dot(n, dn);
            if (nl <= 0.0f) continue;
            ++rc;
            if (scene.occluded(p + n * 0.02f, dn, dist - 0.06f)) continue;
            pl += lt.color * (lt.intensity * nl * lightFalloff(dist, lt.range));
        }
        point[t] = pl;
        direct[t] = sunCol * (std::max(0.0f, ndl) * vis) + pl;
        rays += rc;
    });

    // Spread values into texels that are inside other geometry or off a trapezoid, so lookups near face edges
    // and bilinear filtering never pick up black.
    auto dilate = [&](auto& arr) {
        std::vector<uint8_t> have = valid;
        for (int iter = 0; iter < 48; ++iter) {
            bool changed = false;
            std::vector<uint8_t> next = have;
            for (int y = 0; y < AH; ++y) {
                for (int x = 0; x < AW; ++x) {
                    size_t t = static_cast<size_t>(y) * AW + x;
                    if (have[t] || faceOf[t] < 0) continue;
                    using T = std::decay_t<decltype(arr[0])>;
                    T sum{};
                    int cnt = 0;
                    for (int dy = -1; dy <= 1; ++dy)
                        for (int dx = -1; dx <= 1; ++dx) {
                            int nx = x + dx, ny = y + dy;
                            if (nx < 0 || ny < 0 || nx >= AW || ny >= AH) continue;
                            size_t q = static_cast<size_t>(ny) * AW + nx;
                            if (have[q] && faceOf[q] == faceOf[t]) {
                                sum = sum + arr[q];
                                ++cnt;
                            }
                        }
                    if (cnt) {
                        arr[t] = sum * (1.0f / cnt);
                        next[t] = 1;
                        changed = true;
                    }
                }
            }
            have.swap(next);
            if (!changed) break;
        }
    };
    dilate(direct);

    auto texelAt = [&](int face, const Vec3& p) -> size_t {
        const BakeFace& f = out.faces[face];
        Vec3 d = p - f.p0;
        float su = clampf(dot(d, f.u) / std::max(1e-6f, dot(f.u, f.u)), 0.0f, 0.9999f);
        float sv = clampf(dot(d, f.v) / std::max(1e-6f, dot(f.v, f.v)), 0.0f, 0.9999f);
        return static_cast<size_t>(f.y + static_cast<int>(sv * f.h)) * AW + (f.x + static_cast<int>(su * f.w));
    };

    // Indirect passes: gather over the hemisphere. A ray that escapes sees the sky; one that hits a surface
    // sees what that surface reflects (its albedo times the light on it) plus anything it emits.
    auto gather = [&](int count, const std::vector<Vec3>* prev, std::vector<Vec3>& dst, int pass) {
        parallelFor(W, s.threads, [&](int wi) {
            size_t t = static_cast<size_t>(work[wi]);
            Vec3 p = pos[t], n = nrm[t], tg, bt;
            tangentFrame(n, tg, bt);
            uint32_t seed = static_cast<uint32_t>(t * 2654435761u + pass * 40503u);
            float r1 = hashUnit(seed), r2 = hashUnit(seed ^ 0x68bc21ebu);
            Vec3 sum{};
            for (int k = 0; k < count; ++k) {
                float jit = hashUnit(seed + k * 7919u);
                Vec3 d = cosineDir(n, tg, bt, k, count, jit * 0.999f, r2 + r1);
                Hit h;
                if (scene.trace(p + n * 0.02f, d, 300.0f, h)) {
                    if (h.face >= 0) {
                        const BakeFace& hf = out.faces[h.face];
                        size_t q = texelAt(h.face, p + d * h.t);
                        Vec3 e = direct[q];
                        if (prev) e = e + (*prev)[q];
                        Vec3 a = surfaceAlbedo(hf.mat);
                        sum += Vec3{a.x * e.x, a.y * e.y, a.z * e.z} + surfaceEmission(hf.mat);
                    } else if (h.box >= 0 && map.boxes[h.box].prop != 0) {
                        sum += propRadiance(map.boxes[h.box].mat);
                    }
                } else {
                    sum += skyRadiance(d);
                }
            }
            dst[t] = sum * (1.0f / count);
            rays += count;
        });
    };
    std::vector<Vec3> ind1(N), ind2;
    gather(std::max(4, s.gatherRays), nullptr, ind1, 1);
    dilate(ind1);
    std::vector<Vec3>* finalInd = &ind1;
    if (s.bounceRays > 0) {
        ind2.assign(N, Vec3{});
        gather(s.bounceRays, &ind1, ind2, 2);
        dilate(ind2);
        finalInd = &ind2;
    }

    // 5x5 blur of the indirect term within each face (bounce light is smooth; this hides sampling noise).
    std::vector<Vec3> smooth = *finalInd;
    for (int wi = 0; wi < W; ++wi) {
        size_t t = static_cast<size_t>(work[wi]);
        int x = static_cast<int>(t % AW), y = static_cast<int>(t / AW);
        Vec3 sum{};
        float wsum = 0.0f;
        for (int dy = -2; dy <= 2; ++dy)
            for (int dx = -2; dx <= 2; ++dx) {
                int qx = x + dx, qy = y + dy;
                if (qx < 0 || qy < 0 || qx >= AW || qy >= AH) continue;
                size_t q = static_cast<size_t>(qy) * AW + qx;
                if (faceOf[q] != faceOf[t] || !valid[q]) continue;
                static const float k5[5] = {1.0f, 4.0f, 6.0f, 4.0f, 1.0f};
                float w = k5[dx + 2] * k5[dy + 2];
                sum += (*finalInd)[q] * w;
                wsum += w;
            }
        smooth[t] = sum * (1.0f / wsum);
    }
    // A second pass of the same filter (bounce light varies slowly; texels are 25 cm).
    {
        std::vector<Vec3> src = smooth;
        for (int wi = 0; wi < W; ++wi) {
            size_t t = static_cast<size_t>(work[wi]);
            int x = static_cast<int>(t % AW), y = static_cast<int>(t / AW);
            Vec3 sum{};
            float wsum = 0.0f;
            for (int dy = -2; dy <= 2; ++dy)
                for (int dx = -2; dx <= 2; ++dx) {
                    int qx = x + dx, qy = y + dy;
                    if (qx < 0 || qy < 0 || qx >= AW || qy >= AH) continue;
                    size_t q = static_cast<size_t>(qy) * AW + qx;
                    if (faceOf[q] != faceOf[t] || !valid[q]) continue;
                    static const float k5[5] = {1.0f, 4.0f, 6.0f, 4.0f, 1.0f};
                    float w = k5[dx + 2] * k5[dy + 2];
                    sum += src[q] * w;
                    wsum += w;
                }
            smooth[t] = sum * (1.0f / wsum);
        }
    }
    dilate(smooth);
    dilate(point);
    std::vector<float> vis = sunVis;
    {
        std::vector<Vec3> visV(N);
        for (size_t t = 0; t < N; ++t) visV[t] = {vis[t], 0, 0};
        dilate(visV);
        for (size_t t = 0; t < N; ++t) vis[t] = visV[t].x;
    }
    out.texels.assign(N * 4, 0.0f);
    for (size_t t = 0; t < N; ++t) {
        Vec3 c = smooth[t] + point[t];
        out.texels[t * 4 + 0] = c.x;
        out.texels[t * 4 + 1] = c.y;
        out.texels[t * 4 + 2] = c.z;
        out.texels[t * 4 + 3] = vis[t];
    }

    // Ambient probes for moving objects: sky + bounced light + point lights from six directions (no direct sun;
    // the shader adds that with its own shadowing).
    float maxY = 2.0f;
    for (const MapBox& b : map.boxes) maxY = std::max(maxY, std::min(b.maxY, 14.0f));
    out.probeCell = 2.0f;
    out.probeStepY = 1.6f;
    out.probeOrigin = {0.0f, 0.7f, 0.0f};
    out.pnx = static_cast<int>(map.width / out.probeCell) + 1;
    out.pnz = static_cast<int>(map.depth / out.probeCell) + 1;
    out.pny = std::clamp(static_cast<int>((maxY + 0.5f) / out.probeStepY) + 1, 1, 9);
    const int P = out.pnx * out.pny * out.pnz;
    out.probes.assign(static_cast<size_t>(P) * 6, Vec3{});
    std::vector<uint8_t> pvalid(P, 0);
    static const Vec3 axes[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    parallelFor(P, s.threads, [&](int pi) {
        int ix = pi % out.pnx, iy = (pi / out.pnx) % out.pny, iz = pi / (out.pnx * out.pny);
        Vec3 p = out.probeOrigin + Vec3{ix * out.probeCell, iy * out.probeStepY, iz * out.probeCell};
        if (scene.insideSolid(p)) return;
        pvalid[pi] = 1;
        long long rc = 0;
        for (int a = 0; a < 6; ++a) {
            Vec3 n = axes[a], tg, bt;
            tangentFrame(n, tg, bt);
            uint32_t seed = static_cast<uint32_t>(pi * 7349u + a * 911u);
            float r2 = hashUnit(seed);
            Vec3 sum{};
            for (int k = 0; k < s.probeRays; ++k) {
                Vec3 d = cosineDir(n, tg, bt, k, s.probeRays, hashUnit(seed + k * 131u) * 0.999f, r2);
                Hit h;
                ++rc;
                if (scene.trace(p, d, 300.0f, h)) {
                    if (h.face >= 0) {
                        size_t q = texelAt(h.face, p + d * h.t);
                        Vec3 e = direct[q] + smooth[q];
                        Vec3 al = surfaceAlbedo(out.faces[h.face].mat);
                        sum += Vec3{al.x * e.x, al.y * e.y, al.z * e.z} + surfaceEmission(out.faces[h.face].mat);
                    } else if (h.box >= 0 && map.boxes[h.box].prop != 0) {
                        sum += propRadiance(map.boxes[h.box].mat);
                    }
                } else {
                    sum += skyRadiance(d);
                }
            }
            Vec3 v = sum * (1.0f / s.probeRays);
            for (const MapLight& lt : map.lights) {
                Vec3 d = lt.pos - p;
                float dist = length(d);
                if (dist > lt.range || dist < 1e-3f) continue;
                Vec3 dn = d / dist;
                float nl = dot(n, dn);
                if (nl <= 0.0f) continue;
                ++rc;
                if (scene.occluded(p, dn, dist - 0.06f)) continue;
                v += lt.color * (lt.intensity * nl * lightFalloff(dist, lt.range));
            }
            out.probes[static_cast<size_t>(pi) * 6 + a] = v;
        }
        rays += rc;
    });
    // Probes buried in walls take their neighbours' light.
    for (int iter = 0; iter < 16; ++iter) {
        bool changed = false;
        std::vector<uint8_t> next = pvalid;
        for (int pi = 0; pi < P; ++pi) {
            if (pvalid[pi]) continue;
            int ix = pi % out.pnx, iy = (pi / out.pnx) % out.pny, iz = pi / (out.pnx * out.pny);
            Vec3 sum[6]{};
            int cnt = 0;
            for (int dz = -1; dz <= 1; ++dz)
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        int nx = ix + dx, ny = iy + dy, nz = iz + dz;
                        if (nx < 0 || ny < 0 || nz < 0 || nx >= out.pnx || ny >= out.pny || nz >= out.pnz) continue;
                        int q = nx + ny * out.pnx + nz * out.pnx * out.pny;
                        if (!pvalid[q]) continue;
                        for (int a = 0; a < 6; ++a) sum[a] += out.probes[static_cast<size_t>(q) * 6 + a];
                        ++cnt;
                    }
            if (cnt) {
                for (int a = 0; a < 6; ++a) out.probes[static_cast<size_t>(pi) * 6 + a] = sum[a] * (1.0f / cnt);
                next[pi] = 1;
                changed = true;
            }
        }
        pvalid.swap(next);
        if (!changed) break;
    }

    out.rays = rays;
    out.baked = true;
    out.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    return out;
}

// ---------------------------------------------------------------------------------------------
// Bake cache
// ---------------------------------------------------------------------------------------------

static uint64_t fnv(uint64_t h, const void* data, size_t n) {
    const unsigned char* p = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < n; ++i) {
        h ^= p[i];
        h *= 1099511628211ull;
    }
    return h;
}

static uint64_t bakeKey(const GameMap& m, const BakeSettings& s) {
    uint64_t h = 1469598103934665603ull;
    const uint32_t version = 8; // 8: pillars' sides lit (were taken as buried in their own box); 7: props (no lightmap faces, block sky and bounce light but not the sun; slightly inset)
    h = fnv(h, &version, sizeof(version));
    h = fnv(h, &m.width, sizeof(float));
    h = fnv(h, &m.depth, sizeof(float));
    int ground = static_cast<int>(m.ground);
    h = fnv(h, &ground, sizeof(ground));
    // Field by field (struct padding bytes are not deterministic).
    for (const MapBox& b : m.boxes) {
        float f[9] = {b.minX, b.maxX, b.minY, b.maxY, b.minZ, b.maxZ, float(static_cast<int>(b.mat)), float(static_cast<int>(b.shape)),
                      b.prop != 0 ? 1.0f : 0.0f};
        h = fnv(h, f, sizeof(f));
    }
    for (const MapRamp& r : m.ramps) {
        float f[8] = {r.minX, r.maxX, r.minZ, r.maxZ, r.y0, r.y1, r.alongX ? 1.0f : 0.0f, float(static_cast<int>(r.mat))};
        h = fnv(h, f, sizeof(f));
    }
    for (const MapLight& l : m.lights) {
        float f[8] = {l.pos.x, l.pos.y, l.pos.z, l.color.x, l.color.y, l.color.z, l.intensity, l.range};
        h = fnv(h, f, sizeof(f));
    }
    float k[] = {s.sunDir.x, s.sunDir.y, s.sunDir.z, s.texelsPerMeter, float(s.gatherRays), float(s.bounceRays), float(s.sunSamples),
                 float(s.probeRays), kSunIntensity};
    h = fnv(h, k, sizeof(k));
    Vec3 sky[3] = {sunTint(), skyZenith(), skyHorizon()};
    h = fnv(h, sky, sizeof(sky));
    return h;
}

LightBake bakeLightingCached(const GameMap& map, const BakeSettings& s, const std::string& cacheDir, bool* fromCache) {
    if (fromCache) *fromCache = false;
    uint64_t key = bakeKey(map, s);
    char name[64];
    std::snprintf(name, sizeof(name), "%016llx.lmc", static_cast<unsigned long long>(key));
    std::string path = cacheDir + name;
    auto t0 = std::chrono::steady_clock::now();
    FILE* frb = nullptr;
    if (fopen_s(&frb, path.c_str(), "rb") == 0 && frb) {
        FILE* f = frb;
        LightBake out;
        FaceIndex idx;
        out.faces = buildFaces(map, idx);
        uint64_t k = 0;
        int dims[5] = {};
        bool ok = std::fread(&k, sizeof(k), 1, f) == 1 && k == key && std::fread(dims, sizeof(dims), 1, f) == 1;
        if (ok) {
            out.atlasW = dims[0];
            out.atlasH = dims[1];
            out.pnx = dims[2];
            out.pny = dims[3];
            out.pnz = dims[4];
            int aw = 0, ah = 0;
            layoutFaces(out.faces, s.texelsPerMeter, aw, ah);
            ok = aw == out.atlasW && ah == out.atlasH;
            out.texels.resize(static_cast<size_t>(out.atlasW) * out.atlasH * 4);
            out.probes.resize(static_cast<size_t>(out.pnx) * out.pny * out.pnz * 6);
            float pinfo[5] = {};
            ok = ok && std::fread(pinfo, sizeof(pinfo), 1, f) == 1 &&
                 std::fread(out.texels.data(), sizeof(float), out.texels.size(), f) == out.texels.size() &&
                 std::fread(out.probes.data(), sizeof(Vec3), out.probes.size(), f) == out.probes.size();
            out.probeOrigin = {pinfo[0], pinfo[1], pinfo[2]};
            out.probeCell = pinfo[3];
            out.probeStepY = pinfo[4];
        }
        std::fclose(f);
        if (ok) {
            out.baked = true;
            out.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            if (fromCache) *fromCache = true;
            return out;
        }
    }
    LightBake out = bakeLighting(map, s);
    CreateDirectoryA(cacheDir.c_str(), nullptr);
    FILE* fwb = nullptr;
    if (fopen_s(&fwb, path.c_str(), "wb") == 0 && fwb) {
        FILE* f = fwb;
        int dims[5] = {out.atlasW, out.atlasH, out.pnx, out.pny, out.pnz};
        float pinfo[5] = {out.probeOrigin.x, out.probeOrigin.y, out.probeOrigin.z, out.probeCell, out.probeStepY};
        std::fwrite(&key, sizeof(key), 1, f);
        std::fwrite(dims, sizeof(dims), 1, f);
        std::fwrite(pinfo, sizeof(pinfo), 1, f);
        std::fwrite(out.texels.data(), sizeof(float), out.texels.size(), f);
        std::fwrite(out.probes.data(), sizeof(Vec3), out.probes.size(), f);
        std::fclose(f);
    }
    return out;
}

void LightBake::ambientAt(const Vec3& p, Vec3 c[6]) const {
    if (!baked || probes.empty()) {
        c[0] = c[1] = c[4] = c[5] = {0.36f, 0.39f, 0.45f};
        c[2] = {0.42f, 0.50f, 0.66f};
        c[3] = {0.20f, 0.18f, 0.15f};
        return;
    }
    float fx = clampf((p.x - probeOrigin.x) / probeCell, 0.0f, pnx - 1.001f);
    float fy = clampf((p.y - probeOrigin.y) / probeStepY, 0.0f, std::max(0.0f, pny - 1.001f));
    float fz = clampf((p.z - probeOrigin.z) / probeCell, 0.0f, pnz - 1.001f);
    int x0 = static_cast<int>(fx), y0 = static_cast<int>(fy), z0 = static_cast<int>(fz);
    int x1 = std::min(x0 + 1, pnx - 1), y1 = std::min(y0 + 1, pny - 1), z1 = std::min(z0 + 1, pnz - 1);
    float ax = fx - x0, ay = fy - y0, az = fz - z0;
    for (int a = 0; a < 6; ++a) c[a] = Vec3{};
    for (int k = 0; k < 8; ++k) {
        int xi = (k & 1) ? x1 : x0, yi = (k & 2) ? y1 : y0, zi = (k & 4) ? z1 : z0;
        float w = ((k & 1) ? ax : 1.0f - ax) * ((k & 2) ? ay : 1.0f - ay) * ((k & 4) ? az : 1.0f - az);
        size_t q = (static_cast<size_t>(xi) + static_cast<size_t>(yi) * pnx + static_cast<size_t>(zi) * pnx * pny) * 6;
        for (int a = 0; a < 6; ++a) c[a] += probes[q + a] * w;
    }
}

bool LightBake::sample(const Vec3& p, const Vec3& n, Vec3& indirect, float& sunVis) const {
    for (const BakeFace& f : faces) {
        if (dot(f.n, n) < 0.99f || std::fabs(dot(p - f.p0, f.n)) > 0.02f) continue;
        Vec3 d = p - f.p0;
        float su = dot(d, f.u) / std::max(1e-6f, dot(f.u, f.u));
        float sv = dot(d, f.v) / std::max(1e-6f, dot(f.v, f.v));
        if (su < 0.0f || su > 1.0f || sv < 0.0f || sv > 1.0f) continue;
        int x = f.x + std::min(f.w - 1, static_cast<int>(su * f.w));
        int y = f.y + std::min(f.h - 1, static_cast<int>(sv * f.h));
        size_t t = (static_cast<size_t>(y) * atlasW + x) * 4;
        indirect = {texels[t], texels[t + 1], texels[t + 2]};
        sunVis = texels[t + 3];
        return true;
    }
    return false;
}

} // namespace us
