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

  size_t shown() const { return sessions < kLast ? sessions : kLast; }  // so many of `last` are real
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
  // The book has another path now.
  static bool move(uint64_t from, uint64_t to);
};

}  // namespace xolib
