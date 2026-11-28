#include "gltf_model.h"
#include "human.h"
#include "motion.h"

#include <Windows.h>
#include <d3d11.h>
#include <wincodec.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include <atomic>
#include <thread>

namespace us {

struct CMat {
    float m[4][4]{};

    static CMat id() {
        CMat r{};
        r.m[0][0] = r.m[1][1] = r.m[2][2] = r.m[3][3] = 1.0f;
        return r;
    }
};

static CMat cmul(const CMat& a, const CMat& b) {
    CMat r{};
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j] + a.m[i][3] * b.m[3][j];
    return r;
}

static Vec3 cpos(const CMat& m) { return {m.m[0][3], m.m[1][3], m.m[2][3]}; }

static void csetPos(CMat& m, const Vec3& p) {
    m.m[0][3] = p.x;
    m.m[1][3] = p.y;
    m.m[2][3] = p.z;
}

static CMat ctrans(const Vec3& t) {
    CMat m = CMat::id();
    csetPos(m, t);
    return m;
}

static CMat cquat(float x, float y, float z, float w) {
    CMat m = CMat::id();
    m.m[0][0] = 1 - 2 * (y * y + z * z);
    m.m[0][1] = 2 * (x * y - z * w);
    m.m[0][2] = 2 * (x * z + y * w);
    m.m[1][0] = 2 * (x * y + z * w);
    m.m[1][1] = 1 - 2 * (x * x + z * z);
    m.m[1][2] = 2 * (y * z - x * w);
    m.m[2][0] = 2 * (x * z - y * w);
    m.m[2][1] = 2 * (y * z + x * w);
    m.m[2][2] = 1 - 2 * (x * x + y * y);
    return m;
}

static CMat caxis(const Vec3& axis, float ang) {
    Vec3 a = normalize(axis);
    float c = std::cos(ang), s = std::sin(ang), t = 1.0f - c;
    float x = a.x, y = a.y, z = a.z;
    CMat m = CMat::id();
    m.m[0][0] = t * x * x + c;
    m.m[0][1] = t * x * y - s * z;
    m.m[0][2] = t * x * z + s * y;
    m.m[1][0] = t * x * y + s * z;
    m.m[1][1] = t * y * y + c;
    m.m[1][2] = t * y * z - s * x;
    m.m[2][0] = t * x * z - s * y;
    m.m[2][1] = t * y * z + s * x;
    m.m[2][2] = t * z * z + c;
    return m;
}

static CMat cinverseRigid(const CMat& m) {
    CMat r = CMat::id();
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) r.m[i][j] = m.m[j][i];
    Vec3 t = cpos(m);
    r.m[0][3] = -(r.m[0][0] * t.x + r.m[0][1] * t.y + r.m[0][2] * t.z);
    r.m[1][3] = -(r.m[1][0] * t.x + r.m[1][1] * t.y + r.m[1][2] * t.z);
    r.m[2][3] = -(r.m[2][0] * t.x + r.m[2][1] * t.y + r.m[2][2] * t.z);
    return r;
}

// The rotation part of m applied to v, and its transpose applied to v.
static Vec3 rotV(const CMat& m, const Vec3& v) {
    return {m.m[0][0] * v.x + m.m[0][1] * v.y + m.m[0][2] * v.z, m.m[1][0] * v.x + m.m[1][1] * v.y + m.m[1][2] * v.z,
            m.m[2][0] * v.x + m.m[2][1] * v.y + m.m[2][2] * v.z};
}
static Vec3 rotT(const CMat& m, const Vec3& v) {
    return {m.m[0][0] * v.x + m.m[1][0] * v.y + m.m[2][0] * v.z, m.m[0][1] * v.x + m.m[1][1] * v.y + m.m[2][1] * v.z,
            m.m[0][2] * v.x + m.m[1][2] * v.y + m.m[2][2] * v.z};
}

static Mat4 toEngine(const CMat& skinGltf) {
    // Mirror X so the right-handed mesh matches the left-handed renderer, then transpose
    // into the engine's row-vector matrix.
    CMat f = CMat::id();
    f.m[0][0] = -1.0f;
    CMat c = cmul(cmul(f, skinGltf), f);
    Mat4 e = Mat4::identity();
    for (int r = 0; r < 4; ++r)
        for (int col = 0; col < 4; ++col) e.m[r][col] = c.m[col][r];
    return e;
}

static Vec3 toGltf(const Vec3& engine) { return {-engine.x, engine.y, engine.z}; }

struct ModelLibrary::CharacterAsset {
    std::vector<ModelPart> parts;
    std::vector<ModelPart> fpParts; // first-person arms, gloves and sleeves (stock soldiers; same skeleton)
    std::vector<CMat> bind;
    std::vector<CMat> ibm;
    std::vector<std::vector<int>> children;
    int handR = -1, handL = -1;
    int armUR = -1, armLR = -1, armUL = -1, armLL = -1;
    int legUR = -1, legLR = -1, legUL = -1, legLL = -1;
    int ankleR = -1, ankleL = -1;
    int ballR = -1, ballL = -1;
    int pelvis = -1, spine0 = -1, spine = -1, spine2 = -1, spine3 = -1, head = -1;
    int chest = -1; // ragdoll chest joint when it is not spine3 (editable humans: the base of the neck)
    int neck = -1, clavL = -1, clavR = -1;
    std::vector<int> parent; // parent joint per joint (-1 at a root)
    // Motion capture onto this skeleton (prepareMocap): joints in parent-first order, the capture joint driving each
    // bone (-1: it rides on its parent), the rotation that lays the bind-pose bone along the capture's rest-pose
    // bone, and model units per capture metre (leg length ratio).
    std::vector<int> order;
    std::vector<int> moSrc;
    std::vector<Quat> moAlign;
    float moScale = 1.0f;
    bool moOk = false;
    // Finger chains [side 0 = left, 1 = right][thumb, index, middle, ring, pinky][3 segments] (editable humans only)
    // and the axis each finger curls about in the bind pose (bending it toward the palm).
    int finger[2][5][3] = {};
    Vec3 curlAxis[2][5] = {}; // in the hand's bind frame (hand-local)
    float bindCurl[2][5][3] = {}; // radians each finger joint is already curled in the bind pose (relaxed models)
    bool hasFingers = false;
    // Hands (both skeletons, set by setupHands): the hand's own axes in its bind frame - wrist to knuckles, the knuckle
    // line from pinky to index, out of the palm - the wrist-to-knuckle length, and each elbow's hinge axis.
    Vec3 handAlong[2] = {}, handAcross[2] = {}, handPalm[2] = {};
    float handLen[2] = {};
    bool hasHands = false;
    int forearmTwist[2][2] = {{-1, -1}, {-1, -1}}; // [side][near the elbow, near the wrist] (stock soldiers)
    int eyeL = -1, eyeR = -1;
    float trueHeight = 0.0f; // metres, before the scale that fits it to the game's hull
    float modelHeight = 0.0f; // feet to crown in model units
    bool ownViewArms = false; // first person shows this character's own arms (robot or modular elite)
    bool mechanical = false;  // stiff mechanical ragdoll (robots only)
    bool modular = false;     // supports modular parts & camo swapping
    std::vector<std::vector<ID3D11ShaderResourceView*>> camoAlbedos; // [camoIndex][camoGroup]
    int count = 0;
    float scale = 1.0f;
    float foot = 0.0f;
    bool ok = false;
};

// Finger curl axes and the hand's own frame, from the bind pose (finger joints must already be found). The palm faces
// the body's midline in both bind poses (arms hanging, palms in); curl axes and hand axes are kept in the hand's bind
// frame, so they follow the hand however the bind pose orients its bones.
static void setupHands(ModelLibrary::CharacterAsset& ch) {
    ch.hasFingers = ch.hasHands = false;
    for (int side = 0; side < 2; ++side) {
        int hand = side == 0 ? ch.handL : ch.handR;
        if (hand < 0 || hand >= static_cast<int>(ch.bind.size())) return;
        for (int f = 0; f < 5; ++f)
            for (int k = 0; k < 3; ++k)
                if (ch.finger[side][f][k] < 0 || ch.finger[side][f][k] >= static_cast<int>(ch.bind.size())) return;
    }
    auto P = [&](int j) { return cpos(ch.bind[j]); };
    for (int side = 0; side < 2; ++side) {
        int hand = side == 0 ? ch.handL : ch.handR;
        const CMat& hb = ch.bind[hand];
        Vec3 idx = P(ch.finger[side][1][0]), pinky = P(ch.finger[side][4][0]);
        Vec3 mid0 = P(ch.finger[side][2][0]), mid1 = P(ch.finger[side][2][1]);
        Vec3 along = normalize(mid1 - mid0);
        Vec3 across = idx - pinky;
        Vec3 palm = normalize(cross(along, across));
        Vec3 handPos = P(hand);
        if (palm.x * handPos.x > 0.0f) palm = palm * -1.0f;
        Vec3 knuckles = (idx + pinky) * 0.5f;
        Vec3 al = normalize(knuckles - handPos);
        for (int f = 0; f < 5; ++f) {
            Vec3 a = P(ch.finger[side][f][0]), b = P(ch.finger[side][f][1]), c = P(ch.finger[side][f][2]);
            Vec3 axis = cross(normalize(b - a), palm);
            axis = length(axis) > 1e-5f ? normalize(axis) : Vec3{0, 0, 1};
            ch.curlAxis[side][f] = rotT(hb, axis);
            // How far each joint already bends toward the palm in the bind pose (signed about the curl axis): models
            // with relaxed, half-closed hands start there, so a grip curls them less.
            auto bend = [&](const Vec3& from, const Vec3& to) {
                Vec3 u = normalize(from), v = normalize(to);
                return clampf(std::atan2(dot(cross(u, v), axis), dot(u, v)), 0.0f, 1.2f);
            };
            const bool thumb = f == 0;
            ch.bindCurl[side][f][0] = thumb ? 0.0f : bend(al, b - a);
            ch.bindCurl[side][f][1] = thumb ? 0.0f : bend(b - a, c - b);
            ch.bindCurl[side][f][2] = ch.bindCurl[side][f][1];
        }
        Vec3 pa = normalize(palm - al * dot(palm, al));
        Vec3 ac = cross(pa, al);
        if (dot(ac, across) < 0.0f) ac = ac * -1.0f;
        ch.handAlong[side] = rotT(hb, al);
        ch.handAcross[side] = rotT(hb, ac);
        ch.handPalm[side] = rotT(hb, pa);
        ch.handLen[side] = length(knuckles - handPos);
    }
    ch.hasFingers = ch.hasHands = true;
}

// Maps the capture skeleton onto a character's bones by role. Each mapped bone takes its capture joint's rotation
// (from the capture's rest pose), after first being laid along the capture's rest-pose bone, so the bone points the
// way the capture's does whatever the bind pose (A-pose arms, a curved spine); unmapped bones (twist bones, the
// root) ride rigidly on their parent.
static void prepareMocap(ModelLibrary::CharacterAsset& ch) {
    ch.moOk = false;
    const MotionLibrary& ml = gameMotion();
    const int n = ch.count;
    if (!ml.ok() || n <= 0 || static_cast<int>(ch.parent.size()) != n) return;
    const int need[] = {ch.pelvis, ch.spine0, ch.spine, ch.spine2, ch.head,  ch.armUL, ch.armLL, ch.handL, ch.armUR,
                        ch.armLR,  ch.handR,  ch.legUL, ch.legLL, ch.ankleL, ch.legUR, ch.legLR, ch.ankleR};
    for (int j : need)
        if (j < 0 || j >= n) return;
    ch.order.clear();
    std::vector<char> placed(n, 0);
    while (static_cast<int>(ch.order.size()) < n) {
        size_t before = ch.order.size();
        for (int i = 0; i < n; ++i)
            if (!placed[i] && (ch.parent[i] < 0 || placed[ch.parent[i]])) {
                placed[i] = 1;
                ch.order.push_back(i);
            }
        if (ch.order.size() == before) return; // a cycle: not a tree
    }
    ch.moSrc.assign(n, -1);
    ch.moAlign.assign(n, Quat{});
    auto P = [&](int j) { return cpos(ch.bind[j]); };
    // bone, capture joint, the joint the bone points at and the capture joint its capture bone points at
    // (toward = -1: no alignment, the capture rotation applies as it is).
    auto map = [&](int bone, int src, int toward, int towardSrc) {
        if (bone < 0) return;
        ch.moSrc[bone] = src;
        if (toward >= 0 && towardSrc >= 0)
            ch.moAlign[bone] = qfromTo(P(toward) - P(bone), ml.restPos(towardSrc) - ml.restPos(src));
    };
    bool fourSpine = ch.spine3 >= 0 && ch.spine3 != ch.spine2;
    int neck = ch.neck >= 0 ? ch.neck : ch.head;
    // The trunk keeps the model's own posture: the capture's rotations apply relative to the bind pose, without laying
    // the vertebrae along the capture's straight rest spine. (A rigged spine follows the middle of each slice of the
    // body, which a backpack or chest rig pulls back or forward; straightening that chain tipped the whole upper body
    // forward by up to 20 degrees.) Only the limbs are laid along the capture's bones (A-pose arms vs its T-pose).
    (void)neck;
    // Relative to the capture standing still, too: standing, the trunk, neck and head are exactly the model's own
    // (the subject's slight stoop and lowered head are not copied); moving, they lean and turn as the capture does.
    auto trunk = [&](int bone, int src) {
        if (bone < 0) return;
        ch.moSrc[bone] = src;
        ch.moAlign[bone] = qconj(ml.standRot(src));
    };
    trunk(ch.pelvis, MjHips);
    trunk(ch.spine0, MjChest);
    trunk(ch.spine, MjChest2);
    if (fourSpine) {
        trunk(ch.spine2, MjChest3);
        trunk(ch.spine3, MjChest4);
    } else {
        trunk(ch.spine2, MjChest4); // three vertebrae: the top one carries the neck and collars
    }
    if (ch.neck >= 0) trunk(ch.neck, MjNeck);
    trunk(ch.head, MjHead);
    for (int s = 0; s < 2; ++s) {
        bool L = s == 0;
        int clav = L ? ch.clavL : ch.clavR, up = L ? ch.armUL : ch.armUR, lo = L ? ch.armLL : ch.armLR;
        int hand = L ? ch.handL : ch.handR;
        int hip = L ? ch.legUL : ch.legUR, knee = L ? ch.legLL : ch.legLR, ankle = L ? ch.ankleL : ch.ankleR;
        int ball = L ? ch.ballL : ch.ballR;
        if (clav >= 0) map(clav, L ? MjCollarL : MjCollarR, up, L ? MjShoulderL : MjShoulderR);
        map(up, L ? MjShoulderL : MjShoulderR, lo, L ? MjElbowL : MjElbowR);
        map(lo, L ? MjElbowL : MjElbowR, hand, L ? MjWristL : MjWristR);
        map(hand, L ? MjWristL : MjWristR, -1, -1);
        ch.moAlign[hand] = ch.moAlign[lo]; // the hand continues the forearm in both rest poses
        map(hip, L ? MjHipL : MjHipR, knee, L ? MjKneeL : MjKneeR);
        map(knee, L ? MjKneeL : MjKneeR, ankle, L ? MjAnkleL : MjAnkleR);
        if (ball >= 0) {
            map(ankle, L ? MjAnkleL : MjAnkleR, ball, L ? MjToeL : MjToeR);
            map(ball, L ? MjToeL : MjToeR, -1, -1);
            ch.moAlign[ball] = ch.moAlign[ankle];
        } else {
            map(ankle, L ? MjAnkleL : MjAnkleR, -1, -1);
        }
    }
    float legT = 0.5f * (length(P(ch.legLL) - P(ch.legUL)) + length(P(ch.ankleL) - P(ch.legLL)) +
                         length(P(ch.legLR) - P(ch.legUR)) + length(P(ch.ankleR) - P(ch.legLR)));
    ch.moScale = legT / ml.legLength();
    ch.moOk = ch.moScale > 0.05f;
}

namespace {

struct J {
    enum Type { NUL, BOOL, NUM, STR, ARR, OBJ } type = NUL;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<J> a;
    std::vector<std::pair<std::string, J>> o;

    const J* find(const std::string& k) const {
        if (type != OBJ) return nullptr;
        for (const auto& kv : o)
            if (kv.first == k) return &kv.second;
        return nullptr;
    }
    const J& key(const char* k) const {
        static const J nil;
        const J* p = find(k);
        return p ? *p : nil;
    }
    int inum(const char* k, int fallback = -1) const {
        const J* p = find(k);
        return (p && p->type == NUM) ? static_cast<int>(p->n) : fallback;
    }
    const std::string& str(const char* k) const {
        static const std::string empty;
        const J* p = find(k);
        return (p && p->type == STR) ? p->s : empty;
    }
};

struct Parser {
    const char* p = nullptr;
    const char* end = nullptr;

    void skip() {
        while (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) ++p;
    }
    bool parse(J& out) {
        skip();
        if (p >= end) return false;
        char c = *p;
        if (c == '{') return parseObj(out);
        if (c == '[') return parseArr(out);
        if (c == '"') {
            out.type = J::STR;
            return parseStr(out.s);
        }
        if (c == 't' || c == 'f') {
            out.type = J::BOOL;
            if (p + 4 <= end && std::strncmp(p, "true", 4) == 0) {
                out.b = true;
                p += 4;
                return true;
            }
            if (p + 5 <= end && std::strncmp(p, "false", 5) == 0) {
                out.b = false;
                p += 5;
                return true;
            }
            return false;
        }
        if (c == 'n') {
            if (p + 4 <= end && std::strncmp(p, "null", 4) == 0) {
                out.type = J::NUL;
                p += 4;
                return true;
            }
            return false;
        }
        char* e = nullptr;
        out.n = std::strtod(p, &e);
        if (e == p) return false;
        out.type = J::NUM;
        p = e;
        return true;
    }
    bool parseStr(std::string& s) {
        if (p >= end || *p != '"') return false;
        ++p;
        s.clear();
        while (p < end && *p != '"') {
            if (*p == '\\' && p + 1 < end) {
                ++p;
                char e = *p++;
                if (e == 'n') s.push_back('\n');
                else if (e == 't') s.push_back('\t');
                else if (e == 'u') {
                    for (int i = 0; i < 4 && p < end; ++i) ++p;
                } else s.push_back(e);
            } else {
                s.push_back(*p++);
            }
        }
        if (p >= end || *p != '"') return false;
        ++p;
        return true;
    }
    bool parseObj(J& out) {
        out.type = J::OBJ;
        ++p;
        skip();
        if (p < end && *p == '}') {
            ++p;
            return true;
        }
        while (p < end) {
            std::string k;
            if (!parseStr(k)) return false;
            skip();
            if (p >= end || *p != ':') return false;
            ++p;
            J v;
            if (!parse(v)) return false;
            out.o.emplace_back(std::move(k), std::move(v));
            skip();
            if (p < end && *p == ',') {
                ++p;
                skip();
                continue;
            }
            if (p < end && *p == '}') {
                ++p;
                return true;
            }
            return false;
        }
        return false;
    }
    bool parseArr(J& out) {
        out.type = J::ARR;
        ++p;
        skip();
        if (p < end && *p == ']') {
            ++p;
            return true;
        }
        while (p < end) {
            J v;
            if (!parse(v)) return false;
            out.a.push_back(std::move(v));
            skip();
            if (p < end && *p == ',') {
                ++p;
                skip();
                continue;
            }
            if (p < end && *p == ']') {
                ++p;
                return true;
            }
            return false;
        }
        return false;
    }
};

static bool parseJson(const std::string& text, J& out) {
    Parser ps;
    ps.p = text.c_str();
    ps.end = ps.p + text.size();
    if (ps.p + 3 <= ps.end && (unsigned char)ps.p[0] == 0xEF) ps.p += 3;
    return ps.parse(out);
}

static bool readFile(const std::string& path, std::vector<unsigned char>& out) {
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "rb") != 0 || !f) return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0) {
        fclose(f);
        return false;
    }
    out.resize(static_cast<size_t>(n));
    if (n > 0 && fread(out.data(), 1, out.size(), f) != out.size()) {
        fclose(f);
        return false;
    }
    fclose(f);
    return true;
}

static bool readText(const std::string& path, std::string& out) {
    std::vector<unsigned char> b;
    if (!readFile(path, b)) return false;
    out.assign(reinterpret_cast<const char*>(b.data()), b.size());
    return true;
}

static std::string dirOf(const std::string& path) {
    size_t s = path.find_last_of("\\/");
    return s == std::string::npos ? std::string() : path.substr(0, s + 1);
}

static std::string joinPath(const std::string& dir, const std::string& rel) {
    std::string r = rel;
    for (char& c : r)
        if (c == '/') c = '\\';
    if (!dir.empty() && (r.size() < 2 || r[1] != ':')) return dir + r;
    return r;
}

static int compCount(const std::string& t) {
    if (t == "SCALAR") return 1;
    if (t == "VEC2") return 2;
    if (t == "VEC3") return 3;
    if (t == "VEC4") return 4;
    if (t == "MAT4") return 16;
    return 0;
}

static int compSize(int componentType) {
    switch (componentType) {
    case 5120:
    case 5121: return 1;
    case 5122:
    case 5123: return 2;
    case 5125:
    case 5126: return 4;
    default: return 0;
    }
}

struct GltfBin {
    J root;
    std::vector<std::vector<unsigned char>> buffers;
    std::string dir;

    const unsigned char* view(int accessor, size_t& stride, size_t& offset, int& count, int& ctype, int& ncomp, bool& normalized) const {
        count = 0;
        if (accessor < 0) return nullptr;
        const J& accs = root.key("accessors");
        if (accessor >= static_cast<int>(accs.a.size())) return nullptr;
        const J& acc = accs.a[accessor];
        int bv = acc.inum("bufferView", -1);
        if (bv < 0) return nullptr;
        const J& views = root.key("bufferViews");
        if (bv >= static_cast<int>(views.a.size())) return nullptr;
        const J& view = views.a[bv];
        int buf = view.inum("buffer", 0);
        if (buf < 0 || buf >= static_cast<int>(buffers.size())) return nullptr;
        count = acc.inum("count", 0);
        ctype = acc.inum("componentType", 0);
        ncomp = compCount(acc.str("type"));
        normalized = acc.key("normalized").b;
        int cs = compSize(ctype);
        if (cs == 0 || ncomp == 0 || count < 0) return nullptr;
        size_t tight = static_cast<size_t>(cs * ncomp);
        stride = static_cast<size_t>(view.inum("byteStride", static_cast<int>(tight)));
        if (stride < tight) stride = tight;
        offset = static_cast<size_t>(view.inum("byteOffset", 0)) + static_cast<size_t>(std::max(0, acc.inum("byteOffset", 0)));
        if (offset + stride * static_cast<size_t>(std::max(count - 1, 0)) + tight > buffers[buf].size()) return nullptr;
        return buffers[buf].data();
    }

    int bufferIndex(int accessor) const {
        const J& accs = root.key("accessors");
        if (accessor < 0 || accessor >= static_cast<int>(accs.a.size())) return 0;
        int bv = accs.a[accessor].inum("bufferView", -1);
        const J& views = root.key("bufferViews");
        if (bv < 0 || bv >= static_cast<int>(views.a.size())) return 0;
        return views.a[bv].inum("buffer", 0);
    }
};

static float readComp(const unsigned char* p, int ctype, bool normalized) {
    switch (ctype) {
    case 5126: {
        float f;
        std::memcpy(&f, p, 4);
        return f;
    }
    case 5121: return normalized ? p[0] / 255.0f : static_cast<float>(p[0]);
    case 5120: return normalized ? static_cast<int8_t>(p[0]) / 127.0f : static_cast<float>(static_cast<int8_t>(p[0]));
    case 5123: {
        uint16_t v;
        std::memcpy(&v, p, 2);
        return normalized ? v / 65535.0f : static_cast<float>(v);
    }
    case 5125: {
        uint32_t v;
        std::memcpy(&v, p, 4);
        return static_cast<float>(v);
    }
    default: return 0.0f;
    }
}

static bool readVec(const GltfBin& bin, int accessor, int want, std::vector<float>& out) {
    size_t stride = 0, offset = 0;
    int count = 0, ctype = 0, ncomp = 0;
    bool norm = false;
    const unsigned char* base = bin.view(accessor, stride, offset, count, ctype, ncomp, norm);
    if (!base || ncomp < want) return false;
    int buf = bin.bufferIndex(accessor);
    int cs = compSize(ctype);
    out.resize(static_cast<size_t>(count) * want);
    for (int i = 0; i < count; ++i) {
        const unsigned char* e = bin.buffers[buf].data() + offset + stride * static_cast<size_t>(i);
        for (int c = 0; c < want; ++c) out[static_cast<size_t>(i) * want + c] = readComp(e + cs * c, ctype, norm);
    }
    return true;
}

static bool readIndices(const GltfBin& bin, int accessor, std::vector<uint32_t>& out) {
    size_t stride = 0, offset = 0;
    int count = 0, ctype = 0, ncomp = 0;
    bool norm = false;
    const unsigned char* base = bin.view(accessor, stride, offset, count, ctype, ncomp, norm);
    if (!base || ncomp < 1) return false;
    int buf = bin.bufferIndex(accessor);
    int cs = compSize(ctype);
    out.resize(count);
    for (int i = 0; i < count; ++i) {
        const unsigned char* e = bin.buffers[buf].data() + offset + stride * static_cast<size_t>(i);
        out[i] = static_cast<uint32_t>(readComp(e, ctype, false));
    }
    return true;
}

static CMat trs(const J& node) {
    const J* t = node.find("translation");
    const J* r = node.find("rotation");
    const J* s = node.find("scale");
    float tx = 0, ty = 0, tz = 0, qx = 0, qy = 0, qz = 0, qw = 1, sx = 1, sy = 1, sz = 1;
    if (t && t->a.size() >= 3) {
        tx = static_cast<float>(t->a[0].n);
        ty = static_cast<float>(t->a[1].n);
        tz = static_cast<float>(t->a[2].n);
    }
    if (r && r->a.size() >= 4) {
        qx = static_cast<float>(r->a[0].n);
        qy = static_cast<float>(r->a[1].n);
        qz = static_cast<float>(r->a[2].n);
        qw = static_cast<float>(r->a[3].n);
    }
    if (s && s->a.size() >= 3) {
        sx = static_cast<float>(s->a[0].n);
        sy = static_cast<float>(s->a[1].n);
        sz = static_cast<float>(s->a[2].n);
    }
    CMat m = cquat(qx, qy, qz, qw);
    for (int row = 0; row < 3; ++row) {
        m.m[row][0] *= sx;
        m.m[row][1] *= sy;
        m.m[row][2] *= sz;
    }
    m.m[0][3] = tx;
    m.m[1][3] = ty;
    m.m[2][3] = tz;
    return m;
}

static void nodeWorlds(const J& root, std::vector<CMat>& worlds) {
    const J& nodes = root.key("nodes");
    int n = static_cast<int>(nodes.a.size());
    worlds.assign(n, CMat::id());
    std::vector<int> parent(n, -1);
    for (int i = 0; i < n; ++i) {
        const J* ch = nodes.a[i].find("children");
        if (!ch) continue;
        for (const J& c : ch->a) parent[static_cast<int>(c.n)] = i;
    }
    std::vector<char> done(n, 0);
    for (int i = 0; i < n; ++i) {
        int guard = 0;
        int stack[128];
        int sp = 0;
        int cur = i;
        while (cur >= 0 && !done[cur] && guard++ < n && sp < 128) {
            stack[sp++] = cur;
            cur = parent[cur];
        }
        while (sp > 0) {
            int k = stack[--sp];
            if (done[k]) continue;
            CMat local = trs(nodes.a[k]);
            int p = parent[k];
            worlds[k] = (p >= 0 && done[p]) ? cmul(worlds[p], local) : local;
            done[k] = 1;
        }
    }
}

struct StaticVert {
    float px, py, pz;
    float nx, ny, nz;
    float u, v;
    float r, g, b, a;
};

// A decoded texture image (RGBA8), at most 1024 on its longest side.
struct DecodedImage {
    UINT w = 0, h = 0;
    std::vector<unsigned char> px;
    std::vector<std::vector<unsigned char>> mips; // levels 1.. (box filtered), when built ahead of upload
};

// The box-filtered mip chain below level 0.
static void buildMips(DecodedImage& img) {
    img.mips.clear();
    UINT pw = img.w, ph = img.h;
    const std::vector<unsigned char>* prev = &img.px;
    while (pw > 1 || ph > 1) {
        UINT nw = std::max(1u, pw / 2), nh = std::max(1u, ph / 2);
        std::vector<unsigned char> cur(static_cast<size_t>(nw) * nh * 4);
        for (UINT y = 0; y < nh; ++y) {
            UINT y0 = std::min(ph - 1, y * 2), y1 = std::min(ph - 1, y * 2 + 1);
            for (UINT x = 0; x < nw; ++x) {
                UINT x0 = std::min(pw - 1, x * 2), x1 = std::min(pw - 1, x * 2 + 1);
                for (int c = 0; c < 4; ++c) {
                    unsigned sum = (*prev)[(static_cast<size_t>(y0) * pw + x0) * 4 + c] + (*prev)[(static_cast<size_t>(y0) * pw + x1) * 4 + c] +
                                   (*prev)[(static_cast<size_t>(y1) * pw + x0) * 4 + c] + (*prev)[(static_cast<size_t>(y1) * pw + x1) * 4 + c];
                    cur[(static_cast<size_t>(y) * nw + x) * 4 + c] = static_cast<unsigned char>((sum + 2) / 4);
                }
            }
        }
        img.mips.push_back(std::move(cur));
        prev = &img.mips.back();
        pw = nw;
        ph = nh;
    }
}

static bool decodeImage(IWICImagingFactory* wic, const std::string& path, DecodedImage& out, UINT kMax = 1024) {
    if (!wic) return false;
    std::wstring wpath;
    int n = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
    if (n <= 0) return false;
    wpath.resize(n - 1);
    MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, wpath.data(), n);
    IWICBitmapDecoder* dec = nullptr;
    if (FAILED(wic->CreateDecoderFromFilename(wpath.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &dec)))
        return false;
    IWICBitmapFrameDecode* frame = nullptr;
    dec->GetFrame(0, &frame);
    IWICFormatConverter* conv = nullptr;
    wic->CreateFormatConverter(&conv);
    if (!frame || !conv ||
        FAILED(conv->Initialize(frame, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        if (conv) conv->Release();
        if (frame) frame->Release();
        dec->Release();
        return false;
    }
    UINT w = 0, h = 0;
    conv->GetSize(&w, &h);
    IWICBitmapSource* src = conv;
    IWICBitmapScaler* scaler = nullptr;
    if (w > kMax || h > kMax) {
        float s = static_cast<float>(kMax) / static_cast<float>(std::max(w, h));
        UINT nw = std::max(1u, static_cast<UINT>(w * s));
        UINT nh = std::max(1u, static_cast<UINT>(h * s));
        if (SUCCEEDED(wic->CreateBitmapScaler(&scaler)) && SUCCEEDED(scaler->Initialize(conv, nw, nh, WICBitmapInterpolationModeFant))) {
            src = scaler;
            w = nw;
            h = nh;
        }
    }
    // The scaler may hand back its own pixel order for some sources: convert again so the bytes are RGBA.
    IWICFormatConverter* conv2 = nullptr;
    WICPixelFormatGUID outFmt{};
    if (src == scaler && SUCCEEDED(src->GetPixelFormat(&outFmt)) && outFmt != GUID_WICPixelFormat32bppRGBA &&
        SUCCEEDED(wic->CreateFormatConverter(&conv2)) &&
        SUCCEEDED(conv2->Initialize(src, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0,
                                    WICBitmapPaletteTypeCustom))) {
        src = conv2;
        OutputDebugStringA("Vectorpoint textures: scaler output was not RGBA, converted\n");
    }
    out.w = w;
    out.h = h;
    out.px.resize(static_cast<size_t>(w) * h * 4);
    bool ok = SUCCEEDED(src->CopyPixels(nullptr, w * 4, static_cast<UINT>(out.px.size()), out.px.data()));
    if (conv2) conv2->Release();
    if (scaler) scaler->Release();
    conv->Release();
    frame->Release();
    dec->Release();
    return ok;
}

// Uploads with a full mip chain (box filtered), so textures stay smooth instead of shimmering at a distance.
static ID3D11ShaderResourceView* uploadImage(ID3D11Device* device, const DecodedImage& img) {
    if (!device || img.w == 0 || img.h == 0) return nullptr;
    std::vector<std::vector<unsigned char>> levels;
    std::vector<std::pair<UINT, UINT>> sizes;
    levels.push_back(img.px);
    sizes.push_back({img.w, img.h});
    if (!img.mips.empty()) { // built on a worker thread
        for (const auto& m : img.mips) {
            levels.push_back(m);
            sizes.push_back({std::max(1u, sizes.back().first / 2), std::max(1u, sizes.back().second / 2)});
        }
    }
    while (sizes.back().first > 1 || sizes.back().second > 1) {
        UINT pw = sizes.back().first, ph = sizes.back().second;
        UINT nw = std::max(1u, pw / 2), nh = std::max(1u, ph / 2);
        const std::vector<unsigned char>& prev = levels.back();
        std::vector<unsigned char> cur(static_cast<size_t>(nw) * nh * 4);
        for (UINT y = 0; y < nh; ++y) {
            UINT y0 = std::min(ph - 1, y * 2), y1 = std::min(ph - 1, y * 2 + 1);
            for (UINT x = 0; x < nw; ++x) {
                UINT x0 = std::min(pw - 1, x * 2), x1 = std::min(pw - 1, x * 2 + 1);
                for (int c = 0; c < 4; ++c) {
                    unsigned sum = prev[(static_cast<size_t>(y0) * pw + x0) * 4 + c] + prev[(static_cast<size_t>(y0) * pw + x1) * 4 + c] +
                                   prev[(static_cast<size_t>(y1) * pw + x0) * 4 + c] + prev[(static_cast<size_t>(y1) * pw + x1) * 4 + c];
                    cur[(static_cast<size_t>(y) * nw + x) * 4 + c] = static_cast<unsigned char>((sum + 2) / 4);
                }
            }
        }
        levels.push_back(std::move(cur));
        sizes.push_back({nw, nh});
    }
    D3D11_TEXTURE2D_DESC td{};
    td.Width = img.w;
    td.Height = img.h;
    td.MipLevels = static_cast<UINT>(levels.size());
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    std::vector<D3D11_SUBRESOURCE_DATA> sd(levels.size());
    for (size_t i = 0; i < levels.size(); ++i) {
        sd[i].pSysMem = levels[i].data();
        sd[i].SysMemPitch = sizes[i].first * 4;
    }
    ID3D11Texture2D* tex = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    if (SUCCEEDED(device->CreateTexture2D(&td, sd.data(), &tex))) {
        device->CreateShaderResourceView(tex, nullptr, &srv);
        tex->Release();
    }
    return srv;
}

static void boxBlurRgba(std::vector<uint8_t>& px, int w, int h, int radius) {
    if (radius <= 0 || w <= 1 || h <= 1 || px.size() < static_cast<size_t>(w) * h * 4) return;
    std::vector<uint8_t> tmp(px.size());
    const int rad = std::min(radius, std::max(1, std::min(w, h) / 4));
    const int span = rad * 2 + 1;
    // 3-pass separable sliding-window box blur approximates a true Gaussian cleanly in O(W*H).
    for (int pass = 0; pass < 3; ++pass) {
        // Horizontal
        for (int y = 0; y < h; ++y) {
            const uint8_t* src = &px[static_cast<size_t>(y) * w * 4];
            uint8_t* dst = &tmp[static_cast<size_t>(y) * w * 4];
            int acc[4] = {0, 0, 0, 0};
            for (int dx = -rad; dx <= rad; ++dx) {
                int sx = std::clamp(dx, 0, w - 1) * 4;
                for (int c = 0; c < 4; ++c) acc[c] += src[sx + c];
            }
            for (int x = 0; x < w; ++x) {
                for (int c = 0; c < 4; ++c) dst[x * 4 + c] = static_cast<uint8_t>(acc[c] / span);
                int remX = std::clamp(x - rad, 0, w - 1) * 4;
                int addX = std::clamp(x + rad + 1, 0, w - 1) * 4;
                for (int c = 0; c < 4; ++c) acc[c] += src[addX + c] - src[remX + c];
            }
        }
        // Vertical
        for (int x = 0; x < w; ++x) {
            int acc[4] = {0, 0, 0, 0};
            for (int dy = -rad; dy <= rad; ++dy) {
                int sy = std::clamp(dy, 0, h - 1);
                const uint8_t* p = &tmp[(static_cast<size_t>(sy) * w + x) * 4];
                for (int c = 0; c < 4; ++c) acc[c] += p[c];
            }
            for (int y = 0; y < h; ++y) {
                uint8_t* d = &px[(static_cast<size_t>(y) * w + x) * 4];
                for (int c = 0; c < 4; ++c) d[c] = static_cast<uint8_t>(acc[c] / span);
                int remY = std::clamp(y - rad, 0, h - 1);
                int addY = std::clamp(y + rad + 1, 0, h - 1);
                const uint8_t* pr = &tmp[(static_cast<size_t>(remY) * w + x) * 4];
                const uint8_t* pa = &tmp[(static_cast<size_t>(addY) * w + x) * 4];
                for (int c = 0; c < 4; ++c) acc[c] += pa[c] - pr[c];
            }
        }
    }
}

bool loadImageFileImpl(ID3D11Device* device, const std::string& path, unsigned maxDim, unsigned thumbMax, LoadedImage& out,
                       int blurRadius = 0) {
    out = LoadedImage{};
    // COM for WIC on this thread (the model loader releases its own when it finishes).
    const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IWICImagingFactory* wic = nullptr;
    bool ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) && wic;
    DecodedImage img;
    if (ok) ok = decodeImage(wic, path, img, maxDim);
    DecodedImage thumbImg; // ("small" is a macro in the Windows headers)
    if (ok && thumbMax > 0) ok = decodeImage(wic, path, thumbImg, thumbMax);
    if (wic) wic->Release();
    if (SUCCEEDED(co)) CoUninitialize();
    if (!ok || img.w == 0) return false;
    if (blurRadius > 0) boxBlurRgba(img.px, static_cast<int>(img.w), static_cast<int>(img.h), blurRadius);
    for (size_t i = 3; i < img.px.size(); i += 4)
        if (img.px[i] < 250) {
            out.alpha = true;
            break;
        }
    out.srv = uploadImage(device, img);
    out.w = img.w;
    out.h = img.h;
    out.thumb = std::move(thumbImg.px);
    out.tw = thumbImg.w;
    out.th = thumbImg.h;
    return out.srv != nullptr;
}

static bool isDds(const std::string& p) {
    return p.size() > 4 && (p.compare(p.size() - 4, 4, ".dds") == 0 || p.compare(p.size() - 4, 4, ".DDS") == 0);
}

ID3D11ShaderResourceView* loadDdsTexture(ID3D11Device* dev, const std::string& path) {
    if (!dev) return nullptr;
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "rb") != 0 || !f) return nullptr;
    std::vector<uint8_t> data;
    std::fseek(f, 0, SEEK_END);
    const long size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (size > 128) {
        data.resize(static_cast<size_t>(size));
        if (std::fread(data.data(), 1, data.size(), f) != data.size()) data.clear();
    }
    std::fclose(f);
    if (data.size() < 128 || std::memcmp(data.data(), "DDS ", 4) != 0) return nullptr;
    uint32_t hdr[31];
    std::memcpy(hdr, data.data() + 4, sizeof(hdr));
    const int h = static_cast<int>(hdr[2]), w = static_cast<int>(hdr[3]);
    const int mips = std::max(1, static_cast<int>(hdr[6]));
    const char* cc = reinterpret_cast<const char*>(&hdr[20]);
    DXGI_FORMAT fmt;
    int blockBytes;
    if (std::memcmp(cc, "DXT1", 4) == 0) fmt = DXGI_FORMAT_BC1_UNORM, blockBytes = 8;
    else if (std::memcmp(cc, "DXT5", 4) == 0) fmt = DXGI_FORMAT_BC3_UNORM, blockBytes = 16;
    else if (std::memcmp(cc, "ATI2", 4) == 0 || std::memcmp(cc, "BC5U", 4) == 0) fmt = DXGI_FORMAT_BC5_UNORM, blockBytes = 16;
    else if (std::memcmp(cc, "ATI1", 4) == 0 || std::memcmp(cc, "BC4U", 4) == 0) fmt = DXGI_FORMAT_BC4_UNORM, blockBytes = 8;
    else return nullptr;
    if (w < 4 || h < 4 || w > 16384 || h > 16384 || (w & 3) || (h & 3) || mips > 15) return nullptr;
    std::vector<D3D11_SUBRESOURCE_DATA> init(mips);
    size_t off = 128;
    for (int m = 0; m < mips; ++m) {
        const int mw = std::max(1, w >> m), mh = std::max(1, h >> m);
        const size_t pitch = static_cast<size_t>(std::max(1, (mw + 3) / 4)) * blockBytes;
        const size_t bytes = pitch * std::max(1, (mh + 3) / 4);
        if (off + bytes > data.size()) return nullptr;
        init[m].pSysMem = data.data() + off;
        init[m].SysMemPitch = static_cast<UINT>(pitch);
        off += bytes;
    }
    D3D11_TEXTURE2D_DESC td{};
    td.Width = w;
    td.Height = h;
    td.MipLevels = mips;
    td.ArraySize = 1;
    td.Format = fmt;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture2D* tex = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    if (SUCCEEDED(dev->CreateTexture2D(&td, init.data(), &tex))) {
        dev->CreateShaderResourceView(tex, nullptr, &srv);
        tex->Release();
    }
    return srv;
}

struct Gpu {
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    IWICImagingFactory* wic = nullptr;
    std::unordered_map<std::string, ID3D11ShaderResourceView*> cache;
    std::unordered_map<std::string, ID3D11ShaderResourceView*>* shared = nullptr; // outlives this load (holds its own refs)
    std::unordered_map<std::string, DecodedImage> decoded; // decoded ahead of time on worker threads
    ID3D11ShaderResourceView* white = nullptr;
    unsigned maxDim = 1024; // larger images are scaled down to this on load

    ID3D11ShaderResourceView* texture(const std::string& path) {
        auto& store = shared ? *shared : cache;
        auto it = store.find(path);
        if (it != store.end()) return it->second;
        ID3D11ShaderResourceView* srv = loadTexture(path);
        if (!srv && white) {
            white->AddRef();
            srv = white;
        }
        store[path] = srv;
        return srv;
    }

    // Decodes images on all cores (each worker with its own WIC factory); loadTexture then only uploads.
    void prefetch(std::vector<std::string> paths, const LoadProgressFn& progress = {}) {
        // Compressed (DDS) files are uploaded as they are; so are textures a shared cache already holds.
        paths.erase(std::remove_if(paths.begin(), paths.end(), [&](const std::string& p) { return isDds(p) || (shared && shared->count(p)); }),
                    paths.end());
        if (paths.empty()) return;
        std::vector<DecodedImage> results(paths.size());
        std::vector<char> ok(paths.size(), 0);
        std::atomic<size_t> next{0};
        std::atomic<size_t> done{0};
        unsigned workers = std::max(1u, std::min(8u, std::thread::hardware_concurrency()));
        std::vector<std::thread> pool;
        for (unsigned t = 0; t < workers; ++t) {
            pool.emplace_back([&] {
                HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                IWICImagingFactory* f = nullptr;
                CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
                for (size_t i = next++; i < paths.size(); i = next++) {
                    ok[i] = decodeImage(f, paths[i], results[i], maxDim) ? 1 : 0;
                    if (ok[i]) buildMips(results[i]);
                    done.fetch_add(1, std::memory_order_relaxed);
                }
                if (f) f->Release();
                if (SUCCEEDED(co)) CoUninitialize();
            });
        }
        if (progress) {
            while (true) {
                const size_t d = done.load(std::memory_order_relaxed);
                char buf[96];
                std::snprintf(buf, sizeof(buf), "Decoding map textures (%zu / %zu)...", d, paths.size());
                progress(static_cast<float>(d) / static_cast<float>(paths.size()), buf);
                if (d >= paths.size()) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(16));
            }
        }
        for (std::thread& th : pool) th.join();
        for (size_t i = 0; i < paths.size(); ++i)
            if (ok[i]) decoded[paths[i]] = std::move(results[i]);
    }

    ID3D11ShaderResourceView* loadTexture(const std::string& path) {
        if (!device) return nullptr;
        if (isDds(path)) return loadDdsTexture(device, path);
        DecodedImage img;
        auto it = decoded.find(path);
        if (it != decoded.end()) {
            img = std::move(it->second);
            decoded.erase(it);
        } else if (!decodeImage(wic, path, img, maxDim)) {
            return nullptr;
        }
        return uploadImage(device, img);
    }

    bool mesh(const std::vector<StaticVert>& v, const std::vector<uint32_t>& idx, ModelPart& part) {
        if (v.empty() || idx.empty() || !device) return false;
        D3D11_BUFFER_DESC bd{};
        bd.Usage = D3D11_USAGE_IMMUTABLE;
        bd.ByteWidth = static_cast<UINT>(v.size() * sizeof(StaticVert));
        bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        D3D11_SUBRESOURCE_DATA sd{};
        sd.pSysMem = v.data();
        if (FAILED(device->CreateBuffer(&bd, &sd, &part.vb))) return false;
        bd.ByteWidth = static_cast<UINT>(idx.size() * sizeof(uint32_t));
        bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
        sd.pSysMem = idx.data();
        if (FAILED(device->CreateBuffer(&bd, &sd, &part.ib))) return false;
        part.indexCount = static_cast<uint32_t>(idx.size());
        part.stride = sizeof(StaticVert);
        part.skinned = false;
        return true;
    }

    bool skinMesh(const std::vector<float>& pos, const std::vector<float>& nrm, const std::vector<float>& uv,
                  const std::vector<float>& joints, const std::vector<float>& weights, const std::vector<uint32_t>& idx,
                  ModelPart& part) {
        struct SV {
            float px, py, pz, nx, ny, nz, u, v;
            uint8_t j0, j1, j2, j3;
            float w0, w1, w2, w3;
        };
        static_assert(sizeof(SV) == 52, "skinned vertex layout must match the shader input");
        int count = static_cast<int>(pos.size() / 3);
        if (count <= 0 || idx.empty()) return false;
        std::vector<SV> v(count);
        for (int i = 0; i < count; ++i) {
            SV& s = v[i];
            s.px = -pos[i * 3 + 0];
            s.py = pos[i * 3 + 1];
            s.pz = pos[i * 3 + 2];
            s.nx = nrm.size() >= pos.size() ? -nrm[i * 3 + 0] : 0.0f;
            s.ny = nrm.size() >= pos.size() ? nrm[i * 3 + 1] : 1.0f;
            s.nz = nrm.size() >= pos.size() ? nrm[i * 3 + 2] : 0.0f;
            s.u = uv.size() >= static_cast<size_t>(count * 2) ? uv[i * 2] : 0.0f;
            s.v = uv.size() >= static_cast<size_t>(count * 2) ? uv[i * 2 + 1] : 0.0f;
            float jn[4] = {0, 0, 0, 0};
            float w[4] = {1, 0, 0, 0};
            if (joints.size() >= static_cast<size_t>(count * 4)) {
                for (int k = 0; k < 4; ++k) jn[k] = joints[i * 4 + k];
            }
            if (weights.size() >= static_cast<size_t>(count * 4)) {
                for (int k = 0; k < 4; ++k) w[k] = weights[i * 4 + k];
            }
            float sum = w[0] + w[1] + w[2] + w[3];
            if (sum < 1e-5f) {
                w[0] = 1;
                w[1] = w[2] = w[3] = 0;
            } else {
                for (float& c : w) c /= sum;
            }
            auto ji = [&](float f) {
                int j = static_cast<int>(f + 0.5f);
                return static_cast<uint8_t>(std::clamp(j, 0, kMaxSkinBones - 1));
            };
            s.j0 = ji(jn[0]);
            s.j1 = ji(jn[1]);
            s.j2 = ji(jn[2]);
            s.j3 = ji(jn[3]);
            s.w0 = w[0];
            s.w1 = w[1];
            s.w2 = w[2];
            s.w3 = w[3];
        }
        D3D11_BUFFER_DESC bd{};
        bd.Usage = D3D11_USAGE_IMMUTABLE;
        bd.ByteWidth = static_cast<UINT>(v.size() * sizeof(SV));
        bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        D3D11_SUBRESOURCE_DATA sd{};
        sd.pSysMem = v.data();
        if (FAILED(device->CreateBuffer(&bd, &sd, &part.vb))) return false;
        bd.ByteWidth = static_cast<UINT>(idx.size() * sizeof(uint32_t));
        bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
        sd.pSysMem = idx.data();
        if (FAILED(device->CreateBuffer(&bd, &sd, &part.ib))) return false;
        part.indexCount = static_cast<uint32_t>(idx.size());
        part.stride = sizeof(SV);
        part.skinned = true;
        return true;
    }
};

static std::string modelsRoot() {
    auto isDir = [](const std::string& p) {
        DWORD a = GetFileAttributesA(p.c_str());
        return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
    };
    if (isDir("models\\characters")) return "models\\";
    char exe[MAX_PATH];
    DWORD n = GetModuleFileNameA(nullptr, exe, MAX_PATH);
    std::string dir = n ? std::string(exe, exe + n) : std::string();
    size_t s = dir.find_last_of("\\/");
    if (s != std::string::npos) dir.resize(s);
    if (isDir(dir + "\\..\\models\\characters")) return dir + "\\..\\models\\";
    if (isDir(dir + "\\models\\characters")) return dir + "\\models\\";
    return "models\\";
}

static bool contains(const std::string& s, const char* n) { return s.find(n) != std::string::npos; }

// Where the character glTFs are, relative to the models folder: the game's own rigged soldiers (tools\charbuild.cpp
// builds them from the models in characters\NN_Name).
static std::string characterDir(const std::string&) { return "characters\\soldiers\\"; }

// Character textures keep up to 2048 px (one atlas covers the whole body, and the hands are seen close up in first
// person), and so do weapons (one 2048 atlas per Cyrex gun, seen right in front of the eye); props stay at the
// loader's default.
static constexpr unsigned kCharacterTexMax = 2048;
static constexpr unsigned kWeaponTexMax = 2048;

static int materialBaseTex(const J& root, int matIndex) {
    const J& mats = root.key("materials");
    if (matIndex < 0 || matIndex >= static_cast<int>(mats.a.size())) return -1;
    const J& pbr = mats.a[matIndex].key("pbrMetallicRoughness");
    const J* tex = pbr.find("baseColorTexture");
    if (!tex) return -1;
    return tex->inum("index", -1);
}

// The material's base colour factor, as an sRGB multiplier for the albedo (glTF stores it linear). Character exports
// carry the tint the original material put on a grey texture this way - e.g. the colour of a jacket sleeve.
static void materialTint(const J& root, int matIndex, float out[3]) {
    out[0] = out[1] = out[2] = 1.0f;
    const J& mats = root.key("materials");
    if (matIndex < 0 || matIndex >= static_cast<int>(mats.a.size())) return;
    const J& f = mats.a[matIndex].key("pbrMetallicRoughness").key("baseColorFactor");
    if (f.type != J::ARR || f.a.size() < 3) return;
    for (int c = 0; c < 3; ++c)
        if (f.a[c].type == J::NUM) out[c] = std::pow(std::clamp(static_cast<float>(f.a[c].n), 0.0f, 1.0f), 1.0f / 2.2f);
}

static std::string materialAlphaMode(const J& root, int matIndex) {
    const J& mats = root.key("materials");
    if (matIndex < 0 || matIndex >= static_cast<int>(mats.a.size())) return "OPAQUE";
    return mats.a[matIndex].str("alphaMode");
}

static bool materialAlpha(const J& root, int matIndex) {
    const J& mats = root.key("materials");
    if (matIndex < 0 || matIndex >= static_cast<int>(mats.a.size())) return false;
    const std::string& mode = mats.a[matIndex].str("alphaMode");
    return mode == "BLEND" || mode == "MASK";
}

// Weapon finishes (tools/wpnbuild.cpp): material extras {"finish": false} keep their own look under a loadout finish;
// "finishRef" is the texture's typical luminance on the model.
static void materialFinish(const J& root, int matIndex, bool& keep, float& ref, float& refPaint) {
    const J& mats = root.key("materials");
    if (matIndex < 0 || matIndex >= static_cast<int>(mats.a.size())) return;
    const J& ex = mats.a[matIndex].key("extras");
    const J& f = ex.key("finish");
    if (f.type == J::BOOL) keep = !f.b;
    const J& r = ex.key("finishRef");
    if (r.type == J::NUM && r.n > 0.01) ref = static_cast<float>(r.n);
    const J& rp = ex.key("finishRefPaint");
    refPaint = (rp.type == J::NUM && rp.n > 0.01) ? static_cast<float>(rp.n) : ref;
}

static std::string materialName(const J& root, int matIndex) {
    const J& mats = root.key("materials");
    if (matIndex < 0 || matIndex >= static_cast<int>(mats.a.size())) return {};
    return mats.a[matIndex].str("name");
}

static ID3D11ShaderResourceView* albedoFor(Gpu& gpu, const GltfBin& bin, int texIndex) {
    if (texIndex < 0) return gpu.white;
    const J& textures = bin.root.key("textures");
    if (texIndex >= static_cast<int>(textures.a.size())) return gpu.white;
    int src = textures.a[texIndex].inum("source", -1);
    const J& images = bin.root.key("images");
    if (src < 0 || src >= static_cast<int>(images.a.size())) return gpu.white;
    const std::string& uri = images.a[src].str("uri");
    if (uri.empty()) return gpu.white;
    return gpu.texture(joinPath(bin.dir, uri));
}

// A material's normal map and its occlusion / roughness / metal map (glTF texture indices, -1 if none).
static int materialNormalTex(const J& root, int matIndex) {
    const J& mats = root.key("materials");
    if (matIndex < 0 || matIndex >= static_cast<int>(mats.a.size())) return -1;
    const J* t = mats.a[matIndex].find("normalTexture");
    return t ? t->inum("index", -1) : -1;
}
static int materialOrmTex(const J& root, int matIndex) {
    const J& mats = root.key("materials");
    if (matIndex < 0 || matIndex >= static_cast<int>(mats.a.size())) return -1;
    const J* t = mats.a[matIndex].key("pbrMetallicRoughness").find("metallicRoughnessTexture");
    return t ? t->inum("index", -1) : -1;
}

// Albedo image paths a glTF file's materials use (for decoding them ahead of time); with allMaps also the normal and
// occlusion / roughness / metal maps (characters).
static void albedoPaths(const std::string& gltfPath, std::vector<std::string>& out, bool allMaps = false) {
    std::string text;
    J root;
    if (!readText(gltfPath, text) || !parseJson(text, root)) return;
    const std::string dir = dirOf(gltfPath);
    const J& mats = root.key("materials");
    const J& textures = root.key("textures");
    const J& images = root.key("images");
    auto add = [&](int ti) {
        if (ti < 0 || ti >= static_cast<int>(textures.a.size())) return;
        int src = textures.a[ti].inum("source", -1);
        if (src < 0 || src >= static_cast<int>(images.a.size())) return;
        const std::string& uri = images.a[src].str("uri");
        if (uri.empty()) return;
        std::string path = joinPath(dir, uri);
        if (std::find(out.begin(), out.end(), path) == out.end()) out.push_back(path);
    };
    for (size_t m = 0; m < mats.a.size(); ++m) {
        add(materialBaseTex(root, static_cast<int>(m)));
        if (allMaps) {
            add(materialNormalTex(root, static_cast<int>(m)));
            add(materialOrmTex(root, static_cast<int>(m)));
        }
    }
    if (allMaps) {
        if (const J* ax = root.key("asset").find("extras")) {
            if (const J* camos = ax->find("camos"); camos && camos->type == J::ARR) {
                for (const J& cm : camos->a) {
                    if (const J* tx = cm.find("textures"); tx && tx->type == J::OBJ) {
                        for (const auto& [gk, gv] : tx->o) {
                            if (gv.type != J::STR || gv.s.empty()) continue;
                            std::string path = joinPath(dir, gv.s);
                            if (std::find(out.begin(), out.end(), path) == out.end()) out.push_back(path);
                        }
                    }
                }
            }
        }
    }
}

// A texture by glTF index for a map slot: null when the material has none or the image will not load.
static ID3D11ShaderResourceView* mapFor(Gpu& gpu, const GltfBin& bin, int texIndex) {
    if (texIndex < 0) return nullptr;
    ID3D11ShaderResourceView* srv = albedoFor(gpu, bin, texIndex);
    if (!srv || srv == gpu.white) return nullptr;
    srv->AddRef();
    return srv;
}

// How a stock (CS2) character material responds to light, from the Source 2 shader flags kept in extras.vmat:
// skin (subsurface scattering), cloth (cloth shading) or a hard surface; with its normal map and its occlusion /
// roughness / metal map (glTF packing: AO r, roughness g, metal b; normal maps point green up).
static void characterSurface(Gpu& gpu, const GltfBin& bin, int mat, ModelPart& part) {
    const J& mats = bin.root.key("materials");
    if (mat < 0 || mat >= static_cast<int>(mats.a.size())) return;
    const J& m = mats.a[mat];
    auto flag = [&](const char* f) {
        const J* e = m.find("extras");
        const J* v = e ? e->find("vmat") : nullptr;
        const J* ip = v ? v->find("IntParams") : nullptr;
        const J* x = ip ? ip->find(f) : nullptr;
        return x && x->n != 0.0;
    };
    std::string lower = m.str("name");
    for (char& ch : lower)
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    auto has = [&](const char* sub) { return lower.find(sub) != std::string::npos; };
    const bool isRobot = has("robot");

    if (const J* pbr = m.find("pbrMetallicRoughness")) {
        if (const J* rf = pbr->find("roughnessFactor")) part.rough = clampf(static_cast<float>(rf->n), 0.04f, 1.0f);
        if (const J* mf = pbr->find("metallicFactor")) part.metal = clampf(static_cast<float>(mf->n), 0.0f, 1.0f);
    }

    if (flag("F_SUBSURFACE_SCATTERING") || (!isRobot && (has("skin") || has("face")))) {
        part.shade = ModelPart::Skin;
        part.rough = 0.50f;
        part.detail = 0.35f;
    } else if (!isRobot && (has("hair") || has("brow") || has("lash") || has("beard"))) {
        part.shade = ModelPart::Hair;
        part.rough = 0.45f;
    } else if (!isRobot && has("eye")) {
        part.shade = ModelPart::Eye;
        part.rough = 0.08f;
    } else if (flag("F_CLOTH_SHADING") ||
               (!isRobot && !has("exo") && !has("metal") && !has("visor") && !has("goggle") && !has("stormtrooper") &&
                (has("cloth") || has("uniform") || has("fabric") || has("desert") || has("engineer") || has("medic") ||
                 has("rifleman") || has("sniper") || has("ghillie") || has("nightops") || has("armor") || has("arctic") ||
                 has("support")))) {
        part.shade = ModelPart::Cloth;
        part.rough = 0.86f;
        part.sheen = 0.56f;
        part.normalStrength = 0.62f;
    } else {
        part.shade = ModelPart::Hard;
        if (!m.find("pbrMetallicRoughness") || !m.find("pbrMetallicRoughness")->find("roughnessFactor")) part.rough = 0.48f;
    }
    part.normal = mapFor(gpu, bin, materialNormalTex(bin.root, mat));
    part.normalY = 1;
    part.orm = mapFor(gpu, bin, materialOrmTex(bin.root, mat));
    part.ormKind = part.orm ? 1 : 0;
}

static void transformPoint(Vec3& p, Vec3& n, bool lay) {
    if (lay) {
        float y = p.y, z = p.z;
        p.y = -z;
        p.z = y;
        float ny = n.y, nz = n.z;
        n.y = -nz;
        n.z = ny;
    }
    p.x = -p.x;
    n.x = -n.x;
}

static bool openGltf(const std::string& path, GltfBin& bin) {
    std::string text;
    if (!readText(path, text)) return false;
    if (!parseJson(text, bin.root)) return false;
    bin.dir = dirOf(path);
    const J& bufs = bin.root.key("buffers");
    bin.buffers.resize(bufs.a.size());
    for (size_t i = 0; i < bufs.a.size(); ++i) {
        const std::string& uri = bufs.a[i].str("uri");
        if (uri.empty() || uri.rfind("data:", 0) == 0) continue;
        if (!readFile(joinPath(bin.dir, uri), bin.buffers[i])) return false;
    }
    return true;
}

static void releaseParts(std::vector<ModelPart>& parts) {
    for (ModelPart& p : parts) {
        if (p.vb) p.vb->Release();
        if (p.ib) p.ib->Release();
        if (p.albedo) p.albedo->Release();
        if (p.normal) p.normal->Release();
        if (p.orm) p.orm->Release();
        p.vb = p.ib = nullptr;
        p.albedo = p.normal = p.orm = nullptr;
    }
    parts.clear();
}

// Where the reload hands take hold of a loaded gun's moving parts, from those parts' own vertices (weapon space).
static void findMovingParts(const std::vector<Vec3>& body, const std::vector<Vec3>& mag, const std::vector<Vec3>& bolt,
                            const std::vector<Vec3>& shell, const std::vector<Vec3>& loader, const std::vector<Vec3>& all,
                            wm::Rig& rig) {
    struct Slab {
        Vec3 c{}, mn{1e9f, 1e9f, 1e9f}, mx{-1e9f, -1e9f, -1e9f};
        int n = 0;
    };
    auto slabY = [](const std::vector<Vec3>& pts, float y0, float y1) {
        Slab s;
        for (const Vec3& p : pts)
            if (p.y >= y0 && p.y <= y1) {
                s.c += p;
                s.mn = {std::min(s.mn.x, p.x), std::min(s.mn.y, p.y), std::min(s.mn.z, p.z)};
                s.mx = {std::max(s.mx.x, p.x), std::max(s.mx.y, p.y), std::max(s.mx.z, p.z)};
                ++s.n;
            }
        if (s.n) s.c = s.c / static_cast<float>(s.n);
        return s;
    };

    // Magazine: its top end up in the well, the part a hand closes round (the middle of what sticks out below the gun) and
    // the floor plate.
    if (mag.size() >= 50) {
        float top = -1e9f, bot = 1e9f, z0 = 1e9f, z1 = -1e9f;
        for (const Vec3& p : mag) {
            top = std::max(top, p.y);
            bot = std::min(bot, p.y);
            z0 = std::min(z0, p.z);
            z1 = std::max(z1, p.z);
        }
        const float h = top - bot;
        float well = top; // bottom of the magazine well (or of the grip it sits in)
        for (const Vec3& q : body)
            if (q.z > z0 + 0.005f && q.z < z1 - 0.005f && std::fabs(q.x) < 0.03f && q.y < well) well = q.y;
        well = clampf(well, bot, top);
        float grabY = well - bot > 0.03f ? 0.5f * (well + bot) : top - 0.55f * h;
        Slab sTop = slabY(mag, top - 0.15f * h, top), sGrab = slabY(mag, grabY - 0.04f * h, grabY + 0.04f * h);
        Slab sBase = slabY(mag, bot, bot + 0.06f * h);
        if (h > 0.03f && sTop.n && sGrab.n && sBase.n) {
            rig.hasMag = true;
            rig.magTop = sTop.c;
            rig.magGrab = sGrab.c;
            rig.magBase = sBase.c;
            rig.magAxis = normalize(sTop.c - sGrab.c);
            rig.magDepth = std::max(sGrab.mx.z - sGrab.mn.z, 0.015f);
            rig.magWidth = std::max(sGrab.mx.x - sGrab.mn.x, 0.012f);
            rig.mag = sGrab.c;
        }
    }

    // Bolt / charging handle / slide: a handle standing out of one side is pulled by its knob; otherwise the hand takes the
    // rear of the part from above (an AR's T-handle, a pistol's slide serrations).
    if (bolt.size() >= 20) {
        float reach = 0.0f, minZ = 1e9f;
        for (const Vec3& p : bolt) {
            reach = std::max(reach, std::fabs(p.x));
            minZ = std::min(minZ, p.z);
        }
        Vec3 grab{};
        int n = 0;
        if (reach > 0.032f) {
            Vec3 knob{};
            for (const Vec3& p : bolt)
                if (std::fabs(p.x) > reach - 0.002f) knob = p;
            rig.boltSide = knob.x > 0.0f ? 1 : -1;
            for (const Vec3& p : bolt)
                if (p.x * rig.boltSide > reach - 0.010f) {
                    grab += p;
                    ++n;
                }
        } else {
            rig.boltSide = 0;
            float topY = -1e9f;
            for (const Vec3& p : bolt)
                if (p.z < minZ + 0.025f) {
                    grab += p;
                    ++n;
                    topY = std::max(topY, p.y);
                }
            if (n) grab.y = topY * n; // (divided below)
        }
        if (n) {
            grab = grab / static_cast<float>(n);
            rig.boltGrab = grab;
            // The receiver section there, for a hand closing over the top: its top surface and half width.
            float topY = -1e9f;
            for (const Vec3& q : all)
                if (std::fabs(q.z - grab.z) < 0.015f && std::fabs(q.x) < 0.05f) topY = std::max(topY, q.y);
            float half = 0.0f;
            for (const Vec3& q : all)
                if (std::fabs(q.z - grab.z) < 0.015f && q.y > topY - 0.035f && std::fabs(q.x) < 0.034f) half = std::max(half, std::fabs(q.x));
            float r = clampf(half, 0.012f, 0.030f);
            rig.boltHold = {0.0f, (topY > -1e8f ? topY : grab.y) - r, grab.z};
            rig.boltRadius = r;
            rig.hasBolt = true;
        }
    }

    // Shotgun: the loose shell (parked inside the stock as modelled) and the loading port under the receiver.
    if (shell.size() >= 10) {
        Vec3 c{};
        for (const Vec3& p : shell) c += p;
        rig.shellAt = c / static_cast<float>(shell.size());
        rig.hasShell = true;
    }
    if (loader.size() >= 10) {
        Vec3 c{};
        float low = 1e9f;
        for (const Vec3& p : loader) {
            c += p;
            low = std::min(low, p.y);
        }
        rig.loadPort = c / static_cast<float>(loader.size());
        rig.loadPort.y = low;
    } else {
        rig.loadPort = rig.grip + Vec3{0.0f, 0.06f, 0.12f};
    }
}

static bool loadWeaponFile(Gpu& gpu, const std::string& path, WeaponId id, WeaponAsset& out) {
    GltfBin bin;
    if (!openGltf(path, bin)) return false;
    const J& meshes = bin.root.key("meshes");
    const J& nodes = bin.root.key("nodes");
    bool anyHd = false;
    for (const J& m : meshes.a)
        if (contains(m.str("name"), "_hd")) anyHd = true;

    std::vector<int> use, useSkin;
    const J& scenes = bin.root.key("scenes");
    const J& sceneNodes = scenes.a.empty() ? nodes : scenes.a[0].key("nodes");
    std::vector<int> stack;
    for (const J& n : sceneNodes.a) stack.push_back(static_cast<int>(n.n));
    std::vector<char> seen(nodes.a.size(), 0);
    while (!stack.empty()) {
        int ni = stack.back();
        stack.pop_back();
        if (ni < 0 || ni >= static_cast<int>(nodes.a.size()) || seen[ni]) continue;
        seen[ni] = 1;
        const J& node = nodes.a[ni];
        const J* ch = node.find("children");
        if (ch)
            for (const J& c : ch->a) stack.push_back(static_cast<int>(c.n));
        int mi = node.inum("mesh", -1);
        if (mi < 0 || mi >= static_cast<int>(meshes.a.size())) continue;
        std::string name = node.str("name");
        if (name.empty()) name = meshes.a[mi].str("name");
        if (contains(name, "physics") || (anyHd && contains(name, "legacy"))) continue;
        use.push_back(mi);
        useSkin.push_back(node.inum("skin", -1));
    }

    bool lay = false;
    {
        Vec3 mn{1e9f, 1e9f, 1e9f}, mx{-1e9f, -1e9f, -1e9f};
        bool any = false;
        for (int mi : use) {
            for (const J& prim : meshes.a[mi].key("primitives").a) {
                int pa = prim.key("attributes").inum("POSITION", -1);
                const J& accs = bin.root.key("accessors");
                if (pa < 0 || pa >= static_cast<int>(accs.a.size())) continue;
                const J* mnA = accs.a[pa].find("min");
                const J* mxA = accs.a[pa].find("max");
                if (!mnA || !mxA || mnA->a.size() < 3 || mxA->a.size() < 3) continue;
                any = true;
                for (int k = 0; k < 3; ++k) {
                    mn.x = k == 0 ? std::min(mn.x, static_cast<float>(mnA->a[0].n)) : mn.x;
                    mn.y = std::min(mn.y, static_cast<float>(mnA->a[1].n));
                    mn.z = std::min(mn.z, static_cast<float>(mnA->a[2].n));
                    mx.y = std::max(mx.y, static_cast<float>(mxA->a[1].n));
                    mx.z = std::max(mx.z, static_cast<float>(mxA->a[2].n));
                    mx.x = std::max(mx.x, static_cast<float>(mxA->a[0].n));
                }
            }
        }
        if (any) {
            float ex = mx.x - mn.x, ey = mx.y - mn.y, ez = mx.z - mn.z;
            lay = !isGrenadeWeapon(id) && ey > ez * 1.35f && ey > ex * 1.15f; // (a grenade stands upright)
        }
    }

    // Moving parts: each vertex goes with the skin joint that carries most of its weight - the magazine, the bolt (slide,
    // charging handle, pump) or the shotgun shell the reload hand carries - so they can be drawn apart from the body.
    enum : uint8_t { PartBody = 0, PartMag = 1, PartBolt = 2, PartShell = 3, PartLoader = 4 };
    auto jointPart = [](const std::string& n) -> uint8_t {
        if (n == "clip" || n == "magazine" || n == "mag") return PartMag;
        if (n == "bolt" || n == "slide" || n == "chargehandle" || n == "charging_handle" || n == "chamber" || n == "bolt_action" ||
            n == "pump")
            return PartBolt;
        if (n == "shell") return PartShell;
        if (n == "loader") return PartLoader;
        return PartBody;
    };
    std::vector<Vec3> partPts[5];
    Vec3 bmin{1e9f, 1e9f, 1e9f}, bmax{-1e9f, -1e9f, -1e9f};
    std::vector<Vec3> allPts; // for finding the real top surface where an optic mounts
    for (size_t ui = 0; ui < use.size(); ++ui) {
        const J& mesh = meshes.a[use[ui]];
        std::vector<uint8_t> skinPart; // per skin joint
        if (useSkin[ui] >= 0 && useSkin[ui] < static_cast<int>(bin.root.key("skins").a.size())) {
            for (const J& jn : bin.root.key("skins").a[useSkin[ui]].key("joints").a) {
                int ni = static_cast<int>(jn.n);
                skinPart.push_back(ni >= 0 && ni < static_cast<int>(nodes.a.size()) ? jointPart(nodes.a[ni].str("name")) : PartBody);
            }
        }
        for (const J& prim : mesh.key("primitives").a) {
            int mode = prim.inum("mode", 4);
            if (mode != 4) continue;
            int mat = prim.inum("material", -1);
            std::string mn = materialName(bin.root, mat);
            if (contains(mn, "sticker")) continue;
            const J& at = prim.key("attributes");
            std::vector<float> pos, nrm, uv;
            std::vector<uint32_t> idx;
            if (!readVec(bin, at.inum("POSITION", -1), 3, pos)) continue;
            readVec(bin, at.inum("NORMAL", -1), 3, nrm);
            readVec(bin, at.inum("TEXCOORD_0", -1), 2, uv);
            if (!readIndices(bin, prim.inum("indices", -1), idx)) continue;
            float mtint[3] = {1.0f, 1.0f, 1.0f};
            materialTint(bin.root, mat, mtint);
            std::vector<StaticVert> verts(pos.size() / 3);
            for (size_t i = 0; i < verts.size(); ++i) {
                Vec3 p{pos[i * 3], pos[i * 3 + 1], pos[i * 3 + 2]};
                Vec3 n{0, 1, 0};
                if (nrm.size() >= pos.size()) n = {nrm[i * 3], nrm[i * 3 + 1], nrm[i * 3 + 2]};
                transformPoint(p, n, lay);
                allPts.push_back(p);
                bmin.x = std::min(bmin.x, p.x);
                bmin.y = std::min(bmin.y, p.y);
                bmin.z = std::min(bmin.z, p.z);
                bmax.x = std::max(bmax.x, p.x);
                bmax.y = std::max(bmax.y, p.y);
                bmax.z = std::max(bmax.z, p.z);
                StaticVert& v = verts[i];
                v.px = p.x;
                v.py = p.y;
                v.pz = p.z;
                v.nx = n.x;
                v.ny = n.y;
                v.nz = n.z;
                v.u = uv.size() >= verts.size() * 2 ? uv[i * 2] : 0;
                v.v = uv.size() >= verts.size() * 2 ? uv[i * 2 + 1] : 0;
                v.r = mtint[0];
                v.g = mtint[1];
                v.b = mtint[2];
                v.a = 1.0f;
            }
            // Which part each vertex moves with, then each triangle with the part most of its corners belong to.
            std::vector<uint8_t> vpart(verts.size(), PartBody);
            if (!skinPart.empty()) {
                std::vector<float> jts, wts;
                if (readVec(bin, at.inum("JOINTS_0", -1), 4, jts) && readVec(bin, at.inum("WEIGHTS_0", -1), 4, wts) &&
                    jts.size() >= verts.size() * 4 && wts.size() >= verts.size() * 4) {
                    for (size_t i = 0; i < verts.size(); ++i) {
                        int best = 0;
                        for (int k = 1; k < 4; ++k)
                            if (wts[i * 4 + k] > wts[i * 4 + best]) best = k;
                        int j = static_cast<int>(jts[i * 4 + best]);
                        vpart[i] = j >= 0 && j < static_cast<int>(skinPart.size()) ? skinPart[j] : PartBody;
                        partPts[vpart[i]].push_back({verts[i].px, verts[i].py, verts[i].pz});
                    }
                }
            }
            std::vector<uint32_t> groupIdx[4];
            for (size_t t = 0; t + 2 < idx.size(); t += 3) {
                uint8_t a = idx[t] < vpart.size() ? vpart[idx[t]] : 0, b = idx[t + 1] < vpart.size() ? vpart[idx[t + 1]] : 0,
                        c = idx[t + 2] < vpart.size() ? vpart[idx[t + 2]] : 0;
                uint8_t g = (a == b || a == c) ? a : (b == c ? b : a);
                if (g == PartLoader) g = PartBody;
                groupIdx[g].insert(groupIdx[g].end(), {idx[t], idx[t + 1], idx[t + 2]});
            }
            int ti = materialBaseTex(bin.root, mat);
            // Scope glass in models made for this game: materials named *_lens_rear / *_lens_front.
            const bool glass = contains(mn, "_lens_");
            for (int g = 0; g < 4; ++g) {
                if (groupIdx[g].empty()) continue;
                // Compact this group's vertices into its own buffer.
                std::vector<uint32_t> remap(verts.size(), UINT32_MAX), gidx;
                std::vector<StaticVert> gverts;
                gidx.reserve(groupIdx[g].size());
                for (uint32_t i : groupIdx[g]) {
                    if (i >= verts.size()) continue;
                    if (remap[i] == UINT32_MAX) {
                        remap[i] = static_cast<uint32_t>(gverts.size());
                        gverts.push_back(verts[i]);
                    }
                    gidx.push_back(remap[i]);
                }
                ModelPart part;
                if (!gpu.mesh(gverts, gidx, part)) continue;
                part.albedo = albedoFor(gpu, bin, ti);
                if (part.albedo) part.albedo->AddRef();
                part.alpha = materialAlpha(bin.root, mat);
                part.glass = glass;
                materialFinish(bin.root, mat, part.keepFinish, part.finishRef, part.finishRefPaint);
                // Surface maps (tools/wpnbuild.cpp): tangent normals, green up; occlusion / roughness / metal.
                part.normal = mapFor(gpu, bin, materialNormalTex(bin.root, mat));
                part.normalY = 1;
                part.orm = mapFor(gpu, bin, materialOrmTex(bin.root, mat));
                part.ormKind = part.orm ? 1 : 0;
                part.rough = 0.5f;
                part.metal = 0.0f;
                if (!part.orm && mat >= 0 && mat < static_cast<int>(bin.root.key("materials").a.size())) {
                    const J& pbr = bin.root.key("materials").a[mat].key("pbrMetallicRoughness");
                    const J& rf = pbr.key("roughnessFactor");
                    const J& mf = pbr.key("metallicFactor");
                    if (rf.type == J::NUM) part.rough = clampf(static_cast<float>(rf.n), 0.08f, 1.0f);
                    if (mf.type == J::NUM) part.metal = clampf(static_cast<float>(mf.n), 0.0f, 1.0f);
                }
                (g == PartMag ? out.magParts : g == PartBolt ? out.boltParts : g == PartShell ? out.shellParts : out.parts).push_back(part);
                if (glass && !gverts.empty()) {
                    // Lens disc: centre and radius across the barrel axis, facing out of the end of the scope it sits at.
                    Vec3 c{};
                    for (const StaticVert& v : gverts) c += Vec3{v.px, v.py, v.pz};
                    c = c / static_cast<float>(gverts.size());
                    float r = 0.0f;
                    for (const StaticVert& v : gverts) r = std::max(r, std::hypot(v.px - c.x, v.py - c.y));
                    WeaponAsset::Lens lens;
                    lens.c = c;
                    lens.r = r;
                    lens.facing = contains(mn, "_lens_rear") ? -1.0f : 1.0f;
                    out.lenses.push_back(lens);
                }
            }
        }
    }
    if (out.parts.empty()) return false;

    out.rig = id != WeaponId::None ? wm::model(id).rig : wm::Rig{};
    bool gotGrip = false;
    std::vector<CMat> worlds;
    nodeWorlds(bin.root, worlds);
    for (size_t i = 0; i < nodes.a.size(); ++i) {
        const std::string& name = nodes.a[i].str("name");
        if (name != "ag1_hand_r" && name != "weapon_hand_r") continue;
        Vec3 p = cpos(worlds[i]);
        Vec3 n{0, 1, 0};
        transformPoint(p, n, lay);
        out.rig.grip = p;
        gotGrip = true;
        break;
    }
    if (!gotGrip && bmax.x > bmin.x) {
        out.rig.grip = {0, lerpf(bmin.y, bmax.y, 0.28f), lerpf(bmin.z, bmax.z, 0.22f)};
    }
    out.bmin = bmin;
    out.bmax = bmax;
    if (bmax.z > bmin.z) {
        out.rig.muzzle = {0, lerpf(bmin.y, bmax.y, 0.70f), bmax.z};
        out.rig.sight = {0, bmax.y, lerpf(bmin.z, bmax.z, 0.40f)};
        out.rig.fore = out.rig.grip + (out.rig.muzzle - out.rig.grip) * 0.62f;
        out.rig.fore.y = lerpf(out.rig.grip.y, out.rig.muzzle.y, 0.25f);
        out.rig.mag = {0, bmin.y, lerpf(bmin.z, bmax.z, 0.38f)};
        out.rig.eject = {0.025f, lerpf(bmin.y, bmax.y, 0.78f), lerpf(bmin.z, bmax.z, 0.34f)};
        // Optic mount: the actual top of the receiver along the centreline under the optic footprint (the 16 cm
        // AUG scope centred on the sight position). The bbox
        // top is often a front sight post far forward, which would leave an optic floating above the gun.
        float mz = out.rig.sight.z, top = -1e9f;
        for (const Vec3& q : allPts)
            if (std::fabs(q.x) < 0.02f && std::fabs(q.z - mz) < 0.08f) top = std::max(top, q.y);
        out.rig.mount = {0.0f, top > -1e8f ? top : out.rig.sight.y, mz};
        {
            const int n = std::clamp(static_cast<int>((bmax.z - bmin.z) / 0.01f) + 1, 2, 400);
            std::vector<Vec3> prof(n, Vec3{0.0f, -1e9f, 0.0f});
            for (const Vec3& q : allPts) {
                if (std::fabs(q.x) > 0.04f) continue;
                const int k = std::clamp(static_cast<int>((q.z - bmin.z) / 0.01f), 0, n - 1);
                if (q.y > prof[k].y) prof[k] = q;
            }
            out.topProfile.clear();
            for (const Vec3& q : prof)
                if (q.y > -1e8f) out.topProfile.push_back(q);
        }

        // Support-hand hold: the handguard's cross-section a forearm's reach (about 0.37 m) ahead of the grip. Its top
        // cluster of vertices is the handguard (with any gas tube), not a curved magazine below it: centre and radius.
        {
            float hz = std::min(out.rig.grip.z + 0.37f, lerpf(out.rig.grip.z, bmax.z, 0.6f));
            std::vector<Vec3> slice;
            for (const Vec3& q : allPts)
                if (std::fabs(q.z - hz) < 0.015f && std::fabs(q.x) < 0.06f) slice.push_back(q);
            if (slice.size() >= 8) {
                std::sort(slice.begin(), slice.end(), [](const Vec3& a, const Vec3& b) { return a.y > b.y; });
                float topY = slice[0].y, bottomY = slice[0].y;
                for (size_t i = 1; i < slice.size() && bottomY - slice[i].y < 0.025f; ++i) bottomY = slice[i].y;
                // The hand closes round the lower part (the handguard proper, not a gas tube over it): as wide as that
                // is, resting on its underside.
                float half = 0.0f, midY = 0.5f * (topY + bottomY);
                for (const Vec3& q : slice)
                    if (q.y >= bottomY && q.y <= midY) half = std::max(half, std::fabs(q.x));
                float r = clampf(half, 0.012f, 0.035f);
                out.rig.hold = {0.0f, std::min(bottomY + r, topY), hz};
                out.rig.holdRadius = r;
                out.rig.hasHold = true;
            }
        }

        findMovingParts(partPts[PartBody], partPts[PartMag], partPts[PartBolt], partPts[PartShell], partPts[PartLoader], allPts,
                        out.rig);

        // Iron sights: models that carry a "sight" attachment (the M4A4) have a rear sight there and a front
        // post well ahead of it. The aperture (peep hole) is centred ~6 mm below the top of the rear sight ring.
        for (size_t i = 0; i < nodes.a.size(); ++i) {
            if (nodes.a[i].str("name") != "sight") continue;
            Vec3 sp = cpos(worlds[i]);
            Vec3 sn{0, 1, 0};
            transformPoint(sp, sn, lay);
            float rearTop = -1e9f, frontTop = -1e9f;
            for (const Vec3& q : allPts) {
                if (std::fabs(q.x) > 0.01f) continue;
                if (std::fabs(q.z - sp.z) < 0.02f) rearTop = std::max(rearTop, q.y);
                if (q.z > sp.z + 0.25f) frontTop = std::max(frontTop, q.y);
            }
            float fz = 0.0f;
            int fn = 0;
            for (const Vec3& q : allPts)
                if (std::fabs(q.x) <= 0.01f && q.z > sp.z + 0.25f && q.y > frontTop - 0.002f) {
                    fz += q.z;
                    ++fn;
                }
            if (rearTop > -1e8f && fn > 0) {
                out.rig.irons = true;
                out.rig.ironRear = {0.0f, rearTop - 0.006f, sp.z};
                out.rig.ironFront = {0.0f, frontTop, fz / static_cast<float>(fn)};
            }
            break;
        }
        // Models made for this game mark a dot sight's lens centres and aperture edge, and the ejection port, with
        // empties (the custom AR-15, built in Blender; its builder was retired).
        auto marker = [&](const char* name, Vec3& p) {
            for (size_t i = 0; i < nodes.a.size(); ++i) {
                if (nodes.a[i].str("name") != name) continue;
                p = cpos(worlds[i]);
                Vec3 n{0, 1, 0};
                transformPoint(p, n, lay);
                return true;
            }
            return false;
        };
        Vec3 dotRear, dotFront, dotEdge, eject;
        if (marker("optic_rear", dotRear) && marker("optic_front", dotFront)) {
            out.rig.irons = true;
            out.rig.dot = true;
            out.rig.ironRear = dotRear;
            out.rig.ironFront = dotFront;
            out.rig.dotRadius = marker("optic_lens_edge", dotEdge) ? length(dotEdge - dotFront) : 0.01f;
            Vec3 holo;
            out.rig.holo = marker("optic_holo", holo);
        }
        if (marker("shell_eject", eject)) out.rig.eject = eject;
        Vec3 fgTop, fgBottom;
        if (marker("foregrip_top", fgTop) && marker("foregrip_bottom", fgBottom) && length(fgTop - fgBottom) > 0.03f) {
            // The support hand closes round the vertical grip with its index finger just under the rail.
            out.rig.hasForegrip = true;
            out.rig.holdAxis = normalize(fgTop - fgBottom);
            out.rig.hold = fgTop + (fgBottom - fgTop) * 0.32f;
            out.rig.holdRadius = 0.017f;
            out.rig.hasHold = true;
        }
        // Converted models (tools/wpnbuild.cpp): iron sights measured on the model (rear aperture centre, front post tip) and the eyepiece
        // of a scope built into the gun.
        Vec3 ironRear, ironFront, scopeEye;
        if (marker("iron_rear", ironRear) && marker("iron_front", ironFront)) {
            out.rig.irons = true;
            out.rig.dot = false;
            out.rig.ironRear = ironRear;
            out.rig.ironFront = ironFront;
            out.rig.ironHold = 0.0f; // a plain post: its tip sits on the target
        }
        if (marker("scope_rear", scopeEye)) {
            // Scoping in / aiming brings this eyepiece to the eye; rig.sight stays the top of the gun (resting height).
            out.rig.ownScope = true;
            out.rig.scopeEye = scopeEye;
        }
    }
    out.ok = true;
    return true;
}

// Lifts a ready-made optic off a weapon model: keeps only the triangles of the given materials (in the
// legacy mesh, where the scope has its own materials), compacts them, and moves the origin to the centre of
// the optic's mounting base. rig.sight = eyepiece (rear lens) centre, rig.muzzle = front lens centre.
static bool loadOpticFile(Gpu& gpu, const std::string& path, const std::vector<std::string>& bodyMats,
                          const std::vector<std::string>& glassMats, const std::string& eyeLensMat, WeaponAsset& out) {
    GltfBin bin;
    if (!openGltf(path, bin)) return false;
    const J& meshes = bin.root.key("meshes");
    struct Prim {
        std::vector<StaticVert> verts;
        std::vector<uint32_t> idx;
        int mat;
        bool glass;
    };
    std::vector<Prim> prims;
    Vec3 bmin{1e9f, 1e9f, 1e9f}, bmax{-1e9f, -1e9f, -1e9f};
    Vec3 lensSum{};
    int lensCount = 0;
    for (const J& mesh : meshes.a) {
        if (!contains(mesh.str("name"), "legacy")) continue;
        for (const J& prim : mesh.key("primitives").a) {
            int mat = prim.inum("material", -1);
            std::string mn = materialName(bin.root, mat);
            bool body = std::find(bodyMats.begin(), bodyMats.end(), mn) != bodyMats.end();
            bool glass = std::find(glassMats.begin(), glassMats.end(), mn) != glassMats.end();
            if (!body && !glass) continue;
            const J& at = prim.key("attributes");
            std::vector<float> pos, nrm, uv;
            std::vector<uint32_t> idx;
            if (!readVec(bin, at.inum("POSITION", -1), 3, pos)) continue;
            readVec(bin, at.inum("NORMAL", -1), 3, nrm);
            readVec(bin, at.inum("TEXCOORD_0", -1), 2, uv);
            if (!readIndices(bin, prim.inum("indices", -1), idx)) continue;
            size_t vc = pos.size() / 3;
            std::vector<int> remap(vc, -1);
            Prim p;
            p.mat = mat;
            p.glass = glass;
            for (uint32_t i : idx) {
                if (i >= vc) continue;
                if (remap[i] < 0) {
                    remap[i] = static_cast<int>(p.verts.size());
                    StaticVert v{};
                    v.px = pos[i * 3];
                    v.py = pos[i * 3 + 1];
                    v.pz = pos[i * 3 + 2];
                    if (nrm.size() >= pos.size()) {
                        v.nx = nrm[i * 3];
                        v.ny = nrm[i * 3 + 1];
                        v.nz = nrm[i * 3 + 2];
                    } else {
                        v.ny = 1.0f;
                    }
                    if (uv.size() >= vc * 2) {
                        v.u = uv[i * 2];
                        v.v = uv[i * 2 + 1];
                    }
                    v.r = v.g = v.b = v.a = 1.0f;
                    p.verts.push_back(v);
                    Vec3 q{v.px, v.py, v.pz};
                    if (body) {
                        bmin = {std::min(bmin.x, q.x), std::min(bmin.y, q.y), std::min(bmin.z, q.z)};
                        bmax = {std::max(bmax.x, q.x), std::max(bmax.y, q.y), std::max(bmax.z, q.z)};
                    } else if (mn == eyeLensMat) {
                        lensSum += q;
                        ++lensCount;
                    }
                }
                p.idx.push_back(static_cast<uint32_t>(remap[i]));
            }
            if (!p.idx.empty()) prims.push_back(std::move(p));
        }
    }
    if (prims.empty() || bmax.z <= bmin.z) return false;
    Vec3 base{0.5f * (bmin.x + bmax.x), bmin.y, 0.5f * (bmin.z + bmax.z)};
    for (Prim& p : prims) {
        for (StaticVert& v : p.verts) {
            v.px -= base.x;
            v.py -= base.y;
            v.pz -= base.z;
        }
        ModelPart part;
        if (!gpu.mesh(p.verts, p.idx, part)) continue;
        part.albedo = albedoFor(gpu, bin, materialBaseTex(bin.root, p.mat));
        if (part.albedo) part.albedo->AddRef();
        part.alpha = materialAlpha(bin.root, p.mat);
        part.glass = p.glass;
        out.parts.push_back(part);
        if (p.glass && !p.verts.empty()) {
            // Lens disc: centre and radius in the XY plane; it faces whichever end of the optic it sits at.
            Vec3 c{};
            for (const StaticVert& v : p.verts) c += Vec3{v.px, v.py, v.pz};
            c = c / static_cast<float>(p.verts.size());
            float r = 0.0f;
            for (const StaticVert& v : p.verts) r = std::max(r, std::hypot(v.px - c.x, v.py - c.y));
            WeaponAsset::Lens lens;
            lens.c = c;
            lens.r = r;
            lens.facing = c.z > 0.0f ? 1.0f : -1.0f;
            out.lenses.push_back(lens);
        }
    }
    if (out.parts.empty()) return false;
    Vec3 eye = lensCount ? lensSum / static_cast<float>(lensCount) : Vec3{0.0f, 0.6f * (bmax.y + bmin.y), bmin.z};
    out.rig = wm::Rig{};
    out.rig.sight = eye - base;
    out.rig.muzzle = Vec3{eye.x, eye.y, bmax.z} - base;
    out.rig.mount = {0.0f, 0.0f, 0.0f};
    out.rig.grip = {0.0f, 0.0f, 0.0f};
    out.ok = true;
    return true;
}

static int findJoint(const std::vector<std::string>& names, const char* want) {
    for (size_t i = 0; i < names.size(); ++i)
        if (names[i] == want) return static_cast<int>(i);
    return -1;
}

static bool loadCharacterFile(Gpu& gpu, const std::string& path, ModelLibrary::CharacterAsset& out) {
    GltfBin bin;
    if (!openGltf(path, bin)) return false;
    // tools/charbuild.cpp marks characters whose own arms belong in first person (asset.extras.viewArms = "own" for
    // robots, or "human" for high-detail human operators with articulated sleeves & gloves).
    std::unordered_map<std::string, int> camoGroupIndex;
    if (const J* ax = bin.root.key("asset").find("extras")) {
        if (const J* va = ax->find("viewArms"); va && va->type == J::STR) {
            if (va->s == "own") {
                out.ownViewArms = true;
                out.mechanical = true;
            } else if (va->s == "human") {
                out.ownViewArms = true;
                out.mechanical = false;
            }
        }
        if (const J* md = ax->find("modular"); md && md->type == J::BOOL) out.modular = md->b;
        if (const J* camos = ax->find("camos"); camos && camos->type == J::ARR && !camos->a.empty()) {
            // Collect stable group names across all camo presets.
            std::vector<std::string> groupNames;
            for (const J& cm : camos->a) {
                if (const J* tx = cm.find("textures"); tx && tx->type == J::OBJ) {
                    for (const auto& [gk, gv] : tx->o) {
                        if (camoGroupIndex.find(gk) == camoGroupIndex.end()) {
                            camoGroupIndex[gk] = static_cast<int>(groupNames.size());
                            groupNames.push_back(gk);
                        }
                    }
                }
            }
            out.camoAlbedos.assign(camos->a.size(), std::vector<ID3D11ShaderResourceView*>(groupNames.size(), nullptr));
            for (size_t ci = 0; ci < camos->a.size(); ++ci) {
                const J* tx = camos->a[ci].find("textures");
                if (!tx || tx->type != J::OBJ) continue;
                for (const auto& [gk, gv] : tx->o) {
                    if (gv.type != J::STR || gv.s.empty()) continue;
                    int gi = camoGroupIndex[gk];
                    ID3D11ShaderResourceView* srv = gpu.texture(joinPath(bin.dir, gv.s));
                    if (srv && srv != gpu.white) {
                        srv->AddRef();
                        out.camoAlbedos[ci][gi] = srv;
                    }
                }
            }
        }
    }
    const J& skins = bin.root.key("skins");
    const J& nodes = bin.root.key("nodes");
    const J& meshes = bin.root.key("meshes");
    if (skins.a.empty()) return false;
    const J& skin = skins.a[0];
    const J* joints = skin.find("joints");
    if (!joints || joints->a.empty() || static_cast<int>(joints->a.size()) > kMaxSkinBones) return false;
    int jc = static_cast<int>(joints->a.size());
    std::vector<int> jointNode(jc);
    std::vector<int> nodeToJoint(nodes.a.size(), -1);
    std::vector<std::string> names(jc);
    for (int i = 0; i < jc; ++i) {
        jointNode[i] = static_cast<int>(joints->a[i].n);
        if (jointNode[i] >= 0 && jointNode[i] < static_cast<int>(nodes.a.size())) {
            nodeToJoint[jointNode[i]] = i;
            names[i] = nodes.a[jointNode[i]].str("name");
        }
    }
    std::vector<int> parentNode(nodes.a.size(), -1);
    for (size_t i = 0; i < nodes.a.size(); ++i) {
        const J* ch = nodes.a[i].find("children");
        if (!ch) continue;
        for (const J& c : ch->a) {
            int ci = static_cast<int>(c.n);
            if (ci >= 0 && ci < static_cast<int>(parentNode.size())) parentNode[ci] = static_cast<int>(i);
        }
    }
    std::vector<CMat> worlds;
    nodeWorlds(bin.root, worlds);
    out.bind.resize(jc);
    out.ibm.resize(jc);
    out.children.assign(jc, {});
    std::vector<int> parent(jc, -1);
    for (int i = 0; i < jc; ++i) {
        out.bind[i] = worlds[jointNode[i]];
        int pn = parentNode[jointNode[i]];
        if (pn >= 0 && pn < static_cast<int>(nodeToJoint.size())) parent[i] = nodeToJoint[pn];
        if (parent[i] >= 0) out.children[parent[i]].push_back(i);
    }
    std::vector<float> ibmFlat;
    if (!readVec(bin, skin.inum("inverseBindMatrices", -1), 16, ibmFlat) ||
        static_cast<int>(ibmFlat.size()) < jc * 16)
        return false;
    float identErr = 0.0f;
    for (int i = 0; i < jc; ++i) {
        CMat m{};
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r) m.m[r][c] = ibmFlat[i * 16 + c * 4 + r];
        out.ibm[i] = m;
        if (i < 6) {
            CMat skinM = cmul(out.bind[i], out.ibm[i]);
            for (int r = 0; r < 4; ++r)
                for (int c = 0; c < 4; ++c) identErr += std::fabs(skinM.m[r][c] - (r == c ? 1.0f : 0.0f));
        }
    }
    if (identErr > 0.05f) {
        OutputDebugStringA("Vectorpoint: character bind pose did not match inverse bind matrices\n");
    }

    out.handR = findJoint(names, "hand_R");
    out.handL = findJoint(names, "hand_L");
    out.armUR = findJoint(names, "arm_upper_R");
    out.armLR = findJoint(names, "arm_lower_R");
    out.armUL = findJoint(names, "arm_upper_L");
    out.armLL = findJoint(names, "arm_lower_L");
    out.legUR = findJoint(names, "leg_upper_R");
    out.legLR = findJoint(names, "leg_lower_R");
    out.legUL = findJoint(names, "leg_upper_L");
    out.legLL = findJoint(names, "leg_lower_L");
    out.ankleR = findJoint(names, "ankle_R");
    out.ankleL = findJoint(names, "ankle_L");
    out.ballR = findJoint(names, "ball_R");
    out.ballL = findJoint(names, "ball_L");
    out.pelvis = findJoint(names, "pelvis");
    out.spine0 = findJoint(names, "spine_0");
    out.spine = findJoint(names, "spine_1");
    out.spine2 = findJoint(names, "spine_2");
    out.spine3 = findJoint(names, "spine_3");
    out.head = findJoint(names, "head_0");
    out.neck = findJoint(names, "neck_0");
    out.clavL = findJoint(names, "clavicle_L");
    out.clavR = findJoint(names, "clavicle_R");
    out.count = jc;
    out.parent = parent;
    {
        static const char* fingerNames[5] = {"thumb", "index", "middle", "ring", "pinky"};
        for (int side = 0; side < 2; ++side) {
            const char S = side == 0 ? 'L' : 'R';
            for (int f = 0; f < 5; ++f)
                for (int k = 0; k < 3; ++k) {
                    char nm[40];
                    std::snprintf(nm, sizeof(nm), "finger_%s_%d_%c", fingerNames[f], k, S);
                    out.finger[side][f][k] = findJoint(names, nm);
                }
            char t0[40], t1[40];
            std::snprintf(t0, sizeof(t0), "arm_lower_%c_TWIST", S);
            std::snprintf(t1, sizeof(t1), "arm_lower_%c_TWIST1", S);
            out.forearmTwist[side][0] = findJoint(names, t0);
            out.forearmTwist[side][1] = findJoint(names, t1);
        }
        out.eyeL = findJoint(names, "eyeball_l");
        out.eyeR = findJoint(names, "eyeball_r");
    }

    Vec3 bmin{1e9f, 1e9f, 1e9f}, bmax{-1e9f, -1e9f, -1e9f};
    const J& scenes = bin.root.key("scenes");
    std::vector<int> stack;
    if (!scenes.a.empty())
        for (const J& n : scenes.a[0].key("nodes").a) stack.push_back(static_cast<int>(n.n));
    std::vector<char> seen(nodes.a.size(), 0);
    while (!stack.empty()) {
        int ni = stack.back();
        stack.pop_back();
        if (ni < 0 || ni >= static_cast<int>(nodes.a.size()) || seen[ni]) continue;
        seen[ni] = 1;
        const J& node = nodes.a[ni];
        if (const J* ch = node.find("children"))
            for (const J& c : ch->a) stack.push_back(static_cast<int>(c.n));
        int mi = node.inum("mesh", -1);
        if (mi < 0 || mi >= static_cast<int>(meshes.a.size())) continue;
        std::string name = node.str("name");
        if (name.empty()) name = meshes.a[mi].str("name");
        const bool third = contains(name, "thirdperson"), first = contains(name, "firstperson");
        if (!third && !first) continue;
        for (const J& prim : meshes.a[mi].key("primitives").a) {
            if (prim.inum("mode", 4) != 4) continue;
            const J& at = prim.key("attributes");
            std::vector<float> pos, nrm, uv, joints, weights;
            std::vector<uint32_t> idx;
            if (!readVec(bin, at.inum("POSITION", -1), 3, pos)) continue;
            readVec(bin, at.inum("NORMAL", -1), 3, nrm);
            readVec(bin, at.inum("TEXCOORD_0", -1), 2, uv);
            readVec(bin, at.inum("JOINTS_0", -1), 4, joints);
            readVec(bin, at.inum("WEIGHTS_0", -1), 4, weights);
            if (!readIndices(bin, prim.inum("indices", -1), idx)) continue;
            if (third)
                for (size_t i = 0; i < pos.size() / 3; ++i) {
                    bmin.y = std::min(bmin.y, pos[i * 3 + 1]);
                    bmax.y = std::max(bmax.y, pos[i * 3 + 1]);
                }
            ModelPart part;
            if (!gpu.skinMesh(pos, nrm, uv, joints, weights, idx, part)) continue;
            int mat = prim.inum("material", -1);
            part.albedo = albedoFor(gpu, bin, materialBaseTex(bin.root, mat));
            if (part.albedo) part.albedo->AddRef();
            const std::string amode = materialAlphaMode(bin.root, mat);
            part.cutout = amode == "MASK";
            part.alpha = amode == "BLEND";
            materialTint(bin.root, mat, part.tint);
            characterSurface(gpu, bin, mat, part);
            // Modular metadata on material extras (modSlot, modMask, notArms, camoGroup).
            if (mat >= 0 && mat < static_cast<int>(bin.root.key("materials").a.size())) {
                if (const J* mx = bin.root.key("materials").a[mat].find("extras"); mx && mx->type == J::OBJ) {
                    part.modSlot = static_cast<int8_t>(mx->inum("modSlot", -1));
                    part.modMask = static_cast<uint16_t>(mx->inum("modMask", 0));
                    if (const J* na = mx->find("notArms"); na && na->type == J::BOOL) part.notArms = na->b;
                    const std::string cg = mx->str("camoGroup");
                    auto it = camoGroupIndex.find(cg);
                    if (it != camoGroupIndex.end()) part.modCamoGroup = static_cast<int8_t>(it->second);
                }
            }
            (third ? out.parts : out.fpParts).push_back(part);
        }
    }
    if (out.parts.empty() || out.handR < 0) {
        releaseParts(out.parts);
        releaseParts(out.fpParts);
        return false;
    }
    float height = bmax.y - std::min(0.0f, bmin.y);
    out.scale = height > 0.5f ? MatchConfig::kStandHeight / height : 1.0f;
    out.modelHeight = height;
    out.trueHeight = MatchConfig::kStandHeight;
    out.foot = bmin.y;
    out.ok = true;
    setupHands(out);
    prepareMocap(out);
    return true;
}

} // namespace

// ---- Team gear textures, made here rather than loaded: tileable fabric with webbing, camouflage, hard shells and
// leather in each team's colours (T: coyote and arid camo, CT: black and charcoal).

static uint32_t gearHash(int x, int y, uint32_t seed) {
    uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u + seed * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}
static float gearNoise(float x, float y, int period, uint32_t seed) {
    int x0 = static_cast<int>(std::floor(x)), y0 = static_cast<int>(std::floor(y));
    float fx = x - x0, fy = y - y0;
    auto at = [&](int ix, int iy) {
        ix = ((ix % period) + period) % period;
        iy = ((iy % period) + period) % period;
        return (gearHash(ix, iy, seed) & 0xFFFF) / 65535.0f;
    };
    float sx = fx * fx * (3 - 2 * fx), sy = fy * fy * (3 - 2 * fy);
    float a = at(x0, y0) + (at(x0 + 1, y0) - at(x0, y0)) * sx;
    float b = at(x0, y0 + 1) + (at(x0 + 1, y0 + 1) - at(x0, y0 + 1)) * sx;
    return a + (b - a) * sy;
}
// Fractal noise that tiles over the texture (u, v in 0..1).
static float gearFbm(float u, float v, int period, int octaves, uint32_t seed) {
    float sum = 0.0f, amp = 0.5f, norm = 0.0f;
    for (int o = 0; o < octaves; ++o) {
        sum += amp * gearNoise(u * period, v * period, period, seed + o * 17u);
        norm += amp;
        amp *= 0.5f;
        period *= 2;
    }
    return sum / norm;
}

static void makeGearImage(const std::string& name, DecodedImage& img) {
    const int S = 256;
    img.w = img.h = S;
    img.px.assign(size_t(S) * S * 4, 255);
    bool t = name.size() >= 2 && name.compare(name.size() - 2, 2, "_t") == 0;
    enum Kind { Fabric, Webbed, Camo, Hard, Leather } kind = Fabric;
    Vec3 base{0.5f, 0.5f, 0.5f}, c2 = base, c3 = base, c4 = base;
    auto is = [&](const char* k) { return name.rfind(k, 0) == 0; };
    if (is("@vest")) {
        base = t ? Vec3{0.48f, 0.39f, 0.27f} : Vec3{0.20f, 0.21f, 0.23f};
    } else if (is("@plate")) {
        kind = Webbed;
        base = t ? Vec3{0.44f, 0.36f, 0.25f} : Vec3{0.17f, 0.18f, 0.20f};
    } else if (is("@pouch")) {
        base = t ? Vec3{0.51f, 0.42f, 0.29f} : Vec3{0.22f, 0.23f, 0.25f};
    } else if (is("@belt")) {
        kind = Webbed;
        base = t ? Vec3{0.37f, 0.31f, 0.22f} : Vec3{0.14f, 0.14f, 0.15f};
    } else if (is("@helmet")) {
        kind = t ? Camo : Hard;
        base = t ? Vec3{0.60f, 0.52f, 0.38f} : Vec3{0.21f, 0.23f, 0.24f};
        c2 = {0.71f, 0.63f, 0.48f};
        c3 = {0.45f, 0.37f, 0.26f};
        c4 = {0.39f, 0.37f, 0.26f};
    } else if (is("@hard")) {
        kind = Hard;
        base = t ? Vec3{0.22f, 0.21f, 0.19f} : Vec3{0.10f, 0.10f, 0.11f};
    } else if (is("@glove")) {
        // Tactical gloves: dark brown-black for T (a tan glove read as a bare hand in first person), black for CT.
        kind = Leather;
        base = t ? Vec3{0.17f, 0.15f, 0.12f} : Vec3{0.11f, 0.11f, 0.12f};
    } else if (is("@pad")) {
        kind = Hard;
        base = t ? Vec3{0.45f, 0.38f, 0.27f} : Vec3{0.15f, 0.15f, 0.16f};
    } else if (is("@sleeve")) {
        // Combat shirt sleeves (first-person arms): arid multi-tone camo for T, ranger green and black for CT.
        kind = Camo;
        if (t) {
            base = {0.60f, 0.52f, 0.38f};
            c2 = {0.38f, 0.29f, 0.19f};
            c3 = {0.40f, 0.41f, 0.28f};
            c4 = {0.76f, 0.70f, 0.55f};
        } else {
            base = {0.25f, 0.28f, 0.22f};
            c2 = {0.13f, 0.15f, 0.11f};
            c3 = {0.36f, 0.37f, 0.29f};
            c4 = {0.06f, 0.07f, 0.06f};
        }
    }
    uint32_t seed = static_cast<uint32_t>(std::hash<std::string>()(name));
    for (int y = 0; y < S; ++y) {
        for (int x = 0; x < S; ++x) {
            float u = (x + 0.5f) / S, v = (y + 0.5f) / S;
            Vec3 c = base;
            float shade = 1.0f;
            if (kind == Fabric || kind == Webbed) {
                float weave = std::sin(u * kTwoPi * 64.0f) * std::sin(v * kTwoPi * 64.0f);
                shade *= 1.0f + 0.05f * weave + 0.16f * (gearFbm(u, v, 8, 4, seed) - 0.5f);
                if (kind == Webbed) {
                    // MOLLE webbing: rows of stitched straps, 2.5 cm apart at the gear's UV scale.
                    float row = std::fmod(v * 10.0f, 1.0f);
                    float col = std::fmod(u * 6.0f, 1.0f);
                    bool strap = row > 0.62f && row < 0.92f;
                    if (strap) shade *= (col < 0.05f ? 0.80f : 0.93f) * (row < 0.66f || row > 0.88f ? 0.90f : 1.0f);
                }
            } else if (kind == Camo) {
                const bool sleeve = is("@sleeve"); // smaller, busier blotches on a shirt
                const int pa = sleeve ? 12 : 4, pb = sleeve ? 24 : 8;
                float n1 = gearFbm(u, v, pa, 4, seed), n2 = gearFbm(u, v, pa, 4, seed + 101u), n3 = gearFbm(u, v, pb, 3, seed + 202u);
                if (n1 > (sleeve ? 0.53f : 0.58f)) c = c2;
                if (n2 > (sleeve ? 0.56f : 0.60f)) c = c3;
                if (n3 > (sleeve ? 0.61f : 0.66f)) c = c4;
                shade *= 1.0f + 0.10f * (gearFbm(u, v, 32, 2, seed + 7u) - 0.5f);
                if (is("@sleeve")) shade *= 1.0f + 0.05f * std::sin(u * kTwoPi * 96.0f) * std::sin(v * kTwoPi * 96.0f); // ripstop weave
            } else if (kind == Hard) {
                shade *= 1.0f + 0.08f * (gearFbm(u, v, 16, 3, seed) - 0.5f) + 0.05f * ((gearHash(x, y, seed) & 255) / 255.0f - 0.5f);
            } else { // leather
                shade *= 1.0f + 0.22f * (gearFbm(u, v, 8, 5, seed) - 0.5f);
                float crease = std::fabs(gearFbm(u, v, 4, 3, seed + 5u) - 0.5f);
                float cq = std::clamp(crease / 0.04f, 0.0f, 1.0f);
                shade *= 1.0f - 0.08f * (1.0f - cq * cq * (3.0f - 2.0f * cq)); // soft creases (hard lines read as contour maps)
            }
            unsigned char* p = &img.px[(size_t(y) * S + x) * 4];
            p[0] = static_cast<unsigned char>(std::clamp(c.x * shade, 0.0f, 1.0f) * 255.0f + 0.5f);
            p[1] = static_cast<unsigned char>(std::clamp(c.y * shade, 0.0f, 1.0f) * 255.0f + 0.5f);
            p[2] = static_cast<unsigned char>(std::clamp(c.z * shade, 0.0f, 1.0f) * 255.0f + 0.5f);
            p[3] = 255;
        }
    }
}

static ID3D11ShaderResourceView* gearTexture(Gpu& gpu, const std::string& name) {
    auto it = gpu.cache.find(name);
    if (it != gpu.cache.end()) return it->second;
    DecodedImage img;
    makeGearImage(name, img);
    ID3D11ShaderResourceView* srv = uploadImage(gpu.device, img);
    gpu.cache[name] = srv;
    return srv;
}

// Faces are seen close up (character screens, the scope): people keep their 2048 px skin and clothes textures.
static constexpr unsigned kHumanTexMax = 2048;

struct ModelLibrary::DecodedCache {
    std::unordered_map<std::string, DecodedImage> images;
};

struct ModelBuilder {
    static void releaseAsset(WeaponAsset& a) {
        releaseParts(a.parts);
        releaseParts(a.magParts);
        releaseParts(a.boltParts);
        releaseParts(a.shellParts);
        a.ok = false;
    }
    static void releaseChar(ModelLibrary::CharacterAsset*& c) {
        if (!c) return;
        releaseParts(c->parts);
        releaseParts(c->fpParts);
        for (auto& row : c->camoAlbedos)
            for (ID3D11ShaderResourceView*& srv : row)
                if (srv) {
                    srv->Release();
                    srv = nullptr;
                }
        c->camoAlbedos.clear();
        delete c;
        c = nullptr;
    }
};

void ModelLibrary::release() {
    for (WeaponAsset& w : weapons_) ModelBuilder::releaseAsset(w);
    ModelBuilder::releaseAsset(knifeT_);
    ModelBuilder::releaseAsset(defuser_);
    ModelBuilder::releaseAsset(optic_);
    for (CharacterAsset*& c : chars_) ModelBuilder::releaseChar(c);
    chars_.clear();
    for (auto& kv : humanTex_)
        if (kv.second) kv.second->Release();
    humanTex_.clear();
    for (auto& kv : sharedTex_)
        if (kv.second) kv.second->Release();
    sharedTex_.clear();
    if (humanDecoded_) humanDecoded_->images.clear();
    if (white_) {
        white_->Release();
        white_ = nullptr;
    }
    device_ = nullptr;
}

bool ModelLibrary::load(ID3D11Device* device, ID3D11DeviceContext* ctx) {
    release();
    if (!device) return false;
    device_ = device;
    ctx_ = ctx;
    HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool comOwned = SUCCEEDED(com);
    IWICImagingFactory* wic = nullptr;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));

    Gpu gpu;
    gpu.device = device;
    gpu.ctx = ctx;
    gpu.wic = wic;
    uint32_t whitePx = 0xFFFFFFFFu;
    D3D11_TEXTURE2D_DESC td{};
    td.Width = td.Height = 1;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sd{&whitePx, 4, 0};
    ID3D11Texture2D* tex = nullptr;
    if (SUCCEEDED(device->CreateTexture2D(&td, &sd, &tex))) {
        device->CreateShaderResourceView(tex, nullptr, &white_);
        tex->Release();
    }
    gpu.white = white_;

    std::string root = modelsRoot();
    struct Item {
        WeaponId id;
        const char* path;
        bool knifeT;
        bool defuser;
    };
    // Weapon models: the guns the user added (tools/wpnbuild.cpp) and the grenades (tools/nadebuild.cpp). Every Counter-Strike
    // weapon model was removed, so the pistol, knife, incendiary, C4 and defuse kit draw the built-in stand-ins (weapon_models.h).
    const Item items[] = {
        {WeaponId::M4A4, "weapons\\models\\m4\\m4.gltf", false, false},
        {WeaponId::Sg553, "weapons\\models\\ar15c\\ar15c.gltf", false, false},
        {WeaponId::M4A1S, "weapons\\models\\tacm4\\tacm4.gltf", false, false},
        {WeaponId::Mp9, "weapons\\models\\mp7\\mp7.gltf", false, false},
        {WeaponId::Mac10, "weapons\\models\\fennec\\fennec.gltf", false, false},
        {WeaponId::Awp, "weapons\\models\\sniper\\sniper.gltf", false, false},
        // Blender-authored tactical handguns (skin-parted slide + magazine) and tanto combat knife.
        {WeaponId::UspS, "weapons\\models\\pistol_tac\\pistol_tac.gltf", false, false},
        {WeaponId::Glock18, "weapons\\models\\pistol_comp\\pistol_comp.gltf", false, false},
        {WeaponId::P250, "weapons\\models\\pistol_comp\\pistol_comp.gltf", false, false},
        {WeaponId::Deagle, "weapons\\models\\deagle\\deagle.gltf", false, false},
        {WeaponId::Knife, "weapons\\models\\knife_tac\\knife_tac.gltf", false, false},
        {WeaponId::Knife, "weapons\\models\\knife_tac\\knife_tac.gltf", true, false},
        // The grenades (tools/nadebuild.cpp): an M67 frag, an M84 flashbang, an M18 smoke and a molotov cocktail.
        {WeaponId::HeGrenade, "weapons\\models\\nade_frag\\nade_frag.gltf", false, false},
        {WeaponId::Flashbang, "weapons\\models\\nade_flash\\nade_flash.gltf", false, false},
        {WeaponId::SmokeGrenade, "weapons\\models\\nade_smoke\\nade_smoke.gltf", false, false},
        {WeaponId::Molotov, "weapons\\models\\nade_molotov\\nade_molotov.gltf", false, false},
    };
    int loaded = 0;
    const ULONGLONG loadStart = GetTickCount64();
    const std::string charDir = characterDir(root);
    // The stock soldiers (slots 0 / 1, worn by anyone without an operator): the first operator of each side.
    const std::string tRel = "desert\\desert.gltf", ctRel = "nightops\\nightops.gltf";
    const std::string tPath = charDir + tRel, ctPath = charDir + ctRel;
    // Load motion capture and editable-human CPU data in the background while weapon textures decode and upload.
    bool mocapOk = gameMotion().ok();
    std::thread mocapThread;
    if (!mocapOk) {
        std::string mocapPath = root + "..\\mocap\\motion.bin";
        mocapThread = std::thread([&mocapOk, mocapPath]() { mocapOk = gameMotion().load(mocapPath); });
    }
    if (!humans_) humans_ = std::make_unique<HumanLibrary>();
    bool humansOk = humans_->ok();
    std::thread humansThread;
    if (!humansOk) {
        std::string humansPath = root + "..\\humans\\human.bin";
        HumanLibrary* hl = humans_.get();
        humansThread = std::thread([&humansOk, hl, humansPath]() { humansOk = hl->load(humansPath); });
    }
    // A first-person gun fills a good part of the screen: weapons keep their full 2048 px textures.
    gpu.maxDim = kWeaponTexMax;
    {
        // Decoding the large texture images is most of the load time: do them all in parallel first.
        std::vector<std::string> images;
        for (const Item& it : items) albedoPaths(root + it.path, images, true); // with the normal and ORM maps
        gpu.prefetch(images);
    }
    for (const Item& it : items) {
        WeaponAsset* dst = it.defuser ? &defuser_ : (it.knifeT ? &knifeT_ : &weapons_[static_cast<int>(it.id)]);
        if (loadWeaponFile(gpu, root + it.path, it.defuser ? WeaponId::None : it.id, *dst)) ++loaded;
    }
    // No fitted rifle optic any more: every rifle in play aims through its own sights (M4A1-S irons, SG 553 built-in
    // scope). The loader for one (loadOpticFile, e.g. the AUG's scope) is kept for guns without sights.
    // Wait for motion capture before characters map their skeletons onto it.
    if (mocapThread.joinable()) mocapThread.join();
    CharacterAsset* terrorists = new CharacterAsset();
    CharacterAsset* counterTerrorists = new CharacterAsset();
    gpu.maxDim = kCharacterTexMax;
    {
        std::vector<std::string> images;
        for (const std::string& p : {tPath, ctPath}) albedoPaths(root + p, images, true);
        gpu.prefetch(images);
    }
    bool tOk = loadCharacterFile(gpu, root + tPath, *terrorists);
    bool ctOk = loadCharacterFile(gpu, root + ctPath, *counterTerrorists);
    if (!tOk) {
        delete terrorists;
        terrorists = nullptr;
    }
    if (!ctOk) {
        delete counterTerrorists;
        counterTerrorists = nullptr;
    }
    chars_ = {terrorists, counterTerrorists};
    charPaths_ = {tRel, ctRel};
    fixedSlots_ = 2;
    if (mocapOk) {
        char mm[160];
        std::snprintf(mm, sizeof(mm), "Vectorpoint mocap: %d clips, T soldier %s, CT soldier %s\n", gameMotion().clipCount(),
                      terrorists && terrorists->moOk ? "mapped" : "procedural",
                      counterTerrorists && counterTerrorists->moOk ? "mapped" : "procedural");
        OutputDebugStringA(mm);
    }

    if (humansThread.joinable()) humansThread.join();

    for (auto& kv : gpu.cache)
        if (kv.second) kv.second->Release();
    if (wic) wic->Release();
    if (comOwned) CoUninitialize();

    char msg[200];
    std::snprintf(msg, sizeof(msg), "Vectorpoint models: %d weapon files, T %s, CT %s, humans %s, mocap %s (%.1f s)\n",
                  loaded, tOk ? "ok" : "missing", ctOk ? "ok" : "missing", humansOk ? "ok" : "missing",
                  mocapOk ? "ok" : "missing", static_cast<double>(GetTickCount64() - loadStart) / 1000.0);
    OutputDebugStringA(msg);
    return loaded > 0;
}

const WeaponAsset* ModelLibrary::weapon(WeaponId id, Team team) const {
    if (id == WeaponId::Knife && team == Team::T && knifeT_.ok) return &knifeT_;
    int i = static_cast<int>(id);
    if (i <= 0 || i >= static_cast<int>(WeaponId::Count)) return nullptr;
    return weapons_[i].ok ? &weapons_[i] : nullptr;
}

bool ModelLibrary::hasCharacter(int slot) const {
    const CharacterAsset* c = character(slot);
    return c && c->ok;
}

bool ModelLibrary::loadLevelModel(const std::string& relPath, std::vector<ModelPart>& out, bool sharedTextures,
                                  LoadProgressFn progress) {
    releaseLevelModel(out);
    if (!device_ || relPath.empty()) return false;
    const std::string path = modelsRoot() + relPath;
    if (progress) progress(0.02f, "Reading map geometry archive...");
    GltfBin bin;
    if (!openGltf(path, bin)) return false;
    HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool comOwned = SUCCEEDED(com);
    Gpu gpu;
    gpu.device = device_;
    gpu.ctx = ctx_;
    gpu.white = white_;
    gpu.maxDim = 2048; // a wall's texture spans a whole room
    if (sharedTextures) gpu.shared = &sharedTex_;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&gpu.wic));
    std::vector<std::string> images;
    albedoPaths(path, images, true);
    LoadProgressFn texProg;
    if (progress) {
        texProg = [&](float f, const char* s) { progress(0.05f + 0.60f * clampf(f, 0.0f, 1.0f), s); };
    }
    gpu.prefetch(images, texProg);
    // Lamps, light diffusers and signs glow above their baked colour (they bloom like the light panels).
    auto glow = [](const std::string& n) {
        if (contains(n, "Ceiling_Lamp") || n == "Traslucent") return 2.5f;
        if (contains(n, "Emission")) return 3.0f;
        if (contains(n, "Exit_Sign") || contains(n, "Exit_Traslucent")) return 2.5f;
        return 0.0f;
    };
    const bool isLit = bin.root.key("asset").key("extras").find("lit") != nullptr &&
                       bin.root.key("asset").key("extras").key("lit").b;
    size_t totalPrims = 0, donePrims = 0;
    for (const J& mesh : bin.root.key("meshes").a) totalPrims += mesh.key("primitives").a.size();
    for (const J& mesh : bin.root.key("meshes").a) {
        for (const J& prim : mesh.key("primitives").a) {
            ++donePrims;
            if (progress && totalPrims > 0 && (donePrims == 1 || donePrims % 6 == 0 || donePrims == totalPrims)) {
                char buf[96];
                std::snprintf(buf, sizeof(buf), "Uploading map meshes (%zu / %zu)...", donePrims, totalPrims);
                progress(0.65f + 0.34f * static_cast<float>(donePrims) / static_cast<float>(totalPrims), buf);
            }
            if (prim.inum("mode", 4) != 4) continue;
            const J& at = prim.key("attributes");
            std::vector<float> pos, nrm, uv;
            std::vector<uint32_t> idx;
            if (!readVec(bin, at.inum("POSITION", -1), 3, pos) || !readIndices(bin, prim.inum("indices", -1), idx)) continue;
            readVec(bin, at.inum("NORMAL", -1), 3, nrm);
            readVec(bin, at.inum("TEXCOORD_0", -1), 2, uv);
            std::vector<StaticVert> verts(pos.size() / 3);
            for (size_t i = 0; i < verts.size(); ++i) {
                StaticVert& v = verts[i];
                v.px = pos[i * 3];
                v.py = pos[i * 3 + 1];
                v.pz = pos[i * 3 + 2];
                const bool hasN = nrm.size() >= pos.size();
                v.nx = hasN ? nrm[i * 3] : 0.0f;
                v.ny = hasN ? nrm[i * 3 + 1] : 1.0f;
                v.nz = hasN ? nrm[i * 3 + 2] : 0.0f;
                v.u = uv.size() >= verts.size() * 2 ? uv[i * 2] : 0.0f;
                v.v = uv.size() >= verts.size() * 2 ? uv[i * 2 + 1] : 0.0f;
                v.r = v.g = v.b = v.a = 1.0f;
            }
            ModelPart part;
            if (!gpu.mesh(verts, idx, part)) continue;
            const int mat = prim.inum("material", -1);
            part.albedo = albedoFor(gpu, bin, materialBaseTex(bin.root, mat));
            if (part.albedo) part.albedo->AddRef();
            part.normal = mapFor(gpu, bin, materialNormalTex(bin.root, mat));
            part.normalY = 1;
            part.orm = mapFor(gpu, bin, materialOrmTex(bin.root, mat));
            part.ormKind = part.orm ? 1 : 0;
            const J& mats = bin.root.key("materials");
            if (mat >= 0 && mat < static_cast<int>(mats.a.size())) {
                if (const J* pbr = mats.a[mat].find("pbrMetallicRoughness")) {
                    if (const J* rf = pbr->find("roughnessFactor")) part.rough = clampf(static_cast<float>(rf->n), 0.05f, 1.0f);
                    if (const J* mf = pbr->find("metallicFactor")) part.metal = clampf(static_cast<float>(mf->n), 0.0f, 1.0f);
                }
            }
            part.alpha = materialAlpha(bin.root, mat);
            part.cutout = materialAlphaMode(bin.root, mat) == "MASK";
            part.emissive = glow(materialName(bin.root, mat));
            part.lit = isLit;
            materialTint(bin.root, mat, part.tint); // (props without a texture; lit level models also use tint)
            out.push_back(part);
        }
    }
    for (auto& kv : gpu.cache)
        if (kv.second) kv.second->Release();
    if (gpu.wic) gpu.wic->Release();
    if (comOwned) CoUninitialize();
    return !out.empty();
}

void ModelLibrary::releaseLevelModel(std::vector<ModelPart>& parts) { releaseParts(parts); }

bool ModelLibrary::loadRigidModel(const std::string& relPath, std::vector<ModelPart>& out, std::vector<std::string>& names) {
    releaseParts(out);
    names.clear();
    if (!device_ || relPath.empty()) return false;
    const std::string path = modelsRoot() + relPath;
    GltfBin bin;
    if (!openGltf(path, bin)) return false;
    HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool comOwned = SUCCEEDED(com);
    Gpu gpu;
    gpu.device = device_;
    gpu.ctx = ctx_;
    gpu.white = white_;
    gpu.maxDim = kCharacterTexMax;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&gpu.wic));
    std::vector<std::string> images;
    albedoPaths(path, images, true);
    gpu.prefetch(images);
    for (const J& mesh : bin.root.key("meshes").a) {
        const std::string name = mesh.str("name");
        for (const J& prim : mesh.key("primitives").a) {
            if (prim.inum("mode", 4) != 4) continue;
            const J& at = prim.key("attributes");
            std::vector<float> pos, nrm, uv;
            std::vector<uint32_t> idx;
            if (!readVec(bin, at.inum("POSITION", -1), 3, pos) || !readIndices(bin, prim.inum("indices", -1), idx)) continue;
            readVec(bin, at.inum("NORMAL", -1), 3, nrm);
            readVec(bin, at.inum("TEXCOORD_0", -1), 2, uv);
            std::vector<StaticVert> verts(pos.size() / 3);
            for (size_t i = 0; i < verts.size(); ++i) {
                StaticVert& v = verts[i];
                v.px = pos[i * 3];
                v.py = pos[i * 3 + 1];
                v.pz = pos[i * 3 + 2];
                const bool hasN = nrm.size() >= pos.size();
                v.nx = hasN ? nrm[i * 3] : 0.0f;
                v.ny = hasN ? nrm[i * 3 + 1] : 1.0f;
                v.nz = hasN ? nrm[i * 3 + 2] : 0.0f;
                v.u = uv.size() >= verts.size() * 2 ? uv[i * 2] : 0.0f;
                v.v = uv.size() >= verts.size() * 2 ? uv[i * 2 + 1] : 0.0f;
                v.r = v.g = v.b = v.a = 1.0f;
            }
            ModelPart part;
            if (!gpu.mesh(verts, idx, part)) continue;
            const int mat = prim.inum("material", -1);
            part.albedo = albedoFor(gpu, bin, materialBaseTex(bin.root, mat));
            if (part.albedo) part.albedo->AddRef();
            part.normal = mapFor(gpu, bin, materialNormalTex(bin.root, mat));
            part.normalY = 1;
            part.orm = mapFor(gpu, bin, materialOrmTex(bin.root, mat));
            part.ormKind = part.orm ? 1 : 0;
            part.rough = 0.5f;
            part.metal = 0.3f;
            materialTint(bin.root, mat, part.tint);
            out.push_back(part);
            names.push_back(name);
        }
    }
    for (auto& kv : gpu.cache)
        if (kv.second) kv.second->Release();
    if (gpu.wic) gpu.wic->Release();
    if (comOwned) CoUninitialize();
    return !out.empty();
}

bool ModelLibrary::characterOwnViewArms(int slot) const {
    const CharacterAsset* c = character(slot);
    return c && c->ok && c->ownViewArms;
}

bool ModelLibrary::characterMechanical(int slot) const {
    const CharacterAsset* c = character(slot);
    return c && c->ok && c->mechanical;
}

bool ModelLibrary::characterModular(int slot) const {
    const CharacterAsset* c = character(slot);
    return c && c->ok && c->modular;
}

ID3D11ShaderResourceView* ModelLibrary::characterCamoAlbedo(int slot, int camoIndex, int camoGroup) const {
    const CharacterAsset* c = character(slot);
    if (!c || !c->ok || camoIndex < 0 || camoIndex >= static_cast<int>(c->camoAlbedos.size())) return nullptr;
    const auto& row = c->camoAlbedos[camoIndex];
    if (camoGroup < 0 || camoGroup >= static_cast<int>(row.size())) return nullptr;
    return row[camoGroup];
}

const ModelLibrary::CharacterAsset* ModelLibrary::character(int slot) const {
    if (slot < 0 || slot >= static_cast<int>(chars_.size())) return nullptr;
    return chars_[slot];
}

const std::vector<ModelPart>& ModelLibrary::characterParts(int slot) const {
    static const std::vector<ModelPart> empty;
    const CharacterAsset* c = character(slot);
    return (c && c->ok) ? c->parts : empty;
}

float ModelLibrary::characterScale(int slot) const {
    const CharacterAsset* c = character(slot);
    return (c && c->ok) ? c->scale : 1.0f;
}

float ModelLibrary::characterBodyScale(int slot) const {
    const CharacterAsset* c = character(slot);
    return (c && c->ok && c->moOk) ? std::max(0.05f, c->scale * c->moScale) : 1.0f;
}

float ModelLibrary::characterFoot(int slot) const {
    const CharacterAsset* c = character(slot);
    return (c && c->ok) ? c->foot : 0.0f;
}

static float sstep(float x) {
    x = clampf(x, 0.0f, 1.0f);
    return x * x * (3.0f - 2.0f * x);
}

static float frac1(float x) { return x - std::floor(x); }

// How far a planted ankle can sit in front of / behind the hip. The legs are nearly straight in the bind
// pose, so reach comes from the pelvis dropping at contact; the rear foot gets extra from the heel lifting.
struct GaitLimits {
    float run, beta, front, back;
};

static GaitLimits gaitLimits(float speed, float duck) {
    GaitLimits g;
    duck = clampf(duck, 0.0f, 1.0f);
    g.run = sstep((speed - 1.7f) / 2.7f);
    g.beta = lerpf(0.60f, 0.32f, g.run);
    float contactDrop = 0.012f + 0.045f + 0.045f * g.run + lerpf(0.020f, 0.007f, g.run) + 0.40f * duck;
    float hip = 0.882f - contactDrop;
    const float leg = 0.880f;
    float reach = std::sqrt(std::max(0.0f, leg * leg - hip * hip));
    g.front = std::min(reach, lerpf(0.44f, 0.30f, duck));
    g.back = g.front + 0.05f + 0.04f * g.run;
    return g;
}

static Vec3 xformRow(const Vec3& v, const Mat4& m) {
    return {v.x * m.m[0][0] + v.y * m.m[1][0] + v.z * m.m[2][0] + m.m[3][0],
            v.x * m.m[0][1] + v.y * m.m[1][1] + v.z * m.m[2][1] + m.m[3][1],
            v.x * m.m[0][2] + v.y * m.m[1][2] + v.z * m.m[2][2] + m.m[3][2]};
}

static Mat4 transl(const Vec3& t) { return Mat4::translation(t.x, t.y, t.z); }

static Vec3 lerpv3(const Vec3& a, const Vec3& b, float t) { return a + (b - a) * t; }

WeaponHold computeWeaponHold(const wm::Rig& rig, WeaponCategory cat, const CharacterMotion& mo, float pitch, float aim,
                             float kick, float gait, float gaitPhase, float sprint, float tacSprint, float slide) {
    WeaponHold h;
    // Character landmarks (pre-scale, engine axes): right shoulder joint ~(0.18, 1.57, -0.09), eyes ~1.84.
    const Vec3 shoulderR{0.16f, 1.54f, -0.07f};
    // The loader puts the muzzle at the bbox front and the sight 40% back from it, so the butt end is:
    float stockZ = (rig.sight.z - 0.4f * rig.muzzle.z) / 0.6f;
    float stockLen = rig.grip.z - stockZ;
    bool longGun = cat == WeaponCategory::Rifle || cat == WeaponCategory::Sniper || cat == WeaponCategory::Shotgun ||
                   cat == WeaponCategory::SMG;
    bool shouldered = longGun && stockLen > 0.15f;
    bool compact = longGun && !shouldered; // stockless SMG (MAC-10): held out like a big pistol

    Vec3 anchorW = rig.grip; // weapon-space point placed at anchorC
    Vec3 anchorC{0.12f, 1.20f, 0.20f};
    Vec3 pivot = shoulderR;  // aim pitch swings the weapon about this point
    Vec3 leftW = rig.grip;
    float rest = 0.0f, yawIn = 0.0f, pitchK = 1.0f;

    if (shouldered) {
        // Butt in the shoulder pocket (just inside and in front of the shoulder joint, a little below it),
        // muzzle slightly down at rest, toed in toward the eye line. Scoping shrugs the stock up to the cheek.
        anchorW = {0.0f, rig.grip.y + 0.05f, stockZ + 0.02f};
        pivot = lerpv3({0.13f, 1.47f, -0.06f}, {0.10f, 1.53f, -0.05f}, aim);
        anchorC = pivot;
        rest = 0.05f * (1.0f - aim);
        yawIn = -0.04f;
        // Support hand on the handguard; IK drives the wrist, which sits under and behind the palm.
        // Capped so long barrels (AWP, M4A1-S) don't pull the support arm out of reach.
        Vec3 toFore = rig.fore - rig.grip;
        float foreLen = length(toFore);
        float reach = std::min(0.72f * foreLen, 0.27f);
        Vec3 fore = foreLen > 1e-4f ? rig.grip + toFore * (reach / foreLen) : rig.grip;
        leftW = fore + Vec3{-0.045f, -0.055f, -0.05f};
        h.ikLeft = rig.twoHanded;
        h.twist = 0.45f;
    } else if (cat == WeaponCategory::Pistol || compact) {
        // Two-handed, arms pushed out to just below eye line; the support hand wraps the firing hand.
        anchorC = compact ? Vec3{0.09f, 1.34f, 0.32f} : Vec3{0.07f, 1.40f, 0.36f};
        rest = 0.03f;
        leftW = compact ? rig.grip + (rig.fore - rig.grip) * 0.8f + Vec3{-0.04f, -0.05f, -0.03f}
                        : rig.grip + Vec3{-0.045f, -0.035f, -0.015f};
        h.ikLeft = true;
        h.twist = 0.10f;
    } else if (cat == WeaponCategory::Melee) {
        anchorC = {0.20f, 1.10f, 0.26f}; // knife low and forward, blade angled down
        rest = 0.25f;
        pitchK = 0.35f;
    } else if (cat == WeaponCategory::Grenade) {
        anchorC = {0.20f, 1.30f, 0.16f}; // cocked by the shoulder, ready to throw
        pitchK = 0.5f;
    } else if (cat == WeaponCategory::Bomb) {
        anchorC = {0.10f, 1.12f, 0.25f}; // carried at the waist in both hands
        pivot = {0.0f, 1.30f, 0.0f};
        pitchK = 0.0f;
        leftW = {-rig.grip.x, rig.grip.y, rig.grip.z};
        h.ikLeft = true;
    }

    // Sprinting & Tactical Sprint: regular sprint carries the gun low across the chest; Tactical Sprint lifts the rifle
    // into an athletic high-ready muzzle-up carry with faster stride pumping.
    const float sp = clampf(sprint, 0.0f, 1.0f) * (1.0f - aim);
    const float ts = clampf(tacSprint, 0.0f, 1.0f) * sp;
    const float sl = clampf(slide, 0.0f, 1.0f);
    if (sp > 0.0f) {
        if (shouldered) {
            anchorC = anchorC + lerpv3(Vec3{-0.05f, -0.10f, 0.10f}, Vec3{-0.02f, 0.06f, 0.09f}, ts) * sp;
            rest += lerpf(0.55f, -0.76f, ts) * sp;
            yawIn += lerpf(-0.55f, -0.40f, ts) * sp;
        } else if (cat == WeaponCategory::Pistol || compact) {
            anchorC = anchorC + Vec3{0.0f, -0.18f, -0.14f} * sp;
            rest += lerpf(0.70f, -0.45f, ts) * sp;
        }
        const float pump = sp * clampf(gait, 0.0f, 1.0f) * (1.0f + 0.35f * ts);
        anchorC = anchorC + Vec3{0.032f * std::sin(gaitPhase), -0.022f * std::cos(gaitPhase * 2.0f),
                                 0.028f * std::cos(gaitPhase)} * pump;
        rest += 0.065f * std::cos(gaitPhase * 2.0f) * pump;
        yawIn += 0.08f * std::sin(gaitPhase) * pump;
        pitchK = lerpf(pitchK, 0.25f, sp);
    }
    if (sl > 0.0f) {
        // Tactical Slide: keep weapon combat-ready, lowered and canted along the torso.
        anchorC = anchorC + Vec3{-0.03f, -0.05f, 0.06f} * sl;
    }

    Vec3 kickOff{0.0f, 0.01f * kick, -0.035f * kick};
    float roll = -0.6f * mo.leanSide + (0.03f + 0.05f * sp) * gait * std::sin(gaitPhase) * (1.0f - aim) +
                 lerpf(0.45f, 0.28f, ts) * sp * (shouldered ? 1.0f : 0.0f) - 0.42f * sl * (1.0f - 0.5f * aim);
    // poseCharacter bends spine_1 by 22% of the look pitch; carry the hold through the same bend so the
    // shoulders and weapon stay together, and leave the rest of the pitch to the weapon itself.
    const float spineK = 0.22f;
    Vec3 spineC = Vec3{0.0f, 1.214f, -0.058f} + mo.pelvis;
    h.gun = transl(anchorW * -1.0f) * Mat4::rotationX(rest) * Mat4::rotationY(yawIn) * transl(anchorC - pivot) *
            Mat4::rotationX(-pitch * (pitchK - spineK) - 0.10f * kick) * Mat4::rotationZ(roll) *
            transl(pivot + mo.chest + kickOff - spineC) * Mat4::rotationX(-pitch * spineK) * transl(spineC);
    h.handR = xformRow(rig.grip, h.gun);
    h.handL = xformRow(leftW, h.gun);
    return h;
}

// Motion capture input for a character whose body is `bodyScale` world metres per capture metre.
static MotionInput mocapInput(const CharacterAnim& a, float bodyScale) {
    MotionInput in;
    float bs = std::max(bodyScale, 0.05f);
    in.speed = a.speed / bs;
    in.dir = toGltf(yawEngine(a.moveDir, -a.hipTurn)); // travel relative to the (turned) hips
    in.gait = a.gait;
    in.duck = a.duck;
    in.phase = a.gaitPhase / kTwoPi;
    in.idleTime = a.time;
    in.cycle = a.strideLen / bs;
    in.armed = a.armed ? 1.0f : 0.0f;
    in.walkUpTo = walkGaitTop(a.sprint) / bs;
    return in;
}

// Procedural touches on top of the capture (engine axes): the deep crouch the game's hull wants (the capture's
// crouched style is a stooped sneak), the landing dip, recoil, leaning into turns and into a fast run.
struct MocapExtras {
    Vec3 pelvis{};
    float leanFwd = 0.0f, leanSide = 0.0f;
};

static MocapExtras mocapExtras(const CharacterAnim& a, float run) {
    MocapExtras e;
    float duck = clampf(a.duck, 0.0f, 1.0f), land = clampf(a.land, 0.0f, 1.35f), air = clampf(a.air, 0.0f, 1.0f);
    float gait = clampf(a.gait, 0.0f, 1.0f);
    float still = (1.0f - gait) * (1.0f - air);
    // Hard-braking knee/hip sink when planting feet to stop from a sprint.
    float brake = clampf((-a.accel.z - 2.0f) / 8.0f, 0.0f, 1.0f) * (1.0f - air);
    // Subtle living idle weight-shift and breathing when standing still.
    float idleShiftX = 0.014f * std::sin(a.time * 0.92f) * still * (1.0f - 0.6f * a.aim);
    float idleBreathY = 0.005f * std::sin(a.time * 1.55f) * still;
    // Explosive jump launch lifts hips slightly; landing compresses deeply proportional to impact velocity.
    float jumpLift = 0.055f * clampf(a.vertVel / 6.5f, 0.0f, 1.0f) * air;
    float tactLean = clampf(a.lean, -1.0f, 1.0f) * (1.0f - air);
    float tacSp = clampf(a.tacSprint, 0.0f, 1.0f) * (1.0f - air);
    float sl = clampf(a.slide, 0.0f, 1.0f) * (1.0f - air);
    const float duckDrop = (0.38f - 0.04f * gait) * duck * (1.0f - sl) + 0.52f * sl;
    e.pelvis = {idleShiftX + 0.07f * tactLean,
                -duckDrop - 0.20f * land - 0.055f * brake + jumpLift + idleBreathY - 0.025f * std::fabs(tactLean),
                -0.03f * duck * (1.0f - sl) - 0.14f * sl - 0.05f * land};
    // Upright human posture: capture already provides natural ~2..6 deg walk/run pitch and ~12 deg crouch pitch.
    // Add subtle athletic sprint drive, stronger Tactical Sprint drive, Tactical Slide lean-back, and landing absorption.
    float accelLean = clampf(a.accel.z * 0.008f, -0.05f, 0.06f) * (1.0f - air);
    float crouchLean = 0.025f * duck * (0.45f + 0.55f * gait) * (1.0f - air) * (1.0f - sl);
    float airPitch = (lerpf(0.06f, -0.04f, clampf(a.vertVel / 7.0f, 0.0f, 1.0f)) + 0.14f * duck) * air;
    e.leanFwd = (0.035f * run + 0.085f * tacSp) * (1.0f - 0.6f * duck) * (1.0f - sl) - 0.30f * sl +
                accelLean * (1.0f - sl) + crouchLean + 0.10f * land - 0.05f * a.kick + airPitch;
    // Centripetal turn banking (proportional to v * yawRate) + lateral acceleration lean + tactical corner lean (~20 deg).
    float bank = clampf(a.speed * a.turn * 0.016f + a.turn * 0.018f, -0.18f, 0.18f);
    float latInert = clampf(a.accel.x * 0.014f, -0.09f, 0.09f);
    e.leanSide = (bank * gait + latInert) * (1.0f - air) + 0.35f * tactLean - 0.14f * sl;
    return e;
}

float characterStrideLength(float speed, float duck, const Vec3& moveDir, float walkUpTo, float bodyScale) {
    if (mocapEnabled()) {
        float bs = std::max(0.05f, bodyScale);
        return gameMotion().timing(speed / bs, duck, toGltf(moveDir), walkUpTo / bs).cycle * bs;
    }
    GaitLimits g = gaitLimits(speed, duck);
    float natural = 1.15f + 0.34f * speed;
    return std::min(natural, (g.front + g.back) / g.beta);
}

CharacterMotion computeCharacterMotion(const CharacterAnim& a) {
    CharacterMotion m;

    if (a.alive && mocapEnabled()) {
        // The captured body, measured where the weapon rests on it: the hips and the shoulders (the butt sits in
        // the shoulder pocket), plus the procedural extras. Reference body: one model unit per capture metre.
        const MotionLibrary& ml = gameMotion();
        MotionPose mp;
        ml.sample(mocapInput(a, 1.0f), mp);
        const MocapExtras ex = mocapExtras(a, mp.run);
        Vec3 sh = (mp.pos[MjShoulderL] + mp.pos[MjShoulderR]) * 0.5f;
        Vec3 restSh = (ml.standPos(MjShoulderL) + ml.standPos(MjShoulderR)) * 0.5f;
        Vec3 line = toGltf(mp.pos[MjShoulderR] - mp.pos[MjShoulderL]); // engine axes: toward the right shoulder
        Vec3 trunk = toGltf(mp.pos[MjNeck] - mp.pos[MjHips]);
        m.pelvis = toGltf(mp.pos[MjHips] - ml.standPos(MjHips)) + ex.pelvis;
        m.leanSide = std::atan2(-line.y, std::max(0.05f, line.x)) + ex.leanSide;
        m.leanFwd = std::atan2(trunk.z, std::max(0.05f, trunk.y)) + ex.leanFwd;
        const float h = 0.31f;
        m.chest = toGltf(sh - restSh) + ex.pelvis +
                  Vec3{h * std::sin(ex.leanSide), -h * (1.0f - std::cos(ex.leanFwd)), h * std::sin(ex.leanFwd)};
        for (int s = 0; s < 2; ++s) {
            m.foot[s] = toGltf(mp.ankle[s] - ml.standPos(s == 0 ? MjAnkleL : MjAnkleR));
            m.planted[s] = mp.planted[s];
        }
        return m;
    }

    if (!a.alive) {
        // Collapse: the knees give first, the torso folds toward the fall, then the whole body topples
        // with accelerating rotation, slaps the ground and rebounds slightly before settling.
        float t = std::max(0.0f, a.deathT);
        m.buckle = sstep(t / 0.28f);
        float ft = clampf((t - 0.10f) / 0.58f, 0.0f, 1.0f);
        float fall = ft * ft;
        if (t > 0.68f) {
            float b = clampf((t - 0.68f) / 0.32f, 0.0f, 1.0f);
            fall = 1.0f - 0.06f * std::sin(kPi * b) * (1.0f - b);
        }
        m.fall = fall;
        float bent = m.buckle * (1.0f - 0.8f * std::min(fall, 1.0f));
        m.pelvis = {0.03f * a.deathSide * bent, -0.36f * bent, -0.05f * a.fallDir * bent};
        m.leanFwd = (a.fallDir > 0.0f ? 0.50f : -0.32f) * m.buckle * (1.0f - 0.55f * std::min(fall, 1.0f));
        m.leanSide = 0.20f * a.deathSide * m.buckle;
        m.foot[0] = {-0.03f * m.buckle, 0.0f, 0.12f * m.buckle * a.fallDir};
        m.foot[1] = {0.04f * m.buckle, 0.0f, -0.05f * m.buckle * a.fallDir};
        m.chest = m.pelvis;
        return m;
    }

    float w = clampf(a.gait, 0.0f, 1.0f);
    float duck = clampf(a.duck, 0.0f, 1.0f);
    float air = clampf(a.air, 0.0f, 1.0f);
    const GaitLimits lim = gaitLimits(a.speed, duck);
    float run = lim.run;
    Vec3 dir = a.moveDir;
    dir.y = 0.0f;
    if (length(dir) < 1e-3f) dir = {0, 0, 1};
    dir = normalize(dir);
    float fwd = dir.z, side = dir.x;

    // Stance fraction shrinks as walking turns into running; the planted foot moves back exactly as far
    // as the body travels during stance so it stays locked to the ground.
    float beta = lim.beta;
    float cyc = a.gaitPhase / kTwoPi;
    float stride = std::min(a.strideLen, (lim.front + lim.back) / beta);
    float excursion = stride * beta;                       // ground covered while one foot is planted
    float halfStride = 0.5f * excursion * w;
    float center = 0.5f * (lim.front - lim.back) * excursion / (lim.front + lim.back) * w; // stance sits behind the hip
    float lift = lerpf(0.09f, 0.22f, run) * w * (1.0f - 0.55f * duck);
    float pitchScale = 0.35f + 0.65f * std::fabs(fwd);

    for (int s = 0; s < 2; ++s) {
        bool left = s == 0;
        float ph = frac1(cyc + (left ? 0.5f : 0.0f));
        float along = 0.0f, up = 0.0f, pitch = 0.0f, toe = 0.0f;
        float toeOffPitch = 0.55f * w;
        if (ph < beta) {
            // Stance: heel strike -> flat -> heel rises and the foot rolls over the toes.
            float u = ph / beta;
            along = halfStride * (1.0f - 2.0f * u);
            float strike = 1.0f - sstep(u / 0.2f);
            float roll = sstep((u - 0.62f) / 0.38f);
            pitch = -0.25f * w * strike + toeOffPitch * roll;
            toe = 0.6f * w * roll;
            up = 0.10f * std::sin(std::max(0.0f, pitch));
        } else {
            // Swing: foot peels off, knee drives forward, toes lift before the next strike.
            float u = (ph - beta) / (1.0f - beta);
            along = -halfStride + 2.0f * halfStride * sstep(u) - 0.10f * run * w * std::sin(kPi * u) * (1.0f - u);
            up = lift * std::sin(kPi * std::pow(u, 0.8f)) + 0.10f * std::sin(toeOffPitch) * (1.0f - sstep(u / 0.3f));
            pitch = toeOffPitch * (1.0f - sstep(u / 0.4f)) - 0.25f * w * sstep((u - 0.65f) / 0.35f);
            toe = 0.6f * w * (1.0f - sstep(u / 0.25f));
        }
        Vec3 foot = dir * (along + center) + Vec3{0.0f, up, 0.0f};
        foot.x += (left ? -1.0f : 1.0f) * 0.035f * std::fabs(side) * w; // wider base when strafing
        pitch *= pitchScale;

        // Crouch: staggered stance, rear heel up on its toes.
        Vec3 crouch = left ? Vec3{-0.03f, 0.0f, 0.12f} : Vec3{0.03f, 0.0f, -0.08f};
        foot = foot + crouch * (duck * (1.0f - 0.5f * w));
        if (!left) {
            pitch += 0.45f * duck * (1.0f - w);
            toe += 0.45f * duck * (1.0f - w);
        }

        // Airborne: knees tuck on the way up, legs reach for the ground on the way down.
        float reach = clampf(-a.vertVel / 6.0f, 0.0f, 1.0f);
        Vec3 tuck = left ? Vec3{0.0f, 0.30f, 0.12f} : Vec3{0.0f, 0.17f, -0.10f};
        tuck = tuck * lerpf(1.0f, 0.45f, reach);
        foot = foot + (tuck - foot) * air;
        pitch = lerpf(pitch, 0.35f, air);
        toe = lerpf(toe, 0.0f, air);

        m.foot[s] = foot;
        m.footPitch[s] = pitch;
        m.toeBend[s] = toe;
    }

    // Pelvis: lowest at double support when walking, mid-stance when running; shifts over the stance leg.
    float lowAt = lerpf(0.0f, beta * 0.5f, run);
    float bob = lerpf(0.020f, 0.040f, run) * w * (1.0f - 0.5f * duck) * (1.0f - air);
    float sway = lerpf(0.028f, 0.010f, run) * w * (1.0f - 0.5f * duck);
    float idle = 1.0f - w;
    m.pelvis.y = -0.012f - 0.045f * w - 0.045f * run * w - bob * (0.5f + 0.5f * std::cos(kTwoPi * 2.0f * (cyc - lowAt)));
    m.pelvis.x = sway * std::cos(kTwoPi * (cyc - beta * 0.5f)) + 0.012f * idle * std::sin(a.time * 0.47f);
    m.pelvis.y -= 0.40f * duck + 0.14f * clampf(a.land, 0.0f, 1.0f);
    m.pelvis.z -= 0.05f * duck;
    m.hipYaw = lerpf(0.10f, 0.15f, run) * w * std::cos(kTwoPi * cyc) * fwd * (1.0f - air);

    float leanMove = fwd >= 0.0f ? (0.03f + 0.08f * run) * fwd : 0.03f * fwd;
    m.leanFwd = leanMove * w + 0.18f * duck + 0.10f * clampf(a.land, 0.0f, 1.0f) - 0.05f * a.kick + 0.05f * air;
    m.leanSide = 0.09f * run * w * side + clampf(a.turn * 0.05f, -0.14f, 0.14f) * w + 0.35f * clampf(a.lean, -1.0f, 1.0f) * (1.0f - air);
    m.breath = std::sin(a.time * (1.55f + 0.9f * run)) * (0.6f + 0.6f * run);

    // Shoulder displacement from the lean as poseCharacter spreads it over four vertebrae (effective lever
    // ~0.31 m above the pelvis rather than the full 0.45 m shoulder height).
    const float h = 0.31f;
    m.chest = m.pelvis + Vec3{h * std::sin(m.leanSide), -h * (1.0f - std::cos(m.leanFwd)) + 0.004f * m.breath,
                              h * std::sin(m.leanFwd)};
    return m;
}

// Rotates joint j (and everything below it) about a world axis through the joint.
static void rotateJoint(const ModelLibrary::CharacterAsset* ch, std::vector<CMat>& world, int j, const Vec3& axis, float ang) {
    if (j < 0 || j >= ch->count || length(axis) < 1e-6f || std::fabs(ang) < 1e-5f) return;
    CMat old = world[j];
    Vec3 p = cpos(old);
    world[j] = cmul(cmul(cmul(ctrans(p), caxis(axis, ang)), ctrans(p * -1.0f)), old);
    CMat delta = cmul(world[j], cinverseRigid(old));
    std::vector<int> stack = ch->children[j];
    for (size_t s = 0; s < stack.size(); ++s) {
        int c = stack[s];
        world[c] = cmul(delta, world[c]);
        stack.insert(stack.end(), ch->children[c].begin(), ch->children[c].end());
    }
}

// Curls one hand's fingers: grip 1 = closed round a grip or handguard, ~0.3 = a relaxed hand. A trigger hand keeps
// the index finger straighter, resting on the trigger. Bind frames are rotation-free, so the hand's world rotation
// carries the bind-space curl axes into place.
static void curlFingers(const ModelLibrary::CharacterAsset* ch, std::vector<CMat>& world, int side, float grip, bool trigger) {
    if (!ch->hasFingers) return;
    int hand = side == 0 ? ch->handL : ch->handR;
    if (hand < 0) return;
    const CMat& hm = world[hand];
    auto toWorld = [&](const Vec3& a) {
        return Vec3{hm.m[0][0] * a.x + hm.m[0][1] * a.y + hm.m[0][2] * a.z, hm.m[1][0] * a.x + hm.m[1][1] * a.y + hm.m[1][2] * a.z,
                    hm.m[2][0] * a.x + hm.m[2][1] * a.y + hm.m[2][2] * a.z};
    };
    static const float kFull[5][3] = {{0.30f, 0.40f, 0.35f}, {0.95f, 1.15f, 0.75f}, {1.00f, 1.20f, 0.80f},
                                      {1.05f, 1.20f, 0.80f}, {1.10f, 1.15f, 0.75f}};
    static const float kTrigger[3] = {0.45f, 0.65f, 0.35f};
    for (int f = 0; f < 5; ++f) {
        Vec3 axis = toWorld(ch->curlAxis[side][f]);
        for (int k = 0; k < 3; ++k) {
            float a = (f == 1 && trigger) ? kTrigger[k] : kFull[f][k];
            // From a relaxed bind pose the fingers are partly closed already: curl the rest of the way.
            rotateJoint(ch, world, ch->finger[side][f][k], axis, std::max(0.0f, a * grip - ch->bindCurl[side][f][k]));
        }
    }
}

// Lays bone j's direction `from` onto `to` (world space), carrying its children.
static void alignBoneW(const ModelLibrary::CharacterAsset* ch, std::vector<CMat>& world, int j, const Vec3& from, const Vec3& to) {
    float lf = length(from), lt = length(to);
    if (lf < 1e-5f || lt < 1e-5f) return;
    Vec3 f = from / lf, t = to / lt;
    Vec3 axis = cross(f, t);
    float s = length(axis);
    if (s < 1e-6f) return;
    rotateJoint(ch, world, j, axis, std::atan2(s, dot(f, t)));
}

// Analytic two-bone IK: the middle joint bends toward `pole` (a direction).
static void twoBoneW(const ModelLibrary::CharacterAsset* ch, std::vector<CMat>& world, int upper, int lower, int end,
                     const Vec3& target, const Vec3& pole) {
    if (upper < 0 || lower < 0 || end < 0) return;
    Vec3 a = cpos(world[upper]), b = cpos(world[lower]), c = cpos(world[end]);
    float l1 = length(b - a), l2 = length(c - b);
    Vec3 toT = target - a;
    float d = length(toT);
    if (l1 < 1e-4f || l2 < 1e-4f || d < 1e-4f) return;
    Vec3 dir = toT / d;
    d = clampf(d, std::fabs(l1 - l2) + 1e-3f, (l1 + l2) * 0.9995f);
    Vec3 bend = pole - dir * dot(pole, dir);
    if (length(bend) < 1e-4f) {
        Vec3 cur = b - a;
        bend = cur - dir * dot(cur, dir);
    }
    if (length(bend) < 1e-5f) return;
    bend = normalize(bend);
    float cosA = clampf((l1 * l1 + d * d - l2 * l2) / (2.0f * l1 * d), -1.0f, 1.0f);
    float sinA = std::sqrt(std::max(0.0f, 1.0f - cosA * cosA));
    Vec3 mid = a + dir * (l1 * cosA) + bend * (l1 * sinA);
    alignBoneW(ch, world, upper, b - a, mid - a);
    b = cpos(world[lower]);
    c = cpos(world[end]);
    alignBoneW(ch, world, lower, c - b, (a + dir * d) - b);
}

// Bone j's rotation away from its bind pose (world space) as a quaternion.
static Quat deltaRotation(const ModelLibrary::CharacterAsset* ch, const std::vector<CMat>& world, int j) {
    const CMat& w = world[j];
    const CMat& b = ch->bind[j];
    float m[3][3];
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) m[r][c] = w.m[r][0] * b.m[c][0] + w.m[r][1] * b.m[c][1] + w.m[r][2] * b.m[c][2];
    Quat q;
    float tr = m[0][0] + m[1][1] + m[2][2];
    if (tr > 0.0f) {
        float sq = std::sqrt(tr + 1.0f) * 2.0f;
        q = {(m[2][1] - m[1][2]) / sq, (m[0][2] - m[2][0]) / sq, (m[1][0] - m[0][1]) / sq, 0.25f * sq};
    } else if (m[0][0] > m[1][1] && m[0][0] > m[2][2]) {
        float sq = std::sqrt(1.0f + m[0][0] - m[1][1] - m[2][2]) * 2.0f;
        q = {0.25f * sq, (m[0][1] + m[1][0]) / sq, (m[0][2] + m[2][0]) / sq, (m[2][1] - m[1][2]) / sq};
    } else if (m[1][1] > m[2][2]) {
        float sq = std::sqrt(1.0f + m[1][1] - m[0][0] - m[2][2]) * 2.0f;
        q = {(m[0][1] + m[1][0]) / sq, 0.25f * sq, (m[1][2] + m[2][1]) / sq, (m[0][2] - m[2][0]) / sq};
    } else {
        float sq = std::sqrt(1.0f + m[2][2] - m[0][0] - m[1][1]) * 2.0f;
        q = {(m[0][2] + m[2][0]) / sq, (m[1][2] + m[2][1]) / sq, 0.25f * sq, (m[1][0] - m[0][1]) / sq};
    }
    return qnormalize(q);
}

static CMat rotatedBind(const ModelLibrary::CharacterAsset* ch, int j, const Quat& d, const Vec3& pos) {
    CMat r = cmul(cquat(d.x, d.y, d.z, d.w), ch->bind[j]);
    csetPos(r, pos);
    return r;
}

// The captured body on this skeleton: capture rotations through the bind pose, the hips carried by the capture,
// feet placed by leg IK where the re-timed capture puts them (planted feet stay put while the body passes over),
// then the game's layers: crouch depth, landing, turn lean, aim pitch, shooting stance, hands on the weapon.
static void solvePoseMocap(const ModelLibrary::CharacterAsset* ch, const CharacterAnim& anim, std::vector<CMat>& world) {
    const MotionLibrary& ml = gameMotion();
    const int n = ch->count;
    const float k = ch->moScale;
    MotionPose mp;
    ml.sample(mocapInput(anim, ch->scale * k), mp);
    const MocapExtras ex = mocapExtras(anim, mp.run);
    const Vec3 kX{1, 0, 0}, kY{0, 1, 0}, kZ{0, 0, 1};

    // 1. Forward kinematics with the capture's rotations.
    std::vector<Quat> D(n);
    std::vector<Vec3> P(n);
    world.resize(n);
    // Hips and feet move by how far the capture's are from where they are when it stands still: standing, the
    // character stands as modelled (legs straight, feet under it), walking its hips dip and its feet step.
    const Vec3 hipsOff = (mp.pos[MjHips] - ml.standPos(MjHips)) * k + toGltf(ex.pelvis) + toGltf(anim.hitPelvis);
    for (int j : ch->order) {
        int p = ch->parent[j];
        D[j] = ch->moSrc[j] >= 0 ? qmul(mp.rot[ch->moSrc[j]], ch->moAlign[j]) : (p >= 0 ? D[p] : Quat{});
        if (j == ch->pelvis) P[j] = cpos(ch->bind[j]) + hipsOff;
        else if (p < 0) P[j] = cpos(ch->bind[j]);
        else P[j] = P[p] + qrotate(D[p], cpos(ch->bind[j]) - cpos(ch->bind[p]));
        world[j] = rotatedBind(ch, j, D[j], P[j]);
    }

    // 1b. Moving sideways or diagonally the hips and legs turn toward the travel and the spine twists back, so the legs
    //     run forward-ish under the body instead of side-stepping in long lunges, and the shoulders still face the aim.
    //     When turning in place, the hips also lag part-way behind the shoulders toward the planted feet.
    const int spineChain[3] = {ch->spine0, ch->spine, ch->spine2};
    const float share[3] = {0.40f, 0.35f, 0.25f};
    const float feetYawAvg = 0.5f * (anim.footYaw[0] + anim.footYaw[1]);
    const float hipTurn = anim.hipTurn + 0.35f * feetYawAvg * (1.0f - clampf(anim.gait, 0.0f, 1.0f));
    const Vec3 hipPivot = cpos(world[ch->pelvis]);
    if (std::fabs(hipTurn) > 1e-4f) {
        rotateJoint(ch, world, ch->pelvis, kY, -hipTurn); // engine yaw d is a glTF Y rotation of -d
        for (int i = 0; i < 3; ++i) rotateJoint(ch, world, spineChain[i], kY, hipTurn * share[i]);
    }
    // 1c. Dynamic gait biomechanics: pelvic torsion (yaw) + Trendelenburg drop (roll) + thoracic counter-rotation.
    {
        const float dynW = 1.0f - clampf(anim.air, 0.0f, 1.0f);
        const float pYaw = mp.pelvisYaw * dynW;
        const float pRoll = mp.pelvisRoll * dynW;
        const float sYaw = mp.spineYaw * dynW;
        if (std::fabs(pYaw) > 1e-4f) {
            rotateJoint(ch, world, ch->pelvis, kY, pYaw);
            for (int i = 0; i < 3; ++i) rotateJoint(ch, world, spineChain[i], kY, sYaw * share[i]);
        }
        if (std::fabs(pRoll) > 1e-4f) {
            rotateJoint(ch, world, ch->pelvis, kZ, pRoll);
            for (int i = 0; i < 3; ++i) rotateJoint(ch, world, spineChain[i], kZ, -pRoll * 0.75f * share[i]);
        }
    }

    // 2. Extra lean (run, crouch, landing, recoil, turns) spread over the vertebrae.
    for (int i = 0; i < 3; ++i) {
        rotateJoint(ch, world, spineChain[i], kX, ex.leanFwd * share[i]);
        rotateJoint(ch, world, spineChain[i], kZ, ex.leanSide * share[i]);
    }
    // A bullet's knock bends the upper body the same way (an engine rotation vector is (x, -y, -z) in glTF axes).
    if (float a = length(anim.hitTorso); a > 1e-4f) {
        Vec3 axis{anim.hitTorso.x, -anim.hitTorso.y, -anim.hitTorso.z};
        for (int i = 0; i < 3; ++i) rotateJoint(ch, world, spineChain[i], axis, a * share[i]);
    }

    // 3. Legs. Foot targets live on the ground (with terrain/stair height adaptation); knees bend cleanly forward.
    auto yawG = [](const Vec3& v, float d) { // engine yaw offset d is a glTF Y rotation of -d
        float c = std::cos(-d), s = std::sin(-d);
        return Vec3{c * v.x + s * v.z, v.y, -s * v.x + c * v.z};
    };
    const float duck = clampf(anim.duck, 0.0f, 1.0f), gait = clampf(anim.gait, 0.0f, 1.0f);
    const float air = clampf(anim.air, 0.0f, 1.0f);
    const float idleDuck = duck * (1.0f - gait);
    const float invSc = 1.0f / std::max(0.05f, ch->scale);
    float footGy[2] = {clampf(anim.footGroundY[0], -0.36f, 0.36f) * invSc * (1.0f - air),
                       clampf(anim.footGroundY[1], -0.36f, 0.36f) * invSc * (1.0f - air)};
    // Symmetric ankle midpoint centered under the hip sockets when moving (soldier bind poses place hips ~11 cm ahead
    // of bind ankles) and true hip half-width so gaits never inherit the wide A-pose straddle (~37..45 cm).
    const float bindMidZ = 0.5f * (cpos(ch->bind[ch->ankleL]).z + cpos(ch->bind[ch->ankleR]).z);
    const float hipMidZ = 0.5f * (cpos(ch->bind[ch->legUL]).z + cpos(ch->bind[ch->legUR]).z);
    const float moveMidZ = hipMidZ - 0.03f * k;
    const float hipHalf = 0.5f * std::fabs(cpos(ch->bind[ch->legUL]).x - cpos(ch->bind[ch->legUR]).x);
    Vec3 target[2];
    for (int s = 0; s < 2; ++s) {
        bool left = s == 0;
        int ankle = left ? ch->ankleL : ch->ankleR;
        int mjA = left ? MjAnkleL : MjAnkleR;
        Vec3 bindA = cpos(ch->bind[ankle]);
        Vec3 symBind{bindA.x, bindA.y, moveMidZ};
        Vec3 refA = ml.standPos(mjA) + (ml.restPos(mjA) - ml.standPos(mjA)) * gait;
        Vec3 baseA = bindA + (symBind - bindA) * gait;
        Vec3 t = baseA + (mp.ankle[s] - refA) * k;
        // Anchor lateral foot placement to natural human hip-centered width instead of the wide A-pose bind ankles:
        // standing ~hip width (~22 cm), walking ~12 cm, running ~8 cm (direct from regulated mp.ankle[s].x).
        const float sideSign = left ? 1.0f : -1.0f;
        const float standX = sideSign * hipHalf * lerpf(0.92f, 1.12f, duck) + (mp.ankle[s].x - ml.standPos(mjA).x) * k * 0.45f;
        const float moveX = mp.ankle[s].x * k;
        t.x = lerpf(standX, moveX, gait);
        // Crouched and still: staggered stance, rear heel up on its toes.
        t = t + toGltf(left ? Vec3{-0.03f, 0.0f, 0.12f} : Vec3{0.03f, 0.0f, -0.08f}) * idleDuck;
        // Turn in place: planted feet keep their old heading.
        Vec3 pivot{0.0f, t.y, -0.05f};
        t = pivot + yawG(t - pivot, anim.footYaw[s]) + Vec3{0.0f, std::max(0.0f, anim.footLift[s]), 0.0f};
        // Terrain / stair / ramp adaptation: lift or drop each foot to meet the surface beneath it.
        t.y += footGy[s];
        // Full 4-phase biomechanical jumping & airborne leg physics:
        // 1) Takeoff launch (vertVel > 0): lead knee drives high & forward, push-off leg extends down & back.
        // 2) Apex / crouch-jump: compact athletic tuck (deep knee fold when ducking to clear ledges).
        // 3) Descent (vertVel < 0): legs reach progressively toward ground in staggered impact-ready stance.
        const float upFrac = clampf(anim.vertVel / 6.5f, 0.0f, 1.0f);
        const float dnFrac = clampf(-anim.vertVel / 8.5f, 0.0f, 1.0f);
        const float apexFrac = clampf(1.0f - std::fabs(anim.vertVel) / 4.2f, 0.0f, 1.0f);
        const bool isLead = (anim.jumpLead >= 0.0f) ? left : !left;
        const float airSide = (left ? -0.03f : 0.03f) * (0.4f + 0.6f * duck);
        const float velTrail = clampf(anim.speed / 6.5f, 0.0f, 1.0f) * -0.06f * anim.moveDir.z;
        Vec3 launchP = isLead ? Vec3{airSide, 0.34f, 0.18f} : Vec3{airSide, -0.04f, -0.18f};
        Vec3 apexP = isLead ? Vec3{airSide, 0.30f + 0.15f * duck, 0.13f + 0.06f * duck}
                            : Vec3{airSide, 0.20f + 0.22f * duck, -0.08f + 0.08f * duck};
        Vec3 landPrep = isLead ? Vec3{airSide, 0.09f + 0.24f * duck, 0.12f}
                               : Vec3{airSide, 0.05f + 0.26f * duck, -0.09f};
        Vec3 airOff = apexP * apexFrac + launchP * upFrac + landPrep * dnFrac;
        float wSum = std::max(0.01f, apexFrac + upFrac + dnFrac);
        airOff = airOff * (1.0f / wSum) + Vec3{0.0f, 0.0f, velTrail};
        Vec3 airBase{sideSign * hipHalf * 0.90f, bindA.y, hipMidZ - 0.02f * k};
        t = t + ((airBase + toGltf(airOff)) - t) * air;
        if (std::fabs(anim.hipTurn) > 1e-4f) { // moving feet are placed in the moving hips' frame
            Vec3 c{hipPivot.x, t.y, hipPivot.z};
            t = c + yawG(t - c, anim.hipTurn);
        }
        // World-space foot pinning: eliminate micro-skating during starts, stops, and turns while grounded.
        float lockW = clampf(anim.footLockW[s], 0.0f, 1.0f) * (1.0f - air) * (1.0f - clampf(anim.slide, 0.0f, 1.0f));
        if (lockW > 1e-3f) {
            Vec3 off = toGltf(anim.footWorldOff[s]) * invSc;
            off.y = 0.0f;
            float maxOff = 0.16f * invSc;
            float ol = length(off);
            if (ol > maxOff) off = off * (maxOff / ol);
            t = t + off * lockW;
        }
        // Tactical Slide leg pose: lead left leg extended forward heel-first, trailing right knee tucked beneath hip.
        const float sl = clampf(anim.slide, 0.0f, 1.0f) * (1.0f - air);
        if (sl > 1e-3f) {
            const Vec3 slideAnkle = left ? Vec3{hipHalf * 0.85f, bindA.y + 0.06f * k + footGy[s], hipMidZ + 0.58f * k}
                                         : Vec3{-hipHalf * 1.45f, bindA.y + 0.05f * k + footGy[s], hipMidZ - 0.26f * k};
            t = t + (slideAnkle - t) * sl;
        }
        target[s] = t;
    }
    // Lower pelvis to match the lower foot on stairs/slopes, and lower slightly on long strides so knees never hyperextend.
    float drop = std::max(0.0f, -std::min(footGy[0], footGy[1]));
    for (int s = 0; s < 2; ++s) {
        int upper = s == 0 ? ch->legUL : ch->legUR, lower = s == 0 ? ch->legLL : ch->legLR;
        int ankle = s == 0 ? ch->ankleL : ch->ankleR;
        float L = length(cpos(ch->bind[lower]) - cpos(ch->bind[upper])) + length(cpos(ch->bind[ankle]) - cpos(ch->bind[lower]));
        float R = lerpf(0.994f, 0.984f, duck) * L;
        Vec3 d = target[s] - (cpos(world[upper]) - Vec3{0.0f, drop, 0.0f});
        float dxz2 = d.x * d.x + d.z * d.z;
        float need = dxz2 < R * R ? -std::sqrt(R * R - dxz2) - d.y : -d.y;
        drop += std::max(0.0f, std::min(need, 0.14f * L));
    }
    if (drop > 0.0f)
        for (CMat& m : world) m.m[1][3] -= drop;

    for (int s = 0; s < 2; ++s) {
        bool left = s == 0;
        int upper = left ? ch->legUL : ch->legUR, lower = left ? ch->legLL : ch->legLR;
        int ankle = left ? ch->ankleL : ch->ankleR, ball = left ? ch->ballL : ch->ballR;
        float fy = anim.footYaw[s];
        const float legYaw = fy + anim.hipTurn;
        const Vec3 footFwd = yawG(Vec3{0.0f, 0.0f, 1.0f}, legYaw);
        const Vec3 pitchAxis = normalize(cross(kY, footFwd)); // +X (character left) when facing +Z
        // Reset thigh & shin to clean untwisted bind pose turned to legYaw before 2-bone IK, preventing shin/thigh spin.
        const Quat legQ = qaxisAngle(kY, -legYaw);
        Vec3 hipP = cpos(world[upper]);
        Vec3 kneeP = hipP + qrotate(legQ, cpos(ch->bind[lower]) - cpos(ch->bind[upper]));
        Vec3 ankP = kneeP + qrotate(legQ, cpos(ch->bind[ankle]) - cpos(ch->bind[lower]));
        world[upper] = rotatedBind(ch, upper, legQ, hipP);
        world[lower] = rotatedBind(ch, lower, legQ, kneeP);
        world[ankle] = rotatedBind(ch, ankle, legQ, ankP);
        // Anatomical knee pole: tracks straight forward over the foot (~2 deg walk/run, ~8 deg crouch).
        const float sideSign = left ? 1.0f : -1.0f;
        const float outSplay = sideSign * lerpf(0.035f, 0.14f, duck);
        Vec3 pole = normalize(footFwd + pitchAxis * outSplay);
        // A bullet strike to this leg buckles the knee: lift the ankle target slightly and drive the knee pole forward.
        Vec3 ankleTarget = target[s];
        float bk = clampf(anim.hitKnee[s], 0.0f, 1.0f);
        if (bk > 1e-3f) {
            ankleTarget.y += 0.10f * bk * k;
            ankleTarget = ankleTarget - footFwd * (0.07f * bk * k);
            pole = normalize(pole + footFwd * (0.45f * bk));
        }
        twoBoneW(ch, world, upper, lower, ankle, ankleTarget, pole);

        // Grounded, twist-free anatomical foot & toe orientation:
        // Correct the bind pose's wide duck-foot toe-out (~15..21 deg) down to natural human alignment (~6 deg
        // standing, ~3 deg walking/running, ~8.5 deg crouched), align to terrain slope normal when planted,
        // then apply continuous heel-strike / flat / toe-off / swing pitch and toe bend.
        float bindToeYaw = 0.0f;
        if (ball >= 0) {
            Vec3 bf = cpos(ch->bind[ball]) - cpos(ch->bind[ankle]);
            if (bf.z > 0.02f) bindToeYaw = std::atan2(bf.x, bf.z);
        }
        const float targetToeOut = sideSign * lerpf(lerpf(0.10f, 0.05f, gait), 0.15f, duck);
        const float toeCorr = clampf(targetToeOut - bindToeYaw, -0.40f, 0.40f);
        Quat footQ = qmul(legQ, qaxisAngle(kY, toeCorr));
        const float plantW = clampf(mp.planted[s], 0.0f, 1.0f) * (1.0f - air);
        if (plantW > 0.01f) {
            Vec3 sn = toGltf(anim.footNormal[s]);
            if (length(sn) > 0.5f) {
                sn = normalize(sn);
                if (sn.y > 0.5f && sn.y < 0.9995f) {
                    Quat alignSlope = qfromTo(kY, sn);
                    footQ = qmul(qslerp(Quat{}, alignSlope, plantW), footQ);
                }
            }
        }
        world[ankle] = rotatedBind(ch, ankle, footQ, cpos(world[ankle]));
        std::vector<int> stack{ankle};
        for (size_t i = 0; i < stack.size(); ++i) {
            int j = stack[i];
            for (int c : ch->children[j]) {
                Vec3 pos = cpos(world[j]) + qrotate(footQ, cpos(ch->bind[c]) - cpos(ch->bind[j]));
                world[c] = rotatedBind(ch, c, footQ, pos);
                stack.push_back(c);
            }
        }
        // Airborne foot pitch: push-off foot plantarflexes strongly (+28 deg) on launch, lead foot dorsiflexes slightly,
        // both feet point toes slightly down (+16 deg) preparing to cushion touchdown on the balls of the feet.
        const bool isLeadAir = (anim.jumpLead >= 0.0f) ? left : !left;
        const float upAir = clampf(anim.vertVel / 6.5f, 0.0f, 1.0f);
        const float dnAir = clampf(-anim.vertVel / 8.5f, 0.0f, 1.0f);
        float airPitch = (isLeadAir ? -0.10f : 0.48f) * upAir + 0.28f * (1.0f - upAir) * (0.65f + 0.35f * dnAir);
        float pitch = mp.footPitch[s] * (1.0f - air) + 2.6f * std::max(0.0f, anim.footLift[s]) + airPitch * air;
        float toe = mp.toeBend[s] * (1.0f - air);
        if (!left) {
            pitch += 0.42f * idleDuck;
            toe += 0.42f * idleDuck;
        }
        rotateJoint(ch, world, ankle, pitchAxis, pitch);
        rotateJoint(ch, world, ball, pitchAxis, -toe);
    }

    // 4. Aim: spine and head share the look pitch smoothly across vertebrae; the head stays on the aim line (most of
    //    the captured head turn and bob is steadied out, as a shooter's would be).
    const float pr = clampf(anim.prone, 0.0f, 1.0f);
    const float effPitch = anim.pitch + pr * 0.90f;
    if (std::fabs(effPitch) > 0.01f) {
        const int sp[4] = {ch->spine0, ch->spine, ch->spine2, ch->spine3};
        const float sw[4] = {0.05f, 0.08f, 0.06f, 0.04f};
        for (int i = 0; i < 4; ++i)
            if (sp[i] >= 0) rotateJoint(ch, world, sp[i], kX, -effPitch * sw[i]);
    }
    {
        const CMat& b = ch->bind[ch->head];
        const CMat& w = world[ch->head];
        Vec3 lf{b.m[2][0], b.m[2][1], b.m[2][2]}; // bind forward (+Z) in the head's own axes
        Vec3 f{w.m[0][0] * lf.x + w.m[0][1] * lf.y + w.m[0][2] * lf.z, w.m[1][0] * lf.x + w.m[1][1] * lf.y + w.m[1][2] * lf.z,
               w.m[2][0] * lf.x + w.m[2][1] * lf.y + w.m[2][2] * lf.z};
        float hl = std::sqrt(f.x * f.x + f.z * f.z);
        if (hl > 1e-2f) {
            rotateJoint(ch, world, ch->head, kY, -0.7f * std::atan2(f.x, f.z));
            rotateJoint(ch, world, ch->head, kX, 0.7f * std::atan2(f.y, hl)); // eyes up off the weapon, level
        }
    }
    rotateJoint(ch, world, ch->head, kX, -effPitch * 0.45f - 0.68f * ex.leanFwd - 0.35f * pr);
    rotateJoint(ch, world, ch->head, kZ, -0.58f * ex.leanSide - 0.25f * mp.pelvisRoll * (1.0f - air));
    // Full-body firing recoil: drives the shooting right shoulder back into the upper spine.
    if (anim.kick > 1e-3f) {
        rotateJoint(ch, world, ch->spine2, kY, -0.075f * anim.kick);
    }
    float tw = anim.aimTwist;
    rotateJoint(ch, world, ch->spine2, kY, -0.55f * tw);
    rotateJoint(ch, world, ch->spine3 >= 0 ? ch->spine3 : ch->spine2, kY, -0.45f * tw);
    rotateJoint(ch, world, ch->head, kY, tw);
    rotateJoint(ch, world, ch->head, kX, 0.14f * anim.aim);
    rotateJoint(ch, world, ch->head, kZ, 0.16f * anim.aim);
    if (float a = length(anim.hitHead); a > 1e-4f) rotateJoint(ch, world, ch->head, {anim.hitHead.x, -anim.hitHead.y, -anim.hitHead.z}, a);

    // 5. Arms: IK onto the weapon, or hanging relaxed / athletic ~90 deg runner arm pump / jump launch & fall balance.
    float run = gaitLimits(anim.speed, anim.duck).run;
    float w = gait * (1.0f - air);
    float swing = std::cos(anim.gaitPhase) * lerpf(0.11f, 0.28f, run) * w;
    float jumpUp = clampf(anim.vertVel / 6.5f, 0.0f, 1.0f) * air;
    float fallBal = clampf(-anim.vertVel / 8.5f, 0.0f, 1.0f) * air;
    Vec3 chestG = (cpos(world[ch->armUL]) + cpos(world[ch->armUR])) * 0.5f -
                  (cpos(ch->bind[ch->armUL]) + cpos(ch->bind[ch->armUR])) * 0.5f;
    auto relaxed = [&](bool left) {
        float sx = left ? 1.0f : -1.0f;
        float dirSwing = left ? swing : -swing;
        float yLift = 0.18f * run * w + 0.35f * std::max(0.0f, dirSwing) * run + 0.26f * jumpUp + 0.18f * fallBal;
        float z = 0.03f + 0.06f * run * w + dirSwing + 0.14f * jumpUp + 0.08f * fallBal;
        float xOut = 0.22f - 0.05f * run * w + 0.14f * fallBal + 0.04f * jumpUp;
        return Vec3{sx * xOut, 1.03f + yLift, z} + chestG;
    };
    if (anim.ikRight) twoBoneW(ch, world, ch->armUR, ch->armLR, ch->handR, toGltf(anim.handR), {-0.55f, -0.75f, -0.35f});
    else twoBoneW(ch, world, ch->armUR, ch->armLR, ch->handR, relaxed(false), {-0.22f, -0.45f, -1.0f});
    if (anim.ikLeft) twoBoneW(ch, world, ch->armUL, ch->armLL, ch->handL, toGltf(anim.handL), {0.35f, -0.9f, -0.15f});
    else twoBoneW(ch, world, ch->armUL, ch->armLL, ch->handL, relaxed(true), {0.22f, -0.45f, -1.0f});
    curlFingers(ch, world, 1, anim.ikRight ? 1.0f : 0.3f, anim.ikRight);
    curlFingers(ch, world, 0, anim.ikLeft ? 0.9f : 0.3f, false);
    // Dev (US_POSE_DUMP=1): the posed and bind positions of the trunk and leg joints, once per character, for checking
    // posture (lean, knee bend) against the capture.
    if (std::getenv("US_POSE_DUMP")) {
        static std::vector<const ModelLibrary::CharacterAsset*> done;
        if (std::find(done.begin(), done.end(), ch) == done.end()) {
            done.push_back(ch);
            const int js[] = {ch->pelvis, ch->spine0, ch->spine, ch->spine2, ch->spine3, ch->neck, ch->head,
                              ch->legUL, ch->legLL, ch->ankleL, ch->legUR, ch->legLR, ch->ankleR};
            const char* nm[] = {"pelvis", "spine0", "spine1", "spine2", "spine3", "neck", "head",
                                "thighL", "kneeL", "ankleL", "thighR", "kneeR", "ankleR"};
            std::string line = "Vectorpoint pose: armed " + std::to_string(anim.armed ? 1 : 0) + " gait " + std::to_string(anim.gait);
            for (int i = 0; i < 13; ++i) {
                if (js[i] < 0) continue;
                Vec3 w = cpos(world[js[i]]), b = cpos(ch->bind[js[i]]);
                char buf[160];
                std::snprintf(buf, sizeof(buf), " | %s %.3f %.3f %.3f bind %.3f %.3f %.3f", nm[i], w.x, w.y, w.z, b.x, b.y, b.z);
                line += buf;
            }
            line += "\n";
            OutputDebugStringA(line.c_str());
        }
    }
}

static void solvePose(const ModelLibrary::CharacterAsset* ch, const CharacterAnim& anim, std::vector<CMat>& world) {
    if (anim.alive && ch->moOk && mocapEnabled()) {
        solvePoseMocap(ch, anim, world);
        return;
    }
    world = ch->bind;
    const CharacterMotion mo = computeCharacterMotion(anim);

    auto rotateJ = [&](int j, const Vec3& axis, float ang) {
        if (j < 0 || j >= ch->count) return;
        if (length(axis) < 1e-6f || std::fabs(ang) < 1e-5f) return;
        CMat old = world[j];
        Vec3 p = cpos(old);
        CMat pivot = cmul(cmul(ctrans(p), caxis(axis, ang)), ctrans(p * -1.0f));
        world[j] = cmul(pivot, old);
        CMat delta = cmul(world[j], cinverseRigid(old));
        std::vector<int> stack = ch->children[j];
        for (size_t s = 0; s < stack.size(); ++s) {
            int c = stack[s];
            world[c] = cmul(delta, world[c]);
            stack.insert(stack.end(), ch->children[c].begin(), ch->children[c].end());
        }
    };

    auto alignBone = [&](int j, const Vec3& from, const Vec3& to) {
        float lf = length(from), lt = length(to);
        if (lf < 1e-5f || lt < 1e-5f) return;
        Vec3 f = from / lf, t = to / lt;
        Vec3 axis = cross(f, t);
        float s = length(axis);
        if (s < 1e-6f) return;
        rotateJ(j, axis, std::atan2(s, dot(f, t)));
    };

    // Analytic two-bone IK; the middle joint bends toward `pole` (a direction), so knees always point
    // forward and elbows down/out instead of flipping the way iterative CCD can.
    auto twoBone = [&](int upper, int lower, int end, const Vec3& target, const Vec3& pole) {
        if (upper < 0 || lower < 0 || end < 0) return;
        Vec3 a = cpos(world[upper]), b = cpos(world[lower]), c = cpos(world[end]);
        float l1 = length(b - a), l2 = length(c - b);
        Vec3 toT = target - a;
        float d = length(toT);
        if (l1 < 1e-4f || l2 < 1e-4f || d < 1e-4f) return;
        Vec3 dir = toT / d;
        d = clampf(d, std::fabs(l1 - l2) + 1e-3f, (l1 + l2) * 0.9995f);
        Vec3 bend = pole - dir * dot(pole, dir);
        if (length(bend) < 1e-4f) {
            Vec3 cur = b - a;
            bend = cur - dir * dot(cur, dir);
        }
        if (length(bend) < 1e-5f) return;
        bend = normalize(bend);
        float cosA = clampf((l1 * l1 + d * d - l2 * l2) / (2.0f * l1 * d), -1.0f, 1.0f);
        float sinA = std::sqrt(std::max(0.0f, 1.0f - cosA * cosA));
        Vec3 mid = a + dir * (l1 * cosA) + bend * (l1 * sinA);
        alignBone(upper, b - a, mid - a);
        b = cpos(world[lower]);
        c = cpos(world[end]);
        alignBone(lower, c - b, (a + dir * d) - b);
    };

    auto flattenFoot = [&](int ankle) {
        if (ankle < 0) return;
        Vec3 p = cpos(world[ankle]);
        world[ankle] = ch->bind[ankle];
        csetPos(world[ankle], p);
        std::vector<int> stack = ch->children[ankle];
        for (size_t s = 0; s < stack.size(); ++s) {
            int c = stack[s];
            int pnt = -1;
            for (int i = 0; i < ch->count; ++i) {
                for (int child : ch->children[i])
                    if (child == c) pnt = i;
            }
            if (pnt < 0) continue;
            CMat local = cmul(cinverseRigid(ch->bind[pnt]), ch->bind[c]);
            world[c] = cmul(world[pnt], local);
            stack.insert(stack.end(), ch->children[c].begin(), ch->children[c].end());
        }
    };

    // glTF axes: +X is the character's left, so side offsets and yaw/roll angles flip sign.
    const Vec3 kX{1, 0, 0}, kY{0, 1, 0}, kZ{0, 0, 1};
    Vec3 pelvisG = toGltf(mo.pelvis);

    // Turn in place: planted feet keep their old heading. An engine yaw offset d is a glTF Y rotation of -d.
    auto yawG = [](const Vec3& v, float d) {
        float c = std::cos(-d), s = std::sin(-d);
        return Vec3{c * v.x + s * v.z, v.y, -s * v.x + c * v.z};
    };
    float feetYaw = 0.5f * (anim.footYaw[0] + anim.footYaw[1]);

    // 1. Hips: rotate with the stride and lag part-way behind a turn in place (the shoulders stay with the
    //    body), then carry the whole skeleton with the pelvis offset.
    rotateJ(ch->pelvis, kY, mo.hipYaw - 0.35f * feetYaw);
    rotateJ(ch->spine0, kY, 0.35f * feetYaw);
    for (CMat& mtx : world) {
        mtx.m[0][3] += pelvisG.x;
        mtx.m[1][3] += pelvisG.y;
        mtx.m[2][3] += pelvisG.z;
    }

    // 2. Spine: forward/side lean spread over the vertebrae, shoulders counter-rotate against the hips,
    //    breathing lifts the chest.
    const int spineChain[4] = {ch->spine0, ch->spine, ch->spine2, ch->spine3};
    const float leanShare[4] = {0.30f, 0.30f, 0.25f, 0.15f};
    for (int i = 0; i < 4; ++i) {
        rotateJ(spineChain[i], kX, mo.leanFwd * leanShare[i]);
        rotateJ(spineChain[i], kZ, mo.leanSide * leanShare[i]);
    }
    rotateJ(ch->spine2, kY, -0.55f * mo.hipYaw);
    rotateJ(ch->spine3, kY, -0.55f * mo.hipYaw);
    rotateJ(ch->spine2, kX, -0.012f * mo.breath);
    rotateJ(ch->spine3, kX, -0.010f * mo.breath);

    // 3. Legs: foot targets live on the ground, independent of the pelvis motion.
    Vec3 travelG = toGltf(anim.moveDir);
    travelG.y = 0.0f;
    Vec3 pitchAxis = length(travelG) > 1e-3f ? normalize(cross(kY, normalize(travelG))) : kX;
    const float bindMidZ = 0.5f * (cpos(ch->bind[ch->ankleL]).z + cpos(ch->bind[ch->ankleR]).z);
    const float hipMidZ = 0.5f * (cpos(ch->bind[ch->legUL]).z + cpos(ch->bind[ch->legUR]).z);
    const float hipHalf = 0.5f * std::fabs(cpos(ch->bind[ch->legUL]).x - cpos(ch->bind[ch->legUR]).x);
    const float gaitP = clampf(anim.gait, 0.0f, 1.0f);
    const float duckP = clampf(anim.duck, 0.0f, 1.0f);
    for (int s = 0; s < 2; ++s) {
        bool left = s == 0;
        int upper = left ? ch->legUL : ch->legUR;
        int lower = left ? ch->legLL : ch->legLR;
        int ankle = left ? ch->ankleL : ch->ankleR;
        int ball = left ? ch->ballL : ch->ballR;
        if (ankle < 0) continue;
        float fy = anim.footYaw[s];
        float liftAmt = std::max(0.0f, anim.footLift[s]);
        const float sideSign = left ? 1.0f : -1.0f;
        Vec3 bindA = cpos(ch->bind[ankle]);
        Vec3 baseA{sideSign * hipHalf * lerpf(lerpf(0.92f, 0.55f, gaitP), 1.08f, duckP), bindA.y, lerpf(bindMidZ, hipMidZ - 0.03f, gaitP)};
        Vec3 pivot{0.0f, baseA.y, -0.05f}; // between the feet
        Vec3 target = pivot + yawG(baseA - pivot, fy) + toGltf(mo.foot[s]) + Vec3{0.0f, liftAmt, 0.0f};
        Vec3 knee = yawG({sideSign * lerpf(0.035f, 0.14f, duckP), 0.0f, 1.0f}, fy);
        twoBone(upper, lower, ankle, target, knee);
        flattenFoot(ankle);
        float bindToeYaw = 0.0f;
        if (ball >= 0) {
            Vec3 bf = cpos(ch->bind[ball]) - cpos(ch->bind[ankle]);
            if (bf.z > 0.02f) bindToeYaw = std::atan2(bf.x, bf.z);
        }
        const float targetToeOut = sideSign * lerpf(lerpf(0.10f, 0.05f, gaitP), 0.15f, duckP);
        const float toeCorr = clampf(targetToeOut - bindToeYaw, -0.40f, 0.40f);
        rotateJ(ankle, kY, -fy + toeCorr);
        rotateJ(ankle, pitchAxis, mo.footPitch[s] + 3.0f * liftAmt); // toes droop as the foot lifts
        rotateJ(ball, pitchAxis, -mo.toeBend[s]);
    }

    if (anim.alive) {
        // 4. Aim: spine and head share the look pitch; the head also steadies against the body lean.
        if (std::fabs(anim.pitch) > 0.01f) rotateJ(ch->spine, kX, -anim.pitch * 0.22f);
        rotateJ(ch->head, kX, -anim.pitch * 0.45f - 0.6f * mo.leanFwd);
        rotateJ(ch->head, kZ, -0.5f * mo.leanSide);

        // Shooting stance: shoulders blade (support side forward, negative glTF Y) while the head keeps
        // facing the target; on a scope the chin drops and the head cants onto the stock.
        float tw = anim.aimTwist;
        rotateJ(ch->spine2, kY, -0.55f * tw);
        rotateJ(ch->spine3, kY, -0.45f * tw);
        rotateJ(ch->head, kY, tw);
        rotateJ(ch->head, kX, 0.14f * anim.aim);
        rotateJ(ch->head, kZ, 0.16f * anim.aim);

        // 5. Arms: IK onto the weapon, or hang relaxed and swing opposite the legs.
        float run = gaitLimits(anim.speed, anim.duck).run;
        float w = clampf(anim.gait, 0.0f, 1.0f) * (1.0f - clampf(anim.air, 0.0f, 1.0f));
        float swingAmp = lerpf(0.10f, 0.20f, run) * w;
        float swing = std::cos(anim.gaitPhase) * swingAmp;
        Vec3 chestG = toGltf(mo.chest);
        auto relaxed = [&](bool left) {
            float sx = left ? 1.0f : -1.0f;
            float z = 0.02f + (left ? swing : -swing);
            return Vec3{sx * (0.22f - 0.04f * run * w), 1.03f + 0.16f * run * w, z} + chestG;
        };
        if (anim.ikRight) twoBone(ch->armUR, ch->armLR, ch->handR, toGltf(anim.handR), {-0.55f, -0.75f, -0.35f});
        else twoBone(ch->armUR, ch->armLR, ch->handR, relaxed(false), {-0.15f, -0.3f, -1.0f});
        if (anim.ikLeft) twoBone(ch->armUL, ch->armLL, ch->handL, toGltf(anim.handL), {0.35f, -0.9f, -0.15f});
        else twoBone(ch->armUL, ch->armLL, ch->handL, relaxed(true), {0.15f, -0.3f, -1.0f});
        curlFingers(ch, world, 1, anim.ikRight ? 1.0f : 0.3f, anim.ikRight);
        curlFingers(ch, world, 0, anim.ikLeft ? 0.9f : 0.3f, false);
    } else {
        // Dead: head drops, arms go limp and trail the fall.
        float fall = std::min(mo.fall, 1.0f);
        rotateJ(ch->head, kX, 0.45f * mo.buckle);
        rotateJ(ch->head, kZ, 0.35f * anim.deathSide * mo.buckle);
        for (int s = 0; s < 2; ++s) {
            float sx = s == 0 ? 1.0f : -1.0f;
            int upper = s == 0 ? ch->armUL : ch->armUR;
            int lower = s == 0 ? ch->armLL : ch->armLR;
            float spread = 0.25f + 0.45f * fall + 0.15f * anim.deathSide * sx;
            rotateJ(upper, kZ, sx * spread * mo.buckle);
            rotateJ(upper, kX, anim.fallDir * 0.55f * fall);
            rotateJ(lower, kX, -0.50f * mo.buckle);
        }
        curlFingers(ch, world, 0, 0.35f, false);
        curlFingers(ch, world, 1, 0.35f, false);
    }

}

static void skinBones(const ModelLibrary::CharacterAsset* ch, const std::vector<CMat>& world, Mat4* bones) {
    for (int i = 0; i < kMaxSkinBones; ++i) bones[i] = Mat4::identity();
    for (int i = 0; i < ch->count; ++i) bones[i] = toEngine(cmul(world[i], ch->ibm[i]));
}

static bool hasRagdollBones(const ModelLibrary::CharacterAsset* ch) {
    const int need[] = {ch->pelvis, ch->head,   ch->armUL, ch->armLL, ch->handL, ch->armUR, ch->armLR, ch->handR,
                        ch->legUL,  ch->legLL, ch->ankleL, ch->legUR, ch->legLR, ch->ankleR};
    for (int j : need)
        if (j < 0 || j >= ch->count) return false;
    return ch->spine3 >= 0 || ch->spine2 >= 0;
}

// The head bone sits at the neck; the ragdoll's head joint is the middle of the head, along the bone's "up"
// (straight up in the bind pose).
static Vec3 headCentre(const ModelLibrary::CharacterAsset* ch, const std::vector<CMat>& world) {
    const CMat& b = ch->bind[ch->head];
    const CMat& w = world[ch->head];
    Vec3 lu{b.m[1][0], b.m[1][1], b.m[1][2]};
    Vec3 up{w.m[0][0] * lu.x + w.m[0][1] * lu.y + w.m[0][2] * lu.z, w.m[1][0] * lu.x + w.m[1][1] * lu.y + w.m[1][2] * lu.z,
            w.m[2][0] * lu.x + w.m[2][1] * lu.y + w.m[2][2] * lu.z};
    return cpos(w) + up * (0.11f / std::max(0.01f, ch->scale));
}

static void extractJoints(const ModelLibrary::CharacterAsset* ch, const std::vector<CMat>& world, Vec3* j) {
    auto P = [&](int b) { return toGltf(cpos(world[b])); }; // toGltf mirrors X, so it also maps glTF -> engine
    j[RjPelvis] = P(ch->pelvis);
    j[RjChest] = P(ch->chest >= 0 ? ch->chest : (ch->spine3 >= 0 ? ch->spine3 : ch->spine2));
    j[RjHead] = toGltf(headCentre(ch, world));
    j[RjShoulderL] = P(ch->armUL);
    j[RjElbowL] = P(ch->armLL);
    j[RjHandL] = P(ch->handL);
    j[RjShoulderR] = P(ch->armUR);
    j[RjElbowR] = P(ch->armLR);
    j[RjHandR] = P(ch->handR);
    j[RjHipL] = P(ch->legUL);
    j[RjKneeL] = P(ch->legLL);
    j[RjAnkleL] = P(ch->ankleL);
    j[RjHipR] = P(ch->legUR);
    j[RjKneeR] = P(ch->legLR);
    j[RjAnkleR] = P(ch->ankleR);
}

bool ModelLibrary::poseCharacter(int slot, const CharacterAnim& anim, Mat4* bones, int& boneCount, Vec3* jointsOut) const {
    const CharacterAsset* ch = character(slot);
    if (!ch || !ch->ok || !bones) return false;
    boneCount = ch->count;
    std::vector<CMat> world;
    solvePose(ch, anim, world);
    skinBones(ch, world, bones);
    if (jointsOut) {
        if (!hasRagdollBones(ch)) return false;
        extractJoints(ch, world, jointsOut);
    }
    return true;
}

bool ModelLibrary::characterJoints(int slot, const CharacterAnim& anim, Vec3* joints) const {
    const CharacterAsset* ch = character(slot);
    if (!ch || !ch->ok || !joints || !hasRagdollBones(ch)) return false;
    std::vector<CMat> world;
    solvePose(ch, anim, world);
    extractJoints(ch, world, joints);
    return true;
}

bool ModelLibrary::poseCharacterRagdoll(int slot, const Vec3* joints, Mat4* bones, int& boneCount) const {
    const CharacterAsset* ch = character(slot);
    if (!ch || !ch->ok || !bones || !joints || !hasRagdollBones(ch)) return false;
    boneCount = ch->count;
    std::vector<CMat> world = ch->bind;
    Vec3 bindJ[RjCount];
    extractJoints(ch, world, bindJ);
    auto G = [](const Vec3& e) { return toGltf(e); };

    // 1. The whole skeleton follows the torso: a frame from pelvis->chest and the shoulder/hip line.
    auto frame = [](const Vec3& upIn, const Vec3& sideIn) {
        Vec3 u = normalize(upIn);
        Vec3 s = sideIn - u * dot(sideIn, u);
        s = length(s) > 1e-5f ? normalize(s) : Vec3{1, 0, 0};
        Vec3 f = cross(s, u);
        CMat m = CMat::id();
        const Vec3 cols[3] = {s, u, f};
        for (int c = 0; c < 3; ++c) {
            m.m[0][c] = cols[c].x;
            m.m[1][c] = cols[c].y;
            m.m[2][c] = cols[c].z;
        }
        return m;
    };
    auto torso = [&](const Vec3* jj) {
        return frame(G(jj[RjChest]) - G(jj[RjPelvis]),
                     (G(jj[RjShoulderL]) - G(jj[RjShoulderR])) + (G(jj[RjHipL]) - G(jj[RjHipR])));
    };
    CMat r = cmul(torso(joints), cinverseRigid(torso(bindJ)));
    CMat m = cmul(cmul(ctrans(G(joints[RjPelvis])), r), ctrans(G(bindJ[RjPelvis]) * -1.0f));
    for (int i = 0; i < ch->count; ++i) world[i] = cmul(m, ch->bind[i]);

    auto rotateJ = [&](int j, const Vec3& axis, float ang) {
        if (length(axis) < 1e-6f || std::fabs(ang) < 1e-5f) return;
        CMat old = world[j];
        Vec3 p = cpos(old);
        world[j] = cmul(cmul(cmul(ctrans(p), caxis(axis, ang)), ctrans(p * -1.0f)), old);
        CMat delta = cmul(world[j], cinverseRigid(old));
        std::vector<int> stack = ch->children[j];
        for (size_t s = 0; s < stack.size(); ++s) {
            int c = stack[s];
            world[c] = cmul(delta, world[c]);
            stack.insert(stack.end(), ch->children[c].begin(), ch->children[c].end());
        }
    };
    auto aim = [&](int j, const Vec3& from, const Vec3& to) {
        float lf = length(from), lt = length(to);
        if (lf < 1e-5f || lt < 1e-5f) return;
        Vec3 f = from / lf, t = to / lt;
        Vec3 axis = cross(f, t);
        float s = length(axis);
        if (s < 1e-6f) return;
        rotateJ(j, axis, std::atan2(s, dot(f, t)));
    };
    // 2. Limbs: each bone turns to point at the next ragdoll joint.
    const int chains[4][3] = {{ch->armUL, ch->armLL, ch->handL}, {ch->armUR, ch->armLR, ch->handR},
                              {ch->legUL, ch->legLL, ch->ankleL}, {ch->legUR, ch->legLR, ch->ankleR}};
    const int targets[4][2] = {{RjElbowL, RjHandL}, {RjElbowR, RjHandR}, {RjKneeL, RjAnkleL}, {RjKneeR, RjAnkleR}};
    for (int c = 0; c < 4; ++c) {
        int up = chains[c][0], mid = chains[c][1], end = chains[c][2];
        aim(up, cpos(world[mid]) - cpos(world[up]), G(joints[targets[c][0]]) - cpos(world[up]));
        aim(mid, cpos(world[end]) - cpos(world[mid]), G(joints[targets[c][1]]) - cpos(world[mid]));
    }
    // 3. Head: nods and rolls toward the head joint.
    Vec3 hp = cpos(world[ch->head]);
    aim(ch->head, headCentre(ch, world) - hp, G(joints[RjHead]) - hp);
    curlFingers(ch, world, 0, 0.35f, false);
    curlFingers(ch, world, 1, 0.35f, false);

    skinBones(ch, world, bones);
    return true;
}

// ---- Editable humans ------------------------------------------------------------------------------------------

// How a part of an editable person responds to light: the body is skin (with pore detail), the eyes wet and glossy,
// hair, brows and lashes get strand highlights, clothes are cloth (shoes leather), team gear is fabric webbing with
// hard shells and synthetic gloves. MakeHuman's own normal maps (green up) and AO maps come along where it has them.
static void humanSurface(Gpu& gpu, const std::string& folder, const HumanBuild::Part& hp, ModelPart& part) {
    const std::string& n = hp.name;
    const std::string& d = hp.mat.diffuse;
    auto starts = [](const std::string& s, const char* p) { return s.rfind(p, 0) == 0; };
    if (n == "body") {
        part.shade = ModelPart::Skin;
        part.rough = 0.52f;
        part.detail = 0.6f;
    } else if (starts(n, "eyes")) {
        part.shade = ModelPart::Eye;
        part.rough = 0.07f;
    } else if (starts(n, "hair/") || starts(n, "eyebrows/") || starts(n, "eyelashes/")) {
        part.shade = ModelPart::Hair;
        part.rough = 0.45f;
    } else if (starts(n, "clothes/") && contains(n, "shoes")) {
        part.shade = ModelPart::Hard;
        part.rough = 0.55f;
    } else if (starts(d, "@helmet") || starts(d, "@hard") || starts(d, "@pad")) {
        part.shade = ModelPart::Hard;
        part.rough = 0.45f;
    } else if (starts(d, "@glove")) {
        part.shade = ModelPart::Hard;
        part.rough = 0.62f;
    } else {
        part.shade = ModelPart::Cloth;
        part.rough = 0.86f;
        part.sheen = starts(n, "gear/") ? 0.38f : 0.56f;
        part.normalStrength = 0.68f;
    }
    // First-person arms show the skin, the clothes' sleeves and the gloves; nothing that only sits near the shoulders.
    part.notArms = !(n == "body" || (starts(n, "clothes/") && !contains(n, "shoes")) || starts(d, "@glove"));
    auto load = [&](const std::string& rel) -> ID3D11ShaderResourceView* {
        if (rel.empty() || rel[0] == '@') return nullptr;
        ID3D11ShaderResourceView* s = gpu.texture(folder + rel);
        if (!s || s == gpu.white) return nullptr;
        s->AddRef();
        return s;
    };
    part.normal = load(hp.mat.normal);
    part.normalY = 1;
    part.orm = load(hp.mat.ao);
    part.ormKind = part.orm ? 2 : 0;
}

ModelLibrary::ModelLibrary() : humanDecoded_(std::make_unique<DecodedCache>()) {}
ModelLibrary::~ModelLibrary() { release(); }

const HumanLibrary* ModelLibrary::humans() const { return humans_ && humans_->ok() ? humans_.get() : nullptr; }

void ModelLibrary::prefetchHumans(const std::vector<HumanLook>& looks) {
    if (!humans() || !device_) return;
    std::vector<std::string> paths;
    for (const HumanLook& l : looks)
        for (const std::string& t : humans_->textures(l)) {
            std::string full = humans_->folder() + t;
            if (!humanTex_.count(full) && !humanDecoded_->images.count(full) &&
                std::find(paths.begin(), paths.end(), full) == paths.end())
                paths.push_back(full);
        }
    Gpu gpu;
    gpu.maxDim = kHumanTexMax;
    gpu.prefetch(paths);
    for (auto& kv : gpu.decoded) humanDecoded_->images[kv.first] = std::move(kv.second);
}

// The game-engine skeleton maps onto the roles the pose code drives. Bones keep the world axes in the bind pose
// (rotation-free bind matrices): the pose code only rotates about world axes and aims bones at points.
bool ModelLibrary::buildHuman(const HumanLook& look, CharacterAsset& out, const char* clothesTexture) {
    HumanBuild hb;
    if (!humans() || !humans_->build(look, hb)) return false;
    // Work in the stock soldier's model units: the procedural pose, stride and weapon hold were tuned on it, so a
    // body normalised to the same height gets proportionate reach and grip. The person's real height comes back
    // through `scale` below.
    float height = hb.maxY - hb.minY;
    if (height < 0.5f) return false;
    float refH = (!chars_.empty() && chars_[0] && chars_[0]->ok && chars_[0]->scale > 0.0f)
                     ? MatchConfig::kStandHeight / chars_[0]->scale
                     : height;
    float k = refH / height;
    for (HumanBuild::Part& part : hb.parts)
        for (float& v : part.pos) v *= k;
    for (HumanBuild::Bone& b : hb.bones) {
        b.head = b.head * k;
        b.tail = b.tail * k;
    }
    hb.minY *= k;
    hb.maxY *= k;
    int jc = static_cast<int>(hb.bones.size());
    if (jc <= 0 || jc > kMaxSkinBones) return false;

    HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool comOwned = SUCCEEDED(com);
    Gpu gpu;
    gpu.device = device_;
    gpu.ctx = ctx_;
    gpu.white = white_;
    gpu.maxDim = kHumanTexMax;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&gpu.wic));
    gpu.cache = humanTex_;
    gpu.decoded = std::move(humanDecoded_->images);

    std::vector<ModelPart> parts;
    for (const HumanBuild::Part& hp : hb.parts) {
        ModelPart part;
        if (!gpu.skinMesh(hp.pos, hp.nrm, hp.uv, hp.joints, hp.weights, hp.idx, part)) continue;
        const bool shirt = clothesTexture && hp.name.rfind("clothes/", 0) == 0 && hp.name.find("shoes") == std::string::npos;
        if (shirt) part.albedo = gearTexture(gpu, clothesTexture);
        else if (!hp.mat.diffuse.empty() && hp.mat.diffuse[0] == '@') part.albedo = gearTexture(gpu, hp.mat.diffuse);
        else if (!hp.mat.diffuse.empty()) part.albedo = gpu.texture(humans_->folder() + hp.mat.diffuse);
        if (part.albedo) part.albedo->AddRef();
        humanSurface(gpu, humans_->folder(), hp, part);
        part.alpha = hp.mat.transparent;
        part.team = static_cast<int8_t>(hp.team);
        parts.push_back(part);
    }
    humanTex_ = gpu.cache;
    humanDecoded_->images = std::move(gpu.decoded);
    if (gpu.wic) gpu.wic->Release();
    if (comOwned) CoUninitialize();
    if (parts.empty()) return false;

    releaseParts(out.parts);
    out = CharacterAsset{};
    out.parts = std::move(parts);
    out.bind.resize(jc);
    out.ibm.resize(jc);
    out.children.assign(jc, {});
    std::vector<std::string> names(jc);
    for (int i = 0; i < jc; ++i) {
        const HumanBuild::Bone& b = hb.bones[i];
        names[i] = b.name;
        out.bind[i] = ctrans(b.head);
        out.ibm[i] = ctrans(b.head * -1.0f);
        if (b.parent >= 0 && b.parent < jc) out.children[b.parent].push_back(i);
    }
    out.handR = findJoint(names, "hand_r");
    out.handL = findJoint(names, "hand_l");
    out.armUR = findJoint(names, "upperarm_r");
    out.armLR = findJoint(names, "lowerarm_r");
    out.armUL = findJoint(names, "upperarm_l");
    out.armLL = findJoint(names, "lowerarm_l");
    out.legUR = findJoint(names, "thigh_r");
    out.legLR = findJoint(names, "calf_r");
    out.legUL = findJoint(names, "thigh_l");
    out.legLL = findJoint(names, "calf_l");
    out.ankleR = findJoint(names, "foot_r");
    out.ankleL = findJoint(names, "foot_l");
    out.ballR = findJoint(names, "ball_r");
    out.ballL = findJoint(names, "ball_l");
    out.pelvis = findJoint(names, "pelvis");
    out.spine0 = findJoint(names, "spine_01");
    out.spine = findJoint(names, "spine_02");
    out.spine2 = findJoint(names, "spine_03");
    out.spine3 = out.spine2; // three vertebrae: the upper-chest share of the lean and twist goes to spine_03 too
    out.chest = findJoint(names, "neck_01");
    out.neck = out.chest;
    out.head = findJoint(names, "head");
    out.clavL = findJoint(names, "clavicle_l");
    out.clavR = findJoint(names, "clavicle_r");
    out.parent.assign(jc, -1);
    for (int i = 0; i < jc; ++i) out.parent[i] = hb.bones[i].parent >= 0 && hb.bones[i].parent < jc ? hb.bones[i].parent : -1;
    {
        static const char* fingerNames[5] = {"thumb", "index", "middle", "ring", "pinky"};
        bool all = true;
        for (int side = 0; side < 2; ++side)
            for (int f = 0; f < 5; ++f)
                for (int k = 0; k < 3; ++k) {
                    char nm[32];
                    std::snprintf(nm, sizeof(nm), "%s_0%d_%c", fingerNames[f], k + 1, side == 0 ? 'l' : 'r');
                    out.finger[side][f][k] = findJoint(names, nm);
                    all &= out.finger[side][f][k] >= 0;
                }
        (void)all; // the curl axes and the hand frame come from setupHands below
    }
    out.count = jc;
    // Hit boxes are the same for everyone (head at the top of a 1.78 m hull), so a person may only differ from that
    // by a few centimetres: shorter and taller bodies are scaled into 1.70 .. 1.86 m, keeping the head on its box.
    float shown = std::clamp(height, MatchConfig::kStandHeight * 0.955f, MatchConfig::kStandHeight * 1.045f);
    out.scale = shown / refH;
    out.trueHeight = height;
    out.modelHeight = hb.maxY - hb.minY;
    out.foot = hb.minY;
    out.ok = out.handR >= 0 && out.pelvis >= 0 && out.head >= 0;
    if (out.ok) {
        setupHands(out);
        prepareMocap(out);
    }
    return out.ok;
}

int ModelLibrary::addViewArms(Team team) {
    if (!humans()) return -1;
    HumanLook look;
    look.gender = 1.0f;
    look.age = 0.58f;
    look.muscle = 0.72f;
    look.weight = 0.48f;
    look.hair.clear();
    look.clothes = {"male_casualsuit02"}; // a fitted long-sleeved top: sleeves down to the gloves
    for (HumanGear& g : look.gear) g = HumanGear{false, false, true, false, false}; // gloves only
    auto* c = new CharacterAsset();
    if (!buildHuman(look, *c, team == Team::T ? "@sleeve_t" : "@sleeve_ct")) {
        releaseParts(c->parts);
        releaseParts(c->fpParts);
        delete c;
        return -1;
    }
    chars_.push_back(c);
    return static_cast<int>(chars_.size()) - 1;
}

int ModelLibrary::addHuman(const HumanLook& look) {
    auto* c = new CharacterAsset();
    if (!buildHuman(look, *c)) {
        releaseParts(c->parts);
        releaseParts(c->fpParts);
        delete c;
        return -1;
    }
    chars_.push_back(c);
    return static_cast<int>(chars_.size()) - 1;
}

std::vector<int> ModelLibrary::addCharacterFiles(const std::vector<std::string>& relPaths) {
    std::vector<int> slots(relPaths.size(), -1);
    if (!device_) return slots;
    clearHumans();
    const ULONGLONG t0 = GetTickCount64();
    const std::string root = modelsRoot();
    const std::string dir = characterDir(root);
    HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool comOwned = SUCCEEDED(com);
    Gpu gpu;
    gpu.device = device_;
    gpu.ctx = ctx_;
    gpu.white = white_;
    gpu.maxDim = kCharacterTexMax;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&gpu.wic));
    auto known = [&](const std::string& p) { // its slot (charPaths_ runs parallel to chars_), or -1
        for (size_t i = 0; i < charPaths_.size(); ++i)
            if (_stricmp(charPaths_[i].c_str(), p.c_str()) == 0) return static_cast<int>(i);
        return -1;
    };
    // A path loaded before keeps its slot; one unloaded since (unloadCharacter) is loaded back into it.
    auto loaded = [&](int slot) { return slot >= 0 && chars_[slot] != nullptr; };
    std::vector<std::string> images;
    for (const std::string& p : relPaths)
        if (!loaded(known(p))) albedoPaths(root + dir + p, images, true);
    gpu.prefetch(images);
    int added = 0;
    for (size_t i = 0; i < relPaths.size(); ++i) {
        int k = known(relPaths[i]);
        int slot = k;
        if (!loaded(k)) {
            auto* c = new CharacterAsset();
            if (loadCharacterFile(gpu, root + dir + relPaths[i], *c)) {
                if (k >= 0) {
                    chars_[slot] = c;
                } else {
                    chars_.push_back(c);
                    charPaths_.push_back(relPaths[i]);
                    slot = static_cast<int>(chars_.size()) - 1;
                }
                ++added;
            } else {
                releaseParts(c->parts);
                releaseParts(c->fpParts);
                delete c;
                slot = -1;
            }
        }
        slots[i] = slot;
    }
    fixedSlots_ = chars_.size();
    for (auto& kv : gpu.cache)
        if (kv.second) kv.second->Release();
    if (gpu.wic) gpu.wic->Release();
    if (comOwned) CoUninitialize();
    char msg[160];
    std::snprintf(msg, sizeof(msg), "Vectorpoint characters: %d operators loaded from %s (%.2f s)\n", added, dir.c_str(),
                  (GetTickCount64() - t0) / 1000.0);
    OutputDebugStringA(msg);
    return slots;
}

void ModelLibrary::unloadCharacter(int slot) {
    if (slot < 2 || slot >= static_cast<int>(fixedSlots_)) return; // stock soldiers and humans stay
    ModelBuilder::releaseChar(chars_[slot]);
}

bool ModelLibrary::characterFileLoaded(int slot) const {
    return slot >= 2 && slot < static_cast<int>(fixedSlots_) && chars_[slot] != nullptr;
}

void ModelLibrary::clearHumans() {
    for (size_t i = fixedSlots_; i < chars_.size(); ++i) ModelBuilder::releaseChar(chars_[i]);
    if (chars_.size() > fixedSlots_) chars_.resize(fixedSlots_);
}

float ModelLibrary::characterShownHeight(int slot) const {
    const CharacterAsset* c = character(slot);
    return (c && c->ok) ? c->modelHeight * c->scale : MatchConfig::kStandHeight;
}

float ModelLibrary::characterHeight(int slot) const {
    const CharacterAsset* c = character(slot);
    return (c && c->ok) ? c->trueHeight : 0.0f;
}

bool ModelLibrary::replaceHuman(int slot, const HumanLook& look) {
    if (slot < 2 || slot >= static_cast<int>(chars_.size()) || !chars_[slot]) return false;
    CharacterAsset fresh;
    if (!buildHuman(look, fresh)) {
        releaseParts(fresh.parts);
        return false;
    }
    releaseParts(chars_[slot]->parts);
    *chars_[slot] = std::move(fresh);
    return true;
}

// ---- First-person arms ----------------------------------------------------------------------------------------

// Moves joint j and everything below it by d.
static void translateSubtree(const ModelLibrary::CharacterAsset* ch, std::vector<CMat>& world, int j, const Vec3& d) {
    std::vector<int> stack{j};
    while (!stack.empty()) {
        int c = stack.back();
        stack.pop_back();
        csetPos(world[c], cpos(world[c]) + d);
        stack.insert(stack.end(), ch->children[c].begin(), ch->children[c].end());
    }
}

// Turns joint j (with its children, about the joint) by the rotation D (row-major 3x3, world space).
static void rotateJointBy(const ModelLibrary::CharacterAsset* ch, std::vector<CMat>& world, int j, const float D[3][3]) {
    float ang = std::acos(clampf((D[0][0] + D[1][1] + D[2][2] - 1.0f) * 0.5f, -1.0f, 1.0f));
    if (ang < 1e-5f) return;
    Vec3 axis{D[2][1] - D[1][2], D[0][2] - D[2][0], D[1][0] - D[0][1]};
    if (length(axis) < 1e-5f) { // half a turn: the axis is the column of (D + I) with the largest diagonal
        int k = (D[0][0] >= D[1][1] && D[0][0] >= D[2][2]) ? 0 : (D[1][1] >= D[2][2] ? 1 : 2);
        axis = {D[0][k] + (k == 0 ? 1.0f : 0.0f), D[1][k] + (k == 1 ? 1.0f : 0.0f), D[2][k] + (k == 2 ? 1.0f : 0.0f)};
    }
    rotateJoint(ch, world, j, axis, ang);
}

// Gives joint j the world rotation whose columns are a, b, c where its bind frame has the hand-local axes la, lb, lc.
static void orientJoint(const ModelLibrary::CharacterAsset* ch, std::vector<CMat>& world, int j, const Vec3& a, const Vec3& b,
                        const Vec3& c, const Vec3& la, const Vec3& lb, const Vec3& lc) {
    const float A[3][3] = {{a.x, b.x, c.x}, {a.y, b.y, c.y}, {a.z, b.z, c.z}};
    const float L[3][3] = {{la.x, lb.x, lc.x}, {la.y, lb.y, lc.y}, {la.z, lb.z, lc.z}};
    float R[3][3], D[3][3];
    for (int r = 0; r < 3; ++r)
        for (int col = 0; col < 3; ++col) R[r][col] = A[r][0] * L[col][0] + A[r][1] * L[col][1] + A[r][2] * L[col][2];
    const CMat& w = world[j];
    for (int r = 0; r < 3; ++r)
        for (int col = 0; col < 3; ++col) D[r][col] = R[r][0] * w.m[col][0] + R[r][1] * w.m[col][1] + R[r][2] * w.m[col][2];
    rotateJointBy(ch, world, j, D);
}

// Closes one hand round a cylinder (centre c, unit axis a, radius r: model space): each finger joint curls in small steps,
// proximal joints first, until the bone beyond it would press into the cylinder or the joint runs out of travel - so the
// fingers wrap whatever they hold, whatever its size. A trigger hand's index finger rests on the trigger instead.
static void wrapFingers(const ModelLibrary::CharacterAsset* ch, std::vector<CMat>& world, int side, const Vec3& c, const Vec3& a,
                        float r, bool trigger, float open = 0.0f) {
    if (!ch->hasFingers) return;
    const float travel = 1.0f - 0.85f * clampf(open, 0.0f, 1.0f); // an opening hand keeps its fingers nearly straight
    const int hand = side == 0 ? ch->handL : ch->handR;
    // The thumb only closes a little: it lies along the near side of what the hand holds rather than wrapping it.
    static const float kMax[5][3] = {{0.30f, 0.35f, 0.40f}, {1.15f, 1.30f, 0.90f}, {1.15f, 1.30f, 0.90f}, {1.15f, 1.30f, 0.90f}, {1.15f, 1.30f, 0.90f}};
    static const float kTrigger[3] = {0.40f, 0.55f, 0.30f};
    auto inside = [&](const Vec3& p) {
        Vec3 d = p - c;
        d = d - a * dot(d, a);
        return length(d) < r;
    };
    for (int f = 0; f < 5; ++f) {
        Vec3 axis = rotV(world[hand], ch->curlAxis[side][f]);
        for (int k = 0; k < 3; ++k) {
            const int j = ch->finger[side][f][k];
            if (f == 1 && trigger) {
                rotateJoint(ch, world, j, axis, std::max(0.0f, kTrigger[k] - ch->bindCurl[side][f][k]));
                continue;
            }
            auto tip = [&]() {
                if (k < 2) return cpos(world[ch->finger[side][f][k + 1]]);
                Vec3 p1 = cpos(world[ch->finger[side][f][1]]), p2 = cpos(world[j]);
                return p2 + (p2 - p1) * 0.85f;
            };
            const float limit = std::max(0.0f, kMax[f][k] * travel - ch->bindCurl[side][f][k]);
            const float step = 0.05f;
            for (float done = 0.0f; done + step <= limit; done += step) {
                rotateJoint(ch, world, j, axis, step);
                if (inside(tip())) {
                    rotateJoint(ch, world, j, axis, -step);
                    break;
                }
            }
        }
    }
}

// How a hold places the arms (camera space, x right / y up / z forward): which way each shoulder lies from where its
// hand usually holds and how far (a share of the arm's length: 0.7 bends the elbow about a right angle, 0.9 nearly
// straightens it), which way the elbows point, and each hand's knuckle line (pinky to index) and palm in weapon space.
struct ViewHoldSpec {
    Vec3 shoulderDir[2], pole[2], across[2], palm[2]; // [0] left, [1] right
    float extend[2] = {0.75f, 0.75f};
    // Two-handed guns put the shoulders where they really are instead (camera space, metres: just below and either side
    // of the eye, the right one behind the stock), so the forearms come in from the bottom corners the way a shooter's
    // do and the arms re-bend naturally as the gun moves (aiming, sprinting, reloads).
    bool anatomical = false;
    Vec3 shoulderCam[2];
};
static ViewHoldSpec viewHoldSpec(ViewArmsInput::Hold hold) {
    ViewHoldSpec h;
    h.across[1] = {0.0f, 1.0f, 0.28f}; // firing hand: up the raked grip, palm against its side
    h.palm[1] = {-1.0f, 0.0f, 0.12f};
    switch (hold) {
    case ViewArmsInput::Pistol: // both arms pushed out nearly straight, the support hand wrapped over the firing hand
        h.shoulderDir[1] = {0.20f, -0.30f, -1.0f};
        h.shoulderDir[0] = {-0.35f, -0.30f, -1.0f};
        h.extend[1] = h.extend[0] = 0.90f;
        h.anatomical = true;
        h.shoulderCam[1] = {0.17f, -0.24f, -0.05f};
        h.shoulderCam[0] = {-0.17f, -0.24f, -0.05f};
        h.pole[1] = {0.5f, -0.85f, -0.1f};
        h.pole[0] = {-0.5f, -0.85f, -0.1f};
        h.across[0] = {0.0f, 1.0f, 0.28f};
        h.palm[0] = {1.0f, 0.1f, 0.25f};
        break;
    case ViewArmsInput::Knife: // saber grip: handle angled forward-and-up through the fist, blade ahead of the guard
        h.shoulderDir[1] = {0.26f, -0.32f, -1.0f};
        h.shoulderDir[0] = {-0.30f, -0.30f, -1.0f};
        h.extend[1] = h.extend[0] = 0.78f;
        h.anatomical = true;
        h.shoulderCam[1] = {0.18f, -0.25f, -0.05f};
        h.shoulderCam[0] = {-0.18f, -0.25f, -0.05f};
        h.pole[1] = {0.55f, -0.80f, -0.15f};
        h.pole[0] = {-0.55f, -0.85f, -0.10f};
        h.across[1] = {0.0f, 0.45f, 0.89f};
        h.palm[1] = {-1.0f, 0.0f, 0.0f};
        h.across[0] = {0.0f, 1.0f, 0.0f};
        h.palm[0] = {1.0f, 0.0f, 0.0f};
        break;
    case ViewArmsInput::OneHand: // grenade
        h.shoulderDir[1] = {0.30f, -0.30f, -1.0f};
        h.shoulderDir[0] = {-0.30f, -0.30f, -1.0f};
        h.extend[1] = h.extend[0] = 0.75f;
        h.pole[1] = {0.55f, -0.8f, -0.2f};
        h.pole[0] = {-0.5f, -0.85f, -0.1f};
        h.across[0] = {0.0f, 1.0f, 0.0f};
        h.palm[0] = {1.0f, 0.0f, 0.0f};
        break;
    case ViewArmsInput::Bomb: // carried in both hands
        h.shoulderDir[1] = {0.35f, -0.30f, -1.0f};
        h.shoulderDir[0] = {-0.35f, -0.30f, -1.0f};
        h.extend[1] = h.extend[0] = 0.75f;
        h.pole[1] = {0.55f, -0.8f, -0.1f};
        h.pole[0] = {-0.55f, -0.8f, -0.1f};
        h.across[0] = {0.0f, 1.0f, 0.28f};
        h.palm[0] = {1.0f, 0.0f, 0.12f};
        break;
    default: // shouldered long gun: the firing elbow bent and out to the right, the support arm reaching along the gun
        h.shoulderDir[1] = {0.25f, -0.25f, -1.0f};
        h.shoulderDir[0] = {-0.35f, -0.75f, -0.55f};
        h.extend[1] = 0.72f;
        h.extend[0] = 0.78f;
        h.anatomical = true;
        h.shoulderCam[1] = {0.15f, -0.21f, -0.07f};
        // The support shoulder low and near the middle with the elbow down, so the forearm rises to the gun from
        // underneath (mostly hidden by it) instead of crossing the picture from the left.
        h.shoulderCam[0] = {-0.11f, -0.35f, -0.05f};
        h.pole[1] = {0.60f, -0.78f, -0.15f};
        h.pole[0] = {-0.45f, -0.89f, 0.05f};
        // The support hand on the left side of the handguard: palm against its lower left, thumb along the top, fingers
        // round underneath and up the right side; the knuckles rise a little toward the muzzle.
        h.across[0] = {0.0f, 0.12f, 1.0f};
        h.palm[0] = {0.55f, 0.83f, 0.0f};
        break;
    }
    return h;
}

// Upper arm and forearm lengths in the bind pose (model units), side 0 left / 1 right.
static float l1Arm(const ModelLibrary::CharacterAsset* ch, int side) {
    const int up = side ? ch->armUR : ch->armUL, lo = side ? ch->armLR : ch->armLL;
    return length(cpos(ch->bind[lo]) - cpos(ch->bind[up]));
}
static float l2Arm(const ModelLibrary::CharacterAsset* ch, int side) {
    const int lo = side ? ch->armLR : ch->armLL, hand = side ? ch->handR : ch->handL;
    return length(cpos(ch->bind[hand]) - cpos(ch->bind[lo]));
}

bool ModelLibrary::poseViewArms(int slot, const ViewArmsInput& in, ViewArmsPose& out) const {
    const CharacterAsset* ch = character(slot);
    if (!ch || !ch->ok || !ch->hasHands) return false;
    const int need[] = {ch->armUL, ch->armLL, ch->handL, ch->armUR, ch->armLR, ch->handR, ch->head};
    for (int j : need)
        if (j < 0 || j >= ch->count) return false;
    const float sc = std::max(ch->scale, 0.05f);
    std::vector<CMat> world = ch->bind;

    // Model space to camera space: the eyes at the camera, no rotation. The pose works in glTF axes (X mirrored).
    Vec3 eyeG = (ch->eyeL >= 0 && ch->eyeR >= 0) ? (cpos(ch->bind[ch->eyeL]) + cpos(ch->bind[ch->eyeR])) * 0.5f
                                                 : cpos(ch->bind[ch->head]) + Vec3{0.0f, 0.04f, 0.075f};
    const Vec3 eyeE = toGltf(eyeG);
    auto camPoint = [&](const Vec3& c) { return toGltf(c / sc + eyeE); };
    auto gunPoint = [&](const Vec3& w) { return camPoint(xformRow(w, in.gun)); };
    auto gunDir = [&](const Vec3& w) {
        Vec3 d{w.x * in.gun.m[0][0] + w.y * in.gun.m[1][0] + w.z * in.gun.m[2][0],
               w.x * in.gun.m[0][1] + w.y * in.gun.m[1][1] + w.z * in.gun.m[2][1],
               w.x * in.gun.m[0][2] + w.y * in.gun.m[1][2] + w.z * in.gun.m[2][2]};
        return normalize(toGltf(d));
    };
    const ViewHoldSpec hs = viewHoldSpec(in.hold);
    out.reachError = 0.0f;
    Vec3 gripC{}, gripA{0, 1, 0};

    for (int pass = 0; pass < 2; ++pass) {
        const int side = pass == 0 ? 1 : 0; // the firing hand first: a pistol's support hand closes over it
        const bool right = side == 1;
        if (!right && !in.leftOnGun) continue;
        const int clav = right ? ch->clavR : ch->clavL, up = right ? ch->armUR : ch->armUL;
        const int lo = right ? ch->armLR : ch->armLL, hand = right ? ch->handR : ch->handL;

        // The hand's frame: knuckle line and palm from the hold, wrist-to-knuckles completing it with the bind's handedness.
        Vec3 acrossD = gunDir(hs.across[side]);
        Vec3 palmD = gunDir(hs.palm[side]);
        palmD = normalize(palmD - acrossD * dot(palmD, acrossD));
        const Vec3 al = ch->handAlong[side], ac = ch->handAcross[side], pa = ch->handPalm[side];
        const float hand3 = dot(ac, cross(pa, al)) >= 0.0f ? 1.0f : -1.0f;
        Vec3 alongD = cross(acrossD, palmD) * hand3;
        // Centre of what the hand holds, relative to the wrist: in front of the palm, about two thirds of the way to the knuckles.
        auto gripOffset = [&](float rad) { return alongD * (ch->handLen[side] * 0.62f) + palmD * ((rad + 0.012f) / sc); };

        float rad;
        Vec3 wrist, cylC, cylA;
        if (right) {
            rad = in.gripRadius;
            cylC = gunPoint(in.gripR);
            cylA = acrossD;
            wrist = cylC - gripOffset(rad);
            gripC = cylC;
            gripA = cylA;
        } else if (in.hold == ViewArmsInput::Pistol) {
            rad = in.gripRadius + 0.014f; // over the firing hand's fingers
            cylA = gripA;
            cylC = gripC - gripA * (0.022f / sc);
            wrist = cylC - gripOffset(rad);
        } else {
            rad = in.holdRadius;
            cylC = gunPoint(in.holdL);
            cylA = gunDir(in.holdVertical ? in.holdAxis : Vec3{0.0f, 0.0f, 1.0f});
            wrist = cylC - gripOffset(rad);
        }

        // Shoulder: off-screen, placed from where this hand usually holds (so it stays put while the hand moves, e.g. to
        // the magazine) at the distance that gives the hold's elbow bend; reaching a little further if it must.
        const Vec3 bS = cpos(ch->bind[up]), bE = cpos(ch->bind[lo]), bW = cpos(ch->bind[hand]);
        const float l1 = length(bE - bS), l2 = length(bW - bE);
        Vec3 restWrist = wrist;
        if (!right && in.hold != ViewArmsInput::Pistol) restWrist = gunPoint(in.holdRestL) - gripOffset(rad);
        // Taken off its hold (reloads): toward what it holds now - its frame, what it closes round and where.
        if (!right && in.leftAway > 0.0f) {
            const float k = clampf(in.leftAway, 0.0f, 1.0f);
            auto mix = [k](const Vec3& a, const Vec3& b) { return a + (b - a) * k; };
            Vec3 aAcross = gunDir(in.awayAcross), aPalm = gunDir(in.awayPalm);
            aPalm = normalize(aPalm - aAcross * dot(aPalm, aAcross));
            Vec3 bAcross = mix(acrossD, aAcross), bPalm = mix(palmD, aPalm);
            acrossD = length(bAcross) > 1e-3f ? normalize(bAcross) : aAcross;
            bPalm = bPalm - acrossD * dot(bPalm, acrossD);
            palmD = length(bPalm) > 1e-3f ? normalize(bPalm) : normalize(aPalm - acrossD * dot(aPalm, acrossD));
            alongD = cross(acrossD, palmD) * hand3;
            Vec3 aAxis = gunDir(in.awayAxis);
            if (dot(aAxis, cylA) < 0.0f) aAxis = aAxis * -1.0f;
            Vec3 bAxis = mix(cylA, aAxis);
            cylA = length(bAxis) > 1e-3f ? normalize(bAxis) : aAxis;
            cylC = mix(cylC, gunPoint(in.awayAt));
            rad = lerpf(rad, in.awayRadius, k);
            wrist = cylC - gripOffset(rad);
        }
        // A rifle's support hand keeps its wrist nearly straight: the hand points the way the forearm runs (from a
        // first solve of the elbow), turned toward wrapping round what it holds only as far as a wrist bends - all the
        // way round a vertical foregrip, about half way round a handguard (held at a slant, as shooters do) - with the
        // palm facing what it holds. Taken off the gun (reloads) it keeps the frame it reaches with.
        if (!right && in.hold == ViewArmsInput::Rifle && hs.anatomical && !in.holdVertical) {
            // Under a handguard: the palm underneath facing up, the fingers running forward and right to curl up the far
            // side, the thumb along the near side - from behind the gun only the thumb shows.
            const float keep = 1.0f - clampf(in.leftAway, 0.0f, 1.0f);
            if (keep > 0.01f) {
                Vec3 newAlong = normalize(alongD + (gunDir({0.55f, 0.0f, 0.83f}) - alongD) * keep);
                Vec3 p0 = gunDir({-0.15f, 1.0f, 0.0f});
                Vec3 newPalm = p0 - newAlong * dot(p0, newAlong);
                if (length(newPalm) > 1e-4f) {
                    Vec3 bp = normalize(palmD + (normalize(newPalm) - palmD) * keep);
                    palmD = normalize(bp - newAlong * dot(bp, newAlong));
                    alongD = newAlong;
                    acrossD = cross(palmD, alongD) * hand3;
                    wrist = cylC - gripOffset(rad);
                }
            }
        }
        if (!right && in.hold == ViewArmsInput::Rifle && hs.anatomical && in.holdVertical) {
            const float keep = 1.0f - clampf(in.leftAway, 0.0f, 1.0f);
            const Vec3 A = normalize(cylA);
            for (int it = 0; it < 2 && keep > 0.01f; ++it) {
                const Vec3 sh0 = camPoint(hs.shoulderCam[side] + Vec3{-0.06f, -0.17f, 0.02f} * clampf(in.aim, 0.0f, 1.0f));
                const Vec3 toW0 = wrist - sh0;
                const float d0 = clampf(length(toW0), std::fabs(l1Arm(ch, side) - l2Arm(ch, side)) + 1e-3f,
                                        (l1Arm(ch, side) + l2Arm(ch, side)) * 0.9995f);
                const Vec3 dir0 = normalize(toW0);
                Vec3 pole0 = toGltf(hs.pole[side]);
                Vec3 bend0 = pole0 - dir0 * dot(pole0, dir0);
                bend0 = length(bend0) > 1e-4f ? normalize(bend0) : Vec3{0.0f, -1.0f, 0.0f};
                const float L1 = l1Arm(ch, side), L2 = l2Arm(ch, side);
                const float c0 = clampf((L1 * L1 + d0 * d0 - L2 * L2) / (2.0f * L1 * d0), -1.0f, 1.0f);
                const Vec3 E0 = sh0 + dir0 * (L1 * c0) + bend0 * (L1 * std::sqrt(std::max(0.0f, 1.0f - c0 * c0)));
                const Vec3 F = normalize(sh0 + dir0 * d0 - E0);
                Vec3 Fp = F - A * dot(F, A);
                if (length(Fp) < 1e-3f) break;
                Fp = normalize(Fp);
                const float k = in.holdVertical ? 1.0f : 0.5f;
                const Vec3 want = normalize(F + (Fp - F) * k);
                Vec3 newAlong = normalize(alongD + (want - alongD) * keep);
                // The palm: round a foregrip, toward it from where the wrist is (the hand on its left, fingers round
                // the front); under a handguard, facing up and a little right, so the hand cups it from below.
                Vec3 toAxis = in.holdVertical ? cylC - wrist : gunDir({0.35f, 1.0f, 0.0f});
                toAxis = toAxis - A * dot(toAxis, A);
                Vec3 newPalm = toAxis - newAlong * dot(toAxis, newAlong);
                if (length(newPalm) < 1e-4f) break;
                palmD = normalize(newPalm);
                alongD = normalize(newAlong - palmD * dot(newAlong, palmD));
                acrossD = cross(palmD, alongD) * hand3; // so that cross(across, palm) * hand3 is the hand's direction
                wrist = cylC - gripOffset(rad);
            }
        }
        // Aiming, the support elbow tucks down under the gun so the forearm stays low in the sight picture.
        Vec3 shCam = hs.shoulderCam[side];
        if (!right && in.hold == ViewArmsInput::Rifle) shCam = shCam + Vec3{-0.06f, -0.17f, 0.02f} * clampf(in.aim, 0.0f, 1.0f);
        Vec3 sh = hs.anatomical ? camPoint(shCam)
                                : restWrist + normalize(toGltf(hs.shoulderDir[side])) * (hs.extend[side] * (l1 + l2));
        {
            Vec3 toW = wrist - sh;
            float d = length(toW), reach = (l1 + l2) * 0.97f;
            if (d > reach) sh = sh + toW * (std::min(d - reach, 0.10f / sc) / d);
            // Not folded tighter than the elbow can bend (a gun pulled in close): the shoulder gives way backwards.
            float closest = (l1 + l2) * 0.42f;
            if (d < closest && d > 1e-4f) sh = sh - toW * ((closest - d) / d);
        }
        translateSubtree(ch, world, clav >= 0 ? clav : up, sh - cpos(world[up]));

        // Elbow: the arm's triangle, bent toward the pole.
        Vec3 toW = wrist - sh;
        float d = clampf(length(toW), std::fabs(l1 - l2) + 1e-3f, (l1 + l2) * 0.9995f);
        Vec3 dir = normalize(toW);
        Vec3 pole = toGltf(hs.pole[side]);
        Vec3 bend = pole - dir * dot(pole, dir);
        bend = length(bend) > 1e-4f ? normalize(bend) : Vec3{0.0f, -1.0f, 0.0f};
        float cosA = clampf((l1 * l1 + d * d - l2 * l2) / (2.0f * l1 * d), -1.0f, 1.0f);
        Vec3 E = sh + dir * (l1 * cosA) + bend * (l1 * std::sqrt(std::max(0.0f, 1.0f - cosA * cosA)));
        Vec3 W = sh + dir * d;

        // Upper arm: its bone onto the shoulder-elbow line with the elbow's hinge across the bend, so the elbow folds
        // the way the mesh's elbow does; then the forearm about that hinge onto the wrist.
        {
            Vec3 ub = normalize(bE - bS), fb = normalize(bW - bE);
            Vec3 hb = cross(ub, fb);
            Vec3 ud = normalize(E - sh), fd = normalize(W - E);
            Vec3 hd = cross(ud, fd);
            if (length(hb) > 1e-4f && length(hd) > 1e-4f) {
                hb = normalize(hb);
                hd = normalize(hd);
                Vec3 bb = cross(ub, hb), bd = cross(ud, hd);
                const float Fd[3][3] = {{ud.x, hd.x, bd.x}, {ud.y, hd.y, bd.y}, {ud.z, hd.z, bd.z}};
                const float Fb[3][3] = {{ub.x, hb.x, bb.x}, {ub.y, hb.y, bb.y}, {ub.z, hb.z, bb.z}};
                float D[3][3];
                for (int r = 0; r < 3; ++r)
                    for (int col = 0; col < 3; ++col) D[r][col] = Fd[r][0] * Fb[col][0] + Fd[r][1] * Fb[col][1] + Fd[r][2] * Fb[col][2];
                rotateJointBy(ch, world, up, D);
                Vec3 e = cpos(world[lo]);
                Vec3 fc = normalize(cpos(world[hand]) - e);
                float ang = std::atan2(dot(cross(fc, fd), hd), dot(fc, fd));
                rotateJoint(ch, world, lo, hd, ang);
            } else {
                twoBoneW(ch, world, up, lo, hand, wrist, pole);
            }
        }

        // Forearm twist: the hand turns to its grip; the forearm takes part of the turn along its length (the elbow none).
        const Vec3 e = cpos(world[lo]), wpos = cpos(world[hand]);
        const Vec3 fa = normalize(wpos - e);
        {
            Vec3 cur = rotV(world[hand], ac);
            cur = cur - fa * dot(cur, fa);
            Vec3 want = acrossD - fa * dot(acrossD, fa);
            if (length(cur) > 1e-4f && length(want) > 1e-4f) {
                cur = normalize(cur);
                want = normalize(want);
                float tw = std::atan2(dot(cross(cur, want), fa), dot(cur, want));
                const int t0 = ch->forearmTwist[side][0], t1 = ch->forearmTwist[side][1];
                if (t0 >= 0 && t1 >= 0) {
                    rotateJoint(ch, world, t0, fa, 0.35f * tw);
                    rotateJoint(ch, world, t1, fa, 0.70f * tw);
                } else {
                    rotateJoint(ch, world, lo, fa, 0.40f * tw);
                }
            }
        }
        orientJoint(ch, world, hand, alongD, acrossD, palmD, al, ac, pa);
        out.reachError += length(cpos(world[hand]) - wrist) * sc;
        {
            auto toCam = [&](const Vec3& g) { return (toGltf(g) - eyeE) * sc; };
            out.hold[side] = toCam(cylC);
            out.wrist[side] = toCam(cpos(world[hand]));
            out.knuckles[side] = toCam((cpos(world[ch->finger[side][1][0]]) + cpos(world[ch->finger[side][4][0]])) * 0.5f);
        }

        // Fingers round the grip: steady anatomical fist on the knife handle so fingers never pop or over-curl;
        // dynamic cylinder wrap on firearms and grenades (with the trigger finger on the trigger).
        if (in.hold == ViewArmsInput::Knife) {
            curlFingers(ch, world, side, 0.90f, false);
        } else {
            wrapFingers(ch, world, side, cylC, cylA, (rad + 0.008f) / sc, right && in.trigger, right ? 0.0f : in.leftOpen);
        }
    }

    skinBones(ch, world, out.bones);
    out.boneCount = ch->count;
    out.toCamera = Mat4::translation(-eyeE.x, -eyeE.y, -eyeE.z) * Mat4::scale(sc, sc, sc);
    out.parts = ch->fpParts.empty() ? &ch->parts : &ch->fpParts;
    // Only the arms are drawn: everything at and below each upper arm (with its twist bones, hand and fingers).
    for (int i = 0; i < kMaxSkinBones; ++i) out.mask[i] = 0.0f;
    for (int side = 0; side < 2; ++side) {
        if (side == 0 && !in.leftOnGun) continue;
        std::vector<int> stack{side == 0 ? ch->armUL : ch->armUR};
        while (!stack.empty()) {
            int c = stack.back();
            stack.pop_back();
            if (c < kMaxSkinBones) out.mask[c] = 1.0f;
            stack.insert(stack.end(), ch->children[c].begin(), ch->children[c].end());
        }
    }
    return true;
}


bool loadImageFile(ID3D11Device* device, const std::string& path, unsigned maxDim, unsigned thumbMax, LoadedImage& out,
                   int blurRadius) {
    return loadImageFileImpl(device, path, maxDim, thumbMax, out, blurRadius);
}

} // namespace us
