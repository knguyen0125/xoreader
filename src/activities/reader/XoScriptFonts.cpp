#include "XoScriptFonts.h"

#if XO_ENGINE

#include <HalStorage.h>
#include <Logging.h>
#include <text/LetterKinds.h>

#include <algorithm>
#include <cstring>

#include "SdCardFontSystem.h"
#include "XoTtfFont.h"

namespace kinds = freeink::book::letterKinds;

namespace xoScripts {
namespace {

constexpr const char* kFolder = "/.crosspoint/xo";
constexpr const char* kChoiceFile = "/.crosspoint/xo-script-fonts.txt";  // "khmer=NotoSerifKhmer"
constexpr const char* kCoverFile = "/.crosspoint/xo/covers.bin";
constexpr uint32_t kCoverVersion = 2;

uint32_t hashOf(const std::string& s, uint32_t h = 2166136261u) {
  for (const char c : s) h = (h ^ static_cast<uint8_t>(c)) * 16777619u;
  return h;
}

// Which kinds the families on the card have. It is read from the fonts once.
struct Cover {
  uint32_t name;   // hash of the folder
  uint32_t bytes;  // of the file that was looked at
  uint32_t kinds;
};
std::vector<Cover> gCovers;
std::string gChoice[kinds::kKinds];
bool gRead = false;
std::vector<std::string> gGivenUp;
std::vector<std::string> gNotWaited;  // of these: only until the next book
struct WordList {
  std::string path;
  uint32_t bytes = 0;
} gWords[freeink::book::indicText::kScripts];
bool gPrintKnown = false;  // print()
bool gWordsFresh = false;  // read since the last question of print()
uint32_t gSeen = 0;        // the names of the families at the last look
// check()
bool gChecked = false;
size_t gCheckAt = 0;

std::string dirOf(const SdCardFontFamilyInfo& family) { return std::string(family.root) + "/" + family.name; }

// The word lists that all fonts share: /fonts/words/khmer.words.
void readWords() {
  gWordsFresh = true;
  for (int k = 0; k < freeink::book::indicText::kScripts; ++k) {
    gWords[k] = {};
    if (!freeink::book::indicText::noSpaces(k)) continue;
    for (const char* root : {SdCardFontRegistry::FONTS_DIR_HIDDEN, SdCardFontRegistry::FONTS_DIR_VISIBLE}) {
      const std::string path = std::string(root) + "/words/" + kinds::kNames[k] + ".words";
      HalFile f = Storage.open(path.c_str(), O_RDONLY);
      if (!f || f.isDirectory()) continue;
      gWords[k] = {path, static_cast<uint32_t>(f.fileSize())};
      break;
    }
  }
}

uint32_t rd32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | static_cast<uint32_t>(p[3]) << 24; }

// The letters that tell what a font is for.
struct Probe {
  uint8_t kind;
  uint32_t letters[3];  // it needs all of them (0: no more)
};
constexpr Probe kProbes[] = {{kinds::kChinese, {0x7684, 0x4EBA, 0x3002}},
                             {kinds::kJapanese, {0x3042, 0x30A2, 0x4EBA}},
                             {kinds::kKorean, {0xAC00, 0xD55C, 0}},
                             {kinds::kOther, {0x61, 0x3B1, 0x436}}};

#if XO_CPFONT
// A .cpfont: its list of characters. The scripts of the shaper need its tables too.
uint32_t kindsOfCpfont(HalFile& f) {
  uint8_t head[64];
  if (!f.seekSet(0) || f.read(head, sizeof(head)) != static_cast<int>(sizeof(head)) || memcmp(head, "CPFONT\0\0", 8) != 0) return 0;
  const uint32_t count = rd32(head + 36), at = rd32(head + 56);
  const bool shapes = rd32(head + 60) != 0;
  uint32_t scripts = 0;
  uint8_t has[std::size(kProbes)] = {};
  uint8_t chunk[504];
  if (!f.seekSet(at)) return 0;
  for (uint32_t k = 0; k < count;) {
    const uint32_t n = std::min<uint32_t>(count - k, sizeof(chunk) / 12);
    if (f.read(chunk, n * 12) != static_cast<int>(n * 12)) return 0;
    for (uint32_t i = 0; i < n; ++i) {
      const uint32_t first = rd32(chunk + i * 12), last = rd32(chunk + i * 12 + 4);
      const auto in = [&](uint32_t cp) { return cp >= first && cp <= last; };
      for (int s = 0; s < freeink::book::indicText::kScripts; ++s) scripts |= in(kinds::probe(s)) ? 1u << s : 0u;
      for (size_t p = 0; p < std::size(kProbes); ++p) {
        for (int l = 0; l < 3; ++l) has[p] |= kProbes[p].letters[l] == 0 || in(kProbes[p].letters[l]) ? 1u << l : 0u;
      }
    }
    k += n;
  }
  uint32_t all = shapes ? scripts : 0;
  for (size_t p = 0; p < std::size(kProbes); ++p) all |= has[p] == 7 ? 1u << kProbes[p].kind : 0u;
  return all;
}
#endif

uint32_t kindsOfTtf(HalFile& f) {
  constexpr int kScripts = freeink::book::indicText::kScripts;
  uint32_t letters[kScripts + 3 * std::size(kProbes)];
  static_assert(std::size(letters) <= 32, "a bit for each letter");
  for (int s = 0; s < kScripts; ++s) letters[s] = kinds::probe(s);
  for (size_t p = 0; p < std::size(kProbes); ++p) std::copy_n(kProbes[p].letters, 3, letters + kScripts + 3 * p);
  bool shapes = false;
  const uint32_t found = xoTtf::letters(f, letters, std::size(letters), &shapes);
  uint32_t all = shapes ? found & ((1u << kScripts) - 1) : 0;
  for (size_t p = 0; p < std::size(kProbes); ++p) {
    bool has = true;
    for (int l = 0; l < 3; ++l) has = has && (kProbes[p].letters[l] == 0 || (found >> (kScripts + 3 * p + l) & 1) != 0);
    if (has) all |= 1u << kProbes[p].kind;
  }
  return all;
}

// The file of a family that says what it has: the regular font, or any size.
HalFile firstFile(const SdCardFontFamilyInfo& family) {
  HalFile best;
  if (family.vector) {
    const std::string path = xoTtf::regularFile(dirOf(family));
    if (!path.empty()) best = Storage.open(path.c_str(), O_RDONLY);
    return best;
  }
#if XO_CPFONT
  HalFile dir = Storage.open(dirOf(family).c_str(), O_RDONLY);
  if (!dir || !dir.isDirectory()) return best;
  for (HalFile f = dir.openNextFile(); f; f = dir.openNextFile()) {
    char name[96] = {};
    f.getName(name, sizeof(name));
    const size_t n = strlen(name);
    if (name[0] != '.' && !f.isDirectory() && n > 7 && strcmp(name + n - 7, ".cpfont") == 0) return f;
  }
#endif
  return best;
}

void readChoice() {
  HalFile f = Storage.open(kChoiceFile, O_RDONLY);
  if (!f) return;
  std::string text(std::min<size_t>(f.fileSize(), 4096), 0);
  if (f.read(text.data(), text.size()) != static_cast<int>(text.size())) return;
  for (size_t at = 0; at < text.size();) {
    const size_t end = std::min(text.find('\n', at), text.size()), is = text.find('=', at);
    if (is != std::string::npos && is < end) {
      for (int k = 0; k < kinds::kKinds; ++k) {
        if (text.compare(at, is - at, kinds::kNames[k]) == 0) gChoice[k] = text.substr(is + 1, end - is - 1);
      }
    }
    at = end + 1;
  }
}

// Reads what a font has, unless it is still the file of `old`. True: something new. A
// family without a font gets an entry too (0 bytes), or each start would look again.
bool look(const SdCardFontFamilyInfo& family, Cover* c, const Cover* old) {
  HalFile f = firstFile(family);
  c->bytes = f ? static_cast<uint32_t>(f.fileSize()) : 0;
  c->kinds = 0;
  if (old != nullptr && old->bytes == c->bytes) {
    c->kinds = old->kinds;
    return false;
  }
  if (f) {
#if XO_CPFONT
    c->kinds = family.vector ? kindsOfTtf(f) : kindsOfCpfont(f);
#else
    c->kinds = kindsOfTtf(f);
#endif
  }
  LOG_INF("XO", "[FONT] %s has the kinds %05x", family.name.c_str(), static_cast<unsigned>(c->kinds));
  return true;
}

void writeCovers();

void read() {
  const auto& families = sdFontSystem.registry().getFamilies();
  if (!gRead) {
    gRead = true;
    readChoice();
    readWords();
    HalFile f = Storage.open(kCoverFile, O_RDONLY);
    uint32_t head[2] = {};
    if (f && f.read(head, sizeof(head)) == static_cast<int>(sizeof(head)) && head[0] == kCoverVersion && head[1] <= 256) {
      gCovers.resize(head[1]);
      const int bytes = static_cast<int>(head[1] * sizeof(Cover));
      if (f.read(gCovers.data(), bytes) != bytes) gCovers.clear();
    }
  }
  // A new family, or another file with its name.
  bool changed = false;
  uint32_t now = static_cast<uint32_t>(families.size()) + 1;
  for (const auto& family : families) now = hashOf(family.name, now);
  if (now == gSeen) return;
  gSeen = now;
  std::vector<Cover> covers;
  covers.reserve(families.size());
  for (const auto& family : families) {
    const uint32_t name = hashOf(dirOf(family));
    const auto old = std::find_if(gCovers.begin(), gCovers.end(), [&](const Cover& o) { return o.name == name; });
    // To open a font takes 35 ms. check() looks at the ones that have an entry.
    if (old != gCovers.end()) {
      covers.push_back(*old);
      continue;
    }
    Cover c{name, 0, 0};
    changed = look(family, &c, nullptr) || changed;
    covers.push_back(c);
  }
  changed = changed || covers.size() != gCovers.size();
  gCovers = std::move(covers);
  if (changed) writeCovers();
}

void writeCovers() {
  Storage.ensureDirectoryExists(kFolder);
  HalFile f = Storage.open(kCoverFile, O_WRONLY | O_CREAT | O_TRUNC);
  const uint32_t head[2] = {kCoverVersion, static_cast<uint32_t>(gCovers.size())};
  if (!f || f.write(head, sizeof(head)) != sizeof(head) || f.write(gCovers.data(), gCovers.size() * sizeof(Cover)) != gCovers.size() * sizeof(Cover)) {
    LOG_ERR("XO", "[FONT] %s cannot be written", kCoverFile);
  }
}

const Cover* coverOf(const std::string& dir) {
  const uint32_t name = hashOf(dir);
  for (const Cover& c : gCovers) {
    if (c.name == name) return &c;
  }
  return nullptr;
}

// Automatic: the first of these names in the name of a family; else any family.
const char* const* wishes(int kind) {
  static constexpr const char* kHan[] = {"WenKai", "SerifCJK", "SansCJK", nullptr};
  static constexpr const char* kKorean[] = {"SerifCJK", "SansCJK", nullptr};
  static constexpr const char* kLetters[] = {"NotoSerif", "NotoSans", nullptr};
  static constexpr const char* kScripts[] = {"Naskh", "Serif", nullptr};
  return kind == kinds::kChinese || kind == kinds::kJapanese ? kHan : kind == kinds::kKorean ? kKorean : kind == kinds::kOther ? kLetters : kScripts;
}

}  // namespace

std::vector<std::string> familiesFor(const int kind) {
  read();
  std::vector<std::string> names;
  for (const auto& family : sdFontSystem.registry().getFamilies()) {
    const Cover* c = coverOf(dirOf(family));
    if (c != nullptr && (c->kinds >> kind & 1) != 0) names.push_back(family.name);
  }
  return names;
}

uint32_t kindsOf(const std::string& name) {
  read();
  const auto* family = sdFontSystem.registry().findFamily(name);
  const Cover* c = family != nullptr ? coverOf(dirOf(*family)) : nullptr;
  return c != nullptr ? c->kinds : 0;
}

uint32_t kindsOnCard() {
  read();
  uint32_t all = 0;
  for (const Cover& c : gCovers) all |= c.kinds;
  return all;
}

std::string choice(const int kind) {
  read();
  return gChoice[kind];
}

void choose(const int kind, const std::string& family) {
  read();
  gPrintKnown = false;
  gChoice[kind] = family;
  Storage.ensureDirectoryExists(kFolder);
  std::string text;
  for (int k = 0; k < kinds::kKinds; ++k) {
    if (!gChoice[k].empty()) text += std::string(kinds::kNames[k]) + "=" + gChoice[k] + "\n";
  }
  HalFile f = Storage.open(kChoiceFile, O_WRONLY | O_CREAT | O_TRUNC);
  if (!f || f.write(text.data(), text.size()) != text.size()) LOG_ERR("XO", "[FONT] %s cannot be written", kChoiceFile);
}

std::string words(const int kind, uint32_t* bytes) {
  read();
  *bytes = gWords[kind].bytes;
  return gWords[kind].path;
}

void nextBook() {
  if (gNotWaited.empty()) return;
  gPrintKnown = false;
  for (const std::string& dir : gNotWaited) gGivenUp.erase(std::remove(gGivenUp.begin(), gGivenUp.end(), dir), gGivenUp.end());
  gNotWaited.clear();
}

void giveUp(const std::string& dir, const bool untilNextBook) {
  gPrintKnown = false;
  if (untilNextBook) gNotWaited.push_back(dir);
  if (std::find(gGivenUp.begin(), gGivenUp.end(), dir) == gGivenUp.end()) gGivenUp.push_back(dir);
}

Font fontFor(const int kind, const std::string& mainDir) {
  if (kind == kinds::kLast) {  // the font in the firmware, when no other place has it
    if (mainDir == xoTtf::kBuiltIn || fontFor(kinds::kOther, mainDir).dir == xoTtf::kBuiltIn ||
        std::find(gGivenUp.begin(), gGivenUp.end(), xoTtf::kBuiltIn) != gGivenUp.end()) {
      return {};
    }
    Font font;
    font.name = "Noto Sans";
    font.dir = xoTtf::kBuiltIn;
    font.vector = true;
    font.print = hashOf(font.dir) | 1u;
    return font;
  }
  const std::vector<std::string> names = familiesFor(kind);
  const auto made = [&](const std::string& name, bool chosen) {
    Font font;
    const auto* family = sdFontSystem.registry().findFamily(name);
    if (family == nullptr) return font;
    font.dir = dirOf(*family);
    // The reading font has its letters itself.
    if (font.dir == mainDir || std::find(gGivenUp.begin(), gGivenUp.end(), font.dir) != gGivenUp.end()) return Font{};
    font.name = name;
    font.vector = family->vector;
    font.chosen = chosen;
    const Cover* c = coverOf(font.dir);
    font.print = hashOf(font.dir, 2166136261u ^ (c != nullptr ? c->bytes : 0)) | 1u;
    return font;
  };
  if (!gChoice[kind].empty() && std::find(names.begin(), names.end(), gChoice[kind]) != names.end()) return made(gChoice[kind], kind != kinds::kOther);
  // TTF fonts first, then ready pictures of letters.
  for (const bool vector : {true, false}) {
    const auto of = [&](const std::string& name) {
      const auto* family = sdFontSystem.registry().findFamily(name);
      return family != nullptr && family->vector == vector;
    };
    for (const char* const* wish = wishes(kind); *wish != nullptr; ++wish) {
      for (const std::string& name : names) {
        if (!of(name) || (kind == kinds::kOther ? name != *wish : name.find(*wish) == std::string::npos)) continue;
        if (Font font = made(name, false); font.print != 0) return font;
      }
    }
    for (const std::string& name : names) {
      if (!of(name)) continue;
      if (Font font = made(name, false); font.print != 0) return font;
    }
  }
  // All other letters: the font in the firmware.
  if (kind == kinds::kOther && mainDir != xoTtf::kBuiltIn && std::find(gGivenUp.begin(), gGivenUp.end(), xoTtf::kBuiltIn) == gGivenUp.end()) {
    Font font;
    font.name = "Noto Sans";
    font.dir = xoTtf::kBuiltIn;
    font.vector = true;
    font.print = hashOf(font.dir) | 1u;
    return font;
  }
  return {};
}

void checkAgain() {
  gChecked = false;
  gCheckAt = 0;
  gWordsFresh = false;
  gPrintKnown = false;
}

bool check(const std::function<bool()>& stop) {
  if (gChecked) return true;
  read();
  const auto& families = sdFontSystem.registry().getFamilies();
  bool changed = false, gone = false;
  const uint32_t t0 = millis();
  for (; gCheckAt < families.size() && !stop(); ++gCheckAt) {
    const uint32_t name = hashOf(dirOf(families[gCheckAt]));
    const auto old = std::find_if(gCovers.begin(), gCovers.end(), [&](const Cover& o) { return o.name == name; });
    if (old == gCovers.end()) continue;
    Cover c{name, 0, 0};
    if (!look(families[gCheckAt], &c, &*old)) continue;
    gone = gone || c.bytes == 0 || old->bytes == 0;
    *old = c;
    changed = true;
  }
  bool done = gCheckAt >= families.size();
  if (done) {
    // A folder that had no font at the last look.
    for (const char* root : {SdCardFontRegistry::FONTS_DIR_HIDDEN, SdCardFontRegistry::FONTS_DIR_VISIBLE}) {
      std::vector<std::string> others;
      HalFile dir = Storage.open(root, O_RDONLY);
      if (!dir || !dir.isDirectory()) continue;
      for (HalFile f = dir.openNextFile(); f && done; f = dir.openNextFile()) {
        char name[SdCardFontRegistry::FAMILY_NAME_CAPACITY] = {};
        f.getName(name, sizeof(name));
        if (f.isDirectory() && name[0] != '.' && name[0] != '_' && strcmp(name, "words") != 0 && sdFontSystem.registry().findFamily(name) == nullptr) {
          others.push_back(name);
        }
        done = !stop();
      }
      for (const std::string& name : others) {
        if (done && !xoTtf::regularFile(std::string(root) + "/" + name).empty()) gone = true;
      }
    }
  }
  if (changed) {
    gPrintKnown = false;
    writeCovers();
  }
  if (gone) sdFontSystem.markRegistryDirty();  // the next book gets the new list
  if (done) {
    gChecked = true;
    LOG_INF("XO", "[FONT] %u families checked%s, the last part %u ms", static_cast<unsigned>(families.size()), changed || gone ? ", with changes" : "",
            static_cast<unsigned>(millis() - t0));
  }
  return done;
}

uint32_t print(const std::string& mainDir, const bool again) {
  static std::string lastDir;
  static uint32_t last = 0;
  if (gPrintKnown && !again && lastDir == mainDir) return last;
  if (again && !gWordsFresh) readWords();
  gWordsFresh = false;
  uint32_t h = 2166136261u;
  for (const WordList& w : gWords) h = (h ^ w.bytes) * 16777619u;
  for (int k = 0; k < kinds::kKinds; ++k) {
    const Font font = fontFor(k, mainDir);
    h = (h ^ font.print ^ (font.chosen ? 1u : 0u)) * 16777619u;
  }
  gPrintKnown = true;
  lastDir = mainDir;
  return last = h;
}

}  // namespace xoScripts

#endif  // XO_ENGINE
