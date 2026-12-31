// stats.bin (lib/XoLibrary/XoStats.h): random times against sums in memory, the
// limit of books, damaged files, and a card that fails at any access.
#include <algorithm>
#include <cstdio>
#include <map>
#include <random>
#include <string>
#include <vector>

#include "HalStorage.h"
#include "XoBooks.h"
#include "XoStats.h"

using namespace xolib;
static int faults = 0;
static void fault(const std::string& what) {
  if (++faults <= 12) printf("   %s\n", what.c_str());
}
static std::vector<uint8_t>& bytes() { return fake::files.at(kStatsFile)->bytes; }

struct Want {
  uint32_t seconds = 0, sessions = 0;
  std::vector<uint16_t> last;
  std::map<uint64_t, BookTime> books;
  void add(const uint64_t book, const uint32_t s, const uint16_t g) {
    if (s == 0) return;
    seconds += s;
    if (s >= Stats::kSessionSeconds) ++sessions, last.push_back(static_cast<uint16_t>((s + 30) / 60));
    if (book == 0) return;
    books[book].seconds += s;
    books[book].gained = static_cast<uint16_t>(std::min<uint32_t>(books[book].gained + g, 65535));
  }
};
static void check(const Want& want, const char* when) {
  const auto t = Stats::totals();
  if (t.seconds != want.seconds || t.sessions != want.sessions) fault(std::string(when) + ": other totals");
  const size_t n = std::min(want.last.size(), ReadingTotals::kLast);
  if (t.shown() != n) fault(std::string(when) + ": other number of sessions");
  for (size_t i = 0; i < n; ++i) {
    if (t.last[ReadingTotals::kLast - 1 - i] != want.last[want.last.size() - 1 - i]) fault(std::string(when) + ": other sessions");
  }
  for (const auto& [hash, b] : want.books) {
    const auto got = Stats::book(hash);
    if (got.seconds != b.seconds || got.gained != b.gained) fault(std::string(when) + ": other time of a book");
  }
}

int main() {
  std::mt19937_64 random(11);
  const auto below = [&](const uint64_t n) { return random() % n; };
  fake::reset();

  // 1. No file, and nothing that makes one.
  if (Stats::totals().seconds != 0 || Stats::book(5).seconds != 0 || Stats::totals().averageMinutes() != 0) fault("times without a file");
  if (!Stats::add(5, 0, 0) || !Stats::move(5, 6) || fake::files.count(kStatsFile)) fault("a file without a time");

  // 2. How long the rest takes.
  if (BookTime{600, 1000}.minutesLeft(1000) != 90) fault("10 minutes for 10 %, 90 % left");
  if (BookTime{600, 1000}.minutesLeft(10000) != 0) fault("the book is finished");
  if (BookTime{299, 1000}.minutesLeft(0) != -1 || BookTime{600, 99}.minutesLeft(0) != -1) fault("too little to say it");
  if (BookTime{600, 1000}.minutesLeft(-1) != -1 || BookTime{600, 1000}.minutesLeft(10001) != -1) fault("no such place");
  if (BookTime{UINT32_MAX, 100}.minutesLeft(0) != 60000) fault("the longest time");

  // 3. Random times.
  Want want;
  for (int i = 0; i < 4000; ++i) {
    const uint64_t book = below(12);  // 0: a book without a path
    const auto s = static_cast<uint32_t>(below(3) == 0 ? below(70) : below(4000));
    const auto g = static_cast<uint16_t>(below(400));
    if (below(40) == 0 && !want.books.empty()) {
      const uint64_t from = 1 + below(11), to = 1 + below(14);
      if (!Stats::move(from, to)) fault("move fails");
      if (from != to && want.books.count(from)) {
        auto& t = want.books[to];
        const auto old = want.books[from];
        t.seconds += old.seconds;
        t.gained = static_cast<uint16_t>(std::min<uint32_t>(t.gained + old.gained, 65535));
        want.books.erase(from);
        if (Stats::book(from).seconds != 0) fault("a moved book is there twice");
      }
    }
    if (!Stats::add(book, s, g)) fault("add fails");
    want.add(book, s, g);
    if (i % 50 == 0) check(want, "random");
  }
  check(want, "random, at the end");

  // 4. One time writes two small parts, and a book has one record.
  fake::writesByPath.clear();
  Stats::add(3, 100, 1);
  want.add(3, 100, 1);
  if (fake::writesByPath[kStatsFile] != 2 || bytes().size() > 512 + 16 * 16) fault("a time writes too much");

  // 5. Each damaged byte: no fault, and never another book's time.
  const auto whole = bytes();
  for (size_t at = 0; at < whole.size(); ++at) {
    bytes() = whole;
    bytes()[at] ^= static_cast<uint8_t>(1 + below(255));
    for (const auto& [hash, b] : want.books) {
      const auto got = Stats::book(hash);
      if (got.seconds != 0 && got.seconds != b.seconds) fault("a damaged time shows");
    }
    if (at < 60 && Stats::totals().sessions != 0) fault("damaged totals show");
    Stats::add(1 + below(11), 60, 1);
  }
  for (size_t size = 0; size < whole.size(); ++size) {  // cut anywhere
    bytes().assign(whole.begin(), whole.begin() + static_cast<long>(size));
    Stats::totals();
    if (!Stats::add(7, 60, 1) || Stats::book(7).seconds < 60) fault("a cut file does not go on");
  }

  // 6. More books than places: the one that was read least goes.
  fake::reset();
  for (uint32_t i = 1; i <= kMaxBooks; ++i) Stats::add(i, 100 + i, 1);
  Stats::add(99999, 500, 1);
  if (Stats::book(99999).seconds != 500 || Stats::book(1).seconds != 0 || Stats::book(2).seconds != 102) fault("the full file");
  if (bytes().size() != 512 + 16u * kMaxBooks) fault("the file grows over its limit");

  // 7. The largest times do not start again at 0.
  fake::reset();
  for (int i = 0; i < 4; ++i) Stats::add(1, UINT32_MAX, 65535);
  if (Stats::book(1).seconds < UINT32_MAX / 2 || Stats::totals().seconds < UINT32_MAX / 2 || Stats::book(1).gained != 65535) fault("a sum that is too large");

  printf("%s\n", faults ? "Reading time: FAULTS" : "Reading time: ok");
  return faults ? 1 : 0;
}
