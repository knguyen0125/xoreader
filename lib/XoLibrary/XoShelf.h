#pragma once

// shelf.bin: how far the reader is in each opened book. The Library shows it.
//
//   header   16 bytes
//   records  16 bytes for each book: path hash u64, 0 u32, percent u8, 0 u8, sum u16
//
// A record never lies in two sectors of the card and changes in its place: a loss
// of power costs at most this one record. A record with a wrong sum is a free place.
// The file is a copy of what other files know, so it can go away at any time.

#include <cstddef>
#include <cstdint>
#include <functional>

namespace xolib {

constexpr const char* kShelfFile = "/.crosspoint/xo/shelf.bin";

struct ShelfMark {
  static constexpr uint8_t kUnknown = 255;
  uint8_t percent = kUnknown;

  bool opened() const { return percent <= 100; }
  bool finished() const { return percent == 100; }
  bool operator==(const ShelfMark&) const = default;
};

class Shelf {
 public:
  // The marks of `count` books, with one pass over the file. False for `known`
  // (when it is not nullptr): the file has no record of the book.
  static void find(const uint64_t* hashes, ShelfMark* marks, size_t count, bool* known = nullptr);
  // Changes the mark of a book, or adds it. False: the card does not write.
  static bool change(uint64_t hash, const std::function<void(ShelfMark&)>& how);
  static bool forget(uint64_t hash);
  // The reading places of all books went away.
  static bool forgetProgress();
  static void each(const std::function<void(uint64_t hash, const ShelfMark& mark)>& visit);
};

}  // namespace xolib
