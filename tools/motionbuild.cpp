// Builds mocap/motion.bin: looping locomotion cycles and idles from the 100STYLE BVH clips.
//
// The capture subjects walk in circles in a small volume, so each cycle is taken from the straightest stretches, in the
// body's own heading frame (the turn is removed), and averaged over several real cycles plus their mirror images (which
// cancels the lean of turning one way and makes the gait symmetric). Each cycle starts at right-foot contact with the
// left contact moved to half way, so all cycles of a direction / speed blend in step.
//
// Usage (from the project folder): build\tools\motionbuild.exe [--report] [--stand-style Neutral|Swat] [--out <file>]
//
// Output layout (little endian):
//   'USMO' u32 version
//   u32 J; J x (name: u8 len + bytes, i32 parent, f32[3] rest offset m, f32[3] end offset m (0 when it has children))
//   u32 clipCount; per clip:
//     name, u8 kind (0 cycle, 1 idle), u8 stance (0 standing, 1 crouched), u8 dir (0 F, 1 B, 2 L, 3 R, 4 none),
//     f32 duration s, f32[3] stride m per cycle (glTF axes: +X character left, +Z forward), f32 speed m/s,
//     f32 rightOff, f32 leftOn, f32 leftOff (phases of the contact events; right contact is at 0),
//     u32 K samples; K x (J x f32[4] quaternion xyzw (global rotation in the heading frame),
//                         f32[3] hips m relative to the ground point of the mean path,
//                         2 x f32[3] ankle, 2 x f32[3] toe (left, right), 2 x f32 contact)
#include "common/toolkit.h"

#include <memory>

using namespace tk;

namespace {

constexpr double CM = 0.01;
constexpr int K = 48;          // samples per cycle
constexpr int IDLE_HZ = 30;    // idle sample rate
bool REPORT = false;

// ---------------------------------------------------------------- BVH reading and forward kinematics
// Rotation channels apply in the order listed (intrinsic): "Yrotation Xrotation Zrotation" is R = Ry Rx Rz on column
// vectors. Positions stay in the file's units (centimetres for 100STYLE).
struct Skeleton {
    std::vector<std::string> names;
    std::vector<int> parents;
    std::vector<V3> offsets;
    std::vector<std::vector<std::string>> channels;
    std::map<int, V3> ends;
    double dt = 0;
    int frames = 0, ncol = 0;
    std::vector<double> data;  // frames x ncol
};

M3 axisMatrix(char axis, double ang) {
    const double c = std::cos(ang), s = std::sin(ang);
    M3 m;
    if (axis == 'X') {
        m[1][1] = c; m[1][2] = -s; m[2][1] = s; m[2][2] = c;
    } else if (axis == 'Y') {
        m[0][0] = c; m[0][2] = s; m[2][0] = -s; m[2][2] = c;
    } else {
        m[0][0] = c; m[0][1] = -s; m[1][0] = s; m[1][1] = c;
    }
    return m;
}

Skeleton loadBvh(const fs::path& path) {
    const std::string text = readText(path);
    const auto tok = splitWs(text);
    Skeleton sk;
    std::vector<int> stack;
    int last = -1;
    size_t i = 0;
    while (tok.at(i) != "MOTION") {
        const std::string& t = tok[i];
        if (t == "ROOT" || t == "JOINT") {
            sk.names.push_back(tok[i + 1]);
            sk.parents.push_back(stack.empty() ? -1 : stack.back());
            sk.offsets.push_back({});
            sk.channels.push_back({});
            last = (int)sk.names.size() - 1;
            i += 2;
        } else if (t == "End") {
            size_t j = i + 2;  // End Site: its offset belongs to the joint that owns it
            if (tok[j] != "{" || tok[j + 1] != "OFFSET") fail("bad End Site in %s", path.string().c_str());
            sk.ends[stack.back()] = {toDouble(tok[j + 2]), toDouble(tok[j + 3]), toDouble(tok[j + 4])};
            i = j + 6;
        } else if (t == "{") {
            stack.push_back(last);
            ++i;
        } else if (t == "}") {
            stack.pop_back();
            ++i;
        } else if (t == "OFFSET") {
            sk.offsets[last] = {toDouble(tok[i + 1]), toDouble(tok[i + 2]), toDouble(tok[i + 3])};
            i += 4;
        } else if (t == "CHANNELS") {
            const int n = (int)toInt(tok[i + 1]);
            sk.channels[last].assign(tok.begin() + i + 2, tok.begin() + i + 2 + n);
            i += 2 + n;
        } else {
            ++i;
        }
    }
    if (tok[i + 1] != "Frames:" || tok[i + 3] != "Frame" || tok[i + 4] != "Time:") fail("bad MOTION in %s", path.string().c_str());
    sk.frames = (int)toInt(tok[i + 2]);
    sk.dt = toDouble(tok[i + 5]);
    for (auto& c : sk.channels) sk.ncol += (int)c.size();
    sk.data.resize((size_t)sk.frames * sk.ncol);
    for (size_t k = 0; k < sk.data.size(); ++k) sk.data[k] = toDouble(tok.at(i + 6 + k));
    return sk;
}

// Global rotations G[f][j] and joint positions P[f][j].
void forwardKinematics(const Skeleton& sk, std::vector<std::vector<M3>>& G, std::vector<std::vector<V3>>& P) {
    const int F = sk.frames, J = (int)sk.names.size();
    G.assign(F, std::vector<M3>(J));
    P.assign(F, std::vector<V3>(J));
    for (int f = 0; f < F; ++f) {
        const double* row = &sk.data[(size_t)f * sk.ncol];
        int col = 0;
        V3 root;
        for (int j = 0; j < J; ++j) {
            M3 m;
            for (const std::string& c : sk.channels[j]) {
                const double v = row[col++];
                if (endsWith(c, "position"))
                    root[c[0] - 'X'] = v;
                else
                    m = m * axisMatrix(c[0], v * (kPi / 180.0));
            }
            const int p = sk.parents[j];
            if (p < 0) {
                G[f][j] = m;
                P[f][j] = root + sk.offsets[j];
            } else {
                G[f][j] = G[f][p] * m;
                P[f][j] = P[f][p] + G[f][p] * sk.offsets[j];
            }
        }
    }
}

M3 yawMat(double a) {
    const double c = std::cos(a), s = std::sin(a);
    M3 m;
    m[0][0] = c; m[0][2] = s; m[2][0] = -s; m[2][2] = c;
    return m;
}

std::vector<bool> clean(std::vector<bool> mask, int minOn, int minOff) {
    std::vector<bool> inv(mask.size());
    for (size_t i = 0; i < mask.size(); ++i) inv[i] = !mask[i];
    for (auto [a, b] : runs(inv))
        if (b - a < minOff && a > 0 && b < (int)mask.size())
            for (int i = a; i < b; ++i) mask[i] = true;
    for (auto [a, b] : runs(mask))
        if (b - a < minOn)
            for (int i = a; i < b; ++i) mask[i] = false;
    return mask;
}

std::string swapSide(const std::string& n) {
    if (startsWith(n, "Left")) return "Right" + n.substr(4);
    if (startsWith(n, "Right")) return "Left" + n.substr(5);
    return n;
}

struct Take;

struct Cycle {
    int a = 0, b = 0;
    double T = 0, speed = 0, ang = 0, turn = 0, rOff = 0, lOn = 0, lOff = 0, dang = 0;
    const Take* take = nullptr;
    std::string src;
};

// Samples: per sample, per joint, a heading-frame rotation and position (metres).
struct Samples {
    std::vector<std::vector<Q4>> q;
    std::vector<std::vector<V3>> p;
};

struct Take {
    Skeleton sk;
    std::map<std::string, int> J;
    double dt = 0;
    std::vector<std::vector<M3>> G;
    std::vector<std::vector<V3>> P;
    std::vector<std::vector<Q4>> Q;
    std::vector<double> heading, turn;
    std::vector<V3> path;
    std::map<std::string, std::vector<bool>> contact;

    Take(Skeleton s, bool mirror) : sk(std::move(s)) {
        for (int i = 0; i < (int)sk.names.size(); ++i) J[sk.names[i]] = i;
        dt = sk.dt;
        forwardKinematics(sk, G, P);
        const int F = (int)P.size(), NJ = (int)sk.names.size();
        if (mirror) {
            std::vector<int> perm(NJ);
            for (int i = 0; i < NJ; ++i) perm[i] = J.at(swapSide(sk.names[i]));
            M3 M;
            M[0][0] = -1;
            for (int f = 0; f < F; ++f) {
                std::vector<M3> g(NJ);
                std::vector<V3> p(NJ);
                for (int i = 0; i < NJ; ++i) {
                    g[i] = M * G[f][perm[i]] * M;
                    p[i] = P[f][perm[i]];
                    p[i].x = -p[i].x;
                }
                G[f] = g;
                P[f] = p;
            }
        }
        Q.assign(F, std::vector<Q4>(NJ));
        for (int f = 0; f < F; ++f)
            for (int i = 0; i < NJ; ++i) Q[f][i] = matToQuat(G[f][i]);
        std::vector<V3> hips(F), fwd(F);
        for (int f = 0; f < F; ++f) {
            hips[f] = P[f][J.at("Hips")];
            V3 across = (P[f][J.at("LeftHip")] - P[f][J.at("RightHip")]) + (P[f][J.at("LeftShoulder")] - P[f][J.at("RightShoulder")]);
            across.y = 0;
            fwd[f] = cross(across, {0.0, 1.0, 0.0});
            fwd[f] = fwd[f] / norm(fwd[f]);
        }
        auto fs = smooth(fwd, (int)(0.8 / dt));
        std::vector<double> hd(F);
        for (int f = 0; f < F; ++f) {
            fs[f] = fs[f] / norm(fs[f]);
            hd[f] = std::atan2(fs[f].x, fs[f].z);  // yaw of +Z forward about +Y
        }
        heading = unwrap(hd);
        turn = smooth(gradient(heading, dt), (int)(0.5 / dt));
        for (double& t : turn) t = t * (180.0 / kPi);
        std::vector<V3> flat(F);
        for (int f = 0; f < F; ++f) flat[f] = mul(hips[f], {1, 0, 1.0});
        path = smooth(flat, (int)(1.0 / dt));  // mean root path on the ground
        // Foot contacts: heel (ankle) low and still, or toes low and still.
        for (const char* side : {"Left", "Right"}) {
            std::vector<V3> a(F), t(F);
            for (int f = 0; f < F; ++f) {
                a[f] = P[f][J.at(std::string(side) + "Ankle")];
                t[f] = P[f][J.at(std::string(side) + "Toe")];
            }
            auto va = gradient(a, dt), vt = gradient(t, dt);
            std::vector<double> ay(F), ty(F);
            for (int f = 0; f < F; ++f) ay[f] = a[f].y, ty[f] = t[f].y;
            const double amin = percentile(ay, 2), tmin = percentile(ty, 2);
            std::vector<bool> c(F);
            for (int f = 0; f < F; ++f)
                c[f] = (a[f].y < amin + 4.0 && norm(va[f]) < 40) || (t[f].y < tmin + 3.0 && norm(vt[f]) < 40);
            contact[side] = clean(c, (int)(0.06 / dt), (int)(0.05 / dt));
        }
    }

    // Right contact to right contact, with exactly one left contact between.
    std::vector<Cycle> cycles() const {
        std::vector<Cycle> out;
        auto r = runs(contact.at("Right"));
        auto l = runs(contact.at("Left"));
        for (size_t i = 0; i + 1 < r.size(); ++i) {
            const int a = r[i].first, aoff = r[i].second, b = r[i + 1].first;
            const double T = (b - a) * dt;
            if (T < 0.45 || T > 2.2) continue;
            std::vector<std::pair<int, int>> ls;
            for (auto x : l)
                if (a < x.first && x.first < b) ls.push_back(x);
            if (ls.size() != 1) continue;
            const int lon = ls[0].first, loff = ls[0].second;
            const int n = b - a, mid = (a + b) / 2;
            const V3 disp = path[b] - path[a];
            const double h = heading[mid];
            const V3 fw{std::sin(h), 0, std::cos(h)}, left{std::cos(h), 0, -std::sin(h)};
            const double df = dot(disp, fw), dl = dot(disp, left);
            Cycle c;
            c.a = a;
            c.b = b;
            c.T = T;
            c.speed = std::hypot(df, dl) / T * CM;
            c.ang = std::atan2(dl, df) * (180.0 / kPi);
            double mx = 0;
            for (int k = a; k < b; ++k) mx = std::max(mx, std::fabs(turn[k]));
            c.turn = mx;
            c.rOff = double(aoff - a) / n;
            c.lOn = double(lon - a) / n;
            c.lOff = double(loff - a) / n;
            c.take = this;
            out.push_back(c);
        }
        return out;
    }

    Samples sample(const std::vector<double>& t, const std::vector<V3>& base, const std::vector<double>& h) const {
        const int NJ = (int)sk.names.size(), F = (int)P.size();
        Samples s;
        s.q.resize(t.size());
        s.p.resize(t.size());
        for (size_t k = 0; k < t.size(); ++k) {
            const int i0 = std::clamp((int)std::floor(t[k]), 0, F - 2);
            const double f = t[k] - i0;
            const M3 Ry = yawMat(-h[k]);  // world -> heading frame
            const Q4 qy = matToQuat(Ry);
            s.q[k].resize(NJ);
            s.p[k].resize(NJ);
            for (int j = 0; j < NJ; ++j) {
                const Q4 q = quatSlerp(Q[i0][j], Q[i0 + 1][j], f);
                s.q[k][j] = quatMul(qy, q);
                const V3 p = P[i0][j] * (1 - f) + P[i0 + 1][j] * f;
                s.p[k][j] = (Ry * (p - base[k])) * CM;
            }
        }
        return s;
    }

    // K + 1 samples on the contact-normalised phase grid, in the heading frame.
    Samples sampleCycle(const Cycle& c) const {
        const int a = c.a, b = c.b, F = (int)P.size();
        const double lon = a + c.lOn * (b - a);
        std::vector<double> t(K + 1), h(K + 1);
        std::vector<V3> base(K + 1);
        for (int k = 0; k <= K; ++k) {
            const double ph = double(k) / K;
            // Piecewise-linear time map: 0 -> a, 0.5 -> left contact, 1 -> b.
            t[k] = ph < 0.5 ? a + (lon - a) * ph / 0.5 : lon + (b - lon) * (ph - 0.5) / 0.5;
            // Mean path: a straight line through the cycle at constant speed (the hips' surge stays in the hips).
            const double u = (t[k] - a) / (b - a);
            base[k] = path[a] * (1 - u) + path[b] * u;
            const int i0 = std::clamp((int)std::floor(t[k]), 0, F - 2);
            const double f = t[k] - i0;
            h[k] = heading[i0] * (1 - f) + heading[i0 + 1] * f;
        }
        return sample(t, base, h);
    }
};

std::map<std::pair<std::string, bool>, std::unique_ptr<Take>> TAKES;
fs::path SRC;

const Take& take(const std::string& name, bool mirror) {
    auto& t = TAKES[{name, mirror}];
    if (!t) t = std::make_unique<Take>(loadBvh(SRC / (name + ".bvh")), mirror);
    return *t;
}

V3 cycleStride(const Cycle& c) {
    const Take& t = *c.take;
    const V3 disp = t.path[c.b] - t.path[c.a];
    const double h = t.heading[(c.a + c.b) / 2];
    return (yawMat(-h) * disp) * CM;
}

// Loop closure: spreads the seam (sample n vs sample 0) over the clip, then drops sample n.
void closeLoop(Samples& s, V3* seamMax) {
    const int n = (int)s.q.size() - 1, NJ = (int)s.q[0].size();
    double worst = 0;
    std::vector<V3> seamP(NJ);
    std::vector<Q4> seamQ(NJ);
    for (int j = 0; j < NJ; ++j) {
        seamP[j] = s.p[n][j] - s.p[0][j];
        worst = std::max(worst, norm(seamP[j]));
        seamQ[j] = quatMul(s.q[n][j], quatConj(s.q[0][j]));
    }
    for (int k = 0; k <= n; ++k) {
        const double u = double(k) / n;
        for (int j = 0; j < NJ; ++j) {
            s.p[k][j] = s.p[k][j] - seamP[j] * u;
            const Q4 corr = quatSlerp(Q4{}, seamQ[j], u);
            s.q[k][j] = quatMul(quatConj(corr), s.q[k][j]);
        }
    }
    s.q.pop_back();
    s.p.pop_back();
    if (seamMax) seamMax->x = worst;
}

struct Clip {
    std::string name;
    int kind = 0, stance = 0, dir = 4;
    double T = 0, speed = 0, rOff = 0, lOn = 0, lOff = 0;
    V3 stride;
    Samples s;
    std::vector<std::array<double, 2>> contact;
};

// Smooth 0..1 contact per sample from the event phases.
std::vector<double> contactCurve(double on, double off) {
    std::vector<double> out(K);
    for (int i = 0; i < K; ++i) {
        const double x = double(i) / K;
        out[i] = pyMod(x - on, 1.0) < pyMod(off - on, 1.0) ? 1.0 : 0.0;
    }
    return out;
}

bool valid(const Cycle& c, double Tmed) {
    return 0.25 < c.rOff && c.rOff < 0.85 && 0.35 < c.lOn && c.lOn < 0.65 && 0.25 < c.lOff - c.lOn &&
           c.lOff - c.lOn < 0.85 && std::fabs(c.T - Tmed) / Tmed < 0.3;
}

double meanOf(const std::vector<double>& v) { return meanPairwise(v.data(), v.size()); }

// Pools cycles in direction d from the files and their mirror images (balanced, so turning one way cancels turning
// the other), keeps the ones nearest the wanted speed and averages them.
Clip buildCycle(const std::string& clip, int stance, char d, const std::vector<std::string>& files, bool fast) {
    const double want = d == 'F' ? 0.0 : d == 'B' ? 180.0 : d == 'L' ? 90.0 : -90.0;
    std::vector<Cycle> pools[2];
    for (const std::string& f : files) {
        for (int mirror = 0; mirror < 2; ++mirror) {
            std::vector<Cycle> cs;
            for (Cycle c : take(f, mirror).cycles()) {
                const double dang = pyMod(c.ang - want + 180, 360) - 180;
                if (std::fabs(dang) < 25 && c.turn < 45 && c.speed > 0.25) {
                    c.src = f + (mirror ? "~" : "");
                    c.dang = dang;
                    cs.push_back(c);
                }
            }
            if (cs.empty()) continue;
            std::vector<double> Ts;
            for (auto& c : cs) Ts.push_back(c.T);
            const double Tmed = median(Ts);
            for (auto& c : cs)
                if (valid(c, Tmed)) pools[mirror].push_back(c);
        }
        if (!fast && std::min(pools[0].size(), pools[1].size()) >= 6) break;
    }
    std::vector<Cycle> pool = pools[0];
    pool.insert(pool.end(), pools[1].begin(), pools[1].end());
    if (pool.empty()) fail("no cycles for %s", clip.c_str());
    std::vector<double> sp;
    for (auto& c : pool) sp.push_back(c.speed);
    const double target = fast ? percentile(sp, 85) : median(sp);
    auto score = [&](const Cycle& c) { return std::fabs(c.speed - target) / target + 0.004 * c.turn + 0.004 * std::fabs(c.dang); };
    auto byScore = [&](const Cycle& a, const Cycle& b) { return score(a) < score(b); };
    for (auto& p : pools) std::stable_sort(p.begin(), p.end(), byScore);
    const size_t n = std::min({pools[0].size(), pools[1].size(), (size_t)6});
    std::vector<Cycle> chosen;
    if (n >= 2) {
        chosen.assign(pools[0].begin(), pools[0].begin() + n);
        chosen.insert(chosen.end(), pools[1].begin(), pools[1].begin() + n);
    } else {
        std::stable_sort(pool.begin(), pool.end(), byScore);
        chosen.assign(pool.begin(), pool.begin() + std::min<size_t>(8, pool.size()));
    }
    // Average: sign-aligned quaternion mean, mean positions.
    std::vector<Samples> all;
    for (auto& c : chosen) all.push_back(c.take->sampleCycle(c));
    const int NJ = (int)all[0].q[0].size();
    Samples avg;
    avg.q.assign(K + 1, std::vector<Q4>(NJ));
    avg.p.assign(K + 1, std::vector<V3>(NJ));
    for (int k = 0; k <= K; ++k)
        for (int j = 0; j < NJ; ++j) {
            const Q4 ref = all[0].q[k][j];
            Q4 acc{0, 0, 0, 0};
            V3 ps;
            for (auto& s : all) {
                const Q4 q = s.q[k][j];
                double sg = qdot(q, ref);
                sg = sg > 0 ? 1.0 : sg < 0 ? -1.0 : 1.0;
                acc = {acc.x + q.x * sg, acc.y + q.y * sg, acc.z + q.z * sg, acc.w + q.w * sg};
                ps += s.p[k][j];
            }
            avg.q[k][j] = quatNormalize(acc);
            avg.p[k][j] = ps / (double)all.size();
        }
    V3 seam;
    closeLoop(avg, &seam);
    Clip c;
    c.name = clip;
    c.kind = 0;
    c.stance = stance;
    c.dir = d == 'F' ? 0 : d == 'B' ? 1 : d == 'L' ? 2 : 3;
    std::vector<double> Ts, rOffs, lDur;
    V3 st;
    for (auto& x : chosen) {
        Ts.push_back(x.T);
        rOffs.push_back(x.rOff);
        lDur.push_back(x.lOff - x.lOn);
        st += cycleStride(x);
    }
    c.T = meanOf(Ts);
    c.stride = st / (double)chosen.size();
    c.rOff = meanOf(rOffs);
    c.lOn = 0.5;
    c.lOff = 0.5 + meanOf(lDur);
    auto cl = contactCurve(c.lOn, pyMod(c.lOff, 1.0)), cr = contactCurve(0.0, c.rOff);
    for (int k = 0; k < K; ++k) c.contact.push_back({cl[k], cr[k]});
    c.speed = norm(c.stride) / c.T;
    c.s = std::move(avg);
    if (REPORT) {
        int mirrored = 0;
        std::vector<std::string> srcs;
        for (auto& x : chosen) {
            mirrored += endsWith(x.src, "~");
            std::string s = x.src;
            if (endsWith(s, "~")) s.pop_back();
            if (std::find(srcs.begin(), srcs.end(), s) == srcs.end()) srcs.push_back(s);
        }
        std::sort(srcs.begin(), srcs.end());
        std::string list;
        for (auto& s : srcs) list += (list.empty() ? "" : ", ") + s;
        double hy = 0;
        for (int k = 0; k < K; ++k) hy += c.s.p[k][0].y;
        std::printf("%-16s %zu cycles (%d mirrored) from [%s]  T %.2fs speed %.2f m/s stride (%+.2f,%+.2f) m  rOff %.2f lOff %.2f  "
                    "seam %.1f cm  hipsY %.3f\n",
                    clip.c_str(), chosen.size(), mirrored, list.c_str(), c.T, c.speed, c.stride.x, c.stride.z, c.rOff, c.lOff,
                    seam.x * 100, hy / K);
    }
    return c;
}

Clip buildIdle(const std::string& clip, int stance, const std::string& file) {
    const Take& t = take(file, false);
    const double dt = t.dt;
    const int F = (int)t.P.size(), hipsJ = t.J.at("Hips"), NJ = (int)t.sk.names.size();
    auto v = gradient(t.path, dt);
    std::vector<bool> still(F);
    for (int f = 0; f < F; ++f) still[f] = norm(v[f]) < 4.0;
    const int win = (int)(5.0 / dt), step = (int)(0.25 / dt);
    double bestErr = 0;
    int bs = -1, be = -1;
    for (auto [a, b] : runs(still))
        for (int s = a; s < b - win; s += step) {
            const int e = s + win;
            // Loop seam: pose difference between the window's ends (joint positions relative to the hips).
            std::vector<double> d(NJ);
            for (int j = 0; j < NJ; ++j) d[j] = norm((t.P[s][j] - t.P[s][hipsJ]) - (t.P[e][j] - t.P[e][hipsJ]));
            const double err = meanOf(d) + 0.5 * std::fabs(t.P[s][hipsJ].y - t.P[e][hipsJ].y);
            if (bs < 0 || err < bestErr) bestErr = err, bs = s, be = e;
        }
    if (bs < 0) fail("no idle window for %s", clip.c_str());
    const int n = (int)std::nearbyint((be - bs) * dt * IDLE_HZ);  // Python's round(): half to even
    std::vector<double> ts(n + 1);
    for (int k = 0; k <= n; ++k) ts[k] = bs + double((long long)k * (be - bs)) / n;
    // The subject stands still: one heading and one ground point for the whole idle, so its own small turns and
    // weight shifts stay in the motion.
    const double hmean = meanPairwise(&t.heading[bs], be - bs);
    V3 hips;
    for (int f = bs; f < be; ++f) hips += t.P[f][hipsJ];
    hips = mul(hips / double(be - bs), {1, 0, 1.0});
    Samples s = t.sample(ts, std::vector<V3>(n + 1, hips), std::vector<double>(n + 1, hmean));
    closeLoop(s, nullptr);
    Clip c;
    c.name = clip;
    c.kind = 1;
    c.stance = stance;
    c.dir = 4;
    c.T = double(n) / IDLE_HZ;
    c.rOff = 1.0;
    c.lOn = 0.5;
    c.lOff = 1.5;
    c.contact.assign(n, {1.0, 1.0});
    if (REPORT) {
        double hy = 0;
        for (int k = 0; k < n; ++k) hy += s.p[k][0].y;
        std::printf("%-16s idle %.1fs from %s @ %.1fs  seam %.1f mm  hipsY %.3f\n", clip.c_str(), double(n) / IDLE_HZ, file.c_str(),
                    bs * dt, bestErr * 10, hy / n);
    }
    c.s = std::move(s);
    return c;
}

}  // namespace

int main(int argc, char** argv) {
    REPORT = hasArg(argc, argv, "--report");
    const std::string stand = argValue(argc, argv, "--stand-style", "Neutral");
    const fs::path root = projectRoot();
    SRC = root / "mocap" / "source" / "100style";
    const fs::path out = argValue(argc, argv, "--out", (root / "mocap" / "motion.bin").string().c_str());

    std::vector<Clip> clips;
    // Armed standing idle: the upright Neutral stance (the Swat one stood with the knees bent 34 degrees and the hips
    // back, which read as everyone leaning forward); the hands go onto the weapon in the game.
    clips.push_back(buildIdle("stand_idle", 0, "Neutral_ID"));
    clips.push_back(buildIdle("crouch_idle", 1, "Crouched_ID"));
    clips.push_back(buildIdle("stand_idle_relaxed", 0, "Neutral_ID"));  // unarmed (the character screen)
    // Standing locomotion style: 'Neutral' (a natural walk and run, upright) or 'Swat' (a hunched tactical creep whose
    // "run" is only 1.2 m/s, so stretched to game speeds it looked like lunging).
    const char* sideW[] = {"_FW", "_BW", "_SW", "_SW"};
    const char* sideR[] = {"_FR", "_BR", "_SR", "_SR"};
    const char dirs[] = {'F', 'B', 'L', 'R'};
    for (int i = 0; i < 4; ++i) {
        const std::string d(1, dirs[i]);
        clips.push_back(buildCycle("stand_walk_" + d, 0, dirs[i], {stand + sideW[i], stand + "_TR1"}, false));
        clips.push_back(buildCycle("stand_run_" + d, 0, dirs[i], {stand + sideR[i], stand + "_TR1"}, true));
    }
    for (int i = 0; i < 4; ++i) {
        const std::string d(1, dirs[i]);
        clips.push_back(buildCycle("crouch_walk_" + d, 1, dirs[i], {std::string("Crouched") + sideW[i]}, false));
        clips.push_back(buildCycle("crouch_run_" + d, 1, dirs[i], {std::string("Crouched") + sideR[i], "Crouched_TR1"}, true));
    }

    const Skeleton& sk = take("Neutral_FW", false).sk;
    std::map<std::string, int> J;
    for (int i = 0; i < (int)sk.names.size(); ++i) J[sk.names[i]] = i;
    Bytes o;
    o.str("USMO");
    o.u32(1);
    o.u32((uint32_t)sk.names.size());
    for (int j = 0; j < (int)sk.names.size(); ++j) {
        const V3 e = sk.ends.count(j) ? sk.ends.at(j) : V3{};
        o.str8(sk.names[j]);
        o.i32(sk.parents[j]);
        for (int a = 0; a < 3; ++a) o.f32(sk.offsets[j][a] * CM);
        for (int a = 0; a < 3; ++a) o.f32(e[a] * CM);
    }
    o.u32((uint32_t)clips.size());
    const int ai = J.at("LeftAnkle"), ra = J.at("RightAnkle"), ti = J.at("LeftToe"), rt = J.at("RightToe"), hp = J.at("Hips");
    for (const Clip& c : clips) {
        o.str8(c.name);
        o.u8(c.kind);
        o.u8(c.stance);
        o.u8(c.dir);
        o.f32(c.T);
        o.f32(c.stride.x);
        o.f32(c.stride.y);
        o.f32(c.stride.z);
        o.f32(c.speed);
        o.f32(c.rOff);
        o.f32(c.lOn);
        o.f32(c.lOff);
        const int n = (int)c.s.q.size();
        o.u32(n);
        for (int k = 0; k < n; ++k) {
            for (const Q4& q : c.s.q[k]) o.f32(q.x), o.f32(q.y), o.f32(q.z), o.f32(q.w);
            for (int j : {hp, ai, ra, ti, rt}) o.f32(c.s.p[k][j].x), o.f32(c.s.p[k][j].y), o.f32(c.s.p[k][j].z);
            o.f32(c.contact[k][0]);
            o.f32(c.contact[k][1]);
        }
    }
    writeBytes(out, o.b);
    std::printf("wrote %s: %zu clips, %.0f KB\n", out.string().c_str(), clips.size(), o.size() / 1024.0);
    return 0;
}
