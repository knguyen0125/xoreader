#include "XoTextBook.h"

#if XO_ENGINE

#include <FsHelpers.h>
#include <HalStorage.h>
#include <Logging.h>
#include <Txt.h>

#include <cstdio>
#include <cstring>
#include <string_view>

#include "TxtToHtml.h"

namespace {

// Counts the bytes and their CRC-32 on the way to the file.
class ZipEntryWriter final : public Print {
 public:
  explicit ZipEntryWriter(HalFile& file) : file_(file) {}
  size_t write(uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t* data, size_t size) override {
    for (size_t i = 0; i < size; ++i) {
      crc_ ^= data[i];
      for (int k = 0; k < 8; ++k) crc_ = (crc_ >> 1) ^ (0xEDB88320u & (0u - (crc_ & 1u)));
    }
    size_ += size;
    return file_.write(data, size);
  }
  uint32_t crc() const { return ~crc_; }
  uint32_t size() const { return size_; }

 private:
  HalFile& file_;
  uint32_t crc_ = 0xFFFFFFFFu;
  uint32_t size_ = 0;
};

// An archive with files that are stored, not compressed. Their sizes are
// known after they are written: they follow the data (a data descriptor) and
// are in the directory at the end, which the engine reads.
class ZipWriter {
 public:
  explicit ZipWriter(HalFile& file) : file_(file) {}

  template <typename Write>
  void add(const char* name, Write write) {
    const uint32_t start = at_;
    std::string head;
    put32(&head, 0x04034b50);
    fields(&head, 0, 0);
    put16(&head, static_cast<uint16_t>(strlen(name)));
    put16(&head, 0);
    head += name;
    out(head);
    ZipEntryWriter entry(file_);
    ok_ = write(entry) && ok_;
    at_ += entry.size();
    std::string tail;
    put32(&tail, 0x08074b50);
    put32(&tail, entry.crc());
    put32(&tail, entry.size());
    put32(&tail, entry.size());
    out(tail);
    put32(&directory_, 0x02014b50);
    put16(&directory_, 20);
    fields(&directory_, entry.crc(), entry.size());
    put16(&directory_, static_cast<uint16_t>(strlen(name)));
    directory_.append(12, '\0');  // extra field, comment, disk, attributes
    put32(&directory_, start);
    directory_ += name;
    ++count_;
  }

  bool finish() {
    const uint32_t start = at_, size = static_cast<uint32_t>(directory_.size());
    put32(&directory_, 0x06054b50);
    put32(&directory_, 0);
    put16(&directory_, count_);
    put16(&directory_, count_);
    put32(&directory_, size);
    put32(&directory_, start);
    put16(&directory_, 0);
    out(directory_);
    return ok_;
  }

 private:
  static void put16(std::string* s, uint16_t v) {
    *s += static_cast<char>(v & 0xFF);
    *s += static_cast<char>(v >> 8);
  }
  static void put32(std::string* s, uint32_t v) {
    put16(s, static_cast<uint16_t>(v & 0xFFFF));
    put16(s, static_cast<uint16_t>(v >> 16));
  }
  // Version, flags (sizes after the data, UTF-8 names), method, time, date, CRC, sizes.
  static void fields(std::string* s, uint32_t crc, uint32_t size) {
    put16(s, 20);
    put16(s, 0x0808);
    put16(s, 0);
    put16(s, 0);
    put16(s, 0x21);
    put32(s, crc);
    put32(s, size);
    put32(s, size);
  }
  void out(const std::string& s) {
    ok_ = file_.write(reinterpret_cast<const uint8_t*>(s.data()), s.size()) == s.size() && ok_;
    at_ += static_cast<uint32_t>(s.size());
  }

  HalFile& file_;
  uint32_t at_ = 0;
  uint16_t count_ = 0;
  bool ok_ = true;
  std::string directory_;
};

bool writeText(Print& out, const std::string_view text) {
  return out.write(reinterpret_cast<const uint8_t*>(text.data()), text.size()) == text.size();
}

}  // namespace

std::string xoBookFile(const std::string& path, const std::string& cacheDir, const std::function<void()>& beforeBuild) {
  if (!Txt::isTxtOrMd(path)) return path;
  HalFile source;
  if (!Storage.openFileForRead("XO", path, source)) return "";
  const unsigned size = static_cast<unsigned>(source.size());
  source.close();
  // Another size or another version of the conversion: another name.
  unsigned version = 2166136261u;
  for (const char* p = TxtToHtml::cacheVersionTag(path); *p != 0; ++p) version = (version ^ static_cast<uint8_t>(*p)) * 16777619u;
  char name[48];
  snprintf(name, sizeof(name), "/text-%u-%08x.epub", size, version);
  const std::string book = cacheDir + name;
  if (Storage.exists(book.c_str())) return book;

  beforeBuild();
  // The pages of an older version of the text go too.
  Storage.removeDir(cacheDir.c_str());
  Storage.ensureDirectoryExists(cacheDir.c_str());
  const std::string part = cacheDir + "/text.part";
  HalFile file;
  if (!Storage.openFileForWrite("XO", part, file)) return "";
  std::string title;
  TxtToHtml::appendEscapedHtml(title, FsHelpers::getFileNameWithoutExtension(path));
  const uint32_t t0 = millis();
  ZipWriter zip(file);
  zip.add("mimetype", [](Print& out) { return writeText(out, "application/epub+zip"); });
  zip.add("META-INF/container.xml", [](Print& out) {
    return writeText(out,
                     "<?xml version=\"1.0\"?>\n<container version=\"1.0\" "
                     "xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\"><rootfiles><rootfile "
                     "full-path=\"content.opf\" media-type=\"application/oebps-package+xml\"/></rootfiles></container>");
  });
  zip.add("content.opf", [&](Print& out) {
    return writeText(out,
                     "<?xml version=\"1.0\"?>\n<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\">"
                     "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><dc:title>") &&
           writeText(out, title) &&
           writeText(out,
                     "</dc:title><dc:language>en</dc:language></metadata><manifest><item id=\"c\" "
                     "href=\"content.html\" media-type=\"application/xhtml+xml\"/></manifest><spine><itemref "
                     "idref=\"c\"/></spine></package>");
  });
  zip.add("content.html", [&](Print& out) { return Txt::streamTxtToHtml(path, out); });
  const bool ok = zip.finish();
  file.close();
  if (!ok || !Storage.rename(part.c_str(), book.c_str())) {
    LOG_ERR("XO", "cannot make a book from %s", path.c_str());
    Storage.remove(part.c_str());
    return "";
  }
  LOG_INF("XO", "text file: %u B, book made in %u ms", size, static_cast<unsigned>(millis() - t0));
  return book;
}

#endif  // XO_ENGINE
