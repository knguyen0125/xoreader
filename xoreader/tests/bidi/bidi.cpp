// The Unicode bidirectional algorithm (text/Bidi.h) against the tests of Unicode:
//
//   bidi BidiCharacterTest.txt BidiTest.txt
//
// Each case runs twice: with the control characters in the text, and with marks
// in their place, as the layout uses them for <span dir>.
#include <text/Bidi.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace freeink::book;

static long cases = 0, wrong = 0;

static void put(std::string& s, uint32_t cp) {
  if (cp < 0x80) s += char(cp);
  else if (cp < 0x800) s += char(0xC0 | cp >> 6), s += char(0x80 | (cp & 63));
  else if (cp < 0x10000) s += char(0xE0 | cp >> 12), s += char(0x80 | (cp >> 6 & 63)), s += char(0x80 | (cp & 63));
  else s += char(0xF0 | cp >> 18), s += char(0x80 | (cp >> 12 & 63)), s += char(0x80 | (cp >> 6 & 63)), s += char(0x80 | (cp & 63));
}

static void check(const std::vector<uint32_t>& cps, bidi::Base base, int para, const std::vector<int>& want, bool marked, const std::string& line) {
  std::string text;
  std::vector<bidi::Mark> marks;
  std::vector<int> at(cps.size(), -1);
  for (size_t k = 0; k < cps.size(); ++k) {
    const auto c = bidi::classOf(cps[k]);
    if (marked && c >= bidi::kLRE) {
      marks.push_back({uint16_t(text.size()), c});
      at[k] = -int(marks.size()) - 1;
    } else {
      at[k] = int(text.size());
      put(text, cps[k]);
    }
  }
  std::vector<uint8_t> levels(text.size() + 1, 0xEE);
  std::vector<uint16_t> work(bidi::workBytes(uint32_t(text.size()), uint32_t(marks.size())) / 2 + 1);
  const int got = bidi::resolve(text.data(), uint32_t(text.size()), base, marks.data(), uint32_t(marks.size()), levels.data(), work.data());
  ++cases;
  bool ok = levels[text.size()] == 0xEE && (para < 0 || got == para);
  for (size_t k = 0; k < cps.size(); ++k) ok = ok && (at[k] == -1 || want[k] < 0 || (at[k] < 0 ? marks[-at[k] - 2].level : levels[at[k]]) == want[k]);
  // Without the test of `needed`, a book would never get here.
  bool plain = base != bidi::Base::Rtl && marks.empty() && !bidi::needed(text.data(), uint32_t(text.size()));
  for (size_t k = 0; plain && k < cps.size(); ++k) ok = ok && want[k] <= 0;
  if (ok) return;
  if (++wrong > 8) return;
  printf("   wrong%s, base %d: %s\n     levels:", marked ? " (marks)" : "", int(base), line.substr(0, 200).c_str());
  for (size_t k = 0; k < cps.size(); ++k) at[k] < 0 ? printf(" (%d)", at[k] < -1 ? marks[-at[k] - 2].level : -1) : printf(" %d", levels[at[k]]);
  printf(" paragraph %d\n", got);
}

int main(int argc, char** argv) {
  if (argc < 3) return 2;
  std::ifstream chars(argv[1]), classes(argv[2]);
  std::string line;
  while (std::getline(chars, line)) {
    if (line.empty() || line[0] == '#') continue;
    std::stringstream fields(line);
    std::string f[4];
    for (auto& x : f) std::getline(fields, x, ';');
    std::vector<uint32_t> cps;
    std::vector<int> want;
    std::string w;
    for (std::stringstream s(f[0]); s >> w;) cps.push_back(uint32_t(strtoul(w.c_str(), nullptr, 16)));
    for (std::stringstream s(f[3]); s >> w;) want.push_back(w == "x" ? -1 : atoi(w.c_str()));
    for (bool marked : {false, true}) check(cps, static_cast<bidi::Base>(atoi(f[1].c_str())), atoi(f[2].c_str()), want, marked, line);
  }
  const long first = cases;
  static const struct { const char* name; uint32_t cp; } kSample[] = {
      {"L", 'a'}, {"R", 0x5D0}, {"AL", 0x627}, {"EN", '1'}, {"AN", 0x661}, {"ES", '+'}, {"ET", '%'}, {"CS", ','}, {"NSM", 0x5B0}, {"BN", 0xAD},
      {"B", 0x2029}, {"S", 9}, {"WS", ' '}, {"ON", '!'}, {"LRE", 0x202A}, {"LRO", 0x202D}, {"RLE", 0x202B}, {"RLO", 0x202E}, {"PDF", 0x202C},
      {"LRI", 0x2066}, {"RLI", 0x2067}, {"FSI", 0x2068}, {"PDI", 0x2069}};
  std::vector<int> want;
  while (std::getline(classes, line)) {
    if (line.empty() || line[0] == '#') continue;
    std::string w;
    if (line[0] == '@') {
      if (line.compare(0, 8, "@Levels:") != 0) continue;
      want.clear();
      for (std::stringstream s(line.substr(8)); s >> w;) want.push_back(w == "x" ? -1 : atoi(w.c_str()));
      continue;
    }
    const size_t semi = line.find(';');
    std::vector<uint32_t> cps;
    for (std::stringstream s(line.substr(0, semi)); s >> w;) {
      for (const auto& k : kSample) if (w == k.name) cps.push_back(k.cp);
    }
    const int bases = atoi(line.c_str() + semi + 1);
    for (int b = 0; b < 3; ++b) {
      if (bases >> b & 1) check(cps, b == 0 ? bidi::Base::Auto : b == 1 ? bidi::Base::Ltr : bidi::Base::Rtl, -1, want, cases % 2 != 0, line);
    }
  }
  printf("   order of the text: %ld cases with characters, %ld with classes, %ld wrong\n", first, cases - first, wrong);
  return wrong != 0 || first == 0 ? 1 : 0;
}
