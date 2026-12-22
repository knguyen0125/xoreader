// What the reader needs of an EPUB container, in two files of the book's cache
// folder: the ZIP list, the reading order and the CSS files. In memory there
// are only hashes: 4 bytes for each chapter and CSS file, and 4 bytes for each
// 64 files. The lists themselves took 60 KB of the X4's memory for a book with
// 384 files, and 370 KB for one with 3,400.
//
//   zip.bin    "XOZI", version, fingerprint, count, then for each file
//              (hash of its name, place of its record in the ZIP directory),
//              sorted; then the hash of each 64th one
//   book.bin   "XOBI", version, fingerprint, the checksum of zip.bin, the
//              counts, the hashes of the
//              chapters' and the CSS files' names, each 64th hash of zip.bin,
//              title, author, language; then a checksum
//
// Both checksums are compared when a book opens (zip.bin's once for each
// BookIndex); an index that is wrong or of another book is made again.
// Everything about a file (name, sizes, place) is read from the book itself,
// and its name is compared with the hash: a wrong index is found and deleted,
// and the next open makes it again.
#pragma once

#include <BookArena.h>
#include <BookStorage.h>
#include <BookTypes.h>
#include <epub/ZipCatalog.h>

#include <string>

#include "mem_block.h"

namespace xo {

class BookIndex : public freeink::book::ZipCatalog {
 public:
  // Reads the index, or makes it first. `scratch` is used during the call
  // only (making it needs about 46 KB for a compressed package file).
  // `fits` is asked before each block of memory; nullptr: no question.
  freeink::book::BookStatus open(freeink::book::BookSource& source, freeink::book::CacheStorage& store,
                                 freeink::book::Arena& scratch, bool (*fits)(size_t));
  void close();

  size_t spineCount() const { return spineCount_; }
  size_t cssCount() const { return cssCount_; }
  // nullptr: the file is not in the book. The next 3 lookups keep the entry.
  const freeink::book::ZipEntry* spineEntry(size_t i) const { return findByHash(spine_[i]); }
  const freeink::book::ZipEntry* cssEntry(size_t i) const { return findByHash(css_[i]); }
  int spineIndexOf(const char* path) const;  // -1: none
  const char* title() const { return title_; }
  const char* author() const { return author_; }
  const char* language() const { return language_; }

  const freeink::book::ZipEntry* find(const char* path) const override { return lookup(hashPath(path), path); }
  const freeink::book::ZipEntry* findByHash(uint32_t nameHash) const override { return lookup(nameHash, nullptr); }

  size_t bytes() const { return block_.size(); }
  uint32_t fingerprint() const { return fingerprint_; }  // of the book file

 private:
  freeink::book::BookStatus load(uint32_t fingerprint, bool (*fits)(size_t));
  freeink::book::BookStatus build(uint32_t fingerprint, freeink::book::Arena& scratch, bool (*fits)(size_t));
  freeink::book::BookStatus buildZip(uint32_t fingerprint, freeink::book::Arena& scratch);
  const freeink::book::ZipEntry* lookup(uint32_t hash, const char* path) const;
  void broken() const;
  bool sumOfZip(uint32_t count, uint32_t* sum) const;

  freeink::book::BookSource* source_ = nullptr;
  freeink::book::CacheStorage* store_ = nullptr;
  MemBlock block_;  // book.bin
  const uint32_t* spine_ = nullptr;
  const uint32_t* css_ = nullptr;
  const uint32_t* steps_ = nullptr;
  bool zipChecked_ = false;
  uint32_t fingerprint_ = 0;
  uint32_t spineCount_ = 0, cssCount_ = 0, fileCount_ = 0;
  const char* title_ = "";
  const char* author_ = "";
  const char* language_ = "";

  // The entries found last: callers keep a pointer for a short time.
  struct Slot {
    freeink::book::ZipEntry entry;
    std::string name;
  };
  static constexpr int kSlots = 4;
  mutable Slot slots_[kSlots];
  mutable int nextSlot_ = 0;
};

}  // namespace xo
