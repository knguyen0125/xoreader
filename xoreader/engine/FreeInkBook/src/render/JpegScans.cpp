#include "JpegScans.h"

#include <string.h>

namespace freeink {
namespace book {

namespace {

constexpr uint8_t kZigzag[64] = {0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33, 40, 48,
                                 41, 34, 27, 20, 13, 6,  7,  14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
                                 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};
constexpr uint32_t kReadBytes = 4096;           // for the headers
constexpr uint32_t kMostPixels = 100000000;     // a damaged size must not take for ever

int32_t limit(int32_t v, int32_t most) { return v < -most ? -most : v > most ? most : v; }

// cos(k * pi / 16) * 4096
int32_t cosine(uint32_t k) {
  static constexpr int16_t kQuarter[9] = {4096, 4017, 3784, 3406, 2896, 2276, 1567, 799, 0};
  k &= 31;
  if (k > 16) k = 32 - k;
  return k <= 8 ? kQuarter[k] : -kQuarter[16 - k];
}

}  // namespace

struct JpegScans::Comp {
  uint8_t id, h, v, quant;
  bool used;                   // the gray value needs it
  uint16_t blocksX, blocksY;   // in a scan of its own
  uint16_t padX;               // blocks in a row of MCUs
  uint16_t* q;                 // in zigzag order
  uint16_t scale[64];          // of the coefficients in the smaller block
  int16_t* coefs;              // progressive: of one row of MCUs
  uint32_t* seen;              // two words for a block: which coefficients are not zero
  uint8_t* plane;
};

struct JpegScans::Huff {
  Huff* next;
  uint32_t at;          // its place in the file
  uint8_t look[128][2];  // for codes of up to 7 bits: length, symbol
  int32_t last[17];     // the largest code of each length, -1: none
  int32_t first[17];    // code - first: the number of the symbol
  uint8_t symbols[1];   // as many as the table has
};

struct JpegScans::Scan {
  Scan* next;
  uint32_t at;  // of the compressed data
  uint16_t restart;
  uint8_t count, from, to, high, low;
  uint8_t comp[4];
  uint32_t dcAt[4], acAt[4];  // the tables in the file, 0: none
  const Huff *dc[4], *ac[4];
  // Where it is now:
  uint8_t* buf;
  uint32_t fileAt, len, pos;
  uint32_t bitBuf;
  int32_t bitCount, fake;  // bits in bitBuf, and how many of them are behind the end of the data
  uint8_t marker;
  bool dead;
  uint32_t zeroBlocks;  // end-of-band run
  uint32_t sinceRestart;
  int32_t before[4];    // DC of the last block
};

int JpegScans::byteAt(uint32_t at) {
  if (at >= size_) return -1;
  if (at < bufAt_ || at >= bufAt_ + bufLen_) {
    if (!reader_->seek(at)) return -1;
    const int32_t n = reader_->read(buf_, kReadBytes);
    if (n <= 0) {
      ioError_ = true;
      return -1;
    }
    bufAt_ = at;
    bufLen_ = static_cast<uint32_t>(n);
  }
  return buf_[at - bufAt_];
}

int JpegScans::wordAt(uint32_t at) {
  const int high = byteAt(at), low = byteAt(at + 1);
  return high < 0 || low < 0 ? -1 : high << 8 | low;
}

BookStatus JpegScans::open(ZipEntryReader& reader, Arena& scratch) {
  if (reader.inflating() || reader.entry() == nullptr) return BookStatus::OutOfMemory;  // unpack it first
  reader_ = &reader;
  scratch_ = &scratch;
  size_ = reader.entry()->uncompressedSize;
  buf_ = static_cast<uint8_t*>(scratch.alloc(kReadBytes, 4));
  comps_ = scratch.allocArray<Comp>(4);
  if (buf_ == nullptr || comps_ == nullptr) return BookStatus::OutOfMemory;
  memset(comps_, 0, sizeof(Comp) * 4);
  uint16_t* quants[4] = {};
  uint32_t dcAt[4] = {}, acAt[4] = {};
  uint16_t restart = 0;
  Scan* last = nullptr;
  uint32_t at = 2;
  const auto damaged = [&] { return ioError_ ? BookStatus::IoError : BookStatus::ParseError; };
  if (wordAt(0) != 0xFFD8) return damaged();
  for (;;) {
    int m = byteAt(at);
    if (m < 0) break;
    if (m != 0xFF) {
      if (last == nullptr) return damaged();
      break;
    }
    while (m == 0xFF) m = byteAt(++at);
    if (m < 0 || m == 0xD9) break;
    ++at;
    if (m == 0x01 || (m >= 0xD0 && m <= 0xD8)) continue;
    const int length = wordAt(at);
    if (length < 2) break;
    const uint32_t end = at + static_cast<uint32_t>(length);
    uint32_t p = at + 2;
    if (m == 0xDB) {
      while (p < end) {
        const int kind = byteAt(p++);
        const uint32_t wide = kind >> 4 != 0 ? 2 : 1;
        if (kind < 0 || (kind & 15) > 3 || p + 64 * wide > end) return damaged();
        uint16_t*& q = quants[kind & 3];
        if (q == nullptr) q = scratch.allocArray<uint16_t>(64);
        if (q == nullptr) return BookStatus::OutOfMemory;
        for (uint32_t k = 0; k < 64; ++k, p += wide) q[k] = static_cast<uint16_t>(wide == 2 ? wordAt(p) : byteAt(p));
      }
    } else if (m == 0xC4) {
      while (p < end) {
        const int kind = byteAt(p++);
        if (kind < 0 || (kind & 15) > 3 || kind >> 4 > 1) return damaged();
        (kind >> 4 != 0 ? acAt : dcAt)[kind & 3] = p;
        uint32_t symbols = 0;
        for (uint32_t k = 0; k < 16; ++k) symbols += static_cast<uint32_t>(byteAt(p + k));
        if (symbols > 256) return damaged();
        p += 16 + symbols;
      }
    } else if (m == 0xDD) {
      restart = static_cast<uint16_t>(wordAt(p));
    } else if (m == 0xEE && length >= 14 && byteAt(p) == 'A' && byteAt(p + 1) == 'd' && byteAt(p + 2) == 'o') {
      adobe_ = true;
      transform_ = static_cast<uint8_t>(byteAt(p + 11));
    } else if (m >= 0xC0 && m <= 0xCF && m != 0xC8 && m != 0xCC) {
      if (m > 0xC2 || byteAt(p) != 8) return BookStatus::Unsupported;  // arithmetic, lossless, 12 bits
      progressive_ = m == 0xC2;
      const int h = wordAt(p + 1), w = wordAt(p + 3), n = byteAt(p + 5);
      if (compCount_ != 0 || h <= 0 || w <= 0 || n < 1 || n > 4 || static_cast<uint32_t>(length) < 8u + static_cast<uint32_t>(n) * 3u) return damaged();
      if (static_cast<uint64_t>(w) * static_cast<uint32_t>(h) > kMostPixels) return BookStatus::Unsupported;
      width_ = static_cast<uint16_t>(w);
      height_ = static_cast<uint16_t>(h);
      compCount_ = static_cast<uint8_t>(n);
      for (int c = 0; c < n; ++c) {
        Comp& comp = comps_[c];
        const int size = byteAt(p + 7 + static_cast<uint32_t>(c) * 3);
        comp.id = static_cast<uint8_t>(byteAt(p + 6 + static_cast<uint32_t>(c) * 3));
        comp.h = static_cast<uint8_t>(size >> 4);
        comp.v = static_cast<uint8_t>(size & 15);
        comp.quant = static_cast<uint8_t>(byteAt(p + 8 + static_cast<uint32_t>(c) * 3) & 3);
        if (size < 0 || comp.h < 1 || comp.h > 4 || comp.v < 1 || comp.v > 4) return damaged();
        if (comp.h > hMax_) hMax_ = comp.h;
        if (comp.v > vMax_) vMax_ = comp.v;
      }
    } else if (m == 0xDA) {
      const int n = byteAt(p);
      if (compCount_ == 0 || n < 1 || n > compCount_ || length != 6 + 2 * n) return damaged();
      Scan* s = scratch.allocArray<Scan>(1);
      if (s == nullptr) return BookStatus::OutOfMemory;
      memset(s, 0, sizeof(Scan));
      s->count = static_cast<uint8_t>(n);
      s->restart = restart;
      for (int k = 0; k < n; ++k) {
        const int id = byteAt(p + 1 + static_cast<uint32_t>(k) * 2), tables = byteAt(p + 2 + static_cast<uint32_t>(k) * 2);
        uint8_t c = 0;
        while (c < compCount_ && comps_[c].id != id) ++c;
        if (c == compCount_ || tables < 0) return damaged();
        s->comp[k] = c;
        s->dcAt[k] = dcAt[tables >> 4 & 3];
        s->acAt[k] = acAt[tables & 3];
      }
      p += 1 + 2 * static_cast<uint32_t>(n);
      s->from = progressive_ ? static_cast<uint8_t>(byteAt(p)) : 0;
      s->to = progressive_ ? static_cast<uint8_t>(byteAt(p + 1)) : 63;
      const int steps = progressive_ ? byteAt(p + 2) : 0;
      s->high = static_cast<uint8_t>(steps >> 4 & 15);
      s->low = static_cast<uint8_t>(steps & 15);
      if (steps < 0 || s->to > 63 || s->from > s->to || s->low > 13 || (progressive_ && s->from > 0 && n > 1)) return damaged();
      s->at = end;
      (last == nullptr ? scans_ : last->next) = s;
      last = s;
      // To the next marker behind the compressed data.
      for (at = end;; ++at) {
        const int b = byteAt(at);
        if (b < 0) break;
        if (b != 0xFF) continue;
        const int next = byteAt(at + 1);
        if (next > 0 && next != 0xFF && !(next >= 0xD0 && next <= 0xD7)) break;
      }
      continue;
    }
    at = end;
  }
  if (ioError_) return BookStatus::IoError;
  if (scans_ == nullptr) return BookStatus::ParseError;
  mcusX_ = static_cast<uint16_t>((width_ + 8u * hMax_ - 1) / (8u * hMax_));
  mcusY_ = static_cast<uint16_t>((height_ + 8u * vMax_ - 1) / (8u * vMax_));
  for (uint8_t c = 0; c < compCount_; ++c) {
    Comp& comp = comps_[c];
    comp.q = quants[comp.quant];
    if (comp.q == nullptr) return BookStatus::ParseError;
    comp.blocksX = static_cast<uint16_t>(((static_cast<uint32_t>(width_) * comp.h + hMax_ - 1) / hMax_ + 7) / 8);
    comp.blocksY = static_cast<uint16_t>(((static_cast<uint32_t>(height_) * comp.v + vMax_ - 1) / vMax_ + 7) / 8);
    comp.padX = static_cast<uint16_t>(mcusX_ * comp.h);
  }
  // Brightness is enough for a picture in gray. Red, green and blue, or the
  // colors of print, need all of them; YCCK needs brightness and black.
  comps_[0].used = true;
  const bool rgb = compCount_ == 3 && (adobe_ ? transform_ == 0 : comps_[0].id == 'R' && comps_[1].id == 'G' && comps_[2].id == 'B');
  if (rgb) comps_[1].used = comps_[2].used = true;
  if (compCount_ == 4) {
    comps_[3].used = true;
    if (transform_ != 2) comps_[1].used = comps_[2].used = true;
  }
  return BookStatus::Ok;
}

const JpegScans::Huff* JpegScans::table(uint32_t at) {
  if (at == 0) return nullptr;
  for (Huff* h = tables_; h != nullptr; h = h->next) {
    if (h->at == at) return h;
  }
  uint8_t counts[17] = {};
  uint32_t total = 0;
  for (uint32_t k = 0; k < 16; ++k) total += counts[k + 1] = static_cast<uint8_t>(byteAt(at + k));
  auto* h = static_cast<Huff*>(scratch_->alloc(sizeof(Huff) + total, alignof(Huff)));
  if (h == nullptr) {
    noMemory_ = true;
    return nullptr;
  }
  memset(h, 0, sizeof(Huff));
  for (uint32_t k = 0; k < total; ++k) h->symbols[k] = static_cast<uint8_t>(byteAt(at + 16 + k));
  int32_t code = 0, index = 0;
  for (uint32_t length = 1; length <= 16; ++length) {
    h->first[length] = code - index;
    if (code + counts[length] > 1 << length) return nullptr;  // damaged
    for (uint32_t k = 0; k < counts[length]; ++k, ++code, ++index) {
      if (length > 7) continue;
      for (int32_t rest = 0; rest < 1 << (7 - length); ++rest) {
        h->look[(code << (7 - length)) + rest][0] = static_cast<uint8_t>(length);
        h->look[(code << (7 - length)) + rest][1] = h->symbols[index];
      }
    }
    h->last[length] = counts[length] > 0 ? code - 1 : -1;
    code <<= 1;
  }
  h->at = at;
  h->next = tables_;
  tables_ = h;
  return h;
}

// At least 25 bits in bitBuf. Behind the end of the data: zeros.
bool JpegScans::fill(Scan& s) {
  while (s.bitCount <= 24) {
    uint32_t b = 0;
    bool real = false;
    if (s.marker == 0) {
      for (int part = 0;; ++part) {
        if (s.pos == s.len) {
          s.fileAt += s.len;
          s.pos = s.len = 0;
          const int32_t n = s.fileAt < size_ && reader_->seek(s.fileAt) ? reader_->read(s.buf, bufSize_) : 0;
          if (n < 0) ioError_ = true;
          if (n <= 0) {
            s.marker = 0xD9;
            break;
          }
          s.len = static_cast<uint32_t>(n);
        }
        const uint8_t v = s.buf[s.pos++];
        if (part == 0) {
          b = v;
          if (v != 0xFF) {
            real = true;
            break;
          }
        } else if (v == 0) {
          real = true;
          break;
        } else if (v != 0xFF) {
          s.marker = v;
          b = 0;
          break;
        }
      }
    }
    s.bitBuf = s.bitBuf << 8 | b;
    s.bitCount += 8;
    if (!real) s.fake += 8;
  }
  return true;
}

uint32_t JpegScans::bits(Scan& s, uint32_t n) {
  if (n == 0) return 0;
  if (s.bitCount < static_cast<int32_t>(n)) fill(s);
  s.bitCount -= static_cast<int32_t>(n);
  if (s.bitCount < s.fake) s.dead = true;
  return s.bitBuf >> s.bitCount & ((1u << n) - 1);
}

int JpegScans::symbol(Scan& s, const Huff& h) {
  if (s.bitCount < 16) fill(s);
  const uint32_t ahead = s.bitBuf >> (s.bitCount - 16) & 0xFFFF;
  const uint8_t* look = h.look[ahead >> 9];
  uint32_t length = look[0];
  int found = look[1];
  if (length == 0) {
    for (length = 8; length <= 16; ++length) {
      const auto code = static_cast<int32_t>(ahead >> (16 - length));
      if (code <= h.last[length] && code >= h.first[length]) {
        found = h.symbols[code - h.first[length]];
        break;
      }
    }
    if (length > 16) {
      s.dead = true;
      return 0;
    }
  }
  s.bitCount -= static_cast<int32_t>(length);
  if (s.bitCount < s.fake) s.dead = true;
  return found;
}

int32_t JpegScans::value(Scan& s, uint32_t n) {
  if (n == 0) return 0;
  const auto v = static_cast<int32_t>(bits(s, n));
  return v < 1 << (n - 1) ? v - (1 << n) + 1 : v;
}

// Behind `restart` MCUs: the next part of the data, which does not need the one before.
bool JpegScans::restart(Scan& s) {
  while (s.marker == 0) {  // not read up to the marker yet
    s.bitCount = s.fake = 0;
    fill(s);
  }
  s.bitCount = s.fake = 0;
  s.bitBuf = 0;
  s.sinceRestart = 0;
  s.zeroBlocks = 0;
  memset(s.before, 0, sizeof(s.before));
  s.dead = s.marker < 0xD0 || s.marker > 0xD7;
  if (!s.dead) s.marker = 0;
  return !s.dead;
}

void JpegScans::block(Scan& s, uint32_t k, int16_t* coefs, uint32_t* seen) {
  const auto put = [&](uint32_t at, int32_t v) {
    if (kept_[at] != 255) coefs[kept_[at]] = static_cast<int16_t>(limit(v, 32767));
  };
  if (s.from == 0) {
    if (s.high != 0) {
      if (bits(s, 1) != 0 && !s.dead) coefs[0] = static_cast<int16_t>(coefs[0] | 1 << s.low);
      return;
    }
    const int n = symbol(s, *s.dc[k]);
    const int32_t step = n > 15 || s.dead ? 0 : value(s, static_cast<uint32_t>(n));
    if (!s.dead) s.before[k] = limit(s.before[k] + step, 32767);
    put(0, s.before[k] * (1 << s.low));
    if (progressive_ || s.dead) return;
    for (uint32_t at = 1; at < 64 && !s.dead; ++at) {
      const int code = symbol(s, *s.ac[k]);
      if ((code & 15) == 0) {
        if (code != 0xF0) return;
        at += 15;
        continue;
      }
      at += static_cast<uint32_t>(code) >> 4;
      const int32_t v = value(s, static_cast<uint32_t>(code) & 15);
      if (at < 64 && !s.dead) put(at, v);
    }
    return;
  }
  const Huff& h = *s.ac[0];
  const auto has = [&](uint32_t at) { return (seen[at >> 5] >> (at & 31) & 1) != 0; };
  if (s.high == 0) {
    if (s.zeroBlocks > 0) {
      --s.zeroBlocks;
      return;
    }
    for (uint32_t at = s.from; at <= s.to && !s.dead; ++at) {
      const int code = symbol(s, h);
      const uint32_t run = static_cast<uint32_t>(code) >> 4;
      if ((code & 15) == 0) {
        if (run < 15) {
          s.zeroBlocks = (1u << run) - 1 + bits(s, run);
          return;
        }
        at += 15;
        continue;
      }
      at += run;
      const int32_t v = value(s, static_cast<uint32_t>(code) & 15);
      if (at > 63 || s.dead) return;
      put(at, limit(v, 32767) * (1 << s.low));
      seen[at >> 5] |= 1u << (at & 31);
    }
    return;
  }
  // One more bit for the coefficients that are there, and new ones between them.
  const int32_t one = 1 << s.low;
  const auto correct = [&](uint32_t at) {
    if (bits(s, 1) == 0 || s.dead || kept_[at] == 255) return;
    int16_t& c = coefs[kept_[at]];
    if (((c < 0 ? -c : c) & one) == 0) c = static_cast<int16_t>(limit(c + (c < 0 ? -one : one), 32767));
  };
  uint32_t at = s.from;
  if (s.zeroBlocks == 0) {
    for (; at <= s.to && !s.dead; ++at) {
      const int code = symbol(s, h);
      int32_t run = code >> 4, fresh = 0;
      if ((code & 15) != 0) {
        fresh = bits(s, 1) != 0 ? one : -one;
      } else if (run != 15) {
        s.zeroBlocks = (1u << run) + bits(s, static_cast<uint32_t>(run));
        break;
      }
      for (; at <= s.to && !s.dead; ++at) {
        if (has(at)) correct(at);
        else if (--run < 0) break;
      }
      if (fresh != 0 && at <= s.to && !s.dead) {
        put(at, fresh);
        seen[at >> 5] |= 1u << (at & 31);
      }
    }
  }
  if (s.zeroBlocks > 0 && !s.dead) {
    for (; at <= s.to && !s.dead; ++at) {
      if (has(at)) correct(at);
    }
    --s.zeroBlocks;
  }
}

// The blocks of one row of MCUs. False: an error of the card.
bool JpegScans::row(Scan& s, uint32_t mcuRow) {
  const uint32_t points = points_, area = points * points;
  int16_t own[64];
  const auto one = [&](uint32_t k, uint32_t line, uint32_t x) {
    Comp& c = comps_[s.comp[k]];
    if (progressive_ && c.used) {
      const uint32_t at = line * c.padX + x;
      block(s, k, c.coefs + at * area, c.seen + at * 2);
      return;
    }
    uint32_t none[2] = {};
    memset(own, 0, sizeof(own));
    block(s, k, own, none);
    if (!progressive_ && c.used) toPixels(c, own, c.plane + line * points * c.padX * points + x * points, c.padX * points);
  };
  const auto due = [&] {
    if (s.restart != 0 && s.sinceRestart == s.restart) restart(s);
    ++s.sinceRestart;
  };
  if (s.count > 1) {
    for (uint32_t m = 0; m < mcusX_; ++m) {
      due();
      for (uint32_t k = 0; k < s.count; ++k) {
        const Comp& c = comps_[s.comp[k]];
        for (uint32_t y = 0; y < c.v; ++y) {
          for (uint32_t x = 0; x < c.h; ++x) one(k, y, m * c.h + x);
        }
      }
    }
  } else {
    const Comp& c = comps_[s.comp[0]];
    for (uint32_t y = 0; y < c.v && mcuRow * c.v + y < c.blocksY; ++y) {
      for (uint32_t x = 0; x < c.blocksX; ++x) {
        due();
        one(0, y, x);
      }
    }
  }
  return !ioError_;
}

// The inverse transform with as many points as the smaller block has. It is not the
// fastest one, but it needs no code for each size.
void JpegScans::toPixels(const Comp& c, const int16_t* coefs, uint8_t* out, uint32_t stride) const {
  const uint32_t n = points_;
  int32_t in[64];
  bool flat = true;
  for (uint32_t k = 0; k < n * n; ++k) {
    in[k] = limit(coefs[k] * static_cast<int32_t>(c.scale[k]), 16383);
    flat = flat && (k == 0 || in[k] == 0);
  }
  const auto pixel = [](int32_t v) { return static_cast<uint8_t>(v < 0 ? 0 : v > 255 ? 255 : v); };
  if (flat) {
    const uint8_t v = pixel(128 + ((in[0] + 4) >> 3));
    for (uint32_t y = 0; y < n; ++y) memset(out + y * stride, v, n);
    return;
  }
  const uint32_t step = 8 / n;
  int32_t half[64];
  for (uint32_t u = 0; u < n; ++u) {
    bool empty = true;
    for (uint32_t v = 0; v < n; ++v) empty = empty && in[v * n + u] == 0;
    for (uint32_t y = 0; y < n; ++y) {
      int32_t sum = 0;
      if (!empty) {
        sum = in[u] * 2896;
        for (uint32_t v = 1; v < n; ++v) sum += in[v * n + u] * cosine((2 * y + 1) * v * step);
      }
      half[y * n + u] = limit((sum + 512) >> 10, 32767);
    }
  }
  for (uint32_t y = 0; y < n; ++y) {
    for (uint32_t x = 0; x < n; ++x) {
      int32_t sum = half[y * n] * 2896;
      for (uint32_t u = 1; u < n; ++u) sum += half[y * n + u] * cosine((2 * x + 1) * u * step);
      out[y * stride + x] = pixel(128 + ((sum + 32768) >> 16));
    }
  }
}

BookStatus JpegScans::decode(uint8_t shift, Row emit, void* user) {
  const uint32_t points = points_ = static_cast<uint8_t>(8 >> shift);
  tables_ = nullptr;
  noMemory_ = false;
  bufLen_ = 0;  // after an attempt with another size
  for (uint32_t k = 0; k < 64; ++k) {
    const uint32_t x = kZigzag[k] & 7, y = kZigzag[k] >> 3;
    kept_[k] = x < points && y < points ? static_cast<uint8_t>(y * points + x) : 255;
  }
  uint32_t scans = 0, inUse = 0;
  // With one point for a block, the passes for the details have no work.
  const auto needed = [&](const Scan& s) {
    bool use = false;
    for (uint32_t k = 0; k < s.count; ++k) use = use || comps_[s.comp[k]].used;
    return use && (s.from == 0 || points > 1);
  };
  for (Scan* s = scans_; s != nullptr; s = s->next) scans += needed(*s);
  if (scans == 0) return BookStatus::ParseError;
  for (Scan* s = scans_; s != nullptr; s = s->next) {
    if (!needed(*s)) continue;
    for (uint32_t k = 0; k < s->count; ++k) {
      const bool dc = s->from == 0 && s->high == 0, ac = s->from > 0 || !progressive_;
      s->dc[k] = dc ? table(s->dcAt[k]) : nullptr;
      s->ac[k] = ac ? table(s->acAt[k]) : nullptr;
      if (noMemory_) return BookStatus::OutOfMemory;
      if (ioError_) return BookStatus::IoError;
      if ((dc && s->dc[k] == nullptr) || (ac && s->ac[k] == nullptr)) return BookStatus::ParseError;
    }
    s->fileAt = s->at;
    s->len = s->pos = s->bitBuf = s->zeroBlocks = s->sinceRestart = 0;
    s->bitCount = s->fake = 0;
    s->marker = 0;
    s->dead = false;
    memset(s->before, 0, sizeof(s->before));
  }
  // The headers are done: each scan gets a part of their buffer.
  bufSize_ = kReadBytes / scans & ~3u;
  bufLen_ = 0;
  uint32_t part = 0;
  for (Scan* s = scans_; s != nullptr; s = s->next) {
    if (needed(*s)) s->buf = buf_ + bufSize_ * part++;
  }
  if (bufSize_ < 64) return BookStatus::Unsupported;  // more than 64 scans: no real file
  for (uint8_t c = 0; c < compCount_; ++c) inUse += comps_[c].used;
  // Brightness alone, from coefficients: the pixels of one row of blocks are enough.
  const bool byLine = progressive_ && inUse == 1;
  for (uint8_t c = 0; c < compCount_; ++c) {
    Comp& comp = comps_[c];
    if (!comp.used) continue;
    for (uint32_t k = 0; k < 64; ++k) {
      if (kept_[k] != 255) comp.scale[kept_[k]] = comp.q[k];
    }
    const uint32_t blocks = static_cast<uint32_t>(comp.padX) * comp.v;
    comp.plane = static_cast<uint8_t*>(scratch_->alloc(comp.padX * points * points * (byLine ? 1u : comp.v), 4));
    if (progressive_) {
      comp.coefs = scratch_->allocArray<int16_t>(blocks * points * points);
      comp.seen = scratch_->allocArray<uint32_t>(blocks * 2);
    }
    if (comp.plane == nullptr || (progressive_ && (comp.coefs == nullptr || comp.seen == nullptr))) return BookStatus::OutOfMemory;
  }
  const uint32_t outW = width_ >> shift > 0 ? width_ >> shift : 1, outH = height_ >> shift > 0 ? height_ >> shift : 1;
  auto* line = static_cast<uint8_t*>(scratch_->alloc(outW, 4));
  if (line == nullptr) return BookStatus::OutOfMemory;

  uint32_t y = 0;
  const auto rows = [&](uint32_t count) {
    for (uint32_t r = 0; r < count && y < outH; ++r, ++y) {
      if (inUse == 1 && comps_[0].h == hMax_ && comps_[0].v == vMax_) {
        if (!emit(user, y, comps_[0].plane + r * comps_[0].padX * points)) return false;
        continue;
      }
      const auto of = [&](uint8_t c) {
        const Comp& comp = comps_[c];
        return comp.plane + r * comp.v / vMax_ * comp.padX * points;
      };
      const uint8_t *a = of(0), *b = inUse > 2 ? of(1) : nullptr, *d = inUse > 2 ? of(2) : nullptr, *k = compCount_ == 4 ? of(3) : nullptr;
      const uint32_t ha = comps_[0].h, hb = comps_[1].h, hd = comps_[2].h, hk = comps_[3].h;
      for (uint32_t x = 0; x < outW; ++x) {
        uint32_t v = a[x * ha / hMax_];
        if (b != nullptr) v = (v * 77 + b[x * hb / hMax_] * 151u + d[x * hd / hMax_] * 28u) >> 8;
        if (k != nullptr) {
          uint32_t black = k[x * hk / hMax_];
          // Adobe's files hold the paper and not the ink; in YCCK, brightness is the ink.
          if (transform_ == 2) v = 255 - v;
          if (!adobe_) v = 255 - v, black = 255 - black;
          v = v * black / 255;
        }
        line[x] = static_cast<uint8_t>(v);
      }
      if (!emit(user, y, line)) return false;
    }
    return true;
  };
  for (uint32_t m = 0; m < mcusY_ && y < outH; ++m) {
    for (uint8_t c = 0; c < compCount_ && progressive_; ++c) {
      const Comp& comp = comps_[c];
      const uint32_t blocks = static_cast<uint32_t>(comp.padX) * comp.v;
      if (!comp.used) continue;
      memset(comp.coefs, 0, blocks * points * points * sizeof(int16_t));
      memset(comp.seen, 0, blocks * 8);
    }
    for (Scan* s = scans_; s != nullptr; s = s->next) {
      if (needed(*s) && !row(*s, m)) return BookStatus::IoError;
    }
    for (uint32_t part = 0; part < (byLine ? comps_[0].v : 1u); ++part) {
      for (uint8_t c = 0; c < compCount_ && progressive_; ++c) {
        const Comp& comp = comps_[c];
        if (!comp.used) continue;
        const uint32_t stride = comp.padX * points;
        for (uint32_t by = byLine ? part : 0; by < (byLine ? part + 1 : comp.v); ++by) {
          for (uint32_t bx = 0; bx < comp.padX; ++bx) {
            toPixels(comp, comp.coefs + (by * comp.padX + bx) * points * points, comp.plane + (byLine ? 0 : by * points * stride) + bx * points, stride);
          }
        }
      }
      if (!rows(byLine ? points : points * vMax_)) return BookStatus::Ok;  // the caller stops
    }
  }
  return BookStatus::Ok;
}

}  // namespace book
}  // namespace freeink
