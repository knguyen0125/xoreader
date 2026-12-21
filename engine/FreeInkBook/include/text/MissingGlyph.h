#pragma once

// XOReader: a codepoint that no font covers shows as a hollow box, so the
// reader sees that text is missing (it took zero width and drew nothing).
// Layout gives it the box advance; the renderer draws the box.

#include <stdint.h>

namespace freeink {
namespace book {
namespace missingGlyph {

// False for characters that are invisible by design: controls, spaces,
// zero-width and format characters, variation selectors, combining marks.
inline bool showsBox(uint32_t cp) {
  if (cp < 0x21 || (cp >= 0x7F && cp <= 0xA0) || cp == 0xAD) return false;
  if ((cp >= 0x0300 && cp <= 0x036F) || (cp >= 0x1AB0 && cp <= 0x1AFF) || (cp >= 0x1DC0 && cp <= 0x1DFF) ||
      (cp >= 0x20D0 && cp <= 0x20FF) || (cp >= 0xFE20 && cp <= 0xFE2F) || (cp >= 0x0591 && cp <= 0x05C7) ||
      (cp >= 0x0610 && cp <= 0x061A) || (cp >= 0x064B && cp <= 0x065F) || cp == 0x0670 ||
      (cp >= 0x06D6 && cp <= 0x06ED) || cp == 0x3099 || cp == 0x309A) {
    return false;  // combining marks (Latin, Hebrew points, Arabic marks, kana voicing)
  }
  if ((cp >= 0x2000 && cp <= 0x200F) || (cp >= 0x2028 && cp <= 0x202F) || (cp >= 0x205F && cp <= 0x206F) ||
      cp == 0x3000 || cp == 0xFEFF || (cp >= 0xFE00 && cp <= 0xFE0F) || (cp >= 0xE0100 && cp <= 0xE01EF)) {
    return false;  // spaces, zero-width and format characters, variation selectors
  }
  return true;
}

// The box advance in 1/16 px.
inline int32_t advance16(uint16_t sizePx) { return static_cast<int32_t>(sizePx) * 16 * 55 / 100; }

}  // namespace missingGlyph
}  // namespace book
}  // namespace freeink
