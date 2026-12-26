#pragma once

#if XO_ENGINE

#include <XoShelf.h>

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
// Recent books that were read before there were marks: once for each book.
void xoMarkRecentBooks(GfxRenderer& renderer);

// What to read after the last page of `current`: the next book of the series, books of
// the same author, books in progress, files of the folder.
struct XoSuggestion {
  std::string path, title, detail, progress;
};
std::vector<XoSuggestion> xoSuggestBooks(const std::string& current, size_t most);

#endif  // XO_ENGINE
