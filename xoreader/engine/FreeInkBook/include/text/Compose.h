// XOReader: letters with separate marks (Unicode NFD).
//
// A file can store "é" as one character or as "e" and a mark, and a Korean
// syllable as its parts. Fonts have the joined characters.
#pragma once

#include <stdint.h>

namespace freeink {
namespace book {

// The character that `base` and the mark (or the next Korean part) after it
// make together. 0: there is none.
uint32_t compose(uint32_t base, uint32_t mark);

// Marks and Korean parts that can join the character before them.
constexpr bool joinsBefore(uint32_t cp) {
  return (cp >= 0x0300 && cp <= 0x036F) || (cp >= 0x0653 && cp <= 0x0655) || (cp >= 0x1161 && cp <= 0x1175) ||
         (cp >= 0x11A8 && cp <= 0x11C2) || cp == 0x3099 || cp == 0x309A;
}

}  // namespace book
}  // namespace freeink
