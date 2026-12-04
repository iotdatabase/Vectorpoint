#include "acoustics.h"
#include <algorithm>
#include <cmath>

namespace us {

static bool segmentBox(const Vec3& a, const Vec3& d, const MapBox& b, float& t0, float& t1) {
    t0 = 0.0f;
    t1 = 1.0f;
    const float mn[3] = {b.minX, b.minY, b.minZ};
    const float mx[3] = {b.maxX, b.maxY, b.maxZ};
    const float o[3] = {a.x, a.y, a.z};
    const float dd[3] = {d.x, d.y, d.z};
    for (int k = 0; k < 3; ++k) {
        if (std::fabs(dd[k]) < 1e-8f) {
            if (o[k] <= mn[k] || o[k] >= mx[k]) return false;
            continue;
        }
        float inv = 1.0f / dd[k];
        float ta = (mn[k] - o[k]) * inv, tb = (mx[k] - o[k]) * inv;
        if (ta > tb) std::swap(ta, tb);
        t0 = std::max(t0, ta);
        t1 = std::min(t1, tb);
        if (t0 >= t1) return false;
    }
    return true;
}

float solidAlongSegment(const GameMap& map, const Vec3& a, const Vec3& b) {
    Vec3 d = b - a;
    float len = length(d);
    if (len < 1e-4f) return 0.0f;
    float total = 0.0f;
    for (const MapBox& box : map.boxes) {
        float t0, t1;
        if (segmentBox(a, d, box, t0, t1)) total += (t1 - t0) * len;
    }
    return total;
}

static bool clearPath(const GameMap& map, const Vec3& a, const Vec3& b) { return solidAlongSegment(map, a, b) < 0.05f; }

float soundOcclusion(const GameMap& map, const Vec3& listener, const Vec3& source) {
    float direct = solidAlongSegment(map, listener, source);
    if (direct < 0.05f) return 0.0f;
    float best = std::min(1.0f, 0.62f + 0.05f * direct); // straight through: thicker is duller
    // Sound bends around edges: look for a short detour beside the source or beside the listener.
    Vec3 d = source - listener;
    Vec3 h{d.x, 0.0f, d.z};
    float hl = length(h);
    Vec3 perp = hl > 1e-3f ? Vec3{-h.z / hl, 0.0f, h.x / hl} : Vec3{1.0f, 0.0f, 0.0f};
    const float offsets[2] = {1.3f, 2.8f};
    for (float side : {-1.0f, 1.0f}) {
        for (float off : offsets) {
            float cand = 0.28f + 0.07f * off;
            if (cand >= best) continue;
            for (int end = 0; end < 2; ++end) {
                Vec3 p = (end == 0 ? source : listener) + perp * (side * off);
                if (clearPath(map, listener, p) && clearPath(map, p, source)) {
                    best = cand;
                    break;
                }
            }
        }
    }
    // Over the top of low cover.
    if (best > 0.36f) {
        const Vec3 up{0.0f, 1.8f, 0.0f};
        for (int end = 0; end < 2; ++end) {
            Vec3 p = (end == 0 ? source : listener) + up;
            if (clearPath(map, listener, p) && clearPath(map, p, source)) {
                best = 0.36f;
                break;
            }
        }
    }
    return best;
}

WallTransmission soundTransmission(const GameMap& map, const Vec3& listener, const Vec3& source) {
    WallTransmission out;
    out.occlusion = soundOcclusion(map, listener, source);
    if (out.occlusion < 0.01f) return out;
    Vec3 d = source - listener;
    float len = length(d);
    if (len < 1e-4f) return out;

    // Accumulate CS2 surfaceproperties_steamaudio.txt per-material bass transmission vs high-frequency attenuation.
    float totalThick = 0.0f;
    float lowAccum = 0.0f;
    float cutAccum = 0.0f;
    for (const MapBox& box : map.boxes) {
        if (box.broken) continue;
        float t0, t1;
        if (!segmentBox(listener, d, box, t0, t1)) continue;
        const float th = (t1 - t0) * len;
        if (th <= 1e-4f) continue;
        float matLow = 0.42f, matCut = 680.0f; // concrete/brick default: bass thumps pass, treble heavily absorbed
        switch (box.mat) {
        case SurfaceMat::Glass:
            matLow = 0.80f; matCut = 4200.0f; break;
        case SurfaceMat::WoodCrate:
        case SurfaceMat::DevWood:
            matLow = 0.64f; matCut = 2100.0f; break;
        case SurfaceMat::Plaster:
        case SurfaceMat::DevWhite:
            matLow = 0.54f; matCut = 1550.0f; break;
        case SurfaceMat::MetalDoor:
        case SurfaceMat::DevMetal:
            matLow = 0.34f; matCut = 980.0f; break;
        case SurfaceMat::Roof:
            matLow = 0.48f; matCut = 1350.0f; break;
        default:
            break;
        }
        totalThick += th;
        lowAccum += matLow * th;
        cutAccum += matCut * th;
    }
    if (totalThick > 1e-4f) {
        const float avgLow = lowAccum / totalThick;
        const float avgCut = cutAccum / totalThick;
        // Blend between around-the-corner diffraction and straight-through wall transmission.
        const float wallFrac = clampf((out.occlusion - 0.30f) / 0.55f, 0.0f, 1.0f);
        const float thickAtten = std::exp(-totalThick * 0.28f);
        out.lowGain = clampf(lerpf(0.75f, avgLow * (0.55f + 0.45f * thickAtten), wallFrac), 0.16f, 0.96f);
        out.highCutHz = clampf(lerpf(5200.0f, avgCut * (0.65f + 0.35f * thickAtten), wallFrac), 360.0f, 16000.0f);
    } else {
        out.lowGain = lerpf(1.0f, 0.42f, out.occlusion);
        out.highCutHz = lerpf(16000.0f, 700.0f, std::pow(out.occlusion, 0.6f));
    }
    return out;
}

Environment probeAcousticSpace(const GameMap& map, const Vec3& pos) {
    static const std::vector<PlayerHitbox> kNoPlayers;
    constexpr int kRays = 40;
    int up = 0, upOpen = 0, side = 0, sideHit = 0, hits = 0;
    float sumDist = 0.0f;
    for (int i = 0; i < kRays; ++i) {
        // Fibonacci sphere directions.
        float y = 1.0f - (static_cast<float>(i) + 0.5f) * 2.0f / static_cast<float>(kRays);
        if (y < -0.35f) continue; // the floor is always there
        float r = std::sqrt(std::max(0.0f, 1.0f - y * y));
        float phi = static_cast<float>(i) * 2.3999632f;
        Vec3 dir{std::cos(phi) * r, y, std::sin(phi) * r};
        RayHit hit = raycastWorld(map, pos, dir, 70.0f, kNoPlayers, -1);
        if (y > 0.3f) {
            ++up;
            if (!hit.hit) ++upOpen;
        } else if (y >= -0.3f) {
            ++side;
            if (hit.hit && hit.t < 30.0f) ++sideHit;
        }
        if (hit.hit) {
            sumDist += hit.t;
            ++hits;
        }
    }
    float enclosure = up > 0 ? 1.0f - static_cast<float>(upOpen) / static_cast<float>(up) : 0.0f;
    float sideEnc = side > 0 ? static_cast<float>(sideHit) / static_cast<float>(side) : 0.0f;
    float meanDist = hits > 0 ? sumDist / static_cast<float>(hits) : 40.0f;

    Environment e;
    float roomRt = clampf(0.3f + meanDist * 0.085f, 0.35f, 2.4f);
    e.reverbTime = lerpf(1.1f, roomRt, enclosure);
    e.wet = lerpf(0.05f + 0.10f * sideEnc, clampf(0.40f - meanDist * 0.008f, 0.18f, 0.40f), enclosure);
    e.damping = lerpf(0.72f, 0.35f, enclosure);
    e.earlyDelay = clampf(meanDist * 2.0f / 343.0f, 0.005f, 0.09f);
    e.early = lerpf(0.10f * sideEnc, 0.40f, enclosure);
    e.enclosure = enclosure;
    return e;
}

int soundSurfaceOf(SurfaceMat m) {
    switch (m) {
    case SurfaceMat::WoodCrate:
    case SurfaceMat::DevWood: return SurfWood;
    case SurfaceMat::MetalDoor:
    case SurfaceMat::DevMetal: return SurfMetal;
    case SurfaceMat::SandGround:
    case SurfaceMat::Grass:
    case SurfaceMat::Gravel: return SurfDirt;
    case SurfaceMat::FloorTile:
    case SurfaceMat::DevFloor: return SurfTile;
    default: return SurfConcrete;
    }
}

int surfaceUnderFeet(const GameMap& map, const Vec3& feet) {
    float bestY = -1e9f;
    bool found = false;
    SurfaceMat mat = map.ground;
    for (const MapBox& b : map.boxes) {
        if (feet.x < b.minX - 0.05f || feet.x > b.maxX + 0.05f || feet.z < b.minZ - 0.05f || feet.z > b.maxZ + 0.05f) continue;
        if (std::fabs(b.maxY - feet.y) > 0.2f || b.maxY <= bestY) continue;
        bestY = b.maxY;
        mat = b.mat;
        found = true;
    }
    if (!found) {
        for (const MapRamp& r : map.ramps) {
            if (feet.x < r.minX || feet.x > r.maxX || feet.z < r.minZ || feet.z > r.maxZ) continue;
            float u = r.alongX ? (feet.x - r.minX) / std::max(0.01f, r.maxX - r.minX)
                               : (feet.z - r.minZ) / std::max(0.01f, r.maxZ - r.minZ);
            float y = lerpf(r.y0, r.y1, clampf(u, 0.0f, 1.0f));
            if (std::fabs(y - feet.y) < 0.3f) {
                mat = r.mat;
                found = true;
                break;
            }
        }
    }
    if (!found && feet.y > 0.3f) return SurfConcrete; // standing on something unknown
    return soundSurfaceOf(mat);
}

const char* soundSurfaceName(int surface) {
    switch (surface) {
    case SurfMetal: return "metal";
    case SurfWood: return "wood";
    case SurfDirt: return "dirt";
    case SurfTile: return "tile";
    case SurfFlesh: return "flesh";
    default: return "concrete";
    }
}

} // namespace us
