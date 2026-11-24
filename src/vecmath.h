#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace us {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;

struct Vec2 {
    float x = 0.0f;
    float z = 0.0f;
};

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;

    Vec3 operator+(const Vec3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vec3 operator-(const Vec3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    Vec3 operator*(float s) const { return {x * s, y * s, z * s}; }
    Vec3 operator/(float s) const { return {x / s, y / s, z / s}; }
    Vec3& operator+=(const Vec3& o) { x += o.x; y += o.y; z += o.z; return *this; }
    Vec3& operator-=(const Vec3& o) { x -= o.x; y -= o.y; z -= o.z; return *this; }
    Vec3& operator*=(float s) { x *= s; y *= s; z *= s; return *this; }
};

inline float dot(const Vec3& a, const Vec3& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

inline Vec3 cross(const Vec3& a, const Vec3& b) {
    return {
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x,
    };
}

inline float lengthSq(const Vec3& v) { return dot(v, v); }
inline float length(const Vec3& v) { return std::sqrt(lengthSq(v)); }

inline Vec3 normalize(const Vec3& v) {
    float len = length(v);
    if (len < 1e-6f) return {0.0f, 0.0f, 1.0f};
    return v / len;
}

inline float distXZ(const Vec3& a, const Vec3& b) {
    return std::hypot(a.x - b.x, a.z - b.z);
}

inline float clampf(float v, float lo, float hi) {
    return std::max(lo, std::min(hi, v));
}

inline float lerpf(float a, float b, float t) {
    return a + (b - a) * t;
}

inline float wrapAngle(float a) {
    return std::atan2(std::sin(a), std::cos(a));
}

inline float approachAngle(float current, float target, float maxStep) {
    float delta = wrapAngle(target - current);
    if (std::fabs(delta) <= maxStep) return wrapAngle(target);
    return wrapAngle(current + (delta > 0.0f ? maxStep : -maxStep));
}

inline Vec3 anglesToDir(float yaw, float pitch) {
    float cp = std::cos(pitch);
    return {std::sin(yaw) * cp, std::sin(pitch), std::cos(yaw) * cp};
}

// Row-vector 4x4 matrix (v' = v * M)
struct Mat4 {
    float m[4][4]{};

    static Mat4 identity() {
        Mat4 r{};
        r.m[0][0] = r.m[1][1] = r.m[2][2] = r.m[3][3] = 1.0f;
        return r;
    }

    static Mat4 translation(float tx, float ty, float tz) {
        Mat4 r = identity();
        r.m[3][0] = tx;
        r.m[3][1] = ty;
        r.m[3][2] = tz;
        return r;
    }

    static Mat4 scale(float sx, float sy, float sz) {
        Mat4 r{};
        r.m[0][0] = sx;
        r.m[1][1] = sy;
        r.m[2][2] = sz;
        r.m[3][3] = 1.0f;
        return r;
    }

    static Mat4 rotationX(float a) {
        Mat4 r = identity();
        float c = std::cos(a), s = std::sin(a);
        r.m[1][1] = c;  r.m[1][2] = s;
        r.m[2][1] = -s; r.m[2][2] = c;
        return r;
    }

    static Mat4 rotationY(float a) {
        // Left-handed: +yaw turns +Z toward +X
        Mat4 r = identity();
        float c = std::cos(a), s = std::sin(a);
        r.m[0][0] = c;  r.m[0][2] = -s;
        r.m[2][0] = s;  r.m[2][2] = c;
        return r;
    }

    static Mat4 rotationZ(float a) {
        Mat4 r = identity();
        float c = std::cos(a), s = std::sin(a);
        r.m[0][0] = c;  r.m[0][1] = s;
        r.m[1][0] = -s; r.m[1][1] = c;
        return r;
    }

    static Mat4 lookAtLH(const Vec3& eye, const Vec3& target, const Vec3& up) {
        Vec3 z = normalize(target - eye);
        Vec3 x = normalize(cross(up, z));
        Vec3 y = cross(z, x);
        Mat4 r{};
        r.m[0][0] = x.x; r.m[0][1] = y.x; r.m[0][2] = z.x; r.m[0][3] = 0.0f;
        r.m[1][0] = x.y; r.m[1][1] = y.y; r.m[1][2] = z.y; r.m[1][3] = 0.0f;
        r.m[2][0] = x.z; r.m[2][1] = y.z; r.m[2][2] = z.z; r.m[2][3] = 0.0f;
        r.m[3][0] = -dot(x, eye);
        r.m[3][1] = -dot(y, eye);
        r.m[3][2] = -dot(z, eye);
        r.m[3][3] = 1.0f;
        return r;
    }

    static Mat4 perspectiveLH(float fovYRad, float aspect, float zn, float zf) {
        float h = 1.0f / std::tan(fovYRad * 0.5f);
        float w = h / std::max(0.01f, aspect);
        float a = zf / (zf - zn);
        float b = -zn * zf / (zf - zn);
        Mat4 r{};
        r.m[0][0] = w;
        r.m[1][1] = h;
        r.m[2][2] = a;
        r.m[2][3] = 1.0f;
        r.m[3][2] = b;
        return r;
    }

    static Mat4 orthographicLH(float w, float h, float zn, float zf) {
        Mat4 r{};
        r.m[0][0] = 2.0f / w;
        r.m[1][1] = 2.0f / h;
        r.m[2][2] = 1.0f / (zf - zn);
        r.m[3][2] = -zn / (zf - zn);
        r.m[3][3] = 1.0f;
        return r;
    }

    Mat4 operator*(const Mat4& o) const {
        Mat4 r{};
        for (int i = 0; i < 4; ++i) {
            for (int j = 0; j < 4; ++j) {
                r.m[i][j] =
                    m[i][0] * o.m[0][j] +
                    m[i][1] * o.m[1][j] +
                    m[i][2] * o.m[2][j] +
                    m[i][3] * o.m[3][j];
            }
        }
        return r;
    }
};

struct Rng {
    uint32_t state = 1;
    explicit Rng(uint32_t seed = 1) : state(seed ? seed : 1u) {}
    uint32_t nextU32() {
        state = state + 0x6D2B79F5u;
        uint32_t t = state;
        t = (t ^ (t >> 15)) * (t | 1u);
        t ^= t + (t ^ (t >> 7)) * (t | 61u);
        return t ^ (t >> 14);
    }
    float nextFloat() {
        return static_cast<float>(nextU32() >> 8) / 16777216.0f;
    }
    int nextInt(int lo, int hi) {
        if (hi <= lo) return lo;
        return lo + static_cast<int>(nextU32() % static_cast<uint32_t>(hi - lo + 1));
    }
};

} // namespace us
