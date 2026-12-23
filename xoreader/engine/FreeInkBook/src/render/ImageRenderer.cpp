// FreeInkBook — streaming PNG/JPEG decode → scaled grayscale rows.

#include <memory>
#include <new>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "render/ImageRenderer.h"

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
  // Blend over white (e-paper background).
  return static_cast<uint8_t>(255 - ((255 - gray) * rgba[3]) / 255);
}

// --- PNG ---------------------------------------------------------------------

struct PngState {
  RowScaler scaler;
  uint8_t* srcRow = nullptr;   // srcW grayscale accumulation
  uint32_t currentY = 0;
  bool unsupported = false;    // interlaced
};

void pngInitCallback(pngle_t* pngle, uint32_t w, uint32_t h) {
  PngState* state = static_cast<PngState*>(pngle_get_user_data(pngle));
  (void)w;
  (void)h;
  if (pngle_get_ihdr(pngle)->interlace != 0) state->unsupported = true;
}

void pngDrawCallback(pngle_t* pngle, uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                     const uint8_t rgba[4]) {
  PngState* state = static_cast<PngState*>(pngle_get_user_data(pngle));
  if (state->unsupported || state->scaler.stopped) return;
  (void)w;
  (void)h;
  if (y != state->currentY) {
    // Source row finished (pngle emits strictly in raster order when
    // non-interlaced).
    if (!state->scaler.feedSourceRow(state->currentY, state->srcRow)) return;
    state->currentY = y;
  }
  if (x < state->scaler.srcW) state->srcRow[x] = rgbaToGray(rgba);
}

BookStatus renderPng(BookSource& source, const ZipEntry& entry, const PageImage& image,
                     uint16_t srcW, uint16_t srcH, Arena& scratch, ImageRowFn rowFn,
                     void* user) {
  PngState state;
  state.scaler.srcW = srcW;
  state.scaler.srcH = srcH;
  state.scaler.dstW = image.width;
  state.scaler.dstH = image.height;
  state.scaler.rowFn = rowFn;
  state.scaler.user = user;
  if (!initScaler(state.scaler, scratch)) return BookStatus::OutOfMemory;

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
    if (state.unsupported) {
      status = BookStatus::Unsupported;
      break;
    }
    if (state.scaler.stopped) break;
  }
  if (status == BookStatus::Ok && !state.scaler.stopped) {
    state.scaler.feedSourceRow(state.currentY, state.srcRow);  // flush last row
  }
  pngle_destroy(pngle);
  gPngleArena = nullptr;
  pngleRelease();
  return status;
}

// --- GIF (XOReader) ----------------------------------------------------------
// The first picture of the file. Interlaced files are not supported: their
// rows are not in sequence, and there is no memory for all of them.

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

BookStatus renderGif(BookSource& source, const ZipEntry& entry, const PageImage& image, Arena& scratch, ImageRowFn rowFn,
                     void* user) {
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
    if ((packed & 0x40) != 0) return BookStatus::Unsupported;
    if ((packed & 0x80) != 0 && !gif->palette(2u << (packed & 7))) return damaged();
    break;
  }
  if (transparent >= 0) gif->gray[transparent & 255] = 255;

  RowScaler scaler;
  scaler.srcW = w;
  scaler.srcH = h;
  scaler.dstW = image.width;
  scaler.dstH = image.height;
  scaler.rowFn = rowFn;
  scaler.user = user;
  auto* row = static_cast<uint8_t*>(scratch.alloc(w, 1));
  if (row == nullptr || !initScaler(scaler, scratch)) return BookStatus::OutOfMemory;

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
        if (!scaler.feedSourceRow(y, row)) return BookStatus::Ok;  // the caller stops
        if (++y == h) return BookStatus::Ok;
      }
      if (depth == 0) break;
      value = gif->stack[--depth];
    }
  }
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
  if (jd_prepare(&jd, jpegInput, work, kWork, &state) != JDR_OK) {
    return state.ioError ? BookStatus::IoError : BookStatus::ParseError;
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


// --- progressive JPEG: DC-only first-scan decode -------------------------------
//
// Full progressive decode needs every DCT coefficient buffered (megabytes) —
// off the table on MCU targets. But the FIRST scan of a progressive JPEG is
// always a DC scan, and a block's DC coefficient IS its 8x8 average. Decoding
// just that scan streams like a baseline image and yields a correct 1/8-scale
// grayscale picture, which bilinear resampling maps onto the placement box.
// (Same strategy CrossPoint/JPEGDEC use.) Chroma DC values are entropy-decoded
// to keep the bitstream in sync but never used — output is luma only.

struct ProgHuff {
  uint8_t counts[17] = {0};     // codes per length 1..16
  uint16_t firstCode[17] = {0};
  uint16_t firstIndex[17] = {0};
  uint8_t symbols[256] = {0};
  bool ready = false;
};

struct ProgJpeg {
  ZipEntryReader* reader = nullptr;
  uint8_t buf[512];
  uint32_t bufLen = 0;
  uint32_t bufPos = 0;
  bool ioError = false;

  uint32_t bitBuf = 0;
  int bitCount = 0;
  int pendingMarker = 0;  // marker seen inside entropy data (RSTn/EOI)

  int rawByte() {
    if (bufPos >= bufLen) {
      const int32_t n = reader->read(buf, sizeof(buf));
      if (n <= 0) {
        if (n < 0) ioError = true;
        return -1;
      }
      bufLen = static_cast<uint32_t>(n);
      bufPos = 0;
    }
    return buf[bufPos++];
  }

  // One entropy-coded bit; FF00 unstuffed, markers latch into pendingMarker.
  int bit() {
    if (bitCount == 0) {
      int b = rawByte();
      if (b < 0) return -1;
      if (b == 0xFF) {
        int m = rawByte();
        while (m == 0xFF) m = rawByte();
        if (m < 0) return -1;
        if (m != 0x00) {
          pendingMarker = m;
          return -1;
        }
        b = 0xFF;
      }
      bitBuf = static_cast<uint32_t>(b);
      bitCount = 8;
    }
    --bitCount;
    return static_cast<int>((bitBuf >> bitCount) & 1u);
  }

  int decodeHuff(const ProgHuff& t) {
    uint32_t code = 0;
    for (int len = 1; len <= 16; ++len) {
      const int b = bit();
      if (b < 0) return -1;
      code = (code << 1) | static_cast<uint32_t>(b);
      if (t.counts[len] != 0 && code < static_cast<uint32_t>(t.firstCode[len]) + t.counts[len]) {
        return t.symbols[t.firstIndex[len] + (code - t.firstCode[len])];
      }
    }
    return -1;
  }

  // JPEG RECEIVE+EXTEND for an s-bit DC difference.
  int32_t receiveExtend(int s, bool* ok) {
    int32_t v = 0;
    for (int i = 0; i < s; ++i) {
      const int b = bit();
      if (b < 0) {
        *ok = false;
        return 0;
      }
      v = (v << 1) | b;
    }
    if (s > 0 && v < (1 << (s - 1))) v -= (1 << s) - 1;
    return v;
  }
};

void buildProgHuff(ProgHuff& t) {
  uint16_t code = 0;
  uint16_t index = 0;
  for (int len = 1; len <= 16; ++len) {
    t.firstCode[len] = code;
    t.firstIndex[len] = index;
    code = static_cast<uint16_t>(code + t.counts[len]);
    index = static_cast<uint16_t>(index + t.counts[len]);
    code = static_cast<uint16_t>(code << 1);
  }
  t.ready = true;
}

// Streaming bilinear resampler (both directions) for the small DC image.
struct ProgResample {
  uint16_t srcW = 0, srcH = 0, dstW = 0, dstH = 0;
  uint8_t* prevRow = nullptr;  // dstW-wide, already horizontally resampled
  uint8_t* currRow = nullptr;
  uint8_t* outRow = nullptr;
  int32_t prevY = -1;
  uint32_t nextOut = 0;
  ImageRowFn rowFn = nullptr;
  void* user = nullptr;
  bool stopped = false;

  static uint32_t stepFp(uint16_t src, uint16_t dst) {
    return (src <= 1 || dst <= 1) ? 0
                                  : ((static_cast<uint32_t>(src - 1) << 16) / (dst - 1));
  }

  void scaleRow(const uint8_t* src, uint8_t* dst) const {
    const uint32_t step = stepFp(srcW, dstW);
    for (uint32_t x = 0; x < dstW; ++x) {
      const uint32_t fp = x + 1 == dstW ? static_cast<uint32_t>(srcW - 1) << 16 : x * step;
      const uint32_t x0 = fp >> 16;
      const uint32_t x1 = x0 + 1 < srcW ? x0 + 1 : x0;
      const uint32_t fx = fp & 0xFFFF;
      dst[x] = static_cast<uint8_t>((src[x0] * (0x10000 - fx) + src[x1] * fx) >> 16);
    }
  }

  bool feed(const uint8_t* srcRow, uint32_t srcY) {
    scaleRow(srcRow, currRow);
    const uint32_t step = stepFp(srcH, dstH);
    while (nextOut < dstH) {
      uint32_t fp = nextOut + 1 == dstH ? static_cast<uint32_t>(srcH - 1) << 16
                                        : nextOut * step;
      const uint32_t y0 = fp >> 16;
      const uint32_t y1 = y0 + 1 < srcH ? y0 + 1 : y0;
      if (y1 > srcY) break;
      const uint8_t* r0 = y0 == srcY ? currRow : prevRow;
      const uint8_t* r1 = y1 == srcY ? currRow : prevRow;
      const uint32_t fy = fp & 0xFFFF;
      for (uint32_t x = 0; x < dstW; ++x) {
        outRow[x] = static_cast<uint8_t>((r0[x] * (0x10000 - fy) + r1[x] * fy) >> 16);
      }
      if (!rowFn(user, static_cast<uint16_t>(nextOut), outRow, dstW)) {
        stopped = true;
        return false;
      }
      ++nextOut;
    }
    uint8_t* t = prevRow;
    prevRow = currRow;
    currRow = t;
    prevY = static_cast<int32_t>(srcY);
    return true;
  }

  bool finish() {
    while (nextOut < dstH && prevY >= 0) {
      if (!rowFn(user, static_cast<uint16_t>(nextOut), prevRow, dstW)) {
        stopped = true;
        return false;
      }
      ++nextOut;
    }
    return true;
  }
};

BookStatus renderJpegProgressive(BookSource& source, const ZipEntry& entry,
                                 const PageImage& image, Arena& scratch, ImageRowFn rowFn,
                                 void* user) {
  ZipEntryReader reader;
  BookStatus status = reader.open(source, entry, scratch);
  if (status != BookStatus::Ok) return status;

  ProgJpeg pj;
  pj.reader = &reader;

  // Header bytes come through the same buffered reader, pre-bitstream.
  auto rd = [&](uint8_t* dst, uint32_t n) -> bool {
    for (uint32_t i = 0; i < n; ++i) {
      const int b = pj.rawByte();
      if (b < 0) return false;
      dst[i] = static_cast<uint8_t>(b);
    }
    return true;
  };

  uint8_t hdr[2];
  if (!rd(hdr, 2) || hdr[0] != 0xFF || hdr[1] != 0xD8) return BookStatus::ParseError;

  ProgHuff* dcTables = static_cast<ProgHuff*>(scratch.alloc(sizeof(ProgHuff) * 4,
                                                            alignof(ProgHuff)));
  if (dcTables == nullptr) return BookStatus::OutOfMemory;
  for (int i = 0; i < 4; ++i) dcTables[i] = ProgHuff{};

  uint16_t width = 0, height = 0, restartInterval = 0;
  uint16_t dcQuant[4] = {1, 1, 1, 1};  // DC quantizer per DQT table id
  struct Comp {
    uint8_t id = 0, h = 1, v = 1, tq = 0, td = 0;
  } comps[4];
  uint8_t ncomp = 0;
  uint8_t scanComp[4] = {0};  // indices into comps, in scan order
  uint8_t ns = 0;
  uint8_t al = 0;

  for (;;) {  // segment loop up to SOS
    int m = pj.rawByte();
    while (m == 0xFF) m = pj.rawByte();
    if (m < 0) return pj.ioError ? BookStatus::IoError : BookStatus::ParseError;
    if (m == 0xD8 || (m >= 0xD0 && m <= 0xD7) || m == 0x01) continue;
    uint8_t lenB[2];
    if (!rd(lenB, 2)) return BookStatus::ParseError;
    uint32_t segLen = (static_cast<uint32_t>(lenB[0]) << 8 | lenB[1]);
    if (segLen < 2) return BookStatus::ParseError;
    segLen -= 2;
    if (m == 0xDB) {  // DQT — only the DC entry matters
      while (segLen > 0) {
        uint8_t pqtq;
        if (!rd(&pqtq, 1)) return BookStatus::ParseError;
        const uint8_t pq = pqtq >> 4, tq = pqtq & 0x0F;
        const uint32_t bytes = pq ? 128 : 64;
        if (segLen < 1 + bytes || tq > 3) return BookStatus::ParseError;
        uint8_t q0[2];
        if (!rd(q0, pq ? 2 : 1)) return BookStatus::ParseError;
        dcQuant[tq] = pq ? static_cast<uint16_t>(q0[0] << 8 | q0[1]) : q0[0];
        for (uint32_t i = pq ? 2u : 1u; i < bytes; ++i) {
          uint8_t skip;
          if (!rd(&skip, 1)) return BookStatus::ParseError;
        }
        segLen -= 1 + bytes;
      }
    } else if (m == 0xC4) {  // DHT
      while (segLen > 0) {
        uint8_t tcth;
        if (!rd(&tcth, 1)) return BookStatus::ParseError;
        const uint8_t tc = tcth >> 4, th = tcth & 0x0F;
        uint8_t counts[16];
        if (segLen < 17 || !rd(counts, 16)) return BookStatus::ParseError;
        uint32_t total = 0;
        for (int i = 0; i < 16; ++i) total += counts[i];
        if (total > 256 || segLen < 17 + total) return BookStatus::ParseError;
        if (tc == 0 && th < 4) {
          ProgHuff& t = dcTables[th];
          for (int i = 0; i < 16; ++i) t.counts[i + 1] = counts[i];
          if (!rd(t.symbols, total)) return BookStatus::ParseError;
          buildProgHuff(t);
        } else {
          uint8_t skip;
          for (uint32_t i = 0; i < total; ++i) {
            if (!rd(&skip, 1)) return BookStatus::ParseError;
          }
        }
        segLen -= 17 + total;
      }
    } else if (m == 0xC2) {  // SOF2
      uint8_t sof[6];
      if (!rd(sof, 6)) return BookStatus::ParseError;
      height = static_cast<uint16_t>(sof[1] << 8 | sof[2]);
      width = static_cast<uint16_t>(sof[3] << 8 | sof[4]);
      ncomp = sof[5];
      if (ncomp == 0 || ncomp > 4 || segLen != 6u + ncomp * 3u) return BookStatus::ParseError;
      for (uint8_t c = 0; c < ncomp; ++c) {
        uint8_t cc[3];
        if (!rd(cc, 3)) return BookStatus::ParseError;
        comps[c].id = cc[0];
        comps[c].h = cc[1] >> 4;
        comps[c].v = cc[1] & 0x0F;
        comps[c].tq = cc[2] & 0x03;
        if (comps[c].h == 0 || comps[c].v == 0) return BookStatus::ParseError;
      }
    } else if (m == 0xC0 || m == 0xC1) {
      return BookStatus::ParseError;  // baseline mislabeled — not our path
    } else if (m == 0xDD) {  // DRI
      uint8_t d[2];
      if (segLen != 2 || !rd(d, 2)) return BookStatus::ParseError;
      restartInterval = static_cast<uint16_t>(d[0] << 8 | d[1]);
    } else if (m == 0xDA) {  // SOS — first scan
      uint8_t nsB;
      if (!rd(&nsB, 1)) return BookStatus::ParseError;
      ns = nsB;
      if (ns == 0 || ns > 4 || segLen != 1u + ns * 2u + 3u) return BookStatus::ParseError;
      for (uint8_t i = 0; i < ns; ++i) {
        uint8_t sc[2];
        if (!rd(sc, 2)) return BookStatus::ParseError;
        uint8_t idx = 0xFF;
        for (uint8_t c = 0; c < ncomp; ++c) {
          if (comps[c].id == sc[0]) idx = c;
        }
        if (idx == 0xFF) return BookStatus::ParseError;
        if ((sc[1] >> 4) > 3) return BookStatus::ParseError;  // four DC tables
        comps[idx].td = sc[1] >> 4;
        scanComp[i] = idx;
      }
      uint8_t prog[3];
      if (!rd(prog, 3)) return BookStatus::ParseError;
      // First scan of a valid progressive stream is DC (Ss=Se=0, Ah=0).
      if (prog[0] != 0 || prog[1] != 0 || (prog[2] >> 4) != 0) return BookStatus::Unsupported;
      al = prog[2] & 0x0F;
      break;
    } else if (m == 0xD9) {
      return BookStatus::ParseError;
    } else {
      uint8_t skip;
      for (uint32_t i = 0; i < segLen; ++i) {
        if (!rd(&skip, 1)) return BookStatus::ParseError;
      }
    }
  }
  if (width == 0 || height == 0) return BookStatus::ParseError;

  // Luma must carry the max sampling factors or its DC grid is not 1/8 scale.
  uint8_t hmax = 1, vmax = 1;
  for (uint8_t c = 0; c < ncomp; ++c) {
    if (comps[c].h > hmax) hmax = comps[c].h;
    if (comps[c].v > vmax) vmax = comps[c].v;
  }
  const Comp& y = comps[0];
  if (y.h != hmax || y.v != vmax) return BookStatus::Unsupported;
  const bool interleaved = ns > 1;
  if (!interleaved && scanComp[0] != 0) return BookStatus::Unsupported;  // first scan not luma

  const uint16_t blocksW = static_cast<uint16_t>((width + 7) / 8);
  const uint16_t blocksH = static_cast<uint16_t>((height + 7) / 8);
  const uint16_t mcusX = static_cast<uint16_t>((width + 8 * hmax - 1) / (8 * hmax));
  const uint16_t mcusY = static_cast<uint16_t>((height + 8 * vmax - 1) / (8 * vmax));
  const uint16_t padBlocksW = interleaved ? static_cast<uint16_t>(mcusX * y.h) : blocksW;

  ProgResample rs;
  rs.srcW = blocksW;
  rs.srcH = blocksH;
  rs.dstW = image.width;
  rs.dstH = image.height;
  rs.rowFn = rowFn;
  rs.user = user;
  rs.prevRow = static_cast<uint8_t*>(scratch.alloc(image.width, 1));
  rs.currRow = static_cast<uint8_t*>(scratch.alloc(image.width, 1));
  rs.outRow = static_cast<uint8_t*>(scratch.alloc(image.width, 1));
  uint8_t* rowBuf = static_cast<uint8_t*>(scratch.alloc(static_cast<uint32_t>(padBlocksW) * y.v, 1));
  if (rs.prevRow == nullptr || rs.currRow == nullptr || rs.outRow == nullptr ||
      rowBuf == nullptr) {
    return BookStatus::OutOfMemory;
  }

  int32_t pred[4] = {0, 0, 0, 0};
  uint32_t sinceRestart = 0;
  const uint16_t q0 = dcQuant[y.tq];
  uint32_t emittedBlockRows = 0;

  const uint32_t rows = interleaved ? mcusY : blocksH;
  const uint32_t cols = interleaved ? mcusX : blocksW;
  for (uint32_t r = 0; r < rows; ++r) {
    for (uint32_t c = 0; c < cols; ++c) {
      if (restartInterval != 0 && sinceRestart == restartInterval) {
        pj.bitCount = 0;  // byte-align
        int mk = pj.pendingMarker;
        pj.pendingMarker = 0;
        if (mk == 0) {
          int b = pj.rawByte();
          while (b == 0xFF) b = pj.rawByte();
          mk = b;
        }
        if (mk < 0xD0 || mk > 0xD7) return BookStatus::ParseError;
        pred[0] = pred[1] = pred[2] = pred[3] = 0;
        sinceRestart = 0;
      }
      const uint8_t nsc = interleaved ? ns : 1;
      for (uint8_t sci = 0; sci < nsc; ++sci) {
        const uint8_t ci = scanComp[sci];
        const Comp& comp = comps[ci];
        if (!dcTables[comp.td].ready) return BookStatus::ParseError;
        const uint8_t bh = interleaved ? comp.h : 1;
        const uint8_t bv = interleaved ? comp.v : 1;
        for (uint8_t by = 0; by < bv; ++by) {
          for (uint8_t bx = 0; bx < bh; ++bx) {
            const int t = pj.decodeHuff(dcTables[comp.td]);
            if (t < 0 || t > 15) {
              return pj.ioError ? BookStatus::IoError : BookStatus::ParseError;
            }
            bool ok = true;
            const int32_t diff = pj.receiveExtend(t, &ok);
            if (!ok) return pj.ioError ? BookStatus::IoError : BookStatus::ParseError;
            pred[ci] += diff;
            if (ci == 0) {  // luma: DC * quant is 8x the block average (level-shifted)
              const int32_t dc = pred[ci] * (1 << al) * static_cast<int32_t>(q0);
              int32_t gray = 128 + dc / 8;
              if (gray < 0) gray = 0;
              if (gray > 255) gray = 255;
              const uint32_t px = interleaved ? c * y.h + bx : c;
              if (px < padBlocksW) {
                rowBuf[static_cast<uint32_t>(by) * padBlocksW + px] =
                    static_cast<uint8_t>(gray);
              }
            }
          }
        }
      }
      ++sinceRestart;
    }
    const uint8_t rowsHere = interleaved ? y.v : 1;
    for (uint8_t by = 0; by < rowsHere && emittedBlockRows < blocksH; ++by) {
      if (!rs.feed(rowBuf + static_cast<uint32_t>(by) * padBlocksW, emittedBlockRows)) {
        return BookStatus::Ok;  // consumer stopped
      }
      ++emittedBlockRows;
    }
  }
  rs.finish();
  return BookStatus::Ok;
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
        status = info.progressive
                     ? renderJpegProgressive(source, *entry, image, scratch, rowFn, user)
                     : renderJpeg(source, *entry, image, info.width, info.height, scratch, rowFn, user);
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
