// xo-check: looks for pages that are wrong, not only different. It lays a
// book out as the CrossPoint firmware does, computes the ink of every letter
// of every page, and compares the lines with what the layout wanted.
//
//   xo-check [--size PT] [--cpfont DIR] [--out DIR] [--png N] BOOK.epub
//
// Kinds of faults:
//   chapter   a chapter has an error, or a page does not open
//   empty     a chapter has no pages (some books have files with no content)
//   blank     a page has no text and no image
//   edge      a justified line ends more than 4 px before the right edge
//   over      a line ends more than 4 px after the right edge
//   lone      one word alone on a justified line, although the next one fits
//   early     a line that is not justified ends although the next word fits
//   cut       a word of at most 14 letters is cut at the end of a line, without a hyphen
//   touch     letters of two lines have ink on the same pixels (6 or more)
//   near      a drop cap has less than 2 px to a letter of another line
//   outside   ink of letters outside the page
//   frame     an image or a border outside the page
//   high      ink more than 10 px above the text area
//   low       a line of text below the text area
//   onimage   text over an image or over a border
//   missing   no font has the character (a box shows)
//
// Output: "F kind chapter page x y w h text" for the first faults of each
// kind (--examples), "M U+xxxx count" for missing characters, "P kind pages" (how many pages
// have such a fault) and one line "S" with the totals. --png N: the first N faults of each kind as pictures.
// scripts/check-pages.py runs it on many books.
#include "../core/reader.h"

#include <text/Vertical.h>
#include <text/Bidi.h>
#include <text/Indic.h>
#include <text/MissingGlyph.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include <sys/stat.h>

#include "../core/png.h"

using namespace freeink::book;

namespace {

bool printLines = false;  // --lines: "L baseline letters", from left to right (tests/bidi/order.py)
std::unordered_map<uint32_t, LineIntent> intents;  // of the chapter, by place

uint32_t decode(const char* s, uint32_t len, uint32_t& i) {
  const auto b = [&](uint32_t k) { return static_cast<uint8_t>(k < len ? s[k] : 0); };
  const uint8_t c = b(i);
  if (c < 0x80) return ++i, c;
  if (c < 0xE0) return i += 2, (c & 31u) << 6 | (b(i - 1) & 63u);
  if (c < 0xF0) return i += 3, (c & 15u) << 12 | (b(i - 2) & 63u) << 6 | (b(i - 1) & 63u);
  return i += 4, (c & 7u) << 18 | (b(i - 3) & 63u) << 12 | (b(i - 2) & 63u) << 6 | (b(i - 1) & 63u);
}

struct Ink {
  bool known = false;
  int w = 0, h = 0, x = 0, y = 0;
  std::vector<std::pair<int16_t, int16_t>> pixels;  // with ink in black and white (>= 50 %)
};

struct Letter {
  uint32_t cp;
  int32_t from16, to16;
  bool code = false;  // monospace
};

struct Line {
  const LineIntent* intent = nullptr;
  int32_t x = 0, baseline = 0, size = 0;
  std::vector<Letter> letters;
  std::string text;
  int32_t reading16 = 0;  // the end of the last ruby reading above it
  int32_t end16() const { return letters.empty() ? x * 16 : letters.back().to16; }
};

struct Fault {
  std::string kind;
  int x, y, w, h;
  std::string text;
};

class Checker {
 public:
  Checker(xo::Reader& reader, int width, int height) : reader_(reader), w_(width), h_(height), owner_(size_t(width) * height) {
    family_ = const_cast<xo::CpFamily*>(reader.cpfont());
  }

  void page(const Page& page, std::vector<Fault>* faults) {
    faults_ = faults;
    lines_.clear();
    large_.clear();
    // Vertical lines: all is checked on the page that lies on its side.
    vertical_ = page.vertical;
    const auto& o = reader_.options();
    w_ = vertical_ ? o.pageHeight : o.pageWidth, h_ = vertical_ ? o.pageWidth : o.pageHeight;
    top_ = vertical_ ? reader_.params().marginRight : reader_.params().marginTop;
    bottom_ = h_ - (vertical_ ? reader_.params().marginLeft : reader_.params().marginBottom);
    images_.assign(page.images, page.images + page.imageCount);
    for (PageImage& i : images_) {
      if (!vertical_) break;
      const int16_t x = i.y, y = static_cast<int16_t>(h_ - i.x - i.width);
      std::swap(i.width, i.height);
      i.x = x, i.y = y;
    }
    std::fill(owner_.begin(), owner_.end(), 0);
    bool ink = page.imageCount > 0;
    for (uint16_t r = 0; r < page.runCount; ++r) {
      const PageTextRun& run = page.runs[r];
      assign(page, run);
      ink = draw(run) || ink;
    }
    if (!ink) add("blank", 0, 0, w_, h_, "");
    for (const PageImage& i : images_) {
      if (i.x < 0 || i.y < 0 || i.x + i.width > w_ || i.y + i.height > h_) add("frame", i.x, i.y, i.width, i.height, "image");
    }
    for (const auto& [run, id] : large_) near(*run, id);
    for (const Line& l : lines_) {
      if (!printLines) break;
      std::vector<std::pair<int32_t, uint32_t>> order;
      for (const Letter& c : l.letters) order.push_back({c.from16, c.cp});
      std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
      printf("L %d", l.baseline);
      for (const auto& [x, cp] : order) printf(" %x", cp);
      printf("\n");
    }
    for (size_t k = 0; k < lines_.size(); ++k) checkLine(lines_[k], k + 1 < lines_.size() ? &lines_[k + 1] : nullptr);
  }

  uint64_t lines = 0, checked = 0, wide = 0;
  std::map<uint32_t, uint32_t> missing;

 private:
  static bool letter(uint32_t cp) {
    return (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') || (cp >= 0xC0 && cp < 0x2000 && cp != 0xD7 && cp != 0xF7);
  }

  void add(const char* kind, int x, int y, int w, int h, const std::string& text) {
    faults_->push_back({kind, x, y, w, h, text});
  }

  // The line of a run: a new one where the layout started one, else the last
  // one when the run is beside it.
  void assign(const Page& page, const PageTextRun& run) {
    // The reading of a ruby, above its line: ink, but not a part of the line.
    above_ = (run.styleFlags & StyleSuperscript) != 0 && !lines_.empty() && run.sizePx <= lines_.back().size * 3 / 4 &&
             lines_.back().baseline - run.baselineY > lines_.back().size * 6 / 10;
    if (above_) return;
    const LineIntent* intent = nullptr;
    if (run.place != PageTextRun::kNoPlace) {
      const auto it = intents.find(page.firstChar + run.place);
      if (it != intents.end()) intent = &it->second;
    }
    // "3" and "." of a list number, in text from right to left.
    if (intent == nullptr && run.place == PageTextRun::kNoPlace && !lines_.empty() && lines_.back().intent == nullptr && !lines_.back().letters.empty() &&
        lines_.back().baseline == run.baselineY && std::abs(run.x - lines_.back().x) < run.sizePx * 3) {
      return;
    }
    if (intent == nullptr && !lines_.empty()) {
      const Line& last = lines_.back();
      // Another table cell. One that starts with generated text ("(") has no place.
      const bool beside = last.intent != nullptr && run.x > last.x + last.intent->width + (run.place == PageTextRun::kNoPlace ? -1 : 2);
      if (!beside && std::abs(run.baselineY - last.baseline) < std::max<int>(last.size, run.sizePx) * 2 / 3 &&
          (run.x * 16 >= last.end16() - last.size * 9 || (last.intent != nullptr && last.intent->bidi))) {  // kerning can move it back, as in P.’s, and 」 moves half an em into the space of 。
        return;
      }
    }
    // Generated text at the start of a line has no place: the line is known at
    // the first run that has one.
    if (intent != nullptr && !lines_.empty() && lines_.back().intent == nullptr && !lines_.back().letters.empty() &&
        lines_.back().baseline == run.baselineY && intent->bidi && std::abs(run.x - lines_.back().x) < intent->width + run.sizePx * 3) {
      lines_.back().intent = intent;
      return;
    }
    if (intent != nullptr && !lines_.empty() && lines_.back().intent == nullptr && !lines_.back().letters.empty() &&
        lines_.back().baseline == run.baselineY && run.x * 16 >= lines_.back().end16() - run.sizePx * 6 && run.x * 16 <= lines_.back().end16() + run.sizePx * 48) {
      lines_.back().intent = intent;
      return;
    }
    lines_.push_back({});
    Line& line = lines_.back();
    line.intent = intent;
    line.x = run.x;
    line.baseline = run.baselineY;
    line.size = run.sizePx;
    if (run.len <= 7 && run.place != PageTextRun::kNoPlace && run.sizePx > reader_.options().sizePx() * 3 / 2) {
      large_.push_back({&run, static_cast<uint16_t>(lines_.size())});
    }
  }

  // The ink of a drop cap (one or two letters in a run of their own), and the
  // ink of other lines around it.
  void near(const PageTextRun& run, uint16_t id) {
    int32_t pen16 = run.x * 16;
    if (run.letterSpacingQ == kShapedRun) return;  // no drop cap
    for (uint32_t i = 0; i < run.len;) {
      const uint32_t cp = decode(run.text, run.len, i);
      const Ink& ink = inkOf(cp, run.sizePx, run.styleFlags);
      const int x0 = ((pen16 + 8) >> 4) + ink.x, y0 = run.baselineY + ink.y;
      for (const auto& [dx, dy] : ink.pixels) {
        for (int y = y0 + dy - 1; y <= y0 + dy + 1; ++y) {
          for (int x = x0 + dx - 1; x <= x0 + dx + 1; ++x) {
            if (x < 0 || y < 0 || x >= w_ || y >= h_) continue;
            const uint16_t o = owner_[size_t(y) * w_ + x];
            if (o == 0 || o == id) continue;
            return add("near", x - 10, y - 10, 20, 20, lines_[id - 1].text + " | " + lines_[o - 1].text);
          }
        }
      }
      pen16 += family_->fine()->advance16(vertical::number(cp, vertical_), run.sizePx, run.styleFlags);
    }
  }

  const Ink& inkOf(uint32_t cp, uint16_t sizePx, uint8_t style) {
    const uint32_t number = vertical::number(cp, vertical_);
    const bool stands = number != cp && family_->fine()->stands(number, sizePx, style);
    cp = monoBlock::glyphFor(cp, style) | (stands ? letterKinds::kFormUpright : 0);
    Ink*& ink = inks_[uint64_t(cp) << 24 | uint64_t(sizePx) << 4 | (style & 3)];
    if (ink != nullptr) return *ink;
    ink = new Ink;
    const auto* g = family_->face(style & 3)->rasterize(cp, sizePx);
    if (g == nullptr) return *ink;
    ink->known = true;
    ink->w = g->width, ink->h = g->height, ink->x = g->xoff, ink->y = g->yoff;
    if (stands) {  // as PageRenderer puts it on the page, seen from the side
      const int left = (sizePx - g->advance) / 2 + g->xoff, top = (sizePx * vertical::kTopPct + 50) / 100 + g->yoff;
      for (int y = 0; y < g->height; ++y) {
        for (int x = 0; x < g->width; ++x) {
          if (g->pixels[y * g->width + x] >= 128) ink->pixels.push_back({int16_t(top + y), int16_t(sizePx * (100 - vertical::kTopPct) / 100 - left - x - 1)});
        }
      }
      int x0 = INT16_MAX, y0 = INT16_MAX, x1 = INT16_MIN, y1 = INT16_MIN;
      for (const auto& [x, y] : ink->pixels) x0 = std::min<int>(x0, x), y0 = std::min<int>(y0, y), x1 = std::max<int>(x1, x), y1 = std::max<int>(y1, y);
      if (ink->pixels.empty()) return *ink;
      for (auto& [x, y] : ink->pixels) x = static_cast<int16_t>(x - x0), y = static_cast<int16_t>(y - y0);
      ink->x = static_cast<int16_t>(x0), ink->y = static_cast<int16_t>(y0), ink->w = static_cast<int16_t>(x1 - x0 + 1), ink->h = static_cast<int16_t>(y1 - y0 + 1);
      return *ink;
    }
    for (int y = 0; y < g->height; ++y) {
      for (int x = 0; x < g->width; ++x) {
        if (g->pixels[y * g->width + x] >= 128) ink->pixels.push_back({int16_t(x), int16_t(y)});
      }
    }
    return *ink;
  }

  int32_t widthOf(uint32_t cp, const PageTextRun& run) {
    const Ink& ink = inkOf(run.rtl ? bidi::mirror(cp) : cp, run.sizePx, run.styleFlags);
    if (!ink.known && missingGlyph::showsBox(cp)) return missingGlyph::advance16(run.sizePx) + run.letterSpacingQ * 4;
    if (run.combine) return run.sizePx * 16 / run.len;
    return family_->fine()->advance16(vertical::number(cp, vertical_), run.sizePx, run.styleFlags) + run.letterSpacingQ * 4;
  }

  // The pen moves as in PageRenderer::renderText.
  bool draw(const PageTextRun& run) {
    if (run.styleFlags & kStyleInvisible) return true;
    Line& line = lines_.back();
    const auto id = static_cast<uint16_t>(lines_.size());
    int32_t pen16 = run.x * 16;
    if (run.rtl) {  // from its right end to the left
      uint32_t before = 0;
      for (uint32_t i = 0; i < run.len;) {
        const uint32_t cp = decode(run.text, run.len, i);
        if (before != 0) pen16 += family_->fine()->kerning16(before, cp, run.sizePx, run.styleFlags);
        pen16 += widthOf(cp, run);
        before = cp;
      }
    }
    uint32_t prev = 0;
    uint16_t kernAt = 0;
    uint32_t skip = run.kernCount > 0 ? run.kerns[0] : UINT32_MAX;
    bool any = false;
    if (!above_) {
      if (!line.text.empty() && run.x * 16 > line.end16() + run.sizePx * 2) line.text += ' ';
      if (run.letterSpacingQ == kShapedRun) {
        const ShapedSource source = shapedSource(run.text, run.len);
        line.text.append(source.text, source.bytes);
      } else {
        line.text.append(run.text, run.len);
      }
    }
    ShapedGlyph g;
    const uint32_t base = run.letterSpacingQ == kShapedRun ? letterKinds::shapedBase(run.text, run.len) : 0;
    for (uint32_t i = 0; run.letterSpacingQ == kShapedRun && readShaped(run.text, run.len, i, &g);) {
      const Ink& ink = inkOf(base + g.glyph, run.sizePx, run.styleFlags);
      any = any || !ink.pixels.empty();
      paint(ink, ((pen16 + 8) >> 4) + ink.x + g.dx, run.baselineY + ink.y + g.dy, id, line);
      if (!printLines) line.letters.push_back({base + g.glyph, pen16, pen16 + g.advance16});
      pen16 += g.advance16;
    }
    if (printLines && run.letterSpacingQ == kShapedRun) {  // the letters of the book, where they are about
      const ShapedSource source = shapedSource(run.text, run.len);
      uint32_t at = 0;
      const bool toLeft = indicText::isRtl(indicText::scriptOf(decode(source.text, source.bytes, at)));
      const int32_t wide = pen16 - run.x * 16, n = source.chars;
      at = 0;
      for (int32_t k = 0; at < source.bytes; ++k) {
        const uint32_t cp = decode(source.text, source.bytes, at);
        const int32_t from = run.x * 16 + (toLeft ? n - 1 - k : k) * wide / n;
        line.letters.push_back({cp, from, from});
      }
    }
    for (uint32_t i = run.letterSpacingQ == kShapedRun ? run.len : 0; i < run.len;) {
      const uint32_t cp = decode(run.text, run.len, i);
      int32_t kern = 0;
      if (skip == 0) {
        kern = static_cast<int8_t>(run.kerns[kernAt * 2 + 1]);
        ++kernAt;
        skip = kernAt < run.kernCount ? run.kerns[kernAt * 2] : UINT32_MAX;
      } else if (skip != UINT32_MAX) {
        --skip;
      }
      if (prev != 0) {
        if (run.kerns == nullptr) kern = family_->fine()->kerning16(prev, cp, run.sizePx, run.styleFlags);
        pen16 += run.rtl ? -kern : kern;
      }
      if (run.rtl) pen16 -= widthOf(cp, run);
      const int32_t penX = pen16 >= 0 ? (pen16 + 8) >> 4 : -((-pen16 + 8) >> 4);
      const Ink& ink = inkOf(run.rtl ? bidi::mirror(cp) : cp, run.sizePx, run.styleFlags);
      const int32_t from16 = pen16;
      if (!ink.known && missingGlyph::showsBox(cp)) {
        ++missing[cp];
        char name[16];
        snprintf(name, sizeof(name), "U+%04X", cp);
        add("missing", penX, run.baselineY - run.sizePx, run.sizePx, run.sizePx, name);
        if (!run.rtl) pen16 += widthOf(cp, run);
        prev = 0;
        any = true;
      } else {
        any = any || !ink.pixels.empty();
        if (!run.combine) paint(ink, penX + ink.x, run.baselineY + ink.y, id, line);
        if (!run.rtl) pen16 += widthOf(cp, run);
        prev = cp;
      }
      if (!above_) line.letters.push_back({run.rtl ? bidi::mirror(cp) : cp, from16, run.rtl ? from16 + widthOf(cp, run) : pen16, (run.styleFlags & kStyleMono) != 0});
    }
    if (above_ && !lines_.empty()) lines_.back().reading16 = std::max(lines_.back().reading16, pen16);
    if (any && run.baselineY - (vertical_ ? run.sizePx / 3 : 0) > bottom_) add("low", run.x, run.baselineY - run.sizePx, 40, run.sizePx, line.text);
    return any;
  }

  void paint(const Ink& ink, int x0, int y0, uint16_t id, const Line& line) {
    int touched = 0, outside = 0, tx = 0, ty = 0;
    for (const auto& [dx, dy] : ink.pixels) {
      const int x = x0 + dx, y = y0 + dy;
      if (x < 0 || y < 0 || x >= w_ || y >= h_) {
        ++outside;
        continue;
      }
      uint16_t& o = owner_[size_t(y) * w_ + x];
      if (o != 0 && o != id) {
        ++touched;
        tx = x, ty = y;
      }
      o = id;
    }
    if (outside == 0 && !ink.pixels.empty() && y0 < top_ - 10) add("high", x0, y0, ink.w, ink.h, line.text);
    if (outside > 0) add("outside", x0, y0, ink.w, ink.h, line.text);
    if (touched > 5) add("touch", tx - 8, ty - 8, 16, 16, line.text + " (" + std::to_string(touched) + " px)");
    for (const PageImage& i : images_) {
      if (x0 + ink.w > i.x + 2 && x0 < i.x + i.width - 2 && y0 + ink.h > i.y + 2 && y0 < i.y + i.height - 2 && !ink.pixels.empty()) {
        add("onimage", x0, y0, ink.w, ink.h, line.text);
      }
    }
  }

  // A line with text from right to left: its two ends count, and no letter
  // stands on another one.
  void checkBidi(const Line& line, const LineIntent& want) {
    int32_t from16 = INT32_MAX, to16 = INT32_MIN;
    std::vector<std::pair<int32_t, int32_t>> boxes;
    for (const Letter& l : line.letters) {
      if (l.cp == ' ' || l.from16 == l.to16) continue;
      from16 = std::min(from16, l.from16), to16 = std::max(to16, l.to16);
      boxes.push_back({l.from16, l.to16});
    }
    if (boxes.empty() || !images_.empty()) return;
    const int top = line.baseline - line.size, width = (to16 - from16) / 16;
    if (width > want.width + 4) return add("over", from16 / 16, top, width, line.size + 6, line.text);
    if (want.justified && !want.last && want.gaps > 0 && want.leftover > 0 && width < want.width - 4) add("edge", from16 / 16, top, width, line.size + 6, line.text);
    std::sort(boxes.begin(), boxes.end());
    for (size_t k = 1; k < boxes.size(); ++k) {
      if (boxes[k].first < boxes[k - 1].second - line.size * 5) return add("touch", boxes[k].first / 16, top, 16, line.size + 6, line.text);
    }
  }

  void checkLine(const Line& line, const Line* next) {
    ++lines;
    if (line.intent == nullptr || line.letters.empty()) return;
    if (next != nullptr && next->letters.empty()) next = nullptr;
    ++checked;
    const LineIntent& want = *line.intent;
    if (want.bidi) return checkBidi(line, want);
    // The end of the last letter that is no space.
    int32_t end16 = line.x * 16;
    for (const Letter& l : line.letters) {
      if (l.cp != ' ') end16 = l.to16;
    }
    // An image in the line can be its end.
    for (const auto& i : images_) {
      if (i.width <= 3 || i.x + i.width > line.x + want.width + 2) continue;  // a border, or beside the text
      if (i.y <= line.baseline && i.y + i.height >= line.baseline - line.size && i.x * 16 >= end16 - 32) {
        end16 = std::max<int32_t>(end16, (i.x + i.width) * 16);
      }
    }
    const bool image = end16 > line.letters.back().to16;
    const int32_t end = end16 / 16, edge = line.x + want.width;  // centered: not the real edge, but the width counts
    const int top = line.baseline - line.size;
    if (end > edge + 4) return add("over", edge, top, end - edge, line.size + 6, line.text);
    if (want.last) return;
    const int32_t space16 = family_->fine()->advance16(' ', static_cast<uint16_t>(line.size), 0);
    if (next != nullptr && next->intent != nullptr && next->intent->place == want.end && letter(line.letters.back().cp) &&
        letter(next->letters.front().cp)) {
      int n = 0;
      for (size_t k = line.letters.size(); k-- > 0 && letter(line.letters[k].cp);) ++n;
      for (size_t k = 0; k < next->letters.size() && letter(next->letters[k].cp); ++k) ++n;
      if (n <= 14 && !image) add("cut", line.x, top, end - line.x, line.size + 6, line.text + " | " + next->text);
    }
    if (want.justified && want.gaps > 0) {
      // A wide reading of a ruby can be the end: its base stands in the middle under it.
      if (want.leftover > 0 && std::max(end, line.reading16 / 16) < edge - 4) add("edge", end, top, edge - end, line.size + 6, line.text);
      if (want.leftover * 16 / static_cast<int32_t>(want.gaps) > space16 * 4) ++wide;
      return;
    }
    if (next == nullptr || next->intent == nullptr) return;
    // The first word of the next line: would it fit here?
    int32_t word16 = 0;
    size_t words = 1;
    for (size_t k = 1; k < next->letters.size(); ++k) {
      const Letter &a = next->letters[k - 1], &b = next->letters[k];
      if (a.cp == ' ' || b.from16 > a.to16 + space16 / 2) ++words;
    }
    const Letter* before = nullptr;
    for (const Letter& l : next->letters) {
      if (l.cp == ' ' || (before != nullptr && l.from16 > before->to16 + space16 / 2)) break;
      before = &l;
      word16 = l.to16 - next->x * 16;
    }
    const uint32_t lastCp = line.letters.back().cp;
    const bool joined = lastCp == '-' || lastCp == 0x2010 || lastCp >= 0x2012;  // a hyphen, a dash, CJK: other rules
    // Code keeps all its spaces: their number is not known here.
    if (next->letters.front().code || line.letters.front().code || line.letters.back().code) return;
    if (joined || word16 == 0 || end16 + space16 + word16 > (edge - 4) * 16) return;
    // The word that goes up must not leave another one alone.
    if (want.justified && words < 3 && !next->intent->last) return;
    add(want.justified ? "lone" : "early", line.x, top, want.width, line.size + 6, line.text + " | " + next->text);
  }

  xo::Reader& reader_;
  xo::CpFamily* family_;
  int w_, h_;
  int top_ = 0, bottom_ = 0;
  bool vertical_ = false;
  std::vector<uint16_t> owner_;  // the line whose ink a pixel has
  std::unordered_map<uint64_t, Ink*> inks_;
  std::vector<Line> lines_;
  std::vector<std::pair<const PageTextRun*, uint16_t>> large_;  // the drop caps of the page, their lines
  bool above_ = false;  // the run is the reading of a ruby
  std::vector<PageImage> images_;
  std::vector<Fault>* faults_ = nullptr;
};

}  // namespace

int main(int argc, char** argv) {
  xo::Options options;
  std::string outDir = "out/check", book;
  uint32_t examples = 3, pictures = 0;
  for (int a = 1; a < argc; ++a) {
    const std::string arg = argv[a];
    if (arg == "--size" && a + 1 < argc) options.sizePt = static_cast<uint16_t>(atoi(argv[++a]));
    else if (arg == "--vertical" && a + 1 < argc) options.vertical = static_cast<uint8_t>(atoi(argv[++a]));
    else if (arg == "--tracking" && a + 1 < argc) options.trackingPct = static_cast<int8_t>(atoi(argv[++a]));
    else if (arg == "--cpfont" && a + 1 < argc) options.cpfontDir = argv[++a];
    else if (arg == "--out" && a + 1 < argc) outDir = argv[++a];
    else if (arg == "--lines") printLines = true;
    else if (arg == "--png" && a + 1 < argc) pictures = static_cast<uint32_t>(atoi(argv[++a]));
    else if (arg == "--examples" && a + 1 < argc) examples = static_cast<uint32_t>(atoi(argv[++a]));
    else if (arg[0] != '-') book = arg;
    else return fprintf(stderr, "unknown option %s\n", arg.c_str()), 2;
  }
  if (book.empty()) return fprintf(stderr, "see the top of sim/headless/xo_check.cpp\n"), 2;
  mkdir(outDir.c_str(), 0755);
  options.cacheDir = outDir + "/check-cache";
  std::filesystem::remove_all(options.cacheDir);  // pages from a cache have no intents
  mkdir(options.cacheDir.c_str(), 0755);
  // The set-up of the firmware, as xo-render --crosspoint.
  options.keptGlyphStore = 18 * 1024;
  options.leanMemory = true;
  xo::Reader reader;
  xo::ArenaBudget b = reader.budget();
  b.layout = 0;
  b.render = 28 * 1024;
  b.sheet = 42 * 1024;
  b.index = 8 * 1024;
  reader.setBudget(b);
  std::vector<uint8_t> lent(64 * 1024);
  reader.setLayoutScratch(lent.data(), lent.size());
  std::string error;
  if (!reader.open(book, options, &error)) {
    printf("E %s\n", error.c_str());
    return 1;
  }
  lineProbe = [](const LineIntent& line) { intents[line.place] = line; };
  Checker checker(reader, options.pageWidth, options.pageHeight);
  std::map<std::string, uint32_t> count, pagesWith;
  uint64_t pages = 0;
  const auto report = [&](const Fault& f, size_t c, uint32_t p) {
    const uint32_t n = count[f.kind]++;
    if (n < examples) {
      std::string text = f.text.substr(0, 160);
      std::replace(text.begin(), text.end(), '\n', ' ');
      printf("F %s %zu %u %d %d %d %d %s\n", f.kind.c_str(), c, p, f.x, f.y, f.w, f.h, text.c_str());
    }
    return n;
  };
  for (size_t c = 0; c < reader.chapterCount(); ++c) {
    intents.clear();
    const xo::ChapterInfo info = reader.layoutChapter(c);
    if (info.status != BookStatus::Ok || info.pages == 0) {
      report({info.status == BookStatus::Ok ? "empty" : "chapter", 0, 0, 0, 0, "status " + std::to_string(static_cast<int>(info.status)) + ", " + std::to_string(info.pages) + " pages"}, c, 0);
    }
    for (uint32_t p = 0; p < info.pages; ++p) {
      if (!reader.beginPage(c, p)) {
        report({"chapter", 0, 0, 0, 0, "the page does not open"}, c, p);
        continue;
      }
      ++pages;
      std::vector<Fault> faults;
      checker.page(reader.openPageData(), &faults);
      std::vector<std::pair<std::string, Fault>> draw;
      std::map<std::string, bool> here;
      for (const Fault& f : faults) {
        const uint32_t n = report(f, c, p);
        if (n < pictures && !here[f.kind]) draw.push_back({f.kind + std::to_string(n), f});
        here[f.kind] = true;
      }
      for (const auto& k : here) ++pagesWith[k.first];
      reader.endPage();
      for (const auto& [name, f] : draw) {
        xo::Image image;
        if (!reader.renderPage(c, p, &image)) continue;
        for (int y = f.y - 3; y < f.y + f.h + 3; ++y) {
          for (int x = f.x - 3; x < f.x + f.w + 3; ++x) {
            const bool border = y < f.y - 1 || y > f.y + f.h || x < f.x - 1 || x > f.x + f.w;
            if (border && x >= 0 && y >= 0 && x < image.width && y < image.height) image.gray[size_t(y) * image.width + x] = 130;
          }
        }
        xo::writeGrayPng(outDir + "/" + name + ".png", image.gray.data(), image.width, image.height);
      }
    }
  }
  for (const auto& [cp, n] : checker.missing) printf("M U+%04X %u\n", cp, n);
  for (const auto& [kind, n] : pagesWith) printf("P %s %u\n", kind.c_str(), n);
  printf("S chapters %zu pages %llu lines %llu checked %llu wide %llu", reader.chapterCount(), (unsigned long long)pages,
         (unsigned long long)checker.lines, (unsigned long long)checker.checked, (unsigned long long)checker.wide);
  for (const auto& [kind, n] : count) printf(" %s %u", kind.c_str(), n);
  printf("\n");
  if (checker.lines > 60 && checker.checked == 0) return printf("E no line was compared\n"), 1;
  return 0;
}
