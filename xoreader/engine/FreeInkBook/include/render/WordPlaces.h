// XOReader: the places of the letters of a word, all together.
//
// A letter can stand only on a whole pixel. When each letter took the pixel that is
// nearest to its own place, one letter of a pair could move to the left and the other
// one to the right: 19 of 100 distances were wrong by more than 0.6 px (Bitter, 14 pt).
// Here each letter can also take the pixel before or after it. The best word has the
// smallest errors of the distances. The space before the word is a distance too, from the
// last letter of the word before. No letter leaves its place by more than 1 px, and the
// first and the last one of a line stay nearer, so the edges of the text stay even.
#pragma once

#include <cstdint>

namespace freeink {
namespace book {

class WordPlaces {
 public:
  static constexpr uint32_t kMost = 32;  // letters; a longer word goes on in a new part

  void clear() { count_ = 0; }
  uint32_t count() const { return count_; }
  bool full() const { return count_ == kMost; }
  // `off`: the pixel of the letter minus its true place, in 1/16 px.
  void add(int32_t off) { off_[count_++] = static_cast<int8_t>(off < -40 ? -40 : off > 40 ? 40 : off); }

  static constexpr int32_t kLineStart = INT32_MAX;
  // Then step(k) is -1, 0 or 1: the pixels for letter k to move. `before`: end() of the
  // word before on the line.
  void solve(int32_t before = kLineStart) {
    if (count_ == 0) return;
    before_ = before;
    uint8_t from[kMost][3];
    int32_t cost[3];
    for (int k = 0; k < 3; ++k) cost[k] = own(0, k);
    for (uint32_t i = 1; i < count_; ++i) {
      int32_t next[3];
      for (int k = 0; k < 3; ++k) {
        next[k] = INT32_MAX;
        for (int j = 0; j < 3; ++j) {
          const int32_t gap = at(i, k) - at(i - 1, j);
          const int32_t c = cost[j] + 32 * gap * gap;
          // The same cost: the letters keep their pixels.
          if (c < next[k] || (c == next[k] && j == 1)) next[k] = c, from[i][k] = static_cast<uint8_t>(j);
        }
        next[k] += own(i, k);
      }
      for (int k = 0; k < 3; ++k) cost[k] = next[k];
    }
    int k = cost[0] < cost[1] ? 0 : 1;
    if (cost[2] < cost[k]) k = 2;
    for (uint32_t i = count_; i-- > 0;) {
      step_[i] = static_cast<int8_t>(k - 1);
      if (i > 0) k = from[i][k];
    }
  }
  int32_t step(uint32_t k) const { return step_[k]; }
  // How far the last letter stands beside its true place, in 1/16 px.
  int32_t end() const { return count_ > 0 ? off_[count_ - 1] + step_[count_ - 1] * 16 : 0; }

 private:
  int32_t at(uint32_t i, int k) const { return off_[i] + (k - 1) * 16; }
  // The letter beside its true place.
  int32_t own(uint32_t i, int k) const {
    const int32_t e = at(i, k);
    const int32_t far = e > 16 || e < -16 ? 1 << 18 : 0;
    // A space is wide: the same error is harder to see than between two letters.
    if (i == 0 && before_ != kLineStart) return e * e + kSpace * (e - before_) * (e - before_) + far;
    return (i == 0 ? 16 : i + 1 == count_ ? 4 : 1) * e * e + far;
  }
  static constexpr int32_t kSpace = 12;
  int32_t before_ = kLineStart;
  uint32_t count_ = 0;
  int8_t off_[kMost];
  int8_t step_[kMost];
};

}  // namespace book
}  // namespace freeink
