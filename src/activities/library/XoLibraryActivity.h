#pragma once

#include <LibraryIndexFile.h>
#include <XoBooks.h>
#include <XoLists.h>
#include <XoShelf.h>

#include <memory>
#include <string>
#include <vector>

#include "RecentBooksStore.h"
#include "activities/UiTabListActivity.h"
#include "components/OptionPopup.h"

// XOReader's Library: Recent, Author, Series, Name, Files. Files is a screen of its
// own (FileBrowserActivity) with the same tabs, so only one of them needs memory.
//
//   Author, Series   letters -> names -> books, one level at a time
//   Name             all books; the letters are in the options of a book
//
// CrossPoint's index (library.idx) knows the files on the card and when they came.
// lib/XoLibrary has the details of the books and the sorted lists. All three have
// the books in the same sequence. Only the rows on the screen are in memory.
class XoLibraryActivity final : public UiTabListActivity {
 public:
  // `tab`: from the tab Files, with the tabs selected. -1: Recent, on the first book.
  XoLibraryActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, int tab = -1);
  static constexpr int kFiles = 4, kAllTabs = 5;
  static const char* tabName(int tab);
  void onEnter() override;
  void onExit() override;

 protected:
  int listCount() const override;
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int row) override;
  void onRowLongPress(int row) override;
  int tabCount() const override { return kAllTabs; }
  int activeTab() const override { return tab_; }
  const char* tabLabel(int tab) const override { return tabName(tab); }
  void onTabAction(int tab) override;
  void stepTab(int direction) override;
  bool handleCustomInput() override;
  bool handleButtons() override;
  void navigateButtons() override;
  void drawChrome() override {}
  void drawFooter() override;
  const char* headerTitle() const override { return header_.c_str(); }
  void render(RenderLock&& lock) override;

 private:
  static constexpr freeink::ui::ActionId ACTION_SEARCH = ACTION_TAB_USER;
  static constexpr freeink::ui::ActionId ACTION_REBUILD = ACTION_SEARCH + 1;
  static constexpr freeink::ui::ActionId ACTION_BACK = ACTION_REBUILD + 1;
  static constexpr int kRecent = 0, kAuthor = 1, kSeries = 2, kName = 3, kTabs = 4;

  enum class View : uint8_t { Recent, Letters, Names, Books, Titles, Found };
  struct Place {  // of one tab
    View view = View::Recent;
    bool started = false;
    xolib::Lists::Letter letter{};  // its names; all names without letters
    xolib::Lists::Group name{};
    freeink::ui::ListNav above[2];  // of the letters and of the names
  };

  // Files. False: only Recent works.
  void openFiles();
  bool openLists();
  void closeFiles();
  void refreshLibrary(bool walk);

  // Where the reader is.
  View view() const { return query_.empty() ? places_[tab_].view : View::Found; }
  xolib::List list() const { return tab_ == kAuthor ? xolib::List::Authors : tab_ == kSeries ? xolib::List::Series : xolib::List::Titles; }
  bool descending(int tab) const;
  void setDescending(int tab, bool on);
  void startTab(int tab);
  void restore(const Place& old);  // after new lists: the same letter and name
  int placeOf(int row, int count, bool lastStays) const;  // Z to A
  void goInto(View next, int saveAt);
  bool goUp();
  void updateHeader();

  // Rows.
  int bookAt(int row);  // in books.bin; -1: a recent book that is not in the index
  bool namesRow(int row, xolib::Lists::Group& out);
  bool lettersRow(int row, xolib::Lists::Letter& out);
  void buildRows(UiScreen& screen);
  static std::string letterText(uint32_t letter);

  // Actions.
  void openBook(int row);
  void openPath(const std::string& path);
  std::string pathOf(int row);
  void showOptions(int row);
  void showListOptions();
  void editDetails(const std::string& path);
  void removeRecent(const std::string& path, const std::string& title);
  void deleteBook(const std::string& path, const std::string& title);
  void openSearch();
  void search();
  void selectTab(int tab, bool turnIfActive);
  void back();
  void keepSelection();
  void swallowHeldReleases();
  static void searchAction(const freeink::ui::ActionEvent& event, void* user);
  static void rebuildAction(const freeink::ui::ActionEvent& event, void* user);
  static void backAction(const freeink::ui::ActionEvent& event, void* user);

  // The books that were opened, on top of Recent.
  int pinnedCount() const;
  bool openedOnly() const;
  const RecentBook* storeBook(int row) const;
  void resolvePinned();
  void refreshOverlap();
  int recentRow(int row) const;

  library::LibraryIndexFile index_;
  xolib::BooksFile books_;
  xolib::Lists lists_;
  xolib::BookEntry entry_;
  Place places_[kTabs];
  const int startTab_;
  int tab_ = kRecent;
  bool recentDescending_ = true;
  std::string header_;

  std::string query_;
  std::unique_ptr<uint16_t[]> found_;
  uint16_t foundCount_ = 0;
  bool searchFailed_ = false;

  uint16_t pinnedAscRows_[RecentBooksStore::MAX_RECENT_BOOKS] = {};
  uint16_t overlapRows_[RecentBooksStore::MAX_RECENT_BOOKS] = {};
  uint8_t pinnedTotal_ = 0, overlapCount_ = 0;

  std::vector<freeink::ui::ListItem> items_;
  std::vector<std::string> labels_, subtitles_, values_;
  std::vector<uint64_t> hashes_;  // of the books in the rows
  std::vector<xolib::ShelfMark> marks_;
  bool lockConfirm_ = false, lockBack_ = false;
  OptionPopup popup_;
};
