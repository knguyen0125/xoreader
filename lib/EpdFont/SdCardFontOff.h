#pragma once

// XOReader without .cpfont files (XO_CPFONT is 0): the fonts of the card are TTF
// and OTF files, which the book engine draws (XoTtfFont, XoUiFont). These empty
// classes stand in for the code that reads .cpfont files, so that CrossPoint's
// other files stay as they are.

#include <cstddef>
#include <cstdint>
#include <string>

#include "EpdFont.h"

class GfxRenderer;
class EpdFontFamily;
struct SdCardFontFamilyInfo;

class SdCardFont {
 public:
  using TextGetter = const char* (*)(const void* ctx, uint32_t index);
  static constexpr int PREWARM_ARENA_TOO_LARGE = -2;
  int prewarm(const char*, uint8_t = 0, bool = false, bool = true, bool = true) { return 0; }
  int prewarm(TextGetter, const void*, uint32_t, uint8_t = 0, bool = false, bool = true, bool = true) { return 0; }
  int buildAdvanceTable(const char*, uint8_t = 0, const char* = nullptr) { return 0; }
  int buildAdvanceTablePacked(const char* const*, const size_t*, size_t, bool, bool, uint8_t = 0, const char* = nullptr, bool = false) { return 0; }
  uint16_t getAdvance(uint32_t, uint8_t) const { return 0; }
  bool hasAdvanceTable() const { return false; }
  void clearCache() {}
  void clearPersistentCache() {}
  void releaseResidentCaches() {}
  EpdFont* getEpdFont(uint8_t = 0) { return nullptr; }
  bool hasStyle(uint8_t) const { return false; }
  uint8_t resolveStyle(uint8_t style) const { return style; }
  uint8_t resolveStyleMask(uint8_t mask) const { return mask; }
  bool isOverflowGlyph(const EpdGlyph*) const { return false; }
  const uint8_t* getOverflowBitmap(const EpdGlyph*) const { return nullptr; }
  static SdCardFont* fromMissCtx(void* ctx) { return static_cast<SdCardFont*>(ctx); }
  static bool takeCorruptGlyphNotice() { return false; }
  void logStats(const char* = "") {}
  void resetStats() {}
};

class SdCardFontManager {
 public:
  bool loadFamily(const SdCardFontFamilyInfo&, GfxRenderer&, uint8_t) { return false; }
  int loadFamilyExtraSize(const SdCardFontFamilyInfo&, GfxRenderer&, uint8_t, int) { return 0; }
  bool loadFamilyVariant(const SdCardFontFamilyInfo&, GfxRenderer&, uint8_t, int, const EpdFontFamily* = nullptr) { return false; }
  void unloadFont(GfxRenderer&, int) {}
  void unloadAll(GfxRenderer&) {}
  int getFontId(const std::string&, uint8_t = 0) const { return 0; }
  const std::string& currentFamilyName() const { return none_; }
  uint8_t currentPointSize() const { return 0; }

 private:
  std::string none_;
};
