#include "bake.h"

#include <atomic>
#include <cmath>
#include <thread>

namespace tk {

// ---------------------------------------------------------------- BVH
void Bvh::build(const std::vector<V3>& pos, const std::vector<std::array<uint32_t, 3>>& tris) {
    nodes_.clear();
    tris_.clear();
    order_.clear();
    std::vector<V3> cen(tris.size());
    std::vector<std::array<V3, 2>> box(tris.size());
    for (size_t i = 0; i < tris.size(); ++i) {
        const V3 a = pos[tris[i][0]], b = pos[tris[i][1]], c = pos[tris[i][2]];
        box[i] = {vmin(a, vmin(b, c)), vmax(a, vmax(b, c))};
        cen[i] = (a + b + c) / 3.0;
        tris_.push_back({a, b - a, c - a});
    }
    std::vector<int> idx(tris.size());
    std::iota(idx.begin(), idx.end(), 0);
    nodes_.reserve(tris.size() * 2 + 1);
    if (!tris.empty()) buildNode(idx, 0, (int)idx.size(), cen, box);
    order_ = idx;
}

int Bvh::buildNode(std::vector<int>& idx, int first, int count, const std::vector<V3>& cen, const std::vector<std::array<V3, 2>>& box) {
    const int ni = (int)nodes_.size();
    nodes_.push_back({});
    V3 lo{1e30, 1e30, 1e30}, hi{-1e30, -1e30, -1e30}, clo = lo, chi = hi;
    for (int k = first; k < first + count; ++k) {
        lo = vmin(lo, box[idx[k]][0]);
        hi = vmax(hi, box[idx[k]][1]);
        clo = vmin(clo, cen[idx[k]]);
        chi = vmax(chi, cen[idx[k]]);
    }
    for (int a = 0; a < 3; ++a) nodes_[ni].lo[a] = (float)lo[a] - 1e-6f, nodes_[ni].hi[a] = (float)hi[a] + 1e-6f;
    if (count <= 4) {
        nodes_[ni].first = first;
        nodes_[ni].count = count;
        return ni;
    }
    const V3 ext = chi - clo;
    const int axis = ext.x >= ext.y && ext.x >= ext.z ? 0 : ext.y >= ext.z ? 1 : 2;
    const int mid = first + count / 2;
    std::nth_element(idx.begin() + first, idx.begin() + mid, idx.begin() + first + count,
                     [&](int a, int b) { return cen[a][axis] < cen[b][axis]; });
    const int l = buildNode(idx, first, mid - first, cen, box);
    const int r = buildNode(idx, mid, first + count - mid, cen, box);
    nodes_[ni].left = l;
    nodes_[ni].right = r;
    return ni;
}

template <bool AnyHit> bool Bvh::trace(V3 o, V3 d, double tmax, double& tBest, int& triBest, double& uBest, double& vBest) const {
    if (nodes_.empty()) return false;
    const double inv[3] = {1.0 / d.x, 1.0 / d.y, 1.0 / d.z};
    int stack[128];
    int sp = 0;
    stack[sp++] = 0;
    bool hit = false;
    tBest = tmax;
    while (sp) {
        const Node& n = nodes_[stack[--sp]];
        double t0 = 1e-9, t1 = tBest;
        bool miss = false;
        for (int a = 0; a < 3 && !miss; ++a) {
            double ta = (n.lo[a] - o[a]) * inv[a], tb = (n.hi[a] - o[a]) * inv[a];
            if (ta > tb) std::swap(ta, tb);
            t0 = std::max(t0, ta);
            t1 = std::min(t1, tb);
            miss = t0 > t1;
        }
        if (miss) continue;
        if (n.count) {
            for (int k = n.first; k < n.first + n.count; ++k) {
                const T& tr = tris_[order_[k]];
                const V3 p = cross(d, tr.e2);
                const double det = dot(tr.e1, p);
                if (std::fabs(det) < 1e-14) continue;
                const double id = 1.0 / det;
                const V3 s = o - tr.a;
                const double u = dot(s, p) * id;
                if (u < 0 || u > 1) continue;
                const V3 q = cross(s, tr.e1);
                const double v = dot(d, q) * id;
                if (v < 0 || u + v > 1) continue;
                const double t = dot(tr.e2, q) * id;
                if (t <= 1e-9 || t >= tBest) continue;
                hit = true;
                tBest = t;
                triBest = order_[k];
                uBest = u;
                vBest = v;
                if (AnyHit) return true;
            }
        } else if (sp + 2 <= 128) {
            stack[sp++] = n.left;
            stack[sp++] = n.right;
        }
    }
    return hit;
}

bool Bvh::occluded(V3 o, V3 d, double tmax) const {
    double t, u, v;
    int tri;
    return trace<true>(o, d, tmax, t, tri, u, v);
}

bool Bvh::nearest(V3 o, V3 d, double tmax, double& t, int& tri, double& u, double& v) const {
    return trace<false>(o, d, tmax, t, tri, u, v);
}

// Closest point on triangle (a, a + e1, a + e2) to p (Ericson), with its barycentric (u, v) for corners 1 and 2.
static V3 closestOnTri(V3 p, V3 a, V3 b, V3 c, double& u, double& v) {
    const V3 ab = b - a, ac = c - a, ap = p - a;
    const double d1 = dot(ab, ap), d2 = dot(ac, ap);
    if (d1 <= 0 && d2 <= 0) { u = v = 0; return a; }
    const V3 bp = p - b;
    const double d3 = dot(ab, bp), d4 = dot(ac, bp);
    if (d3 >= 0 && d4 <= d3) { u = 1; v = 0; return b; }
    const double vc = d1 * d4 - d3 * d2;
    if (vc <= 0 && d1 >= 0 && d3 <= 0) { const double t = d1 / (d1 - d3); u = t; v = 0; return a + ab * t; }
    const V3 cp = p - c;
    const double d5 = dot(ab, cp), d6 = dot(ac, cp);
    if (d6 >= 0 && d5 <= d6) { u = 0; v = 1; return c; }
    const double vb = d5 * d2 - d1 * d6;
    if (vb <= 0 && d2 >= 0 && d6 <= 0) { const double t = d2 / (d2 - d6); u = 0; v = t; return a + ac * t; }
    const double va = d3 * d6 - d5 * d4;
    if (va <= 0 && (d4 - d3) >= 0 && (d5 - d6) >= 0) {
        const double t = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        u = 1 - t; v = t;
        return b + (c - b) * t;
    }
    const double den = 1.0 / (va + vb + vc);
    u = vb * den;
    v = vc * den;
    return a + ab * u + ac * v;
}

bool Bvh::closest(V3 p, double maxDist, int& tri, double& u, double& v, V3& q) const {
    if (nodes_.empty()) return false;
    double best = maxDist * maxDist;
    bool found = false;
    std::vector<std::pair<double, int>> stack;
    stack.push_back({0.0, 0});
    auto boxDist = [&](const Node& n) {
        double d = 0;
        for (int a = 0; a < 3; ++a) {
            const double x = p[a] < n.lo[a] ? n.lo[a] - p[a] : p[a] > n.hi[a] ? p[a] - n.hi[a] : 0.0;
            d += x * x;
        }
        return d;
    };
    while (!stack.empty()) {
        auto [d, ni] = stack.back();
        stack.pop_back();
        if (d > best) continue;
        const Node& n = nodes_[ni];
        if (n.count) {
            for (int k = n.first; k < n.first + n.count; ++k) {
                const T& t = tris_[order_[k]];
                double uu, vv;
                const V3 c = closestOnTri(p, t.a, t.a + t.e1, t.a + t.e2, uu, vv);
                const double dd = dot(c - p, c - p);
                if (dd < best) best = dd, found = true, tri = order_[k], u = uu, v = vv, q = c;
            }
            continue;
        }
        const double dl = boxDist(nodes_[n.left]), dr = boxDist(nodes_[n.right]);
        if (dl < dr) {
            stack.push_back({dr, n.right});
            stack.push_back({dl, n.left});
        } else {
            stack.push_back({dl, n.left});
            stack.push_back({dr, n.right});
        }
    }
    return found;
}

// ---------------------------------------------------------------- texels
std::vector<Texel> coverTexels(const BakeMesh& m, int size) {
    std::vector<Texel> out;
    std::vector<int> owner((size_t)size * size, -1);
    for (int ti = 0; ti < (int)m.tris.size(); ++ti) {
        const auto& t = m.tris[ti];
        double ux[3], uy[3];
        for (int k = 0; k < 3; ++k) ux[k] = m.uv[t[k]][0] * size, uy[k] = m.uv[t[k]][1] * size;
        const double area = (ux[1] - ux[0]) * (uy[2] - uy[0]) - (ux[2] - ux[0]) * (uy[1] - uy[0]);
        if (std::fabs(area) < 1e-12) continue;
        V3 fn = cross(m.pos[t[1]] - m.pos[t[0]], m.pos[t[2]] - m.pos[t[0]]);
        fn = normalized(fn);
        const int x0 = std::max(0, (int)std::floor(std::min({ux[0], ux[1], ux[2]}))), x1 = std::min(size - 1, (int)std::ceil(std::max({ux[0], ux[1], ux[2]})));
        const int y0 = std::max(0, (int)std::floor(std::min({uy[0], uy[1], uy[2]}))), y1 = std::min(size - 1, (int)std::ceil(std::max({uy[0], uy[1], uy[2]})));
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                const double px = x + 0.5, py = y + 0.5;
                const double w0 = ((ux[1] - px) * (uy[2] - py) - (ux[2] - px) * (uy[1] - py)) / area;
                const double w1 = ((ux[2] - px) * (uy[0] - py) - (ux[0] - px) * (uy[2] - py)) / area;
                const double w2 = 1 - w0 - w1;
                const double e = -1e-9;
                if (w0 < e || w1 < e || w2 < e) continue;
                int& own = owner[(size_t)y * size + x];
                if (own >= 0) continue;
                own = (int)out.size();
                Texel tx;
                tx.x = x;
                tx.y = y;
                tx.tri = ti;
                tx.p = m.pos[t[0]] * w0 + m.pos[t[1]] * w1 + m.pos[t[2]] * w2;
                tx.n = m.nrm.empty() ? fn : normalized(m.nrm[t[0]] * w0 + m.nrm[t[1]] * w1 + m.nrm[t[2]] * w2);
                tx.fn = fn;
                out.push_back(tx);
            }
    }
    return out;
}

std::vector<float> bakeAO(const std::vector<Texel>& texels, const Bvh& scene, int samples, double distance, bool useFaceNormal) {
    std::vector<float> ao(texels.size(), 1.0f);
    const int side = std::max(1, (int)std::round(std::sqrt((double)samples)));
    const int total = side * side;
    std::atomic<size_t> next{0};
    auto work = [&] {
        for (;;) {
            const size_t i0 = next.fetch_add(256);
            if (i0 >= texels.size()) break;
            for (size_t i = i0; i < std::min(texels.size(), i0 + 256); ++i) {
                const Texel& t = texels[i];
                // The hemisphere over the shading normal (a part wound inside out still faces out), as Cycles does.
                const V3 n = useFaceNormal ? t.fn : t.n;
                const V3 a = std::fabs(n.x) < 0.9 ? V3{1, 0, 0} : V3{0, 1, 0};
                const V3 tu = normalized(cross(a, n)), tv = cross(n, tu);
                // Per-texel rotation of the stratified pattern (a hash of the texel), so the strata do not line up.
                uint32_t h = (uint32_t)(t.x * 73856093u) ^ (uint32_t)(t.y * 19349663u);
                h ^= h >> 13;
                h *= 0x5bd1e995u;
                h ^= h >> 15;
                const double jx = (h & 0xFFFF) / 65536.0, jy = (h >> 16) / 65536.0;
                const V3 o = t.p + n * 1e-4;
                int open = 0;
                for (int sy = 0; sy < side; ++sy)
                    for (int sx = 0; sx < side; ++sx) {
                        double r1 = (sx + jx) / side, r2 = (sy + jy) / side;
                        r1 -= std::floor(r1);
                        r2 -= std::floor(r2);
                        const double phi = 2 * kPi * r1, r = std::sqrt(r2);
                        const V3 d = normalized(tu * (r * std::cos(phi)) + tv * (r * std::sin(phi)) + n * std::sqrt(std::max(0.0, 1 - r2)));
                        if (!scene.occluded(o, d, distance)) ++open;
                    }
                ao[i] = (float)open / total;
            }
        }
    };
    std::vector<std::thread> th;
    const unsigned n = std::max(1u, std::thread::hardware_concurrency());
    for (unsigned k = 0; k < n; ++k) th.emplace_back(work);
    for (auto& t : th) t.join();
    return ao;
}

void dilate(Image& img, std::vector<uint8_t>& mask, int px) {
    const int W = img.w, H = img.h;
    for (int it = 0; it < px; ++it) {
        std::vector<uint8_t> nm = mask;
        Image out = img;
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                if (mask[(size_t)y * W + x]) continue;
                int sum[4] = {0, 0, 0, 0}, n = 0;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int xx = x + dx, yy = y + dy;
                        if (xx < 0 || yy < 0 || xx >= W || yy >= H || !mask[(size_t)yy * W + xx]) continue;
                        const uint8_t* q = img.at(xx, yy);
                        for (int c = 0; c < 4; ++c) sum[c] += q[c];
                        ++n;
                    }
                if (!n) continue;
                uint8_t* o = out.at(x, y);
                for (int c = 0; c < 4; ++c) o[c] = (uint8_t)((sum[c] + n / 2) / n);
                nm[(size_t)y * W + x] = 1;
            }
        img = std::move(out);
        mask = std::move(nm);
    }
}

}  // namespace tk
