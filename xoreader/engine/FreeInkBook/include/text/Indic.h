// XOReader: what layout must know about the Indic scripts, and about Thai, Lao,
// Khmer and Myanmar, which write without spaces between words. The shaping itself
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
constexpr int kThai = 10, kLao = 11, kKhmer = 12, kMyanmar = 13, kHebrew = 14, kArabic = 15, kScripts = 16;
constexpr bool isHebrew(uint32_t cp) { return (cp >= 0x0591 && cp <= 0x05F4) || (cp >= 0xFB1D && cp <= 0xFB4F); }
// Letters and marks. Not the digits and the signs around them: they go from left
// to right, so they are no part of a word.
constexpr bool isArabic(uint32_t cp) {
  return (cp >= 0x0610 && cp <= 0x061A) || (cp >= 0x0620 && cp <= 0x065F) || (cp >= 0x066E && cp <= 0x06DC && cp != 0x06D4) ||
         (cp >= 0x06DF && cp <= 0x06EF && cp != 0x06E9) || (cp >= 0x06FA && cp <= 0x06FF) || (cp >= 0x0750 && cp <= 0x077F) ||
         (cp >= 0x0870 && cp <= 0x08FF && cp != 0x0890 && cp != 0x0891 && cp != 0x08E2);
}
// Numbers for the shaper; they go from left to right. The digits of Persian and
// Urdu: 4, 6 and 7 look different in the two languages, and the font knows how.
// The signs around or over a number, for example the end of a verse (U+06DD).
constexpr bool startsNumber(uint32_t cp) {
  return (cp >= 0x06F0 && cp <= 0x06F9) || (cp >= 0x0600 && cp <= 0x0605) || cp == 0x06DD || cp == 0x0890 || cp == 0x0891 || cp == 0x08E2;
}
constexpr bool isArabicDigit(uint32_t cp) { return (cp >= 0x0660 && cp <= 0x0669) || (cp >= 0x06F0 && cp <= 0x06F9); }
constexpr bool isRtl(int script) { return script >= kHebrew; }
// 0 to 9, kThai to kArabic, or -1. The same numbers as ot::Script.
constexpr int scriptOf(uint32_t cp) {
  return isHebrew(cp)                                ? kHebrew
         : isArabic(cp)                              ? kArabic
         : cp < kFirst || cp > 0x17FF || isShared(cp) ? -1
         : cp <= kLast                              ? static_cast<int>((cp - kFirst) >> 7)
         : cp <= 0x0EFF                             ? (cp < 0x0E80 ? kThai : kLao)
         : cp >= 0x1000 && cp <= 0x109F             ? kMyanmar
         : cp >= 0x1780                             ? kKhmer
                                                    : -1;
}
constexpr uint32_t firstOf(int script) { return script == kKhmer ? 0x1780 : script == kMyanmar ? 0x1000 : kFirst + static_cast<uint32_t>(script) * 0x80; }
constexpr bool isLead(uint8_t b0, uint8_t b1) {
  // Hebrew: only the points. Other text of this script needs no shaping.
  // Arabic: every letter, because they join.
  return (b0 >= 0xD8 && b0 <= 0xDB) || (b0 == 0xDD && b1 >= 0x90) || (b0 == 0xE0 && b1 >= 0xA1 && b1 <= 0xA3) || (b0 == 0xD6 && b1 >= 0x91 && b1 != 0xBE) || (b0 == 0xD7 && b1 <= 0x87 && b1 != 0x80 && b1 != 0x83 && b1 != 0x86) || (b0 == 0xE0 && b1 >= 0xA4 && b1 <= 0xBB) || (b0 == 0xE1 && (b1 == 0x9E || b1 == 0x9F || (b1 >= 0x80 && b1 <= 0x82)));
}
// No spaces between words: a word list says where a line can end.
constexpr bool noSpaces(int script) { return script >= kThai && script <= kMyanmar; }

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
      {0x0DCF, 0x0DD4}, {0x0DD6, 0x0DD6}, {0x0DD8, 0x0DDF}, {0x0DF2, 0x0DF3},
      // Thai, Lao, Myanmar, Khmer
      {0x0E31, 0x0E31}, {0x0E34, 0x0E3A}, {0x0E47, 0x0E4E}, {0x0EB1, 0x0EB1}, {0x0EB4, 0x0EBC}, {0x0EC8, 0x0ECE}, {0x102B, 0x103E},
      {0x1056, 0x1059}, {0x105E, 0x1060}, {0x1062, 0x1064}, {0x1067, 0x106D}, {0x1071, 0x1074}, {0x1082, 0x108D}, {0x108F, 0x108F},
      {0x109A, 0x109D}, {0x17B4, 0x17D3}, {0x17DD, 0x17DD}};
  if ((cp >= 0x0591 && cp <= 0x05C7 && cp != 0x05BE && cp != 0x05C0 && cp != 0x05C3 && cp != 0x05C6) || cp == 0xFB1E) return true;
  if ((cp >= 0x0610 && cp <= 0x061A) || (cp >= 0x064B && cp <= 0x065F) || cp == 0x0670 || (cp >= 0x06D6 && cp <= 0x06ED && cp != 0x06DD && cp != 0x06DE && cp != 0x06E5 && cp != 0x06E6 && cp != 0x06E9) ||
      (cp >= 0x0897 && cp <= 0x089F) || (cp >= 0x08CA && cp <= 0x08FF && cp != 0x08E2)) return true;
  if (cp < kFirst || cp > 0x17FF) return false;
  uint32_t lo = 0, hi = sizeof(kSigns) / sizeof(kSigns[0]);
  while (lo < hi) {
    const uint32_t mid = (lo + hi) / 2;
    if (cp < kSigns[mid][0]) hi = mid;
    else if (cp > kSigns[mid][1]) lo = mid + 1;
    else return true;
  }
  return false;
}

// Signs that end a word or a sentence, or repeat the word before: a line does
// not start with them. They are no part of a word.
constexpr bool endsWord(uint32_t cp) {
  return cp == 0x0E2F || cp == 0x0E46 || cp == 0x0E5A || cp == 0x0E5B || cp == 0x0EAF || cp == 0x0EC6 || (cp >= 0x104A && cp <= 0x104F && cp != 0x104E) ||
         (cp >= 0x17D4 && cp <= 0x17DA && cp != 0x17D9);
}
constexpr bool isDigitOf(uint32_t cp) {
  return (cp >= 0x0E50 && cp <= 0x0E59) || (cp >= 0x0ED0 && cp <= 0x0ED9) || (cp >= 0x1040 && cp <= 0x1049) || (cp >= 0x1090 && cp <= 0x1099) ||
         (cp >= 0x17E0 && cp <= 0x17E9);
}

// False inside a syllable: before a sign, after a virama or a dot reph, at a
// joiner. `next` is the character behind `after`, or 0.
inline bool syllableEnds(uint32_t before, uint32_t after, uint32_t next) {
  if (isSign(after) || isVirama(before) || before == 0x0D4E || isJoiner(after)) return false;
  if (after >= 0x0E00 && after < 0xFB00) {
    if (after <= 0x0EFF) {  // Thai and Lao: a vowel behind its letter, a letter behind its vowel
      const uint32_t a = after & ~0x80u, b = before & ~0x80u;
      if (a == 0x0E30 || a == 0x0E32 || a == 0x0E33 || after == 0x0E45 || after == 0x0EBD) return false;
      if (before >= 0x0E00 && before <= 0x0EFF && b >= 0x0E40 && b <= 0x0E44) return false;
    }
    if (before == 0x17D2 || before == 0x1039) return false;  // a letter below
    if (after < 0x1100 && (next == 0x103A || next == 0x1039)) return false;  // Myanmar: the last letter of the syllable
    if (isDigitOf(before) && isDigitOf(after)) return false;
  }
  return before != 0x200D;
}

}  // namespace indicText
}  // namespace book
}  // namespace freeink
