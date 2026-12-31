#if XO_ENGINE
#include "XoLibraryActivity.h"

#include <BoardConfig.h>
#include <FreeInkUIIcon.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <LibraryBuilder.h>
#include <LibraryText.h>
#include <Logging.h>
#include <Memory.h>
#include <Utf8.h>
#include <XoCorrections.h>

#include <algorithm>
#include <cstdio>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "XoEditDetailsActivity.h"
#include "XoLibraryBuild.h"
#include "XoMarks.h"
#include "activities/reader/XoPrepareActivity.h"
#include "activities/util/ConfirmationActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "components/UITheme.h"
#include "components/icons/headerIcons.h"
#include "components/icons/listIcons.h"
#include "components/icons/search32.h"
#include "fontIds.h"
#include "util/BookCacheUtils.h"
#include "util/BookProgress.h"

namespace fui = freeink::ui;

namespace {
constexpr int kSidePadding = 12;
// "Automatic": letters show when the names need more than about one screen.
constexpr int kOneScreen = 12;

int cornerClearance() {
  const auto& board = BoardConfig::ACTIVE;
  return board.bottomCornerRadius != 0 ? board.bottomCornerRadius : board.cornerRadius;
}

std::string authorsOf(const xolib::BookDetails& d) { return xolib::shownAuthors(xolib::textOf(d).author); }
}  // namespace

XoLibraryActivity::XoLibraryActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const int tab)
    : UiTabListActivity("Library", renderer, mappedInput, true), startTab_(tab) {
  tabPillMaxPad = 0;  // the names and the arrow need the whole width
}

// --- files -------------------------------------------------------------------

void XoLibraryActivity::closeFiles() {
  lists_.close();
  books_.close();
  index_.close();
}

bool XoLibraryActivity::openLists() {
  return index_.isOpen() && Storage.exists(xolib::kListsFile) && books_.open() && books_.count() == index_.bookCount() &&
         lists_.open(xoListSettings(), books_.stamp());
}

void XoLibraryActivity::openFiles() {
  const auto open = [this] {
    return !library::isLibraryIndexDirty() && index_.open(library::libraryIndexPath()) &&
           index_.header().metadataEnabled == (SETTINGS.libraryUseMetadata != 0) && openLists();
  };
  if (open()) return;
  closeFiles();
  xoBuildLibrary(renderer, XoLibraryWork::Missing);
  if (open()) return;
  LOG_ERR("LIB", "no sorted lists");
  lists_.close();
  if (!index_.isOpen() && !index_.open(library::libraryIndexPath())) LOG_ERR("LIB", "cannot open library index");
}

void XoLibraryActivity::refreshLibrary(const bool walk) {
  RenderLock lock(*this);
  closeFiles();
  if (walk) xoBuildLibrary(renderer, XoLibraryWork::Refresh);
  openFiles();
  resolvePinned();
  search();
  const Place old = places_[tab_];
  for (int t = 0; t < kTabs; ++t) places_[t].started = false;
  startTab(tab_);
  restore(old);
  keepSelection();
  requestUpdate(true);
}

void XoLibraryActivity::onEnter() {
  // The render task must not read the files before they are in place.
  RenderLock lock(*this);
  UiTabListActivity::onEnter();
  app.on(ACTION_SEARCH, &XoLibraryActivity::searchAction, this);
  app.on(ACTION_REBUILD, &XoLibraryActivity::rebuildAction, this);
  app.on(ACTION_BACK, &XoLibraryActivity::backAction, this);
  if (RECENT_BOOKS.pruneMissing()) RECENT_BOOKS.saveToFile();
  // Nothing tells the X4 that books came with the card from a computer. The card
  // changes while the X4 is off or sleeps, so one look after each start is enough.
  static bool checked = false;
  if (!checked) {
    checked = true;
    closeFiles();
    const uint32_t start = millis();
    xoBuildLibrary(renderer, XoLibraryWork::Check);
    LOG_INF("LIB", "first look at the card after the start: %u ms", static_cast<unsigned>(millis() - start));
  }
  xoMarkRecentBooks(renderer);
  openFiles();
  resolvePinned();
  tab_ = std::clamp(startTab_, 0, kTabs - 1);
  startTab(tab_);
  activeNav().selected = startTab_ < 0 && listCount() > 0 ? 1 : 0;
  updateHeader();
  lockConfirm_ = mappedInput.isPressed(MappedInputManager::Button::Confirm);
  requestUpdate(true);
}

void XoLibraryActivity::onExit() {
  closeFiles();
  Activity::onExit();
}

// --- where the reader is -------------------------------------------------------

bool XoLibraryActivity::descending(const int tab) const {
  switch (tab) {
    case kAuthor: return SETTINGS.libraryAuthorDesc != 0;
    case kSeries: return SETTINGS.librarySeriesDesc != 0;
    case kName: return SETTINGS.libraryTitleDesc != 0;
    default: return recentDescending_;
  }
}

void XoLibraryActivity::setDescending(const int tab, const bool on) {
  switch (tab) {
    case kAuthor: SETTINGS.libraryAuthorDesc = on; break;
    case kSeries: SETTINGS.librarySeriesDesc = on; break;
    case kName: SETTINGS.libraryTitleDesc = on; break;
    default: recentDescending_ = on; return;
  }
  SETTINGS.saveToFile();
}

void XoLibraryActivity::startTab(const int tab) {
  Place& p = places_[tab];
  if (p.started) return;
  p.started = true;
  if (tab == kRecent) {
    p.view = View::Recent;
  } else if (tab == kName) {
    p.view = View::Titles;
  } else {
    const xolib::List l = tab == kAuthor ? xolib::List::Authors : xolib::List::Series;
    const int names = lists_.isOpen() ? lists_.groupCount(l) : 0;
    const bool letters = SETTINGS.libraryLetters == CrossPointSettings::LETTERS_ALWAYS ||
                         (SETTINGS.libraryLetters != CrossPointSettings::LETTERS_NEVER && names > kOneScreen);
    p.view = letters ? View::Letters : View::Names;
    p.letter = {0, 0, static_cast<uint16_t>(names)};
  }
}

void XoLibraryActivity::restore(const Place& old) {
  Place& p = places_[tab_];
  if (tab_ != kAuthor && tab_ != kSeries) return;
  const int selected = activeNav().selected;
  if (p.view == View::Letters && old.view != View::Letters) {
    xolib::Lists::Letter letter{};
    for (int row = 0; row < lists_.letterCount(list()); ++row) {
      if (!lettersRow(row, letter) || std::max<uint32_t>(letter.letter, 1) != old.letter.letter) continue;
      p.above[0].reset(row + 1);
      p.letter = letter;
      p.letter.letter = old.letter.letter;
      p.view = View::Names;
      break;
    }
  }
  if (p.view == View::Names && old.view == View::Books) {
    xolib::Lists::Group name{};
    for (int row = 0; row < p.letter.count; ++row) {
      if (!namesRow(row, name) || name.name != old.name.name || name.letter != old.name.letter) continue;
      p.above[1].reset(row + 1);
      p.name = name;
      p.view = View::Books;
      break;
    }
  }
  if (p.view != old.view) activeNav().reset(selected > 0 ? 1 : 0);
}

// Z to A turns the letters and the names, never the books of a name. Books without
// an author stay at the end.
int XoLibraryActivity::placeOf(const int row, const int count, const bool lastStays) const {
  if (!descending(tab_)) return row;
  const int turned = count - (lastStays ? 1 : 0);
  return row < turned ? turned - 1 - row : row;
}

bool XoLibraryActivity::lettersRow(const int row, xolib::Lists::Letter& out) {
  const int count = lists_.letterCount(list());
  xolib::Lists::Letter last{};
  const bool stays = count > 1 && lists_.letter(list(), static_cast<uint16_t>(count - 1), last) && last.letter == xolib::kNoAuthor;
  return row >= 0 && row < count && lists_.letter(list(), static_cast<uint16_t>(placeOf(row, count, stays)), out);
}

bool XoLibraryActivity::namesRow(const int row, xolib::Lists::Group& out) {
  const auto& range = places_[tab_].letter;
  xolib::Lists::Group last{};
  const bool stays = range.count > 1 && lists_.group(list(), static_cast<uint16_t>(range.first + range.count - 1), last) && last.letter == xolib::kNoAuthor;
  return row >= 0 && row < range.count && lists_.group(list(), static_cast<uint16_t>(range.first + placeOf(row, range.count, stays)), out);
}

void XoLibraryActivity::goInto(const View next, const int saveAt) {
  places_[tab_].above[saveAt] = activeNav();
  places_[tab_].view = next;
  auto& nav = activeNav();
  nav.reset(1);
  updateHeader();
  requestUpdate();
}

bool XoLibraryActivity::goUp() {
  Place& p = places_[tab_];
  if (p.view == View::Books) {
    p.view = View::Names;
    activeNav() = p.above[1];
  } else if (p.view == View::Names && lists_.isOpen() && p.letter.letter != 0 && p.above[0].selected > 0) {
    p.view = View::Letters;
    activeNav() = p.above[0];
  } else if (p.view == View::Letters && tab_ == kName) {
    p.view = View::Titles;
    activeNav() = p.above[0];
  } else {
    return false;
  }
  updateHeader();
  requestUpdate();
  return true;
}

std::string XoLibraryActivity::letterText(const uint32_t letter) {
  if (letter == xolib::kNoAuthor) return tr(STR_LIBRARY_UNKNOWN_AUTHOR);
  std::string out;
  if (letter == 0 || letter == 1) return "#";
  utf8AppendCodepoint(letter, out);
  return out;
}

void XoLibraryActivity::updateHeader() {
  const Place& p = places_[tab_];
  if (!query_.empty()) header_ = "“" + query_ + "”";
  else if (p.view == View::Books) header_ = p.name.letter == xolib::kNoAuthor ? std::string(tr(STR_LIBRARY_UNKNOWN_AUTHOR)) : p.name.name;
  else if (p.view == View::Names && p.letter.letter != 0) header_ = letterText(p.letter.letter);
  else header_ = tr(STR_LIBRARY);
}

int XoLibraryActivity::listCount() const {
  switch (view()) {
    case View::Found: return foundCount_;
    case View::Letters: return lists_.letterCount(list());
    case View::Names: return lists_.isOpen() ? places_[tab_].letter.count : 0;
    case View::Books: return places_[tab_].name.count;
    case View::Titles: return lists_.rowCount(xolib::List::Titles);
    case View::Recent: break;
  }
  if (openedOnly()) return pinnedTotal_;
  const int pinned = pinnedCount();
  return static_cast<int>(index_.bookCount()) + (pinned > 0 ? pinned - overlapCount_ : 0);
}

int XoLibraryActivity::bookAt(const int row) {
  uint16_t b = xolib::kMaxBooks;
  switch (view()) {
    case View::Found:
      if (row >= 0 && row < foundCount_) b = found_[row];
      break;
    case View::Books:
      b = lists_.rowBook(list(), static_cast<uint16_t>(places_[tab_].name.first + row));
      break;
    case View::Titles:
      b = lists_.rowBook(xolib::List::Titles, static_cast<uint16_t>(placeOf(row, listCount(), false)));
      break;
    case View::Recent:
      if (row >= pinnedCount()) b = index_.ordinalForRow(recentDescending_ ? library::SortOrder::RecentDesc : library::SortOrder::RecentAsc, static_cast<uint16_t>(recentRow(row)));
      break;
    default:
      break;
  }
  return b < index_.bookCount() ? b : -1;
}

// --- recent books -----------------------------------------------------------------

bool XoLibraryActivity::openedOnly() const { return SETTINGS.libraryRecentOpenedOnly != 0 && view() == View::Recent; }

int XoLibraryActivity::pinnedCount() const {
  if (openedOnly()) return pinnedTotal_;
  return view() == View::Recent && recentDescending_ ? pinnedTotal_ : 0;
}

const RecentBook* XoLibraryActivity::storeBook(const int row) const {
  const auto& books = RECENT_BOOKS.getBooks();
  const int count = std::min(static_cast<int>(books.size()), static_cast<int>(pinnedTotal_));
  if (row < 0 || row >= count) return nullptr;
  return &books[static_cast<size_t>(recentDescending_ ? row : count - 1 - row)];
}

void XoLibraryActivity::resolvePinned() {
  const auto& books = RECENT_BOOKS.getBooks();
  pinnedTotal_ = static_cast<uint8_t>(std::min<size_t>(books.size(), RecentBooksStore::MAX_RECENT_BOOKS));
  for (int i = 0; i < pinnedTotal_; ++i) pinnedAscRows_[i] = 0xFFFF;
  if (pinnedTotal_ > 0 && index_.isOpen()) {
    library::BookIdentity identities[RecentBooksStore::MAX_RECENT_BOOKS];
    for (int i = 0; i < pinnedTotal_; ++i) {
      const std::string& path = books[static_cast<size_t>(i)].path;
      identities[i] = {library::clixPathHash(path.data(), path.size()), 0};
      HalFile file;
      if (Storage.openFileForRead("LIB", path.c_str(), file)) identities[i].fileSize = static_cast<uint32_t>(file.fileSize());
    }
    if (!index_.recentRowsFor(identities, pinnedTotal_, pinnedAscRows_)) pinnedTotal_ = 0;  // better none than each twice
  }
  refreshOverlap();
}

void XoLibraryActivity::refreshOverlap() {
  overlapCount_ = 0;
  const int total = index_.bookCount();
  for (int i = 0; i < pinnedTotal_; ++i) {
    if (pinnedAscRows_[i] >= total) continue;
    overlapRows_[overlapCount_++] = static_cast<uint16_t>(recentDescending_ ? total - 1 - pinnedAscRows_[i] : pinnedAscRows_[i]);
  }
  std::sort(overlapRows_, overlapRows_ + overlapCount_);
}

int XoLibraryActivity::recentRow(const int entry) const {
  const int pinned = pinnedCount();
  if (pinned == 0) return entry;
  int row = entry - pinned;
  for (int i = 0; i < overlapCount_; ++i) {
    if (overlapRows_[i] <= row) ++row;
  }
  return row;
}

// --- actions --------------------------------------------------------------------------

void XoLibraryActivity::swallowHeldReleases() {
  lockConfirm_ = mappedInput.isPressed(MappedInputManager::Button::Confirm);
  lockBack_ = mappedInput.isPressed(MappedInputManager::Button::Back);
}

void XoLibraryActivity::keepSelection() {
  auto& nav = activeNav();
  if (nav.selected > listCount()) nav.selected = listCount();
  nav.followOnBuild = true;
  updateHeader();
}

std::string XoLibraryActivity::pathOf(const int row) {
  if (row < pinnedCount()) {
    const RecentBook* book = storeBook(row);
    return book != nullptr ? book->path : std::string();
  }
  const int b = bookAt(row);
  library::ClixRecord record{};
  std::string path;
  if (b < 0 || !index_.readRecord(static_cast<uint16_t>(b), record) || !index_.readPath(record, path)) return {};
  return path;
}

void XoLibraryActivity::openPath(const std::string& path) {
  if (path.empty()) return;
  app.clearTapFlash();
  closeFiles();
  onSelectBook(path);
}

void XoLibraryActivity::openBook(const int row) { openPath(pathOf(row)); }

// The render task reads the same files: whoever changes the view or reads rows holds the lock.
void XoLibraryActivity::activateIndex(const int row) {
  RenderLock lock(*this);
  if (row < 0 || row >= listCount()) return;
  Place& p = places_[tab_];
  if (view() == View::Letters) {
    xolib::Lists::Letter letter{};
    if (!lettersRow(row, letter)) return;
    if (tab_ == kName) {  // to the first book with this letter
      p.view = View::Titles;
      auto& nav = activeNav();
      const int first = descending(kName) ? listCount() - letter.first - letter.count : letter.first;
      nav.selected = first + 1;
      nav.top = first;
      nav.followOnBuild = true;
      updateHeader();
      requestUpdate();
      return;
    }
    p.letter = letter;
    if (letter.letter == 0) p.letter.letter = 1;  // "#": a letter was chosen
    goInto(View::Names, 0);
    return;
  }
  if (view() == View::Names) {
    xolib::Lists::Group name{};
    if (!namesRow(row, name)) return;
    p.name = std::move(name);
    return goInto(View::Books, 1);  // also for one book: a name never opens a book
  }
  openBook(row);
}

void XoLibraryActivity::onRowLongPress(const int row) {
  if (view() == View::Letters || view() == View::Names) activateIndex(row);
  else showOptions(row);
}

// Hold on a tab: what changes the whole list.
void XoLibraryActivity::showListOptions() {
  RenderLock lock(*this);
  const bool letters = view() == View::Titles;
  std::vector<const char*> texts = {tr(STR_SEARCH), tr(STR_LIBRARY_TURN)};
  if (letters) texts.push_back(tr(STR_LIBRARY_GO_TO_LETTER));
  texts.push_back(tr(STR_LIBRARY_REBUILD));
  app.clearTapFlash();
  popup_.show(tr(STR_LIBRARY), texts.data(), static_cast<int>(texts.size()), 0, [this, letters](const int i) {
    swallowHeldReleases();
    if (i == 0) openSearch();
    else if (i == 1) selectTab(tab_, true);
    else if (i == 2 && letters) {
      RenderLock lock(*this);
      goInto(View::Letters, 0);
    } else refreshLibrary(true);
  });
  popup_.asList(/*marks=*/false);
  requestUpdate();
}

void XoLibraryActivity::showOptions(const int row) {
  RenderLock lock(*this);
  if (row < 0 || row >= listCount()) return;
  std::string title;
  const std::string path = pathOf(row);
  const bool stored = row < pinnedCount();
  if (stored) title = storeBook(row) != nullptr ? storeBook(row)->title : std::string();
  else if (const int b = bookAt(row); b >= 0 && books_.read(static_cast<uint16_t>(b), entry_)) title = entry_.shown.title;
  if (path.empty()) return;

  int percent = -1;
  {
    const uint64_t hash = library::clixPathHash(path.data(), path.size());
    xolib::ShelfMark mark;
    xolib::Shelf::find(&hash, &mark, 1);
    if (mark.opened()) percent = mark.percent;
  }

  enum Choice { Open, Prepare, Letters, Edit, Finished, Unfinished, Search, Turn, Remove, ClearCache, Delete, Refresh };
  std::vector<const char*> texts;
  std::vector<Choice> choices;
  const auto add = [&](const Choice c, const char* text) { choices.push_back(c), texts.push_back(text); };
  if (SETTINGS.holdActions == 0 || mappedInput.hasTouch()) add(Open, tr(STR_OPEN));  // else the button says it
  add(percent == 100 ? Unfinished : Finished, percent == 100 ? tr(STR_MARK_UNFINISHED) : tr(STR_MARK_FINISHED));
  if (books_.isOpen()) add(Edit, tr(STR_EDIT_DETAILS));
  if (FsHelpers::hasEpubExtension(path)) add(Prepare, tr(STR_PREPARE_BOOK));
  if (stored) add(Remove, tr(STR_REMOVE_FROM_RECENTS));
  if (percent >= 0) add(ClearCache, tr(STR_DELETE_CACHE));
  if (SETTINGS.holdActions == 0) {  // the tabs cannot show them
    add(Search, tr(STR_SEARCH));
    add(Turn, tr(STR_LIBRARY_TURN));
    if (view() == View::Titles) add(Letters, tr(STR_LIBRARY_GO_TO_LETTER));
    add(Refresh, tr(STR_LIBRARY_REBUILD));
  }
  const std::string deleteText = std::string(tr(STR_DELETE)) + "…";  // it asks first
  add(Delete, deleteText.c_str());
  app.clearTapFlash();
  popup_.show("", title.c_str(), texts.data(), static_cast<int>(texts.size()), 0, [this, path, title, choices](const int i) {
    swallowHeldReleases();
    if (i < 0 || i >= static_cast<int>(choices.size())) return;
    switch (choices[static_cast<size_t>(i)]) {
      case Open: {
        RenderLock lock(*this);
        openPath(path);
        break;
      }
      case Letters: {
        RenderLock lock(*this);
        goInto(View::Letters, 0);
        break;
      }
      case Edit: editDetails(path); break;
      case Finished: xoKeepPlace(path, 100, true); requestUpdate(); break;
      case Unfinished: {
        xoForgetMark(path);  // else the old mark says 100 % again
        const int now = loadBookProgress(path);
        xoKeepPlace(path, now >= 0 ? std::min(now, 99) : 0, false);
        requestUpdate();
        break;
      }
      case Search: openSearch(); break;
      case Turn: selectTab(tab_, true); break;
      case ClearCache: {
        RenderLock lock(*this);
        xoClearCacheKeepPlace(path);
        requestUpdate();
        break;
      }
      case Remove: removeRecent(path, title); break;
      case Delete: deleteBook(path, title); break;
      case Refresh: refreshLibrary(true); break;
      case Prepare: {
        {
          RenderLock lock(*this);
          closeFiles();
        }
        auto prepare = XoPrepareActivity::forBook(renderer, mappedInput, path);
        const auto again = [this](const ActivityResult&) {
          swallowHeldReleases();
          RenderLock lock(*this);
          openFiles();
          requestUpdate();
        };
        if (prepare) startActivityForResult(std::move(prepare), again);
        else again(ActivityResult{});
        break;
      }
    }
  });
  popup_.asList(/*marks=*/false, /*apart=*/static_cast<int>(texts.size()) - 1);
  requestUpdate();
}

void XoLibraryActivity::editDetails(const std::string& path) {
  const uint64_t hash = library::clixPathHash(path.data(), path.size());
  const auto find = [&] {
    RenderLock lock(*this);
    for (uint16_t b = 0; b < books_.count(); ++b) {
      if (books_.read(b, entry_) && entry_.pathHash == hash) return true;
    }
    return false;
  };
  if (!find()) {  // a recent book that came after the last look at the card
    refreshLibrary(true);
    if (!find()) return;
  }
  RenderLock lock(*this);
  auto edit = makeUniqueNoThrow<XoEditDetailsActivity>(renderer, mappedInput, path, entry_, xoListSettings());
  if (!edit) return;
  closeFiles();
  startActivityForResult(std::move(edit), [this](const ActivityResult& result) {
    swallowHeldReleases();
    if (!result.isCancelled) {
      Storage.remove(xolib::kListsFile);  // the details of a book changed
      refreshLibrary(false);
      return;
    }
    RenderLock lock(*this);
    openFiles();
    requestUpdate();
  });
}

void XoLibraryActivity::removeRecent(const std::string& path, const std::string& title) {
  auto ask = makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_REMOVE_FROM_RECENTS), title);
  if (!ask) return;
  startActivityForResult(std::move(ask), [this, path](const ActivityResult& result) {
    swallowHeldReleases();
    if (result.isCancelled || !RECENT_BOOKS.removeByPath(path)) return;
    RenderLock lock(*this);
    resolvePinned();
    keepSelection();
    requestUpdate();
  });
}

void XoLibraryActivity::deleteBook(const std::string& path, const std::string& title) {
  auto ask = makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_DELETE_ITEM_CONFIRM), title);
  if (!ask) return;
  startActivityForResult(std::move(ask), [this, path](const ActivityResult& result) {
    swallowHeldReleases();
    if (result.isCancelled) return;
    {
      RenderLock lock(*this);
      closeFiles();
      if (!removeBookFile(path)) LOG_ERR("LIB", "cannot delete %s", path.c_str());
      RECENT_BOOKS.removeByPath(path);
    }
    refreshLibrary(true);
  });
}

void XoLibraryActivity::openSearch() {
  app.clearTapFlash();
  auto keyboard = makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, tr(STR_LIBRARY_SEARCH), query_, 48, InputType::Text);
  if (!keyboard) return;
  startActivityForResult(std::move(keyboard), [this](const ActivityResult& result) {
    swallowHeldReleases();
    if (result.isCancelled) return;
    RenderLock lock(*this);
    query_ = std::get<KeyboardResult>(result.data).text;
    search();
    auto& nav = activeNav();
    nav.reset(!query_.empty() && foundCount_ == 0 ? 0 : 1);
    updateHeader();
    requestUpdate();
  });
}

// Title, authors and series of each book, in the sequence of the titles.
void XoLibraryActivity::search() {
  found_.reset();
  foundCount_ = 0;
  searchFailed_ = false;
  if (query_.empty() || !books_.isOpen()) return;
  const std::string wanted = library::fold(query_);
  const uint16_t count = books_.count();
  found_ = makeUniqueNoThrow<uint16_t[]>(count + 1u);
  if (!found_) {
    searchFailed_ = true;
    return;
  }
  books_.keepMore(60 * 1024);
  for (uint16_t row = 0; row < count; ++row) {
    const uint16_t b = lists_.isOpen() ? lists_.rowBook(xolib::List::Titles, row) : row;
    if (b >= count || !books_.read(b, entry_)) continue;
    std::string all = entry_.shown.title + " " + entry_.shown.series;
    for (const auto& p : entry_.shown.authors) all += " " + p.name;
    if (library::matchesQuery(library::fold(all), wanted)) found_[foundCount_++] = b;
  }
}

void XoLibraryActivity::selectTab(const int tab, const bool turnIfActive) {
  if (tab == kFiles) {
    activityManager.goToFileBrowser("/", /*onTabs=*/true);
    return;
  }
  RenderLock lock(*this);
  if (tab < 0 || tab >= kTabs) return;
  if (turnIfActive && tab == tab_) {
    setDescending(tab, !descending(tab));
    refreshOverlap();
  }
  tab_ = tab;
  places_[tab].started = places_[tab].started && !turnIfActive;
  startTab(tab);
  auto& nav = activeNav();
  nav.selected = 0;
  nav.top = 0;
  updateHeader();
  requestUpdate();
}

void XoLibraryActivity::stepTab(const int direction) { selectTab((tab_ + (direction > 0 ? 1 : kAllTabs - 1)) % kAllTabs, false); }

void XoLibraryActivity::onTabAction(const int tab) {
  app.clearTapFlash();
  selectTab(tab, true);
}

void XoLibraryActivity::back() {
  RenderLock lock(*this);
  if (!query_.empty()) {
    query_.clear();
    search();
    activeNav().reset(0);
    updateHeader();
    requestUpdate();
  } else if (!goUp()) {
    onGoHome();
  }
}

void XoLibraryActivity::searchAction(const fui::ActionEvent&, void* user) { static_cast<XoLibraryActivity*>(user)->openSearch(); }
void XoLibraryActivity::backAction(const fui::ActionEvent&, void* user) { static_cast<XoLibraryActivity*>(user)->back(); }
void XoLibraryActivity::rebuildAction(const fui::ActionEvent&, void* user) { static_cast<XoLibraryActivity*>(user)->refreshLibrary(true); }

// --- buttons ------------------------------------------------------------------------------

bool XoLibraryActivity::handleCustomInput() {
  if (popup_.handleInput(mappedInput, [this] { requestUpdate(); })) return true;
  if (lockConfirm_ && mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    lockConfirm_ = false;
    return true;
  }
  if (lockBack_ && mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    lockBack_ = false;
    return true;
  }
  return false;
}

bool XoLibraryActivity::handleButtons() {
  const int row = ringPos() - 1;
  if (SETTINGS.holdActions != 0 && mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, SETTINGS.holdMs())) {
    if (row < 0) showListOptions();
    else if (row < listCount()) onRowLongPress(row);
    return true;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    back();
    return true;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (row < 0) stepTab(1);
    else if (SETTINGS.holdActions == 0 && view() != View::Letters && view() != View::Names) showOptions(row);  // "Open" is its first row
    else activateIndex(row);
    return true;
  }
  return false;
}

void XoLibraryActivity::navigateButtons() {
  const int count = listCount();
  if (mappedInput.wasPressed(MappedInputManager::Button::NavNext) || mappedInput.wasPressed(MappedInputManager::Button::NavPrevious)) {
    navigationStartedOnTabs = ringPos() == 0;
  }
  buttonNavigator.onNextPress([this, count] {
    if (count > 0) moveRingTo(ringPos() == count ? 1 : ringPos() + 1);
  });
  buttonNavigator.onPreviousPress([this, count] {
    if (count > 0) moveRingTo(ringPos() == 0 ? count : ringPos() - 1);  // over the first book to the tabs
  });
  // Held: the next tab on the tabs, a page further in the list.
  const auto held = [this, count](const int direction) {
    if (navigationStartedOnTabs) {
      activeNav().selected = 0;
      stepTab(direction);
    } else if (count > 0) {
      const int row = std::max(0, ringPos() - 1), page = activeNav().pageRows();
      moveRingTo((direction > 0 ? ButtonNavigator::nextPageIndex(row, count, page) : ButtonNavigator::previousPageIndex(row, count, page)) + 1);
    }
  };
  buttonNavigator.onNextContinuous([held] { held(1); });
  buttonNavigator.onPreviousContinuous([held] { held(-1); });
}

// --- drawing ---------------------------------------------------------------------------------

const char* XoLibraryActivity::tabName(const int tab) {
  switch (tab) {
    case kAuthor: return tr(STR_LIBRARY_TAB_AUTHOR);
    case kSeries: return tr(STR_LIBRARY_TAB_SERIES);
    case kName: return tr(STR_LIBRARY_TAB_NAME);
    case kFiles: return tr(STR_LIBRARY_TAB_FILES);
    default: return tr(STR_LIBRARY_TAB_RECENT);
  }
}

void XoLibraryActivity::buildRows(UiScreen& screen) {
  auto& nav = activeNav();
  const int count = listCount();
  fui::ListProps props;
  props.count = static_cast<uint16_t>(count);
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch | fui::InputLongPress;
  props.labelText = screen.theme().bodyText;
  props.balanceWrappedLabelWithValue = false;  // a title uses all the width before "45%"
  const bool books = view() != View::Letters && view() != View::Names;
  // All rows of a list are equally high, with an author or without one (design of 2026-12-31).
  props.labelText.maxLines = 1;
  if (books || tab_ == kSeries) props.rowHeight = 72;
  syncTabListViewport(screen, props);

  const size_t cap = static_cast<size_t>(nav.visibleRows > 0 ? nav.visibleRows : 1) + 1;
  for (auto* texts : {&labels_, &subtitles_, &values_}) {
    if (texts->size() < cap) texts->resize(cap);
  }
  items_.clear();
  if (items_.capacity() < cap) items_.reserve(cap);
  const auto article = [](const xolib::BookDetails& d, const std::string& name, const uint8_t sort) {
    return xolib::articleName(name, d.language, static_cast<xolib::ArticleSort>(sort));
  };
  const xolib::ListSettings sorted = xoListSettings();
  const int first = props.topIndex;
  const auto hashOf = [](const std::string& path) { return library::clixPathHash(path.data(), path.size()); };
  hashes_.assign(cap, 0);
  for (int row = first; row < count && items_.size() < cap; ++row) {
    const size_t i = items_.size();
    std::string &label = labels_[i], &subtitle = subtitles_[i], &value = values_[i];
    label.clear(), subtitle.clear(), value.clear();
    bool isBook = true;
    if (view() == View::Letters) {
      xolib::Lists::Letter letter{};
      lettersRow(row, letter);
      label = letterText(letter.letter);
      value = std::to_string(letter.count);
      isBook = false;
    } else if (view() == View::Names) {
      xolib::Lists::Group name{};
      namesRow(row, name);
      label = name.letter == xolib::kNoAuthor ? std::string(tr(STR_LIBRARY_UNKNOWN_AUTHOR)) : name.name;
      value = std::to_string(name.count);
      if (tab_ == kSeries && books_.read(lists_.rowBook(list(), name.first), entry_)) subtitle = authorsOf(entry_.shown);
      isBook = false;
    } else if (row < pinnedCount()) {
      if (const RecentBook* book = storeBook(row)) label = book->title, subtitle = book->author, hashes_[i] = hashOf(book->path);
    } else if (const int b = bookAt(row); b >= 0) {
      if (books_.isOpen() && books_.read(static_cast<uint16_t>(b), entry_)) {
        const xolib::BookDetails& d = entry_.shown;
        hashes_[i] = entry_.pathHash;
        const bool byTitle = view() == View::Titles || view() == View::Books;
        label = byTitle ? article(d, d.title, sorted.titleSort) : d.title;
        if (view() == View::Books && tab_ == kSeries) {
          // In front: at the right edge it looks like a count of books.
          if (d.number != xolib::kNoNumber) label = xolib::seriesNumberText(d.number) + ". " + label;
        } else if (view() == View::Books) {
          if (!d.series.empty()) subtitle = article(d, d.series, sorted.seriesSort) + (d.number != xolib::kNoNumber ? " " + xolib::seriesNumberText(d.number) : "");
        } else {
          subtitle = authorsOf(d);
        }
      } else {  // without books.bin
        library::ClixRecord record{};
        if (index_.readRecord(static_cast<uint16_t>(b), record)) {
          if (!index_.readTitle(record, label) || label.empty()) index_.readName(record, label);
          index_.readAuthor(record, subtitle);
          if (std::string path; index_.readPath(record, path)) hashes_[i] = hashOf(path);
        }
      }
    }
    if (isBook && label.empty()) label = tr(STR_LIBRARY_UNKNOWN_TITLE);
    fui::ListItem item;
    item.label = label.c_str();
    // A book without an author has an empty second line: all titles stand at the same height.
    if (!subtitle.empty() || isBook) item.subtitle = subtitle.empty() ? " " : subtitle.c_str();
    if (!value.empty()) item.value = value.c_str();
    item.actionValue = static_cast<int16_t>(row);
    items_.push_back(item);
  }
  if (books) {
    marks_.resize(cap);
    xolib::Shelf::find(hashes_.data(), marks_.data(), items_.size());
    for (size_t i = 0; i < items_.size(); ++i) {
      if (!marks_[i].opened()) continue;
      values_[i] = std::to_string(marks_[i].percent) + "%";
      items_[i].value = values_[i].c_str();
    }
  }
  props.items = items_.data();
  props.itemsWindowFirst = static_cast<uint16_t>(first);
  props.itemsWindowCount = static_cast<uint16_t>(items_.size());
  screen.list(props);
}

void XoLibraryActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto& theme = screen.theme();
  const Rect area = UITheme::getContentArea(renderer);
  const auto bottomInset = static_cast<int16_t>(renderer.getScreenHeight() - area.y - area.height);

  fui::HeaderProps header;
  header.title = headerTitle();
  header.titleText = theme.titleText;
  header.titleText.align = theme.headerTitleAlign;
  header.sidePadding = theme.headerSidePadding;
  header.minTouchSize = theme.minTouchSize;
  header.styles = theme.popup;
  if (header.styles.normal.border.kind == fui::PaintKind::None && theme.headerUnderline > 0) {
    header.styles.normal.border = fui::Paint::solid(fui::Color::Black);
    header.styles.normal.borderWidth = theme.headerUnderline;
  }
  header.trailingStyles = fui::plainStyles(fui::Paint::solid(fui::Color::Black));
  header.borderEdges = fui::EdgeBottom;
  GUI.applyHeaderStatus(renderer, header);
  header.trailingIcon = fui::bitmapFromIcon(icon_search_32);
  header.trailingAction = ACTION_SEARCH;
  if (mappedInput.hasTouch()) {
    header.leadingIcon = fui::bitmapFromIcon(icon_header_back_32);
    header.leadingAction = ACTION_BACK;
    header.trailingAdjacentIcon = fui::bitmapFromIcon(icon_refresh_cw_32);
    header.trailingAdjacentAction = ACTION_REBUILD;
  }
  const auto frame = screen.frame().screen();
  const fui::Rect band = BaseTheme::headerBand(
      renderer, fui::Rect{frame.x, static_cast<int16_t>(metrics.topPadding), frame.width, static_cast<int16_t>(metrics.headerHeight)}, header);
  fui::header(screen.frame(), band, header);

  const auto readout = static_cast<int16_t>(renderer.getLineHeight(SMALL_FONT_ID) + 4);
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(bottomInset + metrics.buttonHintsHeight + readout), 0});
  buildTabBar(screen);
  if (listCount() == 0) {
    const char* message = tr(STR_LIBRARY_EMPTY);
    if (searchFailed_) message = tr(STR_LIBRARY_SEARCH_UNAVAILABLE);
    else if (!query_.empty()) message = tr(STR_LIBRARY_NO_RESULTS);
    else if (tab_ != kRecent && !lists_.isOpen() && index_.bookCount() > 0) message = tr(STR_LIBRARY_NO_LISTS);
    else if (tab_ == kSeries && index_.bookCount() > 0) message = tr(STR_LIBRARY_NO_SERIES);
    else if (openedOnly() && index_.bookCount() > 0) message = tr(STR_LIBRARY_NO_OPENED);
    screen.centeredText(message);
    return;
  }
  buildRows(screen);
}

void XoLibraryActivity::drawFooter() {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect area = UITheme::getContentArea(renderer);
  const int lineHeight = renderer.getLineHeight(SMALL_FONT_ID);
  const int y = area.y + area.height - metrics.buttonHintsHeight - lineHeight;
  const bool onTabs = ringPos() == 0;
  const bool books = view() != View::Letters && view() != View::Names;
  if (const int count = listCount(); count > 0) {
    char text[40];
    snprintf(text, sizeof(text), books ? tr(STR_LIBRARY_POSITION) : tr(STR_LIBRARY_GROUP_POSITION), std::max(1, ringPos()), count);
    const int right = std::max(renderer.getScreenWidth() - area.x - area.width, cornerClearance());
    renderer.drawText(SMALL_FONT_ID, renderer.getScreenWidth() - right - renderer.getTextWidth(SMALL_FONT_ID, text) - kSidePadding, y, text, true);
    if (!mappedInput.hasTouch() && SETTINGS.holdActions != 0 && (onTabs || books)) {
      const int left = std::max(area.x, cornerClearance());
      GUI.drawHelpText(renderer, Rect{left + kSidePadding, y, renderer.getScreenWidth() / 2 - left - kSidePadding, lineHeight},
                       onTabs ? tr(STR_HOLD_FOR_SEARCH) : tr(STR_HOLD_FOR_OPTIONS));
    }
  }
  const Place& place = places_[tab_];
  const bool above = !query_.empty() || place.view == View::Books || (place.view == View::Names && place.letter.letter != 0) ||
                     (place.view == View::Letters && tab_ == kName);
  const char* backText = above ? tr(STR_BACK) : tr(STR_HOME);
  const auto labels = mappedInput.mapLabels(backText, onTabs ? tr(STR_NEXT) : books ? tr(STR_OPEN) : tr(STR_SELECT),
                                            tr(STR_DIR_UP), tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}

void XoLibraryActivity::render(RenderLock&& lock) {
  if (popup_.processRender(renderer, mappedInput)) return;
  UiTabListActivity::render(std::move(lock));
}
#endif
