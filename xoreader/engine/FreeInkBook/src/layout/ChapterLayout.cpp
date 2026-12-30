// FreeInkBook — streaming SAX → block flow → measured lines → placed pages.
//
// Phase 4 shape: paragraphs are laid out in two phases. MEASURE breaks the
// paragraph into line records (libunibreak opportunities, kerning-aware
// widths, hyphenation at overflow); PLACE walks those records onto pages
// with widow/orphan control and resolves alignment (including justification
// as word-level runs with distributed space). Styles come from a per-element
// stack fed by element defaults, the book stylesheet, and inline style
// attributes. Memory remains O(paragraph + page).

#include "layout/ChapterLayout.h"

#include <algorithm>
#include "text/Vertical.h"
#include "text/Emphasis.h"
#include "text/MissingGlyph.h"

#include <memory>
#include <new>

#include "BookProfile.h"

#include <stdio.h>
#include <string.h>

#include <linebreak.h>

#include "epub/ImageProbe.h"
#include "epub/PackageParsers.h"
#include "epub/XmlSax.h"
#include "MathText.h"
#include "text/CaseMap.h"
#include "text/FigureBlock.h"
#include "text/SmallCapsBlock.h"
#include "text/Bidi.h"
#include "text/Compose.h"
#include "text/Indic.h"
#include "text/arab_shaping.h"

namespace freeink {
namespace book {

#if !defined(ARDUINO)
void (*lineProbe)(const LineIntent& line) = nullptr;
#endif

namespace {

// Fixed working-set sizes. These bound layout memory regardless of chapter
// size; a paragraph longer than the buffer is flushed in segments (a layout
// artifact for pathological paragraphs, never a failure).
//
// The build profile (BookProfile.h) sizes the tiers: SMALL for PSRAM-less
// MCUs (fixed layout buffers ~30 KB), STANDARD for PSRAM parts (~62 KB),
// LARGE for generous-RAM targets (headroom for pathological books; pages
// virtually never split early on capacity).
#if FREEINK_BOOK_PROFILE == FREEINK_BOOK_PROFILE_SMALL
// The small tier is sized against its real hosts: a deflated chapter's
// working set (these buffers + a 47 KB inflate stream + the cache writer's
// index) must fit a single allocation on ESP32-C3-class heaps where ~110 KB
// contiguous is the practical ceiling. Every KB here is a KB of books that
// do or don't open.
constexpr uint32_t kParTextCap = 2048;  // x3 buffers (text/breaks/levels); a longer paragraph goes to the page in parts
constexpr uint16_t kMaxSpans = 96;
constexpr uint16_t kMaxRunsPerPage = 304;
constexpr uint16_t kMaxLinesPerPar = 112;
constexpr uint32_t kPageArenaCap = 7 * 1024;
constexpr uint8_t kMaxElemDepth = 16;
constexpr uint16_t kMaxImagesPerPage = 40;  // XOReader: 8 + 32 for table lines
constexpr uint16_t kMaxLinksPerPage = 64;
constexpr uint8_t kMaxLinksPerPar = 48;
constexpr uint32_t kStyleTextCap = 3 * 1024;
constexpr uint16_t kMaxProbedImages = 96;
#elif FREEINK_BOOK_PROFILE == FREEINK_BOOK_PROFILE_LARGE
constexpr uint32_t kParTextCap = 16384;
constexpr uint16_t kMaxSpans = 192;
constexpr uint16_t kMaxRunsPerPage = 1024;
constexpr uint16_t kMaxLinesPerPar = 1024;
constexpr uint32_t kPageArenaCap = 48 * 1024;
constexpr uint8_t kMaxElemDepth = 32;
constexpr uint16_t kMaxImagesPerPage = 56;  // XOReader: + 32 for table lines
constexpr uint16_t kMaxLinksPerPage = 96;
constexpr uint8_t kMaxLinksPerPar = 48;
constexpr uint32_t kStyleTextCap = 24 * 1024;
constexpr uint16_t kMaxProbedImages = 512;
#else
constexpr uint32_t kParTextCap = 8192;
constexpr uint16_t kMaxSpans = 128;
constexpr uint16_t kMaxRunsPerPage = 768;  // word-level runs when justified
constexpr uint16_t kMaxLinesPerPar = 512;
constexpr uint32_t kPageArenaCap = 24 * 1024;
constexpr uint8_t kMaxElemDepth = 24;
constexpr uint16_t kMaxImagesPerPage = 48;  // XOReader: + 32 for table lines
constexpr uint16_t kMaxLinksPerPage = 64;
constexpr uint8_t kMaxLinksPerPar = 48;
constexpr uint32_t kStyleTextCap = 12 * 1024;  // chapter-embedded <style> blocks
constexpr uint16_t kMaxProbedImages = 256;
#endif

// --- image dimension pre-scan ---------------------------------------------------
//
// Layout needs each <img>'s intrinsic dimensions to reserve space, but probing
// mid-parse opens a second inflate stream (~47 KB) while the chapter's own
// parse stream is live — the image-chapter memory peak. Instead the chapter is
// pre-scanned once (a collector parse gathering resolved image hrefs), the
// probes run sequentially with only one stream alive at a time, and the main
// layout parse reads dimensions from this table. Entries carry the FNV-1a
// hash of the resolved container path (the same hash the ZIP catalog keys
// on), not the path itself, so image-dense chapters fit in a few KB. The
// inline probe survives only as a fallback for table overflow.
struct ProbedImage {
  uint32_t hrefHash;  // ZipCatalog::hashPath of the resolved container path
  ImageInfo info;
};

// LineRec flags.
constexpr uint8_t kLineLast = 1u << 0;    // paragraph-final or hard break — never justify
constexpr uint8_t kLineHyphen = 1u << 1;  // render a hyphen after the last run

const char* localName(const char* qname) {
  const char* colon = strrchr(qname, ':');
  return colon != nullptr ? colon + 1 : qname;
}

const char* attrLocal(const char** atts, const char* local) {
  for (int i = 0; atts != nullptr && atts[i] != nullptr; i += 2) {
    const char* colon = strrchr(atts[i], ':');
    const char* name = colon != nullptr ? colon + 1 : atts[i];
    if (strcmp(name, local) == 0) return atts[i + 1];
  }
  return nullptr;
}

// Counts UTF-8 codepoints in text[0..len).
uint32_t countChars(const char* text, uint32_t len) {
  uint32_t chars = 0;
  for (uint32_t i = 0; i < len; ++i) {
    if ((static_cast<uint8_t>(text[i]) & 0xC0) != 0x80) ++chars;
  }
  return chars;
}

// Decodes the UTF-8 codepoint starting at text[i]; advances i past it.
uint32_t decodeUtf8(const char* text, uint32_t len, uint32_t& i) {
  const uint8_t b0 = static_cast<uint8_t>(text[i]);
  uint32_t cp = b0;
  uint32_t extra = 0;
  if (b0 >= 0xF0) {
    cp = b0 & 0x07;
    extra = 3;
  } else if (b0 >= 0xE0) {
    cp = b0 & 0x0F;
    extra = 2;
  } else if (b0 >= 0xC0) {
    cp = b0 & 0x1F;
    extra = 1;
  }
  ++i;
  while (extra > 0 && i < len && (static_cast<uint8_t>(text[i]) & 0xC0) == 0x80) {
    cp = (cp << 6) | (static_cast<uint8_t>(text[i]) & 0x3F);
    ++i;
    --extra;
  }
  return cp;
}

// Encodes cp as UTF-8; returns bytes written (1-4).
uint32_t encodeUtf8(uint32_t cp, char* out) {
  if (cp < 0x80) {
    out[0] = static_cast<char>(cp);
    return 1;
  }
  if (cp < 0x800) {
    out[0] = static_cast<char>(0xC0 | (cp >> 6));
    out[1] = static_cast<char>(0x80 | (cp & 0x3F));
    return 2;
  }
  if (cp < 0x10000) {
    out[0] = static_cast<char>(0xE0 | (cp >> 12));
    out[1] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out[2] = static_cast<char>(0x80 | (cp & 0x3F));
    return 3;
  }
  out[0] = static_cast<char>(0xF0 | (cp >> 18));
  out[1] = static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
  out[2] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
  out[3] = static_cast<char>(0x80 | (cp & 0x3F));
  return 4;
}

// Letters that hyphenation patterns cover: Latin (with accents and the
// extended blocks), Greek, Cyrillic. Multiplication/division signs sit in
// the middle of Latin-1 and are excluded.
bool isHyphLetter(uint32_t cp) {
  if ((cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z')) return true;
  if (cp == 0x00D7 || cp == 0x00F7) return false;
  return (cp >= 0x00C0 && cp <= 0x024F) || (cp >= 0x0370 && cp <= 0x03FF) ||
         (cp >= 0x0400 && cp <= 0x04FF);
}

// CJK ideographs, kana, Hangul, fullwidth forms, and the supplementary
// ideographic planes — the scripts that justify by inter-character expansion
// and take a quarter-em gap against Latin runs.
bool isCjk(uint32_t cp) {
  return (cp >= 0x2E80 && cp <= 0x9FFF) || (cp >= 0xAC00 && cp <= 0xD7AF) ||
         (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0xFF00 && cp <= 0xFF60) ||
         (cp >= 0x20000 && cp <= 0x3FFFF);
}

bool isLatinWordChar(uint32_t cp) {
  return (cp >= '0' && cp <= '9') || (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z');
}

// Hangul: syllables plus jamo. Korean is the spaced CJK script — it breaks
// between syllables but justifies at word spaces, and attaches particles
// directly to Latin words ("TV를"), so it opts out of both the quarter-em
// rule and (when the line has spaces) inter-character justification.
bool isHangul(uint32_t cp) {
  return (cp >= 0xAC00 && cp <= 0xD7AF) || (cp >= 0x1100 && cp <= 0x11FF) ||
         (cp >= 0x3130 && cp <= 0x318F) || (cp >= 0xD7B0 && cp <= 0xD7FF);
}

// A script boundary that conventionally gets a quarter-em of air (Japanese
// typesetting practice for Latin words embedded in CJK text). Korean does
// not follow it.
bool crossesScripts(uint32_t a, uint32_t b) {
  return (isCjk(a) && !isHangul(a) && isLatinWordChar(b)) ||
         (isLatinWordChar(a) && isCjk(b) && !isHangul(b));
}

// Full-width punctuation carries a built-in half-em of space — trailing for
// closers/stops, leading for openers. When two land adjacent (。」 or 」（)
// JLREQ compresses the pair by half an em; fonts render each glyph in a
// full em, so layout removes the overlap between them.
bool cjTrailingHalf(uint32_t cp) {
  switch (cp) {
    case 0x3001: case 0x3002:                                // 、。
    case 0xFF0C: case 0xFF0E: case 0xFF1A: case 0xFF1B:      // ，．：；
    case 0x3009: case 0x300B: case 0x300D: case 0x300F:      // 〉》」』
    case 0x3011: case 0x3015: case 0x3017: case 0x3019: case 0x301B:
    case 0xFF09: case 0xFF3D: case 0xFF5D:                   // ）］｝
      return true;
    default:
      return false;
  }
}

bool cjStop(uint32_t cp) {
  return cp == 0x3001 || cp == 0x3002 || cp == 0xFF0C || cp == 0xFF0E || cp == 0xFF1A || cp == 0xFF1B;
}

bool cjLeadingHalf(uint32_t cp) {
  switch (cp) {
    case 0x3008: case 0x300A: case 0x300C: case 0x300E:      // 〈《「『
    case 0x3010: case 0x3014: case 0x3016: case 0x3018: case 0x301A:
    case 0xFF08: case 0xFF3B: case 0xFF5B:                   // （［｛
      return true;
    default:
      return false;
  }
}

// Pixels removed between an adjacent full-width punctuation pair (0 when
// the pair does not compress). Exactly one half-em comes out: the closer's
// trailing space, or failing that the opener's leading space.
// XOReader: `middle` tells of a stop that stands in the middle of its em (in
// Taiwan and Hong Kong): it has no half to give, so a pair with it stays.
template <typename Middle>
int32_t cjkCompression(uint32_t prev, uint32_t cp, uint16_t sizePx, Middle middle) {
  const bool prevPunct = cjTrailingHalf(prev) || cjLeadingHalf(prev);
  const bool curPunct = cjTrailingHalf(cp) || cjLeadingHalf(cp);
  if (!prevPunct || !curPunct) return 0;
  if (!cjTrailingHalf(prev) && !cjLeadingHalf(cp)) return 0;
  for (const uint32_t c : {prev, cp}) {
    if (cjStop(c) && middle(c)) return 0;
  }
  return -(static_cast<int32_t>(sizePx) / 2);
  return 0;
}

// --- Arabic joining (contextual forms) -----------------------------------------
//
// Arabic letters connect: each takes an isolated/initial/medial/final glyph
// depending on whether it actually joins its neighbors (Unicode ch. 9).
// Every contextual glyph exists as a codepoint in the Presentation Forms
// blocks, so shaping is a substitution — resolved here once per paragraph,
// applied in decodeShaped() during measurement, and baked into page-run text
// exactly like ligatures. The renderer needs no shaping logic; it does need
// a font with Presentation Forms coverage (BookFont::covers guards each
// substitution, so fonts without them degrade to today's isolated letters).
//
// The resolved form is packed into the levels array above the bidi level:
// bits 0-2 bidi level, bits 3-5 form.
enum : uint8_t {
  kBidiLevelMask = 0x07,
  kShapedWord = 0x80,  // XOReader: an entry of Indic::words starts at this byte
  kFocusBold = 0x40,  // focus reading: byte belongs to a word's bold prefix
  kFormShift = 3,
  kFormNone = 0,
  kFormIso = 1,
  kFormFin = 2,
  kFormIni = 3,
  kFormMed = 4,
  kFormLamAlefIso = 5,  // on the lam; the following alef is kFormSkip
  kFormLamAlefFin = 6,
  kFormSkip = 7,        // alef consumed by a lam-alef ligature
};

uint8_t arabJoin(uint32_t cp) {
  if (cp >= kArabJoinLo && cp <= kArabJoinHi) return kArabJoinType[cp - kArabJoinLo];
  return kJoinU;
}

const ArabForms* arabFormsFor(uint32_t cp) {
  uint32_t lo = 0, hi = kArabFormsCount;
  while (lo < hi) {
    const uint32_t mid = (lo + hi) / 2;
    if (kArabForms[mid].base < cp) lo = mid + 1;
    else hi = mid;
  }
  return lo < kArabFormsCount && kArabForms[lo].base == cp ? &kArabForms[lo] : nullptr;
}

const ArabLamAlef* lamAlefFor(uint32_t alefCp) {
  for (uint32_t i = 0; i < kArabLamAlefCount; ++i) {
    if (kArabLamAlef[i].alef == alefCp) return &kArabLamAlef[i];
  }
  return nullptr;
}

// The presentation-form codepoint for (base letter, resolved form), or 0.
uint32_t arabPresentation(uint32_t cp, uint8_t form) {
  const ArabForms* f = arabFormsFor(cp);
  if (f == nullptr || form < kFormIso || form > kFormMed) return 0;
  return f->forms[form - kFormIso];
}

// One logical pass over the paragraph: resolve each Arabic letter's form
// from whether it connects to its neighbors (transparent marks are skipped
// per the joining rules), and fuse lam + immediately-following alef into the
// mandatory ligature — but only when `font` covers the ligature glyph, since
// the consumed alef cannot be resurrected at render time. Vowel marks
// between lam and alef defeat the ligature (v1: adjacency required).
void shapeArabic(const char* text, uint32_t len, uint8_t* levels, BookFont* font) {
  bool prevJoins = false;  // does the previous letter connect forward?
  uint32_t i = 0;
  while (i < len) {
    const uint32_t start = i;
    const uint32_t cp = decodeUtf8(text, len, i);
    const uint8_t jt = arabJoin(cp);
    if (jt == kJoinT) continue;  // marks render as-is and keep the join chain
    const ArabForms* forms = arabFormsFor(cp);
    if (forms == nullptr) {
      // No contextual glyphs (tatweel, punctuation, non-Arabic): only the
      // joining chain matters.
      prevJoins = jt == kJoinC || jt == kJoinD || jt == kJoinL;
      continue;
    }
    // Lam + alef fuses when the font can draw the ligature.
    if (cp == 0x0644 && i < len) {
      uint32_t j = i;
      const uint32_t alef = decodeUtf8(text, len, j);
      const ArabLamAlef* la = lamAlefFor(alef);
      if (la != nullptr) {
        const uint8_t form = prevJoins ? kFormLamAlefFin : kFormLamAlefIso;
        const uint32_t lig = prevJoins ? la->final : la->isolated;
        if (font->covers(lig)) {
          for (uint32_t b = start; b < i; ++b)
            levels[b] = static_cast<uint8_t>(levels[b] | (form << kFormShift));
          for (uint32_t b = i; b < j; ++b)
            levels[b] = static_cast<uint8_t>(levels[b] | (kFormSkip << kFormShift));
          i = j;
          prevJoins = false;  // the ligature does not join forward (alef is R)
          continue;
        }
      }
    }
    // Forward context: the next non-transparent character must accept a
    // join on its trailing side (D/R/C).
    bool nextAccepts = false;
    for (uint32_t j = i; j < len;) {
      const uint32_t ncp = decodeUtf8(text, len, j);
      const uint8_t njt = arabJoin(ncp);
      if (njt == kJoinT) continue;
      nextAccepts = njt == kJoinD || njt == kJoinR || njt == kJoinC;
      break;
    }
    const bool joinsPrev = prevJoins && (jt == kJoinD || jt == kJoinR);
    const bool joinsNext = jt == kJoinD && nextAccepts;
    uint8_t form;
    if (joinsPrev && joinsNext) form = kFormMed;
    else if (joinsPrev) form = kFormFin;
    else if (joinsNext) form = kFormIni;
    else form = kFormIso;
    for (uint32_t b = start; b < i; ++b)
      levels[b] = static_cast<uint8_t>(levels[b] | (form << kFormShift));
    prevJoins = jt == kJoinD;
  }
}

// Focus reading (CrossPoint parity): bold the first ~45% of each word's
// characters (clamped to 1..9) as a fixation anchor. Letters and apostrophes
// form words; digits, punctuation, and CJK stay regular. Marked as a bit in
// the levels array; measurement and emission add StyleBold for marked bytes.
bool isFocusWordChar(uint32_t cp) {
  return isHyphLetter(cp) || cp == '\'' || cp == 0x2018 || cp == 0x2019;
}

void markFocusWords(const char* text, uint32_t len, uint8_t* levels) {
  uint32_t i = 0;
  while (i < len) {
    const uint32_t wordStart = i;
    uint32_t chars = 0;
    uint32_t probe = i;
    while (probe < len) {
      uint32_t next = probe;
      const uint32_t cp = decodeUtf8(text, len, next);
      if (!isFocusWordChar(cp)) break;
      probe = next;
      ++chars;
    }
    if (chars == 0) {
      decodeUtf8(text, len, i);
      continue;
    }
    uint32_t bold = chars * 45 / 100;
    if (bold < 1) bold = 1;
    if (bold > 9) bold = 9;
    uint32_t j = wordStart;
    for (uint32_t c = 0; c < bold; ++c) {
      const uint32_t at = j;
      decodeUtf8(text, len, j);
      for (uint32_t b = at; b < j; ++b) {
        levels[b] = static_cast<uint8_t>(levels[b] | kFocusBold);
      }
    }
    i = probe;
  }
}

// XOReader: small caps, as style flags beside FreeInkFont's StyleFlags.
constexpr uint8_t kStyleSmallCaps = 1u << 5;
constexpr uint8_t kStyleAllSmallCaps = 1u << 6;  // capitals become small caps too

bool isBlockElement(const char* local) {
  static const char* kBlocks[] = {"p",       "h1",      "h2",         "h3",    "h4",
                                  "h5",      "h6",      "blockquote", "li",    "div",
                                  "section", "article", "figure",     "aside", "figcaption",
                                  "ul",      "ol",      "table",      "tr",    "td",
                                  "th",      "dt",      "dd",         "hgroup", "header",
                                  "footer",  "main",    "nav",        "address", "pre",
                                  "dl",      "center",  "form",       "fieldset"};
  for (const char* b : kBlocks) {
    if (strcmp(local, b) == 0) return true;
  }
  return false;
}

bool isSuppressedElement(const char* local) {
  return strcmp(local, "head") == 0 || strcmp(local, "style") == 0 ||
         strcmp(local, "script") == 0 || strcmp(local, "title") == 0;
}

// XOReader: measures each table for column layout, in document order: the
// column count (the most cells in one row) and, per column, the widest word
// and the widest cell text in pixels at the base size, regular style. The
// layout turns these into widths as a browser's automatic table layout does
// (min- and max-content).
struct TableInfo {
  uint8_t cols;
  uint16_t maxWord[8];
  uint16_t maxCell[8];
  uint16_t rows;
  uint16_t estLines;  // estimated text lines of all rows (each row: its tallest cell)
};

// XOReader: the CSS view of an element (tag, id, classes, attributes); the
// layout and the :has() pre-pass build it the same way.
void fillCssElement(CssElement& e, const char* local, const char** atts) {
  e = CssElement{};
  e.tag = cssHashLower(local, static_cast<uint32_t>(strlen(local)));
    for (int i = 0; atts != nullptr && atts[i] != nullptr && atts[i + 1] != nullptr; i += 2) {
    const char* name = atts[i];
    for (const char* q = atts[i]; *q != '\0'; ++q) {
      if (*q == ':' || *q == '|' || *q == ' ') name = q + 1;  // local name (expat: "ns name")
    }
    const char* value = atts[i + 1];
    if (strcmp(name, "class") == 0) {
      const size_t rawLen = strlen(value);
      memcpy(e.classHead, value, rawLen < 16 ? rawLen : 16);
      e.classLen = static_cast<uint8_t>(rawLen > 255 ? 255 : rawLen);
      const char* v = value;
      while (*v != '\0' && e.classCount < CssElement::kMaxClasses) {
        while (*v == ' ' || *v == '\t' || *v == '\n') ++v;
        const char* s = v;
        while (*v != '\0' && *v != ' ' && *v != '\t' && *v != '\n') ++v;
        if (v > s) e.classes[e.classCount++] = cssHash(s, static_cast<uint32_t>(v - s));
      }
    } else if (strcmp(name, "id") == 0) {
      e.id = cssHash(value, static_cast<uint32_t>(strlen(value)));
    } else if (e.attrCount < CssElement::kMaxAttrs && strcmp(name, "style") != 0 &&
               strcmp(name, "href") != 0 && strcmp(name, "src") != 0 && strcmp(name, "alt") != 0 &&
               strcmp(name, "title") != 0) {
      CssElement::Attr& a = e.attrs[e.attrCount++];
      a.name = cssHashLower(name, static_cast<uint32_t>(strlen(name)));
      a.value = cssHash(value, static_cast<uint32_t>(strlen(value)));
      const size_t rawLen = strlen(value);
      memcpy(a.head, value, rawLen < 16 ? rawLen : 16);
      a.len = static_cast<uint8_t>(rawLen > 255 ? 255 : rawLen);
      const char* dash = strchr(value, '-');
      a.dashPrefix = dash != nullptr ? cssHash(value, static_cast<uint32_t>(dash - value)) : 0;
      const char* v = value;
      for (uint8_t k = 0; k < CssElement::kMaxTokens && *v != '\0'; ++k) {
        while (*v == ' ') ++v;
        const char* s = v;
        while (*v != '\0' && *v != ' ') ++v;
        a.tokens[k] = v > s ? cssHash(s, static_cast<uint32_t>(v - s)) : 0;
      }
    }
  }
}

// XOReader: the :has() pre-pass. It counts every element in document order
// (as the layout does) and marks each element that has a descendant (or a
// child) matching a :has() argument. The layout then looks the marks up by
// element number.
struct HasMark {
  uint32_t ordinal;
  uint32_t mask;
};
class HasCollector : public XmlHandler {
 public:
  HasCollector(const CssCompound* const* args, const bool* child, uint8_t count, HasMark* out, uint16_t cap)
      : args_(args), child_(child), count_(count), out_(out), cap_(cap) {}
  void onStartElement(const char* name, const char** atts) override {
    ++ordinal_;
    CssElement e;
    fillCssElement(e, localName(name), atts);
    for (uint8_t k = 0; k < count_; ++k) {
      if (!cssCompoundMatches(*args_[k], e)) continue;
      if (child_[k]) {
        if (depth_ > 0) stack_[depth_ - 1].mask |= 1u << k;
      } else {
        for (uint8_t d = 0; d < depth_; ++d) stack_[d].mask |= 1u << k;
      }
    }
    if (depth_ < kDepth) stack_[depth_] = {ordinal_, 0};
    ++depth_;
  }
  void onEndElement(const char*) override {
    if (depth_ == 0) return;
    --depth_;
    if (depth_ < kDepth && stack_[depth_].mask != 0 && n_ < cap_) out_[n_++] = stack_[depth_];
  }
  void onText(const char*, int) override {}
  uint16_t count() const { return n_; }

 private:
  static constexpr uint8_t kDepth = 48;
  const CssCompound* const* args_;
  const bool* child_;
  uint8_t count_;
  HasMark* out_;
  uint16_t cap_;
  uint16_t n_ = 0;
  uint32_t ordinal_ = 0;
  uint8_t depth_ = 0;
  HasMark stack_[kDepth];
};

class TableCollector : public XmlHandler {
 public:
  TableCollector(TableInfo* tables, uint16_t cap, BookFont* font, uint16_t sizePx, int32_t textWidth)
      : tables_(tables), cap_(cap), font_(font), sizePx_(sizePx), textWidth_(textWidth > 0 ? textWidth : 1) {}
  void onStartElement(const char* name, const char** atts) override {
    const char* local = localName(name);
    if (isCode(local)) ++code_;
    if (strcmp(local, "table") == 0) {
      if (depth_ < 4) {
        stack_[depth_] = count_ < cap_ ? count_ : UINT16_MAX;
        cells_[depth_] = 0;
        memset(down_[depth_], 0, sizeof(down_[depth_]));
      }
      ++depth_;
      if (count_ < cap_) tables_[count_] = TableInfo{};
      ++count_;
      cell_ = -1;
    } else if (depth_ > 0 && depth_ <= 4 && strcmp(local, "tr") == 0) {
      cells_[depth_ - 1] = 0;
      rowCells_ = 0;
    } else if (depth_ > 0 && depth_ <= 4 && (strcmp(local, "td") == 0 || strcmp(local, "th") == 0)) {
      const uint16_t t = stack_[depth_ - 1];
      uint8_t* down = down_[depth_ - 1];
      uint16_t& at = cells_[depth_ - 1];
      while (at < 8 && down[at] > 0) ++at;
      const int cs = atoi(attrLocal(atts, "colspan") != nullptr ? attrLocal(atts, "colspan") : "1");
      const int rs = atoi(attrLocal(atts, "rowspan") != nullptr ? attrLocal(atts, "rowspan") : "1");
      const uint16_t first = static_cast<uint16_t>(at + 1);
      at = static_cast<uint16_t>(at + (cs > 1 ? cs : 1));
      for (uint16_t k = first - 1; k < at && k < 8; ++k) down[k] = static_cast<uint8_t>(rs < 1 ? 1 : rs > 200 ? 200 : rs);
      spanned_ = static_cast<uint8_t>(cs < 1 ? 1 : cs > 8 ? 8 : cs);
      const uint16_t n = at;
      if (t != UINT16_MAX && n > tables_[t].cols) tables_[t].cols = static_cast<uint8_t>(n > 255 ? 255 : n);
      cell_ = t != UINT16_MAX && first <= 8 ? static_cast<int16_t>(first - 1) : -1;
      cellTable_ = t;
      cellPx_ = 0;
      wordPx_ = 0;
      space_ = true;
    }
  }
  void onEndElement(const char* name) override {
    const char* local = localName(name);
    if (isCode(local) && code_ > 0) --code_;
    if (strcmp(local, "table") == 0) {
      if (depth_ > 0) --depth_;
      cell_ = -1;
    } else if (strcmp(local, "td") == 0 || strcmp(local, "th") == 0) {
      endWord();
      if (cell_ >= 0) bumpCell(tables_[cellTable_].maxCell, cellPx_);
      if (rowCells_ < 8) rowPx_[rowCells_++] = cellPx_;
      cell_ = -1;
    } else if (strcmp(local, "tr") == 0 && depth_ > 0 && depth_ <= 4) {
      // Estimate the row's lines: each cell gets an equal share of the width.
      const uint16_t t = stack_[depth_ - 1];
      if (t != UINT16_MAX && rowCells_ > 0) {
        uint32_t lines = 1;
        for (uint8_t k = 0; k < rowCells_; ++k) {
          const uint32_t l = (rowPx_[k] * rowCells_ * 115 / 100 + textWidth_ - 1) / textWidth_;
          if (l > lines) lines = l;
        }
        TableInfo& info = tables_[t];
        if (info.rows < 65535) ++info.rows;
        info.estLines = static_cast<uint16_t>(info.estLines + lines > 65535 ? 65535 : info.estLines + lines);
      }
      rowCells_ = 0;
      for (uint8_t& d : down_[depth_ - 1]) d = static_cast<uint8_t>(d > 0 ? d - 1 : 0);
    }
  }
  void onText(const char* text, int len) override {
    if (cell_ < 0) return;
    for (int i = 0; i < len;) {
      const auto* u = reinterpret_cast<const unsigned char*>(text + i);
      uint32_t cp = u[0];
      int n = 1;
      if (u[0] >= 0xF0 && i + 3 < len) {
        cp = (u[0] & 0x07u) << 18 | (u[1] & 0x3Fu) << 12 | (u[2] & 0x3Fu) << 6 | (u[3] & 0x3Fu);
        n = 4;
      } else if (u[0] >= 0xE0 && i + 2 < len) {
        cp = (u[0] & 0x0Fu) << 12 | (u[1] & 0x3Fu) << 6 | (u[2] & 0x3Fu);
        n = 3;
      } else if (u[0] >= 0xC0 && i + 1 < len) {
        cp = (u[0] & 0x1Fu) << 6 | (u[1] & 0x3Fu);
        n = 2;
      }
      if (joinsBefore(cp)) {  // a mark, or the next part of a Korean syllable
        i += n;
        continue;
      }
      i += n;
      if (cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r') {
        endWord();
        if (!space_) cellPx_ += font_->advance(' ', sizePx_, 0);
        space_ = true;
      } else {
        // The wider of the letter and its small cap: the cell may be in small caps.
        int32_t a = font_->advance(cp, sizePx_, 0);
        if (code_ > 0 && cp < 0x7F && font_->covers(monoBlock::BASE + 1)) {
          const int32_t m = font_->advance(monoBlock::glyphFor(cp, kStyleMono), sizePx_, 0);
          if (m > a) a = m;
        }
        const uint32_t sc = smallCapsBlock::glyphFor(caseMap::toLower(cp));
        if (sc != 0 && font_->covers(sc)) {
          const int32_t s = font_->advance(sc, sizePx_, 0);
          if (s > a) a = s;
        }
        // A line can end at a dash too: before an em dash, and after each.
        if (cp == 0x2014) endWord();
        wordPx_ += a;
        cellPx_ += a;
        space_ = false;
        const bool hyphen = cp == '-' && lettersInWord_ > 1;
        if (cp == 0x2014 || cp == 0x2013 || cp == 0x2010 || cp == 0x200B || hyphen) endWord();
        else ++lettersInWord_;
      }
    }
  }
  uint16_t count() const { return count_ < cap_ ? count_ : cap_; }

 private:
  static void bump(uint16_t& slot, uint32_t v) {
    if (v > slot) slot = static_cast<uint16_t>(v > 65535 ? 65535 : v);
  }
  // A cell over more columns gives each one its share.
  void bumpCell(uint16_t (&slots)[8], uint32_t v) {
    for (int k = cell_; k < cell_ + spanned_ && k < 8; ++k) bump(slots[k], (v + spanned_ - 1) / spanned_);
  }
  void endWord() {
    if (cell_ >= 0) bumpCell(tables_[cellTable_].maxWord, wordPx_);
    wordPx_ = 0;
    lettersInWord_ = 0;
  }
  uint16_t lettersInWord_ = 0;  // "-5" and "e-book" stay together
  TableInfo* tables_;
  uint16_t cap_;
  uint16_t count_ = 0;
  uint8_t depth_ = 0;
  uint16_t stack_[4] = {};
  uint16_t cells_[4] = {};
  uint8_t down_[4][8] = {};  // rows that a cell from above still covers
  uint8_t spanned_ = 1;      // the columns of the open cell
  uint16_t code_ = 0;        // open elements with monospace letters
  static bool isCode(const char* e) {
    return strcmp(e, "code") == 0 || strcmp(e, "pre") == 0 || strcmp(e, "tt") == 0 || strcmp(e, "kbd") == 0 || strcmp(e, "samp") == 0;
  }
  int16_t cell_ = -1;
  uint16_t cellTable_ = 0;
  BookFont* font_;
  uint16_t sizePx_;
  int32_t textWidth_;
  uint32_t rowPx_[8] = {};
  uint8_t rowCells_ = 0;
  uint32_t cellPx_ = 0;
  uint32_t wordPx_ = 0;
  bool space_ = true;
};

// First pass over an image-bearing chapter: collect each unique <img>/<image>
// target (resolved to its container path) into the caller's table so the
// dimension probes can run after this parse stream closes.
class ImageCollector : public XmlHandler {
 public:
  ImageCollector(const char* chapterHref, Arena& scratch, ProbedImage* table, uint16_t cap)
      : scratch_(scratch), table_(table), cap_(cap) {
    if (!dirName(chapterHref != nullptr ? chapterHref : "", chapterDir_, sizeof(chapterDir_))) {
      chapterDir_[0] = '\0';
    }
  }

  void onStartElement(const char* name, const char** atts) override {
    const char* local = localName(name);
    if (strcmp(local, "img") != 0 && strcmp(local, "image") != 0) return;
    const char* src = attrLocal(atts, "src");
    if (src == nullptr) src = attrLocal(atts, "href");  // SVG xlink:href
    if (src == nullptr) return;
    const size_t marked = scratch_.mark();
    const char* resolved = resolveHref(scratch_, chapterDir_, src, nullptr);
    if (resolved != nullptr) {
      const uint32_t hash = ZipCatalog::hashPath(resolved);
      bool known = false;
      for (uint16_t i = 0; i < count_ && !known; ++i) {
        known = table_[i].hrefHash == hash;
      }
      // stopParse only takes effect between parse chunks; more <img> still arrive.
      if (!known && count_ < cap_) {
        table_[count_].hrefHash = hash;
        table_[count_].info = ImageInfo{};
        if (++count_ >= cap_) stopParse = true;  // rest fall back to inline probes
      }
    }
    scratch_.release(marked);
  }

  uint16_t count() const { return count_; }

 private:
  Arena& scratch_;
  ProbedImage* table_;
  uint16_t cap_;
  uint16_t count_ = 0;
  char chapterDir_[512];
};

class LayoutEngine : public XmlHandler {
 public:
  LayoutEngine(BookSource& source, const ZipCatalog* zip, const char* chapterHref,
               const LayoutParams& params, Arena& scratch, PageSink& sink,
               const ProbedImage* probed = nullptr, uint16_t probedCount = 0,
               Arena* parseArena = nullptr)
      : source_(source), zip_(zip), params_(params), scratch_(scratch),
        parseArena_(parseArena != nullptr ? *parseArena : scratch), sink_(sink),
        probed_(probed), probedCount_(probedCount) {
    if (!dirName(chapterHref != nullptr ? chapterHref : "", chapterDir_, sizeof(chapterDir_))) {
      chapterDir_[0] = '\0';
    }
  }

  ~LayoutEngine() {
    free(styleHeap_);
    free(styleSheetHeap_);
    free(words_);
    free(indic_);
    free(dirMarks_);
  }

  // What init() takes from the buffer arena.
  static constexpr size_t bufferBytes() {
    return kParTextCap * 3 + sizeof(Span) * kMaxSpans + sizeof(PageTextRun) * kMaxRunsPerPage + sizeof(PageImage) * kMaxImagesPerPage +
           sizeof(PageLink) * kMaxLinksPerPage + sizeof(LineRec) * kMaxLinesPerPar + kPageArenaCap + 10 * alignof(max_align_t);
  }

  void setBufferArena(Arena* arena) { bufArena_ = arena; }
  // The heap blocks of the engine, for a layout that is dropped while its own
  // memory is in the swap file: then no destructor can run. A new block of the
  // engine must be in this list, or 4 KB are lost with each such drop.
  void heapBlocks(void* (&out)[ChapterLayoutSession::kParkedBlocks]) const {
    void* const all[] = {styleHeap_, styleSheetHeap_, words_, indic_, dirMarks_, math_.get()};
    static_assert(sizeof(all) == sizeof(out), "every block has its place");
    memcpy(out, all, sizeof(all));
  }
  static void freeHeapBlocks(void* const (&blocks)[ChapterLayoutSession::kParkedBlocks]) {
    for (uint32_t k = 0; k + 1 < ChapterLayoutSession::kParkedBlocks; ++k) free(blocks[k]);
    delete[] static_cast<MathLevel*>(blocks[ChapterLayoutSession::kParkedBlocks - 1]);
  }

  // The page of the layout. For vertical lines it lies on its side.
  struct Sheet {
    int16_t pageWidth, pageHeight, marginLeft, marginRight, marginTop, marginBottom;
  };
  Sheet sheet_{};
  bool vertical_ = false;
  void turnPage() {
    vertical_ = true;
    sheet_ = {params_.pageHeight, params_.pageWidth, params_.marginTop, params_.marginBottom, params_.marginRight, params_.marginLeft};
    pageY_ = sheet_.marginTop;
  }
  // Images and links go to their place on the page itself.
  template <typename Box>
  void standUp(Box& b) const {
    const auto x = static_cast<int16_t>(sheet_.pageHeight - b.y - b.height);
    b.y = b.x;
    b.x = x;
    std::swap(b.width, b.height);
  }

  bool init() {
    sheet_ = {params_.pageWidth, params_.pageHeight, params_.marginLeft, params_.marginRight, params_.marginTop, params_.marginBottom};
    Arena& buf = bufArena_ != nullptr ? *bufArena_ : scratch_;
    parText_ = static_cast<char*>(buf.alloc(kParTextCap, 1));
    breaks_ = static_cast<char*>(buf.alloc(kParTextCap, 1));
    levels_ = static_cast<uint8_t*>(buf.alloc(kParTextCap, 1));
    spans_ = buf.allocArray<Span>(kMaxSpans);
    runs_ = buf.allocArray<PageTextRun>(kMaxRunsPerPage);
    images_ = buf.allocArray<PageImage>(kMaxImagesPerPage);
    links_ = buf.allocArray<PageLink>(kMaxLinksPerPage);
    lines_ = buf.allocArray<LineRec>(kMaxLinesPerPar);
    // Page-run text lives in its own sub-arena, NOT in `scratch_`: the XML
    // parse that drives this engine keeps its inflate window and parser
    // buffers live in `scratch_` for the whole chapter, and those are
    // allocated *after* init() runs. Releasing per-page copies from the
    // shared arena would free the decompressor out from under the reader.
    // XOReader: the chapter <style> sheet and its text buffer (19 KB) are
    // allocated at the first <style> element, not here: most chapters have
    // none. The allocation sits above the parser buffers and lives to the
    // end of the chapter, as the other layout buffers do.
    // XOReader: the built-in sheet comes from constant tables (flash on the
    // device) when they are current; else it is parsed into scratch.
    if (const CssStylesheet* compiled = compiledBuiltInSheet()) {
      uaSheet_ = *compiled;
    } else {
      CssStylesheetBuilder uaBuilder;
      if (uaBuilder.begin(scratch_, CssOrigin::BuiltIn, 80, 120)) {
        const char* ua = builtInStylesheet();
        uaBuilder.addText(ua, static_cast<uint32_t>(strlen(ua)));
        uaSheet_ = uaBuilder.finish();
      }
    }
    void* pageBlock = buf.alloc(kPageArenaCap, alignof(max_align_t));
    if (parText_ == nullptr || breaks_ == nullptr || levels_ == nullptr || spans_ == nullptr || runs_ == nullptr ||
        images_ == nullptr || links_ == nullptr || lines_ == nullptr || pageBlock == nullptr) {
      return false;
    }
    pageArena_.init(pageBlock, kPageArenaCap);
    pageY_ = sheet_.marginTop;

    ElemState root;
    root.sizePct = 100;
    root.flags = StyleNone;
    root.align = params_.defaultAlign;
    root.textIndentPct = 0;
    root.displayNone = false;
    root.insetPx = 0;
    root.letterSpacingPct = 0;
    root.vertShift = 0;
    root.noHyphens = root.noQuotes = root.mono = false;
    root.han = kHanUnset;
    root.emphasis = root.combine = 0;
    hasMono_ = params_.font->covers(monoBlock::BASE + 1);
    root.whiteSpace = 0;
    root.orphans = root.widows = 0;
    root.spaceAfterRootPct = 0;
    root.dir = kDirUnset;
    root.dirMarks = 0;
    bookRtl_ = bidi::rtlLanguage(params_.language);
    root.lineThrough = root.listInside = false;
    root.lineHeightPct = 0;
    root.rightInsetPx = 0;
    root.transform = 0;
    root.oldstyle = false;
    root.listStyle = 1;
    stack_[0] = root;
    stackTop_ = 0;

    latchParagraphFromStack();
    return true;
  }

  // The chapter sheet from the kept <style> texts, in a block of its size.
  void heapStyleSheet() {
    styleKept_ += styleLen_;
    const auto* text = static_cast<const char*>(styleHeap_);
    CssStylesheetBuilder counter;
    counter.beginCount(CssOrigin::Book);
    counter.addText(text, styleKept_);
    // The same limits as for a sheet in the scratch.
    const uint16_t rules = std::min<uint16_t>(counter.ruleCount(), 128);
    const uint16_t compounds = std::min<uint16_t>(counter.compoundCount(), 256);
    const uint32_t decls = std::min<uint32_t>(counter.declBytes(), 128 * 24);
    if (rules == 0) return;
    const size_t need = rules * sizeof(CssRule) + compounds * (sizeof(CssCompound) + sizeof(uint16_t)) + decls + 96;
    chapterSheet_ = CssStylesheet{};
    free(styleSheetHeap_);
    styleSheetHeap_ = malloc(need);
    styleArena_.init(styleSheetHeap_, styleSheetHeap_ != nullptr ? need : 0);
    chapterBuilder_ = CssStylesheetBuilder{};
    if (chapterBuilder_.begin(styleArena_, CssOrigin::Book, rules, compounds, decls)) {
      chapterBuilder_.addText(text, styleKept_);
      chapterSheet_ = chapterBuilder_.finish();
    }
    // Give the unused part of the text block back.
    if (void* smaller = realloc(styleHeap_, styleKept_)) styleHeap_ = smaller;
  }

  // --- XmlHandler ----------------------------------------------------------

  void onStartElement(const char* name, const char** atts) override {
    ++elemOrdinal_;  // XOReader: every element counts, as in the :has() pre-pass
    if (failed_ || stopParse) return;
    const char* local = localName(name);
    if (isSuppressedElement(local)) {
      ++suppress_;
      if (strcmp(local, "style") == 0) {
        ++inStyle_;  // captured, not flowed
        if (!chapterCssTried_) {
          chapterCssTried_ = true;
          const size_t before = scratch_.mark();
          styleText_ = static_cast<char*>(scratch_.alloc(kStyleTextCap, 1));
          chapterCssOk_ = styleText_ != nullptr && chapterBuilder_.begin(scratch_, CssOrigin::Book, 128, 256);
          if (!chapterCssOk_) {
            // No room in the scratch: heap blocks, freed with the engine. The
            // text first; the sheet gets a block of its size at </style>.
            scratch_.release(before);
            chapterBuilder_ = CssStylesheetBuilder{};
            styleOnHeap_ = true;
          }
        }
        if (styleOnHeap_) {
          // The texts of all <style> elements, one after the other.
          void* grown = realloc(styleHeap_, styleKept_ + kStyleTextCap);
          if (grown != nullptr) styleHeap_ = grown;
          styleText_ = grown != nullptr ? static_cast<char*>(styleHeap_) + styleKept_ : nullptr;
          chapterCssOk_ = grown != nullptr;
        }
      }
      return;
    }
    if (strcmp(local, "html") == 0) {
      stack_[0].dir = dirAttr(atts);
      if (cssDepth_ == 0) cssOpen("html", atts);  // books name it in selectors: html.vrtl p
    }
    if (strcmp(local, "body") == 0) {
      inBody_ = true;
      // Books style body{} heavily (font-size, text-align); apply it as the
      // root of the element stack.
      int8_t writing = -1;
      if (vertical::possible(params_.language) && params_.vertical == LayoutParams::Vertical::ByBook && cssDepth_ == 1) writing = cssCascade(nullptr, false).writingMode;
      cssOpen("body", atts);
      {
        const CssStylesheet* sheets[4] = {&uaSheet_, params_.userStylesheet, params_.stylesheet,
                                          chapterSheet_.ruleCount > 0 ? &chapterSheet_ : nullptr};
        generated_ = cssGeneratedText(sheets, 4);
      }
      CssDecl bodyDecl = cssCascade(nullptr, false);
      // Side margins in % on <body> (10 % in all Project Gutenberg books) are
      // for the window of a browser. This page has its own margins.
      for (int16_t* v : {&bodyDecl.marginLeftPct, &bodyDecl.marginRightPct, &bodyDecl.paddingLeftPct, &bodyDecl.paddingRightPct}) {
        if (*v >= kCssOfWidth && *v < kCssOfRoot) *v = 0;
        if (*v > kCssOfRoot + 50) *v = kCssOfRoot + 50;  // in px or pt, too
      }
      if (bodyDecl.writingMode >= 0) writing = bodyDecl.writingMode;
      if (vertical::possible(params_.language) && (params_.vertical == LayoutParams::Vertical::On || (params_.vertical == LayoutParams::Vertical::ByBook && writing == 1))) turnPage();
      bodyDecl = withWidths(bodyDecl);
      pushState(bodyDecl, true);
      if (const uint8_t dir = dirAttr(atts); dir != kDirUnset && bodyDecl.direction < 0) stack_[stackTop_].dir = dir;
      latchParagraphFromStack();
      return;
    }
    ++depth_;
    if (!inBody_ || suppress_ > 0) return;
    if (strcmp(local, "rp") == 0) ++rubyParens_;

    // Resolve this element's style: the cascade over the built-in, user,
    // book and chapter sheets, then the inline style.
    const char* styleAttr = attrLocal(atts, "style");
    CssDecl inlineDecl;
    const bool hasInline = styleAttr != nullptr;
    if (hasInline) inlineDecl = parseInlineStyle(styleAttr);
    const bool tracked = cssOpen(local, atts);
    const uint8_t dirHere = dirAttr(atts);
    const auto isRtl = [this](uint8_t dir) { return dir == kDirRtl || (dir == kDirUnset && bookRtl_); };
    const bool rtl = isRtl(dirHere != kDirUnset ? dirHere : stack_[stackTop_].dir);
    CssDecl decl = tracked ? cssCascade(hasInline ? &inlineDecl : nullptr, true, alignAttr(local, atts), rtl) : CssDecl{};
    if (decl.direction >= 0 && (decl.direction == 1) != rtl) {
      decl = cssCascade(hasInline ? &inlineDecl : nullptr, true, alignAttr(local, atts), !rtl);
    }
    if (decl.hidden()) decl.displayNone = 1;
    // Words of another language ("je ne sais quoi"): no hyphens of this one.
    const char* lang = attrLocal(atts, "lang");
    if (params_.hyphenator != nullptr && params_.language != nullptr) {
      if (lang != nullptr && lang[0] != 0 && !sameLanguage(lang, params_.language)) decl.hyphens = 0;
    }
    if (mathCount_ > 0 || strcmp(local, "math") == 0) mathBefore(local, atts, decl, tracked);
    const bool block = (isBlockElement(local) && decl.displayBlock != 0) || decl.displayBlock == 1;
    if (tracked) cssBlock_[cssDepth_ - 1] = block;
    // XOReader: white space before an inline element is outside of it: a
    // link's line does not start under the space.
    if (!block && pendingSpace_) appendPendingSpace();
    // XOReader: a large floating span at the start of a paragraph is a drop cap.
    if (!block && decl.floatLeft == 1 && decl.sizePct > 130 && parLen_ == 0 && params_.dropCaps && !decl.sizeRootRelative) {
      para_.dropCapPct = decl.sizePct;
      decl.sizePct = 0;
      decl.lineHeightPct = -1;
    }
    narrowBlock_ = block && (decl.widthEm > 0 || decl.maxWidthEm > 0) && decl.floatLeft <= 0 && !inTableRows() && !isVoidElement(local) &&
                   strcmp(local, "table") != 0 && local[0] != 't';
    pushState(decl, block);
    narrowBlock_ = false;
    if (dirHere != kDirUnset && decl.direction < 0) stack_[stackTop_].dir = dirHere;
    if (lang != nullptr) stack_[stackTop_].han = hanOf(lang);
    if (!block) openDirection(local, atts, decl);
    if (block) {
      listStart(local, atts);
      tableStart(local, decl, atts);
    }
    if (strcmp(local, "thead") == 0) theadStart();
    if (strcmp(local, "col") == 0 && tableDepth_ > 0 && tableDepth_ <= kMaxTables) {
      TableState& t = tables_[tableDepth_ - 1];
      const char* width = attrLocal(atts, "width");
      const int pct = width != nullptr && strchr(width, '%') != nullptr ? atoi(width) : decl.widthPct;
      const int columns = atoi(attrLocal(atts, "span") != nullptr ? attrLocal(atts, "span") : "1");
      for (int k = 0; k < (columns < 1 ? 1 : columns) && t.colCount < 8; ++k) {
        t.colPct[t.colCount++] = static_cast<uint8_t>(pct > 0 && pct < 100 ? pct : 0);
      }
    }
    if (tracked) {
      cssBottomPx_[cssDepth_ - 1] =
          decl.marginBottomPct > 0
              ? static_cast<int32_t>(sizePxForPct(currentSizePct())) * decl.marginBottomPct *
                    params_.paragraphSpacingPct / 10000
              : 0;
    }
    if (tracked) {
      cssPullPx_[cssDepth_ - 1] =
          decl.marginBottomNegPct > 0 ? static_cast<int16_t>(sizePxForPct(currentSizePct()) * decl.marginBottomNegPct / 100) : 0;
    }
    const bool image = strcmp(local, "img") == 0 || strcmp(local, "image") == 0;
    if (!block && !stack_[stackTop_].displayNone && !(image && (decl.floatLeft > 0 || decl.displayBlock == 1))) {
      // The side margins and padding of a span: space before it, and after it.
      const auto rootPct = [this](int32_t pct) {
        const int32_t v = static_cast<int32_t>(currentSizePct()) * pct / 100;
        return static_cast<uint16_t>(v < 2000 ? v : 2000);
      };
      const int32_t before = (decl.marginLeftPct > 0 ? decl.marginLeftPct : 0) + (decl.paddingLeftPct > 0 ? decl.paddingLeftPct : 0);
      const int32_t after = (decl.marginRightPct > 0 ? decl.marginRightPct : 0) + (decl.paddingRightPct > 0 ? decl.paddingRightPct : 0);
      if (stackOverflow_ == 0 && !image) stack_[stackTop_].spaceAfterRootPct = rootPct(after);
      if (before > 0) {
        pendingMarginRootPct_ += rootPct(before);
        noteStyleChange();
      }
    }

    // id="" anchors: record the chapter char offset for link/footnote jumps.
    if (const char* id = attrLocal(atts, "id")) {
      sink_.onAnchor(ZipCatalog::hashPath(id), sourceChars_);
    }
    if (strcmp(local, "a") == 0) {
      const char* href = attrLocal(atts, "href");
      if (href != nullptr) {
        const size_t m = scratch_.mark();
        const char* frag = nullptr;
        const char* path = resolveHref(scratch_, chapterDir_, href, &frag);
        if (path != nullptr && addLink(path, frag != nullptr ? frag : "")) {
          currentLink_ = parLinkCount_;
          noteStyleChange();
        }
        scratch_.release(m);
      }
    }

    // Replaced and void elements first: CSS may make them display:block.
    if (strcmp(local, "img") == 0 || strcmp(local, "image") == 0) {
      const char* src = attrLocal(atts, "src");
      if (src == nullptr) src = attrLocal(atts, "href");  // SVG xlink:href
      if (src != nullptr && !stack_[stackTop_].displayNone) {
        if (params_.images == LayoutParams::Images::Show) {
          startImage(src, decl, atts, strcmp(local, "img") == 0);
        } else {
          flushParagraph();
          if (params_.images == LayoutParams::Images::AltText) placeAltText(attrLocal(atts, "alt"));
        }
      }
    } else if (strcmp(local, "hr") == 0) {
      flushParagraph();
      if (decl.displayNone != 1) {
        if (decl.breakBefore == 1) forcePageBreak();
        placeRule(decl);
        if (decl.breakAfter == 1) forcePageBreak();
      }
    } else if (strcmp(local, "br") == 0) {
      if (decl.displayNone != 1 && !stack_[stackTop_].displayNone) {
        place_ = sourceChars_;
        if (pendingMarkerLen_ > 0) insertMarker();  // <li><br/>text: the number stands on the first line
        pendingSpace_ = false;
        appendRaw('\n');
      }
    } else if (block) {
      flushParagraph();
      if (decl.clear > 0) clearFloats(static_cast<uint8_t>(decl.clear));
      if (tracked) breakStart(decl);
      if (tracked) floatStart(local, decl);
      if (tracked) centerStart(decl);
      const bool boxed = tracked && boxSides(local, decl);
      latchParagraph(local, decl);
      if (boxed) boxStart(decl);
    } else {
      noteStyleChange();  // inline element may have changed flags/size
      if (strcmp(local, "ruby") == 0) {
        rubyEnd();
        // The tables are nearly full: the complete lines go to the page.
        if (rubyCount_ + 4 > kMaxRuby || rubyPoolShown_ + 80 > kRubyPoolShown || inlineCount_ + 4 > kMaxInline || genCount_ + 4 > kMaxGen) {
          if (rubyCount_ > 0) flushAndContinue();
        }
        ++rubyDepth_;
        rubyBase_ = kNoRuby;
      } else if (strcmp(local, "rt") == 0 && rubyDepth_ > 0 && !stack_[stackTop_].displayNone) {
        rubyEnd();
        rubyOpen_ = true;
        rubyTextLen_ = 0;
        rubyPlace_ = sourceChars_;
      }
    }
    if (mathCount_ > 0) mathOpen(atts);
    if ((generated_ & kPseudoBefore) != 0 && tracked && !isVoidElement(local)) placeGenerated(kPseudoBefore);
  }

  // --- XOReader: formulas -------------------------------------------------------
  // MathML in one line: a/b, real small letters for x² and the limits of a sum,
  // √(x), marks on letters. Brackets come only where a reader needs them: they go
  // into the text first, and out of it when the part has only one item.
  struct MathLevel {
    uint32_t close = 0, between = 0;  // of <mfenced>
    uint16_t at = 0;                  // where this part starts: its bracket, or its text
    uint8_t part = 0;                 // paraParts_ at that time
    uint8_t kind = 0;
    uint8_t children = 0;
    uint8_t items = 0;
    int8_t shift = 0;    // a small letter: how high, % of the formula's size
    uint8_t scale = 100;  // and how large
    bool bracket = false, upright = false, accent = false, small = false, large = false;
    bool lines = false;  // <mtable>: each row is a line, as in a calculation
  };
  static constexpr uint8_t kMaxMath = 20;
  std::unique_ptr<MathLevel[]> math_;  // from the first formula of a chapter on
  uint8_t mathCount_ = 0, mathOver_ = 0;
  bool mathValue_ = false;  // a value stands before this place: "-" is then a minus, not a sign
  bool mathWant_ = false;   // a space comes before the next text
  bool mathBlock_ = false;  // the formula has its own lines
  bool mathName_ = false;   // the last text was a name of more than one letter
  uint8_t paraParts_ = 0;   // changes when text leaves the paragraph

  // A character that the book does not have: it has no place in the source.
  void mathPut(uint32_t cp) {
    if (stack_[stackTop_].displayNone) return;
    if (pendingMarkerLen_ > 0) insertMarker();
    if (pendingSpace_) appendPendingSpace();
    char bytes[4];
    const uint32_t n = encodeUtf8(cp, bytes);
    if (genCount_ >= kMaxGen || parLen_ + 16 > kParTextCap) flushAndContinue();
    if (parLen_ == 0) genCount_ = 0;
    place_ = sourceChars_;
    keepPlaces_ = true;
    appendCodepoint(cp);
    keepPlaces_ = false;
    if (parLen_ < n) return;
    const auto from = static_cast<uint16_t>(parLen_ - n), to = static_cast<uint16_t>(parLen_);
    if (genCount_ > 0 && gen_[genCount_ - 1].to == from) gen_[genCount_ - 1].to = to;
    else if (genCount_ < kMaxGen) gen_[genCount_++] = {from, to};
  }
  void mathSpace() {
    mathWant_ = false;
    if (stack_[stackTop_].displayNone) return;
    if (pendingSpace_) appendPendingSpace();
    if (parLen_ <= markerEnd_ || parText_[parLen_ - 1] == ' ' || parText_[parLen_ - 1] == '\n') return;
    keepPlaces_ = true;  // more spaces than the source has
    appendRaw(' ');
    keepPlaces_ = false;
    // Behind a generated character it belongs to it: a run counts only forward.
    if (genCount_ > 0 && parLen_ > 0 && gen_[genCount_ - 1].to == parLen_ - 1) gen_[genCount_ - 1].to = static_cast<uint16_t>(parLen_);
  }
  // The bracket that mathPut() wrote for `level` goes out again.
  void mathNoBracket(const MathLevel& level) {
    const uint32_t at = level.at;
    if (level.part != paraParts_ || at >= parLen_ || parText_[at] != '(' || !inGenerated(at) || rubyCount_ > 0 || dirMarkCount_ > 0 ||
        placeStepCount_ + 1 >= kMaxPlaceSteps) {
      mathPut(')');
      return;
    }
    const uint32_t place = placeOf(at + 1);
    --parLen_;
    if (hasJoined_) {
      for (uint32_t b = at; b <= parLen_; ++b) setJoined(b, b < parLen_ && joinedAt(b + 1));
    }
    memmove(parText_ + at, parText_ + at + 1, parLen_ - at);
    uint8_t gens = 0;
    for (uint8_t k = 0; k < genCount_; ++k) {
      Gen g = gen_[k];
      if (g.from > at) --g.from;
      if (g.to > at) --g.to;
      if (g.to > g.from) gen_[gens++] = g;
    }
    genCount_ = gens;
    for (uint16_t k = 0; k < spanCount_; ++k) {
      if (spans_[k].start > at) --spans_[k].start;
    }
    // The steps before the bracket stay. The text behind it gets one here, with its
    // place from before: the bracket was counted as a character.
    uint16_t before = 0, after = 0;
    while (before < placeStepCount_ && placeSteps_[before].at < at) ++before;
    if (at == parLen_) {  // nothing was in the brackets
      if (before > 0) {
        placeStepCount_ = before;
        nextPlace_ = placeOf(at);
      }
      if (digitRunEnd_ > at) digitRunLen_ = 0;
      sourceEnd_ = 0;
      return;
    }
    while (after < placeStepCount_ && placeSteps_[after].at <= at + 1) ++after;
    const uint16_t left = static_cast<uint16_t>(placeStepCount_ - after);
    memmove(placeSteps_ + before + 1, placeSteps_ + after, left * sizeof(PlaceStep));
    placeSteps_[before] = {static_cast<uint16_t>(at), static_cast<uint16_t>(place > paraPlace_ ? place - paraPlace_ : 0)};
    placeStepCount_ = static_cast<uint16_t>(before + 1 + left);
    for (uint16_t k = before + 1; k < placeStepCount_; ++k) --placeSteps_[k].at;
    if (digitRunEnd_ > at) digitRunLen_ = 0;
    sourceEnd_ = 0;
  }

  // The start of any element in a formula, with the style of its parent.
  void mathBefore(const char* local, const char** atts, CssDecl& decl, bool tracked) {
    if (!math_) math_.reset(new (std::nothrow) MathLevel[kMaxMath]);
    if (!math_) return;  // its letters show, as the text of any element
    if (mathCount_ == kMaxMath) {
      if (mathOver_ < 255) ++mathOver_;
      return;
    }
    MathLevel level;
    level.kind = mathText::kindOf(local);
    if (level.kind == mathText::kHidden) decl.displayNone = 1;
    if (mathCount_ == 0) {
      mathValue_ = mathWant_ = mathName_ = mathBlock_ = false;
      decl.hyphens = 0;
      const char* display = attrLocal(atts, "display");
      if (tracked && display != nullptr && strcmp(display, "block") == 0 && decl.displayBlock < 0) {
        decl.displayBlock = 1;
        mathBlock_ = true;
        if (decl.align == TextAlign::Inherit) decl.align = TextAlign::Center;
        decl.textIndentSet = true;
        decl.textIndentPct = 0;
      }
    } else {
      MathLevel& parent = math_[mathCount_ - 1];
      const uint8_t k = parent.children;
      if (k < 255) ++parent.children;
      level.shift = parent.shift;
      level.scale = parent.scale;
      level.small = parent.small;
      if (mathText::hasScripts(parent.kind) && k > 0) {
        level.accent = parent.kind == mathText::kOver && level.kind == mathText::kSign;
        mathWant_ = false;  // it stands at its base
        const bool up = parent.kind == mathText::kSup || parent.kind == mathText::kOver || k > 1;
        if (!level.accent) mathSmall(level, decl, up);
      } else if (parent.kind == mathText::kRoot && k > 0) {
        mathSmall(level, decl, true);
      } else if (parent.kind == mathText::kFrac) {
        if (k > 0) mathPut('/');
        mathValue_ = mathName_ = false;
        level.bracket = level.kind < mathText::kName || level.kind == mathText::kWords;
      } else if (k == 0 && (parent.kind == mathText::kSup || parent.kind == mathText::kSubSup || parent.kind == mathText::kUnder ||
                            parent.kind == mathText::kUnderOver)) {
        level.bracket = level.kind < mathText::kName;
      } else if (parent.kind == mathText::kFenced && k > 0 && parent.between != 0) {
        mathPut(parent.between);
        mathWant_ = !level.small;
        mathValue_ = false;
      } else if (parent.kind == mathText::kTable && k > 0) {
        // The lines of a calculation, or the rows of a matrix.
        if (parent.lines && !stack_[stackTop_].displayNone) {
          place_ = sourceChars_;
          pendingSpace_ = mathWant_ = false;
          appendRaw('\n');
        } else {
          mathPut(';');
          mathWant_ = true;
        }
        mathValue_ = false;
      } else if (parent.kind == mathText::kTableRow && k > 0) {
        mathWant_ = true;
      }
      if (level.bracket) {
        if (mathWant_) mathSpace();
        mathPut('(');
        mathValue_ = false;
      }
    }
    level.at = static_cast<uint16_t>(level.bracket && parLen_ > 0 ? parLen_ - 1 : parLen_);
    level.part = paraParts_;
    math_[mathCount_++] = level;
  }
  static void mathSmall(MathLevel& level, CssDecl& decl, bool up) {
    decl.vertAlign = up ? 1 : 2;
    decl.sizePct = level.scale > 60 ? 75 : 100;
    decl.sizeRootRelative = false;
    const int32_t shift = level.shift + (up ? 33 : -9) * level.scale / 100;
    level.scale = static_cast<uint8_t>(level.scale * decl.sizePct / 100);
    level.shift = static_cast<int8_t>(shift > 90 ? 90 : shift < -60 ? -60 : shift);
    // The first small letters stand as <sup> and <sub> do.
    decl.vertShift = level.small ? static_cast<int16_t>(level.shift * 100 / level.scale) : 0;
    level.small = true;
    level.items = 0;
  }
  // The same start, with the style of the element.
  void mathOpen(const char** atts) {
    if (mathOver_ > 0) return;
    MathLevel& level = math_[mathCount_ - 1];
    switch (level.kind) {
      case mathText::kSqrt:
      case mathText::kRoot:
        if (mathWant_) mathSpace();
        if (level.kind == mathText::kSqrt) mathPut(0x221A);
        mathPut('(');
        mathValue_ = false;
        break;
      case mathText::kFenced: {
        const auto sign = [atts](const char* name, uint32_t other) -> uint32_t {
          const char* v = attrLocal(atts, name);
          if (v == nullptr) return other;
          while (*v == ' ') ++v;
          uint32_t at = 0;
          return *v != '\0' ? decodeUtf8(v, static_cast<uint32_t>(strlen(v)), at) : 0;
        };
        if (mathWant_) mathSpace();
        if (const uint32_t open = sign("open", '(')) mathPut(open);
        level.close = sign("close", ')');
        level.between = sign("separators", ',');
        mathValue_ = false;
        break;
      }
      case mathText::kSpace: mathWant_ = !level.small; break;
      case mathText::kTable: {
        uint32_t at = parLen_ > 0 ? lastLetter(parLen_) : 0;
        level.lines = !level.small && !(parLen_ > 0 && mathText::isOpen(decodeUtf8(parText_, parLen_, at))) && (mathBlock_ || mathCount_ == 2);
        for (uint8_t k = 0; k + 1 < mathCount_; ++k) {
          const uint8_t kind = math_[k].kind;
          if (kind != mathText::kRow && kind != mathText::kMath && !(kind == mathText::kTable && math_[k].lines) && kind != mathText::kTableRow) level.lines = false;
        }
        break;
      }
      case mathText::kName: {
        const char* variant = attrLocal(atts, "mathvariant");
        level.upright = variant != nullptr && strstr(variant, "italic") == nullptr;
        break;
      }
      default: break;
    }
    if (mathCount_ > 1 && math_[mathCount_ - 2].kind == mathText::kRoot && math_[mathCount_ - 2].children == 2) {
      mathPut('1');
      mathPut('/');
    }
  }
  // The end of an element, with its own style.
  void mathClose() {
    if (mathOver_ > 0) return;
    const MathLevel& level = math_[mathCount_ - 1];
    if (level.kind == mathText::kSqrt) mathPut(')');
    if (level.kind == mathText::kFenced && level.close != 0) mathPut(level.close);
  }
  // The same end, with the style of the parent.
  void mathAfter() {
    if (mathOver_ > 0) {
      --mathOver_;
      return;
    }
    const MathLevel level = math_[--mathCount_];
    if (mathCount_ == 0) {
      mathWant_ = false;
      return;
    }
    MathLevel& parent = math_[mathCount_ - 1];
    if (level.kind == mathText::kHidden || level.kind == mathText::kSpace) return;
    const uint8_t items = level.kind == mathText::kRow || level.kind >= mathText::kName ? level.items : mathText::hasScripts(level.kind) ? 1 : 2;
    if (level.bracket) {
      uint32_t at = level.at + 1u;
      const bool here = level.part == paraParts_ && at < parLen_;
      const uint32_t first = here ? decodeUtf8(parText_, parLen_, at) : 0;
      uint32_t last = here ? lastLetter(parLen_) : 0;
      if (here) last = decodeUtf8(parText_, parLen_, last);
      // "argmin" with a limit is one name.
      const bool name = here && (parent.kind == mathText::kUnder || parent.kind == mathText::kUnderOver) && memchr(parText_ + level.at, ' ', parLen_ - level.at) == nullptr;
      if (items <= 1 || name || last == '|' || last == 0x2016 || (parent.kind != mathText::kFrac && mathText::isOpen(first) && mathText::isClose(last))) mathNoBracket(level);
      else mathPut(')');
    }
    const uint8_t k = parent.children;
    if (parent.kind == mathText::kRoot && k == 1) mathPut(')');
    if (k == 1 && level.large) parent.large = true;
    parent.items = static_cast<uint8_t>(parent.items + items > 9 ? 9 : parent.items + items);
    if (mathText::hasScripts(level.kind) && level.large) {
      mathWant_ = !level.small;
      mathValue_ = false;
    } else if (level.kind != mathText::kRow && level.kind < mathText::kName) {
      mathValue_ = true;
      mathName_ = level.kind == mathText::kFrac && !level.small;  // "1/2 x"
    }
  }
  // Text in a formula. False: nothing is left for onText().
  bool mathTextIn(const char*& text, int& len, uint32_t& place) {
    const auto white = [](char c) { return c == ' ' || c == '\n' || c == '\t' || c == '\r'; };
    MathLevel& level = math_[mathCount_ - 1];
    const bool words = level.kind == mathText::kWords;
    int lead = 0;
    while (lead < len && white(text[lead])) ++lead;
    if (lead == len) {
      if (words) mathWant_ = !level.small;
      return false;
    }
    if (mathOver_ > 0 || level.kind < mathText::kName) return true;
    if (words && lead > 0) mathWant_ = !level.small;
    place += static_cast<uint32_t>(lead);
    text += lead;
    len -= lead;
    if (!words) {
      while (white(text[len - 1])) --len;
    }
    uint32_t next = 0;
    const uint32_t cp = decodeUtf8(text, static_cast<uint32_t>(len), next);
    const bool single = next == static_cast<uint32_t>(len);
    if (cp >= 0x2061 && cp <= 0x2064 && single) return false;  // "apply function" and others: nothing to see
    const bool goesOn = level.items > 0;  // the second part of the same text
    level.items = words && memchr(text, ' ', static_cast<size_t>(len)) != nullptr ? 2 : level.items > 1 ? level.items : 1;
    if (level.accent && single && !goesOn && mathAccent(cp)) return false;
    if (goesOn) return true;
    ElemState& state = stack_[stackTop_];
    if (level.kind == mathText::kSign) {
      const bool letters = !single && ((cp | 0x20) >= 'a' && (cp | 0x20) <= 'z');
      level.large = mathText::isLarge(cp) || letters;
      if (mathText::isBrace(cp) && single) {
        level.items = 0;
        return false;
      }
      const bool sign = mathText::canBeSign(cp) && !mathValue_;
      const bool between = single && mathText::isBetween(cp) && !sign && !level.small && !level.accent;
      if (between || letters || (mathText::isLarge(cp) && mathValue_ && !level.small) || (mathWant_ && !mathText::isClose(cp) && cp != ',' && cp != '.' && cp != ';')) mathSpace();
      mathWant_ = (between || letters || cp == ',' || cp == ';' || cp == ':') && !level.small;
      mathValue_ = mathText::isClose(cp) || cp == 0x2032 || cp == '\'' || cp == '!';
      mathName_ = false;
      // The hook of an italic f reaches over the sign behind it.
      const bool prime = cp == '\'' || (cp >= 0x2032 && cp <= 0x2034);
      if ((prime || mathText::isOpen(cp) || mathText::isClose(cp) || cp == '|') && parLen_ > markerEnd_ && parText_[parLen_ - 1] == 'f' && !pendingSpace_) {
        pendingMarginRootPct_ += currentSizePct() * 9u / 100u;
        noteStyleChange();
      }
      if (single && prime && level.small && !math_[mathCount_ - 2].small) {
        // f′: this sign is small and high in the font.
        state.flags = static_cast<uint8_t>(state.flags & ~(StyleSuperscript | StyleSubscript));
        state.sizePct = stack_[stackTop_ - 1].sizePct;
        noteStyleChange();
        mathLetter(cp == '\'' && params_.font->covers(0x2032) ? 0x2032 : cp, place);
        return false;
      }
      if (cp != '-' || !single || !params_.font->covers(0x2212)) return true;
      mathLetter(0x2212, place);
      return false;
    }
    const bool name = level.kind == mathText::kName && !single;
    if (mathWant_ || (!level.small && (mathName_ || (name && mathValue_)))) mathSpace();
    mathName_ = name;
    mathValue_ = true;
    if (level.kind == mathText::kName && single && !level.upright && isLetter(cp)) {
      state.flags |= StyleItalic;
      noteStyleChange();
      // The letters of a name follow each other: one span for all.
      if (spanCount_ > 1 && spans_[spanCount_ - 1].start == parLen_) {
        const Span &a = spans_[spanCount_ - 2], &b = spans_[spanCount_ - 1];
        if (a.flags == b.flags && a.sizePct == b.sizePct && a.link == b.link && a.vertShift == b.vertShift && a.letterSpacingPct == b.letterSpacingPct &&
            a.noWrap == b.noWrap && a.lineThrough == b.lineThrough && a.noHyphens == b.noHyphens && a.han == b.han && a.emphasis == b.emphasis && a.combine == b.combine && b.marginBeforeRootPct == 0) {
          --spanCount_;
        }
      }
    }
    bool bold = false, italic = false;
    if (const uint32_t letter = single ? mathText::plainLetter(cp, &bold, &italic) : 0) {
      if (bold) state.flags |= StyleBold;
      if (italic) state.flags |= StyleItalic;
      noteStyleChange();
      mathLetter(letter, place);
      return false;
    }
    return true;
  }
  // Another character than the book has, at the place of that one.
  void mathLetter(uint32_t cp, uint32_t place) {
    if (stack_[stackTop_].displayNone) return;
    if (pendingMarkerLen_ > 0) insertMarker();
    if (pendingSpace_) appendPendingSpace();
    place_ = place;
    appendCodepoint(cp);
  }
  static bool isLetter(uint32_t cp) { return ((cp | 0x20) >= 'a' && (cp | 0x20) <= 'z') || (cp >= 0x391 && cp <= 0x3F5); }
  // The sign over a letter becomes its mark. False: it is a small sign behind it.
  bool mathAccent(uint32_t cp) {
    ElemState& state = stack_[stackTop_];
    if (state.displayNone) return false;
    const MathLevel& over = math_[mathCount_ - 2];
    const uint32_t mark = mathText::accentMark(cp);
    if (mathText::isBrace(cp)) return true;
    if (mark != 0 && over.part == paraParts_ && over.at < parLen_ && !pendingSpace_ && spanCount_ > 0) {
      // The base can have a space before it, which came with its text.
      uint32_t at = over.at + (over.bracket ? 1u : 0u);
      while (at < parLen_ && parText_[at] == ' ') ++at;
      uint32_t next = at;
      const uint32_t base = at < parLen_ ? decodeUtf8(parText_, parLen_, next) : 0;
      if (next == parLen_ && isLetter(base) && (params_.font->covers(mark) || compose(base, mark) != 0)) {
        // It belongs to the letter: the same style, and no border between them.
        while (spanCount_ > 1 && spans_[spanCount_ - 1].start == parLen_) --spanCount_;
        place_ = nextPlace_;
        if (!joinMark(mark)) appendCodepoint(mark);
        return true;
      }
      if (next < parLen_ && isLetter(base) && mathOverPart(at, next, base, mark)) return true;
    }
    // As the small letters of <mover>.
    state.flags = static_cast<uint8_t>((state.flags & ~StyleSubscript) | StyleSuperscript);
    state.sizePct = static_cast<uint16_t>(state.sizePct * 3 / 4);
    noteStyleChange();
    return false;
  }

  // The sign over a part that starts with the letter `base`, at bytes `at` to `next`:
  // on that letter in β₁ and F(x), on the middle one of ATE. False: a word, or a number.
  bool mathOverPart(uint32_t at, uint32_t next, uint32_t base, uint32_t mark) {
    uint16_t k = 0;
    while (k + 1 < spanCount_ && spans_[k + 1].start <= at) ++k;
    const uint16_t size = spans_[k].sizePct;
    while (k + 1 < spanCount_ && spans_[k + 1].start <= next) ++k;
    if (spans_[k].sizePct >= size && parText_[next] != '(') {
      const uint32_t letters = parLen_ - at;
      if (letters > 4) return false;
      for (uint32_t i = at; i < parLen_; ++i) {
        if (parText_[i] < 'A' || parText_[i] > 'Z') return false;
      }
      next = at + (letters + 1) / 2;
      base = static_cast<uint8_t>(parText_[next - 1]);
    }
    return mathInsert(next, base, mark);
  }
  // Puts `mark` behind the letter `base` that ends at byte `at`, inside the text of the paragraph.
  bool mathInsert(uint32_t at, uint32_t base, uint32_t mark) {
    char bytes[8];
    const uint32_t old = encodeUtf8(base, bytes), letter = compose(base, mark);
    const bool one = letter != 0 && params_.font->covers(letter);
    uint32_t n = encodeUtf8(one ? letter : base, bytes);
    if (!one) n += encodeUtf8(mark, bytes + n);
    const uint32_t from = at - old, more = n - old;
    if (n < old || parLen_ + more + 8 > kParTextCap || placeStepCount_ + 1 >= kMaxPlaceSteps || joinedIn(from, old) > 0 || rubyCount_ > 0 || dirMarkCount_ > 0 || inlineCount_ > 0 ||
        from < markerEnd_) {
      return false;
    }
    const uint32_t place = placeOf(at);  // of the character behind it
    if (hasJoined_) {
      for (uint32_t b = parLen_ + more; b-- > at;) setJoined(b, b >= at + more && joinedAt(b - more));
    }
    memmove(parText_ + at + more, parText_ + at, parLen_ - at);
    memcpy(parText_ + from, bytes, n);
    parLen_ += more;
    for (uint8_t k = 0; k < genCount_; ++k) {
      if (gen_[k].from >= at) gen_[k].from = static_cast<uint16_t>(gen_[k].from + more);
      if (gen_[k].to >= at) gen_[k].to = static_cast<uint16_t>(gen_[k].to + more);
    }
    for (uint16_t k = 0; k < spanCount_; ++k) {
      if (spans_[k].start >= at) spans_[k].start = static_cast<uint16_t>(spans_[k].start + more);
    }
    uint16_t behind = placeStepCount_;
    while (behind > 0 && placeSteps_[behind - 1].at >= at) --behind;
    for (uint16_t k = behind; k < placeStepCount_; ++k) placeSteps_[k].at = static_cast<uint16_t>(placeSteps_[k].at + more);
    if (!one && (behind == placeStepCount_ || placeSteps_[behind].at != at + more)) {
      // The mark counts as a character: the one behind it keeps its own place.
      memmove(placeSteps_ + behind + 1, placeSteps_ + behind, (placeStepCount_ - behind) * sizeof(PlaceStep));
      placeSteps_[behind] = {static_cast<uint16_t>(at + more), static_cast<uint16_t>(place > paraPlace_ ? place - paraPlace_ : 0)};
      ++placeStepCount_;
    }
    digitRunLen_ = 0;
    sourceEnd_ = 0;
    return true;
  }

  // --- XOReader: ruby -----------------------------------------------------------
  // <ruby>base<rt>reading</rt></ruby>: the reading stands above its base, in
  // half the size. A reading that is wider than the base gets space at both
  // sides of it: a filler (an "image" without a file) after the base, and the
  // base moves by half of that. A reading that is too long, or without a base,
  // goes into the text in brackets. The brackets of <rp> are for readers
  // without ruby.
  struct Ruby {
    uint16_t from, to;  // the base, in parText_
    uint16_t text;      // in rubyPool_
    uint8_t len;
    int16_t w, pad;     // of the reading; the space that the base lacks
    uint32_t place;     // of the reading in the source
    bool placed;        // it is on the page
    uint8_t shown;      // its length with joined marks
  };
  static constexpr uint16_t kNoRuby = 0xFFFF;
  static constexpr uint8_t kMaxRuby = 20;
  static constexpr uint16_t kRubyPool = 480;       // with the marks apart
  static constexpr uint16_t kRubyPoolShown = 240;  // with joined marks: the same limit for both spellings
  Ruby ruby_[kMaxRuby];
  char rubyPool_[kRubyPool];
  uint8_t rubyCount_ = 0;
  uint16_t rubyPoolUsed_ = 0, rubyPoolShown_ = 0;
  static constexpr uint8_t kRubyLen = 64;
  char rubyText_[2 * kRubyLen];  // of the open <rt>, with its marks still apart
  uint32_t rubyShown() const {  // its length with joined marks
    char text[sizeof(rubyText_)];
    memcpy(text, rubyText_, rubyTextLen_);
    return joinMarks(text, rubyTextLen_);
  }
  static bool joinsAt(const char* text, int len, int at) {
    auto i = static_cast<uint32_t>(at);
    return joinsBefore(decodeUtf8(text, static_cast<uint32_t>(len), i));
  }
  uint8_t rubyTextLen_ = 0;
  uint8_t rubyDepth_ = 0;
  bool rubyOpen_ = false;    // the text goes to rubyText_
  bool rubyInText_ = false;  // a long reading: the text goes to the paragraph, in brackets
  uint16_t rubyBase_ = kNoRuby;
  uint32_t rubyPlace_ = 0;
  int32_t rubyX16_ = 0;  // where the base of the open one starts on the line
  uint16_t rubySizePx(uint32_t at) const {
    const int32_t px = spanSizePx(spanAt(at)) / 2;
    return static_cast<uint16_t>(px < 8 ? 8 : px);
  }

  // Returns the bytes that it took. Less than `len`: the reading is too long
  // for a place above the base, and the rest goes into the text.
  int rubyTextAdd(const char* text, int len, uint32_t place) {
    for (int i = 0; i < len; ++i) {
      const auto c = static_cast<uint8_t>(text[i]);
      const bool lead = (c & 0xC0) != 0x80;
      const bool space = c == ' ' || c == '\n' || c == '\t' || c == '\r';
      if (space && rubyTextLen_ == 0) {
        ++place;
        continue;
      }
      if (rubyTextLen_ == 0) rubyPlace_ = place;
      if (lead && rubyTextLen_ + 4u > kRubyLen && (rubyTextLen_ + 4u > sizeof(rubyText_) || rubyShown() + 4u > kRubyLen) &&
          !(rubyTextLen_ + 4u <= sizeof(rubyText_) && joinsAt(text, len, i))) {
        rubyOpen_ = false;
        rubyInText_ = true;
        rubyBase_ = kNoRuby;
        rubyBracket('(');
        rubyIntoText(rubyTextLen_);
        return i;
      }
      rubyText_[rubyTextLen_++] = space ? ' ' : text[i];
      if (lead) ++place;
    }
    return len;
  }
  void rubyBracket(char c) {  // it has no place in the source
    if (genCount_ >= kMaxGen) flushAndContinue();
    keepPlaces_ = true;
    appendRaw(c);
    keepPlaces_ = false;
    const auto end = static_cast<uint16_t>(parLen_);
    if (genCount_ < kMaxGen) gen_[genCount_++] = {static_cast<uint16_t>(end - 1), end};
  }
  // Joins the marks in a text of its own, in place; the new length. `steps`:
  // the number of place steps, then the steps, for at most `len` / 2 letters.
  static uint32_t joinMarks(char* text, uint32_t len, uint8_t* steps = nullptr) {
    uint32_t out = 0, before = 0, base = 0, letters = 0;
    if (steps != nullptr) steps[0] = 0;
    for (uint32_t i = 0; i < len;) {
      uint32_t cp = decodeUtf8(text, len, i);
      const uint32_t joined = out > 0 && joinsBefore(cp) ? compose(base, cp) : 0;
      if (joined != 0) {
        out = before;
        cp = joined;
        --letters;
        if (steps != nullptr) {
          uint8_t* last = steps + 1 + (steps[0] - 1) * 2;
          if (steps[0] == 0 || last[0] != letters) {
            last += 2;
            ++steps[0];
            last[0] = static_cast<uint8_t>(letters);
            last[1] = kWideLetter;
          }
          if (last[1] < kWideLetter + 4) ++last[1];
        }
      }
      ++letters;
      char bytes[4];
      const uint32_t n = encodeUtf8(cp, bytes);
      if (out + n > i) return out;  // not possible: a joined letter is not longer than its parts
      memcpy(text + out, bytes, n);
      before = out;
      base = cp;
      out += n;
    }
    return out;
  }
  void rubyIntoText(uint8_t len) {
    for (uint32_t i = 0; i < len;) {
      uint32_t next = i;
      const uint32_t cp = decodeUtf8(rubyText_, len, next);
      place_ = rubyPlace_++;
      if (!joinsBefore(cp) || !joinMark(cp)) {
        for (; i < next; ++i) appendRaw(rubyText_[i]);
      }
      i = next;
    }
  }
  // The reading is complete: `</rt>`, or what ends it without one.
  void rubyEnd() {
    if (rubyInText_) {
      rubyInText_ = false;
      pendingSpace_ = false;
      rubyBracket(')');
      rubyBase_ = kNoRuby;
    }
    if (!rubyOpen_) return;
    rubyOpen_ = false;
    uint8_t n = rubyTextLen_;
    while (n > 0 && rubyText_[n - 1] == ' ') --n;
    const uint16_t base = rubyBase_;
    rubyBase_ = kNoRuby;
    if (n == 0) return;
    char apart[sizeof(rubyText_)];
    memcpy(apart, rubyText_, n);
    const auto shown = static_cast<uint16_t>(joinMarks(rubyText_, n));
    if (base != kNoRuby && base < parLen_ && rubyCount_ < kMaxRuby && rubyPoolUsed_ + n <= kRubyPool && rubyPoolShown_ + shown <= kRubyPoolShown && inlineCount_ < kMaxInline &&
        genCount_ < kMaxGen && !para_.preserved && parLen_ + 8 < kParTextCap && placeStepCount_ < kMaxPlaceSteps) {
      Ruby r{base, static_cast<uint16_t>(parLen_), rubyPoolUsed_, n, 0, 0, rubyPlace_, false, static_cast<uint8_t>(shown)};
      const PageTextRun run{rubyText_, shown, 0, 0, rubySizePx(base), static_cast<uint8_t>(spanAt(base).flags & ~kStyleMono), 0, PageTextRun::kNoPlace, nullptr, 0, false, false, false, 0, false};
      r.w = static_cast<int16_t>(runWidth(run));
      const int32_t lack = r.w - measureRange(base, parLen_);
      if (r.w <= params_.baseSizePx * 6) {
        if (lack > 0) {
          r.pad = static_cast<int16_t>(lack + 2);
          inline_[inlineCount_] = {0, r.pad, 0, 0, 0};
          keepPlaces_ = true;
          const uint32_t from = parLen_;
          appendCodepoint(kInlineBase + inlineCount_);
          keepPlaces_ = false;
          ++inlineCount_;
          gen_[genCount_++] = {static_cast<uint16_t>(from), static_cast<uint16_t>(parLen_)};
        }
        memcpy(rubyPool_ + rubyPoolUsed_, apart, n);  // with its marks: placeRuby counts them
        rubyPoolUsed_ = static_cast<uint16_t>(rubyPoolUsed_ + n);
        rubyPoolShown_ = static_cast<uint16_t>(rubyPoolShown_ + shown);
        ruby_[rubyCount_++] = r;
        return;
      }
    }
    memcpy(rubyText_, apart, n);
    rubyBracket('(');
    rubyIntoText(n);
    rubyBracket(')');
    rubyBase_ = kNoRuby;
  }
  void shiftRuby(uint32_t by) {  // the first bytes of the paragraph's text are gone
    uint8_t n = 0;
    rubyPoolUsed_ = rubyPoolShown_ = 0;
    for (uint8_t k = 0; k < rubyCount_; ++k) {
      if (ruby_[k].to <= by) continue;
      Ruby r = ruby_[k];
      memmove(rubyPool_ + rubyPoolUsed_, rubyPool_ + r.text, r.len);  // they are in sequence
      r.text = rubyPoolUsed_;
      rubyPoolUsed_ = static_cast<uint16_t>(rubyPoolUsed_ + r.len);
      rubyPoolShown_ = static_cast<uint16_t>(rubyPoolShown_ + r.shown);
      r.from = static_cast<uint16_t>(r.from > by ? r.from - by : 0);
      r.to = static_cast<uint16_t>(r.to - by);
      ruby_[n++] = r;
    }
    rubyCount_ = n;
    if (rubyBase_ != kNoRuby) rubyBase_ = static_cast<uint16_t>(rubyBase_ > by ? rubyBase_ - by : 0);
  }
  bool rubyEdge(uint32_t byte) const {
    for (uint8_t k = 0; k < rubyCount_; ++k) {
      if (byte == ruby_[k].from || byte == ruby_[k].to) return true;
    }
    return false;
  }
  // The space above the line that the reading of `r` needs.
  int32_t rubyAbove(const Ruby& r) const {
    const uint16_t small = rubySizePx(r.from), size = spanSizePx(spanAt(r.from));
    return params_.font->ascent(size) * 9 / 10 + params_.font->ascent(small) + 1 - baselineOffset(gridPx_);
  }
  bool placeRuby(Ruby& r, int32_t from16, int32_t to16, int16_t& baselineY) {
    r.placed = true;
    const uint32_t bytes = r.shown * 2u + 1;  // and place steps
    char* text = runCount_ < kMaxRunsPerPage ? static_cast<char*>(pageArena_.alloc(bytes, 1)) : nullptr;
    if (text == nullptr) {  // the page's memory is full
      emitPage(false);
      if (stopParse) return false;
      startPage(r.place);
      baselineY = static_cast<int16_t>(pageY_ + baselineOffset(gridPx_) + rubyAbove(r));
      text = static_cast<char*>(pageArena_.alloc(bytes, 1));
      if (text == nullptr) {
        failed_ = true;
        return false;
      }
    }
    char apart[sizeof(rubyText_)];
    memcpy(apart, rubyPool_ + r.text, r.len);
    uint8_t steps[sizeof(rubyText_) + 1];
    const uint32_t len = joinMarks(apart, r.len, steps);
    memcpy(text, apart, len);
    memcpy(text + len, steps, 1u + steps[0] * 2u);
    const uint16_t size = spanSizePx(spanAt(r.from));
    const uint32_t delta = r.place >= pageFirstChar_ ? r.place - pageFirstChar_ : PageTextRun::kNoPlace;
    runs_[runCount_++] = {text,
                          static_cast<uint16_t>(len),
                          static_cast<int16_t>(round16((from16 + to16) / 2) - r.w / 2),
                          static_cast<int16_t>(baselineY - params_.font->ascent(size) * 9 / 10 - 1),
                          rubySizePx(r.from),
                          static_cast<uint8_t>((spanAt(r.from).flags & (StyleBold | StyleItalic)) | StyleSuperscript),
                          0,
                          static_cast<uint16_t>(delta < PageTextRun::kNoPlace ? delta : PageTextRun::kNoPlace),
                          nullptr, 0, false, false, false, 0, false};
    return true;
  }

  // XOReader: the text of ::before and ::after. It is not in the source.
  static bool isVoidElement(const char* local) {
    return strcmp(local, "img") == 0 || strcmp(local, "image") == 0 || strcmp(local, "hr") == 0 || strcmp(local, "br") == 0;
  }
  void placeGenerated(uint8_t pseudo) {
    if (cssDepth_ == 0 || stack_[stackTop_].displayNone) return;
    const CssDecl decl = cssCascadePseudo(pseudo);
    if (decl.contentSet != 1 || decl.hidden()) return;
    if (pendingMarkerLen_ > 0) insertMarker();
    if (pendingSpace_) appendPendingSpace();
    pushState(decl, false);
    noteStyleChange();
    // It must stay in one piece: gen_ says that it has no place.
    if (parLen_ > 0 && (genCount_ >= kMaxGen || parLen_ + 3 * sizeof(decl.content) > kParTextCap)) flushAndContinue();
    const bool atStart = parLen_ == markerEnd_;
    if (parLen_ == 0) genCount_ = 0;
    const uint32_t from = parLen_;
    place_ = sourceChars_;
    keepPlaces_ = true;
    // display: block: the text has a line of its own.
    const bool ownLine = decl.displayBlock == 1 && decl.content[0] != '\0';
    if (ownLine && pseudo == kPseudoAfter && parLen_ > 0) appendRaw('\n');
    for (const char* p = decl.content; *p != '\0'; ++p) {
      const auto c = static_cast<uint8_t>(*p);
      if (c != CssDecl::kOpenQuote && c != CssDecl::kCloseQuote) appendRaw(*p);
      else if (!stack_[stackTop_].noQuotes) appendCodepoint(c == CssDecl::kOpenQuote ? 0x201C : 0x201D);
    }
    if (ownLine && pseudo == kPseudoBefore) appendRaw('\n');
    keepPlaces_ = false;
    if (atStart) markerEnd_ = parLen_;
    else if (genCount_ < kMaxGen && parLen_ > from) gen_[genCount_++] = {static_cast<uint16_t>(from), static_cast<uint16_t>(parLen_)};
    popState();
    noteStyleChange();
  }
  uint16_t gridPx_ = 0;    // the font size that gives the paragraph's line height
  uint8_t generated_ = 0;  // the pseudo-elements with text in some stylesheet
  // Generated text inside the paragraph, as byte ranges: its runs have no place.
  struct Gen {
    uint16_t from, to;
  };
  static constexpr uint8_t kMaxGen = 28;
  Gen gen_[kMaxGen];
  uint8_t genCount_ = 0;
  bool inGenerated(uint32_t byte) const {
    for (uint8_t k = 0; k < genCount_; ++k) {
      if (byte >= gen_[k].from && byte < gen_[k].to) return true;
    }
    return false;
  }
  bool genEdge(uint32_t byte) const {
    for (uint8_t k = 0; k < genCount_; ++k) {
      if (byte == gen_[k].from || byte == gen_[k].to) return true;
    }
    return false;
  }

  void onEndElement(const char* name) override {
    if (failed_ || stopParse) return;
    const char* local = localName(name);
    if (isSuppressedElement(local)) {
      if (suppress_ > 0) --suppress_;
      if (strcmp(local, "style") == 0 && inStyle_ > 0) {
        --inStyle_;
        if (styleOnHeap_) {
          if (chapterCssOk_) heapStyleSheet();
          styleLen_ = 0;
        } else if (chapterCssOk_ && styleLen_ > 0) {
          chapterBuilder_.addText(styleText_, styleLen_);
          chapterSheet_ = chapterBuilder_.finish();
          styleLen_ = 0;
        }
      }
      return;
    }
    if (strcmp(local, "body") == 0) {
      flushParagraph();
      inBody_ = false;
      mathCount_ = mathOver_ = 0;
      return;
    }
    if (depth_ > 0) --depth_;
    if (!inBody_ || suppress_ > 0) return;
    if (rubyParens_ > 0 && strcmp(local, "rp") == 0) --rubyParens_;
    if (strcmp(local, "rt") == 0 || strcmp(local, "ruby") == 0) rubyEnd();
    if (rubyDepth_ > 0 && strcmp(local, "ruby") == 0) --rubyDepth_;
    const bool block = cssOverflow_ == 0 && cssDepth_ > 0 ? cssBlock_[cssDepth_ - 1] : isBlockElement(local);
    if ((generated_ & kPseudoAfter) != 0 && cssOverflow_ == 0) placeGenerated(kPseudoAfter);
    if (mathCount_ > 0) mathClose();
    if (!block && pendingSpace_) appendPendingSpace();
    const uint16_t spaceAfter = stackOverflow_ == 0 && !block ? stack_[stackTop_].spaceAfterRootPct : 0;
    if (!block) closeDirection();
    popState();
    pendingMarginRootPct_ += spaceAfter;
    // A container's bottom margin (its own paragraph's margin is applied when
    // that paragraph is flushed) carries to the next paragraph with text.
    if (block && cssOverflow_ == 0 && cssDepth_ > 0 && latchOwner_ != cssDepth_) {
      const int32_t bottom = cssBottomPx_[cssDepth_ - 1];
      if (bottom > carryBeforePx_) carryBeforePx_ = bottom;
    }
    const uint8_t closing = cssOverflow_ == 0 ? cssDepth_ : 0;
    const int32_t pullAfter = block && closing > 0 ? cssPullPx_[closing - 1] : 0;
    cssClose();
    if (strcmp(local, "a") == 0 && currentLink_ != 0) {
      currentLink_ = 0;
      noteStyleChange();
    }

    if (block) {
      flushParagraph();
      if (pullAfter > 0 && pullAfter > pullPx_) pullPx_ = pullAfter;
      if (closing > 0) {
        boxEnd(closing);
        floatEnd(closing);
        centerEnd(closing);
        breakEnd(static_cast<uint8_t>(closing - 1));
      }
      // Text following the closed block flows in the parent's style with no
      // extra spacing.
      latchParagraphFromStack();
      listEnd(local);
      tableEnd(local);
    } else {
      if (strcmp(local, "thead") == 0) theadEnd();
      noteStyleChange();
    }
    if (mathCount_ > 0) mathAfter();
  }

  void onText(const char* text, int len) override {
    if (inStyle_ > 0 && chapterCssOk_ && params_.embeddedStyles) {
      for (int i = 0; i < len && styleLen_ + 1 < kStyleTextCap; ++i) styleText_[styleLen_++] = text[i];
      return;
    }
    if (failed_ || stopParse || !inBody_ || suppress_ > 0) return;
    uint32_t place = sourceChars_;
    if (rubyParens_ == 0) sourceChars_ += countChars(text, static_cast<uint32_t>(len));
    if (stack_[stackTop_].displayNone) return;
    if (rubyDepth_ > 0 && rubyParens_ > 0) return;
    if (rubyOpen_) {
      const int used = rubyTextAdd(text, len, place);
      if (used == len) return;
      place += countChars(text, static_cast<uint32_t>(used));
      text += used;
      len -= used;
    }
    if (mathCount_ > 0 && !mathTextIn(text, len, place)) return;
    int counted = 0;
    for (int i = 0; i < len; ++i) {
      const char c = text[i];
      for (; counted < i; ++counted) place += (static_cast<uint8_t>(text[counted]) & 0xC0) != 0x80 ? 1 : 0;
      if ((static_cast<uint8_t>(c) & 0xC0) != 0x80) place_ = rubyParens_ == 0 ? place : sourceChars_;
      // XOReader: U+FEFF (zero-width no-break space) and U+2060 (word joiner)
      // take no space. Fonts rarely have glyphs for them. The same for the
      // variation selectors U+FE00-U+FE0F (many books have U+FE0E after the
      // back arrow of a note), the joiners and direction marks U+200C-U+200F,
      // and U+202A-U+202E and U+2061-U+206F.
      const auto* u = reinterpret_cast<const uint8_t*>(text + i);
      if (i + 2 < len && ((u[0] == 0xEF && u[1] == 0xBB && u[2] == 0xBF) || (u[0] == 0xEF && u[1] == 0xB8 && u[2] <= 0x8F) ||
                          (u[0] == 0xE2 && u[1] == 0x81 && u[2] >= 0xA0 && u[2] <= 0xAF) ||
                          (u[0] == 0xE2 && u[1] == 0x80 && ((u[2] >= 0x8C && u[2] <= 0x8F) || (u[2] >= 0xAA && u[2] <= 0xAE))))) {
        const bool joiner = u[0] == 0xE2 && u[1] == 0x80 && (u[2] == 0x8C || u[2] == 0x8D);
        if (!joiner || pendingSpace_ || !endsIndic()) {
          const uint8_t sign = u[0] == 0xE2 ? directionSign(static_cast<uint32_t>(u[1] & 0x3F) << 6 | (u[2] & 0x3F)) : 0;
          if (sign != 0 && pendingSpace_) appendPendingSpace();  // the space is before the sign
          addDirMark(sign);
          i += 2;
          continue;
        }
      }
      if (indicText::isLead(u[0], i + 1 < len ? u[1] : 0)) hasIndic_ = indicNext_ = true;
      // XOReader: a mark (or a Korean part) that joins the character before it.
      if ((u[0] == 0xCC || u[0] == 0xCD || u[0] == 0xD9 || (u[0] == 0xE1 && i + 2 < len && u[1] >= 0x85 && u[1] <= 0x87) ||
           (u[0] == 0xE3 && i + 2 < len && u[1] == 0x82)) && i + 1 < len) {
        uint32_t next = static_cast<uint32_t>(i);
        const uint32_t mark = decodeUtf8(text, static_cast<uint32_t>(len), next);
        if (joinsBefore(mark) && joinMark(mark)) {
          i = static_cast<int>(next) - 1;
          continue;
        }
      }
      sourceEnd_ = 0;
      // XOReader: a pending list marker goes before the item's first text.
      if (pendingMarkerLen_ > 0 && c != ' ' && c != '\t' && c != '\n' && c != '\r') insertMarker();
      // U+FDFD, the opening sentence of many Arabic books as one character: too wide
      // for a font file. Its words are generated text, as from ::before.
      if (i + 2 < len && u[0] == 0xEF && u[1] == 0xB7 && u[2] == 0xBD && !params_.font->covers(0xFDFD)) {
        appendPendingSpace();
        if (genCount_ >= kMaxGen || parLen_ + 64 > kParTextCap) flushAndContinue();
        hasIndic_ = indicNext_ = true;
        const uint32_t from = parLen_;
        keepPlaces_ = true;
        for (const char* p = "\u0628\u0633\u0645 \u0627\u0644\u0644\u0647 \u0627\u0644\u0631\u062D\u0645\u0646 \u0627\u0644\u0631\u062D\u064A\u0645"; *p != '\0'; ++p) appendRaw(*p);
        keepPlaces_ = false;
        if (genCount_ < kMaxGen && parLen_ > from) gen_[genCount_++] = {static_cast<uint16_t>(from), static_cast<uint16_t>(parLen_)};
        i += 2;
        continue;
      }
      // XOReader: figures. Digits before a fraction slash (U+2044) become
      // numerator figures, digits after it denominator figures; other
      // digits are old-style figures when the CSS asks for them. Each needs
      // the font's figure block (FigureBlock.h); otherwise the digit stays.
      if (c >= '0' && c <= '9') {
        const uint32_t d = static_cast<uint32_t>(c - '0');
        uint32_t cp = c;
        if (fracDenominator_ && !stack_[stackTop_].mono && params_.font->covers(figureBlock::DENOMINATOR + d)) {
          cp = figureBlock::DENOMINATOR + d;
        } else if (stack_[stackTop_].oldstyle && !stack_[stackTop_].mono && params_.font->covers(figureBlock::OLDSTYLE + d)) {
          cp = figureBlock::OLDSTYLE + d;
        }
        appendPendingSpace();
        // An empty run starts here: an old place with the same number, of the
        // paragraph before, once removed the text before a fraction.
        if (fracDenominator_ || digitRunLen_ == 0 || digitRunEnd_ != parLen_ || digitRunLen_ >= sizeof(digitRun_)) {
          digitRunStart_ = parLen_;
          digitRunLen_ = 0;
        }
        if (!fracDenominator_) digitRun_[digitRunLen_++] = static_cast<uint8_t>(d);
        appendCodepoint(cp);
        digitRunEnd_ = parLen_;
        continue;
      }
      if (i + 2 < len && u[0] == 0xE2 && u[1] == 0x81 && u[2] == 0x84) {  // U+2044 fraction slash
        // Rewrite the digits just before it as numerators, when nothing
        // else (no span start) came between them and the slash.
        if (digitRunLen_ > 0 && digitRunEnd_ == parLen_ && !pendingSpace_ &&
            (spanCount_ == 0 || spans_[spanCount_ - 1].start <= digitRunStart_) &&
            params_.font->covers(figureBlock::NUMERATOR + digitRun_[0])) {
          parLen_ = digitRunStart_;
          nextPlace_ -= digitRunLen_;  // the same characters again
          const uint32_t slash = place_;
          place_ = nextPlace_;  // a paragraph that starts with the fraction starts at its first digit
          keepPlaces_ = true;
          for (uint32_t k = 0; k < digitRunLen_; ++k) appendCodepoint(figureBlock::NUMERATOR + digitRun_[k]);
          keepPlaces_ = false;
          place_ = slash;
          fracDenominator_ = true;
        }
        digitRunLen_ = 0;
        appendPendingSpace();
        appendCodepoint(0x2044);
        digitRunEnd_ = parLen_;
        i += 2;
        continue;
      }
      fracDenominator_ = false;
      digitRunLen_ = 0;
      // XOReader: text-transform, then small caps. A letter in small caps
      // maps to its glyph in the font's small-caps block (U+E800 + index,
      // SmallCapsBlock.h); without that block it falls back to the capital.
      // Small caps with text-transform: lowercase are all small caps.
      const uint8_t transform = stack_[stackTop_].transform;
      const bool smallCaps = (currentFlags() & kStyleSmallCaps) != 0 && !stack_[stackTop_].mono;
      if ((smallCaps || transform != 0) && (u[0] & 0x80 || (c >= 'A' && c <= 'z'))) {
        int n = 1;
        uint32_t cp = u[0];
        if (u[0] >= 0xF0 && i + 3 < len) {
          n = 4;
          cp = (u[0] & 0x07u) << 18 | (u[1] & 0x3Fu) << 12 | (u[2] & 0x3Fu) << 6 | (u[3] & 0x3Fu);
        } else if (u[0] >= 0xE0 && i + 2 < len) {
          n = 3;
          cp = (u[0] & 0x0Fu) << 12 | (u[1] & 0x3Fu) << 6 | (u[2] & 0x3Fu);
        } else if (u[0] >= 0xC0 && i + 1 < len) {
          n = 2;
          cp = (u[0] & 0x1Fu) << 6 | (u[1] & 0x3Fu);
        }
        const uint32_t mapped = casedLetter(cp, pendingSpace_ ? 0 : parLen_);
        if (mapped != cp) {
          appendPendingSpace();
          appendCodepoint(mapped);
          sourceLetter_ = cp;
          sourceEnd_ = parLen_;
          i += n - 1;
          continue;
        }
      }
      if ((c == ' ' || c == '\t' || c == '\n') && appendPreserved(c)) continue;
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
        // Collapse runs; drop leading white space and white space after a <br>.
        if (!pendingSpace_) spacePlace_ = place_;
        pendingSpace_ = parLen_ > 0 && parText_[parLen_ - 1] != '\n' && (parText_[parLen_ - 1] != ' ' || preservedLen_ > 0);
      } else {
        appendPendingSpace();
        appendRaw(c);
      }
    }
  }

  // --- Completion ----------------------------------------------------------

  bool finish() {
    if (failed_) return false;
    flushParagraph();
    // No next page: a heading at the end stays here. Only spaces (&nbsp;) get no page of their own.
    if (runCount_ > 0 || imageCount_ > 0) emitPage(pageCount_ > 0 && noInk());
    return !failed_;
  }

  uint32_t pageCount() const { return pageCount_; }
  uint32_t totalChars() const { return sourceChars_; }
  bool outOfMemory() const { return failed_; }

 private:
  // Chinese characters: the forms of which language? The mark in the book says it,
  // else the kana of the paragraph, else the language of the book.
  enum Han : uint8_t { kHanUnset = 0, kHanChinese, kHanJapanese };
  static uint8_t hanOf(const char* language) {
    if (language == nullptr || language[0] == 0 || language[1] == 0 || (language[2] != 0 && language[2] != '-' && language[2] != '_')) return kHanUnset;
    const char a = static_cast<char>(language[0] | 0x20), b = static_cast<char>(language[1] | 0x20);
    return a == 'j' && b == 'a' ? kHanJapanese : a == 'z' && b == 'h' ? kHanChinese : kHanUnset;
  }
  struct Span {
    uint16_t start;
    uint8_t flags;
    uint8_t emphasis;              // XOReader: text-emphasis (text/Emphasis.h), beside the flags: no more memory
    uint16_t sizePct;
    uint16_t marginBeforeRootPct;
    uint8_t link;  // 0 = none, else 1-based index into parLinks_
    int8_t letterSpacingPct = 0;   // XOReader: % of em after each character
    bool noWrap : 1;               // XOReader: white-space: nowrap
    bool lineThrough : 1;
    bool noHyphens : 1;            // XOReader: hyphens: none
    uint8_t han : 2;               // XOReader: the language of Chinese characters
    // XOReader: text-combine-upright. kCombine and more: what the CSS says. When the
    // paragraph is complete: so many letters in the space of one, or 0.
    uint8_t combine : 3;
    int8_t vertShift = 0;          // XOReader: vertical-align as a length, % of em upwards; 0: as sup and sub
  };

  // The marks beside the letters of a span: their shape and side are clear now.
  uint8_t marksOf(const Span& s) const {
    uint8_t shape = s.emphasis & emphasis::kShape;
    if (shape == 0) return 0;
    if (shape == emphasis::kByDirection) shape = emphasis::kCircle;
    if (vertical_ && (s.emphasis & emphasis::kShape) == emphasis::kByDirection) shape = emphasis::kSesame;
    const bool under = vertical_ ? false : (s.emphasis & emphasis::kSideSet) != 0 ? (s.emphasis & emphasis::kUnder) != 0 : s.han == kHanChinese;
    return static_cast<uint8_t>(shape | (s.emphasis & emphasis::kOpen) | (under ? emphasis::kUnder : 0));
  }
  bool inRuby(uint32_t byte) const {
    for (uint8_t k = 0; k < rubyCount_; ++k) {
      if (byte >= ruby_[k].from && byte < ruby_[k].to) return true;
    }
    return false;
  }

  struct LineRec {
    uint16_t start;
    uint16_t end;
    int16_t naturalWidth;  // includes the hyphen when kLineHyphen is set
    int16_t above, below;  // XOReader: more height for images in the line
    int16_t left, right;   // XOReader: beside a float
    uint16_t spaceCount;   // adjustable spaces (Latin justification)
    uint16_t cjkGaps;      // CJ boundaries (inter-character justification)
    uint16_t hangulGaps;   // Hangul boundaries — stretch only on space-less lines
    uint8_t flags;
  };

  struct ElemState {
    uint16_t sizePct;
    uint8_t flags;
    TextAlign align;
    int16_t textIndentPct;
    bool displayNone;
    int16_t insetPx;  // XOReader: left margin + padding of the enclosing blocks
    int16_t rightInsetPx;  // XOReader: right margin + padding of the enclosing blocks
    uint8_t transform;  // XOReader: text-transform, 0 none, 1 uppercase, 2 lowercase
    bool oldstyle;      // XOReader: font-variant-numeric: oldstyle-nums
    uint8_t listStyle;  // XOReader: list-style-type (CssDecl::listStyle values)
    int8_t letterSpacingPct;   // XOReader: letter-spacing in % of em (inherited)
    int8_t vertShift;          // XOReader: as in Span
    uint8_t combine;           // XOReader: CssDecl::combine (inherited)
    uint8_t emphasis;          // XOReader: text-emphasis (inherited)
    bool noHyphens;            // XOReader: hyphens: none (inherited)
    bool noQuotes;             // XOReader: quotes: none (inherited)
    bool mono;                 // XOReader: font-family: monospace, when the font has such letters (inherited)
    uint16_t lineHeightPct;    // XOReader: CSS line-height in % of the font size; 0 = normal (inherited)
    uint8_t whiteSpace;        // XOReader: CssDecl::whiteSpace (inherited)
    bool lineThrough : 1;
    bool listInside : 1;       // XOReader: list-style-position: inside (inherited)
    uint8_t han : 2;           // XOReader: Han (inherited)
    uint8_t orphans;           // XOReader: 0: LayoutParams (inherited)
    uint8_t widows;
    uint16_t spaceAfterRootPct;  // XOReader: right margin and padding of a span, % of the base size
    uint8_t dir : 4;           // XOReader: Direction (inherited)
    uint8_t dirMarks : 4;      // XOReader: this inline element ends with 1: PDI, 2: PDF and PDI
  };
  // What dir="" and `direction` say. Unset: the text decides.
  enum Direction : uint8_t { kDirUnset = 0, kDirLtr, kDirRtl, kDirAuto };

  struct ParaStyle {
    uint16_t sizePct;
    uint8_t baseFlags;
    TextAlign align;
    int16_t indentPx;
    int16_t rightIndentPx;  // XOReader
    int16_t hangPx;         // XOReader: list marker width; the first line starts this far left
    int16_t textIndentPct;
    uint16_t spaceBeforePct;
    uint16_t spaceAfterPct;
    uint16_t lineHeightPct = 0;  // XOReader: CSS line-height of the paragraph; 0 = normal
    uint8_t dir = 0;             // XOReader: Direction
    uint8_t gapPct = 0;          // XOReader: LayoutParams::paragraphGapPct, or 0
    uint8_t orphans = 0;         // XOReader: least lines at a page end and at a page top; 0: LayoutParams
    uint8_t widows = 0;
    bool preserved = false;      // XOReader: white-space: pre or pre-wrap: no justification, no hyphens
    // XOReader: drop cap (::first-letter with float: left).
    uint16_t dropCapPct = 0;   // its font size in % of the paragraph size; 0 = none
    uint32_t dropCapCp = 0;    // the letter, taken out of the paragraph text
    uint32_t dropCapBefore = 0;  // the opening quote before it, as ::first-letter takes both
    int16_t dropCapW = 0;      // the indent of the lines beside it
    uint8_t dropCapLines = 0;  // it stands on the last of so many lines
    uint8_t dropCapBeside = 0;  // how many lines have its indent: one more for the tail of a Q or J
    uint16_t dropCapPx = 0;
  };

  // --- style stack ----------------------------------------------------------

  static uint16_t sizePctFor(const ElemState& parent, const CssDecl& decl) {
    if (decl.sizePct == 0) return parent.sizePct;
    const uint32_t scaled = decl.sizeRootRelative ? decl.sizePct : static_cast<uint32_t>(parent.sizePct) * decl.sizePct / 100;
    return static_cast<uint16_t>(scaled < 30 ? 30 : (scaled > 250 ? 250 : scaled));
  }

  bool narrowBlock_ = false;  // for the next pushState: a block of text that takes a width
  void pushState(const CssDecl& decl, bool block) {
    const ElemState& parent = stack_[stackTop_];
    ElemState next = parent;
    next.sizePct = sizePctFor(parent, decl);
    if (decl.weightBold == 1) next.flags |= StyleBold;
    if (decl.weightBold == 0) next.flags &= static_cast<uint8_t>(~StyleBold);
    next.spaceAfterRootPct = 0;
    next.dirMarks = 0;
    if (decl.direction >= 0) next.dir = decl.direction == 1 ? kDirRtl : kDirLtr;
    if (decl.styleItalic == 1) next.flags |= StyleItalic;
    if (decl.styleItalic == 0) next.flags &= static_cast<uint8_t>(~StyleItalic);
    if (decl.underline == 1) next.flags |= StyleUnderline;
    if (decl.underline == 0) next.flags &= static_cast<uint8_t>(~StyleUnderline);
    if (decl.visibility == 1) next.flags |= kStyleInvisible;
    if (decl.visibility == 0) next.flags &= static_cast<uint8_t>(~kStyleInvisible);
    if (decl.vertAlign >= 0 && decl.vertAlign <= 2) {
      next.flags &= static_cast<uint8_t>(~(StyleSuperscript | StyleSubscript));
      if (decl.vertAlign == 1) next.flags |= StyleSuperscript;
      if (decl.vertAlign == 2) next.flags |= StyleSubscript;
      // A length: as sup or sub, at its own height.
      const int32_t shift = decl.vertShift;
      if (shift != 0) next.flags |= shift > 0 ? StyleSuperscript : StyleSubscript;
      next.vertShift = static_cast<int8_t>(shift > 100 ? 100 : shift < -100 ? -100 : shift);
    }
    if (decl.hyphens >= 0) next.noHyphens = decl.hyphens == 0;
    if (decl.combine >= 0) next.combine = static_cast<uint8_t>(decl.combine);
    if (decl.emphasis >= 0) next.emphasis = static_cast<uint8_t>((next.emphasis & (emphasis::kUnder | emphasis::kSideSet)) | decl.emphasis);
    if (decl.emphasisUnder >= 0) next.emphasis = static_cast<uint8_t>((next.emphasis & ~emphasis::kUnder) | emphasis::kSideSet | (decl.emphasisUnder == 1 ? emphasis::kUnder : 0));
    if (decl.quotes >= 0) next.noQuotes = decl.quotes == 0;
    if (decl.mono >= 0) next.mono = decl.mono == 1 && hasMono_;
    if (decl.align != TextAlign::Inherit) next.align = decl.align;
    if (decl.textIndentSet) next.textIndentPct = decl.textIndentPct;
    if (decl.letterSpacingPct != CssDecl::kUnset) next.letterSpacingPct = static_cast<int8_t>(decl.letterSpacingPct);
    if (decl.lineThrough >= 0) next.lineThrough = decl.lineThrough == 1;
    if (decl.listInside >= 0) next.listInside = decl.listInside == 1;
    if (decl.orphans > 0) next.orphans = static_cast<uint8_t>(decl.orphans);
    if (decl.widows > 0) next.widows = static_cast<uint8_t>(decl.widows);
    if (decl.whiteSpace >= 0) next.whiteSpace = static_cast<uint8_t>(decl.whiteSpace);
    if (decl.lineHeightPct >= 0) next.lineHeightPct = static_cast<uint16_t>(decl.lineHeightPct);
    if (decl.displayNone == 1) next.displayNone = true;
    if (decl.smallCaps > 0) next.flags |= kStyleSmallCaps;
    if (decl.smallCaps == 2) next.flags |= kStyleAllSmallCaps;
    if (decl.smallCaps == 0 || decl.smallCaps == 1) next.flags &= static_cast<uint8_t>(~kStyleAllSmallCaps);
    if (decl.smallCaps == 0) next.flags &= static_cast<uint8_t>(~kStyleSmallCaps);
    if (decl.textTransform >= 0) next.transform = static_cast<uint8_t>(decl.textTransform);
    if (decl.oldstyleNums >= 0) next.oldstyle = decl.oldstyleNums == 1 && params_.oldstyleFigures;
    if (!params_.smallCaps && (next.flags & kStyleSmallCaps) != 0) {
      // The letters as in the book's text: all small caps can come with
      // text-transform: lowercase (SE's compatible build).
      next.flags &= static_cast<uint8_t>(~(kStyleSmallCaps | kStyleAllSmallCaps));
      if (next.transform == 2) next.transform = 0;
    }
    if (decl.listStyle >= 0) next.listStyle = static_cast<uint8_t>(decl.listStyle);
    if (block) {
      const int32_t inset = static_cast<int32_t>(sizePxForPct(next.sizePct)) *
                            ((decl.marginLeftPct > 0 ? decl.marginLeftPct : 0) +
                             (decl.paddingLeftPct > 0 ? decl.paddingLeftPct : 0) -
                             (decl.marginLeftNegPct > 0 ? decl.marginLeftNegPct : 0)) /
                            100;
      int32_t total = parent.insetPx + inset;
      // XOReader: a negative margin may start left of the text, but not
      // past the page edge.
      if (total < -sheet_.marginLeft) total = -sheet_.marginLeft;
      // The limit is for deep nesting, not for a column (a float, a table cell).
      const int32_t mostLeft = parent.insetPx > sheet_.pageWidth / 2 ? parent.insetPx : sheet_.pageWidth / 2;
      next.insetPx = static_cast<int16_t>(total > mostLeft ? mostLeft : total);
      // XOReader: right inset, and centered blocks (a % width or max-width
      // with auto side margins, as SE's dedication and epigraph pages).
      const int32_t rightInset = static_cast<int32_t>(sizePxForPct(next.sizePct)) *
                                 ((decl.marginRightPct > 0 && decl.marginRightAuto != 1 ? decl.marginRightPct : 0) +
                                  (decl.paddingRightPct > 0 ? decl.paddingRightPct : 0)) /
                                 100;
      int32_t right = parent.rightInsetPx + rightInset;
      int32_t left = next.insetPx;
      const int32_t content = sheet_.pageWidth - sheet_.marginLeft - sheet_.marginRight;
      const int8_t widthPct = decl.maxWidthPct > 0 ? decl.maxWidthPct : decl.widthPct;
      // A width or max-width as a length, for blocks of text. A narrower one
      // than the text needs is for something else (a line, an ornament).
      if (narrowBlock_) {
        const int32_t em = sizePxForPct(next.sizePct);
        const int32_t avail = content - left - right;
        int32_t w = decl.widthEm > 0 ? em * decl.widthEm / 100 : avail;
        if (decl.maxWidthEm > 0 && em * decl.maxWidthEm / 100 < w) w = em * decl.maxWidthEm / 100;
        if (w < avail && w >= params_.baseSizePx * 8 && w >= content / 4) {
          const bool autoL = decl.marginLeftAuto == 1, autoR = decl.marginRightAuto == 1;
          const int32_t free = avail - w, l = autoL && autoR ? free / 2 : autoL ? free : 0;
          left += l;
          right += free - l;
        }
      }
      if (decl.marginLeftAuto == 1 && decl.marginRightAuto == 1 && widthPct > 0 && widthPct < 100) {
        const int32_t avail = content - parent.insetPx - parent.rightInsetPx;
        const int32_t extra = avail * (100 - widthPct) / 200;
        left = parent.insetPx + extra;
        right = parent.rightInsetPx + extra;
      }
      // The text keeps a width of 8 em: margins of a wide screen cut the
      // words on a small one. Both sides get smaller in the same way. In a
      // table cell, the text keeps the width of the column's longest word.
      const int32_t parentSum = parent.insetPx + parent.rightInsetPx;
      int32_t least = params_.baseSizePx * 8;
      if (least < content / 4) least = content / 4;
      if (inTableRows() && tableDepth_ <= kMaxTables) {
        const TableState& t = tables_[tableDepth_ - 1];
        const int32_t em = sizePxForPct(next.sizePct);
        // A little more: the letters come from the nearest font file.
        const int32_t word = t.cell < t.cols ? minContentPx(*tableInfo_[tableDepth_ - 1], t.cell, em) + em / 4 : 0;
        least = word < content - parentSum ? word : content - parentSum;
      }
      if (least > content) least = content;
      const int32_t most = parentSum > content - least ? parentSum : content - least;
      if (left + right > most) {
        const int32_t ownLeft = left - parent.insetPx, ownRight = right - parent.rightInsetPx;
        if (ownLeft < 0 || ownRight < 0 || ownLeft + ownRight == 0) {
          right = most - left > 0 ? most - left : 0;
        } else {
          left = parent.insetPx + (most - parentSum) * ownLeft / (ownLeft + ownRight);
          right = most - left;
        }
      }
      next.insetPx = static_cast<int16_t>(left);
      next.rightInsetPx = static_cast<int16_t>(right);
    }
    // XOReader: a % text-indent is a share of the text width: store it in
    // % of the element's em, as the rest of the engine expects.
    if (decl.textIndentSet && decl.textIndentWidth == 1) {
      const int32_t width = sheet_.pageWidth - sheet_.marginLeft - sheet_.marginRight - next.insetPx -
                            next.rightInsetPx;
      const int32_t em = sizePxForPct(next.sizePct);
      const int32_t emPct = em > 0 ? width * decl.textIndentPct / em : 0;
      next.textIndentPct = static_cast<int16_t>(emPct > 1000 ? 1000 : (emPct < -1000 ? -1000 : emPct));
    }
    if (stackTop_ + 1 < kMaxElemDepth) {
      stack_[++stackTop_] = next;
    } else {
      ++stackOverflow_;  // deeper levels inherit the top unchanged
    }
  }

  void popState() {
    if (stackOverflow_ > 0) {
      --stackOverflow_;
      return;
    }
    if (stackTop_ > 0) --stackTop_;
  }

  // XOReader: letter-spacing of a span in 1/16 px, quantized to 1/4 px as
  // the page cache stores it (PageTextRun::letterSpacingQ), so layout and
  // drawing agree.
  int32_t letterSpacingQ(const Span& span) const {
    const int32_t q = static_cast<int32_t>(spanSizePx(span)) * 4 * span.letterSpacingPct / 100 + trackingQ(span);
    return q > 127 ? 127 : q < -127 ? -127 : q;
  }
  // The reader's setting, to the nearest 1/4 px.
  int32_t trackingQ(const Span& span) const {
    const int32_t v = static_cast<int32_t>(spanSizePx(span)) * 4 * params_.trackingPct;
    return (v + (v < 0 ? -50 : 50)) / 100;
  }
  int32_t letterSpacing16(const Span& span) const { return letterSpacingQ(span) * 4; }

  uint8_t currentFlags() const { return stack_[stackTop_].flags; }
  // Of a span: small capitals are letters of their own there, so their bits
  // are free (kStyleMono is one of them).
  uint8_t spanFlags() const {
    const ElemState& s = stack_[stackTop_];
    return static_cast<uint8_t>((s.flags & ~(kStyleSmallCaps | kStyleAllSmallCaps)) | (s.mono ? kStyleMono : 0));
  }
  static constexpr uint8_t kCombine = 5;  // all; 6: two digits, 7: up to four digits
  uint8_t spanCombine() const {
    const uint8_t c = vertical_ ? stack_[stackTop_].combine : 0;
    return static_cast<uint8_t>(c == 0 ? 0 : c == 1 ? kCombine : c == 2 ? 6 : 7);
  }
  // How many letters a span of text-combine-upright has: more than four stay a line of their own.
  void countCombined() {
    for (uint16_t k = 0; vertical_ && k < spanCount_; ++k) {
      Span& s = spans_[k];
      if (s.combine < kCombine) continue;
      const uint32_t to = k + 1 < spanCount_ ? spans_[k + 1].start : parLen_;
      uint32_t letters = 0;
      bool digits = true;
      for (uint32_t i = s.start; i < to && letters < 6; ++letters) {
        const uint32_t cp = decodeUtf8(parText_, to, i);
        digits = digits && cp >= '0' && cp <= '9';
        if (cp <= ' ' || inlineFor(cp) != nullptr || cp >= kShapedBase || vertical::wayOf(cp) == vertical::kStands) letters = 6;
      }
      const uint32_t most = s.combine == 6 ? 2 : 3;  // no font file is small enough for four
      s.combine = letters <= most && (s.combine == kCombine || digits) ? static_cast<uint8_t>(letters) : 0;
    }
  }
  // For the space between letters: combined ones are like one Chinese character.
  static uint32_t asLetter(uint32_t cp, const Span& span) { return span.combine != 0 ? 0x4E00 : cp; }
  bool hasMono_ = false;  // the font has monospace letters
  // For the font: the bit of a subscript says there that Chinese characters are Japanese.
  static uint8_t fontFlags(const Span& s) {
    return static_cast<uint8_t>((s.flags & ~StyleSubscript) | (s.han == kHanJapanese ? kStyleJapanese : 0));
  }
  // The spans without a mark get the language of the paragraph.
  void resolveHan() {
    bool han = false, kana = false;
    for (uint32_t i = 0; i < parLen_ && !kana; ++i) {
      if (static_cast<uint8_t>(parText_[i]) < 0xE2) continue;
      uint32_t at = i;
      const uint32_t cp = decodeAt(at);
      han = han || letterKinds::isHan(cp);
      kana = letterKinds::isKana(cp);
    }
    if (!han && !kana) return;
    const uint8_t here = kana ? static_cast<uint8_t>(kHanJapanese) : hanOf(params_.language);
    countCombined();
    for (uint16_t k = 0; k < spanCount_; ++k) {
      if (spans_[k].han == kHanUnset) spans_[k].han = here;
    }
  }
  uint16_t currentSizePct() const { return stack_[stackTop_].sizePct; }

  uint16_t currentPendingMarginRootPct() const {
    return pendingMarginRootPct_ > 65535u ? 65535u : static_cast<uint16_t>(pendingMarginRootPct_);
  }

  // --- paragraph accumulation ------------------------------------------------

  void noteStyleChange() {
    if (spanCount_ == 0) return;  // paragraph text not started yet
    const uint8_t flags = spanFlags();
    const uint16_t sizePct = currentSizePct();
    const uint16_t marginBeforeRootPct = currentPendingMarginRootPct();
    Span& last = spans_[spanCount_ - 1];
    const int8_t spacing = stack_[stackTop_].letterSpacingPct;
    const int8_t vertShift = stack_[stackTop_].vertShift;
    const bool noHyphens = stack_[stackTop_].noHyphens || stack_[stackTop_].mono;
    const bool noWrap = stack_[stackTop_].whiteSpace == kNoWrap;
    const bool lineThrough = stack_[stackTop_].lineThrough;
    const uint8_t han = stack_[stackTop_].han, marks = stack_[stackTop_].emphasis, combine = spanCombine();
    if (last.flags == flags && last.sizePct == sizePct && last.link == currentLink_ &&
        last.letterSpacingPct == spacing && last.noWrap == noWrap && last.lineThrough == lineThrough &&
        last.vertShift == vertShift && last.noHyphens == noHyphens && last.han == han && last.emphasis == marks && last.combine == combine &&
        marginBeforeRootPct == 0) {
      return;
    }
    if (last.start == parLen_) {
      last.flags = flags;
      last.sizePct = sizePct;
      last.letterSpacingPct = spacing;
      last.noWrap = noWrap;
      last.lineThrough = lineThrough;
      last.vertShift = vertShift;
      last.noHyphens = noHyphens;
      last.han = han;
      last.combine = combine;
      last.emphasis = marks;
      last.link = currentLink_;
      last.marginBeforeRootPct = static_cast<uint16_t>(
          last.marginBeforeRootPct + marginBeforeRootPct > 65535u
              ? 65535u
              : last.marginBeforeRootPct + marginBeforeRootPct);
      pendingMarginRootPct_ = 0;
    } else {
      if (spanCount_ == kMaxSpans) {
        flushAndContinue();
        if (spanCount_ == 0 || spanCount_ == kMaxSpans) return;  // the next text starts with this style
      }
      spans_[spanCount_++] = {static_cast<uint16_t>(parLen_), flags, marks, sizePct,
                              marginBeforeRootPct, currentLink_, spacing, noWrap, lineThrough, noHyphens, han, combine, vertShift};
      pendingMarginRootPct_ = 0;
    }
  }

  // --- XOReader: source positions of the paragraph's text (Page::charStart)
  // The text mostly has one character for one of the source. A step says
  // where that starts again: after collapsed white space, a <br>, a marker.
  struct PlaceStep {
    uint16_t at;   // byte in parText_
    uint16_t add;  // its source position, from paraPlace_
  };
  static constexpr uint16_t kMaxPlaceSteps = 128;
  static constexpr uint8_t kMaxRunSteps = 40;
  static constexpr uint8_t kMarkerSteps = 12;  // room for a list number: 40 filled the pages of a long index too early
  static constexpr uint8_t kWideLetter = 250;  // + 1 to 4, a place step: a letter joined with its marks
  static constexpr uint8_t kOneLetter = 255;   // a place step: a ligature that is one character of the book
  PlaceStep placeSteps_[kMaxPlaceSteps];
  uint16_t placeStepCount_ = 0;
  uint32_t paraPlace_ = 0;
  uint32_t sourceChars_ = 0;  // characters of the body until now
  uint32_t place_ = 0;        // of the character that onText handles
  uint32_t spacePlace_ = 0;   // of the pending space
  uint32_t nextPlace_ = 0;    // of the next character, when it follows the last one
  uint32_t placedEnd_ = 0;    // after the last text or image placed on a page
  bool keepPlaces_ = false;   // appended text that is not in the source
  uint8_t rubyParens_ = 0;    // in <rp>: shown, but no source position

  // XOReader: text-transform: capitalize: the next letter starts a word.
  bool endsIndic() const {
    if (!hasIndic_ || parLen_ < 3) return false;
    uint32_t at = lastLetter(parLen_);
    const uint32_t cp = decodeUtf8(parText_, parLen_, at);
    return indicText::scriptOf(cp) >= 0 || indicText::isShared(cp);
  }
  // The letter after text-transform and small caps; `end`: of the text before it.
  uint32_t casedLetter(uint32_t cp, uint32_t end) const {
    const uint8_t transform = stack_[stackTop_].transform;
    const uint32_t cased = transform == 1 || (transform == 3 && wordStartsAt(end)) ? caseMap::toUpper(cp)
                           : transform == 2 ? caseMap::toLower(cp)
                                            : cp;
    return (currentFlags() & kStyleSmallCaps) != 0 && !stack_[stackTop_].mono ? smallCapFor(cased, (currentFlags() & kStyleAllSmallCaps) != 0) : cased;
  }
  bool wordStartsAt(uint32_t end) const {
    if (end == 0) return true;
    uint32_t at = end - 1;
    while (at > 0 && (static_cast<uint8_t>(parText_[at]) & 0xC0) == 0x80) --at;
    const uint32_t cp = decodeUtf8(parText_, parLen_, at);
    if (cp < 0x80) return !((cp >= '0' && cp <= '9') || (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') || cp == '\'');
    return cp == 0xA0 || (cp >= 0x2000 && cp <= 0x201F && cp != 0x2019);  // spaces, dashes and opening quotes
  }

  void appendPendingSpace() {
    if (!pendingSpace_) return;
    const uint32_t place = place_;
    place_ = spacePlace_;
    appendRaw(' ');
    place_ = place;
    pendingSpace_ = false;
  }

  void notePlace() {  // before a character goes to parText_[parLen_]
    if (parLen_ == 0) {
      placeStepCount_ = 0;
      hasIndic_ = indicNext_;  // also when this is the only character
      indicNext_ = false;
      if (indic_ != nullptr) indic_->count = 0;
      clearJoined(0);
      paraPlace_ = nextPlace_ = place_;
      placeSteps_[placeStepCount_++] = {0, 0};
    } else if (!keepPlaces_ && place_ != nextPlace_) {
      const uint32_t add = place_ >= paraPlace_ ? place_ - paraPlace_ : 0;
      if (placeStepCount_ == kMaxPlaceSteps) --placeStepCount_;  // not exact there, right again after it
      placeSteps_[placeStepCount_++] = {static_cast<uint16_t>(parLen_), static_cast<uint16_t>(add < 0xFFFF ? add : 0xFFFF)};
      nextPlace_ = place_;
    }
    ++nextPlace_;
  }

  uint32_t placeOf(uint32_t byte) const {
    if (placeStepCount_ == 0) return sourceChars_;
    uint16_t k = placeStepCount_ - 1;
    while (k > 0 && placeSteps_[k].at > byte) --k;
    return paraPlace_ + placeSteps_[k].add + sourceCount(placeSteps_[k].at, byte - placeSteps_[k].at);
  }

  // A joined letter stands for more than one character of the source ("e" and
  // its marks). Each further one is a bit at the bytes of the letter.
  uint8_t joined_[kParTextCap / 8] = {};
  bool hasJoined_ = false;
  uint32_t joinedIn(uint32_t at, uint32_t len) const {
    if (!hasJoined_) return 0;
    uint32_t n = 0;
    for (uint32_t b = at; b < at + len; ++b) n += (joined_[b >> 3] >> (b & 7)) & 1;
    return n;
  }
  bool joinedAt(uint32_t b) const { return ((joined_[b >> 3] >> (b & 7)) & 1) != 0; }
  void setJoined(uint32_t b, bool on) {
    const auto bit = static_cast<uint8_t>(1u << (b & 7));
    joined_[b >> 3] = static_cast<uint8_t>(on ? joined_[b >> 3] | bit : joined_[b >> 3] & ~bit);
  }
  uint32_t sourceCount(uint32_t at, uint32_t len) const { return countChars(parText_ + at, len) + joinedIn(at, len); }
  void clearJoined(uint32_t from) {
    if (!hasJoined_) return;
    for (uint32_t b = from; b < kParTextCap; ++b) joined_[b >> 3] &= static_cast<uint8_t>(~(1u << (b & 7)));
    if (from == 0) hasJoined_ = false;
  }
  void shiftJoined(uint32_t by) {  // before the first `by` bytes of the text go away
    if (!hasJoined_) return;
    for (uint32_t b = 0; b + by < parLen_; ++b) {
      const bool on = (joined_[(b + by) >> 3] >> ((b + by) & 7)) & 1;
      joined_[b >> 3] = static_cast<uint8_t>((joined_[b >> 3] & ~(1u << (b & 7))) | (on ? 1u << (b & 7) : 0u));
    }
    const uint32_t left = parLen_ - by;
    for (uint32_t b = left; b < parLen_; ++b) joined_[b >> 3] &= static_cast<uint8_t>(~(1u << (b & 7)));
  }
  uint32_t lastLetter(uint32_t end) const {  // where the character before `end` starts
    uint32_t at = end > 0 ? end - 1 : 0;
    while (at > 0 && (static_cast<uint8_t>(parText_[at]) & 0xC0) == 0x80) --at;
    return at;
  }

  uint32_t sourceLetter_ = 0;  // the last letter as the book has it, when `sourceEnd_` is the end of the text
  uint32_t sourceEnd_ = 0;

  // Puts `mark` into the letter before it. False: it stays a character.
  bool joinMark(uint32_t mark) {
    if (parLen_ == 0 || pendingSpace_ || place_ != nextPlace_) return false;
    const uint32_t at = lastLetter(parLen_);
    if (at < markerEnd_ || inGenerated(at) || (spanCount_ > 0 && spans_[spanCount_ - 1].start > at)) return false;
    // text-transform and small caps have changed the letter: join the letter
    // of the source, and change the result.
    uint32_t next = at;
    const uint32_t base = decodeUtf8(parText_, parLen_, next);
    const uint32_t letter = compose(sourceEnd_ == parLen_ ? sourceLetter_ : base, mark);
    const uint32_t cp = letter != 0 ? casedLetter(letter, at) : 0;
    // Without the joined letter in the font, the mark is drawn over the letter.
    if (cp == 0 || (!params_.font->covers(cp) && params_.font->covers(base) && !(cp >= 0xAC00 && cp <= 0xD7A3))) return false;
    char bytes[4];
    const uint32_t n = encodeUtf8(cp, bytes), extra = joinedIn(at, parLen_ - at) + 1;
    if (extra > n || at + n + 1 >= kParTextCap) return false;
    memcpy(parText_ + at, bytes, n);
    const uint32_t end = at + n > parLen_ ? at + n : parLen_;
    for (uint32_t b = at; b < end; ++b) {
      if (b < at + extra) joined_[b >> 3] |= static_cast<uint8_t>(1u << (b & 7));
      else joined_[b >> 3] &= static_cast<uint8_t>(~(1u << (b & 7)));
    }
    hasJoined_ = true;
    parLen_ = at + n;
    sourceLetter_ = letter;
    sourceEnd_ = parLen_;
    ++nextPlace_;
    return true;
  }
  // Before `byte` are more spaces than the source has (a tab, a formula): the places
  // go back there, and one run can only count forward.
  bool countsAgain(uint32_t byte) const {
    if (byte <= markerEnd_) return false;  // a list number stays with its text
    for (uint16_t k = placeStepCount_; k > 1 && placeSteps_[k - 1].at >= byte; --k) {
      if (placeSteps_[k - 1].at != byte) continue;
      const PlaceStep& last = placeSteps_[k - 2];
      return para_.preserved || placeSteps_[k - 1].add < last.add + sourceCount(last.at, byte - last.at);
    }
    return false;
  }
  // The character at `byte` does not follow the one before it in the source.
  bool placeStepAt(uint32_t byte) const {
    for (uint16_t k = placeStepCount_; k > 1 && placeSteps_[k - 1].at >= byte; --k) {
      if (placeSteps_[k - 1].at == byte) return true;
    }
    return false;
  }

  void appendRaw(char c) {
    // Cut before a lead byte when its sequence might not fit, never mid-codepoint.
    const bool lead = (static_cast<uint8_t>(c) & 0xC0) != 0x80;
    if (parLen_ + 1 >= kParTextCap || (lead && (parLen_ + 4 >= kParTextCap || placeStepCount_ == kMaxPlaceSteps))) {
      flushAndContinue();  // a very long paragraph
    }
    if (rubyDepth_ > 0 && rubyBase_ == kNoRuby && c != ' ' && !keepPlaces_) rubyBase_ = static_cast<uint16_t>(parLen_);
    if (spanCount_ == 0) {
      spans_[spanCount_++] = {0, spanFlags(), stack_[stackTop_].emphasis, currentSizePct(),
                              currentPendingMarginRootPct(), currentLink_, stack_[stackTop_].letterSpacingPct,
                              stack_[stackTop_].whiteSpace == kNoWrap, stack_[stackTop_].lineThrough,
                              stack_[stackTop_].noHyphens || stack_[stackTop_].mono, stack_[stackTop_].han, spanCombine(), stack_[stackTop_].vertShift};
      pendingMarginRootPct_ = 0;
    }
    if (lead) notePlace();
    parText_[parLen_++] = c;
  }

  // Places the text so far and goes on in the same paragraph. The last line
  // is not complete: it stays here, for the text that follows. `wholeText`:
  // the text ends with a line end.
  void flushAndContinue(bool wholeText = false) {
    const ParaStyle style = para_;
    const bool space = pendingSpace_;
    const uint16_t margin = static_cast<uint16_t>(pendingMarginRootPct_);
    para_.spaceAfterPct = 0;  // XOReader: the margin belongs after the last part
    para_.gapPct = 0;
    keepLastLine_ = !wholeText && !para_.preserved;
    flushParagraph();
    keepLastLine_ = false;
    para_ = style;
    para_.spaceBeforePct = 0;
    continued_ = true;  // continuation lines get no first-line indent
    pendingSpace_ = space && parLen_ > 0;
    pendingMarginRootPct_ = margin;
  }
  bool keepLastLine_ = false;

  // The text from `from` on becomes the start of the paragraph's text, with
  // its spans, places, links and images.
  void moveTextToStart(uint32_t from) {
    const uint32_t place = placeOf(from), delta = place >= paraPlace_ ? place - paraPlace_ : 0;
    uint16_t steps = 0;
    for (uint16_t k = 0; k < placeStepCount_; ++k) {
      const PlaceStep step = placeSteps_[k];
      if (step.at <= from) continue;
      if (steps == 0) placeSteps_[steps++] = {0, 0};
      placeSteps_[steps++] = {static_cast<uint16_t>(step.at - from), static_cast<uint16_t>(step.add > delta ? step.add - delta : 0)};
    }
    if (steps == 0) placeSteps_[steps++] = {0, 0};
    placeStepCount_ = steps;
    paraPlace_ = place;

    uint16_t spans = 0;
    for (uint16_t k = 0; k < spanCount_; ++k) {
      if (k + 1 < spanCount_ && spans_[k + 1].start <= from) continue;
      Span span = spans_[k];
      if (span.start < from) span.marginBeforeRootPct = 0;
      span.start = static_cast<uint16_t>(span.start > from ? span.start - from : 0);
      spans_[spans++] = span;
    }
    spanCount_ = spans;

    uint8_t gens = 0;
    for (uint8_t k = 0; k < genCount_; ++k) {
      if (gen_[k].to <= from) continue;
      gen_[gens++] = {static_cast<uint16_t>(gen_[k].from > from ? gen_[k].from - from : 0), static_cast<uint16_t>(gen_[k].to - from)};
    }
    genCount_ = gens;
    shiftRuby(from);
    shiftJoined(from);
    shiftDirMarks(from);

    parLen_ -= from;
    memmove(parText_, parText_ + from, parLen_);
    if (inlineCount_ > 0) {
      uint8_t images = 0;
      for (uint32_t at = 0; at < parLen_;) {
        const uint32_t start = at;
        if (const Inline* image = inlineFor(decodeUtf8(parText_, parLen_, at))) {
          inline_[images] = *image;  // it is never before `images`
          parText_[start + 3] = static_cast<char>(0x80 | images);
          ++images;
        }
      }
      inlineCount_ = images;
    }
    dropUsedLinks();
  }

  // XOReader: white-space: pre, pre-wrap and pre-line keep line ends, the
  // first two also each space. Lines of `pre` wrap too: a page cannot scroll.
  static constexpr uint8_t kPre = 1, kNoWrap = 2, kPreWrap = 3, kPreLine = 4;
  static constexpr uint32_t kTabStop = 4;  // CSS has 8: too wide for a small page
  static bool keepsSpaces(uint8_t whiteSpace) { return whiteSpace == kPre || whiteSpace == kPreWrap; }
  bool appendPreserved(char c) {
    const uint8_t mode = stack_[stackTop_].whiteSpace;
    if (!keepsSpaces(mode) && !(mode == kPreLine && c == '\n')) return false;
    if (parLen_ == 0) {
      preservedLen_ = preservedLines_ = 0;
      if (c == '\n') return true;  // the line end after the start tag, as in HTML
    }
    if (mode == kPreLine) pendingSpace_ = false;
    else appendPendingSpace();
    if (c == '\n') {
      // Long code: in parts, each of whole lines.
      if (++preservedLines_ >= kMaxLinesPerPar / 4 || parLen_ > kParTextCap / 2) {
        flushAndContinue(true);
        return true;
      }
      appendRaw('\n');
      ++preservedLen_;
      return true;
    }
    uint32_t count = 1;
    if (c == '\t') {
      uint32_t column = 0;
      for (uint32_t k = parLen_; k > 0 && parText_[k - 1] != '\n'; --k) column += (static_cast<uint8_t>(parText_[k - 1]) & 0xC0) != 0x80;
      count = kTabStop - column % kTabStop;
    }
    for (uint32_t k = 0; k < count; ++k) {
      if (k == 1) keepPlaces_ = true;  // more spaces than the source has
      appendRaw(' ');
      ++preservedLen_;
    }
    keepPlaces_ = false;
    return true;
  }
  uint32_t preservedLen_ = 0;    // preserved white space in parText_
  uint32_t preservedLines_ = 0;  // line ends in it

  void resetParagraphLinks() {
    parLinkCount_ = 0;
    linkPoolUsed_ = 0;
    currentLink_ = 0;
  }

  // The link targets of the paragraph: a list of notes has many, nearly all
  // to the same file. When they are full, the text so far goes to the page.
  bool addLink(const char* path, const char* frag) {
    const size_t pathLen = strlen(path) + 1, fragLen = strlen(frag) + 1;
    if (pathLen > 255 || pathLen + fragLen > sizeof(linkPool_)) return false;
    for (int attempt = 0; attempt < 2; ++attempt) {
      const bool same = parLinkCount_ > 0 && strcmp(linkPool_ + linkPath_[parLinkCount_ - 1], path) == 0;
      if (parLinkCount_ < kMaxLinksPerPar && linkPoolUsed_ + (same ? 0 : pathLen) + fragLen <= sizeof(linkPool_)) {
        linkPath_[parLinkCount_] = same ? linkPath_[parLinkCount_ - 1] : linkPoolUsed_;
        if (!same) {
          memcpy(linkPool_ + linkPoolUsed_, path, pathLen);
          linkPoolUsed_ = static_cast<uint16_t>(linkPoolUsed_ + pathLen);
        }
        memcpy(linkPool_ + linkPoolUsed_, frag, fragLen);
        linkFrag_[parLinkCount_] = linkPoolUsed_;
        linkPoolUsed_ = static_cast<uint16_t>(linkPoolUsed_ + fragLen);
        ++parLinkCount_;
        return true;
      }
      if (attempt == 0) {
        flushAndContinue();
        if (parLen_ == 0) resetParagraphLinks();
      }
    }
    return false;
  }

  // Keeps only the links of the spans that are left, and the open one.
  void dropUsedLinks() {
    uint8_t to[kMaxLinksPerPar] = {};
    for (uint16_t k = 0; k < spanCount_; ++k) {
      if (spans_[k].link > 0) to[spans_[k].link - 1] = 1;
    }
    if (currentLink_ > 0) to[currentLink_ - 1] = 1;
    uint16_t used = 0, lastFrom = UINT16_MAX, lastTo = 0;
    uint8_t count = 0;
    for (uint8_t k = 0; k < parLinkCount_; ++k) {
      if (to[k] == 0) continue;
      const uint16_t path = linkPath_[k], frag = linkFrag_[k];
      const auto down = [&](uint16_t from) {
        const size_t bytes = strlen(linkPool_ + from) + 1;
        memmove(linkPool_ + used, linkPool_ + from, bytes);
        const uint16_t at = used;
        used = static_cast<uint16_t>(used + bytes);
        return at;
      };
      if (path != lastFrom) {
        lastFrom = path;
        lastTo = down(path);
      }
      linkPath_[count] = lastTo;
      linkFrag_[count] = down(frag);
      to[k] = ++count;
    }
    for (uint16_t k = 0; k < spanCount_; ++k) {
      if (spans_[k].link > 0) spans_[k].link = to[spans_[k].link - 1];
    }
    if (currentLink_ > 0) currentLink_ = to[currentLink_ - 1];
    parLinkCount_ = count;
    linkPoolUsed_ = used;
  }

  // A heading is short and large: justified, it has very wide gaps. Books set
  // "justify" for all text, and the headings inherit it.
  static TextAlign usedAlign(const ElemState& state, const char* local) {
    const bool heading = local[0] == 'h' && local[1] >= '1' && local[1] <= '6' && local[2] == 0;
    return state.align == TextAlign::Justify && (heading || state.sizePct >= 125) ? TextAlign::Start : state.align;
  }

  void latchParagraph(const char* local, const CssDecl& decl) {
    // XOReader: a container whose own paragraph stays empty (hgroup, section,
    // blockquote before its first p) passes its top margin on to the next
    // paragraph with text; the larger margin wins, as CSS margins collapse.
    if (parLen_ == 0) carryBeforePx_ = carryBeforePx_ > pendingSpaceBeforePx() ? carryBeforePx_ : pendingSpaceBeforePx();
    latchOwner_ = cssDepth_;
    const ElemState& state = stack_[stackTop_];
    para_.sizePct = state.sizePct;
    para_.baseFlags = state.flags;
    para_.align = usedAlign(state, local);
    para_.indentPx = state.insetPx;
    para_.rightIndentPx = state.rightInsetPx;
    para_.hangPx = 0;
    para_.dir = state.dir;
    para_.textIndentPct = state.textIndentPct;
    // XOReader: the reader's indent and gap, for ordinary paragraphs.
    para_.gapPct = 0;
    if (strcmp(local, "p") == 0 && listDepth_ == 0 && tableDepth_ == 0) {
      para_.gapPct = params_.paragraphGapPct;
      const bool start = state.align == TextAlign::Left || state.align == TextAlign::Start || state.align == TextAlign::Justify;
      if (params_.indentPct >= 0 && start && state.textIndentPct >= 0 && !(decl.textIndentSet && decl.textIndentPct == 0)) {
        para_.textIndentPct = params_.indentPct;
      }
    }
    para_.lineHeightPct = state.lineHeightPct;
    latchWhiteSpace(state);
    // XOReader: a ::first-letter rule with float: left and a larger size
    // makes a drop cap.
    para_.dropCapPct = 0;
    para_.dropCapCp = para_.dropCapBefore = 0;
    {
      const CssDecl fl = cssCascadePseudo(kPseudoFirstLetter);
      if (params_.dropCaps && fl.floatLeft == 1 && fl.sizePct > 100) para_.dropCapPct = fl.sizePct;
    }
    para_.spaceBeforePct = decl.marginTopPct >= 0 ? static_cast<uint16_t>(decl.marginTopPct) : 0;
    pullUp(decl.marginTopNegPct);
    if (decl.marginTopWidthPct > 0) {  // XOReader: % of the text width
      const int32_t px = (sheet_.pageWidth - sheet_.marginLeft - sheet_.marginRight) * decl.marginTopWidthPct / 100;
      if (px > carryBeforePx_) carryBeforePx_ = px;
    }
    para_.spaceAfterPct =
        decl.marginBottomPct >= 0 ? static_cast<uint16_t>(decl.marginBottomPct) : 0;
    resetParagraphLinks();
    parLen_ = 0;
    dirMarkCount_ = 0;
    spanCount_ = 0;
    pendingMarginRootPct_ = 0;
    pendingSpace_ = false;
  }

  // XOReader: a margin below zero makes the space before the next text
  // smaller, but its line does not go into the line before.
  int32_t pullPx_ = 0;
  void pullUp(int32_t negPct) {
    if (negPct <= 0) return;
    const int32_t px = static_cast<int32_t>(sizePxForPct(currentSizePct())) * negPct / 100;
    if (px > pullPx_) pullPx_ = px;
  }
  int16_t spaceBefore(int32_t px, int32_t least) {
    if (pullPx_ > 0) {
      px -= pullPx_;
      if (px < -least) px = -least;
      pullPx_ = 0;
    }
    return static_cast<int16_t>(px);
  }

  void latchWhiteSpace(const ElemState& state) {
    preservedLen_ = preservedLines_ = 0;
    para_.orphans = state.orphans;
    para_.widows = state.widows;
    para_.preserved = keepsSpaces(state.whiteSpace);
    if ((para_.preserved || inTableRows()) && para_.align == TextAlign::Justify) para_.align = TextAlign::Start;
  }

  void latchParagraphFromStack() {
    const ElemState& state = stack_[stackTop_];
    para_.sizePct = state.sizePct;
    para_.baseFlags = state.flags;
    para_.align = usedAlign(state, "");
    para_.indentPx = state.insetPx;
    para_.rightIndentPx = state.rightInsetPx;
    para_.hangPx = 0;
    para_.dir = state.dir;
    para_.textIndentPct = 0;
    para_.gapPct = 0;
    para_.lineHeightPct = state.lineHeightPct;
    latchWhiteSpace(state);
    para_.dropCapPct = 0;
    para_.dropCapCp = para_.dropCapBefore = 0;
    para_.spaceBeforePct = 0;
    para_.spaceAfterPct = 0;
    resetParagraphLinks();
    parLen_ = 0;
    dirMarkCount_ = 0;
    spanCount_ = 0;
    pendingMarginRootPct_ = 0;
    pendingSpace_ = false;
  }

  static constexpr uint16_t kLeastLineHeight = 106;  // % of the size, for more than one line
  // For the lines of the paragraph, in % of its size. In a heading the letters
  // are measured: "gjpq" above "ÂÉ" needs more.
  uint16_t leastLineHeight() const {
    if (params_.fine == nullptr || (gridPx_ <= params_.baseSizePx && (para_.baseFlags & StyleBold) == 0) || para_.lineHeightPct >= 125 || lineCount_ > 12) return kLeastLineHeight;
    int32_t least = gridPx_ * kLeastLineHeight / 100, belowBefore = 0;
    for (uint32_t k = 0; k < lineCount_; ++k) {
      int32_t lineAbove = 0, lineBelow = 0;
      for (uint32_t i = lines_[k].start; i < lines_[k].end;) {
        const Span& span = spanAt(i);
        const uint32_t cp = decodeUtf8(parText_, lines_[k].end, i);
        int16_t above = 0, below = 0;
        if (cp <= ' ' || inlineFor(cp) != nullptr || !params_.fine->glyphExtent(cp, spanSizePx(span), fontFlags(span), &above, &below)) continue;
        if (above > lineAbove) lineAbove = above;
        if (below > lineBelow) lineBelow = below;
      }
      if (k > 0 && belowBefore + lineAbove + 1 > least) least = belowBefore + lineAbove + 1;
      belowBefore = lineBelow;
    }
    const int32_t pct = (least * 100 + gridPx_ - 1) / gridPx_;
    return static_cast<uint16_t>(pct > 125 ? 125 : pct);
  }
  // Khmer or Hindi from a backup font: its signs go higher and lower than the
  // letters of the main font. All lines of the paragraph get the same height.
  void roomForScripts(int32_t lineHeight) {
    if (!hasIndic_ || params_.fine == nullptr) return;
    int16_t above = 0, below = 0;
    const Span* lastSpan = nullptr;
    int lastScript = -1;
    for (uint32_t i = 0; i < parLen_;) {
      const Span& span = spanAt(i);
      const uint32_t cp = decodeUtf8(parText_, parLen_, i);
      const int script = indicText::scriptOf(cp);
      if (script < 0 || (script == lastScript && &span == lastSpan)) continue;
      lastScript = script;
      lastSpan = &span;
      int16_t a = 0, b = 0;
      if (!params_.fine->otherMetrics(cp, spanSizePx(span), fontFlags(span), &a, &b)) continue;
      above = a > above ? a : above;
      below = b > below ? b : below;
    }
    const int32_t base = baselineOffset(gridPx_);
    above = static_cast<int16_t>(above > base ? above - base : 0);
    below = static_cast<int16_t>(below > lineHeight - base ? below - (lineHeight - base) : 0);
    for (uint32_t k = 0; k < lineCount_ && (above > 0 || below > 0); ++k) {
      if (lines_[k].above < above) lines_[k].above = above;
      if (lines_[k].below < below) lines_[k].below = below;
    }
  }
  int16_t lineHeightFor(uint16_t sizePx) const {
    // XOReader: a CSS line-height (book or reader stylesheet) wins over the
    // reader's default spacing; at least half the font size.
    if (para_.lineHeightPct > 0) {
      int32_t h = static_cast<int32_t>(sizePx) * para_.lineHeightPct / 100;
      const int32_t most = (sheet_.pageHeight - sheet_.marginTop - sheet_.marginBottom) / 2;  // two lines on a page
      if (h > most) h = most;
      return static_cast<int16_t>(h < static_cast<int32_t>(sizePx) / 2 ? sizePx / 2 : h);
    }
    const int32_t h = static_cast<int32_t>(params_.font->lineHeight(sizePx)) * params_.lineSpacingPct / 100;
    return static_cast<int16_t>(h < 1 ? 1 : h);  // callers divide by it and advance the page with it
  }
  // XOReader: the baseline below the line top: the ascent, plus half the
  // extra leading of a CSS line-height (CSS half-leading).
  int16_t baselineOffset(uint16_t sizePx) const {
    int32_t off = params_.font->ascent(sizePx);
    if (para_.lineHeightPct > 0) off += (lineHeightFor(sizePx) - params_.font->lineHeight(sizePx)) / 2;
    return static_cast<int16_t>(off);
  }

  uint16_t sizePxForPct(uint16_t sizePct) const {
    const uint32_t size = static_cast<uint32_t>(params_.baseSizePx) * sizePct / 100;
    return static_cast<uint16_t>(size < 1 ? 1 : size);
  }

  uint16_t paragraphSizePx() const {
    return sizePxForPct(para_.sizePct);
  }

  uint16_t spanSizePx(const Span& span) const {
    return sizePxForPct(span.sizePct);
  }

  int32_t marginBeforePx(const Span& span) const {
    const int32_t px = static_cast<int32_t>(params_.baseSizePx) * span.marginBeforeRootPct / 100;
    const int32_t most = (sheet_.pageWidth - sheet_.marginLeft - sheet_.marginRight) / 4;
    return px < most ? px : most;  // the letter after it stays on the page
  }

  const Span& spanAt(uint32_t byteOffset) const {
    // Characters come in order: the last answer mostly still holds.
    const uint16_t k = lastSpan_;
    if (k < spanCount_ && spans_[k].start <= byteOffset &&
        (k + 1 == spanCount_ || spans_[k + 1].start > byteOffset)) {
      return spans_[k];
    }
    uint16_t found = 0;
    for (uint16_t s = 0; s < spanCount_ && spans_[s].start <= byteOffset; ++s) found = s;
    lastSpan_ = found;
    return spans_[found];
  }

  void advanceY(int16_t dy) {
    // No leading gaps at a page top, except at the start of the chapter
    // file (XOReader): there the CSS top margin places the first block,
    // as SE's chapter titles, dedication and epigraph pages expect.
    // Also after a page break that the book asks for (CSS 2.1, 13.3.3).
    const bool empty = runCount_ == 0 && imageCount_ == 0;
    if (pageY_ > sheet_.marginTop || (empty && (pageCount_ == 0 || forcedTop_))) pageY_ += dy;
  }

  // --- images ----------------------------------------------------------------

  // The description of an image as a paragraph. It is not in the source text.
  void placeAltText(const char* alt) {
    if (alt == nullptr || alt[0] == 0) return;
    place_ = sourceChars_;
    keepPlaces_ = true;
    appendRaw('[');
    for (const char* p = alt; *p != 0 && parLen_ + 8 < kParTextCap; ++p) appendRaw(*p == '\n' || *p == '\t' || *p == '\r' ? ' ' : *p);
    appendRaw(']');
    keepPlaces_ = false;
    markerEnd_ = parLen_;
    flushParagraph();
  }

  // XOReader: the size of an image in px. A CSS pixel is 1/16 of the text
  // size: books make their images (and formulas) for text of 16 px.
  bool imageSize(const char* src, const CssDecl& decl, const char** atts, uint32_t* hash, int32_t* wOut, int32_t* hOut) {
    const size_t marked = scratch_.mark();
    const char* resolved = zip_ != nullptr ? resolveHref(scratch_, chapterDir_, src, nullptr) : nullptr;
    ImageInfo info;
    bool prescanned = false;
    *hash = resolved != nullptr ? ZipCatalog::hashPath(resolved) : 0;
    for (uint16_t p = 0; resolved != nullptr && p < probedCount_ && !prescanned; ++p) {
      if (probed_[p].hrefHash == *hash) {
        info = probed_[p].info;
        prescanned = true;
      }
    }
    if (!prescanned && resolved != nullptr) {
      // Fallback (table overflow or over-long href): probe inline. This is
      // the old two-concurrent-streams path — rare by construction.
      const ZipEntry* entry = zip_->find(resolved);
      if (entry != nullptr) probeImage(source_, *entry, parseArena_, &info);
    }
    scratch_.release(marked);
    if (resolved == nullptr || info.kind == ImageInfo::Kind::Unknown || info.width == 0 || info.height == 0) return false;
    if (vertical_) std::swap(info.width, info.height);  // it stands on a page that lies on its side

    const ElemState& state = stack_[stackTop_];
    const int32_t em = sizePxForPct(currentSizePct());
    int32_t contentW = sheet_.pageWidth - sheet_.marginLeft - sheet_.marginRight - state.insetPx - state.rightInsetPx;
    if (contentW < em) contentW = em;
    const int32_t contentH = sheet_.pageHeight - sheet_.marginTop - sheet_.marginBottom;
    const auto attribute = [&](const char* name) {
      const char* v = attrLocal(atts, name);
      const int px = v != nullptr && strchr(v, '%') == nullptr ? atoi(v) : 0;
      return static_cast<int32_t>(px > 0 && px < 4000 ? px * params_.baseSizePx / 16 : 0);
    };
    int32_t w = 0, h = 0;
    if (decl.widthPct > 0) w = contentW * decl.widthPct / 100;
    else if (decl.widthEm > 0) w = em * decl.widthEm / 100;
    else if (decl.heightEm > 0) h = em * decl.heightEm / 100;
    else if ((w = attribute("width")) == 0) h = attribute("height");
    if (w > 0) h = static_cast<int32_t>(static_cast<int64_t>(info.height) * w / info.width);
    else if (h > 0) w = static_cast<int32_t>(static_cast<int64_t>(info.width) * h / info.height);
    else {
      w = info.width * static_cast<int32_t>(params_.baseSizePx) / 16;
      h = info.height * static_cast<int32_t>(params_.baseSizePx) / 16;
      // Never larger than the file for a large image: more pixels show nothing more.
      if (w > contentW && info.width <= contentW) {
        h = static_cast<int32_t>(static_cast<int64_t>(h) * contentW / w);
        w = contentW;
      }
    }
    const int32_t most = decl.maxWidthPct > 0 ? contentW * decl.maxWidthPct / 100 : contentW;
    if (w > most) {
      h = static_cast<int32_t>(static_cast<int64_t>(h) * most / w);
      w = most;
    }
    if (h > contentH) {
      w = static_cast<int32_t>(static_cast<int64_t>(w) * contentH / h);
      h = contentH;
    }
    *wOut = w < 1 ? 1 : w;
    *hOut = h < 1 ? 1 : h;
    return true;
  }

  // An image: in the line of text when it is small, at a side with text
  // beside it (float), or else as a block of its own.
  void startImage(const char* src, const CssDecl& decl, const char** atts, bool mayBeInline) {
    uint32_t hash = 0;
    int32_t w = 0, h = 0;
    if (!imageSize(src, decl, atts, &hash, &w, &h)) {
      // The file is missing, or of a kind that nobody can show here (SVG, WebP).
      const char* alt = attrLocal(atts, "alt");
      if (alt == nullptr) alt = "image";
      if (parLen_ <= markerEnd_ || !mayBeInline) {
        flushParagraph();
        placeAltText(alt);
      } else if (alt[0] != '\0') {  // an empty one: only a decoration
        const auto len = static_cast<uint32_t>(strlen(alt));
        mathPut('[');
        for (uint32_t at = 0; at < len && at < 300;) {
          const uint32_t cp = decodeUtf8(alt, len, at);
          mathPut(cp < ' ' ? ' ' : cp);
        }
        mathPut(']');
      }
      return;
    }
    const ElemState& state = stack_[stackTop_];
    const int32_t contentW = sheet_.pageWidth - sheet_.marginLeft - sheet_.marginRight - state.insetPx - state.rightInsetPx;
    if (decl.floatLeft > 0 && w <= contentW * 6 / 10 && pendingFloats_ < 2 && !inTableRows()) {
      pendingFloat_[pendingFloats_++] = {hash, static_cast<int16_t>(w), static_cast<int16_t>(h), decl.floatLeft == 1};
      return;
    }
    const int32_t line = lineHeightFor(sizePxForPct(currentSizePct()));
    if (mayBeInline && decl.displayBlock != 1 && h <= line * 3 && w <= contentW * 7 / 10) {
      if (parLen_ == 0) inlineCount_ = 0;
      if (inlineCount_ >= kMaxInline || genCount_ >= kMaxGen) flushAndContinue();
      if (parLen_ == 0) inlineCount_ = genCount_ = 0;
      if (pendingMarkerLen_ > 0) insertMarker();
      if (pendingSpace_) appendPendingSpace();
      const int32_t em = sizePxForPct(currentSizePct());
      int32_t up = h;  // over the baseline
      if (decl.vertAlign == 3) up = h / 2 + em / 4;
      else if (decl.vertAlign == 4) up = params_.font->ascent(static_cast<uint16_t>(em));
      else if (decl.vertAlign == 5) up = h - em / 4;
      else up += em * decl.vertShift / 100;
      if (up > h + em * 2) up = h + em * 2;  // not far away from its line
      if (up < -em * 2) up = -em * 2;
      inline_[inlineCount_] = {hash, static_cast<int16_t>(w), static_cast<int16_t>(h), static_cast<int16_t>(up),
                               static_cast<int16_t>(decl.marginTopPct > 0 ? params_.baseSizePx * decl.marginTopPct / 100 : 0)};
      place_ = sourceChars_;
      keepPlaces_ = true;
      const uint32_t from = parLen_;
      appendCodepoint(kInlineBase + inlineCount_);
      keepPlaces_ = false;
      ++inlineCount_;
      gen_[genCount_++] = {static_cast<uint16_t>(from), static_cast<uint16_t>(parLen_)};  // no place in the source
      return;
    }
    flushParagraph();
    placeImage(hash, w, h, decl.marginTopPct > 0 ? params_.baseSizePx * decl.marginTopPct / 100 : 0);
  }

  // Images in a line of text: a character of a private plane stands for each.
  static constexpr uint32_t kInlineBase = 0x10F000;
  static constexpr uint8_t kMaxInline = 24;
  struct Inline {
    uint32_t hash;  // of its path in the book
    int16_t w, h;
    int16_t up;     // from the baseline to its top
    int16_t ownTop;
  };
  Inline inline_[kMaxInline];
  uint8_t inlineCount_ = 0;
  const Inline* inlineFor(uint32_t cp) const {
    return cp >= kInlineBase && cp < kInlineBase + inlineCount_ ? &inline_[cp - kInlineBase] : nullptr;
  }

  // Floats: images and blocks with a width, at one side of this page.
  struct PendingFloat {
    uint32_t hash;
    int16_t w, h;
    bool left;
  };
  PendingFloat pendingFloat_[2];  // they start with the paragraph
  uint8_t pendingFloats_ = 0;
  struct Float {
    int16_t w = 0;       // with its distance to the text; 0: none
    int16_t bottomY = 0;
    uint32_t page = 0;
  };
  Float float_[2];  // left, right
  bool floatOn(int side, int32_t y) const { return float_[side].w > 0 && float_[side].page == pageCount_ && y < float_[side].bottomY; }
  // Goes below the floats of `sides` (bit 0 left, bit 1 right).
  void clearFloats(uint8_t sides = 3) {
    for (int k = 0; k < 2; ++k) {
      if ((sides >> k & 1) != 0 && floatOn(k, pageY_)) pageY_ = float_[k].bottomY;
      if ((sides >> k & 1) != 0) float_[k].w = 0;
    }
  }
  const char* imageName(uint32_t hash) {
    const ZipEntry* entry = zip_ != nullptr ? zip_->findByHash(hash) : nullptr;
    return entry != nullptr ? pageArena_.strdup(entry->name) : nullptr;
  }
  void placeFloats() {
    for (uint8_t k = 0; k < pendingFloats_ && !stopParse; ++k) {
      const PendingFloat f = pendingFloat_[k];
      const int side = f.left ? 0 : 1;
      if (floatOn(side, pageY_)) clearFloats(static_cast<uint8_t>(1u << side));
      if ((runCount_ > 0 || imageCount_ > 0) &&
          (pageY_ + f.h > sheet_.pageHeight - sheet_.marginBottom || imageCount_ >= kMaxImagesPerPage)) {
        emitPage();
        noteTop();
      }
      const char* name = imageName(f.hash);
      if (name == nullptr || imageCount_ >= kMaxImagesPerPage) continue;
      const int32_t gap = params_.baseSizePx / 2;
      PageImage& img = images_[imageCount_++];
      img.href = name;
      img.width = static_cast<uint16_t>(f.w);
      img.height = static_cast<uint16_t>(f.h);
      img.x = static_cast<int16_t>(f.left ? sheet_.marginLeft + para_.indentPx
                                          : sheet_.pageWidth - sheet_.marginRight - para_.rightIndentPx - f.w);
      img.y = pageY_;
      float_[side].w = static_cast<int16_t>(f.w + gap);
      float_[side].bottomY = static_cast<int16_t>(pageY_ + f.h + gap / 2);
      float_[side].page = pageCount_;
    }
    pendingFloats_ = 0;
  }

  // An image as a block, in the middle of its line.
  void placeImage(uint32_t hash, int32_t w, int32_t h, int32_t ownTop) {
    clearFloats();
    const int32_t inset = stack_[stackTop_].insetPx;
    const int32_t contentW = sheet_.pageWidth - sheet_.marginLeft - sheet_.marginRight - inset - stack_[stackTop_].rightInsetPx;
    const bool hasContent = runCount_ > 0 || imageCount_ > 0 || pageY_ > sheet_.marginTop;
    // XOReader: the containing block's top margin (figure: margin 1em auto),
    // collapsed with a carried one; dropped at a page top.
    const int32_t pendingBefore = pendingSpaceBeforePx();
    int32_t before = pendingBefore > carryBeforePx_ ? pendingBefore : carryBeforePx_;
    if (ownTop > before) before = ownTop;
    // Dropped at the top of a continued page; kept at the start of the
    // chapter file (title page: margin-top 3em), as for paragraphs.
    if (!hasContent && pageCount_ > 0) before = 0;
    if ((pageY_ + before + h > sheet_.pageHeight - sheet_.marginBottom || imageCount_ >= kMaxImagesPerPage) &&
        hasContent) {
      before = 0;
      emitPage();
      // XOReader: a heading came along, and the image does not fit below it.
      if (!stopParse && pageY_ > sheet_.marginTop && pageY_ + h > sheet_.pageHeight - sheet_.marginBottom) emitPage(false);
      if (stopParse) return;
    }

    const char* name = imageName(hash);
    if (name == nullptr && runCount_ > 0) {  // the page's memory is full
      emitPage(false);
      if (stopParse) return;
      name = imageName(hash);
    }
    if (name == nullptr || imageCount_ >= kMaxImagesPerPage) return;
    advanceY(static_cast<int16_t>(before));
    carryBeforePx_ = 0;
    para_.spaceBeforePct = 0;  // used
    noteTop();
    if (keepDepth_ == 0) keep_.on = false;
    PageImage& img = images_[imageCount_++];
    img.href = name;
    img.width = static_cast<uint16_t>(w);
    img.height = static_cast<uint16_t>(h);
    img.x = static_cast<int16_t>(sheet_.marginLeft + inset + (contentW - w) / 2);
    img.y = pageY_;
    startPage(sourceChars_);
    pageY_ = static_cast<int16_t>(pageY_ + h + params_.baseSizePx / 2);
  }

  // --- measure phase ----------------------------------------------------------

  // Decodes the codepoint at i (advancing i), applying Arabic contextual
  // forms and folding ligature pairs when the font substitutes one and both
  // halves share the span. Used by every measure/place/copy walk so widths
  // and baked run text always agree.
  uint32_t decodeShaped(uint32_t end, uint32_t& i, const Span& span) const {
    const uint32_t pos = i;
    if ((levels_[pos] & kShapedWord) != 0) {
      if (const int k = shapedAt(pos); k >= 0 && indic_->words[k].to <= end) {
        i = indic_->words[k].to;
        return kShapedBase + static_cast<uint32_t>(k);
      }
    }
    uint32_t cp = decodeUtf8(parText_, end, i);
    uint8_t form = hasForms_ ? static_cast<uint8_t>((levels_[pos] >> kFormShift) & 7) : static_cast<uint8_t>(kFormNone);
    if (form == kFormSkip) {
      // An alef whose lam sits outside this walk's bounds (pathological
      // split): render it joined to that lam.
      form = kFormFin;
    }
    if (form == kFormLamAlefIso || form == kFormLamAlefFin) {
      // shapeArabic only marks the pair when the font covers the ligature,
      // and the alef follows immediately; consume it.
      uint32_t lig = 0;
      if (i < end) {
        uint32_t j = i;
        const ArabLamAlef* la = lamAlefFor(decodeUtf8(parText_, end, j));
        if (la != nullptr) {
          lig = form == kFormLamAlefFin ? la->final : la->isolated;
          i = j;
        }
      }
      if (lig != 0) {
        cp = lig;
      } else {
        // The alef is beyond `end`: shape the lam alone, still joining it.
        const uint32_t solo =
            arabPresentation(cp, form == kFormLamAlefFin ? kFormMed : kFormIni);
        if (solo != 0 && params_.font->covers(solo)) cp = solo;
      }
    } else if (form != kFormNone) {
      const uint32_t shaped = arabPresentation(cp, form);
      if (shaped != 0 && params_.font->covers(shaped)) cp = shaped;
    }
    while (i < end && params_.ligatures && (span.flags & kStyleMono) == 0) {
      if (params_.fine != nullptr && !params_.fine->startsLigature(cp)) break;  // most letters
      if (&spanAt(i) != &span) break;
      if (params_.focusReading && ((levels_[pos] ^ levels_[i]) & kFocusBold)) break;
      uint32_t j = i;
      const uint32_t next = decodeUtf8(parText_, end, j);
      const uint32_t lig = params_.font->ligature(cp, next, span.flags);
      if (lig == 0) break;
      cp = lig;
      i = j;
    }
    return cp;
  }

  // --- XOReader: Indic scripts --------------------------------------------------
  // The letters of a word change their shape and their sequence together, so a
  // word is one unit for measuring and drawing: decodeShaped() gives
  // kShapedBase + its number. A word that is wider than the line is divided
  // between its syllables; each part is shaped with its neighbours.
  static constexpr uint32_t kShapedBase = 0x110000;  // behind the last character of Unicode
  static constexpr uint32_t kMaxShapedWords = kParTextCap / 4;  // each has at least a letter and a space
  static constexpr uint32_t kMaxShapedBytes = 180;  // of a word: its glyphs and its text go into one run
  struct Indic {
    struct Word {
      uint16_t from, to;       // in parText_
      uint16_t width16;        // 1/16 px
      uint8_t before, after;   // characters at both sides that belong to the word
      uint8_t syllables;       // of a script without spaces, else 0
      uint8_t bytes4;          // of its glyphs in the page, / 4
    } words[kMaxShapedWords];
    uint16_t count;
    ShapedGlyph glyphs[160];
    WordFinder finder;
  };
  Indic* indic_ = nullptr;  // on the heap, only for text of these scripts
  bool hasIndic_ = false;
  bool indicNext_ = false;  // the character that comes now needs it

  int shapedAt(uint32_t byte) const {
    if (indic_ == nullptr) return -1;
    uint32_t lo = 0, hi = indic_->count;
    while (lo < hi) {
      const uint32_t mid = (lo + hi) / 2;
      if (indic_->words[mid].from < byte) lo = mid + 1;
      else hi = mid;
    }
    return lo < indic_->count && indic_->words[lo].from == byte ? static_cast<int>(lo) : -1;
  }
  // The glyphs of a word or a part of it, in indic_->glyphs. -1: not shaped.
  int shapeWord(const Indic::Word& w, const Span& span) {
    uint32_t from = w.from, to = w.to;
    for (uint8_t k = 0; k < w.before; ++k) from = lastLetter(from);
    for (uint8_t k = 0; k < w.after; ++k) decodeUtf8(parText_, parLen_, to);
    return params_.fine->shape(parText_ + from, to - from, w.before, w.after, params_.language, spanSizePx(span), fontFlags(span), indic_->glyphs,
                               sizeof(indic_->glyphs) / sizeof(indic_->glyphs[0]));
  }
  bool addShaped(Indic::Word w, const Span& span) {
    if (indic_->count >= kMaxShapedWords) return false;
    const int n = shapeWord(w, span);
    if (n < 0) return false;
    int32_t width16 = letterSpacing16(span);
    const bool spreads = indicText::noSpaces(indicText::scriptOf(decodeAt(w.from)));
    w.syllables = 0;
    uint32_t bytes = 0;
    const int tall = spanSizePx(span) * 5 / 2 < 126 ? spanSizePx(span) * 5 / 2 : 126;  // the page keeps one byte
    for (int k = 0; k < n; ++k) {
      // Nastaliq: the letters of a word go down in steps. A word that would leave
      // the page counts as too wide, and its letters stand on the line. Real words
      // need 1.5 em.
      if (indic_->glyphs[k].dy > tall || indic_->glyphs[k].dy < -tall) width16 = 0xFFFF;
      char out[8];
      bytes += writeShaped(indic_->glyphs[k], out);
      width16 += indic_->glyphs[k].advance16;
      w.syllables = static_cast<uint8_t>(w.syllables + (spreads && indic_->glyphs[k].starts));
    }
    w.bytes4 = static_cast<uint8_t>(bytes / 4 + 1);  // 160 glyphs with 6 bytes at most
    w.width16 = static_cast<uint16_t>(width16 < 0 ? 0 : width16 < 0xFFFF ? width16 : 0xFFFF);
    indic_->words[indic_->count++] = w;
    levels_[w.from] |= kShapedWord;
    return true;
  }
  bool indicReady() {
    if (indic_ == nullptr) {
      indic_ = static_cast<Indic*>(malloc(sizeof(Indic)));
      if (indic_ != nullptr) indic_->finder.init();
    }
    return indic_ != nullptr;
  }
  // Thai, Lao, Khmer and Myanmar: a line can end between two words. Long text
  // goes through the finder in parts, each from a word start of the part before.
  void findWords() {
    WordFinder& f = indic_->finder;
    for (uint32_t i = 0; i < parLen_;) {
      uint32_t next = i;
      const int script = indicText::scriptOf(decodeUtf8(parText_, parLen_, next));
      if (!indicText::noSpaces(script)) {
        i = next;
        continue;
      }
      f.clear();
      uint32_t last = 0, at = i;
      while (at < parLen_ && !f.full()) {
        next = at;
        const uint32_t cp = decodeUtf8(parText_, parLen_, next);
        if (indicText::scriptOf(cp) != script && !indicText::isJoiner(cp)) break;
        f.add(cp, static_cast<uint16_t>(at), last != 0 && indicText::syllableEnds(last, cp, next < parLen_ ? decodeAt(next) : 0));
        last = cp;
        at = next;
      }
      f.find(params_.fine->wordList(script), indicText::firstOf(script));
      uint32_t keep = f.count();
      if (at < parLen_ && f.full()) {  // the last words of a part can change with the text behind it
        while (keep > WordFinder::kLetters / 2 && !(keep < f.count() && keep <= WordFinder::kLetters - 60 && f.startsAt(keep))) --keep;
        at = f.byteOf(keep);
      }
      for (uint32_t k = 1; k <= keep && k < f.count(); ++k) {
        if (f.startsAt(k) && breaks_[f.byteOf(k) - 1] == LINEBREAK_NOBREAK) breaks_[f.byteOf(k) - 1] = LINEBREAK_ALLOWBREAK;
      }
      i = at;
    }
  }
  // Two words without a space between them.
  bool wordsTouch(uint32_t at) const {
    if (!hasIndic_ || at == 0 || at >= parLen_ || (levels_[at] & kShapedWord) == 0) return false;
    const uint32_t before = decodeAt(lastLetter(at));
    return indicText::noSpaces(indicText::scriptOf(decodeAt(at))) && (indicText::noSpaces(indicText::scriptOf(before)) || before == 0x200B);
  }
  bool wordGapAt(uint32_t at) const { return wordsTouch(at) && breaks_[at - 1] == LINEBREAK_ALLOWBREAK; }
  // How many shaped words a line has, and the places between their syllables.
  uint32_t shapedIn(uint32_t from, uint32_t to, uint32_t* places) const {
    *places = 0;
    if (!hasIndic_ || indic_ == nullptr) return 0;
    uint32_t n = 0;
    for (uint32_t k = 0; k < indic_->count && indic_->words[k].from < to; ++k) {
      const Indic::Word& w = indic_->words[k];
      if (w.from < from) continue;
      ++n;
      if (w.syllables > 0) *places += w.syllables - 1u + (w.from > from && wordsTouch(w.from));
    }
    return n;
  }
  void shapeIndic(int32_t maxWidth) {
    if (params_.fine == nullptr || !indicReady()) return;
    indic_->count = 0;
    for (uint32_t i = 0; i < parLen_;) {
      // A word: one script and the signs that all scripts share, in one span.
      const uint32_t from = i;
      const Span& span = spanAt(from);
      const uint32_t first = decodeUtf8(parText_, parLen_, i);
      const int script = indicText::scriptOf(first);
      if (indicText::startsNumber(first) && (levels_[from] & 1) == 0) {
        while (i < parLen_ && i - from < 60 && &spanAt(i) == &span && !cutAt(i) && ((levels_[i] ^ levels_[from]) & levelMask()) == 0 && indicText::isArabicDigit(decodeAt(i))) i += 2;
        addShaped({static_cast<uint16_t>(from), static_cast<uint16_t>(i), 0, 0, 0, 0, 0}, span);
      }
      if (script < 0) continue;
      uint32_t before = 0, to = i, cut = i;  // cut: the last place between two syllables
      for (uint32_t at = i, last = decodeAt(from); at < parLen_ && &spanAt(at) == &span;) {
        uint32_t next = at;
        const uint32_t cp = decodeUtf8(parText_, parLen_, next);
        const int s = indicText::scriptOf(cp);
        if (s != script && !(s < 0 && indicText::isShared(cp))) break;
        if (indicText::isDanda(last) && !indicText::isDanda(cp) && !indicText::isSign(cp)) break;  // the end of a sentence without a space
        if ((indicText::noSpaces(script) || indicText::isRtl(script)) && breaks_[at - 1] == LINEBREAK_ALLOWBREAK) break;  // the next word
        // The text of a word must be one piece of the book: it ends before an
        // invisible character that was left out, and at generated text.
        if (cutAt(at) || ((levels_[at] ^ levels_[from]) & levelMask()) != 0) break;
        if (indicText::syllableEnds(last, cp, next < parLen_ ? decodeAt(next) : 0)) cut = at;
        // Arabic: the dots of a letter can be a glyph of their own. Parts join.
        if (next - from > (script == indicText::kArabic ? 100u : kMaxShapedBytes)) {
          to = cut > from + 3 ? cut : at;  // 60 letters without an end: a syllable of nonsense is cut anywhere
          break;
        }
        last = cp;
        at = to = next;
      }
      i = to;
      // <bdo> can turn the text around: then each letter stands alone in its place.
      if (indicText::isRtl(script) && (levels_[from] & 1) == 0) {
        for (uint32_t at = from; script == indicText::kArabic && at < to;) {
          const uint32_t end = nextSyllable(at, to);
          addShaped({static_cast<uint16_t>(at), static_cast<uint16_t>(end), 0, 0, 0, 0, 0}, span);
          at = end;
        }
        continue;
      }
      if (script == indicText::kHebrew) {  // without points, each letter stands alone
        bool points = false;
        for (uint32_t at = from; at < to && !points;) points = indicText::isSign(decodeUtf8(parText_, parLen_, at));
        if (!points) continue;
      }
      Indic::Word word{static_cast<uint16_t>(from), static_cast<uint16_t>(to), 0, 0, 0, 0, 0};
      // The syllables beside the word: a letter can have another form or place
      // because of the next word (in 1 of 5,000 pairs of words in Khmer).
      if (indicText::noSpaces(script)) {
        if (from > 0 && &spanAt(lastLetter(from)) == &span && !cutAt(from)) word.before = lettersBefore(from, script);
        if (to < parLen_ && &spanAt(to) == &span && !cutAt(to) && indicText::scriptOf(decodeAt(to)) == script) {
          const uint32_t behind = nextSyllable(to, parLen_);
          uint32_t n = 0;
          bool same = true;
          for (uint32_t at = to; at < behind; ++n) same = indicText::scriptOf(decodeUtf8(parText_, parLen_, at)) == script && same;
          if (same && n <= 8 && &spanAt(behind - 1) == &span) word.after = static_cast<uint8_t>(n);
        }
      }
      if (script == indicText::kArabic) {  // it joins over the border of an element
        word.before = joinsWith(from, false);
        word.after = joinsWith(to, true);
      }
      const uint16_t was = indic_->count;
      if (!addShaped(word, span)) {
        // No such letters in the font: they stay as they are. Or too many glyphs.
        if (script != indicText::kArabic || to - from < 40) continue;
      } else if (round16(indic_->words[was].width16) <= maxWidth) {
        continue;
      }
      // Too wide for a line: its syllables.
      indic_->count = was;
      levels_[from] &= static_cast<uint8_t>(~kShapedWord);
      uint32_t syllable = from;
      before = word.before;
      while (syllable < to) {
        uint32_t end = nextSyllable(syllable, to), n = 0;
        const uint32_t next = end < to ? nextSyllable(end, to) : end;
        for (uint32_t at = end; at < next; ++n) decodeUtf8(parText_, parLen_, at);
        Indic::Word part{static_cast<uint16_t>(syllable), static_cast<uint16_t>(end), 0, static_cast<uint8_t>(before), end < to ? static_cast<uint8_t>(n) : word.after, 0, 0};
        if (!addShaped(part, span)) {
          part.before = part.after = 0;
          addShaped(part, span);
        }
        before = countChars(parText_ + syllable, end - syllable);
        syllable = end;
      }
    }
  }
  // An isolate (<bdi>, <span dir>) starts or ends here: the text beside it can
  // stand elsewhere on the line, so letters do not join over it.
  bool isolateAt(uint32_t at) const {
    for (uint8_t k = 0; k < dirMarkCount_; ++k) {
      if (dirMarks_[k].at == at && dirMarks_[k].level != bidi::Mark::kNoLevel) return true;
    }
    return false;
  }
  bool cutAt(uint32_t at) const {
    return isolateAt(at) || (placeStepCount_ > 1 && placeStepAt(at)) || (genCount_ > 0 && genEdge(at)) || at == markerEnd_ || (rubyCount_ > 0 && rubyEdge(at));
  }
  // Arabic: how many characters beside `at` belong to the next letter there, with
  // its marks. 0: no letter that can join.
  uint8_t joinsWith(uint32_t at, bool behind) const {
    if (isolateAt(at)) return 0;
    for (uint8_t n = 1; n <= 8; ++n) {
      if (behind ? at >= parLen_ : at == 0) return 0;
      if (!behind) at = lastLetter(at);
      const uint32_t cp = decodeAt(at);
      if (behind) decodeUtf8(parText_, parLen_, at);
      if (indicText::isJoiner(cp)) return n;
      if (indicText::scriptOf(cp) != indicText::kArabic) return 0;
      if (!indicText::isSign(cp)) return n;
    }
    return 0;
  }
  // How many letters the last syllable before `at` has; 0: none that helps.
  uint8_t lettersBefore(uint32_t at, int script) const {
    uint32_t behind = 0;
    for (uint8_t n = 1; n <= 8 && at > 0; ++n) {
      const uint32_t next = at;
      at = lastLetter(at);
      const uint32_t cp = decodeAt(at);
      if (indicText::scriptOf(cp) != script || &spanAt(at) != &spanAt(next - 1)) return 0;
      if (at == 0 || indicText::syllableEnds(decodeAt(lastLetter(at)), cp, behind)) return n;
      behind = cp;
    }
    return 0;
  }
  uint32_t decodeAt(uint32_t at) const { return decodeUtf8(parText_, parLen_, at); }
  uint32_t nextSyllable(uint32_t at, uint32_t to) const {
    uint32_t last = decodeUtf8(parText_, parLen_, at);
    while (at < to) {
      uint32_t next = at;
      const uint32_t cp = decodeUtf8(parText_, parLen_, next);
      if (indicText::syllableEnds(last, cp, next < parLen_ ? decodeAt(next) : 0)) return at;
      last = cp;
      at = next;
    }
    return to;
  }

  // The focus-reading bold prefix rides in the levels array; every
  // measurement site resolves its char's effective flags through this.
  uint8_t focusExtra(uint32_t pos) const {
    return params_.focusReading && (levels_[pos] & kFocusBold) ? StyleBold : StyleNone;
  }

  // XOReader: the advance in 1/16 px. With FineMetrics the font's own
  // fractional values; without, whole pixels times 16.
  // `kerns`: false when the letter before comes from another font (sameFont).
  int32_t advance16For(uint32_t cp, uint32_t prevCp, const Span& span,
                       uint8_t extraFlags = 0, bool kerns = true) const {
    if (cp >= kShapedBase) return indic_->words[cp - kShapedBase].width16;
    if (prevCp >= kShapedBase) prevCp = 0;
    if (indicText::isJoiner(cp)) return 0;  // only in Indic text: unshaped, it has no width
    // Soft hyphen: invisible until a break uses it. XOReader: zero-width
    // space, word joiner and BOM take no width either.
    if (cp == '\n' || cp == 0xAD || cp == 0x200B || cp == 0x2060 || cp == 0xFEFF) return 0;
    if (const Inline* image = inlineFor(cp)) return image->w * 16;
    const uint16_t sizePx = spanSizePx(span);
    if (span.combine != 0) return sizePx * 16 / span.combine;
    const uint8_t flags = static_cast<uint8_t>(fontFlags(span) | extraFlags);
    FineMetrics* fine = params_.fine;
    int32_t adv = fine != nullptr ? fine->advance16(vertical::number(cp, vertical_), sizePx, flags)
                                  : params_.font->advance(cp, sizePx, flags) * 16;
    if (adv == 0 && missingGlyph::showsBox(cp) && !params_.font->covers(cp)) {
      adv = missingGlyph::advance16(sizePx);  // XOReader: drawn as a box
    }
    if (cp == ' ' && params_.wordSpacingPct != 100) adv = adv * params_.wordSpacingPct / 100;
    adv += letterSpacing16(span);  // XOReader: letter-spacing, as the renderer adds it
    // The setting does not change the space between words: tight letters
    // need it, or the words run together. placeLine ends a run at a space.
    if (cp == ' ' && params_.trackingPct != 0) adv -= trackingQ(span) * 4;
    if (prevCp != 0) {
      if (kerns) adv += kerning16For(prevCp, cp, sizePx, flags);
      if (crossesScripts(prevCp, cp)) adv += sizePx / 4 * 16;
      adv += compression(prevCp, cp, span, flags) * 16;
    }
    return adv;
  }

  int32_t compression(uint32_t prev, uint32_t cp, const Span& span) const { return compression(prev, cp, span, fontFlags(span)); }
  int32_t compression(uint32_t prev, uint32_t cp, const Span& span, uint8_t flags) const {
    const uint16_t sizePx = spanSizePx(span);
    return cjkCompression(prev, cp, sizePx, [&](uint32_t c) { return params_.fine != nullptr && params_.fine->inMiddle(c, sizePx, flags); });
  }

  int32_t kerning16For(uint32_t prevCp, uint32_t cp, uint16_t sizePx, uint8_t flags) const {
    return params_.fine != nullptr ? params_.fine->kerning16(prevCp, cp, sizePx, flags)
                                   : params_.font->kerning(prevCp, cp, sizePx, flags) * 16;
  }

  // Two letters in different elements move together only when one font draws
  // both, on one baseline: <abbr>G.</abbr>’s, but not a quote before an
  // italic letter. The measurement and emitSeg() must agree on it, or a line
  // ends beside its edge.
  bool sameFont(const Span& a, uint8_t extraA, const Span& b, uint8_t extraB) const {
    if (&a == &b) return extraA == extraB;
    constexpr uint8_t kLines = static_cast<uint8_t>(StyleUnderline | kStyleLineThrough);
    return ((a.flags | extraA) & ~kLines) == ((b.flags | extraB) & ~kLines) && a.vertShift == b.vertShift && spanSizePx(a) == spanSizePx(b);
  }

  static int32_t round16(int32_t v) { return v >= 0 ? (v + 8) >> 4 : -((-v + 8) >> 4); }

  // Width of parText_[from..to) with kerning, resetting kerning at `from`.
  int32_t measureRange(uint32_t from, uint32_t to) const {
    int32_t width = 0;
    uint32_t prev = 0;
    const Span* prevSpan = nullptr;
    uint8_t prevExtra = 0;
    uint32_t i = from;
    while (i < to) {
      const uint32_t charStart = i;
      const Span& span = spanAt(charStart);
      const uint8_t extra = focusExtra(charStart);
      if (charStart == span.start && span.marginBeforeRootPct > 0) {
        width += marginBeforePx(span) * 16;
        prev = 0;
      }
      const uint32_t cp = decodeShaped(to, i, span);
      width += advance16For(cp, prev, span, extra, prev == 0 || sameFont(*prevSpan, prevExtra, span, extra));
      prev = asLetter(cp, span);
      prevSpan = &span;
      prevExtra = extra;
    }
    return round16(width);
  }

  // Attempts to hyphenate the word starting at `wordStart` so that a prefix
  // (plus a hyphen) fits in `budget` measured from `lineStart`. Returns the
  // byte split position, or 0 if hyphenation does not help.
  uint32_t tryHyphenBreak(uint32_t lineStart, uint32_t wordStart, int32_t budget) {
    if (para_.preserved) return 0;  // XOReader: code
    if (params_.hyphenator == nullptr || !params_.hyphenator->ready()) return 0;
    uint32_t wordEnd = wordStart;
    uint32_t wordChars = 0;
    while (wordEnd < parLen_) {
      uint32_t next = wordEnd;
      const uint32_t cp = decodeUtf8(parText_, parLen_, next);
      if (!isHyphLetter(cp)) break;
      wordEnd = next;
      ++wordChars;
    }
    const uint32_t wordLen = wordEnd - wordStart;
    if (wordChars < 5 || spanAt(wordStart).noHyphens) return 0;

    uint8_t positions[16];
    const uint8_t n = params_.hyphenator->breakPositions(parText_ + wordStart, wordLen,
                                                         positions, sizeof(positions));
    if (n == 0) return 0;

    const int32_t prefixWidth = measureRange(lineStart, wordStart);
    const Span& span = spanAt(wordStart);
    const int32_t hyphenWidth =
        params_.font->advance('-', spanSizePx(span), span.flags);
    for (int i = n - 1; i >= 0; --i) {
      const uint32_t split = wordStart + positions[i];
      if (split <= lineStart) continue;
      const int32_t width = prefixWidth + measureRange(wordStart, split) + hyphenWidth;
      if (width <= budget) return split;
    }
    return 0;
  }

  // The indent of the first line. A negative one (a list number, a hanging
  // indent) is not wider than the space at its left: the first digit of
  // "1000." was outside the page.
  int32_t firstLineIndent(uint16_t sizePx) const {
    constexpr int32_t kEdge = 4;  // px between the text and the edge of the page
    const int32_t indent = para_.hangPx > 0 ? -para_.hangPx : static_cast<int32_t>(sizePx) * para_.textIndentPct / 100;
    const int32_t space = sheet_.marginLeft + para_.indentPx - kEdge;
    if (indent < 0) return -indent > space ? -(space > 0 ? space : 0) : indent;
    const int32_t line = sheet_.pageWidth - sheet_.marginLeft - sheet_.marginRight - para_.indentPx - para_.rightIndentPx;
    if (indent > 0 && line < sizePx * 8) {
      // A narrow column (a table cell): the first word is not cut for it.
      uint32_t end = 0;
      while (end < parLen_ && parText_[end] != ' ' && parText_[end] != '\n') ++end;
      const int32_t room = line - measureRange(0, end);
      if (room < indent) return room > 0 ? room : 0;
    }
    return indent > line * 6 / 10 ? (line > 0 ? line * 6 / 10 : 0) : indent;  // text stays on the line
  }

  // --- XOReader: text from right to left (UAX #9) ----------------------------
  bool bookRtl_ = false;   // the language of the book
  bool hasBidi_ = false;   // some characters of the paragraph stand from right to left
  bool hasForms_ = false;  // levels_ has forms of Arabic letters, and three bits for a level; else six
  uint8_t levelMask() const { return hasForms_ ? kBidiLevelMask : 0x3F; }
  static constexpr uint8_t kMaxDirMarks = 48;
  bidi::Mark* dirMarks_ = nullptr;  // from <span dir>, <bdi> and <bdo> in the paragraph; on the heap
  uint8_t dirMarkCount_ = 0;

  // The invisible signs U+200E, U+200F, U+202A to U+202E and U+2066 to U+2069;
  // `low`: the last 12 bits. 0 (left to right, as all text): no mark.
  static uint8_t directionSign(uint32_t low) {
    static constexpr uint8_t kEmbeddings[] = {bidi::kLRE, bidi::kRLE, bidi::kPDF, bidi::kLRO, bidi::kRLO};
    static constexpr uint8_t kIsolates[] = {bidi::kLRI, bidi::kRLI, bidi::kFSI, bidi::kPDI};
    return low == 0x00F ? bidi::kR : low >= 0x02A && low <= 0x02E ? kEmbeddings[low - 0x02A] : low >= 0x066 && low <= 0x069 ? kIsolates[low - 0x066] : 0;
  }
  void addDirMark(uint8_t kind) {
    if (kind == 0) return;
    if (dirMarks_ == nullptr) dirMarks_ = static_cast<bidi::Mark*>(malloc(kMaxDirMarks * sizeof(bidi::Mark)));
    if (dirMarks_ != nullptr && dirMarkCount_ < kMaxDirMarks) dirMarks_[dirMarkCount_++] = {static_cast<uint16_t>(parLen_), kind, bidi::Mark::kNoLevel};
  }
  // <span dir="rtl"> and others: their text is a unit for the text around it.
  void openDirection(const char* local, const char** atts, const CssDecl& decl) {
    const bool bdo = strcmp(local, "bdo") == 0, bdi = strcmp(local, "bdi") == 0;
    ElemState& state = stack_[stackTop_];
    const uint8_t attr = dirAttr(atts);
    if (attr == kDirUnset && !bdi && !bdo && (decl.unicodeBidi <= 0 || (decl.direction < 0 && decl.unicodeBidi != 3))) return;
    if (dirMarkCount_ + 6 > kMaxDirMarks || stackOverflow_ > 0) return;  // with room for the ends
    uint8_t dir = decl.direction >= 0 ? (decl.direction == 1 ? kDirRtl : kDirLtr) : attr;
    if (dir == kDirUnset || decl.unicodeBidi == 3) dir = kDirAuto;
    addDirMark(dir == kDirRtl ? bidi::kRLI : dir == kDirLtr ? bidi::kLRI : bidi::kFSI);
    state.dirMarks = 1;
    if ((bdo || decl.unicodeBidi == 2) && dir != kDirAuto) {
      addDirMark(dir == kDirRtl ? bidi::kRLO : bidi::kLRO);
      state.dirMarks = 2;
    }
  }
  void closeDirection() {
    if (stackOverflow_ > 0) return;
    const uint8_t marks = stack_[stackTop_].dirMarks;
    if (marks == 2) addDirMark(bidi::kPDF);
    if (marks > 0) addDirMark(bidi::kPDI);
  }
  static uint8_t dirAttr(const char** atts) {
    const char* v = attrLocal(atts, "dir");
    if (v == nullptr) return kDirUnset;
    return strcasecmp(v, "rtl") == 0 ? kDirRtl : strcasecmp(v, "ltr") == 0 ? kDirLtr : strcasecmp(v, "auto") == 0 ? kDirAuto : kDirUnset;
  }
  // The marks that are open at byte `at`, and those behind it, for the text from there on.
  uint8_t dirMarksFrom(uint32_t at, bidi::Mark* out, uint8_t most) const {
    uint8_t n = 0;
    for (uint8_t k = 0; k < dirMarkCount_; ++k) {
      const bidi::Mark& m = dirMarks_[k];
      if (m.at >= at) {
        if (n < most) out[n++] = {static_cast<uint16_t>(m.at - at), m.kind, bidi::Mark::kNoLevel};
        continue;
      }
      if (m.kind == bidi::kR) continue;
      const bool end = m.kind == bidi::kPDI || m.kind == bidi::kPDF;
      if (!end && n < most) out[n++] = {0, m.kind, bidi::Mark::kNoLevel};
      if (end && n > 0) --n;
    }
    return n;
  }
  void shiftDirMarks(uint32_t by) {
    if (dirMarkCount_ == 0) return;
    bidi::Mark kept[kMaxDirMarks];
    dirMarkCount_ = dirMarksFrom(by, kept, kMaxDirMarks);
    memcpy(dirMarks_, kept, dirMarkCount_ * sizeof(kept[0]));
  }

  // Whether the paragraph starts at the right. Without a word of the book about
  // it, most of its letters decide: "שלום means hello" is an English sentence.
  bidi::Base baseDirection() const {
    if (para_.dir == kDirRtl) return bidi::Base::Rtl;
    if (para_.dir == kDirLtr) return bidi::Base::Ltr;
    if (para_.dir == kDirAuto) return bidi::Base::Auto;
    uint32_t right = 0, left = 0;
    for (uint32_t i = 0; i < parLen_;) {
      const bidi::Class c = bidi::classOf(decodeUtf8(parText_, parLen_, i));
      if (c == bidi::kR || c == bidi::kAL) ++right;
      else if (c == bidi::kL) ++left;
    }
    return right > 0 && (right > left || (bookRtl_ && right * 4 > left)) ? bidi::Base::Rtl : bidi::Base::Ltr;
  }

  // Fills levels_ and paraRtl_. Nearly all paragraphs need only the first lines.
  void resolveDirection() {
    memset(levels_, 0, parLen_);
    hasBidi_ = hasForms_ = false;
    const bool rtlBefore = paraRtl_;
    paraRtl_ = false;
    bool marked = para_.dir == kDirRtl;
    for (uint8_t k = 0; k < dirMarkCount_ && !marked; ++k) marked = dirMarks_[k].kind == bidi::kRLI || dirMarks_[k].kind == bidi::kRLO || dirMarks_[k].kind == bidi::kRLE || dirMarks_[k].kind == bidi::kR;
    if (!marked && !bidi::needed(parText_, parLen_)) return;
    const bidi::Base base = continued_ && para_.dir != kDirAuto ? (rtlBefore ? bidi::Base::Rtl : bidi::Base::Ltr) : baseDirection();
    void* work = malloc(bidi::workBytes(parLen_, kMaxDirMarks));
    if (work == nullptr) {  // no memory: each letter from left to right, but in its place
      paraRtl_ = base == bidi::Base::Rtl;
      return;
    }
    // A line end (<br>) ends the paragraph for the direction.
    for (uint32_t from = 0; from < parLen_;) {
      uint32_t to = from;
      while (to < parLen_ && parText_[to] != '\n') ++to;
      bidi::Mark marks[kMaxDirMarks];
      uint8_t count = dirMarksFrom(from, marks, kMaxDirMarks);
      uint8_t first = 0, carried = count;  // the marks of this line; the ones before them are still open
      while (first < dirMarkCount_ && dirMarks_[first].at < from) ++first;
      carried = static_cast<uint8_t>(count - (dirMarkCount_ - first));
      while (count > 0 && marks[count - 1].at > to - from) --count;
      const uint8_t level = bidi::resolve(parText_ + from, to - from, base, marks, count, levels_ + from, work, kInlineBase, inlineCount_);
      for (uint8_t k = carried; k < count; ++k) {
        dirMarks_[first + k - carried].level = marks[k].level;
      }
      if (from == 0) paraRtl_ = level == 1;
      if (to < parLen_) levels_[to] = level;
      from = to + 1;
    }
    free(work);
    // There are few bits for a level. Without the ones that no character has,
    // few are left; two of the same direction give the same order as one.
    hasForms_ = false;
    // Only for a font with the joined letters as characters (CrossPoint makes such
    // files), and without the tables for the shaper.
    for (uint32_t i = 0; i < parLen_ && !hasForms_; ++i) hasForms_ = static_cast<uint8_t>(parText_[i]) - 0xD8u < 6;  // U+0600 to U+077F
    hasForms_ = hasForms_ && params_.font->covers(0xFE8E) && !params_.font->covers(letterKinds::shapedFonts(indicText::kArabic));
    const int most = levelMask();
    uint64_t used[2] = {};
    for (uint32_t i = 0; i < parLen_; ++i) used[levels_[i] >> 6 & 1] |= 1ull << (levels_[i] & 63);
    for (uint8_t k = 0; k < dirMarkCount_; ++k) {
      if (const uint8_t l = dirMarks_[k].level; l != bidi::Mark::kNoLevel) used[l >> 6 & 1] |= 1ull << (l & 63);
    }
    uint8_t dense[128];
    for (int l = 0, to = 0, last = 0; l < 128; ++l) {
      if ((used[l >> 6] >> (l & 63) & 1) != 0) {
        to += (l - last) & 1;
        last = l;
      }
      dense[l] = static_cast<uint8_t>(to <= most ? to : (most - 1) | (to & 1));
    }
    for (uint8_t k = 0; k < dirMarkCount_; ++k) {
      if (uint8_t& l = dirMarks_[k].level; l != bidi::Mark::kNoLevel) l = dense[l & 127];
    }
    for (uint32_t i = 0; i < parLen_; ++i) {
      levels_[i] = dense[levels_[i] & 127];
      hasBidi_ = hasBidi_ || levels_[i] != 0;
    }
    if (hasForms_) shapeArabic(parText_, parLen_, levels_, params_.font);
    // A line can end behind the Hebrew hyphen (U+05BE), as the newer rules of
    // Unicode (LB21a) and Hebrew books have it.
    for (uint32_t i = 2; i + 3 < parLen_; ++i) {
      if (static_cast<uint8_t>(parText_[i]) == 0xD6 && static_cast<uint8_t>(parText_[i + 1]) == 0xBE && bidi::isRtl(decodeAt(i + 2)) && breaks_[i + 1] == LINEBREAK_NOBREAK) {
        breaks_[i + 1] = LINEBREAK_ALLOWBREAK;
      }
    }
  }

  void measureParagraphLines() {
    lineCount_ = 0;
    set_linebreaks_utf8(reinterpret_cast<const utf8_t*>(parText_), parLen_, params_.language,
                        breaks_);
    resolveDirection();
    resolveHan();
    if (params_.focusReading) markFocusWords(parText_, parLen_, levels_);
    if (hasIndic_ && params_.fine != nullptr && indicReady()) findWords();

    // "ko-keep-all": word-unit breaking (CSS word-break: keep-all). UAX #14
    // allows breaks between Hangul syllables; this style demotes them so
    // Korean lines break only at spaces (libunibreak still sees "ko" for its
    // own tailoring — same suffix trick as "ja-strict").
    if (params_.language != nullptr) {
      const size_t langLen = strlen(params_.language);
      if (langLen >= 9 && strcmp(params_.language + langLen - 9, "-keep-all") == 0) {
        uint32_t i = 0;
        uint32_t prevCp = 0;
        uint32_t prevEnd = 0;
        while (i < parLen_) {
          const uint32_t cp = decodeUtf8(parText_, parLen_, i);
          if (prevEnd > 0 && isHangul(prevCp) && isHangul(cp) &&
              breaks_[prevEnd - 1] == LINEBREAK_ALLOWBREAK) {
            breaks_[prevEnd - 1] = LINEBREAK_NOBREAK;
          }
          prevCp = cp;
          prevEnd = i;
        }
      }
    }

    const int32_t baseMaxWidth =
        sheet_.pageWidth - sheet_.marginLeft - sheet_.marginRight - para_.indentPx - para_.rightIndentPx;
    // XOReader: white-space: nowrap: no break inside the span, unless it is
    // longer than a line.
    for (uint16_t s = 0; s < spanCount_; ++s) {
      if (!spans_[s].noWrap && spans_[s].combine == 0) continue;
      const uint32_t from = spans_[s].start, to = s + 1 < spanCount_ ? spans_[s + 1].start : parLen_;
      if (to < from + 2 || measureRange(from, to) > baseMaxWidth) continue;
      for (uint32_t k = from; k + 1 < to; ++k) {
        if (breaks_[k] == LINEBREAK_ALLOWBREAK && !(parText_[k] == ' ' && k == from)) breaks_[k] = LINEBREAK_NOBREAK;
      }
    }
    for (uint8_t k = 0; k < rubyCount_; ++k) {
      const uint32_t to = ruby_[k].to + (ruby_[k].pad > 0 ? 4u : 0u);
      for (uint32_t b = ruby_[k].from; b + 1 < to && b < parLen_; ++b) {
        if (breaks_[b] == LINEBREAK_ALLOWBREAK) breaks_[b] = LINEBREAK_NOBREAK;
      }
    }
    const uint16_t sizePx = paragraphSizePx();
    const int32_t textIndentPx = firstLineIndent(sizePx);
    if (hasIndic_) {  // the narrowest line
      shapeIndic(baseMaxWidth - float_[0].w - float_[1].w - (para_.dropCapCp != 0 ? para_.dropCapW : textIndentPx > 0 && !continued_ ? textIndentPx : 0));
    }

    uint32_t lineStart = 0;
    uint32_t i = 0;
    int32_t lineWidth = 0;
    int32_t lineWidth16 = 0;
    uint32_t prevCp = 0;
    const Span* prevSpan = nullptr;  // of prevCp
    uint8_t prevExtra = 0;
    uint32_t lastBreakEnd = 0;
    uint32_t wordStart = 0;
    // The line's width without the spaces at its end (1/16 px): now, and at
    // the last break opportunity. So a line is not measured a second time.
    int32_t inkWidth16 = 0;
    int32_t breakInkWidth16 = 0;

    const int16_t lineHeight = lineHeightFor(gridPx_);
    lineLeft_ = lineRight_ = 0;
    uint32_t insetLine = UINT32_MAX;
    // Even lines (below): the words of a justified paragraph, with their
    // places on one endless line (1/16 px).
    const bool even = params_.evenLines && para_.align == TextAlign::Justify && !para_.preserved && evenWords();
    wordCount_ = 0;
    wordsFrom_ = 0;
    wordsLine_ = 0;
    wordCut_ = false;
    bool wordsOk = even;
    int32_t endless16 = 0, endlessInk16 = 0;
    uint16_t spaces = 0;
    const auto lineMax = [&](uint32_t line) {
      const int32_t y = pageY_ + static_cast<int32_t>(line) * lineHeight;
      return baseMaxWidth - (floatOn(0, y) ? float_[0].w : 0) - (floatOn(1, y) ? float_[1].w : 0) -
             (para_.dropCapCp != 0 ? (line < para_.dropCapBeside ? para_.dropCapW : 0) : (line == 0 && !continued_ ? textIndentPx : 0));
    };
    // A long paragraph: the complete lines so far. Their words go.
    const auto evenSoFar = [&] {
      uint16_t done = 0;
      while (done < wordCount_ && words_[done].end <= lineStart) ++done;
      if (done == 0 || lineCount_ <= wordsLine_) return false;
      const uint16_t all = wordCount_;
      wordCount_ = done;
      evenLines(lineMax, false);
      const Word last = words_[done - 1];
      memmove(words_, words_ + done, (all - done) * sizeof(Word));
      wordCount_ = static_cast<uint16_t>(all - done);
      for (uint16_t k = 0; k < wordCount_; ++k) {
        words_[k].ink16 -= last.next16;
        words_[k].next16 -= last.next16;
        words_[k].spaces = static_cast<uint16_t>(words_[k].spaces - last.spaces);
      }
      endless16 -= last.next16;
      endlessInk16 -= last.next16;
      spaces = static_cast<uint16_t>(spaces - last.spaces);
      wordsFrom_ = lineStart;
      wordsLine_ = lineCount_;
      return true;
    };
    while (i < parLen_ && lineCount_ + 1 < kMaxLinesPerPar) {
      if (insetLine != lineCount_ && (float_[0].w > 0 || float_[1].w > 0)) {
        insetLine = lineCount_;
        const int32_t y = pageY_ + static_cast<int32_t>(lineCount_) * lineHeight;
        lineLeft_ = floatOn(0, y) ? float_[0].w : 0;
        lineRight_ = floatOn(1, y) ? float_[1].w : 0;
      }
      const int32_t maxWidth =
          baseMaxWidth - lineLeft_ - lineRight_ - (para_.dropCapCp != 0 ? (lineCount_ < para_.dropCapBeside ? para_.dropCapW : 0)
                                               : (lineCount_ == 0 && !continued_ ? textIndentPx : 0));
      const uint32_t charStart = i;
      const Span& shapeSpan = spanAt(charStart);
      const uint32_t cp = decodeShaped(parLen_, i, shapeSpan);
      const int32_t leadingMargin =
          charStart == shapeSpan.start ? marginBeforePx(shapeSpan) : 0;
      // XOReader: add 1/16 px advances; the whole-pixel step is the change
      // of the rounded line width.
      const uint8_t extra = focusExtra(charStart);
      if (leadingMargin > 0) prevCp = 0;
      const int32_t adv16 =
          leadingMargin * 16 + advance16For(cp, prevCp, shapeSpan, extra,
                                            prevCp == 0 || sameFont(*prevSpan, prevExtra, shapeSpan, extra));
      const int32_t adv = round16(lineWidth16 + adv16) - round16(lineWidth16);

      // A space at the end of a line needs no room.
      if (cp != '\n' && cp != ' ' && lineWidth + adv > maxWidth && charStart > lineStart) {
        // Try a hyphen inside the overflowing word first; it beats breaking
        // at the previous space when it fits meaningfully more text.
        uint32_t breakEnd = 0;
        uint8_t flags = 0;
        int32_t width16 = kMeasure;
        const uint32_t hyphenAt =
            tryHyphenBreak(lineStart, wordStart > lineStart ? wordStart : lineStart, maxWidth);
        if (hyphenAt > lineStart &&
            (lastBreakEnd <= lineStart || hyphenAt > lastBreakEnd)) {
          breakEnd = hyphenAt;
          flags = kLineHyphen;
        } else if (lastBreakEnd > lineStart) {
          breakEnd = lastBreakEnd;
          if (lastBreakShy_) flags = kLineHyphen;
          if (wordCount_ > 0) {
            endless16 = endlessInk16 = words_[wordCount_ - 1].next16;
            spaces = words_[wordCount_ - 1].spaces;
          }
          width16 = breakInkWidth16;
        } else {
          breakEnd = charStart;  // force mid-word, no opportunity at all
          wordCut_ = true;
          width16 = inkWidth16;
        }
        if (flags != 0 || breakEnd != lastBreakEnd) wordsOk = false;  // a hyphen, or a word longer than the line
        recordLine(lineStart, breakEnd, flags, width16);
        inkWidth16 = 0;
        lineStart = breakEnd;
        while (lineStart < parLen_ && parText_[lineStart] == ' ') ++lineStart;
        i = lineStart;
        lineWidth = 0;
        lineWidth16 = 0;
        prevCp = 0;
        lastBreakEnd = 0;
        wordStart = lineStart;
        continue;
      }
      lineWidth += adv;
      lineWidth16 += adv16;
      prevCp = asLetter(cp, shapeSpan);
      prevSpan = &shapeSpan;
      prevExtra = extra;
      if (cp != ' ' && cp != '\n') inkWidth16 = lineWidth16;
      if (wordsOk) {
        endless16 += adv16;
        if (cp == ' ') ++spaces;
        else if (cp != '\n') endlessInk16 = endless16;
        if (isCjk(cp)) wordsOk = false;  // its gaps are between all characters
      }

      const char brk = breaks_[i - 1];  // opportunity after this character
      if (brk == LINEBREAK_MUSTBREAK) {
        recordLine(lineStart, i, kLineLast, inkWidth16);
        if (wordsOk) {
          addWord(i, endlessInk16, endless16, spaces);
          evenLines(lineMax, true);
        }
        wordsOk = even;
        wordCount_ = 0;
        wordsFrom_ = i;
        wordsLine_ = lineCount_;
        endless16 = endlessInk16 = 0;
        spaces = 0;
        inkWidth16 = 0;
        lineStart = i;
        lineWidth = 0;
        lineWidth16 = 0;
        prevCp = 0;
        lastBreakEnd = 0;
        wordStart = i;
      } else if (brk == LINEBREAK_ALLOWBREAK) {
        lastBreakEnd = i;
        breakInkWidth16 = inkWidth16;
        lastBreakShy_ = cp == 0xAD;  // breaking here must render a hyphen
        if (wordsOk && wordGapAt(i)) ++spaces;
        if (wordsOk && !lastBreakShy_) {
          if (wordCount_ + 2 >= kMaxWords) {
            wordsOk = evenSoFar();
          }
          if (wordsOk) addWord(i, endlessInk16, endless16, spaces);
        }
        wordStart = i;
        while (wordStart < parLen_ && parText_[wordStart] == ' ') ++wordStart;
      }
    }
    restFrom_ = 0;
    if (i < parLen_ && lineStart > 0) {  // no more lines: the rest is the next part
      if (wordsOk) evenSoFar();
      restFrom_ = lineStart;
      return;
    }
    if (lineStart < parLen_) {
      if (wordsOk && keepLastLine_) {  // the last line is for the next part
        evenSoFar();
        wordsOk = false;
      }
      recordLine(lineStart, parLen_, kLineLast, inkWidth16);
      if (wordsOk) {
        addWord(parLen_, endlessInk16, endless16, spaces);
        evenLines(lineMax, true);
      }
    }
    if (lineCount_ > 0) lines_[lineCount_ - 1].flags |= kLineLast;
  }

  // --- XOReader: even lines ---------------------------------------------------
  // The pass above fills one line after the other. In justified text that
  // gives lines with wide gaps next to tight ones. With the places of the
  // words known, this chooses all breaks of the paragraph together, for the
  // smallest sum of costs; the cost of a line grows with its gaps. It never
  // takes more lines.
  struct Word {
    uint32_t cost;     // of the best breaks up to this word
    int32_t ink16;     // the end of the word, and the start of the next one
    int32_t next16;
    uint16_t end;      // in parText_
    uint16_t spaces;   // up to the start of the next word
    uint16_t from;     // the first word of its line, in the best breaks
    uint8_t line;      // how many lines the best breaks have
  };
  static constexpr uint16_t kMaxWords = 200;
  Word* words_ = nullptr;  // on the heap, 4 KB: the layout's own memory has no room
  bool wordsTried_ = false;
  bool wordCut_ = false;    // a word was wider than its line
  uint16_t wordCount_ = 0;
  uint32_t wordsFrom_ = 0;  // where the first of these words starts
  uint32_t wordsLine_ = 0;  // and its line

  bool evenWords() {
    if (!wordsTried_) {
      wordsTried_ = true;
      words_ = static_cast<Word*>(malloc(kMaxWords * sizeof(Word)));
    }
    return words_ != nullptr;
  }
  bool dashAt(uint32_t at) const {  // an en or em dash
    return at + 2 < parLen_ && static_cast<uint8_t>(parText_[at]) == 0xE2 && static_cast<uint8_t>(parText_[at + 1]) == 0x80 &&
           (static_cast<uint8_t>(parText_[at + 2]) == 0x93 || static_cast<uint8_t>(parText_[at + 2]) == 0x94);
  }
  void addWord(uint32_t end, int32_t ink16, int32_t next16, uint16_t spaces) {
    if (wordCount_ > 0 && words_[wordCount_ - 1].end == end) return;
    if (wordCount_ >= kMaxWords) return;
    words_[wordCount_++] = {0, ink16, next16, static_cast<uint16_t>(end), spaces, 0, 0};
  }

  // `last`: the last line ends the paragraph, so it may be short.
  template <typename LineMax>
  void evenLines(LineMax lineMax, bool last) {
    const uint32_t before = lineCount_ - wordsLine_;
    if (before < (last ? 3u : 2u) || wordCount_ < 3) return;  // two lines: the first one is full, nothing to choose
    const Span& span = spanAt(wordsFrom_);
    const int32_t space16 = advance16For(' ', 0, span);
    if (space16 <= 0) return;
    for (uint16_t w = 0; w < wordCount_; ++w) {
      Word& word = words_[w];
      word.cost = UINT32_MAX;
      for (int32_t f = w; f >= 0; --f) {
        // The line with the words f to w.
        const int32_t start16 = f > 0 ? words_[f - 1].next16 : 0;
        if (f > 0 && words_[f - 1].cost == UINT32_MAX) continue;
        const uint8_t line = f > 0 ? words_[f - 1].line : 0;
        const int32_t slack16 = lineMax(wordsLine_ + line) * 16 + 7 - (word.ink16 - start16);
        if (slack16 < 0) {
          if (word.ink16 - start16 > (lineMax(wordsLine_) + para_.dropCapW) * 16 * 2) break;
          if (line > 0 || f == 0) break;
          continue;
        }
        uint32_t cost = 0;
        if (!last || w + 1 < wordCount_) {
          const uint32_t gaps = f < w ? static_cast<uint32_t>(words_[w - 1].spaces - (f > 0 ? words_[f - 1].spaces : 0)) : 0;
          // The added space for each gap, in 1/16 of a normal space.
          uint32_t added = static_cast<uint32_t>(slack16) * 16u / (static_cast<uint32_t>(space16) * (gaps > 0 ? gaps : 1u));
          if (added > 400) added = 400;
          cost = (added * added * (16 + added) >> 8) + 4;
          if (gaps == 0) cost = cost * 2 + 300000;  // one word: its right edge cannot be even, so any gap is better
          if (dashAt(word.end)) cost += 300;  // the next line would start with a dash
        } else if (word.ink16 - start16 < space16 * 6) {
          cost = 24;  // a very short last line
        }
        const uint32_t sum = cost + (f > 0 ? words_[f - 1].cost : 0);
        if (sum < word.cost) {
          word.cost = sum;
          word.from = static_cast<uint16_t>(f);
          word.line = static_cast<uint8_t>(line + 1);
        }
      }
    }
    const Word& end = words_[wordCount_ - 1];
    if (end.cost == UINT32_MAX || end.line != before) return;
    // The first word of each line, from the last line to the first.
    const uint8_t endFlags = lines_[lineCount_ - 1].flags;
    bool same = true;
    uint16_t w = static_cast<uint16_t>(wordCount_ - 1);
    for (uint32_t line = before; line-- > 0;) {
      const uint16_t from = words_[w].from;
      LineRec& rec = lines_[wordsLine_ + line];
      const uint32_t start = from > 0 ? words_[from - 1].end : wordsFrom_;
      if (line > 0 && rec.start != start) same = false;
      words_[line].cost = w;  // the line's last word (line <= w always)
      if (from == 0) break;
      w = static_cast<uint16_t>(from - 1);
    }
    if (same) return;
    lineCount_ = wordsLine_;
    uint16_t from = 0;
    for (uint32_t line = 0; line < before; ++line) {
      const auto to = static_cast<uint16_t>(words_[line].cost);
      const int32_t start16 = from > 0 ? words_[from - 1].next16 : 0;
      const int32_t y = pageY_ + static_cast<int32_t>(lineCount_) * lineHeightFor(gridPx_);
      lineLeft_ = floatOn(0, y) ? float_[0].w : 0;
      lineRight_ = floatOn(1, y) ? float_[1].w : 0;
      recordLine(from > 0 ? words_[from - 1].end : wordsFrom_, words_[to].end, line + 1 == before ? endFlags : 0,
                 words_[to].ink16 - start16);
      from = static_cast<uint16_t>(to + 1);
    }
  }

  int16_t lineLeft_ = 0, lineRight_ = 0;  // floats beside the line that is measured
  static constexpr int32_t kMeasure = INT32_MIN;  // recordLine: measure the line
  // width16: the line's width without its end spaces, when it is known.
  void recordLine(uint32_t start, uint32_t end, uint8_t flags, int32_t width16) {
    while (end > start && (parText_[end - 1] == ' ' || parText_[end - 1] == '\n')) --end;
    LineRec& rec = lines_[lineCount_++];
    rec.start = static_cast<uint16_t>(start);
    rec.end = static_cast<uint16_t>(end);
    rec.flags = flags;
    rec.spaceCount = 0;
    rec.cjkGaps = 0;
    rec.hangulGaps = 0;
    rec.above = rec.below = 0;
    rec.left = lineLeft_;
    rec.right = lineRight_;
    uint32_t prev = 0;
    uint32_t i = start;
    while (i < end) {
      const uint32_t at = i;
      const uint32_t cp = decodeUtf8(parText_, end, i);
      if (const Inline* image = inlineFor(cp)) {
        const int32_t above = image->up - baselineOffset(gridPx_);
        const int32_t below = image->h - image->up - (lineHeightFor(gridPx_) - baselineOffset(gridPx_));
        if (above > rec.above) rec.above = static_cast<int16_t>(above);
        if (below > rec.below) rec.below = static_cast<int16_t>(below);
      }
      const Span& here = spanAt(at);
      if (cp == ' ') {
        ++rec.spaceCount;
      } else if (here.combine != 0 && at > here.start) {
        continue;  // no gap between combined letters
      } else if (prev != 0 && isCjk(prev) && isCjk(asLetter(cp, here)) &&
                 compression(prev, cp, here) == 0) {  // compressed pairs don't stretch
        if (isHangul(prev) && isHangul(cp)) ++rec.hangulGaps;
        else ++rec.cjkGaps;
      }
      prev = asLetter(cp, here);
    }
    // The marks of text-emphasis need room, as a reading does.
    for (uint16_t k = 0; k < spanCount_; ++k) {
      if (spans_[k].start >= end || (k + 1 < spanCount_ && spans_[k + 1].start <= start)) continue;
      const uint8_t marks = marksOf(spans_[k]);
      if (marks == 0) continue;
      const int32_t size = spanSizePx(spans_[k]), offset = baselineOffset(gridPx_);
      const int32_t above = size * emphasis::kAbovePct / 100 - offset, below = size * emphasis::kBelowPct / 100 - (lineHeightFor(gridPx_) - offset);
      if ((marks & emphasis::kUnder) == 0 && above > rec.above) rec.above = static_cast<int16_t>(above);
      if ((marks & emphasis::kUnder) != 0 && below > rec.below) rec.below = static_cast<int16_t>(below);
    }
    for (uint8_t k = 0; k < rubyCount_; ++k) {
      if (ruby_[k].from < start || ruby_[k].from >= end) continue;
      const int32_t above = rubyAbove(ruby_[k]);
      if (above > rec.above) rec.above = static_cast<int16_t>(above);
    }
    const int32_t width = width16 != kMeasure ? round16(width16) : measureRange(start, end);
    rec.naturalWidth = static_cast<int16_t>(width < INT16_MAX ? width : INT16_MAX);
#if defined(XO_CHECK_WIDTHS)
    if (rec.naturalWidth != measureRange(start, end)) {
      fprintf(stderr, "[width] line %u-%u: %d, measured %d\n", start, end, rec.naturalWidth, measureRange(start, end));
    }
#endif
    if (flags & kLineHyphen) {
      const Span& span = spanAt(end > start ? end - 1 : start);
      rec.naturalWidth = static_cast<int16_t>(rec.naturalWidth + params_.font->advance('-', spanSizePx(span), span.flags));
    }
  }

  // --- place phase -------------------------------------------------------------

  // Places the paragraph. One with more lines than lines_ holds (a long one in
  // a narrow column, or with large text) goes to the page in parts.
  void flushParagraph() {
    ++paraParts_;
    for (;;) {
      ParaStyle style = para_;
      restFrom_ = 0;
      flushPart();
      if (restFrom_ == 0 || parLen_ == 0 || failed_ || stopParse) return;
      style.spaceBeforePct = 0;
      style.sizePct = para_.sizePct;  // a heading can have smaller letters now
      para_ = style;
      continued_ = true;
    }
  }
  uint32_t restFrom_ = 0;  // the text that is left when lines_ is full; 0: none

  void flushPart() {
    if (parLen_ == 0) {
      continued_ = false;
      return;
    }
    if (preservedLen_ == parLen_) {
      // Only preserved white space, as between the blocks in a pre-wrap
      // container: no empty lines from it.
      parLen_ = preservedLen_ = 0;
      spanCount_ = 0;
      pendingSpace_ = false;
      return;
    }
    if (inlineCount_ == 1 && parLen_ >= 4 && parLen_ <= 5 && markerEnd_ == 0) {
      // Only an image, and perhaps a space: a block.
      uint32_t at = 0;
      if (const Inline* image = inlineFor(decodeUtf8(parText_, parLen_, at))) {
        if (at == parLen_ || parText_[at] == ' ') {
          const Inline only = *image;
          parLen_ = 0;
          spanCount_ = inlineCount_ = genCount_ = rubyCount_ = 0;
          rubyPoolUsed_ = rubyPoolShown_ = 0;
          pendingSpace_ = false;
          placeImage(only.hash, only.w, only.h, only.ownTop);
          continued_ = false;
          return;
        }
      }
    }
    const uint16_t sizePx = paragraphSizePx();
    // One line height for the whole paragraph, so that lines keep their
    // distance: from the paragraph's font size, or from a larger one when
    // most of the text has it (XOReader: books from converters put the text
    // of a paragraph in a larger span). A few larger words change nothing.
    gridPx_ = sizePx;
    {
      uint32_t larger = 0;
      uint16_t size = sizePx;
      for (uint16_t s = 0; s < spanCount_; ++s) {
        const uint32_t end = s + 1 < spanCount_ ? spans_[s + 1].start : parLen_;
        const uint16_t px = spanSizePx(spans_[s]);
        if (px <= sizePx || end <= spans_[s].start) continue;
        larger += end - spans_[s].start;
        if (px > size) size = px;
      }
      if (larger * 2 > parLen_) gridPx_ = size;
    }
    int16_t lineHeight = lineHeightFor(gridPx_);
    const int32_t before = pendingSpaceBeforePx();
    lastBlock_ = mark();
    lastBlock_.place = placeOf(0);  // its text is read already
    advanceY(spaceBefore(before > carryBeforePx_ ? before : carryBeforePx_, sizePx / 4));
    carryBeforePx_ = 0;
    para_.spaceBeforePct = 0;  // used; a following latch must not carry it again
    noteTop();

    // XOReader: a drop cap takes the paragraph's first letter out of the
    // text (the spans after it move back with it).
    if (para_.dropCapPct != 0 && para_.dropCapCp == 0 && !continued_ && parLen_ > 0 && spanCount_ > 0 &&
        dropCapMetrics(sizePx, lineHeight)) {
      uint32_t at = 0;
      uint32_t letterAt = 0;
      uint32_t cp = decodeUtf8(parText_, parLen_, at);
      if (opensText(cp) && at < parLen_) {
        uint32_t after = at;
        const uint32_t letter = decodeUtf8(parText_, parLen_, after);
        if (letter != '\n' && letter != ' ' && letter != 0xA0 && inlineFor(letter) == nullptr) {
          para_.dropCapBefore = cp;
          cp = letter;
          letterAt = at;
          at = after;
        }
      }
      // "A lamp": the space is part of the distance to the letter. In the
      // line it would count for the width, and the line would end too early.
      while (cp != '\n' && at + 1 < parLen_ && parText_[at] == ' ') ++at;
      // A letter that belongs together with the next ones has no drop cap: a
      // syllable of an Indic script, a Thai letter, a letter with a separate mark.
      uint32_t behind = at;
      const uint32_t next = at < parLen_ ? decodeUtf8(parText_, parLen_, behind) : 0;
      // Arabic letters join: a large one would break its word.
      const bool alone = bidi::classOf(next) != bidi::kNSM && bidi::classOf(cp) != bidi::kAL && !(cp >= 0x0900 && cp <= 0x109F) && !(cp >= 0x1780 && cp <= 0x17FF) && !indicText::isShared(cp) && !joinsBefore(next) && !indicText::isJoiner(next);
      if (cp != '\n' && at < parLen_ && next != '\n' && next != ' ' && alone) {  // alone on its line ("A<br/>"): no text stands beside it
        para_.dropCapCp = cp;
        // Text from ::before has no place.
        dropCapNoPlace_ = inGenerated(letterAt) ? 2 : letterAt > 0 && inGenerated(0) ? 1 : 0;
        dropCapPlace_ = placeOf(dropCapNoPlace_ == 2 ? at : dropCapNoPlace_ == 1 ? letterAt : 0);
        const uint32_t used = placeOf(at) - paraPlace_;  // characters of the source
        dropCapJoined_ = static_cast<uint8_t>(joinedIn(letterAt, at - letterAt));
        uint8_t gens = 0;
        for (uint8_t k = 0; k < genCount_; ++k) {
          if (gen_[k].to <= at) continue;
          gen_[gens++] = {static_cast<uint16_t>(gen_[k].from > at ? gen_[k].from - at : 0), static_cast<uint16_t>(gen_[k].to - at)};
        }
        genCount_ = gens;
        shiftRuby(at);
        uint16_t steps = 1;
        for (uint16_t k = 1; k < placeStepCount_; ++k) {
          if (placeSteps_[k].at > at) placeSteps_[steps++] = {static_cast<uint16_t>(placeSteps_[k].at - at), placeSteps_[k].add};
        }
        placeStepCount_ = steps;
        placeSteps_[0].add = static_cast<uint16_t>(used < 0xFFFF ? used : 0xFFFF);
        shiftJoined(at);
        shiftDirMarks(at);
        memmove(parText_, parText_ + at, parLen_ - at);
        memmove(levels_, levels_ + at, parLen_ - at);
        parLen_ -= at;
        for (uint16_t k = 1; k < spanCount_; ++k) {
          spans_[k].start = static_cast<uint16_t>(spans_[k].start > at ? spans_[k].start - at : 0);
        }
      } else {
        para_.dropCapBefore = 0;
      }
    }
    // The letter's width plus a quarter em is the indent of the lines beside it.
    int16_t capAbove = 0;  // what it needs above the first line: the marks of Ế
    if (para_.dropCapCp != 0) {
      para_.dropCapBeside = para_.dropCapLines;
      int16_t above = 0, below = 0;
      if (params_.fine != nullptr && params_.fine->glyphExtent(para_.dropCapCp, para_.dropCapPx, para_.baseFlags, &above, &below)) {
        const int32_t base = baselineOffset(gridPx_) + (para_.dropCapLines - 1) * lineHeight;
        if (above > base) capAbove = static_cast<int16_t>(above - base);
        // The tail of J and Q, the dot of Ậ: do they reach the letters of the line below?
        if (below + 2 > lineHeight - params_.fine->capHeight(sizePx, para_.baseFlags)) ++para_.dropCapBeside;
      }
      const auto wide = [&](uint32_t cp) -> int32_t {
        if (cp == 0) return 0;
        return vertical_ && params_.fine != nullptr ? round16(params_.fine->advance16(vertical::number(cp, true), para_.dropCapPx, para_.baseFlags))
                                                    : params_.font->advance(cp, para_.dropCapPx, para_.baseFlags);
      };
      para_.dropCapW = static_cast<int16_t>(wide(para_.dropCapBefore) + wide(para_.dropCapCp) +
                                            sizePx / 4);
    }
    placeFloats();
    // A float that leaves too little space for text: go below it.
    if (floatOn(0, pageY_) || floatOn(1, pageY_)) {
      const int32_t left = sheet_.pageWidth - sheet_.marginLeft - sheet_.marginRight - para_.indentPx - para_.rightIndentPx -
                           (floatOn(0, pageY_) ? float_[0].w : 0) - (floatOn(1, pageY_) ? float_[1].w : 0);
      if (left < sizePx * 5) clearFloats();
    }
    measureParagraphLines();
    // A word of a heading that is wider than the line: smaller letters, but
    // not smaller than the text. A screen cannot show it past the edge, and
    // "Introducti-on" is worse.
    for (int k = 0; k < 6 && wordCut_ && gridPx_ > params_.baseSizePx && !para_.preserved; ++k) {
      const auto smaller = [](uint16_t pct) { return static_cast<uint16_t>(pct * 7 / 8 > 100 ? pct * 7 / 8 : pct > 100 ? 100 : pct); };
      for (uint16_t n = 0; n < spanCount_; ++n) spans_[n].sizePct = smaller(spans_[n].sizePct);
      para_.sizePct = smaller(para_.sizePct);
      gridPx_ = sizePxForPct(smaller(static_cast<uint16_t>(gridPx_ * 100 / params_.baseSizePx)));
      lineHeight = lineHeightFor(gridPx_);
      measureParagraphLines();
    }
    // A book can set a line height that is smaller than its letters, often for
    // a heading of one line. With more lines, the letters would lie over each
    // other.
    const uint16_t least = para_.lineHeightPct > 0 && (lineCount_ > 1 || restFrom_ > 0 || continued_) ? leastLineHeight() : 0;
    if (para_.lineHeightPct < least) {
      para_.lineHeightPct = least;
      lineHeight = lineHeightFor(gridPx_);
      if (float_[0].w > 0 || float_[1].w > 0) measureParagraphLines();  // their lines are at other heights
    }
    roomForScripts(lineHeight);
    if (lineCount_ > 0 && lines_[0].above < capAbove) lines_[0].above = capAbove;
    dropCapBottomY_ = -1;
    uint32_t keepFrom = parLen_;
    if (restFrom_ > 0) keepFrom = restFrom_;
    else if (keepLastLine_ && lineCount_ > 1) keepFrom = lines_[--lineCount_].start;

    uint32_t idx = 0;
    // It moved to a new page and nothing is placed there yet. It does not move
    // again: the new page can have content too (a repeated table header), and
    // it would go on for ever.
    bool moved = false;
    while (idx < lineCount_ && !failed_ && !stopParse) {
      const int32_t availPx = (sheet_.pageHeight - sheet_.marginBottom) - pageY_;
      uint32_t avail = 0;
      for (int32_t used = 0; idx + avail < lineCount_; ++avail) {
        const LineRec& rec = lines_[idx + avail];
        used += lineHeight + rec.above + rec.below;
        if (used > availPx) break;
      }
      const uint32_t remaining = lineCount_ - idx;
      const bool hasContent = runCount_ > 0 || pageY_ > sheet_.marginTop;

      // A drop cap needs its lines on this page, also when the paragraph has fewer.
      if (idx == 0 && !moved && para_.dropCapCp != 0 && hasContent && availPx < para_.dropCapLines * lineHeight + capAbove) {
        moved = true;
        emitPage();
        continue;
      }
      if (avail == 0) {
        if (hasContent && !moved) {
          moved = true;
          emitPage();
          continue;
        }
        avail = 1;  // a line that is higher than the page: better too high than lost
      }
      uint32_t take = avail < remaining ? avail : remaining;

      // Widow control first: never carry a runt to the next page, shrinking
      // this page's share if needed. Then orphan control on the result: if
      // the shrunken share would leave a runt at this page's bottom, push the
      // whole paragraph to the next page instead. (A 3-line paragraph with
      // 2 lines of room goes 0+3, not 2+1 or 1+2.)
      const uint32_t widows = para_.widows > 0 ? para_.widows : vertical_ ? 1 : params_.widowLines;  // no such rule in vertical text
      const uint32_t orphans = para_.orphans > 0 ? para_.orphans : vertical_ ? 1 : params_.orphanLines;
      while (take < remaining && remaining - take < widows && take > 1) --take;
      if (idx == 0 && !moved && take < remaining && take < orphans && hasContent && pageY_ > sheet_.marginTop) {
        moved = true;
        emitPage();
        continue;
      }

      bool full = false;
      for (uint32_t l = 0; l < take && !failed_ && !stopParse; ++l) {
        placeIdx_ = idx + l;
        // A page has a limit of words. The line that is too much goes whole, and
        // the page after it gets as many lines as have room there.
        const LineRec& line = lines_[idx + l];
        if (runCount_ > 0 && (runCount_ + wordsOf(line) > kMaxRunsPerPage || (hasIndic_ && pageArena_.mark() + shapedBytes(line) > kPageArenaCap))) {
          full = true;
          take = l;
          break;
        }
        placeLine(lines_[idx + l], sizePx, lineHeight, idx + l == 0);
      }
      if (keepDepth_ == 0) keep_.on = false;  // the block before has its next lines
      idx += take;
      moved = false;
      if ((full || idx < lineCount_) && !stopParse) emitPage();
    }
    // XOReader: the next block starts below a drop cap taller than the paragraph.
    if (dropCapBottomY_ >= 0 && dropCapPage_ == pageCount_ && pageY_ < dropCapBottomY_) {
      pageY_ = static_cast<int16_t>(dropCapBottomY_);
    }

    // XOReader: the bottom margin is carried, so it collapses with the next
    // block's top margin (the larger wins, as in CSS) and is dropped at a
    // page break. It was added at once, so margins added up (SE copyright
    // page: 2 em between paragraphs instead of 1 em).
    if (restFrom_ == 0) {
      int32_t after = static_cast<int32_t>(sizePx) * para_.spaceAfterPct * params_.paragraphSpacingPct / 10000;
      const int32_t gap = static_cast<int32_t>(lineHeight) * para_.gapPct / 100;
      if (gap > after) after = gap;
      if (after > carryBeforePx_) carryBeforePx_ = after;
    }
    preservedLen_ = 0;
    markerEnd_ = 0;
    if (keepFrom < parLen_) {
      moveTextToStart(keepFrom);
      return;  // flushAndContinue does the rest
    }
    parLen_ = 0;
    dirMarkCount_ = 0;
    genCount_ = 0;
    inlineCount_ = 0;
    rubyCount_ = 0;
    rubyPoolUsed_ = rubyPoolShown_ = 0;
    rubyBase_ = kNoRuby;
    spanCount_ = 0;
    pendingMarginRootPct_ = 0;
    pendingSpace_ = false;
    continued_ = false;
  }

  // At most as many runs as this line needs on the page.
  uint32_t wordsOf(const LineRec& rec) const {
    uint32_t places;
    uint32_t count = 2u + rec.spaceCount + rec.cjkGaps + rec.hangulGaps + shapedIn(rec.start, rec.end, &places);
    for (uint16_t k = 0; k < spanCount_; ++k) count += spans_[k].start > rec.start && spans_[k].start < rec.end;
    for (uint8_t k = 0; k < rubyCount_; ++k) count += ruby_[k].from >= rec.start && ruby_[k].from < rec.end ? 3 : 0;
    return count < 64 ? count : 64;
  }

  // What the text of a line with shaped words takes in the page, at most.
  uint32_t shapedBytes(const LineRec& rec) const {
    uint32_t need = (rec.end - rec.start) * 2u + wordsOf(rec) * 8u;
    for (uint32_t k = 0; indic_ != nullptr && k < indic_->count && indic_->words[k].from < rec.end; ++k) {
      if (indic_->words[k].from >= rec.start) need += indic_->words[k].bytes4 * 4u;
    }
    return need;
  }

  // One visual segment of a line: same span, same bidi level, no interior
  // adjustable gap. Collected logically, then reordered per UAX #9 L2.
  struct Seg {
    uint32_t start;
    uint32_t end;
    const Span* span;
    uint8_t level;
    bool gapBefore;       // an adjustable gap (space/CJK boundary) precedes it
    bool spaceBefore;     // that gap includes a real space advance
    bool scriptGap;       // quarter-em CJK/Latin air precedes it
    bool compressBefore;  // punctuation pair: half an em comes OUT before it
    uint8_t extraFlags;   // style added beyond the span's (focus-reading bold)
    const Span* spaceSpan;  // the style of the space before it: its width was measured with it
    bool touches = false;   // a word of a script without spaces is directly before it
  };

  void placeLine(const LineRec& rec, uint16_t sizePx, int16_t lineHeight, bool firstLine) {
    if (rec.end == rec.start) {  // blank line (e.g. double <br/>)
      pageY_ += lineHeight;
      return;
    }
    startPage(para_.dropCapCp != 0 && placeIdx_ == 0 ? dropCapPlace_ : firstPlace(rec.start));
    uint32_t behind = rec.start;
    while (behind > 0 && parText_[behind - 1] == ' ') --behind;
    startsLine_ = behind == 0 ? firstLine && !continued_ : parText_[behind - 1] == '\n';
    pageY_ = static_cast<int16_t>(pageY_ + rec.above);

    const int32_t baseMaxWidth = sheet_.pageWidth - sheet_.marginLeft - sheet_.marginRight - para_.indentPx -
                                 para_.rightIndentPx - rec.left - rec.right;
    const int32_t textIndentPx =
        para_.dropCapCp != 0     ? (placeIdx_ < para_.dropCapBeside ? para_.dropCapW : 0)  // XOReader: beside the cap
        : !firstLine || continued_ ? 0
                                   : firstLineIndent(sizePx);
    const int32_t maxWidth = baseMaxWidth - textIndentPx;
    if (para_.dropCapCp != 0 && placeIdx_ == 0) placeDropCap(lineHeight);
    const int32_t leftover = maxWidth - rec.naturalWidth;

    // Korean justifies at its word spaces; Hangul inter-syllable gaps only
    // stretch when the line has no spaces at all (space-less runs, or CJ).
    const bool hangulStretch = rec.spaceCount == 0;
    const uint32_t gaps = static_cast<uint32_t>(rec.spaceCount) + rec.cjkGaps +
                          (hangulStretch ? rec.hangulGaps : 0);
    // Thai, Lao, Khmer, Myanmar: a space ends a phrase, so it must not get
    // wide. The rest goes between the syllables, 1 or 2 px each.
    uint32_t places = 0;
    if (hasIndic_) shapedIn(rec.start, rec.end, &places);
    const bool justify = para_.align == TextAlign::Justify && !(rec.flags & kLineLast) &&
                         (gaps > 0 || places > 0) && leftover > 0;
    // A line starts at the right in a Hebrew paragraph, also the last one of
    // justified text.
    TextAlign align = para_.align;
    if (align == TextAlign::Start || (align == TextAlign::Justify && !justify)) align = paraRtl_ ? TextAlign::Right : TextAlign::Left;
    else if (align == TextAlign::End) align = paraRtl_ ? TextAlign::Left : TextAlign::Right;
    int32_t x = sheet_.marginLeft + para_.indentPx + rec.left +
                (paraRtl_ ? 0 : textIndentPx);
    if (align == TextAlign::Right) {
      x += leftover;
    } else if (align == TextAlign::Center) {
      x += leftover / 2;
    }
    // XOReader: the pen moves in 1/16 px, as in the measurement. With whole
    // pixels, the errors of the words added up: a long line ended several
    // pixels after the right edge.
    int32_t x16 = x * 16;
    int32_t inGaps16 = justify && gaps > 0 ? leftover * 16 : 0;
    spread_ = spreadRest_ = 0;
    if (justify && places > 0) {
      const int32_t most = static_cast<int32_t>(gaps) * advance16For(' ', 0, spanAt(rec.start));
      if (inGaps16 > most) inGaps16 = most;
      spread_ = (leftover * 16 - inGaps16) / static_cast<int32_t>(places);
      spreadRest_ = (leftover * 16 - inGaps16) % static_cast<int32_t>(places);
    }
    const int32_t perGap16 = inGaps16 > 0 ? inGaps16 / static_cast<int32_t>(gaps) : 0;
    int32_t gapRemainder16 = inGaps16 > 0 ? inGaps16 % static_cast<int32_t>(gaps) : 0;

    int16_t baselineY = static_cast<int16_t>(pageY_ + baselineOffset(gridPx_));
    if (hasBidi_) {
      if (gaps > 0 && justify) spread_ = spreadRest_ = 0;
      const int32_t all16 = gaps > 0 && justify ? leftover * 16 : 0;
      if (!placeBidi(rec, x16, all16, gaps, maxWidth, leftover, baselineY)) return;
      const uint32_t lastAt = lastLetter(rec.end);
      placedEnd_ = placeOf(lastAt) + 1 + joinedIn(lastAt, rec.end - lastAt);
      pageY_ = static_cast<int16_t>(pageY_ + lineHeight + rec.below);
      return;
    }

    // --- collect segments in LOGICAL order -----------------------------------
    Seg segs[64];
    uint32_t segCount = 0;
    {
      uint32_t segStart = rec.start;
      const Span* segSpan = &spanAt(rec.start);
      uint8_t segLevel = levels_[rec.start] & kBidiLevelMask;
      uint8_t segExtra = focusExtra(rec.start);
      bool gapBefore = false, spaceBefore = false, scriptGap = false, compressBefore = false;
      const Span* spaceSpan = nullptr;
      uint32_t linePrev = 0;
      uint32_t i = rec.start;
      auto close = [&](uint32_t endPos, bool nextGap, bool nextSpace, bool nextScript,
                       bool nextCompress) {
        if (endPos > segStart) {
          if (segCount < 64) {
            segs[segCount++] = {segStart, endPos, segSpan, segLevel,
                                gapBefore, spaceBefore, scriptGap, compressBefore, segExtra, spaceSpan};
          } else {
            segs[63].end = endPos;  // keep the text; only its per-gap stretch is lost
          }
        }
        gapBefore = nextGap;
        spaceBefore = nextSpace;
        scriptGap = nextScript;
        compressBefore = nextCompress;
      };
      while (i < rec.end) {
        const uint32_t charStart = i;
        const Span* span = &spanAt(charStart);
        const uint8_t level = levels_[charStart] & kBidiLevelMask;
        const uint8_t extra = focusExtra(charStart);
        uint32_t next = charStart;
        const uint32_t cp = decodeShaped(rec.end, next, *span);

        if ((justify || params_.wordSpacingPct != 100 || params_.trackingPct != 0 || hasIndic_) && cp == ' ') {
          close(charStart, true, true, false, false);
          spaceSpan = span;
          segStart = next;
          segSpan = &spanAt(next < rec.end ? next : charStart);
          segLevel = next < rec.end ? (levels_[next] & kBidiLevelMask) : level;
          segExtra = next < rec.end ? focusExtra(next) : extra;
          linePrev = cp;
          i = next;
          continue;
        }
        const bool compGap = linePrev != 0 && compression(linePrev, cp, *span) != 0;
        const bool cjkGap = linePrev != 0 && !compGap && justify && isCjk(linePrev) && !(span->combine != 0 && charStart > span->start) &&
                            isCjk(asLetter(cp, *span)) &&
                            (hangulStretch || !(isHangul(linePrev) && isHangul(cp)));
        const bool mixGap = linePrev != 0 && crossesScripts(linePrev, asLetter(cp, *span));
        // After a tab (more spaces than the source has), a run counts its
        // places again.
        const bool afterTab = (linePrev == ' ' || !para_.preserved) && countsAgain(charStart);
        if (span != segSpan || level != segLevel || extra != segExtra || cjkGap || mixGap ||
            (charStart > segStart && (cp >= kShapedBase || linePrev >= kShapedBase || charStart - segStart >= 240)) ||  // a step counts to 255
            compGap || (charStart > segStart && (afterTab || (genCount_ > 0 && genEdge(charStart)) || (rubyCount_ > 0 && rubyEdge(charStart))))) {
          close(charStart, cjkGap, false, mixGap, compGap);
          segStart = charStart;
          segSpan = span;
          segLevel = level;
          segExtra = extra;
        }
        linePrev = asLetter(cp, *span);
        i = next;
      }
      close(rec.end, false, false, false, false);
    }
    if (segCount == 0) {
      pageY_ += lineHeight;
      return;
    }

#if !defined(ARDUINO)
    probeLine(rec, maxWidth, leftover, gaps + places);
#endif

    joinCp_ = 0;
    // --- emit in visual order -------------------------------------------------
    for (uint32_t v = 0; v < segCount; ++v) {
      const Seg& sg = segs[v];
      // Gap handling follows VISUAL adjacency: apply the logical gap cost of
      // the segment it precedes (space advance + justify stretch).
      if (v > 0) {
        const Seg& logicalOwner = sg;
        if (logicalOwner.gapBefore || logicalOwner.spaceBefore) {
          if (logicalOwner.spaceBefore) {
            x16 += advance16For(' ', 0, *logicalOwner.spaceSpan);
          }
          if (justify) {
            x16 += perGap16;
            if (gapRemainder16 > 0) { ++x16; --gapRemainder16; }
          }
        } else if (logicalOwner.scriptGap) {
          x16 += spanSizePx(*logicalOwner.span) * 4;
        } else if (logicalOwner.compressBefore) {
          x16 -= spanSizePx(*logicalOwner.span) * 8;  // punctuation pair overlap
        }
      }
      if (sg.start == sg.span->start && sg.span->marginBeforeRootPct > 0) {
        x16 += marginBeforePx(*sg.span) * 16;
      }
      const bool lastLogical = sg.end == rec.end;
      const bool addHyphen = lastLogical && (rec.flags & kLineHyphen) != 0;
      for (uint8_t k = 0; k < rubyCount_; ++k) {
        if (ruby_[k].from != sg.start) continue;
        x16 += ruby_[k].pad * 8;
        rubyX16_ = x16;
      }
      if (sg.start > rec.start && spread_ + spreadRest_ > 0) segs[v].touches = wordsTouch(sg.start);
      // A line under the words goes on under the space between them, when the
      // space has it too: two links side by side stay two.
      lineGoesOn_ = false;
      if (v + 1 < segCount) {
        const Seg& next = segs[v + 1];
        const auto linesOf = [](const Span& s) { return static_cast<uint8_t>((s.flags & StyleUnderline) | (s.lineThrough ? kStyleLineThrough : 0)); };
        const uint8_t both = linesOf(*sg.span) & linesOf(*next.span);
        lineGoesOn_ = both != 0 && (next.spaceBefore ? (linesOf(*next.spaceSpan) & both) != 0 : next.start == sg.end);
      }
      if (!emitSeg(sg, addHyphen, baselineY, x16)) return;
      for (uint8_t k = 0; k < rubyCount_; ++k) {
        if (ruby_[k].to == sg.end && ruby_[k].from >= rec.start && !placeRuby(ruby_[k], rubyX16_, x16, baselineY)) return;
      }
    }
    for (uint8_t k = 0; k < rubyCount_; ++k) {  // the base goes on in the next line
      if (!ruby_[k].placed && ruby_[k].from >= rec.start && ruby_[k].from < rec.end && !placeRuby(ruby_[k], rubyX16_, x16, baselineY)) return;
    }
    const uint32_t lastAt = lastLetter(rec.end);
    placedEnd_ = placeOf(lastAt) + 1 + joinedIn(lastAt, rec.end - lastAt);
    pageY_ = static_cast<int16_t>(pageY_ + lineHeight + rec.below);
  }

#if !defined(ARDUINO)
  void probeLine(const LineRec& rec, int32_t maxWidth, int32_t leftover, uint32_t gaps) const {
    if (lineProbe == nullptr) return;
    uint32_t lastByte = rec.end - 1;
    while (lastByte > rec.start && (static_cast<uint8_t>(parText_[lastByte]) & 0xC0) == 0x80) --lastByte;
    // Spaces at the start of the line can be a run or not: both places count.
    for (uint32_t at = rec.start; at < rec.end; ++at) {
      const uint16_t place = placeInPage(at, rec.end);
      if (place != PageTextRun::kNoPlace) {
        const int32_t left = sheet_.marginLeft + para_.indentPx + rec.left;
        lineProbe({pageFirstChar_ + place, placeOf(lastByte) + 1 + joinedIn(lastByte, rec.end - lastByte), maxWidth, leftover, gaps, para_.align == TextAlign::Justify,
                   (rec.flags & kLineLast) != 0, hasBidi_, paraRtl_, left});
      }
      if (parText_[at] != ' ') break;
    }
  }
#endif

  // A line with text from right to left. Its parts, also each space, get their
  // places from left to right by the levels (rule L2); then they go to the page
  // in the sequence of the text, as bookmarks and clippings read it.
  bool placeBidi(const LineRec& rec, int32_t x16, int32_t all16, uint32_t gaps, int32_t maxWidth, int32_t leftover, int16_t& baselineY) {
    struct Part {
      Seg seg;
      bool space;
      int32_t width16;
      int32_t kern16;  // to the part before it, when they stand side by side
      int32_t x16;
    };
    constexpr uint32_t kMost = 128;
    auto* parts = static_cast<Part*>(malloc(kMost * sizeof(Part)));
    if (parts == nullptr) {
      failed_ = true;
      return false;
    }
    uint32_t end = rec.end;
    while (end > rec.start + 1 && parText_[end - 1] == ' ') --end;  // L1: they would push the text over the edge
    uint32_t n = 0;
    const auto add = [&](uint32_t from, uint32_t to, bool space) {
      if (to <= from) return;
      if (n == kMost) {  // keep the text
        parts[n - 1].seg.end = to;
        parts[n - 1].space = false;
        return;
      }
      parts[n++] = {{from, to, &spanAt(from), static_cast<uint8_t>(levels_[from] & levelMask()), false, false, false, false, focusExtra(from), &spanAt(from)},
                    space, 0, 0, 0};
    };
    uint32_t from = rec.start, before = 0;
    uint8_t mark = 0;
    for (uint32_t i = rec.start; i < end;) {
      const uint32_t at = i;
      const Span& span = spanAt(at);
      const uint32_t cp = decodeShaped(end, i, span);
      const bool space = cp == ' ';
      uint8_t border = bidi::Mark::kNoLevel;  // of an isolate that starts or ends here
      while (mark < dirMarkCount_ && dirMarks_[mark].at <= at) {
        if (dirMarks_[mark].at == at && at > rec.start && dirMarks_[mark].level < border) border = dirMarks_[mark].level;
        ++mark;
      }
      const bool edge = at > from && (border != bidi::Mark::kNoLevel || &span != &spanAt(from) || ((levels_[at] ^ levels_[from]) & levelMask()) != 0 || focusExtra(at) != focusExtra(from) ||
                                      cp >= kShapedBase || before >= kShapedBase || inlineFor(cp) != nullptr || inlineFor(before) != nullptr || at - from >= 240 ||
                                      ((before == ' ' || !para_.preserved) && countsAgain(at)) || (genCount_ > 0 && genEdge(at)) || (rubyCount_ > 0 && rubyEdge(at)));
      if (edge || space) {
        add(from, at, false);
        from = at;
      }
      if (border != bidi::Mark::kNoLevel && n > 0 && n < kMost) {
        parts[n] = parts[n - 1];  // without a width
        parts[n].seg.start = parts[n].seg.end = at;
        parts[n].seg.level = border;
        parts[n].space = true;
        parts[n].width16 = 0;
        ++n;
      }
      if (space) {
        add(at, i, true);
        from = i;
      }
      before = cp;
    }
    add(from, end, false);

    uint32_t spaces = 0;
    for (uint32_t k = 0; k < n; ++k) spaces += parts[k].space && parts[k].seg.end > parts[k].seg.start;
    if (all16 > 0 && spaces != gaps && spaces > 0) gaps = spaces;  // two scripts in one line: only the spaces grow
    const int32_t perGap = spaces > 0 ? all16 / static_cast<int32_t>(gaps) : 0;
    int32_t rest = spaces > 0 ? all16 % static_cast<int32_t>(gaps) : 0;
    uint32_t lastCp = 0;
    uint8_t most = 0;
    uint8_t order[kMost];
    for (uint32_t k = 0; k < n; ++k) {
      Part& p = parts[k];
      order[k] = static_cast<uint8_t>(k);
      if (p.seg.level > most) most = p.seg.level;
      uint32_t prev = 0;
      for (uint32_t i = p.seg.start; i < p.seg.end;) {
        const uint32_t cp = decodeShaped(p.seg.end, i, *p.seg.span);
        if (prev == 0 && k > 0 && !p.space && lastCp != 0 && cp < kShapedBase && sameFont(*parts[k - 1].seg.span, parts[k - 1].seg.extraFlags, *p.seg.span, p.seg.extraFlags)) {
          p.kern16 = kerning16For(lastCp, cp, spanSizePx(*p.seg.span), static_cast<uint8_t>(p.seg.span->flags | p.seg.extraFlags));
        }
        p.width16 += advance16For(cp, prev, *p.seg.span, p.seg.extraFlags);
        prev = cp;
      }
      lastCp = p.space || prev >= kShapedBase ? 0 : prev;
      if (p.seg.end > p.seg.start && p.seg.start == p.seg.span->start && p.seg.span->marginBeforeRootPct > 0) p.width16 += marginBeforePx(*p.seg.span) * 16;
      if (p.space && p.seg.end > p.seg.start) {
        p.width16 += perGap + (rest > 0 ? 1 : 0);
        if (rest > 0) --rest;
      }
    }
    const bool hyphen = (rec.flags & kLineHyphen) != 0;
    if (hyphen) parts[n - 1].width16 += params_.font->advance('-', spanSizePx(*parts[n - 1].seg.span), parts[n - 1].seg.span->flags) * 16;
    for (uint8_t level = most; level > 0; --level) {
      for (uint32_t a = 0; a < n;) {
        uint32_t b = a;
        while (b < n && parts[order[b]].seg.level >= level) ++b;
        std::reverse(order + a, order + b);
        a = b + 1;
      }
    }
    for (uint32_t v = 0; v < n; ++v) {
      Part& p = parts[order[v]];
      if (v > 0) {
        const uint32_t a = order[v - 1], b = order[v];
        if (a + 1 == b) x16 += p.kern16;
        else if (b + 1 == a) x16 += parts[a].kern16;
      }
      p.x16 = x16;
      x16 += p.width16;
    }
#if !defined(ARDUINO)
    probeLine(rec, maxWidth, leftover, gaps);
#else
    (void)maxWidth, (void)leftover;
#endif
    bool ok = true;
    for (uint32_t k = 0; ok && k < n; ++k) {
      const Part& p = parts[k];
      if (p.space) continue;
      int32_t at16 = p.x16;
      if (p.seg.start == p.seg.span->start && p.seg.span->marginBeforeRootPct > 0) at16 += marginBeforePx(*p.seg.span) * 16;
      uint32_t next = k + 1;
      while (next < n && parts[next].space) ++next;
      const auto linesOf = [](const Span& s) { return static_cast<uint8_t>((s.flags & StyleUnderline) | (s.lineThrough ? kStyleLineThrough : 0)); };
      lineGoesOn_ = next < n && (linesOf(*p.seg.span) & linesOf(*parts[next].seg.span) & linesOf(*parts[next - 1].seg.span)) != 0;
      joinCp_ = 0;
      ok = emitSeg(p.seg, hyphen && k + 1 == n, baselineY, at16);
    }
    for (uint8_t r = 0; ok && r < rubyCount_; ++r) {
      if (ruby_[r].placed || ruby_[r].from < rec.start || ruby_[r].from >= rec.end) continue;
      int32_t left = INT32_MAX, right = 0;
      for (uint32_t k = 0; k < n; ++k) {
        if (parts[k].seg.end <= ruby_[r].from || parts[k].seg.start >= ruby_[r].to) continue;
        left = std::min(left, parts[k].x16);
        right = std::max(right, parts[k].x16 + parts[k].width16);
      }
      ok = left == INT32_MAX || placeRuby(ruby_[r], left, right, baselineY);
    }
    free(parts);
    return ok;
  }

  uint16_t placeInPage(uint32_t byte, uint32_t end) const {
    if (end <= markerEnd_ || inGenerated(byte)) return PageTextRun::kNoPlace;
    const uint32_t place = placeOf(byte < markerEnd_ ? markerEnd_ : byte);
    const uint32_t delta = place >= pageFirstChar_ ? place - pageFirstChar_ : 0;
    return static_cast<uint16_t>(delta < PageTextRun::kNoPlace ? delta : PageTextRun::kNoPlace);
  }

  bool lineGoesOn_ = false;  // of the segment that is placed now
  bool startsLine_ = false;  // the next run is the first of a paragraph, or behind a <br>
  // The space for the next place between two syllables of a justified line.
  int32_t spread_ = 0, spreadRest_ = 0;
  int32_t nextSpread() {
    if (spreadRest_ <= 0) return spread_;
    --spreadRest_;
    return spread_ + 1;
  }

  // Emits one segment as a page run at x (advancing it). Splits pages when
  // run/arena capacity is hit. Returns false on stop/failure.
  bool emitSeg(const Seg& sg, bool addHyphen, int16_t& baselineY, int32_t& x16) {
    if (inlineCount_ > 0) {
      uint32_t at = sg.start;
      if (const Inline* image = inlineFor(decodeUtf8(parText_, sg.end, at))) {
        if (imageCount_ >= kMaxImagesPerPage) {
          emitPage(false);
          if (stopParse) return false;
          startPage(firstPlace(sg.start));
          baselineY = static_cast<int16_t>(pageY_ + baselineOffset(gridPx_));
        }
        const char* name = imageName(image->hash);
        if (image->hash == 0) {  // the filler of a ruby: the base has moved by half of it
          x16 += image->w * 8;
          if (at >= sg.end) return true;
          Seg rest = sg;
          rest.start = at;
          return emitSeg(rest, addHyphen, baselineY, x16);
        }
        if (name == nullptr && runCount_ > 0) {  // the page's memory is full
          emitPage(false);
          if (stopParse) return false;
          startPage(firstPlace(sg.start));
          baselineY = static_cast<int16_t>(pageY_ + baselineOffset(gridPx_));
          name = imageName(image->hash);
        }
        if (name != nullptr) {
          PageImage& img = images_[imageCount_++];
          img.href = name;
          img.x = static_cast<int16_t>(round16(x16));
          img.y = static_cast<int16_t>(baselineY - image->up);
          img.width = static_cast<uint16_t>(image->w);
          img.height = static_cast<uint16_t>(image->h);
        }
        x16 += image->w * 16;
        if (at >= sg.end) return true;
        Seg rest = sg;
        rest.start = at;
        return emitSeg(rest, addHyphen, baselineY, x16);
      }
    }
    int32_t segWidth = 0;
    const int shaped = (levels_[sg.start] & kShapedWord) != 0 ? shapedAt(sg.start) : -1;
    const uint8_t runFlags = static_cast<uint8_t>(((fontFlags(*sg.span) | sg.extraFlags) & ~kStyleLineThrough) |
                                                  (sg.span->lineThrough ? kStyleLineThrough : 0));
    const uint32_t segLen = sg.end - sg.start;
    // 2x: plain-text input is not validated UTF-8, and a stray continuation
    // byte re-encodes as two bytes.
    int shapedCount = 0;
    if (shaped >= 0 && indic_->words[shaped].to == sg.end) shapedCount = shapeWord(indic_->words[shaped], *sg.span);
    if (shapedCount < 0) shapedCount = 0;  // it was possible for the width, so there is no memory now
    const uint32_t copyLen = shapedCount > 0 ? static_cast<uint32_t>(shapedCount) * 6 + 2 + segLen : segLen * 2 + (addHyphen ? 1u : 0u) + 5 +  // and a byte for the place steps
                             (sg.start < markerEnd_ ? 2u * kMarkerSteps : 0u) +  // one for each character of a list number
                             2u * placeStepsIn(sg.start, sg.end);
    if (runCount_ >= kMaxRunsPerPage) {
      emitPage(false);
      if (stopParse) return false;
      startPage(firstPlace(sg.start));
      baselineY = static_cast<int16_t>(pageY_ + baselineOffset(gridPx_));
    }
    size_t before = pageArena_.mark();
    char* copy = static_cast<char*>(pageArena_.alloc(copyLen, 1));
    if (copy == nullptr) {
      emitPage(false);
      if (stopParse) return false;
      startPage(firstPlace(sg.start));
      baselineY = static_cast<int16_t>(pageY_ + baselineOffset(gridPx_));
      before = pageArena_.mark();
      copy = static_cast<char*>(pageArena_.alloc(copyLen, 1));
      if (copy == nullptr) {
        failed_ = true;
        return false;
      }
    }
    // Re-encode: ligatures bake in, soft hyphens drop, RTL runs mirror
    // brackets (UAX #9 L4).
    // The segment's width is measured here too (kerning resets at its
    // start, matching natural width accounting at gap boundaries).
    uint32_t outLen = 0;
    uint32_t ci = sg.start;
    int32_t spread16 = 0;
    if (shapedCount > 0) {
      if (indic_->words[shaped].syllables > 0 && spread_ + spreadRest_ > 0) {
        if (sg.touches) x16 += nextSpread();
        for (int k = 1; k < shapedCount; ++k) {
          if (!indic_->glyphs[k].starts) continue;
          const int32_t more = nextSpread();
          indic_->glyphs[k - 1].advance16 = static_cast<int16_t>(indic_->glyphs[k - 1].advance16 + more);
          spread16 += more;
        }
      }
      for (int k = 0; k < shapedCount; ++k) outLen += writeShaped(indic_->glyphs[k], copy + outLen);
      copy[outLen] = static_cast<char>(sourceCount(sg.start, segLen));
      copy[outLen + 1] = static_cast<char>(segLen);
      memcpy(copy + outLen + 2, parText_ + sg.start, segLen);
      segWidth = indic_->words[shaped].width16 + spread16;
      ci = sg.end;
    }
    // The letter before, in the run that ends here: see sameFont().
    if (shapedCount == 0 && joinCp_ != 0 && joinEnd_ == sg.start && ((sg.level | joinLevel_) & 1) == 0 && sameFont(*joinSpan_, joinExtra_, *sg.span, sg.extraFlags)) {
      uint32_t at = sg.start;
      const uint32_t first = decodeShaped(sg.end, at, *sg.span);
      if (first < kShapedBase) x16 += kerning16For(joinCp_, first, spanSizePx(*sg.span), static_cast<uint8_t>(sg.span->flags | sg.extraFlags));
    }
    uint32_t prevShaped = 0;
    // XOReader: the run's place steps (PageTextRun::place).
    uint8_t steps[2 * kMaxRunSteps];
    uint8_t stepCount = 0;
    uint32_t shown = 0;     // characters of the run
    uint32_t missing = 0;   // characters of the source since the last one
    uint32_t expected = 0;  // source characters from the last step
    uint16_t step = 0;
    while (step < placeStepCount_ && placeSteps_[step].at <= sg.start) ++step;
    if (sg.start < markerEnd_) {
      expected = placeOf(markerEnd_) - paraPlace_;
    } else if (step > 0) expected = placeSteps_[step - 1].add + sourceCount(placeSteps_[step - 1].at, sg.start - placeSteps_[step - 1].at);
    while (ci < sg.end) {
      if (step < placeStepCount_ && placeSteps_[step].at <= ci) {
        if (placeSteps_[step].add > expected) missing += placeSteps_[step].add - expected;
        expected = placeSteps_[step++].add;
      }
      const uint32_t at = ci;
      uint32_t cp2 = decodeShaped(sg.end, ci, *sg.span);
      if (cp2 >= kShapedBase) {  // no memory for the glyphs now: its letters, as they are
        ci = at;
        cp2 = decodeUtf8(parText_, sg.end, ci);
      }
      if (at < markerEnd_) {
        if (stepCount < kMarkerSteps) {
          steps[stepCount * 2] = static_cast<uint8_t>(shown);
          steps[stepCount * 2 + 1] = 0;
          ++stepCount;
        }
        while (step < placeStepCount_ && placeSteps_[step].at <= markerEnd_) ++step;
      }
      const uint32_t source = at < markerEnd_ ? 0 : countChars(parText_ + at, ci - at);
      const uint32_t joined = at < markerEnd_ ? 0 : joinedIn(at, ci - at);
      expected += source + joined;
      const bool noGlyph = cp2 == 0xAD || cp2 == 0x200B || cp2 == 0x2060 || cp2 == 0xFEFF;
      if (!noGlyph) {
        for (; missing > 0 && stepCount < kMaxRunSteps && shown < 256; ++stepCount) {
          const uint32_t part = missing < kWideLetter ? missing : kWideLetter;
          steps[stepCount * 2] = static_cast<uint8_t>(shown);
          steps[stepCount * 2 + 1] = static_cast<uint8_t>(part);
          missing -= part;
        }
        const uint32_t letters = letterKinds::lettersIn(cp2);
        if (joined > 0 && stepCount < kMaxRunSteps && shown < 256) {
          steps[stepCount * 2] = static_cast<uint8_t>(shown);
          steps[stepCount * 2 + 1] = static_cast<uint8_t>(kWideLetter + (joined < 4 ? joined : 4));
          ++stepCount;
        } else if (source < letters && at >= markerEnd_ && stepCount < kMaxRunSteps && shown < 256) {
          steps[stepCount * 2] = static_cast<uint8_t>(shown);
          steps[stepCount * 2 + 1] = kOneLetter;  // the book has "ﬁ" as one character
          ++stepCount;
        } else {
          missing += joined;
        }
        ++shown;
        if (source > letters) missing += source - letters;
      } else {
        missing += source + joined;
      }
      segWidth += advance16For(cp2, prevShaped, *sg.span, sg.extraFlags);
      prevShaped = cp2;
      if (noGlyph) continue;
      outLen += encodeUtf8(cp2, copy + outLen);
    }
    if (addHyphen && shapedCount == 0) {
      copy[outLen++] = '-';
      if (stepCount < kMaxRunSteps && shown < 256) {
        steps[stepCount * 2] = static_cast<uint8_t>(shown);
        steps[stepCount * 2 + 1] = 0;
        ++stepCount;
      }
      segWidth += params_.font->advance('-', spanSizePx(*sg.span), runFlags) * 16;
    }
    if (shapedCount == 0) {
      const uint32_t room = (copyLen - outLen - 1) / 2;  // copyLen has space for it: the text is mostly half of it
      if (stepCount > room) stepCount = static_cast<uint8_t>(room);
      copy[outLen] = static_cast<char>(stepCount);
      memcpy(copy + outLen + 1, steps, stepCount * 2u);
    }
    // The text needs about half of the space: a dense page has room for more.
    const uint32_t behind = shapedCount > 0 ? 2u + segLen : 1u + static_cast<uint8_t>(copy[outLen]) * 2u;
    pageArena_.release(before + outLen + behind);
    const int32_t x = round16(x16);
    int16_t runBaseline = baselineY;
    if (sg.span->vertShift != 0) {
      runBaseline = static_cast<int16_t>(baselineY - spanSizePx(*sg.span) * sg.span->vertShift / 100);
    } else if (sg.span->flags & StyleSuperscript) {
      // XOReader: raise by a third of the paragraph's size, as browsers do
      // (the superscript's own size gives too small a raise).
      runBaseline = static_cast<int16_t>(baselineY - (paragraphSizePx() * 33) / 100);
    } else if (sg.span->flags & StyleSubscript) {
      runBaseline = static_cast<int16_t>(baselineY + (spanSizePx(*sg.span) * 12) / 100);
    }
    runs_[runCount_++] = {copy,
                          static_cast<uint16_t>(outLen),
                          static_cast<int16_t>(x),
                          runBaseline,
                          spanSizePx(*sg.span),
                          runFlags,
                          shapedCount > 0 ? kShapedRun : static_cast<int8_t>(letterSpacingQ(*sg.span)),
                          placeInPage(sg.start, sg.end),
                          nullptr, 0, false, false, false, 0, false};
    runs_[runCount_ - 1].lineGoesOn = lineGoesOn_;
    runs_[runCount_ - 1].startsLine = startsLine_;
    runs_[runCount_ - 1].rtl = (sg.level & 1) != 0 && shapedCount == 0;
    runs_[runCount_ - 1].combine = sg.span->combine != 0;
    if (shapedCount == 0 && (sg.level & 1) == 0 && !inRuby(sg.start)) runs_[runCount_ - 1].emphasis = marksOf(*sg.span);  // a reading takes their place
    startsLine_ = false;
    if (sg.span->link != 0) {
      const char* target = linkPool_ + linkPath_[sg.span->link - 1];
      const char* fragment = linkPool_ + linkFrag_[sg.span->link - 1];
      const uint16_t sz = spanSizePx(*sg.span);
      const auto y = static_cast<int16_t>(runBaseline - sz);
      const auto width = static_cast<int16_t>(segWidth > 16 ? round16(segWidth) : 1);
      PageLink* before = linkCount_ > 0 ? &links_[linkCount_ - 1] : nullptr;
      const bool sameFile = before != nullptr && strcmp(before->target, target) == 0;
      if (sameFile && before->y == y && x >= before->x && strcmp(before->fragment, fragment) == 0) {
        before->width = static_cast<uint16_t>(x + width - before->x);  // one box for the words of a link
      } else if (linkCount_ < kMaxLinksPerPage) {
        PageLink& pl = links_[linkCount_++];
        pl.target = sameFile ? before->target : pageArena_.strdup(target);
        pl.fragment = pageArena_.strdup(fragment);
        pl.x = static_cast<int16_t>(x);
        pl.y = y;
        pl.width = static_cast<uint16_t>(width);
        pl.height = static_cast<uint16_t>(sz + sz / 4);
        if (pl.target == nullptr || pl.fragment == nullptr) --linkCount_;
      }
    }
    x16 += segWidth;
    joinCp_ = prevShaped;
    joinSpan_ = sg.span;
    joinExtra_ = sg.extraFlags;
    joinLevel_ = sg.level;
    joinEnd_ = sg.end;
    return true;
  }
  // The end of the last run of the line, for the kerning with the next one.
  uint32_t joinCp_ = 0, joinEnd_ = 0;
  const Span* joinSpan_ = nullptr;
  uint8_t joinExtra_ = 0, joinLevel_ = 0;

  // Jumps in the source inside a run: a name in a formula has one before each letter.
  uint32_t placeStepsIn(uint32_t from, uint32_t to) const {
    uint32_t n = 0;
    for (uint16_t k = placeStepCount_; k > 1 && placeSteps_[k - 1].at > from; --k) n += placeSteps_[k - 1].at < to ? 1 : 0;
    return n;
  }
  // The place of a page that starts at `byte`. A generated character there has none:
  // the count of characters gives it one that can be behind the next word.
  uint32_t firstPlace(uint32_t byte) const {
    // In the long description of a picture: its letters are not in the source.
    if (byte > 0 && byte < markerEnd_) return markerEnd_ < parLen_ ? placeOf(markerEnd_) : paraPlace_;
    const uint32_t place = placeOf(byte);
    uint32_t at = byte;
    for (uint8_t k = 0; k < genCount_; ++k) {
      if (at >= gen_[k].from && at < gen_[k].to) at = gen_[k].to;
    }
    if (at == byte) return place;
    return std::min(place, at < parLen_ ? placeOf(at) : sourceChars_);  // nothing of the book is behind it yet
  }
  // The first text or image of a page.
  void startPage(uint32_t firstChar) {
    if (pageStarted_) return;
    pageStarted_ = true;
    pageFirstChar_ = firstChar;
    pageCharStart_ = pageCount_ == 0 ? 0 : (placedEnd_ < firstChar ? placedEnd_ : firstChar);
  }
  uint32_t pageFirstChar_ = 0;
  bool pageStarted_ = false;  // lines and the repeated header of a table do not count
  uint32_t dropCapPlace_ = 0;
  uint8_t dropCapJoined_ = 0;   // marks in the letter (joinMark)
  uint8_t dropCapNoPlace_ = 0;  // 1: its quote is not in the source, 2: nor is the letter

  // --- XOReader: page breaks of CSS 2.1 (13.3) -------------------------------
  // Text goes to the page at once. A heading that must stay with the next
  // block, or a block that must not be divided, is known as a mark: where it
  // starts on this page. When the page ends too early, what comes after the
  // mark moves to the next page.
  struct Mark {
    bool on = false;
    bool top = false;        // topY is known: something was placed
    uint32_t page = 0;
    uint16_t run = 0, image = 0, link = 0;
    int16_t topY = 0;        // of its first line
    uint32_t place = 0;      // Page::firstChar of a page that starts here
    uint32_t placedEnd = 0;
  };
  Mark mark() const {
    Mark m;
    m.on = true;
    m.page = pageCount_;
    m.run = runCount_;
    m.image = imageCount_;
    m.link = linkCount_;
    m.place = sourceChars_;
    m.placedEnd = placedEnd_;
    return m;
  }
  Mark keep_;       // from here on, content must stay with the next block
  Mark inside_;     // the outermost open block that must not be divided
  Mark lastBlock_;  // the last paragraph
  Mark opened_[4];  // open blocks with break-after: avoid
  uint8_t openedAt_[4] = {};    // their places in the CSS path, + 1
  bool breakAfter_[kMaxElemDepth] = {};
  uint8_t keepDepth_ = 0;       // how many of opened_ are in use
  uint8_t insideAt_ = 0;        // the place of inside_ in the CSS path, + 1
  bool forcedTop_ = false;      // this page starts after a break that the book asked for

  template <typename Fn>
  void eachMark(Fn fn) {
    fn(keep_);
    fn(inside_);
    fn(lastBlock_);
    fn(floatMark_);
    for (uint8_t k = 0; k < keepDepth_; ++k) fn(opened_[k]);
  }
  // The place of the block's first line, below its margin.
  void noteTop() {
    eachMark([&](Mark& m) {
      if (!m.on || m.top) return;
      m.top = true;
      m.topY = pageY_;
    });
  }
  bool inTableRows() const {
    for (uint8_t d = 0; d < tableDepth_ && d < kMaxTables; ++d) {
      if (tables_[d].cols > 0 && (tables_[d].inRow || !tables_[d].firstRow)) return true;
    }
    return false;
  }

  void breakStart(const CssDecl& decl) {
    const uint8_t at = cssDepth_;
    if (at == 0) return;
    breakAfter_[at - 1] = decl.breakAfter == 1 && decl.displayNone != 1;
    if (inTableRows() || decl.displayNone == 1) return;
    if (decl.breakBefore == 1) forcePageBreak();
    if (decl.breakBefore == 2 && !(keep_.on && keep_.page == pageCount_) && lastBlock_.on) keep_ = lastBlock_;
    if (decl.breakInside == 2 && insideAt_ == 0) {
      insideAt_ = at;
      inside_ = keep_.on && keep_.page == pageCount_ ? keep_ : mark();
    }
    if (decl.breakAfter == 2 && keepDepth_ < 4) {
      opened_[keepDepth_] = mark();
      openedAt_[keepDepth_++] = at;
    }
  }

  void breakEnd(uint8_t depth) {
    if (insideAt_ == depth + 1) {
      insideAt_ = 0;
      inside_.on = false;
    }
    if (keepDepth_ > 0 && openedAt_[keepDepth_ - 1] == depth + 1) {
      const Mark m = opened_[--keepDepth_];
      if (!(keep_.on && keep_.page == pageCount_)) keep_ = m;
    }
    if (breakAfter_[depth] && !inTableRows()) forcePageBreak();
    breakAfter_[depth] = false;
  }

  void forcePageBreak() {
    if (runCount_ == 0 && imageCount_ == 0) return;
    keep_.on = false;
    emitPage(noInk());
    carryBeforePx_ = 0;
    para_.spaceBeforePct = 0;
    forcedTop_ = true;
  }

  // --- XOReader: borders and vertical padding of blocks ----------------------
  struct Box {
    uint8_t at;             // the block's place in the CSS path, + 1
    uint8_t line[4];        // top, right, bottom, left, in px
    uint8_t style[4];       // CssDecl::borderS
    int16_t x, w;
    int16_t startY;         // of the side lines on this page
    int16_t padBottom;
    uint16_t run, image;    // where the block starts on its page (as Mark)
    uint32_t page;
  };
  static constexpr uint8_t kMaxBoxes = 6;
  Box boxes_[kMaxBoxes];
  uint8_t boxCount_ = 0;

  // Whether the block has a border or vertical padding. Space for the side
  // lines goes to the inset of its text.
  bool boxSides(const char* local, const CssDecl& decl) {
    if (boxCount_ >= kMaxBoxes || inTableRows() || decl.displayNone == 1 || stack_[stackTop_].displayNone) return false;
    for (const char* t : {"table", "tr", "td", "th"}) {
      if (strcmp(local, t) == 0) return false;
    }
    Box b{};
    const int32_t em = sizePxForPct(currentSizePct());
    bool any = decl.paddingTopPct > 0;
    for (int k = 0; k < 4; ++k) {
      b.line[k] = static_cast<uint8_t>(decl.borderPx(k));
      b.style[k] = static_cast<uint8_t>(decl.borderS[k] > 0 ? decl.borderS[k] : 0);
      any = any || b.line[k] > 0;
    }
    b.padBottom = static_cast<int16_t>(decl.paddingBottomPct > 0 ? em * decl.paddingBottomPct / 100 : 0);
    if (!any && b.padBottom == 0) return false;
    b.at = cssDepth_;
    b.startY = INT16_MAX;  // no side lines before boxStart
    ElemState& state = stack_[stackTop_];
    const int32_t padL = decl.paddingLeftPct > 0 ? em * decl.paddingLeftPct / 100 : 0;
    const int32_t padR = decl.paddingRightPct > 0 ? em * decl.paddingRightPct / 100 : 0;
    const int32_t left = state.insetPx - padL, right = state.rightInsetPx - padR;
    b.x = static_cast<int16_t>(sheet_.marginLeft + left);
    b.w = static_cast<int16_t>(sheet_.pageWidth - sheet_.marginLeft - sheet_.marginRight - left - right);
    // At least 5 px between a line and the text.
    if (b.line[3] > 0) state.insetPx = static_cast<int16_t>(state.insetPx + b.line[3] + (padL < 5 ? 5 - padL : 0));
    if (b.line[1] > 0) state.rightInsetPx = static_cast<int16_t>(state.rightInsetPx + b.line[1] + (padR < 5 ? 5 - padR : 0));
    boxes_[boxCount_++] = b;
    return true;
  }

  // The margins before the block, its top line and its padding. They separate
  // its margin from the margin of its first child.
  void boxStart(const CssDecl& decl) {
    if (floatAt_ == 0) clearFloats();
    Box& b = boxes_[boxCount_ - 1];
    const bool lines = b.line[0] > 0 || b.line[1] > 0 || b.line[3] > 0;
    const int32_t em = sizePxForPct(currentSizePct());
    const int32_t pad = decl.paddingTopPct > 0 ? em * decl.paddingTopPct / 100 : 0;
    const int32_t own = pendingSpaceBeforePx();
    const int32_t before = own > carryBeforePx_ ? own : carryBeforePx_;
    if (lines && (runCount_ > 0 || imageCount_ > 0) &&
        pageY_ + before + b.line[0] + pad + 2 * lineHeightFor(static_cast<uint16_t>(em)) > sheet_.pageHeight - sheet_.marginBottom) {
      emitPage();
    }
    if (lines && !(keep_.on && keep_.page == pageCount_)) keep_ = mark();  // the line stays with the text
    b.page = pageCount_;
    b.run = runCount_;
    b.image = imageCount_;
    if (own > 0 || carryBeforePx_ > 0) advanceY(spaceBefore(before, 0));
    carryBeforePx_ = 0;
    para_.spaceBeforePct = 0;
    if (lines) noteTop();
    b.startY = pageY_;
    if (b.line[0] > 0) {
      addRuleBox(b.x, pageY_, b.w, b.line[0], b.style[0]);
      pageY_ = static_cast<int16_t>(pageY_ + b.line[0]);
    }
    if (lines) pageY_ = static_cast<int16_t>(pageY_ + pad);
    else advanceY(static_cast<int16_t>(pad));
  }

  void boxEnd(uint8_t at) {
    if (boxCount_ == 0 || boxes_[boxCount_ - 1].at != at) return;
    const Box b = boxes_[--boxCount_];
    if (runCount_ == 0 && imageCount_ == 0) return;
    const int32_t room = sheet_.pageHeight - sheet_.marginBottom - pageY_ - b.line[2];
    const int32_t pad = b.padBottom < room ? b.padBottom : room;
    if (pad > 0) pageY_ = static_cast<int16_t>(pageY_ + pad);
    if (b.line[2] > 0 && room > 0) {  // with a small line height, the line goes below the letters
      const int32_t ink = lowestInk(b.page == pageCount_ ? b.run : 0) + 2;
      if (ink > pageY_) pageY_ = static_cast<int16_t>(ink < pageY_ + room ? ink : pageY_ + room);
    }
    boxLines(b, pageY_, imageCount_);
    if (b.line[2] > 0) {
      addRuleBox(b.x, pageY_, b.w, b.line[2], b.style[2]);
      pageY_ = static_cast<int16_t>(pageY_ + b.line[2]);
    }
  }

  // Where the letters of the last line end, on this page from the run `from` on.
  int32_t lowestInk(uint16_t from) const {
    if (params_.fine == nullptr || runCount_ <= from) return 0;
    int32_t low = 0;
    const int16_t baseline = runs_[runCount_ - 1].baselineY;
    for (uint16_t k = runCount_; k > from && runs_[k - 1].baselineY == baseline; --k) {
      const PageTextRun& run = runs_[k - 1];
      if (run.letterSpacingQ == kShapedRun) continue;
      for (uint32_t i = 0; i < run.len;) {
        const uint32_t cp = decodeUtf8(run.text, run.len, i);
        int16_t above = 0, below = 0;
        if (cp > ' ' && params_.fine->glyphExtent(cp, run.sizePx, run.styleFlags, &above, &below) && baseline + below > low) low = baseline + below;
      }
    }
    return low;
  }

  // The side lines down to `endY`, as the images `at` and `at` + 1.
  uint16_t boxLines(const Box& b, int32_t endY, uint16_t at) {
    if (endY <= b.startY) return at;
    for (int side = 1; side < 4; side += 2) {
      if (b.line[side] == 0 || imageCount_ >= kMaxImagesPerPage) continue;
      memmove(images_ + at + 1, images_ + at, (imageCount_ - at) * sizeof(PageImage));
      PageImage& line = images_[at++];
      ++imageCount_;
      line.href = kRuleNames[b.style[side]];  // not in the page's arena: such a line never moves to the next page
      line.x = static_cast<int16_t>(side == 3 ? b.x : b.x + b.w - b.line[side]);
      line.y = b.startY;
      line.width = b.line[side];
      line.height = static_cast<uint16_t>(endY - b.startY);
    }
    return at;
  }
  // Black boxes, as "images": solid, dotted, dashed, double (CssDecl::borderS).
  static constexpr const char* kRuleNames[5] = {"#xo:rule", "#xo:rule", "#xo:rule.", "#xo:rule-", "#xo:rule="};
  static bool isRuleName(const char* name) {
    for (const char* n : kRuleNames) {
      if (name == n) return true;
    }
    return false;
  }

  // --- XOReader: a block in the middle of its page -----------------------------
  // As Standard Ebooks has its dedications and epigraphs: a flex column with
  // the height of the screen. The page is laid out from the top, and at its end
  // everything moves down. The children move to the middle of the line.
  uint8_t centerAt_ = 0;     // its place in the CSS path, + 1
  bool centerItems_ = false;
  uint32_t centerPage_ = 0;
  uint16_t childRun_ = 0;
  void centerStart(const CssDecl& decl) {
    if (centerAt_ != 0) {
      if (cssDepth_ == centerAt_ + 1) childRun_ = runCount_;
      return;
    }
    if (decl.flex != 1 || decl.flexColumn != 1 || decl.justifyCenter != 1 || decl.fullHeight != 1 || tableDepth_ > 0 ||
        runCount_ > 0 || imageCount_ > 0) {
      return;
    }
    centerAt_ = cssDepth_;
    centerItems_ = decl.alignItemsCenter == 1;
    centerPage_ = pageCount_;
  }
  void centerEnd(uint8_t at) {
    if (centerAt_ == 0) return;
    if (at == centerAt_ + 1 && centerItems_ && centerPage_ == pageCount_) {
      int32_t from = INT32_MAX, to = 0;
      for (uint16_t k = childRun_; k < runCount_; ++k) {
        const int32_t end = runs_[k].x + runWidth(runs_[k]);
        if (runs_[k].x < from) from = runs_[k].x;
        if (end > to) to = end;
      }
      const ElemState& state = stack_[stackTop_];  // of the flex block
      const int32_t left = sheet_.marginLeft + state.insetPx, right = sheet_.pageWidth - sheet_.marginRight - state.rightInsetPx;
      const int32_t dx = from < to ? (left + right - from - to) / 2 : 0;
      if (dx > 0) moveRuns(childRun_, dx, 0);
    }
    if (at != centerAt_) return;
    centerAt_ = 0;
    const int32_t dy = (sheet_.pageHeight - sheet_.marginBottom - pageY_) / 2;
    if (centerPage_ != pageCount_ || dy <= 0) return;  // more than one page
    moveRuns(0, 0, dy);
    for (uint16_t k = 0; k < imageCount_; ++k) images_[k].y = static_cast<int16_t>(images_[k].y + dy);
    pageY_ = static_cast<int16_t>(pageY_ + dy);
  }
  void moveRuns(uint16_t from, int32_t dx, int32_t dy) {
    const int32_t top = from < runCount_ ? runs_[from].baselineY - 2 * runs_[from].sizePx : 0;
    for (uint16_t k = from; k < runCount_; ++k) {
      runs_[k].x = static_cast<int16_t>(runs_[k].x + dx);
      runs_[k].baselineY = static_cast<int16_t>(runs_[k].baselineY + dy);
    }
    for (uint16_t k = 0; k < linkCount_; ++k) {
      if (from > 0 && links_[k].y < top) continue;
      links_[k].x = static_cast<int16_t>(links_[k].x + dx);
      links_[k].y = static_cast<int16_t>(links_[k].y + dy);
    }
  }
  int32_t runWidth(const PageTextRun& run) const {
    int32_t w16 = 0;
    uint32_t prev = 0;
    ShapedGlyph g;
    for (uint32_t i = 0; run.letterSpacingQ == kShapedRun && readShaped(run.text, run.len, i, &g);) w16 += g.advance16;
    for (uint32_t i = run.letterSpacingQ == kShapedRun ? run.len : 0; i < run.len;) {
      const uint32_t cp = decodeUtf8(run.text, run.len, i);
      if (params_.fine != nullptr) {
        if (prev != 0) w16 += params_.fine->kerning16(prev, cp, run.sizePx, run.styleFlags);
        w16 += params_.fine->advance16(vertical::number(cp, vertical_), run.sizePx, run.styleFlags);
      } else {
        w16 += params_.font->advance(cp, run.sizePx, run.styleFlags) * 16;
      }
      if (missingGlyph::showsBox(cp) && !params_.font->covers(cp)) w16 += missingGlyph::advance16(run.sizePx);
      w16 += run.letterSpacingQ * 4;
      prev = cp;
    }
    return round16(w16);
  }

  // --- XOReader: blocks with float and a width --------------------------------
  // The block is laid out in a column at its side; then the page goes on at
  // the height where the block started, with shorter lines beside it.
  uint8_t floatAt_ = 0;        // the open float's place in the CSS path, + 1
  bool floatIsLeft_ = false;
  int16_t floatW_ = 0;
  Mark floatMark_;

  void floatStart(const char* local, const CssDecl& decl) {
    if (decl.floatLeft <= 0 || floatAt_ != 0 || inTableRows() || tableDepth_ > 0 || strcmp(local, "table") == 0) return;
    ElemState& state = stack_[stackTop_];
    const int32_t em = sizePxForPct(currentSizePct());
    const int32_t parentL = stackTop_ > 0 ? stack_[stackTop_ - 1].insetPx : 0;
    const int32_t parentR = stackTop_ > 0 ? stack_[stackTop_ - 1].rightInsetPx : 0;
    const int32_t avail = sheet_.pageWidth - sheet_.marginLeft - sheet_.marginRight - parentL - parentR;
    const int32_t w = decl.widthPct > 0 ? avail * decl.widthPct / 100 : decl.widthEm > 0 ? em * decl.widthEm / 100 : 0;
    // Without a width, or with little space beside it: an ordinary block.
    if (w < em * 3 || w > avail * 6 / 10) return;
    clearFloats();
    floatAt_ = cssDepth_;
    floatIsLeft_ = decl.floatLeft == 1;
    // The padding is in the width: a page is narrow (CSS would add it).
    const int32_t padL = decl.paddingLeftPct > 0 ? em * decl.paddingLeftPct / 100 : 0;
    const int32_t padR = decl.paddingRightPct > 0 ? em * decl.paddingRightPct / 100 : 0;
    floatW_ = static_cast<int16_t>(w);
    if (floatIsLeft_) {
      state.insetPx = static_cast<int16_t>(parentL + padL);
      state.rightInsetPx = static_cast<int16_t>(parentR + avail - w + padR);
    } else {
      state.insetPx = static_cast<int16_t>(parentL + avail - w + padL);
      state.rightInsetPx = static_cast<int16_t>(parentR + padR);
    }
    floatMark_ = mark();
    if (insideAt_ == 0) {  // on one page
      insideAt_ = cssDepth_;
      inside_ = keep_.on && keep_.page == pageCount_ ? keep_ : floatMark_;
    }
  }

  void floatEnd(uint8_t at) {
    if (floatAt_ != at) return;
    floatAt_ = 0;
    const Mark m = floatMark_;
    floatMark_.on = false;
    if (!m.top || m.page != pageCount_ || pageY_ <= m.topY) return;  // over a page end: no text beside it
    Float& f = float_[floatIsLeft_ ? 0 : 1];
    f.w = static_cast<int16_t>(floatW_ + params_.baseSizePx / 2);
    f.bottomY = pageY_;
    f.page = pageCount_;
    pageY_ = m.topY;
    carryBeforePx_ = 0;
  }

  // What moves to the next page when this page ends now. False: nothing.
  bool tailMark(Mark* out) const {
    Mark m = keep_.on && keep_.page == pageCount_ ? keep_ : inside_;
    if (inside_.on && inside_.page == pageCount_ && inside_.run + inside_.image < m.run + m.image) m = inside_;
    if (!m.on || !m.top || m.page != pageCount_ || inTableRows()) return false;
    if (m.run == 0 && m.image == 0) return false;                       // it starts the page
    if (runCount_ == m.run && imageCount_ == m.image) return false;     // nothing after it
    // A large block leaves too much of the page empty: divide it.
    if (pageY_ - m.topY > (sheet_.pageHeight - sheet_.marginTop - sheet_.marginBottom) / 2) return false;
    *out = m;
    return true;
  }

  // Only spaces (&nbsp;) are on this page, for example above a large margin.
  bool noInk() const { return noInk(runCount_, imageCount_); }
  bool noInk(uint16_t runs, uint16_t images) const {  // of the first ones
    if (images > 0 || tableDepth_ > 0) return false;
    for (uint16_t k = 0; k < runs; ++k) {
      if (runs_[k].letterSpacingQ == kShapedRun || (runs_[k].styleFlags & (StyleUnderline | kStyleLineThrough)) != 0) return false;
      for (uint32_t i = 0; i < runs_[k].len;) {
        const uint32_t cp = decodeUtf8(runs_[k].text, runs_[k].len, i);
        if (cp != ' ' && cp != 0xA0) return false;
      }
    }
    return true;
  }

  void emitPage(bool mayMove = true) {
    if (mayMove && runCount_ > 0 && noInk()) {  // the page is full of space: what comes next takes it
      runCount_ = 0;
      linkCount_ = 0;
      pageArena_.reset();
    }
    if (runCount_ == 0 && imageCount_ == 0 && tableDepth_ == 0) {  // only empty space: no page of its own
      for (uint8_t k = 0; k < boxCount_; ++k) {
        if (boxes_[k].startY != INT16_MAX) boxes_[k].startY = static_cast<int16_t>(sheet_.marginTop);
      }
      eachMark([&](Mark& m) {
        if (m.on && m.top && m.page == pageCount_) m.topY = sheet_.marginTop;
      });
      pageY_ = sheet_.marginTop;
      return;
    }
    Mark tail;
    const bool moves = mayMove && tailMark(&tail);
    if (moves) keepLines(&tail);
    for (uint8_t k = 0; k < boxCount_; ++k) {  // the side lines of open blocks
      Box& b = boxes_[k];
      if (moves && b.page == pageCount_ && b.run >= tail.run && b.image >= tail.image) {
        b.startY = static_cast<int16_t>(b.startY + sheet_.marginTop - tail.topY);
        b.run = static_cast<uint16_t>(b.run - tail.run);
        b.image = static_cast<uint16_t>(b.image - tail.image);
        b.page = pageCount_ + 1;
        continue;
      }
      const uint16_t at = moves ? tail.image : imageCount_;
      const uint16_t added = static_cast<uint16_t>(boxLines(b, moves ? tail.topY : pageY_, at) - at);
      if (moves) {
        tail.image = static_cast<uint16_t>(tail.image + added);
        for (uint8_t o = 0; o < boxCount_; ++o) {
          if (boxes_[o].page == pageCount_ && boxes_[o].image >= at) boxes_[o].image = static_cast<uint16_t>(boxes_[o].image + added);
        }
        eachMark([&](Mark& m) {
          if (m.on && m.page == pageCount_ && m.image >= at) m.image = static_cast<uint16_t>(m.image + added);
        });
      }
      b.startY = static_cast<int16_t>(sheet_.marginTop);
    }
    if (tableDepth_ > 0) tablePageBreak();  // XOReader: table lines on this page
    startPage(sourceChars_);
    pageStarted_ = false;
    const uint32_t firstChar = pageFirstChar_;
    Page page{runs_, moves ? tail.run : runCount_, images_, moves ? tail.image : imageCount_,
              links_, moves ? tail.link : linkCount_, pageCount_, pageCharStart_, pageFirstChar_, vertical_};
    if (vertical_) {
      for (uint16_t k = 0; k < page.imageCount; ++k) standUp(images_[k]);
      for (uint16_t k = 0; k < page.linkCount; ++k) standUp(links_[k]);
    }
    // A title moves, and only spaces are left: then it moves to the top of this page.
    const bool noPage = moves && noInk(tail.run, tail.image);
    ++pageCount_;
    if (!noPage && !sink_.onPage(page)) stopParse = true;
    pageArena_.reset();
    if (moves) {
      moveTail(tail, firstChar);
      if (noPage) {
        eachMark([&](Mark& m) {
          if (m.on && m.page == pageCount_) --m.page;
        });
        for (uint8_t k = 0; k < boxCount_; ++k) {
          if (boxes_[k].page == pageCount_) --boxes_[k].page;
        }
        for (auto& f : float_) {
          if (f.page == pageCount_) --f.page;
        }
        if (dropCapPage_ == pageCount_) --dropCapPage_;
        if (--pageCount_ == 0) pageCharStart_ = 0;
      }
    } else {
      runCount_ = 0;
      imageCount_ = 0;
      linkCount_ = 0;
      pageY_ = sheet_.marginTop;
    }
    forcedTop_ = false;
    if (tableDepth_ > 0) {
      tableRepeatHeader();  // XOReader
      for (uint8_t d = 0; moves && d < tableDepth_ && d < kMaxTables; ++d) tables_[d].pageTopY = pageY_;
    }
  }

  // The lines of a closed block can stand behind the mark in the list, but above the
  // part that moves. They stay on this page, and a side line across the border is on both.
  void keepLines(Mark* tail) {
    for (uint16_t j = tail->image; j < imageCount_; ++j) {
      const PageImage line = images_[j];
      if (line.y >= tail->topY || strncmp(line.href, kRuleNames[0], 8) != 0) continue;
      const bool goesOn = line.y + line.height > tail->topY;
      if (goesOn && !isRuleName(line.href)) continue;  // of a table: see tablePageBreak
      const uint16_t at = tail->image;
      uint16_t last = j;  // the ones from `at` to here get a place later
      if (goesOn) {
        images_[j].height = static_cast<uint16_t>(line.y + line.height - tail->topY);
        images_[j].y = tail->topY;
        if (imageCount_ >= kMaxImagesPerPage) continue;
        last = imageCount_++;
      }
      memmove(images_ + at + 1, images_ + at, (last - at) * sizeof(PageImage));
      images_[at] = line;
      if (goesOn) images_[at].height = static_cast<uint16_t>(tail->topY - line.y);
      const auto later = [at, last](uint16_t* image) {
        if (*image >= at && *image <= last) ++*image;
      };
      for (uint8_t o = 0; o < boxCount_; ++o) {
        if (boxes_[o].page == pageCount_) later(&boxes_[o].image);
      }
      eachMark([&](Mark& m) {
        if (m.on && m.page == pageCount_) later(&m.image);
      });
      ++tail->image;
      j = last > j ? static_cast<uint16_t>(j + 1) : j;
    }
  }

  // The runs, images and links after the mark become the first ones of the
  // new page. Their texts are in the page's arena, which starts again: each
  // one moves down, in the sequence of their addresses.
  void moveTail(const Mark& tail, uint32_t oldFirstChar) {
    const int16_t dy = static_cast<int16_t>(sheet_.marginTop - tail.topY);
    uint32_t firstChar = tail.place;
    for (uint16_t k = tail.run; k < runCount_; ++k) {
      if (runs_[k].place == PageTextRun::kNoPlace) continue;
      const uint32_t first = oldFirstChar + runs_[k].place;
      if (imageCount_ == tail.image || first < firstChar) firstChar = first;  // an image has no place of its own
      break;
    }
    const auto down = [this](const char* text, uint32_t bytes) {
      auto* to = static_cast<char*>(pageArena_.alloc(bytes, 1));
      if (to != nullptr) memmove(to, text, bytes);
      return static_cast<const char*>(to);
    };
    // Links to one file share its name (placeLine). The first link here can
    // share it with one that stays on the old page: keep a copy.
    char shared[256] = "";
    const char* oldTarget = nullptr;
    const char* newTarget = nullptr;
    if (tail.link < linkCount_) {
      const PageLink& first = links_[tail.link];
      if (first.target + strlen(first.target) + 1 != first.fragment) snprintf(shared, sizeof(shared), "%s", first.target);
    }
    uint16_t r = tail.run, i = tail.image, l = tail.link;
    while (r < runCount_ || i < imageCount_ || l < linkCount_) {
      const char* run = r < runCount_ ? runs_[r].text : nullptr;
      const char* image = i < imageCount_ ? images_[i].href : nullptr;
      if (isRuleName(image)) {
        PageImage& to = images_[i - tail.image] = images_[i];
        to.y = static_cast<int16_t>(to.y + dy);
        ++i;
        continue;
      }
      const char* link = l < linkCount_ ? links_[l].fragment : nullptr;
      if (run != nullptr && (image == nullptr || run < image) && (link == nullptr || run < link)) {
        PageTextRun& to = runs_[r - tail.run] = runs_[r];
        to.text = down(run, to.len + (to.letterSpacingQ == kShapedRun ? 2u + shapedSource(run, to.len).bytes
                                                                      : 1u + 2u * static_cast<uint8_t>(run[to.len])));
        to.baselineY = static_cast<int16_t>(to.baselineY + dy);
        if (to.place != PageTextRun::kNoPlace) {
          const uint32_t place = oldFirstChar + to.place;
          to.place = static_cast<uint16_t>(place > firstChar ? place - firstChar : 0);
        }
        ++r;
      } else if (image != nullptr && (link == nullptr || image < link)) {
        PageImage& to = images_[i - tail.image] = images_[i];
        to.href = down(image, static_cast<uint32_t>(strlen(image)) + 1);
        to.y = static_cast<int16_t>(to.y + dy);
        ++i;
      } else {
        PageLink& to = links_[l - tail.link] = links_[l];
        if (to.target != oldTarget) {
          const char* from = l == tail.link && shared[0] != 0 ? shared : to.target;
          oldTarget = to.target;
          newTarget = down(from, static_cast<uint32_t>(strlen(from)) + 1);
        }
        to.target = newTarget;
        to.fragment = down(link, static_cast<uint32_t>(strlen(link)) + 1);
        to.y = static_cast<int16_t>(to.y + dy);
        ++l;
      }
    }
    runCount_ = static_cast<uint16_t>(runCount_ - tail.run);
    imageCount_ = static_cast<uint16_t>(imageCount_ - tail.image);
    linkCount_ = static_cast<uint16_t>(linkCount_ - tail.link);
    pageY_ = static_cast<int16_t>(pageY_ + dy);
    for (Float& f : float_) {
      if (f.w > 0 && f.page + 1 == pageCount_ && f.bottomY > tail.topY) {
        f.bottomY = static_cast<int16_t>(f.bottomY + dy);
        f.page = pageCount_;
      }
    }
    if (dropCapBottomY_ >= 0 && dropCapPage_ + 1 == pageCount_ && dropCapBottomY_ > tail.topY) {
      dropCapBottomY_ += dy;
      dropCapPage_ = pageCount_;
    }
    eachMark([&](Mark& m) {
      if (!m.on || m.page + 1 != pageCount_ || m.run < tail.run || m.image < tail.image) return;
      m.page = pageCount_;
      m.run = static_cast<uint16_t>(m.run - tail.run);
      m.image = static_cast<uint16_t>(m.image - tail.image);
      m.link = static_cast<uint16_t>(m.link - tail.link);
      m.topY = static_cast<int16_t>(m.topY + dy);
    });
    // The new page's first character, as startPage does.
    pageStarted_ = true;
    pageFirstChar_ = firstChar;
    pageCharStart_ = tail.placedEnd < firstChar ? tail.placedEnd : firstChar;
  }

  BookSource& source_;
  const ZipCatalog* zip_;  // nullptr for plain-text layout (no container)
  const LayoutParams& params_;
  Arena& scratch_;
  Arena& parseArena_;  // inflate/XML state (== scratch_ unless the caller split)
  Arena* bufArena_ = nullptr;  // XOReader: fixed buffers in place of scratch_ (optional)
  PageSink& sink_;
  char chapterDir_[512];

  char* parText_ = nullptr;
  char* breaks_ = nullptr;
  uint8_t* levels_ = nullptr;  // bidi embedding level per byte
  bool paraRtl_ = false;
  Span* spans_ = nullptr;
  PageTextRun* runs_ = nullptr;
  PageImage* images_ = nullptr;
  LineRec* lines_ = nullptr;
  Arena pageArena_;

  uint32_t parLen_ = 0;
  uint16_t spanCount_ = 0;
  uint32_t pendingMarginRootPct_ = 0;
  uint32_t lineCount_ = 0;
  ParaStyle para_{100, StyleNone, TextAlign::Start, 0, 0, 0, 0, 0, 40};
  bool pendingSpace_ = false;
  bool continued_ = false;

  ElemState stack_[kMaxElemDepth];
  uint8_t stackTop_ = 0;
  int stackOverflow_ = 0;
  int depth_ = 0;
  int suppress_ = 0;
  bool inBody_ = false;

  uint16_t runCount_ = 0;
  uint16_t imageCount_ = 0;
  int16_t pageY_ = 0;
  uint32_t pageCount_ = 0;
  mutable uint16_t lastSpan_ = 0;  // the last answer of spanAt()
  char* styleText_ = nullptr;
  // XOReader: heap blocks for the chapter's <style> texts and their sheet,
  // when the scratch is full.
  bool styleOnHeap_ = false;
  void* styleHeap_ = nullptr;
  void* styleSheetHeap_ = nullptr;
  uint32_t styleKept_ = 0;
  Arena styleArena_;
  uint32_t styleLen_ = 0;
  int inStyle_ = 0;
  bool chapterCssOk_ = false;
  bool chapterCssTried_ = false;
  CssStylesheetBuilder chapterBuilder_;

  // --- XOReader: CSS matching context --------------------------------------
  CssStylesheet uaSheet_{};
  CssElement cssPath_[kMaxElemDepth];
  CssElement cssSibs_[kMaxElemDepth * CssContext::kSiblingHistory];
  uint8_t cssSibCount_[kMaxElemDepth + 1] = {};
  uint8_t cssChildCount_[kMaxElemDepth + 1] = {};
  bool cssBlock_[kMaxElemDepth] = {};
  int32_t cssBottomPx_[kMaxElemDepth] = {};
  int16_t cssPullPx_[kMaxElemDepth] = {};  // XOReader: the same for a margin below zero
  uint8_t cssDepth_ = 0;
  uint16_t cssOverflow_ = 0;
  // --- XOReader: list markers --------------------------------------------------

  static constexpr uint8_t kMaxLists = 8;
  uint16_t listCounter_[kMaxLists] = {};
  uint8_t listDepth_ = 0;
  uint32_t pendingMarker_[8] = {};
  uint8_t pendingMarkerLen_ = 0;

  void listStart(const char* local, const char** atts) {
    if (strcmp(local, "ol") == 0 || strcmp(local, "ul") == 0) {
      uint16_t start = 1;
      if (const char* s = attrLocal(atts, "start")) start = static_cast<uint16_t>(atoi(s));
      if (listDepth_ < kMaxLists) listCounter_[listDepth_] = static_cast<uint16_t>(start - 1);
      ++listDepth_;
      return;
    }
    if (strcmp(local, "li") != 0 || listDepth_ == 0 || listDepth_ > kMaxLists) return;
    const uint16_t n = ++listCounter_[listDepth_ - 1];
    pendingMarkerLen_ = 0;
    const uint8_t style = stack_[stackTop_].listStyle;
    auto add = [&](uint32_t cp) {
      if (pendingMarkerLen_ < 7) pendingMarker_[pendingMarkerLen_++] = cp;
    };
    auto bullet = [&](uint32_t cp) { add(params_.font->covers(cp) ? cp : 0x2022); };
    if (style == 1) bullet(0x2022);
    else if (style == 2) bullet(0x25E6);
    else if (style == 3) bullet(0x25AA);
    else if (style == 4) {
      char buf[8];
      const int len = snprintf(buf, sizeof(buf), "%u", n);
      for (int k = 0; k < len; ++k) add(static_cast<uint32_t>(buf[k]));
      add('.');
    } else if (style == 5 || style == 6) {
      static const char* const kRoman[] = {"m", "cm", "d", "cd", "c", "xc", "l", "xl", "x", "ix", "v", "iv", "i"};
      static const uint16_t kValue[] = {1000, 900, 500, 400, 100, 90, 50, 40, 10, 9, 5, 4, 1};
      uint16_t v = n;
      for (int k = 0; k < 13; ++k) {
        while (v >= kValue[k]) {
          for (const char* r = kRoman[k]; *r; ++r) add(static_cast<uint32_t>(style == 6 ? *r - 32 : *r));
          v = static_cast<uint16_t>(v - kValue[k]);
        }
      }
      add('.');
    } else if (style == 7 || style == 8) {
      add(static_cast<uint32_t>((style == 8 ? 'A' : 'a') + (n - 1) % 26));
      add('.');
    }
  }

  void listEnd(const char* local) {
    if ((strcmp(local, "ol") == 0 || strcmp(local, "ul") == 0) && listDepth_ > 0) --listDepth_;
    if (strcmp(local, "li") == 0) pendingMarkerLen_ = 0;
  }

  // Appends the marker and a no-break space; the first line hangs left by
  // their width, so the marker sits in the item's indent, as browsers draw
  // list-style-position: outside.
  void insertMarker() {
    const uint16_t sizePx = sizePxForPct(currentSizePct());
    const uint8_t flags = static_cast<uint8_t>(currentFlags() & (StyleBold | StyleItalic));
    int32_t width16 = 0;
    const bool atStart = parLen_ == 0;
    pendingSpace_ = false;
    keepPlaces_ = true;
    for (uint8_t k = 0; k <= pendingMarkerLen_; ++k) {
      uint32_t cp = k < pendingMarkerLen_ ? pendingMarker_[k] : 0xA0;
      if (cp >= '0' && cp <= '9' && stack_[stackTop_].oldstyle &&
          params_.font->covers(figureBlock::OLDSTYLE + (cp - '0'))) {
        cp = figureBlock::OLDSTYLE + (cp - '0');
      }
      width16 += params_.fine != nullptr ? params_.fine->advance16(vertical::number(cp, vertical_), sizePx, flags)
                                         : params_.font->advance(cp, sizePx, flags) * 16;
      appendCodepoint(cp);
    }
    if (atStart && !stack_[stackTop_].listInside) para_.hangPx = static_cast<int16_t>((width16 + 8) >> 4);
    if (atStart) markerEnd_ = parLen_;
    for (uint8_t k = 0; atStart && k < dirMarkCount_; ++k) dirMarks_[k].at = static_cast<uint16_t>(parLen_);  // the number is before <span dir>
    keepPlaces_ = false;
    pendingMarkerLen_ = 0;
  }

  // --- XOReader: table columns ----------------------------------------------

  struct TableState {
    bool rtl;                  // the first column is at the right
    int16_t marginBottomPx;  // XOReader: the table's CSS bottom margin, carried after it
    int16_t lastRowH;        // XOReader: the height of the last row laid out on one page (0: none yet)
    uint8_t cols;   // 0 = not laid out as columns (cells stack)
    uint8_t cell;
    bool fixed;     // the first row fixed the column widths
    int16_t x[8];
    int16_t w[8];
    int16_t baseLeft;
    int16_t baseRight;
    int16_t avail;
    int16_t rowTopY;
    uint32_t rowTopPage;
    int16_t rowMaxY;
    uint32_t rowMaxPage;
    int16_t rowGap;
    uint8_t down[8];     // XOReader: rows that a cell from above still covers, this one included
    uint8_t span;        // colspan of the open cell
    uint8_t held;        // columns that a cell from above covers in this row
    uint8_t colPct[8];   // the widths of <col>, in %
    uint8_t colCount;
    uint16_t skip;       // column edges inside a cell of this row
    // Borders (collapsed): table box, column edges, the current row's lines.
    uint8_t box[4];      // table top, right, bottom, left
    uint8_t edge[9];     // vertical line width at each column edge (0 = left side)
    uint8_t rowTopLine;  // widest top border in the current row
    uint8_t rowBottomLine;
    bool inRow;
    bool firstRow;
    bool vActive;        // vertical lines run on this page from vStartY
    int16_t vStartY;
    int16_t lastRowBottomY;
    int16_t pageTopY;    // where table rows start on a continued page (below a repeated header)
    // Repeated header (<thead>): copied runs and lines, y relative to its top.
    bool inHead;
    bool headStarted;
    bool headStored;
    uint32_t headPage;
    int16_t headTopY;
    int16_t headHeight;
    uint16_t headRunStart;
    uint16_t headImageStart;
  };
  static constexpr uint8_t kMaxTables = 2;
  TableState tables_[kMaxTables] = {};
  uint8_t tableDepth_ = 0;
  uint16_t tableIndex_ = 0;
  const TableInfo* tableCols_ = nullptr;
  uint16_t tableColsCount_ = 0;
  const TableInfo* tableInfo_[kMaxTables] = {};

 public:
  void setTableColumns(const TableInfo* cols, uint16_t count) {
    tableCols_ = cols;
    tableColsCount_ = count;
  }
  // XOReader: the :has() pre-pass results (sorted by element number).
  void setHasMarks(const HasMark* marks, uint16_t count, const CssCompound* const* args, uint8_t argCount) {
    hasMarks_ = marks;
    hasMarkCount_ = count;
    hasArgs_ = args;
    hasArgCount_ = argCount;
  }
  uint32_t hasMaskFor(uint32_t ordinal) const {
    uint32_t lo = 0, hi = hasMarkCount_;
    while (lo < hi) {
      const uint32_t mid = (lo + hi) / 2;
      if (hasMarks_[mid].ordinal < ordinal) lo = mid + 1;
      else if (hasMarks_[mid].ordinal > ordinal) hi = mid;
      else return hasMarks_[mid].mask;
    }
    return 0;
  }
  const HasMark* hasMarks_ = nullptr;
  uint16_t hasMarkCount_ = 0;
  const CssCompound* const* hasArgs_ = nullptr;
  uint8_t hasArgCount_ = 0;
  uint32_t elemOrdinal_ = 0;  // element number in document order (as the :has() pre-pass counts)

 private:
  TableState* activeTable() {
    return tableDepth_ > 0 && tableDepth_ <= kMaxTables && tables_[tableDepth_ - 1].cols > 0
               ? &tables_[tableDepth_ - 1]
               : nullptr;
  }

  void tableStart(const char* local, const CssDecl& decl, const char** atts) {
    if (strcmp(local, "table") == 0) {
      flushParagraph();
      clearFloats();
      const uint16_t index = tableIndex_++;
      ++tableDepth_;
      if (tableDepth_ > kMaxTables) return;
      TableState& t = tables_[tableDepth_ - 1];
      t = TableState{};
      const TableInfo* info = index < tableColsCount_ ? &tableCols_[index] : nullptr;
      const uint8_t cols = info != nullptr ? info->cols : 0;
      if (cols < 2 || cols > 8) return;
      tableInfo_[tableDepth_ - 1] = info;
      t.cols = cols;
      for (int k = 0; k < 4; ++k) t.box[k] = decl.borderPx(k) > 0 ? static_cast<uint8_t>(decl.borderPx(k)) : 0;
      t.firstRow = true;
      t.rtl = stack_[stackTop_].dir == kDirRtl || (stack_[stackTop_].dir == kDirUnset && bookRtl_);
      t.baseLeft = stack_[stackTop_].insetPx;
      t.baseRight = stack_[stackTop_].rightInsetPx;
      t.avail = static_cast<int16_t>(sheet_.pageWidth - sheet_.marginLeft - sheet_.marginRight - t.baseLeft -
                                     t.baseRight);
      t.pageTopY = static_cast<int16_t>(sheet_.marginTop);
      // XOReader: the table's CSS margins (margin: 1em auto in SE). The top
      // margin collapses with a carried one and is dropped at a page top.
      {
        const int32_t em = sizePxForPct(currentSizePct());
        const int32_t top = decl.marginTopPct >= 0 ? em * decl.marginTopPct / 100 : 0;
        const int32_t before = top > carryBeforePx_ ? top : carryBeforePx_;
        if (pageY_ > sheet_.marginTop) advanceY(static_cast<int16_t>(before));
        carryBeforePx_ = 0;
        t.marginBottomPx = static_cast<int16_t>(decl.marginBottomPct >= 0 ? em * decl.marginBottomPct / 100 : 0);
      }
      // Keep a table whole: when its estimated height does not fit in the
      // space left but fits on an empty page, start it on the next page.
      {
        const int32_t em = sizePxForPct(currentSizePct());
        const int32_t lineH = static_cast<int32_t>(params_.font->lineHeight(static_cast<uint16_t>(em))) *
                              params_.lineSpacingPct / 100;
        const int32_t est = static_cast<int32_t>(info->estLines) * lineH + info->rows * (em / 2 + 2);
        const int32_t bottom = sheet_.pageHeight - sheet_.marginBottom;
        if (pageY_ > sheet_.marginTop && pageY_ + est > bottom && est <= bottom - sheet_.marginTop &&
            (runCount_ > 0 || imageCount_ > 0)) {
          emitPage();
        }
      }
      // A table narrower than the text width, with auto side margins, is
      // centered (estimate: max-content widths with 1 em of cell padding).
      if (decl.marginLeftAuto == 1 && decl.marginRightAuto == 1) {
        const int32_t em = sizePxForPct(currentSizePct());
        int32_t total = 0;
        for (uint8_t k = 0; k < cols; ++k) total += maxContentPx(*info, k, em) + em;
        if (total < t.avail) {
          const int16_t extra = static_cast<int16_t>((t.avail - total) / 2);
          t.baseLeft = static_cast<int16_t>(t.baseLeft + extra);
          t.baseRight = static_cast<int16_t>(t.baseRight + extra);
          t.avail = static_cast<int16_t>(t.avail - 2 * extra);
        }
      }
      return;
    }
    TableState* t = activeTable();
    if (t == nullptr) return;
    if (strcmp(local, "tr") == 0) {
      flushParagraph();
      // Keep a row whole: it needs the table's average row height (from the
      // pre-scan estimate), at least one line.
      const int32_t lineH = params_.font->lineHeight(sizePxForPct(currentSizePct()));
      const TableInfo* info = tableInfo_[tableDepth_ - 1];
      const int32_t rowLines = info != nullptr && info->rows > 0 ? (info->estLines + info->rows - 1) / info->rows : 1;
      int32_t rowH = lineH * (rowLines > 0 ? rowLines : 1) * params_.lineSpacingPct / 100 +
                     sizePxForPct(currentSizePct()) / 2;
      // XOReader: after the first row, the last row's real height is a better
      // guess (the pre-scan estimate gives each cell an equal share of the
      // width, so it overestimates: continued pages ended one row early).
      if (t->lastRowH > 0) rowH = t->lastRowH;
      if (pageY_ + rowH > sheet_.pageHeight - sheet_.marginBottom && (runCount_ > 0 || imageCount_ > 0)) {
        emitPage();
      }
      advanceY(static_cast<int16_t>(carryBeforePx_));
      carryBeforePx_ = 0;
      t->cell = 0;
      t->span = 1;
      t->held = 0;
      for (uint8_t k = 0; k < t->cols && k < 8; ++k) t->held = static_cast<uint8_t>(t->held | (t->down[k] > 0 ? 1u << k : 0));
      t->inRow = true;
      t->rowTopLine = static_cast<uint8_t>(maxU8(t->firstRow ? t->box[0] : 0, decl.borderPx(0) > 0 ? decl.borderPx(0) : 0));
      t->rowBottomLine = decl.borderPx(2) > 0 ? static_cast<uint8_t>(decl.borderPx(2)) : 0;
      t->rowTopY = static_cast<int16_t>(pageY_);
      t->rowTopPage = pageCount_;
      t->rowMaxY = static_cast<int16_t>(pageY_);
      t->rowMaxPage = pageCount_;
      t->rowGap = 0;
      if (t->inHead && !t->headStarted) {
        t->headStarted = true;
        t->headPage = pageCount_;
        t->headTopY = t->rowTopY;
        t->headRunStart = runCount_;
        t->headImageStart = imageCount_;
      }
      return;
    }
    if (strcmp(local, "td") != 0 && strcmp(local, "th") != 0) return;
    flushParagraph();
    while (t->cell < t->cols && t->down[t->cell] > 0) ++t->cell;
    if (t->cell >= t->cols) {  // more cells than the pre-scan found: below the row
      pageY_ = t->rowMaxY;
      return;
    }
    const uint8_t c = t->cell;
    const uint8_t span = spanAttr(atts, "colspan", static_cast<uint8_t>(t->cols - c));
    const uint8_t rows = spanAttr(atts, "rowspan", 200);
    t->span = span;
    for (uint8_t k = c; k < c + span; ++k) t->down[k] = rows;
    const int32_t sizePx = sizePxForPct(currentSizePct());
    const int32_t padL = decl.paddingLeftPct > 0 ? sizePx * decl.paddingLeftPct / 100 : 0;
    const int32_t padR = decl.paddingRightPct > 0 ? sizePx * decl.paddingRightPct / 100 : 0;
    for (uint8_t k = c; !t->fixed && k < c + span; ++k) {
      // A cell with 90 % and more: no help.
      fixColumn(*t, k, decl.widthPct > 0 && decl.widthPct < 90 ? decl.widthPct / span : 0, padL + padR, sizePx);
    }
    ElemState& s = stack_[stackTop_];
    if (s.align == TextAlign::Justify) s.align = TextAlign::Start;  // a column is too narrow for even gaps
    const uint8_t last = static_cast<uint8_t>(c + span - 1);
    const int32_t start = t->x[c], rest = t->avail - t->x[last] - t->w[last];  // beside the cell
    s.insetPx = static_cast<int16_t>(t->baseLeft + (t->rtl ? rest : start) + padL);
    s.rightInsetPx = static_cast<int16_t>(t->baseRight + (t->rtl ? start : rest) + padR);
    if (span > 1) {
      // The lines of the columns end above this row and go on below it.
      if (t->skip == 0 && t->vActive && pageCount_ == t->rowTopPage) {
        drawEdges(*t, t->rowTopY);
        t->vStartY = t->rowTopY;
      }
      for (uint8_t k = c + 1; k <= last; ++k) t->skip = static_cast<uint16_t>(t->skip | 1u << k);
    }
    // Borders of this cell: column edges and the row's lines (collapsed).
    const int first = t->rtl ? 1 : 3, second = t->rtl ? 3 : 1;  // the sides in the sequence of the columns
    if (decl.borderPx(first) > 0) t->edge[c] = maxU8(t->edge[c], decl.borderPx(first));
    if (decl.borderPx(second) > 0) t->edge[last + 1] = maxU8(t->edge[last + 1], decl.borderPx(second));
    if (c == 0) t->edge[0] = maxU8(t->edge[0], t->box[first]);
    if (last + 1 == t->cols) t->edge[last + 1] = maxU8(t->edge[last + 1], t->box[second]);
    if (decl.borderPx(0) > 0) t->rowTopLine = maxU8(t->rowTopLine, decl.borderPx(0));
    if (decl.borderPx(2) > 0) t->rowBottomLine = maxU8(t->rowBottomLine, decl.borderPx(2));
    if (!t->vActive && hasEdges(*t)) {
      t->vActive = true;
      t->vStartY = pageCount_ == t->rowTopPage ? t->rowTopY : t->pageTopY;
    }
    const int32_t padT = decl.paddingTopPct > 0 ? sizePx * decl.paddingTopPct / 100 : 0;
    pageY_ = static_cast<int16_t>((pageCount_ == t->rowTopPage ? t->rowTopY : t->pageTopY) +
                                  (pageCount_ == t->rowTopPage ? t->rowTopLine : 0) + padT);
    carryBeforePx_ = 0;
    const int32_t padB = decl.paddingBottomPct > 0 ? sizePx * decl.paddingBottomPct / 100 : 0;
    if (padB > t->rowGap) t->rowGap = static_cast<int16_t>(padB);
  }

  static uint8_t maxU8(int32_t a, int32_t b) {
    const int32_t m = a > b ? a : b;
    return static_cast<uint8_t>(m < 0 ? 0 : (m > 255 ? 255 : m));
  }

  static bool hasEdges(const TableState& t) {
    for (uint8_t k = 0; k <= t.cols && k < 9; ++k) {
      if (t.edge[k] > 0) return true;
    }
    return false;
  }

  // A filled box for a table line; like the <hr> rule, a page image with a
  // reserved name. Lines past the page's image capacity are dropped.
  void addRuleBox(int32_t x, int32_t y, int32_t w, int32_t h, uint8_t style = 1) {
    if (w <= 0 || h <= 0 || imageCount_ >= kMaxImagesPerPage) return;
    const char* name = pageArena_.strdup(kRuleNames[style < 5 ? style : 1]);
    if (name == nullptr) return;
    PageImage& img = images_[imageCount_++];
    img.href = name;
    img.x = static_cast<int16_t>(x);
    img.y = static_cast<int16_t>(y);
    img.width = static_cast<uint16_t>(w);
    img.height = static_cast<uint16_t>(h);
  }

  // The column lines of a table from vStartY down to `endY` on this page.
  void drawEdges(TableState& t, int32_t endY) {
    if (!t.vActive || endY <= t.vStartY) return;
    const int32_t left = sheet_.marginLeft + t.baseLeft;
    for (uint8_t k = 0; k <= t.cols && k < 9; ++k) {
      const uint8_t w = t.edge[k];
      if (w == 0 || (t.skip >> k & 1) != 0) continue;
      int32_t x = k == 0 ? left : k == t.cols ? left + t.avail - w : left + t.x[k] - w / 2;
      if (t.rtl) x = 2 * left + t.avail - x - w;
      addRuleBox(x, t.vStartY, w, endY - t.vStartY);
    }
  }

  // Before a page is emitted inside a table: close its column lines (and a
  // split row's top line) on this page; they go on from the next page top.
  void tablePageBreak() {
    for (uint8_t d = 0; d < tableDepth_ && d < kMaxTables; ++d) {
      TableState& t = tables_[d];
      if (t.cols == 0) continue;
      if (t.inRow && t.rowTopLine > 0 && pageCount_ == t.rowTopPage) {
        addRuleBox(sheet_.marginLeft + t.baseLeft, t.rowTopY, t.avail, t.rowTopLine);
        t.rowTopLine = 0;
      }
      drawEdges(t, t.inRow ? sheet_.pageHeight - sheet_.marginBottom : t.lastRowBottomY);
      if (t.vActive) t.vStartY = static_cast<int16_t>(sheet_.marginTop);
    }
  }

  // After a page break inside a table body: the copied <thead> rows at the
  // page top; rows go on below them.
  void tableRepeatHeader() {
    for (uint8_t d = 0; d < tableDepth_ && d < kMaxTables; ++d) {
      TableState& t = tables_[d];
      t.pageTopY = static_cast<int16_t>(sheet_.marginTop);
      if (t.cols == 0 || !t.headStored || t.inHead || !params_.repeatTableHeader) continue;
      const int32_t dy = sheet_.marginTop - t.headTopY;
      for (uint8_t k = 0; k < headRunCount_ && runCount_ < kMaxRunsPerPage; ++k) {
        PageTextRun r = headRuns_[k];
        r.baselineY = static_cast<int16_t>(r.baselineY + dy);
        r.place = PageTextRun::kNoPlace;  // it is on the page of the real header
        runs_[runCount_++] = r;
      }
      for (uint8_t k = 0; k < headLineCount_; ++k) {
        const PageImage& l = headLines_[k];
        addRuleBox(l.x, l.y + dy, l.width, l.height);
      }
      t.pageTopY = static_cast<int16_t>(sheet_.marginTop + t.headHeight);
      pageY_ = t.pageTopY;
      if (t.vActive) t.vStartY = static_cast<int16_t>(sheet_.marginTop);
    }
  }

  // <thead>: remember where its rows start; at its end, copy them.
  void theadStart() {
    TableState* t = activeTable();
    if (t == nullptr) return;
    t->inHead = true;
    t->headStarted = false;
  }

  void theadEnd() {
    TableState* t = activeTable();
    if (t == nullptr || !t->inHead) return;
    t->inHead = false;
    if (!t->headStarted || pageCount_ != t->headPage) return;
    headRunCount_ = 0;
    headLineCount_ = 0;
    headTextLen_ = 0;
    for (uint16_t k = t->headRunStart; k < runCount_ && headRunCount_ < kHeadRuns; ++k) {
      const PageTextRun& r = runs_[k];
      const uint32_t bytes = r.len + (r.letterSpacingQ == kShapedRun ? 2u + shapedSource(r.text, r.len).bytes : 0u);
      if (headTextLen_ + bytes > sizeof(headText_)) break;
      memcpy(headText_ + headTextLen_, r.text, bytes);
      headRuns_[headRunCount_] = r;
      headRuns_[headRunCount_].text = headText_ + headTextLen_;
      headTextLen_ = static_cast<uint16_t>(headTextLen_ + bytes);
      ++headRunCount_;
    }
    for (uint16_t k = t->headImageStart; k < imageCount_ && headLineCount_ < kHeadLines; ++k) {
      if (images_[k].href != nullptr && strncmp(images_[k].href, "#xo:rule", 8) == 0) {
        headLines_[headLineCount_++] = images_[k];
      }
    }
    t->headHeight = static_cast<int16_t>(pageY_ - t->headTopY);
    t->headStored = headRunCount_ > 0 && t->headHeight > 0 &&
                    t->headHeight < (sheet_.pageHeight - sheet_.marginTop - sheet_.marginBottom) / 3;
  }

  static constexpr uint8_t kHeadRuns = 32;
  static constexpr uint8_t kHeadLines = 12;
  PageTextRun headRuns_[kHeadRuns] = {};
  PageImage headLines_[kHeadLines] = {};
  char headText_[1024] = {};
  uint16_t headTextLen_ = 0;
  uint8_t headRunCount_ = 0;
  uint8_t headLineCount_ = 0;

  // Widths from the pre-scan, measured at the base size in the regular
  // style; scaled to the cell's size, with 10 % for bold and small caps.
  int32_t minContentPx(const TableInfo& info, uint8_t col, int32_t em) const {
    return col < 8 ? static_cast<int32_t>(info.maxWord[col]) * em * 110 / (100 * params_.baseSizePx) : em;
  }
  int32_t maxContentPx(const TableInfo& info, uint8_t col, int32_t em) const {
    const int32_t w = col < 8 ? static_cast<int32_t>(info.maxCell[col]) * em * 110 / (100 * params_.baseSizePx) : em;
    const int32_t m = minContentPx(info, col, em);
    return w > m ? w : m;
  }

  // Automatic table layout: the place and width of column `c`; the columns
  // before it have theirs.
  void fixColumn(TableState& t, uint8_t c, int32_t widthPct, int32_t pad, int32_t sizePx) {
    // Automatic table layout, column by column: a CSS % width (at least
    // the longest word), else the max-content width when everything left
    // fits, else the min-content width plus a share of the rest.
    const TableInfo& info = *tableInfo_[tableDepth_ - 1];
    const int16_t x = c == 0 ? 0 : static_cast<int16_t>(t.x[c - 1] + t.w[c - 1]);
    const int32_t left = t.avail - x;
    int32_t sumMin = 0, sumMax = 0;
    for (uint8_t k = c; k < t.cols; ++k) {
      sumMin += minContentPx(info, k, sizePx) + pad;
      sumMax += maxContentPx(info, k, sizePx) + pad;
    }
    const int32_t minW = minContentPx(info, c, sizePx) + pad;
    const int32_t maxW = maxContentPx(info, c, sizePx) + pad;
    int32_t w;
    if (c + 1 == t.cols) {
      w = left;
    } else if (widthPct > 0 && sumMin <= left) {
      w = t.avail * widthPct / 100;
      if (w < minW) w = minW;
    } else if (sumMax <= left) {
      w = maxW;
    } else if (c < 8 && t.colPct[c] > 0 && sumMin < left) {
      // <col width>: many tools write equal ones, so the words come first.
      w = t.avail * t.colPct[c] / 100;
      if (w > maxW) w = maxW;  // another column needs the space
      if (w < minW) w = minW;
    } else if (sumMin >= left) {
      // Too narrow for the longest words: only the widest columns give
      // space, down to one common width.
      int32_t most = left;
      for (int round = 0; round < 8; ++round) {
        int32_t rest = left, wide = 0;
        for (uint8_t k = c; k < t.cols; ++k) {
          const int32_t m = minContentPx(info, k, sizePx) * 102 / 110 + pad;  // without the reserve
          if (m > most) ++wide;
          else rest -= m;
        }
        const int32_t next = wide > 0 ? rest / wide : (left - (rest > 0 ? 0 : -rest)) / (t.cols - c);
        if (next == most || (wide == 0 && rest >= 0)) break;
        most = next > 8 ? next : 8;
      }
      const int32_t tight = minContentPx(info, c, sizePx) * 102 / 110 + pad;
      w = tight < most ? tight : most;
    } else {
      w = minW + static_cast<int32_t>(static_cast<int64_t>(left - sumMin) * (maxW - minW) /
                                      (sumMax - sumMin > 0 ? sumMax - sumMin : 1));
    }
    // The other columns keep the width of their longest words.
    int32_t keep = (t.cols - c - 1) * 16;
    if (sumMin < left && sumMin - minW > keep) keep = sumMin - minW;
    if (w > left - keep) w = left - keep;
    if (w < 8) w = 8;
    t.x[c] = x;
    t.w[c] = static_cast<int16_t>(w);
  }

  static uint8_t spanAttr(const char** atts, const char* name, uint8_t most) {
    const char* v = attrLocal(atts, name);
    const int n = v != nullptr ? atoi(v) : 1;
    return static_cast<uint8_t>(n < 1 ? 1 : n > most ? most : n);
  }
  // A line across the table, but not through the cells of the columns in `not_`.
  void rowLine(const TableState& t, int32_t y, uint8_t height, uint8_t not_) {
    const int32_t left = sheet_.marginLeft + t.baseLeft;
    if (not_ == 0) {
      addRuleBox(left, y, t.avail, height);
      return;
    }
    for (uint8_t k = 0; k < t.cols && k < 8;) {
      if ((not_ >> k & 1) != 0) {
        ++k;
        continue;
      }
      uint8_t end = k;
      while (end + 1 < t.cols && end < 7 && (not_ >> (end + 1) & 1) == 0) ++end;
      const int32_t right = end + 1 == t.cols ? t.avail : t.x[end] + t.w[end];
      addRuleBox(t.rtl ? left + t.avail - right : left + t.x[k], y, right - t.x[k], height);
      k = static_cast<uint8_t>(end + 1);
    }
  }

  void tableEnd(const char* local) {
    if (strcmp(local, "table") == 0) {
      if (TableState* t = activeTable()) {
        const int32_t left = sheet_.marginLeft + t->baseLeft;
        if (t->box[2] > 0 && !t->firstRow) {
          addRuleBox(left, pageY_, t->avail, t->box[2]);
          pageY_ = static_cast<int16_t>(pageY_ + t->box[2]);
        }
        drawEdges(*t, pageY_);
        t->vActive = false;
        if (t->marginBottomPx > carryBeforePx_) carryBeforePx_ = t->marginBottomPx;
      }
      if (tableDepth_ > 0) --tableDepth_;
      return;
    }
    TableState* t = activeTable();
    if (t == nullptr) return;
    if (strcmp(local, "td") == 0 || strcmp(local, "th") == 0) {
      if (pageCount_ > t->rowMaxPage) {
        t->rowMaxPage = pageCount_;
        t->rowMaxY = static_cast<int16_t>(pageY_);
      } else if (pageY_ > t->rowMaxY) {
        t->rowMaxY = static_cast<int16_t>(pageY_);
      }
      carryBeforePx_ = 0;
      if (t->cell < 200) t->cell = static_cast<uint8_t>(t->cell + (t->cell < t->cols ? t->span : 1));
    } else if (strcmp(local, "tr") == 0) {
      // Columns that the first row does not have.
      for (uint8_t k = t->cell; !t->fixed && k < t->cols; ++k) fixColumn(*t, k, 0, 0, sizePxForPct(currentSizePct()));
      t->fixed = true;
      t->inRow = false;
      t->firstRow = false;
      if (t->rowTopLine > 0 && pageCount_ == t->rowTopPage) rowLine(*t, t->rowTopY, t->rowTopLine, t->held);
      const int32_t bottom = t->rowMaxY + t->rowGap;
      uint8_t open = 0;  // columns whose cell goes on in the next row
      for (uint8_t k = 0; k < t->cols && k < 8; ++k) {
        if (t->down[k] > 0 && --t->down[k] > 0) open = static_cast<uint8_t>(open | 1u << k);
      }
      if (t->rowBottomLine > 0) rowLine(*t, bottom, t->rowBottomLine, open);
      pageY_ = static_cast<int16_t>(bottom + t->rowBottomLine);
      if (t->skip != 0) {
        drawEdges(*t, pageY_);
        t->vStartY = pageY_;
        t->skip = 0;
      }
      if (pageCount_ == t->rowTopPage) t->lastRowH = static_cast<int16_t>(pageY_ - t->rowTopY);
      t->lastRowBottomY = pageY_;
      carryBeforePx_ = 0;
    }
  }

  int32_t carryBeforePx_ = 0;  // margin passed on from empty containers
  // XOReader: the digits just appended (for fractions).
  uint8_t digitRun_[8] = {};
  uint32_t digitRunLen_ = 0;
  uint32_t digitRunStart_ = 0;
  uint32_t digitRunEnd_ = UINT32_MAX;
  bool fracDenominator_ = false;
  uint8_t latchOwner_ = 0;     // CSS depth of the element that latched the paragraph

  // The small-cap codepoint for `cp`, or `cp` itself (not a letter).
  uint32_t smallCapFor(uint32_t cp, bool allSmallCaps) const {
    const uint32_t lowerCp = allSmallCaps ? caseMap::toLower(cp) : cp;
    const uint32_t block = smallCapsBlock::glyphFor(lowerCp);
    if (block != 0 && params_.font->covers(block)) return block;
    // No small-caps glyph: the capital (no scaling in this POC).
    const uint32_t upper = caseMap::toUpper(lowerCp);
    return upper != lowerCp ? upper : cp;
  }

  void appendCodepoint(uint32_t cp) {
    if (cp < 0x80) {
      appendRaw(static_cast<char>(cp));
    } else if (cp < 0x800) {
      appendRaw(static_cast<char>(0xC0 | (cp >> 6)));
      appendRaw(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
      appendRaw(static_cast<char>(0xE0 | (cp >> 12)));
      appendRaw(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      appendRaw(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
      appendRaw(static_cast<char>(0xF0 | (cp >> 18)));
      appendRaw(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
      appendRaw(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      appendRaw(static_cast<char>(0x80 | (cp & 0x3F)));
    }
  }

  int32_t pendingSpaceBeforePx() const {
    return static_cast<int32_t>(paragraphSizePx()) * para_.spaceBeforePct * params_.paragraphSpacingPct / 10000;
  }

  // XOReader: an <hr> as a horizontal rule (SE draws a 25 % rule). It is a
  // page image with a reserved name that PageRenderer fills with ink.
  void placeRule(const CssDecl& decl) {
    clearFloats();
    const int32_t sizePx = params_.baseSizePx;
    const int32_t top = decl.marginTopPct >= 0 ? sizePx * decl.marginTopPct / 100 : sizePx / 2;
    const int32_t bottom = decl.marginBottomPct >= 0 ? sizePx * decl.marginBottomPct / 100 : sizePx / 2;
    const int32_t thickness = sizePx / 14 > 1 ? sizePx / 14 : 1;
    const int32_t inset = stack_[stackTop_].insetPx;
    const int32_t contentW =
        sheet_.pageWidth - sheet_.marginLeft - sheet_.marginRight - inset - stack_[stackTop_].rightInsetPx;
    const int32_t w = contentW * (decl.widthPct > 0 ? decl.widthPct : 100) / 100;
    if (pageY_ + top + thickness + bottom > sheet_.pageHeight - sheet_.marginBottom &&
        (runCount_ > 0 || imageCount_ > 0)) {
      emitPage();
    }
    advanceY(static_cast<int16_t>(top > carryBeforePx_ ? top : carryBeforePx_));
    carryBeforePx_ = 0;
    const char* name = pageArena_.strdup("#xo:rule");
    if (name == nullptr || imageCount_ >= kMaxImagesPerPage) {
      failed_ = name == nullptr;
      return;
    }
    noteTop();
    if (keepDepth_ == 0) keep_.on = false;
    PageImage& img = images_[imageCount_++];
    img.href = name;
    img.width = static_cast<uint16_t>(w);
    img.height = static_cast<uint16_t>(thickness);
    img.x = static_cast<int16_t>(sheet_.marginLeft + inset + (contentW - w) / 2);
    img.y = pageY_;
    startPage(sourceChars_);
    pageY_ = static_cast<int16_t>(pageY_ + thickness);
    carryBeforePx_ = bottom;
  }

  // Opens a CSS context entry for an element. Returns false when the
  // context is full (the element is then styled as its parent).
  bool cssOpen(const char* local, const char** atts) {
    if (cssDepth_ >= kMaxElemDepth) {
      ++cssOverflow_;
      return false;
    }
    const uint8_t d = cssDepth_;
    CssElement& e = cssPath_[d];
    fillCssElement(e, local, atts);
    e.firstChild = cssChildCount_[d] == 0 ? 1 : 0;
    e.hasMask = hasMaskFor(elemOrdinal_);  // XOReader: from the :has() pre-pass
    cssSibCount_[d + 1] = 0;
    cssChildCount_[d + 1] = 0;
    cssDepth_ = static_cast<uint8_t>(d + 1);
    return true;
  }

  // Closes the innermost entry: it becomes the nearest previous sibling at
  // its depth.
  void cssClose() {
    if (cssOverflow_ > 0) {
      --cssOverflow_;
      return;
    }
    if (cssDepth_ == 0) return;
    const uint8_t d = static_cast<uint8_t>(--cssDepth_);
    constexpr uint8_t kHist = CssContext::kSiblingHistory;
    CssElement* hist = &cssSibs_[d * kHist];
    const uint8_t n = cssSibCount_[d] < kHist ? static_cast<uint8_t>(cssSibCount_[d] + 1) : kHist;
    for (int k = n - 1; k > 0; --k) hist[k] = hist[k - 1];
    hist[0] = cssPath_[d];
    cssSibCount_[d] = n;
    if (cssChildCount_[d] < 255) ++cssChildCount_[d];
  }

  // XOReader: the size of a drop cap. The book only says that there is one: its
  // size cannot fit every font and line height. The letter fills two lines:
  // its top is level with the capitals of the first line and its foot is on
  // the second. A font without letters that large gives its largest ones; when
  // they do not reach the second line, the letter stands on the first line.
  // False: the font has nothing larger than the text.
  static bool opensText(uint32_t cp) {  // an opening quote or bracket
    return cp == '"' || cp == '\'' || cp == '(' || cp == '[' || cp == 0xAB || cp == 0xBF || cp == 0xA1 || cp == 0x2018 || cp == 0x201C ||
           cp == 0x201A || cp == 0x201E || cp == 0x2039 || cjLeadingHalf(cp);
  }

  bool dropCapMetrics(uint16_t sizePx, int16_t lineHeight) {
    const int32_t textCap = params_.fine != nullptr ? params_.fine->capHeight(sizePx, para_.baseFlags) : 0;
    if (textCap <= 0) {  // a font without this knowledge: the size of the book
      const uint32_t capPx = static_cast<uint32_t>(sizePx) * para_.dropCapPct / 100;
      para_.dropCapPx = static_cast<uint16_t>(capPx > 255 ? 255 : capPx);
      const int32_t lines = (params_.font->ascent(para_.dropCapPx) + lineHeight / 2) / lineHeight;
      para_.dropCapLines = static_cast<uint8_t>(lines < 2 ? 2 : (lines > 6 ? 6 : lines));
      return true;
    }
    para_.dropCapPx = params_.fine->dropCapSize(textCap + lineHeight, sizePx, para_.baseFlags);
    if (para_.dropCapPx == 0) return false;
    const int32_t over = params_.fine->capHeight(para_.dropCapPx, para_.baseFlags) - textCap;
    para_.dropCapLines = over * 2 >= lineHeight ? 2 : 1;
    return true;
  }

  // XOReader: the drop cap's run, beside the first lines: its baseline on
  // the baseline of the last line beside it.
  void placeDropCap(int16_t lineHeight) {
    char* text = static_cast<char*>(pageArena_.alloc(13, 1));
    if (text == nullptr || runCount_ >= kMaxRunsPerPage) return;
    uint32_t len = para_.dropCapBefore != 0 ? encodeUtf8(para_.dropCapBefore, text) : 0;
    len += encodeUtf8(para_.dropCapCp, text + len);
    char* step = text + len + 1;  // place steps
    text[len] = 0;
    if (dropCapNoPlace_ == 1) {  // the quote is not in the source
      ++text[len];
      *step++ = 0;
      *step++ = 0;
    }
    if (dropCapJoined_ > 0) {
      ++text[len];
      *step++ = para_.dropCapBefore != 0 ? 1 : 0;
      *step++ = static_cast<char>(kWideLetter + (dropCapJoined_ < 4 ? dropCapJoined_ : 4));
    }
    runs_[runCount_++] = {text,
                          static_cast<uint16_t>(len),
                          static_cast<int16_t>(paraRtl_ ? sheet_.pageWidth - sheet_.marginRight - para_.rightIndentPx - para_.dropCapW + paragraphSizePx() / 4
                                                        : sheet_.marginLeft + para_.indentPx),
                          static_cast<int16_t>(pageY_ + baselineOffset(gridPx_) + (para_.dropCapLines - 1) * lineHeight),
                          para_.dropCapPx,
                          static_cast<uint8_t>(para_.baseFlags & ~(kStyleSmallCaps | kStyleAllSmallCaps)),
                          0,
                          static_cast<uint16_t>(dropCapNoPlace_ != 2 && dropCapPlace_ - pageFirstChar_ < PageTextRun::kNoPlace
                                                    ? dropCapPlace_ - pageFirstChar_
                                                    : PageTextRun::kNoPlace),
                          nullptr, 0, false, false, false, 0, false};
    runs_[runCount_ - 1].startsLine = startsLine_;
    runs_[runCount_ - 1].rtl = paraRtl_;
    startsLine_ = false;
    dropCapBottomY_ = pageY_ + para_.dropCapBeside * lineHeight;
    dropCapPage_ = pageCount_;
  }
  int32_t dropCapBottomY_ = -1;
  uint32_t dropCapPage_ = 0;
  uint32_t placeIdx_ = 0;  // XOReader: index of the line being placed in its paragraph

  CssDecl cssCascadePseudo(uint8_t pseudo) {
    CssContext ctx;
    ctx.path = cssPath_;
    ctx.depth = cssDepth_;
    ctx.siblings = cssSibs_;
    ctx.siblingCount = cssSibCount_;
    ctx.hasArgs = hasArgs_;
    ctx.hasCount = hasArgCount_;
    const CssStylesheet* sheets[4] = {&uaSheet_, params_.userStylesheet, params_.stylesheet,
                                      chapterSheet_.ruleCount > 0 ? &chapterSheet_ : nullptr};
    return withWidths(cascadeFor(sheets, 4, ctx, nullptr, pseudo));
  }

  // Older books: <p align="center">, <center>.
  static TextAlign alignAttr(const char* local, const char** atts) {
    if (strcmp(local, "center") == 0) return TextAlign::Center;
    if (local[0] != 'p' && local[0] != 'd' && local[0] != 'h' && local[0] != 't' && local[0] != 'c') return TextAlign::Inherit;
    if (strcmp(local, "table") == 0 || strcmp(local, "hr") == 0 || strcmp(local, "col") == 0) return TextAlign::Inherit;  // the place of the box
    const char* v = attrLocal(atts, "align");
    if (v == nullptr) return TextAlign::Inherit;
    static constexpr struct { const char* name; TextAlign align; } kValues[] = {
        {"center", TextAlign::Center}, {"middle", TextAlign::Center}, {"left", TextAlign::Left}, {"right", TextAlign::Right}, {"justify", TextAlign::Justify}};
    for (const auto& k : kValues) {
      if (strcasecmp(v, k.name) == 0) return k.align;
    }
    return TextAlign::Inherit;
  }

  CssDecl cssCascade(const CssDecl* inlineDecl, bool widths = true, TextAlign align = TextAlign::Inherit, bool rtl = false) {
    CssContext ctx;
    ctx.path = cssPath_;
    ctx.depth = cssDepth_;
    ctx.siblings = cssSibs_;
    ctx.siblingCount = cssSibCount_;
    ctx.hasArgs = hasArgs_;
    ctx.hasCount = hasArgCount_;
    const CssStylesheet* sheets[4] = {&uaSheet_, params_.userStylesheet, params_.stylesheet,
                                      chapterSheet_.ruleCount > 0 ? &chapterSheet_ : nullptr};
    const CssDecl d = cascadeFor(sheets, 4, ctx, inlineDecl, kPseudoNone, align, rtl);
    return widths ? withWidths(d) : d;
  }
  // Margins and padding in % of the container's width, as % of em (kCssOfWidth).
  CssDecl withWidths(CssDecl d) const {
    int16_t* const values[] = {&d.marginLeftPct, &d.marginRightPct, &d.marginBottomPct, &d.paddingLeftPct,
                               &d.paddingRightPct, &d.paddingTopPct, &d.paddingBottomPct};
    // Lengths in px, pt and rem, as % of the element's own em.
    int16_t* const lengths[] = {&d.marginLeftPct, &d.marginRightPct, &d.marginBottomPct, &d.paddingLeftPct, &d.paddingRightPct,
                                &d.paddingTopPct, &d.paddingBottomPct, &d.marginTopPct, &d.textIndentPct, &d.lineHeightPct,
                                &d.marginLeftNegPct, &d.marginTopNegPct, &d.marginBottomNegPct, &d.widthEm, &d.maxWidthEm, &d.heightEm};
    int32_t size = 0;
    for (int16_t* v : lengths) {
      if (*v < kCssOfRoot && *v > -kCssOfRoot) continue;
      if (size == 0) size = sizePctFor(stack_[stackTop_], d);
      const int32_t own = (*v > 0 ? *v - kCssOfRoot : *v + kCssOfRoot) * 100 / size;
      const int32_t most = v == &d.widthEm || v == &d.maxWidthEm || v == &d.heightEm ? 10000 : 1000;
      *v = static_cast<int16_t>(own > most ? most : own < -most ? -most : own != 0 ? own : *v > 0 ? 1 : -1);
    }
    int32_t width = 0, em = 0;
    for (int16_t* v : values) {
      if (*v < kCssOfWidth) continue;
      if (em == 0) {
        const ElemState& parent = stack_[stackTop_];
        width = sheet_.pageWidth - sheet_.marginLeft - sheet_.marginRight - parent.insetPx - parent.rightInsetPx;
        em = sizePxForPct(sizePctFor(parent, d));
      }
      const int32_t pct = width > 0 && em > 0 ? width * (*v - kCssOfWidth) / 10 / em : 0;
      *v = static_cast<int16_t>(pct < 1000 ? pct : 1000);
    }
    return d;
  }
  CssStylesheet chapterSheet_{};
  char linkPool_[1024];  // paths and fragments
  uint16_t linkPoolUsed_ = 0;
  uint16_t linkPath_[kMaxLinksPerPar];  // in linkPool_; links to one file share it
  uint16_t linkFrag_[kMaxLinksPerPar];
  uint8_t parLinkCount_ = 0;
  uint8_t currentLink_ = 0;
  PageLink* links_ = nullptr;
  uint16_t linkCount_ = 0;
  const ProbedImage* probed_ = nullptr;  // pre-scanned image dimensions
  uint16_t probedCount_ = 0;
  bool lastBreakShy_ = false;   // last ALLOWBREAK sat on a soft hyphen
  uint32_t pageCharStart_ = 0;  // anchor of the page being assembled
  uint32_t markerEnd_ = 0;      // XOReader: the list marker's end in the paragraph's text
  bool failed_ = false;
};

}  // namespace

namespace {

// Image pre-scan: gather image hrefs in a collector parse (reading the
// chapter from `chapterSource`), then probe each target's dimensions in the
// BOOK container with only one inflate stream alive at a time. The table
// sits below the layout buffers; everything else the pre-scan used is
// released before the main parse, so the chapter peak stays at the
// text-chapter level. Failures here are non-fatal — the main parse reports
// real errors, and unprobed images fall back to the inline probe.
void prescanImages(BookSource& bookSource, const ZipCatalog* zip, BookSource& chapterSource,
                   const ZipEntry& entry, const char* chapterHref, Arena& scratch,
                   Arena& parseArena, bool mentionsImages, ProbedImage** probedOut, uint16_t* probedCountOut) {
  *probedOut = nullptr;
  *probedCountOut = 0;
  if (zip == nullptr) return;
  const size_t tableMark = scratch.mark();
  ProbedImage* probed = nullptr;
  uint16_t probedCount = 0;
  if (mentionsImages) {
    probed = scratch.allocArray<ProbedImage>(kMaxProbedImages);
    if (probed != nullptr) {
      ImageCollector collector(chapterHref, scratch, probed, kMaxProbedImages);
      if (XmlSax::parseEntry(chapterSource, entry, parseArena, collector,
                             /*filterHtmlEntities=*/true) == BookStatus::Ok ||
          collector.count() > 0) {
        probedCount = collector.count();
        // Resolve each collected href through the catalog's hash lookup (the
        // same name hash find() keys on) -- virtual, so an SD-backed catalog
        // serves this without an in-RAM entry table. A missing target keeps
        // kind=Unknown and layout skips the image, exactly as the inline
        // probe path did.
        for (uint16_t i = 0; i < probedCount; ++i) {
          const ZipEntry* target = zip->findByHash(probed[i].hrefHash);
          if (target != nullptr) probeImage(bookSource, *target, parseArena, &probed[i].info);
        }
      }
    }
    if (probedCount == 0) {
      scratch.release(tableMark);  // reclaim the unused table
      probed = nullptr;
    }
  }
  // No parseArena release here: every helper above self-releases its own
  // allocations, and in single-arena mode a release to a pre-table mark
  // would clobber the probed table (parseArena aliases scratch then).
  *probedOut = probed;
  *probedCountOut = probedCount;
}

}  // namespace

void ChapterScan::feed(const char* data, uint32_t len) {
  static const char kTable[] = "<table";
  char c1 = c1_, c2 = c2_;
  uint8_t matched = matched_;
  for (uint32_t i = 0; i < len; ++i) {
    const char c = data[i];
    if (c == 'm' && c1 == 'i' && (c2 == '<' || c2 == ':')) flags |= kImages;
    if (c == kTable[matched]) {
      if (++matched == 6) {
        flags |= kTables;
        matched = 0;
      }
    } else {
      matched = c == '<' ? 1 : 0;
    }
    c2 = c1;
    c1 = c;
  }
  c1_ = c1;
  c2_ = c2;
  matched_ = matched;
}

uint8_t ChapterLayout::scanChapter(BookSource& chapterSource, const ZipEntry& entry, Arena& scratch) {
  constexpr uint8_t kAll = ChapterScan::kImages | ChapterScan::kTables;
  const size_t marked = scratch.mark();
  ZipEntryReader reader;
  ChapterScan scan;
  char* buf = nullptr;
  if (reader.open(chapterSource, entry, scratch) == BookStatus::Ok) buf = static_cast<char*>(scratch.alloc(2048, 1));
  if (buf == nullptr) {
    scratch.release(marked);
    return ChapterScan::kKnown | kAll;  // let the pre-passes (and then layout) surface errors
  }
  while ((scan.flags & kAll) != kAll) {
    const int32_t n = reader.read(buf, 2048);
    if (n <= 0) break;
    scan.feed(buf, static_cast<uint32_t>(n));
  }
  scratch.release(marked);
  return ChapterScan::kKnown | scan.flags;
}

BookStatus ChapterLayout::collectImages(BookSource& chapterSource, const ZipEntry& entry,
                                        const char* chapterHref, Arena& scratch,
                                        void (*fn)(uint32_t hrefHash, void* user), void* user) {
  const size_t mark = scratch.mark();
  ProbedImage* table = scratch.allocArray<ProbedImage>(kMaxProbedImages);
  if (table == nullptr) return BookStatus::OutOfMemory;
  ImageCollector collector(chapterHref, scratch, table, kMaxProbedImages);
  const BookStatus st = XmlSax::parseEntry(chapterSource, entry, scratch, collector, /*filterHtmlEntities=*/true);
  for (uint16_t i = 0; i < collector.count(); ++i) fn(table[i].hrefHash, user);
  scratch.release(mark);
  return st;
}

// --- ChapterLayoutSession ----------------------------------------------------

class ChapterLayoutSession::CountingSink : public PageSink {
 public:
  explicit CountingSink(PageSink& inner) : inner_(inner) {}
  void onAnchor(uint32_t idHash, uint32_t charStart) override {
    inner_.onAnchor(idHash, charStart);
  }
  bool onPage(const Page& page) override {
    ++pages_;
    return inner_.onPage(page);
  }
  uint32_t pages() const { return pages_; }

 private:
  PageSink& inner_;
  uint32_t pages_ = 0;
};

size_t ChapterLayoutSession::bufferBytes() { return LayoutEngine::bufferBytes(); }
#if FREEINK_BOOK_PROFILE == FREEINK_BOOK_PROFILE_SMALL
// The X4 has 48,000 B for a layout. Tables, images, :has() and <style> of a
// chapter take up to 6 KB more (a chapter with all of them: a second block).
static_assert(sizeof(void*) != 4 || sizeof(LayoutEngine) + LayoutEngine::bufferBytes() <= 42 * 1024, "a layout needs too much memory");
#endif

BookStatus ChapterLayoutSession::begin(BookSource& bookSource, const ZipCatalog* zip,
                                       BookSource& chapterSource, const ZipEntry& entry,
                                       const char* chapterHref, const LayoutParams& params,
                                       Arena& scratch, PageSink& sink, Arena* parseScratch,
                                       Arena* prescanScratch, Arena* bufferScratch) {
  abort();
  if (params.font == nullptr || params.pageWidth <= 0 || params.pageHeight <= 0) {
    return BookStatus::Unsupported;
  }
  Arena& parseArena = parseScratch != nullptr ? *parseScratch : scratch;
  Arena& prescanArena = prescanScratch != nullptr ? *prescanScratch : parseArena;
  bytesTotal_ = entry.uncompressedSize;

  ProbedImage* probed = nullptr;
  uint16_t probedCount = 0;
  const uint8_t flags = (params.chapterFlags & ChapterScan::kKnown) != 0
                            ? params.chapterFlags
                            : ChapterLayout::scanChapter(chapterSource, entry, prescanArena);
  prescanImages(bookSource, zip, chapterSource, entry, chapterHref, scratch, prescanArena,
                (flags & ChapterScan::kImages) != 0, &probed, &probedCount);

  // XOReader: table columns, only for chapters that have tables.
  TableInfo* tableCols = nullptr;
  uint16_t tableCount = 0;
  if ((flags & ChapterScan::kTables) != 0) {
    constexpr uint16_t kMaxTables = 64;
    tableCols = scratch.allocArray<TableInfo>(kMaxTables);
    if (tableCols != nullptr) {
      TableCollector collector(tableCols, kMaxTables, params.font, params.baseSizePx,
                               params.pageWidth - params.marginLeft - params.marginRight);
      XmlSax::parseEntry(chapterSource, entry, prescanArena, collector, /*filterHtmlEntities=*/true);
      tableCount = collector.count();
    }
  }

  // XOReader: the :has() pre-pass, only when a stylesheet uses :has().
  const CssCompound** hasArgs = nullptr;
  uint8_t hasArgCount = 0;
  HasMark* hasMarks = nullptr;
  uint16_t hasMarkCount = 0;
  {
    const CssStylesheet* compiled = compiledBuiltInSheet();
    const CssStylesheet* sheets[3] = {compiled, params.userStylesheet, params.stylesheet};
    const CssCompound* found[32];
    bool child[32];
    const uint8_t n = cssCollectHasArgs(sheets, 3, found, child, 32);
    if (n > 0) {
      constexpr uint16_t kMaxHasMarks = 256;
      hasArgs = scratch.allocArray<const CssCompound*>(n);
      hasMarks = scratch.allocArray<HasMark>(kMaxHasMarks);
      if (hasArgs != nullptr && hasMarks != nullptr) {
        for (uint8_t k = 0; k < n; ++k) hasArgs[k] = found[k];
        HasCollector collector(hasArgs, child, n, hasMarks, kMaxHasMarks);
        XmlSax::parseEntry(chapterSource, entry, prescanArena, collector, /*filterHtmlEntities=*/true);
        hasMarkCount = collector.count();
        std::sort(hasMarks, hasMarks + hasMarkCount,
                  [](const HasMark& x, const HasMark& y) { return x.ordinal < y.ordinal; });
        hasArgCount = n;
      }
    }
  }

  auto* counting =
      static_cast<CountingSink*>(scratch.alloc(sizeof(CountingSink), alignof(CountingSink)));
  auto* engine =
      static_cast<LayoutEngine*>(scratch.alloc(sizeof(LayoutEngine), alignof(LayoutEngine)));
  if (counting == nullptr || engine == nullptr) return BookStatus::OutOfMemory;
  counting = new (counting) CountingSink(sink);
  engine = new (engine) LayoutEngine(bookSource, zip, chapterHref, params, scratch, *counting,
                                     probed, probedCount, &parseArena);
  countingSink_ = counting;
  engine_ = engine;
  engine->setTableColumns(tableCols, tableCount);
  engine->setHasMarks(hasMarks, hasMarkCount, hasArgs, hasArgCount);
  engine->setBufferArena(bufferScratch);
  const size_t afterEngineObject = scratch.mark();
  if (!engine->init()) {
    state_ = State::Failed;
    return BookStatus::OutOfMemory;
  }
  const size_t afterInit = scratch.mark();

  const BookStatus st = sax_.open(chapterSource, entry, parseArena, *engine,
                                  /*filterHtmlEntities=*/true);
#if !defined(ARDUINO)
  if (getenv("XO_MEM_TRACE") != nullptr) {
    fprintf(stderr, "[mem] engine object %zu (LayoutEngine %zu), init buffers %zu, parser+inflate %zu, total %zu\n",
            afterEngineObject, sizeof(LayoutEngine), afterInit - afterEngineObject, scratch.mark() - afterInit,
            scratch.mark());
  }
#endif
  if (st != BookStatus::Ok) {
    state_ = State::Failed;
    return st;
  }
  state_ = State::Parsing;
  return BookStatus::Ok;
}

BookStatus ChapterLayoutSession::step(uint32_t minNewPages, void (*between)(void*), void* ctx) {
  if (state_ == State::Done) return BookStatus::Ok;
  if (state_ != State::Parsing) return BookStatus::Unsupported;
  auto* engine = static_cast<LayoutEngine*>(engine_);
  auto* counting = static_cast<CountingSink*>(countingSink_);

  const uint32_t startPages = counting->pages();
  bool atEnd = false;
  BookStatus status = BookStatus::Ok;
  while (!atEnd && !engine->stopParse && counting->pages() - startPages < minNewPages) {
    if (between != nullptr) between(ctx);
    status = sax_.feedChunk(&atEnd);
    if (status != BookStatus::Ok) break;
  }
  if (status == BookStatus::Ok && (atEnd || engine->stopParse)) {
    if (!engine->finish()) status = BookStatus::OutOfMemory;
    if (status == BookStatus::Ok && engine->outOfMemory()) status = BookStatus::OutOfMemory;
    sax_.close();
    state_ = status == BookStatus::Ok ? State::Done : State::Failed;
    return status;
  }
  if (status != BookStatus::Ok) {
    if (status != BookStatus::OutOfMemory && engine->outOfMemory()) {
      status = BookStatus::OutOfMemory;
    }
    sax_.close();
    state_ = State::Failed;
  }
  return status;
}

uint32_t ChapterLayoutSession::pagesEmitted() const {
  return countingSink_ != nullptr ? static_cast<const CountingSink*>(countingSink_)->pages() : 0;
}

uint32_t ChapterLayoutSession::totalChars() const {
  return engine_ != nullptr ? static_cast<const LayoutEngine*>(engine_)->totalChars() : 0;
}

void ChapterLayoutSession::abort() {
  sax_.close();
  if (engine_ != nullptr) {
    static_cast<LayoutEngine*>(engine_)->~LayoutEngine();
    engine_ = nullptr;
  }
  if (countingSink_ != nullptr) {
    static_cast<CountingSink*>(countingSink_)->~CountingSink();
    countingSink_ = nullptr;
  }
  bytesTotal_ = 0;
  state_ = State::Idle;
}

void ChapterLayoutSession::park() {
  if (engine_ == nullptr) return;
  static_cast<LayoutEngine*>(engine_)->heapBlocks(parkedHeap_);
}

void ChapterLayoutSession::unpark() { memset(parkedHeap_, 0, sizeof(parkedHeap_)); }

void ChapterLayoutSession::abandon() {
  sax_.abandon();
  LayoutEngine::freeHeapBlocks(parkedHeap_);
  unpark();
  engine_ = nullptr;
  countingSink_ = nullptr;
  bytesTotal_ = 0;
  state_ = State::Idle;
}

BookStatus ChapterLayout::layout(BookSource& source, const ZipCatalog& zip,
                                 const ZipEntry& entry, const char* chapterHref,
                                 const LayoutParams& params, Arena& scratch, PageSink& sink,
                                 uint32_t* pageCountOut, uint32_t* totalCharsOut,
                                 Arena* parseScratch) {
  // One-shot = a session pumped to completion; a single code path keeps
  // stepped and blocking layouts byte-identical by construction.
  const size_t marked = scratch.mark();
  Arena& parseArena = parseScratch != nullptr ? *parseScratch : scratch;
  const size_t parseMarked = parseArena.mark();

  ChapterLayoutSession session;
  BookStatus status =
      session.begin(source, &zip, source, entry, chapterHref, params, scratch, sink, parseScratch);
  while (status == BookStatus::Ok && !session.done()) {
    status = session.step(UINT32_MAX);
  }
  if (pageCountOut != nullptr) *pageCountOut = session.pagesEmitted();
  if (totalCharsOut != nullptr) *totalCharsOut = session.totalChars();
  session.abort();
  scratch.release(marked);
  parseArena.release(parseMarked);
  return status;
}

BookStatus ChapterLayout::layoutPlainText(BookSource& source, const LayoutParams& params,
                                          Arena& scratch, PageSink& sink,
                                          uint32_t* pageCountOut, uint32_t* totalCharsOut) {
  if (params.font == nullptr || params.pageWidth <= 0 || params.pageHeight <= 0) {
    return BookStatus::Unsupported;
  }
  const size_t marked = scratch.mark();
  LayoutEngine engine(source, nullptr, "", params, scratch, sink);
  char* buf = static_cast<char*>(scratch.alloc(4096, 1));
  if (!engine.init() || buf == nullptr) {
    scratch.release(marked);
    return BookStatus::OutOfMemory;
  }

  // Plain text is "one chapter of <p> elements": paragraphs split on blank
  // lines, single newlines flow as spaces (the engine's whitespace collapse
  // handles that). UTF-8 assumed; a leading BOM is skipped.
  engine.onStartElement("body", nullptr);
  engine.onStartElement("p", nullptr);
  uint64_t offset = 0;
  uint32_t newlines = 0;
  bool first = true;
  BookStatus status = BookStatus::Ok;
  for (;;) {
    const int32_t n = source.readAt(offset, buf, 4096);
    if (n < 0) {
      status = BookStatus::IoError;
      break;
    }
    if (n == 0) break;
    offset += static_cast<uint32_t>(n);
    int32_t start = 0;
    if (first) {
      first = false;
      if (n >= 3 && static_cast<uint8_t>(buf[0]) == 0xEF &&
          static_cast<uint8_t>(buf[1]) == 0xBB && static_cast<uint8_t>(buf[2]) == 0xBF) {
        start = 3;  // UTF-8 BOM
      }
    }
    int32_t runStart = start;
    for (int32_t i = start; i < n; ++i) {
      const char c = buf[i];
      if (c == '\n') {
        ++newlines;
        if (newlines >= 2) {  // blank line = paragraph break
          if (i > runStart) engine.onText(buf + runStart, i - runStart);
          engine.onEndElement("p");
          engine.onStartElement("p", nullptr);
          runStart = i + 1;
          newlines = 0;
        }
      } else if (c != '\r') {
        newlines = 0;
      }
    }
    if (n > runStart) engine.onText(buf + runStart, n - runStart);
    if (engine.stopParse) break;
  }
  engine.onEndElement("p");
  engine.onEndElement("body");
  if (status == BookStatus::Ok && !engine.finish()) status = BookStatus::OutOfMemory;
  if (pageCountOut != nullptr) *pageCountOut = engine.pageCount();
  if (totalCharsOut != nullptr) *totalCharsOut = engine.totalChars();
  scratch.release(marked);
  return status;
}

}  // namespace book
}  // namespace freeink
