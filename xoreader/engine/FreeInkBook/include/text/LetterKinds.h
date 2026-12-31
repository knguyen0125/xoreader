// XOReader: the kinds of letters that can come from a font of their own.
//
// A family of fonts has one main font. A letter that it does not have comes
// from the backup font of its kind: Khmer, Lao, Chinese, Japanese... The layout
// and the renderer ask with a character; two groups need more than that:
//   - A Chinese character has another form in Japanese, with the same number.
//     The style flag kStyleJapanese says which one is meant.
//   - A shaped letter (text/Shaped.h) is only a glyph number of a font, so its
//     script says which font.
// Both go to the font as numbers behind the last character of Unicode.
#pragma once

#include <stdint.h>

#include "text/Indic.h"
#include "text/Shaped.h"

namespace freeink {
namespace book {

// Of a run in a page: Chinese characters in their Japanese form. In a span of
// the layout this bit is StyleSubscript; a run has its size and place instead.
constexpr uint8_t kStyleJapanese = 1u << 4;

namespace letterKinds {

// 0 to 15: the scripts of indicText. Then:
constexpr int kChinese = 16, kJapanese = 17, kKorean = 18, kOther = 19,
              kLast = 20,  // no letters of its own: asked when no other font has a letter
              kKinds = 21;
constexpr const char* kNames[kKinds] = {"devanagari", "bengali", "gurmukhi", "gujarati", "oriya",   "tamil",  "telugu",  "kannada",  "malayalam", "sinhala",
                                        "thai",       "lao",     "khmer",    "myanmar",  "hebrew",  "arabic", "chinese", "japanese", "korean",    "other",
                                        "last"};
constexpr uint32_t kShapedFonts = 0x120000;  // + script * 0x2000 + glyph
constexpr uint32_t kInJapanese = 0x140000;   // + character

// Chinese characters and the marks beside them have another form in each region,
// with the same number (GSUB "locl"), and some have one for vertical lines ("vert").
// Above the 21 bits of a number, a letter says which form it wants.
enum Region : uint8_t { kNoRegion, kJapan, kKorea, kMainland, kTaiwan, kHongKong, kRegions };
constexpr uint32_t kFormBook = 1u << 21;      // of the region of the book
constexpr uint32_t kFormJapanese = 2u << 21;
constexpr uint32_t kFormUpright = 4u << 21;   // in a vertical line
constexpr uint32_t kFormBits = 7u << 21;

// The region of a language: "zh-TW", "zh-Hans"... Chinese without more is that of the mainland.
inline Region regionOf(const char* language) {
  if (language == nullptr || language[0] == 0 || language[1] == 0 || (language[2] != 0 && language[2] != '-' && language[2] != '_')) return kNoRegion;
  const char a = static_cast<char>(language[0] | 0x20), b = static_cast<char>(language[1] | 0x20);
  if (a == 'j' && b == 'a') return kJapan;
  if (a == 'k' && b == 'o') return kKorea;
  if (a == 'c' && b == 'n') return kMainland;  // no language, but books say it
  if (a != 'z' || b != 'h') return kNoRegion;
  bool traditional = false;
  for (const char* p = language + 2; *p != 0;) {
    const char* tag = ++p;
    while (*p != 0 && *p != '-' && *p != '_') ++p;
    const auto is = [&](const char* name) {
      const char* t = tag;
      while (t < p && *name != 0 && (*t | 0x20) == *name) ++t, ++name;
      return t == p && *name == 0;
    };
    if (is("hk") || is("mo")) return kHongKong;
    if (is("tw")) return kTaiwan;
    if (is("cn") || is("sg") || is("hans")) return kMainland;
    traditional = traditional || is("hant");
  }
  return traditional ? kTaiwan : kMainland;
}

// Characters and signs that Chinese and Japanese share.
constexpr bool isHan(uint32_t cp) {
  return (cp >= 0x4E00 && cp <= 0x9FFF) || (cp >= 0x3400 && cp <= 0x4DBF) || (cp >= 0x3000 && cp <= 0x303F) ||
         (cp >= 0x2E80 && cp <= 0x2FFF) || (cp >= 0x3190 && cp <= 0x319F) || (cp >= 0x31C0 && cp <= 0x31EF) ||
         (cp >= 0x3200 && cp <= 0x33FF) || (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0xFE30 && cp <= 0xFE4F) || (cp >= 0xFE10 && cp <= 0xFE19) || (cp >= 0xFE50 && cp <= 0xFE6B) ||
         (cp >= 0xFF00 && cp <= 0xFF60) || (cp >= 0xFFE0 && cp <= 0xFFE6) || (cp >= 0x20000 && cp <= 0x3FFFF);
}
constexpr bool isKana(uint32_t cp) {
  return (cp >= 0x3041 && cp <= 0x30FF && cp != 0x30FB && cp != 0x30FC) || (cp >= 0x31F0 && cp <= 0x31FF) || (cp >= 0xFF66 && cp <= 0xFF9F);
}
constexpr bool isKorean(uint32_t cp) {
  return (cp >= 0xAC00 && cp <= 0xD7FF) || (cp >= 0x1100 && cp <= 0x11FF) || (cp >= 0x3130 && cp <= 0x318F) || (cp >= 0xA960 && cp <= 0xA97F);
}

// Signs that several fonts of the Indic scripts have: any font in use will do.
constexpr bool isShared(uint32_t cp) { return indicText::isShared(cp); }

// A character that can have such a form.
constexpr bool hasForms(uint32_t cp) {
  return cp >= 0x2010 && cp <= 0xFFFF && (cp <= 0x2BFF || (cp >= 0x2E80 && cp <= 0x9FFF) || cp >= 0xF900) && !(cp >= 0xFB00 && cp <= 0xFDFF);
}

// The kind of a number that goes to the font.
constexpr int of(uint32_t cp) {
  if (cp < 0x0590) return kOther;
  if (cp >= kInJapanese) return kJapanese;
  if (cp >= kShapedFonts) return static_cast<int>((cp - kShapedFonts) >> 13);
  if (cp < 0x2000 || (cp >= 0xFB1D && cp <= 0xFEFC && !(cp >= 0xFE00 && cp <= 0xFE6F))) {
    if (cp <= 0x05FF || (cp >= 0xFB1D && cp <= 0xFB4F)) return indicText::kHebrew;
    if (cp <= 0x06FF || (cp >= 0x0750 && cp <= 0x077F) || (cp >= 0x0870 && cp <= 0x08FF) || cp >= 0xFB50) return indicText::kArabic;
    if (cp >= indicText::kFirst && cp <= indicText::kLast) return static_cast<int>((cp - indicText::kFirst) >> 7);  // digits too
    if (cp >= 0x0E00 && cp <= 0x0EFF) return cp < 0x0E80 ? indicText::kThai : indicText::kLao;
    if (cp >= 0x1000 && cp <= 0x109F) return indicText::kMyanmar;
    if ((cp >= 0x1780 && cp <= 0x17FF) || (cp >= 0x19E0 && cp <= 0x19FF)) return indicText::kKhmer;
    if (cp >= 0x1CD0 && cp <= 0x1CFF) return 0;
    return isKorean(cp) ? kKorean : kOther;
  }
  if (cp >= 0xA8E0 && cp <= 0xA8FF) return 0;
  if ((cp >= 0xA9E0 && cp <= 0xA9FF) || (cp >= 0xAA60 && cp <= 0xAA7F)) return indicText::kMyanmar;
  if (isKana(cp) || cp == 0x30FB || cp == 0x30FC) return kJapanese;
  if (isKorean(cp)) return kKorean;
  return isHan(cp) || (cp >= 0x3100 && cp <= 0x312F) || (cp >= 0x31A0 && cp <= 0x31BF) ? kChinese : kOther;
}

// What the font has under this number.
constexpr uint32_t inFont(uint32_t cp) {
  return cp >= kInJapanese ? cp - kInJapanese : cp >= kShapedFonts ? kGlyphBase + ((cp - kShapedFonts) & kMaxShapedGlyph) : cp;
}

// Signs such as U+203B (a reference mark) that often only a Chinese or a Japanese font has.
constexpr bool isSign(uint32_t cp) { return cp >= 0x2000 && cp <= 0x2BFF; }

// Not a letter that a font could be missing: private use, controls, signs
// without a picture.
constexpr bool hasPicture(uint32_t cp) {
  return cp >= 0xA0 && cp != 0xAD && !(cp >= 0x200B && cp <= 0x200F) && !(cp >= 0x2028 && cp <= 0x202E) && !(cp >= 0x2060 && cp <= 0x206F) &&
         !(cp >= 0xE000 && cp <= 0xF8FF) && !(cp >= 0xFE00 && cp <= 0xFE0F) && cp != 0xFEFF && !(cp >= 0xFFF0 && cp <= 0xFFFF) && cp < 0xE0000;
}

// The letters of the book in one drawn character: "ffi" has three, a joined lam and alef two.
constexpr uint32_t lettersIn(uint32_t cp) {
  return cp >= 0xFB00 && cp <= 0xFB06 ? (cp == 0xFB03 || cp == 0xFB04 ? 3 : 2) : cp >= 0xFEF5 && cp <= 0xFEFC ? 2 : 1;
}

// A letter that each font of a script has (0 to 15), to see if a font is for it.
constexpr uint32_t probe(int script) {
  constexpr uint16_t kKa[] = {0x0915, 0x0995, 0x0A15, 0x0A95, 0x0B15, 0x0B95, 0x0C15, 0x0C95, 0x0D15, 0x0D9A, 0x0E01, 0x0E81, 0x1780, 0x1000, 0x05D0, 0x0627};
  return kKa[script];
}

// The character at byte `i` (at most 3 bytes: no script has more); moves `i` behind it.
inline uint32_t decode(const char* text, uint32_t len, uint32_t& i) {
  const auto* u = reinterpret_cast<const uint8_t*>(text) + i;
  if (u[0] >= 0xE0 && u[0] < 0xF0 && i + 2 < len) return i += 3, (u[0] & 0x0Fu) << 12 | (u[1] & 0x3Fu) << 6 | (u[2] & 0x3Fu);
  if (u[0] >= 0xC0 && u[0] < 0xE0 && i + 1 < len) return i += 2, (u[0] & 0x1Fu) << 6 | (u[1] & 0x3Fu);
  return ++i, u[0];
}
// Of a word that the shaper gets; -1: the letter does not tell.
constexpr int scriptOf(uint32_t cp) { return indicText::startsNumber(cp) ? indicText::kArabic : indicText::scriptOf(cp); }
constexpr uint32_t shapedFonts(int script) { return kShapedFonts + static_cast<uint32_t>(script) * (kMaxShapedGlyph + 1u); }

// The first number of the glyphs of a shaped run: its script is in the text of
// the book behind the glyphs.
inline uint32_t shapedBase(const char* run, uint32_t len) {
  const ShapedSource source = shapedSource(run, len);
  for (uint32_t i = 0; i < source.bytes;) {
    const int script = scriptOf(decode(source.text, source.bytes, i));
    if (script >= 0) return shapedFonts(script);
  }
  return kGlyphBase;
}

}  // namespace letterKinds
}  // namespace book
}  // namespace freeink
