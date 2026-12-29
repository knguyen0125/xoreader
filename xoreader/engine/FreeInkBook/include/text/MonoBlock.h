// XOReader: the monospace letters of a .cpfont file (fonts/src/core/blocks.ts).
//
// A family is one font, and code needs a second one. Its ASCII letters are at
// Private Use codepoints. The text of a run stays as it is in the book: the
// flag kStyleMono says that the letters come from this block. So line breaks,
// words and places in the text know nothing about it.
#pragma once

#include <stdint.h>

#include "text/LetterKinds.h"

namespace freeink {
namespace book {

// A run's and a span's style flag: monospace letters.
constexpr uint8_t kStyleMono = 1u << 5;

namespace monoBlock {

constexpr uint32_t BASE = 0xEC00;  // + ASCII - 0x20

// The number to draw and measure for `cp`: monospace letters, and Chinese
// characters in their Japanese form.
constexpr uint32_t glyphFor(uint32_t cp, uint8_t styleFlags) {
  return (styleFlags & kStyleMono) != 0 && cp >= 0x20 && cp <= 0x7E       ? BASE + cp - 0x20
         : (styleFlags & kStyleJapanese) != 0 && letterKinds::isHan(cp) ? letterKinds::kInJapanese + cp
                                                                        : cp;
}

}  // namespace monoBlock
}  // namespace book
}  // namespace freeink
