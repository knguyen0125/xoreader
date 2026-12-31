#include "XoHomeActivity.h"

#include <Bitmap.h>
#include <Epub.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Memory.h>
#include <Xtc.h>

#include <algorithm>

#include "CrossPointSettings.h"
#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "XoStatsActivity.h"
#include "activities/library/XoMarks.h"
#include "components/UIScale.h"
#include "components/UITheme.h"
#include "components/icons/blocks.h"
#include "components/icons/library.h"
#include "components/icons/settings2.h"
#include "components/icons/transfer.h"
#include "fontIds.h"
#include "util/BookProgress.h"

namespace {

constexpr int kSide = 12, kCardTop = 40, kCardHeight = 250, kPad = 12, kCoverHeight = 226, kCoverWidth = 150;
constexpr int kRowsTop = kCardTop + kCardHeight + 14, kFiguresHeight = 92, kIcon = 32;

void drawRowIcon(GfxRenderer& renderer, const HomeMenuItem item, const int x, const int y) {
  switch (item) {
    case HomeMenuItem::LIBRARY: renderer.drawIcon(LibraryIcon, x, y, kIcon); break;
    case HomeMenuItem::FILE_TRANSFER: renderer.drawIcon(TransferIcon, x, y, kIcon); break;
    case HomeMenuItem::PLUGINS: renderer.drawIcon(BlocksIcon, x, y, kIcon); break;
    case HomeMenuItem::SETTINGS_MENU: renderer.drawIcon(Settings2Icon, x, y, kIcon); break;
    default:  // the reading time: three bars on a line
      renderer.fillRect(x + 4, y + 27, 24, 2, true);
      renderer.fillRect(x + 7, y + 17, 4, 10, true);
      renderer.fillRect(x + 14, y + 6, 4, 21, true);
      renderer.fillRect(x + 21, y + 11, 4, 16, true);
      break;
  }
}

}  // namespace

void HomeActivity::onEnter() {
  Activity::onEnter();
  for (const RecentBook& book : RECENT_BOOKS.getBooks()) {
    if (RecentBooksStore::isMissing(book)) continue;
    book_ = book;
    hasBook_ = true;
    break;
  }
  if (hasBook_) {
    percent_ = loadBookProgress(book_.path);
    chapter_ = xoChapterOf(book_.path);
  }
  const xoReading::Times times = xoReading::of(hasBook_ ? book_.path : std::string(), percent_);
  if (times.minutesLeft > 0) {
    char text[64];
    snprintf(text, sizeof(text), tr(STR_TIME_LEFT), xoReading::text(times.minutesLeft).c_str());
    left_ = text;
  }
  figures_[0] = xoReading::text(times.book);
  figures_[1] = xoReading::text(times.all);
  figures_[2] = xoReading::text(times.average);

  rows_ = {{HomeMenuItem::LIBRARY, StrId::STR_LIBRARY}};
  if (SETTINGS.pluginsEnabled != 0) rows_.push_back({HomeMenuItem::PLUGINS, StrId::STR_PLUGINS});
  rows_.push_back({HomeMenuItem::FILE_TRANSFER, StrId::STR_FILE_TRANSFER});
  rows_.push_back({HomeMenuItem::NONE, StrId::STR_READING_STATS});
  rows_.push_back({HomeMenuItem::SETTINGS_MENU, StrId::STR_SETTINGS_TITLE});
  requestUpdate();
}

void HomeActivity::openStats() {
  auto stats = makeUniqueNoThrow<XoStatsActivity>(renderer, mappedInput, hasBook_ ? book_.path : std::string(), percent_);
  if (stats) startActivityForResult(std::move(stats), [this](const ActivityResult&) { requestUpdate(); });
}

void HomeActivity::open(const int selected) {
  const int row = rowOf(selected);
  if (row < 0) {
    activityManager.goToReader(book_.path);
    return;
  }
  switch (rows_[static_cast<size_t>(row)].item) {
    case HomeMenuItem::LIBRARY: activityManager.goToLibrary(); break;
    case HomeMenuItem::PLUGINS: activityManager.goToPlugins(); break;
    case HomeMenuItem::FILE_TRANSFER: activityManager.goToFileTransfer(); break;
    case HomeMenuItem::SETTINGS_MENU: activityManager.goToSettings(); break;
    default: openStats(); break;
  }
}

// With "Plugins" there is a row more, and the reading time below must stay free.
int HomeActivity::rowHeight() const {
  const int room = (figuresTop() - kRowsTop) / std::max<int>(1, static_cast<int>(rows_.size()));
  return std::min(UITheme::getInstance().getMetrics().menuRowHeight, room);
}

int HomeActivity::figuresTop() const {
  return renderer.getScreenHeight() - UITheme::getInstance().getMetrics().buttonHintsHeight - kFiguresHeight - 20;
}

void HomeActivity::loop() {
  using Button = MappedInputManager::Button;
  const int n = count();
  buttonNavigator_.onNext([this, n] {
    selected_ = ButtonNavigator::nextIndex(selected_, n);
    requestUpdate();
  });
  buttonNavigator_.onPrevious([this, n] {
    selected_ = ButtonNavigator::previousIndex(selected_, n);
    requestUpdate();
  });
  if (mappedInput.wasReleased(Button::Back)) {
    activityManager.goToLibrary();
    return;
  }
  if (mappedInput.wasReleased(Button::Confirm) || mappedInput.wasPowerSingleClick()) {
    open(selected_);
    return;
  }
  if (!mappedInput.hasTouch()) return;
  int x = 0, y = 0;
  if (!mappedInput.wasScreenTapped(x, y)) return;
  int tapped = -1;
  if (hasBook_ && y >= kCardTop && y < kCardTop + kCardHeight) tapped = 0;
  const int height = rowHeight(), row = (y - kRowsTop) / height;
  if (y >= kRowsTop && row < static_cast<int>(rows_.size())) tapped = row + (hasBook_ ? 1 : 0);
  if (tapped < 0) return;
  haptic_feedback::touchAction();
  open(tapped);
}

// The picture for the card. It is made once, from the book, and stays on the card.
void HomeActivity::makeCover() {
  coverChecked_ = true;
  if (!hasBook_ || book_.coverBmpPath.empty() ||
      Storage.exists(UITheme::getCoverThumbPath(book_.coverBmpPath, kCoverHeight).c_str())) {
    return;
  }
  bool made = false;
  GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
  if (FsHelpers::hasReflowableBookExtension(book_.path)) {
    const auto epub = makeUniqueNoThrow<Epub>(book_.path, "/.crosspoint");
    // Without a cache the place of the cover comes from the book itself.
    made = epub && (epub->load(false, true) ? epub->generateThumbBmp(kCoverHeight) : epub->generateThumbBmpFromSource(kCoverHeight));
  } else if (FsHelpers::hasXtcExtension(book_.path)) {
    const auto xtc = makeUniqueNoThrow<Xtc>(book_.path, "/.crosspoint");
    made = xtc && xtc->load() && xtc->generateThumbBmp(kCoverHeight);
  }
  if (!made) {
    RECENT_BOOKS.updateBook(book_.path, book_.title, book_.author, "");
    book_.coverBmpPath.clear();
  }
}

void HomeActivity::drawBook(const int top) {
  const int width = renderer.getScreenWidth() - 2 * kSide;
  if (!hasBook_) {
    UITheme::drawCenteredText(renderer, Rect{kSide, top, width, kCardHeight}, UI_12_FONT_ID, top + kCardHeight / 2 - 30,
                              tr(STR_NO_OPEN_BOOK), true, EpdFontFamily::BOLD);
    UITheme::drawCenteredText(renderer, Rect{kSide, top, width, kCardHeight}, UI_10_FONT_ID, top + kCardHeight / 2 + 6,
                              tr(STR_START_READING));
    return;
  }
  if (selected_ == 0) renderer.fillRoundedRect(kSide, top, width, kCardHeight, 6, Color::LightGray);

  const int coverX = kSide + kPad, coverY = top + (kCardHeight - kCoverHeight) / 2;
  int coverWidth = kCoverWidth;
  bool hasCover = false;
  if (!book_.coverBmpPath.empty()) {
    HalFile file;
    if (Storage.openFileForRead("HOME", UITheme::getCoverThumbPath(book_.coverBmpPath, kCoverHeight), file)) {
      Bitmap bitmap(file);
      if (bitmap.parseHeaders() == BmpReaderError::Ok) {
        coverWidth = std::min(bitmap.getWidth(), width / 2 - kPad);
        BaseTheme::drawCoverThumbFill(renderer, bitmap, Rect{coverX, coverY, coverWidth, kCoverHeight});
        hasCover = true;
      }
      file.close();
    }
  }
  if (!hasCover) renderer.fillRect(coverX, coverY, coverWidth, kCoverHeight, false);
  renderer.drawRect(coverX, coverY, coverWidth, kCoverHeight, true);
  if (!hasCover) BaseTheme::drawCoverPlaceholder(renderer, Rect{coverX, coverY, coverWidth, kCoverHeight});

  const int x = coverX + coverWidth + 18, textWidth = kSide + width - kPad - x;
  int y = coverY;
  for (const auto& line : renderer.wrappedText(UI_TITLE_FONT_ID, book_.title.c_str(), textWidth, 3, EpdFontFamily::BOLD)) {
    renderer.drawText(UI_TITLE_FONT_ID, x, y, line.c_str(), true, EpdFontFamily::BOLD);
    y += renderer.getLineHeight(UI_TITLE_FONT_ID);
  }
  if (!book_.author.empty()) {
    renderer.drawText(UI_10_FONT_ID, x, y + 6, renderer.truncatedText(UI_10_FONT_ID, book_.author.c_str(), textWidth).c_str());
  }
  // At the bottom of the card: the chapter, the bar, how far and how long.
  const int small = renderer.getLineHeight(SMALL_FONT_ID);
  constexpr int kBar = 10;
  int bottom = coverY + kCoverHeight - small;
  if (percent_ >= 0) {
    char text[12];
    snprintf(text, sizeof(text), "%d%%", percent_);
    renderer.drawText(SMALL_FONT_ID, x, bottom, text, true, EpdFontFamily::BOLD);
    const int leftWidth = renderer.getTextWidth(SMALL_FONT_ID, left_.c_str());
    if (!left_.empty() && leftWidth + renderer.getTextWidth(SMALL_FONT_ID, text, EpdFontFamily::BOLD) + 8 <= textWidth) {
      renderer.drawText(SMALL_FONT_ID, x + textWidth - leftWidth, bottom, left_.c_str());
    }
    bottom -= kBar + 8;
    renderer.fillRect(x, bottom, textWidth, kBar, false);
    renderer.drawRect(x, bottom, textWidth, kBar, 2, true);
    renderer.fillRect(x, bottom, textWidth * std::min(percent_, 100) / 100, kBar, true);
  }
  if (!chapter_.empty()) {
    renderer.drawText(SMALL_FONT_ID, x, bottom - small - 6,
                      renderer.truncatedText(SMALL_FONT_ID, chapter_.c_str(), textWidth).c_str());
  }
}

void HomeActivity::drawFigures(const int top) {
  const int width = renderer.getScreenWidth() - 2 * kSide;
  renderer.fillRect(kSide, top, width, 2, true);
  constexpr StrId names[] = {StrId::STR_STATS_THIS_BOOK, StrId::STR_STATS_ALL_BOOKS, StrId::STR_STATS_AVERAGE};
  for (int i = 0; i < 3; ++i) {
    const char* name = I18N.get(names[i]);
    // Left, middle and right, so the names have the most space.
    const int block = std::max(renderer.getTextWidth(UI_12_FONT_ID, figures_[i].c_str(), EpdFontFamily::BOLD),
                               renderer.getTextWidth(SMALL_FONT_ID, name));
    const int x = i == 0 ? kSide + 8 : i == 1 ? (renderer.getScreenWidth() - block) / 2 : kSide + width - 8 - block;
    renderer.drawText(UI_12_FONT_ID, x, top + 14, figures_[i].c_str(), true, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, x, top + 14 + renderer.getLineHeight(UI_12_FONT_ID) + 2, name);
  }
}

void HomeActivity::render(RenderLock&&) {
  if (!coverChecked_ && drawn_) makeCover();  // the screen shows first
  const auto& metrics = UITheme::getInstance().getMetrics();
  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, renderer.getScreenWidth(), kCardTop - metrics.topPadding}, nullptr,
                 nullptr, false);
  drawBook(kCardTop);

  int y = kRowsTop;
  for (size_t i = 0; i < rows_.size(); ++i, y += rowHeight()) {
    if (rowOf(selected_) == static_cast<int>(i)) {
      renderer.fillRoundedRect(kSide, y, renderer.getScreenWidth() - 2 * kSide, rowHeight() - 4, 6, Color::LightGray);
    }
    drawRowIcon(renderer, rows_[i].item, kSide + kPad, y + (rowHeight() - 4 - kIcon) / 2);
    renderer.drawText(UI_12_FONT_ID, kSide + kPad + kIcon + 16, y + (rowHeight() - 4 - renderer.getLineHeight(UI_12_FONT_ID)) / 2,
                      I18N.get(rows_[i].label));
  }
  if (SETTINGS.homeStats != 0 && y <= figuresTop()) drawFigures(figuresTop());

  const auto labels = mappedInput.mapLabels(tr(STR_LIBRARY), hasBook_ && selected_ == 0 ? tr(STR_RESUME) : tr(STR_SELECT),
                                            tr(STR_DIR_UP), tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer(clean_ && !drawn_ ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
  drawn_ = true;
  if (!coverChecked_ && hasBook_ && !book_.coverBmpPath.empty() &&
      !Storage.exists(UITheme::getCoverThumbPath(book_.coverBmpPath, kCoverHeight).c_str())) {
    requestUpdate();
  } else {
    coverChecked_ = true;
  }
}
