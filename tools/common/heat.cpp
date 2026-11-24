#include "heat.h"

#include <atomic>
#include <cmath>
#include <deque>
#include <functional>
#include <numeric>
#include <thread>
#include <unordered_map>

#include "bake.h"
#include "meshoptimizer/meshoptimizer.h"

namespace tk {

// ---------------------------------------------------------------- voxel remesh
TriMesh voxelRemesh(const std::vector<V3>& pos, const std::vector<std::array<int, 3>>& tris, double voxel, int smoothPasses) {
    V3 lo{1e30, 1e30, 1e30}, hi{-1e30, -1e30, -1e30};
    for (auto& p : pos) lo = vmin(lo, p), hi = vmax(hi, p);
    const int pad = 3;
    lo = lo - V3{pad * voxel, pad * voxel, pad * voxel};
    const int nx = (int)std::ceil((hi.x - lo.x) / voxel) + pad + 1, ny = (int)std::ceil((hi.y - lo.y) / voxel) + pad + 1,
              nz = (int)std::ceil((hi.z - lo.z) / voxel) + pad + 1;
    auto id = [&](int x, int y, int z) { return ((size_t)z * ny + y) * nx + x; };
    std::vector<uint8_t> occ((size_t)nx * ny * nz, 0);  // 1 surface, 2 outside
    // Surface voxels: every triangle sampled finer than a voxel.
    for (auto& t : tris) {
        const V3 a = pos[t[0]], b = pos[t[1]], c = pos[t[2]];
        const double L = std::max({norm(b - a), norm(c - a), norm(c - b)});
        const int n = std::max(1, (int)std::ceil(L / (voxel * 0.45)));
        for (int i = 0; i <= n; ++i)
            for (int j = 0; j <= n - i; ++j) {
                const double u = (double)i / n, v = (double)j / n;
                const V3 p = a + (b - a) * u + (c - a) * v;
                const int x = (int)((p.x - lo.x) / voxel), y = (int)((p.y - lo.y) / voxel), z = (int)((p.z - lo.z) / voxel);
                if (x >= 0 && y >= 0 && z >= 0 && x < nx && y < ny && z < nz) occ[id(x, y, z)] = 1;
            }
    }
    // Outside: flood fill from the grid's faces through empty voxels.
    std::vector<size_t> st;
    auto push = [&](int x, int y, int z) {
        if (x < 0 || y < 0 || z < 0 || x >= nx || y >= ny || z >= nz) return;
        const size_t i = id(x, y, z);
        if (occ[i]) return;
        occ[i] = 2;
        st.push_back(i);
    };
    for (int z = 0; z < nz; ++z)
        for (int y = 0; y < ny; ++y) push(0, y, z), push(nx - 1, y, z);
    for (int z = 0; z < nz; ++z)
        for (int x = 0; x < nx; ++x) push(x, 0, z), push(x, ny - 1, z);
    for (int y = 0; y < ny; ++y)
        for (int x = 0; x < nx; ++x) push(x, y, 0), push(x, y, nz - 1);
    while (!st.empty()) {
        const size_t i = st.back();
        st.pop_back();
        const int x = (int)(i % nx), y = (int)((i / nx) % ny), z = (int)(i / ((size_t)nx * ny));
        push(x + 1, y, z), push(x - 1, y, z), push(x, y + 1, z), push(x, y - 1, z), push(x, y, z + 1), push(x, y, z - 1);
    }
    // Inside field (1 solid, 0 outside), smoothed with a 3^3 box so the surface sits between voxel centres smoothly.
    std::vector<float> f((size_t)nx * ny * nz), g(f.size());
    for (size_t i = 0; i < f.size(); ++i) f[i] = occ[i] == 2 ? 0.0f : 1.0f;
    for (int pass = 0; pass < 3 * smoothPasses; ++pass) {  // separable box blur along x, y, z
        for (int z = 0; z < nz; ++z)
            for (int y = 0; y < ny; ++y)
                for (int x = 0; x < nx; ++x) {
                    float s = 0;
                    int n = 0;
                    for (int d = -1; d <= 1; ++d) {
                        int xx = x, yy = y, zz = z;
                        (pass % 3 == 0 ? xx : pass % 3 == 1 ? yy : zz) += d;
                        if (xx < 0 || yy < 0 || zz < 0 || xx >= nx || yy >= ny || zz >= nz) continue;
                        s += f[id(xx, yy, zz)];
                        ++n;
                    }
                    g[id(x, y, z)] = s / n;
                }
        std::swap(f, g);
    }
    // Surface nets: a vertex in every cell (cube of 8 samples) the 0.5 level crosses, at the mean of its edge
    // crossings; a quad for every grid edge the level crosses, joining the 4 cells round it.
    const float iso = 0.5f;
    std::vector<int> cellVert((size_t)nx * ny * nz, -1);
    TriMesh out;
    const int corner[8][3] = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}, {0, 0, 1}, {1, 0, 1}, {0, 1, 1}, {1, 1, 1}};
    const int edges[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    for (int z = 0; z + 1 < nz; ++z)
        for (int y = 0; y + 1 < ny; ++y)
            for (int x = 0; x + 1 < nx; ++x) {
                float val[8];
                int inside = 0;
                for (int k = 0; k < 8; ++k) {
                    val[k] = f[id(x + corner[k][0], y + corner[k][1], z + corner[k][2])];
                    inside += val[k] > iso;
                }
                if (inside == 0 || inside == 8) continue;
                V3 sum{0, 0, 0};
                int n = 0;
                for (auto& e : edges) {
                    const float a = val[e[0]], b = val[e[1]];
                    if ((a > iso) == (b > iso)) continue;
                    const double t = (iso - a) / (b - a);
                    V3 pa{(double)corner[e[0]][0], (double)corner[e[0]][1], (double)corner[e[0]][2]};
                    V3 pb{(double)corner[e[1]][0], (double)corner[e[1]][1], (double)corner[e[1]][2]};
                    sum += pa + (pb - pa) * t;
                    ++n;
                }
                const V3 local = sum / (double)n;
                // Sample points are voxel centres.
                cellVert[id(x, y, z)] = (int)out.v.size();
                out.v.push_back({lo.x + (x + 0.5 + local.x) * voxel, lo.y + (y + 0.5 + local.y) * voxel, lo.z + (z + 0.5 + local.z) * voxel});
            }
    // A quad round a crossed grid edge, wound so its normal points out of the solid (the edge's outside end).
    auto quad = [&](int a, int b, int c, int d, V3 outward) {
        if (a < 0 || b < 0 || c < 0 || d < 0) return;
        const V3 n = cross(out.v[c] - out.v[a], out.v[d] - out.v[b]);
        if (dot(n, outward) < 0) std::swap(b, d);
        out.t.push_back({a, b, c});
        out.t.push_back({a, c, d});
    };
    for (int z = 1; z + 1 < nz; ++z)
        for (int y = 1; y + 1 < ny; ++y)
            for (int x = 1; x + 1 < nx; ++x) {
                const bool in0 = f[id(x, y, z)] > iso;
                const double s = in0 ? 1.0 : -1.0;
                if (in0 != (f[id(x + 1, y, z)] > iso))
                    quad(cellVert[id(x, y - 1, z - 1)], cellVert[id(x, y, z - 1)], cellVert[id(x, y, z)], cellVert[id(x, y - 1, z)], V3{s, 0, 0});
                if (in0 != (f[id(x, y + 1, z)] > iso))
                    quad(cellVert[id(x - 1, y, z - 1)], cellVert[id(x - 1, y, z)], cellVert[id(x, y, z)], cellVert[id(x, y, z - 1)], V3{0, s, 0});
                if (in0 != (f[id(x, y, z + 1)] > iso))
                    quad(cellVert[id(x - 1, y - 1, z)], cellVert[id(x, y - 1, z)], cellVert[id(x, y, z)], cellVert[id(x - 1, y, z)], V3{0, 0, s});
            }
    return out;
}

int dropSmallPieces(TriMesh& m, double frac, int* piecesOut) {
    std::vector<int> par(m.v.size());
    std::iota(par.begin(), par.end(), 0);
    std::function<int(int)> find = [&](int i) {
        while (par[i] != i) i = par[i] = par[par[i]];
        return i;
    };
    for (auto& t : m.t)
        for (int k = 0; k < 3; ++k) {
            const int a = find(t[k]), b = find(t[(k + 1) % 3]);
            if (a != b) par[a] = b;
        }
    std::unordered_map<int, int> size;
    for (size_t i = 0; i < m.v.size(); ++i) size[find((int)i)]++;
    int big = 0;
    for (auto& [r, n] : size) big = std::max(big, n);
    int dropped = 0;
    for (auto& [r, n] : size) dropped += n < frac * big;
    if (piecesOut) *piecesOut = (int)size.size();
    std::vector<int> remap(m.v.size(), -1);
    TriMesh out;
    for (size_t i = 0; i < m.v.size(); ++i)
        if (size[find((int)i)] >= frac * big) remap[i] = (int)out.v.size(), out.v.push_back(m.v[i]);
    for (auto& t : m.t)
        if (remap[t[0]] >= 0 && remap[t[1]] >= 0 && remap[t[2]] >= 0) out.t.push_back({remap[t[0]], remap[t[1]], remap[t[2]]});
    m = std::move(out);
    return dropped;
}

void simplifyTris(TriMesh& m, size_t targetTris) {
    if (m.t.size() <= targetTris) return;
    std::vector<uint32_t> idx, out;
    for (auto& t : m.t) idx.insert(idx.end(), {(uint32_t)t[0], (uint32_t)t[1], (uint32_t)t[2]});
    std::vector<float> p;
    for (auto& v : m.v) p.insert(p.end(), {(float)v.x, (float)v.y, (float)v.z});
    out.resize(idx.size());
    const size_t n = meshopt_simplify(out.data(), idx.data(), idx.size(), p.data(), m.v.size(), 12, targetTris * 3, 1e9f, 0, nullptr);
    out.resize(n);
    std::vector<int> remap(m.v.size(), -1);
    TriMesh r;
    for (size_t k = 0; k + 2 < out.size(); k += 3) {
        std::array<int, 3> t;
        for (int j = 0; j < 3; ++j) {
            int& rm = remap[out[k + j]];
            if (rm < 0) rm = (int)r.v.size(), r.v.push_back(m.v[out[k + j]]);
            t[j] = rm;
        }
        r.t.push_back(t);
    }
    m = std::move(r);
}

// ---------------------------------------------------------------- bone heat
namespace {

V3 closestOnSegment(V3 p, V3 a, V3 b) {
    const V3 ab = b - a;
    const double d = dot(ab, ab);
    const double t = d > 0 ? std::clamp(dot(p - a, ab) / d, 0.0, 1.0) : 0.0;
    return a + ab * t;
}

double cotWeight(V3 v1, V3 v2, V3 v3) {  // cotangent of the angle at v1
    const V3 a = v2 - v1, b = v3 - v1, c = cross(a, b);
    const double cl = norm(c);
    return cl > 1.1920929e-07 ? dot(a, b) / cl : 0.0;
}

double angle(V3 a, V3 b, V3 c) {  // angle at b
    const V3 u = normalized(a - b), v = normalized(c - b);
    return std::acos(std::clamp(dot(u, v), -1.0, 1.0));
}

// Sparse symmetric matrix in rows (column, value), solved by Jacobi-preconditioned conjugate gradients.
struct Sparse {
    std::vector<std::vector<std::pair<int, double>>> rows;
    std::vector<double> diag;
    void mul(const std::vector<double>& x, std::vector<double>& y) const {
        for (size_t i = 0; i < rows.size(); ++i) {
            double s = diag[i] * x[i];
            for (auto& [j, v] : rows[i]) s += v * x[j];
            y[i] = s;
        }
    }
};

bool pcg(const Sparse& A, const std::vector<double>& b, std::vector<double>& x, int maxIt, double tol) {
    const size_t n = b.size();
    x.assign(n, 0.0);
    std::vector<double> r = b, z(n), p(n), Ap(n);
    double bn = 0;
    for (double v : b) bn += v * v;
    bn = std::sqrt(bn);
    if (bn == 0) return true;
    for (size_t i = 0; i < n; ++i) z[i] = A.diag[i] != 0 ? r[i] / A.diag[i] : r[i];
    p = z;
    double rz = 0;
    for (size_t i = 0; i < n; ++i) rz += r[i] * z[i];
    for (int it = 0; it < maxIt; ++it) {
        A.mul(p, Ap);
        double pAp = 0;
        for (size_t i = 0; i < n; ++i) pAp += p[i] * Ap[i];
        if (pAp <= 0) return false;
        const double alpha = rz / pAp;
        double rn = 0;
        for (size_t i = 0; i < n; ++i) {
            x[i] += alpha * p[i];
            r[i] -= alpha * Ap[i];
            rn += r[i] * r[i];
        }
        if (std::sqrt(rn) < tol * bn) return true;
        for (size_t i = 0; i < n; ++i) z[i] = A.diag[i] != 0 ? r[i] / A.diag[i] : r[i];
        double rz2 = 0;
        for (size_t i = 0; i < n; ++i) rz2 += r[i] * z[i];
        const double beta = rz2 / rz;
        rz = rz2;
        for (size_t i = 0; i < n; ++i) p[i] = z[i] + beta * p[i];
    }
    return true;  // close enough after maxIt
}

}  // namespace

bool boneHeat(const TriMesh& m, const std::vector<BoneSeg>& bones, std::vector<std::vector<float>>& w, std::string* msg) {
    const int nv = (int)m.v.size(), nb = (int)bones.size();
    // Vertex normals: the sum of the faces' unit normals.
    std::vector<V3> vn(nv, V3{0, 0, 0});
    for (auto& t : m.t) {
        const V3 n = normalized(cross(m.v[t[1]] - m.v[t[0]], m.v[t[2]] - m.v[t[0]]));
        for (int k : t) vn[k] += n;
    }
    for (auto& n : vn) n = normalized(n);
    Bvh bvh;
    {
        std::vector<std::array<uint32_t, 3>> tt;
        for (auto& t : m.t) tt.push_back({(uint32_t)t[0], (uint32_t)t[1], (uint32_t)t[2]});
        bvh.build(m.v, tt);
    }
    auto dist = [&](int v, int b) {
        const V3 c = closestOnSegment(m.v[v], bones[b].head, bones[b].tail);
        V3 d = m.v[v] - c;
        const double len = norm(d);
        d = len > 0 ? d / len : d;
        const double cosine = dot(d, vn[v]);
        return len / (0.5 * (cosine + 1.001));
    };
    auto visible = [&](int v, int b) {
        V3 start = m.v[v];
        const V3 end = closestOnSegment(start, bones[b].head, bones[b].tail);
        V3 vec = end - start;
        start = start + vec * 1e-5;
        vec = vec * (1.0 - 2e-5);
        const double len = norm(vec);
        if (len <= 0) return true;
        return !bvh.occluded(start, vec / len, len);
    };
    // Heat: each vertex's nearest visible bones (within 0.01 %) heat it, 1 / distance^2.
    std::vector<double> H(nv, 0.0), P(nv, 0.0), mindist(nv, 1e10);
    std::vector<std::vector<char>> closest(nv);
    std::atomic<int> next{0};
    auto heatWork = [&] {
        for (;;) {
            const int v0 = next.fetch_add(256);
            if (v0 >= nv) break;
            for (int v = v0; v < std::min(nv, v0 + 256); ++v) {
                double md = 1e10;
                for (int b = 0; b < nb; ++b) md = std::min(md, dist(v, b));
                mindist[v] = md;
                closest[v].assign(nb, 0);
                int n = 0;
                for (int b = 0; b < nb; ++b)
                    if (dist(v, b) <= md * (1.0 + 1e-4) && visible(v, b)) closest[v][b] = 1, ++n;
                P[v] = n > 0 ? 1.0 / n : 0.0;
                H[v] = n > 0 ? n * 1.0 / (std::max(md, 1e-4) * std::max(md, 1e-4)) : 0.0;
            }
        }
    };
    {
        std::vector<std::thread> th;
        for (unsigned k = 0; k < std::max(1u, std::thread::hardware_concurrency()); ++k) th.emplace_back(heatWork);
        for (auto& t : th) t.join();
    }
    // Vertex areas (Voronoi, obtuse triangles split as Meyer et al.), then the cotangent Laplacian.
    std::vector<double> area(nv, 0.0);
    for (auto& t : m.t) {
        const V3 v1 = m.v[t[0]], v2 = m.v[t[1]], v3 = m.v[t[2]];
        double t1 = cotWeight(v1, v2, v3), t2 = cotWeight(v2, v3, v1), t3 = cotWeight(v3, v1, v2);
        int obtuse = 0;
        if (angle(v2, v1, v3) > kPi / 2) obtuse = 1;
        else if (angle(v1, v2, v3) > kPi / 2) obtuse = 2;
        else if (angle(v1, v3, v2) > kPi / 2) obtuse = 3;
        if (obtuse) {
            const double a = 0.5 * norm(cross(v2 - v1, v3 - v1));
            area[t[0]] += obtuse == 1 ? a : a * 0.5;
            area[t[1]] += obtuse == 2 ? a : a * 0.5;
            area[t[2]] += obtuse == 3 ? a : a * 0.5;
        } else {
            const double l1 = norm(v2 - v3), l2 = norm(v1 - v3), l3 = norm(v1 - v2);
            t1 *= l1 * l1, t2 *= l2 * l2, t3 *= l3 * l3;
            area[t[0]] += (t2 + t3) * 0.25;
            area[t[1]] += (t1 + t3) * 0.25;
            area[t[2]] += (t1 + t2) * 0.25;
        }
    }
    // Blender's rows: varea * (cotangent Laplacian) + H, varea = 0.5 / area. Scaled by 2 * area each row is symmetric:
    // L + 2 area H, with the right side scaled the same.
    Sparse A;
    A.rows.resize(nv);
    A.diag.assign(nv, 0.0);
    std::vector<std::unordered_map<int, double>> off(nv);
    for (auto& t : m.t) {
        const V3 v1 = m.v[t[0]], v2 = m.v[t[1]], v3 = m.v[t[2]];
        const double t1 = cotWeight(v1, v2, v3), t2 = cotWeight(v2, v3, v1), t3 = cotWeight(v3, v1, v2);
        A.diag[t[0]] += t2 + t3;
        A.diag[t[1]] += t1 + t3;
        A.diag[t[2]] += t1 + t2;
        off[t[0]][t[1]] -= t3, off[t[1]][t[0]] -= t3;
        off[t[1]][t[2]] -= t1, off[t[2]][t[1]] -= t1;
        off[t[2]][t[0]] -= t2, off[t[0]][t[2]] -= t2;
    }
    std::vector<double> scale(nv);
    for (int i = 0; i < nv; ++i) {
        scale[i] = area[i] > 0 ? 2.0 * area[i] : 0.0;
        if (area[i] > 0) {
            A.diag[i] += scale[i] * H[i];
            for (auto& [j, v] : off[i]) A.rows[i].push_back({j, v});
        } else {
            A.diag[i] = H[i] > 0 ? H[i] : 1.0;  // (Blender: a zero-area vertex keeps only its heat term)
        }
    }
    w.assign(nv, std::vector<float>(nb, 0.0f));
    std::atomic<int> nextBone{0};
    std::atomic<bool> ok{true};
    auto solveWork = [&] {
        std::vector<double> rhs(nv), x;
        for (;;) {
            const int b = nextBone.fetch_add(1);
            if (b >= nb) break;
            for (int i = 0; i < nv; ++i) rhs[i] = closest[i][b] ? H[i] * P[i] * (area[i] > 0 ? scale[i] : 1.0) : 0.0;
            if (!pcg(A, rhs, x, 4000, 1e-9)) ok = false;
            for (int i = 0; i < nv; ++i) {
                double s = x[i];
                if (s > 0.05) w[i][b] = (float)std::min(s, 1.0);
                else if (s > 0.025) w[i][b] = (float)((s - 0.025) * 0.05 / (0.05 - 0.025));
            }
        }
    };
    std::vector<std::thread> th;
    for (unsigned k = 0; k < std::max(1u, std::thread::hardware_concurrency()); ++k) th.emplace_back(solveWork);
    for (auto& t : th) t.join();
    if (!ok && msg) *msg = "bone heat: a system did not converge";
    return ok;
}

std::vector<std::vector<float>> transferWeights(const TriMesh& proxy, const std::vector<std::vector<float>>& w, const std::vector<V3>& points) {
    Bvh bvh;
    std::vector<std::array<uint32_t, 3>> tt;
    for (auto& t : proxy.t) tt.push_back({(uint32_t)t[0], (uint32_t)t[1], (uint32_t)t[2]});
    bvh.build(proxy.v, tt);
    const size_t nb = w.empty() ? 0 : w[0].size();
    std::vector<std::vector<float>> out(points.size(), std::vector<float>(nb, 0.0f));
    std::atomic<size_t> next{0};
    auto work = [&] {
        for (;;) {
            const size_t i0 = next.fetch_add(512);
            if (i0 >= points.size()) break;
            for (size_t i = i0; i < std::min(points.size(), i0 + 512); ++i) {
                int tri;
                double u, v;
                V3 q;
                if (!bvh.closest(points[i], 1e9, tri, u, v, q)) continue;
                const auto& t = proxy.t[tri];
                for (size_t b = 0; b < nb; ++b) out[i][b] = (float)(w[t[0]][b] * (1 - u - v) + w[t[1]][b] * u + w[t[2]][b] * v);
            }
        }
    };
    std::vector<std::thread> th;
    for (unsigned k = 0; k < std::max(1u, std::thread::hardware_concurrency()); ++k) th.emplace_back(work);
    for (auto& t : th) t.join();
    return out;
}

}  // namespace tk
