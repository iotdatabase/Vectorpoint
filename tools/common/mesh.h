// Polygon meshes for the asset tools, in Blender's frame (z up), with what the character builder needs from Blender:
// OBJ / FBX loading the way Blender's importers place things, welding, loose-part islands, decimation, edge splits.
#pragma once

#include <array>
#include <string>
#include <vector>

#include "image.h"
#include "toolkit.h"

namespace tk {

struct Material {
    std::string name;
    double color[3] = {0.8, 0.8, 0.8};  // linear
    double rough = 0.5, metal = 0.0;
    std::string colorTex, roughTex, metalTex, normalTex;  // file paths ('' none)
};

struct PolyMesh {
    std::vector<V3> v;
    std::vector<std::array<float, 4>> vcol;  // per vertex colour (linear), or empty
    std::vector<std::array<float, 4>> vrm;   // per vertex (roughness, metal, 0, 1), or empty
    std::vector<int> vtag;                   // per vertex tag (the A-pose state), or empty
    std::vector<int> fstart{0};              // face f's corners are [fstart[f], fstart[f + 1])
    std::vector<int> cv;                     // corner -> vertex
    std::vector<std::array<double, 2>> cuv;  // corner UV (Blender / OBJ convention: v up), or empty
    std::vector<V3> cn;                      // corner normal, or empty
    std::vector<int> fmat;                   // face -> material
    std::vector<int> fobj;                   // face -> source object (part)
    std::vector<Material> mats;
    std::vector<std::string> objNames;

    int nf() const { return (int)fstart.size() - 1; }
    int fsize(int f) const { return fstart[f + 1] - fstart[f]; }
    void addFace(const std::vector<int>& verts, int mat, int obj, const std::vector<std::array<double, 2>>* uv = nullptr,
                 const std::vector<V3>* n = nullptr);
    void transform(const M3& m, V3 t = {});  // positions and normals
    void append(const PolyMesh& o);           // joins (materials appended, indices shifted)
    // Keeps only the faces with keep[f]; drops vertices no face uses (vertex order kept). Returns old -> new vertex.
    std::vector<int> keepFaces(const std::vector<char>& keep);
};

// Blender's OBJ import (Y up in the file -> z up: (x, y, z) -> (x, -z, y)): one object per 'o' / 'g', vertex colours
// (sRGB in the file, linear here), per-corner UVs and normals, MTL materials (Kd, Pr, Pm, map_Kd / map_Pr / map_Pm /
// map_Bump relative to the OBJ).
PolyMesh loadObj(const std::string& path);

// Merges vertices closer than `dist` (Blender's merge by distance); faces left with fewer than 3 corners go.
// Returns the vertex count after.
size_t weld(PolyMesh& m, double dist);
// One normal per smooth fan (the corners round a vertex that faces join by edges), the mean of its corners' - how
// Blender keeps custom normals once welding has joined the fans across a seam.
void smoothFans(PolyMesh& m);
// Loose parts: a label per vertex (vertices joined by faces share one).
std::vector<int> islands(const PolyMesh& m);
// Decimates the faces of each part (fobj) toward a triangle count per part: want[obj] (0 or more than it has = leave
// alone). Triangulates the parts it touches. UV seams and normals are kept as corner data.
void decimateParts(PolyMesh& m, const std::vector<double>& want);
// Splits the mesh open along the given edges (vertex pairs): each vertex on a cut gets one copy per fan of faces
// the cuts separate. Returns new vertex -> original vertex.
std::vector<int> splitEdges(PolyMesh& m, const std::vector<std::pair<int, int>>& edges);
// Triangles of every face (fan), with the face each came from.
void triangulate(const PolyMesh& m, std::vector<std::array<int, 3>>& cornerTris, std::vector<int>& triFace);

double srgbToLinear(double c);
double linearToSrgb(double c);

}  // namespace tk
