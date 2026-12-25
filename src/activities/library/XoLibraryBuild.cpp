#if XO_ENGINE
#include "XoLibraryBuild.h"

#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <LibraryBuilder.h>
#include <LibraryIndexFile.h>
#include <Logging.h>
#include <XoCorrections.h>
#include <XoReadDetails.h>

#include <algorithm>

#include "CrossPointSettings.h"
#include "components/UITheme.h"

xolib::ListSettings xoListSettings() {
  return {std::min<uint8_t>(SETTINGS.libraryAuthorSort, xolib::AUTHOR_SORT_COUNT - 1),
          std::min<uint8_t>(SETTINGS.librarySeriesSort, xolib::ARTICLE_SORT_COUNT - 1),
          std::min<uint8_t>(SETTINGS.libraryTitleSort, xolib::ARTICLE_SORT_COUNT - 1)};
}

bool xoBuildLibrary(GfxRenderer& renderer, const XoLibraryWork work) {
  const bool metadata = SETTINGS.libraryUseMetadata != 0;
  bool popup = false;
  Rect popupAt{};
  const auto showPopup = [&] {
    if (!popup) popupAt = GUI.drawPopup(renderer, tr(STR_LIBRARY_REBUILDING));
    popup = true;
  };

  // 1. The books on the card.
  library::LibraryIndexFile index;
  const auto open = [&] { return index.open(library::libraryIndexPath()) && index.header().metadataEnabled == metadata; };
  const bool known = open();
  // A message costs a refresh of the screen, longer than a look at a few books.
  const bool quiet = work == XoLibraryWork::Check && known && index.bookCount() <= 200;
  if (work != XoLibraryWork::Missing || library::isLibraryIndexDirty() || !known) {
    index.close();
    if (!quiet) showPopup();
    library::BuildStats stats;
    if (!library::buildLibraryIndex("/", stats, metadata)) LOG_ERR("LIB", "index build failed");
    if (!open()) return false;
  }

  // 2. Their details. Without lists, the index is a new one: its books can be in other places.
  xolib::BooksFile books;
  uint32_t t0 = millis();
  if (!Storage.exists(xolib::kListsFile) || !books.open() || books.count() != index.bookCount()) {
    books.close();
    if (!quiet) showPopup();
    xolib::Corrections corrections;
    xolib::BooksBuild build;
    build.count = index.bookCount();
    build.source = [&](const uint16_t i, xolib::BookSource& s) {
      library::ClixRecord record{};
      if (!index.readRecord(i, record) || !index.readPath(record, s.path)) return false;
      s.size = record.fileSize;
      s.time = record.modificationTime;
      if (!index.readTitle(record, s.title) || s.title.empty()) {
        index.readName(record, s.title);
        const size_t dot = s.title.find_last_of('.');
        if (dot != std::string::npos && dot > 0) s.title.resize(dot);
      }
      index.readSourceAuthor(record, s.author);
      return !index.ioFailed();
    };
    if (metadata) build.readDetails = xolib::readEpubDetails;
    if (corrections.load()) build.corrections = &corrections;
    // Each step of the bar is a refresh of the screen: only for much work.
    uint16_t shownAt = 0;
    build.progress = [&](const uint16_t done) {
      if (build.read >= 3) showPopup();
      if (build.read < shownAt + 40 || build.count == 0) return;
      shownAt = build.read;
      GUI.fillPopupProgress(renderer, popupAt, done * 100 / build.count);
    };
    const bool ok = xolib::buildBooks(build);
    if (ok) corrections.finish();
    LOG_INF("LIB", "books.bin: %u books, %u read, %u known, %s, %u ms", static_cast<unsigned>(build.count), static_cast<unsigned>(build.read),
            static_cast<unsigned>(build.reused), ok ? "ok" : "FAILED", static_cast<unsigned>(millis() - t0));
    Storage.remove(xolib::kListsFile);  // of other books
    if (!ok || !books.open()) return false;
  }

  // 3. The sequence of authors, series and titles.
  xolib::Lists lists;
  if (lists.open(xoListSettings(), books.stamp())) return true;
  books.close();
  if (!quiet) showPopup();
  t0 = millis();
  const bool ok = xolib::Lists::build(xoListSettings());
  LOG_INF("LIB", "lists.bin: %s, %u ms", ok ? "ok" : "FAILED", static_cast<unsigned>(millis() - t0));
  return ok;
}
#endif
