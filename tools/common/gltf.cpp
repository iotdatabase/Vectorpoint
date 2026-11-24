#include "gltf.h"

#include <cmath>
#include <functional>

namespace tk {

M4 operator*(const M4& a, const M4& b) {
    M4 r;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) {
            double s = 0;
            for (int k = 0; k < 4; ++k) s += a.at(i, k) * b.at(k, j);
            r.at(i, j) = s;
        }
    return r;
}

V3 transformPoint(const M4& a, V3 p) {
    return {a.at(0, 0) * p.x + a.at(0, 1) * p.y + a.at(0, 2) * p.z + a.at(0, 3),
            a.at(1, 0) * p.x + a.at(1, 1) * p.y + a.at(1, 2) * p.z + a.at(1, 3),
            a.at(2, 0) * p.x + a.at(2, 1) * p.y + a.at(2, 2) * p.z + a.at(2, 3)};
}

V3 transformDir(const M4& a, V3 d) {
    return {a.at(0, 0) * d.x + a.at(0, 1) * d.y + a.at(0, 2) * d.z, a.at(1, 0) * d.x + a.at(1, 1) * d.y + a.at(1, 2) * d.z,
            a.at(2, 0) * d.x + a.at(2, 1) * d.y + a.at(2, 2) * d.z};
}

M4 transpose(const M4& a) {
    M4 r;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) r.at(i, j) = a.at(j, i);
    return r;
}

M4 inverse(const M4& a) {
    // Gauss-Jordan with partial pivoting.
    double m[4][8];
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 8; ++j) m[i][j] = j < 4 ? a.at(i, j) : (j - 4 == i ? 1.0 : 0.0);
    for (int c = 0; c < 4; ++c) {
        int p = c;
        for (int r = c + 1; r < 4; ++r)
            if (std::fabs(m[r][c]) > std::fabs(m[p][c])) p = r;
        if (p != c)
            for (int j = 0; j < 8; ++j) std::swap(m[p][j], m[c][j]);
        const double d = m[c][c];
        if (d == 0) fail("singular matrix");
        for (int j = 0; j < 8; ++j) m[c][j] /= d;
        for (int r = 0; r < 4; ++r) {
            if (r == c) continue;
            const double f = m[r][c];
            for (int j = 0; j < 8; ++j) m[r][j] -= f * m[c][j];
        }
    }
    M4 r;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) r.at(i, j) = m[i][j + 4];
    return r;
}

M4 trs(V3 t, Q4 q, V3 s) {
    const M3 R = quatToMat(q);
    M4 r;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) r.at(i, j) = R[i][j] * s[j];
    r.at(0, 3) = t.x;
    r.at(1, 3) = t.y;
    r.at(2, 3) = t.z;
    return r;
}

// ---------------------------------------------------------------- reading
GltfFile GltfFile::load(const std::string& path) {
    GltfFile g;
    g.dir = pathStr(u8path(path).parent_path());
    const auto bytes = readBytes(u8path(path));
    std::vector<uint8_t> glbBin;
    if (bytes.size() >= 12 && !std::memcmp(bytes.data(), "glTF", 4)) {
        size_t pos = 12;
        while (pos + 8 <= bytes.size()) {
            uint32_t len, type;
            std::memcpy(&len, &bytes[pos], 4);
            std::memcpy(&type, &bytes[pos + 4], 4);
            if (type == 0x4E4F534A) g.j = Json::parse(std::string_view((const char*)&bytes[pos + 8], len));
            else if (type == 0x004E4942) glbBin.assign(bytes.begin() + pos + 8, bytes.begin() + pos + 8 + len);
            pos += 8 + ((len + 3) & ~3u);
        }
    } else {
        g.j = Json::parse(std::string_view((const char*)bytes.data(), bytes.size()));
    }
    for (auto& b : g.j["buffers"].a) {
        if (b.has("uri")) {
            const std::string uri = b["uri"].str();
            if (startsWith(uri, "data:")) fail("%s: data: URIs are not supported", path.c_str());
            g.buffers.push_back(readBytes(u8path(g.dir) / u8path(uri)));
        } else {
            g.buffers.push_back(glbBin);
        }
    }
    return g;
}

static int compCount(const std::string& type) {
    if (type == "SCALAR") return 1;
    if (type == "VEC2") return 2;
    if (type == "VEC3") return 3;
    if (type == "VEC4" || type == "MAT2") return 4;
    if (type == "MAT3") return 9;
    if (type == "MAT4") return 16;
    fail("accessor type %s", type.c_str());
}

static int compSize(int ct) { return ct == 5120 || ct == 5121 ? 1 : ct == 5122 || ct == 5123 ? 2 : 4; }

static double readComp(const uint8_t* p, int ct, bool normalized) {
    switch (ct) {
    case 5120: { int8_t v; std::memcpy(&v, p, 1); return normalized ? std::max(v / 127.0, -1.0) : v; }
    case 5121: return normalized ? *p / 255.0 : *p;
    case 5122: { int16_t v; std::memcpy(&v, p, 2); return normalized ? std::max(v / 32767.0, -1.0) : v; }
    case 5123: { uint16_t v; std::memcpy(&v, p, 2); return normalized ? v / 65535.0 : v; }
    case 5125: { uint32_t v; std::memcpy(&v, p, 4); return v; }
    case 5126: { float v; std::memcpy(&v, p, 4); return v; }
    }
    fail("component type %d", ct);
}

std::vector<double> GltfFile::read(int accessor, int* compsOut) const {
    const Json& a = j["accessors"][accessor];
    const int comps = compCount(a["type"].str()), ct = (int)a["componentType"].integer();
    const bool norm = a["normalized"].truthy();
    const size_t n = (size_t)a["count"].integer();
    if (compsOut) *compsOut = comps;
    std::vector<double> out(n * comps, 0.0);
    if (a.has("bufferView")) {
        const Json& v = j["bufferViews"][a["bufferView"].integer()];
        const auto& buf = buffers[(size_t)v["buffer"].integer()];
        const size_t base = (size_t)v["byteOffset"].integer(0) + (size_t)a["byteOffset"].integer(0);
        const size_t stride = v.has("byteStride") ? (size_t)v["byteStride"].integer() : (size_t)comps * compSize(ct);
        for (size_t i = 0; i < n; ++i)
            for (int c = 0; c < comps; ++c) out[i * comps + c] = readComp(&buf[base + i * stride + (size_t)c * compSize(ct)], ct, norm);
    }
    if (a.has("sparse")) {
        const Json& sp = a["sparse"];
        const size_t sn = (size_t)sp["count"].integer();
        const Json& iv = j["bufferViews"][sp["indices"]["bufferView"].integer()];
        const Json& vv = j["bufferViews"][sp["values"]["bufferView"].integer()];
        const int ict = (int)sp["indices"]["componentType"].integer();
        const auto& ib = buffers[(size_t)iv["buffer"].integer()];
        const auto& vb = buffers[(size_t)vv["buffer"].integer()];
        const size_t io = (size_t)iv["byteOffset"].integer(0) + (size_t)sp["indices"]["byteOffset"].integer(0);
        const size_t vo = (size_t)vv["byteOffset"].integer(0) + (size_t)sp["values"]["byteOffset"].integer(0);
        for (size_t k = 0; k < sn; ++k) {
            const size_t idx = (size_t)readComp(&ib[io + k * compSize(ict)], ict, false);
            for (int c = 0; c < comps; ++c)
                out[idx * comps + c] = readComp(&vb[vo + (k * comps + c) * compSize(ct)], ct, norm);
        }
    }
    return out;
}

std::vector<uint32_t> GltfFile::readIndices(int accessor) const {
    auto d = read(accessor);
    std::vector<uint32_t> out(d.size());
    for (size_t i = 0; i < d.size(); ++i) out[i] = (uint32_t)d[i];
    return out;
}

std::vector<uint8_t> GltfFile::imageBytes(int image) const {
    const Json& im = j["images"][image];
    if (im.has("bufferView")) {
        const Json& v = j["bufferViews"][im["bufferView"].integer()];
        const auto& buf = buffers[(size_t)v["buffer"].integer()];
        const size_t o = (size_t)v["byteOffset"].integer(0), n = (size_t)v["byteLength"].integer();
        return std::vector<uint8_t>(buf.begin() + o, buf.begin() + o + n);
    }
    std::string uri = im["uri"].str();
    // Percent-escapes in URIs (spaces as %20).
    std::string dec;
    for (size_t i = 0; i < uri.size(); ++i) {
        if (uri[i] == '%' && i + 2 < uri.size()) {
            dec += (char)std::strtol(uri.substr(i + 1, 2).c_str(), nullptr, 16);
            i += 2;
        } else {
            dec += uri[i];
        }
    }
    return readBytes(u8path(dir) / u8path(dec));
}

Image GltfFile::image(int image) const {
    auto b = imageBytes(image);
    return loadImageMemory(b.data(), b.size(), "glTF image");
}

M4 GltfFile::localMatrix(int node) const {
    const Json& n = j["nodes"][node];
    M4 m;
    if (n.has("matrix")) {
        for (int i = 0; i < 16; ++i) m.m[i] = n["matrix"][i].num();
        return m;
    }
    V3 t{0, 0, 0}, s{1, 1, 1};
    Q4 r{0, 0, 0, 1};
    if (n.has("translation")) t = {n["translation"][0].num(), n["translation"][1].num(), n["translation"][2].num()};
    if (n.has("scale")) s = {n["scale"][0].num(), n["scale"][1].num(), n["scale"][2].num()};
    if (n.has("rotation")) r = {n["rotation"][0].num(), n["rotation"][1].num(), n["rotation"][2].num(), n["rotation"][3].num()};
    return trs(t, r, s);
}

std::vector<int> GltfFile::parents() const {
    std::vector<int> p(j["nodes"].size(), -1);
    for (size_t i = 0; i < j["nodes"].size(); ++i)
        for (auto& c : j["nodes"][i]["children"].a) p[(size_t)c.integer()] = (int)i;
    return p;
}

std::vector<M4> GltfFile::worldMatrices() const {
    const size_t n = j["nodes"].size();
    std::vector<M4> w(n);
    std::vector<bool> done(n, false);
    const auto par = parents();
    std::function<void(size_t)> visit = [&](size_t i) {
        if (done[i]) return;
        if (par[i] >= 0) {
            visit((size_t)par[i]);
            w[i] = w[(size_t)par[i]] * localMatrix((int)i);
        } else {
            w[i] = localMatrix((int)i);
        }
        done[i] = true;
    };
    for (size_t i = 0; i < n; ++i) visit(i);
    return w;
}

// ---------------------------------------------------------------- writing
int GltfWriter::add(const void* data, size_t count, int comps, int ct, const char* type, int target, bool minmax) {
    while (bin.size() % 4) bin.push_back(0);
    const size_t off = bin.size(), bytes = count * comps * compSize(ct);
    bin.insert(bin.end(), (const uint8_t*)data, (const uint8_t*)data + bytes);
    Json v = Json::object();
    v["buffer"] = 0;
    v["byteOffset"] = off;
    v["byteLength"] = bytes;
    if (target) v["target"] = target;
    views.push(v);
    Json a = Json::object();
    a["bufferView"] = views.size() - 1;
    a["componentType"] = ct;
    a["count"] = count;
    a["type"] = type;
    if (minmax && ct == 5126 && count) {
        const float* f = (const float*)data;
        Json mn = Json::array(), mx = Json::array();
        for (int c = 0; c < comps; ++c) {
            float lo = f[c], hi = f[c];
            for (size_t i = 1; i < count; ++i) lo = std::min(lo, f[i * comps + c]), hi = std::max(hi, f[i * comps + c]);
            mn.push((double)lo);
            mx.push((double)hi);
        }
        a["min"] = mn;
        a["max"] = mx;
    }
    accessors.push(a);
    return (int)accessors.size() - 1;
}

int GltfWriter::addFloats(const std::vector<float>& v, int comps, const char* type, int target, bool minmax) {
    return add(v.data(), v.size() / comps, comps, 5126, type, target, minmax);
}

}  // namespace tk
