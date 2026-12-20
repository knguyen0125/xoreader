#include "CpFont.h"

#include <dirent.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace xo {

namespace {

uint16_t rd16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | p[1] << 8); }
int16_t rds16(const uint8_t* p) { return static_cast<int16_t>(rd16(p)); }
uint32_t rd32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | static_cast<uint32_t>(p[3]) << 24; }

// 2-bit levels to 8-bit coverage. The values round-trip through the
// simulator's 4-level quantization (thresholds 3, 6, 10 on 4-bit coverage).
constexpr uint8_t kCoverage[4] = {0, 80, 144, 255};

}  // namespace

struct CpFamily::Style {
  bool present = false;
  const uint8_t* intervals = nullptr;  // 12 B: start, end, first glyph index
  uint32_t intervalCount = 0;
  const uint8_t* glyphs = nullptr;  // 16 B: w, h, advX(12.4), left, top, len, pad, offset
  uint32_t glyphCount = 0;
  uint8_t advanceY = 0;
  int16_t ascender = 0;
  int16_t descender = 0;
  const uint8_t* kernLeft = nullptr;  // 3 B: cp u16, class u8
  uint16_t kernLeftCount = 0;
  const uint8_t* kernRight = nullptr;
  uint16_t kernRightCount = 0;
  uint8_t leftClasses = 0;
  uint8_t rightClasses = 0;
  const int8_t* kernMatrix = nullptr;
  const uint8_t* ligatures = nullptr;  // 8 B: (cp1 << 16 | cp2), ligature cp
  uint8_t ligatureCount = 0;
  const uint8_t* bitmaps = nullptr;

  const uint8_t* glyph(uint32_t cp) const {
    uint32_t lo = 0, hi = intervalCount;
    while (lo < hi) {
      const uint32_t mid = (lo + hi) / 2;
      const uint8_t* iv = intervals + mid * 12;
      if (cp < rd32(iv)) {
        hi = mid;
      } else if (cp > rd32(iv + 4)) {
        lo = mid + 1;
      } else {
        const uint32_t index = rd32(iv + 8) + (cp - rd32(iv));
        return index < glyphCount ? glyphs + index * 16 : nullptr;
      }
    }
    return nullptr;
  }

  static uint8_t classOf(const uint8_t* table, uint16_t count, uint32_t cp) {
    if (cp > 0xFFFF) return 0;
    uint32_t lo = 0, hi = count;
    while (lo < hi) {
      const uint32_t mid = (lo + hi) / 2;
      const uint16_t c = rd16(table + mid * 3);
      if (c < cp) lo = mid + 1;
      else if (c > cp) hi = mid;
      else return table[mid * 3 + 2];
    }
    return 0;
  }

  int8_t kern(uint32_t left, uint32_t right) const {
    if (kernMatrix == nullptr) return 0;
    const uint8_t l = classOf(kernLeft, kernLeftCount, left);
    const uint8_t r = classOf(kernRight, kernRightCount, right);
    if (l == 0 || r == 0) return 0;
    return kernMatrix[(l - 1) * rightClasses + (r - 1)];
  }
};

struct CpFamily::SizeFile {
  std::vector<uint8_t> data;
  int pt = 0;
  int px = 0;  // pt at 150 DPI
  uint16_t flags = 0;
  Style styles[4];
};

class CpFamily::Face : public freeink::font::RasterFont {
 public:
  Face(CpFamily* family, uint8_t style) : family_(family), style_(style) {}

  bool hasGlyph(uint32_t codepoint) const override {
    const SizeFile* f = family_->pick(28);
    return f != nullptr && styleOf(*f).glyph(codepoint) != nullptr;
  }
  int16_t advance(uint32_t codepoint, uint16_t sizePx, uint8_t) override {
    const SizeFile* f = family_->pick(sizePx);
    const uint8_t* g = f != nullptr ? styleOf(*f).glyph(codepoint) : nullptr;
    return g != nullptr ? static_cast<int16_t>((rd16(g + 2) + 8) >> 4) : 0;
  }
  int16_t lineHeight(uint16_t sizePx) override {
    const SizeFile* f = family_->pick(sizePx);
    return f != nullptr ? styleOf(*f).advanceY : static_cast<int16_t>(sizePx);
  }
  int16_t ascent(uint16_t sizePx) override {
    const SizeFile* f = family_->pick(sizePx);
    return f != nullptr ? styleOf(*f).ascender : static_cast<int16_t>(sizePx);
  }
  uint32_t ligature(uint32_t left, uint32_t right, uint8_t) override {
    const SizeFile* f = family_->pick(28);
    if (f == nullptr || left > 0xFFFF || right > 0xFFFF) return 0;
    const Style& s = styleOf(*f);
    const uint32_t key = left << 16 | right;
    for (uint8_t i = 0; i < s.ligatureCount; ++i) {
      if (rd32(s.ligatures + i * 8) == key) return rd32(s.ligatures + i * 8 + 4);
    }
    return 0;
  }
  int16_t kerning(uint32_t left, uint32_t right, uint16_t sizePx, uint8_t) override {
    const SizeFile* f = family_->pick(sizePx);
    if (f == nullptr) return 0;
    const int v = styleOf(*f).kern(left, right);  // 4.4 fixed point
    return static_cast<int16_t>(v >= 0 ? (v + 8) >> 4 : -((-v + 8) >> 4));
  }
  const freeink::font::GlyphBitmap* rasterize(uint32_t codepoint, uint16_t sizePx) override {
    const SizeFile* f = family_->pick(sizePx);
    if (f == nullptr) return nullptr;
    const Style& s = styleOf(*f);
    const uint8_t* g = s.glyph(codepoint);
    if (g == nullptr) return nullptr;
    const uint16_t w = g[0], h = g[1];
    pixels_.assign(static_cast<size_t>(w) * h, 0);
    const uint8_t* src = s.bitmaps + rd32(g + 12);
    for (uint32_t i = 0; i < static_cast<uint32_t>(w) * h; ++i) {
      const uint8_t level = (src[i >> 2] >> (6 - 2 * (i & 3))) & 3;  // MSB first, rows packed together
      pixels_[i] = kCoverage[level];
    }
    bitmap_.pixels = pixels_.data();
    bitmap_.width = w;
    bitmap_.height = h;
    bitmap_.xoff = rds16(g + 4);
    bitmap_.yoff = static_cast<int16_t>(-rds16(g + 6));
    bitmap_.advance = static_cast<int16_t>((rd16(g + 2) + 8) >> 4);
    return &bitmap_;
  }

 private:
  const Style& styleOf(const SizeFile& f) const {
    return f.styles[style_].present ? f.styles[style_] : f.styles[0];
  }
  CpFamily* family_;
  uint8_t style_;
  std::vector<uint8_t> pixels_;
  freeink::font::GlyphBitmap bitmap_{};
};

class CpFamily::Fine : public freeink::book::FineMetrics {
 public:
  explicit Fine(CpFamily* family) : family_(family) {}
  int32_t advance16(uint32_t codepoint, uint16_t sizePx, uint8_t styleFlags) override {
    const SizeFile* f = family_->pick(sizePx);
    const uint8_t* g = f != nullptr ? styleOf(*f, styleFlags).glyph(codepoint) : nullptr;
    return g != nullptr ? rd16(g + 2) : 0;  // 12.4 fixed point = 1/16 px
  }
  int32_t kerning16(uint32_t left, uint32_t right, uint16_t sizePx, uint8_t styleFlags) override {
    const SizeFile* f = family_->pick(sizePx);
    return f != nullptr ? styleOf(*f, styleFlags).kern(left, right) : 0;  // 4.4 fixed point = 1/16 px
  }

 private:
  // Style flags: bold 1, italic 2, as the style ids of the file.
  static const Style& styleOf(const SizeFile& f, uint8_t styleFlags) {
    const uint8_t id = styleFlags & 3;
    return f.styles[id].present ? f.styles[id] : f.styles[0];
  }
  CpFamily* family_;
};

CpFamily::CpFamily() = default;
CpFamily::~CpFamily() = default;

bool CpFamily::loadDir(const std::string& dir, std::string* error) {
  DIR* d = opendir(dir.c_str());
  if (d == nullptr) {
    *error = "cannot open font folder " + dir;
    return false;
  }
  std::vector<std::string> names;
  while (dirent* e = readdir(d)) {
    const std::string n = e->d_name;
    if (n.size() > 7 && n.compare(n.size() - 7, 7, ".cpfont") == 0) names.push_back(n);
  }
  closedir(d);
  std::sort(names.begin(), names.end());
  for (const auto& n : names) {
    auto f = std::make_unique<SizeFile>();
    FILE* fp = fopen((dir + "/" + n).c_str(), "rb");
    if (fp == nullptr) continue;
    fseek(fp, 0, SEEK_END);
    f->data.resize(static_cast<size_t>(ftell(fp)));
    fseek(fp, 0, SEEK_SET);
    const bool ok = fread(f->data.data(), 1, f->data.size(), fp) == f->data.size();
    fclose(fp);
    const uint8_t* p = f->data.data();
    if (!ok || f->data.size() < 32 || memcmp(p, "CPFONT\0\0", 8) != 0 || rd16(p + 8) != 4) continue;
    f->flags = rd16(p + 10);
    const uint8_t styleCount = p[12];
    const size_t underscore = n.find_last_of('_');
    f->pt = underscore == std::string::npos ? 0 : atoi(n.c_str() + underscore + 1);
    f->px = (f->pt * 150 + 36) / 72;
    for (uint8_t s = 0; s < styleCount; ++s) {
      const uint8_t* t = p + 32 + s * 32;
      const uint8_t id = t[0];
      if (id > 3) continue;
      Style& st = f->styles[id];
      st.present = true;
      st.intervalCount = rd32(t + 4);
      st.glyphCount = rd32(t + 8);
      st.advanceY = t[12];
      st.ascender = rds16(t + 13);
      st.descender = rds16(t + 15);
      st.kernLeftCount = rd16(t + 17);
      st.kernRightCount = rd16(t + 19);
      st.leftClasses = t[21];
      st.rightClasses = t[22];
      st.ligatureCount = t[23];
      const uint8_t* q = p + rd32(t + 24);
      st.intervals = q;
      q += st.intervalCount * 12;
      st.glyphs = q;
      q += st.glyphCount * 16;
      st.kernLeft = q;
      q += st.kernLeftCount * 3;
      st.kernRight = q;
      q += st.kernRightCount * 3;
      st.kernMatrix = st.leftClasses && st.rightClasses ? reinterpret_cast<const int8_t*>(q) : nullptr;
      q += static_cast<size_t>(st.leftClasses) * st.rightClasses;
      st.ligatures = q;
      q += st.ligatureCount * 8;
      st.bitmaps = q;
    }
    if (!f->styles[0].present) continue;
    smallCaps_ = smallCaps_ && (f->flags & 0x0002) != 0;
    fingerprint_ = (fingerprint_ ^ static_cast<uint32_t>(f->data.size())) * 16777619u;
    fingerprint_ = (fingerprint_ ^ static_cast<uint32_t>(f->pt)) * 16777619u;
    files_.push_back(std::move(f));
  }
  if (files_.empty()) {
    *error = "no .cpfont v4 files in " + dir;
    smallCaps_ = false;
    return false;
  }
  std::sort(files_.begin(), files_.end(), [](const auto& a, const auto& b) { return a->px < b->px; });
  for (uint8_t s = 0; s < 4; ++s) faces_.push_back(std::make_unique<Face>(this, s));
  return true;
}

const CpFamily::SizeFile* CpFamily::pick(uint16_t sizePx) const {
  const SizeFile* best = nullptr;
  for (const auto& f : files_) {
    if (best == nullptr || std::abs(f->px - sizePx) < std::abs(best->px - sizePx)) best = f.get();
  }
  return best;
}

bool CpFamily::hasSizePx(uint16_t sizePx) const {
  for (const auto& f : files_) {
    if (f->px == sizePx) return true;
  }
  return false;
}

freeink::book::FineMetrics* CpFamily::fine() {
  if (!fine_) fine_ = std::make_unique<Fine>(this);
  return fine_.get();
}

freeink::font::RasterFont* CpFamily::face(uint8_t style) {
  return style < faces_.size() ? faces_[style].get() : nullptr;
}

std::string CpFamily::describe() const {
  if (files_.empty()) return "none";
  char buf[96];
  snprintf(buf, sizeof(buf), "%zu sizes, %d-%d pt (%d-%d px)%s", files_.size(), files_.front()->pt,
           files_.back()->pt, files_.front()->px, files_.back()->px, smallCaps_ ? ", small-caps block" : "");
  return buf;
}

}  // namespace xo
