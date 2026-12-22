#include "book_index.h"

#include <epub/PackageParsers.h>
#include <epub/XmlSax.h>

#include <algorithm>
#include <cstring>

namespace xo {

using freeink::book::Arena;
using freeink::book::BookSource;
using freeink::book::BookStatus;
using freeink::book::CacheStorage;
using freeink::book::ZipCatalog;
using freeink::book::ZipEntry;

namespace {

constexpr const char* kZipFile = "zip.bin";
constexpr const char* kBookFile = "book.bin";
constexpr uint32_t kVersion = 1;
constexpr uint32_t kStep = 64;  // files for each hash in memory: one read of 512 B
constexpr uint32_t kMaxName = 1024;
constexpr uint32_t kDirRecord = 46;

struct Pair {
  uint32_t hash, at;
};

struct ZipHeader {
  char magic[4];
  uint32_t version, fingerprint, count;
};

struct BookHeader {
  char magic[4];
  uint32_t version, fingerprint, zipSum, files, spine, css, textBytes;
};

uint32_t le16(const uint8_t* p) { return p[0] | static_cast<uint32_t>(p[1]) << 8; }
uint32_t le32(const uint8_t* p) { return le16(p) | le16(p + 2) << 16; }

uint32_t fnv(const void* data, size_t n, uint32_t h = 2166136261u) {
  const auto* p = static_cast<const uint8_t*>(data);
  for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 16777619u;
  return h;
}

uint32_t steps(uint32_t files) { return (files + kStep - 1) / kStep; }

// The book file's size and its last bytes: the end of the ZIP directory, with
// the sizes and checksums of its last files.
bool fingerprintOf(BookSource& source, uint32_t* out) {
  uint8_t tail[1024];
  const uint64_t size = source.size();
  const auto n = static_cast<uint32_t>(std::min<uint64_t>(size, sizeof(tail)));
  if (n == 0 || source.readAt(size - n, tail, n) != static_cast<int32_t>(n)) return false;
  *out = fnv(tail, n) ^ static_cast<uint32_t>(size);
  return true;
}

// Reads the ZIP directory from its start to its end.
class DirReader {
 public:
  DirReader(BookSource& source, uint32_t at, uint8_t* buf, uint32_t cap) : source_(source), at_(at), buf_(buf), cap_(cap) {}
  uint32_t at() const { return at_ + pos_; }
  // The next n bytes (n <= the buffer's size), or nullptr.
  const uint8_t* next(uint32_t n) {
    if (pos_ + n > have_) {
      at_ += pos_;
      pos_ = 0;
      const int32_t got = source_.readAt(at_, buf_, cap_);
      have_ = got > 0 ? static_cast<uint32_t>(got) : 0;
      if (n > have_) return nullptr;
    }
    const uint8_t* p = buf_ + pos_;
    pos_ += n;
    return p;
  }
  void skip(uint32_t n) {
    if (pos_ + n <= have_) {
      pos_ += n;
    } else {
      at_ += pos_ + n;
      pos_ = have_ = 0;
    }
  }

 private:
  BookSource& source_;
  uint32_t at_;  // of the buffer's first byte
  uint8_t* buf_;
  uint32_t cap_, pos_ = 0, have_ = 0;
};

}  // namespace

void BookIndex::close() {
  block_.release();
  spine_ = css_ = steps_ = nullptr;
  spineCount_ = cssCount_ = fileCount_ = 0;
  title_ = author_ = language_ = "";
  for (Slot& s : slots_) {
    s.entry = ZipEntry{};
    std::string().swap(s.name);
  }
}

BookStatus BookIndex::open(BookSource& source, CacheStorage& store, Arena& scratch, bool (*fits)(size_t)) {
  close();
  source_ = &source;
  store_ = &store;
  uint32_t fingerprint = 0;
  if (!fingerprintOf(source, &fingerprint)) return BookStatus::IoError;
  fingerprint_ = fingerprint;
  BookStatus status = load(fingerprint, fits);
  if (status != BookStatus::Stale) return status;
  const size_t mark = scratch.mark();
  status = build(fingerprint, scratch, fits);
  scratch.release(mark);
  close();
  return status == BookStatus::Ok ? load(fingerprint, fits) : status;
}

// Stale: there is no index, or it is not of this book, or it is damaged.
BookStatus BookIndex::load(uint32_t fingerprint, bool (*fits)(size_t)) {
  ZipHeader z;
  BookHeader b;
  // fileSize after readAt: the storage then has the file open.
  if (store_->readAt(kZipFile, 0, &z, sizeof(z)) != static_cast<int32_t>(sizeof(z)) || memcmp(z.magic, "XOZI", 4) != 0 ||
      z.version != kVersion || z.fingerprint != fingerprint || z.count > 0xFFFF ||
      store_->fileSize(kZipFile) != static_cast<int64_t>(sizeof(z) + z.count * sizeof(Pair) + steps(z.count) * 4)) {
    return BookStatus::Stale;
  }
  uint32_t zipSum = 0;
  if (!zipChecked_ && !sumOfZip(z.count, &zipSum)) return BookStatus::Stale;
  if (store_->readAt(kBookFile, 0, &b, sizeof(b)) != static_cast<int32_t>(sizeof(b)) || memcmp(b.magic, "XOBI", 4) != 0 ||
      b.version != kVersion || b.fingerprint != fingerprint || b.files != z.count || (!zipChecked_ && b.zipSum != zipSum) || b.spine > 0xFFFF || b.css > 0xFFFF ||
      b.textBytes < 3 || b.textBytes > 4096) {
    return BookStatus::Stale;
  }
  const uint32_t bytes = (b.spine + b.css + steps(b.files)) * 4 + b.textBytes;
  if (store_->fileSize(kBookFile) != static_cast<int64_t>(sizeof(b) + bytes + 4)) return BookStatus::Stale;
  if ((fits != nullptr && !fits(bytes + 4)) || !block_.allocate(bytes + 4)) return BookStatus::OutOfMemory;
  uint8_t* data = block_.data();
  uint32_t sum = 0;
  if (store_->readAt(kBookFile, sizeof(b), data, bytes + 4) == static_cast<int32_t>(bytes + 4)) memcpy(&sum, data + bytes, 4);
  if (sum != fnv(data, bytes, fnv(&b, sizeof(b))) || data[bytes - 1] != 0) {
    block_.release();
    return BookStatus::Stale;
  }
  zipChecked_ = true;
  spineCount_ = b.spine;
  cssCount_ = b.css;
  fileCount_ = b.files;
  spine_ = reinterpret_cast<const uint32_t*>(data);
  css_ = spine_ + b.spine;
  steps_ = css_ + b.css;
  title_ = reinterpret_cast<const char*>(steps_ + steps(b.files));
  const char* end = reinterpret_cast<const char*>(data) + bytes - 1;  // the last NUL
  author_ = std::min(title_ + strlen(title_) + 1, end);
  language_ = std::min(author_ + strlen(author_) + 1, end);
  return BookStatus::Ok;
}

bool BookIndex::sumOfZip(uint32_t count, uint32_t* sum) const {
  uint8_t buf[512];
  uint32_t h = 2166136261u;
  const auto size = static_cast<uint32_t>(sizeof(ZipHeader) + count * sizeof(Pair) + steps(count) * 4);
  for (uint32_t at = 0; at < size;) {
    const uint32_t n = std::min<uint32_t>(sizeof(buf), size - at);
    if (store_->readAt(kZipFile, at, buf, n) != static_cast<int32_t>(n)) return false;
    h = fnv(buf, n, h);
    at += n;
  }
  *sum = h;
  return true;
}

// zip.bin. Files whose hashes do not fit in `scratch` together are sorted in
// parts: one pass over the ZIP directory for each part.
BookStatus BookIndex::buildZip(uint32_t fingerprint, Arena& scratch) {
  uint32_t dirAt = 0, dirSize = 0;
  uint16_t count = 0;
  const BookStatus located = locateCentralDirectory(*source_, &dirAt, &dirSize, &count);
  if (located != BookStatus::Ok) return located;
  const size_t mark = scratch.mark();
  constexpr uint32_t kBuf = 2048;
  auto* buf = static_cast<uint8_t*>(scratch.alloc(kBuf, 4));
  auto* firsts = scratch.allocArray<uint32_t>(steps(count) + 1);
  uint32_t cap = count;
#if !defined(ARDUINO)
  if (const char* most = getenv("XO_INDEX_FILES")) cap = std::min<uint32_t>(cap, static_cast<uint32_t>(atoi(most)));  // test
#endif
  Pair* pairs = nullptr;
  while (buf != nullptr && firsts != nullptr && cap > 0 && (pairs = scratch.allocArray<Pair>(cap)) == nullptr) cap = cap * 3 / 4;
  BookStatus status = BookStatus::Ok;
  if (count > 0 && pairs == nullptr) status = BookStatus::OutOfMemory;
  uint32_t parts = cap == count ? 1 : count / (cap / 2 + 1) + 1;
  for (bool again = true; again && status == BookStatus::Ok;) {
    again = false;
    if (!store_->beginWrite(kZipFile)) {
      status = BookStatus::IoError;
      break;
    }
    const ZipHeader h{{'X', 'O', 'Z', 'I'}, kVersion, fingerprint, count};
    bool ok = store_->write(&h, sizeof(h));
    uint32_t written = 0;
    for (uint32_t part = 0; part < parts && status == BookStatus::Ok && !again; ++part) {
      DirReader dir(*source_, dirAt, buf, kBuf);
      uint32_t used = 0;
      for (uint32_t i = 0; i < count; ++i) {
        const uint32_t at = dir.at();
        const uint8_t* r = dir.next(kDirRecord);
        if (r == nullptr) {
          status = BookStatus::Truncated;
          break;
        }
        if (le32(r) != 0x02014b50) {
          status = BookStatus::NotZip;
          break;
        }
        const uint32_t nameLen = le16(r + 28), rest = le16(r + 30) + le16(r + 32);
        const uint8_t* name = nameLen > 0 && nameLen <= kMaxName ? dir.next(nameLen) : nullptr;
        if (name == nullptr) {
          status = nameLen > 0 && nameLen <= kMaxName ? BookStatus::Truncated : BookStatus::Unsupported;
          break;
        }
        const uint32_t hash = fnv(name, nameLen);  // as ZipCatalog::hashPath
        dir.skip(rest);
        if (static_cast<uint32_t>(static_cast<uint64_t>(hash) * parts >> 32) != part) continue;
        if (used == cap) {
          again = true;
          break;
        }
        pairs[used++] = {hash, at};
      }
      if (status != BookStatus::Ok || again) break;
      std::sort(pairs, pairs + used, [](const Pair& a, const Pair& b) { return a.hash != b.hash ? a.hash < b.hash : a.at < b.at; });
      for (uint32_t i = 0; i < used; ++i, ++written) {
        if (written % kStep == 0) firsts[written / kStep] = pairs[i].hash;
      }
      ok = ok && (used == 0 || store_->write(pairs, used * sizeof(Pair)));
    }
    if (status == BookStatus::Ok && !again) ok = ok && (count == 0 || store_->write(firsts, steps(count) * 4));
    ok = store_->endWrite() && ok;
    if (!ok && status == BookStatus::Ok && !again) status = BookStatus::IoError;
    if (again) {
      parts *= 2;
      if (parts > 4096) status = BookStatus::OutOfMemory;
    }
  }
  if (status != BookStatus::Ok) store_->remove(kZipFile);
  scratch.release(mark);
  fileCount_ = count;
  return status;
}

BookStatus BookIndex::build(uint32_t fingerprint, Arena& scratch, bool (*fits)(size_t)) {
  BookStatus status = buildZip(fingerprint, scratch);
  if (status != BookStatus::Ok) return status;
  const uint32_t stepBytes = steps(fileCount_) * 4;
  MemBlock firsts;  // lookups work from here on
  if (!firsts.allocate(stepBytes + 4)) return BookStatus::OutOfMemory;
  if (stepBytes > 0 && store_->readAt(kZipFile, sizeof(ZipHeader) + fileCount_ * sizeof(Pair), firsts.data(), stepBytes) !=
                           static_cast<int32_t>(stepBytes)) {
    return BookStatus::IoError;
  }
  steps_ = reinterpret_cast<const uint32_t*>(firsts.data());

  MemBlock block;
  Arena arena;
  freeink::book::ReadingOrder order;
  status = BookStatus::OutOfMemory;
  for (size_t size = 8 * 1024; status == BookStatus::OutOfMemory && size <= 512 * 1024; size *= 2) {
    if ((fits != nullptr && !fits(size)) || !block.allocate(size)) return BookStatus::OutOfMemory;
    arena.init(block.data(), block.size());
    order = freeink::book::ReadingOrder{};
    const size_t mark = scratch.mark();
    status = freeink::book::readReadingOrder(*source_, *this, arena, scratch, &order);
    scratch.release(mark);
    // The rest of the book is not the reason when `scratch` is too small.
    if (status == BookStatus::OutOfMemory && arena.failedAllocSize() == 0) return status;
  }
  if (status != BookStatus::Ok) return status;

  const char* texts[3] = {order.metadata.title, order.metadata.author, order.metadata.language};
  uint32_t zipSum = 0;
  if (!sumOfZip(fileCount_, &zipSum)) return BookStatus::IoError;
  BookHeader h{{'X', 'O', 'B', 'I'}, kVersion, fingerprint, zipSum, fileCount_, static_cast<uint32_t>(order.spineCount),
               static_cast<uint32_t>(order.cssCount), 0};
  for (const char* t : texts) h.textBytes += static_cast<uint32_t>(strlen(t)) + 1;
  if (!store_->beginWrite(kBookFile)) return BookStatus::IoError;
  bool ok = true;
  uint32_t sum = 2166136261u;
  const auto put = [&](const void* p, size_t n) {
    ok = ok && (n == 0 || store_->write(p, static_cast<uint32_t>(n)));
    sum = fnv(p, n, sum);
  };
  put(&h, sizeof(h));
  put(order.spine, order.spineCount * 4);
  put(order.css, order.cssCount * 4);
  put(steps_, stepBytes);
  for (const char* t : texts) put(t, strlen(t) + 1);
  const uint32_t check = sum;
  ok = ok && store_->write(&check, 4);
  ok = store_->endWrite() && ok;
  if (!ok) store_->remove(kBookFile);
  return ok ? BookStatus::Ok : BookStatus::IoError;
}

int BookIndex::spineIndexOf(const char* path) const {
  const uint32_t hash = hashPath(path);
  for (uint32_t i = 0; i < spineCount_; ++i) {
    if (spine_[i] == hash) return static_cast<int>(i);
  }
  return -1;
}

// The next open makes the index again.
void BookIndex::broken() const { store_->remove(kBookFile); }

const ZipEntry* BookIndex::lookup(uint32_t hash, const char* path) const {
  if (steps_ == nullptr) return nullptr;
  for (const Slot& s : slots_) {
    if (s.entry.name != nullptr && s.entry.nameHash == hash && (path == nullptr || s.name == path)) return &s.entry;
  }
  const uint32_t* end = steps_ + steps(fileCount_);
  const uint32_t* step = std::lower_bound(steps_, end, hash);  // the first one >= hash
  uint32_t i = step == steps_ ? 0 : static_cast<uint32_t>(step - steps_ - 1) * kStep;
  Pair pairs[kStep];
  while (i < fileCount_) {
    const uint32_t n = std::min(kStep, fileCount_ - i);
    if (store_->readAt(kZipFile, sizeof(ZipHeader) + i * sizeof(Pair), pairs, n * sizeof(Pair)) !=
        static_cast<int32_t>(n * sizeof(Pair))) {
      return nullptr;
    }
    for (uint32_t k = 0; k < n; ++k) {
      if (pairs[k].hash < hash) continue;
      if (pairs[k].hash > hash) return nullptr;
      uint8_t r[kDirRecord];
      if (source_->readAt(pairs[k].at, r, sizeof(r)) != static_cast<int32_t>(sizeof(r))) return nullptr;
      const uint32_t nameLen = le16(r + 28);
      if (le32(r) != 0x02014b50 || nameLen == 0 || nameLen > kMaxName) {
        broken();
        return nullptr;
      }
      Slot& s = slots_[nextSlot_];
      s.entry = ZipEntry{};
      s.name.resize(nameLen);
      if (source_->readAt(pairs[k].at + kDirRecord, &s.name[0], nameLen) != static_cast<int32_t>(nameLen)) return nullptr;
      if (fnv(s.name.data(), nameLen) != hash) {
        broken();
        return nullptr;
      }
      if (path != nullptr && s.name != path) continue;  // two names with the same hash
      s.entry.name = s.name.c_str();
      s.entry.nameHash = hash;
      s.entry.method = static_cast<uint16_t>(le16(r + 10));
      s.entry.compressedSize = le32(r + 20);
      s.entry.uncompressedSize = le32(r + 24);
      s.entry.localHeaderOffset = le32(r + 42);
      nextSlot_ = (nextSlot_ + 1) % kSlots;
      return &s.entry;
    }
    i += n;
  }
  return nullptr;
}

}  // namespace xo
