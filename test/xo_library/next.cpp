// The next book to read (lib/XoLibrary/XoNextBook.h): made cases, and random
// libraries against a second, simple way to choose.
#include <cstdio>
#include <algorithm>
#include <random>
#include <set>
#include <string>

#include "HalStorage.h"
#include "LibraryFormat.h"
#include "XoNextBook.h"

using namespace xolib;
static int faults = 0;
static void fault(const std::string& what) {
  if (++faults <= 12) printf("   %s\n", what.c_str());
}
static std::vector<BookDetails> books;
static std::string pathOf(const size_t i) { return "/b" + std::to_string(i) + ".epub"; }
static uint64_t hashOf(const size_t i) {
  const std::string p = pathOf(i);
  return library::clixPathHash(p.data(), p.size());
}
static void add(const std::string& title, const std::vector<std::string>& authors, const std::string& series = "", const char* number = "") {
  BookDetails d;
  d.title = title, d.series = series, d.number = seriesNumber(number), d.language = "en";
  for (const auto& a : authors) d.authors.push_back({a, ""});
  books.push_back(d);
}
static bool build() {
  fake::reset();
  BooksBuild b;
  b.count = static_cast<uint16_t>(books.size());
  b.source = [](const uint16_t i, BookSource& s) { return s.path = pathOf(i), s.size = 1, s.time = 2, s.title = "file", true; };
  b.readDetails = [](const std::string& path, BookDetails& d) { return d = books[static_cast<size_t>(std::stoi(path.substr(2)))], true; };
  return buildBooks(b);
}
static std::string next(const size_t of, const std::set<size_t>& finished = {}) {
  BooksFile f;
  if (!f.open()) return "no file";
  const NextBooks n = findNextBooks(f, hashOf(of), [&](const uint64_t h) {
    return std::any_of(finished.begin(), finished.end(), [&](const size_t i) { return hashOf(i) == h; });
  });
  const auto title = [&](const uint16_t b) { return b < books.size() ? books[b].title : std::string("-"); };
  return title(n.series) + " | " + title(n.author[0]) + ", " + title(n.author[1]);
}
static void is(const std::string& got, const std::string& want, const char* what) {
  if (got != want) fault(std::string(what) + ": " + got + ", not " + want);
}

int main() {
  // 1. Cases that a person can check.
  add("Brindlet", {"Christopher Pennyman"}, "The Invented Cycle", "3");         // 0
  add("Elderleaf", {"Christopher Pennyman"}, "Invented Cycle", "1");            // 1
  add("Mulberry", {"Pennyman, Christopher"}, "The Invented Cycle", "10");       // 2
  add("Oak", {"Christopher Pennyman"}, "The Invented Cycle", "2");              // 3
  add("Between", {"Christopher Pennyman"}, "The Invented Cycle", "2.5");        // 4
  add("Farwater", {"Christopher Pennyman"});                                    // 5
  add("Alder", {"Christopher Pennyman"});                                       // 6
  add("Other Two", {"Christopher Pennyman"}, "Other Cycle", "2");               // 7
  add("Other One", {"Christopher Pennyman"}, "Other Cycle", "1");               // 8
  add("Alone", {"Somebody Else"});                                              // 9
  add("Nobody", {});                                                            // 10
  add("Nobody 2", {});                                                          // 11
  add("Extra", {"Christopher Pennyman"}, "The Invented Cycle");                 // 12: no number
  build();
  is(next(1), "Oak | Alder, Extra", "after 1 comes 2");
  is(next(3), "Between | Alder, Extra", "after 2 comes 2.5");
  is(next(4), "Brindlet | Alder, Extra", "after 2.5 comes 3");
  is(next(0), "Mulberry | Alder, Extra", "after 3 comes 10: a gap");
  is(next(2), "- | Alder, Extra", "after the last one");
  is(next(3, {4}), "Between | Alder, Extra", "the next one comes also when it is finished");
  is(next(5, {6, 12}), "- | Elderleaf, Other One", "a book without a series: the first books of the others");
  is(next(9), "- | -, -", "an author with one book");
  is(next(10), "- | -, -", "books without an author are not of one author");
  is(next(12), "- | Alder, Elderleaf", "a book of the series without a number");
  {
    BooksFile f;
    f.open();
    if (findNextBooks(f, 1234, [](uint64_t) { return false; }).found) fault("a book that is not in the Library");
  }
  books.clear();
  add("One", {"Nguyễn Ánh"}), add("Two", {"Nguyễn Anh"}), add("Three", {"Nguyen Anh"}), add("Four", {"X", "nguyễn ánh"});
  build();
  is(next(0), "- | Four, Three", "names with other marks are other people");
  books.clear();
  add("A", {"P"}, "S", "1"), add("Z", {"P"}, "S", "2"), add("B", {"Q"}, "S", "2"), add("C", {"Q"}, "s", "2");
  build();
  is(next(0), "Z | -, -", "two books with one number: the one of the same author");
  books.clear();
  build();
  is(next(0), "- | -, -", "an empty Library");

  // 2. Random libraries.
  std::mt19937 random(11);
  const auto below = [&](const uint32_t n) { return static_cast<uint32_t>(random() % n); };
  const std::vector<std::string> people = {"Ann Lee", "Lee, Ann", "Bo", "Ánh Lê", "Anh Lê", "Anh Le", "水滸傳", "!!", "?"};
  const std::vector<std::string> series = {"", "", "Cycle", "The Cycle", "cycle", "!!", "水", "Đ", "D"};
  const std::vector<const char*> numbers = {"", "0", "1", "1", "2", "2.5", "3", "-1", "9999999", "x"};
  for (int round = 0; round < 1500; ++round) {
    books.clear();
    std::set<size_t> finished;
    for (uint32_t n = 1 + below(round % 50 == 0 ? 400 : 14); n > 0; --n) {
      std::vector<std::string> who;
      for (uint32_t a = below(4); a > 0; --a) who.push_back(people[below(static_cast<uint32_t>(people.size()))]);
      if (below(3) == 0) finished.insert(books.size());
      add(std::string(1, static_cast<char>('a' + below(26))) + std::to_string(books.size()), who, series[below(static_cast<uint32_t>(series.size()))],
          numbers[below(static_cast<uint32_t>(numbers.size()))]);
    }
    if (!build()) fault("a random library cannot be built");
    const size_t self = below(static_cast<uint32_t>(books.size()));
    const BookDetails& me = books[self];
    const auto same = [&](const BookDetails& d) {
      for (const auto& a : me.authors) {
        for (const auto& b : d.authors) {
          if (personGroupKey(a.name) == personGroupKey(b.name) && (!hasMarks(a.name) || !hasMarks(b.name) || marksOf(a.name) == marksOf(b.name))) return true;
        }
      }
      return false;
    };
    std::vector<std::pair<std::string, std::string>> after, others;  // sort text, title
    for (size_t i = 0; i < books.size(); ++i) {
      const BookDetails& d = books[i];
      if (i == self) continue;
      const bool inSeries = !me.series.empty() && !d.series.empty() && seriesGroupKey(me.series, "en") == seriesGroupKey(d.series, "en") &&
                            me.number != kNoNumber && d.number != kNoNumber;
      char key[24];
      snprintf(key, sizeof(key), "%012lld", 500000000000LL + (inSeries || (!d.series.empty() && d.number != kNoNumber) ? d.number : 100));
      if (inSeries && d.number > me.number) after.push_back({std::string(key) + (same(d) ? "0" : "1") + sortKey(d.title), d.title});
      if (!inSeries && same(d) && !finished.count(i)) others.push_back({key + sortKey(d.title), d.title});
    }
    std::sort(after.begin(), after.end()), std::sort(others.begin(), others.end());
    const auto name = [](const auto& list, const size_t i) { return i < list.size() ? list[i].second : std::string("-"); };
    is(next(self, finished), name(after, 0) + " | " + name(others, 0) + ", " + name(others, 1), "a random library");
    // A damaged file or a card that fails: any answer, but no crash and no place outside.
    auto& bytes = fake::files.at(kBooksFile)->bytes;
    for (uint32_t k = below(5); k > 0; --k) bytes[below(static_cast<uint32_t>(bytes.size()))] = static_cast<uint8_t>(random());
    if (below(2) == 0) fake::failRead = static_cast<int>(below(6));
    BooksFile f;
    if (f.open()) {
      const NextBooks n = findNextBooks(f, hashOf(self), [](uint64_t) { return false; });
      for (const uint16_t b : {n.series, n.author[0], n.author[1]}) {
        if (b != kMaxBooks && b >= f.count()) fault("a place outside of the file");
      }
    }
  }
  printf("%s next: the book after the last page\n", faults == 0 ? "ok  " : "FAIL");
  return faults != 0;
}
