#if XO_ENGINE

#include "XoPrepareActivity.h"

#include <Epub.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>

#include <cstdio>
#include <optional>

#include "CrossPointSettings.h"
#include "EpubReaderActivity.h"
#include "ReaderUtils.h"
#include "RecentBooksStore.h"
#include "components/UITheme.h"
#include "fontIds.h"

XoPrepareActivity::XoPrepareActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::shared_ptr<Epub> book)
    : Activity("XoPrepare", renderer, mappedInput), overReader_(true), recent_(false), epub_(std::move(book)) {}

XoPrepareActivity::XoPrepareActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                     std::vector<std::string> paths, const bool recent)
    : Activity("XoPrepare", renderer, mappedInput), overReader_(false), recent_(recent), paths_(std::move(paths)) {}

std::unique_ptr<XoPrepareActivity> XoPrepareActivity::forRecentBooks(GfxRenderer& renderer,
                                                                     MappedInputManager& mappedInput) {
  std::vector<std::string> paths;
  for (const RecentBook& book : RECENT_BOOKS.getBooks()) {
    if (FsHelpers::hasEpubExtension(book.path) && !RecentBooksStore::isMissing(book)) paths.push_back(book.path);
  }
  return std::unique_ptr<XoPrepareActivity>(new (std::nothrow)
                                                XoPrepareActivity(renderer, mappedInput, std::move(paths), true));
}

std::unique_ptr<XoPrepareActivity> XoPrepareActivity::forBook(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                                              const std::string& path) {
  return std::unique_ptr<XoPrepareActivity>(new (std::nothrow) XoPrepareActivity(renderer, mappedInput, {path}, false));
}

void XoPrepareActivity::onEnter() {
  Activity::onEnter();
  if (overReader_) {
    book_ = XoReaderBook::current();
    if (book_ == nullptr) finished_ = true;
  } else {
    // The page size and the margins of the reader.
    ReaderUtils::applyOrientation(renderer, SETTINGS.orientation);
  }
  requestUpdate();
}

void XoPrepareActivity::onExit() {
  Activity::onExit();
  closeBook();
  if (!overReader_) renderer.setOrientation(GfxRenderer::Orientation::Portrait);
}

void XoPrepareActivity::closeBook() {
  if (book_ != nullptr) book_->endPrepare();
  book_ = nullptr;
  if (!overReader_) {
    XoReaderBook::close();
    epub_.reset();
  }
}

void XoPrepareActivity::loop() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back) ||
      (finished_.load() && mappedInput.wasReleased(MappedInputManager::Button::Confirm))) {
    stop_ = true;
    finish();
    return;
  }
  if (!finished_.load() && !stop_.load() && !RenderLock::peek()) requestUpdate();
}

void XoPrepareActivity::render(RenderLock&&) {
  if (stop_.load()) return;
  if (finished_.load()) {
    draw();
    return;
  }
  if (!drawn_) {
    draw();
    return;
  }
  step();
}

bool XoPrepareActivity::openNextBook() {
  while (opened_ < paths_.size() && worked_ < kBooksAtOnce && !stop_.load()) {
    bookIndex_ = opened_++;
    const std::string& path = paths_[bookIndex_];
    epub_ = std::shared_ptr<Epub>(makeUniqueNoThrow<Epub>(path, "/.crosspoint").release());
    bool ok = false;
    if (epub_) {
      GfxRenderer::FrameBufferLoan loan(renderer);
      ok = epub_->load(true, true);
    }
    if (ok) {
      int top, right, bottom, left;
      EpubReaderActivity::pageMargins(renderer, false, &top, &right, &bottom, &left);
      book_ = EpubReaderActivity::openBookXo(path, renderer, top, right, bottom, left);
    }
    chapter_ = 0;
    images_ = false;
    working_ = false;
    if (book_ != nullptr) return true;
    LOG_ERR("XO", "[PREP] cannot open %s", path.c_str());
    ++failed_;
    closeBook();
  }
  return false;
}

void XoPrepareActivity::step() {
  if (book_ == nullptr) {
    if (overReader_ || !openNextBook()) {
      finished_ = true;
      draw();
    }
    return;
  }
  const auto stop = [this] { return stop_.load() || RenderLock::contended(); };
  const int chapters = static_cast<int>(book_->reader().chapterCount());
  // Chapters that are ready take no time: go to the next one with work.
  while (chapter_ < chapters && !stop()) {
    book_->chapter(static_cast<size_t>(chapter_));
    const auto c = static_cast<size_t>(chapter_);
    if (!(images_ ? book_->reader().prepared(c) : book_->reader().textPrepared(c))) break;
    ++chapter_;
  }
  if (stop()) return;
  if (chapter_ >= chapters && !images_) {
    images_ = true;  // Cancel from here on loses only images
    chapter_ = 0;
    if (working_) drawn_ = false;
    return;
  }
  if (chapter_ >= chapters) {
    int missing = 0;
    for (int c = 0; c < chapters; ++c) missing += !book_->reader().textPrepared(static_cast<size_t>(c));
    LOG_INF("XO", "[PREP] book %u ready: %d chapters, %d of them without pages", static_cast<unsigned>(bookIndex_), chapters,
            missing);
    if (overReader_) {
      book_->endPrepare();
      finished_ = true;
      draw();
    } else {
      closeBook();
    }
    return;
  }
  if (!working_) {
    working_ = true;
    ++worked_;
    drawn_ = false;  // show its title: a book that is ready shows nothing
    return;
  }
  const size_t from = chapter_ > 0 ? epub_->getCumulativeSpineItemSize(chapter_ - 1) : 0;
  const bool large = epub_->getCumulativeSpineItemSize(chapter_) - from > kLargeChapter;
  if (millis() - drawnMs_ > (large ? kDrawEveryMs / 4 : kDrawEveryMs)) draw();
  const bool done = book_->prepareChapter(renderer, static_cast<size_t>(chapter_), stop, images_);
  if (book_->wantsFonts()) {  // a backup font needs an index: the open book leaves no memory for it
    const std::string path = book_->path();
    int top, right, bottom, left;
    EpubReaderActivity::pageMargins(renderer, false, &top, &right, &bottom, &left);
    XoReaderBook::close();
    book_ = EpubReaderActivity::openBookXo(path, renderer, top, right, bottom, left);
    if (book_ == nullptr) finished_ = true;
    draw();
    return;
  }
  if (done) ++chapter_;
}

void XoPrepareActivity::draw() {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int width = renderer.getScreenWidth();
  const int side = metrics.contentSidePadding;
  const int line = renderer.getLineHeight(UI_10_FONT_ID) + metrics.verticalSpacing;
  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, width, metrics.headerHeight},
                 recent_ ? tr(STR_PREPARE_BOOKS) : tr(STR_PREPARE_BOOK));
  int y = renderer.getScreenHeight() / 3;
  char text[64];
  if (finished_.load()) {
    const char* message = tr(STR_PREPARE_DONE);
    if (recent_ && paths_.empty()) {
      message = tr(STR_PREPARE_NONE);
    } else if (failed_ > 0 && worked_ == 0) {
      message = nullptr;  // only the line about the books that did not open
    } else if (recent_ && worked_ == 0) {
      message = tr(STR_PREPARE_ALL_READY);
    }
    if (message != nullptr) renderer.drawCenteredText(UI_12_FONT_ID, y, message, true, EpdFontFamily::BOLD);
    if (failed_ > 0) {
      snprintf(text, sizeof(text), tr(STR_PREPARE_FAILED), static_cast<int>(failed_));
      renderer.drawCenteredText(UI_10_FONT_ID, y + 2 * line, text);
    }
  } else {
    if (epub_ && (overReader_ || working_)) {
      UITheme::drawCenteredWrappedText(renderer, Rect{side, y - 3 * line, width - 2 * side, 3 * line}, UI_12_FONT_ID,
                                       epub_->getTitle().c_str(), 2, true, EpdFontFamily::BOLD);
      y += line;
      const int chapters = epub_->getSpineItemsCount();
      snprintf(text, sizeof(text), images_ ? tr(STR_PREPARE_IMAGES_N) : tr(STR_PREPARE_CHAPTER_N),
               std::min(chapter_ + 1, chapters), chapters);
      renderer.drawCenteredText(UI_10_FONT_ID, y, text);
      y += line;
      const size_t done = chapter_ > 0 ? epub_->getCumulativeSpineItemSize(chapter_ - 1) : 0;
      GUI.drawProgressBar(renderer, Rect{side, y, width - 2 * side, metrics.progressBarHeight}, done,
                          std::max<size_t>(epub_->getBookSize(), 1));
      y += metrics.progressBarHeight + 3 * line;
    }
    if (recent_ && worked_ > 0) {
      snprintf(text, sizeof(text), tr(STR_PREPARE_BOOK_N), static_cast<int>(worked_));
      renderer.drawCenteredText(UI_10_FONT_ID, y, text);
      y += line;
    }
    renderer.drawCenteredText(UI_10_FONT_ID, y, tr(STR_PREPARE_NOTE));
  }
  const auto labels = mappedInput.mapLabels(finished_.load() ? tr(STR_BACK) : tr(STR_CANCEL), "", "", "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer();
  drawn_ = true;
  drawnMs_ = millis();
}

#endif  // XO_ENGINE
