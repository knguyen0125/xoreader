#pragma once

// lists.bin: the sorted lists behind the tabs Author, Series and Name of the
// Library, for one set of settings and one books.bin. The screen reads a few rows
// at a time; nothing here grows with the number of books.
//
//   Author, Series   letters -> groups (people, series) -> books
//   Titles           letters -> books
//
// A book with two authors is in two groups. Books without an author are in one group
// at the end (letter kNoAuthor). Books without a series are in no group.

#include <cstdint>
#include <string>

#include "XoBooks.h"
#include "XoNames.h"

namespace xolib {

constexpr const char* kListsFile = "/.crosspoint/xo/lists.bin";
constexpr uint32_t kNoAuthor = 0x110000;

struct ListSettings {
  uint8_t authorSort = AUTHOR_FIRST_NAME, seriesSort = ARTICLE_KEEP, titleSort = ARTICLE_KEEP;
  bool operator==(const ListSettings&) const = default;
};

enum class List : uint8_t { Authors = 0, Series, Titles };

class Lists {
 public:
  struct Letter {
    uint32_t letter;  // letterOf(), or kNoAuthor
    uint16_t first, count;  // groups; for Titles: books
  };
  struct Group {
    std::string name;  // "" for kNoAuthor
    uint32_t letter;
    uint16_t first, count;  // rows of rowBook()
  };

  // False: no lists for these settings and this books.bin: build() them.
  bool open(const ListSettings& settings, uint32_t booksStamp);
  void close() { file_.close(); }
  bool isOpen() const { return file_.isOpen(); }
  bool failed() const { return failed_; }

  uint16_t letterCount(List l) const { return part(l).letters; }
  uint16_t groupCount(List l) const { return part(l).groups; }
  uint16_t rowCount(List l) const { return part(l).rows; }
  bool letter(List l, uint16_t i, Letter& out);
  bool group(List l, uint16_t i, Group& out);
  // The book (its place in books.bin) at a row; kMaxBooks: a fault.
  uint16_t rowBook(List l, uint16_t row);

  // The old file goes away first: lists of an old books.bin never stay.
  static bool build(const ListSettings& settings);

 private:
  friend struct ListsBuilder;
  struct Part {
    uint32_t groupsAt, lettersAt, rowsAt;
    uint16_t groups, letters, rows, spare;
  };
  struct Header {
    char magic[4];
    uint16_t version;
    uint8_t settings[4];
    uint16_t books;
    uint32_t stamp, fileSize;
    Part parts[3];
    uint32_t sum;  // of the bytes before
  };
  const Part& part(List l) const { return head_.parts[static_cast<int>(l)]; }
  bool read(uint32_t at, void* to, uint32_t n) {
    const bool ok = file_.read(at, to, n);
    failed_ = failed_ || !ok;
    return ok;
  }
  WindowFile file_;
  Header head_{};
  bool failed_ = false;
};

}  // namespace xolib
