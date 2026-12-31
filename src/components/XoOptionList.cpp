#if XO_ENGINE

#include <algorithm>

#include "OptionPopup.h"
#include "components/UIScale.h"
#include "components/icons/checkbox.h"

// A choice or the actions for a book, as a list like all others (design of 2026-12-31):
// the title, rows of 48 px with the text at the left, and a box for the value in use.
void OptionPopup::renderList(const GfxRenderer& renderer) const {
  namespace fui = freeink::ui;
  constexpr int kInset = 12, kPad = 8, kRow = 48, kTouchRow = 64, kApart = 24, kBar = 4;
  fui::GfxRendererTarget target = makeUiTarget(renderer);
  refreshSharedUiThemeTokens(target);
  const fui::DeviceContext device = target.deviceContext();
  const fui::InputSnapshot noInput{};
  interactions.beginPublishCycle();
  fui::Frame<INTERACTION_CAPACITY> frame(target, device, noInput, interactions);

  const auto& metrics = UITheme::getInstance().getMetrics();
  renderer.clearScreen();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, renderer.getScreenWidth(), metrics.headerHeight},
                 headline.empty() ? title.c_str() : headline.c_str());
  const int top = metrics.topPadding + metrics.headerHeight + metrics.verticalSpacing, bottom = safe.y + safe.height;
  const int left = safe.x + kInset, width = safe.width - 2 * kInset, count = static_cast<int>(ownedStrings.size());
  const int box = inUse >= 0 ? icon_checkbox_on.w + 12 : 0, lineHeight = renderer.getLineHeight(UI_12_FONT_ID);
  const int plain = device.hasTouch ? kTouchRow : kRow;
  const auto lines = [&](const int i) { return renderer.wrappedText(UI_12_FONT_ID, ownedStrings[i].c_str(), width - 2 * kPad - box, 2); };
  const auto heightOf = [&](const int i) {
    return plain + (std::max<int>(1, static_cast<int>(lines(i).size())) - 1) * lineHeight + (i == apartRow ? kApart : 0);
  };
  // How many rows fit from `from` on.
  const auto fit = [&](const int from) {
    int y = top, n = 0;
    while (from + n < count && n < MAX_VISIBLE_OPTIONS && (y += heightOf(from + n)) <= bottom) ++n;
    return std::max(1, n);
  };
  const int selected = selectedIndex.load();
  firstOption = std::clamp(firstOption + pendingScroll.exchange(0), 0, count - 1);
  while (firstOption > 0 && firstOption - 1 + fit(firstOption - 1) >= count) --firstOption;  // no empty end
  if (followSelection.exchange(false)) {
    firstOption = std::min(firstOption, selected);
    while (selected >= firstOption + fit(firstOption)) ++firstOption;
  }
  const int visible = std::min(fit(firstOption), count - firstOption);
  visibleOptions = visible;

  int y = top;
  for (int i = firstOption; i < firstOption + visible; ++i) {
    const auto text = lines(i);
    const int height = plain + (std::max<int>(1, static_cast<int>(text.size())) - 1) * lineHeight;
    if (i == apartRow) y += kApart;
    if (i == selected && !device.hasTouch) renderer.fillRoundedRect(left, y, width, height, metrics.listRowRadius, Color::LightGray);
    int textY = y + (height - static_cast<int>(text.size()) * lineHeight) / 2;
    for (const auto& line : text) {
      renderer.drawText(UI_12_FONT_ID, left + kPad, textY, line.c_str());
      textY += lineHeight;
    }
    if (inUse >= 0) {
      const freeink::Icon& icon = i == inUse ? icon_checkbox_on : icon_checkbox_off;
      target.bitmap(fui::makeRect(left + width - kPad - icon.w, y + (height - icon.h) / 2, icon.w, icon.h), fui::bitmapFromIcon(icon),
                    fui::BitmapMode::Center, fui::Paint::solid(fui::Color::Black));
    }
    frame.hit(fui::makeRect(left, y, width, height), ACTION_OPTION, static_cast<int16_t>(i), fui::InputTouch);
    y += height;
  }
  if (visible < count) {
    const int track = bottom - top, thumb = std::max(kBar, track * visible / count), x = safe.x + safe.width - kBar;
    renderer.fillRectDither(x, top, kBar, track, Color::LightGray);
    renderer.fillRect(x, top + (track - thumb) * firstOption / std::max(1, count - visible), kBar, thumb, true);
  }
  interactions.publish();
  uiReady = true;
}

#endif
