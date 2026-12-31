#pragma once

// XOReader: "Options" in the reader menu, a list over the page.

#include <string>
#include <vector>

#include "XoReaderMenu.h"
#include "activities/UiListActivity.h"
#include "components/OptionPopup.h"

// Result: a MenuResult. Its action is an xoReaderMenu::Action, or -1. The
// orientation and the automatic page turn count also when it is cancelled.
class XoOptionsActivity final : public UiListActivity {
 public:
  XoOptionsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, size_t chapter, uint32_t page,
                    bool canSync);
  void onEnter() override;
  void render(RenderLock&&) override;
  bool handleHomeGesture() override;
  bool acceptsRemoteInput() const override { return routingReady(); }

 private:
  enum class Row : uint8_t { Text, Select, Night, Orientation, AutoTurn, Bluetooth, GoTo, Sync, Prepare, Settings };

  int listCount() const override { return static_cast<int>(rows_.size()); }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  bool handleCustomInput() override;
  bool handleButtons() override;
  void drawChrome() override;
  int top() const;
  void close(int action);

  std::vector<Row> rows_;
  std::vector<freeink::ui::ListItem> items_;
  std::string hold_;
  std::string turn_, rate_;  // the values of two rows
  OptionPopup popup_;
  const size_t chapter_;
  const uint32_t page_;
  uint8_t orientation_ = 0;
  uint8_t autoTurn_ = 0;
};
