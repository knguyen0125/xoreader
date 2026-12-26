#include "XoNextBook.h"

#include <Arduino.h>

#include <algorithm>
#include <string>
#include <vector>

#include "XoNames.h"

namespace xolib {
namespace {

// A book and what it sorts by.
struct Choice {
  uint16_t book = kMaxBooks;
  int32_t number = 0;
  bool otherAuthor = false;
  std::string title;
  bool before(const Choice& o) const {
    if (o.book == kMaxBooks) return true;
    if (number != o.number) return number < o.number;
    if (otherAuthor != o.otherAuthor) return !otherAuthor;
    return title < o.title;
  }
};

struct Name {
  std::string key, marks;
};

std::vector<Name> namesOf(const BookDetails& d) {
  std::vector<Name> out;
  for (const Person& p : d.authors) out.push_back({personGroupKey(p.name), hasMarks(p.name) ? marksOf(p.name) : std::string()});
  return out;
}
// "Nguyễn Anh" and "Nguyễn Ánh" are two people, "Nguyen Anh" can be both.
bool samePerson(const std::vector<Name>& a, const std::vector<Name>& b) {
  return std::any_of(a.begin(), a.end(), [&](const Name& x) {
    return std::any_of(b.begin(), b.end(), [&](const Name& y) { return x.key == y.key && (x.marks.empty() || y.marks.empty() || x.marks == y.marks); });
  });
}

}  // namespace

NextBooks findNextBooks(BooksFile& books, const uint64_t current, const std::function<bool(uint64_t)>& finished) {
  NextBooks out;
  BookEntry entry;
  uint16_t self = 0;
  for (; self < books.count(); ++self) {
    if (self % 32 == 31) delay(1);
    if (books.read(self, entry) && entry.pathHash == current) break;
  }
  if (self >= books.count()) return out;
  out.found = true;
  const std::vector<Name> authors = namesOf(entry.shown);
  const std::string series = entry.shown.series.empty() ? std::string() : seriesGroupKey(entry.shown.series, entry.shown.language);
  const int32_t number = entry.shown.number;

  Choice next, byAuthor[NextBooks::kByAuthor];
  for (uint16_t b = 0; b < books.count(); ++b) {
    if (b % 32 == 31) delay(1);
    if (b == self || !books.read(b, entry) || entry.pathHash == current) continue;
    const BookDetails& d = entry.shown;
    const bool same = samePerson(authors, namesOf(d));
    if (!series.empty() && !d.series.empty() && seriesGroupKey(d.series, d.language) == series) {
      // Without a number nobody knows the sequence: then it is a book of the author.
      if (number != kNoNumber && d.number != kNoNumber) {
        if (d.number <= number) continue;
        Choice c{b, d.number, !same, sortKey(d.title)};
        if (c.before(next)) next = std::move(c);
        continue;
      }
    }
    if (!same || finished(entry.pathHash)) continue;
    // Of another series its first book: before 100 (number 1) comes only a prologue.
    Choice c{b, d.series.empty() || d.number == kNoNumber ? 100 : d.number, false, sortKey(d.title)};
    for (Choice& place : byAuthor) {
      if (c.before(place)) std::swap(c, place);
      if (c.book == kMaxBooks) break;
    }
  }
  out.series = next.book;
  for (int i = 0; i < NextBooks::kByAuthor; ++i) out.author[i] = byAuthor[i].book;
  return out;
}

}  // namespace xolib
