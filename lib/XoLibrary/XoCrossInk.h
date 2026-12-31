#pragma once

// The reading time that CrossInk (https://github.com/uxjulia/CrossInk, MIT) counted
// on the same card, for readers who change to XOReader. These files are only read.
//
//   /.crosspoint/global_stats[_READER].bin        all books
//   FOLDER OF THE BOOK/stats[_vN][_READER].bin    one book
//
// Each can have a second copy, NAME.bak, which is one save older or newer. A file is
// its fields, and since 2026 eight bytes more: a number, and CRC-32 of all before it.
// The fields that count here did not change from version 1 on:
//
//   all books   [0] version, [1] sessions u32, [5] seconds u32, [13] finished books u32
//               (from version 2)
//   one book    [0] version, [1] sessions u16, [3] seconds u32, [11] finished u8
//               (from version 2)

#include <cstddef>
#include <cstdint>
#include <string>

namespace xolib::crossInk {

struct Time {
  uint32_t seconds = 0, sessions = 0;
  uint32_t finished = 0;  // books; for one book 0 or 1
  bool found = false;
};

Time allBooks();
// `folder`: a cache folder of the book.
Time oneBook(const std::string& folder);
// The names that CrossInk gave to this folder: `epub_` or `xtc_` and this number.
uint64_t folderNumber(const std::string& bookPath);

// Of a file with these bytes. For the tests.
Time read(const uint8_t* bytes, size_t size, bool all);

}  // namespace xolib::crossInk
