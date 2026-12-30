// The OpenType tables that a reader needs from a TTF or OTF file: which glyph
// a character has, small capitals, figures, ligatures and pair kerning. The
// font builder (fonts/src/core/opentype.ts, kerning.ts) does the same on a computer.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "TtfVariation.h"

namespace xo {

// A file of the TTF code: a font, or one of its own files.
class TtfFile {
 public:
  virtual ~TtfFile() = default;
  virtual int32_t readAt(uint32_t offset, void* dst, uint32_t len) = 0;
  virtual bool writeAt(uint32_t offset, const void* src, uint32_t len) = 0;
  virtual uint32_t size() = 0;
  virtual bool sync() = 0;
};

// A font file, read in pages of 512 bytes that stay in memory. Numbers are big-endian.
class TtfPages {
 public:
  // `pages`: at most so many; fewer when the file is small.
  // `block`: memory of the caller for `pages` * kPage bytes, or nullptr.
  bool open(TtfFile* file, uint32_t pages, uint8_t* block = nullptr);
  static constexpr uint32_t kPage = 512;
  uint32_t size() const { return size_; }
  uint8_t u8(uint32_t at) {
    const uint8_t* p = page(at);
    return p != nullptr ? p[at % kPage] : 0;
  }
  uint16_t u16(uint32_t at) {
    if (at % kPage == kPage - 1) return static_cast<uint16_t>(u8(at) << 8 | u8(at + 1));
    const uint8_t* p = page(at);
    return p != nullptr ? static_cast<uint16_t>(p[at % kPage] << 8 | p[at % kPage + 1]) : 0;
  }
  int16_t i16(uint32_t at) { return static_cast<int16_t>(u16(at)); }
  uint32_t u32(uint32_t at) { return static_cast<uint32_t>(u16(at)) << 16 | u16(at + 2); }
  bool failed() const { return failed_; }
  uint32_t reads() const { return reads_; }  // of the file: 0.8 ms each on the card
  // The place of a table; 0: the font does not have it.
  uint32_t table(const char* tag, uint32_t* length = nullptr);

 private:
  const uint8_t* page(uint32_t at);
  TtfFile* file_ = nullptr;
  uint32_t size_ = 0;
  uint32_t count_ = 0;
  uint32_t lastTag_ = UINT32_MAX;
  const uint8_t* last_ = nullptr;
  std::unique_ptr<uint8_t[]> own_;
  uint8_t* data_ = nullptr;
  std::unique_ptr<uint32_t[]> tags_;  // page number + 1; two places for each page, the older one goes
  std::unique_ptr<uint8_t[]> older_;
  bool failed_ = false;
  uint32_t reads_ = 0;
};

// All characters of a font in ascending order.
class TtfCharacters {
 public:
  explicit TtfCharacters(TtfPages& t);
  bool next(uint32_t* cp, uint16_t* glyph);

 private:
  TtfPages& t_;
  uint32_t at_ = 0, format_ = 0, count_ = 0, k_ = 0, cp_ = 0, end_ = 0, glyph_ = 0;
  uint32_t range_ = 0, rangeAt_ = 0, start_ = 0, delta_ = 0;
  uint32_t shift_ = 0;
  bool in_ = false;
};

// A one-to-one substitution for many glyphs that are asked for nearly in their
// sequence: it looks first at the place of the last answer.
class TtfSwap {
 public:
  uint16_t of(TtfPages& t, uint16_t glyph);  // 0: no other glyph
  // Sets the bit of each glyph that has another one. `bits`: 8 KB.
  void mark(TtfPages& t, uint8_t* bits) const;
  bool empty() const { return parts_.empty(); }
  bool operator==(const TtfSwap& o) const;

 private:
  friend class TtfLayoutTables;
  struct Part {
    uint32_t at, cover;
    uint16_t format, coverFormat, count, last, values;  // values: the number of glyphs in a list, or the step to them
    uint16_t least, most;  // glyphs in it
    uint16_t lookup;  // the first part of a lookup that knows the glyph decides, then the next lookup goes on
  };
  std::vector<Part> parts_;
};

class TtfLayoutTables {
 public:
  explicit TtfLayoutTables(TtfPages& t);
  // A feature (locl, vert) for Chinese characters in a language of the font ("JAN ").
  // `must`: nothing when the font does not name the language, else its normal rules.
  TtfSwap swap(const char* feature, const char* language, bool must);
  // The letters that a variable font exchanges at this place of its axes, for example
  // "v" and "w" of Literata Italic at normal weights: the first conditions of the font
  // that are true decide (FeatureVariations), for each feature that is always on.
  TtfSwap exchanged(const TtfPlace& place);
  // The lookups of a feature, sorted, each once.
  std::vector<uint16_t> lookups(bool gpos, std::initializer_list<const char*> features);
  // A one-to-one substitution (smcp, onum...); 0: none.
  uint16_t single(const std::vector<uint16_t>& lookups, uint16_t glyph);
  struct Ligature {
    uint16_t parts[4];
    uint8_t count;
    uint16_t glyph;
  };
  std::vector<Ligature> ligatures(const std::vector<uint16_t>& lookups);

  struct KernChar {
    uint16_t cp;
    uint16_t glyph;
    bool scaled;  // a capital in the size of a small capital
  };
  struct Kerning {
    uint32_t left = 0, right = 0;  // entries
    uint8_t leftClasses = 0, rightClasses = 0;
  };
  // Kerning as classes of characters with equal values, at most 255 on each
  // side. `put` gets first the left entries (u16 character, u8 class), then
  // the right ones, then the table: rows of int16 in font units.
  // For a variable font: the kerning at this place.
  void setPlace(const TtfPlace& place);
  // `chars` loses the characters that no rule names.
  // A font can have two million bytes of pairs, and each read of the card takes
  // 0.8 ms. `effort` says how much of them to take: first all; with too many reads
  // or too little memory the next step. The caller keeps it for the next style.
  enum Effort : uint8_t {
    kExact,     // all letters, the values of a variable font at its weight
    kPlain,     // all letters, the values of its normal weight
    kCommon,    // the letters of most books
    kBasic,     // the letters of English
    kNoPairs,
  };
  // `room`: bytes that the lists may take; nullptr: enough.
  bool kerning(std::vector<KernChar>& chars, uint32_t scale16, uint32_t upem, const std::function<bool(const void*, uint32_t)>& put,
               Kerning* out, const std::function<bool(uint32_t, uint32_t)>& progress, uint8_t* effort, const std::function<size_t()>& room);

 private:
  struct Subtable {
    uint32_t at;
    uint16_t type;
  };
  enum class Pairs : uint8_t { Done, Failed, TooMuch };
  Pairs tryKerning(std::vector<KernChar>& chars, uint32_t scale16, uint32_t upem, const std::function<bool(const void*, uint32_t)>& put, Kerning* out,
                   const std::function<bool(uint32_t, uint32_t)>& progress, uint8_t effort, const std::function<size_t()>& room);
  TtfSwap swapOf(const std::vector<uint16_t>& lookups);  // their one-to-one substitutions
  uint32_t subtableCount(uint32_t table, uint16_t lookup, uint32_t* list);
  Subtable subtable(bool gpos, uint32_t lookupAt, uint32_t index);
  int32_t coverage(uint32_t at, uint16_t glyph);
  uint16_t classOf(uint32_t at, uint16_t glyph);
  // Sets the bits of the glyphs with a pair rule. `bits`: 8 KB.
  void markPairs(uint32_t at, uint32_t valueBytes, uint8_t* bits);
  TtfPages& t_;
  uint32_t gsub_ = 0, gpos_ = 0, kern_ = 0;
  TtfChanges<TtfPages> changes_;
  // The changes of a variable font that were read last, by the place of their
  // table: many pairs share one.
  struct Change {
    uint32_t at = 0;
    int32_t value = 0;
  };
  static constexpr uint32_t kChanges = 1024;
  std::unique_ptr<Change[]> known_;
  // The value at `at`, with its change in the table at `device` + the number there.
  int16_t value(uint32_t at, uint32_t record, uint32_t deviceAt, uint32_t base);
};

}  // namespace xo
