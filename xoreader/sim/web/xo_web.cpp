// The reader core for a browser: opens /book.epub with the fonts in /fonts and
// draws its pages, as xo-render does. The page of the font builder uses it for
// its preview. The files are in the memory file system of Emscripten, and
// JavaScript writes them (Module.FS).
#include <emscripten/emscripten.h>

#include <memory>
#include <string>

#include "../core/reader.h"

namespace {
std::unique_ptr<xo::Reader> reader;
xo::Options options;
xo::Image image;
std::string error;
}  // namespace

extern "C" {

// 1: open. 0: see xw_error.
EMSCRIPTEN_KEEPALIVE int xw_open(int sizePt, int antialias, int width, int height) {
  reader.reset();
  error.clear();
  options = xo::Options{};
  options.cpfontDir = "/fonts";
  options.cacheDir = "/cache";
  options.sizePt = static_cast<uint16_t>(sizePt);
  options.antialias = antialias != 0;
  options.pageWidth = static_cast<int16_t>(width);
  options.pageHeight = static_cast<int16_t>(height);
  reader = std::make_unique<xo::Reader>();
  if (reader->open("/book.epub", options, &error)) return 1;
  reader.reset();
  return 0;
}

EMSCRIPTEN_KEEPALIVE const char* xw_error() { return error.c_str(); }

EMSCRIPTEN_KEEPALIVE int xw_chapters() { return reader ? static_cast<int>(reader->chapterCount()) : 0; }

// Lays the chapter out if necessary. -1: not possible.
EMSCRIPTEN_KEEPALIVE int xw_pages(int chapter) {
  if (!reader || chapter < 0 || chapter >= xw_chapters()) return -1;
  const xo::ChapterInfo& info = reader->layoutChapter(static_cast<size_t>(chapter));
  return info.status == xo::BookStatus::Ok ? static_cast<int>(info.pages) : -1;
}

// width x height gray values, 0 = black; valid until the next call. nullptr: no such page.
EMSCRIPTEN_KEEPALIVE const uint8_t* xw_page(int chapter, int page) {
  if (page < 0 || page >= xw_pages(chapter)) return nullptr;
  return reader->renderPage(static_cast<size_t>(chapter), static_cast<uint32_t>(page), &image) ? image.gray.data()
                                                                                                : nullptr;
}

EMSCRIPTEN_KEEPALIVE void xw_close() { reader.reset(); }
}
