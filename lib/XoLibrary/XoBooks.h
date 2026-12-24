#pragma once

// books.bin: the details of all books of the Library, in the sequence of
// CrossPoint's index (library.idx). It is built from the books and from the
// corrections of the reader (XoCorrections.h), and can be made again at any time.
//
//   header   32 bytes
//   records  u16 length, then: path hash u64, size u32, time u32, flags u8, the
//            details in the book, and with kCorrected the details that show
//   table    the position of each record, u32
//
// Details: title, series, language (u8 length + bytes), number i32, number of
// authors u8, for each: name, sort name.

#include <HalStorage.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "XoBookDetails.h"

namespace xolib {

constexpr const char* kFolder = "/.crosspoint/xo";
constexpr const char* kBooksFile = "/.crosspoint/xo/books.bin";
constexpr uint16_t kMaxBooks = 4096;

// Reads a file at any place through blocks that it keeps: neighbouring records
// need one access, and with enough blocks the file is read once.
class WindowFile {
 public:
  bool open(const char* path);
  void close();
  bool isOpen() const { return static_cast<bool>(file_); }
  uint32_t size() const { return size_; }
  bool read(uint32_t at, void* to, uint32_t count);
  // More blocks, as long as `left` bytes of memory stay free: for much work in any sequence.
  void keepMore(uint32_t left);

 private:
  static constexpr uint32_t kBlock = 2048;
  static constexpr int kMaxBlocks = 48;
  struct Block {
    std::unique_ptr<uint8_t[]> bytes;
    uint32_t number = UINT32_MAX;
    uint32_t used = 0;
  };
  bool addBlock();
  HalFile file_;
  Block blocks_[kMaxBlocks];
  int count_ = 0, last_ = 0;
  uint32_t size_ = 0, clock_ = 0;
};

struct BookEntry {
  uint64_t pathHash = 0;
  uint32_t size = 0, time = 0;
  bool fromFile = false;  // the details are the ones in the book, not only a file name
  bool corrected = false;
  BookDetails inBook;
  BookDetails shown;  // with the corrections
};

class BooksFile {
 public:
  bool open(const char* path = kBooksFile);
  void close() { file_.close(); }
  bool isOpen() const { return file_.isOpen(); }
  uint16_t count() const { return count_; }
  // Differs when a record differs: the lists (XoLists.h) belong to one stamp.
  uint32_t stamp() const { return stamp_; }
  bool read(uint16_t book, BookEntry& out);
  void keepMore(uint32_t left) { file_.keepMore(left); }

 private:
  WindowFile file_;
  std::string bytes_;
  uint16_t count_ = 0;
  uint32_t stamp_ = 0, tableAt_ = 0;
};

// One book as CrossPoint's index knows it.
struct BookSource {
  std::string path;
  uint32_t size = 0, time = 0;
  std::string title;  // or the file name
  std::string author;
};

class Corrections;

struct BooksBuild {
  uint16_t count = 0;
  std::function<bool(uint16_t, BookSource&)> source;
  // Of an EPUB. False: the file cannot be read, or has no package file.
  std::function<bool(const std::string& path, BookDetails&)> readDetails;
  Corrections* corrections = nullptr;
  std::function<void(uint16_t done)> progress;
  uint16_t read = 0, reused = 0;  // results
};
// The old file stays when this fails.
bool buildBooks(BooksBuild& build);

}  // namespace xolib
