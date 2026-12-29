#pragma once

// XOReader: the text settings of the reader, with a sample that the book
// engine lays out. In place of CrossPoint's TextSettingsActivity, which draws
// its sample with CrossPoint's own engine. Built only in env:xoreader.

#if XO_ENGINE

#include <atomic>
#include <string>
#include <vector>

#include "activities/UiTabListActivity.h"
#include "activities/reader/XoReaderBook.h"
#include "components/OptionPopup.h"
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
  enum class Tab : uint8_t { Font, Size, Layout, Style, Count };
  enum class Row : uint8_t {
    LineSpacing,
    ParagraphSpacing,
    Indent,
    Alignment,
    Hyphenation,
    WordSpacing,
    LetterSpacing,
    FontWeight,
    BoldWeight,
    ScreenMargin,
    DropCaps,
    SmallCaps,
    OldstyleNumbers,
    Ligatures,
    FocusReading,
    BookStyle,
    SmoothText,
  };
  static const std::vector<Row>& rowsOf(Tab tab);
  static StrId nameOf(Row row);
  // The setting of an on/off row, or nullptr for a row with a list of values.
  static uint8_t CrossPointSettings::* toggleOf(Row row);

  // --- UiTabListActivity ---
  int listCount() const override;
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
  int selectedFamily() const;  // 0: the font of the firmware
  void rebuildRows();
  void showValues(Row row);
  // The fonts for other scripts: a list of its own in the Font tab. Its first row
  // opens it, and Back leaves it.
  bool scripts_ = false;
  std::vector<int> kinds_;  // freeink::book::letterKinds, the ones that the card has a font for
  void showScripts(bool on);
  void chooseScriptFont(int kind);
  std::string valueOf(Row row) const;
  void changed();  // a setting has a new value: save it, draw the sample again
  // The sample needs an open book of the engine: the one of the reader below,
  // or a book from the SD card. Render task only.
  XoReaderBook* sampleBook();
  void layoutSample();

  Tab tab_ = Tab::Font;
  std::vector<std::string> families_;
  std::vector<uint8_t> sizes_;
  std::vector<std::string> labels_, values_;
  std::vector<freeink::ui::ListItem> items_;
  OptionPopup popup_;
  ThemeMetrics metrics_ = {};
  int sampleTop_ = 0;
  int sampleHeight_ = 0;
  std::string samplePath_;  // the book for the sample; empty: none
  bool overReader_ = false;
  std::atomic<bool> sampleStale_{true};
  bool sampleReady_ = false;
};

#endif  // XO_ENGINE
