#include "raster.h"

#include <cmath>
#include <limits>

namespace tk {

namespace {

M3 eulerXYZ(V3 deg) {
    const double x = deg.x * kPi / 180, y = deg.y * kPi / 180, z = deg.z * kPi / 180;
    M3 rx, ry, rz;
    rx[1][1] = std::cos(x), rx[1][2] = -std::sin(x), rx[2][1] = std::sin(x), rx[2][2] = std::cos(x);
    ry[0][0] = std::cos(y), ry[0][2] = std::sin(y), ry[2][0] = -std::sin(y), ry[2][2] = std::cos(y);
    rz[0][0] = std::cos(z), rz[0][1] = -std::sin(z), rz[1][0] = std::sin(z), rz[1][1] = std::cos(z);
    return rz * ry * rx;
}

uint8_t srgb(float v) {
    v = std::clamp(v, 0.0f, 1.0f);
    const float s = v <= 0.0031308f ? 12.92f * v : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
    return (uint8_t)(s * 255.0f + 0.5f);
}

}  // namespace

Image render(const std::vector<RTri>& tris, const RCamera& cam) {
    const int W = cam.width, H = cam.height;
    Image img;
    img.w = W;
    img.h = H;
    img.px.resize((size_t)W * H * 4);
    for (int i = 0; i < W * H; ++i) {
        img.px[i * 4] = srgb(cam.background[0]);
        img.px[i * 4 + 1] = srgb(cam.background[1]);
        img.px[i * 4 + 2] = srgb(cam.background[2]);
        img.px[i * 4 + 3] = 255;
    }
    std::vector<float> zbuf((size_t)W * H, std::numeric_limits<float>::infinity());
    const M3 R = eulerXYZ(cam.rotationDeg), Rt = transpose(R);  // camera to world, world to camera
    const double aspect = (double)H / W;
    const V3 lightDir = normalized(V3{0.4, -0.3, 0.85});  // studio-ish key from the camera's upper left
    auto project = [&](V3 p, double& sx, double& sy, double& depth) {
        const V3 c = Rt * (p - cam.location);
        depth = -c.z;
        double x, y;
        if (cam.ortho) {
            // Blender fits the ortho scale to the image's longer side.
            const double sw = W >= H ? cam.orthoScale : cam.orthoScale / aspect;
            x = c.x / sw;
            y = c.y / (sw * aspect);
        } else {
            const double f = cam.lensMm / 36.0;
            if (depth <= 1e-6) return false;
            x = c.x * f / depth;
            y = c.y * f / depth / aspect;
        }
        sx = (x + 0.5) * W;
        sy = (0.5 - y) * H;
        return true;
    };
    for (const RTri& t : tris) {
        double sx[3], sy[3], dz[3];
        bool ok = true;
        for (int k = 0; k < 3; ++k) ok &= project(t.p[k], sx[k], sy[k], dz[k]);
        if (!ok) continue;
        V3 n = cross(t.p[1] - t.p[0], t.p[2] - t.p[0]);
        if (norm(n) <= 0) continue;
        n = normalized(n);
        // Light in camera space, two-sided.
        const V3 nc = Rt * n;
        const double lambert = std::fabs(dot(nc, lightDir));
        const float shade = (float)(0.25 + 0.75 * lambert);
        const double area = (sx[1] - sx[0]) * (sy[2] - sy[0]) - (sx[2] - sx[0]) * (sy[1] - sy[0]);
        if (std::fabs(area) < 1e-12) continue;
        const int x0 = std::max(0, (int)std::floor(std::min({sx[0], sx[1], sx[2]}))), x1 = std::min(W - 1, (int)std::ceil(std::max({sx[0], sx[1], sx[2]})));
        const int y0 = std::max(0, (int)std::floor(std::min({sy[0], sy[1], sy[2]}))), y1 = std::min(H - 1, (int)std::ceil(std::max({sy[0], sy[1], sy[2]})));
        const uint8_t r = srgb(t.color[0] * shade), g = srgb(t.color[1] * shade), b = srgb(t.color[2] * shade);
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                const double px = x + 0.5, py = y + 0.5;
                const double w0 = ((sx[1] - px) * (sy[2] - py) - (sx[2] - px) * (sy[1] - py)) / area;
                const double w1 = ((sx[2] - px) * (sy[0] - py) - (sx[0] - px) * (sy[2] - py)) / area;
                const double w2 = 1 - w0 - w1;
                if (w0 < 0 || w1 < 0 || w2 < 0) continue;
                const float z = (float)(w0 * dz[0] + w1 * dz[1] + w2 * dz[2]);
                float& zb = zbuf[(size_t)y * W + x];
                if (z >= zb) continue;
                zb = z;
                uint8_t* q = img.at(x, y);
                q[0] = r, q[1] = g, q[2] = b;
            }
    }
    return img;
}

}  // namespace tk
