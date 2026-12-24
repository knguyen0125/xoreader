#include "XoReadDetails.h"

#include <FsHelpers.h>
#include <Logging.h>
#include <Print.h>
#include <ZipFile.h>

#include <cstdlib>
#include <cstring>

namespace xolib {
namespace {

// Gives the unzipped bytes to the reader, and stops the ZIP after <metadata>.
class Sink : public Print {
 public:
  explicit Sink(PackageReader& to) : to_(to) {}
  size_t write(const uint8_t b) override { return write(&b, 1); }
  size_t write(const uint8_t* bytes, const size_t n) override { return to_.feed(reinterpret_cast<const char*>(bytes), n) ? n : 0; }

 private:
  PackageReader& to_;
};

// full-path="..." of the first package file in META-INF/container.xml.
std::string packagePath(const char* xml) {
  const char* at = strstr(xml, "full-path");
  if (at == nullptr) return {};
  at += 9;
  while (*at == ' ' || *at == '=' || *at == '\n' || *at == '\r' || *at == '\t') ++at;
  const char quote = *at;
  if (quote != '"' && quote != '\'') return {};
  const char* end = strchr(++at, quote);
  if (end == nullptr || end - at > 500) return {};
  std::string path(at, end);
  for (size_t i; (i = path.find("&amp;")) != std::string::npos;) path.erase(i + 1, 4);
  return path;
}

}  // namespace

bool readEpubDetails(const std::string& path, BookDetails& out) {
  if (!FsHelpers::hasEpubExtension(path)) return false;
  ZipFile zip(path);
  if (!zip.open()) return false;
  std::string package;
  size_t size = 0;
  if (zip.getInflatedFileSize("META-INF/container.xml", &size) && size > 0 && size < 16 * 1024) {
    if (uint8_t* xml = zip.readFileToMemory("META-INF/container.xml", nullptr, true)) {
      package = packagePath(reinterpret_cast<const char*>(xml));
      free(xml);
    }
  }
  bool ok = false;
  if (!package.empty()) {
    PackageReader reader;
    Sink sink(reader);
    ok = zip.readFileToStream(package.c_str(), sink, 1024, true);
    if (ok) out = reader.details();
  }
  zip.close();
  if (!ok) LOG_DBG("XOLIB", "no details in %s", path.c_str());
  return ok;
}

}  // namespace xolib
