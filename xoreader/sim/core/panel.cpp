// XOReader: the panel, a small text laid out alone and drawn over a page:
// an endnote (from its own bytes in the note file) or a dictionary
// definition. See Reader::openNote and Reader::openPanelText in reader.h.
#include <text/Vertical.h>
#include "reader.h"


#include <text/LetterKinds.h>
#include <text/arab_shaping.h>
#include <text/Bidi.h>
#include <text/Indic.h>
#include <text/Shaped.h>
#include <algorithm>
#include <cctype>
#include <cstring>

#include "epub/XmlSax.h"
#include "text/FigureBlock.h"
#include "text/SmallCapsBlock.h"

namespace xo {

using namespace freeink::book;

namespace {

constexpr const char* kPanelFile = "panel.fibp";

uint32_t fnv(const char* s, size_t n) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < n; ++i) h = (h ^ static_cast<uint8_t>(s[i])) * 16777619u;
  return h != 0 ? h : 1;
}

bool nameIs(const char* name, const char* const* list) {
  for (; *list != nullptr; ++list) {
    if (strcmp(name, *list) == 0) return true;
  }
  return false;
}

const char* const kNoteItems[] = {"li", "aside", "dd", "td", nullptr};
const char* const kNoteBlocks[] = {"li", "aside", "dd", "td", "p", "div", "blockquote", "section", "article",
                                   "dt", "h1", "h2", "h3", "h4", "h5", "h6", nullptr};
const char* const kVoid[] = {"br", "hr", "img", "meta", "link", "col", "wbr", "input", nullptr};

// Reads XHTML tags from a byte stream: calls onTag for each start tag,
// empty tag and end tag. Comments, CDATA and processing instructions are
// skipped. Not a validating parser: a note file is XHTML that layout parses
// with expat later.
class TagScanner {
 public:
  struct Tag {
    char name[12];      // lower case, without a namespace prefix; cut when longer
    char id[96];        // the id (or name of an <a>); "" when none
    bool end;           // </name>
    bool empty;         // <name/>
    uint32_t start;     // offset of '<'
    uint32_t after;     // offset after '>'
  };

  // Returns false when onTag returned false (stop).
  template <typename Fn>
  bool feed(const char* data, uint32_t len, Fn onTag) {
    for (uint32_t i = 0; i < len; ++i, ++pos_) {
      if (step(data[i])) {
        tag_.after = pos_ + 1;
        if (!onTag(tag_)) {
          ++pos_;
          return false;
        }
      }
    }
    return true;
  }
  void at(uint32_t pos) { pos_ = pos; }
  // Characters of text so far that are not spaces (bytes).
  uint32_t textBytes() const { return text_; }

 private:
  enum class S : uint8_t { Text, Open, Name, Attrs, AttrName, AfterName, Value, Special, Comment };

  bool step(char c) {
    switch (s_) {
      case S::Text:
        if (c == '<') {
          tag_ = {};
          tag_.start = pos_;
          n_ = 0;
          s_ = S::Open;
        } else if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
          ++text_;
        }
        return false;
      case S::Open:
        if (c == '/') {
          tag_.end = true;
          s_ = S::Name;
        } else if (c == '!' || c == '?') {
          seen_ = 0;
          s_ = S::Special;
        } else {
          s_ = S::Name;
          return step(c);
        }
        return false;
      case S::Name:
        if (c == '>') return finish();
        if (c == '/' || c == ' ' || c == '\t' || c == '\n' || c == '\r') {
          tag_.empty = c == '/';
          s_ = S::Attrs;
        } else if (c == ':') {
          n_ = 0;  // a namespace prefix
        } else if (n_ + 1 < sizeof(tag_.name)) {
          tag_.name[n_++] = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
          tag_.name[n_] = 0;
        }
        return false;
      case S::Attrs:
        if (c == '>') return finish();
        if (c == '/') {
          tag_.empty = true;
        } else if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
          tag_.empty = false;
          attr_[0] = c;
          a_ = 1;
          s_ = S::AttrName;
        }
        return false;
      case S::AttrName:
        if (c == '=') {
          attr_[a_ < sizeof(attr_) ? a_ : sizeof(attr_) - 1] = 0;
          s_ = S::AfterName;
        } else if (c == '>') {
          return finish();
        } else if (c != ' ' && c != '\t' && c != '\n' && c != '\r' && a_ + 1u < sizeof(attr_)) {
          attr_[a_++] = c;
        }
        return false;
      case S::AfterName:
        if (c == '"' || c == '\'') {
          quote_ = c;
          v_ = 0;
          isId_ = strcmp(attr_, "id") == 0 || strcmp(attr_, "xml:id") == 0 ||
                  (strcmp(attr_, "name") == 0 && strcmp(tag_.name, "a") == 0 && tag_.id[0] == 0);
          s_ = S::Value;
        }
        return false;
      case S::Value:
        if (c == quote_) {
          if (isId_) tag_.id[v_] = 0;
          s_ = S::Attrs;
        } else if (isId_ && v_ + 1u < sizeof(tag_.id)) {
          tag_.id[v_++] = c;
        }
        return false;
      case S::Special:  // <!DOCTYPE ...>, <?...?>, or the start of <!-- or <![CDATA[
        if (seen_ < 2 && c == '-') {
          if (++seen_ == 2) {
            seen_ = 0;
            s_ = S::Comment;
          }
        } else {
          seen_ = 2;
          if (c == '>') s_ = S::Text;
        }
        return false;
      case S::Comment:
        if (c == '-') {
          if (seen_ < 2) ++seen_;
        } else {
          if (c == '>' && seen_ == 2) s_ = S::Text;
          seen_ = 0;
        }
        return false;
    }
    return false;
  }
  bool finish() {
    s_ = S::Text;
    if (!tag_.end && nameIs(tag_.name, kVoid)) tag_.empty = true;
    return true;
  }

  S s_ = S::Text;
  Tag tag_{};
  uint32_t pos_ = 0;
  uint32_t text_ = 0;
  uint8_t n_ = 0;
  uint8_t a_ = 0;
  uint8_t v_ = 0;
  uint8_t seen_ = 0;
  bool isId_ = false;
  char quote_ = 0;
  char attr_[8] = {};
};

// The note index of a file: for each id, where its note starts. File:
// "XONI", version, the size of the unzipped file, then (hash of the id,
// offset of the start tag of the note's element) in document order.
constexpr uint32_t kMaxNoteBytes = 48 * 1024;  // a longer element is a part of the book
constexpr uint32_t kNoteIndexVersion = 1;
constexpr uint32_t kNoteIndexHeader = 12;

void put32(uint8_t* p, uint32_t v) {
  for (int k = 0; k < 4; ++k) p[k] = static_cast<uint8_t>(v >> (8 * k));
}
uint32_t get32(const uint8_t* p) {
  return p[0] | p[1] << 8 | p[2] << 16 | static_cast<uint32_t>(p[3]) << 24;
}

struct NoteIndexer {
  CacheStorage* store;
  bool ok = true;
  uint8_t out[512];
  uint32_t used = 0;
  // The open elements, from the outside in.
  struct Open {
    uint32_t start;
    uint8_t kind;  // 0: inline or a container, 1: a block, 2: an item (li, aside, dd, td)
  };
  static constexpr uint32_t kDepth = 48;
  Open open[kDepth];
  uint32_t depth = 0;

  void write(const uint8_t* p, uint32_t n) {
    if (used + n > sizeof(out)) flush();
    memcpy(out + used, p, n);
    used += n;
  }
  void flush() {
    if (used > 0) ok = ok && store->write(out, used);
    used = 0;
  }
  bool onTag(const TagScanner::Tag& t) {
    if (t.end) {
      if (depth > 0) --depth;
      return true;
    }
    const uint8_t kind = nameIs(t.name, kNoteItems) ? 2 : nameIs(t.name, kNoteBlocks) ? 1 : 0;
    if (t.id[0] != 0) {
      // The note is the element with the id; for an inline anchor, the item
      // around it, else the nearest paragraph.
      uint32_t start = t.start;
      if (kind == 0) {
        const uint32_t n = depth < kDepth ? depth : kDepth;
        bool found = false;
        for (uint8_t want = 2; want >= 1 && !found; --want) {
          for (uint32_t k = n; k > 0 && !found; --k) {
            if (open[k - 1].kind == want) {
              start = open[k - 1].start;
              found = true;
            }
          }
        }
      }
      uint8_t rec[8];
      put32(rec, fnv(t.id, strlen(t.id)));
      put32(rec + 4, start);
      write(rec, 8);
    }
    if (!t.empty) {
      if (depth < kDepth) {
        // div and section are often around all notes: not a note for an anchor inside.
        const bool around = strcmp(t.name, "div") == 0 || strcmp(t.name, "section") == 0 || strcmp(t.name, "article") == 0;
        open[depth] = {t.start, around ? static_cast<uint8_t>(0) : kind};
      }
      ++depth;
    }
    return true;
  }
};

}  // namespace

// The bytes of a panel's document: a prefix, the text (a range of an
// unzipped file in the cache, or memory), and a suffix.
struct Reader::PanelSource : public BookSource {
  std::string prefix, suffix;
  const std::string* text = nullptr;  // when the text is in memory
  CacheStorage* store = nullptr;
  std::string file;
  uint32_t from = 0, length = 0;

  uint64_t size() const override { return prefix.size() + length + suffix.size(); }
  int32_t readAt(uint64_t offset, void* dst, uint32_t len) override {
    auto* out = static_cast<uint8_t*>(dst);
    uint32_t done = 0;
    while (done < len) {
      const uint64_t at = offset + done;
      uint32_t n = len - done;
      if (at < prefix.size()) {
        n = std::min<uint32_t>(n, static_cast<uint32_t>(prefix.size() - at));
        memcpy(out + done, prefix.data() + at, n);
      } else if (at < prefix.size() + length) {
        const uint32_t in = static_cast<uint32_t>(at - prefix.size());
        n = std::min(n, length - in);
        if (text != nullptr) {
          memcpy(out + done, text->data() + in, n);
        } else if (store->readAt(file.c_str(), from + in, out + done, n) != static_cast<int32_t>(n)) {
          return -1;
        }
      } else if (at < size()) {
        const uint32_t in = static_cast<uint32_t>(at - prefix.size() - length);
        n = std::min<uint32_t>(n, static_cast<uint32_t>(suffix.size() - in));
        memcpy(out + done, suffix.data() + in, n);
      } else {
        break;
      }
      done += n;
    }
    return static_cast<int32_t>(done);
  }
};

// Keyed by the path, so that noteFileReady() needs no ZIP list.
void Reader::noteIndexName(const char* path, char* out, size_t cap) const {
  snprintf(out, cap, "n_%08x.bin", static_cast<unsigned>(fnv(path, strlen(path)) ^ static_cast<uint32_t>(src_->size())));
}

bool Reader::noteFileReady(const std::string& path) const {
  char index[48];
  noteIndexName(path.c_str(), index, sizeof(index));
  return store_->exists(index);
}

// Makes the note index of an unzipped file, once per file.
bool Reader::ensureNoteIndex(const ZipEntry& entry, const char* index) {
  char file[48];
  uint8_t head[kNoteIndexHeader];
  if (store_->exists(index) && store_->readAt(index, 0, head, sizeof(head)) == static_cast<int32_t>(sizeof(head)) &&
      memcmp(head, "XONI", 4) == 0 && get32(head + 4) == kNoteIndexVersion && get32(head + 8) == entry.uncompressedSize) {
    return true;
  }
  extractName(entry, file, sizeof(file));
  initLayoutArena();
  constexpr uint32_t kChunk = 4096;
  auto* buf = static_cast<char*>(layoutArena_.alloc(kChunk, 1));
  auto* indexer = static_cast<NoteIndexer*>(layoutArena_.alloc(sizeof(NoteIndexer), alignof(NoteIndexer)));
  auto* scanner = static_cast<TagScanner*>(layoutArena_.alloc(sizeof(TagScanner), alignof(TagScanner)));
  if (buf == nullptr || indexer == nullptr || scanner == nullptr || !store_->beginWrite(index)) return false;
  indexer = new (indexer) NoteIndexer{};
  indexer->store = store_;
  scanner = new (scanner) TagScanner();
  memcpy(head, "XONI", 4);
  put32(head + 4, kNoteIndexVersion);
  put32(head + 8, entry.uncompressedSize);
  indexer->write(head, sizeof(head));
  bool ok = true;
  for (uint32_t at = 0; at < entry.uncompressedSize && ok;) {
    const uint32_t n = std::min(kChunk, entry.uncompressedSize - at);
    ok = store_->readAt(file, at, buf, n) == static_cast<int32_t>(n);
    if (ok) scanner->feed(buf, n, [&](const TagScanner::Tag& t) { return indexer->onTag(t); });
    at += n;
  }
  indexer->flush();
  ok = store_->endWrite() && ok && indexer->ok;
  if (!ok) store_->remove(index);
  return ok;
}

// The bytes of the note with `id`: [*from, *to) in the unzipped file.
Reader::NoteResult Reader::findNote(const ZipEntry& entry, const char* index, const char* id, uint32_t* from,
                                    uint32_t* to) {
  char file[48];
  extractName(entry, file, sizeof(file));
  const uint32_t want = fnv(id, strlen(id));
  const int64_t size = store_->fileSize(index);
  uint8_t recs[512];
  for (uint32_t at = kNoteIndexHeader; at < size;) {
    const uint32_t n = std::min<uint32_t>(sizeof(recs), static_cast<uint32_t>(size - at));
    if (store_->readAt(index, at, recs, n) != static_cast<int32_t>(n)) return NoteResult::Failed;
    for (uint32_t k = 0; k + 8 <= n; k += 8) {
      if (get32(recs + k) != want) continue;
      // Read the element: its own tags balance; the id must be in it.
      const uint32_t start = get32(recs + k + 4);
      TagScanner scanner;
      scanner.at(start);
      char name[12] = {};
      uint32_t depth = 0, inner = 0, end = 0, outerEnd = 0;
      bool hasId = false, inText = false;
      char buf[512];
      for (uint32_t pos = start; pos < entry.uncompressedSize && outerEnd == 0;) {
        const uint32_t m = std::min<uint32_t>(sizeof(buf), entry.uncompressedSize - pos);
        if (store_->readAt(file, pos, buf, m) != static_cast<int32_t>(m)) return NoteResult::Failed;
        scanner.feed(buf, m, [&](const TagScanner::Tag& t) {
          if (!hasId && strcmp(t.id, id) == 0) {
            hasId = true;
            inText = scanner.textBytes() > 4;  // more than "[1." before the anchor
          }
          if (depth == 0) {
            memcpy(name, t.name, sizeof(name));
            inner = t.after;
            depth = 1;
            if (t.empty) end = outerEnd = t.after;
          } else if (strcmp(t.name, name) == 0 && !t.empty) {
            depth += t.end ? -1 : 1;
            if (depth == 0) {
              end = t.start;
              outerEnd = t.after;
            }
          }
          return outerEnd == 0;
        });
        pos += m;
        // A heading, a chapter part or an anchor in running text is no note.
        if (name[0] == 'h' || strcmp(name, "body") == 0 || inText || pos - start > kMaxNoteBytes) {
          return NoteResult::NotANote;
        }
      }
      if (outerEnd == 0 || !hasId) continue;  // another id with the same hash
      // A list item without its bullet, a container without its own margins;
      // a paragraph with its tag (its class has the style).
      const bool whole = name[0] == 'p' || strcmp(name, "blockquote") == 0;
      *from = whole ? start : inner;
      *to = whole ? outerEnd : end;
      return *to > *from ? NoteResult::Opened : NoteResult::Failed;
    }
    at += n;
  }
  return NoteResult::Failed;
}

Reader::NoteResult Reader::openNote(size_t chapterIndex, const char* file, const char* id, const PanelBox& box, std::string* error) {
  endPage();
  dropPaused();
  panelPages_ = 0;
  struct Lean {
    Reader* r;
    ~Lean() {
      if (r != nullptr) r->endLean();
    }
  } lean{options_.leanMemory ? this : nullptr};
  if (!loadBook(error)) return NoteResult::Failed;
  const ZipEntry* found = file[0] != 0 ? book_.find(file) : book_.spineEntry(chapterIndex);
  if (found == nullptr) {
    *error = std::string("no file ") + file;
    return NoteResult::Failed;
  }
  // Copies: the index keeps an entry for a few lookups only.
  const std::string href = found->name;
  const char* path = href.c_str();
  ZipEntry entry = *found;
  entry.name = path;
  if (!isExtracted(entry) && !extractEntry(entry)) {
    *error = "cannot unzip the note file";
    return NoteResult::Failed;
  }
  uint32_t from = 0, to = 0;
  char index[48];
  noteIndexName(path, index, sizeof(index));
  const NoteResult result = ensureNoteIndex(entry, index) ? findNote(entry, index, id, &from, &to) : NoteResult::Failed;
  if (result != NoteResult::Opened) {
    *error = std::string(result == NoteResult::NotANote ? "not a note: " : "no note ") + id;
    return result;
  }
  PanelSource source;
  source.prefix = "<html xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:epub=\"http://www.idpf.org/2007/ops\"><body><div>";
  source.suffix = "</div></body></html>";
  source.store = store_;
  char name[48];
  extractName(entry, name, sizeof(name));
  source.file = name;
  source.from = from;
  source.length = to - from;
  return layoutPanel(source, path, true, box, error) ? NoteResult::Opened : NoteResult::Failed;
}

bool Reader::openPanelText(const std::string& xhtml, const PanelBox& box, std::string* error) {
  endPage();
  dropPaused();
  panelPages_ = 0;
  struct Lean {
    Reader* r;
    ~Lean() {
      if (r != nullptr) r->endLean();
    }
  } lean{options_.leanMemory ? this : nullptr};
  PanelSource source;
  source.prefix = "<html><body><div>";
  source.suffix = "</div></body></html>";
  source.text = &xhtml;
  source.length = static_cast<uint32_t>(xhtml.size());
  return layoutPanel(source, "panel.xhtml", false, box, error);
}

// Lays the panel's document out into its page file. The work block keeps the
// glyphs of the page under the panel: the page index and the XML parser use
// the heap here (a panel has few pages).
bool Reader::layoutPanel(PanelSource& source, const char* href, bool bookStyle, const PanelBox& box, std::string* error) {
  // As for a chapter: without the memory for all fonts, a note with boxes.
  for (panelMostFonts_ = CpFamily::kAllFonts;;) {
    family_->setMost(panelMostFonts_);
    if (memoryBelow(kRestMemory)) family_->rest();
    bool memory = true;
    if (layoutPanelOnce(source, href, bookStyle, box, error, &memory)) return true;
    if (memory || family_->fontsWanted() != 0 || family_->backups() == 0 || panelMostFonts_ == 0) return false;
    panelMostFonts_ = static_cast<uint8_t>(std::min<uint32_t>(panelMostFonts_, family_->backups()) / 2);
  }
}

bool Reader::layoutPanelOnce(PanelSource& source, const char* href, bool bookStyle, const PanelBox& box, std::string* error, bool* memory) {
  if (options_.leanMemory) loadLayoutFonts();
  else family_->beginLayout();
  const Options& options = box.options != nullptr ? *box.options : options_;
  LayoutParams params = params_;
  params.pageWidth = box.width;
  params.pageHeight = box.height;
  params.marginLeft = params.marginRight = box.marginX;
  params.marginTop = params.marginBottom = 0;
  if (box.options != nullptr) {
    params.baseSizePx = options.sizePx();
    setTextOptions(options, &params);
    if (options.hyphenate) loadHyphenation();
    params.hyphenator = options.hyphenate ? &hyphenator_ : nullptr;
  }
  if (box.sizePt > 0) params.baseSizePx = static_cast<uint16_t>((box.sizePt * 150 + 36) / 72);
  params.chapterFlags = 0;
  params.vertical = LayoutParams::Vertical::Off;  // a panel is low and wide
  params.stylesheet = bookStyle && options.bookStyle ? &sheet_ : nullptr;
  // The reader's settings, and no back links (they make no sense here).
  MemBlock sheetBlock;
  Arena sheetArena;
  CssStylesheet panelSheet;
  const std::string css = userStylesheetText(options) +
                          "[epub|type~=\"backlink\"],[role~=\"doc-backlink\"]{display:none !important}" + box.css;
  if (!sheetBlock.allocate(24 * sizeof(CssRule) + 24 * 24 + 48 * (sizeof(CssCompound) + sizeof(uint16_t)) + 64)) {
    *error = "not enough memory for the panel";
    return false;
  }
  sheetArena.init(sheetBlock.data(), sheetBlock.size());
  CssStylesheetBuilder builder;
  builder.begin(sheetArena, CssOrigin::User, 24, 48);
  builder.addText(css.data(), static_cast<uint32_t>(css.size()));
  panelSheet = builder.finish();
  params.userStylesheet = &panelSheet;

  ZipEntry entry;
  entry.name = href;
  entry.compressedSize = entry.uncompressedSize = static_cast<uint32_t>(source.size());
  entry.localHeaderOffset = ZipEntryReader::kRawHeaderOffset;
  MemBlock indexBlock;
  Arena indexArena;
  constexpr size_t kIndex = 7 * 1024;  // 4.5 KB fixed (anchors, write buffer) + 1 KB per 128 pages
  if (!fits(kIndex) || !indexBlock.allocate(kIndex)) {
    *error = "not enough memory for the panel's page index";
    return false;
  }
  indexArena.init(indexBlock.data(), indexBlock.size());
  initLayoutArena();
  PageCacheWriter writer;
  if (!writer.begin(*store_, kPanelFile, kPanelGeneration, indexArena)) {
    *error = "cannot write the panel's pages";
    return false;
  }
  writer.setMetrics(params_.fine);
  ChapterLayoutSession session;
  MemBlock ownBuffers;
  Arena ownArena;
  const ZipCatalog* zip = bookStyle ? &book_ : nullptr;
  BookStatus status = session.begin(*src_, zip, source, entry, href, params, layoutArena_, writer);
  if (status == BookStatus::OutOfMemory && fits(layoutBufferReserve()) && ownBuffers.allocate(layoutBufferReserve())) {
    session.abort();
    initLayoutArena();
    ownArena.init(ownBuffers.data(), ownBuffers.size());
    status = session.begin(*src_, zip, source, entry, href, params, layoutArena_, writer, nullptr, nullptr, &ownArena);
  }
  family_->setUsedKinds(0);
  while (status == BookStatus::Ok && !session.done()) status = session.step(8, restBetween, this);
  const uint32_t kinds = family_->usedKinds();
  if (family_->tablesMissing()) status = BookStatus::OutOfMemory;
  *memory = status != BookStatus::OutOfMemory;
  const uint32_t pages = session.pagesEmitted();
  writer.setTotalChars(session.totalChars());
  bool ok = status == BookStatus::Ok && pages > 0;
  if (ok) {
    ok = writer.finish();
  } else {
    store_->endWrite();
    store_->remove(kPanelFile);
  }
  session.abort();
  layoutArena_.reset();
  // A note is text of the book: its scripts count as those of a chapter do, so the next
  // opening has their fonts ready. A definition or a sample is not from the book.
  // After the page file: the store writes one file at a time.
  if (bookStyle) {
    addBookKinds(kinds);
    readyChanged_ = readyChanged_ || kindsChanged_;  // that file knows the fonts of the book
    saveBookKinds();
    saveReadyFile();
  }
  if (!ok) {
    *error = std::string("panel layout: ") + (status == BookStatus::Ok ? "no text" : bookStatusName(status));
    return false;
  }
  panelPages_ = pages;
  return true;
}

bool Reader::beginPanelPage(uint32_t page, int16_t top) {
  if (pageOpen_) endPage();
  if (page >= panelPages_) return false;
  panelRead_ = true;
  const bool ok = beginPage(0, page);
  panelRead_ = false;
  if (!ok) return false;
  // The panel's place on the screen: its layout starts at 0.
  auto* runs = const_cast<PageTextRun*>(openPage_.runs);
  int32_t bottom = 0;
  for (uint16_t r = 0; r < openPage_.runCount; ++r) {
    bottom = std::max<int32_t>(bottom, runs[r].baselineY + runs[r].sizePx / 3);
    runs[r].baselineY = static_cast<int16_t>(runs[r].baselineY + top);
  }
  auto* images = const_cast<PageImage*>(openPage_.images);
  for (uint16_t i = 0; i < openPage_.imageCount; ++i) {
    bottom = std::max<int32_t>(bottom, images[i].y + images[i].height);
    images[i].y = static_cast<int16_t>(images[i].y + top);
  }
  panelBottom_ = static_cast<int16_t>(bottom);
  return true;
}

Reader::PanelPlace Reader::placePanel(int16_t markTop, int16_t markBottom, int16_t areaTop, int16_t areaBottom,
                                      int16_t maxHeight) {
  PanelPlace p;
  p.areaTop = areaTop;
  p.areaBottom = areaBottom;
  p.atTop = markTop + markBottom > areaTop + areaBottom;
  // A gap at both sides of the rule.
  const int space = (p.atTop ? markTop - areaTop : areaBottom - markBottom) - 2 * PanelPlace::kGap;
  p.maxHeight = p.height = static_cast<int16_t>(std::min<int>(maxHeight, space));
  return p;
}

std::string Reader::cleanMarkup(const std::string& in, bool html) {
  std::string out;
  out.reserve(in.size() + in.size() / 8);
  const auto text = [&out](char c) {
    if (c == '<') out += "&lt;";
    else if (c == '>') out += "&gt;";
    else if (c == '&') out += "&amp;";
    else if (static_cast<uint8_t>(c) >= 0x20 || c == '\n' || c == '\t') out += c;  // no other control characters
  };
  if (!html) {
    // CrossPoint marks headword lines with \x01.
    bool bold = false, lineStart = true;
    for (const char c : in) {
      if (lineStart && c == '\x01') {
        out += "<b>";
        bold = true;
      } else if (c == '\n') {
        out += bold ? "</b><br/>" : "<br/>";
        bold = false;
        lineStart = true;
        continue;
      } else {
        text(c);
      }
      lineStart = false;
    }
    if (bold) out += "</b>";
    return out;
  }
  struct Known {
    const char* from;
    const char* to;
    bool block;
  };
  static const Known kKnown[] = {
      {"b", "b", false},       {"strong", "b", false},     {"i", "i", false},   {"em", "i", false},
      {"u", "u", false},       {"sup", "sup", false},      {"sub", "sub", false}, {"small", "small", false},
      {"big", "big", false},   {"span", "span", false},    {"p", "p", true},    {"div", "div", true},
      {"ul", "ul", true},      {"ol", "ol", true},         {"li", "li", true},  {"blockquote", "blockquote", true},
      {"h1", "h4", true},      {"h2", "h4", true},         {"h3", "h4", true},  {"h4", "h4", true},
      {"h5", "h4", true},      {"h6", "h4", true},         {"dl", "div", true}, {"dt", "div", true},
      {"dd", "blockquote", true}, {"tr", "div", true},     {"center", "div", true},
      // XDXF
      {"k", "b", false},       {"ex", "i", false},         {"def", "div", true}, {"tr_", "span", false},
  };
  constexpr size_t kMaxOpen = 24;
  const Known* open[kMaxOpen];
  size_t depth = 0;
  const auto closeTo = [&](size_t n) {
    while (depth > n) {
      --depth;
      out += "</";
      out += open[depth]->to;
      out += '>';
    }
  };
  for (size_t i = 0; i < in.size();) {
    const char c = in[i];
    if (c == '&') {
      // An entity stays when it has the form of one.
      size_t j = i + 1;
      while (j < in.size() && j - i < 12 && (isalnum(static_cast<unsigned char>(in[j])) || in[j] == '#')) ++j;
      if (j < in.size() && in[j] == ';' && j > i + 1) {
        out.append(in, i, j - i + 1);
        i = j + 1;
      } else {
        text(c);
        ++i;
      }
      continue;
    }
    const bool tag = c == '<' && i + 1 < in.size() &&
                     (isalpha(static_cast<unsigned char>(in[i + 1])) || in[i + 1] == '/' || in[i + 1] == '!' || in[i + 1] == '?');
    if (!tag) {
      text(c);
      ++i;
      continue;
    }
    if (in.compare(i, 4, "<!--") == 0) {
      const size_t e = in.find("-->", i + 4);
      i = e == std::string::npos ? in.size() : e + 3;
      continue;
    }
    const size_t e = in.find('>', i);
    if (e == std::string::npos) {  // a lone '<'
      text(c);
      ++i;
      continue;
    }
    size_t p = i + 1;
    const bool end = in[p] == '/';
    if (end) ++p;
    char name[12] = {};
    size_t n = 0;
    while (p < e && n + 1 < sizeof(name) && isalnum(static_cast<unsigned char>(in[p]))) {
      name[n++] = static_cast<char>(tolower(static_cast<unsigned char>(in[p++])));
    }
    const bool empty = in[e - 1] == '/';
    i = e + 1;
    if (strcmp(name, "br") == 0 || strcmp(name, "hr") == 0) {
      out += strcmp(name, "br") == 0 ? "<br/>" : "<hr/>";
      continue;
    }
    if (strcmp(name, "style") == 0 || strcmp(name, "script") == 0) {  // not text
      const std::string stop = std::string("</") + name;
      const size_t s = end ? std::string::npos : in.find(stop, i);
      if (s != std::string::npos) {
        const size_t g = in.find('>', s);
        i = g == std::string::npos ? in.size() : g + 1;
      }
      continue;
    }
    const Known* k = nullptr;
    for (const Known& known : kKnown) {
      if (strcmp(known.from, name) == 0) k = &known;
    }
    if (k == nullptr) {
      if (strcmp(name, "td") == 0 || strcmp(name, "th") == 0) out += ' ';  // table cells on one line
      continue;
    }
    if (end) {
      for (size_t d = depth; d > 0; --d) {
        if (strcmp(open[d - 1]->from, k->from) == 0) {
          closeTo(d - 1);
          break;
        }
      }
      continue;
    }
    if (empty) continue;
    if (k->block) {  // a block ends an open paragraph, a list item the item before it
      for (size_t d = depth; d > 0; --d) {
        if (strcmp(open[d - 1]->from, "p") == 0 || (strcmp(name, "li") == 0 && strcmp(open[d - 1]->from, "li") == 0)) {
          closeTo(d - 1);
          break;
        }
        if (strcmp(open[d - 1]->from, "ul") == 0 || strcmp(open[d - 1]->from, "ol") == 0) break;
      }
    }
    if (depth == kMaxOpen) continue;
    open[depth++] = k;
    out += '<';
    out += k->to;
    out += '>';
  }
  closeTo(0);
  return out;
}

// --- words ---------------------------------------------------------------------

namespace {

uint32_t decode(const char* text, uint32_t len, uint32_t& i) {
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

void encode(uint32_t cp, std::string* out) {
  if (cp < 0x80) {
    *out += static_cast<char>(cp);
  } else if (cp < 0x800) {
    *out += static_cast<char>(0xC0 | cp >> 6);
    *out += static_cast<char>(0x80 | (cp & 0x3F));
  } else if (cp < 0x10000) {
    *out += static_cast<char>(0xE0 | cp >> 12);
    *out += static_cast<char>(0x80 | (cp >> 6 & 0x3F));
    *out += static_cast<char>(0x80 | (cp & 0x3F));
  } else {
    *out += static_cast<char>(0xF0 | cp >> 18);
    *out += static_cast<char>(0x80 | (cp >> 12 & 0x3F));
    *out += static_cast<char>(0x80 | (cp >> 6 & 0x3F));
    *out += static_cast<char>(0x80 | (cp & 0x3F));
  }
}

bool isWordChar(uint32_t cp) {
  if (cp < 0x80) return (cp >= '0' && cp <= '9') || (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') || cp == '\'' || cp == '-';
  if (cp == 0x2019 || cp == 0xAD || cp == 0x2011) return true;        // apostrophe, soft and no-break hyphen
  if (cp < 0xC0) return cp == 0xAA || cp == 0xB5 || cp == 0xBA;
  if (cp == 0xD7 || cp == 0xF7 || cp == 0x964 || cp == 0x965) return false;  // the full stops of the Indic scripts too
  if (cp == 0x05BE || cp == 0x05C0 || cp == 0x05C3 || cp == 0x05C6) return false;  // Hebrew hyphen and stops
  if (cp == 0x060C || cp == 0x061B || cp == 0x061F || (cp >= 0x066A && cp <= 0x066D) || cp == 0x06D4) return false;  // Arabic
  if (cp >= 0x2000 && cp < 0x2C00) return false;                      // punctuation, arrows, symbols
  if (cp >= 0x3000 && cp < 0x3005) return false;                      // CJK punctuation
  if (cp >= 0x3008 && cp < 0x3021) return false;
  if (cp >= 0xFE10 && cp < 0xFE70) return false;
  if (cp >= 0xFF01 && cp < 0xFF10) return false;
  return true;
}

// CJK text has no spaces: each character is a "word" of its own.
bool isIdeograph(uint32_t cp) {
  return (cp >= 0x3400 && cp < 0xA000) || (cp >= 0xF900 && cp < 0xFB00) || (cp >= 0x20000 && cp < 0x32000);
}

}  // namespace

// An Arabic letter in the form of its place in the word: the layout makes these
// for a font without layout tables. 0: another character.
static uint32_t arabicLetter(uint32_t cp) {
  if (cp < 0xFB50 || cp > 0xFEF4 || (cp > 0xFBFF && cp < 0xFE80)) return 0;
  for (const auto& f : freeink::book::kArabForms) {
    for (const uint16_t form : f.forms) {
      if (form == cp) return f.base;
    }
  }
  return 0;
}

// The characters a drawn codepoint stands for: layout replaces letters by
// ligature, small-capital and figure glyphs.
void Reader::plainText(uint32_t cp, std::string* out) {
  static const char* const kLigatures[] = {"ff", "fi", "fl", "ffi", "ffl", "st", "st"};
  if (cp >= 0xFB00 && cp <= 0xFB06) {
    *out += kLigatures[cp - 0xFB00];
  } else if (cp >= 0xFEF5 && cp <= 0xFEFC) {  // lam and alef
    encode(0x644, out);
    encode(freeink::book::kArabLamAlef[(cp - 0xFEF5) / 2].alef, out);
  } else if (const uint32_t letter = arabicLetter(cp)) {
    encode(letter, out);
  } else if (smallCapsBlock::isReserved(cp)) {
    encode(smallCapsBlock::kLetters[cp - smallCapsBlock::PUA_BASE], out);
  } else if (cp - figureBlock::OLDSTYLE < 10) {
    *out += static_cast<char>('0' + (cp - figureBlock::OLDSTYLE));
  } else if (cp - figureBlock::NUMERATOR < 10 || cp - figureBlock::DENOMINATOR < 10) {
    *out += static_cast<char>('0' + (cp & 0xF));
  } else if (cp != 0xAD) {
    encode(cp, out);
  }
}

// Whether the text of a run goes to the left; a shaped Hebrew word has its glyphs
// from left to right, so it has no flag.
static bool goesLeft(const PageTextRun& run) {
  if (run.letterSpacingQ != freeink::book::kShapedRun) return run.rtl;
  const auto source = freeink::book::shapedSource(run.text, run.len);
  uint32_t i = 0;
  return source.bytes > 0 && freeink::book::indicText::isRtl(freeink::book::indicText::scriptOf(decode(source.text, source.bytes, i)));
}

// Letters of Hebrew or Arabic: words beside them can stand in another sequence
// than in the text, also when <bdo> turns the letters around.
static bool hasRtl(const PageTextRun& run) {
  if (run.rtl || goesLeft(run)) return true;
  for (uint32_t i = 0; run.letterSpacingQ != freeink::book::kShapedRun && i < run.len;) {
    const uint32_t cp = decode(run.text, run.len, i);  // also a run of marks without a letter
    if (freeink::book::bidi::isRtl(cp) || freeink::book::indicText::isRtl(freeink::book::indicText::scriptOf(cp))) return true;
  }
  return false;
}

bool Reader::openPageGoesLeft() const {
  uint32_t left = 0, all = 0;
  for (uint16_t r = 0; r < openPage_.runCount; ++r) {
    all += openPage_.runs[r].len;
    if (goesLeft(openPage_.runs[r])) left += openPage_.runs[r].len;
  }
  return left * 2 > all;
}

static bool lineHasRtl(const Page& page, uint32_t r) {
  const int16_t y = page.runs[r].baselineY;
  for (uint32_t k = r; k > 0 && page.runs[k - 1].baselineY == y; --k) {
    if (hasRtl(page.runs[k - 1])) return true;
  }
  for (uint32_t k = r + 1; k < page.runCount && page.runs[k].baselineY == y; ++k) {
    if (hasRtl(page.runs[k])) return true;
  }
  return false;
}

// The width of a run in 1/16 px: the way of the pen in PageRenderer::renderText.
static int32_t runWidth16(const PageTextRun& run, freeink::book::FineMetrics& fine, bool vertical) {
  if (run.combine) return run.sizePx * 16;
  int32_t width16 = 0;
  freeink::book::ShapedGlyph g;
  const bool shaped = run.letterSpacingQ == freeink::book::kShapedRun;
  for (uint32_t i = 0; shaped && freeink::book::readShaped(run.text, run.len, i, &g);) width16 += g.advance16;
  uint32_t prev = 0;
  for (uint32_t i = shaped ? run.len : 0; i < run.len;) {
    const uint32_t cp = decode(run.text, run.len, i);
    if (prev != 0) width16 += fine.kerning16(prev, cp, run.sizePx, run.styleFlags);
    width16 += fine.advance16(freeink::book::vertical::number(cp, vertical), run.sizePx, run.styleFlags) + run.letterSpacingQ * 4;
    prev = cp;
  }
  return width16;
}

void Reader::hideLinesOutside(int16_t from, int16_t to) {
  if (!pageOpen_) return;
  auto* runs = const_cast<PageTextRun*>(openPage_.runs);
  const uint16_t n = openPage_.runCount;
  if (openPage_.vertical) {  // each line goes over the edge: it ends or starts there, between two letters
    for (uint16_t r = 0; r < n; ++r) {
      PageTextRun& run = runs[r];
      const int32_t from16 = from * 16, to16 = to * 16, all16 = runWidth16(run, *params_.fine, true);
      if (run.x * 16 >= from16 && run.x * 16 + all16 <= to16) continue;
      const bool whole = run.combine || run.rtl || run.letterSpacingQ == freeink::book::kShapedRun;
      if (whole || run.x * 16 >= to16 || run.x * 16 + all16 <= from16) {
        run.styleFlags |= kStyleInvisible;
        continue;
      }
      int32_t pen16 = run.x * 16;
      uint32_t first = 0, end = 0, prev = 0;
      int32_t start16 = pen16;
      for (uint32_t i = 0; i < run.len;) {
        const uint32_t at = i, cp = decode(run.text, run.len, i);
        if (prev != 0) pen16 += params_.fine->kerning16(prev, cp, run.sizePx, run.styleFlags);
        prev = cp;
        if (pen16 < from16) first = i;
        const int32_t next16 = pen16 + params_.fine->advance16(freeink::book::vertical::number(cp, true), run.sizePx, run.styleFlags) + run.letterSpacingQ * 4;
        if (pen16 < from16) start16 = next16;
        if (at >= first && next16 <= to16) end = i;
        pen16 = next16;
      }
      if (end <= first) {
        run.styleFlags |= kStyleInvisible;
        continue;
      }
      run.text += first;
      run.len = static_cast<uint16_t>(end - first);
      run.x = static_cast<int16_t>(start16 / 16);
      run.kerns = nullptr;  // they count from the old start
      run.kernCount = 0;
      run.place = PageTextRun::kNoPlace;
    }
    return;
  }
  for (uint16_t i = 0; i < n; ++i) {
    // The line of a superscript: larger text, with its baseline a little lower.
    const PageTextRun* line = &runs[i];
    for (uint16_t k = 0; k < n; ++k) {
      const int up = runs[k].baselineY - runs[i].baselineY;
      if (runs[k].sizePx > line->sizePx && up > 0 && up < runs[k].sizePx * 3 / 4) line = &runs[k];
    }
    const int top = line->baselineY - line->sizePx * 15 / 16, bottom = line->baselineY + line->sizePx / 3;
    if (top < from || bottom > to) runs[i].styleFlags |= kStyleInvisible;
  }
}

// The place of each character of a run, and the place after it.
void Reader::runPlaces(const PageTextRun& run, std::vector<std::pair<uint32_t, uint32_t>>* out) const {
  out->clear();
  if (run.place == PageTextRun::kNoPlace) return;
  if (run.letterSpacingQ == freeink::book::kShapedRun) {  // each character of the book, not each glyph
    const uint32_t from = openPage_.firstChar + run.place;
    for (uint32_t k = 0; k < freeink::book::shapedSource(run.text, run.len).chars; ++k) out->push_back({from + k, from + k + 1});
    return;
  }
  std::vector<uint8_t> letters;  // a ligature is more than one character
  for (uint32_t i = 0; i < run.len;) {
    letters.push_back(static_cast<uint8_t>(freeink::book::letterKinds::lettersIn(decode(run.text, run.len, i))));
  }
  const auto* step = reinterpret_cast<const uint8_t*>(run.text + run.len);
  uint32_t left = *step++;
  uint32_t at = openPage_.firstChar + run.place;
  for (size_t k = 0; k < letters.size(); ++k) {
    for (; left > 0 && step[0] == k; --left, step += 2) {
      if (step[1] > 250) {  // a letter joined with its marks: more characters of the book; 255: a ligature that is one
        letters[k] = static_cast<uint8_t>(step[1] == 255 ? 1 : letters[k] + step[1] - 250);
        continue;
      }
      at += step[1];
      if (step[1] == 0) letters[k] = 0;  // the hyphen of a cut word
    }
    out->push_back({at, at + letters[k]});
    at += letters[k];
  }
}

// Thai, Lao, Khmer and Myanmar: words without a space between them.
static bool noSpaces(uint32_t cp) { return freeink::book::indicText::noSpaces(freeink::book::indicText::scriptOf(cp)); }

// Whether character `nth` (from 1) of the text is a danda, the full stop of these scripts, or another sign behind a word.
static bool isDandaAt(const freeink::book::ShapedSource& source, uint32_t nth) {
  uint32_t cp = 0;
  for (uint32_t i = 0; i < source.bytes && nth > 0; --nth) cp = decode(source.text, source.bytes, i);
  return freeink::book::indicText::isDanda(cp) || freeink::book::indicText::endsWord(cp) || cp == 0x05BE || cp == 0x05C0 || cp == 0x05C3 || cp == 0x05C6;
}

void Reader::openPageWords(std::vector<PageWord>* out) {
  out->clear();
  if (!pageOpen_) return;
  std::vector<std::pair<uint32_t, uint32_t>> places;
  for (uint16_t r = 0; r < openPage_.runCount; ++r) {
    const PageTextRun& run = openPage_.runs[r];
    if (run.styleFlags & kStyleInvisible) continue;
    runPlaces(run, &places);
    if (run.letterSpacingQ == freeink::book::kShapedRun) {
      // A word of an Indic script, or a part of one: with another style, or cut between two lines.
      const auto source = freeink::book::shapedSource(run.text, run.len);
      uint32_t chars = source.chars, width16 = 0;
      while (chars > 0 && isDandaAt(source, chars)) --chars;
      freeink::book::ShapedGlyph g;
      for (uint32_t i = 0; freeink::book::readShaped(run.text, run.len, i, &g);) width16 += static_cast<uint32_t>(g.advance16);
      const uint32_t from = places.empty() ? 0 : places[0].first, to = places.empty() ? 0 : from + chars;
      if (chars == 0) continue;
      const bool shapedBefore = r > 0 && openPage_.runs[r - 1].letterSpacingQ == freeink::book::kShapedRun;
      uint32_t start = 0;
      const bool wordOfItsOwn = noSpaces(decode(source.text, source.bytes, start));  // each run is a word of the word list
      if (shapedBefore && !wordOfItsOwn && !out->empty() && out->back().lastRun == r - 1 && out->back().baselineY == run.baselineY && out->back().to == from &&
          from < to) {
        out->back().lastRun = r;
        out->back().end = run.len;
        out->back().to = to;
        const int right = std::max(out->back().x + out->back().width, run.x + static_cast<int>(width16 / 16) + 1);
        out->back().x = std::min(out->back().x, run.x);  // Hebrew goes on at the left
        out->back().width = static_cast<int16_t>(right - out->back().x);
        continue;
      }
      PageWord word{};
      word.run = word.lastRun = r;
      word.end = run.len;
      word.x = run.x;
      word.width = static_cast<int16_t>(width16 / 16 + 1);
      word.baselineY = run.baselineY;
      word.sizePx = run.sizePx;
      word.from = from;
      word.to = to;
      out->push_back(word);
      continue;
    }
    size_t nth = 0;  // character of the run
    // The pen moves as in PageRenderer::renderText.
    int32_t pen16 = run.x * 16 + (run.rtl ? runWidth16(run, *params_.fine, openPage_.vertical) : 0);
    int32_t end16 = pen16;  // of the last character: its far side
    uint32_t prev = 0;
    uint16_t kernAt = 0;
    uint32_t skip = run.kernCount > 0 ? run.kerns[0] : UINT32_MAX;
    PageWord word{};
    bool open = false;
    int32_t from16 = 0;
    const auto close = [&](uint32_t end) {
      if (!open) return;
      open = false;
      word.lastRun = r;
      word.end = static_cast<uint16_t>(end);
      word.x = static_cast<int16_t>((run.rtl ? end16 : from16) / 16);
      word.width = static_cast<int16_t>((run.rtl ? from16 : pen16) / 16 - word.x + 1);
      // The second part of a word with two styles: directly after the first.
      const auto stopBefore = [&] {  // "word।word": two words
        const PageTextRun& b = openPage_.runs[r - 1];
        if (b.letterSpacingQ != freeink::book::kShapedRun) return false;
        const auto source = freeink::book::shapedSource(b.text, b.len);
        return isDandaAt(source, source.chars);
      };
      if (word.start == 0 && r > 0 && !out->empty() && !stopBefore()) {
        PageWord& w = out->back();
        const bool toLeft = goesLeft(run) && goesLeft(openPage_.runs[r - 1]);
        const int gap = toLeft ? w.x - (word.x + word.width) : word.x - (w.x + w.width);
        const auto join = [&] {
          const int right = std::max(w.x + w.width, word.x + word.width);
          w.x = std::min(w.x, word.x);
          w.width = static_cast<int16_t>(right - w.x);
        };
        // A drop cap and the rest of its word, on the first of its lines: one
        // word, unless the source has a space there ("A lamp"). The mark goes
        // over the letter and the rest of the word, on that line.
        const PageTextRun& cap = openPage_.runs[r - 1];
        if (w.lastRun == r - 1 && w.run == r - 1 && w.end == cap.len && cap.len <= 7 && cap.sizePx > run.sizePx * 3 / 2 &&
            (toLeft ? word.x < w.x : word.x > w.x) && word.baselineY <= w.baselineY && w.from < w.to && word.from == w.to) {
          w.lastRun = r;
          w.end = word.end;
          w.to = word.to;
          join();
          w.baselineY = word.baselineY;
          w.sizePx = word.sizePx;
          return;
        }
        // In a line with two directions, words can touch that have a space between
        // them in the text: there the places decide.
        // Between numbers and Latin words, one character can be a soft hyphen.
        const bool places = w.from < w.to && word.from < word.to && word.from != w.to;
        const bool apart = places && (hasRtl(run) || hasRtl(openPage_.runs[r - 1]) || ((word.from > w.to ? word.from - w.to : w.to - word.from) > 1 && lineHasRtl(openPage_, r)));
        if (w.lastRun == r - 1 && w.end == openPage_.runs[r - 1].len && w.baselineY == word.baselineY && gap >= -2 &&
            gap <= 1 && !apart) {
          uint32_t at = 0, last = 0;
          const uint32_t first = decode(run.text, run.len, at);
          const PageTextRun& before = openPage_.runs[r - 1];
          for (uint32_t k = 0; k < before.len;) last = decode(before.text, before.len, k);
          if (!isIdeograph(first) && !isIdeograph(last)) {
            w.lastRun = r;
            w.end = word.end;
            if (word.from < word.to) {  // text from ::after has no place
              w.from = w.from < w.to ? std::min(w.from, word.from) : word.from;
              w.to = std::max(w.to, word.to);
            }
            join();
            return;
          }
        }
      }
      out->push_back(word);
    };
    for (uint32_t i = 0; i < run.len;) {
      const uint32_t at = i;
      const uint32_t cp = decode(run.text, run.len, i);
      int32_t kern = 0;
      if (skip == 0) {
        kern = static_cast<int8_t>(run.kerns[kernAt * 2 + 1]);
        ++kernAt;
        skip = kernAt < run.kernCount ? run.kerns[kernAt * 2] : UINT32_MAX;
      } else if (skip != UINT32_MAX) {
        --skip;
      }
      bool inWord = isWordChar(cp);
      if (cp == 0x05F3 || cp == 0x05F4) {  // a sign of an abbreviation inside a word, a quotation mark beside it
        uint32_t next = i;
        inWord = open && (cp == 0x05F3 || (i < run.len && freeink::book::bidi::isRtl(decode(run.text, run.len, next))));
      }
      if (!inWord || (open && isIdeograph(cp)) || (open && isIdeograph(prev))) close(at);
      if (prev != 0) {
        if (run.kerns == nullptr) kern = params_.fine->kerning16(prev, cp, run.sizePx, run.styleFlags);
        pen16 += run.rtl ? -kern : kern;
      }
      if (inWord && !open) {
        open = true;
        from16 = pen16;
        word = PageWord{};
        word.run = r;
        word.start = static_cast<uint16_t>(at);
        word.baselineY = run.baselineY;
        word.sizePx = run.sizePx;
        word.from = places.empty() ? 0 : places[nth].first;
        word.to = places.empty() ? 0 : places[nth].second;
      }
      const int32_t advance16 = run.combine ? run.sizePx * 16 / std::max<int32_t>(1, run.len)
                                            : params_.fine->advance16(freeink::book::vertical::number(cp, openPage_.vertical), run.sizePx, run.styleFlags) + run.letterSpacingQ * 4;
      pen16 += run.rtl ? -advance16 : advance16;
      end16 = pen16;
      prev = cp;
      if (open && !places.empty()) {
        word.from = std::min(word.from, places[nth].first);
        word.to = std::max(word.to, places[nth].second);
      }
      ++nth;
    }
    close(run.len);
    // A hyphen at the end of a line: a cut word, or one with its own hyphen.
    if ((prev == '-' || prev == 0x2010) && !out->empty() && out->back().lastRun == r &&
        (r + 1 == openPage_.runCount || openPage_.runs[r + 1].baselineY != run.baselineY)) {
      out->back().hyphen = true;
    }
  }
  // The page with vertical lines stands up: a word goes down from its top.
  for (PageWord& w : *out) {
    if (!openPage_.vertical) break;
    const int top = w.x, length = w.width;
    w.x = static_cast<int16_t>(options_.pageWidth - w.baselineY - w.sizePx * (100 - freeink::book::vertical::kTopPct) / 100);
    w.width = static_cast<int16_t>(w.sizePx);
    w.height = static_cast<int16_t>(length);
    w.baselineY = static_cast<int16_t>(top + w.sizePx * 7 / 8);
  }
}

void Reader::openPageWiden(uint32_t* from, uint32_t* to) const {
  if (!pageOpen_) return;
  std::vector<std::pair<uint32_t, uint32_t>> places;
  std::vector<std::pair<uint32_t, uint32_t>> marks;  // places of the punctuation, in the sequence of the text
  for (uint16_t r = 0; r < openPage_.runCount; ++r) {
    const PageTextRun& run = openPage_.runs[r];
    runPlaces(run, &places);
    if (run.letterSpacingQ == freeink::book::kShapedRun) {
      const auto source = freeink::book::shapedSource(run.text, run.len);
      for (size_t k = source.chars; k > 0 && k <= places.size() && isDandaAt(source, static_cast<uint32_t>(k)); --k) marks.push_back(places[k - 1]);
      continue;
    }
    size_t nth = 0;
    for (uint32_t i = 0; i < run.len && nth < places.size(); ++nth) {
      const uint32_t cp = decode(run.text, run.len, i);
      const bool space = cp == ' ' || cp == 0xA0 || (cp >= 0x2000 && cp <= 0x200B) || cp == 0x202F || cp == 0x3000;
      const bool dash = cp == 0x2E3A || cp == 0x2E3B || (cp >= 0x2012 && cp <= 0x2015);
      if (!space && !dash && !isWordChar(cp) && places[nth].first < places[nth].second) marks.push_back(places[nth]);
    }
  }
  std::sort(marks.begin(), marks.end());
  for (const auto& mark : marks) {
    if (mark.first == *to) *to = mark.second;
  }
  for (size_t k = marks.size(); k > 0; --k) {
    if (marks[k - 1].second == *from) *from = marks[k - 1].first;
  }
}

uint32_t Reader::openPageEnd() const {
  uint32_t end = openPage_.firstChar;
  std::vector<std::pair<uint32_t, uint32_t>> places;
  for (uint16_t r = openPage_.runCount; pageOpen_ && r > 0 && end == openPage_.firstChar; --r) {
    runPlaces(openPage_.runs[r - 1], &places);
    for (const auto& place : places) end = std::max(end, place.second);
  }
  return end;
}

// The runs hold no spaces where the layout stretched them. The places tell
// where the source has more: white space, when the page shows a gap there.
bool Reader::openPageText(uint32_t from, uint32_t to, std::string* out, bool lines) const {
  if (!pageOpen_) return false;
  std::vector<std::pair<uint32_t, uint32_t>> places;
  const PageTextRun* before = nullptr;
  uint32_t end = 0, last = 0;  // of the text so far: its place, its last character
  bool cut = false;
  for (uint16_t r = 0; r < openPage_.runCount; ++r) {
    const PageTextRun& run = openPage_.runs[r];
    if (run.styleFlags & kStyleInvisible) continue;
    runPlaces(run, &places);
    if (places.empty()) continue;
    std::string text;
    size_t nth = 0;
    uint32_t first = UINT32_MAX, runEnd = 0, lastHere = 0, firstHere = 0;
    bool cutHere = false;
    const bool shaped = run.letterSpacingQ == freeink::book::kShapedRun;
    const auto source = shaped ? freeink::book::shapedSource(run.text, run.len) : freeink::book::ShapedSource{run.text, 0, 0};
    const uint32_t bytes = shaped ? source.bytes : run.len;
    for (uint32_t i = 0; i < bytes && nth < places.size(); ++nth) {
      const uint32_t cp = decode(source.text, bytes, i);
      const auto [a, b] = places[nth];
      if (a == b) {
        cutHere = i >= bytes;
        continue;
      }
      if (a < from || a >= to) continue;
      std::string one;
      plainText(cp, &one);
      text += one;
      if (firstHere == 0) firstHere = cp;
      lastHere = cp;
      first = std::min(first, a);
      runEnd = std::max(runEnd, b);
    }
    if (text.empty()) continue;
    if (lines && run.startsLine && (before != nullptr ? out->size() > 0 : from < first)) {
      while (out->size() > 0 && out->back() == ' ') out->pop_back();
      *out += '\n';
    } else if (before != nullptr && !cut) {
      const int size = std::max(before->sizePx, run.sizePx);
      const bool toLeft = goesLeft(*before) || goesLeft(run);  // the text can go on at the left
      const bool dropCap = before->len <= 7 && before->sizePx > run.sizePx * 3 / 2 && (toLeft ? run.x < before->x : run.x > before->x);
      const bool raised = ((before->styleFlags | run.styleFlags) & StyleSuperscript) != 0;
      const bool newLine = !dropCap && ((run.x < before->x && !toLeft) || std::abs(run.baselineY - before->baselineY) > size * 4 / 5);
      bool space = false;
      if (newLine) {
        // No white space in the source: a new block, or a break inside a word.
        const auto joins = [](uint32_t cp) {
          return cp == '-' || cp == '/' || cp == 0x05BE || (cp >= 0x3000 && cp <= 0x30FF) || cp == 0x2010 || (cp >= 0x2012 && cp <= 0x2015) || cp == 0x2026 ||
                 isIdeograph(cp) || noSpaces(cp);
        };
        // "word<U+2060>—word": one character more in the source, but no space.
        const bool joined = first == end + 1 && firstHere == 0x2014 && text.size() > 3 && text[3] != ' ';
        space = (first > end && !joined) || (first <= end && !(raised || joins(last) || joins(firstHere)));
      } else if (dropCap) {
        space = first > end;  // "A lamp": the page shows no space there
      } else if (first > end) {
        const int32_t least = noSpaces(last) && noSpaces(firstHere) ? size * 16 / 5 : size * 3 / 2;  // a tenth of an em, or a fifth
        const int32_t end16 = before->x * 16 + runWidth16(*before, *params_.fine, openPage_.vertical);
        space = run.x * 16 > end16 + least || (toLeft && before->x * 16 > run.x * 16 + runWidth16(run, *params_.fine, openPage_.vertical) + least);
      }
      if (space && out->size() > 0 && out->back() != ' ' && text[0] != ' ') *out += ' ';
    }
    if (out->size() > 0 && out->back() == '\n') text.erase(0, text.find_first_not_of(' '));
    *out += text;
    before = &run;
    end = runEnd;
    last = lastHere;
    cut = cutHere;
  }
  return cut;
}

std::string Reader::openPageWordText(const PageWord& word) const {
  std::string s;
  if (!pageOpen_ || word.run >= openPage_.runCount) return s;
  for (uint32_t r = word.run; r <= word.lastRun && r < openPage_.runCount; ++r) {
    const PageTextRun& run = openPage_.runs[r];
    const uint32_t end = r == word.lastRun ? word.end : run.len;
    if (run.letterSpacingQ == freeink::book::kShapedRun) {
      const auto source = freeink::book::shapedSource(run.text, run.len);
      uint32_t chars = source.chars, i = 0;
      while (chars > 0 && isDandaAt(source, chars)) --chars;
      for (; chars > 0 && i < source.bytes; --chars) decode(source.text, source.bytes, i);
      s.append(source.text, i);
      continue;
    }
    for (uint32_t i = r == word.run ? word.start : 0; i < end && i < run.len;) {
      std::string one;
      plainText(decode(run.text, run.len, i), &one);
      s += one;
    }
  }
  return s;
}

}  // namespace xo

