// Minimal PNG writer for 8-bit grayscale images. It stores the image data in
// uncompressed deflate blocks, so it needs no compression library. The files
// are larger than compressed PNGs, which is acceptable for a baseline.
#pragma once

#include <cstdint>
#include <string>

namespace xo {

// `gray` is width*height bytes, row-major, 0 = black, 255 = white.
bool writeGrayPng(const std::string& path, const uint8_t* gray, int width, int height);

}  // namespace xo
