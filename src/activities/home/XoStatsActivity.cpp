#include "XoStatsActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>

#include <algorithm>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "components/UITheme.h"
#include "fontIds.h"

void XoStatsActivity::onEnter() {
  Activity::onEnter();
  times_ = xoReading::of(book_, percent_);
  requestUpdate();
}

void XoStatsActivity::loop() {
  using Button = MappedInputManager::Button;
  if (mappedInput.wasReleased(Button::Back)) {
    finish();
    return;
  }
  int x = 0, y = 0;
  if (mappedInput.wasReleased(Button::Confirm) || (mappedInput.hasTouch() && mappedInput.wasScreenTapped(x, y))) {
    SETTINGS.homeStats = SETTINGS.homeStats == 0 ? 1 : 0;
    SETTINGS.saveToFile();
    requestUpdate();
  }
}

void XoStatsActivity::render(RenderLock&&) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int width = renderer.getScreenWidth(), side = metrics.contentSidePadding + metrics.listSidePadding;
  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, width, metrics.headerHeight}, tr(STR_READING_STATS));
  int y = metrics.topPadding + metrics.headerHeight + 14;

  // The last sessions, the newest one at the right.
  const int small = renderer.getLineHeight(SMALL_FONT_ID);
  renderer.drawText(SMALL_FONT_ID, side, y, tr(STR_STATS_LAST_SESSIONS));
  y += small + 8;
  constexpr int kChart = 130, kBar = 44, kCount = static_cast<int>(xolib::ReadingTotals::kLast);
  const int shown = static_cast<int>(times_.totals.shown());
  const int most = std::max<int>(1, *std::max_element(std::begin(times_.totals.last), std::end(times_.totals.last)));
  const int step = (width - 2 * side - kBar) / (kCount - 1), base = y + small + kChart;
  for (int i = kCount - shown; i < kCount; ++i) {
    const int minutes = times_.totals.last[i], height = std::max(2, kChart * minutes / most), x = side + i * step;
    if (i == kCount - 1) renderer.fillRect(x, base - height, kBar, height, true);
    else renderer.drawRect(x, base - height, kBar, height, 2, true);
    const std::string text = std::to_string(minutes);
    renderer.drawText(SMALL_FONT_ID, x + (kBar - renderer.getTextWidth(SMALL_FONT_ID, text.c_str())) / 2, base - height - small,
                      text.c_str());
  }
  renderer.fillRect(side, base, width - 2 * side, 2, true);
  y = base + 18;

  const auto row = [&](const StrId name, const std::string& value) {
    const int textY = y + (metrics.listRowHeight - renderer.getLineHeight(UI_12_FONT_ID)) / 2;
    renderer.drawText(UI_12_FONT_ID, side, textY, I18N.get(name));
    renderer.drawText(UI_10_FONT_ID, width - side - renderer.getTextWidth(UI_10_FONT_ID, value.c_str(), EpdFontFamily::BOLD),
                      textY + renderer.getFontAscenderSize(UI_12_FONT_ID) - renderer.getFontAscenderSize(UI_10_FONT_ID),
                      value.c_str(), true, EpdFontFamily::BOLD);
    y += metrics.listRowHeight;
  };
  if (!book_.empty()) {
    row(StrId::STR_STATS_BOOK_READ, xoReading::text(times_.book));
    if (times_.minutesLeft >= 0) row(StrId::STR_STATS_BOOK_LEFT, xoReading::text(times_.minutesLeft));
  }
  row(StrId::STR_STATS_ALL_READ, xoReading::text(times_.all));
  row(StrId::STR_STATS_FINISHED, std::to_string(times_.finished));
  row(StrId::STR_STATS_AVERAGE, xoReading::text(times_.average));
  y += 20;
  renderer.fillRoundedRect(side - 10, y, width - 2 * side + 20, metrics.listRowHeight, 6, Color::LightGray);
  // The same box as in the lists of Settings: filled when it is on (Human, 2026-12-31: no words "On" and "Off").
  constexpr int kBox = 22, kDot = 12;
  const int boxX = width - side - kBox - 3, boxY = y + (metrics.listRowHeight - kBox) / 2, in = (kBox - kDot) / 2;
  renderer.drawRoundedRect(boxX, boxY, kBox, kBox, 2, 2, true);
  if (SETTINGS.homeStats != 0) renderer.fillRoundedRect(boxX + in, boxY + in, kDot, kDot, 2, Color::Black);
  row(StrId::STR_STATS_ON_HOME, "");

  const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_TOGGLE), "", "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
