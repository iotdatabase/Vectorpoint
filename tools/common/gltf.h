// glTF 2.0 for the asset tools: reading .gltf / .glb (accessors, node transforms, embedded images) and writing a
// .gltf + .bin pair (a growing binary buffer with buffer views and accessors).
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "image.h"
#include "json.h"
#include "toolkit.h"

namespace tk {

// 4 x 4 matrix, column-major like glTF (m[col * 4 + row]).
struct M4 {
    double m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    double& at(int r, int c) { return m[c * 4 + r]; }
    double at(int r, int c) const { return m[c * 4 + r]; }
};
M4 operator*(const M4& a, const M4& b);
V3 transformPoint(const M4& a, V3 p);
V3 transformDir(const M4& a, V3 d);
M4 inverse(const M4& a);
M4 transpose(const M4& a);
M4 trs(V3 t, Q4 r, V3 s);

struct GltfFile {
    Json j;
    std::vector<std::vector<uint8_t>> buffers;
    std::string dir;  // the file's folder (external buffers and images)

    static GltfFile load(const std::string& path);
    // An accessor as doubles (normalized integers mapped to 0..1 / -1..1), `comps` per element.
    std::vector<double> read(int accessor, int* comps = nullptr) const;
    std::vector<uint32_t> readIndices(int accessor) const;
    size_t count(int accessor) const { return (size_t)j["accessors"][accessor]["count"].integer(); }
    std::vector<uint8_t> imageBytes(int image) const;  // the encoded file (PNG / JPEG)
    Image image(int image) const;
    M4 localMatrix(int node) const;
    std::vector<M4> worldMatrices() const;  // every node, through the default scene's hierarchy
    std::vector<int> parents() const;       // -1 for roots
};

// Writing: binary data plus the bufferViews / accessors that describe it.
struct GltfWriter {
    std::vector<uint8_t> bin;
    Json views = Json::array(), accessors = Json::array();
    // Adds an element array (count x comps of componentType) and returns its accessor index. target 34962 vertex data,
    // 34963 indices, 0 none. minmax adds min / max (POSITION needs them).
    int add(const void* data, size_t count, int comps, int componentType, const char* type, int target = 0, bool minmax = false);
    int addFloats(const std::vector<float>& v, int comps, const char* type, int target = 34962, bool minmax = false);
};

}  // namespace tk
