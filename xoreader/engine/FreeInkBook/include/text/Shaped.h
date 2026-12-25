// XOReader: a shaped word in a page (Indic scripts).
//
// Its letters have no characters any more: the shaper gives glyph numbers of the
// font and their positions. A run with letterSpacingQ == kShapedRun holds them
// in place of UTF-8, and after them the text of the book, for words, places and
// clippings:
//   for each glyph: u16 (bits 0-12 the number, bit 13: a small advance, bit 14:
//   no advance, bit 15: an offset follows), u8 (small) or u16 advance in 1/16 px,
//   i8 right, i8 down (px)
//   after `len` bytes: u8 characters, u8 bytes, the text in UTF-8
#pragma once

#include <stdint.h>
#include <string.h>

namespace freeink {
namespace book {

constexpr int8_t kShapedRun = -128;
constexpr uint32_t kGlyphBase = 0xF0000;  // where a .cpfont has glyph 0 of the shaper
constexpr uint16_t kMaxShapedGlyph = 0x1FFF;

struct ShapedGlyph {
  uint16_t glyph;
  int16_t advance16;  // 1/16 px
  int8_t dx, dy;      // px, to the right and down
  bool starts = false;  // a syllable or a letter with its marks starts here (not in the page)
};

inline uint32_t writeShaped(const ShapedGlyph& g, char* out) {
  const bool still = g.advance16 == 0, small = !still && g.advance16 > 0 && g.advance16 < 256, moved = g.dx != 0 || g.dy != 0;
  const auto head = static_cast<uint16_t>(g.glyph | (small ? 0x2000 : 0) | (still ? 0x4000 : 0) | (moved ? 0x8000 : 0));
  uint32_t n = 0;
  out[n++] = static_cast<char>(head & 0xFF);
  out[n++] = static_cast<char>(head >> 8);
  if (!still) {
    out[n++] = static_cast<char>(g.advance16 & 0xFF);
    if (!small) out[n++] = static_cast<char>((g.advance16 >> 8) & 0xFF);
  }
  if (moved) {
    out[n++] = static_cast<char>(g.dx);
    out[n++] = static_cast<char>(g.dy);
  }
  return n;
}

// The glyph at byte `i` of a run; moves `i` behind it. False: damaged data.
inline bool readShaped(const char* text, uint32_t len, uint32_t& i, ShapedGlyph* g) {
  const auto* u = reinterpret_cast<const uint8_t*>(text);
  if (i + 2 > len) return false;
  const auto head = static_cast<uint16_t>(u[i] | u[i + 1] << 8);
  i += 2;
  const uint32_t advance = (head & 0x4000) != 0 ? 0u : (head & 0x2000) != 0 ? 1u : 2u;
  const uint32_t more = advance + ((head & 0x8000) != 0 ? 2u : 0u);
  if (i + more > len) return false;
  *g = {static_cast<uint16_t>(head & kMaxShapedGlyph), 0, 0, 0};
  if (advance > 0) {
    g->advance16 = static_cast<int16_t>(static_cast<uint16_t>(advance == 1 ? u[i] : u[i] | u[i + 1] << 8));
    i += advance;
  }
  if ((head & 0x8000) != 0) {
    g->dx = static_cast<int8_t>(u[i]);
    g->dy = static_cast<int8_t>(u[i + 1]);
    i += 2;
  }
  return true;
}

// Behind the glyphs of a shaped run: the text of the book.
struct ShapedSource {
  const char* text;
  uint8_t chars, bytes;
};
inline ShapedSource shapedSource(const char* run, uint32_t len) {
  const auto* u = reinterpret_cast<const uint8_t*>(run + len);
  return {run + len + 2, u[0], u[1]};
}

}  // namespace book
}  // namespace freeink
