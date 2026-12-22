// XOReader: figure glyph blocks in .cpfont files (fonts/src/core/blocks.ts).
//
// A .cpfont holds only glyphs that have a codepoint, so OpenType figure
// variants are stored at Private Use codepoints. The font build must use
// the same values.
#pragma once

#include <stdint.h>

namespace freeink {
namespace book {
namespace figureBlock {

constexpr uint32_t OLDSTYLE = 0xEB00;     // + digit: old-style figure (onum)
constexpr uint32_t NUMERATOR = 0xEB10;    // + digit: numerator figure (numr)
constexpr uint32_t DENOMINATOR = 0xEB20;  // + digit: denominator figure (dnom)
constexpr uint16_t HEADER_FLAG = 0x0004;

}  // namespace figureBlock
}  // namespace book
}  // namespace freeink
