// xo-panel: tests endnotes, page words and text panels on the host, with the
// CrossPoint memory set-up (as xo-render --crosspoint).
//
//   xo-panel --notes BOOK.epub               open the note of every link with a fragment; counts
//   xo-panel --anchors BOOK.epub             the page of every link's id in its chapter
//   xo-panel --places BOOK.epub              the place of every word in its chapter's text (tests/places.py)
//   xo-panel --show C P [--out DIR] BOOK     page P of chapter C (from 0): its words, its notes as PNG
//   xo-panel --text FILE.xhtml [--out DIR] BOOK   lay a text out as a dictionary definition would be
//
//   xo-panel --boxes BOOK.epub               the same, and where each word is on its page (tests/ttf/parity.py)
//
// Options: --size PT, --cpfont DIR, --limit N (chapters), --note N (with --show: which link)
#include "../core/reader.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <sys/stat.h>

#include "../core/png.h"


using namespace freeink::book;

namespace {

constexpr int kW = 480, kH = 800;

struct Frame {
  std::vector<uint8_t> px = std::vector<uint8_t>(kW * kH, 255);
  FrameTarget target() { return FrameTarget{px.data(), kW, kH, kW, FrameFormat::Gray8, FrameRotation::None}; }
  void fill(int x, int y, int w, int h, uint8_t v) {
    for (int j = y; j < y + h; ++j) {
      for (int i = x; i < x + w; ++i) {
        if (i >= 0 && i < kW && j >= 0 && j < kH) px[j * kW + i] = v;
      }
    }
  }
};

xo::Reader::PanelBox noteBox() {
  xo::Reader::PanelBox box;
  box.height = 420;
  box.sizePt = 12;
  return box;
}

using Place = xo::Reader::PanelPlace;

// Draws panel page `n` over `f`; under(from, to) draws the page's lines there.
template <typename Under>
bool drawPanel(xo::Reader& r, uint32_t n, Frame& f, Place place, Under under) {
  if (!r.beginPanelPage(n, 0)) return false;
  if (r.panelPages() == 1) place.height = r.panelBottom();
  r.endPage();
  const int16_t edge = place.edge();
  under(place.atTop ? edge : 0, place.atTop ? kH : edge);
  f.fill(0, place.atTop ? 0 : edge, kW, place.atTop ? edge : kH, 255);
  f.fill(0, edge, kW, 2, 0);
  if (!r.beginPanelPage(n, place.textTop())) return false;
  r.drawOpenPage(f.target());
  r.endPage();
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  xo::Options options;
  std::string outDir = "out/panel", book, textFile;
  bool notes = false, anchors = false, placesOf = false, boxes = false, clip = false;
  int chapter = -1, page = 0, limit = -1, which = -1;
  for (int a = 1; a < argc; ++a) {
    const std::string arg = argv[a];
    if (arg == "--notes") notes = true;
    else if (arg == "--anchors") anchors = true;
    else if (arg == "--places") placesOf = true;
    else if (arg == "--boxes") placesOf = boxes = true;
    else if (arg == "--size" && a + 1 < argc) options.sizePt = static_cast<uint16_t>(atoi(argv[++a]));
    else if (arg == "--clip") clip = true;
    else if (arg == "--vertical" && a + 1 < argc) options.vertical = static_cast<uint8_t>(atoi(argv[++a]));
    else if (arg == "--show" && a + 2 < argc) { chapter = atoi(argv[++a]); page = atoi(argv[++a]); }
    else if (arg == "--text" && a + 1 < argc) textFile = argv[++a];
    else if (arg == "--out" && a + 1 < argc) outDir = argv[++a];
    else if (arg == "--tracking" && a + 1 < argc) options.trackingPct = static_cast<int8_t>(atoi(argv[++a]));
    else if (arg == "--limit" && a + 1 < argc) limit = atoi(argv[++a]);
    else if (arg == "--note" && a + 1 < argc) which = atoi(argv[++a]);
    else if (arg == "--cpfont" && a + 1 < argc) options.cpfontDir = argv[++a];
    else book = arg;
  }
  mkdir(outDir.c_str(), 0755);
  options.cacheDir = outDir + "/cache";
  mkdir(options.cacheDir.c_str(), 0755);
  options.keptGlyphStore = 18 * 1024;
  options.leanMemory = true;
  options.marginTop = options.marginBottom = 20;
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
    fprintf(stderr, "%s: %s\n", book.c_str(), error.c_str());
    return 1;
  }

  if (!textFile.empty()) {
    std::ifstream in(textFile);
    std::stringstream ss;
    ss << in.rdbuf();
    const bool html = textFile.size() < 4 || textFile.compare(textFile.size() - 4, 4, ".txt") != 0;
    if (!reader.openPanelText(xo::Reader::cleanMarkup(ss.str(), html), noteBox(), &error)) {
      printf("text: %s\n", error.c_str());
      return 1;
    }
    printf("text: %u pages\n", reader.panelPages());
    for (uint32_t n = 0; n < reader.panelPages(); ++n) {
      Frame f;
      drawPanel(reader, n, f, xo::Reader::placePanel(0, 30, 20, kH - 24, noteBox().height), [](int16_t, int16_t) {});
      xo::writeGrayPng(outDir + "/text" + std::to_string(n) + ".png", f.px.data(), kW, kH);
    }
    return 0;
  }

  if (chapter >= 0) {
    reader.layoutChapter(chapter);
    if (!reader.beginPage(chapter, page)) return 1;
    std::vector<xo::Reader::PageWord> words;
    reader.openPageWords(&words);
    Frame base;
    reader.drawOpenPage(base.target());
    std::string line;
    int16_t y = -1;
    for (const auto& w : words) {
      if (w.baselineY != y && !line.empty()) {
        printf("%s\n", line.c_str());
        line.clear();
      }
      y = w.baselineY;
      line += "[" + reader.openPageWordText(w) + "]";
    }
    printf("%s\n", line.c_str());
    std::vector<PageLink> boxesOfLinks;
    struct L { std::string file, id; int16_t x, y, w, h; };
    std::vector<L> links;
    for (uint16_t k = 0; k < reader.openPageData().linkCount; ++k) {
      const PageLink& l = reader.openPageData().links[k];
      boxesOfLinks.push_back(l);
      if (l.fragment[0] != 0) {
        links.push_back({l.target, l.fragment, l.x, l.y, static_cast<int16_t>(l.width), static_cast<int16_t>(l.height)});
      }
    }
    reader.endPage();
    Frame boxes = base;
    for (const auto& l : boxesOfLinks) {
      boxes.fill(l.x, l.y, l.width, 1, 0);
      boxes.fill(l.x, l.y + l.height, l.width, 1, 0);
    }
    for (const auto& w : words) {
      if (w.height > 0) {  // a vertical line: the box of the word
        const int y = w.baselineY - w.sizePx * 7 / 8;
        boxes.fill(w.x, y, w.width, 1, 120), boxes.fill(w.x, y + w.height - 1, w.width, 1, 120);
        boxes.fill(w.x, y, 1, w.height, 120), boxes.fill(w.x + w.width, y, 1, w.height, 120);
        continue;
      }
      boxes.fill(w.x, w.baselineY + 4, w.width, 1, 120);
      boxes.fill(w.x, w.baselineY + 1, 1, 6, 0);
    }
    xo::writeGrayPng(outDir + "/words.png", boxes.px.data(), kW, kH);
    for (size_t k = 0; k < links.size(); ++k) {
      if (which >= 0 && static_cast<int>(k) != which) continue;
      const L& l = links[k];
      const Place place = xo::Reader::placePanel(l.y, static_cast<int16_t>(l.y + l.h), 20, kH - 24, noteBox().height);
      xo::Reader::PanelBox box = noteBox();
      box.height = place.maxHeight;
      if (reader.openNote(chapter, links[k].file.c_str(), links[k].id.c_str(), box, &error) !=
          xo::Reader::NoteResult::Opened) {
        printf("%s#%s: %s\n", links[k].file.c_str(), links[k].id.c_str(), error.c_str());
        continue;
      }
      printf("%s#%s: %u pages\n", links[k].file.c_str(), links[k].id.c_str(), reader.panelPages());
      for (uint32_t n = 0; n < reader.panelPages() && n < 9; ++n) {
        // The page under the panel must draw as before.
        Frame f;
        if (!reader.beginPage(chapter, page)) return 1;
        reader.drawOpenPage(f.target());
        reader.endPage();
        if (f.px != base.px) printf("  the page under the panel changed\n");
        drawPanel(reader, n, f, place, [&](int16_t from, int16_t to) {
          std::fill(f.px.begin(), f.px.end(), 255);
          reader.beginPage(chapter, page);
          f.fill(l.x - 2, l.y - 1, l.w + 4, l.h + 2, 200);
          reader.hideLinesOutside(from, to);
          reader.drawOpenPage(f.target());
          reader.endPage();
        });
        xo::writeGrayPng(outDir + "/note" + std::to_string(k) + "_" + std::to_string(n) + ".png", f.px.data(), kW, kH);
      }
    }
    return 0;
  }

  if (placesOf) {
    for (size_t c = 0; c < reader.chapterCount() && (limit < 0 || static_cast<int>(c) < limit); ++c) {
      const xo::ChapterInfo info = reader.layoutChapter(c);
      printf("C %zu %u\n", c, info.pages);
      for (uint32_t p = 0; p < info.pages; ++p) {
        const uint32_t start = reader.pageChar(c, p);
        const int32_t back = reader.pageForChar(c, start, p);
        if (!reader.beginPage(c, p)) continue;
        printf("P %u %u %u %d\n", p, start, reader.openPageData().firstChar, back);
        std::vector<xo::Reader::PageWord> words;
        reader.openPageWords(&words);
        for (const auto& w : words) {
          printf("W %u %u %d %s\n", w.from, w.to, w.hyphen ? 1 : 0, reader.openPageWordText(w).c_str());
          if (boxes) printf("B %d %d %d %d\n", w.x, w.baselineY, w.width, w.sizePx);
        }
        // What the reader sees, also characters that the book does not have.
        const freeink::book::Page& shown = reader.openPageData();
        printf("R ");
        for (uint32_t r = 0; r < shown.runCount; ++r) {
          const auto& run = shown.runs[r];
          if (run.letterSpacingQ != freeink::book::kShapedRun) printf("%.*s", static_cast<int>(run.len), run.text);
        }
        printf("\n");
        while (!words.empty() && words.front().from == words.front().to) words.erase(words.begin());
        if (!words.empty() && words.front().from < words.back().to) {
          std::string text;
          reader.openPageText(words.front().from, words.back().to, &text);
          std::replace(text.begin(), text.end(), '\n', ' ');
          printf("T %u %u - %s\n", words.front().from, words.back().to, text.c_str());
        }
        reader.endPage();
      }
    }
    return 0;
  }

  if (clip) {  // each chapter as one clipping, as XoReaderBook::clipText makes it
    for (size_t c = 0; c < reader.chapterCount(); ++c) {
      const xo::ChapterInfo info = reader.layoutChapter(c);
      std::string all;
      bool goesOn = true;
      for (uint32_t p = 0; p < info.pages; ++p) {
        if (!reader.beginPage(c, p)) continue;
        std::string text;
        const bool cut = reader.openPageText(0, UINT32_MAX, &text, true);
        reader.endPage();
        if (text.empty()) continue;
        if (all.empty()) text.erase(0, text.find_first_not_of('\n'));
        if (!goesOn && text[0] != '\n') all += ' ';
        all += text;
        goesOn = cut;
      }
      printf("%s\n----\n", all.c_str());
    }
    return 0;
  }

  if (notes || anchors) {
    unsigned anchorsFound = 0, anchorsMissing = 0;
    unsigned opened = 0, failed = 0, multi = 0, most = 0, links = 0, places = 0;
    std::map<std::string, unsigned> why;
    std::set<std::string> done;
    for (size_t c = 0; c < reader.chapterCount() && (limit < 0 || static_cast<int>(c) < limit); ++c) {
      const xo::ChapterInfo info = reader.layoutChapter(c);
      for (uint32_t p = 0; p < info.pages; ++p) {
        if (!reader.beginPage(c, p)) continue;
        std::vector<std::pair<std::string, std::string>> ls;
        for (uint16_t k = 0; k < reader.openPageData().linkCount; ++k) {
          const PageLink& l = reader.openPageData().links[k];
          if (l.fragment[0] != 0) ls.push_back({l.target, l.fragment});
        }
        reader.endPage();
        for (const auto& l : ls) {
          ++links;
          if (!done.insert(l.first + "#" + l.second + (l.first.empty() ? std::to_string(c) : "")).second) continue;
          if (anchors) {
            // The page of the id in its chapter: must exist, and hold the id's text.
            for (size_t t = 0; t < reader.chapterCount(); ++t) {
              if (!l.first.empty() ? reader.chapterIndexOf(l.first.c_str()) != static_cast<int>(t) : t != c) continue;
              reader.layoutChapter(t);
              reader.setLayoutScratch(nullptr, 0);  // as the firmware: the screen has its memory back
              const int32_t at = reader.pageForAnchor(t, l.second.c_str());
              reader.setLayoutScratch(lent.data(), lent.size());
              if (at < 0) ++anchorsMissing;
              else ++anchorsFound;
              if (at >= 0) printf("  %s: page %d\n", l.second.c_str(), at + 1);
            }
            continue;
          }
          const auto result = reader.openNote(c, l.first.c_str(), l.second.c_str(), noteBox(), &error);
          if (result == xo::Reader::NoteResult::NotANote) {
            ++places;
          } else if (result == xo::Reader::NoteResult::Opened) {
            ++opened;
            if (reader.panelPages() > 1) ++multi;
            if (reader.panelPages() > most) most = reader.panelPages();
          } else {
            ++failed;
            if (why.size() < 8) ++why[error];
          }
        }
      }
    }
    if (anchors) {
      printf("anchors: %u found, %u missing\n", anchorsFound, anchorsMissing);
      return anchorsMissing > 0 ? 1 : 0;
    }
    printf("%s: %u links, %u notes opened (%u with more pages, at most %u), %u places, %u failed\n",
           book.substr(book.rfind('/') + 1).c_str(), links, opened, multi, most, places, failed);
    for (const auto& w : why) printf("  %u x %s\n", w.second, w.first.c_str());
    return failed > 0 ? 1 : 0;
  }
  fprintf(stderr, "see the top of sim/headless/xo_panel.cpp\n");
  return 2;
}

