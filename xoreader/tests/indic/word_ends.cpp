// The words that the engine finds in text without spaces. word_ends.py compares them with ICU.
//   indic-words CPFONT_DIR SCRIPT < lines   writes for each line the word ends (letters), "~" before an end inside a compound
#include <cstdio>
#include <iostream>
#include <string>

#include "CpFont.h"

int main(int argc, char** argv) {
  if (argc != 3) return 2;
  using namespace freeink::book;
  xo::CpFamily family;
  std::string error, line;
  if (!family.loadDir(argv[1], &error)) return std::cerr << error << "\n", 1;
  family.beginLayout();
  const int script = atoi(argv[2]);
  const WordList* list = family.fine()->wordList(script);
  if (list == nullptr) return std::cerr << "no word list\n", 1;
  static WordFinder f;
  f.init();
  while (std::getline(std::cin, line)) {
    std::vector<uint32_t> cps;
    for (size_t i = 0; i + 2 < line.size(); i += 3) {
      cps.push_back((line[i] & 0x0Fu) << 12 | (line[i + 1] & 0x3Fu) << 6 | (line[i + 2] & 0x3Fu));
    }
    f.clear();
    for (size_t k = 0; k < cps.size() && !f.full(); ++k) {
      f.add(cps[k], static_cast<uint16_t>(k), k > 0 && indicText::syllableEnds(cps[k - 1], cps[k], k + 1 < cps.size() ? cps[k + 1] : 0));
    }
    f.find(list, indicText::firstOf(script));
    for (uint32_t k = 1; k < f.count(); ++k) {
      if (f.startsAt(k)) printf("%s%u ", f.insideCompound(k) ? "~" : "", k);
    }
    printf("\n");
  }
  return 0;
}
