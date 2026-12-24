// XOReader: the words of a text without spaces between them (Thai, Lao, Khmer,
// Myanmar). A word list (tools/words.py, "Word list" in FILE-FORMATS.md) is a tree
// of letters that is read as it is, from flash. Without a list, each syllable is
// a word: the line ends are still at possible places.
#pragma once

#include <stdint.h>

#include "text/Indic.h"

namespace freeink {
namespace book {

struct WordList {
  static constexpr uint32_t kPartUnits = 64 * 1024;  // 128 KB
  static constexpr uint32_t kMaxParts = 8;
  const uint8_t* part[kMaxParts] = {};
  uint32_t units = 0;
  uint32_t longest = 0;  // letters of the longest word

  uint32_t unit(uint32_t at) const {
    if (at >= units) return kLast;  // a damaged file: the search ends
    const uint8_t* p = part[at / kPartUnits] + (at % kPartUnits) * 2;
    return p[0] | static_cast<uint32_t>(p[1]) << 8;
  }
  static constexpr uint32_t kLetter = 0x7F, kLast = 0x80, kEnd = 0x100, kNext = 0x200, kLeaf = 0x400;
};

// Finds the words of up to kLetters letters. Give the letters with add(),
// then find(), then startsAt(i): a line can end before letter i.
class WordFinder {
 public:
  static constexpr uint32_t kLetters = 250;

  void init() { startsOf_ = nullptr; }  // the finder lies in memory from malloc
  void clear() { count_ = 0; }
  uint32_t count() const { return count_; }
  bool full() const { return count_ >= kLetters; }
  // `start`: a syllable starts here.
  void add(uint32_t cp, uint16_t byte, bool start) {
    letter_[count_] = static_cast<uint16_t>(cp);
    byte_[count_] = byte;
    flags_[count_++] = start ? kSyllable : 0;
  }
  uint16_t byteOf(uint32_t i) const { return byte_[i]; }
  bool startsAt(uint32_t i) const { return (flags_[i] & (kWord | kPart)) != 0; }
  bool insideCompound(uint32_t i) const { return (flags_[i] & kPart) != 0; }

  // The cheapest way through the letters: a word of the list costs 10, a
  // syllable that is in no word more. It gives the word ends of ICU in 99 of
  // 100 places (tests/indic/word_ends.py).
  void find(const WordList* list, uint32_t first) {
    const uint32_t n = count_;
    if (list != nullptr) readStarts(*list);
    for (uint32_t i = 0; i <= n; ++i) cost_[i] = kNone;
    cost_[0] = 0;
    for (uint32_t i = 0; i < n; ++i) {
      if (cost_[i] == kNone) continue;
      if (list != nullptr) {
        eachWord(*list, first, i, n, [&](uint32_t to) { reach(to, i, cost_[i] + 10u, true); });
      }
      uint32_t k = i + 1;
      while (!endsAt(k)) ++k;
      reach(k, i, cost_[i] + 30u + (k - i) * 4u, list == nullptr);
    }
    // Back from the end. Unknown syllables next to each other are one word.
    bool known = true;
    for (uint32_t i = n; i > 0;) {
      const uint32_t from = back_[i] & 0x7FFF;
      const bool here = (back_[i] & kKnown) != 0;
      if (i < n && (here || known)) flags_[i] |= kWord;
      known = here;
      if (here && list != nullptr) divide(*list, first, from, i);
      i = from;
    }
    // A line does not end before a sign that belongs to the text before it,
    // nor next to a number.
    for (uint32_t i = 1; i < n; ++i) {
      if (indicText::endsWord(letter_[i]) || indicText::isDigitOf(letter_[i]) || indicText::isDigitOf(letter_[i - 1])) flags_[i] &= kSyllable;
    }
  }

 private:
  static constexpr uint8_t kSyllable = 1, kWord = 2, kPart = 4;
  static constexpr uint32_t kCompound = 10, kShortest = 3;  // letters

  // Where the words with each first letter start: the longest list of edges,
  // and each search needs it.
  void readStarts(const WordList& list) {
    if (startsOf_ == list.part[0] && startsUnits_ == list.units) return;
    startsOf_ = list.part[0];
    startsUnits_ = list.units;
    for (uint16_t& s : start_) s = kNone;
    for (uint32_t at = 0, k = 0; k < 128; ++k) {
      const uint32_t u = list.unit(at);
      start_[u & WordList::kLetter] = static_cast<uint16_t>(at);
      if ((u & WordList::kLast) != 0) return;
      at += (u & (WordList::kNext | WordList::kLeaf)) != 0 ? 1 : 2;
    }
  }

  // Calls `f` with the end of each word of the list that starts at letter i.
  template <typename F>
  void eachWord(const WordList& list, uint32_t first, uint32_t i, uint32_t n, F f) const {
    const uint32_t c0 = letter_[i] - first;
    if (c0 > 127 || start_[c0] == kNone) return;
    uint32_t at = start_[c0];
    for (uint32_t k = i; k < n; ++k) {
      const uint32_t c = letter_[k] - first;
      if (c > 127) return;
      uint32_t u = list.unit(at);
      while ((u & WordList::kLetter) != c && (u & WordList::kLast) == 0) {
        at += (u & (WordList::kNext | WordList::kLeaf)) != 0 ? 1 : 2;
        u = list.unit(at);
      }
      if ((u & WordList::kLetter) != c) return;
      if ((u & WordList::kEnd) != 0 && endsAt(k + 1)) f(k + 1);
      if ((u & WordList::kLeaf) != 0) return;
      at = (u & WordList::kNext) != 0 ? at + 1 : (u >> 11) << 16 | list.unit(at + 1);
      if (at == 0) return;  // a damaged file
    }
  }
  // A long word: a line can end between the words that it consists of, or
  // lines with a few long words get wide gaps.
  void divide(const WordList& list, uint32_t first, uint32_t from, uint32_t to) {
    if (to - from < kCompound) return;
    for (uint32_t i = from; i <= to; ++i) cost_[i] = kNone;
    cost_[from] = 0;
    for (uint32_t i = from; i < to; ++i) {
      if (cost_[i] == kNone) continue;
      eachWord(list, first, i, to, [&](uint32_t end) {
        if (end - i < kShortest || (i == from && end == to)) return;
        const uint32_t cost = cost_[i] + 10u;
        if (cost > cost_[end]) return;
        cost_[end] = static_cast<uint16_t>(cost);
        back_[end] = static_cast<uint16_t>(i | kKnown);
      });
    }
    if (cost_[to] == kNone) return;
    for (uint32_t i = to; i > from;) {
      const uint32_t start = back_[i] & 0x7FFF;
      if (start > from) flags_[start] |= kPart;
      const uint32_t end = i;
      i = start;
      divide(list, first, start, end);  // the part can be long, too (at most log(60) deep)
    }
  }
  static constexpr uint16_t kNone = 0xFFFF, kKnown = 0x8000;
  bool endsAt(uint32_t i) const { return i >= count_ || (flags_[i] & kSyllable) != 0; }
  void reach(uint32_t to, uint32_t from, uint32_t cost, bool known) {
    if (cost > cost_[to] || (cost == cost_[to] && !known)) return;
    cost_[to] = static_cast<uint16_t>(cost);
    back_[to] = static_cast<uint16_t>(from | (known ? kKnown : 0));
  }

  uint16_t letter_[kLetters], byte_[kLetters], cost_[kLetters + 1], back_[kLetters + 1];
  uint8_t flags_[kLetters];
  uint32_t count_;
  uint16_t start_[128];
  const uint8_t* startsOf_;
  uint32_t startsUnits_;
};

}  // namespace book
}  // namespace freeink
