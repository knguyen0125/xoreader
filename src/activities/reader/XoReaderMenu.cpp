#include "XoReaderMenu.h"

#include <FreeInkUIGfxRenderer.h>
#include <FreeInkUIIcon.h>
#include <GfxRenderer.h>
#include <I18n.h>

#include <algorithm>
#include <cstdlib>

#include "MappedInputManager.h"
#include "XoReaderBook.h"
#include "components/UIScale.h"
#include "components/UITheme.h"
#include "components/icons/listIcons.h"
#include "components/icons/readerToolbarIcons.h"
#include "fontIds.h"

namespace fui = freeink::ui;

namespace xoReaderMenu {
namespace {

constexpr int kSide = 20, kLine = 3, kGap = 14, kIcon = 24, kButtonHeight = 78, kButtonWidth = 89;
constexpr int kBarHeight = 24;

bool portrait(const GfxRenderer& renderer) { return renderer.getOrientation() == GfxRenderer::Portrait; }

// Where the text of a list row starts: the title of a list stands on the same line.
int textSide() {
  const auto& metrics = UITheme::getInstance().getMetrics();
  return metrics.listInset + metrics.listSidePadding;
}

// The buttons are in the menu itself in portrait. In the other orientations the
// physical ones are at another edge: the usual hints show them.
int buttonsHeight(const GfxRenderer& renderer) {
  return portrait(renderer) ? kButtonHeight : 0;
}

std::string fit(const GfxRenderer& renderer, const int font, const std::string& text, const int width,
                const EpdFontFamily::Style style = EpdFontFamily::REGULAR) {
  return renderer.truncatedText(font, text.c_str(), width, style);
}

void drawIcon(GfxRenderer& renderer, const int which, const int x, const int y, const bool full) {
  if (which == 0) {  // a cross
    renderer.drawLine(x + 6, y + 6, x + 17, y + 17, 2, true);
    renderer.drawLine(x + 17, y + 6, x + 6, y + 17, 2, true);
    return;
  }
  const freeink::Icon& icon = which == 1 ? icon_bookmark_24 : which == 2 ? icon_reader_contents_24 : icon_reader_more_24;
  fui::GfxRendererTarget target(renderer);
  target.bitmap({static_cast<int16_t>(x), static_cast<int16_t>(y), kIcon, kIcon}, fui::bitmapFromIcon(icon),
                fui::BitmapMode::Center, fui::Paint::solid(fui::Color::Black));
  if (which == 1 && full) {  // this page has a bookmark
    for (int row = 3; row < 21; ++row) {
      const int notch = std::max(0, (row - 15) * 6 / 5);
      renderer.fillRect(x + 5, y + row, std::max(0, 7 - notch), 1, true);
      renderer.fillRect(x + 12 + notch, y + row, std::max(0, 7 - notch), 1, true);
    }
  }
}

}  // namespace

int top(const GfxRenderer& renderer) {
  const int text = renderer.getLineHeight(UI_12_FONT_ID) + 8 + kBarHeight + 8 + renderer.getLineHeight(UI_10_FONT_ID);
  return renderer.getScreenHeight() - buttonsHeight(renderer) - kLine - kGap - text - kGap;
}

void draw(GfxRenderer& renderer, const MappedInputManager& input, const Model& model) {
  const int width = renderer.getScreenWidth(), height = renderer.getScreenHeight(), start = top(renderer);
  renderer.fillRect(0, start, width, height - start, false);
  renderer.fillRect(0, start, width, kLine, true);

  // Above the line the chapter, below it the book (Human, 2026-12-31: "27%" of what?).
  int y = start + kLine + kGap;
  const int placeWidth = renderer.getTextWidth(UI_10_FONT_ID, model.place.c_str());
  renderer.drawText(UI_10_FONT_ID, width - kSide - placeWidth,
                    y + renderer.getFontAscenderSize(UI_12_FONT_ID) - renderer.getFontAscenderSize(UI_10_FONT_ID), model.place.c_str());
  const auto chapter = fit(renderer, UI_12_FONT_ID, model.chapter, width - 2 * kSide - placeWidth - 16, EpdFontFamily::BOLD);
  renderer.drawText(UI_12_FONT_ID, kSide, y, chapter.c_str(), true, EpdFontFamily::BOLD);
  y += renderer.getLineHeight(UI_12_FONT_ID) + 8;

  // The book from its start to its end, with a mark for each chapter.
  const int middle = y + kBarHeight / 2, length = width - 2 * kSide;
  const auto at = [&](const int permille) { return kSide + length * std::clamp(permille, 0, 1000) / 1000; };
  renderer.fillRect(kSide, middle - 1, length, 2, true);
  if (model.chapters != nullptr) {
    for (const uint16_t permille : *model.chapters) renderer.fillRect(at(permille), middle - 5, 2, 10, true);
  }
  constexpr int kDot = 16;
  const int dotX = std::clamp(at(model.permille) - kDot / 2, 0, width - kDot);
  renderer.fillRoundedRect(dotX, middle - kDot / 2, kDot, kDot, kDot / 2, Color::Black);
  y += kBarHeight + 8;

  renderer.drawText(UI_10_FONT_ID, kSide, y, model.book.c_str());
  renderer.drawText(UI_10_FONT_ID, width - kSide - renderer.getTextWidth(UI_10_FONT_ID, model.left.c_str()), y, model.left.c_str());

  const char* names[] = {tr(STR_CLOSE_NOTE), model.bookmarked ? tr(STR_REMOVE) : tr(STR_BOOKMARK_OPTION), tr(STR_CONTENTS), tr(STR_OPTIONS)};
  if (!portrait(renderer)) {
    const auto labels = input.mapLabels(names[0], names[1], names[2], names[3]);
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    return;
  }
  // "0" to "3": what each physical button does, the reader can exchange them.
  const auto order = input.mapLabels("0", "1", "2", "3");
  const char* at4[] = {order.btn1, order.btn2, order.btn3, order.btn4};
  constexpr int kNarrow[] = {54, 141, 249, 336}, kWide[] = {61, 153, 287, 379};
  const int* xs = width >= 528 ? kWide : kNarrow;
  for (int i = 0; i < 4; ++i) {
    if (at4[i][0] < '0' || at4[i][0] > '3') continue;
    const int which = at4[i][0] - '0', x = xs[i], boxTop = height - kButtonHeight;
    renderer.drawRoundedRect(x, boxTop, kButtonWidth, kButtonHeight, 2, 8, true, true, false, false, true);
    drawIcon(renderer, which, x + (kButtonWidth - kIcon) / 2, boxTop + 12, model.bookmarked);
    const auto label = fit(renderer, SMALL_FONT_ID, names[which], kButtonWidth - 4);
    renderer.drawText(SMALL_FONT_ID, x + (kButtonWidth - renderer.getTextWidth(SMALL_FONT_ID, label.c_str())) / 2,
                      boxTop + 12 + kIcon + 6, label.c_str());
  }
}

int sheetTitleHeight(const GfxRenderer& renderer) { return kLine + kGap + renderer.getLineHeight(UI_TITLE_FONT_ID) + 10; }

void drawSheet(GfxRenderer& renderer, const int top, const size_t chapter, const uint32_t page, const char* title,
               const char* right) {
  const int width = renderer.getScreenWidth(), height = renderer.getScreenHeight();
  bool shown = false;
#if XO_ENGINE
  XoReaderBook* book = XoReaderBook::current();
  if (top > 0 && book != nullptr) {
    book->showLinesBetween(0, static_cast<int16_t>(top));
    shown = book->drawPage(renderer, chapter, page);
    book->showLinesBetween(0, 0);
  }
#endif
  if (!shown) renderer.clearScreen();
  renderer.fillRect(0, top, width, height - top, false);
  if (top > 0) renderer.fillRect(0, top, width, kLine, true);
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int y = (top > 0 ? top : safe.y) + kLine + kGap, left = safe.x + textSide(), end = safe.x + safe.width - textSide();
  renderer.drawText(UI_TITLE_FONT_ID, left, y, title, true, EpdFontFamily::BOLD);
  if (right[0] != 0) {
    const int dy = renderer.getFontAscenderSize(UI_TITLE_FONT_ID) - renderer.getFontAscenderSize(UI_10_FONT_ID);
    renderer.drawText(UI_10_FONT_ID, end - renderer.getTextWidth(UI_10_FONT_ID, right), y + dy, right);
  }
}

int sheetTop(const GfxRenderer& renderer, const int rowsHeight) {
  const int height = renderer.getScreenHeight();
  if (!portrait(renderer)) return 0;
  const int hints = UITheme::getInstance().getMetrics().buttonHintsHeight;
  return std::max(height / 5, height - hints - sheetTitleHeight(renderer) - rowsHeight);
}

}  // namespace xoReaderMenu
