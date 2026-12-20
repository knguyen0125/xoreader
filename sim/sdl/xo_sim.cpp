// xo-sim: an SDL2 window that shows an EPUB as the Xteink X4 would, with
// FreeInkBook doing the layout and rendering.
//
//   xo-sim [--scale N] [--mode aa4|bw|freeink-dither] [--size PX] book.epub
//
// Keys:
//   Right, Space, PageDown   next page        Left, PageUp   previous page
//   Down                     next chapter     Up             previous chapter
//   M                        next render mode (aa4, bw, freeink-dither)
//   S                        save the page as a PNG in out/shots
//   Q, Escape                quit
//
// --smoke renders three pages without a window and exits (for scripts).

#include <SDL.h>
#include <sys/stat.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "../core/png.h"
#include "../core/reader.h"

namespace {

const xo::RenderMode kModes[] = {xo::RenderMode::Aa4, xo::RenderMode::Bw, xo::RenderMode::FreeInkDither};

struct Position {
  size_t chapter = 0;
  uint32_t page = 0;
};

// Moves to the next page that exists, across chapter ends. Returns false at
// the end of the book.
bool step(xo::Reader& reader, Position& pos, int delta) {
  Position p = pos;
  if (delta > 0) {
    if (p.page + 1 < reader.layoutChapter(p.chapter).pages) {
      ++p.page;
    } else {
      do {
        if (p.chapter + 1 >= reader.chapterCount()) return false;
        ++p.chapter;
      } while (reader.layoutChapter(p.chapter).pages == 0);
      p.page = 0;
    }
  } else {
    if (p.page > 0) {
      --p.page;
    } else {
      do {
        if (p.chapter == 0) return false;
        --p.chapter;
      } while (reader.layoutChapter(p.chapter).pages == 0);
      p.page = reader.layoutChapter(p.chapter).pages - 1;
    }
  }
  pos = p;
  return true;
}

bool jumpChapter(xo::Reader& reader, Position& pos, int delta) {
  size_t c = pos.chapter;
  do {
    if (delta > 0 ? c + 1 >= reader.chapterCount() : c == 0) return false;
    c = delta > 0 ? c + 1 : c - 1;
  } while (reader.layoutChapter(c).pages == 0);
  pos.chapter = c;
  pos.page = 0;
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  xo::Options options;
  int scale = 1;
  size_t modeIndex = 0;
  bool smoke = false;
  const char* bookPath = nullptr;
  for (int a = 1; a < argc; ++a) {
    const std::string arg = argv[a];
    if (arg == "--scale" && a + 1 < argc) scale = atoi(argv[++a]);
    else if (arg == "--size" && a + 1 < argc) options.sizePx = static_cast<uint16_t>(strtoul(argv[++a], nullptr, 10));
    else if (arg == "--mode" && a + 1 < argc) {
      const std::string m = argv[++a];
      for (size_t i = 0; i < 3; ++i) {
        if (m == xo::renderModeName(kModes[i])) modeIndex = i;
      }
    } else if (arg == "--smoke") smoke = true;
    else if (arg == "--no-hyphenate") options.hyphenate = false;
    else if (arg == "--left") options.justify = false;
    else if (arg == "--fonts" && a + 1 < argc) options.fontDir = argv[++a];
    else if (arg == "--cpfont" && a + 1 < argc) options.cpfontDir = argv[++a];
    else if (arg == "--align" && a + 1 < argc) options.align = argv[++a];
    else if (arg == "--indent" && a + 1 < argc) options.indent = argv[++a];
    else if (arg == "--para-space" && a + 1 < argc) options.paraSpace = argv[++a];
    else if (arg[0] != '-') bookPath = argv[a];
  }
  if (bookPath == nullptr) {
    fprintf(stderr, "usage: xo-sim [--scale N] [--mode aa4|bw|freeink-dither] [--size PX] book.epub\n");
    return 2;
  }

  xo::Reader reader;
  std::string error;
  if (!reader.open(bookPath, options, &error)) {
    fprintf(stderr, "%s\n", error.c_str());
    return 1;
  }
  Position pos;
  while (pos.chapter < reader.chapterCount() && reader.layoutChapter(pos.chapter).pages == 0) ++pos.chapter;

  const int w = options.pageWidth;
  const int h = options.pageHeight;
  xo::Image image;

  if (smoke) {
    for (int i = 0; i < 3; ++i) {
      if (!reader.renderPage(pos.chapter, pos.page, kModes[modeIndex], &image)) {
        fprintf(stderr, "render failed at chapter %zu page %u\n", pos.chapter, pos.page);
        return 1;
      }
      printf("smoke: chapter %zu page %u ok\n", pos.chapter, pos.page);
      if (!step(reader, pos, +1)) break;
    }
    return 0;
  }

  if (SDL_Init(SDL_INIT_VIDEO) != 0) {
    fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
    return 1;
  }
  SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");  // nearest: show the real pixels
  SDL_Window* window = SDL_CreateWindow("xo-sim", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, w * scale,
                                        h * scale, SDL_WINDOW_ALLOW_HIGHDPI | SDL_WINDOW_RESIZABLE);
  SDL_Renderer* renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
  if (window == nullptr || renderer == nullptr) {
    fprintf(stderr, "SDL window: %s\n", SDL_GetError());
    return 1;
  }
  SDL_RenderSetLogicalSize(renderer, w, h);
  SDL_Texture* texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STREAMING, w, h);
  std::vector<uint8_t> rgb(static_cast<size_t>(w) * h * 3);

  const auto draw = [&]() {
    const xo::RenderMode mode = kModes[modeIndex];
    if (!reader.renderPage(pos.chapter, pos.page, mode, &image)) {
      image.gray.assign(static_cast<size_t>(w) * h, 255);
    }
    for (size_t i = 0; i < image.gray.size(); ++i) {
      rgb[i * 3] = rgb[i * 3 + 1] = rgb[i * 3 + 2] = image.gray[i];
    }
    SDL_UpdateTexture(texture, nullptr, rgb.data(), w * 3);
    SDL_RenderClear(renderer);
    SDL_RenderCopy(renderer, texture, nullptr, nullptr);
    SDL_RenderPresent(renderer);
    char title[256];
    snprintf(title, sizeof(title), "%s  |  chapter %zu/%zu  page %u/%u  |  %s", reader.metadata().title,
             pos.chapter + 1, reader.chapterCount(), pos.page + 1, reader.layoutChapter(pos.chapter).pages,
             xo::renderModeName(mode));
    SDL_SetWindowTitle(window, title);
  };

  draw();
  bool running = true;
  SDL_Event event;
  while (running && SDL_WaitEvent(&event)) {
    if (event.type == SDL_QUIT) break;
    if (event.type == SDL_WINDOWEVENT) {
      draw();
      continue;
    }
    if (event.type != SDL_KEYDOWN) continue;
    bool changed = false;
    switch (event.key.keysym.sym) {
      case SDLK_RIGHT:
      case SDLK_SPACE:
      case SDLK_PAGEDOWN: changed = step(reader, pos, +1); break;
      case SDLK_LEFT:
      case SDLK_PAGEUP: changed = step(reader, pos, -1); break;
      case SDLK_DOWN: changed = jumpChapter(reader, pos, +1); break;
      case SDLK_UP: changed = jumpChapter(reader, pos, -1); break;
      case SDLK_m:
        modeIndex = (modeIndex + 1) % 3;
        changed = true;
        break;
      case SDLK_s: {
        mkdir("out", 0755);
        mkdir("out/shots", 0755);
        char file[96];
        snprintf(file, sizeof(file), "out/shots/ch%03zu_p%03u_%s.png", pos.chapter, pos.page,
                 xo::renderModeName(kModes[modeIndex]));
        if (xo::writeGrayPng(file, image.gray.data(), image.width, image.height)) printf("saved %s\n", file);
        break;
      }
      case SDLK_q:
      case SDLK_ESCAPE: running = false; break;
      default: break;
    }
    if (changed) draw();
  }
  SDL_DestroyTexture(texture);
  SDL_DestroyRenderer(renderer);
  SDL_DestroyWindow(window);
  SDL_Quit();
  return 0;
}
