// Variable fonts: the weight axis of a TrueType font (fvar, avar, gvar, HVAR,
// and the variations of the kerning in GDEF and GPOS). The other axes stay at
// their default. R is a reader with u8, u16, i16 and u32: TtfPages or FontBytes.
#pragma once

#include <algorithm>
#include <cstdint>
#include <memory>
#include <new>

namespace xo {

// The place of the weight in the space of the font, 2.14. All other axes stay at 0,
// so a font can have any number of them (Roboto Flex has 13).
struct TtfPlace {
  uint16_t axes = 0;  // 0: no variable font, or no weight axis
  uint16_t weightAxis = 0;
  int16_t weight = 0;
  int32_t at(uint32_t axis) const { return axes != 0 && axis == weightAxis ? weight : 0; }
  uint16_t least = 0, most = 0;  // of the axis, in the numbers of CSS
};

// `fvar` and `avar`: where the tables are, 0: none.
template <typename R>
TtfPlace ttfPlace(R& r, uint32_t fvar, uint32_t avar, uint32_t weight) {
  TtfPlace place;
  if (fvar == 0) return place;
  const uint32_t first = fvar + r.u16(fvar + 4), count = r.u16(fvar + 8), size = r.u16(fvar + 10);
  if (count == 0 || size < 20) return place;
  int32_t which = -1;
  for (uint32_t k = 0; k < count; ++k) {
    if (r.u32(first + k * size) == 0x77676874) which = static_cast<int32_t>(k);  // wght
  }
  if (which < 0) return place;
  const uint32_t a = first + static_cast<uint32_t>(which) * size;
  const int32_t least = static_cast<int32_t>(r.u32(a + 4)), normal = static_cast<int32_t>(r.u32(a + 8)), most = static_cast<int32_t>(r.u32(a + 12));
  if (least < 0 || normal < least || most < normal || most > (1000 << 16)) return place;
  const int32_t v = std::min(std::max(static_cast<int32_t>(std::min<uint32_t>(weight, 1000) << 16), least), most);
  int32_t n = 0;
  if (v < normal) n = -static_cast<int32_t>((static_cast<int64_t>(normal - v) * 16384 + (normal - least) / 2) / (normal - least));
  if (v > normal) n = static_cast<int32_t>((static_cast<int64_t>(v - normal) * 16384 + (most - normal) / 2) / (most - normal));
  if (avar != 0 && r.u16(avar) == 1) {  // a list of pairs for each axis: from, to
    uint32_t at = avar + 8;
    for (int32_t k = 0; k < which; ++k) at += 2 + 4u * r.u16(at);
    const uint32_t pairs = r.u16(at);
    for (uint32_t k = 1; k < pairs; ++k) {
      const int32_t from0 = r.i16(at + 2 + 4 * (k - 1)), from1 = r.i16(at + 2 + 4 * k);
      if (n < from0 || n > from1 || from1 <= from0) continue;
      const int32_t to0 = r.i16(at + 4 + 4 * (k - 1)), to1 = r.i16(at + 4 + 4 * k);
      const int64_t part = static_cast<int64_t>(n - from0) * (to1 - to0), whole = from1 - from0;
      n = to0 + static_cast<int32_t>((part + (part >= 0 ? whole / 2 : -whole / 2)) / whole);
      break;
    }
  }
  place.axes = static_cast<uint16_t>(count);
  place.weightAxis = static_cast<uint16_t>(which);
  place.weight = static_cast<int16_t>(n);
  place.least = static_cast<uint16_t>(least >> 16);
  place.most = static_cast<uint16_t>(most >> 16);
  return place;
}

// How much of a region's change is in effect, 16.16: one axis of it.
inline int32_t ttfPart(int32_t at, int32_t start, int32_t peak, int32_t end) {
  if (peak == 0 || at == peak) return 0x10000;
  if (start > peak || peak > end || (start < 0 && end > 0)) return 0x10000;  // not a valid region: no limit
  if (at <= start || at >= end) return 0;
  return at < peak ? static_cast<int32_t>(static_cast<int64_t>(at - start) * 0x10000 / (peak - start))
                   : static_cast<int32_t>(static_cast<int64_t>(end - at) * 0x10000 / (end - peak));
}

// An item variation store: changes of single numbers (widths, kerning).
template <typename R>
class TtfChanges {
 public:
  bool open(R& r, uint32_t at, const TtfPlace& place) {
    r_ = &r;
    at_ = 0;
    if (at == 0 || place.axes == 0 || r.u16(at) != 1) return false;
    const uint32_t regions = at + r.u32(at + 2);
    if (r.u16(regions) != place.axes) return false;
    count_ = r.u16(regions + 2);
    if (count_ == 0 || count_ > 1024) return false;
    parts_.reset(new (std::nothrow) int32_t[count_]);
    if (!parts_) return false;
    for (uint32_t k = 0; k < count_; ++k) {
      int64_t part = 0x10000;
      for (uint32_t a = 0; a < place.axes; ++a) {
        const uint32_t v = regions + 4 + (k * place.axes + a) * 6;
        part = part * ttfPart(place.at(a), r.i16(v), r.i16(v + 2), r.i16(v + 4)) >> 16;
      }
      parts_[k] = static_cast<int32_t>(part);
    }
    data_ = r.u16(at + 6);
    at_ = at;
    return true;
  }
  bool ready() const { return at_ != 0; }
  uint32_t regions() const { return at_ != 0 ? count_ : 0; }
  int32_t part(uint32_t region) const { return parts_[region]; }  // how much of it is in effect, 16.16
  // The change in font units, rounded.
  int32_t of(uint32_t outer, uint32_t inner) {
    if (at_ == 0 || outer >= data_) return 0;
    const uint32_t d = at_ + r_->u32(at_ + 8 + 4 * outer);
    const uint32_t items = r_->u16(d), words = r_->u16(d + 2), regions = r_->u16(d + 4);
    const bool large = (words & 0x8000) != 0;
    const uint32_t wide = words & 0x7FFF;
    if (inner >= items || wide > regions) return 0;
    uint32_t p = d + 6 + 2 * regions + inner * (large ? 4 * wide + 2 * (regions - wide) : 2 * wide + (regions - wide));
    int64_t sum = 0;
    for (uint32_t k = 0; k < regions; ++k) {
      int32_t v;
      if (k < wide) {
        v = large ? static_cast<int32_t>(r_->u32(p)) : r_->i16(p);
        p += large ? 4 : 2;
      } else {
        v = large ? r_->i16(p) : static_cast<int8_t>(r_->u8(p));
        p += large ? 2 : 1;
      }
      const uint32_t region = r_->u16(d + 6 + 2 * k);
      if (region < count_) sum += static_cast<int64_t>(v) * parts_[region];
    }
    return static_cast<int32_t>((sum + 0x8000) >> 16);
  }

 private:
  R* r_ = nullptr;
  uint32_t at_ = 0, count_ = 0, data_ = 0;
  std::unique_ptr<int32_t[]> parts_;
};

// The changes of the points of a glyph (gvar).
class TtfOutlineChanges {
 public:
  // `points`: the most of a simple glyph of the font.
  bool open(const TtfPlace& place, uint32_t gvar, uint32_t length, uint32_t points);
  bool ready() const { return gvar_ != 0; }
  void close() {  // frees the lists: 25 bytes for each point of the largest letter
    gvar_ = 0;
    sum_.reset(), one_.reset(), values_.reset(), shared_.reset(), own_.reset(), touched_.reset();
  }
  // Fills in x(k) and y(k), in 1/1024 of a font unit, for `count` points and
  // then the four phantom points. X, Y: the points in font units; ends: the
  // last point of each contour (none for a compound glyph: its "points" are
  // the places of its parts). False: broken data or too many points.
  template <typename R, typename P>
  bool load(R& r, uint32_t glyph, const P* at, uint32_t count, const unsigned short* ends, uint32_t contours, uint32_t base);
  int32_t x(uint32_t k) const { return sum_[k].x; }
  int32_t y(uint32_t k) const { return sum_[k].y; }

 private:
  struct Pair {
    int32_t x, y;
  };
  template <typename R>
  uint32_t numbers(R& r, uint32_t* p, uint32_t end, uint16_t* out, bool* all);
  template <typename R>
  bool values(R& r, uint32_t* p, uint32_t end, uint32_t n, bool y);
  TtfPlace place_;
  uint32_t gvar_ = 0, length_ = 0, most_ = 0;
  std::unique_ptr<Pair[]> sum_, one_;
  std::unique_ptr<int16_t[]> values_;           // x, then y
  std::unique_ptr<uint16_t[]> shared_, own_;    // numbers of points
  std::unique_ptr<uint8_t[]> touched_;
};

inline bool TtfOutlineChanges::open(const TtfPlace& place, uint32_t gvar, uint32_t length, uint32_t points) {
  gvar_ = 0;
  if (place.axes == 0 || gvar == 0 || length < 20) return false;
  most_ = std::min<uint32_t>(std::max<uint32_t>(points, 64), 1024) + 4;
  sum_.reset(new (std::nothrow) Pair[most_]);
  one_.reset(new (std::nothrow) Pair[most_]);
  values_.reset(new (std::nothrow) int16_t[most_ * 2]);
  shared_.reset(new (std::nothrow) uint16_t[most_]);
  own_.reset(new (std::nothrow) uint16_t[most_]);
  touched_.reset(new (std::nothrow) uint8_t[most_]);
  if (!sum_ || !one_ || !values_ || !shared_ || !own_ || !touched_) return false;
  place_ = place;
  gvar_ = gvar;
  length_ = length;
  return true;
}

// A packed list of point numbers. *all: every point (an empty list says so).
template <typename R>
uint32_t TtfOutlineChanges::numbers(R& r, uint32_t* p, uint32_t end, uint16_t* out, bool* all) {
  uint32_t count = r.u8((*p)++);
  if ((count & 0x80) != 0) count = (count & 0x7F) << 8 | r.u8((*p)++);
  *all = count == 0;
  if (count > most_) return UINT32_MAX;
  uint32_t n = 0, value = 0;
  while (n < count) {
    if (*p >= end) return UINT32_MAX;
    const uint8_t control = r.u8((*p)++);
    for (uint32_t k = 0; k <= (control & 0x7Fu) && n < count; ++k) {
      if ((control & 0x80) != 0) {
        value += r.u16(*p);
        *p += 2;
      } else {
        value += r.u8((*p)++);
      }
      out[n++] = static_cast<uint16_t>(value);
    }
  }
  return n;
}

template <typename R>
bool TtfOutlineChanges::values(R& r, uint32_t* p, uint32_t end, uint32_t n, bool y) {
  int16_t* out = values_.get() + (y ? most_ : 0);
  for (uint32_t k = 0; k < n;) {
    if (*p >= end) return false;
    const uint8_t control = r.u8((*p)++);
    for (uint32_t i = 0; i <= (control & 0x3Fu) && k < n; ++i) {
      if ((control & 0x80) != 0) {
        out[k++] = 0;
      } else if ((control & 0x40) != 0) {
        out[k++] = r.i16(*p);
        *p += 2;
      } else {
        out[k++] = static_cast<int8_t>(r.u8((*p)++));
      }
    }
  }
  return true;
}

template <typename R, typename P>
bool TtfOutlineChanges::load(R& r, uint32_t glyph, const P* at, uint32_t count, const unsigned short* ends, uint32_t contours, uint32_t base) {
  const uint32_t n = count + 4;
  if (gvar_ == 0 || n > most_) return false;
  std::fill(sum_.get(), sum_.get() + n, Pair{0, 0});
  if (glyph >= r.u16(gvar_ + 12) || r.u16(gvar_ + 4) != place_.axes) return true;
  const bool wide = (r.u16(gvar_ + 14) & 1) != 0;
  const uint32_t from = wide ? r.u32(gvar_ + 20 + 4 * glyph) : 2u * r.u16(gvar_ + 20 + 2 * glyph);
  const uint32_t to = wide ? r.u32(gvar_ + 24 + 4 * glyph) : 2u * r.u16(gvar_ + 22 + 2 * glyph);
  const uint32_t array = r.u32(gvar_ + 16);
  if (from >= to) return true;  // the letter is the same in every weight
  if (array > length_ || to > length_ - array) return false;
  const uint32_t start = gvar_ + array + from, end = gvar_ + array + to;
  const uint32_t shared = gvar_ + r.u32(gvar_ + 8), sharedCount = r.u16(gvar_ + 6), axes = place_.axes;
  const uint16_t head = r.u16(start);
  uint32_t tuple = start + 4, data = start + r.u16(start + 2);
  uint32_t sharedPoints = 0;
  bool sharedAll = true;
  if ((head & 0x8000) != 0) {
    sharedPoints = numbers(r, &data, end, shared_.get(), &sharedAll);
    if (sharedPoints == UINT32_MAX) return false;
  }
  for (uint32_t t = 0, tuples = head & 0x0FFFu; t < tuples; ++t) {
    if (tuple + 4 > end || data > end) return false;
    const uint32_t size = r.u16(tuple), index = r.u16(tuple + 2);
    uint32_t peak = tuple + 4, middle = 0;
    tuple += 4;
    if ((index & 0x8000) != 0) tuple += 2 * axes;
    else if ((index & 0x0FFF) < sharedCount) peak = shared + (index & 0x0FFF) * 2 * axes;
    else return false;
    if ((index & 0x4000) != 0) middle = tuple, tuple += 4 * axes;
    int64_t part = 0x10000;
    for (uint32_t a = 0; a < axes && part != 0; ++a) {
      const int32_t p = r.i16(peak + 2 * a);
      const int32_t lo = middle != 0 ? r.i16(middle + 2 * a) : std::min<int32_t>(p, 0), hi = middle != 0 ? r.i16(middle + 2 * (axes + a)) : std::max<int32_t>(p, 0);
      part = part * ttfPart(place_.at(a), lo, p, hi) >> 16;
      if (middle == 0 && p != 0 && place_.at(a) != p) {  // without a middle, the change grows from 0 to the peak, then ends
        const int32_t v = place_.at(a);
        if (v == 0 || (v < 0) != (p < 0) || (p > 0 ? v > p : v < p)) part = 0;
      }
    }
    uint32_t p = data;
    data += size;
    if (part == 0) continue;
    const uint16_t* points = shared_.get();
    uint32_t some = sharedPoints;
    bool all = sharedAll;
    if ((index & 0x2000) != 0) {
      some = numbers(r, &p, end, own_.get(), &all);
      if (some == UINT32_MAX) return false;
      points = own_.get();
    }
    if (all) some = n;
    if (!values(r, &p, end, some, false) || !values(r, &p, end, some, true)) return false;
    const int16_t *dx = values_.get(), *dy = dx + most_;
    const auto scaled = [part](int32_t v) { return static_cast<int32_t>((v * part + 32) >> 6); };  // 1/1024
    if (all) {
      for (uint32_t k = 0; k < n; ++k) {
        sum_[k].x += scaled(dx[k]);
        sum_[k].y += scaled(dy[k]);
      }
      continue;
    }
    std::fill(touched_.get(), touched_.get() + n, 0);
    std::fill(one_.get(), one_.get() + n, Pair{0, 0});
    for (uint32_t k = 0; k < some; ++k) {
      if (points[k] >= n) continue;
      touched_[points[k]] = 1;
      one_[points[k]].x += scaled(dx[k]);
      one_[points[k]].y += scaled(dy[k]);
    }
    // The points between two that move go along with them.
    uint32_t first = 0;
    for (uint32_t c = 0; c < contours; ++c) {
      const uint32_t last = ends[c] - base;
      if (last >= count) return false;
      uint32_t a = first;
      while (a <= last && touched_[a] == 0) ++a;
      if (a <= last) {
        const uint32_t begin = a;
        do {
          uint32_t b = a;
          do b = b == last ? first : b + 1;
          while (touched_[b] == 0);
          for (uint32_t k = a == last ? first : a + 1; k != b; k = k == last ? first : k + 1) {
            const auto between = [&](int32_t v, int32_t o1, int32_t o2, int32_t d1, int32_t d2) {
              if (o1 == o2) return d1 == d2 ? d1 : 0;
              if (o1 > o2) std::swap(o1, o2), std::swap(d1, d2);
              if (v <= o1) return d1;
              if (v >= o2) return d2;
              return d1 + static_cast<int32_t>(static_cast<int64_t>(d2 - d1) * (v - o1) / (o2 - o1));
            };
            one_[k].x = between(static_cast<int32_t>(at[k].x), static_cast<int32_t>(at[a].x), static_cast<int32_t>(at[b].x), one_[a].x, one_[b].x);
            one_[k].y = between(static_cast<int32_t>(at[k].y), static_cast<int32_t>(at[a].y), static_cast<int32_t>(at[b].y), one_[a].y, one_[b].y);
          }
          a = b;
        } while (a != begin);
      }
      first = last + 1;
    }
    for (uint32_t k = 0; k < n; ++k) {
      sum_[k].x += one_[k].x;
      sum_[k].y += one_[k].y;
    }
  }
  return true;
}

}  // namespace xo
