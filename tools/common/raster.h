// A small software renderer for the asset tools' check pictures (what Blender's Workbench renders were used for):
// flat-coloured triangles, a studio-style light, z-buffered, through an orthographic or perspective camera placed
// like a Blender camera (location + XYZ Euler rotation in degrees; it looks down its local -Z with +Y up).
#pragma once

#include <array>
#include <vector>

#include "image.h"
#include "toolkit.h"

namespace tk {

struct RTri {
    V3 p[3];
    std::array<float, 3> color;  // linear 0..1
};

struct RCamera {
    V3 location;
    V3 rotationDeg;      // Blender XYZ Euler
    bool ortho = true;
    double orthoScale = 2.0;  // ortho: the view's extent along the image's longer side, in scene units
    double lensMm = 50.0;     // perspective: focal length on a 36 mm sensor
    int width = 800, height = 600;
    std::array<float, 3> background{0.25f, 0.25f, 0.27f};
};

// Scene coordinates are Blender's (Z up). Two-sided lighting; colours go out as sRGB.
Image render(const std::vector<RTri>& tris, const RCamera& cam);

}  // namespace tk
