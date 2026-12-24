#pragma once

// corrections.jsonl: what the reader changed in the details of books. Plain text,
// one JSON object on each line, for example (on one line):
//
//   {"path":"/book.epub","size":1204331,
//    "series":{"book":"","now":"The Invented Cycle"},"number":{"book":"","now":"3"}}
//
// Fields: title, author ("A & B" for more people), series, number. "book" is what
// the file said when the reader changed it. When the file says something else later
// (corrected on a computer), the correction of this field goes away. A damaged line
// is one lost correction, not all of them.

#include <cstdint>
#include <memory>
#include <string>

#include "XoBookDetails.h"

namespace xolib {

constexpr const char* kCorrectionsFile = "/.crosspoint/xo/corrections.jsonl";

// The four fields as text, as the reader sees and changes them.
struct DetailsText {
  std::string title, author, series, number;
  bool operator==(const DetailsText&) const = default;
};
DetailsText textOf(const BookDetails& d);
// "A & B" as the other screens of the firmware write it: "A, B".
std::string shownAuthors(std::string author);
// With the names of the people in `d` that stay: their sort names stay too.
void setText(BookDetails& d, const DetailsText& text);

class Corrections {
 public:
  Corrections() = default;
  ~Corrections();
  // Reads where the corrections are, not the corrections. No file: no corrections.
  bool load();

  // Changes `d` (the details in the book) to the ones that show. True: something
  // changed. `fromFile`: `d` comes from the book, so an old correction can go away.
  // A book that moved to another folder is found by its size and its old details.
  bool apply(const std::string& path, uint32_t size, bool fromFile, BookDetails& d);
  // Writes what apply() found out: new paths, corrections that went away.
  bool finish();

  // Stores the difference between `inBook` and `now`; no difference: no correction.
  static bool save(const std::string& path, uint32_t size, const DetailsText& inBook, const DetailsText& now);
  // For one book, for example when it opens. True: `title` or `author` changed.
  static bool applyTo(const std::string& path, std::string& title, std::string& author);

 private:
  struct Line {
    uint32_t hash;  // of the path
    uint32_t at;    // in the file
    uint32_t size;  // of the book
    uint16_t length;
    bool found;
  };
  bool readLine(const Line& line, std::string& out);
  std::unique_ptr<Line[]> lines_;
  uint16_t count_ = 0;
  std::unique_ptr<class WindowFile> file_;
  std::string changes_;  // new lines, behind each other; the old ones of the same book do not count
};

}  // namespace xolib
