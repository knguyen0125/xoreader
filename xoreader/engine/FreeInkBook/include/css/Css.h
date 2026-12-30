#pragma once

// FreeInkBook CSS, XOReader version: selectors with combinators and a
// cascade with origins.
//
// Selectors: compound selectors (tag, #id, up to 3 .classes, one [attr],
// [attr=v], [attr~=v] or [attr|=v] test, :first-child), linked by the
// descendant, child (>), adjacent sibling (+) and general sibling (~)
// combinators. Other pseudo-classes and pseudo-elements make a selector
// unsupported; it is skipped.
//
// Matching needs no document tree. The layout keeps the open elements
// (CssContext::path) and, at each depth, the last kSiblingHistory element
// siblings before the open element there. So "~" sees at most that many
// earlier siblings.
//
// Cascade: rules are applied in this order (later wins):
//   built-in, user, book (normal); book !important, user !important,
//   built-in !important; and inside each level by specificity, then by
//   source order. Inline style="" ranks as book CSS with the highest
//   specificity.
//
// Properties: font-size, font-weight, font-style, font-variant(-caps),
// text-align, text-indent (may be negative), margin-left/top/bottom and the
// margin shorthand, padding-left and the padding shorthand, display (none,
// block, inline), text-decoration underline, vertical-align super/sub,
// width (percent, for rules), and position:absolute with a far negative
// left/top (treated as hidden).

#include <stdint.h>

#include "BookArena.h"
#include "BookStorage.h"
#include "BookTypes.h"
#include "epub/ZipCatalog.h"

namespace freeink {
namespace book {

// Start, End (XOReader): left and right in most books, right and left in Hebrew ones.
enum class TextAlign : uint8_t { Inherit = 0, Left, Right, Center, Justify, Start, End };

// XOReader: pseudo-elements, as bits of CssCompound::firstChild.
enum CssPseudo : uint8_t { kPseudoNone = 0, kPseudoFirstLetter = 2, kPseudoBefore = 4, kPseudoAfter = 8, kPseudoMask = 14 };

enum class CssOrigin : uint8_t { BuiltIn = 0, User = 1, Book = 2 };

// One declaration block, with "unset" sentinels so a later rule overrides
// only what it declares.
// XOReader: a % margin or padding is a share of the container's width, which
// only the layout knows: kCssOfWidth + 10 * the number, in place of % of em.
constexpr int16_t kCssOfWidth = 2000;
// XOReader: a length in px, pt or rem does not grow with the font size of its
// element: kCssOfRoot + % of the text size (negative: -kCssOfRoot - %). The
// layout makes % of em from it, as soon as it knows that size.
constexpr int16_t kCssOfRoot = 20000;

struct CssDecl {
  uint16_t sizePct = 0;           // 0 = unset; % of the parent font size
  bool sizeRootRelative = false;  // true = % of reader root size, for rem
  int8_t weightBold = -1;         // -1 unset, 0 normal, 1 bold
  int8_t styleItalic = -1;        // -1 unset, 0 normal, 1 italic
  TextAlign align = TextAlign::Inherit;
  bool textIndentSet = false;
  int16_t textIndentPct = 0;      // % of em; may be negative (hanging indent)
  int16_t marginLeftPct = -1;     // -1 unset; % of em
  int16_t marginTopPct = -1;
  int16_t marginBottomPct = -1;
  int16_t paddingLeftPct = -1;
  int16_t marginRightPct = -1;    // XOReader: -1 unset; % of em
  int16_t paddingRightPct = -1;   // XOReader
  int8_t marginLeftAuto = -1;     // XOReader: -1 unset, 1 auto, 0 a length
  int8_t marginRightAuto = -1;    // XOReader
  int8_t maxWidthPct = -1;        // XOReader: -1 unset; max-width in % of the container
  int8_t marginTopWidthPct = -1;  // XOReader: -1 unset; margin-top in % of the text width (CSS %)
  int16_t paddingBottomPct = -1;  // XOReader: -1 unset; % of em (table row gaps)
  int16_t paddingTopPct = -1;     // XOReader: -1 unset; % of em (table cells)
  // XOReader: borders at the top, right, bottom and left: width in px and
  // style (0 none, 1 solid, 2 dotted, 3 dashed, 4 double), -1 unset.
  int8_t borderW[4] = {-1, -1, -1, -1};
  int8_t borderS[4] = {-1, -1, -1, -1};
  int borderPx(int side) const { return borderS[side] >= 1 ? (borderW[side] < 0 ? 3 : borderW[side]) : 0; }
  int8_t listStyle = -1;          // XOReader: -1 unset, 0 none, 1 disc, 2 circle, 3 square, 4 decimal,
                                  // 5 lower-roman, 6 upper-roman, 7 lower-alpha, 8 upper-alpha
  int8_t displayNone = -1;        // -1 unset, 1 = display:none, 0 = shown
  int8_t displayBlock = -1;       // -1 unset, 1 = block, 0 = inline, 2 = as the element is (inline-block)
  int8_t underline = -1;
  int8_t vertAlign = -1;          // -1 unset, 0 baseline, 1 super, 2 sub; XOReader, for images: 3 middle, 4 top, 5 bottom
  int8_t smallCaps = -1;          // -1 unset, 0 normal, 1 small-caps, 2 all-small-caps
  int8_t textTransform = -1;      // XOReader: -1 unset, 0 none, 1 uppercase, 2 lowercase, 3 capitalize
  int8_t lineThrough = -1;        // XOReader: -1 unset, 1 text-decoration: line-through
  int8_t listInside = -1;         // XOReader: -1 unset, 1 list-style-position: inside (inherited)
  int8_t contentSet = -1;         // XOReader: -1 unset, 0 none, 1 `content` below (::before and ::after)
  char content[28] = {};          // UTF-8, ends with 0; longer texts are cut
  // XOReader: open-quote and close-quote in `content`: `quotes: none` removes them.
  static constexpr uint32_t kOpenQuote = 1, kCloseQuote = 2;
  int8_t oldstyleNums = -1;       // XOReader: -1 unset, 0 lining (normal), 1 old-style figures
  int8_t positionAbsolute = -1;   // -1 unset, 1 absolute/fixed, 0 static
  int8_t offscreen = -1;          // 1 = left/top far negative
  int8_t widthPct = -1;           // -1 unset; width in % of the container
  int8_t visibility = -1;         // XOReader: -1 unset, 0 visible, 1 hidden or collapse (keeps its space)
  static constexpr int16_t kUnset = INT16_MIN;
  int16_t letterSpacingPct = kUnset;  // XOReader: % of em (normal = 0), inherited; can be negative
  int8_t textIndentWidth = -1;    // XOReader: 1 = textIndentPct is % of the text width (CSS %), 0 = % of em
  int16_t marginLeftNegPct = -1;  // XOReader: -1 unset; a negative margin-left, its size in % of em
  int16_t lineHeightPct = -1;     // XOReader: -1 unset, 0 normal, else % of the font size (inherited)
  int8_t whiteSpace = -1;         // XOReader: -1 unset, 0 normal, 1 pre, 2 nowrap, 3 pre-wrap, 4 pre-line (inherited)
  // XOReader: page breaks before, after and inside: -1 unset, 0 auto, 1 always, 2 avoid.
  int8_t breakBefore = -1;
  int8_t breakAfter = -1;
  int8_t breakInside = -1;
  int8_t orphans = -1;            // XOReader: -1 unset, else lines (inherited)
  int8_t widows = -1;
  int8_t floatLeft = -1;          // XOReader: -1 unset, 0 none, 1 float: left, 2 float: right
  int8_t clear = -1;              // XOReader: -1 unset, 0 none, 1 left, 2 right, 3 both
  int16_t widthEm = -1;           // XOReader: -1 unset or a %; width in % of em
  int16_t heightEm = -1;
  int16_t vertShift = 0;          // XOReader: vertical-align as a length: % of em upwards
  int8_t hyphens = -1;            // XOReader: -1 unset, 0 no hyphens (none, manual), 1 as the reader's setting (inherited)
  int8_t mono = -1;               // XOReader: font-family: -1 unset, 1 monospace, 0 another one (inherited)
  int8_t writingMode = -1;        // XOReader: -1 unset, 0 horizontal, 1 vertical-rl, 2 vertical-lr (only of html and body)
  int8_t combine = -1;            // XOReader: text-combine-upright: -1 unset, 0 none, 1 all, 2 to 4: so many digits (inherited)
  int8_t emphasis = -1;           // XOReader: text-emphasis-style: -1 unset, 0 none, else emphasis::Shape and kOpen (inherited)
  int8_t emphasisUnder = -1;      // XOReader: text-emphasis-position: -1 unset, 0 over, 1 under (inherited)
  int8_t quotes = -1;             // XOReader: -1 unset, 0 none, 1 quotation marks (inherited)
  // XOReader: a block in the middle of its page: display: flex,
  // flex-direction: column, justify-content and align-items: center, and a
  // min-height of most of the screen. -1 unset, 0 no, 1 yes.
  int8_t flex = -1;
  int8_t flexColumn = -1;
  int8_t justifyCenter = -1;
  int8_t alignItemsCenter = -1;
  int8_t fullHeight = -1;
  int16_t marginTopNegPct = -1;     // XOReader: as marginLeftNegPct
  int16_t marginBottomNegPct = -1;
  int16_t maxWidthEm = -1;          // XOReader: -1 unset or a %; max-width in % of em
  int8_t direction = -1;            // XOReader: -1 unset, 0 ltr, 1 rtl (inherited)
  int8_t unicodeBidi = -1;          // XOReader: -1 unset, 0 normal, 1 embed or isolate, 2 with override, 3 plaintext
  // XOReader: properties that go back to "unset" before the others here apply:
  // inherit, unset and width: auto, over a rule of less weight.
  enum Reset : uint32_t {
    kResetSize = 1, kResetWeight = 2, kResetStyle = 4, kResetAlign = 8, kResetIndent = 16, kResetLineHeight = 32, kResetTransform = 64,
    kResetCaps = 128, kResetFigures = 256, kResetSpacing = 512, kResetWhiteSpace = 1024, kResetListStyle = 2048, kResetListInside = 4096,
    kResetVisibility = 8192, kResetHyphens = 16384, kResetQuotes = 32768, kResetOrphans = 65536, kResetWidows = 131072, kResetWidth = 262144,
    kResetFamily = 524288,
  };
  uint32_t resets = 0;
  void reset(uint32_t which);
  // Stylesheets store declarations packed by byte position (packCssDecl),
  // the built-in sheet too: after a change to this struct, run
  // scripts/gen-builtin-sheet.sh (test.sh checks it).

  void applyOver(const CssDecl& over);
  bool hidden() const { return displayNone == 1 || (positionAbsolute == 1 && offscreen == 1); }
};

// Not (XOReader): the next compound is a :not() argument; the same element
// must not match it. HasDesc, HasChild (XOReader): the next compound is a
// :has() argument; a pre-pass over the chapter marks the elements with such
// a descendant or child (CssElement::hasMask, CssContext::hasArgs).
enum class CssCombinator : uint8_t { None = 0, Descendant, Child, Adjacent, Sibling, Not, HasDesc, HasChild };
// Prefix, Suffix, Substring (XOReader): ^= $= *=; CssCompound::pad holds the
// value length, and the element side keeps the first 16 characters of its
// values (CssElement::Attr::head), so values up to 16 characters match.
enum class CssAttrOp : uint8_t { None = 0, Exists, Equals, Includes, DashMatch, Prefix, Suffix, Substring };

// One compound selector. A selector is a run of these, stored from the
// subject (rightmost) to the left; `combinator` relates a compound to the
// next one in the run (the one on its left in the source).
struct CssCompound {
  uint32_t tag;          // 0 = any
  uint32_t id;           // 0 = none
  uint32_t classes[3];   // 0 = unused
  uint32_t attrName;     // 0 = no attribute test
  uint32_t attrValue;
  CssAttrOp attrOp;
  uint8_t firstChild;    // bit 0: :first-child; XOReader: the pseudo-element (CssPseudo) on the subject
  CssCombinator combinator;
  uint8_t pad;
};

struct CssRule {
  uint16_t firstCompound;  // index into CssStylesheet::refs
  uint8_t compoundCount;
  uint8_t hasImportant;
  uint32_t specificity;    // ids << 16 | classes/attrs/pseudo << 8 | tags
  uint16_t order;
  uint16_t declAt;       // XOReader: the declarations, at CssStylesheet::decls + declAt (packed)
  uint16_t importantAt;  // XOReader: the !important ones when hasImportant
  // XOReader: a cheap test before the match. Most rules of a sheet do not
  // apply to an element: its tag, id and classes give at most 7 keys.
  uint8_t key;           // cssKey of the subject's first class, else its id, else its tag; 0: any element
  uint8_t pseudo;        // the subject's pseudo-element
};
inline uint8_t cssKey(uint32_t hash) {
  hash ^= hash >> 16;
  hash ^= hash >> 8;
  return (hash & 255) != 0 ? static_cast<uint8_t>(hash) : 1;
}

// XOReader: a declaration block in a stylesheet: a count, then (byte
// position, value) pairs for the bytes of a CssDecl that differ from the
// defaults. Most blocks set 1 to 4 properties: 3 to 13 bytes instead of 64.
constexpr uint32_t kMaxPackedDecl = 1 + 2 * sizeof(CssDecl);
uint32_t packCssDecl(const CssDecl& decl, uint8_t* out);  // out: kMaxPackedDecl bytes; returns the length
void unpackCssDecl(const uint8_t* packed, CssDecl* out);

struct CssStylesheet {
  const CssRule* rules = nullptr;
  uint16_t ruleCount = 0;
  // XOReader: each different compound once (32 B); the selectors are lists of
  // refs (2 B) to them. Large sheets use the same few compounds again and
  // again: 1,766 of them, 418 different ones, in the books of one publisher.
  const CssCompound* compounds = nullptr;
  uint16_t compoundCount = 0;
  const uint16_t* refs = nullptr;
  uint16_t refCount = 0;
  // XOReader: the packed declarations of all rules.
  const uint8_t* decls = nullptr;
  uint32_t declBytes = 0;
  CssOrigin origin = CssOrigin::Book;
  uint32_t contentHash = 0;  // folds into the layout generation hash
};

// One element as the matcher sees it.
struct CssElement {
  static constexpr uint8_t kMaxClasses = 4;
  static constexpr uint8_t kMaxAttrs = 2;
  static constexpr uint8_t kMaxTokens = 3;
  uint32_t tag = 0;
  uint32_t id = 0;
  uint32_t classes[kMaxClasses] = {};
  uint8_t classCount = 0;
  uint8_t firstChild = 0;
  uint8_t attrCount = 0;
  struct Attr {
    uint32_t name;
    uint32_t value;               // hash of the whole value
    uint32_t tokens[kMaxTokens];  // hashes of whitespace-separated tokens
    uint32_t dashPrefix;          // hash of the part before the first '-'
    char head[16];                // XOReader: the first 16 characters (for ^= $= *=)
    uint8_t len;                  // XOReader: the value's full length (capped at 255)
  } attrs[kMaxAttrs] = {};
  char classHead[16] = {};        // XOReader: the class attribute's first 16 characters
  uint8_t classLen = 0;
  uint32_t hasMask = 0;           // XOReader: bit k: the element has what CssContext::hasArgs[k] needs
};

// The open elements and their previous siblings.
struct CssContext {
  static constexpr uint8_t kSiblingHistory = 3;
  const CssElement* path = nullptr;      // path[0..depth-1]; path[depth-1] is the subject
  uint8_t depth = 0;
  // siblings[d * kSiblingHistory + k]: the k-th most recent earlier sibling
  // of path[d] (k = 0 is the nearest); siblingCount[d] of them are valid.
  const CssElement* siblings = nullptr;
  const uint8_t* siblingCount = nullptr;
  // XOReader: the :has() arguments (compounds in the stylesheets); bit k of
  // CssElement::hasMask stands for hasArgs[k].
  const CssCompound* const* hasArgs = nullptr;
  uint8_t hasCount = 0;
};

// XOReader: collects the :has() arguments of `sheets` (at most `cap`):
// out[k] is the argument compound, child[k] whether it is :has(> ...).
uint8_t cssCollectHasArgs(const CssStylesheet* const* sheets, uint8_t sheetCount, const CssCompound** out,
                          bool* child, uint8_t cap);
// XOReader: one compound against one element, with no context.
bool cssCompoundMatches(const CssCompound& c, const CssElement& e);

// Accumulates rules from one or more CSS texts into one stylesheet.
class CssStylesheetBuilder {
 public:
  // maxRules and maxCompounds size the arrays taken from `arena`.
  bool begin(Arena& arena, CssOrigin origin = CssOrigin::Book, uint16_t maxRules = 512,
             uint16_t maxCompounds = 1024, uint32_t maxDeclBytes = 0,  // 0: 24 bytes per rule
             uint16_t maxRefs = 0);                                    // 0: as many as compounds
  // XOReader: counts the rules and compound selectors that the sheets give,
  // without storing them; finish() then returns an empty sheet. A second
  // builder can then allocate exactly ruleCount(), refCount() and
  // declBytes(). compoundCount() is the number of different compounds when
  // there is memory for `seen` (one bit for each hash, so it can be a few
  // percent too low), else it is refCount().
  void beginCount(CssOrigin origin = CssOrigin::Book, uint8_t* seen = nullptr, uint32_t seenBytes = 0);
  uint16_t refCount() const { return refCount_; }
  uint16_t ruleCount() const { return ruleCount_; }
  uint16_t compoundCount() const { return compoundCount_; }
  uint32_t declBytes() const { return declBytes_; }
  BookStatus addSheet(BookSource& source, const ZipEntry& entry, Arena& scratch);
  void addText(const char* css, uint32_t len);
  CssStylesheet finish();

  uint16_t skippedSheets() const { return skippedSheets_; }
  uint16_t skippedSelectors() const { return skippedSelectors_; }

 private:
  uint16_t maxRules_ = 0;
  uint16_t maxCompounds_ = 0;
  Arena* arena_ = nullptr;
  CssOrigin origin_ = CssOrigin::Book;
  CssRule* rules_ = nullptr;
  uint16_t ruleCount_ = 0;
  bool countOnly_ = false;
  uint8_t* decls_ = nullptr;
  uint32_t declBytes_ = 0;
  uint32_t maxDeclBytes_ = 0;
  CssCompound* compounds_ = nullptr;
  uint16_t compoundCount_ = 0;
  uint16_t* refs_ = nullptr;
  uint16_t refCount_ = 0;
  uint16_t maxRefs_ = 0;
  uint8_t* seen_ = nullptr;
  uint32_t seenBits_ = 0;
  uint16_t skippedSheets_ = 0;
  uint16_t skippedSelectors_ = 0;
  uint32_t contentHash_ = 2166136261u;
};

// Parses an inline style="" attribute value.
CssDecl parseInlineStyle(const char* text);

// Hashes: cssHash for ids, classes and attribute values (case-sensitive);
// cssHashLower for tag and attribute names (ASCII case-insensitive).
uint32_t cssHash(const char* s, uint32_t len);
uint32_t cssHashLower(const char* s, uint32_t len);

// Resolves the cascade for the subject element of `ctx` over `sheets`
// (any order; origins come from each sheet), then the inline declaration.
CssDecl cascadeFor(const CssStylesheet* const* sheets, uint8_t sheetCount, const CssContext& ctx,
                   const CssDecl* inlineDecl,
                   uint8_t pseudo = kPseudoNone,
                   TextAlign alignAttr = TextAlign::Inherit,  // XOReader: align="center", weaker than each rule of the book
                   bool rtl = false);  // the side margins of the built-in sheet change places
// XOReader: which of kPseudoBefore and kPseudoAfter have a rule with text.
uint8_t cssGeneratedText(const CssStylesheet* const* sheets, uint8_t sheetCount);

// The built-in (user agent) stylesheet text.
const char* builtInStylesheet();

// XOReader: the built-in stylesheet as constant tables (flash on the
// device), or nullptr when the tables are stale or missing; then parse
// builtInStylesheet() instead.
const CssStylesheet* compiledBuiltInSheet();

}  // namespace book
}  // namespace freeink
