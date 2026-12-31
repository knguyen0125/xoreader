#pragma once

// stats.bin: how long the reader read. No dates: the X4 has no clock.
//
//   totals   60 bytes, in the first sector: magic, seconds, sessions, the minutes
//            of the last sessions, sum
//   records  16 bytes for each book from byte 512: path hash u64, seconds u32,
//            progress in this time u16 (1/100 %), sum u16
//
// Each part lies in one sector and changes in its place, as in shelf.bin. No
// program can make the file again. When only the totals are damaged, the seconds
// come from the books.
//
// A card that was used with CrossInk has its times already (XoCrossInk.h). They are
// taken over once: the sums at the first look, a book when it shows or is read.

#include <cstddef>
#include <cstdint>

namespace xolib {

constexpr const char* kStatsFile = "/.crosspoint/xo/stats.bin";

struct BookTime {
  uint32_t seconds = 0;
  uint16_t gained = 0;  // of the book in this time, 1/100 %

  // How long the rest takes at the same speed, or -1: too little was read to say it.
  int minutesLeft(int progress) const;
};

struct ReadingTotals {
  static constexpr size_t kLast = 7;
  uint32_t seconds = 0;
  uint32_t sessions = 0;
  uint16_t last[kLast] = {};  // minutes, the newest one at the end
  uint32_t oldFinished = 0;   // books that were finished before XOReader, and are not on its shelf

  // So many of `last` are real. The sessions of CrossInk count too, but it has no list of
  // their minutes: zeros at the start. A session here has at least one minute.
  size_t shown() const {
    size_t first = 0;
    while (first < kLast && last[first] == 0) ++first;
    return kLast - first;
  }
  uint32_t averageMinutes() const { return sessions == 0 ? 0 : (seconds / sessions + 30) / 60; }
};

class Stats {
 public:
  // Shorter times count for the sums, but they are no session.
  static constexpr uint32_t kSessionSeconds = 60;

  // After each time of reading. False: the card does not write.
  static bool add(uint64_t book, uint32_t seconds, uint16_t gained);
  static ReadingTotals totals();
  static BookTime book(uint64_t book);
  // The times from before XOReader. `wants`: nobody looked for them yet. `take` ends
  // that, also with 0. The seconds of a book are in the sums already.
  static bool wantsOldTotals();
  static bool takeOldTotals(uint32_t seconds, uint32_t sessions, uint32_t finished);
  static bool wantsOldBook(uint64_t book);
  static bool takeOldBook(uint64_t book, uint32_t seconds, uint16_t gained);
  static bool oldBookIsOnShelf();  // one of `oldFinished` has a mark of XOReader now
  // The book has another path now.
  static bool move(uint64_t from, uint64_t to);
};

}  // namespace xolib
