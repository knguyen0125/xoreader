#include "ReaderFontSizes.h"

#include <iterator>

#if XO_ENGINE
#include <CpFont.h>
#include <HalStorage.h>

#include <algorithm>

namespace {
// The reading sizes of a family: its files without the flag "support size"
// (for notes, headings and drop caps). The headers are read once for each
// selected family, not for all families at each start.
std::vector<uint8_t> withoutSupportSizes(const SdCardFontFamilyInfo& family, std::vector<uint8_t> sizes) {
  static std::string keptName;
  static size_t keptFiles = 0;
  static std::vector<uint8_t> kept;
  if (keptName == family.name && keptFiles == family.files.size()) return kept;
  std::vector<uint8_t> reading;
  for (const auto& file : family.files) {
    char path[SdCardFontFamilyInfo::PATH_BUFFER_SIZE];
    uint8_t head[12] = {};
    bool support = false;
    if (family.filePath(file, path, sizeof(path))) {
      HalFile f = Storage.open(path, O_RDONLY);
      if (f && f.read(head, sizeof(head)) == static_cast<int>(sizeof(head))) {
        support = ((head[10] | head[11] << 8) & xo::CpFamily::kSupportSize) != 0;
      }
    }
    if (!support) reading.push_back(file.pointSize);
  }
  sizes.erase(std::remove_if(sizes.begin(), sizes.end(),
                             [&](const uint8_t pt) { return std::find(reading.begin(), reading.end(), pt) == reading.end(); }),
              sizes.end());
  if (sizes.empty()) sizes = family.availableSizes();  // only support sizes: better than none
  keptName = family.name;
  keptFiles = family.files.size();
  kept = sizes;
  return sizes;
}
}  // namespace
#endif

std::vector<uint8_t> readerFontPointSizes(const SdCardFontRegistry* registry, const char* sdFamilyName) {
  if (registry && sdFamilyName && sdFamilyName[0] != '\0') {
    if (const auto* family = registry->findFamily(sdFamilyName)) {
      if (family->vector) {
        return {std::begin(VECTOR_READER_POINT_SIZES), std::end(VECTOR_READER_POINT_SIZES)};
      }
      auto sizes = family->availableSizes();
#if XO_ENGINE
      if (!sizes.empty()) return withoutSupportSizes(*family, std::move(sizes));
#endif
      if (!sizes.empty()) return sizes;
    }
  }
  return {std::begin(FIRMWARE_READER_POINT_SIZES), std::end(FIRMWARE_READER_POINT_SIZES)};
}

uint8_t snapToNearestPointSize(const uint8_t* sizes, const size_t count, const uint8_t pt) {
  if (!sizes || count == 0) return pt;

  uint8_t best = sizes[0];
  uint8_t bestDelta = best > pt ? best - pt : pt - best;
  for (size_t i = 1; i < count; i++) {
    const uint8_t delta = sizes[i] > pt ? sizes[i] - pt : pt - sizes[i];
    // Strictly-less keeps the smaller size on a tie, since `sizes` is ascending.
    if (delta < bestDelta) {
      best = sizes[i];
      bestDelta = delta;
    }
  }
  return best;
}
