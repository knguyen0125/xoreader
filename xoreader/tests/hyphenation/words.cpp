// The hyphens of known words in each language (engine/FreeInkBook/src/text/hyph).
//   words FILE   lines "language word"; writes the word with its hyphens (for a comparison with another program)
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>

#include <text/Hyphenator.h>

using freeink::book::Hyphenator;

static std::string hyphens(const char* language, const std::string& word) {
  uint32_t len = 0;
  const uint8_t* data = freeink::book::hyphenationFor(language, &len);
  Hyphenator h;
  if (!h.init(data, len)) return "(none)";
  uint8_t at[32];
  const uint8_t n = h.breakPositions(word.c_str(), static_cast<uint32_t>(word.size()), at, sizeof(at));
  std::string out = word;
  for (int k = n - 1; k >= 0; --k) out.insert(at[k], "-");
  return out;
}

int main(int argc, char** argv) {
  if (argc > 1) {
    std::ifstream in(argv[1]);
    std::string language, word;
    while (in >> language >> word) std::cout << hyphens(language.c_str(), word) << "\n";
    return 0;
  }
  static const char* const kWords[][2] = {
#include "words.inc"
  };
  int wrong = 0, cases = 0;
  for (const auto& w : kWords) {
    std::string word;
    for (const char* p = w[1]; *p != 0; ++p) {
      if (*p != '-') word += *p;
    }
    const std::string got = hyphens(w[0], word);
    ++cases;
    if (got == w[1] || (got == "(none)" && strcmp(w[1], word.c_str()) == 0 && strcmp(w[0], "vi") == 0)) continue;
    ++wrong;
    printf("   %s: %s, not %s\n", w[0], got.c_str(), w[1]);
  }
  printf("   hyphenation: %d words in 15 languages, %d wrong\n", cases, wrong);
  return wrong > 0 ? 1 : 0;
}
