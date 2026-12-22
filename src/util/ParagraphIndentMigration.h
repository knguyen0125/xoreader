#pragma once

#include <cstdint>

// XOReader has one more value: 6 follows the book.
#if XO_ENGINE
inline constexpr uint8_t PARAGRAPH_INDENT_MAX = 6;
#else
inline constexpr uint8_t PARAGRAPH_INDENT_MAX = 5;
#endif

constexpr uint8_t migrateParagraphIndentSpaces(const bool hasSavedWidth, const int savedWidth,
                                               const bool extraParagraphSpacing) {
  if (!hasSavedWidth) return extraParagraphSpacing ? 0 : 2;
  if (savedWidth < 0) return 0;
  return savedWidth > PARAGRAPH_INDENT_MAX ? PARAGRAPH_INDENT_MAX : static_cast<uint8_t>(savedWidth);
}
