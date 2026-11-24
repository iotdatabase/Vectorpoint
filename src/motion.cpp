#include "motion.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace us {

// ---------------------------------------------------------------- quaternions
Quat qmul(const Quat& a, const Quat& b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

Quat qconj(const Quat& q) { return {-q.x, -q.y, -q.z, q.w}; }

Vec3 qrotate(const Quat& q, const Vec3& v) {
    Vec3 u{q.x, q.y, q.z};
    Vec3 t = cross(u, v) * 2.0f;
    return v + t * q.w + cross(u, t);
}

Quat qnormalize(const Quat& q) {
    float l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (l < 1e-12f) return {};
    return {q.x / l, q.y / l, q.z / l, q.w / l};
}

Quat qaxisAngle(const Vec3& axis, float a) {
    float l = length(axis);
    if (l < 1e-9f) return {};
    float s = std::sin(a * 0.5f) / l;
    return {axis.x * s, axis.y * s, axis.z * s, std::cos(a * 0.5f)};
}

Quat qfromTo(const Vec3& from, const Vec3& to) {
    float lf = length(from), lt = length(to);
    if (lf < 1e-9f || lt < 1e-9f) return {};
    Vec3 f = from / lf, t = to / lt;
    float d = dot(f, t);
    if (d < -0.999999f) {
        Vec3 axis = cross(Vec3{1, 0, 0}, f);
        if (length(axis) < 1e-6f) axis = cross(Vec3{0, 1, 0}, f);
        return qaxisAngle(axis, kPi);
    }
    Vec3 c = cross(f, t);
    return qnormalize({c.x, c.y, c.z, 1.0f + d});
}

Quat qslerp(const Quat& a, const Quat& b0, float t) {
    Quat b = b0;
    float d = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    if (d < 0.0f) {
        b = {-b.x, -b.y, -b.z, -b.w};
        d = -d;
    }
    if (d > 0.9995f)
        return qnormalize({a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t});
    float om = std::acos(std::min(d, 1.0f));
    float so = std::sin(om);
    float wa = std::sin((1.0f - t) * om) / so, wb = std::sin(t * om) / so;
    return {a.x * wa + b.x * wb, a.y * wa + b.y * wb, a.z * wa + b.z * wb, a.w * wa + b.w * wb};
}

float qangle(const Quat& q) { return 2.0f * std::acos(std::min(1.0f, std::fabs(q.w))); }

namespace {

float frac(float x) { return x - std::floor(x); }
float sstep(float x) {
    x = clampf(x, 0.0f, 1.0f);
    return x * x * (3.0f - 2.0f * x);
}

// Weighted quaternion sum kept on one hemisphere (normalised at the end).
struct QAcc {
    Quat q{0, 0, 0, 0};
    bool any = false;
    void add(const Quat& v, float w) {
        float s = 1.0f;
        if (any && q.x * v.x + q.y * v.y + q.z * v.z + q.w * v.w < 0.0f) s = -1.0f;
        q.x += v.x * w * s;
        q.y += v.y * w * s;
        q.z += v.z * w * s;
        q.w += v.w * w * s;
        any = true;
    }
    Quat get() const { return any ? qnormalize(q) : Quat{}; }
};

struct Reader {
    const unsigned char* p;
    const unsigned char* e;
    bool bad = false;
    template <class T>
    T get() {
        T v{};
        if (e - p < static_cast<ptrdiff_t>(sizeof(T))) {
            bad = true;
            return v;
        }
        std::memcpy(&v, p, sizeof(T));
        p += sizeof(T);
        return v;
    }
    std::string str() {
        uint8_t n = get<uint8_t>();
        if (e - p < n) {
            bad = true;
            return {};
        }
        std::string s(reinterpret_cast<const char*>(p), n);
        p += n;
        return s;
    }
    Vec3 v3() {
        float a = get<float>(), b = get<float>(), c = get<float>();
        return {a, b, c};
    }
    Quat q4() {
        float a = get<float>(), b = get<float>(), c = get<float>(), d = get<float>();
        return {a, b, c, d};
    }
};

const char* const kJointNames[MjCount] = {
    "Hips", "Chest", "Chest2", "Chest3", "Chest4", "Neck", "Head",
    "RightCollar", "RightShoulder", "RightElbow", "RightWrist", "LeftCollar", "LeftShoulder", "LeftElbow", "LeftWrist",
    "RightHip", "RightKnee", "RightAnkle", "RightToe", "LeftHip", "LeftKnee", "LeftAnkle", "LeftToe"};

const int kLeg[2][4] = {{MjHipL, MjKneeL, MjAnkleL, MjToeL}, {MjHipR, MjKneeR, MjAnkleR, MjToeR}};

bool isLegJoint(int j) { return j >= MjHipR; }

} // namespace

// ---------------------------------------------------------------- loading
void MotionLibrary::clear() {
    ok_ = false;
    clips_.clear();
    idle_[0] = idle_[1] = nullptr;
    relaxed_ = nullptr;
    for (int s = 0; s < 2; ++s)
        for (int d = 0; d < 4; ++d) walk_[s][d] = run_[s][d] = nullptr;
}

bool MotionLibrary::load(const std::string& path) {
    clear();
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "rb") != 0 || !f) return false;
    std::vector<unsigned char> buf;
    std::fseek(f, 0, SEEK_END);
    long size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (size > 0) {
        buf.resize(static_cast<size_t>(size));
        if (std::fread(buf.data(), 1, buf.size(), f) != buf.size()) buf.clear();
    }
    std::fclose(f);
    if (buf.size() < 16 || std::memcmp(buf.data(), "USMO", 4) != 0) return false;
    Reader r{buf.data() + 4, buf.data() + buf.size()};
    if (r.get<uint32_t>() != 1u) return false;
    if (r.get<uint32_t>() != static_cast<uint32_t>(MjCount)) return false;
    for (int j = 0; j < MjCount; ++j) {
        if (r.str() != kJointNames[j]) return false;
        parent_[j] = r.get<int32_t>();
        rest_[j] = r.v3();
        end_[j] = r.v3();
        if (parent_[j] >= j) return false; // parents come first
    }
    uint32_t nc = r.get<uint32_t>();
    if (r.bad || nc == 0 || nc > 256) return false;
    clips_.resize(nc);
    for (Clip& c : clips_) {
        c.name = r.str();
        c.kind = r.get<uint8_t>();
        c.stance = r.get<uint8_t>();
        c.dir = r.get<uint8_t>();
        c.T = r.get<float>();
        c.stride = r.v3();
        c.speed = r.get<float>();
        c.rOff = r.get<float>();
        c.lOn = r.get<float>();
        c.lOff = r.get<float>();
        uint32_t K = r.get<uint32_t>();
        if (r.bad || K == 0 || K > 20000 || c.T <= 0.0f || c.stance > 1) return false;
        c.K = static_cast<int>(K);
        c.rot.resize(K * MjCount);
        c.hips.resize(K);
        c.ankle.resize(K * 2);
        for (uint32_t k = 0; k < K; ++k) {
            for (int j = 0; j < MjCount; ++j) c.rot[k * MjCount + j] = qnormalize(r.q4());
            c.hips[k] = r.v3();
            c.ankle[k * 2] = r.v3();
            c.ankle[k * 2 + 1] = r.v3();
            r.v3(); // toes (unused: the foot's rotation places them)
            r.v3();
            r.get<float>(); // contact (the event phases above say the same)
            r.get<float>();
        }
        if (r.bad) return false;
    }
    for (const Clip& c : clips_) {
        if (c.kind == 1) {
            if (c.name == "stand_idle_relaxed") relaxed_ = &c;
            else idle_[c.stance] = &c;
        } else if (c.dir < 4) {
            bool run = c.name.find("_run_") != std::string::npos;
            (run ? run_ : walk_)[c.stance][c.dir] = &c;
        }
    }
    // Every stance needs an idle and both gaits in all four directions.
    for (int s = 0; s < 2; ++s) {
        if (!idle_[s]) return false;
        for (int d = 0; d < 4; ++d)
            if (!walk_[s][d] || !run_[s][d]) return false;
    }

    // Rest pose standing on the ground: legs straight, ankles at the height they have with the foot flat (taken from
    // the standing idle, where both feet are planted).
    Vec3 p[MjCount];
    for (int j = 0; j < MjCount; ++j) p[j] = parent_[j] < 0 ? Vec3{} : p[parent_[j]] + rest_[j];
    float flat = 0.0f;
    for (int k = 0; k < idle_[0]->K; ++k) flat += 0.5f * (idle_[0]->ankle[k * 2].y + idle_[0]->ankle[k * 2 + 1].y);
    flat /= static_cast<float>(idle_[0]->K);
    float lift = flat - 0.5f * (p[MjAnkleL].y + p[MjAnkleR].y);
    for (int j = 0; j < MjCount; ++j) restPos_[j] = p[j] + Vec3{0.0f, lift, 0.0f};
    legLen_ = length(rest_[MjKneeL]) + length(rest_[MjAnkleL]);
    ok_ = legLen_ > 0.3f;
    if (!ok_) return false;
    // Standing still: the armed standing idle sampled through its loop and averaged (positions; rotations as a
    // normalised sum with each sample on the first one's side).
    {
        const int N = 40;
        Vec3 sumP[MjCount]{};
        float sumQ[MjCount][4] = {};
        Quat first[MjCount];
        for (int k = 0; k < N; ++k) {
            MotionInput in;
            in.armed = 1.0f;
            in.idleTime = idle_[0]->T * (k + 0.5f) / N;
            MotionPose mp;
            sample(in, mp);
            for (int j = 0; j < MjCount; ++j) {
                sumP[j] = sumP[j] + mp.pos[j];
                Quat q = mp.rot[j];
                if (k == 0) first[j] = q;
                const float d = q.x * first[j].x + q.y * first[j].y + q.z * first[j].z + q.w * first[j].w;
                const float sg = d < 0.0f ? -1.0f : 1.0f;
                sumQ[j][0] += sg * q.x;
                sumQ[j][1] += sg * q.y;
                sumQ[j][2] += sg * q.z;
                sumQ[j][3] += sg * q.w;
            }
        }
        for (int j = 0; j < MjCount; ++j) {
            standPos_[j] = sumP[j] * (1.0f / N);
            standRot_[j] = qnormalize(Quat{sumQ[j][0], sumQ[j][1], sumQ[j][2], sumQ[j][3]});
        }
    }
    return ok_;
}

// ---------------------------------------------------------------- sampling
void MotionLibrary::sampleRot(const Clip& c, float phase, int j, Quat& q) const {
    float x = frac(phase) * static_cast<float>(c.K);
    int i0 = static_cast<int>(x);
    float f = x - static_cast<float>(i0);
    i0 %= c.K;
    int i1 = (i0 + 1) % c.K;
    q = qslerp(c.rot[i0 * MjCount + j], c.rot[i1 * MjCount + j], f);
}

Vec3 MotionLibrary::sampleVec(const Clip& c, const std::vector<Vec3>& v, int stride, int idx, float phase) const {
    float x = frac(phase) * static_cast<float>(c.K);
    int i0 = static_cast<int>(x);
    float f = x - static_cast<float>(i0);
    i0 %= c.K;
    int i1 = (i0 + 1) % c.K;
    const Vec3& a = v[i0 * stride + idx];
    const Vec3& b = v[i1 * stride + idx];
    return a + (b - a) * f;
}

// The two gait clips either side of the travel direction (walk and run variants of each), weighted so the blended
// stride points exactly along `dir`; walk stays on the upright walk clip up to `walkUpTo` and turns into run above it.
void MotionLibrary::moving(int st, float speed, const Vec3& dir, float walkUpTo, Weighted* out, int& n, float w) const {
    static const int kOrder[4] = {0, 2, 1, 3}; // F, L, B, R: counter-clockwise seen from above (+X is left)
    float th = std::atan2(dir.x, dir.z);
    if (th < 0.0f) th += kTwoPi;
    int sec = std::min(3, static_cast<int>(th / (kPi * 0.5f)));
    int a = kOrder[sec], b = kOrder[(sec + 1) % 4];
    auto speedW = [&](int d) {
        float lo = std::max(walk_[st][d]->speed, walkUpTo);
        float hi = std::max(run_[st][d]->speed, lo + 0.05f);
        return sstep((speed - lo) / (hi - lo + 0.85f));
    };
    float swa = speedW(a), swb = speedW(b);
    Vec3 sa = walk_[st][a]->stride * (1.0f - swa) + run_[st][a]->stride * swa;
    Vec3 sb = walk_[st][b]->stride * (1.0f - swb) + run_[st][b]->stride * swb;
    auto cross2 = [](const Vec3& u, const Vec3& v) { return u.x * v.z - u.z * v.x; };
    float ca = cross2(sa, dir), cb = cross2(sb, dir);
    float wa = std::fabs(cb - ca) > 1e-5f ? clampf(cb / (cb - ca), 0.0f, 1.0f)
                                          : 1.0f - (th - static_cast<float>(sec) * kPi * 0.5f) / (kPi * 0.5f);
    auto add = [&](const Clip* c, float x) {
        if (c && x > 1e-4f) out[n++] = {c, x};
    };
    add(walk_[st][a], w * wa * (1.0f - swa));
    add(run_[st][a], w * wa * swa);
    add(walk_[st][b], w * (1.0f - wa) * (1.0f - swb));
    add(run_[st][b], w * (1.0f - wa) * swb);
}

int MotionLibrary::gather(float speed, float duck, float gait, float armed, const Vec3& dir, float walkUpTo, Weighted* out) const {
    int n = 0;
    for (int st = 0; st < 2; ++st) {
        float ws = st == 0 ? 1.0f - duck : duck;
        if (ws < 1e-4f) continue;
        if (gait < 0.9999f) {
            float relaxed = (st == 0 && relaxed_) ? 1.0f - clampf(armed, 0.0f, 1.0f) : 0.0f;
            if (relaxed < 0.9999f) out[n++] = {idle_[st], ws * (1.0f - gait) * (1.0f - relaxed)};
            if (relaxed > 1e-4f) out[n++] = {relaxed_, ws * (1.0f - gait) * relaxed};
        }
        if (gait > 1e-4f) moving(st, speed, dir, walkUpTo, out, n, ws * gait);
    }
    return n;
}

GaitTiming MotionLibrary::timing(float v, float duck, const Vec3& dir0, float walkUpTo) const {
    GaitTiming g;
    if (!ok_) return g;
    Vec3 dir{dir0.x, 0.0f, dir0.z};
    dir = length(dir) > 1e-4f ? normalize(dir) : Vec3{0, 0, 1};
    float dk = clampf(duck, 0.0f, 1.0f);
    Weighted ws[16];
    int n = 0;
    for (int st = 0; st < 2; ++st) {
        float w = st == 0 ? 1.0f - dk : dk;
        if (w > 1e-4f) moving(st, v, dir, walkUpTo, ws, n, w);
    }
    float tw = 0.0f, vc = 0.0f, fc = 0.0f, bc = 0.0f;
    for (int i = 0; i < n; ++i) {
        tw += ws[i].w;
        vc += ws[i].w * ws[i].c->speed;
        fc += ws[i].w / ws[i].c->T;
        bc += ws[i].w * 0.5f * (ws[i].c->beta(0) + ws[i].c->beta(1));
    }
    if (tw < 1e-6f) return g;
    vc /= tw;
    fc /= tw;
    bc /= tw;
    // Authentic human gait cadence and stride excursion:
    // - Walking (up to walkUpTo): crisp upright cadence (~1.54 Hz at 2.5 m/s) with compact ~74 cm stride (no deep lunges).
    // - Running/sprinting: athletic cadence (~1.75 Hz at 6.0 m/s) with clean ~25% ground contact duty factor.
    const float walkTop = std::max(vc, walkUpTo);
    float jog = sstep((v - walkTop) / 1.8f);
    float run = sstep((v - walkTop) / std::max(0.5f, 6.0f - walkTop));
    float fRun = 1.46f + 0.048f * v;
    float fWalk = v <= vc ? fc * (0.76f + 0.24f * v / std::max(vc, 0.1f)) : fc * std::pow(v / std::max(vc, 0.1f), 0.54f);
    float f = lerpf(fWalk, fRun, jog);
    float betaRun = lerpf(lerpf(0.33f, 0.25f, clampf((v - 3.0f) / 3.0f, 0.0f, 1.0f)), 0.38f, dk);
    float brisk = clampf((v - 1.2f) / 1.5f, 0.0f, 1.0f);
    float betaWalk = lerpf(std::max(bc, lerpf(0.57f, 0.52f, dk)), lerpf(0.475f, 0.46f, dk), brisk);
    float beta = lerpf(betaWalk, betaRun, jog);
    float reach = legLen_ * lerpf(lerpf(0.95f, 0.98f, jog), 0.52f, dk) * lerpf(1.0f, 0.72f, std::fabs(dir.x));
    float L = v / std::max(f, 0.3f);
    if (L * beta > reach) L = reach / beta;
    g.cycle = std::max(L, 0.02f);
    g.beta = beta;
    g.run = run;
    g.jog = jog;
    g.lift = 1.0f + 0.90f * run;
    return g;
}

void MotionLibrary::sample(const MotionInput& in, MotionPose& out) const {
    out = MotionPose{};
    if (!ok_) return;
    float gait = clampf(in.gait, 0.0f, 1.0f), duck = clampf(in.duck, 0.0f, 1.0f);
    Vec3 dir{in.dir.x, 0.0f, in.dir.z};
    dir = length(dir) > 1e-4f ? normalize(dir) : Vec3{0, 0, 1};
    const GaitTiming tm = timing(in.speed, duck, dir, in.walkUpTo);
    out.run = tm.run * gait;

    Weighted ws[16];
    int n = gather(in.speed, duck, gait, in.armed, dir, in.walkUpTo, ws);
    float tw = 0.0f, moveW = 0.0f;
    for (int i = 0; i < n; ++i) {
        tw += ws[i].w;
        if (ws[i].c->kind == 0) moveW += ws[i].w;
    }
    if (tw < 1e-6f) return;
    const float ph = frac(in.phase);
    auto bodyPhase = [&](const Clip& c) { return c.kind == 1 ? in.idleTime / c.T : ph; };

    // Body: every joint above the legs, and the hips, at the shared phase.
    QAcc acc[MjCount];
    Vec3 hips{};
    for (int i = 0; i < n; ++i) {
        const Clip& c = *ws[i].c;
        float w = ws[i].w / tw;
        float p = bodyPhase(c);
        for (int j = 0; j < MjCount; ++j) {
            if (isLegJoint(j)) continue;
            Quat q;
            sampleRot(c, p, j, q);
            acc[j].add(q, w);
        }
        hips = hips + sampleVec(c, c.hips, 1, 0, p) * w;
    }

    // Legs: each foot on its own clock, re-timed so every clip's stance lines up with the stance the speed wants
    // (contact at the same moment, toe-off at beta).
    const float beta = clampf(tm.beta, 0.15f, 0.85f);
    const Vec3 across{dir.z, 0.0f, -dir.x}; // perpendicular to travel (left of it when walking forward)
    for (int s = 0; s < 2; ++s) {
        float u = frac(ph - (s == 1 ? 0.0f : 0.5f)); // time since this foot's contact
        bool stance = u < beta;
        Vec3 aMove{}, aOn{}, aOff{}, aIdle{};
        float idleW = 0.0f;
        QAcc legAcc[4];
        for (int i = 0; i < n; ++i) {
            const Clip& c = *ws[i].c;
            float w = ws[i].w / tw;
            float p;
            if (c.kind == 1) {
                p = in.idleTime / c.T;
                aIdle = aIdle + sampleVec(c, c.ankle, 2, s, p) * w;
                idleW += w;
            } else {
                float b = clampf(c.beta(s), 0.1f, 0.9f);
                float on = s == 1 ? 0.0f : c.lOn;
                float ui = stance ? u / beta * b : b + (u - beta) / (1.0f - beta) * (1.0f - b);
                p = on + ui;
                float wm = ws[i].w / moveW;
                aMove = aMove + sampleVec(c, c.ankle, 2, s, p) * wm;
                aOn = aOn + sampleVec(c, c.ankle, 2, s, on) * wm;
                aOff = aOff + sampleVec(c, c.ankle, 2, s, on + b) * wm;
            }
            for (int k = 0; k < 4; ++k) {
                Quat q;
                sampleRot(c, p, kLeg[s][k], q);
                legAcc[k].add(q, w);
            }
        }
        for (int k = 0; k < 4; ++k) acc[kLeg[s][k]] = legAcc[k];

        Vec3 foot = idleW > 1e-6f ? aIdle / idleW : Vec3{};
        float planted = 1.0f, swing = 0.0f;
        if (moveW > 1e-6f) {
            // Along the travel direction the planted foot moves back exactly as far as the body travels while it is
            // down; in swing it follows the capture's path, stretched to the new step length. Across, the capture's
            // placement; up, the capture's heel-and-toe roll, with higher swings when running.
            float on = dot(aOn, dir), off = dot(aOff, dir);
            // Across the travel the foot holds one place while it is down (the capture drifts a little, being
            // walked on curves); the swing takes up the difference.
            float cOn = dot(aOn, across), cOff = dot(aOff, across);
            float cDown = 0.5f * (cOn + cOff);
            float side = dot(aMove, across);
            float E = std::max(0.0f, in.cycle) * beta;
            // Balanced human stance placement: walking centers right under the hips; running shifts subtly back (-8% E)
            // for athletic push-off without over-extending the rear leg into a scissor split.
            float runMid = 0.5f * (on + off) - 0.08f * E * tm.jog * (1.0f - duck);
            float along, up;
            // Realistic ankle lift at toe-off: bounded by actual foot length (~10-12 cm max) so the ball and toes
            // stay planted on the ground during push-off instead of floating on stilts.
            const float pushAmt = lerpf(0.45f, 1.0f, tm.jog) * (1.0f - 0.5f * duck);
            const float heelRise = legLen_ * lerpf(0.065f, 0.125f, clampf((in.speed - 1.5f) / 4.5f, 0.0f, 1.0f)) * pushAmt;
            // Forward/backward direction sign so heel-strike & toe-off pitch match travel direction.
            const float fwdSign = clampf(dir.z * 1.4f, -1.0f, 1.0f);
            float fPitch = 0.0f, fToe = 0.0f;
            const float flatY = restPos_[MjAnkleL].y;
            if (stance) {
                float t = u / beta;
                along = runMid + E * (0.5f - t);
                // Smooth heel-strike settle (0..0.18), flat/midfoot load (0.18..0.52), ball-roll push-off (0.52..1.0).
                float strike = 1.0f - sstep(t / 0.18f);
                float roll = sstep((t - 0.52f) / 0.48f);
                float rise = heelRise * roll;
                up = lerpf(aMove.y, flatY, 0.70f) + rise;
                side = cDown;
                out.heel[s] = rise * moveW / tw;
                // Walk lands heel-first (-16 deg); fast run lands midfoot (-6 deg); backpedalling lands toe-first (+13 deg).
                float strikeAng = lerpf(0.28f, 0.09f, tm.jog) * (1.0f - 0.5f * duck) * std::max(0.0f, fwdSign);
                float backToe = 0.22f * (1.0f - 0.4f * duck) * std::max(0.0f, -fwdSign);
                float pushAng = std::asin(clampf(rise / 0.165f, 0.0f, 0.80f)) * (fwdSign >= 0.0f ? 1.0f : -0.5f);
                fPitch = (-strikeAng + backToe) * strike + pushAng;
                fToe = std::max(0.0f, pushAng) * 0.94f + backToe * 0.5f * strike;
            } else {
                float t = (u - beta) / (1.0f - beta);
                float span = on - off;
                float k = std::fabs(span) > 0.02f ? (dot(aMove, dir) - off) / span : sstep(t);
                float prog = lerpf(k, sstep(t), lerpf(0.45f, 0.80f, tm.jog));
                float alongC = runMid - 0.5f * E + prog * E;
                float baseY = lerpf(aOff.y, flatY, 0.70f) * (1.0f - t) + lerpf(aOn.y, flatY, 0.70f) * t;
                float liftOffBlend = heelRise * (1.0f - sstep(t / 0.30f));

                // Walking swing: clean ground-clearance curve peaking slightly past mid-swing.
                float walkArc = legLen_ * lerpf(0.08f, 0.13f, clampf((in.speed - 0.8f) / 2.0f, 0.0f, 1.0f)) * (1.0f - 0.35f * duck);
                float upW = baseY + walkArc * std::sin(kPi * std::pow(t, 0.82f)) + liftOffBlend;

                // True human running wheel (cycle of motion):
                // 1) Early recovery (t 0..0.38): sharp knee fold lifts heel HIGH behind the hip (butt-kick ~38-46 cm)
                //    while foot trails behind, cutting leg inertia so the hip whips the thigh forward fast.
                // 2) Knee drive (t 0.38..0.85): knee punches forward and foot swings forward to slight overshoot (+6% E).
                // 3) Active paw-back (t 0.85..1.0): foot sweeps DOWN and slightly BACK into touchdown to match ground speed.
                const float spdRun = clampf((in.speed - 2.2f) / 4.2f, 0.0f, 1.0f);
                float buttKick = legLen_ * lerpf(0.24f, 0.48f, spdRun) * (1.0f - 0.60f * duck);
                // Asymmetric height bell peaking early at t ~ 0.35 (heel fold) and staying elevated through knee-drive,
                // then descending smoothly onto the ground at t = 1.
                float kickEnv = std::sin(kPi * std::pow(t, 0.62f));
                float upR = baseY + buttKick * kickEnv + liftOffBlend;
                // Along trajectory: lags behind during heel-fold (-0.16*legLen), whips forward through knee-drive,
                // overshoots slightly around t = 0.84 (+0.07*E), and paws back smoothly to runMid + 0.5*E at t = 1.0.
                float lag = -0.15f * legLen_ * std::sin(kPi * std::min(1.0f, t * 1.45f)) * (1.0f - t) * (0.4f + 0.6f * spdRun);
                float pawBack = 0.075f * E * std::sin(kPi * clampf((t - 0.55f) / 0.45f, 0.0f, 1.0f)) * spdRun;
                float alongR = runMid - 0.5f * E + E * sstep(t) + lag + pawBack;

                along = lerpf(alongC, alongR, tm.jog);
                up = lerpf(upW, upR, tm.jog);
                side += (cDown - cOff) * (1.0f - t) + (cDown - cOn) * t;
                planted = 0.0f;
                swing = std::sin(kPi * t);
                // Foot pitch during swing: strong toe-off plantarflexion trails into heel-fold (+32 deg), then
                // dorsiflexes cleanly as the knee drives forward so the foot prepares for active midfoot/heel contact.
                float leaveAng = std::asin(clampf(heelRise / 0.165f, 0.0f, 0.80f)) * (fwdSign >= 0.0f ? 1.0f : -0.5f);
                float landAng = (-lerpf(0.28f, 0.09f, tm.jog) * std::max(0.0f, fwdSign) + 0.20f * std::max(0.0f, -fwdSign)) *
                                (1.0f - 0.5f * duck);
                float trail = 1.0f - sstep(t / 0.42f);
                float prep = sstep((t - 0.52f) / 0.48f);
                fPitch = (leaveAng + 0.14f * tm.jog * spdRun * std::sin(kPi * std::min(1.0f, t * 1.8f))) * trail + landAng * prep;
                fToe = std::max(0.0f, leaveAng) * 0.45f * trail;
            }
            // Natural human narrow step width: walking tracks ~12 cm apart (±6 cm), running narrows along the midline
            // (~8 cm apart, ±4 cm); crouched widens slightly for stability; strafing preserves clean foot clearance.
            float sideSign = s == 0 ? 1.0f : -1.0f;
            const float fwdTravel = std::fabs(dir.z);
            const float humanHalfW = lerpf(lerpf(0.062f, 0.042f, tm.jog), 0.105f, duck);
            side = lerpf(side, sideSign * humanHalfW, fwdTravel * (0.78f + 0.17f * tm.jog));
            if (std::fabs(dir.x) > 0.35f) {
                float minSep = 0.075f + 0.025f * duck;
                if (side * sideSign < minSep) side = sideSign * minSep;
            }
            Vec3 mv = dir * along + across * side + Vec3{0.0f, up, 0.0f};
            float m = moveW / tw;
            foot = idleW > 1e-6f ? foot + (mv - foot) * m : mv;
            planted = lerpf(1.0f, planted, m);
            swing *= m;
            out.footPitch[s] = fPitch * m;
            out.toeBend[s] = fToe * m;
        }
        out.ankle[s] = foot;
        out.planted[s] = planted;
        out.swing[s] = swing;
    }

    // True human Center-of-Mass (CoM) & pelvic physics:
    // - Walking: inverted pendulum (hips vault UP ~2.2 cm at mid-stance, dip at double support, shift laterally ~2.2 cm).
    // - Running: Spring-Loaded Inverted Pendulum (SLIP) — spring compression dips CoM -5.5 cm at mid-stance,
    //   then powerful push-off launches CoM into a TRUE ballistic flight parabola (+4.5 cm peak when both feet are airborne!).
    // - Pelvic torsion (yaw) + Trendelenburg tilt (roll) + thoracic counter-rotation balance leg angular momentum.
    if (float m = moveW / tw; m > 1e-3f) {
        const float walkW = m * (1.0f - tm.jog) * (1.0f - 0.5f * duck);
        const float runW = m * tm.jog * (1.0f - duck);
        const float fwdAmt = clampf(dir.z, -1.0f, 1.0f);
        if (walkW > 1e-3f) {
            // True human walking CoM: walk tall near standing hip height with brief heel-strike knee yield (-1.2 cm),
            // inverted-pendulum mid-stance vault (+2.4 cm), and natural lateral weight shift over the stance foot.
            float h = std::fmod(ph, 0.5f);
            float hs = h / std::max(0.15f, beta);
            float loadDip = -0.012f * std::sin(kPi * clampf(hs / 0.26f, 0.0f, 1.0f));
            float vault = 0.024f * std::sin(kPi * clampf((hs - 0.10f) / 0.82f, 0.0f, 1.0f));
            float lateral = -std::cos(kTwoPi * (ph - beta * 0.5f)); // shifts toward stance foot (-across = right at ph=beta/2)
            float speedK = clampf(in.speed / 1.6f, 0.3f, 1.0f);
            float tallWalkY = standPos_[MjHips].y - 0.014f + (loadDip + vault) * speedK;
            hips.y = lerpf(hips.y, tallWalkY, walkW * (1.0f - duck));
            hips = hips + across * (0.024f * lateral * walkW * speedK);
        }
        if (runW > 1e-3f) {
            const float spdRun = clampf((in.speed - 2.2f) / 4.2f, 0.0f, 1.0f);
            // Half-cycle phase h in [0, 0.5): [0, beta) = single stance compression, [beta, 0.5) = true ballistic flight!
            float h = std::fmod(ph, 0.5f);
            float comOff = 0.0f;
            if (h < beta) {
                // Spring compression: crosses 0 at touchdown & toe-off, hits lowest trough at mid-stance.
                float s = h / std::max(0.05f, beta);
                comOff = -legLen_ * lerpf(0.045f, 0.068f, spdRun) * std::sin(kPi * s);
            } else {
                // True parabolic flight phase: y(f) = 4 * apex * f * (1 - f), peaking at mid-flight!
                float flightDur = std::max(0.02f, 0.5f - beta);
                float f = (h - beta) / flightDur;
                float apex = legLen_ * lerpf(0.028f, 0.055f, spdRun);
                comOff = 4.0f * apex * f * (1.0f - f);
            }
            float baseRunY = restPos_[MjHips].y - legLen_ * (0.025f + 0.015f * spdRun);
            hips.y = lerpf(hips.y, baseRunY + comOff, runW);
            // Subtle lateral bounce over each stance leg (tighter in running than walking).
            float lat = -std::cos(kTwoPi * (ph - beta * 0.5f));
            hips = hips + across * (0.014f * lat * runW);
        }
        // Pelvic torsion & Trendelenburg hip drop + thoracic counter-rotation:
        // At ph = 0 (right foot forward touchdown), right hip is forward (+yaw); at right mid-stance (ph = beta/2),
        // the unsupported left pelvis drops slightly (-roll about glTF +Z).
        const float twistAmp = lerpf(0.06f, 0.17f, tm.jog) * m * (1.0f - 0.5f * duck) * std::fabs(fwdAmt);
        const float rollAmp = lerpf(0.035f, 0.075f, tm.jog) * m * (1.0f - 0.6f * duck);
        float cPhase = std::cos(kTwoPi * ph);                     // +1 at right touchdown, -1 at left touchdown
        float stancePhase = std::cos(kTwoPi * (ph - beta * 0.5f)); // +1 at right mid-stance, -1 at left mid-stance
        out.pelvisYaw = twistAmp * cPhase * (fwdAmt >= 0.0f ? 1.0f : -0.7f);
        out.pelvisRoll = -rollAmp * stancePhase;
        out.spineYaw = -out.pelvisYaw * 0.85f;
    }
    out.hipsY = hips.y;
    for (int j = 0; j < MjCount; ++j) out.rot[j] = acc[j].get();
    for (int j = 0; j < MjCount; ++j)
        out.pos[j] = parent_[j] < 0 ? hips : out.pos[parent_[j]] + qrotate(out.rot[parent_[j]], rest_[j]);

    // Regulate capture trunk pitch so walking and running stay naturally upright like a human (100STYLE run &
    // crouch clips stoop +15..27 deg forward): target ~2.5 deg upright walking, ~6.0 deg athletic running,
    // ~1.5 deg upright backpedalling, and ~12 deg tactical crouching.
    if (float m = moveW / tw; m > 1e-3f || duck > 1e-3f) {
        const Vec3 tr = out.pos[MjNeck] - out.pos[MjHips];
        const float curPitch = std::atan2(tr.z, std::max(0.05f, tr.y));
        const float fwdAmt = clampf(dir.z, 0.0f, 1.0f);
        const float standTarget = lerpf(0.030f, 0.105f, tm.jog) * (0.35f + 0.65f * fwdAmt); // ~1.7..6.0 deg
        const float targetPitch = lerpf(standTarget, 0.21f, duck);                           // ~12 deg crouched
        const float excess = curPitch - targetPitch;
        if (excess > 0.01f) {
            // Un-tilt pelvis partially and upper spine/neck/shoulders fully so posture stays upright with no swayback.
            const Quat fixHips = qaxisAngle(Vec3{1.0f, 0.0f, 0.0f}, -excess * 0.42f);
            const Quat fixUpper = qaxisAngle(Vec3{1.0f, 0.0f, 0.0f}, -excess * 0.95f);
            out.rot[MjHips] = qmul(fixHips, out.rot[MjHips]);
            for (int j = MjChest; j <= MjWristL; ++j) out.rot[j] = qmul(fixUpper, out.rot[j]);
            for (int j = 0; j < MjCount; ++j)
                out.pos[j] = parent_[j] < 0 ? hips : out.pos[parent_[j]] + qrotate(out.rot[parent_[j]], rest_[j]);
        }
    }
}

MotionLibrary& gameMotion() {
    static MotionLibrary lib;
    return lib;
}

static bool g_mocap = true;
void setMocapEnabled(bool on) { g_mocap = on; }
bool mocapEnabled() { return g_mocap && gameMotion().ok(); }

} // namespace us
