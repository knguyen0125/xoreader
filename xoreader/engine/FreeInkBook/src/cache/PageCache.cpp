// FreeInkBook — serialized page records: layout once, render many.

#include "cache/PageCache.h"

#include <stdio.h>
#include <string.h>

namespace freeink {
namespace book {

namespace {

constexpr uint16_t kFormatVersion = 7;  // v3: link records + anchor table; v5: anchor blocks between the pages; v6: source positions; v7: kinds of letters
// The first entry of the anchor table when there are blocks: this, then the offset of the last block.
constexpr uint32_t kAnchorBlocks = 0xFFFFFFFFu;
constexpr uint32_t kHeaderSize = 12;
constexpr uint32_t kFooterSize = 32;  // v3: + anchors + totalChars; v7: + kinds and their fonts
// Partial (suspended-build) footer: the final footer's five u32 fields plus
// bytesConsumed + bytesTotal, sealed with "FIBx" instead of "FIBX". Old
// readers see a magic mismatch and treat the file as Stale — safe.
constexpr uint32_t kPartialFooterSize = 40;
constexpr uint32_t kMaxBlobSize = 128 * 1024;  // sanity bound on one page

void putU16(uint8_t* p, uint16_t v) {
  p[0] = static_cast<uint8_t>(v);
  p[1] = static_cast<uint8_t>(v >> 8);
}

void putU32(uint8_t* p, uint32_t v) {
  p[0] = static_cast<uint8_t>(v);
  p[1] = static_cast<uint8_t>(v >> 8);
  p[2] = static_cast<uint8_t>(v >> 16);
  p[3] = static_cast<uint8_t>(v >> 24);
}

uint16_t getU16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }

uint32_t getU32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}

// CacheStorage::readAt may return short (SD adapters often pass one
// FsFile::read through); loop to the exact count.
bool readFully(CacheStorage& storage, const char* name, uint32_t off, void* dst, uint32_t len) {
  uint8_t* p = static_cast<uint8_t*>(dst);
  uint32_t got = 0;
  while (got < len) {
    const int32_t n = storage.readAt(name, off + got, p + got, len - got);
    if (n <= 0) return false;
    got += static_cast<uint32_t>(n);
  }
  return true;
}

uint32_t hashMix(uint32_t hash, uint32_t value) {
  hash ^= value;
  hash *= 16777619u;
  return hash;
}

}  // namespace

static BookStatus decodePageBlob(const uint8_t* blob, uint32_t blobLen, uint32_t pageIndex, Arena& scratch, Page* out);

// Bump when layout BEHAVIOR changes without a format change (ligatures,
// breaking rules, spacing math) — stale caches would otherwise render with
// mismatched widths after a firmware update.
// XOReader: 1000+ marks the XOReader engine; bump on every layout behavior change.
constexpr uint32_t kLayoutRevision = 1067;  // 1001: XOReader CSS cascade, insets, rules, margin carry; 1002: 1/16 px advances; 1003: text-transform, superscript raise; 1004: sup and sub at .75em; 1005: old-style and fraction figures; 1006: right insets, centered blocks, chapter-start top margin; 1007: % top margins; 1008: list markers, table columns; 1009: automatic column widths; 1010: measured column widths; 1011: small-cap widths; 1012: list indent on ol and ul; 1013: table borders; 1014: whole tables, repeated headers; 1015: whole rows; 1016: important declarations stored apart; 1017: built-in sheet from tables; 1018, 1019: none (rebuild caches for cold-layout tests); 1020: visibility, zero-width characters; 1021: missing-glyph boxes; 1022: table and image margins; 1023: image width, max-width, top margin; 1024: collapsed bottom margins; 1025: row fit from the last row; 1026: built-in sheet field order fixed; 1027: letter-spacing, % text-indent, negative margin-left; 1028: line-height, :not(), ^= $= *=; 1029: :has(); 1030: drop caps; 1031: source positions; 1032: pen in 1/16 px on a line; 1033: font file at most 10 % too large, drop caps of two lines; 1034: white-space, pre; 1035: page breaks; 1036: generated text, @media, line-through, borders, padding; 1037: images in lines, floats; 1038: even lines; 1039: all links of a paragraph; 1040: wide words in headings; 1041: smaller parts of long paragraphs; 1042: keys of CSS rules; 1043: headings, side margins; 1044: invisible signs; 1045: drop cap with its quote, equal compounds once; 1046: column widths; 1047: marks and tails of drop caps; 1048: paragraphs of more than 111 lines, spaces at line ends; 1049: wide list numbers; 1050: a heading at the end of a chapter, no empty pages, extreme CSS; 1051: vertical-align lengths, hyphens: none, quotes: none, blocks in the middle of a page, widths of blocks, negative margins and letter-spacing, border styles; 1052: hyphens by language, ruby; 1053: letters with separate marks; 1054: shaped Indic words; 1055: words of Thai, Lao, Khmer and Myanmar; 1056: initial, inherit and unset, paragraphs and quotes as in KOReader, least line height; 1057: kerning between elements; 1058: text from right to left; 1059: Arabic, pages with too many words; 1060, 1061: formulas, a sign for pictures that cannot be shown; 1062: longer generated texts, signs over formulas; 1063: lines of boxes at a page end, no pages with only spaces; 1064: backup fonts, Japanese and Chinese forms; 1065: places of joined lam and alef; 1066: marks beside words, spaces of Chinese punctuation; 1067: vertical lines
constexpr uint16_t kSameTarget = 0xFFFF;  // a link to the file of the link before it
                                          // (previously always 0, unlike TtfFont's own check)
                                          // (9: uniform per-paragraph line grid (CrossPoint parity),
                                          //  8: inline CSS sizes/margins + line box sizing,
                                          //  7: image dimension pre-scan,
                                          //  6: focus reading + non-ASCII hyphenation,
                                          //  5: Korean/CJ punct, 4: Arabic, 3: bidi, 2: ligatures)

uint32_t layoutRevision() { return kLayoutRevision; }

uint32_t layoutGenerationHash(const LayoutParams& params, uint32_t fontFingerprint) {
  uint32_t hash = 2166136261u;
  hash = hashMix(hash, kFormatVersion);
  hash = hashMix(hash, kLayoutRevision);
  hash = hashMix(hash, static_cast<uint16_t>(params.pageWidth));
  hash = hashMix(hash, static_cast<uint16_t>(params.pageHeight));
  hash = hashMix(hash, static_cast<uint16_t>(params.marginLeft));
  hash = hashMix(hash, static_cast<uint16_t>(params.marginRight));
  hash = hashMix(hash, static_cast<uint16_t>(params.marginTop));
  hash = hashMix(hash, static_cast<uint16_t>(params.marginBottom));
  hash = hashMix(hash, params.baseSizePx);
  hash = hashMix(hash, fontFingerprint);
  hash = hashMix(hash, static_cast<uint32_t>(params.defaultAlign));
  hash = hashMix(hash, static_cast<uint32_t>(params.lineSpacingPct) << 16 | params.paragraphSpacingPct);
  hash = hashMix(hash, params.embeddedStyles ? 1u : 0u);
  hash = hashMix(hash, params.focusReading ? 1u : 0u);
  hash = hashMix(hash, static_cast<uint32_t>(params.orphanLines) << 8 | params.widowLines);
  hash = hashMix(hash, params.stylesheet != nullptr ? params.stylesheet->contentHash : 0);
  hash = hashMix(hash, params.userStylesheet != nullptr ? params.userStylesheet->contentHash : 0);
  hash = hashMix(hash, params.repeatTableHeader ? 1u : 0u);
  hash = hashMix(hash, static_cast<uint32_t>(params.vertical));
  hash = hashMix(hash, (params.dropCaps ? 1u : 0u) | (params.smallCaps ? 2u : 0u) | (params.oldstyleFigures ? 4u : 0u) |
                           (params.ligatures ? 8u : 0u) | static_cast<uint32_t>(params.wordSpacingPct) << 8 |
                           static_cast<uint32_t>(static_cast<uint8_t>(params.trackingPct)) << 16 |
                           static_cast<uint32_t>(params.paragraphGapPct) << 24);
  hash = hashMix(hash, static_cast<uint16_t>(params.indentPct) | static_cast<uint32_t>(params.images) << 16);
  hash = hashMix(hash, params.hyphenator != nullptr && params.hyphenator->ready() ? 1u : 0u);
  for (const char* p = params.language; p != nullptr && *p != '\0'; ++p) {
    hash = hashMix(hash, static_cast<uint8_t>(*p));
  }
  return hash;
}

bool pageCacheName(uint16_t spineIndex, uint32_t generationHash, char* out, uint32_t outCap) {
  const int n = snprintf(out, outCap, "s%04u-%08x.fibp", spineIndex, generationHash);
  return n > 0 && static_cast<uint32_t>(n) < outCap;
}

// --- writer ------------------------------------------------------------------

bool PageCacheWriter::begin(CacheStorage& storage, const char* name, uint32_t generationHash, Arena& arena) {
  storage_ = &storage;
  name_ = name;
  pageCount_ = 0;
  writeOffset_ = 0;
  failed_ = false;
  open_ = false;

  arena_ = &arena;
  firstChunk_ = nullptr;
  curChunk_ = nullptr;
  freeChunk_ = nullptr;
  spilled_ = 0;
  anchorHashes_ = arena.allocArray<uint32_t>(kAnchorBlock);
  anchorChars_ = arena.allocArray<uint32_t>(kAnchorBlock);
  anchorBlockAt_ = 0;
  anchorCount_ = 0;
  buffer_ = static_cast<uint8_t*>(arena.alloc(kBufferSize, 1));
  buffered_ = 0;
  if (anchorHashes_ == nullptr || anchorChars_ == nullptr || buffer_ == nullptr) {
    failed_ = true;
    return false;
  }
  if (!storage.beginWrite(name)) {
    failed_ = true;
    return false;
  }
  open_ = true;

  uint8_t header[kHeaderSize];
  header[0] = 'F';
  header[1] = 'I';
  header[2] = 'B';
  header[3] = 'P';
  putU16(header + 4, kFormatVersion);
  putU16(header + 6, 0);
  putU32(header + 8, generationHash);
  return writeRaw(header, sizeof(header));
}

bool PageCacheWriter::writeRaw(const void* data, uint32_t len) {
  if (failed_ || !open_) return false;
  writeOffset_ += len;
  const uint8_t* p = static_cast<const uint8_t*>(data);
  while (len > 0) {
    const uint32_t n = len < kBufferSize - buffered_ ? len : kBufferSize - buffered_;
    memcpy(buffer_ + buffered_, p, n);
    buffered_ += n;
    p += n;
    len -= n;
    if (buffered_ == kBufferSize && !flush()) return false;
  }
  return true;
}

bool PageCacheWriter::flush() {
  if (buffered_ > 0 && !failed_ && !storage_->write(buffer_, buffered_)) failed_ = true;
  buffered_ = 0;
  return !failed_;
}

namespace {
uint32_t nextCodepoint(const char* text, uint32_t len, uint32_t& i) {
  const auto* u = reinterpret_cast<const uint8_t*>(text + i);
  const uint32_t left = len - i;
  uint32_t cp = u[0], n = 1;
  if (u[0] >= 0xF0 && left >= 4) {
    cp = (u[0] & 0x07u) << 18 | (u[1] & 0x3Fu) << 12 | (u[2] & 0x3Fu) << 6 | (u[3] & 0x3Fu);
    n = 4;
  } else if (u[0] >= 0xE0 && left >= 3) {
    cp = (u[0] & 0x0Fu) << 12 | (u[1] & 0x3Fu) << 6 | (u[2] & 0x3Fu);
    n = 3;
  } else if (u[0] >= 0xC0 && left >= 2) {
    cp = (u[0] & 0x1Fu) << 6 | (u[1] & 0x3Fu);
    n = 2;
  }
  i += n;
  return cp;
}
}  // namespace

// The kerning of a run: a count, then (skip, value) pairs for the
// codepoints that have kerning before them. 0xFFFF: not stored (no metrics,
// or a value that does not fit), the renderer asks the font.
bool PageCacheWriter::writeKerns(const PageTextRun& run) {
  uint8_t pairs[2 * 96];  // a run is mostly one word or one line
  for (int pass = 0; pass < 2; ++pass) {  // pass 1 only for a run with more pairs
    uint16_t count = 0;
    bool store = fine_ != nullptr;
    const auto put = [&](uint32_t skip, int32_t value) {
      const uint8_t pair[2] = {static_cast<uint8_t>(skip), static_cast<uint8_t>(static_cast<int8_t>(value))};
      if (pass == 1) writeRaw(pair, 2);
      else if (count < sizeof(pairs) / 2) memcpy(pairs + count * 2, pair, 2);
      ++count;
    };
    uint32_t prev = 0, skip = 0;
    for (uint32_t i = run.letterSpacingQ == kShapedRun ? run.len : 0; store && i < run.len;) {
      const uint32_t cp = nextCodepoint(run.text, run.len, i);
      const int32_t k = prev != 0 ? fine_->kerning16(prev, cp, run.sizePx, run.styleFlags) : 0;
      prev = cp;
      if (k == 0) {
        if (++skip == 255) {  // a pair with value 0 only carries the skip
          put(254, 0);
          skip = 0;
        }
      } else if (k < -128 || k > 127 || count >= 0xFFF0) {
        store = false;
      } else {
        put(skip, k);
        skip = 0;
      }
    }
    if (pass == 1) return !failed_;
    uint8_t head[2];
    putU16(head, store ? count : 0xFFFF);
    if (!writeRaw(head, 2)) return false;
    if (!store) return true;
    if (count <= sizeof(pairs) / 2) return writeRaw(pairs, count * 2u);
  }
  return true;
}

void PageCacheWriter::onAnchor(uint32_t idHash, uint32_t charStart) {
  if (failed_) return;
  // One entry stays free for the link to the blocks (writeIndexAndAnchors).
  if (anchorCount_ == kAnchorBlock - 1) {
    const uint32_t at = writeOffset_;
    uint8_t rec[8] = {};
    putU32(rec, anchorBlockAt_);
    writeRaw(rec, sizeof(rec));
    for (uint32_t a = 0; a < anchorCount_; ++a) {
      putU32(rec, anchorHashes_[a]);
      putU32(rec + 4, anchorChars_[a]);
      writeRaw(rec, sizeof(rec));
    }
    anchorBlockAt_ = at;
    anchorCount_ = 0;
  }
  anchorHashes_[anchorCount_] = idHash;
  anchorChars_[anchorCount_] = charStart;
  ++anchorCount_;
}

bool PageCacheWriter::onPage(const Page& page) {
  if (failed_) return false;
  if (pageCount_ >= kMaxPages) {
    failed_ = true;
    return false;
  }
  const uint32_t slot = pageCount_ % IndexChunk::kEntries;
  if (slot == 0) {  // current chunk full (or first page): grow the list
    IndexChunk* chunk = static_cast<IndexChunk*>(arena_->alloc(sizeof(IndexChunk), alignof(IndexChunk)));
    if (chunk == nullptr && spillOldestChunk()) {
      chunk = freeChunk_;
      freeChunk_ = nullptr;
    }
    if (chunk == nullptr) {
      failed_ = true;
      return false;
    }
    chunk->next = nullptr;
    if (curChunk_ != nullptr) {
      curChunk_->next = chunk;
    } else {
      firstChunk_ = chunk;
    }
    curChunk_ = chunk;
  }
  curChunk_->offsets[slot] = writeOffset_;
  curChunk_->charStarts[slot] = page.charStart;
  ++pageCount_;

  uint8_t head[10];
  putU32(head, page.firstChar);
  putU16(head + 4, static_cast<uint16_t>(page.runCount | (page.vertical ? 0x8000 : 0)));
  putU16(head + 6, page.imageCount);
  putU16(head + 8, page.linkCount);
  if (!writeRaw(head, sizeof(head))) return false;

  for (uint16_t r = 0; r < page.runCount; ++r) {
    const PageTextRun& run = page.runs[r];
    uint8_t rec[12];
    putU16(rec, static_cast<uint16_t>(run.x));
    putU16(rec + 2, static_cast<uint16_t>(run.baselineY));
    putU16(rec + 4, static_cast<uint16_t>((run.sizePx & 0x07FF) | (run.emphasis != 0 || run.combine ? 0x1000 : 0) | (run.startsLine ? 0x8000 : 0) | (run.lineGoesOn ? 0x4000 : 0) | (run.rtl ? 0x2000 : 0)));
    rec[6] = run.styleFlags;
    rec[7] = static_cast<uint8_t>(run.letterSpacingQ);  // XOReader (was a spare zero byte)
    putU16(rec + 8, run.len);
    putU16(rec + 10, run.place);
    if (!writeRaw(rec, sizeof(rec))) return false;
    const auto marks = static_cast<uint8_t>(run.emphasis | (run.combine ? 0x20 : 0));
    if (marks != 0 && !writeRaw(&marks, 1)) return false;
    if (!writeRaw(run.text, run.len)) return false;
    const auto* steps = reinterpret_cast<const uint8_t*>(run.text + run.len);
    const uint8_t none = 0;
    if (run.letterSpacingQ == kShapedRun) {
      if (!writeRaw(steps, 2u + steps[1]) || !writeKerns(run)) return false;
      continue;
    }
    if (run.place == PageTextRun::kNoPlace) steps = &none;
    if (!writeRaw(steps, 1u + steps[0] * 2u)) return false;
    if (!writeKerns(run)) return false;
  }
  for (uint16_t m = 0; m < page.imageCount; ++m) {
    const PageImage& img = page.images[m];
    const uint16_t hrefLen = static_cast<uint16_t>(strlen(img.href));
    uint8_t rec[10];
    putU16(rec, static_cast<uint16_t>(img.x));
    putU16(rec + 2, static_cast<uint16_t>(img.y));
    putU16(rec + 4, img.width);
    putU16(rec + 6, img.height);
    putU16(rec + 8, hrefLen);
    if (!writeRaw(rec, sizeof(rec))) return false;
    if (!writeRaw(img.href, hrefLen)) return false;
  }
  for (uint16_t l = 0; l < page.linkCount; ++l) {
    const PageLink& link = page.links[l];
    // A page of notes has many links to one file: its name is there once.
    const bool same = l > 0 && strcmp(link.target, page.links[l - 1].target) == 0;
    const uint16_t tLen = same ? kSameTarget : static_cast<uint16_t>(strlen(link.target));
    const uint16_t fLen = static_cast<uint16_t>(strlen(link.fragment));
    uint8_t rec[12];
    putU16(rec, static_cast<uint16_t>(link.x));
    putU16(rec + 2, static_cast<uint16_t>(link.y));
    putU16(rec + 4, link.width);
    putU16(rec + 6, link.height);
    putU16(rec + 8, tLen);
    putU16(rec + 10, fLen);
    if (!writeRaw(rec, sizeof(rec))) return false;
    if (!same && !writeRaw(link.target, tLen)) return false;
    if (!writeRaw(link.fragment, fLen)) return false;
  }
  return true;
}

bool PageCacheWriter::finish() {
  if (failed_ || !open_) {
    if (open_) {
      storage_->endWrite();
      storage_->remove(name_);
      open_ = false;
    }
    return false;
  }

  uint32_t indexOffset = 0;
  uint32_t anchorOffset = 0;
  uint32_t anchorCount = 0;
  writeIndexAndAnchors(&indexOffset, &anchorOffset, &anchorCount);
  uint8_t footer[kFooterSize];
  putU32(footer, indexOffset);
  putU32(footer + 4, pageCount_);
  putU32(footer + 8, anchorOffset);
  putU32(footer + 12, anchorCount);
  putU32(footer + 16, totalChars_);
  putU32(footer + 20, kinds_);
  putU32(footer + 24, kindsPrint_);
  footer[28] = 'F';
  footer[29] = 'I';
  footer[30] = 'B';
  footer[31] = 'X';
  writeRaw(footer, sizeof(footer));

  const bool committed = flush() && storage_->endWrite();
  open_ = false;
  if (!committed) {
    storage_->remove(name_);
    failed_ = true;
  }
  return !failed_;
}

bool PageCacheWriter::writeIndexAndAnchors(uint32_t* indexOffsetOut, uint32_t* anchorOffsetOut,
                                           uint32_t* anchorCountOut) {
  *indexOffsetOut = writeOffset_;
  for (uint32_t i = 0; i < pageCount_ && !failed_;) {
    uint8_t recs[256];  // a part of a chunk in the file, or one page
    const uint32_t number = i / IndexChunk::kEntries;
    uint32_t n = 1;
    if (number < spilled_) {
      n = sizeof(recs) / 8;  // divides kEntries
      if (storage_->readBackAt(spilledAt_[number] + i % IndexChunk::kEntries * 8, recs, n * 8) != static_cast<int32_t>(n * 8)) {
        failed_ = true;
        break;
      }
    } else {
      uint32_t offset = 0, start = 0;
      if (!entry(i, &offset, &start)) {
        failed_ = true;
        break;
      }
      putU32(recs, offset);
      putU32(recs + 4, start);
    }
    writeRaw(recs, n * 8);
    i += n;
  }
  *anchorOffsetOut = writeOffset_;
  *anchorCountOut = anchorCount_;
  if (anchorBlockAt_ != 0) {  // the link goes first
    uint8_t rec[8];
    putU32(rec, kAnchorBlocks);
    putU32(rec + 4, anchorBlockAt_);
    writeRaw(rec, sizeof(rec));
    ++*anchorCountOut;
  }
  for (uint32_t a = 0; a < anchorCount_ && !failed_; ++a) {
    uint8_t rec[8];
    putU32(rec, anchorHashes_[a]);
    putU32(rec + 4, anchorChars_[a]);
    writeRaw(rec, sizeof(rec));
  }
  return !failed_;
}

bool PageCacheWriter::writePartialEnd(uint32_t bytesConsumed, uint32_t bytesTotal) {
  uint32_t indexOffset = 0;
  uint32_t anchorOffset = 0;
  uint32_t anchorCount = 0;
  writeIndexAndAnchors(&indexOffset, &anchorOffset, &anchorCount);
  uint8_t footer[kPartialFooterSize];
  putU32(footer, indexOffset);
  putU32(footer + 4, pageCount_);
  putU32(footer + 8, anchorOffset);
  putU32(footer + 12, anchorCount);
  putU32(footer + 16, totalChars_);
  putU32(footer + 20, kinds_);
  putU32(footer + 24, kindsPrint_);
  putU32(footer + 28, bytesConsumed);
  putU32(footer + 32, bytesTotal);
  footer[36] = 'F';
  footer[37] = 'I';
  footer[38] = 'B';
  footer[39] = 'x';
  writeRaw(footer, sizeof(footer));

  return !failed_;
}

bool PageCacheWriter::checkpoint(uint32_t bytesConsumed, uint32_t bytesTotal, uint32_t* fileSize) {
  if (failed_ || !open_) return false;
  resumeAt_ = writeOffset_;
  writePartialEnd(bytesConsumed, bytesTotal);
  *fileSize = writeOffset_;
  return flush();
}

bool PageCacheWriter::resume() {
  if (failed_ || !open_ || !storage_->rewindWrite(resumeAt_)) return false;
  writeOffset_ = resumeAt_;
  return true;
}

bool PageCacheWriter::suspend(uint32_t bytesConsumed, uint32_t bytesTotal) {
  if (failed_ || !open_) {
    if (open_) {
      storage_->endWrite();
      storage_->remove(name_);
      open_ = false;
    }
    return false;
  }

  writePartialEnd(bytesConsumed, bytesTotal);
  const bool committed = flush() && storage_->endWrite();
  open_ = false;
  if (!committed) {
    storage_->remove(name_);
    failed_ = true;
  }
  return !failed_;
}

bool PageCacheWriter::entry(uint32_t pageIndex, uint32_t* offset, uint32_t* charStart) const {
  if (pageIndex >= pageCount_) return false;
  const uint32_t slot = pageIndex % IndexChunk::kEntries;
  uint32_t number = pageIndex / IndexChunk::kEntries;
  if (number < spilled_) {
    uint8_t rec[8];
    if (storage_->readBackAt(spilledAt_[number] + slot * sizeof(rec), rec, sizeof(rec)) != static_cast<int32_t>(sizeof(rec))) {
      return false;
    }
    *offset = getU32(rec);
    *charStart = getU32(rec + 4);
    return true;
  }
  const IndexChunk* chunk = firstChunk_;
  for (number -= spilled_; number > 0 && chunk != nullptr; --number) chunk = chunk->next;
  if (chunk == nullptr) return false;
  *offset = chunk->offsets[slot];
  *charStart = chunk->charStarts[slot];
  return true;
}

bool PageCacheWriter::spillOldestChunk() {
  if (firstChunk_ == nullptr || spilled_ >= kMaxSpilled) return false;
  IndexChunk* chunk = firstChunk_;
  spilledAt_[spilled_] = writeOffset_;
  for (uint32_t i = 0; i < IndexChunk::kEntries; ++i) {
    uint8_t rec[8];
    putU32(rec, chunk->offsets[i]);
    putU32(rec + 4, chunk->charStarts[i]);
    if (!writeRaw(rec, sizeof(rec))) return false;
  }
  if (!flush()) return false;  // entry() reads it from the file
  ++spilled_;
  firstChunk_ = chunk->next;
  if (curChunk_ == chunk) curChunk_ = nullptr;
  chunk->next = freeChunk_;
  freeChunk_ = chunk;
  return true;
}

uint32_t PageCacheWriter::charStart(uint32_t pageIndex) const {
  uint32_t offset = 0, start = 0;
  return entry(pageIndex, &offset, &start) ? start : 0;
}

uint32_t PageCacheWriter::pageForChar(uint32_t charOffset) const {
  if (pageCount_ == 0) return 0;
  // Last page whose charStart <= charOffset.
  uint32_t lo = 0;
  uint32_t hi = pageCount_ - 1;
  while (lo < hi) {
    const uint32_t mid = lo + (hi - lo + 1) / 2;
    if (charStart(mid) <= charOffset) {
      lo = mid;
    } else {
      hi = mid - 1;
    }
  }
  return lo;
}

bool PageCacheWriter::charForAnchor(uint32_t idHash, uint32_t* charOut) const {
  for (uint32_t a = 0; a < anchorCount_; ++a) {
    if (anchorHashes_[a] == idHash) {
      *charOut = anchorChars_[a];
      return true;
    }
  }
  return false;
}

BookStatus PageCacheWriter::readPage(uint32_t pageIndex, Arena& scratch, Page* out) {
  if (!open_ || failed_) return BookStatus::NotFound;
  if (pageIndex >= pageCount_) return BookStatus::NotFound;
  uint32_t blobOffset = 0, blobEnd = writeOffset_, start = 0;
  if (!entry(pageIndex, &blobOffset, &start)) return BookStatus::NotFound;
  uint32_t nextStart = 0;
  if (pageIndex + 1 < pageCount_ && !entry(pageIndex + 1, &blobEnd, &nextStart)) return BookStatus::NotFound;
  if (blobEnd <= blobOffset || blobEnd - blobOffset > kMaxBlobSize) return BookStatus::Stale;
  const uint32_t blobLen = blobEnd - blobOffset;

  if (!flush()) return BookStatus::IoError;
  uint8_t* blob = static_cast<uint8_t*>(scratch.alloc(blobLen, 4));
  if (blob == nullptr) return BookStatus::OutOfMemory;
  uint32_t got = 0;
  while (got < blobLen) {
    const int32_t n = storage_->readBackAt(blobOffset + got, blob + got, blobLen - got);
    if (n <= 0) return BookStatus::IoError;  // readBackAt unsupported or short
    got += static_cast<uint32_t>(n);
  }
  const BookStatus status = decodePageBlob(blob, blobLen, pageIndex, scratch, out);
  out->charStart = start;
  return status;
}

// --- reader ------------------------------------------------------------------

BookStatus PageCacheReader::open(CacheStorage& storage, const char* name, uint32_t expectedHash, Arena& arena,
                                 bool lazy) {
  storage_ = &storage;
  lazy_ = false;
  offsets_ = charStarts_ = anchorHashes_ = anchorChars_ = nullptr;
  // Own a copy: readPage() runs long after open(), and a borrowed stack
  // buffer dangling here reads the wrong file (structurally-valid index,
  // garbage blobs → Stale on every page).
  name_ = arena.strdup(name);
  pageCount_ = 0;
  if (name_ == nullptr) return BookStatus::OutOfMemory;

  const int64_t size = storage.fileSize(name);
  if (size < static_cast<int64_t>(kHeaderSize + kFooterSize)) return BookStatus::NotFound;

  uint8_t header[kHeaderSize];
  if (!readFully(storage, name, 0, header, sizeof(header))) {
    return BookStatus::IoError;
  }
  if (memcmp(header, "FIBP", 4) != 0) return BookStatus::Stale;
  if (getU16(header + 4) != kFormatVersion) return BookStatus::Stale;
  if (getU32(header + 8) != expectedHash) return BookStatus::Stale;

  // The trailing magic tells final ("FIBX", 32-byte footer) from partial
  // ("FIBx", 40-byte footer with build-progress fields) — see
  // PageCacheWriter::suspend(). A torn write matches neither: Stale.
  uint8_t magic[4];
  if (!readFully(storage, name, static_cast<uint32_t>(size) - 4, magic, sizeof(magic))) {
    return BookStatus::IoError;
  }
  isPartial_ = memcmp(magic, "FIBx", 4) == 0;
  buildBytesConsumed_ = 0;
  buildBytesTotal_ = 0;
  if (!isPartial_ && memcmp(magic, "FIBX", 4) != 0) return BookStatus::Stale;  // torn write
  const uint32_t footerSize = isPartial_ ? kPartialFooterSize : kFooterSize;
  if (size < static_cast<int64_t>(kHeaderSize + footerSize)) return BookStatus::Stale;

  uint8_t footer[kPartialFooterSize];
  if (!readFully(storage, name, static_cast<uint32_t>(size) - footerSize, footer, footerSize)) {
    return BookStatus::IoError;
  }
  indexOffset_ = getU32(footer);
  const uint32_t pageCount = getU32(footer + 4);
  const uint32_t anchorOffset = getU32(footer + 8);
  const uint32_t anchorCount = getU32(footer + 12);
  totalChars_ = getU32(footer + 16);
  kinds_ = getU32(footer + 20);
  kindsPrint_ = getU32(footer + 24);
  if (isPartial_) {
    buildBytesConsumed_ = getU32(footer + 28);
    buildBytesTotal_ = getU32(footer + 32);
  }
  if (indexOffset_ < kHeaderSize ||
      static_cast<int64_t>(anchorOffset) + static_cast<int64_t>(anchorCount) * 8 + footerSize != size ||
      static_cast<int64_t>(indexOffset_) + static_cast<int64_t>(pageCount) * 8 != static_cast<int64_t>(anchorOffset)) {
    return BookStatus::Stale;
  }

  if (lazy) {
    lazy_ = true;
    anchorOffset_ = anchorOffset;
    anchorCount_ = anchorCount;
    pageCount_ = pageCount;
    return BookStatus::Ok;
  }
  offsets_ = arena.allocArray<uint32_t>(pageCount);
  charStarts_ = arena.allocArray<uint32_t>(pageCount);
  if ((offsets_ == nullptr || charStarts_ == nullptr) && pageCount != 0) {
    return BookStatus::OutOfMemory;
  }
  for (uint32_t i = 0; i < pageCount; ++i) {
    uint8_t rec[8];
    if (!readFully(storage, name, indexOffset_ + i * 8, rec, sizeof(rec))) {
      return BookStatus::IoError;
    }
    offsets_[i] = getU32(rec);
    charStarts_[i] = getU32(rec + 4);
  }
  anchorHashes_ = arena.allocArray<uint32_t>(anchorCount);
  anchorChars_ = arena.allocArray<uint32_t>(anchorCount);
  if ((anchorHashes_ == nullptr || anchorChars_ == nullptr) && anchorCount != 0) {
    return BookStatus::OutOfMemory;
  }
  for (uint32_t a = 0; a < anchorCount; ++a) {
    uint8_t rec[8];
    if (!readFully(storage, name, anchorOffset + a * 8, rec, sizeof(rec))) {
      return BookStatus::IoError;
    }
    anchorHashes_[a] = getU32(rec);
    anchorChars_[a] = getU32(rec + 4);
  }
  anchorCount_ = anchorCount;
  pageCount_ = pageCount;
  return BookStatus::Ok;
}

bool PageCacheReader::record(uint32_t i, uint32_t* offset, uint32_t* charStart) const {
  if (!lazy_) {
    *offset = offsets_[i];
    *charStart = charStarts_[i];
    return true;
  }
  uint8_t rec[8];
  if (!readFully(*storage_, name_, indexOffset_ + i * 8, rec, sizeof(rec))) return false;
  *offset = getU32(rec);
  *charStart = getU32(rec + 4);
  return true;
}

uint32_t PageCacheReader::charStart(uint32_t pageIndex) const {
  uint32_t offset = 0, start = 0;
  return pageIndex < pageCount_ && record(pageIndex, &offset, &start) ? start : 0;
}

// Looks for an id in `count` entries at `offset`. *before: the offset of the
// last anchor block, when the entries start with the link to it.
bool PageCacheReader::anchorIn(uint32_t offset, uint32_t count, uint32_t idHash, uint32_t* charOut,
                               uint32_t* before) const {
  uint8_t recs[256];
  for (uint32_t a = 0; a < count;) {
    const uint32_t n = count - a < sizeof(recs) / 8 ? count - a : static_cast<uint32_t>(sizeof(recs) / 8);
    if (!readFully(*storage_, name_, offset + a * 8, recs, n * 8)) return false;
    for (uint32_t k = 0; k < n; ++k) {
      const uint32_t hash = getU32(recs + k * 8), value = getU32(recs + k * 8 + 4);
      if (a + k == 0 && hash == kAnchorBlocks && before != nullptr) {
        *before = value;
      } else if (hash == idHash) {
        *charOut = value;
        return true;
      }
    }
    a += n;
  }
  return false;
}

bool PageCacheReader::charForAnchor(uint32_t idHash, uint32_t* charOut) const {
  uint32_t block = 0;
  if (lazy_) {
    if (anchorIn(anchorOffset_, anchorCount_, idHash, charOut, &block)) return true;
  } else {
    for (uint32_t a = 0; a < anchorCount_; ++a) {
      if (a == 0 && anchorHashes_[a] == kAnchorBlocks) {
        block = anchorChars_[a];
      } else if (anchorHashes_[a] == idHash) {
        *charOut = anchorChars_[a];
        return true;
      }
    }
  }
  while (block != 0) {
    uint8_t before[4];
    if (!readFully(*storage_, name_, block, before, sizeof(before))) return false;
    if (anchorIn(block + 8, PageCacheWriter::kAnchorBlock - 1, idHash, charOut, nullptr)) return true;
    const uint32_t next = getU32(before);
    if (next >= block) return false;  // a damaged file: blocks go back
    block = next;
  }
  return false;
}

uint32_t PageCacheReader::pageForChar(uint32_t charOffset) const {
  if (pageCount_ == 0) return 0;
  // Last page whose charStart <= charOffset.
  uint32_t lo = 0;
  uint32_t hi = pageCount_ - 1;
  while (lo < hi) {
    const uint32_t mid = lo + (hi - lo + 1) / 2;
    if (charStart(mid) <= charOffset) {
      lo = mid;
    } else {
      hi = mid - 1;
    }
  }
  return lo;
}

BookStatus PageCacheReader::readPage(uint32_t pageIndex, Arena& scratch, Page* out) {
  if (pageIndex >= pageCount_) return BookStatus::NotFound;
  uint32_t blobOffset = 0, blobEnd = indexOffset_, start = 0;
  if (!record(pageIndex, &blobOffset, &start)) return BookStatus::IoError;
  uint32_t nextStart = 0;
  if (pageIndex + 1 < pageCount_ && !record(pageIndex + 1, &blobEnd, &nextStart)) return BookStatus::IoError;
  if (blobEnd <= blobOffset || blobEnd - blobOffset > kMaxBlobSize) return BookStatus::Stale;
  const uint32_t blobLen = blobEnd - blobOffset;

  uint8_t* blob = static_cast<uint8_t*>(scratch.alloc(blobLen, 4));
  if (blob == nullptr) return BookStatus::OutOfMemory;
  if (!readFully(*storage_, name_, blobOffset, blob, blobLen)) {
    return BookStatus::IoError;
  }
  const BookStatus status = decodePageBlob(blob, blobLen, pageIndex, scratch, out);
  out->charStart = start;
  return status;
}

// Decodes one serialized page blob into a Page whose records/strings live in
// `scratch`. Shared by PageCacheReader::readPage (final files) and
// PageCacheWriter::readPage (mid-build read-back of the open write stream).
static BookStatus decodePageBlob(const uint8_t* blob, uint32_t blobLen, uint32_t pageIndex, Arena& scratch, Page* out) {
  if (blobLen < 10) return BookStatus::Stale;
  const uint32_t firstChar = getU32(blob);
  const bool vertical = (blob[5] & 0x80) != 0;
  const uint16_t runCount = getU16(blob + 4) & 0x7FFF;
  const uint16_t imageCount = getU16(blob + 6);
  const uint16_t linkCount = getU16(blob + 8);
  PageTextRun* runs = scratch.allocArray<PageTextRun>(runCount);
  if (runs == nullptr && runCount != 0) return BookStatus::OutOfMemory;
  PageImage* images = scratch.allocArray<PageImage>(imageCount);
  if (images == nullptr && imageCount != 0) return BookStatus::OutOfMemory;

  uint32_t pos = 10;
  for (uint16_t r = 0; r < runCount; ++r) {
    if (pos + 12 > blobLen) return BookStatus::Stale;
    PageTextRun& run = runs[r];
    run.x = static_cast<int16_t>(getU16(blob + pos));
    run.baselineY = static_cast<int16_t>(getU16(blob + pos + 2));
    run.sizePx = getU16(blob + pos + 4) & 0x07FF;
    const bool marks = (blob[pos + 5] & 0x10) != 0;
    run.rtl = (blob[pos + 5] & 0x20) != 0;
    run.lineGoesOn = (blob[pos + 5] & 0x40) != 0;
    run.startsLine = (blob[pos + 5] & 0x80) != 0;
    run.styleFlags = blob[pos + 6];
    run.letterSpacingQ = static_cast<int8_t>(blob[pos + 7]);
    run.len = getU16(blob + pos + 8);
    run.place = getU16(blob + pos + 10);
    pos += 12;
    if (pos + run.len + (marks ? 1u : 0u) > blobLen) return BookStatus::Stale;
    const uint8_t extra = marks ? blob[pos++] : 0;
    run.emphasis = extra & 31;
    run.combine = (extra & 0x20) != 0;
    run.text = reinterpret_cast<const char*>(blob + pos);  // in-place, no copy
    pos += run.len;
    if (run.letterSpacingQ == kShapedRun) {
      if (pos + 2 > blobLen || pos + 2 + blob[pos + 1] > blobLen) return BookStatus::Stale;
      pos += 2 + blob[pos + 1];
    } else {
      if (pos + 1 > blobLen || pos + 1 + blob[pos] * 2u > blobLen) return BookStatus::Stale;
      pos += 1 + blob[pos] * 2u;
    }
    if (pos + 2 > blobLen) return BookStatus::Stale;
    const uint16_t kernCount = getU16(blob + pos);
    pos += 2;
    run.kerns = nullptr;
    run.kernCount = 0;
    if (kernCount != 0xFFFF) {
      if (pos + kernCount * 2u > blobLen) return BookStatus::Stale;
      run.kerns = blob + pos;
      run.kernCount = kernCount;
      pos += kernCount * 2u;
    }
  }
  for (uint16_t m = 0; m < imageCount; ++m) {
    if (pos + 10 > blobLen) return BookStatus::Stale;
    PageImage& img = images[m];
    img.x = static_cast<int16_t>(getU16(blob + pos));
    img.y = static_cast<int16_t>(getU16(blob + pos + 2));
    img.width = getU16(blob + pos + 4);
    img.height = getU16(blob + pos + 6);
    const uint16_t hrefLen = getU16(blob + pos + 8);
    pos += 10;
    if (pos + hrefLen + 1 > blobLen + 1 || pos + hrefLen > blobLen) return BookStatus::Stale;
    // NUL-terminate in place: hrefs are stored back to back, so borrow one
    // byte of the following record via a scratch copy instead.
    char* href = static_cast<char*>(scratch.alloc(hrefLen + 1, 1));
    if (href == nullptr) return BookStatus::OutOfMemory;
    memcpy(href, blob + pos, hrefLen);
    href[hrefLen] = '\0';
    img.href = href;
    pos += hrefLen;
  }

  PageLink* links = scratch.allocArray<PageLink>(linkCount);
  if (links == nullptr && linkCount != 0) return BookStatus::OutOfMemory;
  for (uint16_t l = 0; l < linkCount; ++l) {
    if (pos + 12 > blobLen) return BookStatus::Stale;
    PageLink& link = links[l];
    link.x = static_cast<int16_t>(getU16(blob + pos));
    link.y = static_cast<int16_t>(getU16(blob + pos + 2));
    link.width = getU16(blob + pos + 4);
    link.height = getU16(blob + pos + 6);
    const bool same = l > 0 && getU16(blob + pos + 8) == kSameTarget;
    const uint16_t tLen = same ? 0 : getU16(blob + pos + 8);
    const uint16_t fLen = getU16(blob + pos + 10);
    pos += 12;
    if (pos + tLen + fLen > blobLen) return BookStatus::Stale;
    char* t = same ? const_cast<char*>(links[l - 1].target) : static_cast<char*>(scratch.alloc(tLen + 1u, 1));
    char* f = static_cast<char*>(scratch.alloc(fLen + 1u, 1));
    if (t == nullptr || f == nullptr) return BookStatus::OutOfMemory;
    if (!same) {
      memcpy(t, blob + pos, tLen);
      t[tLen] = 0;
    }
    memcpy(f, blob + pos + tLen, fLen);
    f[fLen] = 0;
    link.target = t;
    link.fragment = f;
    pos += tLen + fLen;
  }

  out->vertical = vertical;
  out->runs = runs;
  out->runCount = runCount;
  out->images = images;
  out->imageCount = imageCount;
  out->links = links;
  out->linkCount = linkCount;
  out->pageIndex = pageIndex;
  out->firstChar = firstChar;
  return BookStatus::Ok;
}

}  // namespace book
}  // namespace freeink
