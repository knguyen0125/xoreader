// xo-render: lays out an EPUB with FreeInkBook and writes the pages as PNG
// images, with a JSON report of page counts, layout times and arena use.
//
//   xo-render [options] book.epub
//     --out DIR        output folder (default out/render)
//     --pages N        first N pages of each chapter only (default: all)
//     --no-png         report only
//     --size PT        body size in pt at 150 DPI (default 14 = 29 px)
//     --hyphenate      turn hyphenation on (default off); --no-hyphenate turns it off
//     --aa             4 gray levels (default off: black and white, as the X4 default)
//     --no-repeat-thead  XOReader: do not repeat table header rows on continued pages
//     --align A        XOReader: book | justify | left; add "!" to force
//     --no-book-style --focus --no-drop-caps --no-small-caps --no-oldstyle
//     --no-ligatures --word-space PCT --tracking PCT
//     --indent-pct PCT --gap-pct PCT    the settings of core/reader.h, Options
//     --indent E       XOReader: book | size in em; add "!" to force
//     --para-space E   XOReader: book | size in em; add "!" to force
//     --line-height N  XOReader: book (default: the book's CSS) | a number; overrides the book
//     --interrupt N    XOReader: prepare each chapter in pieces first (N: random seed); the pages must not change
//     --cpfont DIR     XOReader: .cpfont family (default out/fonts/XO-Bitter)
//   Pages are rendered in the X4's 4 gray levels (aa4).

#include <sys/stat.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include <epub/XmlSax.h>

#include "../core/png.h"
#include "../core/reader.h"
#include "../core/host_ttf.h"

namespace {

std::string jsonEscape(const std::string& s) {
  std::string out;
  for (unsigned char c : s) {
    if (c == '"' || c == '\\') {
      out += '\\';
      out += static_cast<char>(c);
    } else if (c < 0x20) {
      char buf[8];
      snprintf(buf, sizeof(buf), "\\u%04x", c);
      out += buf;
    } else {
      out += static_cast<char>(c);
    }
  }
  return out;
}

std::string baseName(const std::string& path) {
  const size_t slash = path.find_last_of('/');
  std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
  const size_t dot = name.rfind(".epub");
  return dot == std::string::npos ? name : name.substr(0, dot);
}

void makeDirs(const std::string& dir) {
  std::string partial;
  for (size_t i = 0; i <= dir.size(); ++i) {
    if ((i == dir.size() || dir[i] == '/') && !partial.empty()) mkdir(partial.c_str(), 0755);
    if (i < dir.size()) partial += dir[i];
  }
}

}  // namespace

// The pixel of the X4's panel (800 x 480) for a pixel of the page, as in
// CrossPoint's GfxRenderer (rotateCoordinates).
static void panelPixel(freeink::book::FrameRotation rotation, int x, int y, int* px, int* py) {
  using freeink::book::FrameRotation;
  switch (rotation) {
    case FrameRotation::Portrait: *px = y, *py = 479 - x; break;
    case FrameRotation::PortraitInverted: *px = 799 - y, *py = x; break;
    case FrameRotation::UpsideDown: *px = 799 - x, *py = 479 - y; break;
    case FrameRotation::None: *px = x, *py = y; break;
  }
}

int main(int argc, char** argv) {
  auto rotation = freeink::book::FrameRotation::Portrait;
  bool checkPlanes = false;
  int workKb = 0;  // --work KB: one block for layout and drawing, as on the X4
  // --crosspoint: the engine set-up of the CrossPoint firmware: book open and
  // layout in a lent block (the frame buffer there), a work block for
  // drawing, a kept glyph store, and the lean mode (book data and
  // stylesheet only during a layout). Sizes for 8-byte pointers: lent 64 KB,
  // work 28 KB (X4: 48 KB and 24 KB).
  bool crosspoint = false;
  // --interrupt SEED: each chapter is first prepared in pieces, as the
  // firmware does while the reader reads: a "press" stops the work after a
  // random number of questions, again and again, until it is done. The pages
  // must be the same as without it.
  [[maybe_unused]] unsigned interruptSeed = 0;
  [[maybe_unused]] uint32_t interrupts = 0, pauses = 0, earlyDiff = 0;
  int x4LimitKb = 0;
  uint32_t planePages = 0;
  uint64_t planeDiff = 0;
  std::string outDir = "out/render";
  long maxPages = -1;
  bool png = true;
  xo::Options options;
  const char* bookPath = nullptr;
  for (int a = 1; a < argc; ++a) {
    const std::string arg = argv[a];
    if (arg == "--out" && a + 1 < argc) outDir = argv[++a];
    else if (arg == "--pages" && a + 1 < argc) maxPages = strtol(argv[++a], nullptr, 10);
    else if (arg == "--no-png") png = false;
    else if (arg == "--size" && a + 1 < argc) options.sizePt = static_cast<uint16_t>(strtoul(argv[++a], nullptr, 10));
    else if (arg == "--no-hyphenate") options.hyphenate = false;
    else if (arg == "--hyphenate") options.hyphenate = true;
    else if (arg == "--aa") options.antialias = true;
    else if (arg == "--turn" && a + 1 < argc) {  // how the X4 is held: portrait, inverted, landscape, landscape-inverted
      using freeink::book::FrameRotation;
      const std::string turn = argv[++a];
      rotation = turn == "inverted"             ? FrameRotation::PortraitInverted
                 : turn == "landscape"          ? FrameRotation::None
                 : turn == "landscape-inverted" ? FrameRotation::UpsideDown
                                                : FrameRotation::Portrait;
      if (rotation == FrameRotation::None || rotation == FrameRotation::UpsideDown) {
        options.pageWidth = 800;
        options.pageHeight = 480;
      }
    }
    else if (arg == "--no-repeat-thead") options.repeatTableHeader = false;
    else if (arg == "--check-x4-planes") checkPlanes = true;
    else if (arg == "--x4-limit" && a + 1 < argc) x4LimitKb = atoi(argv[++a]);
    else if (arg == "--work" && a + 1 < argc) workKb = atoi(argv[++a]);
    else if (arg == "--crosspoint") crosspoint = true;
    else if (arg == "--interrupt" && a + 1 < argc) interruptSeed = static_cast<unsigned>(atoi(argv[++a]));
    else if (arg == "--keep-glyphs" && a + 1 < argc) options.keptGlyphStore = static_cast<size_t>(atoi(argv[++a])) * 1024;
    else if (arg == "--line-by-line") options.evenLines = false;
    else if (arg == "--cpfont" && a + 1 < argc) options.cpfontDir = argv[++a];
    else if (arg == "--align" && a + 1 < argc) options.align = argv[++a];
    else if (arg == "--indent" && a + 1 < argc) options.indent = argv[++a];
    else if (arg == "--para-space" && a + 1 < argc) options.paraSpace = argv[++a];
    else if (arg == "--no-book-style") options.bookStyle = false;
    else if (arg == "--focus") options.focusReading = true;
    else if (arg == "--no-drop-caps") options.dropCaps = false;
    else if (arg == "--vertical" && a + 1 < argc) options.vertical = static_cast<uint8_t>(atoi(argv[++a]));  // 0 as the book asks, 1 always, 2 never
    else if (arg == "--no-small-caps") options.smallCaps = false;
    else if (arg == "--no-oldstyle") options.oldstyleFigures = false;
    else if (arg == "--no-ligatures") options.ligatures = false;
    else if (arg == "--images" && a + 1 < argc) options.images = static_cast<uint8_t>(atoi(argv[++a]));  // 0 show, 1 text, 2 none
    else if (arg == "--word-space" && a + 1 < argc) options.wordSpacingPct = static_cast<uint8_t>(atoi(argv[++a]));
    else if (arg == "--tracking" && a + 1 < argc) options.trackingPct = static_cast<int8_t>(atoi(argv[++a]));
    else if (arg == "--indent-pct" && a + 1 < argc) options.indentPct = static_cast<int16_t>(atoi(argv[++a]));
    else if (arg == "--gap-pct" && a + 1 < argc) options.paragraphGapPct = static_cast<uint8_t>(atoi(argv[++a]));
    else if (arg == "--line-height" && a + 1 < argc) options.lineHeight = argv[++a];
    else if (arg == "--margins" && a + 1 < argc) {  // top,right,bottom,left: a page as the X4 has it
      int m[4] = {};
      if (sscanf(argv[++a], "%d,%d,%d,%d", &m[0], &m[1], &m[2], &m[3]) != 4) return 2;
      options.marginTop = static_cast<int16_t>(m[0]), options.marginRight = static_cast<int16_t>(m[1]);
      options.marginBottom = static_cast<int16_t>(m[2]), options.marginLeft = static_cast<int16_t>(m[3]);
    }
    else if (arg == "--cache" && a + 1 < argc) options.cacheDir = argv[++a];
    else if (arg[0] != '-') bookPath = argv[a];
    else {
      fprintf(stderr, "unknown option %s\n", arg.c_str());
      return 2;
    }
  }
  if (bookPath == nullptr) {
    fprintf(stderr, "usage: xo-render [--out DIR] [--size PT] [--pages N] [--no-png] book.epub\n");
    return 2;
  }


  xo::Reader reader;
  std::vector<uint8_t> lent;
  if (crosspoint) {
    xo::ArenaBudget b = reader.budget();
    b.layout = 0;
    b.render = 28 * 1024;  // X4: 24 KB
    b.sheet = 42 * 1024;
    b.index = 8 * 1024;
    reader.setBudget(b);
    // The lent block stays set: image decodes use it too (CrossPoint lends
    // its frame buffer around page opens with images).
    if (xo::hostMemoryLeft != nullptr) reader.setMemoryLeft(xo::hostMemoryLeft);  // tests/memory
    if (getenv("XO_LOW_MEMORY") != nullptr) reader.setMemoryLeft([]() -> size_t { return 23 * 1024; });  // test: less than the limits for a pause and an image, enough for the caches of this build
    const char* lentBytes = getenv("XO_LENT");  // the X4 lends 48000 bytes
    lent.assign(static_cast<size_t>(lentBytes != nullptr ? atoi(lentBytes) : 64 * 1024), 0);
    reader.setLayoutScratch(lent.data(), lent.size());
    options.keptGlyphStore = 18 * 1024;
    options.leanMemory = true;
  } else if (workKb > 0) {
    // As on the X4: one work block for layout and drawing.
    xo::ArenaBudget b = reader.budget();
    b.layout = static_cast<size_t>(workKb) * 1024;
    b.render = 0;
    reader.setBudget(b);
  }
  std::string error;
  if (!reader.open(bookPath, options, &error)) {
    fprintf(stderr, "%s: %s\n", bookPath, error.c_str());
    return 1;
  }
  const std::string bookDir = outDir + "/" + baseName(bookPath);
  makeDirs(bookDir);

  uint32_t totalPages = 0, okChapters = 0, failedChapters = 0, written = 0;
  double totalMs = 0;
  size_t layoutPeak = 0;
  size_t xmlPoolPeak = 0, xmlHeapPeak = 0, bufferPeak = 0;
  [[maybe_unused]] uint64_t sharpDiff = 0;
  std::string chaptersJson;
  for (size_t c = 0; c < reader.chapterCount(); ++c) {
    if (getenv("XO_STEP_TEST") != nullptr) {
      // Test the stepwise build as the X4 uses it: 2 pages and suspend, then
      // an interrupted continuation, then the rest. Pages must match.
      int asks = 0;
      reader.buildChapter(c, 2, [] { return true; });
      reader.buildChapter(c, 0, [&asks] { return ++asks > 2; });
    }
    if (interruptSeed != 0) {
      if (c == 0) srand(interruptSeed);
      if (rand() % 3 == 0) reader.buildChapter(c, 3, [] { return true; });
      // Pages drawn while the chapter is not complete: they must be the same
      // when it is.
      std::vector<std::pair<uint32_t, std::vector<uint8_t>>> early;
      uint32_t most = 4;
      bool images = rand() % 2 == 0;
      reader.beginPrepare();
      for (int tries = 0; tries < 4000; ++tries) {
        uint32_t left = 1 + static_cast<uint32_t>(rand()) % most;
        const auto r = reader.prepareChapter(c, [&left] { return --left == 0; }, images);
        if (r != xo::Reader::Prepared::Stopped) {
          if (images) break;
          images = true;  // the text is ready: now the images, as Prepare Book does
          continue;
        }
        ++interrupts;
        if (reader.paused()) {
          ++pauses;
        } else {
          most += most / 2;  // it starts again: let it get further
        }
        if (rand() % 2 == 0) {  // the reader draws a page
          reader.endPrepare();
          const xo::ChapterInfo& now = reader.findChapter(c);
          if (now.laidOut && now.pages > 0) {
            const uint32_t p = rand() % 2 == 0 ? now.pages - 1 : static_cast<uint32_t>(rand()) % now.pages;
            xo::Image image;
            if (!reader.renderPage(c, p, &image)) {
              ++earlyDiff;
            } else if (early.size() < 6) {
              early.emplace_back(p, image.gray);
            }
          }
          if (rand() % 40 == 0) {  // something else needs the memory
            reader.dropPaused();
            most = most < 64 ? 64 : most;
          }
          reader.beginPrepare();
        }
      }
      reader.endPrepare();
      if (!reader.prepared(c)) fprintf(stderr, "chapter %zu is not prepared\n", c);
      for (const auto& e : early) {
        xo::Image image;
        if (!reader.renderPage(c, e.first, &image) || image.gray != e.second) ++earlyDiff;
      }
    }
    const std::string href = reader.chapterHref(c);
    const xo::ChapterInfo& info = reader.layoutChapter(c);
    const xo::LayoutStats stats = reader.layoutStats();
    const bool ok = info.status == xo::BookStatus::Ok;
    ok ? ++okChapters : ++failedChapters;
    totalPages += info.pages;
    totalMs += stats.layoutMs;
    if (stats.layoutHighWater > layoutPeak) layoutPeak = stats.layoutHighWater;
    if (stats.xmlPoolPeak > xmlPoolPeak) xmlPoolPeak = stats.xmlPoolPeak;
    if (stats.xmlHeapPeak > xmlHeapPeak) xmlHeapPeak = stats.xmlHeapPeak;
    if (stats.bufferHighWater > bufferPeak) bufferPeak = stats.bufferHighWater;
    char row[512];
    snprintf(row, sizeof(row),
             "%s\n    {\"index\": %zu, \"href\": \"%s\", \"status\": \"%s\", \"pages\": %u, "
             "\"layoutMs\": %.2f, \"layoutHighWater\": %zu}",
             c ? "," : "", c, jsonEscape(href).c_str(), freeink::book::bookStatusName(info.status), info.pages,
             stats.layoutMs, stats.layoutHighWater);
    chaptersJson += row;
    if (!png) continue;
    const uint32_t limit = maxPages < 0 ? info.pages : static_cast<uint32_t>(maxPages) < info.pages
                                                           ? static_cast<uint32_t>(maxPages)
                                                           : info.pages;
    for (uint32_t p = 0; p < limit; ++p) {
      xo::Image image;
      if (!reader.renderPage(c, p, &image)) continue;
      if (crosspoint && !options.antialias) {
        // The frame the firmware shows (FrameFormat::X4Sharp, 1 bit, drawn
        // from the packed glyph store) must equal the page.
        using namespace freeink::book;
        std::vector<uint8_t> bw(48000, 0xFF);
        reader.beginPage(c, p);
        const bool hasImages = reader.openPageHasImages();
        reader.drawOpenPage(FrameTarget{bw.data(), 800, 480, 100, FrameFormat::X4Sharp, rotation});
        reader.endPage();
        for (int y = 0; y < image.height && !hasImages; ++y) {
          for (int x = 0; x < image.width; ++x) {
            int px, py;
            panelPixel(rotation, x, y, &px, &py);
            const bool ink = (bw[static_cast<size_t>(py) * 100 + px / 8] & (0x80 >> (px % 8))) == 0;
            if (ink != (image.gray[static_cast<size_t>(y) * image.width + x] < 128)) ++sharpDiff;
          }
        }
      }
      if (checkPlanes) {
        // The X4 passes (panel 800 x 480, portrait rotation), combined into
        // levels, must equal the aa4 page.
        using namespace freeink::book;
        const int pw = 800, ph = 480, wb = pw / 8;
        std::vector<uint8_t> bw(static_cast<size_t>(wb) * ph, 0xFF), lsb(bw.size(), 0), msb(bw.size(), 0);
        const FrameFormat formats[3] = {FrameFormat::X4Bw, FrameFormat::X4GrayLsb, FrameFormat::X4GrayMsb};
        uint8_t* planes[3] = {bw.data(), lsb.data(), msb.data()};
        // As on the X4: one open page, the first pass records, the others replay.
        reader.beginPage(c, p);
        for (int k = 0; k < 3; ++k) {
          FrameTarget t{planes[k], static_cast<int16_t>(pw), static_cast<int16_t>(ph), static_cast<int16_t>(wb),
                        formats[k], rotation};
          reader.drawOpenPage(t);
        }
        if (getenv("XO_STORE_TRACE") != nullptr) {
          fprintf(stderr, "[store] ch %zu p %u used %zu cap %zu list %s\n", c, p, reader.pageStoreUsed(),
                  reader.pageStoreCap(), reader.drawListComplete() ? "ok" : "NO");
        }
        reader.endPage();
        static const uint8_t kGray[4] = {255, 196, 124, 17};  // white, light, dark, black (simulator aa4)
        uint32_t diff = 0;
        for (int y = 0; y < image.height; ++y) {
          for (int x = 0; x < image.width; ++x) {
            int px, py;
            panelPixel(rotation, x, y, &px, &py);
            const size_t byte = static_cast<size_t>(py) * wb + px / 8;
            const uint8_t bit = static_cast<uint8_t>(0x80 >> (px % 8));
            const bool ink = (bw[byte] & bit) == 0, l = (lsb[byte] & bit) != 0, m = (msb[byte] & bit) != 0;
            const int level = !ink ? 0 : (l ? 2 : (m ? 1 : 3));
            if (kGray[level] != image.gray[static_cast<size_t>(y) * image.width + x]) ++diff;
          }
        }
        ++planePages;
        planeDiff += diff;
      }
      char file[64];
      snprintf(file, sizeof(file), "/ch%03zu_p%03u.png", c, p);
      if (xo::writeGrayPng(bookDir + file, image.gray.data(), image.width, image.height)) ++written;
    }
  }

  const auto& md = reader.book();
  const auto& opt = reader.options();
  const auto& budget = reader.budget();
  FILE* f = fopen((bookDir + "/report.json").c_str(), "wb");
  if (f == nullptr) return 1;
  fprintf(f,
          "{\n  \"book\": \"%s\",\n  \"title\": \"%s\",\n  \"author\": \"%s\",\n  \"language\": \"%s\",\n"
          "  \"font\": \"%s\",\n  \"options\": {\"pageWidth\": %d, \"pageHeight\": %d, \"sizePt\": %u, \"sizePx\": %u, \"hyphenate\": %s},\n"
          "  \"css\": {\"sheets\": %u, \"rules\": %u, \"skippedSheets\": %u, \"userCss\": \"%s\"},\n"
          "  \"arenas\": {\"bookHighWater\": %zu, \"layoutPeak\": %zu, \"layoutBudget\": %zu,"
          " \"renderHighWater\": %zu, \"renderBudget\": %zu},\n"
          "  \"totals\": {\"chapters\": %zu, \"okChapters\": %u, \"failedChapters\": %u, \"pages\": %u,"
          " \"layoutMs\": %.2f, \"pngWritten\": %u},\n"
          "  \"chapters\": [%s\n  ]\n}\n",
          jsonEscape(baseName(bookPath)).c_str(), jsonEscape(md.title()).c_str(), jsonEscape(md.author()).c_str(),
          jsonEscape(md.language()).c_str(), jsonEscape(reader.fontDescription()).c_str(), opt.pageWidth, opt.pageHeight, opt.sizePt, opt.sizePx(), opt.hyphenate ? "true" : "false",
          reader.cssSheets(), reader.cssRules(), reader.cssSkipped(), jsonEscape(reader.userCss()).c_str(),
          reader.bookBytes(), layoutPeak, budget.layout, reader.renderArenaHighWater(),
          budget.render, reader.chapterCount(), okChapters, failedChapters, totalPages, totalMs, written,
          chaptersJson.c_str());
  fclose(f);
  printf("%s: %zu chapters (%u ok, %u failed), %u pages, layout %.0f ms, %u PNG -> %s\n", baseName(bookPath).c_str(),
         reader.chapterCount(), okChapters, failedChapters, totalPages, totalMs, written, bookDir.c_str());
  // ready.bin must know it too: the Library shows which books are ready.
  if (interruptSeed != 0 && failedChapters == 0 && reader.unpreparedChapters() > 0) {
    fprintf(stderr, "in ready.bin, one of %zu chapters is not prepared\n", reader.unpreparedChapters());
  }
  if (interruptSeed != 0) reader.removeOldPages([&] { return rand() % 4 == 0; }), reader.removeOldPages({});
  if (interruptSeed != 0) printf("  interrupts: %u, %u of them pauses; early pages: %u differ\n", interrupts, pauses, earlyDiff);
  if (crosspoint) {
    printf("  crosspoint: layout peak %zu B (lent), layout buffers %zu B, XML pool %zu B, XML heap %zu B, 1-bit frames: %llu pixels differ\n", layoutPeak,
           bufferPeak, xmlPoolPeak, xmlHeapPeak, static_cast<unsigned long long>(sharpDiff));
  } else {
    printf("  expat heap peak %zu B\n", freeink::book::XmlSax::heapPeak());
  }
  // X4 estimate: what the device needs while it reads this book (the
  // display buffer and the system are not included).
  size_t x4Total = 0;
  {
    const size_t work = layoutPeak > reader.renderArenaHighWater() ? layoutPeak : reader.renderArenaHighWater();
    const size_t fontBytes = reader.cpfont() != nullptr ? reader.cpfont()->memoryBytes() : 0;
    x4Total = work + reader.bookBytes() + reader.sheetBytes() + reader.indexArenaHighWater() + fontBytes +
              freeink::book::XmlSax::heapPeak();
    printf("  X4 estimate %zu B: work %zu, book %zu, sheet %zu, index %zu, fonts %zu, expat %zu\n", x4Total, work,
           reader.bookBytes(), reader.sheetBytes(), reader.indexArenaHighWater(), fontBytes,
           freeink::book::XmlSax::heapPeak());
  }
  if (checkPlanes) {
    printf("  X4 planes: %u pages, %llu pixels differ from aa4\n", planePages, static_cast<unsigned long long>(planeDiff));
  }
  if (const xo::CpFamily* cf = reader.cpfont()) {
    const auto& s = cf->stats();
    printf("  font memory %zu B; glyph cache %u hits / %u misses, kern %u / %u, bitmap %u / %u, %u file reads (tables %u, classes %u, kerning %u, records %u, bitmaps %u), %u style loads\n",
           cf->memoryBytes(), s.glyphHits, s.glyphMisses, s.kernHits, s.kernMisses, s.bitmapHits, s.bitmapMisses,
           s.reads, s.byKind[0], s.byKind[1], s.byKind[2], s.byKind[3], s.byKind[4], s.styleLoads);
  }
  if (x4LimitKb > 0 && x4Total > static_cast<size_t>(x4LimitKb) * 1024) {
    printf("  FAIL: X4 estimate %zu B is over the limit of %d KB\n", x4Total, x4LimitKb);
    return 3;
  }
  return failedChapters == 0 ? 0 : 1;
}
