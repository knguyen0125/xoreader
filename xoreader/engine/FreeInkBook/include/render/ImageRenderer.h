#pragma once

// FreeInk SDK — streaming image rendering for FreeInkBook (Phase 4b).
//
// Decodes a container image (PNG via pngle, JPEG via TJpgDec) and delivers
// it as 8-bit grayscale rows already scaled (nearest-neighbor, no upscaling
// beyond the requested placement) to the caller, top to bottom. The full
// image never exists in memory: PNG decodes scanline-by-scanline, JPEG in
// MCU bands, and each finished source row maps to zero or more output rows.
//
// E-paper targets then quantize each row: ditherRowOrdered() gives 1-bit
// output via a Bayer 4×4 matrix; grayscale panels can consume the rows
// directly.
//
// XOReader: interlaced PNG and GIF files are decoded several times, a part of the
// rows each time. JPEG files that TJpgDec does not read: see JpegScans.h.

#include <stdint.h>

#include "BookArena.h"
#include "BookStorage.h"
#include "BookTypes.h"
#include "epub/ZipCatalog.h"
#include "layout/ChapterLayout.h"

namespace freeink {
namespace book {

// Return false to stop rendering early. `gray` holds `width` pixels
// (0 = black, 255 = white) and is valid only during the call.
using ImageRowFn = bool (*)(void* user, uint16_t y, const uint8_t* gray, uint16_t width);

class ImageRenderer {
 public:
  // Renders `image` (a placement produced by layout or read from the page
  // cache) at its recorded size. Decode state comes from `scratch` and is
  // released before returning; pngle additionally uses bounded transient
  // heap for its scanline buffer.
  static BookStatus render(BookSource& source, const ZipCatalog& zip, const PageImage& image,
                           Arena& scratch, ImageRowFn rowFn, void* user);
};

// Quantizes one grayscale row to 1 bit per pixel (MSB first, 1 = black)
// with ordered Bayer 4×4 dithering. `outBits` needs (width+7)/8 bytes.
void ditherRowOrdered(const uint8_t* gray, uint16_t width, uint16_t y, uint8_t* outBits);

// XOReader: quantizes one grayscale row to the X4's 4 levels with
// Floyd-Steinberg error diffusion. Levels are ink amounts: 0 white, 1 light
// gray, 2 dark gray, 3 black, packed 4 per byte, MSB first. `err` and
// `errNext` hold width+2 entries each and carry the error between rows
// (zero them before the first row; the call swaps their roles).
void ditherRowLevels4(const uint8_t* gray, uint16_t width, int16_t* err, uint8_t* packed);
// The panel luminance of each level, as the simulator draws aa4.
extern const uint8_t kLevelLuminance[4];

}  // namespace book
}  // namespace freeink
