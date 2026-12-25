// XOReader: formulas (MathML) in one line of text: the names of the elements, and
// which signs have space around them. ChapterLayout.cpp places the text.
#pragma once

#include <cstdint>
#include <cstring>

namespace freeink {
namespace book {
namespace mathText {

enum Kind : uint8_t {
  kRow,    // mrow, mstyle, mtd, semantics and all others: their parts follow each other
  kMath,
  kFrac,   // a/b
  kSqrt,
  kRoot,
  kSub,
  kSup,
  kSubSup,
  kUnder,
  kOver,
  kUnderOver,
  kFenced,
  kTable,
  kTableRow,
  kSpace,
  kHidden,  // the formula once more, for programs
  kName,    // mi: from here on, elements that have text
  kNumber,
  kSign,
  kWords,
};

inline Kind kindOf(const char* local) {
  struct Name {
    const char* name;
    Kind kind;
  };
  static constexpr Name kNames[] = {
      {"mi", kName},           {"mn", kNumber},        {"mo", kSign},        {"mtext", kWords},           {"ms", kWords},
      {"math", kMath},         {"mfrac", kFrac},       {"msqrt", kSqrt},     {"mroot", kRoot},            {"msub", kSub},
      {"msup", kSup},          {"msubsup", kSubSup},   {"munder", kUnder},   {"mover", kOver},            {"munderover", kUnderOver},
      {"mfenced", kFenced},    {"mtable", kTable},     {"mtr", kTableRow},   {"mlabeledtr", kTableRow},   {"mspace", kSpace},
      {"annotation", kHidden}, {"annotation-xml", kHidden}, {"mphantom", kHidden},
  };
  for (const Name& n : kNames) {
    if (strcmp(local, n.name) == 0) return n.kind;
  }
  return kRow;
}

inline bool hasScripts(uint8_t kind) { return kind >= kSub && kind <= kUnderOver; }
inline bool isOpen(uint32_t cp) { return cp == '(' || cp == '[' || cp == '{' || cp == 0x27E8 || cp == 0x2308 || cp == 0x230A; }
inline bool isClose(uint32_t cp) { return cp == ')' || cp == ']' || cp == '}' || cp == 0x27E9 || cp == 0x2309 || cp == 0x230B; }
// Sums, products, integrals: their limits stand beside them, then a space.
inline bool isLarge(uint32_t cp) { return (cp >= 0x220F && cp <= 0x2211) || (cp >= 0x222B && cp <= 0x2233) || (cp >= 0x22C0 && cp <= 0x22C3); }
// Signs between two values: a + b, x = y, A → B.
inline bool isBetween(uint32_t cp) {
  return cp == '+' || cp == '-' || cp == '=' || cp == '<' || cp == '>' || cp == 0xB1 || cp == 0xB7 || cp == 0xD7 || cp == 0xF7 || (cp >= 0x2190 && cp <= 0x21FF) ||
         (cp >= 0x2208 && cp <= 0x220D) || cp == 0x2212 || cp == 0x2213 || (cp >= 0x2227 && cp <= 0x222A) || (cp >= 0x223C && cp <= 0x22A5) || cp == 0x22C5;
}
inline bool canBeSign(uint32_t cp) { return cp == '+' || cp == '-' || cp == 0xB1 || cp == 0x2212 || cp == 0x2213; }  // -1

// A sign over one letter, as a mark that belongs to the letter. 0: none.
inline uint32_t accentMark(uint32_t cp) {
  switch (cp) {
    case '^': case 0x02C6: return 0x0302;
    case '~': case 0x02DC: case 0x223C: return 0x0303;
    case 0xAF: case 0x02C9: case 0x203E: case '_': return 0x0304;
    case 0x02D9: return 0x0307;
    case 0xA8: return 0x0308;
    case 0x02C7: return 0x030C;
    case 0x02D8: return 0x0306;
    default: return 0;
  }
}
// The letters of Unicode for formulas (𝐘, 𝑥, 𝟏) as ordinary ones: no text font has them.
// `bold`, `italic`: how they look. 0: another character.
inline uint32_t plainLetter(uint32_t cp, bool* bold, bool* italic) {
  if (cp >= 0x1D7CE && cp <= 0x1D7FF) {
    *bold = cp < 0x1D7D8 || (cp >= 0x1D7EC && cp < 0x1D7F6);
    return '0' + (cp - 0x1D7CE) % 10;
  }
  if (cp >= 0x1D400 && cp <= 0x1D6A3) {  // 13 alphabets
    const uint32_t style = (cp - 0x1D400) / 52, letter = (cp - 0x1D400) % 52;
    *bold = style == 0 || style == 2 || style == 4 || style == 7 || style == 9 || style == 11;
    *italic = style >= 1 && style <= 4;
    return letter < 26 ? 'A' + letter : 'a' + letter - 26;
  }
  if (cp >= 0x1D6A8 && cp <= 0x1D7C9) {  // 5 Greek ones
    const uint32_t style = (cp - 0x1D6A8) / 58, letter = (cp - 0x1D6A8) % 58;
    *bold = style != 1;
    *italic = style == 1 || style == 2 || style == 4;
    static constexpr uint16_t kLast[] = {0x2202, 0x3F5, 0x3D1, 0x3F0, 0x3D5, 0x3F1, 0x3D6};
    return letter == 17 ? 0x3F4 : letter < 25 ? 0x391 + letter : letter == 25 ? 0x2207 : letter < 51 ? 0x3B1 + letter - 26 : kLast[letter - 51];
  }
  return 0;
}
// Long braces and lines over or under a part: there is no place for them in a line.
inline bool isBrace(uint32_t cp) { return (cp >= 0x23DC && cp <= 0x23E1) || (cp >= 0xFE35 && cp <= 0xFE38) || cp == 0x23B4 || cp == 0x23B5; }

}  // namespace mathText
}  // namespace book
}  // namespace freeink
