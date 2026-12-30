// FreeInkBook — Page → 1bpp framebuffer compositor.

#include "render/PageRenderer.h"
#include "render/WordPlaces.h"
#include "text/Vertical.h"
#include "text/Emphasis.h"
#include "text/Bidi.h"
#include "text/MissingGlyph.h"

#include <string.h>

#include "render/ImageRenderer.h"

namespace freeink {
namespace book {

namespace {

constexpr uint8_t kInkThreshold = 120;  // Mono1Sharp: coverage above this is ink

// Mono1Dithered text contrast curve. Dithering raw coverage linearly reads
// washed out on e-paper: every edge pixel goes probabilistically gray, and
// at body sizes edges are a large share of each glyph. Instead: a solid ink
// core (>= kInkSolid always plots), a faint fringe that never plots
// (< kInkFloor), and a narrow edge band between them dithered at boosted
// contrast — stems stay black, edges stay smooth.
constexpr uint8_t kInkSolid = 140;
constexpr uint8_t kInkFloor = 40;

// Bayer 4×4 (0..255 domain) — the same matrix DisplayTarget uses for alpha
// fonts, so SDK chrome and book pages dither identically.
constexpr uint8_t kBayer4[4][4] = {
    {15, 135, 45, 165}, {195, 75, 225, 105}, {60, 180, 30, 150}, {240, 120, 210, 90}};

// Maps a page-logical pixel into panel space (transforms match DisplayTarget).
// Returns false when the pixel is out of bounds.
inline bool toPanel(const FrameTarget& t, int32_t x, int32_t y, int32_t& px, int32_t& py) {
  const int32_t lw = t.rotation == FrameRotation::Portrait ||
                             t.rotation == FrameRotation::PortraitInverted
                         ? t.height
                         : t.width;
  const int32_t lh = lw == t.height ? t.width : t.height;
  if (x < 0 || y < 0 || x >= lw || y >= lh) return false;
  switch (t.rotation) {
    case FrameRotation::Portrait:  // 90° CW
      px = y;
      py = t.height - 1 - x;
      break;
    case FrameRotation::PortraitInverted:  // 90° CCW
      px = t.width - 1 - y;
      py = x;
      break;
    case FrameRotation::UpsideDown:  // 180°
      px = t.width - 1 - x;
      py = t.height - 1 - y;
      break;
    case FrameRotation::None:
      px = x;
      py = y;
      break;
  }
  return true;
}

inline void setBlack(const FrameTarget& t, int32_t x, int32_t y) {
  int32_t px, py;
  if (!toPanel(t, x, y, px, py)) return;
  t.framebuffer[py * t.widthBytes + (px >> 3)] &=
      static_cast<uint8_t>(~(0x80u >> (px & 7)));
}

// XOReader: sets the bit (gray planes select a pixel with a 1 bit).
inline void setBit(const FrameTarget& t, int32_t x, int32_t y) {
  int32_t px, py;
  if (!toPanel(t, x, y, px, py)) return;
  t.framebuffer[py * t.widthBytes + (px >> 3)] |= static_cast<uint8_t>(0x80u >> (px & 7));
}

// The X4 plane rule: coverage >> 4 must be in [lo, hi). Gray planes set
// bits, the B/W plane clears them. False for other formats.
inline bool x4PlaneRule(FrameFormat f, uint8_t& lo, uint8_t& hi, bool& setBits) {
  switch (f) {
    case FrameFormat::X4Bw: lo = 3; hi = 16; setBits = false; return true;
    case FrameFormat::X4Sharp: lo = 8; hi = 16; setBits = false; return true;
    case FrameFormat::X4GrayLsb: lo = 6; hi = 10; setBits = true; return true;
    case FrameFormat::X4GrayMsb: lo = 3; hi = 10; setBits = true; return true;
    default: return false;
  }
}

// XOReader: walks one glyph row through a 1-bit panel plane, in any rotation.
// To the right on the page is one panel row up or down in portrait (the bit
// stays, the byte moves), and the next or the last bit in landscape.
template <typename Ink>
inline void walkRow(const FrameTarget& t, int32_t x, int32_t y, int32_t count, bool setBits, Ink ink) {
  int32_t px = 0, py = 0;
  if (count <= 0 || !toPanel(t, x, y, px, py)) return;
  uint8_t* dst = t.framebuffer + py * t.widthBytes + (px >> 3);
  uint8_t mask = static_cast<uint8_t>(0x80u >> (px & 7));
  const auto put = [&] {
    if (setBits) *dst |= mask;
    else *dst &= static_cast<uint8_t>(~mask);
  };
  if (t.rotation == FrameRotation::Portrait || t.rotation == FrameRotation::PortraitInverted) {
    const int32_t step = t.rotation == FrameRotation::Portrait ? -t.widthBytes : t.widthBytes;
    for (int32_t k = 0; k < count; ++k, dst += step) {
      if (ink(k)) put();
    }
  } else if (t.rotation == FrameRotation::None) {
    for (int32_t k = 0; k < count; ++k) {
      if (ink(k)) put();
      mask = static_cast<uint8_t>(mask >> 1);
      if (mask == 0) {
        mask = 0x80;
        ++dst;
      }
    }
  } else {
    for (int32_t k = 0; k < count; ++k) {
      if (ink(k)) put();
      mask = static_cast<uint8_t>(mask << 1);
      if (mask == 0) {
        mask = 0x01;
        --dst;
      }
    }
  }
}

// The part of a glyph's rows and columns that is on the page.
struct GlyphClip {
  int32_t x0, x1, y0, y1;
};
inline GlyphClip clipGlyph(const FrameTarget& t, int32_t w, int32_t h, int32_t x, int32_t y) {
  const bool portrait = t.rotation == FrameRotation::Portrait || t.rotation == FrameRotation::PortraitInverted;
  const int32_t lw = portrait ? t.height : t.width, lh = portrait ? t.width : t.height;
  return {x < 0 ? -x : 0, x + w > lw ? lw - x : w, y < 0 ? -y : 0, y + h > lh ? lh - y : h};
}

// XOReader: a packed 2-bit glyph (MSB first, rows packed together) into an
// X4 plane.
inline bool blitPackedX4(const FrameTarget& t, const uint8_t* packed, int32_t w, int32_t h, int32_t x0, int32_t y0,
                         const uint8_t levelCoverage[4]) {
  uint8_t lo, hi;
  bool setBits;
  if (!x4PlaneRule(t.format, lo, hi, setBits)) return false;
  bool ink[4];
  for (int l = 0; l < 4; ++l) {
    const uint8_t c4 = levelCoverage[l] >> 4;
    ink[l] = levelCoverage[l] != 0 && c4 >= lo && c4 < hi;
  }
  const GlyphClip clip = clipGlyph(t, w, h, x0, y0);
  for (int32_t gy = clip.y0; gy < clip.y1; ++gy) {
    const uint32_t first = static_cast<uint32_t>(gy * w + clip.x0);
    walkRow(t, x0 + clip.x0, y0 + gy, clip.x1 - clip.x0, setBits, [&](int32_t k) {
      const uint32_t i = first + static_cast<uint32_t>(k);
      return ink[(packed[i >> 2] >> (6 - 2 * (i & 3))) & 3];
    });
  }
  return true;
}

inline bool blitGlyphX4(const FrameTarget& t, const GlyphBitmap& g, int32_t x0, int32_t y0) {
  uint8_t lo, hi;  // coverage >> 4 must be in [lo, hi)
  bool setBits;    // gray planes set bits, the B/W plane clears them
  if (!x4PlaneRule(t.format, lo, hi, setBits)) return false;
  const GlyphClip clip = clipGlyph(t, g.width, g.height, x0, y0);
  for (int32_t gy = clip.y0; gy < clip.y1; ++gy) {
    const uint8_t* src = g.pixels + static_cast<uint32_t>(gy) * g.width + clip.x0;
    walkRow(t, x0 + clip.x0, y0 + gy, clip.x1 - clip.x0, setBits, [&](int32_t k) {
      const uint8_t c4 = src[k] >> 4;
      return c4 >= lo && c4 < hi;
    });
  }
  return true;
}

// Applies one glyph coverage sample (0 = transparent, 255 = full ink).
inline void inkPixel(const FrameTarget& t, int32_t x, int32_t y, uint8_t coverage) {
  if (coverage == 0) return;
  switch (t.format) {
    case FrameFormat::Gray8: {
      int32_t px, py;
      if (!toPanel(t, x, y, px, py)) return;
      // Ink darkens: keep the darker of existing and new (overlaps compose).
      uint8_t* dst = &t.framebuffer[py * t.widthBytes + px];
      const uint8_t lum = static_cast<uint8_t>(255 - coverage);
      if (lum < *dst) *dst = lum;
      break;
    }
    case FrameFormat::Mono1Sharp:
      if (coverage >= kInkThreshold) setBlack(t, x, y);
      break;
    case FrameFormat::X4Bw:
      if ((coverage >> 4) >= 3) setBlack(t, x, y);
      break;
    case FrameFormat::X4Sharp:
      if ((coverage >> 4) >= 8) setBlack(t, x, y);
      break;
    case FrameFormat::X4GrayLsb: {
      const uint8_t c4 = coverage >> 4;
      if (c4 >= 6 && c4 < 10) setBit(t, x, y);
      break;
    }
    case FrameFormat::X4GrayMsb: {
      const uint8_t c4 = coverage >> 4;
      if (c4 >= 3 && c4 < 10) setBit(t, x, y);
      break;
    }
    case FrameFormat::Mono1Dithered: {
      if (coverage >= kInkSolid) {
        setBlack(t, x, y);
        break;
      }
      if (coverage < kInkFloor) break;
      const uint32_t boosted =
          (static_cast<uint32_t>(coverage - kInkFloor) * 255u) / (kInkSolid - kInkFloor);
      if (boosted >= kBayer4[y & 3][x & 3]) setBlack(t, x, y);
      break;
    }
  }
}

uint32_t decodeUtf8(const char* text, uint32_t len, uint32_t& i) {
  const uint8_t b0 = static_cast<uint8_t>(text[i]);
  uint32_t cp = b0;
  uint32_t extra = 0;
  if (b0 >= 0xF0) {
    cp = b0 & 0x07;
    extra = 3;
  } else if (b0 >= 0xE0) {
    cp = b0 & 0x0F;
    extra = 2;
  } else if (b0 >= 0xC0) {
    cp = b0 & 0x1F;
    extra = 1;
  }
  ++i;
  while (extra > 0 && i < len && (static_cast<uint8_t>(text[i]) & 0xC0) == 0x80) {
    cp = (cp << 6) | (static_cast<uint8_t>(text[i]) & 0x3F);
    ++i;
    --extra;
  }
  return cp;
}

// Blits decoded rows into the frame. Mono targets get Floyd–Steinberg error
// diffusion (rows arrive strictly top-to-bottom, so the error rows carry
// between callbacks) — tonal grays render as smooth stipple instead of the
// ordered-dither crosshatch.
struct ImageBlit {
  const FrameTarget* target;
  int16_t x;
  int16_t y;
  int16_t* err;      // width+2 entries, index shifted by 1
  int16_t* errNext;  // width+2 entries
  uint16_t errWidth;

  static bool onRow(void* user, uint16_t rowY, const uint8_t* gray, uint16_t width) {
    ImageBlit* self = static_cast<ImageBlit*>(user);
    const FrameTarget& t = *self->target;
    if (t.format == FrameFormat::Gray8) {
      for (uint16_t i = 0; i < width; ++i) {
        int32_t px, py;
        if (toPanel(t, self->x + i, self->y + rowY, px, py)) {
          t.framebuffer[py * t.widthBytes + px] = gray[i];
        }
      }
      return true;
    }
    if (t.format == FrameFormat::X4GrayLsb || t.format == FrameFormat::X4GrayMsb) return true;  // XOReader
    if (width > self->errWidth) width = self->errWidth;
    for (uint16_t i = 0; i < width; ++i) {
      int32_t v = gray[i] + self->err[i + 1];
      if (v < 0) v = 0;
      if (v > 255) v = 255;
      const bool black = v < 128;
      if (black) setBlack(t, self->x + i, self->y + rowY);
      const int32_t residual = v - (black ? 0 : 255);
      self->err[i + 2] = static_cast<int16_t>(self->err[i + 2] + residual * 7 / 16);
      self->errNext[i] = static_cast<int16_t>(self->errNext[i] + residual * 3 / 16);
      self->errNext[i + 1] = static_cast<int16_t>(self->errNext[i + 1] + residual * 5 / 16);
      self->errNext[i + 2] = static_cast<int16_t>(self->errNext[i + 2] + residual / 16);
    }
    memcpy(self->err, self->errNext, (self->errWidth + 2u) * sizeof(int16_t));
    memset(self->errNext, 0, (self->errWidth + 2u) * sizeof(int16_t));
    return true;
  }
};

}  // namespace

// One glyph image packed at 2 bits per pixel (levels, MSB first).
static void drawPacked(const FrameTarget& target, const uint8_t* pixels, int32_t w, int32_t h, int32_t x, int32_t y,
                       const uint8_t levelCoverage[4]) {
  if (blitPackedX4(target, pixels, w, h, x, y, levelCoverage)) return;
  for (int32_t gy = 0; gy < h; ++gy) {
    for (int32_t gx = 0; gx < w; ++gx) {
      const uint32_t i = static_cast<uint32_t>(gy * w + gx);
      const uint8_t level = (pixels[i >> 2] >> (6 - 2 * (i & 3))) & 3;
      inkPixel(target, x + gx, y + gy, levelCoverage[level]);
    }
  }
}

// XOReader: where the letter before a separate mark is. The layout joins a
// letter and its marks (text/Compose.h); some have no joined form. Then the mark
// is centered on the letter, and stays clear of it and of the marks before it.
struct LetterBox {
  int32_t x = 0, w = 0, top = 0, bottom = 0;
  void placeMark(uint32_t cp, const GlyphBitmap& mark, int32_t baseline, int32_t* markX, int32_t* markY) {
    if (w == 0 || (cp >= 0x035C && cp <= 0x0362)) return;  // over two letters: as the font has it
    *markX = x + (w - mark.width) / 2;
    if (cp >= 0x0334 && cp <= 0x0338) return;  // through the letter
    if (*markY + mark.height / 2 < baseline - mark.height) {
      if (*markY + mark.height + 1 > top) *markY = top - 1 - mark.height;
      top = *markY;
    } else {
      if (*markY < bottom + 1) *markY = bottom + 1;
      bottom = *markY + mark.height;
    }
  }
};

// The page behind `t`, for a page that lies on its side (Page::vertical): its x goes down, its y to the left.
FrameTarget PageRenderer::turned(const FrameTarget& t) {
  FrameTarget out = t;
  out.rotation = t.rotation == FrameRotation::None       ? FrameRotation::PortraitInverted
                 : t.rotation == FrameRotation::Portrait ? FrameRotation::None
                 : t.rotation == FrameRotation::UpsideDown ? FrameRotation::Portrait
                                                           : FrameRotation::UpsideDown;
  return out;
}

uint32_t PageRenderer::renderText(const Page& page, FontChain& fonts, const FrameTarget& target,
                                  uint32_t* firstMissingOut, FineMetrics* fine, DrawList* record) {
  uint32_t missing = 0;
  // A page with vertical lines lies on its side: what stands on it goes to `target`.
  const FrameTarget flow = page.vertical ? turned(target) : target;
  const int32_t pageW = flow.rotation == FrameRotation::Portrait || flow.rotation == FrameRotation::PortraitInverted ? flow.width : flow.height;
  if (record != nullptr) {
    record->count = 0;
    record->recording = record->items != nullptr && record->resolve != nullptr;
    record->vertical = page.vertical;
    record->complete = false;
  }
  const auto add = [&](const uint8_t* pixels, int32_t x, int32_t y, int32_t w, int32_t h, int strikes, bool standing = false) {
    if (record == nullptr || !record->recording) return;
    if (pixels != nullptr && (w == 0 || h == 0)) return;  // a space: nothing to draw
    if (record->count >= record->cap || h > 255 || w > 65535) {
      record->recording = false;
      return;
    }
    if (pixels != nullptr) {
      pixels = record->resolve(pixels, record->user);
      if (pixels == nullptr) {
        record->recording = false;
        return;
      }
    }
    record->items[record->count++] = {pixels, static_cast<int16_t>(x), static_cast<int16_t>(y),
                                      static_cast<uint16_t>(w), static_cast<uint8_t>(h), static_cast<uint8_t>(strikes | (standing ? DrawItem::kStanding : 0))};
  };
  // XOReader: the last word that took its places (WordPlaces.h).
  int32_t wordLine = INT32_MIN, wordPen = 0, wordEnd = 0;
  for (uint16_t r = 0; r < page.runCount; ++r) {
    const PageTextRun& run = page.runs[r];
    if (run.styleFlags & kStyleInvisible) continue;  // XOReader: visibility: hidden keeps only its space
    int32_t pen16 = run.x * 16;  // XOReader: pen position in 1/16 px
    // XOReader: text from right to left starts at its right end.
    const auto advanceOf = [&](uint32_t cp) {
      int32_t w = fine != nullptr ? fine->advance16(vertical::number(cp, page.vertical), run.sizePx, run.styleFlags) : fonts.advance(cp, run.sizePx, run.styleFlags) * 16;
      if (w == 0 && missingGlyph::showsBox(cp)) {  // no font has it: a box, as in the layout
        uint8_t flags = 0;
        RenderFont* font = fonts.fontFor(cp, run.styleFlags, &flags);
        if (font == nullptr || font->rasterize(cp, run.sizePx) == nullptr) w = missingGlyph::advance16(run.sizePx);
      }
      return w + run.letterSpacingQ * 4;
    };
    int32_t rightEnd16 = pen16;
    if (run.rtl) {
      uint32_t before = 0;
      for (uint32_t at = 0; at < run.len;) {
        const uint32_t cp = decodeUtf8(run.text, run.len, at);
        if (before != 0) rightEnd16 += fine != nullptr ? fine->kerning16(before, cp, run.sizePx, run.styleFlags) : fonts.kerning(before, cp, run.sizePx, run.styleFlags) * 16;
        rightEnd16 += advanceOf(cp);
        before = cp;
      }
      pen16 = rightEnd16;
    }
    uint32_t i = 0;
    uint32_t prev = 0;
    LetterBox letter;
    // text-combine-upright: the letters share one em of the line.
    int32_t combineX16 = 0, combineY = 0, combineStep16 = 0;
    uint16_t combineSize = run.sizePx;
    if (run.combine && fine != nullptr) {
      uint32_t letters = 0;
      for (uint32_t at = 0; at < run.len; ++letters) decodeUtf8(run.text, run.len, at);
      combineSize = vertical::combinedSize(run.sizePx, letters);
      for (uint32_t at = 0; at < run.len;) combineX16 -= fine->advance16(decodeUtf8(run.text, run.len, at), combineSize, run.styleFlags);
      combineX16 /= 2;
      combineY = run.x + (run.sizePx * 50 + combineSize * 36 + 50) / 100;
      combineStep16 = letters > 0 ? run.sizePx * 16 / static_cast<int32_t>(letters) : 0;
    }
    // The run's stored kerning: the next pair, and the codepoints to skip before it.
    uint16_t kernAt = 0;
    uint32_t kernSkip = run.kernCount > 0 ? run.kerns[0] : UINT32_MAX;
    // XOReader: the letters of a word take their pixels together (WordPlaces.h).
    const bool together = fine != nullptr && !run.rtl && !run.combine && !page.vertical && run.letterSpacingQ != kShapedRun;
    const auto pixelOf = [](int32_t p16) { return p16 >= 0 ? (p16 + 8) >> 4 : -((-p16 + 8) >> 4); };
    // Small capitals, old-style figures and ligatures have private characters (FigureBlock.h).
    const auto inWord = [](uint32_t cp) {
      return cp < 0x2E80 ? cp > 0x20 && cp != 0xA0 && !(cp >= 0x0300 && cp <= 0x036F) : (cp >= 0xE800 && cp < 0xEC80) || (cp >= 0xFB00 && cp < 0xFB07);
    };
    WordPlaces places;
    uint32_t placed = 0;
    // From the letter `cp` before `at` on: the pen is at its place.
    const auto planWord = [&](uint32_t cp, uint32_t at, int32_t pen, uint16_t pair, uint32_t skip) {
      places.clear();
      placed = 0;
      const int32_t from = pen;
      while (inWord(cp) && !places.full()) {
        int32_t wide = 0, beside = 0;
        if (!fine->drawn16(monoBlock::glyphFor(cp, run.styleFlags), run.sizePx, run.styleFlags, &wide, &beside)) break;
        places.add(pixelOf(pen) * 16 - pen + beside);
        if (at >= run.len) break;
        const uint32_t next = decodeUtf8(run.text, run.len, at);
        if (!inWord(next)) break;
        int32_t kern = 0;
        if (run.kerns == nullptr) {
          kern = fine->kerning16(cp, next, run.sizePx, run.styleFlags);
        } else if (skip == 0) {
          kern = static_cast<int8_t>(run.kerns[pair * 2 + 1]);
          ++pair;
          skip = pair < run.kernCount ? run.kerns[pair * 2] : UINT32_MAX;
        } else if (skip != UINT32_MAX) {
          --skip;
        }
        pen += wide + run.letterSpacingQ * 4 + kern;
        cp = next;
      }
      // The word before stands on the same line, at the left.
      places.solve(wordLine == run.baselineY && wordPen < from ? wordEnd : WordPlaces::kLineStart);
      if (places.count() > 0) wordLine = run.baselineY, wordPen = pen, wordEnd = places.end();
    };
    const uint32_t shapedBase = run.letterSpacingQ == kShapedRun ? letterKinds::shapedBase(run.text, run.len) : 0;
    while (i < run.len) {
      ShapedGlyph shaped{0, 0, 0, 0};
      const bool isShaped = run.letterSpacingQ == kShapedRun;
      if (isShaped && !readShaped(run.text, run.len, i, &shaped)) break;
      const uint32_t cp = isShaped ? shapedBase + shaped.glyph : decodeUtf8(run.text, run.len, i);
      int32_t storedKern = 0;
      if (kernSkip == 0) {
        storedKern = static_cast<int8_t>(run.kerns[kernAt * 2 + 1]);
        ++kernAt;
        kernSkip = kernAt < run.kernCount ? run.kerns[kernAt * 2] : UINT32_MAX;
      } else if (kernSkip != UINT32_MAX) {
        --kernSkip;
      }
      if (prev != 0) {
        const int32_t kern = run.kerns != nullptr ? storedKern
                             : fine != nullptr    ? fine->kerning16(prev, cp, run.sizePx, run.styleFlags)
                                                  : fonts.kerning(prev, cp, run.sizePx, run.styleFlags) * 16;
        pen16 += run.rtl ? -kern : kern;
      }
      if (run.rtl) pen16 -= advanceOf(cp);
      const int32_t penX = pixelOf(pen16);
      if (together && placed >= places.count()) planWord(cp, i, pen16, kernAt, kernSkip);
      const int32_t step = together && placed < places.count() ? places.step(placed++) : 0;
      uint8_t faceFlags = 0;
      const uint32_t number = isShaped || fine == nullptr || run.combine ? cp : vertical::number(cp, page.vertical);
      const bool stands = number != cp && fine->stands(number, run.sizePx, run.styleFlags);
      const uint32_t drawn = monoBlock::glyphFor(run.rtl ? bidi::mirror(cp) : cp, run.styleFlags) | (stands ? letterKinds::kFormUpright : 0);
      RenderFont* font = fonts.fontFor(drawn, run.styleFlags, &faceFlags);
      const GlyphBitmap* glyph = font != nullptr ? font->rasterize(drawn, combineSize) : nullptr;
      if (glyph == nullptr && cp != ' ' && cp != 0xA0) {
        if (missing++ == 0 && firstMissingOut != nullptr) *firstMissingOut = cp;
      }
      if (glyph != nullptr) {
        int32_t glyphX = penX + step + glyph->xoff + shaped.dx, glyphY = run.baselineY + glyph->yoff + shaped.dy;
        const FrameTarget& to = stands || run.combine ? target : flow;
        if (stands) {
          // The middle of the line is the middle of the letter, and its em box starts at the pen.
          const int32_t left = pageW - (run.baselineY - run.sizePx * (vertical::kTopPct - 50) / 100) - run.sizePx / 2;
          glyphX = left + (run.sizePx - glyph->advance) / 2 + glyph->xoff;
          glyphY = penX + (run.sizePx * vertical::kTopPct + 50) / 100 + glyph->yoff;
          // A stop at the lower left, in a font without vertical forms: at the upper right.
          if ((cp == 0x3001 || cp == 0x3002 || cp == 0xFF0C || cp == 0xFF0E) && (glyphX - left) * 2 + glyph->width < run.sizePx * 9 / 10 &&
              (glyphY - penX) * 2 + glyph->height > run.sizePx * 11 / 10) {
            glyphX += run.sizePx * 11 / 20;
            glyphY -= run.sizePx * 11 / 20;
          }
        } else if (run.combine) {  // beside each other, in the middle of the line
          glyphX = pageW - (run.baselineY - run.sizePx * (vertical::kTopPct - 50) / 100) + combineX16 / 16 + glyph->xoff;
          glyphY = combineY + glyph->yoff;
          combineX16 += fine->advance16(cp, combineSize, run.styleFlags);
        }
        if (cp >= 0x0300 && cp <= 0x036F && !stands) letter.placeMark(cp, *glyph, run.baselineY, &glyphX, &glyphY);
        else letter = LetterBox{glyphX, glyph->width, glyphY, glyphY + glyph->height};
        // Synthetic bold (double-strike, +1 px) when the run wants bold but
        // no bold face is registered; advance stays the measured one.
        const int strikes =
            (run.styleFlags & StyleBold) != 0 && (faceFlags & StyleBold) == 0 ? 2 : 1;
        add(glyph->pixels, glyphX, glyphY, glyph->width, glyph->height, strikes, stands || run.combine);
        const uint8_t* packed = record != nullptr && record->packed ? record->resolve(glyph->pixels, record->user) : nullptr;
        if (packed != nullptr) {
          for (int s = 0; s < strikes && glyph->width > 0 && glyph->height > 0; ++s) {
            drawPacked(to, packed, glyph->width, glyph->height, glyphX + s, glyphY,
                       record->levelCoverage);
          }
        }
        for (int s = 0; s < strikes && packed == nullptr; ++s) {
          if (blitGlyphX4(to, *glyph, glyphX + s, glyphY)) continue;
          for (uint16_t gy = 0; gy < glyph->height; ++gy) {
            const uint8_t* srcRow = glyph->pixels + static_cast<uint32_t>(gy) * glyph->width;
            const int32_t dy = glyphY + gy;
            for (uint16_t gx = 0; gx < glyph->width; ++gx) {
              inkPixel(to, glyphX + gx + s, dy, srcRow[gx]);
            }
          }
        }
      }
      if (run.emphasis != 0 && emphasis::takesMark(cp)) {
        // Over the letter, or under it: rows of ink around the middle of the mark.
        const int32_t half = run.sizePx * 13 / 64 + 1, wide = fine != nullptr ? fine->advance16(number, run.sizePx, run.styleFlags) : run.sizePx * 16;
        int32_t midX = penX + wide / 32;
        int32_t midY = (run.emphasis & emphasis::kUnder) != 0 ? run.baselineY + run.sizePx * 31 / 100 : run.baselineY - run.sizePx * 107 / 100;
        if (page.vertical) {  // the mark stands beside its letter
          const int32_t x = pageW - 1 - midY;
          midY = midX;
          midX = x;
        }
        for (int32_t y = -half; y <= half; ++y) {
          for (int32_t x = -half, from = half + 1; x <= half + 1; ++x) {
            const bool on = x <= half && emphasis::ink(run.emphasis, x * 64 / run.sizePx, y * 64 / run.sizePx);
            if (on && from > half) from = x;
            if (on || from > half) continue;
            add(nullptr, midX + from, midY + y, x - from, 1, 1, page.vertical);
            for (int32_t k = from; k < x; ++k) inkPixel(target, midX + k, midY + y, 255);
            from = half + 1;
          }
        }
      }
      if (isShaped) {
        pen16 += shaped.advance16;
        continue;
      }
      if (glyph == nullptr && missingGlyph::showsBox(cp)) {
        // XOReader: no font covers cp: a hollow box (as layout measured it).
        const int32_t w = missingGlyph::advance16(run.sizePx) >> 4;
        const int32_t h = run.sizePx * 70 / 100;
        const int32_t x0 = penX + 1, x1 = penX + w - 2, y0 = run.baselineY - h, y1 = run.baselineY - 1;
        if (x1 > x0 && y1 > y0) {
          const int32_t boxes[4][4] = {{x0, y0, x1 - x0 + 1, 1}, {x0, y1, x1 - x0 + 1, 1},
                                       {x0, y0, 1, y1 - y0 + 1}, {x1, y0, 1, y1 - y0 + 1}};
          for (const auto& b : boxes) {
            add(nullptr, b[0], b[1], b[2], b[3], 1);
            for (int32_t y = b[1]; y < b[1] + b[3]; ++y) {
              for (int32_t x = b[0]; x < b[0] + b[2]; ++x) inkPixel(flow, x, y, 255);
            }
          }
        }
        if (!run.rtl) pen16 += missingGlyph::advance16(run.sizePx) + run.letterSpacingQ * 4;
        prev = 0;
        continue;
      }
      prev = cp;
      if (run.rtl) continue;
      pen16 += run.combine     ? combineStep16
               : fine != nullptr ? fine->advance16(number, run.sizePx, run.styleFlags)
                               : fonts.advance(cp, run.sizePx, run.styleFlags) * 16;
      pen16 += run.letterSpacingQ * 4;  // XOReader: letter-spacing
    }
    if (run.rtl) pen16 = rightEnd16;
    int32_t lineX = run.x;  // where an underline starts
    // XOReader: over the gap to the next word, when the layout says so.
    const auto lineEnd = [&](uint8_t line) {
      const int32_t end = (pen16 + 8) >> 4;
      if (!run.lineGoesOn || r + 1 >= page.runCount) return end;
      const PageTextRun& next = page.runs[r + 1];
      if (next.baselineY == run.baselineY && (next.styleFlags & line) != 0 && next.x < run.x) {  // the text goes on at the left
        int32_t nextEnd16 = next.x * 16;
        uint32_t before = 0;
        for (uint32_t at = next.letterSpacingQ == kShapedRun ? next.len : 0; at < next.len;) {
          const uint32_t cp = decodeUtf8(next.text, next.len, at);
          if (fine != nullptr) nextEnd16 += (before != 0 ? fine->kerning16(before, cp, next.sizePx, next.styleFlags) : 0) + fine->advance16(vertical::number(cp, page.vertical), next.sizePx, next.styleFlags) + next.letterSpacingQ * 4;
          before = cp;
        }
        if (fine != nullptr && nextEnd16 / 16 < run.x && run.x - nextEnd16 / 16 < run.sizePx * 4) lineX = nextEnd16 / 16;
        return end;
      }
      return next.baselineY == run.baselineY && (next.styleFlags & line) != 0 && next.x > end ? static_cast<int32_t>(next.x) : end;
    };
    if (run.styleFlags & kStyleLineThrough) {  // XOReader: at about half the height of small letters
      const int32_t y = run.baselineY - run.sizePx * (page.vertical ? vertical::kTopPct - 50 : 25) / 100;
      const int32_t thickness = run.sizePx >= 28 ? 2 : 1;
      const int32_t endX = lineEnd(kStyleLineThrough);
      add(nullptr, lineX, y, endX - lineX, thickness, 1);
      for (int32_t t = 0; t < thickness; ++t) {
        for (int32_t x = lineX; x < endX; ++x) inkPixel(flow, x, y + t, 255);
      }
    }
    if (run.styleFlags & StyleUnderline) {
      // In a vertical line: at the right of Japanese, at the left of Chinese.
      const int32_t y = !page.vertical ? run.baselineY + (run.sizePx >= 24 ? 3 : 2)
                        : (run.styleFlags & kStyleJapanese) != 0 ? run.baselineY - run.sizePx * vertical::kTopPct / 100 - 3
                                                                 : run.baselineY + run.sizePx * (100 - vertical::kTopPct) / 100 + 1;
      const int32_t thickness = run.sizePx >= 28 ? 2 : 1;
      const int32_t endX = lineEnd(StyleUnderline);
      add(nullptr, lineX, y, endX - lineX, thickness, 1);
      for (int32_t t = 0; t < thickness; ++t) {
        for (int32_t x = lineX; x < endX; ++x) inkPixel(flow, x, y + t, 255);
      }
    }
  }
  if (record != nullptr && record->recording) record->complete = true;
  return missing;
}

void PageRenderer::replay(const DrawList& list, const FrameTarget& page) {
  const FrameTarget onSide = list.vertical ? turned(page) : page;
  for (uint16_t i = 0; i < list.count; ++i) {
    const DrawItem& it = list.items[i];
    const FrameTarget& target = (it.strikes & DrawItem::kStanding) != 0 ? page : onSide;
    if (it.pixels == nullptr) {
      for (int32_t y = it.y; y < it.y + it.h; ++y) {
        for (int32_t x = it.x; x < it.x + it.w; ++x) inkPixel(target, x, y, 255);
      }
      continue;
    }
    for (int s = 0; s < (it.strikes & ~DrawItem::kStanding); ++s) {
      drawPacked(target, it.pixels, it.w, it.h, it.x + s, it.y, list.levelCoverage);
    }
  }
}

void PageRenderer::drawLevelsRow(const FrameTarget& t, int32_t x, int32_t y, const uint8_t* packed, uint16_t width) {
  for (uint16_t i = 0; i < width; ++i) {
    const uint8_t level = (packed[i >> 2] >> (6 - 2 * (i & 3))) & 3;
    switch (t.format) {
      case FrameFormat::Gray8: {
        int32_t px, py;
        if (!toPanel(t, x + i, y, px, py)) break;
        t.framebuffer[py * t.widthBytes + px] = kLevelLuminance[level];
        break;
      }
      case FrameFormat::X4Bw:
        if (level > 0) setBlack(t, x + i, y);
        break;
      case FrameFormat::X4GrayLsb:
        if (level == 2) setBit(t, x + i, y);
        break;
      case FrameFormat::X4GrayMsb:
        if (level == 1 || level == 2) setBit(t, x + i, y);
        break;
      default: {
        const int32_t px = x + i;
        const bool ink = !t.dotImages ? level >= 2 : level == 3 || (level == 2 && ((px + y) & 1) != 0) || (level == 1 && (px & y & 1) != 0);
        if (ink) setBlack(t, px, y);
        break;
      }
    }
  }
}

// XOReader: a black box: a rule, a line of a border. The end of its name is
// the style: "." dotted, "-" dashed, "=" double.
static void drawRule(const PageImage& image, const FrameTarget& target) {
  const char style = image.href[8];
  const bool across = image.width >= image.height;
  const int32_t thick = across ? image.height : image.width;
  const int32_t on = style == '.' ? thick : style == '-' ? thick * 3 : 0;  // the length of a dot or dash, and of the gap
  for (int32_t y = 0; y < image.height; ++y) {
    for (int32_t x = 0; x < image.width; ++x) {
      const int32_t along = across ? x : y, depth = across ? y : x;
      if (on > 0 && (along / on) % 2 != 0) continue;
      if (style == '=' && thick >= 3 && depth >= (thick + 1) / 3 && depth < thick - (thick + 1) / 3) continue;
      inkPixel(target, image.x + x, image.y + y, 255);
    }
  }
}

void PageRenderer::renderRules(const Page& page, const FrameTarget& target) {
  for (uint16_t m = 0; m < page.imageCount; ++m) {
    const PageImage& image = page.images[m];
    if (image.href == nullptr || strncmp(image.href, "#xo:rule", 8) != 0) continue;
    drawRule(image, target);
  }
}

BookStatus PageRenderer::renderImages(const Page& page, BookSource& source,
                                      const ZipCatalog& zip, Arena& scratch,
                                      const FrameTarget& target) {
  BookStatus worst = BookStatus::Ok;
  for (uint16_t m = 0; m < page.imageCount; ++m) {
    const PageImage& image = page.images[m];
    // XOReader: the X4 gray planes leave images out (they are dithered in
    // the black-and-white pass), so do not decode them there.
    const bool rule = image.href != nullptr && strncmp(image.href, "#xo:rule", 8) == 0;
    if (!rule && (target.format == FrameFormat::X4GrayLsb || target.format == FrameFormat::X4GrayMsb)) continue;
    // XOReader: a horizontal rule (<hr>) is a solid box.
    if (rule) {
      drawRule(image, target);
      continue;
    }
    const size_t marked = scratch.mark();
    int16_t* err = scratch.allocArray<int16_t>(image.width + 2u);
    int16_t* errNext = scratch.allocArray<int16_t>(image.width + 2u);
    if (err == nullptr || errNext == nullptr) {
      scratch.release(marked);
      return BookStatus::OutOfMemory;
    }
    memset(err, 0, (image.width + 2u) * sizeof(int16_t));
    memset(errNext, 0, (image.width + 2u) * sizeof(int16_t));
    ImageBlit blit{&target, image.x, image.y, err, errNext, image.width};
    const BookStatus status =
        ImageRenderer::render(source, zip, image, scratch, ImageBlit::onRow, &blit);
    scratch.release(marked);
    // Unsupported formats leave their reserved space blank; real I/O errors
    // are reported (with the rest of the page still drawn).
    if (status != BookStatus::Ok && status != BookStatus::Unsupported) worst = status;
  }
  return worst;
}

BookStatus PageRenderer::render(const Page& page, FontChain& fonts, BookSource& source,
                                const ZipCatalog& zip, Arena& scratch,
                                const FrameTarget& target, FineMetrics* fine) {
  renderText(page, fonts, target, nullptr, fine);
  return renderImages(page, source, zip, scratch, target);
}

}  // namespace book
}  // namespace freeink
