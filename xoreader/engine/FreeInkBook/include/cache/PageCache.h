#pragma once

// FreeInk SDK — page cache for FreeInkBook (Phase 3).
//
// Layout runs once; pages are serialized to compact binary records in the
// application's cache storage. Turning a page is then one index lookup and
// one sequential read — no ZIP, no inflate, no XML, no layout. A cache file
// is keyed by a generation hash of everything that affects layout (page
// geometry, base font size, font identity, engine version); changing the
// font size simply produces a different generation, and the page anchors
// (chapter character offsets) carry the reading position across generations
// exactly.
//
// File format (little-endian, all fields packed):
//   header : 'F''I''B''P' u16 version u16 reserved u32 generationHash
//   blobs  : per page — u32 charStart, u16 runCount, u16 reserved, then runs
//            {i16 x, i16 baselineY, u16 sizePx, u8 flags, u8 reserved,
//             u16 textLen, bytes}
//   index  : per page — u32 blobOffset, u32 charStart
//   footer : u32 indexOffset, u32 pageCount, 'F''I''B''X'
// The index and footer live at the end so the writer streams blobs without
// knowing the page count up front.

#include <stdint.h>

#include "BookProfile.h"

#include "BookArena.h"
#include "BookStorage.h"
#include "BookTypes.h"
#include "layout/ChapterLayout.h"
#include "text/FineMetrics.h"

namespace freeink {
namespace book {

// Hash of everything that must invalidate cached layout when it changes.
// `fontFingerprint` identifies the font set (bump it when registered fonts
// change); the engine's layout version is mixed in automatically.
// XOReader: changes with each change of the layout or of the CSS parser.
uint32_t layoutRevision();
uint32_t layoutGenerationHash(const LayoutParams& params, uint32_t fontFingerprint);

// Builds "s<spineIndex>-<hash8>.fibp" into `out`. Returns false if it does
// not fit.
bool pageCacheName(uint16_t spineIndex, uint32_t generationHash, char* out, uint32_t outCap);

// PageSink that serializes every delivered page to cache storage. Feed it to
// ChapterLayout::layout(), then call finish(). On any storage failure the
// writer aborts the file (removes the partial) and reports failed().
class PageCacheWriter : public PageSink {
 public:
  // The index (8 bytes per page) accumulates in `arena` in chunks allocated
  // as pages arrive, until finish(). `arena` must stay valid throughout.
  bool begin(CacheStorage& storage, const char* name, uint32_t generationHash, Arena& arena);
  // XOReader: store each run's kerning in the file (call before the first page).
  void setMetrics(FineMetrics* fine) { fine_ = fine; }
  bool onPage(const Page& page) override;
  void onAnchor(uint32_t idHash, uint32_t charStart) override;
  bool finish();
  // Set before finish(): total extracted characters in the chapter — the
  // denominator for reading-percentage (kosync-style progress).
  void setTotalChars(uint32_t totalChars) { totalChars_ = totalChars; }
  // XOReader: the kinds of letters in the pages (text/LetterKinds.h), and a number
  // that changes with their fonts. Set before finish(), suspend() and checkpoint().
  void setKinds(uint32_t kinds, uint32_t print) {
    kinds_ = kinds;
    kindsPrint_ = print;
  }
  bool failed() const { return failed_; }
  uint32_t pageCount() const { return pageCount_; }

  // --- Mid-build access (incremental layout) -------------------------------
  // While a chapter is still building, the writer can serve the pages it has
  // already written: the index lives in its chunk list, and the blob bytes
  // come back through CacheStorage::readBackAt(). This is what lets the
  // reader UI show page N while layout continues past it.
  BookStatus readPage(uint32_t pageIndex, Arena& scratch, Page* out);
  uint32_t charStart(uint32_t pageIndex) const;
  // Last written page whose charStart <= charOffset (0 when none yet).
  uint32_t pageForChar(uint32_t charOffset) const;
  bool charForAnchor(uint32_t idHash, uint32_t* charOut) const;

  // Commits the build-so-far as a PARTIAL cache file: index + anchors + a
  // partial footer carrying `bytesConsumed`/`bytesTotal` (input-side build
  // progress, for estimated-total display) and the chars extracted so far.
  // PageCacheReader::open() accepts the partial (isPartial() true) so a
  // reopened book serves these pages instantly while a fresh background
  // build re-lays the rest. The writer is closed afterwards.
  bool suspend(uint32_t bytesConsumed, uint32_t bytesTotal);

  // XOReader: writes the end of a partial file, as suspend(), but keeps the
  // file open and the writer usable. `fileSize` is its size now: a reader can
  // open it through CacheStorage::readBackAt(). resume() cuts that end off
  // again and goes on with the next page.
  bool checkpoint(uint32_t bytesConsumed, uint32_t bytesTotal, uint32_t* fileSize);
  bool resume();

 private:
  // The page index accumulates as a chunk list allocated on demand, so a
  // typical 10-30 page chapter costs one ~1 KB chunk instead of the full
  // kMaxPages reservation (which on the small tier is 8 KB the host cannot
  // spare during a build). kMaxPages stays as the hard sanity cap only.
  struct IndexChunk {
    static constexpr uint32_t kEntries = 128;
    uint32_t offsets[kEntries];
    uint32_t charStarts[kEntries];
    IndexChunk* next;
  };

  bool writeRaw(const void* data, uint32_t len);
  // The index entry of a page, from RAM or from a chunk in the file.
  bool entry(uint32_t pageIndex, uint32_t* offset, uint32_t* charStart) const;
  // XOReader: when the arena is full, the oldest chunk goes into the page
  // file (between two pages, as the anchor blocks) and its memory holds the
  // next pages. An 8 KB block held 640 pages before, and a longer chapter
  // failed at its end. The records there are as in the final index.
  bool spillOldestChunk();
  // Streams the page index + anchor table; shared by finish() and suspend().
  bool writeIndexAndAnchors(uint32_t* indexOffsetOut, uint32_t* anchorOffsetOut, uint32_t* anchorCountOut);
  bool writePartialEnd(uint32_t bytesConsumed, uint32_t bytesTotal);
  uint32_t resumeAt_ = 0;

  // Profile-tiered like the layout capacities (BookProfile.h): the small
  // tier trades pathological single-spine books for a smaller anchor table.
#if FREEINK_BOOK_PROFILE == FREEINK_BOOK_PROFILE_SMALL
  // With the chunked index the cap costs nothing up front — the build arena
  // is the real limit (~8 B/page as chunks). Whole-novel single-spine files
  // exceed 1024 pages routinely (observed: 1174), so the cap matches the
  // standard tier and exists only as a runaway backstop.
  static constexpr uint32_t kMaxPages = 32768;  // of a chapter: a complete book of 6 MB in one file, 20 pt
#elif FREEINK_BOOK_PROFILE == FREEINK_BOOK_PROFILE_LARGE
  static constexpr uint32_t kMaxPages = 32768;  // of a chapter: a complete book of 6 MB in one file, 20 pt
#else
  static constexpr uint32_t kMaxPages = 32768;  // of a chapter: a complete book of 6 MB in one file, 20 pt
#endif

  // XOReader: the ids collected in RAM; when they are kAnchorBlock, they go to
  // the file between two pages (a block: the offset of the block before it,
  // 4 bytes 0, then the entries). So a chapter can have any number of ids.
 public:
  static constexpr uint32_t kAnchorBlock = 64;

 private:
  uint32_t anchorBlockAt_ = 0;  // the last block in the file, 0: none

  CacheStorage* storage_ = nullptr;
  const char* name_ = nullptr;
  FineMetrics* fine_ = nullptr;
  bool writeKerns(const PageTextRun& run);
  // XOReader: small records are collected here before they go to the storage
  // (a page has about 200).
  static constexpr uint32_t kBufferSize = 2048;
  uint8_t* buffer_ = nullptr;
  uint32_t buffered_ = 0;
  bool flush();
  Arena* arena_ = nullptr;  // chunk source; caller's build scratch
  IndexChunk* firstChunk_ = nullptr;
  IndexChunk* curChunk_ = nullptr;
  IndexChunk* freeChunk_ = nullptr;
  uint32_t* anchorHashes_ = nullptr;
  uint32_t* anchorChars_ = nullptr;
  uint32_t anchorCount_ = 0;
  uint32_t totalChars_ = 0;
  uint32_t kinds_ = 0, kindsPrint_ = 0;
  uint32_t pageCount_ = 0;
  uint32_t writeOffset_ = 0;
  static constexpr uint32_t kMaxSpilled = kMaxPages / IndexChunk::kEntries;
  uint32_t spilledAt_[kMaxSpilled] = {};
  uint32_t spilled_ = 0;  // chunks in the file; firstChunk_ is the one after them
  bool failed_ = false;
  bool open_ = false;
};

// Random access to a cached chapter. open() validates the generation hash;
// a mismatch returns BookStatus::Stale so the caller can rebuild.
class PageCacheReader {
 public:
  // Index data (8 bytes per page) and a copy of `name` are read into `arena`
  // and stay valid until that arena resets.
  // XOReader: lazy = true keeps no tables in `arena` (only the name): each
  // lookup reads its index records from the file. For long chapters in
  // little memory (CrossPoint on the X4: 4 KB index block).
  BookStatus open(CacheStorage& storage, const char* name, uint32_t expectedHash, Arena& arena,
                  bool lazy = false);

  // True when the file is a suspended partial build (see
  // PageCacheWriter::suspend): pageCount() is a watermark, not the chapter
  // total, and totalChars() covers only the built prefix. Callers serve
  // these pages immediately and rebuild the rest in the background.
  bool isPartial() const { return isPartial_; }
  // Input-side progress the partial was suspended at — the basis for an
  // estimated total page count (pageCount / consumed * total). 0 on final
  // caches.
  uint32_t buildBytesConsumed() const { return buildBytesConsumed_; }
  uint32_t buildBytesTotal() const { return buildBytesTotal_; }

  uint32_t pageCount() const { return pageCount_; }
  uint32_t charStart(uint32_t pageIndex) const;

  // The page containing `charOffset` — the position-restore primitive.
  uint32_t pageForChar(uint32_t charOffset) const;

  // XOReader: as PageCacheWriter::setKinds().
  uint32_t kinds() const { return kinds_; }
  uint32_t kindsPrint() const { return kindsPrint_; }

  // Total extracted characters in the chapter (percentage denominator).
  uint32_t totalChars() const { return totalChars_; }

  // Resolves an id="" anchor (FNV hash via ZipCatalog::hashPath) to its
  // chapter character offset — link/footnote jumps: charForAnchor →
  // pageForChar. False when the chapter has no such id.
  bool charForAnchor(uint32_t idHash, uint32_t* charOut) const;

  // Decodes one page. Run records and text are allocated from `scratch`;
  // take a mark first and release after rendering. The returned Page points
  // into that allocation.
  BookStatus readPage(uint32_t pageIndex, Arena& scratch, Page* out);

 private:
  CacheStorage* storage_ = nullptr;
  const char* name_ = nullptr;  // arena-owned copy (made in open())
  uint32_t* offsets_ = nullptr;
  uint32_t* charStarts_ = nullptr;
  uint32_t* anchorHashes_ = nullptr;
  uint32_t* anchorChars_ = nullptr;
  uint32_t anchorCount_ = 0;
  uint32_t totalChars_ = 0;
  uint32_t kinds_ = 0, kindsPrint_ = 0;
  uint32_t pageCount_ = 0;
  uint32_t indexOffset_ = 0;
  bool lazy_ = false;
  uint32_t anchorOffset_ = 0;
  bool anchorIn(uint32_t offset, uint32_t count, uint32_t idHash, uint32_t* charOut, uint32_t* before) const;
  // Index record i (blob offset, char start), from the table or the file.
  bool record(uint32_t i, uint32_t* offset, uint32_t* charStart) const;
  uint32_t buildBytesConsumed_ = 0;
  uint32_t buildBytesTotal_ = 0;
  bool isPartial_ = false;
};

}  // namespace book
}  // namespace freeink
