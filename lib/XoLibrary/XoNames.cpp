#include "XoNames.h"

#include <LibraryText.h>
#include <Utf8.h>

#include <algorithm>
#include <vector>

namespace xolib {
namespace {

bool startsWith(const std::string_view text, const std::string_view lower) {
  if (text.size() < lower.size()) return false;
  for (size_t i = 0; i < lower.size(); ++i) {
    const char c = text[i];
    if ((c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c) != lower[i]) return false;
  }
  return true;
}

bool languageIs(const std::string_view language, const std::string_view code) {
  return startsWith(language, code) && (language.size() == code.size() || language[code.size()] == '-' || language[code.size()] == '_');
}

std::string_view trimmed(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\n' || s.front() == '\r')) s.remove_prefix(1);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\n' || s.back() == '\r')) s.remove_suffix(1);
  return s;
}

std::vector<std::string> wordsOf(const std::string& folded) {
  std::vector<std::string> words;
  size_t i = 0;
  while (i < folded.size()) {
    while (i < folded.size() && folded[i] == ' ') ++i;
    const size_t start = i;
    while (i < folded.size() && folded[i] != ' ') ++i;
    if (i > start) words.push_back(folded.substr(start, i - start));
  }
  return words;
}

std::string sortedWords(std::vector<std::string> words) {
  std::sort(words.begin(), words.end());
  std::string out;
  for (const auto& w : words) {
    if (!out.empty()) out += ' ';
    out += w;
  }
  return out;
}

// One letter or digit is an initial: "Herbert G. Wells" and "Herbert Wells" are one person.
bool isInitial(const std::string& word) {
  const auto* p = reinterpret_cast<const unsigned char*>(word.c_str());
  utf8NextCodepoint(&p);
  return *p == 0;
}

uint32_t lowerCase(const uint32_t cp) {
  if (cp >= 'A' && cp <= 'Z') return cp + 32;
  if (cp >= 0xC0 && cp <= 0xDE && cp != 0xD7) return cp + 32;
  if (cp >= 0x100 && cp <= 0x137) return cp | 1;
  if (cp >= 0x139 && cp <= 0x148) return (cp & 1) != 0 ? cp + 1 : cp;
  if (cp >= 0x14A && cp <= 0x177) return cp | 1;
  if (cp >= 0x179 && cp <= 0x17E) return (cp & 1) != 0 ? cp + 1 : cp;
  if (cp >= 0x1A0 && cp <= 0x1A5) return cp | 1;
  if (cp == 0x1AF) return 0x1B0;
  if (cp >= 0x1E00 && cp <= 0x1EFF) return cp | 1;
  if (cp >= 0x391 && cp <= 0x3A9) return cp + 32;
  if (cp >= 0x410 && cp <= 0x42F) return cp + 32;
  if (cp >= 0x400 && cp <= 0x40F) return cp + 80;
  return cp;
}

// The tone of "oa", "oe" and "uy" can stand on both letters: the second one here.
void moveTone(std::u32string& w) {
  static constexpr char32_t kFrom[] = U"òóỏõọùúủũụ";
  static constexpr char32_t kA[] = U"àáảãạ", kE[] = U"èéẻẽẹ", kY[] = U"ỳýỷỹỵ";
  for (size_t i = 0; i + 1 < w.size(); ++i) {
    for (size_t t = 0; t < 10; ++t) {
      if (w[i] != kFrom[t]) continue;
      const char32_t next = w[i + 1];
      const char32_t* to = t < 5 ? (next == U'a' ? kA : next == U'e' ? kE : nullptr) : next == U'y' ? kY : nullptr;
      if (to == nullptr || i + 2 < w.size()) break;  // "hoàng" has one place only
      w[i] = t < 5 ? U'o' : U'u';
      w[i + 1] = to[t % 5];
      break;
    }
  }
}

bool isSuffix(const std::string& folded) { return folded == "jr" || folded == "sr" || folded == "ii" || folded == "iii" || folded == "iv"; }

}  // namespace

std::string shortened(const std::string_view text, const size_t bytes) {
  if (text.size() <= bytes) return std::string(text);
  std::string out(text.substr(0, bytes));
  // A letter that is cut has a lead byte and too few others behind it.
  size_t i = out.size();
  while (i > 0 && (static_cast<uint8_t>(out[i - 1]) & 0xC0) == 0x80) --i;
  if (i > 0) {
    const auto lead = static_cast<uint8_t>(out[i - 1]);
    const size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
    if (out.size() - (i - 1) < need) out.resize(i - 1);
  }
  return out;
}

std::string authorName(const std::string_view name, const std::string_view sortName, const std::string_view language, const AuthorSort sort) {
  const std::string shown = library::cleanPersonName(name);
  const std::string_view inBook = trimmed(sortName);
  if (sort == AUTHOR_AS_IN_BOOK) return inBook.empty() ? shown : std::string(inBook);
  if (sort != AUTHOR_LAST_NAME) return shown;
  for (const char* code : {"vi", "vie", "zh", "zho", "chi", "ja", "jpn", "ko", "kor"}) {
    if (languageIs(language, code)) return shown;
  }
  // The book knows best where the family name starts ("de Balzac, Honoré").
  if (inBook.find(',') != std::string_view::npos && personKey(inBook) == personKey(shown)) return std::string(inBook);
  size_t end = shown.size();
  size_t space = shown.rfind(' ');
  if (space == std::string::npos) return shown;
  if (isSuffix(library::fold(std::string_view(shown).substr(space + 1)))) {  // "Kurt Vonnegut Jr."
    const size_t before = space > 0 ? shown.rfind(' ', space - 1) : std::string::npos;
    if (before == std::string::npos) return shown;
    end = space;
    space = before;
  }
  std::string out = shown.substr(space + 1, end - space - 1);
  while (!out.empty() && out.back() == ',') out.pop_back();
  return out + ", " + shown.substr(0, space) + shown.substr(end);
}

std::string_view withoutArticle(const std::string_view whole, const std::string_view language) {
  const std::string_view name = trimmed(whole);
  if (languageIs(language, "vi") || languageIs(language, "vie")) return name;
  for (const char* article : {"the ", "an ", "a "}) {
    if (!startsWith(name, article)) continue;
    const std::string_view rest = trimmed(name.substr(std::string_view(article).size()));
    return library::fold(rest).empty() ? name : rest;
  }
  return name;
}

std::string articleName(const std::string_view whole, const std::string_view language, const ArticleSort sort) {
  const std::string_view name = trimmed(whole);
  if (sort != ARTICLE_AT_END) return std::string(name);
  const std::string_view rest = withoutArticle(name, language);
  if (rest.size() == name.size()) return std::string(name);
  return std::string(rest) + ", " + std::string(trimmed(name.substr(0, name.size() - rest.size())));
}

std::string sortKey(const std::string_view shownName) {
  std::string key = library::fold(shownName);
  if (!key.empty() && key[0] == 'd' && letterOf(shownName) == 0x110) key.insert(1, 1, '\xFF');
  // Letters come after digits and signs, so 0 (no letter) is one group at the start.
  return key;
}

std::string articleSortKey(const std::string_view name, const std::string_view language, const ArticleSort sort) {
  return sortKey(sort == ARTICLE_KEEP ? trimmed(name) : withoutArticle(name, language));
}

uint32_t letterOf(const std::string_view shownName) {
  const uint32_t first = library::foldedGroupInitial(library::fold(shownName));
  if (first >= 'a' && first <= 'z') {
    if (first == 'd') {  // fold() makes "d" of đ
      const std::string text(shownName);
      const auto* p = reinterpret_cast<const unsigned char*>(text.c_str());
      while (*p != 0) {
        const uint32_t cp = utf8NextCodepoint(&p);
        if (cp == 0x110 || cp == 0x111) return 0x110;
        std::string one;
        utf8AppendCodepoint(cp, one);
        if (!library::fold(one).empty()) break;  // not a quotation mark
      }
    }
    return first - 32;
  }
  return first;
}

std::string personKey(const std::string_view name) {
  std::vector<std::string> words = wordsOf(library::fold(library::cleanPersonName(name)));
  std::vector<std::string> kept;
  for (const auto& w : words) {
    if (!isInitial(w)) kept.push_back(w);
  }
  // "J. K." has only initials: they are the name then.
  return sortedWords(kept.empty() ? std::move(words) : std::move(kept));
}

bool hasMarks(const std::string_view name) {
  return std::any_of(name.begin(), name.end(), [](const char c) { return (static_cast<uint8_t>(c) & 0x80) != 0; });
}

std::string marksOf(const std::string_view name) {
  const std::string text = utf8ComposeNfc(library::cleanPersonName(name));
  std::vector<std::string> words;
  std::u32string word;
  const auto put = [&] {
    if (word.size() > 1) {
      moveTone(word);
      std::string w;
      for (const char32_t c : word) utf8AppendCodepoint(c, w);
      words.push_back(std::move(w));
    }
    word.clear();
  };
  const auto* p = reinterpret_cast<const unsigned char*>(text.c_str());
  while (*p != 0) {
    const uint32_t cp = lowerCase(utf8NextCodepoint(&p));
    const bool letter = cp >= 0xC0 || (cp >= 'a' && cp <= 'z') || (cp >= '0' && cp <= '9');
    if (letter && !(cp >= 0x2000 && cp < 0x2C00)) word.push_back(cp);
    else put();
  }
  put();
  return sortedWords(std::move(words));
}

int32_t seriesNumber(std::string_view text) {
  text = trimmed(text);
  const bool minus = !text.empty() && text[0] == '-';
  if (minus) text.remove_prefix(1);
  int64_t whole = 0, part = 0;
  int digits = 0, decimals = 0;
  bool dot = false;
  for (const char c : text) {
    if ((c == '.' || c == ',') && !dot) {
      dot = true;
    } else if (c >= '0' && c <= '9') {
      ++digits;
      if (!dot) {
        whole = whole * 10 + (c - '0');
        if (whole > 9999999) return kNoNumber;
      } else if (decimals < 2) {
        part = part * 10 + (c - '0');
        ++decimals;
      }
    } else {
      break;  // "3 of 5"
    }
  }
  if (digits == 0) return kNoNumber;
  if (decimals == 1) part *= 10;
  const auto value = static_cast<int32_t>(whole * 100 + part);
  return minus ? -value : value;
}

std::string seriesNumberText(const int32_t number) {
  if (number == kNoNumber) return {};
  const int32_t n = number < 0 ? -number : number;
  std::string out = (number < 0 ? "-" : "") + std::to_string(n / 100);
  const int32_t part = n % 100;
  if (part != 0) {
    out += '.';
    out += static_cast<char>('0' + part / 10);
    if (part % 10 != 0) out += static_cast<char>('0' + part % 10);
  }
  return out;
}

std::string seriesGroupKey(const std::string_view series, const std::string_view language) {
  std::string key = library::fold(withoutArticle(series, language));
  return key.empty() ? "\x02" + std::string(series) : key;
}

std::string personGroupKey(const std::string_view name) {
  std::string key = personKey(name);
  return key.empty() ? "\x02" + std::string(name) : key;
}

}  // namespace xolib
