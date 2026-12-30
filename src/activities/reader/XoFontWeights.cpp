#include "XoFontWeights.h"

#if XO_ENGINE

#include <HalStorage.h>
#include <Logging.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <utility>
#include <vector>

#include "CrossPointSettings.h"

namespace xoWeights {
namespace {

constexpr const char* kFile = "/.crosspoint/xo-font-weights.txt";
constexpr const char* kBuiltIn = "(built-in)";
std::vector<std::pair<std::string, Weights>> gKept;
bool gRead = false;
std::mutex gMutex;  // the settings screen writes, the render task reads

bool valid(const Weights& w) {
  using S = CrossPointSettings;
  return w.text >= S::FONT_WEIGHT_MIN && w.text <= S::FONT_WEIGHT_MAX && w.bold >= S::BOLD_WEIGHT_MIN && w.bold <= S::BOLD_WEIGHT_MAX;
}

void read() {
  if (gRead) return;
  gRead = true;
  HalFile f = Storage.open(kFile, O_RDONLY);
  if (!f) {
    // Before 2026-12-30 all fonts had the same weights, in the settings.
    const Weights before{SETTINGS.fontWeight, SETTINGS.boldWeight};
    if (SETTINGS.sdFontFamilyName[0] != '\0' && valid(before)) gKept.push_back({SETTINGS.sdFontFamilyName, before});
    return;
  }
  std::string text(std::min<size_t>(f.fileSize(), 8192), 0);
  if (f.read(text.data(), text.size()) != static_cast<int>(text.size())) return;
  for (size_t at = 0; at < text.size();) {
    const size_t end = std::min(text.find('\n', at), text.size());
    const std::string line = text.substr(at, end - at);
    at = end + 1;
    const size_t is = line.rfind('=');
    const size_t comma = is == std::string::npos ? is : line.find(',', is);
    if (is == 0 || comma == std::string::npos) continue;
    const int a = atoi(line.c_str() + is + 1) / 10, b = atoi(line.c_str() + comma + 1) / 10;
    if (a < 0 || a > 255 || b < 0 || b > 255) continue;
    const Weights w{static_cast<uint8_t>(a), static_cast<uint8_t>(b)};
    if (valid(w)) gKept.push_back({line.substr(0, is), w});
  }
}

const std::string& keyOf(const std::string& family) {
  static const std::string builtIn = kBuiltIn;
  return family.empty() ? builtIn : family;
}

}  // namespace

Weights of(const std::string& family) {
  const std::lock_guard<std::mutex> guard(gMutex);
  read();
  for (const auto& [name, weights] : gKept) {
    if (name == keyOf(family)) return weights;
  }
  Weights start;
  if (family.rfind("Bitter", 0) == 0) start.text = 50;  // its regular is thin on this screen (Human)
  return start;
}

void set(const std::string& family, const Weights& weights, const bool save) {
  const std::lock_guard<std::mutex> guard(gMutex);
  read();
  const auto at = std::find_if(gKept.begin(), gKept.end(), [&](const auto& k) { return k.first == keyOf(family); });
  if (at != gKept.end()) at->second = weights;
  else gKept.push_back({keyOf(family), weights});
  if (!save) return;
  std::string text;
  for (const auto& [name, w] : gKept) text += name + "=" + std::to_string(w.text * 10) + "," + std::to_string(w.bold * 10) + "\n";
  Storage.ensureDirectoryExists("/.crosspoint");
  HalFile f = Storage.open(kFile, O_WRONLY | O_CREAT | O_TRUNC);
  if (!f || f.write(text.data(), text.size()) != text.size()) LOG_ERR("XO", "[FONT] %s cannot be written", kFile);
}

}  // namespace xoWeights

#endif  // XO_ENGINE
