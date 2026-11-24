// Texture baking for the asset tools (what Cycles' bake did): a triangle BVH for ray casts, the texels a mesh's UV
// triangles cover (with the surface point and normal under each), ambient occlusion, and margin dilation.
#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "image.h"
#include "toolkit.h"

namespace tk {

// Bounding volume hierarchy over triangles; any-hit and nearest-hit queries.
class Bvh {
public:
    void build(const std::vector<V3>& pos, const std::vector<std::array<uint32_t, 3>>& tris);
    bool occluded(V3 o, V3 d, double tmax) const;                 // any hit in (0, tmax)
    bool nearest(V3 o, V3 d, double tmax, double& t, int& tri, double& u, double& v) const;
    size_t size() const { return tris_.size(); }
    // The nearest point of any triangle to p (within maxDist): triangle, barycentric (u, v) of corners 1 and 2, point.
    bool closest(V3 p, double maxDist, int& tri, double& u, double& v, V3& q) const;

private:
    struct Node { float lo[3], hi[3]; int left = -1, right = -1, first = 0, count = 0; };
    struct T { V3 a, e1, e2; };
    std::vector<Node> nodes_;
    std::vector<T> tris_;
    std::vector<int> order_;
    int buildNode(std::vector<int>& idx, int first, int count, const std::vector<V3>& cen, const std::vector<std::array<V3, 2>>& box);
    template <bool AnyHit> bool trace(V3 o, V3 d, double tmax, double& t, int& tri, double& u, double& v) const;
};

// A mesh to bake: positions and (per-vertex) normals in world space, UVs (0..1, v down like glTF), triangles.
struct BakeMesh {
    std::vector<V3> pos, nrm;
    std::vector<std::array<double, 2>> uv;
    std::vector<std::array<uint32_t, 3>> tris;
};

// The texels of a size x size atlas the mesh's UV triangles cover (texel centres), with the surface point, the
// interpolated normal and the face's own normal there, and which triangle.
struct Texel { int x, y, tri; V3 p, n, fn; };
std::vector<Texel> coverTexels(const BakeMesh& m, int size);

// Ambient occlusion at each texel: the fraction of `samples` cosine-weighted rays over the normal that reach `distance`
// without hitting `scene` (1 = open). Deterministic (a stratified pattern per texel). Runs on all cores.
std::vector<float> bakeAO(const std::vector<Texel>& texels, const Bvh& scene, int samples, double distance, bool useFaceNormal = false);

// Grows the covered texels (mask != 0) outward by `px` texels, each new texel taking the mean of its covered
// neighbours (as a bake margin does), so mip-mapping and filtering never reach the empty background.
void dilate(Image& img, std::vector<uint8_t>& mask, int px);

}  // namespace tk
