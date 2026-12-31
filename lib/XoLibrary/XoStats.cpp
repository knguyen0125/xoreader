#include "XoStats.h"

#include <HalStorage.h>
#include <Memory.h>

#include <algorithm>
#include <cstring>
#include <functional>

#include "XoBooks.h"

namespace xolib {
namespace {

constexpr uint32_t kStart = 512;  // of the records
constexpr size_t kAtOnce = 32;    // one sector
constexpr uint32_t kMost = UINT32_MAX / 2;

struct Head {
  char magic[4];
  uint32_t seconds, sessions;
  uint16_t last[ReadingTotals::kLast];
  uint8_t looked;  // 1: for the times from before XOReader
  uint8_t zero[3];
  uint32_t oldFinished;
  uint8_t zero2[22];
  uint16_t sum;
};
static_assert(sizeof(Head) == 60);

struct Record {
  uint64_t hash;  // 0: a free place
  uint32_t time;  // seconds, and kLooked
  uint16_t gained;
  uint16_t sum;

  static constexpr uint32_t kLooked = 0x80000000u;  // for the time from before XOReader
  uint32_t seconds() const { return time & ~kLooked; }
  void setSeconds(const uint32_t s) { time = (time & kLooked) | (s & ~kLooked); }
};
static_assert(sizeof(Record) == 16);

template <typename T>
uint16_t sumOf(const T& value) {
  uint8_t bytes[offsetof(T, sum)];
  memcpy(bytes, &value, sizeof(bytes));
  uint32_t h = 2166136261u;
  for (const uint8_t b : bytes) h = (h ^ b) * 16777619u;
  return static_cast<uint16_t>(h ^ (h >> 16));
}
bool good(const Record& r) { return r.hash != 0 && r.sum == sumOf(r); }
bool good(const Head& h) { return memcmp(h.magic, "XOT1", 4) == 0 && h.sum == sumOf(h); }

uint32_t plus(const uint32_t a, const uint32_t b) { return a > kMost - std::min(b, kMost) ? kMost : a + b; }

bool pass(HalFile& file, const std::function<bool(uint32_t at, const Record&)>& visit, uint32_t* count) {
  const auto records = makeUniqueNoThrow<Record[]>(kAtOnce);
  if (!records) return false;
  const auto size = static_cast<uint32_t>(file.fileSize());
  *count = std::min<uint32_t>(size < kStart ? 0 : (size - kStart) / sizeof(Record), kMaxBooks);
  for (uint32_t i = 0; i < *count; i += kAtOnce) {
    const uint32_t n = std::min<uint32_t>(*count - i, kAtOnce);
    if (!file.seekSet(kStart + i * sizeof(Record)) ||
        file.read(records.get(), n * sizeof(Record)) != static_cast<int>(n * sizeof(Record))) {
      return false;
    }
    for (uint32_t k = 0; k < n; ++k) {
      if (!visit(i + k, records[k])) return true;
    }
  }
  return true;
}

// The totals, or the sums of the books when they are damaged.
Head headOf(HalFile& file) {
  Head head{};
  if (file.seekSet(0) && file.read(&head, sizeof(head)) == static_cast<int>(sizeof(head)) && good(head)) return head;
  head = {};
  memcpy(head.magic, "XOT1", 4);
  uint32_t count = 0;
  pass(file, [&](uint32_t, const Record& r) {
    if (good(r)) head.seconds = plus(head.seconds, r.seconds());
    return true;
  }, &count);
  return head;
}

bool writeHead(HalFile& file, Head head) {
  head.sum = sumOf(head);
  return file.seekSet(0) && file.write(reinterpret_cast<const uint8_t*>(&head), sizeof(head)) == sizeof(head);
}

bool writeRecord(HalFile& file, const uint32_t at, Record r) {
  r.sum = r.hash == 0 ? 0 : sumOf(r);
  return file.seekSet(kStart + at * sizeof(Record)) &&
         file.write(reinterpret_cast<const uint8_t*>(&r), sizeof(r)) == sizeof(r);
}

bool openForChange(HalFile& file) {
  if (Storage.exists(kStatsFile)) {
    file = Storage.open(kStatsFile, O_RDWR);
    if (!file) return false;  // the card has a fault: do not write over old times
    if (file.fileSize() >= kStart) return true;
    file.close();
  }
  Storage.mkdir("/.crosspoint");
  Storage.mkdir(kFolder);
  file = Storage.open(kStatsFile, O_RDWR | O_CREAT | O_TRUNC);
  if (!file) return false;
  uint8_t zeros[64] = {};
  for (uint32_t i = 0; i < kStart; i += sizeof(zeros)) {
    if (file.write(zeros, sizeof(zeros)) != sizeof(zeros)) {
      file.close();
      return false;
    }
  }
  return true;
}

// The place of a book, a free place, and the smallest one for a full file.
struct Places {
  int32_t at = -1, empty = -1, least = -1;
  uint32_t count = 0;
  Record old{}, leastRecord{};
};
bool look(HalFile& file, const uint64_t hash, Places& places) {
  return pass(file, [&](const uint32_t i, const Record& r) {
    const auto place = static_cast<int32_t>(i);
    if (!good(r)) {
      if (places.empty < 0) places.empty = place;
    } else if (r.hash == hash) {
      places.at = place, places.old = r;
      return false;
    } else if (places.least < 0 || r.seconds() < places.leastRecord.seconds()) {
      places.least = place, places.leastRecord = r;
    }
    return true;
  }, &places.count);
}
uint32_t placeFor(const Places& p) {
  if (p.at >= 0) return static_cast<uint32_t>(p.at);
  if (p.empty >= 0) return static_cast<uint32_t>(p.empty);
  if (p.count < kMaxBooks) return p.count;
  return static_cast<uint32_t>(p.least);
}

}  // namespace

int BookTime::minutesLeft(const int progress) const {
  // Five minutes and one hundredth of the book: less than this says nothing.
  if (seconds < 300 || gained < 100 || progress < 0 || progress > 10000) return -1;
  const uint64_t left = static_cast<uint64_t>(seconds) * static_cast<uint32_t>(10000 - progress) / gained / 60;
  return static_cast<int>(std::min<uint64_t>(left, 60000));
}

bool Stats::add(const uint64_t book, const uint32_t seconds, const uint16_t gained) {
  if (seconds == 0) return true;
  HalFile file;
  if (!openForChange(file)) return false;
  Head head = headOf(file);
  head.seconds = plus(head.seconds, seconds);
  if (seconds >= kSessionSeconds) {
    ++head.sessions;
    std::copy(head.last + 1, head.last + ReadingTotals::kLast, head.last);
    head.last[ReadingTotals::kLast - 1] = static_cast<uint16_t>(std::min<uint32_t>((seconds + 30) / 60, UINT16_MAX));
  }
  bool ok = writeHead(file, head);
  Places places;
  if (book != 0 && look(file, book, places)) {
    Record r = places.at >= 0 ? places.old : Record{book, 0, 0, 0};
    r.setSeconds(plus(r.seconds(), seconds));
    r.gained = static_cast<uint16_t>(std::min<uint32_t>(static_cast<uint32_t>(r.gained) + gained, UINT16_MAX));
    ok = writeRecord(file, placeFor(places), r) && ok;
  }
  return file.close() && ok;
}

ReadingTotals Stats::totals() {
  ReadingTotals totals;
  if (!Storage.exists(kStatsFile)) return totals;
  HalFile file = Storage.open(kStatsFile, O_RDONLY);
  if (!file) return totals;
  const Head head = headOf(file);
  file.close();
  totals.seconds = head.seconds;
  totals.sessions = head.sessions;
  totals.oldFinished = head.oldFinished;
  std::copy(std::begin(head.last), std::end(head.last), totals.last);
  return totals;
}

BookTime Stats::book(const uint64_t book) {
  BookTime time;
  if (book == 0 || !Storage.exists(kStatsFile)) return time;
  HalFile file = Storage.open(kStatsFile, O_RDONLY);
  if (!file) return time;
  Places places;
  if (look(file, book, places) && places.at >= 0) time = {places.old.seconds(), places.old.gained};
  file.close();
  return time;
}

bool Stats::wantsOldTotals() {
  if (!Storage.exists(kStatsFile)) return true;
  HalFile file = Storage.open(kStatsFile, O_RDONLY);
  if (!file) return false;
  const bool wants = headOf(file).looked == 0;
  file.close();
  return wants;
}

bool Stats::takeOldTotals(const uint32_t seconds, const uint32_t sessions, const uint32_t finished) {
  HalFile file;
  if (!openForChange(file)) return false;
  Head head = headOf(file);
  if (head.looked == 0) {
    head.looked = 1;
    head.seconds = plus(head.seconds, seconds);
    head.sessions = plus(head.sessions, sessions);
    head.oldFinished = plus(head.oldFinished, finished);
  }
  const bool ok = writeHead(file, head);
  return file.close() && ok;
}

bool Stats::oldBookIsOnShelf() {
  HalFile file;
  if (!openForChange(file)) return false;
  Head head = headOf(file);
  bool ok = true;
  if (head.oldFinished > 0) {
    --head.oldFinished;
    ok = writeHead(file, head);
  }
  return file.close() && ok;
}

bool Stats::wantsOldBook(const uint64_t book) {
  if (book == 0) return false;
  if (!Storage.exists(kStatsFile)) return true;
  HalFile file = Storage.open(kStatsFile, O_RDONLY);
  if (!file) return false;
  Places places;
  const bool read = look(file, book, places);
  file.close();
  return read && (places.at < 0 || (places.old.time & Record::kLooked) == 0);
}

bool Stats::takeOldBook(const uint64_t book, const uint32_t seconds, const uint16_t gained) {
  HalFile file;
  if (book == 0 || !openForChange(file)) return false;
  bool ok = true;
  Places places;
  if (!look(file, book, places)) {
    ok = false;
  } else if (Record r = places.at >= 0 ? places.old : Record{book, 0, 0, 0}; (r.time & Record::kLooked) == 0) {
    r.setSeconds(plus(r.seconds(), seconds));
    r.time |= Record::kLooked;
    r.gained = static_cast<uint16_t>(std::min<uint32_t>(static_cast<uint32_t>(r.gained) + gained, UINT16_MAX));
    ok = writeRecord(file, placeFor(places), r);
  }
  return file.close() && ok;
}

bool Stats::move(const uint64_t from, const uint64_t to) {
  if (from == 0 || to == 0 || from == to || !Storage.exists(kStatsFile)) return true;
  HalFile file = Storage.open(kStatsFile, O_RDWR);
  if (!file) return false;
  Places old, now;
  bool ok = look(file, from, old) && look(file, to, now);
  if (ok && old.at >= 0) {
    Record r = old.old;
    r.hash = to;
    if (now.at >= 0) {  // both were read
      r.setSeconds(plus(r.seconds(), now.old.seconds()));
      r.gained = static_cast<uint16_t>(std::min<uint32_t>(static_cast<uint32_t>(r.gained) + now.old.gained, UINT16_MAX));
      ok = writeRecord(file, static_cast<uint32_t>(now.at), {});
    }
    ok = writeRecord(file, static_cast<uint32_t>(old.at), r) && ok;
  }
  return file.close() && ok;
}

}  // namespace xolib
