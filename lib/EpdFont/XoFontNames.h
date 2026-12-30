#pragma once

// XOReader: the small form of a font family in memory. The list stays there while a
// book is open: with std::string and std::vector, 75 families took 7 KB, now less than 2.

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace xo {

// A name in the block of the registry (SdCardFontRegistry::names_). It reads like a std::string.
class FontName {
 public:
  FontName() = default;
  explicit FontName(const char* text) : text_(text) {}
  const char* c_str() const { return text_; }
  bool empty() const { return *text_ == 0; }
  size_t size() const { return std::string_view(text_).size(); }
  operator std::string() const { return text_; }  // NOLINT: as a std::string
  friend bool operator==(const FontName& a, std::string_view b) { return a.text_ == b; }
  friend bool operator==(const FontName& a, const FontName& b) { return std::string_view(a.text_) == b.text_; }
  friend bool operator<(const FontName& a, const FontName& b) { return std::string_view(a.text_) < b.text_; }
  friend std::string operator+(std::string a, const FontName& b) { return std::move(a) + b.text_; }

 private:
  const char* text_ = "";
};

// The files of a TTF family: XoTtfFont reads the folder itself, so the list only knows
// that there are some.
template <typename File>
class NoFiles {
 public:
  void emplace_back() { some_ = true; }
  bool empty() const { return !some_; }
  size_t size() const { return some_ ? 1 : 0; }
  const File* begin() const { return nullptr; }
  const File* end() const { return nullptr; }

 private:
  bool some_ = false;
};

}  // namespace xo
