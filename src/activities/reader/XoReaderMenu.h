#pragma once

// XOReader: the reader menu, drawn over the lower part of the page. It shows
// where the reader is, and what each front button does: Close, Contents,
// Bookmark, Options. The side buttons open Contents too.

#include <cstdint>
#include <string>
#include <vector>

class GfxRenderer;
class MappedInputManager;

namespace xoReaderMenu {

// What "Options" can start.
enum class Action : uint8_t {
  TextSettings,
  SelectText,
  GoToPercent,
  Sync,
  PrepareBook,
  ReaderSettings,
};

struct Model {
  std::string chapter;          // the title of this chapter
  std::string place;            // "Page 3 of 47": in this chapter
  std::string book, left;       // "12% of the book", "2 h 40 min left" or ""
  int permille = 0;             // of the book
  const std::vector<uint16_t>* chapters = nullptr;  // where they start, permille of the book
  bool bookmarked = false;
};

// The first row of the screen that the menu covers.
int top(const GfxRenderer& renderer);
void draw(GfxRenderer& renderer, const MappedInputManager& input, const Model& model);

// A list over the page (Contents, Options): the page stays visible above row
// `top`, without a cut line, then a rule and the title. 0: the whole screen, as
// in landscape.
int sheetTop(const GfxRenderer& renderer, int rowsHeight);
int sheetTitleHeight(const GfxRenderer& renderer);
void drawSheet(GfxRenderer& renderer, int top, size_t chapter, uint32_t page, const char* title, const char* right = "");

}  // namespace xoReaderMenu
