// Images for the asset tools: any format Windows Imaging Component reads (PNG, JPEG, BMP, TIFF, ...), loaded as 8-bit
// RGBA top row first, written as 8-bit PNG (RGB or RGBA). Also a box-filter downscale like Blender's Image.scale().
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tk {

struct Image {
    int w = 0, h = 0;
    std::vector<uint8_t> px;  // RGBA, rows top to bottom
    uint8_t* at(int x, int y) { return &px[((size_t)y * w + x) * 4]; }
    const uint8_t* at(int x, int y) const { return &px[((size_t)y * w + x) * 4]; }
    bool empty() const { return w == 0; }
};

// Fails (exits) when the file cannot be read, unless `optional` (then an empty image).
Image loadImage(const std::string& path, bool optional = false);
Image loadImageMemory(const void* data, size_t size, const char* what = "image");
// Writes a PNG; channels 3 drops the alpha. Creates the folder.
void savePng(const std::string& path, const Image& img, int channels = 4);
// Box-filter resample to w x h: shrinking matches Blender's Image.scale() on byte images texel for texel.
Image resizeBox(const Image& src, int w, int h);
// Nearest-texel resample.
Image resizeNearest(const Image& src, int w, int h);
// True when the file is an image WIC can read (by trying).
bool imageReadable(const std::string& path);

}  // namespace tk
