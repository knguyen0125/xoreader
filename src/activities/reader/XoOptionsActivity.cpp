#include "XoOptionsActivity.h"

#include <BlePageTurner.h>
#include <GfxRenderer.h>
#include <I18n.h>

#include <algorithm>
#include <iterator>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "ReaderUtils.h"
#include "components/UITheme.h"
#include "util/SlideSwitch.h"

namespace fui = freeink::ui;

namespace {
constexpr StrId kOrientations[] = {StrId::STR_PORTRAIT, StrId::STR_LANDSCAPE_CW, StrId::STR_INVERTED,
                                   StrId::STR_LANDSCAPE_CCW};
constexpr const char* kOpens = "\u203A";  // "›": the row opens a screen or a list
constexpr const char* kRates[] = {nullptr, "1", "3", "6", "12"};  // pages in a minute; the first one: off
}  // namespace

XoOptionsActivity::XoOptionsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const size_t chapter,
                                     const uint32_t page, const bool canSync)
    : UiListActivity("XoOptions", renderer, mappedInput),
      chapter_(chapter),
      page_(page),
      orientation_(SETTINGS.orientation) {
  rows_ = {Row::Text, Row::Select};
  if (!slideSwitchOwns(CrossPointSettings::SLIDE_SWITCH_NIGHT_MODE)) rows_.push_back(Row::Night);
  rows_.push_back(Row::Orientation);
  rows_.push_back(Row::AutoTurn);
  if (bleturner::status().compiledIn && SETTINGS.ble.peerAddr[0] != '\0') rows_.push_back(Row::Bluetooth);
  rows_.push_back(Row::GoTo);
  if (canSync) rows_.push_back(Row::Sync);
  rows_.push_back(Row::Prepare);
  rows_.push_back(Row::Settings);
}

void XoOptionsActivity::onEnter() {
  RenderLock lock;
  UiListActivity::onEnter();
}

int XoOptionsActivity::top() const {
  const auto& metrics = UITheme::getInstance().getMetrics();
  // Two section headings are about one row high each.
  return xoReaderMenu::sheetTop(renderer, (listCount() + 2) * metrics.listRowHeight + 2 * metrics.verticalSpacing);
}

void XoOptionsActivity::close(const int action) {
  ActivityResult result;
  result.isCancelled = action < 0;
  result.data = MenuResult{action, orientation_, autoTurn_};
  setResult(std::move(result));
  finish();
}

bool XoOptionsActivity::handleHomeGesture() {
  close(-1);
  return true;
}

void XoOptionsActivity::activateIndex(const int index) {
  if (popup_.isActive() || index < 0 || index >= listCount()) return;
  app.clearTapFlash();
  nav.selected = index;
  using xoReaderMenu::Action;
  switch (rows_[static_cast<size_t>(index)]) {
    case Row::Text: close(static_cast<int>(Action::TextSettings)); return;
    case Row::Select: close(static_cast<int>(Action::SelectText)); return;
    case Row::GoTo: close(static_cast<int>(Action::GoToPercent)); return;
    case Row::Sync: close(static_cast<int>(Action::Sync)); return;
    case Row::Prepare: close(static_cast<int>(Action::PrepareBook)); return;
    case Row::Settings: close(static_cast<int>(Action::ReaderSettings)); return;
    case Row::Night:
      SETTINGS.screenInverted = SETTINGS.screenInverted == 0 ? 1 : 0;
      SETTINGS.saveToFile();
      break;
    case Row::Bluetooth:
      SETTINGS.ble.enabled = SETTINGS.ble.enabled ? 0 : 1;
      if (!SETTINGS.ble.enabled) bleturner::switchOff();
      SETTINGS.saveToFile();
      // The main loop connects when there is enough memory, and the status bar says it.
      if (SETTINGS.ble.enabled) bleturner::requestConnect();
      break;
    case Row::Orientation:
      popup_.show(StrId::STR_ORIENTATION, kOrientations, static_cast<int>(std::size(kOrientations)), orientation_,
                  [this](const int choice) {
                    orientation_ = static_cast<uint8_t>(choice);
                    close(-1);  // the reader turns the page
                  });
      popup_.asList(/*marks=*/true);
      break;
    case Row::AutoTurn: {
      const char* labels[std::size(kRates)];
      std::copy(std::begin(kRates), std::end(kRates), labels);
      labels[0] = tr(STR_STATE_OFF);
      popup_.show(tr(STR_AUTO_TURN_PAGES_PER_MIN), labels, static_cast<int>(std::size(labels)), autoTurn_,
                  [this](const int choice) {
                    autoTurn_ = static_cast<uint8_t>(choice);
                    if (choice > 0) {
                      close(-1);
                    } else {
                      requestUpdate();
                    }
                  });
      popup_.asList(/*marks=*/true);
      break;
    }
  }
  requestUpdate();
}

bool XoOptionsActivity::handleCustomInput() {
  return popup_.handleInput(mappedInput, [this] { requestUpdate(); });
}

bool XoOptionsActivity::handleButtons() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    close(-1);
    return true;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    activateIndex(nav.selected);
    return true;
  }
  return false;
}

void XoOptionsActivity::drawChrome() { xoReaderMenu::drawSheet(renderer, top(), chapter_, page_, tr(STR_OPTIONS)); }

void XoOptionsActivity::buildScreen(UiScreen& screen) {
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int start = top();
  screen.setContentMarginFromScreen(
      fui::Insets{static_cast<int16_t>((start > 0 ? start : safe.y) + xoReaderMenu::sheetTitleHeight(renderer)),
                  static_cast<int16_t>(renderer.getScreenWidth() - (safe.x + safe.width)),
                  static_cast<int16_t>(renderer.getScreenHeight() - (safe.y + safe.height)), static_cast<int16_t>(safe.x)});

  items_.assign(rows_.size(), fui::ListItem{});
  bool screenDone = false, bookDone = false;
  for (size_t i = 0; i < rows_.size(); ++i) {
    fui::ListItem& item = items_[i];
    item.actionValue = static_cast<int16_t>(i);
    const Row row = rows_[i];
    if (!screenDone && row >= Row::Night) {
      item.sectionHeading = tr(STR_SECTION_SCREEN);
      screenDone = true;
    }
    if (!bookDone && row >= Row::GoTo) {
      item.sectionHeading = tr(STR_SECTION_BOOK);
      bookDone = true;
    }
    switch (row) {
      case Row::Text: item.label = tr(STR_TEXT_SETTINGS), item.value = kOpens; break;
      case Row::Select:
        item.label = tr(STR_SELECT_TEXT);
        if (SETTINGS.holdActions != 0) {
          char text[48];
          snprintf(text, sizeof(text), tr(STR_HOLD_N), tr(STR_SELECT));
          hold_ = text;
          item.value = hold_.c_str();
        }
        break;
      case Row::Night:
        item.label = tr(STR_NIGHT_MODE);
        GUI.setCheckboxRow(item, SETTINGS.screenInverted);
        break;
      case Row::Orientation:
        item.label = tr(STR_ORIENTATION_SHORT);
        turn_ = std::string(I18N.get(kOrientations[orientation_ % std::size(kOrientations)])) + " " + kOpens;
        item.value = turn_.c_str();
        break;
      case Row::AutoTurn:
        item.label = tr(STR_AUTO_TURN_SHORT);
        rate_ = std::string(autoTurn_ == 0 ? tr(STR_STATE_OFF) : kRates[autoTurn_]) + " " + kOpens;
        item.value = rate_.c_str();
        break;
      case Row::Bluetooth:
        item.label = tr(STR_BT_PAGE_TURNER);
        GUI.setCheckboxRow(item, SETTINGS.ble.enabled);
        break;
      case Row::GoTo: item.label = tr(STR_GO_TO_PERCENT), item.value = kOpens; break;
      case Row::Sync: item.label = tr(STR_SYNC_PROGRESS), item.value = kOpens; break;
      case Row::Prepare: item.label = tr(STR_PREPARE_BOOK), item.value = kOpens; break;
      case Row::Settings: item.label = tr(STR_READER_SETTINGS), item.value = kOpens; break;
    }
  }
  fui::ListProps props;
  props.items = items_.data();
  props.count = static_cast<uint16_t>(items_.size());
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;  // physical buttons stay in loop()
  props.valueInset = 8;
  syncListViewport(screen, props);
  screen.list(props);
}

void XoOptionsActivity::render(RenderLock&& lock) {
  if (popup_.processRender(renderer, mappedInput)) return;
  UiListActivity::render(std::move(lock));
}
