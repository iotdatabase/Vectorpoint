#include "detail.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

namespace us {
namespace {

uint32_t mixBits(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

// Stable pseudo-random value in [0, 1) from a position and a salt (same level -> same dressing).
float hash01(float a, float b, uint32_t salt) {
    uint32_t ia = static_cast<uint32_t>(static_cast<int32_t>(std::lround(a * 10.0f)));
    uint32_t ib = static_cast<uint32_t>(static_cast<int32_t>(std::lround(b * 10.0f)));
    uint32_t h = mixBits(ia * 73856093u ^ ib * 19349663u ^ mixBits(salt + 0x9e3779b9u));
    return (h & 0xFFFFFF) / float(0x1000000);
}

bool isDev(SurfaceMat m) { return m >= SurfaceMat::DevOrange; }
bool isStone(SurfaceMat m) { return m == SurfaceMat::Sandstone || m == SurfaceMat::Concrete; }
bool overlaps1(float a0, float a1, float b0, float b1) { return a0 < b1 && b0 < a1; }

bool boxesOverlap(const MapBox& a, const MapBox& b) {
    return overlaps1(a.minX, a.maxX, b.minX, b.maxX) && overlaps1(a.minY, a.maxY, b.minY, b.maxY) && overlaps1(a.minZ, a.maxZ, b.minZ, b.maxZ);
}

float rampY(const MapRamp& r, float x, float z) {
    float t = r.alongX ? (x - r.minX) / std::max(1e-4f, r.maxX - r.minX) : (z - r.minZ) / std::max(1e-4f, r.maxZ - r.minZ);
    t = std::clamp(t, 0.0f, 1.0f);
    return r.y0 + (r.y1 - r.y0) * t;
}

// Solid for placement: inside a box, under a ramp or the ground, or outside the playable area.
bool solidAt(const GameMap& map, const Vec3& p) {
    if (p.y < 0.0f || p.x < 0.0f || p.z < 0.0f || p.x > map.width || p.z > map.depth) return true;
    for (const MapBox& b : map.boxes)
        if (p.x > b.minX && p.x < b.maxX && p.y > b.minY && p.y < b.maxY && p.z > b.minZ && p.z < b.maxZ) return true;
    for (const MapRamp& r : map.ramps)
        if (p.x >= r.minX && p.x <= r.maxX && p.z >= r.minZ && p.z <= r.maxZ && p.y < rampY(r, p.x, p.z)) return true;
    return false;
}

// One vertical side of a box, facing along X (axis 0) or Z (axis 2).
struct Face {
    int axis = 0;
    float sign = 1.0f;
    float plane = 0.0f;
    float a0 = 0.0f, a1 = 0.0f; // extent along the face: z for X-facing sides, x for Z-facing sides
    float y0 = 0.0f, y1 = 0.0f;
    // The point at along-coordinate u, height y, d metres in front of the face.
    Vec3 at(float u, float y, float d) const { return axis == 0 ? Vec3{plane + sign * d, y, u} : Vec3{u, y, plane + sign * d}; }
};

void sidesOf(const MapBox& b, Face out[4]) {
    out[0] = {0, -1.0f, b.minX, b.minZ, b.maxZ, b.minY, b.maxY};
    out[1] = {0, 1.0f, b.maxX, b.minZ, b.maxZ, b.minY, b.maxY};
    out[2] = {2, -1.0f, b.minZ, b.minX, b.maxX, b.minY, b.maxY};
    out[3] = {2, 1.0f, b.maxZ, b.minX, b.maxX, b.minY, b.maxY};
}

// A box on a face: along [u0, u1], height [y0, y1], from d0 to d1 in front of it (negative = into the wall).
MapBox faceBox(const Face& f, float u0, float u1, float y0, float y1, float d0, float d1, SurfaceMat m) {
    float p0 = f.plane + f.sign * d0, p1 = f.plane + f.sign * d1;
    if (p0 > p1) std::swap(p0, p1);
    MapBox b{};
    b.minY = y0;
    b.maxY = y1;
    b.kind = BoxKind::Wall;
    b.mat = m;
    if (f.axis == 0) {
        b.minX = p0;
        b.maxX = p1;
        b.minZ = u0;
        b.maxZ = u1;
    } else {
        b.minZ = p0;
        b.maxZ = p1;
        b.minX = u0;
        b.maxX = u1;
    }
    return b;
}

// Is this part of the face open air for `depth` metres in front of it?
bool exposed(const GameMap& map, const Face& f, float u0, float u1, float y0, float y1, float depth) {
    int nu = std::max(2, static_cast<int>(std::ceil((u1 - u0) / 0.35f)) + 1);
    int ny = std::max(2, static_cast<int>(std::ceil((y1 - y0) / 0.35f)) + 1);
    for (float d : {0.06f, depth * 0.5f, depth})
        for (int i = 0; i < nu; ++i)
            for (int j = 0; j < ny; ++j) {
                float u = u0 + (u1 - u0) * i / (nu - 1), y = y0 + (y1 - y0) * j / (ny - 1);
                if (solidAt(map, f.at(u, y, d))) return false;
            }
    return true;
}

// A band around a box's sides standing o metres proud of them, built as four strips rather than one oversized box:
// an oversized box would hide most of its top or bottom face inside the wall, and the visible rim would share that
// face's (dark) lightmap texels. Sides with no open air in front of them are skipped.
void addBand(std::vector<MapBox>& add, const GameMap& map, const MapBox& b, float y0, float y1, float o, SurfaceMat m) {
    Face faces[4];
    sidesOf(b, faces);
    for (const Face& f : faces) {
        bool open = false;
        for (int k = 0; k < 10 && !open; ++k) {
            float u = f.a0 + (f.a1 - f.a0) * (k + 0.5f) / 10.0f;
            open = !solidAt(map, f.at(u, (y0 + y1) * 0.5f, 0.1f));
        }
        if (!open) continue;
        float u0 = f.a0, u1 = f.a1;
        if (f.axis == 0) { // the X-facing strips cover the corners
            u0 -= o;
            u1 += o;
        }
        add.push_back(faceBox(f, u0, u1, y0, y1, 0.0f, o, m));
    }
}

float floorInFront(const GameMap& map, const Face& f, float u) {
    Vec3 p = f.at(u, 0.0f, 0.6f);
    return sampleTerrainY(map, p.x, p.z);
}

} // namespace

std::vector<Vec3> cablePoints(const DetailCable& c, int count) {
    std::vector<Vec3> pts;
    count = std::max(2, count);
    for (int i = 0; i < count; ++i) {
        float t = i / float(count - 1);
        Vec3 p = c.a + (c.b - c.a) * t;
        p.y -= c.sag * 4.0f * t * (1.0f - t);
        pts.push_back(p);
    }
    return pts;
}

LevelDetail buildLevelDetail(const GameMap& withProps) {
    LevelDetail out;
    out.visual = withProps;
    // Dress the level's own walls only: props (barrels, pallets, sandbags) stand in front of them and are drawn on
    // their own.
    GameMap levelOnly = withProps;
    levelOnly.boxes.erase(std::remove_if(levelOnly.boxes.begin(), levelOnly.boxes.end(), [](const MapBox& b) { return b.prop != 0; }),
                          levelOnly.boxes.end());
    const GameMap& map = levelOnly;
    bool anyStone = false;
    for (const MapBox& b : map.boxes) anyStone = anyStone || isStone(b.mat);
    if (!anyStone) return out;
    std::vector<MapBox>& add = out.addedBoxes;
    std::vector<MapBox> keepOut; // around doorways: no windows or doors there

    // Doorway and window-opening frames: a timber lintel spanning between two walls gets jambs down both sides and
    // a header beam, all standing a few centimetres proud of the walls.
    for (const MapBox& L : map.boxes) {
        if (L.kind != BoxKind::Wall || L.mat != SurfaceMat::DarkTrim || L.minY < 1.8f) continue;
        for (int axis : {0, 2}) {
            float lo = axis == 0 ? L.minX : L.minZ, hi = axis == 0 ? L.maxX : L.maxZ;
            float c0 = axis == 0 ? L.minZ : L.minX, c1 = axis == 0 ? L.maxZ : L.maxX;
            bool sideA = false, sideB = false;
            for (const MapBox& w : map.boxes) {
                if (&w == &L || w.kind != BoxKind::Wall || !isStone(w.mat) || w.minY > L.minY - 1.0f || w.maxY < L.minY + 0.3f) continue;
                float wlo = axis == 0 ? w.minX : w.minZ, whi = axis == 0 ? w.maxX : w.maxZ;
                float wc0 = axis == 0 ? w.minZ : w.minX, wc1 = axis == 0 ? w.maxZ : w.maxX;
                if (!overlaps1(wc0, wc1, c0 + 0.05f, c1 - 0.05f)) continue;
                if (std::fabs(whi - lo) < 0.06f) sideA = true;
                if (std::fabs(wlo - hi) < 0.06f) sideB = true;
            }
            if (!sideA || !sideB) continue;
            float mid = (lo + hi) * 0.5f, cc = (c0 + c1) * 0.5f;
            float fx = axis == 0 ? mid : cc, fz = axis == 0 ? cc : mid;
            float floorY = sampleTerrainY(map, fx, fz);
            for (const MapBox& s : map.boxes) // a sill under the opening (the window opening)
                if (&s != &L && s.maxY < L.minY - 0.3f && fx > s.minX && fx < s.maxX && fz > s.minZ && fz < s.maxZ) floorY = std::max(floorY, s.maxY);
            auto frame = [&](float a0, float a1, float y0, float y1, float k0, float k1) {
                MapBox b{};
                if (axis == 0) {
                    b.minX = a0;
                    b.maxX = a1;
                    b.minZ = k0;
                    b.maxZ = k1;
                } else {
                    b.minZ = a0;
                    b.maxZ = a1;
                    b.minX = k0;
                    b.maxX = k1;
                }
                b.minY = y0;
                b.maxY = y1;
                b.kind = BoxKind::Wall;
                b.mat = SurfaceMat::DarkTrim;
                return b;
            };
            add.push_back(frame(lo - 0.30f, lo + 0.05f, floorY, L.minY, c0 - 0.06f, c1 + 0.06f));
            add.push_back(frame(hi - 0.05f, hi + 0.30f, floorY, L.minY, c0 - 0.06f, c1 + 0.06f));
            add.push_back(frame(lo - 0.34f, hi + 0.34f, L.minY - 0.06f, L.minY + 0.30f, c0 - 0.07f, c1 + 0.07f));
            MapBox zone = frame(lo - 1.2f, hi + 1.2f, 0.0f, L.maxY + 1.0f, c0 - 1.0f, c1 + 1.0f);
            keepOut.push_back(zone);
            ++out.doorways;
            break;
        }
    }

    // Copings: a stone cap along every wall top out of reach (it widens the silhouette against the sky and throws
    // a shadow line onto the wall below).
    for (const MapBox& b : map.boxes) {
        if (b.kind != BoxKind::Wall || isDev(b.mat) || b.mat == SurfaceMat::MetalDoor || b.mat == SurfaceMat::WoodCrate || b.mat == SurfaceMat::Glass) continue;
        if (b.maxY < 2.4f) continue;
        Vec3 above{(b.minX + b.maxX) * 0.5f, b.maxY + 0.3f, (b.minZ + b.maxZ) * 0.5f};
        if (solidAt(map, above)) continue; // something stands on it
        add.push_back({b.minX, b.maxX, b.maxY - 0.02f, b.maxY + 0.13f, b.minZ, b.maxZ, BoxKind::Wall, SurfaceMat::Concrete});
        addBand(add, map, b, b.maxY - 0.02f, b.maxY + 0.13f, 0.06f, SurfaceMat::Concrete);
    }

    // Base course: a band of harder stone along the foot of sandstone walls.
    for (const MapBox& b : map.boxes) {
        if (b.kind != BoxKind::Wall || b.mat != SurfaceMat::Sandstone || b.maxY - b.minY < 1.5f) continue;
        if (b.minY > 0.05f) {
            Vec3 under{(b.minX + b.maxX) * 0.5f, b.minY - 0.05f, (b.minZ + b.maxZ) * 0.5f};
            if (!solidAt(map, under)) continue; // hanging (a lintel or an upper storey)
        }
        addBand(add, map, b, b.minY, b.minY + 0.42f, 0.035f, SurfaceMat::Concrete);
    }

    auto clashes = [&](const MapBox& region) {
        for (const MapBox& k : keepOut)
            if (boxesOverlap(region, k)) return true;
        return false;
    };

    // Building walls: a closed door now and then on long sandstone sides, and a row of shuttered windows above
    // head height. One shutter style per wall: dark timber or green painted steel.
    for (size_t bi = 0; bi < map.boxes.size(); ++bi) {
        const MapBox& w = map.boxes[bi];
        if (w.kind != BoxKind::Wall || !isStone(w.mat) || w.maxY - w.minY < 3.9f) continue;
        SurfaceMat shutterMat = hash01(w.minX, w.minZ, 11u) < 0.6f ? SurfaceMat::DarkTrim : SurfaceMat::MetalDoor;
        Face faces[4];
        sidesOf(w, faces);
        for (int fi = 0; fi < 4; ++fi) {
            const Face& f = faces[fi];
            float len = f.a1 - f.a0;
            if (len < 3.0f) continue;
            uint32_t salt = static_cast<uint32_t>(bi * 4 + fi) * 31u;
            float mid = (f.a0 + f.a1) * 0.5f;
            std::vector<std::pair<float, float>> taken;

            if (w.mat == SurfaceMat::Sandstone && len >= 6.0f && hash01(f.plane, mid, salt + 1u) < 0.55f) {
                for (int attempt = 0; attempt < 5; ++attempt) {
                    float c = f.a0 + 1.6f + (len - 3.2f) * hash01(f.plane, mid + attempt, salt + 2u);
                    float floorY = floorInFront(map, f, c);
                    if (floorY < w.minY - 0.01f || floorY + 3.0f > w.maxY) continue;
                    if (std::fabs(floorInFront(map, f, c - 0.85f) - floorY) > 0.02f || std::fabs(floorInFront(map, f, c + 0.85f) - floorY) > 0.02f)
                        continue;
                    if (!exposed(map, f, c - 0.9f, c + 0.9f, floorY + 0.05f, floorY + 2.7f, 1.3f)) continue;
                    if (clashes(faceBox(f, c - 0.9f, c + 0.9f, floorY, floorY + 2.6f, -0.1f, 0.2f, SurfaceMat::Concrete))) continue;
                    SurfaceMat leaf = hash01(c, f.plane, salt + 3u) < 0.5f ? SurfaceMat::MetalDoor : SurfaceMat::DarkTrim;
                    add.push_back(faceBox(f, c - 0.80f, c - 0.62f, floorY, floorY + 2.32f, -0.02f, 0.07f, SurfaceMat::Concrete));
                    add.push_back(faceBox(f, c + 0.62f, c + 0.80f, floorY, floorY + 2.32f, -0.02f, 0.07f, SurfaceMat::Concrete));
                    add.push_back(faceBox(f, c - 0.86f, c + 0.86f, floorY + 2.32f, floorY + 2.54f, -0.02f, 0.09f, SurfaceMat::Concrete));
                    add.push_back(faceBox(f, c - 0.62f, c + 0.62f, floorY, floorY + 2.32f, -0.02f, 0.03f, leaf));
                    taken.push_back({c - 1.0f, c + 1.0f});
                    ++out.doors;
                    break;
                }
            }

            float floorY = std::max(w.minY, floorInFront(map, f, mid));
            float ys = floorY + 2.4f, yt = ys + 1.25f;
            if (yt + 0.35f > w.maxY) continue; // not tall enough above this floor
            const float bay = 4.2f;
            int n = std::max(1, static_cast<int>((len - 1.4f) / bay));
            float step = len / n;
            for (int k = 0; k < n; ++k) {
                float c = f.a0 + step * (k + 0.5f);
                if (c - 0.75f < f.a0 + 0.5f || c + 0.75f > f.a1 - 0.5f) continue;
                if (hash01(c, f.plane, salt + 17u) < 0.3f) continue; // leave some bays blank
                bool clash = false;
                for (const auto& t : taken) clash = clash || overlaps1(c - 0.8f, c + 0.8f, t.first, t.second);
                if (clash || !exposed(map, f, c - 0.72f, c + 0.72f, ys - 0.15f, yt + 0.2f, 1.0f)) continue;
                if (clashes(faceBox(f, c - 0.75f, c + 0.75f, ys - 0.15f, yt + 0.2f, -0.1f, 0.2f, SurfaceMat::Concrete))) continue;
                add.push_back(faceBox(f, c - 0.66f, c + 0.66f, ys - 0.10f, ys, -0.02f, 0.10f, SurfaceMat::Concrete));     // sill
                add.push_back(faceBox(f, c - 0.62f, c + 0.62f, yt, yt + 0.16f, -0.02f, 0.07f, SurfaceMat::Concrete));     // head
                add.push_back(faceBox(f, c - 0.62f, c - 0.50f, ys, yt, -0.02f, 0.06f, SurfaceMat::Concrete));             // jamb
                add.push_back(faceBox(f, c + 0.50f, c + 0.62f, ys, yt, -0.02f, 0.06f, SurfaceMat::Concrete));             // jamb
                add.push_back(faceBox(f, c - 0.50f, c - 0.006f, ys + 0.01f, yt - 0.01f, -0.02f, 0.035f, shutterMat));     // shutter
                add.push_back(faceBox(f, c + 0.006f, c + 0.50f, ys + 0.01f, yt - 0.01f, -0.02f, 0.035f, shutterMat));     // shutter
                ++out.windows;
            }
        }
    }

    // Cables strung across alleys between facing building walls, well above head height.
    for (size_t i = 0; i < map.boxes.size() && out.cables.size() < 14; ++i) {
        const MapBox& A = map.boxes[i];
        if (A.kind != BoxKind::Wall || !isStone(A.mat) || A.maxY < 4.0f) continue;
        for (size_t j = 0; j < map.boxes.size() && out.cables.size() < 14; ++j) {
            const MapBox& B = map.boxes[j];
            if (i == j || B.kind != BoxKind::Wall || !isStone(B.mat) || B.maxY < 4.0f) continue;
            Face fa[4], fb[4];
            sidesOf(A, fa);
            sidesOf(B, fb);
            for (int axis : {0, 2}) {
                const Face& from = fa[axis == 0 ? 1 : 3]; // A's +X / +Z side
                const Face& to = fb[axis == 0 ? 0 : 2];   // B's -X / -Z side
                float gap = to.plane - from.plane;
                if (gap < 3.0f || gap > 20.0f) continue;
                float u0 = std::max(from.a0, to.a0) + 0.8f, u1 = std::min(from.a1, to.a1) - 0.8f;
                if (u1 - u0 < 1.5f) continue;
                if (hash01(from.plane, u0, 101u + static_cast<uint32_t>(axis)) < 0.2f) continue;
                int count = (u1 - u0) > 10.0f ? 2 : 1;
                for (int k = 0; k < count; ++k) {
                    float ua = u0 + (u1 - u0) * ((k + 0.25f + 0.5f * hash01(from.plane, u0 + k, 103u)) / count);
                    float ub = std::clamp(ua + (hash01(to.plane, ua, 107u) - 0.5f) * 1.6f, u0, u1);
                    float top = std::min(A.maxY, B.maxY);
                    DetailCable c;
                    c.a = from.at(ua, top - 0.35f - 0.30f * hash01(ua, gap, 109u), 0.0f);
                    c.b = to.at(ub, top - 0.35f - 0.30f * hash01(ub, gap, 113u), 0.0f);
                    c.sag = 0.12f + gap * (0.02f + 0.03f * hash01(ua, ub, 127u));
                    c.radius = 0.011f + 0.006f * hash01(ub, ua, 131u);
                    std::vector<Vec3> pts = cablePoints(c, 16);
                    bool clear = true;
                    for (size_t p = 1; p + 1 < pts.size() && clear; ++p) {
                        float floorY = sampleTerrainY(map, pts[p].x, pts[p].z);
                        if (solidAt(map, pts[p]) || pts[p].y < floorY + 2.7f) clear = false;
                    }
                    if (clear) out.cables.push_back(c);
                }
            }
        }
    }

    out.visual.boxes.insert(out.visual.boxes.end(), add.begin(), add.end());
    return out;
}

} // namespace us
