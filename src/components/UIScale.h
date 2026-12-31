#pragma once
#include "fontIds.h"

#if XO_ENGINE
// XOReader's menus have four sizes with one job each: titles 28 px bold, rows and values
// 24 (UI_12), second lines, tabs and headings 20 (UI_10), the status line and buttons 16.
inline constexpr int UI_TITLE_FONT_ID = 0x584F5554;
#endif

// FreeInkUI font slots. Row heights, header height, and touch sizes are not
// chosen here: FreeInkApp derives all metric tokens from the body font's line
// height (themeTokensForLineHeight). One fixed tier for every board — the
// user-facing UI-scale setting was removed.
struct UIScaleSpec {
  int smallFontId;
  int bodyFontId;
  int titleFontId;
};

inline UIScaleSpec uiScaleSpec() {
  UIScaleSpec spec{};
  spec.smallFontId = UI_10_FONT_ID;
  spec.bodyFontId = UI_12_FONT_ID;
  // Titles use the UI font, not a reader font: fui headers draw book and
  // directory titles, and the built-in Ubuntu UI fonts cover Hebrew (plus the
  // size-matched SD CJK fallback) where the NotoSans reader subsets do not.
  // Same font develop's drawHeader used, so script coverage matches develop.
#if XO_ENGINE
  spec.titleFontId = UI_TITLE_FONT_ID;
#else
  spec.titleFontId = UI_12_FONT_ID;
#endif
  return spec;
}
