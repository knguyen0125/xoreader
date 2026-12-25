// The update function must never offer CrossPoint, or anything that is not newer.
#include <ReleaseJsonParser.h>

#include <string>

#include "../../src/network/XoRelease.h"

static int bad = 0, cases = 0;
static void check(bool ok, const char* what) {
  ++cases;
  if (ok) return;
  ++bad;
  printf("   wrong: %s\n", what);
}

// As OtaUpdater::checkForUpdate: the name of the file is known when the tag is.
static bool offers(const std::string& json, size_t part, const char* current = xoRelease::kVersion) {
  ReleaseJsonParser p;
  p.setFirmwareAssetName("");
  bool named = false;
  for (size_t at = 0; at < json.size(); at += part) {
    const std::string chunk = json.substr(at, part);
    size_t i = 0;
    while (!named && i < chunk.size()) {
      p.feed(chunk.data() + i++, 1);
      if (p.foundTag()) {
        char name[48] = {};
        xoRelease::assetName(name, sizeof(name), p.getTagName(), "-x3-x4");
        p.setFirmwareAssetName(name);
        named = true;
      }
    }
    if (i < chunk.size()) p.feed(chunk.data() + i, chunk.size() - i);
  }
  return p.foundTag() && p.foundFirmware() && xoRelease::isNewer(p.getTagName(), current);
}

static std::string release(const std::string& tag, const std::string& file) {
  return "{\"url\":\"https://api.github.com/x\",\"tag_name\":\"" + tag + "\",\"name\":\"" + tag +
         "\",\"assets\":[{\"name\":\"LICENSE.txt\",\"size\":10,\"browser_download_url\":\"https://e/LICENSE.txt\"},{\"name\":\"" + file +
         "\",\"size\":6300000,\"browser_download_url\":\"https://e/" + file + "\"}],\"body\":\"text\"}";
}

int main() {
  using xoRelease::isNewer;
  check(std::string(xoRelease::kLatestUrl).find("crosspoint") == std::string::npos, "the address is CrossPoint's");
  unsigned v[3];
  check(xoRelease::parse(xoRelease::kVersion, v), "the own version is not a number");
  check(isNewer("0.1.1", "0.1.0") && isNewer("v0.1.1", "0.1.0") && isNewer("0.2.0", "0.1.9") && isNewer("1.0.0", "0.99.99") && isNewer("0.10.0", "0.9.0"), "a newer version");
  check(!isNewer("0.1.0", "0.1.0") && !isNewer("v0.1.0", "0.1.0") && !isNewer("0.0.9", "0.1.0") && !isNewer("0.9.0", "0.10.0"), "the same or an older version");
  for (const char* s : {"", "v", "1", "1.2", "1.2.", "1.2.3.4", "9.9.9-rc1", "9.9.9 ", " 9.9.9", "-9.9.9", "9.-9.9", "9..9", "latest", "vv9.9.9", "99999999999.0.0", "9.9.x"}) {
    check(!isNewer(s, "0.1.0"), s);
  }
  for (const size_t part : {size_t{1}, size_t{7}, size_t{4096}}) {
    check(offers(release("0.2.0", "xoreader-0.2.0-x3-x4.bin"), part, "0.1.0"), "a release of XOReader");
    check(offers(release("v0.2.0", "xoreader-v0.2.0-x3-x4.bin"), part, "0.1.0"), "a release of XOReader with v");
    check(!offers(release("9.9.9", "crosspoint-9.9.9-x3-x4.bin"), part, "0.1.0"), "a release of CrossPoint");
    check(!offers(release("9.9.9", "firmware.bin"), part, "0.1.0"), "a file with another name");
    check(!offers(release("9.9.9", "xoreader-9.9.9-m5paper.bin"), part, "0.1.0"), "a file for another device");
    check(!offers(release("0.1.0", "xoreader-0.1.0-x3-x4.bin"), part, "0.1.0"), "the version that runs");
    check(!offers("{\"message\":\"Not Found\",\"status\":\"404\"}", part), "no release");
    const std::string longTag(200, '9');
    check(!offers(release(longTag, "xoreader-" + longTag + "-x3-x4.bin"), part), "a very long tag");
  }
  printf("   updates: %d cases, %d wrong\n", cases, bad);
  return bad != 0;
}
