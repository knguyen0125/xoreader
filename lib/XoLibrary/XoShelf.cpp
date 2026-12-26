#include "XoShelf.h"

#include <HalStorage.h>
#include <Memory.h>

#include <algorithm>
#include <cstring>
#include <memory>

#include "XoBooks.h"

namespace xolib {
namespace {

struct Record {
  uint64_t hash;  // 0: a free place
  uint32_t reserved;
  uint8_t percent, reserved2;
  uint16_t sum;
};
static_assert(sizeof(Record) == 16);
constexpr uint8_t kHeader[sizeof(Record)] = {'X', 'O', 'S', '1'};
constexpr size_t kAtOnce = 32;  // one sector

uint16_t sumOf(const Record& r) {
  uint8_t bytes[14];
  memcpy(bytes, &r, sizeof(bytes));
  uint32_t h = 2166136261u;
  for (const uint8_t b : bytes) h = (h ^ b) * 16777619u;
  return static_cast<uint16_t>(h ^ (h >> 16));
}
bool good(const Record& r) { return r.hash != 0 && r.sum == sumOf(r); }

bool openOld(HalFile& file, const int flags) {
  if (!Storage.exists(kShelfFile)) return false;
  file = Storage.open(kShelfFile, flags);
  uint8_t header[sizeof(kHeader)];
  if (file && !file.isDirectory() && file.read(header, sizeof(header)) == static_cast<int>(sizeof(header)) &&
      memcmp(header, kHeader, sizeof(header)) == 0) {
    return true;
  }
  if (file) file.close();
  return false;
}

// `visit`: false ends the pass. The number of whole records, or -1: the card does not read.
int pass(HalFile& file, const std::function<bool(uint32_t at, const Record&)>& visit) {
  const auto records = makeUniqueNoThrow<Record[]>(kAtOnce);
  if (!records) return -1;
  const auto size = static_cast<uint32_t>(file.fileSize());
  const uint32_t count = std::min<uint32_t>(size < sizeof(kHeader) ? 0 : (size - sizeof(kHeader)) / sizeof(Record), kMaxBooks);
  // The first part ends at the end of a sector.
  for (uint32_t i = 0; i < count;) {
    const uint32_t n = std::min<uint32_t>(count - i, kAtOnce - (i + 1) % kAtOnce);
    if (!file.seekSet((i + 1) * sizeof(Record)) || file.read(records.get(), n * sizeof(Record)) != static_cast<int>(n * sizeof(Record))) return -1;
    for (uint32_t k = 0; k < n; ++k) {
      if (!visit(i + k, records[k])) return static_cast<int>(count);
    }
    i += n;
  }
  return static_cast<int>(count);
}

bool write(HalFile& file, const uint32_t at, Record r) {
  r.sum = sumOf(r);
  return file.seekSet((at + 1) * sizeof(Record)) && file.write(reinterpret_cast<const uint8_t*>(&r), sizeof(r)) == sizeof(r);
}

ShelfMark markOf(const Record& r) {
  ShelfMark m;
  m.percent = r.percent <= 100 ? r.percent : ShelfMark::kUnknown;
  return m;
}

}  // namespace

void Shelf::find(const uint64_t* hashes, ShelfMark* marks, const size_t count, bool* known) {
  for (size_t i = 0; i < count; ++i) {
    marks[i] = {};
    if (known != nullptr) known[i] = false;
  }
  HalFile file;
  if (count == 0 || !openOld(file, O_RDONLY)) return;
  pass(file, [&](uint32_t, const Record& r) {
    if (!good(r)) return true;
    for (size_t i = 0; i < count; ++i) {
      if (hashes[i] != r.hash) continue;
      marks[i] = markOf(r);
      if (known != nullptr) known[i] = true;
    }
    return true;
  });
  file.close();
}

void Shelf::each(const std::function<void(uint64_t, const ShelfMark&)>& visit) {
  HalFile file;
  if (!openOld(file, O_RDONLY)) return;
  pass(file, [&](uint32_t, const Record& r) {
    if (good(r)) visit(r.hash, markOf(r));
    return true;
  });
  file.close();
}

bool Shelf::change(const uint64_t hash, const std::function<void(ShelfMark&)>& how) {
  if (hash == 0) return false;
  HalFile file;
  bool ok = true;
  if (!openOld(file, O_RDWR)) {  // none yet, or no shelf
    Storage.mkdir("/.crosspoint");
    Storage.mkdir(kFolder);
    file = Storage.open(kShelfFile, O_RDWR | O_CREAT | O_TRUNC);
    ok = file && file.write(kHeader, sizeof(kHeader)) == sizeof(kHeader);
    if (!ok) {
      if (file) file.close();
      return false;
    }
  }
  int at = -1, empty = -1;
  Record old{};
  const int count = pass(file, [&](const uint32_t i, const Record& r) {
    if (good(r) && r.hash == hash) return at = static_cast<int>(i), old = r, false;
    if (empty < 0 && !good(r)) empty = static_cast<int>(i);
    return true;
  });
  ok = count >= 0;
  if (ok) {
    ShelfMark mark = at >= 0 ? markOf(old) : ShelfMark{};
    how(mark);
    // The shelf is full: a book that nobody can choose well loses its mark.
    const uint32_t to = at >= 0                                   ? static_cast<uint32_t>(at)
                        : empty >= 0                              ? static_cast<uint32_t>(empty)
                        : static_cast<uint32_t>(count) < kMaxBooks ? static_cast<uint32_t>(count)
                                                                  : static_cast<uint32_t>(hash % kMaxBooks);
    if (at < 0 || !(mark == markOf(old))) ok = write(file, to, {hash, 0, mark.percent, 0, 0});
  }
  return file.close() && ok;
}

bool Shelf::forget(const uint64_t hash) {
  HalFile file;
  if (!openOld(file, O_RDWR)) return true;
  int at = -1;
  bool ok = pass(file, [&](const uint32_t i, const Record& r) { return !(good(r) && r.hash == hash) || (at = static_cast<int>(i), false); }) >= 0;
  if (ok && at >= 0) ok = write(file, static_cast<uint32_t>(at), {});
  return file.close() && ok;
}

bool Shelf::forgetProgress() {
  HalFile file;
  if (!openOld(file, O_RDWR)) return true;
  bool ok = true;
  // One at a time: a book is changed behind the place that the pass reads next.
  const int count = pass(file, [&](const uint32_t i, const Record& r) {
    if (good(r) && r.percent != ShelfMark::kUnknown) ok = write(file, i, {r.hash, 0, ShelfMark::kUnknown, 0, 0}) && ok;
    return ok;
  });
  return file.close() && ok && count >= 0;
}

}  // namespace xolib
