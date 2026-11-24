// Automatic skin weights the way Blender's "With Automatic Weights" makes them (bone heat, Baran & Popovic): each
// bone heats the surface it can see nearest, and the heat diffuses over the surface (a cotangent Laplacian solve), on a
// closed voxel copy of the body; then the weights go back to the real mesh by nearest surface point.
#pragma once

#include <array>
#include <string>
#include <vector>

#include "toolkit.h"

namespace tk {

struct TriMesh {
    std::vector<V3> v;
    std::vector<std::array<int, 3>> t;
};

// A closed surface round everything the triangles enclose (Blender's voxel remesh): the triangles are voxelised at
// `voxel` size, the outside flood-filled from the borders, and the boundary of the rest extracted (surface nets on a
// lightly smoothed occupancy field: smoothPasses box-blur passes per axis).
TriMesh voxelRemesh(const std::vector<V3>& pos, const std::vector<std::array<int, 3>>& tris, double voxel, int smoothPasses = 1);
// Keeps the connected pieces with at least `frac` of the biggest one's vertices. Returns how many pieces it dropped.
int dropSmallPieces(TriMesh& m, double frac, int* pieces = nullptr);
// Simplifies toward `targetTris` triangles.
void simplifyTris(TriMesh& m, size_t targetTris);

struct BoneSeg { std::string name; V3 head, tail; };
// Per vertex, a weight per bone (rows: vertices, columns: bones), Blender's thresholds applied (under 0.025 none,
// 0.025..0.05 faded, clamped to 1). Returns false (with a message) when a bone's system could not be solved.
bool boneHeat(const TriMesh& m, const std::vector<BoneSeg>& bones, std::vector<std::vector<float>>& w, std::string* msg = nullptr);
// Weights from the proxy to points: each point takes the weights at its nearest proxy surface point (interpolated
// over that triangle).
std::vector<std::vector<float>> transferWeights(const TriMesh& proxy, const std::vector<std::vector<float>>& w, const std::vector<V3>& points);

}  // namespace tk
