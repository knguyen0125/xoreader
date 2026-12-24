#include "XoBooks.h"

#include <Arduino.h>
#include <BufferedFile.h>
#include <LibraryFormat.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cstring>

#include "XoCorrections.h"

namespace xolib {
namespace {

constexpr char kMagic[4] = {'X', 'O', 'B', '1'};
constexpr uint16_t kVersion = 1;
constexpr const char* kNewFile = "/.crosspoint/xo/books.new";
constexpr uint8_t kCorrected = 1, kFromFile = 2;
constexpr uint32_t kMaxRecord = 2 * (3 * 256 + 5 + kMaxAuthors * 512) + 32;

struct Header {
  char magic[4];
  uint16_t version, count;
  uint32_t tableAt, fileSize, stamp;
  uint32_t reserved[3];
};
static_assert(sizeof(Header) == 32);

template <typename T>
void put(std::string& to, const T value) {
  to.append(reinterpret_cast<const char*>(&value), sizeof(T));
}
void put(std::string& to, const std::string& text) {
  const std::string s = shortened(text, 255);
  put(to, static_cast<uint8_t>(s.size()));
  to += s;
}
void put(std::string& to, const BookDetails& d) {
  put(to, d.title);
  put(to, d.series);
  put(to, d.language);
  put(to, d.number);
  const size_t n = std::min(d.authors.size(), kMaxAuthors);
  put(to, static_cast<uint8_t>(n));
  for (size_t i = 0; i < n; ++i) {
    put(to, d.authors[i].name);
    put(to, d.authors[i].sortName);
  }
}

struct In {
  const char* at;
  const char* end;
  bool ok = true;
  template <typename T>
  T value() {
    T v{};
    if (end - at < static_cast<ptrdiff_t>(sizeof(T))) ok = false;
    if (ok) memcpy(&v, at, sizeof(T)), at += sizeof(T);
    return v;
  }
  void text(std::string& to) {
    const auto n = value<uint8_t>();
    if (end - at < n) ok = false;
    if (!ok) return to.clear();
    to.assign(at, n);
    at += n;
  }
  void details(BookDetails& d) {
    text(d.title);
    text(d.series);
    text(d.language);
    d.number = value<int32_t>();
    const auto n = value<uint8_t>();
    if (n > kMaxAuthors) ok = false;
    d.authors.resize(ok ? n : 0);
    for (auto& p : d.authors) text(p.name), text(p.sortName);
  }
};

uint32_t hash32(const char* p, const size_t n, uint32_t h) {
  for (size_t i = 0; i < n; ++i) h = (h ^ static_cast<uint8_t>(p[i])) * 16777619u;
  return h;
}

}  // namespace

bool WindowFile::open(const char* path) {
  close();
  file_ = Storage.open(path);
  if (!file_ || file_.isDirectory() || !addBlock()) {
    close();
    return false;
  }
  size_ = static_cast<uint32_t>(file_.fileSize());
  addBlock();  // a table and a record in turn
  return true;
}

void WindowFile::close() {
  if (file_) file_.close();
  file_ = HalFile();
  for (Block& b : blocks_) b = Block();
  count_ = last_ = 0;
  size_ = clock_ = 0;
}

bool WindowFile::addBlock() {
  if (count_ == kMaxBlocks) return false;
  blocks_[count_].bytes = makeUniqueNoThrow<uint8_t[]>(kBlock);
  if (!blocks_[count_].bytes) return false;
  ++count_;
  return true;
}

void WindowFile::keepMore(const uint32_t left) {
  while (static_cast<uint32_t>(count_) * kBlock < size_ && ESP.getFreeHeap() > left + kBlock && addBlock()) {
  }
}

bool WindowFile::read(uint32_t at, void* to, uint32_t count) {
  auto* out = static_cast<uint8_t*>(to);
  if (!file_ || at > size_ || count > size_ - at) return false;
  while (count > 0) {
    const uint32_t number = at / kBlock, from = number * kBlock;
    if (blocks_[last_].number != number) {
      int found = -1, oldest = 0;
      for (int i = 0; i < count_; ++i) {
        if (blocks_[i].number == number) found = i;
        if (blocks_[i].used < blocks_[oldest].used) oldest = i;
      }
      last_ = found >= 0 ? found : oldest;
      Block& b = blocks_[last_];
      if (found < 0) {
        const uint32_t want = std::min(kBlock, size_ - from);
        b.number = UINT32_MAX;
        if (!file_.seekSet(from) || file_.read(b.bytes.get(), want) != static_cast<int>(want)) return false;
        b.number = number;
      }
      b.used = ++clock_;
    }
    const uint32_t n = std::min(count, from + kBlock - at);
    memcpy(out, blocks_[last_].bytes.get() + (at - from), n);
    out += n, at += n, count -= n;
  }
  return true;
}

bool BooksFile::open(const char* path) {
  Header h{};
  const bool ok = file_.open(path) && file_.read(0, &h, sizeof(h)) && memcmp(h.magic, kMagic, 4) == 0 && h.version == kVersion &&
                  h.count <= kMaxBooks && h.fileSize == file_.size() && h.tableAt >= sizeof(h) && h.tableAt <= h.fileSize &&
                  h.fileSize - h.tableAt == h.count * 4u;
  if (!ok) {
    file_.close();
    count_ = 0;
    return false;
  }
  count_ = h.count;
  stamp_ = h.stamp;
  tableAt_ = h.tableAt;
  return true;
}

bool BooksFile::read(const uint16_t book, BookEntry& out) {
  uint32_t at = 0;
  uint16_t length = 0;
  if (book >= count_ || !file_.read(tableAt_ + book * 4u, &at, 4) || at < sizeof(Header) || at + 2 > tableAt_ ||
      !file_.read(at, &length, 2) || length > kMaxRecord || at + 2 + length > tableAt_) {
    return false;
  }
  bytes_.resize(length);
  if (!file_.read(at + 2, bytes_.data(), length)) return false;
  In in{bytes_.data(), bytes_.data() + length};
  out.pathHash = in.value<uint64_t>();
  out.size = in.value<uint32_t>();
  out.time = in.value<uint32_t>();
  const auto flags = in.value<uint8_t>();
  out.corrected = (flags & kCorrected) != 0;
  out.fromFile = (flags & kFromFile) != 0;
  in.details(out.inBook);
  if (out.corrected) in.details(out.shown);
  else out.shown = out.inBook;
  return in.ok;
}

bool buildBooks(BooksBuild& build) {
  build.read = build.reused = 0;
  const uint16_t count = std::min(build.count, kMaxBooks);
  Storage.mkdir("/.crosspoint");
  Storage.mkdir(kFolder);

  // The books that are known: by a part of their path hash.
  struct Known {
    uint32_t hash;
    uint16_t book;
  };
  BooksFile old;
  std::unique_ptr<Known[]> known;
  uint16_t knownCount = 0;
  BookEntry entry;
  // A loss of power after the old file went away: the new one was complete.
  if (old.open() || old.open(kNewFile)) {
    known = makeUniqueNoThrow<Known[]>(old.count() + 1u);
    for (uint16_t i = 0; known && i < old.count(); ++i) {
      if (!old.read(i, entry)) break;
      known[knownCount++] = {static_cast<uint32_t>(entry.pathHash), i};
      if (i % 32 == 31) delay(1);
    }
    if (known) std::sort(known.get(), known.get() + knownCount, [](const Known& a, const Known& b) { return a.hash < b.hash; });
  }
  const auto reuse = [&](const BookSource& s, const uint64_t hash) {
    if (s.time == 0) return false;
    const Known* end = known.get() + knownCount;
    const Known* k = std::lower_bound(static_cast<const Known*>(known.get()), end, static_cast<uint32_t>(hash), [](const Known& a, const uint32_t h) { return a.hash < h; });
    for (; known && k != end && k->hash == static_cast<uint32_t>(hash); ++k) {
      if (old.read(k->book, entry) && entry.pathHash == hash && entry.size == s.size && entry.time == s.time && entry.fromFile) return true;
    }
    return false;
  };

  // The old file can be the "new" one of an interrupted build: another name then.
  const char* target = "/.crosspoint/xo/books.tmp";
  Storage.remove(target);
  HalFile file;
  if (!Storage.openFileForWrite("XOLIB", target, file)) return false;
  auto table = makeUniqueNoThrow<uint32_t[]>(count + 1u);
  bool ok = table != nullptr;
  Header h{};
  memcpy(h.magic, kMagic, 4);
  h.version = kVersion;
  h.count = count;
  h.stamp = 2166136261u;
  {
    serialization::BufferedFileWriter out(file, 4096);
    out.write(&h, sizeof(h));
    std::string record;
    BookSource source;
    for (uint16_t i = 0; ok && i < count; ++i) {
      source = {};
      if (!build.source(i, source)) {
        ok = false;
        break;
      }
      const uint64_t hash = library::clixPathHash(source.path.data(), source.path.size());
      if (reuse(source, hash)) {
        ++build.reused;
      } else {
        entry = {};
        entry.fromFile = build.readDetails && build.readDetails(source.path, entry.inBook);
        if (entry.fromFile) ++build.read;
        else entry.inBook = {};
      }
      if (entry.inBook.title.empty()) entry.inBook.title = shortened(source.title, kMaxText);
      if (entry.inBook.authors.empty() && !source.author.empty()) entry.inBook.authors.push_back({shortened(source.author, kMaxText), {}});
      entry.shown = entry.inBook;
      entry.corrected = build.corrections != nullptr && build.corrections->apply(source.path, source.size, entry.fromFile, entry.shown);

      record.clear();
      put(record, hash);
      put(record, source.size);
      put(record, source.time);
      put(record, static_cast<uint8_t>((entry.corrected ? kCorrected : 0) | (entry.fromFile ? kFromFile : 0)));
      put(record, entry.inBook);
      if (entry.corrected) put(record, entry.shown);
      table[i] = static_cast<uint32_t>(out.position());
      const auto length = static_cast<uint16_t>(record.size());
      out.write(&length, 2);
      out.write(record.data(), record.size());
      h.stamp = hash32(record.data(), record.size(), h.stamp);
      if (build.progress) build.progress(i + 1);
      if (i % 8 == 7) delay(1);
    }
    h.tableAt = static_cast<uint32_t>(out.position());
    if (ok && count > 0) out.write(table.get(), count * 4u);
    h.fileSize = static_cast<uint32_t>(out.position());
    ok = out.flush() && ok;
  }
  ok = ok && file.seekSet(0) && file.write(reinterpret_cast<const uint8_t*>(&h), sizeof(h)) == sizeof(h);
  ok = file.close() && ok;
  old.close();
  if (!ok) {
    LOG_ERR("XOLIB", "books.bin cannot be written");
    Storage.remove(target);
    return false;
  }
  Storage.remove(kNewFile);
  if (!Storage.rename(target, kNewFile)) return false;
  Storage.remove(kBooksFile);
  return Storage.rename(kNewFile, kBooksFile);
}

}  // namespace xolib
