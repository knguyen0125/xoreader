// CpFont: reads pre-rendered .cpfont v4 files (CrossPoint's SD-card font
// format, ADR 0002) and serves them through the FreeInk SDK's RasterFont
// interface, so FreeInkBook lays out and renders with them unchanged.
//
// A family is a set of files of one font at several sizes (one file per
// size, four styles in each file). A request for sizePx uses the file with
// the nearest pixel size (file point size at 150 DPI); the glyphs are not
// scaled. For the POC the files are loaded whole into memory.
#pragma once

#include <Font.h>
#include <text/FineMetrics.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace xo {

class CpFamily {
 public:
  CpFamily();
  ~CpFamily();

  // Loads every *.cpfont file in `dir`. False when none loads.
  bool loadDir(const std::string& dir, std::string* error);
  // The face for a style: 0 regular, 1 bold, 2 italic, 3 bold italic.
  freeink::font::RasterFont* face(uint8_t style);
  // True when every file carries the small-caps block (header flag 0x0002).
  bool hasSmallCapsBlock() const { return smallCaps_; }
  std::string describe() const;  // e.g. "12 sizes, 6-27 pt"
  // True when a file was built for exactly this pixel size.
  bool hasSizePx(uint16_t sizePx) const;
  // Advances and kerning in 1/16 px, unrounded, for layout and render.
  freeink::book::FineMetrics* fine();
  uint32_t fingerprint() const { return fingerprint_; }

  struct Style;
  struct SizeFile;
  const SizeFile* pick(uint16_t sizePx) const;

 private:
  class Face;
  class Fine;
  std::vector<std::unique_ptr<SizeFile>> files_;
  std::vector<std::unique_ptr<Face>> faces_;
  std::unique_ptr<Fine> fine_;
  bool smallCaps_ = true;
  uint32_t fingerprint_ = 2166136261u;
};

}  // namespace xo
