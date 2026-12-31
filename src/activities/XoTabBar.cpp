#if XO_ENGINE

#include <algorithm>

#include "UiTabListActivity.h"
#include "components/UITheme.h"

namespace fui = freeink::ui;

// The design of 2026-12-31: the names over the full width, the open tab bold with a
// thick line below it, and black while the selection is on the tabs.
void UiTabListActivity::buildTabBarXo(UiScreen& screen) {
  constexpr int kMaxTabs = 8, kSide = 12, kLine = 6, kRule = 2, kTouchBand = 50;
  const auto& metrics = UITheme::getInstance().getMetrics();
  auto& target = screen.target();
  const int count = std::min(tabCount(), kMaxTabs);
  fui::TextStyle plain = screen.theme().smallText;
  plain.align = fui::TextAlign::Center;
  fui::TextStyle bold = plain;
  bold.bold = true;
  const int band = std::max<int>(mappedInput.hasTouch() ? kTouchBand : metrics.tabBarHeight,
                                 target.lineHeight(plain.font) + 10);
  const fui::Rect rect = screen.takeTop(static_cast<int16_t>(band));
  const fui::Rect all = screen.frame().screen();
  const int room = rect.width - 2 * kSide;
  int widths[kMaxTabs], sum = 0;
  for (int i = 0; i < count; ++i) {
    widths[i] = target.measureText(bold.font, tabLabel(i), bold).width;
    sum += widths[i];
  }
  const bool onTabs = ringPos() == 0;
  int x = rect.x + kSide;
  for (int i = 0; i < count; ++i) {
    // Each tab gets the same free space. When the names are too long, they share the width.
    const int width = sum < room ? widths[i] + (room - sum) / count : room / count;
    const fui::Rect tab = fui::makeRect(x, rect.y, width, band - kRule);
    const bool open = activeTab() == i;
    if (open) {
      const auto ink = fui::Paint::solid(fui::Color::Black);
      target.fill(onTabs ? tab : fui::makeRect(tab.x, tab.bottom() - kLine + kRule, width, kLine), ink);
    }
    fui::TextStyle style = open ? bold : plain;
    if (open && onTabs) style.color = fui::Color::White;
    const int line = target.lineHeight(style.font);
    target.text(fui::makeRect(tab.x, tab.y + (tab.height - (onTabs ? 0 : kLine / 2) - line) / 2, width, line), tabLabel(i), style);
    screen.frame().hit(tab, ACTION_TAB, static_cast<int16_t>(i), fui::InputTouch, fui::StateNormal);
    x += width;
  }
  target.fill(fui::makeRect(all.x, rect.bottom() - kRule, all.width, kRule), fui::Paint::solid(fui::Color::Black));
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));
}

#endif
