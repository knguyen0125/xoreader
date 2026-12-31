#include "XoUiFont.h"

#if XO_ENGINE

#include <Arduino.h>
#include <CpFont.h>
#include <EpdFontFamily.h>
#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <Logging.h>
#include <ShapingTokens.h>
#include <Utf8.h>
#include <esp_heap_caps.h>
#include <text/LetterKinds.h>
#include <text/Shaped.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <vector>

#include "XoReaderBook.h"
#include "XoScriptFonts.h"
#include "XoTtfFont.h"
#include "components/UIScale.h"

namespace xoUi {
namespace {

namespace kinds = freeink::book::letterKinds;
using freeink::book::indicText::kScripts;

constexpr struct {
  int uiFont, id;
  uint8_t pt;
} kSizes[] = {{SMALL_FONT_ID, 0x584F5508, 8}, {UI_10_FONT_ID, 0x584F550A, 10}, {UI_12_FONT_ID, 0x584F550C, 12}, {UI_TITLE_FONT_ID, 0x584F550D, 13}};
constexpr size_t kSizeCount = std::size(kSizes);
constexpr int kPt[kSizeCount] = {8, 10, 12, 13};
constexpr uint32_t kPx[kSizeCount] = {(8 * 150 + 36) / 72, (10 * 150 + 36) / 72, (12 * 150 + 36) / 72, (13 * 150 + 36) / 72};
constexpr size_t kRowSize = 2;  // the size of the rows
constexpr uint32_t kShapedPart = freeink::book::kMaxShapedGlyph + 1u;  // glyph numbers of one script in the tokens
constexpr uint32_t kShapedScripts = shaping::GLYPH_TOKEN_MAX_GID / kShapedPart;

// The fonts and the letters in use. A letter stays until the ring comes around.
struct Letters {
  xo::CpFamily fonts;
  std::vector<std::shared_ptr<xo::TtfFamily>> files;
  uint32_t print = 0;   // of the fonts on the card
  uint32_t wanted = 0;  // kinds whose font has no index
  int8_t scripts[kShapedScripts] = {};  // which script a part of the tokens has
  uint32_t scriptCount = 0;

  struct Slot {
    uint32_t key = 0;
    EpdGlyph glyph{};
    uint32_t at = 0;
  };
  std::vector<Slot> slots;
  std::unique_ptr<uint8_t[]> ring;
  uint32_t ringBytes = 0, head = 0;
};

struct Face {
  uint8_t size, style;
  EpdFontData data{};
  EpdFont font{&data};
};
Face gFaces[kSizeCount][2];
std::unique_ptr<Letters> gLetters;
GfxRenderer* gRenderer = nullptr;
bool gAttached = false, gFailed = false;
bool gUsed = false;                 // since the last rest()
std::atomic<bool> gWork{false};     // wantsWork()
std::vector<std::string> gNoIndex;  // folders whose index could not be made
std::recursive_mutex gMutex;        // a menu measures its texts in the main task, and draws in another one

size_t freeHeap() { return heap_caps_get_free_size(MALLOC_CAP_INTERNAL); }
bool refused(const std::string& dir) { return std::find(gNoIndex.begin(), gNoIndex.end(), dir) != gNoIndex.end(); }

xo::CpFamily::KindFont addKind(Letters& l, const int kind) {
  using KindFont = xo::CpFamily::KindFont;
  const xoScripts::Font font = xoScripts::fontFor(kind, xoTtf::kBuiltIn);
  if (font.print == 0 || refused(font.dir) || freeHeap() < 40 * 1024) return KindFont::None;
  if (font.vector && !xoTtf::ready(font.dir, {}, *gRenderer)) {
    l.wanted |= 1u << kind;
    gWork = true;
    return KindFont::None;
  }
  if (!l.fonts.beginBackup()) return KindFont::None;
  int added = 0;
  if (font.vector) {
    if (auto family = xoTtf::open(font.dir, {}, *gRenderer)) {
      added = family->addSizes(l.fonts, kPt, kSizeCount, kPt[kRowSize], "u");
      l.files.push_back(std::move(family));
    }
  } else {
    added = xoAddFontFiles(l.fonts, font.dir, [](int pt) { return std::find(std::begin(kPt), std::end(kPt), pt) != std::end(kPt); }, nullptr);
  }
  uint32_t same = 0;
  for (int k = 0; k < kinds::kKinds; ++k) same |= xoScripts::fontFor(k, xoTtf::kBuiltIn).dir == font.dir ? 1u << k : 0u;
  l.fonts.endBackup(added > 0 ? same : 0);
  LOG_INF("XO", "[UI] %s for %s in menus, free %u", font.name.c_str(), kinds::kNames[kind], static_cast<unsigned>(freeHeap()));
  return added > 0 ? KindFont::Added : KindFont::None;
}

Letters* letters() {
  if (gLetters && gLetters->print == xoScripts::print(xoTtf::kBuiltIn)) return gLetters.get();
  if (gFailed && !gLetters) return nullptr;
  gLetters.reset();
  if (freeHeap() < 36 * 1024) return nullptr;
  if (!xoTtf::ready(xoTtf::kBuiltIn, {}, *gRenderer)) {
    gWork = !refused(xoTtf::kBuiltIn);
    return nullptr;
  }
  std::unique_ptr<Letters> l(new (std::nothrow) Letters());
  if (!l) return nullptr;
  l->fonts.setMemoryLeft(freeHeap);
  l->print = xoScripts::print(xoTtf::kBuiltIn);
  auto own = xoTtf::open(xoTtf::kBuiltIn, {}, *gRenderer);
  std::string error;
  gFailed = true;
  if (!own || own->addSizes(l->fonts, kPt, kSizeCount, kPt[kRowSize], "u") == 0) return nullptr;
  l->files.push_back(std::move(own));
  for (int k = 0; k < kinds::kKinds; ++k) {
    const xoScripts::Font font = xoScripts::fontFor(k, xoTtf::kBuiltIn);
    l->fonts.setKindFont(k, font.print, font.chosen);
  }
  Letters* const raw = l.get();
  l->fonts.onKind = [raw](const int kind) { return addKind(*raw, kind); };
  if (!l->fonts.finish(&error)) return nullptr;
  l->fonts.beginLayout();
  l->fonts.endLayout();  // it only draws: without the tables of a layout
  // A menu shows up to about 150 letters. With a book open, only its title.
  const bool roomy = freeHeap() > 110 * 1024;
  l->ringBytes = roomy ? 12 * 1024 : 4 * 1024;
  l->ring.reset(new (std::nothrow) uint8_t[l->ringBytes]);
  if (!l->ring) return nullptr;
  l->slots.resize(roomy ? 128 : 48);
  gFailed = false;
  gLetters = std::move(l);
  LOG_INF("XO", "[UI] letters for menus, free %u", static_cast<unsigned>(freeHeap()));
  return gLetters.get();
}

// The number of a letter for the fonts: a token has a glyph of the shaper.
uint32_t inFonts(const Letters& l, const uint32_t cp) {
  if (!shaping::isGlyphToken(cp)) return cp;
  const uint32_t id = shaping::glyphTokenId(cp), part = id / kShapedPart;
  return part < l.scriptCount ? kinds::shapedFonts(l.scripts[part]) + id % kShapedPart : 0xFFFD;
}

bool covers(void* ctx, const uint32_t cp) {
  const std::lock_guard<std::recursive_mutex> guard(gMutex);
  if (cp < 0x80) return true;
  if (shaping::inTokenPlanes(cp) || !kinds::hasPicture(cp)) return false;
  Letters* l = letters();
  if (l == nullptr) return false;
  gUsed = true;
  bool found = false;
  l->fonts.memberFor(static_cast<const Face*>(ctx)->style, cp, &found);
  return found;
}

const EpdGlyph* glyphOf(void* ctx, const uint32_t cp) {
  const std::lock_guard<std::recursive_mutex> guard(gMutex);
  const auto& face = *static_cast<const Face*>(ctx);
  Letters* l = letters();
  if (l == nullptr) return nullptr;
  gUsed = true;
  const uint32_t key = (cp & 0x1FFFFFu) << 3 | static_cast<uint32_t>(face.size) << 1 | face.style | 1u << 31;
  const uint32_t set = (key * 2654435761u >> 16) % (l->slots.size() / 2) * 2;
  const auto fresh = [&](const Letters::Slot& s) { return s.key != 0 && l->head - s.at <= l->ringBytes; };
  for (uint32_t k = set; k < set + 2; ++k) {
    if (l->slots[k].key == key && fresh(l->slots[k])) return &l->slots[k].glyph;
  }
  uint8_t record[16] = {};
  const auto letter = l->fonts.letterFor(static_cast<uint16_t>(kPx[face.size]), face.style, inFonts(*l, cp));
  if (letter.file == nullptr || !l->fonts.imageRecord(*letter.file, face.style, letter.cp, record)) return nullptr;
  EpdGlyph g{};
  g.width = record[0];
  g.height = record[1];
  g.advanceX = static_cast<uint16_t>(record[2] | record[3] << 8);
  g.left = static_cast<int16_t>(record[4] | record[5] << 8);
  g.top = static_cast<int16_t>(record[6] | record[7] << 8);
  g.dataLength = static_cast<uint16_t>(record[8] | record[9] << 8);
  if (g.dataLength > l->ringBytes / 2) return nullptr;
  if (l->head % l->ringBytes + g.dataLength > l->ringBytes) l->head += l->ringBytes - l->head % l->ringBytes;
  g.dataOffset = l->head % l->ringBytes;
  if (g.dataLength > 0) {
    const uint8_t* image = l->fonts.bitmap(*letter.file, face.style, record);
    if (image == nullptr) return nullptr;
    memcpy(l->ring.get() + g.dataOffset, image, g.dataLength);
  }
  // The older one of the two gives its place.
  Letters::Slot& s = !fresh(l->slots[set]) || (fresh(l->slots[set + 1]) && l->slots[set].at < l->slots[set + 1].at) ? l->slots[set] : l->slots[set + 1];
  s.key = key;
  s.glyph = g;
  s.at = l->head;
  l->head += g.dataLength;
  return &s.glyph;
}

const uint8_t* imageOf(void*, const EpdGlyph* glyph) {
  const std::lock_guard<std::recursive_mutex> guard(gMutex);
  return gLetters && glyph != nullptr && glyph->dataLength > 0 && glyph->dataOffset + glyph->dataLength <= gLetters->ringBytes
             ? gLetters->ring.get() + glyph->dataOffset
             : nullptr;
}

// Words of a script that needs shaping become glyphs, the rest stays.
bool shapeText(void* ctx, const char* text, std::string* out) {
  const std::lock_guard<std::recursive_mutex> guard(gMutex);
  const auto& face = *static_cast<const Face*>(ctx);
  Letters* l = letters();
  if (l == nullptr) return false;
  gUsed = true;
  const auto length = static_cast<uint32_t>(strlen(text));
  std::unique_ptr<freeink::book::ShapedGlyph[]> glyphs(new (std::nothrow) freeink::book::ShapedGlyph[128]);
  if (!glyphs) return false;
  bool any = false;
  out->clear();
  for (uint32_t at = 0; at < length;) {
    // One word: letters of one script, and the signs and joiners between them.
    uint32_t end = at, count = 0;
    int script = -1;
    while (end < length && count < 40) {
      uint32_t next = end;
      const uint32_t cp = kinds::decode(text, length, next);
      const int own = kinds::scriptOf(cp);
      const bool joiner = cp == 0x200C || cp == 0x200D || cp == 0x25CC;
      if (own < 0 && !(joiner && script >= 0)) break;
      if (own >= 0 && script >= 0 && own != script) break;
      if (own >= 0) script = own;
      end = next;
      ++count;
    }
    if (script < 0 || script >= kScripts || end == at) {
      uint32_t next = at;
      kinds::decode(text, length, next);
      while (next < length && (static_cast<uint8_t>(text[next]) & 0xC0) == 0x80) ++next;  // four bytes
      out->append(text + at, next - at);
      at = next;
      continue;
    }
    const auto letter = l->fonts.letterFor(static_cast<uint16_t>(kPx[face.size]), face.style, kinds::shapedFonts(script));
    const int n = letter.file == nullptr ? -1 : l->fonts.shape(*letter.file, l->fonts.resolveStyle(*letter.file, face.style), text + at, end - at, 0, 0, "", glyphs.get(), 128);
    uint32_t part = 0;
    while (part < l->scriptCount && l->scripts[part] != script) ++part;
    if (n < 0 || part >= kShapedScripts) {
      out->append(text + at, end - at);
    } else {
      if (part == l->scriptCount) l->scripts[l->scriptCount++] = static_cast<int8_t>(script);
      for (int k = 0; k < n; ++k) {
        const auto& g = glyphs[k];
        if (g.dx != 0 || g.dy != 0) utf8AppendCodepoint(shaping::offsetToken(g.dx, g.dy), *out);
        utf8AppendCodepoint(shaping::advanceToken(g.advance16), *out);
        utf8AppendCodepoint(shaping::glyphToken(part * kShapedPart + g.glyph), *out);
      }
      any = true;
    }
    at = end;
  }
  return any;
}

}  // namespace

void attach(GfxRenderer& renderer) {
  const std::lock_guard<std::recursive_mutex> guard(gMutex);
  if (gAttached) return;
  gRenderer = &renderer;
  for (size_t k = 0; k < kSizeCount; ++k) {
    const auto ui = renderer.getFontMap().find(kSizes[k].uiFont);
    if (ui == renderer.getFontMap().end()) return;
    const EpdFontData& own = *ui->second.getData();
    for (uint8_t style = 0; style < 2; ++style) {
      Face& face = gFaces[k][style];
      face.size = static_cast<uint8_t>(k);
      face.style = style;
      face.data = EpdFontData{};
      face.data.advanceY = own.advanceY;  // the lines stand as with the menu font
      face.data.ascender = own.ascender;
      face.data.descender = own.descender;
      face.data.is2Bit = true;
      face.data.glyphMissHandler = glyphOf;
      face.data.glyphMissCtx = &face;
      face.data.coverageHandler = covers;
      face.data.vectorBitmapHandler = imageOf;
      face.data.shapeHandler = shapeText;
    }
    renderer.insertFont(kSizes[k].id, EpdFontFamily(kSizes[k].pt, &gFaces[k][0].font, &gFaces[k][1].font));
    renderer.setFallbackFont(kSizes[k].uiFont, kSizes[k].id);
  }
  // Clippings and definitions with HTML have the font of the menus.
  for (const int id : {NOTOSANS_12_FONT_ID, NOTOSANS_14_FONT_ID, NOTOSANS_16_FONT_ID, NOTOSANS_18_FONT_ID}) {
    renderer.setFallbackFont(id, kSizes[kRowSize].id);
  }
  // Wi-Fi, the web server and the layout of a chapter ask for the memory.
  if (auto* cache = renderer.getFontCacheManager()) {
    cache->setReleaseCallback([](void*) { XoReaderBook::current() != nullptr ? rest() : reset(); }, nullptr);
  }
  gAttached = true;
}

void detach(GfxRenderer& renderer) {
  const std::lock_guard<std::recursive_mutex> guard(gMutex);
  if (gAttached) {
    renderer.clearFallbackFonts();
    for (const auto& size : kSizes) renderer.removeFont(size.id);
  }
  gAttached = false;
  reset();
}

void reset() {
  const std::lock_guard<std::recursive_mutex> guard(gMutex);
  gLetters.reset();
  gFailed = false;
}

void rest() {
  const std::lock_guard<std::recursive_mutex> guard(gMutex);
  if (!gUsed || !gLetters) return;
  gUsed = false;
  gLetters->fonts.endLayout();
  gLetters->fonts.releaseFiles();
}

bool wantsWork() { return gWork; }

bool work(GfxRenderer& renderer) {
  const std::lock_guard<std::recursive_mutex> guard(gMutex);
  // The index of a font needs 96 KB: with a book open, or with Wi-Fi, it waits.
  static unsigned long next = 0;
  if (XoReaderBook::current() != nullptr || millis() < next) return false;
  next = millis() + 3000;
  if (freeHeap() + (gLetters ? 10 * 1024 : 0) < 108 * 1024) return false;
  std::vector<std::string> dirs = {xoTtf::kBuiltIn};
  const uint32_t wanted = gLetters ? gLetters->wanted : 0;
  gWork = false;
  for (int k = 0; k < kinds::kKinds; ++k) {
    if ((wanted >> k & 1) != 0) dirs.push_back(xoScripts::fontFor(k, xoTtf::kBuiltIn).dir);
  }
  reset();
  bool made = false;
  for (const std::string& dir : dirs) {
    if (dir.empty() || refused(dir) || xoTtf::ready(dir, {}, renderer)) continue;
    xoTtf::makeIndexIfNew(dir, {}, renderer);
    if (xoTtf::ready(dir, {}, renderer)) made = true;
    else gNoIndex.push_back(dir);
  }
  return made;
}

}  // namespace xoUi

#endif  // XO_ENGINE
