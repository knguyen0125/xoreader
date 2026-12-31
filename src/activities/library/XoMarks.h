#pragma once

#if XO_ENGINE

#include <XoShelf.h>
#include <XoStats.h>

#include <cstdint>
#include <string>
#include <vector>

class GfxRenderer;

// How far the reader is in each book: lib/XoLibrary/XoShelf.h with the books of the firmware.

// The reader closes a book. `percent` < 0: not known.
// `lastPage`: a book that was finished stays finished.
void xoKeepPlace(const std::string& path, int percent, bool lastPage);
void xoMarkMoved(const std::string& from, const std::string& to);
// The file is another one, or its cache went away.
void xoForgetMark(const std::string& path);
// Deletes what the reader made from the book (pages, pictures). The place in the book stays.
void xoClearCacheKeepPlace(const std::string& path);
// Recent books that were read before there were marks: once for each book.
void xoMarkRecentBooks(GfxRenderer& renderer);

// The chapter where the reader closed the book that was open last, for the first screen.
void xoKeepChapter(const std::string& path, const std::string& title);
std::string xoChapterOf(const std::string& path);

// How long the reader read: lib/XoLibrary/XoStats.h with the books of the firmware.
namespace xoReading {
struct Times {  // minutes
  uint32_t book = 0, all = 0, average = 0;
  int minutesLeft = -1;  // of the book, -1: not known
  uint32_t finished = 0;  // books
  xolib::ReadingTotals totals;
};
void add(const std::string& path, uint32_t seconds, uint16_t gained);
Times of(const std::string& path, int percent);
std::string text(uint32_t minutes);  // "2 h 5 min"
}  // namespace xoReading

// What to read after the last page of `current`: the next book of the series, books of
// the same author, books in progress, files of the folder.
struct XoSuggestion {
  std::string path, title, detail, progress;
};
std::vector<XoSuggestion> xoSuggestBooks(const std::string& current, size_t most);

#endif  // XO_ENGINE
