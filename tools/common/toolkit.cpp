#include "toolkit.h"

#include <charconv>
#include <cstdarg>
#include <fstream>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "ufbx/ufbx.h"

namespace tk {

void fail(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::fputs("error: ", stderr);
    std::vfprintf(stderr, fmt, ap);
    std::fputc('\n', stderr);
    va_end(ap);
    std::exit(1);
}

std::string format(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char buf[2048];
    int n = std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < (int)sizeof buf) return std::string(buf, n > 0 ? n : 0);
    std::string s(n + 1, '\0');
    va_start(ap, fmt);
    std::vsnprintf(s.data(), s.size(), fmt, ap);
    va_end(ap);
    s.resize(n);
    return s;
}

std::vector<uint8_t> readBytes(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) fail("cannot open %s", p.string().c_str());
    f.seekg(0, std::ios::end);
    std::vector<uint8_t> b((size_t)f.tellg());
    f.seekg(0);
    f.read((char*)b.data(), b.size());
    return b;
}

std::string readText(const fs::path& p) {
    auto b = readBytes(p);
    return std::string(b.begin(), b.end());
}

void writeBytes(const fs::path& p, const void* data, size_t n) {
    if (p.has_parent_path()) fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary);
    if (!f) fail("cannot write %s", p.string().c_str());
    f.write((const char*)data, n);
}

void writeText(const fs::path& p, const std::string& s) { writeBytes(p, s.data(), s.size()); }

std::string pathStr(const fs::path& p, bool generic) {
    const std::u8string u = generic ? p.generic_u8string() : p.u8string();
    return std::string((const char*)u.data(), u.size());
}

std::vector<uint8_t> gunzip(const std::vector<uint8_t>& gz) {
    if (gz.size() < 18 || gz[0] != 0x1f || gz[1] != 0x8b || gz[2] != 8) fail("not a gzip stream");
    const uint8_t flags = gz[3];
    size_t pos = 10;
    if (flags & 4) pos += 2 + (gz[pos] | (gz[pos + 1] << 8));  // FEXTRA
    if (flags & 8) while (pos < gz.size() && gz[pos++]) {}     // FNAME
    if (flags & 16) while (pos < gz.size() && gz[pos++]) {}    // FCOMMENT
    if (flags & 2) pos += 2;                                    // FHCRC
    const size_t n = gz.size();
    const uint32_t isize = gz[n - 4] | (gz[n - 3] << 8) | (gz[n - 2] << 16) | ((uint32_t)gz[n - 1] << 24);
    // ISIZE is the size modulo 4 GB: grow the guess until the stream fits (only matters past 4 GB).
    std::vector<uint8_t> out(isize ? isize : 1);
    ufbx_inflate_input in = {};
    in.total_size = n - 8 - pos;
    in.data = gz.data() + pos;
    in.data_size = in.total_size;
    in.no_header = true;
    in.no_checksum = true;
    ufbx_inflate_retain retain = {};
    retain.initialized = false;
    const ptrdiff_t got = ufbx_inflate(out.data(), out.size(), &in, &retain);
    if (got < 0) fail("gzip: corrupt deflate stream (%d)", (int)got);
    out.resize((size_t)got);
    return out;
}

std::vector<uint8_t> readMaybeGz(const fs::path& p) {
    auto b = readBytes(p);
    if (b.size() >= 2 && b[0] == 0x1f && b[1] == 0x8b) return gunzip(b);
    return b;
}

std::vector<std::string> listDir(const fs::path& d, bool sorted) {
    std::vector<std::string> out;
    if (!fs::is_directory(d)) return out;
    for (auto& e : fs::directory_iterator(d)) out.push_back(pathStr(e.path().filename()));
    if (sorted) std::sort(out.begin(), out.end());
    return out;
}

std::string relPath(const fs::path& p, const fs::path& base) {
    fs::path a = fs::absolute(p).lexically_normal(), b = fs::absolute(base).lexically_normal();
    return pathStr(a.lexically_relative(b), true);
}

fs::path projectRoot() {
    if (fs::exists(fs::current_path() / "build.bat")) return fs::current_path();
    wchar_t buf[MAX_PATH];
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    for (fs::path d = fs::path(buf).parent_path(); !d.empty(); d = d.parent_path()) {
        if (fs::exists(d / "build.bat")) return d;
        if (d == d.parent_path()) break;
    }
    fail("run from the Vectorpoint project folder (the one with build.bat)");
}

bool hasArg(int argc, char** argv, const char* name) {
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], name)) return true;
    return false;
}

const char* argValue(int argc, char** argv, const char* name, const char* fallback) {
    for (int i = 1; i + 1 < argc; ++i)
        if (!std::strcmp(argv[i], name)) return argv[i + 1];
    return fallback;
}

std::vector<std::string> splitWs(std::string_view s) {
    std::vector<std::string> out;
    size_t i = 0, n = s.size();
    while (i < n) {
        while (i < n && (unsigned char)s[i] <= ' ') ++i;
        size_t j = i;
        while (j < n && (unsigned char)s[j] > ' ') ++j;
        if (j > i) out.emplace_back(s.substr(i, j - i));
        i = j;
    }
    return out;
}

double toDouble(std::string_view s) {
    double v = 0;
    const char* b = s.data();
    const char* e = b + s.size();
    if (b < e && *b == '+') ++b;
    auto r = std::from_chars(b, e, v);
    if (r.ec != std::errc()) fail("not a number: '%.*s'", (int)s.size(), s.data());
    return v;
}

long long toInt(std::string_view s) {
    long long v = 0;
    const char* b = s.data();
    if (!s.empty() && *b == '+') ++b;
    auto r = std::from_chars(b, s.data() + s.size(), v);
    if (r.ec != std::errc()) fail("not an integer: '%.*s'", (int)s.size(), s.data());
    return v;
}

std::string lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}
bool startsWith(std::string_view s, std::string_view p) { return s.substr(0, p.size()) == p; }
bool endsWith(std::string_view s, std::string_view p) { return s.size() >= p.size() && s.substr(s.size() - p.size()) == p; }
std::string strip(std::string_view s) {
    size_t a = 0, b = s.size();
    while (a < b && (unsigned char)s[a] <= ' ') ++a;
    while (b > a && (unsigned char)s[b - 1] <= ' ') --b;
    return std::string(s.substr(a, b - a));
}

// ---------------------------------------------------------------- quaternions
Q4 matToQuat(const M3& a) {
    const double m00 = a[0][0], m11 = a[1][1], m22 = a[2][2];
    const double tr = m00 + m11 + m22;
    Q4 q;
    if (tr > 0) {
        double s = std::sqrt(std::max(tr + 1.0, 1e-12)) * 2;
        q = {(a[2][1] - a[1][2]) / s, (a[0][2] - a[2][0]) / s, (a[1][0] - a[0][1]) / s, 0.25 * s};
    } else if (m00 > m11 && m00 > m22) {
        double s = std::sqrt(std::max(1.0 + m00 - m11 - m22, 1e-12)) * 2;
        q = {0.25 * s, (a[0][1] + a[1][0]) / s, (a[0][2] + a[2][0]) / s, (a[2][1] - a[1][2]) / s};
    } else if (m11 > m22) {
        double s = std::sqrt(std::max(1.0 + m11 - m00 - m22, 1e-12)) * 2;
        q = {(a[0][1] + a[1][0]) / s, 0.25 * s, (a[1][2] + a[2][1]) / s, (a[0][2] - a[2][0]) / s};
    } else {
        double s = std::sqrt(std::max(1.0 + m22 - m00 - m11, 1e-12)) * 2;
        q = {(a[0][2] + a[2][0]) / s, (a[1][2] + a[2][1]) / s, 0.25 * s, (a[1][0] - a[0][1]) / s};
    }
    return quatNormalize(q);
}

M3 quatToMat(const Q4& q) {
    const double x = q.x, y = q.y, z = q.z, w = q.w;
    M3 m;
    m[0][0] = 1 - 2 * (y * y + z * z);
    m[0][1] = 2 * (x * y - z * w);
    m[0][2] = 2 * (x * z + y * w);
    m[1][0] = 2 * (x * y + z * w);
    m[1][1] = 1 - 2 * (x * x + z * z);
    m[1][2] = 2 * (y * z - x * w);
    m[2][0] = 2 * (x * z - y * w);
    m[2][1] = 2 * (y * z + x * w);
    m[2][2] = 1 - 2 * (x * x + y * y);
    return m;
}

Q4 quatMul(const Q4& a, const Q4& b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

Q4 quatNormalize(const Q4& q) {
    double n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    return {q.x / n, q.y / n, q.z / n, q.w / n};
}

Q4 quatSlerp(const Q4& a, Q4 b, double t) {
    double d = qdot(a, b);
    if (d < 0) b = {-b.x, -b.y, -b.z, -b.w};
    d = std::fabs(d);
    const bool lin = d > 0.9995;
    const double om = std::acos(std::clamp(d, -1.0, 1.0));
    double so = std::sin(om);
    if (so < 1e-9) so = 1.0;
    const double wa = lin ? 1 - t : std::sin((1 - t) * om) / so;
    const double wb = lin ? t : std::sin(t * om) / so;
    return quatNormalize({wa * a.x + wb * b.x, wa * a.y + wb * b.y, wa * a.z + wb * b.z, wa * a.w + wb * b.w});
}

// ---------------------------------------------------------------- numpy equivalents
double pyMod(double a, double b) {
    double r = std::fmod(a, b);
    if (r != 0 && ((r < 0) != (b < 0))) r += b;
    return r;
}

double percentile(std::vector<double> v, double q) {
    if (v.empty()) fail("percentile of nothing");
    std::sort(v.begin(), v.end());
    const double n = (double)v.size();
    const double qq = q / 100.0;
    double vi = n * qq + (1.0 + qq * (1.0 - 1.0 - 1.0)) - 1.0;  // numpy's virtual index for the 'linear' method
    vi = std::clamp(vi, 0.0, n - 1);
    const double lo = std::floor(vi);
    const double g = vi - lo;
    const size_t i = (size_t)lo;
    const size_t j = std::min(i + 1, v.size() - 1);
    const double a = v[i], b = v[j], d = b - a;
    return g >= 0.5 ? b - d * (1 - g) : a + d * g;
}

double median(std::vector<double> v) {
    if (v.empty()) fail("median of nothing");
    std::sort(v.begin(), v.end());
    size_t n = v.size();
    return n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2.0;
}

static double pairwiseSum(const double* a, size_t n, size_t s) {
    if (n < 8) {
        double r = 0.0;
        for (size_t i = 0; i < n; ++i) r += a[i * s];
        return r;
    }
    if (n <= 128) {
        double r[8];
        for (int j = 0; j < 8; ++j) r[j] = a[j * s];
        size_t i = 8;
        for (; i < n - (n % 8); i += 8)
            for (int j = 0; j < 8; ++j) r[j] += a[(i + j) * s];
        double res = ((r[0] + r[1]) + (r[2] + r[3])) + ((r[4] + r[5]) + (r[6] + r[7]));
        for (; i < n; ++i) res += a[i * s];
        return res;
    }
    size_t n2 = n / 2;
    n2 -= n2 % 8;
    return pairwiseSum(a, n2, s) + pairwiseSum(a + n2 * s, n - n2, s);
}

double meanPairwise(const double* v, size_t n, size_t stride) { return pairwiseSum(v, n, stride) / (double)n; }

std::vector<double> gradient(const std::vector<double>& f, double dt) {
    const size_t n = f.size();
    std::vector<double> g(n);
    if (n < 2) return g;
    for (size_t i = 1; i + 1 < n; ++i) g[i] = (f[i + 1] - f[i - 1]) / (2.0 * dt);
    g[0] = (f[1] - f[0]) / dt;
    g[n - 1] = (f[n - 1] - f[n - 2]) / dt;
    return g;
}

std::vector<V3> gradient(const std::vector<V3>& f, double dt) {
    std::vector<V3> g(f.size());
    for (int a = 0; a < 3; ++a) {
        std::vector<double> c(f.size());
        for (size_t i = 0; i < f.size(); ++i) c[i] = f[i][a];
        c = gradient(c, dt);
        for (size_t i = 0; i < f.size(); ++i) g[i][a] = c[i];
    }
    return g;
}

std::vector<double> unwrap(const std::vector<double>& p) {
    std::vector<double> out(p);
    double acc = 0;
    for (size_t i = 1; i < p.size(); ++i) {
        const double d = p[i] - p[i - 1];
        double dd = pyMod(d + kPi, 2 * kPi) - kPi;
        if (dd == -kPi && d > 0) dd = kPi;
        double corr = dd - d;
        if (std::fabs(d) < kPi) corr = 0;
        acc += corr;
        out[i] = p[i] + acc;
    }
    return out;
}

std::vector<double> smooth(const std::vector<double>& x, int k) {
    k = std::max(1, k);
    const int n = (int)x.size();
    if (n == 0) return {};
    const double w = 1.0 / k;
    const int h = (k - 1) / 2;
    auto xp = [&](int i) {  // the edge-padded series: k copies of each end
        int j = i - k;
        return x[std::clamp(j, 0, n - 1)];
    };
    std::vector<double> out(n);
    for (int i = 0; i < n; ++i) {
        // np.convolve(..., 'same')[pad:-pad]: the k padded samples ending at i + k + h.
        double s = 0;
        for (int j = i + h + 1; j <= i + k + h; ++j) s += xp(j) * w;
        out[i] = s;
    }
    return out;
}

std::vector<V3> smooth(const std::vector<V3>& x, int k) {
    std::vector<V3> out(x.size());
    for (int a = 0; a < 3; ++a) {
        std::vector<double> c(x.size());
        for (size_t i = 0; i < x.size(); ++i) c[i] = x[i][a];
        c = smooth(c, k);
        for (size_t i = 0; i < x.size(); ++i) out[i][a] = c[i];
    }
    return out;
}

std::vector<std::pair<int, int>> runs(const std::vector<bool>& mask) {
    std::vector<std::pair<int, int>> out;
    int n = (int)mask.size(), i = 0;
    while (i < n) {
        if (!mask[i]) { ++i; continue; }
        int j = i;
        while (j < n && mask[j]) ++j;
        out.push_back({i, j});
        i = j;
    }
    return out;
}

}  // namespace tk
