#if XO_ENGINE
#include "XoMarks.h"

#include <Epub.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <LibraryBuilder.h>
#include <LibraryIndexFile.h>
#include <Logging.h>
#include <Memory.h>
#include <XoBooks.h>
#include <XoCorrections.h>
#include <XoCrossInk.h>
#include <XoNextBook.h>

#include <algorithm>

#include "CrossPointSettings.h"
#include "RecentBooksStore.h"
#include "XoLibraryBuild.h"
#include "activities/reader/XoReaderBook.h"
#include "components/UITheme.h"
#include "util/BookProgress.h"
#include "util/NextBookFinder.h"

using xolib::Shelf;
using xolib::ShelfMark;

namespace {

uint64_t hashOf(const std::string& path) { return library::clixPathHash(path.data(), path.size()); }

void change(const std::string& path, const std::function<void(ShelfMark&)>& how) {
  if (!Shelf::change(hashOf(path), how)) LOG_ERR("LIB", "shelf.bin cannot be written");
}

}  // namespace

void xoKeepPlace(const std::string& path, const int percent, const bool lastPage) {
  if (percent < 0) return;
  change(path, [&](ShelfMark& m) {
    if (!(m.finished() && lastPage)) m.percent = static_cast<uint8_t>(std::min(percent, 100));
  });
}

void xoMarkMoved(const std::string& from, const std::string& to) {
  xolib::Stats::move(hashOf(from), hashOf(to));
  const uint64_t hash = hashOf(from);
  ShelfMark mark;
  bool known = false;
  Shelf::find(&hash, &mark, 1, &known);
  if (!known) return;
  change(to, [&](ShelfMark& m) { m = mark; });
  Shelf::forget(hash);
}

namespace {
constexpr const char* kChapterFile = "/.crosspoint/xo/chapter.txt";  // the path, then the title
}

void xoKeepChapter(const std::string& path, const std::string& title) {
  const std::string text = path + "\n" + title;
  if (Storage.readFile(kChapterFile) == text.c_str()) return;
  Storage.mkdir("/.crosspoint/xo");
  if (!Storage.writeFile(kChapterFile, text.c_str())) LOG_ERR("LIB", "chapter.txt cannot be written");
}

std::string xoChapterOf(const std::string& path) {
  const std::string text = Storage.readFile(kChapterFile).c_str();
  const size_t end = path.size();
  return text.size() > end && text.compare(0, end, path) == 0 && text[end] == '\n' ? text.substr(end + 1) : std::string();
}

namespace xoReading {

namespace {
// The time from CrossInk, once for the sums and once for each book.
void takeOldTotals() {
  if (!xolib::Stats::wantsOldTotals()) return;
  const auto old = xolib::crossInk::allBooks();
  xolib::Stats::takeOldTotals(old.seconds, old.sessions, old.finished);
  if (old.found) LOG_INF("LIB", "reading time of CrossInk: %u s", static_cast<unsigned>(old.seconds));
}

void takeOldBook(const std::string& path, const int percent) {
  const uint64_t hash = hashOf(path);
  if (!xolib::Stats::wantsOldBook(hash)) return;
  const std::string start = FsHelpers::hasXtcExtension(path) ? "/.crosspoint/xtc_" : "/.crosspoint/epub_";
  // The number of today's CrossInk, and the one of older versions and of CrossPoint.
  auto old = xolib::crossInk::oneBook(start + std::to_string(xolib::crossInk::folderNumber(path)));
  const auto older = xolib::crossInk::oneBook(start + std::to_string(std::hash<std::string>{}(path)));
  if (older.found && (!old.found || older.seconds > old.seconds)) old = older;
  xolib::Stats::takeOldBook(hash, old.seconds, static_cast<uint16_t>(old.found && percent > 0 ? std::min(percent, 100) * 100 : 0));
  if (old.finished == 0) return;
  ShelfMark mark;
  Shelf::find(&hash, &mark, 1);
  if (!mark.opened()) xoKeepPlace(path, 100, true);
  if (!mark.opened() || mark.finished()) xolib::Stats::oldBookIsOnShelf();
}
}  // namespace

void add(const std::string& path, const uint32_t seconds, const uint16_t gained) {
  takeOldTotals();
  if (seconds != 0) takeOldBook(path, -1);
  if (seconds != 0 && !xolib::Stats::add(hashOf(path), seconds, gained)) LOG_ERR("LIB", "stats.bin cannot be written");
}

Times of(const std::string& path, const int percent) {
  Times times;
  takeOldTotals();
  if (!path.empty()) takeOldBook(path, percent);
  times.totals = xolib::Stats::totals();
  times.finished = times.totals.oldFinished;
  times.all = (times.totals.seconds + 30) / 60;
  times.average = times.totals.averageMinutes();
  if (!path.empty()) {
    const auto book = xolib::Stats::book(hashOf(path));
    times.book = (book.seconds + 30) / 60;
    if (percent >= 0 && percent < 100) times.minutesLeft = book.minutesLeft(percent * 100);
  }
  Shelf::each([&](uint64_t, const ShelfMark& m) { times.finished += m.finished() ? 1 : 0; });
  return times;
}

std::string text(const uint32_t minutes) {
  char out[48];
  if (minutes < 60) snprintf(out, sizeof(out), tr(STR_MINUTES), static_cast<int>(minutes));
  else if (minutes >= 600 || minutes % 60 == 0) snprintf(out, sizeof(out), tr(STR_HOURS), static_cast<int>((minutes + 30) / 60));
  else snprintf(out, sizeof(out), tr(STR_HOURS_MINUTES), static_cast<int>(minutes / 60), static_cast<int>(minutes % 60));
  return out;
}

}  // namespace xoReading

void xoForgetMark(const std::string& path) { Shelf::forget(hashOf(path)); }

void xoClearCacheKeepPlace(const std::string& path) {
  if (!FsHelpers::hasReflowableBookExtension(path)) return;
  const auto epub = makeUniqueNoThrow<Epub>(path, "/.crosspoint");
  if (!epub) return;
  const std::string file = epub->getCachePath() + "/progress.bin";
  uint8_t place[32];
  int size = 0;
  if (HalFile in = Storage.open(file.c_str()); in) {
    size = in.read(place, sizeof(place));
    in.close();
  }
  epub->clearCache();
  epub->setupCacheDir();
  if (size > 0) {
    HalFile out = Storage.open(file.c_str(), O_RDWR | O_CREAT | O_TRUNC);
    if (!out || out.write(place, static_cast<size_t>(size)) != static_cast<size_t>(size)) LOG_ERR("LIB", "the place is lost: %s", path.c_str());
    if (out) out.close();
  }
  XoReaderBook::deleteCache(path);
}

void xoMarkRecentBooks(GfxRenderer& renderer) {
  const auto& books = RECENT_BOOKS.getBooks();
  const size_t count = std::min<size_t>(books.size(), RecentBooksStore::MAX_RECENT_BOOKS);
  uint64_t hashes[RecentBooksStore::MAX_RECENT_BOOKS];
  ShelfMark marks[RecentBooksStore::MAX_RECENT_BOOKS];
  bool known[RecentBooksStore::MAX_RECENT_BOOKS];
  for (size_t i = 0; i < count; ++i) hashes[i] = hashOf(books[i].path);
  Shelf::find(hashes, marks, count, known);
  const auto missing = std::count(known, known + count, false);
  if (missing == 0) return;
  if (missing > 2) GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
  const uint32_t start = millis();
  for (size_t i = 0; i < count; ++i) {
    if (known[i]) continue;
    const int percent = loadBookProgress(books[i].path);
    // Also without a place: the next opening of the Library does not look again.
    change(books[i].path, [&](ShelfMark& m) { m.percent = percent >= 0 ? static_cast<uint8_t>(std::min(percent, 100)) : ShelfMark::kUnknown; });
  }
  LOG_INF("LIB", "places of %d recent books: %u ms", static_cast<int>(missing), static_cast<unsigned>(millis() - start));
}

std::vector<XoSuggestion> xoSuggestBooks(const std::string& current, const size_t most) {
  constexpr size_t kByAuthor = xolib::NextBooks::kByAuthor, kInProgress = 2;
  const uint32_t start = millis();
  std::vector<XoSuggestion> out;
  out.reserve(most);
  const auto add = [&](XoSuggestion s) {
    if (out.size() >= most || s.path.empty() || s.path == current || !Storage.exists(s.path.c_str()) ||
        std::any_of(out.begin(), out.end(), [&](const XoSuggestion& o) { return o.path == s.path; })) {
      return false;
    }
    out.push_back(std::move(s));
    return true;
  };

  // The books that were read to the end: a part of each hash is enough.
  std::unique_ptr<uint32_t[]> finished;
  size_t finishedCount = 0;
  Shelf::each([&](uint64_t, const ShelfMark& m) { finishedCount += m.finished(); });
  if (finishedCount > 0) finished = makeUniqueNoThrow<uint32_t[]>(finishedCount);
  if (finished) {
    size_t n = 0;
    Shelf::each([&](const uint64_t hash, const ShelfMark& m) {
      if (m.finished() && n < finishedCount) finished[n++] = static_cast<uint32_t>(hash);
    });
    finishedCount = n;
    std::sort(finished.get(), finished.get() + n);
  }
  const auto isFinished = [&](const uint64_t hash) {
    return finished && std::binary_search(finished.get(), finished.get() + finishedCount, static_cast<uint32_t>(hash));
  };

  // 1. The next book of the series, 2. books of the same author. Without the files of
  // the Library (it was never open): only the others.
  library::LibraryIndexFile index;
  xolib::BooksFile books;
  auto entry = makeUniqueNoThrow<xolib::BookEntry>();
  const bool library = entry && index.open(library::libraryIndexPath()) && books.open() && books.count() == index.bookCount();
  const auto pathOf = [&](const uint16_t b) {
    library::ClixRecord record{};
    std::string path;
    // The place in both files must be the same book.
    if (!index.readRecord(b, record) || !index.readPath(record, path) || hashOf(path) != entry->pathHash) path.clear();
    return path;
  };
  const xolib::ListSettings sorted = xoListSettings();
  const auto describe = [&](XoSuggestion& s, const bool series) {
    const xolib::BookDetails& d = entry->shown;
    s.title = xolib::articleName(d.title, d.language, static_cast<xolib::ArticleSort>(sorted.titleSort));
    s.detail = series ? xolib::articleName(d.series, d.language, static_cast<xolib::ArticleSort>(sorted.seriesSort)) + " " + xolib::seriesNumberText(d.number)
                      : xolib::shownAuthors(xolib::textOf(d).author);
  };
  if (library) {
    const xolib::NextBooks next = xolib::findNextBooks(books, hashOf(current), isFinished);
    const auto addBook = [&](const uint16_t b, const bool series) {
      if (b >= books.count() || !books.read(b, *entry)) return;
      XoSuggestion s;
      s.path = pathOf(b);
      describe(s, series);
      add(std::move(s));
    };
    addBook(next.series, true);
    for (size_t i = 0; i < kByAuthor; ++i) addBook(next.author[i], false);
  }

  // 3. Books in progress, the last one first.
  {
    const auto& recent = RECENT_BOOKS.getBooks();
    const size_t count = std::min<size_t>(recent.size(), RecentBooksStore::MAX_RECENT_BOOKS);
    uint64_t hashes[RecentBooksStore::MAX_RECENT_BOOKS];
    ShelfMark marks[RecentBooksStore::MAX_RECENT_BOOKS];
    for (size_t i = 0; i < count; ++i) hashes[i] = hashOf(recent[i].path);
    Shelf::find(hashes, marks, count);
    size_t added = 0;
    for (size_t i = 0; i < count && added < kInProgress; ++i) {
      if (marks[i].opened() && marks[i].percent > 0 && !marks[i].finished()) added += add({recent[i].path, recent[i].title, recent[i].author, {}});
    }
  }

  // 4. The next files of the folder.
  const size_t firstFile = out.size();
  if (out.size() < most) {
    const size_t slash = current.find_last_of('/');
    const std::string folder = slash == std::string::npos ? "/" : current.substr(0, slash + 1);
    // Some of them can be in the list or finished.
    for (const std::string& name : NextBookFinder::findNextBooks(current, 2 * most)) {
      if (!isFinished(hashOf(folder + name))) add({folder + name, name.substr(0, name.rfind('.')), {}, {}});
    }
  }
  if (library && firstFile < out.size()) {
    for (uint16_t b = 0; b < books.count(); ++b) {
      if (b % 32 == 31) delay(1);
      if (!books.read(b, *entry)) continue;
      for (size_t i = firstFile; i < out.size(); ++i) {
        if (hashOf(out[i].path) == entry->pathHash) describe(out[i], false);
      }
    }
  }

  for (XoSuggestion& s : out) {
    const uint64_t hash = hashOf(s.path);
    ShelfMark mark;
    Shelf::find(&hash, &mark, 1);
    if (mark.opened()) s.progress = std::to_string(mark.percent) + "%";
  }
  LOG_INF("LIB", "books after the last page: %u, %u ms", static_cast<unsigned>(out.size()), static_cast<unsigned>(millis() - start));
  return out;
}
#endif  // XO_ENGINE
