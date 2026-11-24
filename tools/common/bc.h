// Block compression for the asset tools' textures (the same encoders texbuild uses for the world materials): BC1 for
// opaque colour, BC3 (BC1 colour + an 8-value alpha block) for colour with alpha, a mip chain filtered in linear
// light, and a DDS writer the game's loader reads (DXT1 / DXT5 four-character codes).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "image.h"

namespace tk {

// One compressed level: BC1 (8 bytes per 4x4 block) or BC3 (16 bytes per block, alpha first).
std::vector<uint8_t> compressBC(const Image& img, bool alpha);
// Half-size image (box filter; colour averaged in linear light, alpha as is).
Image halfSize(const Image& img);
// Compresses img and its mips down to 4 x 4 and writes a DDS file (dimensions are rounded up to multiples of 4 first).
void writeCompressedDds(const std::string& path, Image img, bool alpha);

}  // namespace tk
