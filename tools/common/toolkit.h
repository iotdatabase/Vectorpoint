// Shared helpers for Vectorpoint's C++ asset tools (tools\*.cpp): files and paths, a little-endian byte writer,
// double-precision vectors and matrices, and the handful of numpy routines the tools were first written with
// (gradient, percentile, median, unwrap, moving averages) - implemented to give the same numbers.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <numeric>
#include <string>
#include <string_view>
#include <vector>

namespace tk {

namespace fs = std::filesystem;
constexpr double kPi = 3.14159265358979323846;

// ---------------------------------------------------------------- errors, files, paths
[[noreturn]] void fail(const char* fmt, ...);
std::string readText(const fs::path& p);                 // whole file; fails if missing
std::vector<uint8_t> readBytes(const fs::path& p);
void writeBytes(const fs::path& p, const void* data, size_t n);  // creates the folder
inline void writeBytes(const fs::path& p, const std::vector<uint8_t>& b) { writeBytes(p, b.data(), b.size()); }
void writeText(const fs::path& p, const std::string& s);
// A .gz file's contents (or the file itself when it is not gzip-compressed).
std::vector<uint8_t> readMaybeGz(const fs::path& p);
std::vector<uint8_t> gunzip(const std::vector<uint8_t>& gz);
// Python's sorted(os.listdir(d)) / os.listdir(d) (the file system's own order).
std::vector<std::string> listDir(const fs::path& d, bool sorted = true);
// A path as UTF-8 (generic: forward slashes).
std::string pathStr(const fs::path& p, bool generic = false);
inline fs::path u8path(const std::string& s) { return fs::path(std::u8string((const char8_t*)s.data(), s.size())); }
// os.path.relpath(p, base) with forward slashes.
std::string relPath(const fs::path& p, const fs::path& base);
// The project folder: the current directory if it holds build.bat, else the first parent of the executable that does.
fs::path projectRoot();
bool hasArg(int argc, char** argv, const char* name);
const char* argValue(int argc, char** argv, const char* name, const char* fallback = nullptr);
std::vector<std::string> splitWs(std::string_view s);    // whitespace tokens
double toDouble(std::string_view s);                     // correctly rounded (like Python's float())
long long toInt(std::string_view s);
std::string lower(std::string s);
bool startsWith(std::string_view s, std::string_view p);
bool endsWith(std::string_view s, std::string_view p);
std::string strip(std::string_view s);
std::string format(const char* fmt, ...);

// ---------------------------------------------------------------- little-endian byte writer
struct Bytes {
    std::vector<uint8_t> b;
    void raw(const void* p, size_t n) { b.insert(b.end(), (const uint8_t*)p, (const uint8_t*)p + n); }
    void u8(uint32_t v) { b.push_back(uint8_t(v)); }
    void u16(uint32_t v) { uint16_t x = uint16_t(v); raw(&x, 2); }
    void u32(uint32_t v) { raw(&v, 4); }
    void i32(int32_t v) { raw(&v, 4); }
    void f32(double v) { float x = float(v); raw(&x, 4); }
    void str8(const std::string& s) { u8(uint32_t(s.size())); raw(s.data(), s.size()); }
    void str(const char* s) { raw(s, std::strlen(s)); }
    void pad4() { while (b.size() % 4) b.push_back(0); }
    size_t size() const { return b.size(); }
};

// ---------------------------------------------------------------- double vectors and 3 x 3 matrices
struct V3 {
    double x = 0, y = 0, z = 0;
    double& operator[](int i) { return (&x)[i]; }
    double operator[](int i) const { return (&x)[i]; }
};
inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator-(V3 a) { return {-a.x, -a.y, -a.z}; }
inline V3 operator*(V3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }
inline V3 operator*(double s, V3 a) { return {a.x * s, a.y * s, a.z * s}; }
inline V3 operator/(V3 a, double s) { return {a.x / s, a.y / s, a.z / s}; }
inline V3 mul(V3 a, V3 b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }
inline V3& operator+=(V3& a, V3 b) { a = a + b; return a; }
inline V3& operator-=(V3& a, V3 b) { a = a - b; return a; }
inline double dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline double norm(V3 a) { return std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z); }
inline V3 normalized(V3 a) { double n = norm(a); return n > 0 ? a / n : a; }
inline V3 vmin(V3 a, V3 b) { return {std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)}; }
inline V3 vmax(V3 a, V3 b) { return {std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)}; }

struct M3 {
    double m[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    double* operator[](int i) { return m[i]; }
    const double* operator[](int i) const { return m[i]; }
};
inline M3 operator*(const M3& a, const M3& b) {
    M3 r;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j];
    return r;
}
inline V3 operator*(const M3& a, V3 v) {
    return {a.m[0][0] * v.x + a.m[0][1] * v.y + a.m[0][2] * v.z, a.m[1][0] * v.x + a.m[1][1] * v.y + a.m[1][2] * v.z,
            a.m[2][0] * v.x + a.m[2][1] * v.y + a.m[2][2] * v.z};
}
inline M3 transpose(const M3& a) {
    M3 r;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) r.m[i][j] = a.m[j][i];
    return r;
}

// Quaternions (x, y, z, w), the conventions the motion builder uses.
struct Q4 {
    double x = 0, y = 0, z = 0, w = 1;
};
Q4 matToQuat(const M3& m);
M3 quatToMat(const Q4& q);
Q4 quatMul(const Q4& a, const Q4& b);
inline Q4 quatConj(const Q4& q) { return {-q.x, -q.y, -q.z, q.w}; }
inline double qdot(const Q4& a, const Q4& b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }
Q4 quatSlerp(const Q4& a, Q4 b, double t);
Q4 quatNormalize(const Q4& q);

// ---------------------------------------------------------------- numpy equivalents
double pyMod(double a, double b);                                  // Python's % (result takes b's sign)
double percentile(std::vector<double> v, double q);                // np.percentile, linear
double median(std::vector<double> v);                              // np.median
double meanPairwise(const double* v, size_t n, size_t stride = 1); // np.mean's pairwise summation
std::vector<double> gradient(const std::vector<double>& f, double dt);  // np.gradient, uniform spacing
std::vector<V3> gradient(const std::vector<V3>& f, double dt);
std::vector<double> unwrap(const std::vector<double>& p);          // np.unwrap
std::vector<double> smooth(const std::vector<double>& x, int k);  // edge-padded moving average (the motion builder)
std::vector<V3> smooth(const std::vector<V3>& x, int k);
// Runs [start, end) of true values.
std::vector<std::pair<int, int>> runs(const std::vector<bool>& mask);

}  // namespace tk
