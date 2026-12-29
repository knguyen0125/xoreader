// The glyph record that the rasterizer fills: the fields of CrossPoint's
// EpdGlyph, which Witch Reader's engine uses.
#pragma once

#include <cstdint>

struct EpdGlyph {
  uint8_t width;
  uint8_t height;
  uint16_t advanceX;  // 1/16 px
  int16_t left;
  int16_t top;
  uint16_t dataLength;
  uint32_t dataOffset;
};

// The bytes of a glyph with 2 bits for each pixel, without gaps between the rows.
constexpr uint32_t glyphDataBytes(const uint32_t width, const uint32_t height, const bool twoBit = true) {
  return twoBit ? (width * height + 3) / 4 : (width * height + 7) / 8;
}
