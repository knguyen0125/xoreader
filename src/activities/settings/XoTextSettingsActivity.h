#pragma once

// XOReader: the text settings of the reader, with a sample that the book
// engine lays out. In place of CrossPoint's TextSettingsActivity, which draws
// its sample with CrossPoint's own engine. Built only in env:xoreader.

#if XO_ENGINE

#include <atomic>
#include <functional>
#include <string>
#include <vector>

#include "CrossPointSettings.h"
#include "activities/UiTabListActivity.h"
#include "activities/reader/XoReaderBook.h"
#include "components/themes/BaseTheme.h"

class XoTextSettingsActivity final : public UiTabListActivity {
 public:
  XoTextSettingsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : UiTabListActivity("TextSettings", renderer, mappedInput) {}

  void onEnter() override;
  void onExit() override;
  void render(RenderLock&&) override;
#if defined(CROSSPOINT_SERIAL_TEST_HOOKS)
  bool acceptsRemoteInput() const override { return true; }
#endif

 private:
  enum class Tab : uint8_t { Font, Layout, Style, Count };
  // What the list shows. All but Main are lists behind a row: Back goes back.
  enum class View : uint8_t { Main, Fonts, Languages, Pick, NoFont, MoreFonts, Choice };
  enum class Row : uint8_t {
    Size,
    RegularWeight,
    BoldWeight,
    LineSpacing,
    ParagraphSpacing,
    Indent,
    Alignment,
    Hyphenation,
    WordSpacing,
    LetterSpacing,
    ScreenMargin,
    Vertical,
    DropCaps,
    SmallCaps,
    OldstyleNumbers,
    Ligatures,
    FocusReading,
    BookStyle,
    SmoothText,
    // Rows that open a list, or are in one.
    Font,
    Language,        // `arg`: freeink::book::letterKinds
    OtherLanguages,
    GetMoreFonts,
    Family,          // `arg`: in families_
    KindFont,        // `arg`: in kindFonts_, -1: automatic
    Choice,          // `arg`: a value of the setting kind_ (a Row), in the view Choice
    Note,            // text, not for the selection
  };
  struct Line {
    Row row;
    int arg = 0;
  };
  // The values of a row that changes in its place.
  struct Values {
    int count = 0, now = 0;
    int special = -1;  // "Book's Style" or "Automatic": no step of a scale, so this row opens a list
    std::function<std::string(int)> name;
    std::function<void(int)> set;
  };
  Values valuesOf(Row row);
  static StrId nameOf(Row row);
  // The setting of an on/off row, or nullptr.
  static uint8_t CrossPointSettings::* toggleOf(Row row);

  // --- UiTabListActivity ---
  int listCount() const override { return static_cast<int>(lines_.size()); }
  int tabCount() const override { return static_cast<int>(Tab::Count); }
  int activeTab() const override { return static_cast<int>(tab_); }
  const char* tabLabel(int index) const override;
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  void onTabAction(int index) override;
  void stepTab(int direction) override;
  void drawChrome() override;
  void drawFooter() override;
  bool handleButtons() override;
  void navigateButtons() override;
  bool handleCustomInput() override;

  void setTab(Tab tab, bool onTabBar);
  void readFamilies();
  void readSizes();
  std::string mainDir() const;
  bool isBuiltIn() const { return mainDir().empty(); }  // also when the family is not on the card
  void rebuildRows();
  std::string labelOf(const Line& line) const;
  std::string valueOf(const Line& line);
  bool selectable(int index) const { return index >= 0 && index < listCount() && lines_[index].row != Row::Note; }
  void open(View view, int arg = 0);
  void back();
  void select(int index);  // the row, and the sample that belongs to it
  // Changing a value in its row: Up and Down step, Confirm keeps it, Back takes the old one.
  void step(int direction);
  void endAdjust(bool keep);
  void endChoice(bool keep);
  void drawScreen();  // into the frame buffer, without a refresh
  void changed(bool slow = false);  // a setting has a new value: draw the sample again
  int sampleKindNow() const;
  // The sample needs an open book of the engine: the one of the reader below, or a
  // small text of its own. Render task only.
  XoReaderBook* sampleBook();
  void layoutSample();

  Tab tab_ = Tab::Font;
  View view_ = View::Main;
  struct Place {
    View view;
    int ring, arg;
  };
  std::vector<Place> trail_;
  int kind_ = 0;            // of Pick and NoFont; in Choice: the row
  uint32_t bookKinds_ = 0;  // the scripts in the open book
  std::vector<std::string> families_;  // the first one: the font of the firmware
  std::vector<std::string> kindFonts_;
  std::vector<uint8_t> sizes_;
  std::vector<Line> lines_;
  std::vector<std::string> labels_, values_;
  std::vector<freeink::ui::ListItem> items_;
  bool adjusting_ = false;
  int before_ = 0;  // the value when the change or the list began
  ThemeMetrics metrics_ = {};
  int sampleTop_ = 0;
  int sampleHeight_ = 0;
  std::string samplePath_;
  std::string familyBefore_;  // of the font that the reader selected last
  bool mayGoBack_ = false;
  bool overReader_ = false;
  int sampleKind_ = -1;  // the sample is in this script; -1: the one of the reading font
  unsigned long sampleDue_ = 0;  // a value that takes long: the sample waits for the last press
  std::atomic<bool> sampleStale_{true};
  std::atomic<bool> rowsStale_{false};
  std::atomic<bool> hasWeights_{true};
  bool sampleReady_ = false;
};

#endif  // XO_ENGINE
