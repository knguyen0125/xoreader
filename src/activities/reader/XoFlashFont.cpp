#include "XoFlashFont.h"

#if XO_ENGINE

#include <EpdFontFamily.h>
#include <FontDecompressor.h>
#include <text/CaseMap.h>
#include <text/SmallCapsBlock.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <string>

#include "XoNotoExtra.h"
#include "fontIds.h"

namespace {

// One size, four styles. The places of the parts are the ones of a .cpfont
// (CpFamily::Style in xoreader/engine/font/CpFont.cpp): ranges of characters,
// glyph records, kerning classes (left, right), kerning values, ligatures,
// images. Each style starts at its own 16 MB, and each image has the same
// space (`stride_`), so that its place gives its glyph. The small capitals and
// figures (XoNotoExtra.h) come after the glyphs of CrossPoint's font. A small
// capital has the kerning classes of its capital.
class FlashFontFile final : public xo::FontFileSource {
 public:
  FlashFontFile(const EpdFontFamily& family, const uint8_t size, std::shared_ptr<FontDecompressor> images)
      : images_(std::move(images)) {
    memcpy(head_, "CPFONT\0\0", 8);
    head_[8] = 4;  // version
    head_[10] = 0x02 | 0x04;  // small capitals, figures
    for (uint8_t s = 0; s < 4; ++s) {
      const EpdFontData* d = family.getData(static_cast<EpdFontFamily::Style>(s));
      Part& p = parts_[s];
      p.data = d;
      for (uint32_t k = 0; k < d->intervalCount; ++k) {
        const auto& range = d->intervals[k];
        p.glyphs = std::max(p.glyphs, range.offset + range.last - range.first + 1);
        if (range.first < kExtraFrom) p.rangesBefore = k + 1;
      }
      p.own = p.glyphs;
      p.glyphs += xoNotoExtra::kGlyphs;
      const xoNotoExtra::Part& extra = xoNotoExtra::kParts[size][s];
      p.extra.bitmap = extra.images;
      p.extra.builtinGlyphs = extra.glyphs;
      p.extra.is2Bit = true;
      p.extra.groups = extra.groups;
      p.extra.groupCount = extra.groupCount;
      while (p.leftBefore < d->kernLeftEntryCount && d->kernLeftCodepoints[p.leftBefore] < kExtraFrom) ++p.leftBefore;
      while (p.rightBefore < d->kernRightEntryCount && d->kernRightCodepoints[p.rightBefore] < kExtraFrom) ++p.rightBefore;
      EpdGlyph g;
      for (uint32_t k = 0; k < p.glyphs; ++k) stride_ = std::max<uint32_t>(stride_, p.glyph(k, g).dataLength);
      p.at[0] = 0;
      p.at[1] = p.at[0] + (d->intervalCount + kExtraRanges) * 12;
      p.at[2] = p.at[1] + p.glyphs * 16;
      p.at[3] = p.at[2] + (d->kernLeftEntryCount + kCapitals) * 3u;
      p.at[4] = p.at[3] + (d->kernRightEntryCount + kCapitals) * 3u;
      p.at[5] = p.at[4] + static_cast<uint32_t>(d->kernLeftClassCount) * d->kernRightClassCount;
      p.at[6] = p.at[5] + d->ligaturePairCount * 8;

      uint8_t* t = head_ + 32 + s * 32;
      t[0] = s;
      put32(t + 4, d->intervalCount + kExtraRanges);
      put32(t + 8, p.glyphs);
      t[12] = d->advanceY;
      put16(t + 13, static_cast<uint16_t>(d->ascender));
      put16(t + 15, static_cast<uint16_t>(d->descender));
      put16(t + 17, static_cast<uint16_t>(d->kernLeftEntryCount + kCapitals));
      put16(t + 19, static_cast<uint16_t>(d->kernRightEntryCount + kCapitals));
      t[21] = d->kernLeftClassCount;
      t[22] = d->kernRightClassCount;
      t[23] = static_cast<uint8_t>(d->ligaturePairCount);
      put32(t + 24, (s + 1u) << kStyleShift);
      // Another firmware can have other glyphs: another font for the page files.
      for (uint32_t k = 0; k < p.glyphs; ++k) {
        const EpdGlyph& glyph = p.glyph(k, g);
        size_ = (size_ ^ (glyph.advanceX | static_cast<uint32_t>(glyph.dataLength) << 16)) * 16777619u;
      }
    }
    head_[12] = 4;  // styles
  }

  uint32_t size() const override { return size_; }
  void release() override { images_->clearCache(); }

  int32_t readAt(const uint32_t offset, void* dst, const uint32_t len) override {
    auto* out = static_cast<uint8_t*>(dst);
    if (offset < sizeof(head_)) {
      if (len > sizeof(head_) - offset) return -1;
      memcpy(out, head_ + offset, len);
      return static_cast<int32_t>(len);
    }
    const uint32_t style = (offset >> kStyleShift) - 1;
    if (style > 3) return -1;
    const Part& p = parts_[style];
    const uint32_t from = offset & ((1u << kStyleShift) - 1);
    for (uint32_t done = 0; done < len;) {
      const uint32_t n = part(p, from + done, out + done, len - done);
      if (n == 0) return -1;
      done += n;
    }
    return static_cast<int32_t>(len);
  }

 private:
  static constexpr uint32_t kStyleShift = 24;
  static constexpr uint32_t kExtraFrom = smallCapsBlock::PUA_BASE;  // CrossPoint's font has only U+FB00... after it
  static constexpr uint32_t kExtraRanges = sizeof(xoNotoExtra::kRanges) / sizeof(xoNotoExtra::kRanges[0]);
  static constexpr uint32_t kFigures = 30;
  static constexpr uint32_t kCapitals = xoNotoExtra::kGlyphs - kFigures;
  struct Part {
    const EpdFontData* data = nullptr;
    EpdFontData extra = {};
    uint32_t glyphs = 0, own = 0;  // all; the ones of `data`
    uint32_t rangesBefore = 0;     // of `data`, before the ones of `extra`
    uint16_t leftBefore = 0, rightBefore = 0;  // the same for the kerning classes
    uint32_t at[7] = {};
    const EpdGlyph& glyph(uint32_t index, EpdGlyph& scratch) const {
      return index < own ? data->glyphAt(index, scratch) : extra.glyphAt(index - own, scratch);
    }
  };

  static uint8_t classOf(const uint16_t* codepoints, const uint8_t* ids, uint32_t count, uint32_t cp) {
    const uint16_t* at = std::lower_bound(codepoints, codepoints + count, cp);
    return at != codepoints + count && *at == cp ? ids[at - codepoints] : 0;
  }
  // The codepoint of small capital `k` of XoNotoExtra.h.
  static uint32_t capital(uint32_t k) {
    for (const EpdUnicodeInterval& r : xoNotoExtra::kRanges) {
      if (k <= r.offset + r.last - r.first) return r.first + k - r.offset;
    }
    return 0;
  }

  static void put16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v);
    p[1] = static_cast<uint8_t>(v >> 8);
  }
  static void put32(uint8_t* p, uint32_t v) {
    put16(p, static_cast<uint16_t>(v));
    put16(p + 2, static_cast<uint16_t>(v >> 16));
  }
  // Copies what fits of `item` (`itemLen` bytes) from byte `skip` on.
  static uint32_t copy(const void* item, uint32_t itemLen, uint32_t skip, uint8_t* out, uint32_t len) {
    const uint32_t n = std::min(itemLen - skip, len);
    memcpy(out, static_cast<const uint8_t*>(item) + skip, n);
    return n;
  }

  // The next bytes of a style, at most to the end of an item. 0: no such place.
  uint32_t part(const Part& p, const uint32_t at, uint8_t* out, const uint32_t len) {
    const EpdFontData& d = *p.data;
    if (at < p.at[1]) {
      const uint32_t k = at / 12;
      EpdUnicodeInterval range;
      if (k >= p.rangesBefore && k < p.rangesBefore + kExtraRanges) {
        range = xoNotoExtra::kRanges[k - p.rangesBefore];
        range.offset += p.own;
      } else {
        range = d.intervals[k < p.rangesBefore ? k : k - kExtraRanges];
      }
      return copy(&range, 12, at % 12, out, len);
    }
    if (at < p.at[2]) {
      const uint32_t index = (at - p.at[1]) / 16;
      EpdGlyph scratch;
      const EpdGlyph& g = p.glyph(index, scratch);
      uint8_t record[16] = {g.width, g.height};
      put16(record + 2, g.advanceX);
      put16(record + 4, static_cast<uint16_t>(g.left));
      put16(record + 6, static_cast<uint16_t>(g.top));
      put16(record + 8, g.dataLength);
      put32(record + 12, index * stride_);
      return copy(record, 16, (at - p.at[1]) % 16, out, len);
    }
    if (at < p.at[4]) {
      const bool left = at < p.at[3];
      const uint32_t in = at - p.at[left ? 2 : 3];
      const uint32_t before = left ? p.leftBefore : p.rightBefore;
      const uint16_t* codepoints = left ? d.kernLeftCodepoints : d.kernRightCodepoints;
      const uint8_t* ids = left ? d.kernLeftClassIds : d.kernRightClassIds;
      uint32_t k = in / 3, cp;
      uint8_t id;
      if (k >= before && k < before + kCapitals) {
        cp = capital(k - before);
        id = classOf(codepoints, ids, left ? d.kernLeftEntryCount : d.kernRightEntryCount,
                     freeink::book::caseMap::toUpper(smallCapsBlock::kLetters[cp - kExtraFrom]));
      } else {
        if (k >= before) k -= kCapitals;
        cp = codepoints[k];
        id = ids[k];
      }
      const uint8_t entry[3] = {static_cast<uint8_t>(cp), static_cast<uint8_t>(cp >> 8), id};
      return copy(entry, 3, in % 3, out, len);
    }
    if (at < p.at[5]) {
      // One row of the table of kerning values, from its pairs that are not zero.
      const uint32_t row = (at - p.at[4]) / d.kernRightClassCount, first = (at - p.at[4]) % d.kernRightClassCount;
      const uint32_t n = std::min<uint32_t>(d.kernRightClassCount - first, len);
      memset(out, 0, n);
      for (uint32_t k = d.kernRowOffsets[row]; k < d.kernRowOffsets[row + 1]; ++k) {
        const uint32_t column = d.kernSparseCols[k];
        if (column >= first && column < first + n) out[column - first] = static_cast<uint8_t>(d.kernSparseValues[k]);
      }
      return n;
    }
    if (at < p.at[6]) return copy(d.ligaturePairs, p.at[6] - p.at[5], at - p.at[5], out, len);
    const uint32_t index = (at - p.at[6]) / stride_, in = (at - p.at[6]) % stride_;
    if (index >= p.glyphs) return 0;
    EpdGlyph scratch;
    const EpdGlyph& g = p.glyph(index, scratch);
    if (in >= g.dataLength) {  // the space after an image: read with its neighbours
      const uint32_t n = std::min(stride_ - in, len);
      memset(out, 0, n);
      return n;
    }
    const uint8_t* image = index < p.own ? images_->getBitmap(&d, &g, index) : images_->getBitmap(&p.extra, &g, index - p.own);
    return image != nullptr ? copy(image, g.dataLength, in, out, len) : 0;
  }

  std::shared_ptr<FontDecompressor> images_;  // one group of images in memory for all sizes
  Part parts_[4];
  uint32_t stride_ = 1;
  uint32_t size_ = 2166136261u;
  uint8_t head_[32 + 4 * 32] = {};
};

}  // namespace

int addFlashFont(xo::CpFamily& family, const GfxRenderer& renderer) {
  auto images = std::make_shared<FontDecompressor>();
  if (!images->init()) return 0;
  constexpr struct {
    int id, pt;
  } kSizes[] = {{NOTOSANS_12_FONT_ID, 12}, {NOTOSANS_14_FONT_ID, 14}, {NOTOSANS_16_FONT_ID, 16}, {NOTOSANS_18_FONT_ID, 18}};
  int count = 0;
  uint8_t index = 0;
  for (const auto& size : kSizes) {
    const uint8_t k = index++;  // the same sizes as in XoNotoExtra.h
    const auto font = renderer.getFontMap().find(size.id);
    if (font == renderer.getFontMap().end()) continue;
    if (family.addFile("NotoSans_" + std::to_string(size.pt),
                       std::make_unique<FlashFontFile>(font->second, k, images))) {
      ++count;
    }
  }
  return count;
}

#endif  // XO_ENGINE
