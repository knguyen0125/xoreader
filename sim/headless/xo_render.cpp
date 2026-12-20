// xo-render: lays out an EPUB with FreeInkBook and writes the pages as PNG
// images, with a JSON report of page counts, layout times and arena use.
//
//   xo-render [options] book.epub
//     --out DIR        output folder (default out/render)
//     --mode MODE      aa4 | bw | freeink-dither | all (default aa4)
//     --pages N        first N pages of each chapter only (default: all)
//     --no-png         report only
//     --size PX        body size in pixels (default 28)
//     --no-hyphenate   turn hyphenation off
//     --left           left-aligned body text (baseline engine)
//     --align A        XOReader: book | justify | left; add "!" to force
//     --indent E       XOReader: book | size in em; add "!" to force
//     --para-space E   XOReader: book | size in em; add "!" to force
//     --cpfont DIR     use a .cpfont family (for example out/fonts/ND_Bitter_M_SC)

#include <sys/stat.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "../core/png.h"
#include "../core/reader.h"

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

int main(int argc, char** argv) {
  std::string outDir = "out/render";
  std::string modeArg = "aa4";
  long maxPages = -1;
  bool png = true;
  xo::Options options;
  const char* bookPath = nullptr;
  for (int a = 1; a < argc; ++a) {
    const std::string arg = argv[a];
    if (arg == "--out" && a + 1 < argc) outDir = argv[++a];
    else if (arg == "--mode" && a + 1 < argc) modeArg = argv[++a];
    else if (arg == "--pages" && a + 1 < argc) maxPages = strtol(argv[++a], nullptr, 10);
    else if (arg == "--no-png") png = false;
    else if (arg == "--size" && a + 1 < argc) options.sizePx = static_cast<uint16_t>(strtoul(argv[++a], nullptr, 10));
    else if (arg == "--no-hyphenate") options.hyphenate = false;
    else if (arg == "--left") options.justify = false;
    else if (arg == "--fonts" && a + 1 < argc) options.fontDir = argv[++a];
    else if (arg == "--cpfont" && a + 1 < argc) options.cpfontDir = argv[++a];
    else if (arg == "--align" && a + 1 < argc) options.align = argv[++a];
    else if (arg == "--indent" && a + 1 < argc) options.indent = argv[++a];
    else if (arg == "--para-space" && a + 1 < argc) options.paraSpace = argv[++a];
    else if (arg == "--cache" && a + 1 < argc) options.cacheDir = argv[++a];
    else if (arg[0] != '-') bookPath = argv[a];
    else {
      fprintf(stderr, "unknown option %s\n", arg.c_str());
      return 2;
    }
  }
  if (bookPath == nullptr) {
    fprintf(stderr, "usage: xo-render [--out DIR] [--mode aa4|bw|freeink-dither|all] [--pages N] [--no-png] book.epub\n");
    return 2;
  }
  std::vector<xo::RenderMode> modes;
  if (modeArg == "all") modes = {xo::RenderMode::Aa4, xo::RenderMode::Bw, xo::RenderMode::FreeInkDither};
  else if (modeArg == "aa4") modes = {xo::RenderMode::Aa4};
  else if (modeArg == "bw") modes = {xo::RenderMode::Bw};
  else if (modeArg == "freeink-dither") modes = {xo::RenderMode::FreeInkDither};
  else {
    fprintf(stderr, "unknown mode %s\n", modeArg.c_str());
    return 2;
  }

  xo::Reader reader;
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
  std::string chaptersJson;
  for (size_t c = 0; c < reader.chapterCount(); ++c) {
    const xo::ChapterInfo& info = reader.layoutChapter(c);
    const bool ok = info.status == xo::BookStatus::Ok;
    ok ? ++okChapters : ++failedChapters;
    totalPages += info.pages;
    totalMs += info.layoutMs;
    if (info.layoutHighWater > layoutPeak) layoutPeak = info.layoutHighWater;
    char row[512];
    snprintf(row, sizeof(row),
             "%s\n    {\"index\": %zu, \"href\": \"%s\", \"status\": \"%s\", \"pages\": %u, "
             "\"layoutMs\": %.2f, \"layoutHighWater\": %zu}",
             c ? "," : "", c, jsonEscape(info.href).c_str(), freeink::book::bookStatusName(info.status), info.pages,
             info.layoutMs, info.layoutHighWater);
    chaptersJson += row;
    if (!png) continue;
    const uint32_t limit = maxPages < 0 ? info.pages : static_cast<uint32_t>(maxPages) < info.pages
                                                           ? static_cast<uint32_t>(maxPages)
                                                           : info.pages;
    for (xo::RenderMode mode : modes) {
      const std::string modeDir = bookDir + "/" + xo::renderModeName(mode);
      makeDirs(modeDir);
      for (uint32_t p = 0; p < limit; ++p) {
        xo::Image image;
        if (!reader.renderPage(c, p, mode, &image)) continue;
        char file[64];
        snprintf(file, sizeof(file), "/ch%03zu_p%03u.png", c, p);
        if (xo::writeGrayPng(modeDir + file, image.gray.data(), image.width, image.height)) ++written;
      }
    }
  }

  const auto& md = reader.metadata();
  const auto& opt = reader.options();
  const auto& budget = reader.budget();
  FILE* f = fopen((bookDir + "/report.json").c_str(), "wb");
  if (f == nullptr) return 1;
  fprintf(f,
          "{\n  \"book\": \"%s\",\n  \"title\": \"%s\",\n  \"author\": \"%s\",\n  \"language\": \"%s\",\n"
          "  \"font\": \"%s\",\n  \"options\": {\"pageWidth\": %d, \"pageHeight\": %d, \"sizePx\": %u, \"hyphenate\": %s, \"justify\": %s},\n"
          "  \"css\": {\"sheets\": %u, \"rules\": %u, \"skippedSheets\": %u, \"userCss\": \"%s\"},\n"
          "  \"arenas\": {\"bookHighWater\": %zu, \"bookBudget\": %zu, \"layoutPeak\": %zu, \"layoutBudget\": %zu,"
          " \"renderHighWater\": %zu, \"renderBudget\": %zu},\n"
          "  \"totals\": {\"chapters\": %zu, \"okChapters\": %u, \"failedChapters\": %u, \"pages\": %u,"
          " \"layoutMs\": %.2f, \"pngWritten\": %u},\n"
          "  \"chapters\": [%s\n  ]\n}\n",
          jsonEscape(baseName(bookPath)).c_str(), jsonEscape(md.title).c_str(), jsonEscape(md.author).c_str(),
          jsonEscape(md.language).c_str(), jsonEscape(reader.fontDescription()).c_str(), opt.pageWidth, opt.pageHeight, opt.sizePx, opt.hyphenate ? "true" : "false",
          opt.justify ? "true" : "false", reader.cssSheets(), reader.cssRules(), reader.cssSkipped(), jsonEscape(reader.userCss()).c_str(),
          reader.bookArenaHighWater(), budget.book, layoutPeak, budget.layout, reader.renderArenaHighWater(),
          budget.render, reader.chapterCount(), okChapters, failedChapters, totalPages, totalMs, written,
          chaptersJson.c_str());
  fclose(f);
  printf("%s: %zu chapters (%u ok, %u failed), %u pages, layout %.0f ms, %u PNG -> %s\n", baseName(bookPath).c_str(),
         reader.chapterCount(), okChapters, failedChapters, totalPages, totalMs, written, bookDir.c_str());
  return failedChapters == 0 ? 0 : 1;
}
