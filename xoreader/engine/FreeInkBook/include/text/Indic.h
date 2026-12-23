// XOReader: what layout must know about the Indic scripts. The shaping itself
// is in engine/shaper. The lists of signs come from CrossPoint's
// lib/Utf8/IndicScripts.h (MIT, Copyright (c) 2025 CrossPoint Reader organization).
#pragma once

#include <stdint.h>

namespace freeink {
namespace book {
namespace indicText {

// Devanagari, Bengali, Gurmukhi, Gujarati, Oriya, Tamil, Telugu, Kannada,
// Malayalam, Sinhala: blocks of 128 characters from U+0900.
constexpr uint32_t kFirst = 0x0900, kLast = 0x0DFF;
constexpr bool isJoiner(uint32_t cp) { return cp == 0x200C || cp == 0x200D; }
constexpr bool isDanda(uint32_t cp) { return cp == 0x0964 || cp == 0x0965; }
// Signs that each script uses: they belong to the text around them.
constexpr bool isShared(uint32_t cp) { return (cp >= 0x0951 && cp <= 0x0954) || isDanda(cp) || isJoiner(cp) || cp == 0x25CC; }
// 0 to 9, or -1.
constexpr int scriptOf(uint32_t cp) { return cp < kFirst || cp > kLast || isShared(cp) ? -1 : static_cast<int>((cp - kFirst) >> 7); }
constexpr bool isLead(uint8_t b0, uint8_t b1) { return b0 == 0xE0 && b1 >= 0xA4 && b1 <= 0xB7; }

constexpr bool isVirama(uint32_t cp) {
  return cp == 0x094D || cp == 0x09CD || cp == 0x0A4D || cp == 0x0ACD || cp == 0x0B4D || cp == 0x0BCD || cp == 0x0C4D || cp == 0x0CCD ||
         cp == 0x0D3B || cp == 0x0D3C || cp == 0x0D4D || cp == 0x0DCA;
}

// Vowel signs and other marks (Mn and Mc of Unicode 15).
inline bool isSign(uint32_t cp) {
  static constexpr uint16_t kSigns[][2] = {
      {0x0900, 0x0903}, {0x093A, 0x093C}, {0x093E, 0x094F}, {0x0951, 0x0957}, {0x0962, 0x0963}, {0x0981, 0x0983}, {0x09BC, 0x09BC}, {0x09BE, 0x09C4},
      {0x09C7, 0x09C8}, {0x09CB, 0x09CD}, {0x09D7, 0x09D7}, {0x09E2, 0x09E3}, {0x09FE, 0x09FE}, {0x0A01, 0x0A03}, {0x0A3C, 0x0A3C}, {0x0A3E, 0x0A42},
      {0x0A47, 0x0A48}, {0x0A4B, 0x0A4D}, {0x0A51, 0x0A51}, {0x0A70, 0x0A71}, {0x0A75, 0x0A75}, {0x0A81, 0x0A83}, {0x0ABC, 0x0ABC}, {0x0ABE, 0x0AC5},
      {0x0AC7, 0x0AC9}, {0x0ACB, 0x0ACD}, {0x0AE2, 0x0AE3}, {0x0AFA, 0x0AFF}, {0x0B01, 0x0B03}, {0x0B3C, 0x0B3C}, {0x0B3E, 0x0B44}, {0x0B47, 0x0B48},
      {0x0B4B, 0x0B4D}, {0x0B55, 0x0B57}, {0x0B62, 0x0B63}, {0x0B82, 0x0B82}, {0x0BBE, 0x0BC2}, {0x0BC6, 0x0BC8}, {0x0BCA, 0x0BCD}, {0x0BD7, 0x0BD7},
      {0x0C00, 0x0C04}, {0x0C3C, 0x0C3C}, {0x0C3E, 0x0C44}, {0x0C46, 0x0C48}, {0x0C4A, 0x0C4D}, {0x0C55, 0x0C56}, {0x0C62, 0x0C63}, {0x0C81, 0x0C83},
      {0x0CBC, 0x0CBC}, {0x0CBE, 0x0CC4}, {0x0CC6, 0x0CC8}, {0x0CCA, 0x0CCD}, {0x0CD5, 0x0CD6}, {0x0CE2, 0x0CE3}, {0x0CF3, 0x0CF3}, {0x0D00, 0x0D03},
      {0x0D3B, 0x0D3C}, {0x0D3E, 0x0D44}, {0x0D46, 0x0D48}, {0x0D4A, 0x0D4D}, {0x0D57, 0x0D57}, {0x0D62, 0x0D63}, {0x0D81, 0x0D83}, {0x0DCA, 0x0DCA},
      {0x0DCF, 0x0DD4}, {0x0DD6, 0x0DD6}, {0x0DD8, 0x0DDF}, {0x0DF2, 0x0DF3}};
  if (cp < kFirst || cp > kLast) return false;
  uint32_t lo = 0, hi = sizeof(kSigns) / sizeof(kSigns[0]);
  while (lo < hi) {
    const uint32_t mid = (lo + hi) / 2;
    if (cp < kSigns[mid][0]) hi = mid;
    else if (cp > kSigns[mid][1]) lo = mid + 1;
    else return true;
  }
  return false;
}

// False inside a syllable: before a sign, after a virama or a dot reph, at a joiner.
inline bool syllableEnds(uint32_t before, uint32_t after) {
  if (isSign(after) || isVirama(before) || before == 0x0D4E || isJoiner(after)) return false;
  return before != 0x200D;
}

}  // namespace indicText
}  // namespace book
}  // namespace freeink
