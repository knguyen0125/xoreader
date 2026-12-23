#pragma once
#include <EpdFontFamily.h>

#include <map>

struct GfxRenderer {
  std::map<int, EpdFontFamily> fonts;
  const std::map<int, EpdFontFamily>& getFontMap() const { return fonts; }
};
