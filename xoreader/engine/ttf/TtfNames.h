// What the name of a TTF or OTF file says: Bitter-BoldItalic.ttf,
// "Noto Serif Semi Bold.otf", Bitter-Italic-VariableFont_wght.ttf, Bitter[wght].ttf.
#pragma once

#include <cstdint>
#include <cstdlib>
#include <string>

namespace xo {

struct TtfName {
  std::string family;     // without the style: files with the same one belong together
  uint8_t style = 0;      // 0 regular, 1 bold, 2 italic, 3 bold italic
  uint16_t weight = 400;  // which the words say
  bool fallback = false;
  // How far it is from the weight of its style. The nearest file is the one to take.
  uint32_t far() const { return static_cast<uint32_t>(std::abs(static_cast<int>(weight) - ((style & 1) != 0 ? 700 : 400))); }
};

// False: no TTF or OTF font.
inline bool ttfName(const std::string& file, TtfName* out) {
  const size_t dot = file.rfind('.');
  if (dot == std::string::npos || dot == 0 || file[0] == '.' || file[0] == '_') return false;
  std::string name = file.substr(0, dot), low = name, ext = file.substr(dot + 1);
  const auto lower = [](std::string& s) {
    for (char& c : s) c = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
  };
  lower(low);
  lower(ext);
  if (ext != "ttf" && ext != "otf") return false;
  *out = TtfName{};
  out->fallback = low.find("fallback") != std::string::npos;
  // The axes of a variable font.
  for (const char* mark : {"[", "-variablefont", "_variablefont", " variablefont"}) {
    const size_t at = low.find(mark);
    if (at != std::string::npos && at > 0) low.resize(at);
  }
  // Words of a style from the end, also joined ones (ExtraBoldItalic).
  static constexpr struct {
    const char* word;
    uint16_t weight;  // 0: italic, 1: nothing
  } kWords[] = {{"extralight", 200}, {"ultralight", 200}, {"extrabold", 800}, {"ultrabold", 800}, {"semibold", 600}, {"demibold", 600},
                {"oblique", 0},      {"italic", 0},       {"regular", 400},   {"medium", 500},    {"normal", 400},   {"light", 300},
                {"black", 900},      {"heavy", 900},      {"extra", 1},       {"ultra", 1},       {"semi", 1},       {"demi", 1},
                {"roman", 400},      {"book", 400},       {"bold", 700},      {"thin", 100},      {"fallback", 1},
                {"it", 0},           {"obl", 0}};  // Adobe: SourceSerif4-BoldIt.otf
  size_t end = low.size();  // of the family
  bool italic = false, first = true;
  uint16_t weight = 0;
  for (bool more = true; more;) {
    more = false;
    size_t from = end;
    while (from > 0 && (low[from - 1] == '-' || low[from - 1] == '_' || low[from - 1] == ' ')) --from;
    for (const auto& w : kWords) {
      const size_t n = std::char_traits<char>::length(w.word);
      if (from < n || low.compare(from - n, n, w.word) != 0) continue;
      // A word needs a sign before it, or a capital: "Bitter-Bold", "BitterBold", not "Seminormal"
      // and not "Kanit-Regular". Or it stands directly before another one: "ExtraBoldItalic".
      const size_t at = from - n;
      const bool starts = at == 0 || low[at - 1] == '-' || low[at - 1] == '_' || low[at - 1] == ' ' || (name[at] >= 'A' && name[at] <= 'Z');
      if (!starts && (first || from < end)) continue;
      if (w.weight == 0) italic = true;
      if (w.weight == 1 && weight == 700) weight = w.word[0] == 's' || w.word[0] == 'd' ? 600 : 800;  // "Semi Bold"
      if (w.weight == 1 && weight == 300) weight = 200;
      if (w.weight > 1 && weight == 0) weight = w.weight;
      end = at;
      first = false;
      more = true;
      break;
    }
  }
  while (end > 0 && (low[end - 1] == '-' || low[end - 1] == '_' || low[end - 1] == ' ')) --end;
  out->weight = weight == 0 ? 400 : weight;
  out->style = static_cast<uint8_t>((out->weight >= 600 ? 1 : 0) | (italic ? 2 : 0));
  out->family = end > 0 ? name.substr(0, end) : name;
  return true;
}

}  // namespace xo
