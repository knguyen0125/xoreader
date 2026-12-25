// XOReader: JPEG files that TJpgDec does not read: progressive ones, ones with the
// four colors of print (CMYK, YCCK), and ones with several scans.
//
// A progressive file has some passes ("scans") over the complete picture, and each one
// adds detail. The usual way keeps the coefficients of all blocks: 200 KB and more.
// Here each scan has a read position of its own, and all scans go forward together,
// one row of blocks at a time. So only the coefficients of one row are in memory.
// This needs a file that can be read at any place: a zipped one is unpacked first.
#pragma once

#include <stdint.h>

#include "BookArena.h"
#include "BookTypes.h"
#include "epub/ZipCatalog.h"

namespace freeink {
namespace book {

class JpegScans {
 public:
  // The rows from top to bottom, 0 = black. False: stop.
  using Row = bool (*)(void* user, uint32_t y, const uint8_t* gray);

  // Reads the headers. `reader` is open on the file, at its start.
  // OutOfMemory for a reader that unzips.
  BookStatus open(ZipEntryReader& reader, Arena& scratch);
  uint16_t width() const { return width_; }
  uint16_t height() const { return height_; }
  // Decodes at 1/2^shift of the size: ((width >> shift) * (height >> shift)) pixels,
  // at least one. All memory comes from `scratch`; OutOfMemory: try a larger shift.
  BookStatus decode(uint8_t shift, Row row, void* user);

  struct Comp;
  struct Scan;
  struct Huff;

 private:
  int byteAt(uint32_t at);
  int wordAt(uint32_t at);
  const Huff* table(uint32_t at);  // built once; nullptr: no memory or damaged
  bool fill(Scan& s);
  uint32_t bits(Scan& s, uint32_t n);
  int symbol(Scan& s, const Huff& h);
  int32_t value(Scan& s, uint32_t n);
  bool restart(Scan& s);
  void block(Scan& s, uint32_t k, int16_t* coefs, uint32_t* seen);
  bool row(Scan& s, uint32_t mcuRow);
  void toPixels(const Comp& c, const int16_t* coefs, uint8_t* out, uint32_t stride) const;

  ZipEntryReader* reader_ = nullptr;
  Arena* scratch_ = nullptr;
  uint32_t size_ = 0;
  uint8_t* buf_ = nullptr;  // for the headers
  uint32_t bufAt_ = 0, bufLen_ = 0;
  uint16_t width_ = 0, height_ = 0;
  uint16_t mcusX_ = 0, mcusY_ = 0;
  uint8_t compCount_ = 0, hMax_ = 1, vMax_ = 1;
  bool progressive_ = false, adobe_ = false;
  uint8_t transform_ = 0;
  Comp* comps_ = nullptr;
  Scan* scans_ = nullptr;
  Huff* tables_ = nullptr;
  uint8_t kept_[64];   // place of a coefficient in the smaller block, 255: not used
  uint8_t points_ = 8;  // pixels of a block in each direction
  uint32_t bufSize_ = 512;
  bool ioError_ = false, noMemory_ = false;
};

}  // namespace book
}  // namespace freeink
