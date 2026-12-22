// Which .cpfont file a text size takes (CpFamily::pick): the nearest one that
// is at most 10 % too large. Files in memory: a header and one style.
#include <CpFont.h>

#include <cstdio>
#include <cstring>
#include <vector>

namespace {
class Memory : public xo::FontFileSource {
 public:
  Memory() : data_(96, 0) {
    memcpy(data_.data(), "CPFONT\0\0", 8);
    data_[8] = 4;       // version
    data_[12] = 1;      // styles
    data_[32 + 4] = 1;  // intervals
    data_[32 + 8] = 1;   // glyphs
    data_[32 + 24] = 64; // the data after the headers
  }
  int32_t readAt(uint32_t offset, void* dst, uint32_t len) override {
    if (offset + len > data_.size()) return -1;
    memcpy(dst, data_.data() + offset, len);
    return static_cast<int32_t>(len);
  }
  uint32_t size() const override { return static_cast<uint32_t>(data_.size()); }

 private:
  std::vector<uint8_t> data_;
};

int px(double pt) { return static_cast<int>((pt * 150 + 36) / 72); }
}  // namespace

int main() {
  xo::CpFamily family;
  for (const int pt : {10, 12, 14, 16, 20, 38}) {
    if (!family.addFile("Test_" + std::to_string(pt) + ".cpfont", std::make_unique<Memory>())) return 2;
  }
  std::string error;
  if (!family.finish(&error)) return 2;
  // 14 pt text; the factors that books use.
  const struct {
    double factor;
    int file;
  } cases[] = {{0.5, 10},  {0.7, 10}, {0.75, 10}, {0.8, 12}, {0.9, 12}, {1, 14},   {1.17, 16},
               {1.27, 16}, {1.5, 20}, {2, 20},    {2.1, 20}, {2.5, 38}, {3, 38},   {4, 38}};
  int wrong = 0;
  for (const auto& c : cases) {
    const int got = family.fileSizePx(static_cast<uint16_t>(px(14) * c.factor));
    if (got == px(c.file)) continue;
    ++wrong;
    printf("   %.2f x 14 pt: file of %d px, expected %d px (%d pt)\n", c.factor, got, px(c.file), c.file);
  }
  printf("font files for text sizes: %zu cases, %d wrong\n", sizeof(cases) / sizeof(cases[0]), wrong);
  return wrong == 0 ? 0 : 1;
}
