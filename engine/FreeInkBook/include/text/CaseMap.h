// XOReader: simple one-to-one case mapping for CSS text-transform and small
// caps. Covers Latin (Basic, Latin-1, Extended-A, the Vietnamese letters of
// Extended-B and Extended Additional), Greek and Cyrillic. Other codepoints
// map to themselves. One-to-many mappings (ß → SS) are not done.
#pragma once

#include <stdint.h>

namespace freeink {
namespace book {
namespace caseMap {

// Latin Extended-A: most pairs are (even capital, odd small); the ranges
// 0139–0148 and 0179–017E are (odd capital, even small).
inline bool extAOddCapital(uint32_t cp) { return (cp >= 0x139 && cp <= 0x148) || (cp >= 0x179 && cp <= 0x17E); }

inline uint32_t toLower(uint32_t cp) {
  if (cp < 0x80) return cp >= 'A' && cp <= 'Z' ? cp + 0x20 : cp;
  if (cp >= 0xC0 && cp <= 0xDE && cp != 0xD7) return cp + 0x20;
  if (cp >= 0x100 && cp <= 0x17F) {
    if (cp == 0x130 || cp == 0x131 || cp == 0x138 || cp == 0x149 || cp == 0x17F) return cp;
    if (cp == 0x178) return 0xFF;
    if (extAOddCapital(cp)) return (cp & 1) ? cp + 1 : cp;
    return (cp & 1) == 0 ? cp + 1 : cp;
  }
  if (cp == 0x1A0 || cp == 0x1AF) return cp + 1;  // Ơ Ư
  if (cp >= 0x391 && cp <= 0x3A9 && cp != 0x3A2) return cp + 0x20;
  if (cp >= 0x410 && cp <= 0x42F) return cp + 0x20;
  if (cp >= 0x400 && cp <= 0x40F) return cp + 0x50;
  if (cp >= 0x1EA0 && cp <= 0x1EF9) return (cp & 1) == 0 ? cp + 1 : cp;
  return cp;
}

inline uint32_t toUpper(uint32_t cp) {
  if (cp < 0x80) return cp >= 'a' && cp <= 'z' ? cp - 0x20 : cp;
  if (cp >= 0xE0 && cp <= 0xFE && cp != 0xF7) return cp - 0x20;
  if (cp == 0xFF) return 0x178;
  if (cp >= 0x100 && cp <= 0x17F) {
    if (cp == 0x130 || cp == 0x131 || cp == 0x138 || cp == 0x149 || cp == 0x17F) return cp;
    if (extAOddCapital(cp)) return (cp & 1) == 0 ? cp - 1 : cp;
    return (cp & 1) ? cp - 1 : cp;
  }
  if (cp == 0x1A1 || cp == 0x1B0) return cp - 1;  // ơ ư
  if (cp >= 0x3B1 && cp <= 0x3C9 && cp != 0x3C2) return cp - 0x20;
  if (cp == 0x3C2) return 0x3A3;  // final sigma
  if (cp >= 0x430 && cp <= 0x44F) return cp - 0x20;
  if (cp >= 0x450 && cp <= 0x45F) return cp - 0x50;
  if (cp >= 0x1EA0 && cp <= 0x1EF9) return (cp & 1) ? cp - 1 : cp;
  return cp;
}

}  // namespace caseMap
}  // namespace book
}  // namespace freeink
