// FreeInkBook — streaming PNG/JPEG decode → scaled grayscale rows.

#include <memory>
#include <new>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "render/ImageRenderer.h"
#include "JpegScans.h"

#include <string.h>

#include <pngle.h>
#include <tjpgd.h>

#include "epub/ImageProbe.h"


// XOReader: pngle allocates through these (see src/vendor/pngle_impl.c).
// While a PNG decodes, they take memory from the render scratch arena (it is
// released after the decode). What does not fit there comes from the heap:
// the decoder's own block (41 KB) fills most of CrossPoint's 48 KB, and a
// wide image needs row buffers of some KB more.
static freeink::font::Arena* gPngleArena = nullptr;
static void* gPngleHeap[12];  // the heap blocks of the current decode
static void pngleRelease() {
  for (void*& p : gPngleHeap) {
    free(p);
    p = nullptr;
  }
}
extern "C" void* xo_pngle_calloc(size_t count, size_t size) {
  if (gPngleArena != nullptr) {
    if (count != 0 && size > SIZE_MAX / count) return nullptr;
    void* p = gPngleArena->alloc(count * size, alignof(max_align_t));
    if (p != nullptr) {
      memset(p, 0, count * size);
      return p;
    }
#if !defined(ARDUINO)
    if (getenv("XO_IMAGE_TRACE") != nullptr) fprintf(stderr, "[image] %zu B on the heap\n", count * size);
#endif
    for (void*& slot : gPngleHeap) {
      if (slot == nullptr) return slot = calloc(count, size);
    }
    return nullptr;
  }
  return calloc(count, size);
}
extern "C" void xo_pngle_free(void* ptr) {
  if (gPngleArena == nullptr) {
    free(ptr);
    return;
  }
  for (void*& slot : gPngleHeap) {
    if (slot != nullptr && slot == ptr) {
      free(slot);
      slot = nullptr;
      return;
    }
  }
}

namespace freeink {
namespace book {

namespace {

// Maps completed source rows to output rows with box-filter averaging: every
// source pixel contributes to exactly one output pixel, so downscales keep
// tonal detail instead of sampling every Nth pixel (nearest-neighbor's
// aliasing reads as blur/jaggies on photos).
struct RowScaler {
  uint16_t srcW = 0;
  uint16_t srcH = 0;
  uint16_t dstW = 0;
  uint16_t dstH = 0;
  uint8_t* dstRow = nullptr;
  uint32_t* sums = nullptr;    // dstW accumulators
  uint16_t* counts = nullptr;  // dstW sample counts
  ImageRowFn rowFn = nullptr;
  void* user = nullptr;
  uint32_t nextDst = 0;
  bool stopped = false;
  bool failed = false;

  void resetAccum() {
    memset(sums, 0, static_cast<size_t>(dstW) * sizeof(uint32_t));
    memset(counts, 0, static_cast<size_t>(dstW) * sizeof(uint16_t));
  }

  // XOReader: an image that is shown larger than its file: each output pixel
  // lies between two source pixels in both directions (bilinear). The
  // accumulators hold the last two source rows, already dstW wide.
  bool feedEnlarged(uint32_t srcY, const uint8_t* gray) {
    auto* before = reinterpret_cast<uint8_t*>(sums);
    uint8_t* now = before + dstW;
    if (srcY > 0) memcpy(before, now, dstW);
    const uint32_t stepX = dstW > 1 ? (static_cast<uint32_t>(srcW - 1) << 16) / (dstW - 1u) : 0;
    for (uint32_t x = 0; x < dstW; ++x) {
      const uint32_t at = x * stepX, k = at >> 16, part = at >> 8 & 255;
      const uint32_t next = k + 1 < srcW ? k + 1 : k;
      now[x] = static_cast<uint8_t>((gray[k] * (256 - part) + gray[next] * part) >> 8);
    }
    if (srcY == 0) memcpy(before, now, dstW);
    const bool last = srcY + 1 >= srcH;
    while (nextDst < dstH) {
      const uint32_t at = dstH > 1 ? static_cast<uint32_t>((static_cast<uint64_t>(nextDst) * (srcH - 1u) << 8) / (dstH - 1u)) : 0;
      if (!last && at > srcY << 8) break;  // it needs the next row
      const uint32_t part = srcY == 0 || at >= srcY << 8 ? 256 : at - ((srcY - 1) << 8);
      for (uint32_t x = 0; x < dstW; ++x) dstRow[x] = static_cast<uint8_t>((before[x] * (256 - part) + now[x] * part) >> 8);
      if (!rowFn(user, static_cast<uint16_t>(nextDst), dstRow, dstW)) {
        stopped = true;
        return false;
      }
      ++nextDst;
    }
    return true;
  }

  bool emitAveraged() {
    for (uint32_t x = 0; x < dstW; ++x) {
      const uint32_t n = counts[x];
      dstRow[x] = n > 1 ? static_cast<uint8_t>(sums[x] / n) : n == 1 ? static_cast<uint8_t>(sums[x]) : 0xFF;
    }
    if (!rowFn(user, static_cast<uint16_t>(nextDst), dstRow, dstW)) {
      stopped = true;
      return false;
    }
    ++nextDst;
    resetAccum();
    return true;
  }

  // Feeds one completed source row; emits output rows as their source bands
  // complete.
  bool feedSourceRow(uint32_t srcY, const uint8_t* gray) {
    if (dstW > srcW || dstH > srcH) return feedEnlarged(srcY, gray);
    // Emit any output rows whose source band ended before this row.
    while (nextDst < dstH &&
           srcY >= (nextDst + 1) * srcH / dstH) {  // both below 65536
      if (!emitAveraged()) return false;
    }
    if (nextDst >= dstH) return true;
    if (dstW == srcW && dstH == srcH) {  // as large as its file
      if (rowFn(user, static_cast<uint16_t>(nextDst), gray, dstW)) {
        ++nextDst;
        return true;
      }
      stopped = true;
      return false;
    }
    // Pixel x belongs to column x * dstW / srcW: counted, because a division
    // for each pixel (64 bits, without hardware) took most of the time.
    uint32_t dx = 0, part = 0, sum = 0, n = 0;
    for (uint32_t x = 0; x < srcW; ++x) {
      sum += gray[x];
      ++n;
      part += dstW;
      if (part >= srcW) {
        part -= srcW;
        sums[dx] += sum;
        counts[dx] = static_cast<uint16_t>(counts[dx] + n);
        ++dx;
        sum = n = 0;
      }
    }
    // Last source row of the image: flush the final band.
    if (srcY + 1 == srcH) {
      while (nextDst < dstH) {
        if (!emitAveraged()) return false;
      }
    }
    return true;
  }
};

bool initScaler(RowScaler& scaler, Arena& scratch) {
  scaler.dstRow = static_cast<uint8_t*>(scratch.alloc(scaler.dstW, 1));
  scaler.sums = scratch.allocArray<uint32_t>(scaler.dstW);
  scaler.counts = scratch.allocArray<uint16_t>(scaler.dstW);
  if (scaler.dstRow == nullptr || scaler.sums == nullptr || scaler.counts == nullptr) {
    return false;
  }
  scaler.resetAccum();
  return true;
}

uint8_t rgbaToGray(const uint8_t rgba[4]) {
  const int32_t gray =
      (rgba[0] * 299 + rgba[1] * 587 + rgba[2] * 114) / 1000;
  if (rgba[3] == 255) return static_cast<uint8_t>(gray);
  // Blend over white (e-paper background).
  return static_cast<uint8_t>(255 - ((255 - gray) * rgba[3]) / 255);
}

// XOReader: some rows of an interlaced picture (PNG, GIF). Its rows do not come in
// sequence, and there is no memory for all of them. So the file is decoded again and
// again, and each time a part of the rows stays here. The first part of such a file
// is each 8th pixel of the picture, then each 4th, each 2nd: a large picture needs
// only as much of it as the screen can show.
struct RowBand {
  static constexpr uint32_t kBytes = 16 * 1024;
  std::unique_ptr<uint8_t[]> pixels;
  uint32_t top = 0, rows = 0;
  uint32_t step = 1;  // each pixel, or each 2nd, 4th, 8th
  bool full = false;  // the rest of the file has only pixels between these
  // `part`: 1 / part of the data is enough for twice the step (GIF: 2, PNG: 4).
  void plan(uint32_t w, uint32_t h, const PageImage& image, uint32_t part) {
    step = 8;
    while (step > 1 && (w / step < image.width || h / step < image.height)) step /= 2;
    for (; step < 8; step *= 2) {
      const uint32_t rounds = (w / step + 1) * (h / step + 1) / kBytes + 1;
      if (rounds <= 20 * (step == 1 ? 1 : step == 2 ? part : part * part)) break;
    }
  }
  bool allocate(uint32_t w, uint32_t h) {
    rows = kBytes / w > 0 ? kBytes / w : 1;
    if (rows > h) rows = h;
    for (;; rows /= 2) {
      pixels.reset(new (std::nothrow) uint8_t[w * rows]);
      if (pixels || rows == 1) return pixels != nullptr;
    }
  }
  bool has(uint32_t y) const { return y >= top && y < top + rows; }
  void clear(uint32_t w) { memset(pixels.get(), 0xFF, w * rows); }
  // Hands the rows on. False: that was the last part, or the caller stops.
  bool next(RowScaler& scaler) {
    for (uint32_t y = top; y < top + rows && y < scaler.srcH; ++y) {
      if (!scaler.feedSourceRow(y, pixels.get() + (y - top) * scaler.srcW)) return false;
    }
    top += rows;
    return top < scaler.srcH;
  }
};

// --- PNG ---------------------------------------------------------------------

struct PngState {
  RowScaler scaler;
  uint8_t* srcRow = nullptr;   // srcW grayscale accumulation
  uint32_t currentY = 0;
  bool interlaced = false;
  RowBand band;
};

void pngInitCallback(pngle_t* pngle, uint32_t w, uint32_t h) {
  PngState* state = static_cast<PngState*>(pngle_get_user_data(pngle));
  (void)w;
  (void)h;
  state->interlaced = pngle_get_ihdr(pngle)->interlace != 0;
}

void pngDrawCallback(pngle_t* pngle, uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                     const uint8_t rgba[4]) {
  PngState* state = static_cast<PngState*>(pngle_get_user_data(pngle));
  if (state->scaler.stopped) return;
  (void)w;
  (void)h;
  if (state->interlaced) {
    RowBand& band = state->band;
    if (!band.pixels || band.full) return;
    if (((x | y) & (band.step - 1)) != 0) {
      band.full = true;
      return;
    }
    x /= band.step;
    y /= band.step;
    if (band.has(y) && x < state->scaler.srcW) band.pixels[(y - band.top) * state->scaler.srcW + x] = rgbaToGray(rgba);
    return;
  }
  if (y != state->currentY) {
    // Source row finished (pngle emits strictly in raster order when
    // non-interlaced).
    if (!state->scaler.feedSourceRow(state->currentY, state->srcRow)) return;
    state->currentY = y;
  }
  if (x < state->scaler.srcW) state->srcRow[x] = rgbaToGray(rgba);
}

// Decodes the file once. For an interlaced one, `state.band` gets its rows.
BookStatus decodePng(BookSource& source, const ZipEntry& entry, PngState& state, Arena& scratch) {
  const uint16_t srcW = state.scaler.srcW;
  ZipEntryReader reader;
  BookStatus status = reader.open(source, entry, scratch);
  if (status != BookStatus::Ok) return status;

  gPngleArena = &scratch;
  pngle_t* pngle = pngle_new();
  if (pngle == nullptr) {
    gPngleArena = nullptr;
    pngleRelease();
    return BookStatus::OutOfMemory;
  }
  // After the decoder: its block (41 KB) must get its place in CrossPoint's
  // 48 KB. With these buffers first, it went to the heap for a wide image.
  constexpr uint32_t kRead = 4096;
  state.srcRow = static_cast<uint8_t*>(xo_pngle_calloc(srcW, 1));
  uint8_t* readBuf = static_cast<uint8_t*>(xo_pngle_calloc(kRead, 1));
  if (state.srcRow == nullptr || readBuf == nullptr) {
    pngle_destroy(pngle);
    gPngleArena = nullptr;
    pngleRelease();
    return BookStatus::OutOfMemory;
  }
  memset(state.srcRow, 0xFF, srcW);
  pngle_set_user_data(pngle, &state);
  pngle_set_init_callback(pngle, pngInitCallback);
  pngle_set_draw_callback(pngle, pngDrawCallback);

  status = BookStatus::Ok;
  uint32_t kept = 0;  // bytes that the decoder left: the start of a chunk's header or checksum
  for (;;) {
    const int32_t n = reader.read(readBuf + kept, kRead - kept);
    if (n < 0) {
      status = BookStatus::IoError;
      break;
    }
    if (n == 0) break;
    const uint32_t have = kept + static_cast<uint32_t>(n);
    const int used = pngle_feed(pngle, readBuf, have);
    if (used < 0 || (used == 0 && have == kRead)) {
      status = BookStatus::ParseError;
      break;
    }
    kept = have - static_cast<uint32_t>(used);
    if (kept > 0) memmove(readBuf, readBuf + used, kept);
    if (state.interlaced && !state.band.pixels) break;  // now it is known: see renderPng
    if (state.band.full) break;
    if (state.scaler.stopped) break;
  }
  if (status == BookStatus::Ok && !state.scaler.stopped && !state.interlaced) {
    state.scaler.feedSourceRow(state.currentY, state.srcRow);  // flush last row
  }
  pngle_destroy(pngle);
  gPngleArena = nullptr;
  pngleRelease();
  return status;
}

BookStatus renderPng(BookSource& source, const ZipEntry& entry, const PageImage& image, uint16_t srcW, uint16_t srcH, Arena& scratch,
                     ImageRowFn rowFn, void* user) {
  PngState state;
  state.scaler.srcW = srcW;
  state.scaler.srcH = srcH;
  state.scaler.dstW = image.width;
  state.scaler.dstH = image.height;
  state.scaler.rowFn = rowFn;
  state.scaler.user = user;
  if (!initScaler(state.scaler, scratch)) return BookStatus::OutOfMemory;

  const size_t mark = scratch.mark();
  BookStatus status = decodePng(source, entry, state, scratch);
  if (!state.interlaced) return status;
  if (status == BookStatus::IoError || status == BookStatus::OutOfMemory) return status;
  RowBand& band = state.band;
  band.plan(srcW, srcH, image, 4);
  state.scaler.srcW = static_cast<uint16_t>((srcW + band.step - 1) / band.step);
  state.scaler.srcH = static_cast<uint16_t>((srcH + band.step - 1) / band.step);
  if (!band.allocate(state.scaler.srcW, state.scaler.srcH)) return BookStatus::OutOfMemory;
  do {
    scratch.release(mark);
    band.full = false;
    band.clear(state.scaler.srcW);
    status = decodePng(source, entry, state, scratch);
    if (status == BookStatus::IoError || status == BookStatus::OutOfMemory) return status;
  } while (band.next(state.scaler));
  return status;
}

// --- GIF (XOReader) ----------------------------------------------------------
// The first picture of the file.

struct GifState {
  static constexpr uint32_t kCodes = 4096;
  static constexpr uint32_t kRead = 512;
  uint16_t prefix[kCodes];
  uint8_t suffix[kCodes];
  uint8_t stack[kCodes];
  uint8_t gray[256];
  uint8_t buf[kRead];
  uint32_t have = 0, at = 0;
  bool ioError = false;
  ZipEntryReader reader;

  int next() {
    if (at == have) {
      const int32_t n = reader.read(buf, kRead);
      if (n < 0) ioError = true;
      if (n <= 0) return -1;
      have = static_cast<uint32_t>(n);
      at = 0;
    }
    return buf[at++];
  }
  int next16() {
    const int low = next(), high = next();
    return high < 0 ? -1 : low | high << 8;
  }
  bool palette(uint32_t colors) {
    for (uint32_t k = 0; k < colors; ++k) {
      const int r = next(), g = next(), b = next();
      if (b < 0) return false;
      const uint8_t rgba[4] = {static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b), 255};
      gray[k] = rgbaToGray(rgba);
    }
    return true;
  }
  bool skipBlocks() {
    for (;;) {
      const int n = next();
      if (n < 0) return false;
      if (n == 0) return true;
      for (int k = 0; k < n; ++k) {
        if (next() < 0) return false;
      }
    }
  }
};

// Decodes the file once. For an interlaced one: into `band`, when it has memory.
BookStatus decodeGif(BookSource& source, const ZipEntry& entry, const PageImage& image, RowScaler& scaler, RowBand& band, bool* interlaced,
                     Arena& scratch, ImageRowFn rowFn, void* user) {
  auto* gif = static_cast<GifState*>(scratch.alloc(sizeof(GifState), alignof(GifState)));
  if (gif == nullptr) return BookStatus::OutOfMemory;
  gif = new (gif) GifState();
  BookStatus status = gif->reader.open(source, entry, scratch);
  if (status != BookStatus::Ok) return status;
  const auto damaged = [&] { return gif->ioError ? BookStatus::IoError : BookStatus::ParseError; };

  for (int k = 0; k < 10; ++k) gif->next();  // the size: known
  const int flags = gif->next();
  gif->next();
  if (gif->next() < 0) return damaged();
  if ((flags & 0x80) != 0 && !gif->palette(2u << (flags & 7))) return damaged();
  int transparent = -1;
  uint16_t w = 0, h = 0;
  for (;;) {
    const int kind = gif->next();
    if (kind == 0x21) {
      if (gif->next() == 0xF9) {  // graphic control
        gif->next();
        const int packed = gif->next();
        gif->next16();
        const int index = gif->next();
        if ((packed & 1) != 0) transparent = index;
      }
      if (!gif->skipBlocks()) return damaged();
      continue;
    }
    if (kind != 0x2C) return damaged();
    gif->next16();
    gif->next16();
    w = static_cast<uint16_t>(gif->next16());
    h = static_cast<uint16_t>(gif->next16());
    const int packed = gif->next();
    if (packed < 0 || w == 0 || h == 0) return damaged();
    *interlaced = (packed & 0x40) != 0;
    if ((packed & 0x80) != 0 && !gif->palette(2u << (packed & 7))) return damaged();
    break;
  }
  if (transparent >= 0) gif->gray[transparent & 255] = 255;

  if (scaler.srcW == 0) {
    scaler.srcW = w;
    scaler.srcH = h;
    scaler.dstW = image.width;
    scaler.dstH = image.height;
    scaler.rowFn = rowFn;
    scaler.user = user;
  }
  if (*interlaced && !band.pixels) {
    band.plan(w, h, image, 2);
    scaler.srcW = static_cast<uint16_t>((w + band.step - 1) / band.step);
    scaler.srcH = static_cast<uint16_t>((h + band.step - 1) / band.step);
    if (!band.allocate(scaler.srcW, scaler.srcH)) return BookStatus::OutOfMemory;
    band.clear(scaler.srcW);
  }
  auto* row = static_cast<uint8_t*>(scratch.alloc(w, 1));
  if (row == nullptr || (!*interlaced && !initScaler(scaler, scratch))) return BookStatus::OutOfMemory;
  // Interlaced: each 8th row, the ones between them, each 4th, each 2nd.
  static constexpr uint8_t kFirst[4] = {0, 4, 2, 1}, kStep[4] = {8, 8, 4, 2};
  uint32_t pass = 0, place = 0;

  const int first = gif->next();
  if (first < 1 || first > 8) return damaged();
  const uint32_t clear = 1u << first, end = clear + 1;
  uint32_t size = static_cast<uint32_t>(first) + 1, count = end + 1, bits = 0, bitCount = 0, last = UINT32_MAX;
  uint8_t firstByte = 0;
  uint32_t x = 0, y = 0;
  int block = 0;
  for (;;) {
    while (bitCount < size) {
      if (block == 0) {
        block = gif->next();
        if (block <= 0) return damaged();
      }
      const int b = gif->next();
      if (b < 0) return damaged();
      --block;
      bits |= static_cast<uint32_t>(b) << bitCount;
      bitCount += 8;
    }
    uint32_t code = bits & ((1u << size) - 1);
    bits >>= size;
    bitCount -= size;
    if (code == clear) {
      size = static_cast<uint32_t>(first) + 1;
      count = end + 1;
      last = UINT32_MAX;
      continue;
    }
    if (code == end) return damaged();  // before the last row
    uint32_t depth = 0;
    const uint32_t given = code;
    if (last == UINT32_MAX) {
      if (code >= clear) return damaged();
      firstByte = static_cast<uint8_t>(code);
    } else {
      if (code > count) return damaged();
      if (code == count) {  // the string that this code makes
        gif->stack[depth++] = firstByte;
        code = last;
      }
      while (code > end) {
        if (depth >= GifState::kCodes) return damaged();
        gif->stack[depth++] = gif->suffix[code];
        code = gif->prefix[code];
      }
      firstByte = static_cast<uint8_t>(code);
      if (count < GifState::kCodes) {
        gif->prefix[count] = static_cast<uint16_t>(last);
        gif->suffix[count] = firstByte;
        ++count;
        if (count == 1u << size && size < 12) ++size;
      }
    }
    last = given;
    uint8_t value = firstByte;
    for (;;) {
      row[x] = gif->gray[value];
      if (++x == w) {
        x = 0;
        if (*interlaced) {
          if ((place & (band.step - 1)) != 0) return BookStatus::Ok;  // the rest is between these rows
          if (band.has(place / band.step)) {
            uint8_t* to = band.pixels.get() + (place / band.step - band.top) * scaler.srcW;
            for (uint32_t k = 0; k < scaler.srcW; ++k) to[k] = row[k * band.step];
          }
          place += kStep[pass];
          while (place >= h && pass < 3) place = kFirst[++pass];
        } else if (!scaler.feedSourceRow(y, row)) {
          return BookStatus::Ok;  // the caller stops
        }
        if (++y == h) return BookStatus::Ok;
      }
      if (depth == 0) break;
      value = gif->stack[--depth];
    }
  }
}

BookStatus renderGif(BookSource& source, const ZipEntry& entry, const PageImage& image, Arena& scratch, ImageRowFn rowFn,
                     void* user) {
  RowScaler scaler;
  RowBand band;
  bool interlaced = false;
  BookStatus status = decodeGif(source, entry, image, scaler, band, &interlaced, scratch, rowFn, user);
  if (!interlaced || status == BookStatus::IoError || status == BookStatus::OutOfMemory || !band.pixels) return status;
  // The memory of the scaler stays over all rounds: it comes from the heap here.
  const std::unique_ptr<uint32_t[]> own(new (std::nothrow) uint32_t[image.width * 7u / 4u + 4u]);
  if (!own) return BookStatus::OutOfMemory;
  Arena arena;
  arena.init(own.get(), (image.width * 7u / 4u + 4u) * sizeof(uint32_t));
  if (!initScaler(scaler, arena)) return BookStatus::OutOfMemory;
  const size_t mark = scratch.mark();
  while (band.next(scaler)) {
    scratch.release(mark);
    band.clear(scaler.srcW);
    status = decodeGif(source, entry, image, scaler, band, &interlaced, scratch, rowFn, user);
    if (status == BookStatus::IoError || status == BookStatus::OutOfMemory) return status;
  }
  return status;
}

// --- JPEG --------------------------------------------------------------------

struct JpegState {
  RowScaler scaler;
  ZipEntryReader* reader = nullptr;
  uint8_t* skipBuf = nullptr;
  uint8_t* band = nullptr;      // srcW × kBandRows grayscale
  uint16_t bandW = 0;
  uint32_t bandTop = 0;         // source y of band row 0
  uint32_t bandFilled = 0;      // rows known to be complete (top-based)
  bool ioError = false;
  // The decoder asks for 512 bytes at a time: read more at once.
  static constexpr uint32_t kAhead = 4096;
  uint8_t* ahead = nullptr;
  uint32_t aheadAt = 0, aheadLen = 0;

  static constexpr uint32_t kBandRows = 16;

  void flushBandRows(uint32_t upToSrcY) {  // exclusive
    while (bandTop < upToSrcY && !scaler.stopped) {
      scaler.feedSourceRow(bandTop, band + (bandTop % kBandRows) * bandW);
      ++bandTop;
    }
  }
};

size_t jpegInput(JDEC* jd, uint8_t* buf, size_t len) {
  JpegState* state = static_cast<JpegState*>(jd->device);
  size_t total = 0;
  if (buf == nullptr) {  // jump over a segment that the decoder does not use
    const uint32_t have = state->aheadLen - state->aheadAt;
    if (len >= have && state->reader->skip(static_cast<uint32_t>(len) - have)) {
      state->aheadAt = state->aheadLen;
      return len;
    }
  }
  while (state->ahead != nullptr && total < len) {
    if (state->aheadAt == state->aheadLen) {
      const int32_t n = state->reader->read(state->ahead, JpegState::kAhead);
      if (n < 0) {
        state->ioError = true;
        return 0;
      }
      if (n == 0) return total;
      state->aheadAt = 0;
      state->aheadLen = static_cast<uint32_t>(n);
    }
    const uint32_t have = state->aheadLen - state->aheadAt;
    const uint32_t n = len - total < have ? static_cast<uint32_t>(len - total) : have;
    if (buf != nullptr) memcpy(buf + total, state->ahead + state->aheadAt, n);
    state->aheadAt += n;
    total += n;
  }
  while (total < len) {
    uint8_t* dst = buf != nullptr ? buf + total : state->skipBuf;
    const uint32_t want =
        buf != nullptr ? static_cast<uint32_t>(len - total)
                       : static_cast<uint32_t>((len - total) < 1024 ? (len - total) : 1024);
    const int32_t n = state->reader->read(dst, want);
    if (n < 0) {
      state->ioError = true;
      return 0;
    }
    if (n == 0) break;
    total += static_cast<size_t>(n);
  }
  return total;
}

int jpegOutput(JDEC* jd, void* bitmap, JRECT* rect) {
  JpegState* state = static_cast<JpegState*>(jd->device);
  if (state->scaler.stopped) return 0;
  // Blocks arrive left→right within a band, bands top→bottom. When a new
  // band starts, all rows of the previous band are complete.
  if (static_cast<uint32_t>(rect->top) >= state->bandFilled) {
    state->flushBandRows(state->bandFilled);
    state->bandFilled = rect->bottom + 1;
  }
  const uint8_t* src = static_cast<const uint8_t*>(bitmap);
  const uint16_t rw = static_cast<uint16_t>(rect->right - rect->left + 1);
  for (uint16_t y = rect->top; y <= rect->bottom; ++y) {
    uint8_t* dst = state->band + (y % JpegState::kBandRows) * state->bandW + rect->left;
    memcpy(dst, src, rw);
    src += rw;
  }
  return 1;
}

BookStatus renderJpeg(BookSource& source, const ZipEntry& entry, const PageImage& image, uint16_t fileW, uint16_t fileH,
                      Arena& inflateScratch, ImageRowFn rowFn, void* user) {
  JpegState state;
  constexpr uint32_t kWork = 12 * 1024;  // with its Huffman tables (tjpgdcnf.h)
  // Use TJpgDec's power-of-two downscale to get close to the target size
  // cheaply; the RowScaler handles the remainder.
  uint8_t scale = 0;
  while (scale < 3 && (fileW >> (scale + 1)) >= image.width && (fileH >> (scale + 1)) >= image.height) ++scale;
  ZipEntryReader reader;
  BookStatus status = reader.open(source, entry, inflateScratch);
  if (status != BookStatus::Ok) return status;
  state.reader = &reader;
  // A file that is unzipped on the way: that takes 43 KB of the scratch, so
  // the decoder gets a block of its own. (A PNG needs 41 KB for its own
  // unzip: such a file is unpacked to the cache first.)
  std::unique_ptr<uint8_t[]> own;
  Arena ownArena;
  if (reader.inflating()) {
    const size_t need = 1024 + kWork + (fileW >> scale) * JpegState::kBandRows + image.width * 7u + 256;
    own.reset(new (std::nothrow) uint8_t[need]);
    if (!own) return BookStatus::OutOfMemory;
    ownArena.init(own.get(), need);
  }
  Arena& scratch = own ? ownArena : inflateScratch;
  state.skipBuf = static_cast<uint8_t*>(scratch.alloc(1024, 1));
  void* work = scratch.alloc(kWork, alignof(max_align_t));
  if (state.skipBuf == nullptr || work == nullptr) return BookStatus::OutOfMemory;

  JDEC jd;
  if (const JRESULT ready = jd_prepare(&jd, jpegInput, work, kWork, &state); ready != JDR_OK) {
    return state.ioError ? BookStatus::IoError : BookStatus::Unsupported;  // JpegScans can perhaps
  }

  if (jd.width != fileW || jd.height != fileH) return BookStatus::ParseError;
  const uint16_t srcW = static_cast<uint16_t>(jd.width >> scale);
  const uint16_t srcH = static_cast<uint16_t>(jd.height >> scale);
  if (srcW == 0 || srcH == 0) return BookStatus::Unsupported;

  state.scaler.srcW = srcW;
  state.scaler.srcH = srcH;
  state.scaler.dstW = image.width;
  state.scaler.dstH = image.height;
  state.scaler.rowFn = rowFn;
  state.scaler.user = user;
  state.bandW = srcW;
  state.band = static_cast<uint8_t*>(scratch.alloc(srcW * JpegState::kBandRows, 1));
  if (!initScaler(state.scaler, scratch) || state.band == nullptr) return BookStatus::OutOfMemory;
  const std::unique_ptr<uint8_t[]> ahead(own ? nullptr : new (std::nothrow) uint8_t[JpegState::kAhead]);  // without it: 512 bytes
  state.ahead = ahead.get();

  const JRESULT jr = jd_decomp(&jd, jpegOutput, scale);
  if (state.ioError) return BookStatus::IoError;
  if (jr != JDR_OK && !state.scaler.stopped) return BookStatus::ParseError;
  if (!state.scaler.stopped) state.flushBandRows(srcH);
  return BookStatus::Ok;
}


// The JPEG files that TJpgDec does not read (JpegScans.h). A zipped file gives
// OutOfMemory: the caller unpacks it and comes again.
BookStatus renderJpegScans(BookSource& source, const ZipEntry& entry, const PageImage& image, Arena& scratch, ImageRowFn rowFn,
                           void* user) {
  ZipEntryReader reader;
  BookStatus status = reader.open(source, entry, scratch);
  if (status != BookStatus::Ok) return status;
  JpegScans jpeg;
  status = jpeg.open(reader, scratch);
  if (status != BookStatus::Ok) return status;
  uint8_t shift = 0;
  while (shift < 3 && (jpeg.width() >> (shift + 1)) >= image.width && (jpeg.height() >> (shift + 1)) >= image.height) ++shift;
  // A wide picture with fine color steps can need more memory than there is: at
  // half the size it needs a third, and the scaler makes up for the rest.
  const size_t mark = scratch.mark();
  for (;; ++shift) {
    RowScaler scaler;
    scaler.srcW = static_cast<uint16_t>(jpeg.width() >> shift > 0 ? jpeg.width() >> shift : 1);
    scaler.srcH = static_cast<uint16_t>(jpeg.height() >> shift > 0 ? jpeg.height() >> shift : 1);
    scaler.dstW = image.width;
    scaler.dstH = image.height;
    scaler.rowFn = rowFn;
    scaler.user = user;
    status = initScaler(scaler, scratch)
                 ? jpeg.decode(shift, [](void* to, uint32_t y, const uint8_t* gray) { return static_cast<RowScaler*>(to)->feedSourceRow(y, gray); }, &scaler)
                 : BookStatus::OutOfMemory;
    if (status != BookStatus::OutOfMemory || shift == 3) return status;
    scratch.release(mark);
  }
}

}  // namespace

void ditherRowOrdered(const uint8_t* gray, uint16_t width, uint16_t y, uint8_t* outBits) {
  static const uint8_t kBayer4[4][4] = {
      {15, 135, 45, 165}, {195, 75, 225, 105}, {60, 180, 30, 150}, {240, 120, 210, 90}};
  memset(outBits, 0, (width + 7u) / 8u);
  for (uint16_t x = 0; x < width; ++x) {
    if (gray[x] < kBayer4[y & 3][x & 3]) {
      outBits[x >> 3] |= static_cast<uint8_t>(0x80u >> (x & 7));
    }
  }
}

BookStatus ImageRenderer::render(BookSource& source, const ZipCatalog& zip,
                                 const PageImage& image, Arena& scratch, ImageRowFn rowFn,
                                 void* user) {
  if (image.width == 0 || image.height == 0) return BookStatus::Unsupported;
  const ZipEntry* entry = zip.find(image.href);
  if (entry == nullptr) return BookStatus::NotFound;

  const size_t marked = scratch.mark();
  ImageInfo info;
  BookStatus status = probeImage(source, *entry, scratch, &info);
  scratch.release(marked);  // what the probe used
  if (status == BookStatus::Ok) {
    switch (info.kind) {
      case ImageInfo::Kind::Png:
        status = renderPng(source, *entry, image, info.width, info.height, scratch, rowFn,
                           user);
        break;
      case ImageInfo::Kind::Jpeg:
        status = info.progressive ? BookStatus::Unsupported : renderJpeg(source, *entry, image, info.width, info.height, scratch, rowFn, user);
        if (status == BookStatus::Unsupported) {
          scratch.release(marked);
          status = renderJpegScans(source, *entry, image, scratch, rowFn, user);
        }
        break;
      case ImageInfo::Kind::Gif:
        status = renderGif(source, *entry, image, scratch, rowFn, user);
        break;
      case ImageInfo::Kind::Unknown:
        status = BookStatus::Unsupported;
        break;
    }
  }
  scratch.release(marked);
  return status;
}

const uint8_t kLevelLuminance[4] = {255, 196, 124, 17};

namespace {
// The level nearest to each gray value.
struct NearestLevels {
  uint8_t level[256] = {};
  constexpr NearestLevels() {
    constexpr int32_t kLuminance[4] = {255, 196, 124, 17};  // kLevelLuminance
    for (int32_t v = 0; v < 256; ++v) {
      int32_t best = 1 << 30;
      for (uint8_t l = 0; l < 4; ++l) {
        const int32_t d = v - kLuminance[l];
        if (d * d < best) {
          best = d * d;
          level[v] = l;
        }
      }
    }
  }
};
constexpr NearestLevels kNearest;
}  // namespace

void ditherRowLevels4(const uint8_t* gray, uint16_t width, int16_t* err, uint8_t* packed) {
  // Floyd-Steinberg. err[i + 1]: what the row above gives to pixel i. The
  // values for the row below take its place, one step behind.
  int32_t right = 0, below = 0, belowNext = 0;
  uint32_t bits = 0;
  for (uint32_t i = 0; i < width; ++i) {
    int32_t v = gray[i] + err[i + 1] + right;
    if (v < 0) v = 0;
    if (v > 255) v = 255;
    const uint8_t level = kNearest.level[v];
    const int32_t residual = v - kLevelLuminance[level];
    right = residual * 7 / 16;
    err[i] = static_cast<int16_t>(below + residual * 3 / 16);
    below = belowNext + residual * 5 / 16;
    belowNext = residual / 16;
    bits = bits << 2 | level;
    if ((i & 3) == 3) *packed++ = static_cast<uint8_t>(bits);
  }
  if ((width & 3) != 0) *packed = static_cast<uint8_t>(bits << (8 - 2 * (width & 3)));
  err[width] = static_cast<int16_t>(below);
  err[width + 1] = static_cast<int16_t>(belowNext);
}

}  // namespace book
}  // namespace freeink
