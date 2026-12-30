#pragma once

// FreeInk SDK — page compositor for FreeInkBook.
//
// Draws a laid-out (or cache-read) Page into a raw 1-bit framebuffer using
// the same convention as FreeInkDisplay and FreeInkUI's DisplayTarget:
// MSB-first, row-major, SET bit = white, CLEAR bit = black ink. Text glyphs
// come from a FontChain (per-codepoint fallback, coverage thresholded to
// ink); images stream through ImageRenderer with ordered dithering. This is
// the render half of "layout once, render many": a page turn is one cache
// read plus this call — no parsing, no layout, no allocation beyond the
// caller's scratch arena for image decode.

#include "text/FineMetrics.h"
#include <stdint.h>

#include "BookArena.h"
#include "BookStorage.h"
#include "BookTypes.h"
#include "epub/ZipCatalog.h"
#include "layout/ChapterLayout.h"
#include "render/TtfFont.h"

namespace freeink {
namespace book {

// Pixel formats. Glyphs carry real 8-bit coverage from the rasterizer; the
// format decides how that anti-aliasing reaches the panel:
//   Mono1Dithered — 1bpp (MSB-first, set = white); edge coverage is ordered-
//                   dithered, matching FreeInkUI's alpha-font rendering. The
//                   default for 1-bit panels (Sticky, Xteink).
//   Mono1Sharp    — 1bpp with a hard coverage threshold; crispest stems, no
//                   edge softening.
//   Gray8         — one byte per pixel (0 = black); full anti-aliasing for
//                   grayscale pipelines (IT8951's 16 levels, X3's 2-bit
//                   planes after quantization downstream).
// XOReader: X4Bw, X4GrayLsb and X4GrayMsb are the three passes of the X4's
// 4-level page (as CrossPoint draws it): 1-bit planes, one at a time, into
// the one panel frame buffer. Levels from 4-bit coverage (thresholds 3, 6,
// 10, CrossPoint's --darken-aa): black, dark gray, light gray, white.
//   X4Bw:      buffer prefilled 0xFF; any gray or black clears the bit.
//   X4GrayLsb: buffer prefilled 0x00; dark gray sets the bit.
//   X4GrayMsb: buffer prefilled 0x00; dark or light gray sets the bit.
// Images are dithered in X4Bw and left out of the gray planes.
// X4Sharp (XOReader): the X4 B/W frame with no anti-aliasing, for one
// fast refresh per page: ink where glyph coverage is at least 50 %.
enum class FrameFormat : uint8_t { Mono1Dithered, Mono1Sharp, Gray8, X4Bw, X4GrayLsb, X4GrayMsb, X4Sharp };

// Rotation from page-logical coordinates into the panel-native framebuffer.
// The transforms match FreeInkUI's DisplayTarget (Portrait = 90° CW), so a
// portrait reader lays out pages at (panelHeight × panelWidth) and text/UI
// agree on "up". width/height/widthBytes always describe the PANEL.
enum class FrameRotation : uint8_t { None, Portrait, PortraitInverted, UpsideDown };

struct FrameTarget {
  uint8_t* framebuffer;
  int16_t width;       // panel-native
  int16_t height;      // panel-native
  int16_t widthBytes;  // bytes per panel row: (width+7)/8 for Mono1*, width for Gray8
  FrameFormat format = FrameFormat::Mono1Dithered;
  FrameRotation rotation = FrameRotation::None;
  // X4Sharp: the grays of an image as a pattern of dots, for a frame that no
  // gray refresh follows. Else dark gray is black and light gray is white.
  bool dotImages = false;
};

// XOReader: a page's glyph draws, recorded in its first pass and replayed
// in the others (the X4 draws a page 4 times), with no font lookups.
// `resolve` maps the pixels of the glyph just drawn to a copy that stays
// valid for the whole page: CpFont's page store, which keeps each glyph
// packed at 2 bits per pixel (levelCoverage gives the coverage of each
// level). If it returns nullptr, no list is made.
struct DrawItem {
  const uint8_t* pixels;  // packed 2-bit glyph; nullptr: a solid box (underline)
  int16_t x;
  int16_t y;
  uint16_t w;
  uint8_t h;
  uint8_t strikes;  // 2 for synthetic bold
  static constexpr uint8_t kStanding = 0x80;  // in strikes: on the page itself, not on the one that lies on its side
};  // 12 bytes on the X4
struct DrawList {
  DrawItem* items = nullptr;
  uint16_t cap = 0;
  uint16_t count = 0;
  bool recording = false;
  bool complete = false;
  const uint8_t* (*resolve)(const uint8_t* pixels, void* user) = nullptr;
  void* user = nullptr;
  uint8_t levelCoverage[4] = {0, 85, 170, 255};
  // The faces give packed images as glyph pixels when they can (resolve()
  // then returns the image): draw them packed. Works without `items` too.
  bool packed = false;
  bool vertical = false;  // Page::vertical
};

class PageRenderer {
 public:
  // Draws the page's text runs. Glyph advances and kerning replay exactly
  // what layout measured (same FontChain), so runs land on their recorded
  // positions. Returns the number of codepoints no chain font could
  // rasterize (their advance still spaces the line — visible as gaps);
  // `firstMissingOut` (optional) receives the first such codepoint.
  // XOReader: with `fine`, the pen moves in 1/16 px and each glyph is
  // placed at the rounded pen position, as layout measured it.
  static uint32_t renderText(const Page& page, FontChain& fonts, const FrameTarget& target,
                             uint32_t* firstMissingOut = nullptr, FineMetrics* fine = nullptr,
                             DrawList* record = nullptr);
  // XOReader: draws a complete DrawList (the page's text) into `target`.
  static void replay(const DrawList& list, const FrameTarget& page);
  static FrameTarget turned(const FrameTarget& page);  // for a page with vertical lines

  // Draws the page's images (streaming decode + Bayer dither). `source`/
  // `zip` are the open book; scratch is released before returning.
  static BookStatus renderImages(const Page& page, BookSource& source, const ZipCatalog& zip,
                                 Arena& scratch, const FrameTarget& target);

  // XOReader: draws one row of 2-bit image levels (ImageRenderer.h
  // ditherRowLevels4) at (x, y) in any frame format.
  static void drawLevelsRow(const FrameTarget& target, int32_t x, int32_t y, const uint8_t* packed, uint16_t width);
  // XOReader: draws only the rules (#xo:rule boxes) of the page's images.
  static void renderRules(const Page& page, const FrameTarget& target);

  // Text + images.
  static BookStatus render(const Page& page, FontChain& fonts, BookSource& source,
                           const ZipCatalog& zip, Arena& scratch, const FrameTarget& target,
                           FineMetrics* fine = nullptr);
};

}  // namespace book
}  // namespace freeink
