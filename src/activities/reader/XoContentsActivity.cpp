#include "XoContentsActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <utility>

#include "ClippingStore.h"
#include "CrossPointSettings.h"
#include "DictionaryDefinitionActivity.h"
#include "EpubReaderPercentSelectionActivity.h"
#include "MappedInputManager.h"
#include "XoReaderMenu.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "clippings/ClippingPreview.h"
#include "components/UIScale.h"
#include "components/UITheme.h"
#include "util/BookmarkFile.h"

namespace fui = freeink::ui;

XoContentsActivity::XoContentsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::shared_ptr<Epub> epub,
                                       const int tocIndex, const int percent, const size_t chapter, const uint32_t page)
    : UiTabListActivity("XoContents", renderer, mappedInput, /*wantsTouchLongPress=*/true),
      epub_(std::move(epub)),
      tocIndex_(tocIndex),
      percent_(percent),
      chapter_(chapter),
      page_(page) {
  tabSide = 10;
  tabGap = 2;
}

void XoContentsActivity::onEnter() {
  UiTabListActivity::onEnter();
  // Each tab starts on its first row, the chapters on the one that is open.
  for (auto& tab : tabNavs) tab.selected = 1;
  const int chapters = epub_->getTocItemsCount();
  tabNavs[kChapters].selected = chapters > 0 ? std::clamp(tocIndex_, 0, chapters - 1) + 1 : 0;
}

int XoContentsActivity::listCount() const {
  switch (tab_) {
    case kChapters: return epub_->getTocItemsCount();
    case kBookmarks: return static_cast<int>(bookmarks_.size());
    case kClippings: return static_cast<int>(CLIPPINGS.clippingCount());
    default: return 1;
  }
}

const char* XoContentsActivity::tabLabel(const int tab) const {
  switch (tab) {
    case kChapters: return tr(STR_CHAPTERS);
    case kBookmarks: return tr(STR_BOOKMARKS);
    case kClippings: return tr(STR_CLIPPINGS);
    default: return tr(STR_GO_TO_PERCENT);
  }
}

void XoContentsActivity::selectTab(const int tab) {
  const bool onTabs = ringPos() == 0;
  if (tab == kBookmarks && !bookmarksRead_) {
    BookmarkFile::load(epub_->getPath(), bookmarks_);
    bookmarksRead_ = true;
  }
  {
    RenderLock lock;
    tab_ = tab;
    windowFirst_ = -1;
    if (onTabs || listCount() == 0) activeNav().selected = 0;
    else if (ringPos() == 0) activeNav().selected = 1;
  }
  requestUpdate();
}

int XoContentsActivity::top() const { return xoReaderMenu::sheetTop(renderer, renderer.getScreenHeight()); }

void XoContentsActivity::close() {
  ActivityResult result;
  result.isCancelled = true;
  setResult(std::move(result));
  finish();
}

void XoContentsActivity::activateIndex(const int row) {
  if (popup_.isActive() || row < 0 || row >= listCount()) return;
  app.clearTapFlash();
  if (tab_ == kChapters) {
    const auto item = epub_->getTocItem(row);
    if (item.spineIndex < 0) return;  // an entry without a place in the book
    setResult(ChapterResult{item.spineIndex, item.anchor});
    finish();
  } else if (tab_ == kPercent) {
    auto dialog = makeUniqueNoThrow<EpubReaderPercentSelectionActivity>(renderer, mappedInput, percent_);
    if (!dialog) return;
    startActivityForResult(std::move(dialog), [this](const ActivityResult& result) {
      if (result.isCancelled) {
        requestUpdate();
        return;
      }
      setResult(PercentResult{std::get<PercentResult>(result.data)});
      finish();
    });
  } else if (tab_ == kBookmarks) {
    const BookmarkEntry& mark = bookmarks_[static_cast<size_t>(row)];
    ProgressChangeResult to{};
    to.xpath = mark.xpath;
    to.percentage = mark.percentage;
    to.hasSavedProgress = true;
    to.hasVisibleTextOffset = mark.hasVisibleTextOffset;
    to.visibleTextOffset = mark.visibleTextOffset;
    to.spineIndex = mark.computedSpineIndex;
    if (mark.computedChapterPageCount > 0 && mark.computedChapterProgress < mark.computedChapterPageCount &&
        mark.computedSpineIndex < epub_->getSpineItemsCount()) {
      to.page = mark.computedChapterProgress;
      to.totalPages = mark.computedChapterPageCount;
    }
    setResult(std::move(to));
    finish();
  } else {
    const Clipping* clipping = CLIPPINGS.clippingAt(static_cast<size_t>(row));
    if (clipping == nullptr) return;
    if (clipping->startOffset == UINT32_MAX || clipping->endOffset == UINT32_MAX) {  // it has no place: read it here
      readClipping(row);
      return;
    }
    ProgressChangeResult to;
    to.spineIndex = clipping->spineIndex;
    to.page = clipping->startPage;
    to.hasVisibleTextOffset = true;
    to.visibleTextOffset = clipping->startOffset;
    setResult(std::move(to));
    finish();
  }
}

// A hold on a bookmark or a clipping.
void XoContentsActivity::showActions(const int row) {
  if (popup_.isActive() || row < 0 || row >= listCount() || (tab_ != kBookmarks && tab_ != kClippings)) return;
  app.clearTapFlash();
  const bool marks = tab_ == kBookmarks;
  const StrId options[] = {marks ? StrId::STR_RENAME : StrId::STR_OPEN, StrId::STR_DELETE};
  popup_.show(marks ? StrId::STR_BOOKMARKS : StrId::STR_CLIPPINGS, options, 2, 0, [this, row, marks](const int choice) {
    if (choice == 1) askDelete(row);
    else if (marks) renameBookmark(row);
    else readClipping(row);
  });
  requestUpdate();
}

void XoContentsActivity::askDelete(const int row) {
  const char* options[] = {tr(STR_CANCEL), tr(STR_DELETE)};
  popup_.show(tab_ == kBookmarks ? tr(STR_CONFIRM_DELETE_BOOKMARK) : tr(STR_DELETE_CLIPPING_CONFIRM), options, 2, 0,
              [this, row](const int choice) {
                if (choice == 1) deleteRow(row);
                requestUpdate();
              });
  requestUpdate();
}

void XoContentsActivity::deleteRow(const int row) {
  if (row < 0 || row >= listCount()) return;
  RenderLock lock;
  if (tab_ == kBookmarks) {
    bookmarks_.erase(bookmarks_.begin() + row);
    if (!BookmarkFile::save(epub_->getPath(), bookmarks_)) LOG_ERR("XO", "bookmarks not saved");
  } else if (!CLIPPINGS.removeClippingAt(static_cast<size_t>(row))) {
    LOG_ERR("XO", "clipping %d not deleted", row);
  }
  windowFirst_ = -1;
  activeNav().selected = std::min(ringPos(), listCount());
  activeNav().follow(listCount());
}

void XoContentsActivity::renameBookmark(const int row) {
  auto keyboard = makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, tr(STR_RENAME),
                                                           bookmarks_[static_cast<size_t>(row)].name,
                                                           BookmarkEntry::MAX_NAME_LENGTH, InputType::Text);
  if (!keyboard) return;
  startActivityForResult(std::move(keyboard), [this, row](const ActivityResult& result) {
    if (!result.isCancelled && row < static_cast<int>(bookmarks_.size())) {
      BookmarkEntry& mark = bookmarks_[static_cast<size_t>(row)];
      mark.name = std::get<KeyboardResult>(result.data).text;
      mark.synced = false;  // the name is synced too
      if (!BookmarkFile::save(epub_->getPath(), bookmarks_)) LOG_ERR("XO", "bookmarks not saved");
      windowFirst_ = -1;
    }
    requestUpdate();
  });
}

void XoContentsActivity::readClipping(const int row) {
  const Clipping* clipping = CLIPPINGS.clippingAt(static_cast<size_t>(row));
  std::string text;
  if (clipping == nullptr || !CLIPPINGS.readClippingText(static_cast<size_t>(row), text)) return;
  const std::string title = clipping->chapterTitle[0] != '\0' ? clipping->chapterTitle : tr(STR_CLIPPINGS);
  auto detail = makeUniqueNoThrow<DictionaryDefinitionActivity>(renderer, mappedInput, title, std::move(text));
  if (detail) startActivityForResult(std::move(detail), [this](const ActivityResult&) { requestUpdate(); });
}

bool XoContentsActivity::handleCustomInput() {
  return popup_.handleInput(mappedInput, [this] { requestUpdate(); });
}

bool XoContentsActivity::handleButtons() {
  using Button = MappedInputManager::Button;
  if (SETTINGS.holdActions != 0 && ringPos() > 0 && (tab_ == kBookmarks || tab_ == kClippings) &&
      mappedInput.wasLongPressed(Button::Confirm, SETTINGS.holdMs())) {
    showActions(ringPos() - 1);
    return true;
  }
  if (mappedInput.wasReleased(Button::Back)) {
    close();
    return true;
  }
  if (mappedInput.wasReleased(Button::Confirm)) {
    if (ringPos() == 0) {
      stepTab(1);
    } else {
      activateIndex(ringPos() - 1);
    }
    return true;
  }
  return false;
}

// A press: one row, over the ends of the list to the tabs. A hold: a page of
// rows, or on the tabs the next one.
void XoContentsActivity::navigateButtons() {
  const int count = listCount();
  if (mappedInput.wasPressed(MappedInputManager::Button::NavNext) ||
      mappedInput.wasPressed(MappedInputManager::Button::NavPrevious)) {
    navigationStartedOnTabs = ringPos() == 0;
  }
  buttonNavigator.onNextPress([this, count] {
    if (count > 0) moveRingTo(ringPos() == count ? 1 : ringPos() + 1);
  });
  buttonNavigator.onPreviousPress([this, count] {
    if (count > 0) moveRingTo(ringPos() == 0 ? count : ringPos() - 1);
  });
  const auto held = [this, count](const int direction) {
    if (navigationStartedOnTabs) {
      activeNav().selected = 0;
      stepTab(direction);
    } else if (count > 0) {
      const int row = std::max(0, ringPos() - 1), page = activeNav().pageRows();
      moveRingTo((direction > 0 ? ButtonNavigator::nextPageIndex(row, count, page)
                                : ButtonNavigator::previousPageIndex(row, count, page)) + 1);
    }
  };
  buttonNavigator.onNextContinuous([held] { held(1); });
  buttonNavigator.onPreviousContinuous([held] { held(-1); });
}

void XoContentsActivity::readRows(const int first) {
  const int total = listCount();
  const int start = std::clamp(first, 0, std::max(0, total - kWindow));
  if (start == windowFirst_) return;
  windowCount_ = std::min(kWindow, total - start);
  for (int i = 0; i < windowCount_; ++i) {
    const int row = start + i;
    fui::ListItem item;
    subtitles_[i].clear();
    if (tab_ == kChapters) {
      const auto toc = epub_->getTocItem(row);
      labels_[i] = std::string(toc.level > 1 ? (toc.level - 1) * 2 : 0, ' ') + toc.title;
      if (row == tocIndex_) {
        item.bold = true;
        item.value = tr(STR_YOU_ARE_HERE);
      }
    } else if (tab_ == kBookmarks) {
      const BookmarkEntry& mark = bookmarks_[static_cast<size_t>(row)];
      labels_[i] = mark.name.empty() ? mark.summary : mark.name;
      const int toc = epub_->getTocIndexForSpineIndex(mark.computedSpineIndex);
      subtitles_[i] = std::to_string(static_cast<int>(std::clamp(mark.percentage, 0.0f, 1.0f) * 100.0f + 0.5f)) + "%, " +
                      (toc >= 0 ? epub_->getTocItem(toc).title : std::string(tr(STR_UNNAMED)));
    } else if (tab_ == kClippings) {
      const Clipping* clipping = CLIPPINGS.clippingAt(static_cast<size_t>(row));
      char text[clippingPreview::BUFFER_BYTES] = "";
      size_t length = 0;
      if (clipping != nullptr) CLIPPINGS.readClippingPreview(static_cast<size_t>(row), text, sizeof(text), length);
      labels_[i] = text;
      subtitles_[i] = clipping != nullptr && clipping->chapterTitle[0] != '\0' ? clipping->chapterTitle : tr(STR_CLIPPINGS);
    } else {
      labels_[i] = tr(STR_GO_TO);
      subtitles_[i] = std::to_string(percent_) + "%";
    }
    item.label = labels_[i].c_str();
    if (tab_ == kPercent) item.value = subtitles_[i].c_str();
    else if (!subtitles_[i].empty()) item.subtitle = subtitles_[i].c_str();
    item.actionValue = static_cast<int16_t>(row);
    items_[i] = item;
  }
  windowFirst_ = start;
  // Letters that the menu font does not have: all rows at once, not one card read for each.
  struct Labels {
    const std::string* text;
  } labels{labels_};
  renderer.prewarmFallbackText(
      uiScaleSpec().bodyFontId,
      [](const void* ctx, const uint32_t i) { return static_cast<const Labels*>(ctx)->text[i].c_str(); }, &labels,
      static_cast<uint32_t>(windowCount_));
}

void XoContentsActivity::drawChrome() {
  xoReaderMenu::drawSheet(renderer, top(), chapter_, page_, tr(STR_CONTENTS));
}

void XoContentsActivity::buildScreen(UiScreen& screen) {
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int start = top();
  screen.setContentMarginFromScreen(
      fui::Insets{static_cast<int16_t>((start > 0 ? start : safe.y) + xoReaderMenu::sheetTitleHeight(renderer)),
                  static_cast<int16_t>(renderer.getScreenWidth() - (safe.x + safe.width)),
                  static_cast<int16_t>(renderer.getScreenHeight() - (safe.y + safe.height)), static_cast<int16_t>(safe.x)});
  buildTabBar(screen);
  if (listCount() == 0) {
    screen.centeredText(tab_ == kChapters    ? tr(STR_NO_CHAPTERS)
                        : tab_ == kBookmarks ? tr(STR_NO_BOOKMARKS)
                                             : tr(STR_NO_CLIPPINGS),
                        screen.theme().bodyText);
    return;
  }
  fui::ListProps props;
  props.count = static_cast<uint16_t>(listCount());
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch | fui::InputLongPress;
  props.valueInset = 8;
  if (tab_ == kBookmarks || tab_ == kClippings) {
    readRows(activeNav().top);  // the subtitles count for the height of a row
    props.items = items_;
    props.itemsWindowFirst = static_cast<uint16_t>(windowFirst_);
    props.itemsWindowCount = static_cast<uint16_t>(windowCount_);
  }
  syncTabListViewport(screen, props);
  readRows(activeNav().top);
  props.items = items_;
  props.itemsWindowFirst = static_cast<uint16_t>(windowFirst_);
  props.itemsWindowCount = static_cast<uint16_t>(windowCount_);
  screen.list(props);
}

void XoContentsActivity::drawFooter() {
  const auto labels = mappedInput.mapLabels(tr(STR_BACK), ringPos() == 0 ? tr(STR_NEXT) : tr(STR_OPEN), tr(STR_DIR_UP),
                                            tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}

void XoContentsActivity::render(RenderLock&& lock) {
  if (popup_.processRender(renderer, mappedInput)) return;
  UiTabListActivity::render(std::move(lock));
}
