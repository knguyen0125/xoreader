#pragma once

#include <XoBooks.h>
#include <XoCorrections.h>
#include <XoLists.h>

#include <string>
#include <vector>

#include "activities/UiListActivity.h"

// Corrects the title, the author and the series of a book. The book file does not
// change: lib/XoLibrary/XoCorrections.h stores the difference. The result is
// "cancelled" when nothing changed.
class XoEditDetailsActivity final : public UiListActivity {
 public:
  XoEditDetailsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string path, const xolib::BookEntry& entry,
                        const xolib::ListSettings& settings);
  void onEnter() override;

 protected:
  int listCount() const override { return kRows; }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int row) override;
  void onBackButton() override;
  const char* headerTitle() const override;

 private:
  static constexpr int kRows = 5;
  void type(StrId title, std::string xolib::DetailsText::*field);
  void pick(xolib::List list, StrId title, std::string xolib::DetailsText::*field);
  void pickNumber();
  void set(std::string xolib::DetailsText::*field, const std::string& text);

  const std::string path_;
  const uint32_t size_;
  const xolib::ListSettings settings_;
  const xolib::DetailsText inBook_, before_;
  xolib::DetailsText now_;
  std::string shown_[kRows];
  bool failed_ = false;
};

// The authors or series of the Library, to choose one without typing. Before them:
// a new name, a change of the present one, and none (series). Result: KeyboardResult.
class XoPickNameActivity final : public UiListActivity {
 public:
  XoPickNameActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, StrId title, xolib::List list,
                     const xolib::ListSettings& settings, std::string present);
  void onEnter() override;
  void onExit() override;

 protected:
  int listCount() const override { return static_cast<int>(first_.size()) + names_; }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int row) override;
  const char* headerTitle() const override;
  void onBackButton() override;

 private:
  enum class First : uint8_t { New, Change, None };
  void type(const std::string& text);
  void done(const std::string& text);

  const StrId title_;
  const xolib::List list_;
  const xolib::ListSettings settings_;
  const std::string present_;
  std::vector<First> first_;
  int names_ = 0;
  xolib::BooksFile books_;
  xolib::Lists lists_;
  std::vector<std::string> labels_;
  std::vector<freeink::ui::ListItem> items_;
};
