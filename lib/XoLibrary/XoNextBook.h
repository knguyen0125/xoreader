#pragma once

// Which books to read after the last page of a book, from books.bin: the next one of
// its series, then others of its authors that are not finished.

#include <cstdint>
#include <functional>

#include "XoBooks.h"

namespace xolib {

struct NextBooks {
  static constexpr int kByAuthor = 2;
  bool found = false;           // the finished book is in the Library
  uint16_t series = kMaxBooks;  // a place in books.bin; kMaxBooks: none
  uint16_t author[kByAuthor] = {kMaxBooks, kMaxBooks};
};

// `current`: the path hash of the finished book. `finished`: the reader read it to
// the end. The next of the series comes also when it is finished, but only a book of
// the author's other works that is not.
NextBooks findNextBooks(BooksFile& books, uint64_t current, const std::function<bool(uint64_t)>& finished);

}  // namespace xolib
