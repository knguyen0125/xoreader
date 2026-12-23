#include "text/Compose.h"

namespace freeink {
namespace book {

namespace {
#include "ComposeTable.inc"
}  // namespace

uint32_t compose(uint32_t base, uint32_t mark) {
  if (base >= 0x1100 && base <= 0x1112 && mark >= 0x1161 && mark <= 0x1175) {
    return 0xAC00 + ((base - 0x1100) * 21 + (mark - 0x1161)) * 28;
  }
  if (base >= 0xAC00 && base <= 0xD7A3 && (base - 0xAC00) % 28 == 0 && mark >= 0x11A8 && mark <= 0x11C2) {
    return base + (mark - 0x11A7);
  }
  if (base > 0xFFFF) return 0;
  for (const uint16_t(*m)[2] = kMarks; m[0][0] <= mark && m[0][0] != 0xFFFF; ++m) {
    if (m[0][0] != mark) continue;
    uint32_t lo = m[0][1], hi = m[1][1];
    while (lo < hi) {
      const uint32_t mid = (lo + hi) / 2;
      if (kPairs[mid][0] < base) lo = mid + 1;
      else hi = mid;
    }
    return lo < m[1][1] && kPairs[lo][0] == base ? kPairs[lo][1] : 0;
  }
  return 0;
}

}  // namespace book
}  // namespace freeink
