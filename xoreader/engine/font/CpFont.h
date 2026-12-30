// CpFont: reads pre-rendered .cpfont v4 files (CrossPoint's SD-card font
// format, ADR 0002) and serves them through the FreeInk SDK's RasterFont
// interface, so FreeInkBook lays out and renders with them unchanged.
//
// A family is a set of files of one font at several sizes (one file per
// size, four styles in each file). A request for sizePx uses the file with
// the nearest pixel size (file point size at 150 DPI); the glyphs are not
// scaled.
//
// Memory: the files stay on their storage (SD card on the device). Each
// style that layout uses keeps its character ranges and kerning classes in
// RAM (about 7 KB at 14 pt). Glyph records, kerning values and bitmaps are
// read on demand through small fixed caches. memoryBytes() reports what is
// allocated.
#pragma once

#include <Font.h>
#include <layout/ChapterLayout.h>
#include <text/LetterKinds.h>
#include <text/FineMetrics.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace xo {

// The top of a picture, in a record: in px, plus 2048 for each 1/16 px that the picture
// lies to the right of the true place of the letter (TTF fonts, TtfFamily::draw).
inline int32_t besideOf(int16_t top) { return (top + 1024) >> 11; }
inline int16_t topOf(int16_t top) { return static_cast<int16_t>(top - besideOf(top) * 2048); }

// Random access to one font file.
class FontFileSource {
 public:
  virtual ~FontFileSource() = default;
  virtual int32_t readAt(uint32_t offset, void* dst, uint32_t len) = 0;
  virtual uint32_t size() const = 0;
  // Another number when the letters look different. size() names the page files, and
  // these stay good when only the pictures change.
  virtual uint32_t picturesPrint() const { return size(); }
  // Optional: `len` bytes from `offset` as memory that needs no RAM (a copy in
  // flash). `key` tells the content. nullptr: read them into RAM. unmap() ends it.
  virtual const uint8_t* map(uint32_t offset, uint32_t len, uint32_t key) {
    (void)offset, (void)len, (void)key;
    return nullptr;
  }
  virtual void unmap(const uint8_t* data) { (void)data; }
  // Optional: free the open file handle; the next readAt opens it again.
  // The family keeps only the most recently read files open.
  virtual void release() {}
  // For a font that draws its images itself (engine/ttf). Its glyph records
  // have only the width of the letter, until image() is asked for the complete
  // one: that draws a new letter. prepare() does it for many letters at once.
  static constexpr uint32_t kTogether = 64;  // letters for one prepare()
  virtual bool drawsImages() const { return false; }
  virtual void prepare(uint8_t style, const uint32_t* index, uint32_t count) { (void)style, (void)index, (void)count; }
  // The glyph for the character with this glyph in the form of a region
  // (letterKinds::Region) or for vertical lines; -1: there is no other one.
  virtual int32_t form(uint8_t style, uint32_t index, uint32_t region, bool upright) {
    (void)style, (void)index, (void)region, (void)upright;
    return -1;
  }
  // A full stop, comma or colon of Chinese and Japanese (U+3002, U+FF1A...) that
  // stands in the middle of its space.
  virtual bool inMiddle(uint8_t style, uint32_t cp, uint32_t region) {
    (void)style, (void)cp, (void)region;
    return false;
  }
  virtual bool image(uint8_t style, uint32_t index, uint8_t* record) {
    (void)style, (void)index, (void)record;
    return false;
  }
};

class CpFamily {
 public:
  CpFamily();
  ~CpFamily();

  // Closes every font file handle (each opens again on its next read).
  void releaseFiles() { releaseFiles(kNoId); }
  static constexpr size_t kMemoryForDrawing = 56 * 1024;  // with less, only one font has its file open and draws
  // Unloads every style's tables (character, kerning classes, advances);
  // each loads again on its next use. For a host that is short of memory.
  void releaseStyles();
  // For a host that keeps the font memory small between layouts (CrossPoint):
  // the kerning, class and advance tables and the full glyph record cache
  // exist from beginLayout() to endLayout(). Drawing a cached page needs only
  // the character tables and the page store. A host that calls neither keeps
  // everything it used.
  void beginLayout();
  void endLayout();
  // While a layout is paused: frees the shaping plans and the shaped words (about
  // 12 KB), and with little memory also the caches (12 KB). They come back with the
  // next words.
  void pauseLayout();
  // True when a layout since beginLayout() asked for tables that did not fit
  // in memory: its text has no kerning, so its pages must not be kept.
  bool tablesMissing() const { return tablesMissing_; }
  void forgetTablesMissing() { tablesMissing_ = false; }  // the next chapter tries again
  // True between beginLayout() and endLayout() when a layout filled the caches.
  bool layoutCachesInUse() const {
    return !drawOnly_ && !glyphCache_.empty() && !kernCache_.empty() && !classCache_.empty();
  }
  // The caches and tables of a layout, kept in a file for the next one: a
  // layout that starts with them reads the font files much less. save after a
  // layout, before endLayout(); load after beginLayout(). The data is only
  // valid for the same fonts and cache sizes (checked).
  using WriteFn = std::function<bool(const void*, uint32_t)>;
  using ReadFn = std::function<bool(uint32_t offset, void*, uint32_t)>;
  bool saveLayoutCaches(const WriteFn& write);
  bool loadLayoutCaches(const ReadFn& read);
  // Font reads for tables, classes, kerning and records since the last load or save.
  uint32_t newLayoutReads() const { return layoutReads() - layoutReadsKept_; }
  // The same for the kept page glyphs (between pages; not while one is open).
  bool savePageGlyphs(const WriteFn& write);
  bool loadPageGlyphs(uint8_t* buf, size_t cap, const ReadFn& read);
  uint32_t newPageGlyphs() const { return keptBuf_ != nullptr ? newPageGlyphs_ : 0; }
  bool hasPageGlyphs() const { return keptBuf_ != nullptr; }

  // Adds one size file; the name gives its point size ("XO-Bitter_14.cpfont").
  // A bit of the header's flags (uint16 at byte 10): the file is for notes,
  // headings or drop caps, and is no reading size.
  static constexpr uint16_t kSupportSize = 0x0008;
  static constexpr uint16_t kHasForms = 0x0010;  // FontFileSource::form() knows some
  bool addFile(const std::string& name, std::unique_ptr<FontFileSource> file);
  // For the font that is added now: makes the source of a size again. Then the family
  // keeps only what it must know of each size, and makes those that a text uses.
  using Maker = std::function<std::unique_ptr<FontFileSource>(int pt)>;
  void setMaker(Maker maker);
  // Backup fonts. The first font (the files before finish) is the main one: its
  // metrics, small capitals, figures and ligatures. A letter that it does not
  // have comes from the font of its kind (text/LetterKinds.h), then from the one
  // for all other letters. onKind is asked at the first letter of a kind, also
  // during a layout: it adds the font between beginBackup() and endBackup(), or
  // says that there is none. Later: the font needs work first that takes more
  // memory than there is now (fontsWanted, then the host opens the book again).
  // NoMemory: it does not fit beside the others, and a new opening does not help. Then
  // the chapter comes again with fewer fonts (setMost).
  enum class KindFont : uint8_t { None, Added, Later, NoMemory };
  std::function<KindFont(int kind)> onKind;
  static constexpr uint8_t kMembers = 1 + freeink::book::letterKinds::kKinds;  // the main font, and one for each kind
  bool beginBackup();
  void endBackup(uint32_t kinds);  // one bit for each kind that it is for
  // Which font the host has for each kind (0: none), as a number that changes
  // with the font. `chosen`: also for the letters that the main font has.
  void setKindFont(int kind, uint32_t print, bool chosen);
  // Of the book: whose Chinese characters it has (Korean), and which Indic font has
  // the signs that all these scripts share.
  void setLanguage(const char* language);
  uint32_t fontsWanted() const { return wanted_; }
  // Short of memory: only the first `most` backup fonts. A letter of the others shows as
  // a letter that no font has. setMost(kAllFonts): all of them again.
  static constexpr uint8_t kAllFonts = 0xFF;
  void setMost(uint8_t most);
  uint32_t backups() const { return members_ - 1u; }
  // The backup fonts close, all or those from `from` on. The first letter that needs one
  // opens it again (some 20 ms on the X4). Only between two pages or layouts.
  void rest(uint8_t from = 1);
  // The kinds that were asked for since the last clear: a page file keeps them,
  // and kindsPrint(kinds) tells if their fonts are still the same.
  uint32_t usedKinds() const { return used_; }
  void setUsedKinds(uint32_t kinds) { used_ = kinds; }
  uint32_t kindsPrint(uint32_t kinds) const;
  // The kinds whose font was asked for, in this sequence. There is room for kMembers
  // fonts, so a book keeps the sequence: the same fonts must fit the next time.
  struct Asked {
    uint8_t kinds[freeink::book::letterKinds::kKinds];
    uint8_t count = 0;
  };
  const Asked& asked() const { return asked_; }
  void loadKinds(const Asked& asked);  // before the first letter
  // A word list next to the fonts (khmer.words). Its tables are in use only
  // during a layout that has text of its script.
  bool addWords(std::unique_ptr<FontFileSource> file) { return addWords(std::move(file), adding_); }
  // The list that all fonts of a script share, for a font that brings none. It is
  // asked for at the first text of the script. `print`: changes with the list, 0: none.
  std::function<std::unique_ptr<FontFileSource>(int script)> onWords;
  void setWordsPrint(int script, uint32_t print) { wordsPrint_[script] = print; }
  // Host helper: adds every *.cpfont file in `dir`, then finish().
  bool loadDir(const std::string& dir, std::string* error);
  void addWordLists(const std::string& dir);
  void useWordFolder(const std::string& dir);  // the lists for all fonts: khmer.words...
  // Call after the last addFile. False when no file loaded.
  bool finish(std::string* error);

  // The face for a style: 0 regular, 1 bold, 2 italic, 3 bold italic.
  freeink::font::RasterFont* face(uint8_t style);
  // True when every file carries the small-caps block (header flag 0x0002).
  bool hasSmallCapsBlock() const { return smallCaps_; }
  std::string describe() const;  // e.g. "12 sizes, 6-27 pt"
  uint32_t fingerprint() const { return fingerprint_; }
  bool hasSizePx(uint16_t sizePx) const;
  uint16_t fileSizePx(uint16_t sizePx) const { return static_cast<uint16_t>(pickedPx(sizePx)); }  // of the file that a size uses
  // Advances and kerning in 1/16 px, unrounded, for layout and render.
  freeink::book::FineMetrics* fine();

  // Bytes allocated for tables and caches (not counting the files).
  size_t memoryBytes() const;
  struct Stats {
    uint32_t glyphHits, glyphMisses, kernHits, kernMisses, bitmapHits, bitmapMisses, reads, styleLoads, recordBlockHits,
        layoutLoads;
    // The file reads by what they read.
    enum Kind : uint8_t { kTables, kClasses, kKerning, kRecords, kBitmaps, kKinds };
    uint32_t byKind[kKinds];
    // Words that were shaped, taken from the store of shaped words, and the time (clockUs).
    uint32_t shaped, shapedKept, shapingUs;
  };
  // For the log of a device: a clock in microseconds.
  uint32_t (*clockUs)() = nullptr;
  const Stats& stats() const { return stats_; }

  // Page glyph store: while a page is drawn (in several passes), glyph
  // bitmaps are kept in `buf` (the caller's free memory), so each bitmap is
  // read from the file once per page. endPageGlyphs() before `buf` is reused.
  // keep: when `buf` and `cap` are the same as for the last page, the glyphs
  // stored for earlier pages stay (a cross-page glyph cache; cleared when it
  // is 3/4 full). `wants`: memory for prewarmPage's request list; without
  // it the list sits at the end of the store.
  void beginPageGlyphs(uint8_t* buf, size_t cap, bool keep = false, uint8_t* wants = nullptr,
                       size_t wantsBytes = 0);
  void endPageGlyphs();
  // Forgets the kept glyphs (their memory is used for something else).
  void dropPageGlyphs() { keptBuf_ = nullptr; }
  // Reads the bitmaps of every glyph that `page` draws into the page store,
  // sorted by file offset, joining nearby bitmaps into one read.
  void prewarmPage(const freeink::book::Page& page);
  // The last prewarmPage() could not draw a letter of a TTF font: too little memory.
  bool lettersMissing() const { return lettersMissing_; }
  // True when `p` points into the page store (it stays valid until endPageGlyphs).
  size_t pageStoreUsed() const { return pageUsed_; }
  size_t pageStoreCap() const { return pageCap_; }
  bool inPageStore(const uint8_t* p) const { return pageData_ != nullptr && p >= pageData_ && p < pageData_ + pageCap_; }
  // The page store keeps glyphs packed at 2 bits per pixel. For the pixels
  // of the glyph a face rasterized last, the packed copy in the store, or
  // nullptr if it is not in the store.
  const uint8_t* packedFor(const uint8_t* pixels) const { return pixels == lastPixels_ ? lastPacked_ : nullptr; }
  static const uint8_t* levelCoverage();
  // Used by the faces.
  const uint8_t* lastPixels_ = nullptr;
  const uint8_t* lastPacked_ = nullptr;

  // Packed mode: rasterize() gives the packed image of a glyph in the page
  // store as its pixels (packedFor(pixels) then returns the same pointer),
  // for a renderer that draws packed images. No unpacking, no pixel buffer.
  bool packedMode_ = false;

  struct LayoutTables;
  struct ClassTables;
  struct Style;
  struct SizeFile;
  const SizeFile* pick(uint16_t sizePx, uint8_t member = 0) const;
  // The font for a letter, and its number there. The main font when none has it.
  struct Letter {
    const SizeFile* file;
    uint32_t cp;
  };
  Letter letterFor(uint16_t sizePx, uint8_t style, uint32_t cp);
  uint8_t memberFor(uint8_t style, uint32_t cp, bool* found);
  bool memberHas(uint8_t member, uint8_t style, uint32_t cp);
  int memberOf(int kind);  // 0: the main font (no other one)
  int pickedPx(uint16_t sizePx) const;

  // Used by the faces.
  const uint8_t* glyphRecord(const SizeFile& f, uint8_t style, uint32_t cp);
  // The record with the size and the place of the image.
  bool imageRecord(const SizeFile& f, uint8_t style, uint32_t cp, uint8_t* record);
  int16_t capHeight(const SizeFile& f, uint8_t style);
  // The advance in 1/16 px; false when the font has no glyph for cp.
  bool advance16(const SizeFile& f, uint8_t style, uint32_t cp, int16_t* out);
  int8_t kern(const SizeFile& f, uint8_t style, uint32_t left, uint32_t right);
  const uint8_t* bitmap(const SizeFile& f, uint8_t style, const uint8_t* record);
  const uint8_t* pageGlyph(const SizeFile& f, uint8_t style, uint32_t cp);
  uint32_t ligature(const SizeFile& f, uint8_t style, uint32_t left, uint32_t right);
  uint8_t resolveStyle(const SizeFile& f, uint8_t style) const;
  const freeink::book::WordList* wordList(int script);
  int shapeNew(const SizeFile& f, const Style& st, const char* text, uint32_t len, uint8_t before, uint8_t after, const uint32_t* hash,
               freeink::book::ShapedGlyph* out, uint32_t cap);
  int shape(const SizeFile& f, uint8_t style, const char* text, uint32_t len, uint8_t before, uint8_t after, const char* language,
            freeink::book::ShapedGlyph* out, uint32_t cap);
  uint8_t kernClass(const SizeFile& f, const Style& s, bool left, uint32_t cp);
  Style* styleTables(const SizeFile& f, uint8_t style);
  Style* layoutTables(const SizeFile& f, uint8_t style);
  // The free memory (Reader::setMemoryLeft): more tables only when there is enough.
  // `largest`: the largest free piece, when the heap has holes.
  void setMemoryLeft(size_t (*left)(), size_t (*largest)() = nullptr) { memoryLeft_ = left, largestPiece_ = largest; }

 private:
  class Face;
  class Fine;
  // The shaping tables that a layout uses (Indic scripts), until endLayout().
  struct Shaping;
  struct ShapingDeleter {
    void operator()(Shaping* s) const;
  };
  std::unique_ptr<Shaping, ShapingDeleter> shaping_;
  struct Words;
  struct WordsDeleter {
    void operator()(Words* w) const;
  };
  std::vector<std::unique_ptr<Words, WordsDeleter>> words_;
  void releaseWords();
  static constexpr uint8_t kShared = 0xFF;  // the "font" of a list for all fonts
  bool addWords(std::unique_ptr<FontFileSource> file, uint8_t member);
  Words* wordsOf(int script, int member) const;
  uint32_t wordsPrint_[freeink::book::indicText::kScripts] = {};
  uint32_t wordsAsked_ = 0;  // one bit for each script
  bool read(const SizeFile& f, uint32_t offset, void* dst, uint32_t len, Stats::Kind kind = Stats::kTables);

  std::vector<std::unique_ptr<SizeFile>> files_;
  Maker makers_[kMembers];
  // The sizes in use have a number, for the keys of the caches: 6 bits. The files of the
  // caches keep which size has which number.
  static constexpr uint32_t kIds = 64;
  static constexpr uint8_t kNoId = 0xFF;
  SizeFile* byId_[kIds] = {};
  bool ready(SizeFile& f);  // makes its source and its styles, when they are not there
  bool giveId(SizeFile& f);
  void idsOut(uint8_t* slots) const;       // for each number the place in files_, or kNoId
  bool idsIn(const uint8_t* slots);        // false: other numbers are in use
  // Character and ligature tables, shared by the sizes whose tables are the
  // same (all sizes of a style in the XOReader fonts).
  struct SharedTables;
  std::vector<std::unique_ptr<SharedTables>> shared_;
  void releaseTables(Style& s);
  void releaseFiles(uint8_t but);  // not those of this member
  void drawWith(uint8_t member);  // short of memory: the tools of the other fonts go
  uint8_t drawing_ = kNoId;
  bool roomFor(uint32_t bytes);  // for a cache; false: tablesMissing
  bool roomForCharacters(uint32_t bytes);  // the tables that were not used for the longest time go
  // The character tables a face answers from (those of the 28 px file).
  const SharedTables* faceTables_[kMembers][4] = {};
  uint8_t members_ = 1;
  static constexpr int8_t kNotAsked = -1;
  int8_t memberOf_[freeink::book::letterKinds::kKinds];
  uint32_t kindPrint_[freeink::book::letterKinds::kKinds] = {};
  Asked asked_;
  uint32_t chosen_ = 0, used_ = 0, wanted_ = 0;
  uint8_t adding_ = 0;  // the member that addFile() fills
  uint8_t most_ = kAllFonts;
  uint8_t region_ = 0;  // of the book (letterKinds::Region)
  void forgetForms();   // what is known about letters, when the region changes
  int32_t indexOf(const SizeFile& f, uint8_t style, const Style& s, uint32_t cp) const;  // of a letter with its form
  int8_t sharedKind_ = -1;  // the script of an Indic language, or -1
  bool askingKind_ = false;
  uint32_t cachePrint() const;  // of all fonts in use, in their sequence: for the files of the caches
  const SharedTables* loadFaceTables(uint8_t style, uint8_t member);
  const SharedTables* faceTables(uint8_t style, uint8_t member = 0) {
    const SharedTables* t = faceTables_[member][style & 3];
    return t != nullptr ? t : loadFaceTables(style, member);
  }
  uint32_t readClock_ = 0;
  struct Picked {
    uint16_t sizePx = 0;
    uint8_t member = 0;
    const SizeFile* file = nullptr;
  };
  mutable Picked picked_[8];  // the last answers of pick()
  mutable uint8_t nextPicked_ = 0;
  std::vector<std::unique_ptr<Face>> faces_;
  std::unique_ptr<Fine> fine_;
  bool smallCaps_ = true;
  uint32_t fingerprint_ = 2166136261u;

  // Glyph record cache: two-way set-associative; key = file, style, codepoint.
  // XO_SMALL_FONT_CACHE: a host firmware with less free heap (CrossPoint
  // keeps about 149 KB free when a book opens; the spike 200 KB) trades
  // some file reads for about 16 KB.
#ifdef XO_GLYPH_SLOTS
  static constexpr uint32_t kGlyphCacheSlots = XO_GLYPH_SLOTS;
#elif defined(XO_SMALL_FONT_CACHE)
  static constexpr uint32_t kGlyphCacheSlots = 256;
#else
  static constexpr uint32_t kGlyphCacheSlots = 768;
#endif
  static constexpr uint32_t kDrawGlyphSlots = 64;  // after endLayout()
  struct GlyphSlot {
    uint32_t key;  // file << 26 | style << 24 | codepoint (21 bits)
    uint8_t record[16];
    bool present;
    bool recent;  // the more recently used way of its set
  };
  std::vector<GlyphSlot> glyphCache_;

  // Kerning cache: two-way set-associative; key = file, style, class pair.
#ifdef XO_KERN_SLOTS
  static constexpr uint32_t kKernCacheSlots = XO_KERN_SLOTS;
#elif defined(XO_SMALL_FONT_CACHE)
  static constexpr uint32_t kKernCacheSlots = 128;
#else
  static constexpr uint32_t kKernCacheSlots = 512;
#endif
  // One kerning pair in 4 bytes: the class pair, the value, the style and
  // the file (pair 0: empty; classes start at 1).
  struct KernSlot {
    uint32_t pair : 16;
    int32_t value : 8;
    uint32_t style : 2;
    uint32_t file : 5;
    uint32_t recent : 1;
  };
  std::vector<KernSlot> kernCache_;
  // The last matrix rows read.
  static constexpr uint32_t kKernRows = 16;
  struct KernRow {
    uint32_t key = 0;
    int8_t values[255];
  };
  std::unique_ptr<KernRow[]> kernRows_;
  uint32_t nextKernRow_ = 0;
  // Kerning classes of codepoints outside the dense range (quotes, dashes,
  // small caps), 4 bytes each: the codepoint, the class, and the side,
  // style and file (codepoint 0: empty).
  static constexpr uint32_t kClassCacheSlots = 512;
  struct ClassSlot {
    uint32_t cp : 16;
    uint32_t cls : 8;
    uint32_t file : 4;  // the low bits: tag, not proof (see kernClass)
    uint32_t style : 2;
    uint32_t left : 1;
    uint32_t recent : 1;
  };
  std::vector<ClassSlot> classCache_;

  // Bitmap cache: a ring of packed 2-bit bitmaps with a direct-mapped index.
#ifdef XO_SMALL_FONT_CACHE
  static constexpr uint32_t kBitmapBytes = 2 * 1024;
#else
  static constexpr uint32_t kBitmapBytes = 6 * 1024;
#endif
  static constexpr uint32_t kBitmapIndexSlots = 128;
  struct BitmapSlot {
    uint32_t key;    // file, style, data offset
    uint32_t start;  // absolute ring position (wraps past kBitmapBytes)
    uint16_t len;
  };
  std::vector<uint8_t> bitmapRing_;
  std::vector<BitmapSlot> bitmapIndex_;
  uint32_t ringHead_ = 0;  // absolute position; ring index = head % size
  std::vector<uint8_t> bitmapScratch_;

  struct PageSlot {
    uint32_t key;     // glyphKey; 0: empty
    uint16_t offset;  // in the page store, in 2-byte steps
    uint8_t uses;     // pages that used it, halved at each compactPageGlyphs
    uint8_t stamp;    // the last of these pages
  };
  // When the store is nearly full: keeps the most used glyphs, up to half of it.
  bool compactPageGlyphs();
  uint8_t pageStamp_ = 0;
  uint32_t newPageGlyphs_ = 0;
  uint32_t layoutReadsKept_ = 0;
  uint32_t layoutReads() const {
    return stats_.byKind[Stats::kTables] + stats_.byKind[Stats::kClasses] + stats_.byKind[Stats::kKerning] +
           stats_.byKind[Stats::kRecords];
  }
  static constexpr uint32_t kPageSlots = 512;
  PageSlot* pageIndex_ = nullptr;  // kPageSlots entries at the start of the store
  uint8_t* pageData_ = nullptr;
  size_t pageCap_ = 0;
  size_t pageUsed_ = 0;
  size_t pageDataCap_ = 0;
  // A Chinese or Japanese page needs 35 KB of images, more than the store has.
  // While it is open, the rest goes into blocks of the heap: offsets from
  // kMoreFrom on. They are not kept for the next page.
  static constexpr uint32_t kMoreFrom = 0x10000, kMoreBlock = 8 * 1024, kMoreBlocks = 5;
  static constexpr size_t kMemoryForMore = 28 * 1024;  // free after a new block
  static constexpr size_t kMemoryForWords = 44 * 1024;  // with less, a small store of shaped words
  static constexpr size_t kMemoryForPause = 72 * 1024;  // with less, a paused layout gives up its caches
  std::unique_ptr<uint8_t[]> more_[kMoreBlocks];
  size_t moreUsed_ = 0;  // over all blocks
  uint8_t* stored(uint32_t offset) const {
    if (offset < kMoreFrom) return pageData_ + offset;
    return more_[(offset - kMoreFrom) / kMoreBlock].get() + (offset - kMoreFrom) % kMoreBlock;
  }
  bool dropMore();
  uint32_t pageKeys_ = 0;
  uint8_t* keptBuf_ = nullptr;  // the store kept from the last page (keep mode)
  size_t keptCap_ = 0;
  size_t keptUsed_ = 0;
  uint32_t keptKeys_ = 0;
  uint8_t* wants_ = nullptr;
  size_t wantsBytes_ = 0;
  uint32_t glyphKey(const SizeFile& f, uint8_t style, uint32_t cp) const;
  PageSlot* findPageSlot(uint32_t key) const;
  const uint8_t* findPageGlyph(uint32_t key) const;
  bool addPageGlyph(uint32_t key, const uint8_t* record, uint8_t** image);
  uint32_t lastKey_ = 0;  // the glyph rasterized last, and its advance
  int16_t lastAdvance_ = 0;
  std::vector<uint8_t> pixels_;  // one glyph as 8-bit coverage (not in packed mode)
  bool tablesMissing_ = false;
  bool lettersMissing_ = false;
  bool drawOnly_ = false;        // between endLayout() and beginLayout()

  Stats stats_{};
  // The last glyph-record blocks read (kRecordBlock records of 16 B each).
  static constexpr uint32_t kRecordBlocks = 4;
  struct RecordBlock {
    uint32_t key = 0;
    bool valid = false;
    uint8_t data[16 * 16];
  };
  RecordBlock recordBlocks_[kRecordBlocks];
  uint32_t nextRecordBlock_ = 0;

  // Style tables in RAM: at most kMaxLoadedStyles at a time; the least
  // recently used one is unloaded (it reloads from the file on demand).
#ifdef XO_MAX_STYLES
  static constexpr uint32_t kMaxLoadedStyles = XO_MAX_STYLES;
#elif defined(XO_SMALL_FONT_CACHE)
  static constexpr uint32_t kMaxLoadedStyles = 12;
#else
  static constexpr uint32_t kMaxLoadedStyles = 16;
#endif
  static constexpr uint32_t kAlwaysLoadedStyles = 4;
  static constexpr size_t kMemoryForTables = 36 * 1024;
  size_t (*memoryLeft_)() = nullptr;
  size_t (*largestPiece_)() = nullptr;
  bool pieceFor(size_t bytes) const { return largestPiece_ == nullptr || largestPiece_() >= bytes + 64; }
  std::vector<ClassTables*> classTables_;
  ClassTables* classesOf(const SizeFile& f, Style& s);
  bool readClasses(const SizeFile& f, const Style& s, ClassTables* c, uint32_t* hash, uint32_t page);
  uint16_t classPagesUsed_ = 0;  // the pages that the text of this book needs
  void dropLayout(Style& s);
  void freeUnusedClasses();
  bool roomForTables(uint32_t loaded) const;
  uint32_t useClock_ = 0;
};

}  // namespace xo
