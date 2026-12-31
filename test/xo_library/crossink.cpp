// The reading time of CrossInk (lib/XoLibrary/XoCrossInk.h): each version of its
// files, both copies, damaged files, and what stats.bin does with them.
#include <cstdio>
#include <random>
#include <string>
#include <vector>

#include "HalStorage.h"
#include "XoCrossInk.h"
#include "XoStats.h"

using namespace xolib;
static int faults = 0;
static void fault(const std::string& what) {
  if (++faults <= 12) printf("   %s\n", what.c_str());
}
static void put(std::string& s, const size_t at, const uint32_t v, const int n) {
  for (int i = 0; i < n; ++i) s[at + static_cast<size_t>(i)] = static_cast<char>(v >> (8 * i));
}
// A CRC-32 of its own, bit by bit from the definition: zlib gives CBF43926 for "123456789".
static uint32_t crc(const std::string& s) {
  uint32_t c = 0xFFFFFFFF;
  for (const char ch : s) {
    for (int b = 0; b < 8; ++b) {
      const bool one = ((static_cast<uint8_t>(ch) >> b) ^ c) & 1;
      c >>= 1;
      if (one) c ^= 0xEDB88320;
    }
  }
  return ~c;
}
static const int kAll[] = {13, 17, 159, 175}, kBook[] = {11, 12, 16, 69, 73, 75, 91, 95, 99, 105};
static std::string all(const int version, const uint32_t sessions, const uint32_t seconds, const uint32_t finished, const int size = 0) {
  std::string s(static_cast<size_t>(size ? size : kAll[version - 1]), '\7');
  s[0] = static_cast<char>(version);
  put(s, 1, sessions, 4), put(s, 5, seconds, 4), put(s, 9, 999, 4);
  if (version > 1) put(s, 13, finished, 4);
  return s;
}
static std::string book(const int version, const uint32_t sessions, const uint32_t seconds, const bool finished, const int size = 0) {
  std::string s(static_cast<size_t>(size ? size : kBook[version - 1]), '\7');
  s[0] = static_cast<char>(version);
  put(s, 1, sessions, 2), put(s, 3, seconds, 4), put(s, 7, 999, 4);
  if (version > 1) s[11] = finished ? 1 : 0;
  return s;
}
static std::string sealed(std::string s, const uint32_t number) {
  s.append(4, 0);
  put(s, s.size() - 4, number, 4);
  const uint32_t sum = crc(s);
  s.append(4, 0);
  put(s, s.size() - 4, sum, 4);
  return s;
}
static crossInk::Time read(const std::string& s, const bool a) { return crossInk::read(reinterpret_cast<const uint8_t*>(s.data()), s.size(), a); }

int main() {
  std::mt19937 random(5);
  if (crc("123456789") != 0xCBF43926) fault("the test has a wrong CRC");
  // The value from the page of FNV: "foobar".
  if (crossInk::folderNumber("foobar") != 0x85944171f73967e8ull) fault("the number of a folder");

  // 1. Each version, with and without the bytes at the end.
  for (int v = 1; v <= 4; ++v) {
    for (const bool seal : {false, true}) {
      const auto s = all(v, 70000, 5000000, 12);
      const auto t = read(seal ? sealed(s, 9) : s, true);
      if (!t.found || t.sessions != 70000 || t.seconds != 5000000 || t.finished != (v > 1 ? 12u : 0u)) fault("all books, version " + std::to_string(v));
    }
  }
  for (int v = 1; v <= 10; ++v) {
    for (const bool seal : {false, true}) {
      const auto s = book(v, 300, 123456, true);
      const auto t = read(seal ? sealed(s, 9) : s, false);
      if (!t.found || t.sessions != 300 || t.seconds != 123456 || t.finished != (v > 1 ? 1u : 0u)) fault("one book, version " + std::to_string(v));
    }
  }
  // 2. A newer version: only with its sum. Impossible times and wrong sizes: never.
  if (read(all(5, 1, 100, 1, 200), true).found || !read(sealed(all(5, 1, 100, 1, 200), 1), true).found) fault("a newer version");
  if (read(all(2, 1, 0xFFFFFFFF, 1), true).found || read(all(2, 0xFFFFFFFF, 5, 1), true).found) fault("an impossible time");
  if (read(std::string(500, '\1'), true).found || read("", true).found || read(std::string(13, '\0'), true).found) fault("no such file");

  // 3. A changed byte in a file with a sum: refused.
  const auto whole = sealed(book(10, 300, 123456, false), 3);
  for (size_t i = 0; i < whole.size(); ++i) {
    auto s = whole;
    s[i] = static_cast<char>(s[i] ^ (1 + random() % 255));
    if (const auto t = read(s, false); t.found) fault("a damaged file counts, byte " + std::to_string(i));
  }
  for (size_t n = 0; n < whole.size(); ++n) {
    if (const auto t = read(whole.substr(0, n), false); t.found && n != 105) fault("a cut file counts, " + std::to_string(n) + " bytes");
  }

  // 4. On the card: the names, the second copy, other files, no folder.
  fake::reset();
  if (crossInk::allBooks().found || crossInk::oneBook("/.crosspoint/epub_1").found) fault("times without files");
  fake::add("/.crosspoint/global_stats.bin", all(2, 5, 1000, 1));
  fake::add("/.crosspoint/global_stats_crossink-0123456789ab.bin", sealed(all(4, 40, 7000, 3), 8));
  fake::add("/.crosspoint/global_stats_crossink-0123456789ab.bin.bak", sealed(all(4, 41, 7100, 3), 9));
  fake::add("/.crosspoint/global_stats_crossink-0123456789ab.bin.tmp", sealed(all(4, 41, 9999, 3), 9));
  fake::add("/.crosspoint/state.json", "{}");
  if (const auto t = crossInk::allBooks(); t.seconds != 7100 || t.sessions != 41 || t.finished != 3) fault("the newest copy of all books");
  fake::add("/.crosspoint/epub_1/stats.bin", book(1, 2, 60, false));
  fake::add("/.crosspoint/epub_1/stats_v10_crossink-0123456789ab.bin", sealed(book(10, 9, 3000, false), 4));
  fake::add("/.crosspoint/epub_1/stats_v10_crossink-0123456789ab.bin.bak", sealed(book(10, 9, 3000, true), 5));
  fake::add("/.crosspoint/epub_1/progress.bin", "123456");
  if (const auto t = crossInk::oneBook("/.crosspoint/epub_1"); t.seconds != 3000 || t.finished != 1) fault("the newest copy of a book");
  const auto files = fake::files.size();

  // 5. stats.bin takes them once, and its own times stay.
  if (!Stats::wantsOldTotals() || !Stats::wantsOldBook(1)) fault("nobody looked yet");
  Stats::add(1, 600, 500);
  if (!Stats::wantsOldTotals() || !Stats::wantsOldBook(1)) fault("a time of XOReader ends the search");
  for (int twice = 0; twice < 2; ++twice) {
    Stats::takeOldTotals(7100, 41, 3);
    Stats::takeOldBook(1, 3000, 2000);
  }
  if (Stats::wantsOldTotals() || Stats::wantsOldBook(1) || !Stats::wantsOldBook(2)) fault("a second search");
  auto t = Stats::totals();
  if (t.seconds != 7700 || t.sessions != 42 || t.oldFinished != 3 || t.last[ReadingTotals::kLast - 1] != 10) fault("the sums after the change");
  if (t.shown() != 1) fault("the chart shows sessions of CrossInk, which have no minutes");
  if (Stats::book(1).seconds != 3600 || Stats::book(1).gained != 2500) fault("the book after the change");
  Stats::add(1, 60, 100);
  if (Stats::book(1).seconds != 3660 || Stats::wantsOldBook(1)) fault("the next time after the change");
  Stats::move(1, 5);
  if (Stats::book(5).seconds != 3660 || Stats::wantsOldBook(5)) fault("a moved book");
  for (int i = 0; i < 5; ++i) Stats::oldBookIsOnShelf();
  if (Stats::totals().oldFinished != 0) fault("finished books below 0");
  if (fake::files.size() != files + 2) fault("a file of CrossInk changed");  // stats.bin and its folder

  printf("%s\n", faults ? "Reading time of CrossInk: FAULTS" : "Reading time of CrossInk: ok");
  return faults ? 1 : 0;
}
