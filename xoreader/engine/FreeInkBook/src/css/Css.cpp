// FreeInkBook CSS, XOReader version: tolerant parser, selectors with
// combinators, and a cascade with origins. See css/Css.h.

#include "text/Emphasis.h"
#include "css/Css.h"

#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include <new>
#include <type_traits>
#include <utility>

namespace freeink {
namespace book {

namespace {

constexpr uint32_t kMaxSheetBytes = 64 * 1024;
constexpr uint16_t kMaxMatches = 96;

bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

uint32_t hashLower(const char* s, uint32_t len) {
  uint32_t hash = 2166136261u;
  for (uint32_t i = 0; i < len; ++i) {
    hash ^= static_cast<uint8_t>(lower(s[i]));
    hash *= 16777619u;
  }
  return hash == 0 ? 1 : hash;
}

struct Cursor {
  const char* p;
  const char* end;

  bool done() const { return p >= end; }
  char peek() const { return p < end ? *p : '\0'; }
  void skipSpaceAndComments() {
    for (;;) {
      while (p < end && isSpace(*p)) ++p;
      if (p + 1 < end && p[0] == '/' && p[1] == '*') {
        p += 2;
        while (p + 1 < end && !(p[0] == '*' && p[1] == '/')) ++p;
        p = p + 2 <= end ? p + 2 : end;
        continue;
      }
      return;
    }
  }
};

// Parses "<number><unit>" into % of em. Returns false if unusable.
int16_t clampPct(int32_t pct, int32_t lo, int32_t hi);
// px, pt, vh and rem do not depend on the font size of the element.
bool ofRoot(const char* v, uint32_t len) {
  if (len < 3) return false;
  const char a = lower(v[len - 2]), b = lower(v[len - 1]);
  return (a == 'p' && (b == 'x' || b == 't')) || (a == 'v' && b == 'h') || (len > 3 && lower(v[len - 3]) == 'r' && a == 'e' && b == 'm');
}
int16_t cssLength(const char* v, uint32_t len, int32_t pct, int32_t lo, int32_t hi) {
  const int32_t c = clampPct(pct, lo, hi);
  if (c == 0 || !ofRoot(v, len)) return static_cast<int16_t>(c);
  return static_cast<int16_t>(c > 0 ? kCssOfRoot + c : c - kCssOfRoot);
}
// The value of a margin or padding: % of em, or a share of the width.
int16_t sideLength(const char* v, uint32_t len, int32_t pct) {
  if (len > 1 && v[len - 1] == '%' && pct > 0) return static_cast<int16_t>(kCssOfWidth + 10 * (pct < 100 ? pct : 100));
  return cssLength(v, len, pct, 0, 1000);
}

bool lengthToPct(const char* v, uint32_t len, int32_t* out, bool* rootRelativeOut = nullptr) {
  if (rootRelativeOut != nullptr) *rootRelativeOut = false;
  uint32_t i = 0;
  bool neg = false;
  if (i < len && (v[i] == '-' || v[i] == '+')) {
    neg = v[i] == '-';
    ++i;
  }
  int32_t whole = 0;
  int32_t frac = 0;
  int32_t fracDiv = 1;
  bool any = false;
  while (i < len && v[i] >= '0' && v[i] <= '9') {
    whole = whole * 10 + (v[i] - '0');
    if (whole > 100000) whole = 100000;
    ++i;
    any = true;
  }
  if (i < len && v[i] == '.') {
    ++i;
    while (i < len && v[i] >= '0' && v[i] <= '9' && fracDiv < 1000) {
      frac = frac * 10 + (v[i] - '0');
      fracDiv *= 10;
      ++i;
      any = true;
    }
    while (i < len && v[i] >= '0' && v[i] <= '9') ++i;
  }
  if (!any) return false;
  const char* unit = v + i;
  const uint32_t unitLen = len - i;
  const auto unitIs = [&](const char* name) {
    for (uint32_t k = 0; k < unitLen; ++k) {
      if (lower(unit[k]) != name[k]) return false;
    }
    return true;
  };
  int32_t pct;
  if (unitLen == 0 && whole == 0 && frac == 0) {
    pct = 0;
  } else if (unitLen == 2 && unitIs("em")) {
    pct = whole * 100 + frac * 100 / fracDiv;
  } else if (unitLen == 3 && unitIs("rem")) {
    pct = whole * 100 + frac * 100 / fracDiv;
    if (rootRelativeOut != nullptr) *rootRelativeOut = true;
  } else if (unitLen == 1 && unit[0] == '%') {
    pct = whole + (fracDiv > 1 ? frac / fracDiv : 0);
  } else if (unitLen == 2 && unitIs("px")) {
    pct = (whole * 100 + frac * 100 / fracDiv) / 16;  // 16 px nominal em
  } else if (unitLen == 2 && unitIs("pt")) {
    pct = (whole * 100 + frac * 100 / fracDiv) / 12;  // 12 pt nominal em
  } else if (unitLen == 2 && unitIs("vh")) {
    pct = whole * 50;  // about 1 % of a page height in em; used only for spacing
  } else {
    return false;
  }
  *out = neg ? -pct : pct;
  return true;
}

int16_t clampPct(int32_t v, int32_t lo, int32_t hi) {
  return static_cast<int16_t>(v < lo ? lo : (v > hi ? hi : v));
}

// Splits a shorthand value into up to 4 parts.
uint32_t splitParts(const char* value, uint32_t valueLen, const char* parts[4], uint32_t lens[4]) {
  uint32_t count = 0;
  uint32_t i = 0;
  while (i < valueLen && count < 4) {
    while (i < valueLen && isSpace(value[i])) ++i;
    const uint32_t start = i;
    while (i < valueLen && !isSpace(value[i])) ++i;
    if (i > start) {
      parts[count] = value + start;
      lens[count] = i - start;
      ++count;
    }
  }
  return count;
}

bool containsWord(const char* value, uint32_t len, const char* word);

// XOReader: the reader has one font and one for code. A family with one of
// these names is for code ("Courier New", "DejaVu Sans Mono", "SourceCodePro").
bool namesMonospace(const char* value, uint32_t len) {
  static const char* const kNames[] = {"mono", "courier", "consolas", "menlo", "code", "typewriter"};
  for (uint32_t i = 0; i < len; ++i) {
    for (const char* name : kNames) {
      const uint32_t n = static_cast<uint32_t>(strlen(name));
      if (i + n > len) continue;
      uint32_t k = 0;
      while (k < n && (value[i + k] | 0x20) == name[k]) ++k;
      if (k < n) continue;
      if (name[0] == 'm' && name[1] == 'o' && i + 5 <= len && (value[i + 4] | 0x20) == 't') continue;  // "Monotype Corsiva"
      return true;
    }
  }
  return false;
}

bool containsWord(const char* value, uint32_t len, const char* word) {
  const uint32_t wl = static_cast<uint32_t>(strlen(word));
  for (uint32_t i = 0; i + wl <= len; ++i) {
    if (strncmp(value + i, word, wl) == 0 && (i == 0 || isSpace(value[i - 1])) &&
        (i + wl == len || isSpace(value[i + wl]))) {
      return true;
    }
  }
  return false;
}

// XOReader: a border value ("1px solid #000", "none", "thin dotted") as a
// line width in pixels: 0 for no line, -1 when the value says nothing.
// CSS draws no line without a style, so a width alone gives 0.
int8_t parseBorder(const char* value, uint32_t valueLen, bool styleOnly) {
  const char* parts[4] = {nullptr, nullptr, nullptr, nullptr};
  uint32_t lens[4] = {0, 0, 0, 0};
  const uint32_t count = splitParts(value, valueLen, parts, lens);
  bool styled = false, none = false;
  int32_t width = -1;
  for (uint32_t k = 0; k < count; ++k) {
    const auto is = [&](const char* w) { return lens[k] == strlen(w) && strncmp(parts[k], w, lens[k]) == 0; };
    if (is("none") || is("hidden")) none = true;
    else if (is("solid") || is("double") || is("dashed") || is("dotted") || is("groove") || is("ridge") ||
             is("inset") || is("outset")) styled = true;
    else if (is("thin")) width = 1;
    else if (is("medium")) width = 3;
    else if (is("thick")) width = 5;
    else if (parts[k][0] == '0' && lens[k] == 1) width = 0;
    else if (parts[k][0] >= '0' && parts[k][0] <= '9') {
      const bool em = lens[k] > 2 && strncmp(parts[k] + lens[k] - 2, "em", 2) == 0;
      width = em ? 2 : atoi(parts[k]);
      if (width == 0 && parts[k][0] == '0' && lens[k] > 1 && parts[k][1] == '.') width = 1;  // 0.5px
    }
  }
  if (none || width == 0) return 0;
  if (styleOnly) return styled ? 1 : -1;
  if (!styled) return count > 0 ? 0 : -1;
  if (width < 0) width = 3;
  return static_cast<int8_t>(width > 6 ? 6 : (width < 1 ? 1 : width));
}

// XOReader: the style of a border value that has a line (CssDecl::borderS).
int8_t borderStyleOf(const char* value, uint32_t valueLen) {
  return containsWord(value, valueLen, "dotted")   ? 2
         : containsWord(value, valueLen, "dashed") ? 3
         : containsWord(value, valueLen, "double") ? 4
                                                   : 1;
}

// XOReader: whether a value asks for most of the screen's height: "100vh",
// "calc(98vh - 3em)".
bool mostOfScreen(const char* v, uint32_t len) {
  for (uint32_t i = 0; i + 3 < len + 1; ++i) {
    if (v[i] < '0' || v[i] > '9') continue;
    int n = 0;
    while (i < len && v[i] >= '0' && v[i] <= '9' && n < 1000) n = n * 10 + (v[i++] - '0');
    while (i < len && ((v[i] >= '0' && v[i] <= '9') || v[i] == '.')) ++i;
    if (i + 1 < len && v[i] == 'v' && v[i + 1] == 'h') return n >= 60;
  }
  return false;
}

// XOReader: `content` of ::before and ::after: texts in quotes and the quote
// words. With attr(), counter() or url() there is no text.
void parseContent(const char* v, uint32_t len, CssDecl* decl) {
  char out[sizeof(decl->content)] = {};
  uint32_t n = 0;
  const auto put = [&](uint32_t cp) {
    char utf8[4];
    uint32_t k = 0;
    if (cp < 0x80) utf8[k++] = static_cast<char>(cp);
    else if (cp < 0x800) utf8[k++] = static_cast<char>(0xC0 | cp >> 6), utf8[k++] = static_cast<char>(0x80 | (cp & 63));
    else if (cp < 0x10000) {
      utf8[k++] = static_cast<char>(0xE0 | cp >> 12);
      utf8[k++] = static_cast<char>(0x80 | (cp >> 6 & 63));
      utf8[k++] = static_cast<char>(0x80 | (cp & 63));
    }
    if (k == 0 || n + k >= sizeof(out)) return;
    memcpy(out + n, utf8, k);
    n += k;
  };
  decl->contentSet = 0;
  memset(decl->content, 0, sizeof(decl->content));
  for (uint32_t i = 0; i < len;) {
    if (isSpace(v[i])) {
      ++i;
    } else if (v[i] == '"' || v[i] == '\'') {
      const char quote = v[i++];
      while (i < len && v[i] != quote) {
        if (v[i] != '\\') {
          // Bytes of UTF-8 as they are; never a part of a character.
          uint32_t k = 1;
          while (i + k < len && (static_cast<uint8_t>(v[i + k]) & 0xC0) == 0x80) ++k;
          if (n + k < sizeof(out)) {
            memcpy(out + n, v + i, k);
            n += k;
          }
          i += k;
          continue;
        }
        ++i;
        uint32_t cp = 0, digits = 0;
        const auto hex = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
        while (i < len && digits < 6 && hex(v[i]) >= 0) cp = cp << 4 | static_cast<uint32_t>(hex(v[i++])), ++digits;
        if (digits == 0 && i < len) put(static_cast<uint8_t>(v[i++]));
        else put(cp == 0xA || cp == 0xD ? ' ' : cp);
        if (digits > 0 && i < len && isSpace(v[i])) ++i;  // it ends the number
      }
      ++i;
    } else {
      const char* word = v + i;
      while (i < len && !isSpace(v[i]) && v[i] != '"' && v[i] != '\'') ++i;
      const uint32_t w = static_cast<uint32_t>(v + i - word);
      if (w == 10 && strncmp(word, "open-quote", 10) == 0) put(CssDecl::kOpenQuote);
      else if (w == 11 && strncmp(word, "close-quote", 11) == 0) put(CssDecl::kCloseQuote);
      else return;
    }
  }
  if (n == 0) return;
  memcpy(decl->content, out, sizeof(out));
  decl->contentSet = 1;
}

// XOReader: `initial` for the properties of CssDecl. `reset`: the property
// inherits, and this takes an earlier value away.
struct InitialValue {
  const char* prop;
  const char* value;
  uint32_t reset;
};
constexpr InitialValue kInitialValues[] = {
    {"text-align", "start", CssDecl::kResetAlign},
    {"text-indent", "0", CssDecl::kResetIndent},
    {"font-size", "1rem", CssDecl::kResetSize},
    {"font-weight", "normal", CssDecl::kResetWeight},
    {"font-style", "normal", CssDecl::kResetStyle},
    {"font-variant", "normal", CssDecl::kResetCaps},
    {"font-variant-caps", "normal", CssDecl::kResetCaps},
    {"font-variant-numeric", "normal", CssDecl::kResetFigures},
    {"line-height", "normal", CssDecl::kResetLineHeight},
    {"letter-spacing", "normal", CssDecl::kResetSpacing},
    {"text-transform", "none", CssDecl::kResetTransform},
    {"white-space", "normal", CssDecl::kResetWhiteSpace},
    {"list-style-type", "disc", CssDecl::kResetListStyle},
    {"list-style-position", "outside", CssDecl::kResetListInside},
    {"list-style", "disc", CssDecl::kResetListStyle | CssDecl::kResetListInside},
    {"visibility", "visible", CssDecl::kResetVisibility},
    {"hyphens", "manual", CssDecl::kResetHyphens},
    {"quotes", "auto", CssDecl::kResetQuotes},
    {"font-family", "serif", CssDecl::kResetFamily},
    {"orphans", "2", CssDecl::kResetOrphans},
    {"widows", "2", CssDecl::kResetWidows},
    {"margin", "0", 0},
    {"margin-top", "0", 0},
    {"margin-right", "0", 0},
    {"margin-bottom", "0", 0},
    {"margin-left", "0", 0},
    {"padding", "0", 0},
    {"padding-top", "0", 0},
    {"padding-right", "0", 0},
    {"padding-bottom", "0", 0},
    {"padding-left", "0", 0},
    {"border", "none", 0},
    {"border-top", "none", 0},
    {"border-right", "none", 0},
    {"border-bottom", "none", 0},
    {"border-left", "none", 0},
    {"border-style", "none", 0},
    {"display", "inline", 0},
    {"float", "none", 0},
    {"clear", "none", 0},
    {"position", "static", 0},
    {"width", "auto", 0},
    {"max-width", "none", 0},
    {"text-decoration", "none", 0},
    {"text-decoration-line", "none", 0},
    {"vertical-align", "baseline", 0},
    {"content", "none", 0},
    {"page-break-before", "auto", 0},
    {"page-break-after", "auto", 0},
    {"page-break-inside", "auto", 0},
    {"break-before", "auto", 0},
    {"break-after", "auto", 0},
    {"break-inside", "auto", 0},
};

void applyDeclaration(CssDecl* decl, const char* prop, uint32_t propLen, const char* value,
                      uint32_t valueLen) {
  while (valueLen > 0 && isSpace(value[0])) {
    ++value;
    --valueLen;
  }
  while (valueLen > 0 && isSpace(value[valueLen - 1])) --valueLen;
  if (valueLen == 0) return;

  auto propIs = [&](const char* name) {
    return propLen == strlen(name) && strncmp(prop, name, propLen) == 0;
  };
  auto valueIs = [&](const char* name) {
    if (valueLen != strlen(name)) return false;
    for (uint32_t k = 0; k < valueLen; ++k) {
      if (lower(value[k]) != name[k]) return false;
    }
    return true;
  };

  const bool initial = valueIs("initial"), inherit = valueIs("inherit"), unset = valueIs("unset");
  if (initial || inherit || unset) {
    for (const InitialValue& v : kInitialValues) {
      if (!propIs(v.prop)) continue;
      if (initial || (unset && v.reset == 0)) {
        applyDeclaration(decl, prop, propLen, v.value, static_cast<uint32_t>(strlen(v.value)));
      } else if (v.reset != 0) {
        decl->reset(v.reset);
      }
      return;  // `inherit` for a property that does not inherit: no change
    }
    return;
  }

  int32_t pct = 0;
  if (propIs("font-size")) {
    static constexpr struct { const char* name; uint8_t pct; bool ofParent; } kSizes[] = {
        {"xx-small", 58, false}, {"x-small", 69, false}, {"small", 87, false}, {"medium", 100, false}, {"large", 120, false},
        {"x-large", 150, false}, {"xx-large", 200, false}, {"smaller", 87, true}, {"larger", 120, true}};
    for (const auto& k : kSizes) {
      if (!valueIs(k.name)) continue;
      decl->sizePct = k.pct;
      decl->sizeRootRelative = !k.ofParent;
      return;
    }
    bool rootRelative = false;
    if (lengthToPct(value, valueLen, &pct, &rootRelative) && pct > 0) {
      decl->sizePct = static_cast<uint16_t>(pct > 400 ? 400 : pct);
      decl->sizeRootRelative = rootRelative || ofRoot(value, valueLen);
    }
  } else if (propIs("font-weight")) {
    if (valueIs("bold") || valueIs("bolder")) decl->weightBold = 1;
    else if (valueIs("normal") || valueIs("lighter")) decl->weightBold = 0;
    else if (value[0] >= '1' && value[0] <= '9') decl->weightBold = value[0] >= '6' ? 1 : 0;
  } else if (propIs("font-style")) {
    if (valueIs("italic") || valueIs("oblique")) decl->styleItalic = 1;
    else if (valueIs("normal")) decl->styleItalic = 0;
  } else if (propIs("font-variant") || propIs("font-variant-caps")) {
    if (containsWord(value, valueLen, "all-small-caps")) decl->smallCaps = 2;
    else if (containsWord(value, valueLen, "small-caps")) decl->smallCaps = 1;
    else if (valueIs("normal")) decl->smallCaps = 0;
    if (containsWord(value, valueLen, "oldstyle-nums")) decl->oldstyleNums = 1;
    else if (containsWord(value, valueLen, "lining-nums")) decl->oldstyleNums = 0;
  } else if (propIs("font-variant-numeric")) {
    // XOReader: old-style figures (SE sets them on body).
    if (containsWord(value, valueLen, "oldstyle-nums")) decl->oldstyleNums = 1;
    else if (containsWord(value, valueLen, "lining-nums") || valueIs("normal")) decl->oldstyleNums = 0;
  } else if (propIs("visibility")) {
    // XOReader: hidden text keeps its space and is not drawn.
    if (valueIs("hidden") || valueIs("collapse")) decl->visibility = 1;
    else if (valueIs("visible")) decl->visibility = 0;
  } else if (propIs("text-transform")) {
    // XOReader. SE's compatible build writes all-small-caps as
    // small-caps + text-transform: lowercase.
    if (valueIs("uppercase")) decl->textTransform = 1;
    else if (valueIs("lowercase")) decl->textTransform = 2;
    else if (valueIs("capitalize")) decl->textTransform = 3;
    else if (valueIs("none")) decl->textTransform = 0;
  } else if (propIs("text-align")) {
    if (valueIs("left")) decl->align = TextAlign::Left;
    else if (valueIs("right")) decl->align = TextAlign::Right;
    else if (valueIs("start")) decl->align = TextAlign::Start;
    else if (valueIs("end")) decl->align = TextAlign::End;
    else if (valueIs("center")) decl->align = TextAlign::Center;
    else if (valueIs("justify")) decl->align = TextAlign::Justify;
  } else if (propIs("direction")) {
    if (valueIs("rtl")) decl->direction = 1;
    else if (valueIs("ltr")) decl->direction = 0;
  } else if (propIs("unicode-bidi")) {
    decl->unicodeBidi = valueIs("embed") || valueIs("isolate") ? 1 : valueIs("bidi-override") || valueIs("isolate-override") ? 2 : valueIs("plaintext") ? 3 : 0;
  } else if (propIs("text-indent")) {
    if (lengthToPct(value, valueLen, &pct)) {
      decl->textIndentPct = cssLength(value, valueLen, pct, -1000, 1000);
      decl->textIndentSet = true;
      // XOReader: a % indent is a share of the text width, as in CSS.
      decl->textIndentWidth = valueLen > 1 && value[valueLen - 1] == '%' ? 1 : 0;
    }
  } else if (propIs("line-height")) {
    // XOReader: normal, a number (times the font size), em, % or px.
    if (valueIs("normal")) {
      decl->lineHeightPct = 0;
    } else if (lengthToPct(value, valueLen, &pct)) {
      decl->lineHeightPct = cssLength(value, valueLen, pct, 0, 1000);
    } else {
      // A plain number: "3" or "1.5".
      int32_t whole = 0, frac = 0, div = 1;
      uint32_t i = 0;
      bool any = false;
      while (i < valueLen && value[i] >= '0' && value[i] <= '9') whole = whole * 10 + (value[i++] - '0'), any = true;
      if (i < valueLen && value[i] == '.') {
        ++i;
        while (i < valueLen && value[i] >= '0' && value[i] <= '9' && div < 1000) frac = frac * 10 + (value[i++] - '0'), div *= 10, any = true;
      }
      if (any && i == valueLen) decl->lineHeightPct = clampPct(whole * 100 + frac * 100 / div, 0, 1000);
    }
  } else if (propIs("page-break-before") || propIs("break-before") || propIs("page-break-after") ||
             propIs("break-after") || propIs("page-break-inside") || propIs("break-inside")) {
    int8_t v = -1;
    if (valueIs("auto")) v = 0;
    else if (valueIs("always") || valueIs("page") || valueIs("left") || valueIs("right") || valueIs("recto") || valueIs("verso")) v = 1;
    else if (valueIs("avoid") || valueIs("avoid-page")) v = 2;
    if (v >= 0) {
      const char last = prop[propLen - 1];  // befor(e), afte(r), insid(e)
      if (last == 'r') decl->breakAfter = v;
      else if (prop[propLen - 2] == 'd') decl->breakInside = v;
      else decl->breakBefore = v;
    }
  } else if (propIs("orphans") || propIs("widows")) {
    if (valueLen == 1 && value[0] >= '1' && value[0] <= '9') {
      (propIs("orphans") ? decl->orphans : decl->widows) = static_cast<int8_t>(value[0] - '0');
    }
  } else if (propIs("white-space")) {
    if (valueIs("normal")) decl->whiteSpace = 0;
    else if (valueIs("pre")) decl->whiteSpace = 1;
    else if (valueIs("nowrap")) decl->whiteSpace = 2;
    else if (valueIs("pre-wrap") || valueIs("break-spaces")) decl->whiteSpace = 3;
    else if (valueIs("pre-line")) decl->whiteSpace = 4;
  } else if (propIs("float")) {
    if (valueIs("left")) decl->floatLeft = 1;
    else if (valueIs("right")) decl->floatLeft = 2;
    else if (valueIs("none")) decl->floatLeft = 0;
  } else if (propIs("clear")) {
    decl->clear = valueIs("left") ? 1 : valueIs("right") ? 2 : valueIs("both") ? 3 : 0;
  } else if (propIs("letter-spacing")) {
    // XOReader: extra space after each character, in % of em.
    if (valueIs("normal")) decl->letterSpacingPct = 0;
    else if (lengthToPct(value, valueLen, &pct)) decl->letterSpacingPct = clampPct(pct, -20, 100);
  } else if (propIs("margin-left")) {
    if (valueIs("auto")) decl->marginLeftAuto = 1;
    else if (lengthToPct(value, valueLen, &pct)) {
      decl->marginLeftPct = sideLength(value, valueLen, pct);
      decl->marginLeftNegPct = pct < 0 ? cssLength(value, valueLen, -pct, 0, 1000) : 0;  // XOReader
      decl->marginLeftAuto = 0;
    }
  } else if (propIs("margin-right")) {
    if (valueIs("auto")) decl->marginRightAuto = 1;
    else if (lengthToPct(value, valueLen, &pct)) {
      decl->marginRightPct = sideLength(value, valueLen, pct);
      decl->marginRightAuto = 0;
    }
  } else if (propIs("padding-right")) {
    if (lengthToPct(value, valueLen, &pct)) decl->paddingRightPct = sideLength(value, valueLen, pct);
  } else if (propIs("padding-top")) {
    if (lengthToPct(value, valueLen, &pct)) decl->paddingTopPct = sideLength(value, valueLen, pct);
  } else if (propLen >= 6 && strncmp(prop, "border", 6) == 0) {
    // XOReader: border, border-<side>, border-width, border-style and
    // border-<side>-width or -style.
    static const char* const kSides[] = {"-top", "-right", "-bottom", "-left"};
    int from = 0, to = 4;
    const char* rest = prop + 6;
    uint32_t restLen = propLen - 6;
    for (int k = 0; k < 4; ++k) {
      const uint32_t n = static_cast<uint32_t>(strlen(kSides[k]));
      if (restLen < n || strncmp(rest, kSides[k], n) != 0 || (restLen > n && rest[n] != '-')) continue;
      from = k;
      to = k + 1;
      rest += n;
      restLen -= n;
      break;
    }
    const bool styles = restLen == 6 && strncmp(rest, "-style", 6) == 0;
    const bool widths = restLen == 6 && strncmp(rest, "-width", 6) == 0;
    if (restLen != 0 && !styles && !widths) return;  // colors, radius, spacing, collapse
    if (!styles && !widths) {
      const int8_t px = parseBorder(value, valueLen, false);
      for (int k = from; k < to && px >= 0; ++k) {
        decl->borderW[k] = px;
        decl->borderS[k] = px > 0 ? borderStyleOf(value, valueLen) : 0;
      }
      return;
    }
    const char* parts[4] = {nullptr, nullptr, nullptr, nullptr};
    uint32_t lens[4] = {0, 0, 0, 0};
    const uint32_t count = splitParts(value, valueLen, parts, lens);
    if (count == 0) return;
    const uint32_t which[4] = {0, count > 1 ? 1u : 0u, count > 2 ? 2u : 0u, count > 3 ? 3u : count > 1 ? 1u : 0u};
    for (int k = from; k < to; ++k) {
      const uint32_t part = to - from == 1 ? 0 : which[k];
      if (styles) {
        const int8_t v = parseBorder(parts[part], lens[part], true);
        if (v >= 0) decl->borderS[k] = v > 0 ? borderStyleOf(parts[part], lens[part]) : 0;
      } else {
        // A width alone: as in "1px solid".
        char text[24];
        snprintf(text, sizeof(text), "%.*s solid", static_cast<int>(lens[part] < 12 ? lens[part] : 12), parts[part]);
        const int8_t v = parseBorder(text, static_cast<uint32_t>(strlen(text)), false);
        if (v >= 0) decl->borderW[k] = v;
      }
    }
  } else if (propIs("padding-bottom")) {
    if (lengthToPct(value, valueLen, &pct)) decl->paddingBottomPct = sideLength(value, valueLen, pct);
  } else if (propIs("list-style-type") || propIs("list-style")) {
    // XOReader: list markers.
    static const char* const kTypes[] = {"none", "disc", "circle", "square", "decimal", "lower-roman",
                                         "upper-roman", "lower-alpha", "upper-alpha"};
    for (int8_t k = 0; k < 9; ++k) {
      if (containsWord(value, valueLen, kTypes[k])) decl->listStyle = k;
    }
    if (containsWord(value, valueLen, "lower-latin")) decl->listStyle = 7;
    if (containsWord(value, valueLen, "upper-latin")) decl->listStyle = 8;
    if (propIs("list-style")) decl->listInside = containsWord(value, valueLen, "inside") ? 1 : 0;
  } else if (propIs("list-style-position")) {
    decl->listInside = valueIs("inside") ? 1 : 0;
  } else if (propIs("content")) {
    parseContent(value, valueLen, decl);
  } else if (propIs("font")) {
    // [style variant weight] size[/line-height] family
    const char* parts[8];
    uint32_t lens[8];
    uint32_t n = 0;
    for (uint32_t i = 0; i < valueLen && n < 8;) {
      while (i < valueLen && isSpace(value[i])) ++i;
      parts[n] = value + i;
      while (i < valueLen && !isSpace(value[i])) ++i;
      lens[n] = static_cast<uint32_t>(value + i - parts[n]);
      if (lens[n] > 0) ++n;
    }
    decl->styleItalic = decl->weightBold = decl->smallCaps = decl->lineHeightPct = 0;
    for (uint32_t k = 0; k < n; ++k) {
      const auto is = [&](const char* w) { return lens[k] == strlen(w) && strncmp(parts[k], w, lens[k]) == 0; };
      if (is("italic") || is("oblique")) decl->styleItalic = 1;
      else if (is("small-caps")) decl->smallCaps = 1;
      else if (is("bold") || is("bolder") || is("600") || is("700") || is("800") || is("900")) decl->weightBold = 1;
      else if (is("normal") || is("lighter") || (lens[k] == 3 && parts[k][1] == '0' && parts[k][2] == '0')) continue;
      else {
        const char* slash = static_cast<const char*>(memchr(parts[k], '/', lens[k]));
        const uint32_t size = slash != nullptr ? static_cast<uint32_t>(slash - parts[k]) : lens[k];
        applyDeclaration(decl, "font-size", 9, parts[k], size);
        if (slash != nullptr) applyDeclaration(decl, "line-height", 11, slash + 1, lens[k] - size - 1);
        decl->mono = namesMonospace(value, valueLen) ? 1 : 0;
        break;  // the family names follow
      }
    }
  } else if (propIs("max-width")) {
    if (valueLen > 1 && value[valueLen - 1] == '%' && lengthToPct(value, valueLen, &pct) && pct > 0) {
      decl->maxWidthPct = static_cast<int8_t>(pct > 100 ? 100 : pct);
      decl->maxWidthEm = 0;
    } else if (valueIs("none")) {
      decl->maxWidthPct = 0;
      decl->maxWidthEm = 0;
    } else if (lengthToPct(value, valueLen, &pct) && pct > 0) {
      decl->maxWidthPct = 0;
      decl->maxWidthEm = cssLength(value, valueLen, pct, 1, 10000);
    }
  } else if (propIs("margin-top")) {
    // XOReader: a % margin is a share of the text width, as in CSS.
    if (valueLen > 1 && value[valueLen - 1] == '%' && lengthToPct(value, valueLen, &pct)) {
      decl->marginTopWidthPct = static_cast<int8_t>(pct < 0 ? 0 : (pct > 100 ? 100 : pct));
    } else if (lengthToPct(value, valueLen, &pct)) {
      decl->marginTopPct = cssLength(value, valueLen, pct, 0, 1000);
      decl->marginTopNegPct = pct < 0 ? cssLength(value, valueLen, -pct, 0, 1000) : 0;
      decl->marginTopWidthPct = 0;
    }
  } else if (propIs("margin-bottom")) {
    if (lengthToPct(value, valueLen, &pct)) {
      decl->marginBottomPct = sideLength(value, valueLen, pct);
      decl->marginBottomNegPct = pct < 0 ? cssLength(value, valueLen, -pct, 0, 1000) : 0;
    }
  } else if (propIs("padding-left")) {
    if (lengthToPct(value, valueLen, &pct)) decl->paddingLeftPct = sideLength(value, valueLen, pct);
  } else if (propIs("margin") || propIs("padding")) {
    const char* parts[4] = {nullptr, nullptr, nullptr, nullptr};
    uint32_t lens[4] = {0, 0, 0, 0};
    const uint32_t count = splitParts(value, valueLen, parts, lens);
    if (count == 0) return;
    const uint32_t bottomIdx = count >= 3 ? 2 : 0;
    const uint32_t leftIdx = count >= 4 ? 3 : (count >= 2 ? 1 : 0);
    const uint32_t rightIdx = count >= 2 ? 1 : 0;
    int32_t top = 0, bottom = 0, left = 0, right = 0;
    const bool hasTop = lengthToPct(parts[0], lens[0], &top);
    const bool hasBottom = lengthToPct(parts[bottomIdx], lens[bottomIdx], &bottom);
    const bool hasLeft = lengthToPct(parts[leftIdx], lens[leftIdx], &left);
    const bool hasRight = lengthToPct(parts[rightIdx], lens[rightIdx], &right);
    const auto isAuto = [&](uint32_t k) { return lens[k] == 4 && strncmp(parts[k], "auto", 4) == 0; };
    if (propIs("margin")) {
      if (hasTop && lens[0] > 1 && parts[0][lens[0] - 1] == '%') {
        decl->marginTopWidthPct = static_cast<int8_t>(top < 0 ? 0 : top > 100 ? 100 : top);
      } else if (hasTop) {
        decl->marginTopPct = cssLength(parts[0], lens[0], top, 0, 1000);
        decl->marginTopNegPct = top < 0 ? cssLength(parts[0], lens[0], -top, 0, 1000) : 0;
        decl->marginTopWidthPct = 0;
      }
      if (hasBottom) decl->marginBottomPct = sideLength(parts[bottomIdx], lens[bottomIdx], bottom);
      if (hasBottom) decl->marginBottomNegPct = bottom < 0 ? cssLength(parts[bottomIdx], lens[bottomIdx], -bottom, 0, 1000) : 0;
      if (hasLeft) decl->marginLeftPct = sideLength(parts[leftIdx], lens[leftIdx], left);
      if (hasLeft) decl->marginLeftNegPct = left < 0 ? cssLength(parts[leftIdx], lens[leftIdx], -left, 0, 1000) : 0;  // XOReader
      if (hasRight) decl->marginRightPct = sideLength(parts[rightIdx], lens[rightIdx], right);
      // XOReader: auto side margins (centered blocks).
      if (hasLeft || isAuto(leftIdx)) decl->marginLeftAuto = isAuto(leftIdx) ? 1 : 0;
      if (hasRight || isAuto(rightIdx)) decl->marginRightAuto = isAuto(rightIdx) ? 1 : 0;
    } else {
      if (hasLeft) decl->paddingLeftPct = sideLength(parts[leftIdx], lens[leftIdx], left);
      if (hasRight) decl->paddingRightPct = sideLength(parts[rightIdx], lens[rightIdx], right);
      if (hasBottom) decl->paddingBottomPct = sideLength(parts[bottomIdx], lens[bottomIdx], bottom);
      if (hasTop) decl->paddingTopPct = sideLength(parts[0], lens[0], top);
    }
  } else if (propIs("display")) {
    if (valueIs("none")) {
      decl->displayNone = 1;
    } else {
      decl->displayNone = 0;
      decl->flex = valueIs("flex") ? 1 : 0;
      if (valueIs("block") || valueIs("list-item") || valueIs("flex") || valueIs("grid") ||
          valueIs("table") || valueIs("flow-root")) {
        decl->displayBlock = 1;
      } else if (valueIs("inline-block") || valueIs("inline-table") || valueIs("inline-flex")) {
        decl->displayBlock = 2;  // XOReader: a span stays in its line
      } else if (valueIs("inline")) {
        decl->displayBlock = 0;
      }
    }
  } else if (propIs("text-decoration") || propIs("text-decoration-line")) {
    const bool under = containsWord(value, valueLen, "underline"), through = containsWord(value, valueLen, "line-through");
    if (under || through || valueIs("none") || valueIs("overline")) {
      // The lines of the elements around it stay: crossed-out words in
      // underlined text have both.
      decl->underline = under ? 1 : through ? -1 : 0;
      decl->lineThrough = through ? 1 : under ? -1 : 0;
    }
  } else if (propIs("vertical-align")) {
    if (valueIs("super")) decl->vertAlign = 1;
    else if (valueIs("sub")) decl->vertAlign = 2;
    else if (valueIs("baseline")) decl->vertAlign = 0;
    else if (valueIs("middle")) decl->vertAlign = 3;
    else if (valueIs("top") || valueIs("text-top")) decl->vertAlign = 4;
    else if (valueIs("bottom") || valueIs("text-bottom")) decl->vertAlign = 5;
    else if (lengthToPct(value, valueLen, &pct)) {
      decl->vertAlign = 0;
      if (value[valueLen - 1] == '%') pct = pct * 6 / 5;  // of the line height
      decl->vertShift = clampPct(pct, -500, 500);
    }
  } else if (propIs("position")) {
    decl->positionAbsolute = (valueIs("absolute") || valueIs("fixed")) ? 1 : 0;
  } else if (propIs("left") || propIs("top") || propIs("right")) {
    // Text moved far off the page is a way to hide it (SE title pages).
    if (lengthToPct(value, valueLen, &pct) && pct <= -5000) decl->offscreen = 1;
  } else if (propIs("width")) {
    if (valueLen > 1 && value[valueLen - 1] == '%' && lengthToPct(value, valueLen, &pct) && pct > 0) {
      decl->widthPct = static_cast<int8_t>(pct > 100 ? 100 : pct);
      decl->widthEm = -1;
    } else if (valueIs("auto")) {
      decl->reset(CssDecl::kResetWidth);
    } else if (lengthToPct(value, valueLen, &pct) && pct > 0) {
      decl->widthEm = cssLength(value, valueLen, pct, 1, 10000);
    }
  } else if (propIs("hyphens") || propIs("-webkit-hyphens") || propIs("-moz-hyphens") || propIs("-epub-hyphens") ||
             propIs("adobe-hyphenate")) {
    // XOReader: "auto" does not turn hyphens on: that is the reader's setting.
    if (valueIs("none") || valueIs("manual") || valueIs("explicit")) decl->hyphens = 0;
    else if (valueIs("auto")) decl->hyphens = 1;
  } else if (propIs("font-family")) {
    decl->mono = namesMonospace(value, valueLen) ? 1 : 0;
  } else if (propIs("writing-mode") || propIs("-webkit-writing-mode") || propIs("-epub-writing-mode")) {
    if (valueIs("vertical-rl") || valueIs("tb-rl") || valueIs("tb")) decl->writingMode = 1;
    else if (valueIs("vertical-lr") || valueIs("tb-lr")) decl->writingMode = 2;
    else if (valueIs("horizontal-tb") || valueIs("lr-tb") || valueIs("lr") || valueIs("rl-tb")) decl->writingMode = 0;
  } else if (propIs("text-combine-upright") || propIs("-webkit-text-combine") || propIs("-webkit-text-combine-upright") || propIs("-epub-text-combine") ||
             propIs("text-combine") || propIs("-epub-text-combine-upright") || propIs("-epub-text-combine-horizontal") || propIs("text-combine-horizontal")) {
    if (valueIs("none")) decl->combine = 0;
    else if (valueIs("all") || valueIs("horizontal")) decl->combine = 1;
    else if (containsWord(value, valueLen, "digits")) decl->combine = containsWord(value, valueLen, "3") ? 3 : containsWord(value, valueLen, "4") ? 4 : 2;
  } else if (propIs("text-emphasis") || propIs("text-emphasis-style") || propIs("-webkit-text-emphasis") || propIs("-webkit-text-emphasis-style") ||
             propIs("-epub-text-emphasis") || propIs("-epub-text-emphasis-style")) {
    const auto has = [&](const char* word) { return containsWord(value, valueLen, word); };
    int shape = has("dot") ? emphasis::kDot : has("circle") ? emphasis::kCircle : has("double-circle") ? emphasis::kDoubleCircle : has("triangle") ? emphasis::kTriangle
                : has("sesame") ? emphasis::kSesame : 0;
    if (memchr(value, '"', valueLen) != nullptr || memchr(value, '\'', valueLen) != nullptr) shape = emphasis::kDot;  // a sign of the book
    if (shape == 0 && (has("filled") || has("open"))) shape = emphasis::kByDirection;
    if (shape != 0) decl->emphasis = static_cast<int8_t>(shape | (has("open") ? emphasis::kOpen : 0));
    else if (has("none")) decl->emphasis = 0;
  } else if (propIs("text-emphasis-position") || propIs("-webkit-text-emphasis-position") || propIs("-epub-text-emphasis-position")) {
    if (containsWord(value, valueLen, "under")) decl->emphasisUnder = 1;
    else if (containsWord(value, valueLen, "over")) decl->emphasisUnder = 0;
  } else if (propIs("quotes")) {
    decl->quotes = valueIs("none") ? 0 : 1;
  } else if (propIs("flex-direction")) {
    decl->flexColumn = valueIs("column") ? 1 : 0;
  } else if (propIs("justify-content")) {
    decl->justifyCenter = valueIs("center") ? 1 : 0;
  } else if (propIs("align-items")) {
    decl->alignItemsCenter = valueIs("center") ? 1 : 0;
  } else if (propIs("min-height")) {
    decl->fullHeight = mostOfScreen(value, valueLen) ? 1 : 0;
  } else if (propIs("height")) {
    if (valueLen > 1 && value[valueLen - 1] != '%' && lengthToPct(value, valueLen, &pct) && pct > 0) {
      decl->heightEm = cssLength(value, valueLen, pct, 1, 10000);
    }
  }
}

// The place behind a comment that starts at `i`, or `i`.
uint32_t skipComment(const char* text, uint32_t len, uint32_t i) {
  if (i + 1 >= len || text[i] != '/' || text[i + 1] != '*') return i;
  for (i += 2; i + 1 < len; ++i) {
    if (text[i] == '*' && text[i + 1] == '/') return i + 2;
  }
  return len;
}

// Parses the inside of a declaration block. Declarations marked !important
// go to `important`, the others to `normal`.
bool parseDeclarations(const char* text, uint32_t len, CssDecl* normal, CssDecl* important) {
  bool anyImportant = false;
  uint32_t i = 0;
  while (i < len) {
    // A comment can stand before a property: { /* title */ text-align: center }
    for (uint32_t before = i + 1; i != before;) {
      before = i;
      while (i < len && (isSpace(text[i]) || text[i] == ';')) ++i;
      i = skipComment(text, len, i);
    }
    const uint32_t propStart = i;
    while (i < len && text[i] != ':' && text[i] != ';' && text[i] != '}') ++i;
    if (i >= len || text[i] != ':') {
      while (i < len && text[i] != ';') ++i;
      continue;
    }
    uint32_t propEnd = i;
    while (propEnd > propStart && isSpace(text[propEnd - 1])) --propEnd;
    ++i;
    while (i < len && isSpace(text[i])) ++i;
    while (i < len && skipComment(text, len, i) != i) {
      i = skipComment(text, len, i);
      while (i < len && isSpace(text[i])) ++i;
    }
    const uint32_t valueStart = i;
    uint32_t valueEnd = i;  // a comment behind the value does not belong to it
    bool ended = false;
    while (i < len && text[i] != ';') {
      const uint32_t next = skipComment(text, len, i);
      if (next != i) {
        ended = true;
        i = next;
        continue;
      }
      if (!ended) valueEnd = i + 1;
      ++i;
    }
    while (valueEnd > valueStart && isSpace(text[valueEnd - 1])) --valueEnd;
    CssDecl* target = normal;
    static const char kImportant[] = "!important";
    const uint32_t kl = sizeof(kImportant) - 1;
    if (valueEnd - valueStart >= kl && strncasecmp(text + valueEnd - kl, kImportant, kl) == 0) {
      valueEnd -= kl;
      if (important != nullptr) {
        target = important;
        anyImportant = true;
      }
    }
    char prop[32];  // names have no fixed case: LINE-HEIGHT
    const uint32_t propLen = propEnd - propStart;
    if (propLen == 0 || propLen > sizeof(prop)) continue;
    for (uint32_t k = 0; k < propLen; ++k) prop[k] = lower(text[propStart + k]);
    applyDeclaration(target, prop, propLen, text + valueStart, valueEnd - valueStart);
  }
  return anyImportant;
}

bool isNameChar(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
         c == '_' || static_cast<uint8_t>(c) >= 0x80 || c == '\\';
}

uint8_t pseudoNamed(const char* s, uint32_t len) {
  if (len == 12 && strncmp(s, "first-letter", 12) == 0) return kPseudoFirstLetter;
  if (len == 6 && strncmp(s, "before", 6) == 0) return kPseudoBefore;
  if (len == 5 && strncmp(s, "after", 5) == 0) return kPseudoAfter;
  return kPseudoNone;
}

// XOReader: whether an @media rule is for this reader: a list of media types
// without conditions in brackets.
bool mediaApplies(const char* s, const char* end) {
  while (s < end) {
    const char* comma = static_cast<const char*>(memchr(s, ',', static_cast<size_t>(end - s)));
    const char* stop = comma != nullptr ? comma : end;
    const char* next = comma != nullptr ? comma + 1 : end;
    while (s < stop && isSpace(*s)) ++s;
    while (stop > s && isSpace(stop[-1])) --stop;
    bool inverted = false;
    if (stop - s > 4 && strncmp(s, "not ", 4) == 0) inverted = true, s += 4;
    else if (stop - s > 5 && strncmp(s, "only ", 5) == 0) s += 5;
    while (s < stop && isSpace(*s)) ++s;
    const auto is = [&](const char* w) { return static_cast<size_t>(stop - s) == strlen(w) && strncmp(s, w, strlen(w)) == 0; };
    if (memchr(s, '(', static_cast<size_t>(stop - s)) == nullptr && stop > s && (is("all") || is("screen")) != inverted) return true;
    s = next;
  }
  return false;
}

// XOReader: whether the rules in an @supports block apply: only for the parts
// of flex that the layout knows (a block in the middle of its page). Every
// condition, joined by "and", must be one of them.
bool supportsApplies(const char* s, const char* end) {
  bool any = false;
  while (s < end) {
    while (s < end && isSpace(*s)) ++s;
    if (s == end) break;
    if (any) {
      if (end - s < 4 || strncmp(s, "and", 3) != 0 || !isSpace(s[3])) return false;
      s += 3;
      while (s < end && isSpace(*s)) ++s;
    }
    if (s == end || *s != '(') return false;
    const char* from = ++s;
    for (int depth = 1; s < end && depth > 0; ++s) depth += *s == '(' ? 1 : *s == ')' ? -1 : 0;
    const auto n = static_cast<uint32_t>(s - from);  // with the closing bracket
    while (from < s && isSpace(*from)) ++from;
    const bool display = n > 12 && strncmp(from, "display:", 8) == 0 && containsWord(from + 8, static_cast<uint32_t>(s - 1 - from - 8), "flex");
    const bool height = n > 12 && strncmp(from, "min-height:", 11) == 0;
    if (!display && !height) return false;
    any = true;
  }
  return any;
}

// Parses one compound selector at `p`. Returns false if it uses a feature
// that is not supported. `specificity` accumulates.
// `argKind` (XOReader): 0 none, else the CssCombinator that joins the
// compound to its :not() or :has() argument in `argOut`.
bool parseCompound(const char*& p, const char* end, CssCompound* c, uint32_t* specificity,
                   CssCompound* argOut = nullptr, uint8_t* argKind = nullptr) {
  memset(c, 0, sizeof(*c));
  bool any = false;
  uint8_t classCount = 0;
  if (p < end && *p == '*') {
    ++p;
    any = true;
  } else if (p < end && isNameChar(*p)) {
    const char* s = p;
    while (p < end && isNameChar(*p)) ++p;
    // A namespace prefix "ns|tag" keeps the local name.
    if (p < end && *p == '|' && p + 1 < end && p[1] != '=') {
      ++p;
      s = p;
      while (p < end && isNameChar(*p)) ++p;
    }
    c->tag = hashLower(s, static_cast<uint32_t>(p - s));
    *specificity += 1;
    any = true;
  }
  while (p < end) {
    const char ch = *p;
    if (ch == '.') {
      ++p;
      const char* s = p;
      while (p < end && isNameChar(*p)) ++p;
      if (p == s || classCount >= 3) return false;
      c->classes[classCount++] = cssHash(s, static_cast<uint32_t>(p - s));
      *specificity += 1u << 8;
    } else if (ch == '#') {
      ++p;
      const char* s = p;
      while (p < end && isNameChar(*p)) ++p;
      if (p == s) return false;
      c->id = cssHash(s, static_cast<uint32_t>(p - s));
      *specificity += 1u << 16;
    } else if (ch == '[') {
      if (c->attrOp != CssAttrOp::None) return false;  // one attribute test per compound
      ++p;
      while (p < end && isSpace(*p)) ++p;
      const char* s = p;
      while (p < end && (isNameChar(*p) || *p == '|' || *p == ':') && !(*p == '|' && p + 1 < end && p[1] == '=')) {
        ++p;
      }
      // Local name: after a namespace prefix "epub|type".
      const char* local = s;
      for (const char* q = s; q < p; ++q) {
        if (*q == '|' || *q == ':') local = q + 1;
      }
      if (p == local) return false;
      c->attrName = hashLower(local, static_cast<uint32_t>(p - local));
      while (p < end && isSpace(*p)) ++p;
      if (p < end && *p == ']') {
        c->attrOp = CssAttrOp::Exists;
      } else {
        if (p < end && *p == '=') {
          c->attrOp = CssAttrOp::Equals;
          ++p;
        } else if (p + 1 < end && p[1] == '=' && (*p == '~' || *p == '|')) {
          c->attrOp = *p == '~' ? CssAttrOp::Includes : CssAttrOp::DashMatch;
          p += 2;
        } else if (p + 1 < end && p[1] == '=' && (*p == '^' || *p == '$' || *p == '*')) {
          // XOReader: substring tests on values up to 16 characters.
          c->attrOp = *p == '^' ? CssAttrOp::Prefix : (*p == '$' ? CssAttrOp::Suffix : CssAttrOp::Substring);
          p += 2;
        } else {
          return false;
        }
        while (p < end && isSpace(*p)) ++p;
        const char* v = p;
        if (p < end && (*p == '"' || *p == '\'')) {
          const char q = *p++;
          v = p;
          while (p < end && *p != q) ++p;
          c->attrValue = cssHash(v, static_cast<uint32_t>(p - v));
          c->pad = static_cast<uint8_t>(p - v > 255 ? 255 : p - v);
          if (p < end) ++p;
        } else {
          while (p < end && *p != ']' && !isSpace(*p)) ++p;
          c->attrValue = cssHash(v, static_cast<uint32_t>(p - v));
          c->pad = static_cast<uint8_t>(p - v > 255 ? 255 : p - v);
        }
        if ((c->attrOp == CssAttrOp::Prefix || c->attrOp == CssAttrOp::Suffix ||
             c->attrOp == CssAttrOp::Substring) && (c->pad == 0 || c->pad > 16)) {
          return false;  // empty never matches; longer than the stored 16 characters
        }
        while (p < end && isSpace(*p)) ++p;
        if (p < end && *p != ']') return false;  // flags such as " i"
      }
      if (p >= end || *p != ']') return false;
      ++p;
      *specificity += 1u << 8;
    } else if (ch == ':') {
      if (p + 1 < end && p[1] == ':') {
        // XOReader: ::first-letter, ::before and ::after, at the end.
        const char* s = p + 2;
        const char* q = s;
        while (q < end && isNameChar(*q)) ++q;
        const uint8_t pseudo = pseudoNamed(s, static_cast<uint32_t>(q - s));
        if (pseudo == kPseudoNone) return false;
        p = q;
        c->firstChild |= pseudo;
        *specificity += 1;
        any = true;
        continue;
      }
      ++p;
      const char* s = p;
      while (p < end && isNameChar(*p)) ++p;
      if (static_cast<uint32_t>(p - s) == 11 && strncmp(s, "first-child", 11) == 0) {
        c->firstChild |= 1;
        *specificity += 1u << 8;
      } else if (const uint8_t pseudo = pseudoNamed(s, static_cast<uint32_t>(p - s))) {
        c->firstChild |= pseudo;  // the names of CSS 2.1, with one colon
        *specificity += 1;
      } else if (static_cast<uint32_t>(p - s) == 4 && strncmp(s, "link", 4) == 0) {
        *specificity += 1u << 8;  // every link; :visited, :hover and others never match
      } else if (static_cast<uint32_t>(p - s) == 3 && (strncmp(s, "not", 3) == 0 || strncmp(s, "has", 3) == 0) &&
                 p < end && *p == '(' && argOut != nullptr && *argKind == 0) {
        // XOReader: :not(one simple compound), :has(compound) or
        // :has(> compound); the argument's specificity counts.
        const bool isNot = s[0] == 'n';
        ++p;
        while (p < end && isSpace(*p)) ++p;
        bool child = false;
        if (!isNot && p < end && *p == '>') {
          child = true;
          ++p;
          while (p < end && isSpace(*p)) ++p;
        }
        if (!parseCompound(p, end, argOut, specificity)) return false;
        while (p < end && isSpace(*p)) ++p;
        if (p >= end || *p != ')') return false;
        ++p;
        *argKind = static_cast<uint8_t>(isNot ? CssCombinator::Not
                                              : (child ? CssCombinator::HasChild : CssCombinator::HasDesc));
      } else {
        return false;
      }
    } else {
      break;
    }
    any = true;
  }
  return any;
}

// XOReader: ^= $= *= against the first 16 characters of a value of
// length `len` (c.pad is the selector value's length).
bool substringMatches(const CssCompound& c, const char* head, uint8_t len) {
  const uint32_t n = c.pad;
  const uint32_t stored = len < 16 ? len : 16;
  if (n == 0 || n > len) return false;
  switch (c.attrOp) {
    case CssAttrOp::Prefix:
      return n <= stored && cssHash(head, n) == c.attrValue;
    case CssAttrOp::Suffix:
      return len <= 16 && cssHash(head + len - n, n) == c.attrValue;
    case CssAttrOp::Substring:
      for (uint32_t at = 0; at + n <= stored; ++at) {
        if (cssHash(head + at, n) == c.attrValue) return true;
      }
      return false;
    default:
      return false;
  }
}

bool compoundMatches(const CssCompound& c, const CssElement& e) {
  if (c.tag != 0 && c.tag != e.tag) return false;
  if (c.id != 0 && c.id != e.id) return false;
  if ((c.firstChild & 1) && !e.firstChild) return false;
  for (uint8_t k = 0; k < 3 && c.classes[k] != 0; ++k) {
    bool found = false;
    for (uint8_t j = 0; j < e.classCount; ++j) {
      if (e.classes[j] == c.classes[k]) {
        found = true;
        break;
      }
    }
    if (!found) return false;
  }
  if (c.attrOp >= CssAttrOp::Prefix && c.attrName == hashLower("class", 5)) {
    return substringMatches(c, e.classHead, e.classLen);  // [class^=...]: classes are not in attrs
  }
  if (c.attrOp != CssAttrOp::None) {
    const CssElement::Attr* a = nullptr;
    for (uint8_t j = 0; j < e.attrCount; ++j) {
      if (e.attrs[j].name == c.attrName) a = &e.attrs[j];
    }
    if (a == nullptr) return false;
    switch (c.attrOp) {
      case CssAttrOp::Exists: break;
      case CssAttrOp::Equals:
        if (a->value != c.attrValue) return false;
        break;
      case CssAttrOp::Includes: {
        bool found = false;
        for (uint8_t t = 0; t < CssElement::kMaxTokens; ++t) found = found || a->tokens[t] == c.attrValue;
        if (!found) return false;
        break;
      }
      case CssAttrOp::DashMatch:
        if (a->value != c.attrValue && a->dashPrefix != c.attrValue) return false;
        break;
      case CssAttrOp::Prefix:
      case CssAttrOp::Suffix:
      case CssAttrOp::Substring:
        if (!substringMatches(c, a->head, a->len)) return false;
        break;
      case CssAttrOp::None: break;
    }
  }
  return true;
}

const CssElement& elementAt(const CssContext& ctx, uint8_t depth, int8_t sib) {
  return sib < 0 ? ctx.path[depth] : ctx.siblings[depth * CssContext::kSiblingHistory + sib];
}

// The compounds of one selector.
struct Chain {
  const CssCompound* table;
  const uint16_t* refs;
  const CssCompound& operator[](uint32_t i) const { return table[refs[i]]; }
};
// Marks the argument of :has(> ...), so that it is another compound than the
// same one in :has(...): the pre-pass gives each its own bit.
constexpr uint8_t kChildArgument = 0x80;

// Matches compounds[ci..] with compounds[ci] at element (depth, sib).
bool matchAfter(const Chain& comps, uint8_t count, uint8_t ci, const CssContext& ctx, uint8_t depth,
                int8_t sib);

bool matchFrom(const Chain& comps, uint8_t count, uint8_t ci, const CssContext& ctx, uint8_t depth,
               int8_t sib) {
  if (!compoundMatches(comps[ci], elementAt(ctx, depth, sib))) return false;
  return matchAfter(comps, count, ci, ctx, depth, sib);
}

// The rest of the selector after compounds[ci] matched element (depth, sib).
bool matchAfter(const Chain& comps, uint8_t count, uint8_t ci, const CssContext& ctx, uint8_t depth,
                int8_t sib) {
  if (ci + 1 == count) return true;
  const uint8_t next = static_cast<uint8_t>(ci + 1);
  switch (comps[ci].combinator) {
    case CssCombinator::Not:  // XOReader: the same element must not match the :not() argument
      return !compoundMatches(comps[next], elementAt(ctx, depth, sib)) &&
             matchAfter(comps, count, next, ctx, depth, sib);
    case CssCombinator::HasDesc:
    case CssCombinator::HasChild: {  // XOReader: the pre-pass marked the element
      const CssElement& e = elementAt(ctx, depth, sib);
      for (uint8_t k = 0; k < ctx.hasCount && k < 32; ++k) {
        if (ctx.hasArgs[k] == &comps[next]) {
          return (e.hasMask >> k & 1u) != 0 && matchAfter(comps, count, next, ctx, depth, sib);
        }
      }
      return false;
    }
    case CssCombinator::Child:
      return depth > 0 && matchFrom(comps, count, next, ctx, static_cast<uint8_t>(depth - 1), -1);
    case CssCombinator::Descendant:
      for (int d = depth - 1; d >= 0; --d) {
        if (matchFrom(comps, count, next, ctx, static_cast<uint8_t>(d), -1)) return true;
      }
      return false;
    case CssCombinator::Adjacent: {
      const int8_t k = static_cast<int8_t>(sib + 1);
      return ctx.siblings != nullptr && k < ctx.siblingCount[depth] &&
             matchFrom(comps, count, next, ctx, depth, k);
    }
    case CssCombinator::Sibling:
      if (ctx.siblings == nullptr) return false;
      for (int8_t k = static_cast<int8_t>(sib + 1); k < ctx.siblingCount[depth]; ++k) {
        if (matchFrom(comps, count, next, ctx, depth, k)) return true;
      }
      return false;
    case CssCombinator::None:
      return false;
  }
  return false;
}

}  // namespace

uint32_t cssHashLower(const char* s, uint32_t len) { return hashLower(s, len); }

bool cssCompoundMatches(const CssCompound& c, const CssElement& e) { return compoundMatches(c, e); }

uint8_t cssCollectHasArgs(const CssStylesheet* const* sheets, uint8_t sheetCount, const CssCompound** out,
                          bool* child, uint8_t cap) {
  uint8_t n = 0;
  for (uint8_t s = 0; s < sheetCount; ++s) {
    const CssStylesheet* sheet = sheets[s];
    if (sheet == nullptr) continue;
    for (uint16_t r = 0; r < sheet->ruleCount; ++r) {
      const CssRule& rule = sheet->rules[r];
      for (uint8_t i = 0; i + 1 < rule.compoundCount; ++i) {
        const CssCompound& c = sheet->compounds[sheet->refs[rule.firstCompound + i]];
        if (c.combinator != CssCombinator::HasDesc && c.combinator != CssCombinator::HasChild) continue;
        if (n < cap) {
          out[n] = &sheet->compounds[sheet->refs[rule.firstCompound + i + 1]];
          child[n] = c.combinator == CssCombinator::HasChild;
          ++n;
        }
      }
    }
  }
  return n;
}

uint32_t cssHash(const char* s, uint32_t len) {
  uint32_t hash = 2166136261u;
  for (uint32_t i = 0; i < len; ++i) {
    hash ^= static_cast<uint8_t>(s[i]);
    hash *= 16777619u;
  }
  return hash == 0 ? 1 : hash;
}

void CssDecl::reset(uint32_t which) {
  static const CssDecl none;
  resets |= which;
  if (which & kResetSize) sizePct = none.sizePct, sizeRootRelative = none.sizeRootRelative;
  if (which & kResetWeight) weightBold = none.weightBold;
  if (which & kResetStyle) styleItalic = none.styleItalic;
  if (which & kResetAlign) align = none.align;
  if (which & kResetIndent) textIndentSet = none.textIndentSet, textIndentPct = none.textIndentPct, textIndentWidth = none.textIndentWidth;
  if (which & kResetLineHeight) lineHeightPct = none.lineHeightPct;
  if (which & kResetTransform) textTransform = none.textTransform;
  if (which & kResetCaps) smallCaps = none.smallCaps;
  if (which & kResetFigures) oldstyleNums = none.oldstyleNums;
  if (which & kResetSpacing) letterSpacingPct = none.letterSpacingPct;
  if (which & kResetWhiteSpace) whiteSpace = none.whiteSpace;
  if (which & kResetListStyle) listStyle = none.listStyle;
  if (which & kResetListInside) listInside = none.listInside;
  if (which & kResetVisibility) visibility = none.visibility;
  if (which & kResetHyphens) hyphens = none.hyphens;
  if (which & kResetQuotes) quotes = none.quotes;
  if (which & kResetOrphans) orphans = none.orphans;
  if (which & kResetWidows) widows = none.widows;
  if (which & kResetFamily) mono = none.mono;
  if (which & kResetWidth) widthPct = none.widthPct, widthEm = none.widthEm;
}

void CssDecl::applyOver(const CssDecl& over) {
  if (over.resets != 0) reset(over.resets);
  if (over.sizePct != 0) {
    sizePct = over.sizePct;
    sizeRootRelative = over.sizeRootRelative;
  }
  if (over.weightBold >= 0) weightBold = over.weightBold;
  if (over.whiteSpace >= 0) whiteSpace = over.whiteSpace;
  if (over.clear >= 0) clear = over.clear;
  if (over.widthEm >= 0) widthEm = over.widthEm;
  if (over.heightEm >= 0) heightEm = over.heightEm;
  if (over.hyphens >= 0) hyphens = over.hyphens;
  if (over.quotes >= 0) quotes = over.quotes;
  if (over.writingMode >= 0) writingMode = over.writingMode;
  if (over.combine >= 0) combine = over.combine;
  if (over.emphasis >= 0) emphasis = over.emphasis;
  if (over.emphasisUnder >= 0) emphasisUnder = over.emphasisUnder;
  if (over.mono >= 0) mono = over.mono;
  if (over.flex >= 0) flex = over.flex;
  if (over.flexColumn >= 0) flexColumn = over.flexColumn;
  if (over.justifyCenter >= 0) justifyCenter = over.justifyCenter;
  if (over.alignItemsCenter >= 0) alignItemsCenter = over.alignItemsCenter;
  if (over.fullHeight >= 0) fullHeight = over.fullHeight;
  if (over.marginTopNegPct >= 0) marginTopNegPct = over.marginTopNegPct;
  if (over.marginBottomNegPct >= 0) marginBottomNegPct = over.marginBottomNegPct;
  if (over.maxWidthEm >= 0) maxWidthEm = over.maxWidthEm;
  if (over.direction >= 0) direction = over.direction;
  if (over.unicodeBidi >= 0) unicodeBidi = over.unicodeBidi;
  if (over.vertAlign >= 0) vertShift = over.vertShift;
  if (over.lineThrough >= 0) lineThrough = over.lineThrough;
  if (over.listInside >= 0) listInside = over.listInside;
  if (over.contentSet >= 0) {
    contentSet = over.contentSet;
    memcpy(content, over.content, sizeof(content));
  }
  if (over.breakBefore >= 0) breakBefore = over.breakBefore;
  if (over.breakAfter >= 0) breakAfter = over.breakAfter;
  if (over.breakInside >= 0) breakInside = over.breakInside;
  if (over.orphans >= 0) orphans = over.orphans;
  if (over.widows >= 0) widows = over.widows;
  if (over.styleItalic >= 0) styleItalic = over.styleItalic;
  if (over.align != TextAlign::Inherit) align = over.align;
  if (over.textIndentSet) {
    textIndentSet = true;
    textIndentPct = over.textIndentPct;
  }
  if (over.marginLeftPct >= 0) marginLeftPct = over.marginLeftPct;
  if (over.marginTopPct >= 0) marginTopPct = over.marginTopPct;
  if (over.marginBottomPct >= 0) marginBottomPct = over.marginBottomPct;
  if (over.paddingLeftPct >= 0) paddingLeftPct = over.paddingLeftPct;
  if (over.marginRightPct >= 0) marginRightPct = over.marginRightPct;
  if (over.paddingRightPct >= 0) paddingRightPct = over.paddingRightPct;
  if (over.marginLeftAuto >= 0) marginLeftAuto = over.marginLeftAuto;
  if (over.marginRightAuto >= 0) marginRightAuto = over.marginRightAuto;
  if (over.maxWidthPct >= 0) maxWidthPct = over.maxWidthPct;
  if (over.marginTopWidthPct >= 0) marginTopWidthPct = over.marginTopWidthPct;
  if (over.paddingBottomPct >= 0) paddingBottomPct = over.paddingBottomPct;
  if (over.paddingTopPct >= 0) paddingTopPct = over.paddingTopPct;
  for (int k = 0; k < 4; ++k) {
    if (over.borderW[k] >= 0) borderW[k] = over.borderW[k];
    if (over.borderS[k] >= 0) borderS[k] = over.borderS[k];
  }
  if (over.listStyle >= 0) listStyle = over.listStyle;
  if (over.displayNone >= 0) displayNone = over.displayNone;
  if (over.visibility >= 0) visibility = over.visibility;
  if (over.letterSpacingPct != kUnset) letterSpacingPct = over.letterSpacingPct;
  if (over.textIndentWidth >= 0) textIndentWidth = over.textIndentWidth;
  if (over.marginLeftNegPct >= 0) marginLeftNegPct = over.marginLeftNegPct;
  if (over.lineHeightPct >= 0) lineHeightPct = over.lineHeightPct;
  if (over.floatLeft >= 0) floatLeft = over.floatLeft;
  if (over.displayBlock >= 0) displayBlock = over.displayBlock;
  if (over.underline >= 0) underline = over.underline;
  if (over.vertAlign >= 0) vertAlign = over.vertAlign;
  if (over.smallCaps >= 0) smallCaps = over.smallCaps;
  if (over.textTransform >= 0) textTransform = over.textTransform;
  if (over.oldstyleNums >= 0) oldstyleNums = over.oldstyleNums;
  if (over.positionAbsolute >= 0) positionAbsolute = over.positionAbsolute;
  if (over.offscreen >= 0) offscreen = over.offscreen;
  if (over.widthPct >= 0) widthPct = over.widthPct;
}

static_assert(sizeof(CssDecl) <= 255 && std::is_trivially_copyable<CssDecl>::value, "packed by byte position");

namespace {
// The bytes of a default CssDecl, and which bytes are padding (no defined
// value): a default object made in 0x00 memory and one in 0xFF memory differ
// only there.
struct DeclDefaults {
  uint8_t value[sizeof(CssDecl)];
  bool padding[sizeof(CssDecl)];
  DeclDefaults() {
    alignas(CssDecl) uint8_t other[sizeof(CssDecl)];
    alignas(CssDecl) uint8_t mine[sizeof(CssDecl)];
    memset(mine, 0x00, sizeof(mine));
    memset(other, 0xFF, sizeof(other));
    new (mine) CssDecl;
    new (other) CssDecl;
    memcpy(value, mine, sizeof(value));
    for (uint32_t i = 0; i < sizeof(CssDecl); ++i) padding[i] = mine[i] != other[i];
  }
};
}  // namespace

uint32_t packCssDecl(const CssDecl& decl, uint8_t* out) {
  static const DeclDefaults defaults;
  uint8_t bytes[sizeof(CssDecl)];
  memcpy(bytes, &decl, sizeof(bytes));
  uint8_t n = 0;
  for (uint32_t i = 0; i < sizeof(CssDecl); ++i) {
    if (defaults.padding[i] || bytes[i] == defaults.value[i]) continue;
    out[1 + n * 2] = static_cast<uint8_t>(i);
    out[2 + n * 2] = bytes[i];
    ++n;
  }
  out[0] = n;
  return 1u + n * 2u;
}

void unpackCssDecl(const uint8_t* packed, CssDecl* out) {
  *out = CssDecl{};
  auto* bytes = reinterpret_cast<uint8_t*>(out);
  for (uint32_t k = 0; k < packed[0]; ++k) bytes[packed[1 + k * 2]] = packed[2 + k * 2];
}

bool CssStylesheetBuilder::begin(Arena& arena, CssOrigin origin, uint16_t maxRules, uint16_t maxCompounds,
                                 uint32_t maxDeclBytes, uint16_t maxRefs) {
  arena_ = &arena;
  origin_ = origin;
  maxRules_ = maxRules;
  maxCompounds_ = maxCompounds;
  rules_ = arena.allocArray<CssRule>(maxRules);
  compounds_ = arena.allocArray<CssCompound>(maxCompounds);
  maxRefs_ = maxRefs != 0 ? maxRefs : maxCompounds;
  refs_ = arena.allocArray<uint16_t>(maxRefs_);
  refCount_ = 0;
  maxDeclBytes_ = maxDeclBytes != 0 ? maxDeclBytes : maxRules * 24u;
  if (maxDeclBytes_ > 0xFFFF) maxDeclBytes_ = 0xFFFF;  // 16-bit positions
  decls_ = static_cast<uint8_t*>(arena.alloc(maxDeclBytes_, 1));
  declBytes_ = 0;
  ruleCount_ = 0;
  compoundCount_ = 0;
  skippedSheets_ = 0;
  skippedSelectors_ = 0;
  contentHash_ = 2166136261u;
  countOnly_ = false;
  return rules_ != nullptr && compounds_ != nullptr && refs_ != nullptr && decls_ != nullptr;
}

void CssStylesheetBuilder::beginCount(CssOrigin origin, uint8_t* seen, uint32_t seenBytes) {
  seen_ = seen;
  seenBits_ = seen != nullptr ? seenBytes * 8 : 0;
  if (seen != nullptr) memset(seen, 0, seenBytes);
  refs_ = nullptr;
  refCount_ = 0;
  maxRefs_ = 65535;
  arena_ = nullptr;
  origin_ = origin;
  maxRules_ = 65535;
  maxCompounds_ = 65535;
  rules_ = nullptr;
  compounds_ = nullptr;
  decls_ = nullptr;
  declBytes_ = 0;
  maxDeclBytes_ = 65535;
  ruleCount_ = 0;
  compoundCount_ = 0;
  skippedSheets_ = 0;
  skippedSelectors_ = 0;
  contentHash_ = 2166136261u;
  countOnly_ = true;
}

void CssStylesheetBuilder::addText(const char* css, uint32_t len) {
  if (!countOnly_ && (rules_ == nullptr || compounds_ == nullptr)) return;
  for (uint32_t i = 0; i < len; ++i) {
    contentHash_ ^= static_cast<uint8_t>(css[i]);
    contentHash_ *= 16777619u;
  }

  Cursor cur{css, css + len};
  bool inMedia = false;
  for (;;) {
    cur.skipSpaceAndComments();
    if (cur.done()) return;

    // At-rules are skipped (with their nested blocks): @media, @supports,
    // @font-face, @namespace, @charset.
    if (inMedia && cur.peek() == '}') {  // XOReader: the end of an @media block that applies
      ++cur.p;
      inMedia = false;
      continue;
    }
    const bool media = cur.end - cur.p > 7 && strncmp(cur.p, "@media", 6) == 0;
    const bool supports = cur.end - cur.p > 10 && strncmp(cur.p, "@supports", 9) == 0;
    if (!inMedia && (media || supports)) {
      const char* cond = cur.p + (media ? 6 : 9);
      const char* q = cond;
      while (q < cur.end && *q != '{' && *q != ';') ++q;
      if (q < cur.end && *q == '{' && (media ? mediaApplies(cond, q) : supportsApplies(cond, q))) {
        cur.p = q + 1;
        inMedia = true;
        continue;
      }
    }
    if (cur.peek() == '@') {
      int depth = 0;
      bool sawBrace = false;
      while (!cur.done()) {
        cur.p += skipComment(cur.p, static_cast<uint32_t>(cur.end - cur.p), 0);
        if (cur.done()) break;
        const char c = *cur.p++;
        if (c == '{') {
          ++depth;
          sawBrace = true;
        } else if (c == '}') {
          if (--depth <= 0) break;
        } else if (c == ';' && !sawBrace) {
          break;
        }
      }
      continue;
    }

    const char* selStart = cur.p;
    bool comments = false;
    while (!cur.done() && cur.peek() != '{') {
      const uint32_t n = skipComment(cur.p, static_cast<uint32_t>(cur.end - cur.p), 0);
      comments = comments || n > 0;
      cur.p += n > 0 ? n : 1;
    }
    if (cur.done()) return;
    const char* selEnd = cur.p;
    ++cur.p;
    const char* declStart = cur.p;
    while (!cur.done() && cur.peek() != '}') {
      const uint32_t n = skipComment(cur.p, static_cast<uint32_t>(cur.end - cur.p), 0);
      cur.p += n > 0 ? n : 1;
    }
    const char* declEnd = cur.p;
    if (!cur.done()) ++cur.p;

    CssDecl normal;
    CssDecl important;
    const bool hasImportant =
        parseDeclarations(declStart, static_cast<uint32_t>(declEnd - declStart), &normal, &important);
    // Packed once, with the first selector that is stored.
    uint8_t packed[kMaxPackedDecl], packedImportant[kMaxPackedDecl];
    const uint32_t packedLen = packCssDecl(normal, packed);
    const uint32_t packedImportantLen = hasImportant ? packCssDecl(important, packedImportant) : 0;
    uint16_t declAt = 0, importantAt = 0;
    bool declStored = false;

    // Selectors without their comments: h1, /* and */ h2
    char plain[256];
    if (comments) {
      uint32_t n = 0;
      const auto len = static_cast<uint32_t>(selEnd - selStart);
      for (uint32_t i = 0; i < len && n < sizeof(plain);) {
        const uint32_t next = skipComment(selStart, len, i);
        plain[n++] = next != i ? ' ' : selStart[i];
        i = next != i ? next : i + 1;
      }
      if (n < sizeof(plain)) selStart = plain, selEnd = plain + n;
    }
    const char* s = selStart;
    while (s < selEnd) {
      const char* comma = static_cast<const char*>(memchr(s, ',', static_cast<size_t>(selEnd - s)));
      const char* end = comma != nullptr ? comma : selEnd;
      const char* p = s;  // this selector is [p, end)
      s = comma != nullptr ? comma + 1 : selEnd;
      if (ruleCount_ >= maxRules_) {
        ++skippedSelectors_;
        continue;
      }

      // Parse left to right into a temporary list.
      CssCompound parsed[8];
      CssCombinator leftOf[8];  // combinator between parsed[i-1] and parsed[i]
      uint8_t count = 0;
      uint32_t specificity = 0;
      bool ok = true;
      CssCombinator pending = CssCombinator::None;
      while (ok) {
        bool sawSpace = false;
        while (p < end && isSpace(*p)) {
          ++p;
          sawSpace = true;
        }
        if (p >= end) break;
        if (*p == '>' || *p == '+' || *p == '~') {
          if (count == 0) {
            ok = false;
            break;
          }
          pending = *p == '>' ? CssCombinator::Child : (*p == '+' ? CssCombinator::Adjacent : CssCombinator::Sibling);
          ++p;
          continue;
        }
        if (count > 0 && pending == CssCombinator::None) {
          if (!sawSpace) {
            ok = false;
            break;
          }
          pending = CssCombinator::Descendant;
        }
        CssCompound arg;
        uint8_t argKind = 0;
        CssCompound owner;
        if (count >= 7 || !parseCompound(p, end, &owner, &specificity, &arg, &argKind)) {
          ok = false;
          break;
        }
        if (argKind != 0) {
          // XOReader: stored right to left, the :not() or :has() argument
          // comes right after its owner, joined by that combinator.
          parsed[count] = arg;
          leftOf[count] = pending;
          ++count;
          pending = static_cast<CssCombinator>(argKind);
        }
        parsed[count] = owner;
        leftOf[count] = pending;
        pending = CssCombinator::None;
        ++count;
      }
      if (!ok || count == 0 || pending != CssCombinator::None || refCount_ + count > maxRefs_) {
        ++skippedSelectors_;
        continue;
      }
      // Right to left: the subject first.
      CssCompound chain[8];
      for (uint8_t i = 0; i < count; ++i) {
        CssCompound& c = chain[i];
        c = parsed[count - 1 - i];
        c.combinator = i + 1 < count ? leftOf[count - 1 - i] : CssCombinator::None;
        if (i > 0 && chain[i - 1].combinator == CssCombinator::HasChild) c.firstChild |= kChildArgument;
      }
      if (countOnly_) {
        refCount_ = static_cast<uint16_t>(refCount_ + count);
        for (uint8_t i = 0; i < count; ++i) {
          if (seenBits_ > 0) {
            uint32_t h = 2166136261u;
            const auto* bytes = reinterpret_cast<const uint8_t*>(&chain[i]);
            for (size_t k = 0; k < sizeof(CssCompound); ++k) h = (h ^ bytes[k]) * 16777619u;
            h = (h ^ h >> 15) % seenBits_;
            if ((seen_[h >> 3] >> (h & 7) & 1) != 0) continue;
            seen_[h >> 3] = static_cast<uint8_t>(seen_[h >> 3] | 1u << (h & 7));
          }
          ++compoundCount_;
        }
        if (!declStored) declBytes_ += packedLen + packedImportantLen;
        declStored = true;
        ++ruleCount_;
        continue;
      }
      if (!declStored) {  // once for all selectors of the rule
        if (declBytes_ + packedLen + packedImportantLen > maxDeclBytes_) {
          ++skippedSelectors_;
          continue;
        }
        declAt = static_cast<uint16_t>(declBytes_);
        memcpy(decls_ + declBytes_, packed, packedLen);
        declBytes_ += packedLen;
        importantAt = static_cast<uint16_t>(declBytes_);
        memcpy(decls_ + declBytes_, packedImportant, packedImportantLen);
        declBytes_ += packedImportantLen;
        declStored = true;
      }
      const uint16_t first = refCount_;
      for (uint8_t i = 0; i < count; ++i) {
        uint16_t at = 0;
        while (at < compoundCount_ && memcmp(&compounds_[at], &chain[i], sizeof(CssCompound)) != 0) ++at;
        if (at == compoundCount_) {
          if (compoundCount_ >= maxCompounds_) break;
          compounds_[compoundCount_++] = chain[i];
        }
        refs_[refCount_++] = at;
      }
      if (refCount_ != first + count) {
        refCount_ = first;
        ++skippedSelectors_;
        continue;
      }
      CssRule& rule = rules_[ruleCount_];
      rule.firstCompound = first;
      rule.compoundCount = count;
      rule.hasImportant = hasImportant ? 1 : 0;
      rule.declAt = declAt;
      rule.importantAt = importantAt;
      rule.specificity = specificity;
      rule.order = ruleCount_;
      const CssCompound& last = chain[0];
      const uint32_t hash = last.classes[0] != 0 ? last.classes[0] : last.id != 0 ? last.id : last.tag;
      rule.key = hash != 0 ? cssKey(hash) : 0;
      rule.pseudo = last.firstChild & kPseudoMask;
      ++ruleCount_;
    }
  }
}

BookStatus CssStylesheetBuilder::addSheet(BookSource& source, const ZipEntry& entry, Arena& scratch) {
  if (entry.uncompressedSize > kMaxSheetBytes) {
    ++skippedSheets_;
    return BookStatus::Ok;
  }
  const size_t marked = scratch.mark();
  ZipEntryReader reader;
  BookStatus status = reader.open(source, entry, scratch);
  if (status != BookStatus::Ok) {
    scratch.release(marked);
    return status;
  }
  char* buf = static_cast<char*>(scratch.alloc(entry.uncompressedSize + 1, 1));
  if (buf == nullptr) {
    scratch.release(marked);
    return BookStatus::OutOfMemory;
  }
  uint32_t total = 0;
  while (total < entry.uncompressedSize) {
    const int32_t n = reader.read(buf + total, entry.uncompressedSize - total);
    if (n < 0) {
      scratch.release(marked);
      return BookStatus::IoError;
    }
    if (n == 0) break;
    total += static_cast<uint32_t>(n);
  }
  addText(buf, total);
  scratch.release(marked);
  return BookStatus::Ok;
}

CssStylesheet CssStylesheetBuilder::finish() {
  CssStylesheet sheet;
  sheet.rules = rules_;
  sheet.ruleCount = ruleCount_;
  sheet.compounds = compounds_;
  sheet.compoundCount = compoundCount_;
  sheet.refs = refs_;
  sheet.refCount = refCount_;
  sheet.decls = decls_;
  sheet.declBytes = declBytes_;
  sheet.origin = origin_;
  sheet.contentHash = contentHash_;
  return sheet;
}

CssDecl parseInlineStyle(const char* text) {
  CssDecl decl;
  if (text != nullptr) parseDeclarations(text, static_cast<uint32_t>(strlen(text)), &decl, nullptr);
  return decl;
}

CssDecl cascadeFor(const CssStylesheet* const* sheets, uint8_t sheetCount, const CssContext& ctx,
                   const CssDecl* inlineDecl,
                   uint8_t pseudo, TextAlign alignAttr, bool rtl) {
  struct Match {
    uint8_t level;  // 0-2 normal by origin, 3-5 important (book, user, built-in)
    uint32_t specificity;
    uint32_t order;
    const uint8_t* packed;
  };
  Match matches[kMaxMatches];
  uint16_t count = 0;
  CssDecl out;
  if (ctx.depth == 0) {
    out.align = alignAttr;
    if (inlineDecl != nullptr) out.applyOver(*inlineDecl);
    return out;
  }
  const uint8_t subject = static_cast<uint8_t>(ctx.depth - 1);
  const CssElement& el = ctx.path[subject];
  uint32_t keys[8] = {1};
  const auto add = [&keys](uint32_t hash) {
    const uint8_t key = cssKey(hash);
    keys[key >> 5] |= 1u << (key & 31);
  };
  add(el.tag);
  if (el.id != 0) add(el.id);
  for (uint8_t k = 0; k < el.classCount; ++k) add(el.classes[k]);

  for (uint8_t s = 0; s < sheetCount; ++s) {
    const CssStylesheet* sheet = sheets[s];
    if (sheet == nullptr || sheet->decls == nullptr) continue;
    const uint8_t origin = static_cast<uint8_t>(sheet->origin);
    for (uint16_t r = 0; r < sheet->ruleCount; ++r) {
      const CssRule& rule = sheet->rules[r];
      if ((keys[rule.key >> 5] >> (rule.key & 31) & 1) == 0) continue;
      // XOReader: the rules of a pseudo-element apply only to its cascade.
      if (rule.pseudo != pseudo) continue;
      const Chain comps{sheet->compounds, sheet->refs + rule.firstCompound};
      if (!matchFrom(comps, rule.compoundCount, 0, ctx, subject, -1)) continue;
      const uint32_t order = static_cast<uint32_t>(s) << 16 | rule.order;
      if (count < kMaxMatches) matches[count++] = {origin, rule.specificity, order, sheet->decls + rule.declAt};
      if (rule.hasImportant && count < kMaxMatches) {
        matches[count++] = {static_cast<uint8_t>(5 - origin), rule.specificity, order, sheet->decls + rule.importantAt};
      }
    }
  }
  // Insertion sort by (level, specificity, order).
  for (uint16_t i = 1; i < count; ++i) {
    const Match m = matches[i];
    uint16_t j = i;
    while (j > 0) {
      const Match& o = matches[j - 1];
      const bool after = o.level > m.level || (o.level == m.level && (o.specificity > m.specificity ||
                                                                      (o.specificity == m.specificity &&
                                                                       o.order > m.order)));
      if (!after) break;
      matches[j] = matches[j - 1];
      --j;
    }
    matches[j] = m;
  }
  bool inlineDone = inlineDecl == nullptr;
  bool attrDone = alignAttr == TextAlign::Inherit;
  for (uint16_t i = 0; i < count; ++i) {
    if (!attrDone && matches[i].level >= static_cast<uint8_t>(CssOrigin::Book)) {  // every rule of the book wins over it
      out.align = alignAttr;
      attrDone = true;
    }
    if (!inlineDone && matches[i].level > static_cast<uint8_t>(CssOrigin::Book)) {
      out.applyOver(*inlineDecl);
      inlineDone = true;
    }
    CssDecl decl;
    unpackCssDecl(matches[i].packed, &decl);
    if (rtl && matches[i].level == static_cast<uint8_t>(CssOrigin::BuiltIn)) {  // as with :dir(rtl) in KOReader
      std::swap(decl.marginLeftPct, decl.marginRightPct);
      std::swap(decl.paddingLeftPct, decl.paddingRightPct);
    }
    out.applyOver(decl);
  }
  if (!attrDone) out.align = alignAttr;
  if (!inlineDone) out.applyOver(*inlineDecl);
  return out;
}

uint8_t cssGeneratedText(const CssStylesheet* const* sheets, uint8_t sheetCount) {
  uint8_t found = 0;
  for (uint8_t s = 0; s < sheetCount; ++s) {
    const CssStylesheet* sheet = sheets[s];
    if (sheet == nullptr || sheet->decls == nullptr) continue;
    for (uint16_t r = 0; r < sheet->ruleCount; ++r) {
      const uint8_t pseudo = sheet->rules[r].pseudo & (kPseudoBefore | kPseudoAfter);
      if (pseudo == 0 || (found & pseudo) != 0) continue;
      for (int important = 0; important <= (sheet->rules[r].hasImportant ? 1 : 0); ++important) {
        CssDecl decl;
        unpackCssDecl(sheet->decls + (important ? sheet->rules[r].importantAt : sheet->rules[r].declAt), &decl);
        if (decl.contentSet == 1) found |= pseudo;
      }
    }
  }
  return found;
}

const char* builtInStylesheet() {
  // The user-agent defaults. FreeInkBook's earlier C++ defaults, as CSS, with
  // these changes: blockquote is not italic (browsers do not do that), block
  // indents for blockquote and li are margins, so they cascade, and headings,
  // paragraphs, quotes and definitions are as in KOReader (data/epub.css).
  return "h1{font-size:1.5em}h2{font-size:1.4em}h3{font-size:1.3em}h4{font-size:1.2em}h5{font-size:1.1em}"
         "h1,h2,h3,h4,h5,h6{font-weight:bold;margin-top:.7em;margin-bottom:.5em}"
         "blockquote{margin-top:.5em;margin-bottom:.5em;margin-left:2em;margin-right:1em}"
         "dl{margin-top:1em;margin-bottom:1em}dt{font-weight:bold;margin-top:.3em}dd{margin-left:1.3em}"
         "ul{list-style-type:disc;padding-left:1.5em}ol{list-style-type:decimal;padding-left:1.5em}"
         "ul ul{list-style-type:circle}ul ul ul{list-style-type:square}"
         "p{text-indent:1.2em}"
         "b,strong{font-weight:bold}"
         "i,em,cite,var,dfn{font-style:italic}"
         "small{font-size:.8em}"
         "big{font-size:1.2em}"
         "sub{font-size:.75em;vertical-align:sub}"
         "sup{font-size:.75em;vertical-align:super}"
         "u,ins{text-decoration:underline}"
         "s,strike,del{text-decoration:line-through}"
         "q::before{content:open-quote}q::after{content:close-quote}"
         "pre,code,tt,kbd,samp{font-family:monospace}"
         "hr{margin-top:.5em;margin-bottom:.5em}"
         "h1,h2,h3,h4,h5,h6{page-break-after:avoid;page-break-inside:avoid}"
         "th{font-weight:bold;text-align:center}td,th{padding-left:.2em;padding-right:.2em}"
         "pre{white-space:pre;text-indent:0;margin-top:.8em;margin-bottom:.8em}"
         "head,script,style,title{display:none}";
}

#if __has_include("BuiltInSheet.inc") && !defined(XO_NO_COMPILED_SHEET)
#include "BuiltInSheet.inc"
const CssStylesheet* compiledBuiltInSheet() {
  static const CssStylesheet sheet = [] {
    CssStylesheet s;
    s.rules = kBuiltInRules;
    s.ruleCount = static_cast<uint16_t>(sizeof(kBuiltInRules) / sizeof(kBuiltInRules[0]));
    s.compounds = kBuiltInCompounds;
    s.compoundCount = static_cast<uint16_t>(sizeof(kBuiltInCompounds) / sizeof(kBuiltInCompounds[0]));
    s.refs = kBuiltInRefs;
    s.refCount = static_cast<uint16_t>(sizeof(kBuiltInRefs) / sizeof(kBuiltInRefs[0]));
    s.decls = kBuiltInDecls;
    s.declBytes = sizeof(kBuiltInDecls);
    s.origin = CssOrigin::BuiltIn;
    s.contentHash = kBuiltInTextHash;
    return s;
  }();
  // Stale tables (the text changed, the file was not made again): parse at runtime.
  static const bool fresh = [] {
    const char* css = builtInStylesheet();
    uint32_t h = 2166136261u;
    for (const char* p = css; *p != '\0'; ++p) {
      h ^= static_cast<uint8_t>(*p);
      h *= 16777619u;
    }
    return h == kBuiltInTextHash;
  }();
  return fresh ? &sheet : nullptr;
}
#else
const CssStylesheet* compiledBuiltInSheet() { return nullptr; }
#endif

}  // namespace book
}  // namespace freeink
