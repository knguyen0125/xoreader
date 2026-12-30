// XOReader: the marks beside stressed words in Chinese and Japanese (text-emphasis).
//
// One byte says the mark: its shape, open or filled, and the side. The layout
// makes room for it and puts it on the run; the renderer draws it, so no font
// needs these signs.
#pragma once

#include <stdint.h>

namespace freeink {
namespace book {
namespace emphasis {

enum Shape : uint8_t { kNone = 0, kDot, kCircle, kDoubleCircle, kTriangle, kSesame, kByDirection };
constexpr uint8_t kShape = 7, kOpen = 8, kUnder = 16;
// Of a style: the side is not set. Chinese has the marks under the line, Japanese over it.
constexpr uint8_t kSideSet = 32;

// How far the marks reach from the baseline, in % of the size: the em box of a
// Chinese letter has 88 % above it.
constexpr int kAbovePct = 126, kBelowPct = 50;

// A mark stands beside letters and numbers, not beside spaces and punctuation.
constexpr bool takesMark(uint32_t cp) {
  if (cp < 0x80) return (cp >= '0' && cp <= '9') || (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z');
  if (cp < 0xC0) return false;
  if (cp >= 0x0300 && cp <= 0x036F) return false;
  if (cp >= 0x2000 && cp <= 0x206F) return false;
  if (cp >= 0x3000 && cp <= 0x303F) return cp >= 0x3005 && cp <= 0x3007;
  if (cp == 0x30FB || (cp >= 0xFE10 && cp <= 0xFE6F)) return false;
  if (cp >= 0xFF00 && cp <= 0xFFEF) return (cp >= 0xFF10 && cp <= 0xFF19) || (cp >= 0xFF21 && cp <= 0xFF3A) || (cp >= 0xFF41 && cp <= 0xFF5A) || (cp >= 0xFF66 && cp <= 0xFF9D);
  return cp < 0xE000 || cp > 0xF8FF;
}

// Is there ink at (x, y) from the middle of the mark, in 1/64 of the size?
constexpr bool ink(uint8_t mark, int32_t x, int32_t y) {
  const bool open = (mark & kOpen) != 0;
  const int32_t d = x * x + y * y;
  switch (mark & kShape) {
    case kDot: return d <= 6 * 6 && !(open && d <= 3 * 3);
    case kCircle: return d <= 11 * 11 && !(open && d <= 8 * 8);
    case kDoubleCircle: return (d <= 11 * 11 && d > 8 * 8) || (d <= 5 * 5 && !(open && d <= 3 * 3));
    case kTriangle: {
      const int32_t w = (y + 10) * 5 / 8;  // half of its width in this row
      const bool in = y >= -10 && y <= 8 && x >= -w && x <= w;
      return in && !(open && y <= 5 && y >= -4 && x >= -w + 4 && x <= w - 4);
    }
    case kSesame: {  // a drop from the upper left to the lower right
      const int32_t along = x + y, across = x - y;
      const int32_t half = 4 + (along + 14) / 4;  // it gets wider
      const bool in = along >= -14 && along <= 14 && across >= -half && across <= half;
      return in && !(open && along >= -7 && along <= 9 && across >= -half + 5 && across <= half - 5);
    }
    default: return false;
  }
}

}  // namespace emphasis
}  // namespace book
}  // namespace freeink
