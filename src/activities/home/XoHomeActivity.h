#pragma once

// XOReader: the first screen. The book that is open, the ways to the other
// books, and how long the reader read. The rows are in the sequence of their use.

#include <string>
#include <vector>

#include "RecentBooksStore.h"
#include "activities/Activity.h"
#include "activities/ActivityManager.h"
#include "util/ButtonNavigator.h"

class HomeActivity final : public Activity {
 public:
  HomeActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, bool cleanInitialRefresh = false)
      : Activity("Home", renderer, mappedInput), clean_(cleanInitialRefresh) {}
  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool isHomeActivity() const override { return true; }

 private:
  struct Row {
    HomeMenuItem item;
    StrId label;
  };

  int count() const { return static_cast<int>(rows_.size()) + (hasBook_ ? 1 : 0); }
  // -1: the book.
  int rowOf(int selected) const { return hasBook_ ? selected - 1 : selected; }
  void open(int selected);
  void openStats();
  void makeCover();  // once for each book
  void drawBook(int top);
  void drawFigures(int top);
  int figuresTop() const;
  int rowHeight() const;

  ButtonNavigator buttonNavigator_;
  std::vector<Row> rows_;
  RecentBook book_;
  std::string chapter_, left_;
  int percent_ = -1;
  int selected_ = 0;
  bool hasBook_ = false, coverChecked_ = false, drawn_ = false;
  const bool clean_;
  std::string figures_[3];  // this book, all books, average session
};
