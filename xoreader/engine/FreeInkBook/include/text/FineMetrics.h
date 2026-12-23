// XOReader: glyph advances and kerning in 1/16 px.
//
// FreeInkFont's Font interface returns whole pixels. At small sizes the
// rounding error of each glyph makes letter and word spacing uneven. A font
// that knows finer values (a .cpfont stores 12.4 advances and 4.4 kerning)
// implements this interface. Layout then adds 1/16 px widths and rounds once
// for each run, and the renderer rounds only each glyph position.
#pragma once

#include <stdint.h>

namespace freeink {
namespace book {

class FineMetrics {
 public:
  virtual ~FineMetrics() = default;
  virtual int32_t advance16(uint32_t codepoint, uint16_t sizePx, uint8_t styleFlags) = 0;
  virtual int32_t kerning16(uint32_t left, uint32_t right, uint16_t sizePx, uint8_t styleFlags) = 0;
  // False when no face has a ligature that starts with `codepoint` (a quick
  // answer: layout asks for every character).
  virtual bool startsLigature(uint32_t codepoint) {
    (void)codepoint;
    return true;
  }
  // The height of the capitals in px; 0: not known.
  virtual int16_t capHeight(uint16_t sizePx, uint8_t styleFlags) {
    (void)sizePx;
    (void)styleFlags;
    return 0;
  }
  // How far a glyph goes above and below the baseline, in px. False: not known.
  virtual bool glyphExtent(uint32_t codepoint, uint16_t sizePx, uint8_t styleFlags, int16_t* above, int16_t* below) {
    (void)codepoint;
    (void)sizePx;
    (void)styleFlags;
    (void)above;
    (void)below;
    return false;
  }
  // The size of a drop cap: the font's size, larger than the text's, with
  // capitals of about `capPx` and not visibly higher. 0: there is none.
  virtual uint16_t dropCapSize(int32_t capPx, uint16_t textPx, uint8_t styleFlags) {
    (void)capPx;
    (void)textPx;
    (void)styleFlags;
    return 0;
  }
};

}  // namespace book
}  // namespace freeink
