// A family of TTF or OTF files as fonts for the engine. Each size looks like a
// .cpfont file (FontFileSource). Two kinds of files make that fast:
//
//   index   one for the family, made once: the characters, their glyphs and
//           widths, kerning classes, small capitals, figures, ligatures
//   images  one for each size: it grows. A letter is drawn when a page needs it
//           for the first time, then it is read from here, as from a .cpfont.
//
// The drawing is in raster/ (from Witch Reader: a small TrueType and CFF
// loader, a stem fitter, and FreeType's rasterizer). FILE-FORMATS.md has the files.
#pragma once

#include <CpFont.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "TtfNames.h"
#include "TtfTables.h"

namespace xo {

struct TtfSource {
  std::string path;
  uint8_t style = 0;      // 0 regular, 1 bold, 2 italic, 3 bold italic
  bool fallback = false;  // only for characters that the family does not have
  uint32_t far = 0;       // of its weight from 400 or 700: a folder can have Light and Regular
  bool mono = false;      // its ASCII letters are the ones for code (text/MonoBlock.h)
  uint32_t size = 0;
  uint32_t stamp = 0;     // the time of the last change, or 0
};

class TtfStorage {
 public:
  virtual ~TtfStorage() = default;
  virtual std::unique_ptr<TtfFile> openFont(const std::string& path) = 0;
  // The files of the family. `create`: an empty one.
  virtual std::unique_ptr<TtfFile> open(const std::string& name, bool create) = 0;
  virtual bool rename(const std::string& from, const std::string& to) = 0;
  virtual void progress(uint32_t percent) { (void)percent; }  // while the index is made
  // As FontFileSource::map, for a part of a file of the family.
  virtual const uint8_t* map(TtfFile& file, uint32_t offset, uint32_t len, uint32_t key) {
    (void)file, (void)offset, (void)len, (void)key;
    return nullptr;
  }
  virtual void unmap(const uint8_t* data) { (void)data; }
};

// Which of these letters (at most 32) a font file has: a bit for each. It needs
// about 5 KB of memory for a moment. `shapes`: its layout tables can be used.
uint32_t ttfLetters(const std::function<bool(uint32_t at, void* dst, uint32_t len)>& read, uint32_t size, const uint32_t* letters, int count, bool* shapes);
// The most bytes of layout tables that a font may have: four places of the X4's flash.
constexpr uint32_t kMostShaping = 512 * 1024;

class TtfFamily : public std::enable_shared_from_this<TtfFamily> {
 public:
  // Fills in the style of a file from its name (Bitter-BoldItalic.ttf). False: no TTF or OTF font.
  static bool describe(const std::string& fileName, TtfSource* out);

  struct Memory {
    size_t (*left)() = nullptr;     // free bytes; nullptr: enough
    size_t (*largest)() = nullptr;  // the largest free piece
    uint32_t (*clockUs)() = nullptr;
    bool (*stop)() = nullptr;  // asked while the index is made: true ends it, without an index
    // While the index is made: a block for the pages of the font (the frame buffer
    // of the X4). Without it they take up to 52 KB of the heap.
    uint8_t* block = nullptr;
    uint32_t blockBytes = 0;
  };
  // For a variable font: the weight of the text and of bold, 100 to 1000.
  struct Weights {
    uint16_t text = 400, bold = 700;
    bool operator==(const Weights& o) const { return text == o.text && bold == o.bold; }
  };
  // The index of these fonts exists and fits: open() will not make it.
  static bool ready(std::shared_ptr<TtfStorage> storage, std::vector<TtfSource> sources, const Weights& weights);
  // Reads the index, or makes it.
  static std::shared_ptr<TtfFamily> open(std::shared_ptr<TtfStorage> storage, std::vector<TtfSource> sources, const Memory& memory,
                                         const Weights& weights, std::string* error);
  ~TtfFamily();
  // Adds the sizes for a text size: the text, notes, headings, drop caps. The number of sizes.
  // `reopen`: opens this family again. Then nobody keeps it, and it is closed while no
  // text uses its sizes (CpFamily::rest).
  using Reopen = std::function<std::shared_ptr<TtfFamily>()>;
  int addTo(CpFamily& family, int readingPt, Reopen reopen = {});
  // Adds these sizes. `prefix`: of the files with their letters. Two users of a font at
  // the same time (a book and the menus) must not write to the same files.
  int addSizes(CpFamily& family, const int* sizes, size_t count, int readingPt, const char* prefix, Reopen reopen = {});

  // Asked before each new letter: true ends the work, and the letters that are
  // left stay unknown. For letters that nobody waits for.
  void setInterrupt(std::function<bool()> stop) { stop_ = std::move(stop); }

  struct Stats {
    uint32_t drawn = 0, failed = 0;  // letters
    uint32_t drawUs = 0, storeUs = 0;
    uint32_t indexMs = 0;            // 0: the index was there
  };
  const Stats& stats() const { return stats_; }
  // The weights of a variable font; false: its weight is fixed.
  bool range(uint32_t* least, uint32_t* most) const {
    *least = head_.least;
    *most = head_.most;
    return head_.most > head_.least;
  }

  static constexpr uint32_t kStyles = 4;
  static constexpr uint32_t kSourcesOfStyle = 4;

  // The index of the glyph for the character at `index` in the form of a region
  // (letterKinds::Region) or for vertical lines; -1: the font has no other form.
  int32_t form(uint32_t style, uint32_t index, uint32_t region, bool upright);
  bool inMiddle(uint32_t style, uint32_t cp, uint32_t region) const;
  int32_t glyphAt(uint32_t style, uint32_t index);  // the glyph of the font file; for tests
  int32_t indexOf(uint32_t style, uint32_t cp);     // of a character, slow; for tests

 private:
  class Size;
  struct Raster;
  struct StyleHead {
    uint32_t entriesAt, rangesAt, originAt, leftAt, rightAt, matrixAt, ligaturesAt, sameAt;
    uint32_t shapingAt, shapingBytes, shapingKey;  // a small font with the layout tables; 0 bytes: none
    uint32_t glyphs;
    uint32_t formsFrom, formsLetters;  // the letters that can have another form
    uint32_t formsAt, formsFirst;  // other forms of characters (regions, vertical lines); the glyphs from formsFirst on. 0: none
    uint16_t ranges, left, right;
    uint8_t leftClasses, rightClasses, ligatures;
    uint8_t sources;                     // 0: the family has no such style
    uint8_t file[kSourcesOfStyle];
    uint8_t made[kSourcesOfStyle];       // 1: bold made from the regular font, 2: italic
    uint16_t weight[kSourcesOfStyle];    // of a variable font, else 0
    uint16_t smallScale;                 // of capitals as small capitals, 1/16384
    int16_t ascender, descender, height;
    uint16_t capHeight;
    uint16_t flags;                      // of the .cpfont: small capitals, figures
    // For each region (one bit): the full stop, and the colon, stand in the middle
    // of their space, as in Taiwan. Else at its start, with free space behind them.
    uint8_t stopInMiddle, colonInMiddle;
  };
  struct IndexHead {
    char magic[4];
    uint32_t version, identity, bytes;
    uint16_t least, most;  // weights of a variable font, else 0
    Weights weights;       // which this index is for
    uint16_t upem[12];
    StyleHead styles[kStyles];
    uint32_t hash;  // of everything before
  };
  struct Run {  // glyphs that come from the same source
    uint32_t first;
    uint8_t source;
    bool scaled;
    bool upright;  // a glyph of the shaper: no made italic
    static Run of(uint32_t first, uint8_t origin) { return {first, static_cast<uint8_t>(origin & 0x0F), (origin & 0x80) != 0, (origin & 0x40) != 0}; }
  };

  TtfFamily(std::shared_ptr<TtfStorage> storage, std::vector<TtfSource> sources, const Memory& memory, const Weights& weights);
  static void order(std::vector<TtfSource>& sources);
  uint32_t weightOf(const TtfSource& s, bool bold) const;
  // `whole`: also what the family keeps in memory.
  bool readIndex(bool whole);
  bool readIndex(const std::string& name, bool whole);
  std::string fileName(const char* name) const;  // each weight has its own files
  bool makeIndex(std::string* error);
  // `ready`: the four styles; the ones before `style` are complete.
  uint8_t effort_ = 0;  // TtfLayoutTables::Effort, from style to style while the index is made
  void measureStops(StyleHead* head);
  bool makeStyle(TtfFile& out, uint32_t* at, uint32_t style, StyleHead* ready, std::string* error);
  static uint32_t ppemOf(int pt) { return (static_cast<uint32_t>(pt) * 64 * 150 + 36) / 72; }
  uint32_t ppem(const StyleHead& s, int pt, bool scaled) const;
  Run runOf(uint32_t style, uint32_t index) const;

  uint32_t advance(const StyleHead& s, const Run& run, uint32_t units, int pt) const;

  bool beginDraw();
  void endDraw();
  void closeFont();  // the file stays open from page to page
  // Letters that must be equally high. Chinese characters and other scripts are not in a
  // group: the heights of "o" and "O" would move their strokes.
  enum class Group : uint8_t { Other, Letters, SmallCapitals, Figures };
  bool draw(uint32_t style, const Run& run, uint16_t glyph, int pt, Group group, uint8_t* record, const uint8_t** image);
  Group groupOf(uint32_t style, uint32_t index);
  uint16_t ownGlyph(uint32_t style, uint32_t cp, uint8_t source);  // 0: another source has it, or none
  struct GroupPart {
    uint32_t from;  // from this character on, until the next part
    Group group;
  };
  // The private characters: small capitals, old-style figures, ligatures, letters for code.
  static constexpr GroupPart kGroups[] = {{0, Group::Letters},        {0x30, Group::Figures},   {0x3A, Group::Letters}, {0x590, Group::Other},
                                          {0x1E00, Group::Letters},   {0x2000, Group::Other},   {0xE800, Group::SmallCapitals},
                                          {0xEB00, Group::Letters},   {0xEC80, Group::Other},   {0xFB00, Group::Letters}, {0xFB07, Group::Other}};
  // Their first glyphs in one style: new letters come style after style.
  uint32_t groupStart_[sizeof(kGroups) / sizeof(kGroups[0])] = {};
  uint32_t groupStyle_ = UINT32_MAX;

  std::shared_ptr<TtfStorage> storage_;
  std::vector<TtfSource> sources_;
  Memory memory_;
  Weights weights_;
  uint32_t identity_ = 0;  // of the font files
  uint32_t widths() const;  // of the pages: the font and the weight
  uint32_t images() const;  // of the pictures: also their version
  IndexHead head_{};
  std::unique_ptr<TtfFile> index_;
  std::vector<Run> runs_[kStyles];
  // One bit for each kSame glyphs: all of them are 1 em wide. So the layout of
  // a Chinese or Japanese text reads no widths from the card.
  static constexpr uint32_t kSame = 64;
  std::vector<uint8_t> same_[kStyles];
  bool allSame(uint32_t style, uint32_t first, uint32_t count) const {
    for (uint32_t k = first / kSame; k <= (first + count - 1) / kSame; ++k) {
      if (k / 8 >= same_[style].size() || (same_[style][k / 8] >> k % 8 & 1) == 0) return false;
    }
    return count > 0;
  }
  // The last answers of form(): kana and common characters are on each page, and
  // a page asks for them at each draw. 4 KB, only for a font with forms.
  struct KnownForm {
    uint32_t key = 0;   // the letter, the style, the region; 0: free
    int32_t index = -1;
  };
  static constexpr uint32_t kKnownForms = 512;
  std::unique_ptr<KnownForm[]> knownForms_;
  int32_t findForm(uint32_t style, uint32_t index, uint32_t region, bool upright);
  // The tables of the forms that were asked for last.
  const StyleHead* formsOf_ = nullptr;
  uint32_t formsRegion_ = 0, formsTable_[2] = {};
  std::unique_ptr<Raster> raster_;
  std::function<bool()> stop_;
  Stats stats_;
};

}  // namespace xo
