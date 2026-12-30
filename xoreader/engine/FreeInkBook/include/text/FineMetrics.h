// XOReader: glyph advances and kerning in 1/16 px.
//
// FreeInkFont's Font interface returns whole pixels. At small sizes the
// rounding error of each glyph makes letter and word spacing uneven. A font
// that knows finer values (a .cpfont stores 12.4 advances and 4.4 kerning)
// implements this interface. Layout then adds 1/16 px widths and rounds once
// for each run, and the renderer rounds only each glyph position.
#pragma once

#include <stdint.h>

#include "text/Shaped.h"
#include "text/Words.h"

namespace freeink {
namespace book {

class FineMetrics {
 public:
  virtual ~FineMetrics() = default;
  virtual int32_t advance16(uint32_t codepoint, uint16_t sizePx, uint8_t styleFlags) = 0;
  // For a letter that is drawn: its width, and how far its picture lies to the right
  // of its true place (1/16 px, less than 0: to the left). The stems of a picture stand
  // on whole pixels. False: no font has it.
  virtual bool drawn16(uint32_t codepoint, uint16_t sizePx, uint8_t styleFlags, int32_t* advance, int32_t* beside) {
    *advance = advance16(codepoint, sizePx, styleFlags);
    *beside = 0;
    return true;
  }
  // Stands this number (vertical::number) in a vertical line? Marks such as brackets
  // stand only with a form of their own.
  virtual bool stands(uint32_t number, uint16_t sizePx, uint8_t styleFlags) {
    (void)sizePx, (void)styleFlags;
    return (number & (4u << 21)) != 0;
  }
  // A Chinese or Japanese full stop, comma or colon that stands in the middle of its
  // space, so that there is no free half behind it.
  virtual bool inMiddle(uint32_t codepoint, uint16_t sizePx, uint8_t styleFlags) {
    (void)codepoint, (void)sizePx, (void)styleFlags;
    return false;
  }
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
  // The ascent and descent of the font of a letter, when it is not the main
  // font. False: it is the main font.
  virtual bool otherMetrics(uint32_t codepoint, uint16_t sizePx, uint8_t styleFlags, int16_t* above, int16_t* below) {
    (void)codepoint, (void)sizePx, (void)styleFlags, (void)above, (void)below;
    return false;
  }
  // Shapes a word of an Indic script: its glyphs, and how many. The first
  // `before` and the last `after` characters only help: their glyphs are not
  // in the result. -1: the font has no shaping data for it (or there is no
  // memory), so the letters stay as they are.
  virtual int shape(const char* text, uint32_t len, uint8_t before, uint8_t after, const char* language, uint16_t sizePx, uint8_t styleFlags,
                    ShapedGlyph* out, uint32_t cap) {
    (void)text, (void)len, (void)before, (void)after, (void)language, (void)sizePx, (void)styleFlags, (void)out, (void)cap;
    return -1;
  }
  // The word list of a script without spaces (indicText::noSpaces), or nullptr.
  virtual const WordList* wordList(int script) {
    (void)script;
    return nullptr;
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
