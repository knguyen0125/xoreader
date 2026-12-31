#pragma once

// XOReader: "Contents" in the reader menu, a list over the page: the chapters,
// the bookmarks and the clippings of the book.

#include <Epub.h>

#include <memory>
#include <string>
#include <vector>

#include "BookmarkEntry.h"
#include "activities/UiTabListActivity.h"
#include "components/OptionPopup.h"

// Result: cancelled, a ChapterResult or a ProgressChangeResult.
class XoContentsActivity final : public UiTabListActivity {
 public:
  XoContentsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::shared_ptr<Epub> epub, int tocIndex,
                     size_t chapter, uint32_t page);
  void onEnter() override;
  void render(RenderLock&&) override;
  bool acceptsRemoteInput() const override { return routingReady(); }

 private:
  enum Tab : int { kChapters, kBookmarks, kClippings, kTabs };

  int listCount() const override;
  int tabCount() const override { return kTabs; }
  int activeTab() const override { return tab_; }
  const char* tabLabel(int tab) const override;
  void onTabAction(int tab) override { selectTab(tab); }
  void stepTab(int direction) override { selectTab((tab_ + direction + kTabs) % kTabs); }
  void selectTab(int tab);
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int row) override;
  void onRowLongPress(int row) override { showActions(row); }
  bool handleCustomInput() override;
  bool handleButtons() override;
  void navigateButtons() override;
  void drawChrome() override;
  void drawFooter() override;

  int top() const;
  void readRows(int first);  // the rows around the first one on the screen
  void showActions(int row);
  void askDelete(int row);
  void deleteRow(int row);
  void renameBookmark(int row);
  void readClipping(int row);
  void close();

  std::shared_ptr<Epub> epub_;
  const int tocIndex_;
  const size_t chapter_;
  const uint32_t page_;
  int tab_ = kChapters;
  bool bookmarksRead_ = false;
  std::vector<BookmarkEntry> bookmarks_;
  OptionPopup popup_;

  // Only the rows of the screen are in memory: a book can have a thousand chapters.
  static constexpr int kWindow = 18;
  int windowFirst_ = -1, windowCount_ = 0;
  bool centerChapter_ = true;  // until the first list of chapters is drawn
  std::string labels_[kWindow], subtitles_[kWindow];
  freeink::ui::ListItem items_[kWindow]{};
};
