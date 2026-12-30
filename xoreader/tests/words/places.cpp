// The places of the letters of a word (render/WordPlaces.h) against all possible ones.
#include <cstdio>
#include <cstdlib>
#include <random>

#include "render/WordPlaces.h"

using freeink::book::WordPlaces;

int main() {
  std::mt19937 rnd(11);
  int bad = 0, far = 0, wide = 0, pairs = 0;
  const auto fail = [&](const char* what, int n) {
    if (bad++ < 5) printf("     %s, %d letters\n", what, n);
  };
  for (int round = 0; round < 60000; ++round) {
    const int n = round < 40000 ? 1 + static_cast<int>(rnd() % 7) : 1 + static_cast<int>(rnd() % WordPlaces::kMost);
    // Mostly what the renderer gives (up to one pixel), sometimes nonsense.
    const int most = round % 10 == 9 ? 300 : 16;
    int off[WordPlaces::kMost];
    WordPlaces p;
    p.clear();
    for (int i = 0; i < n; ++i) p.add(off[i] = static_cast<int>(rnd() % (2 * most + 1)) - most);
    const int before = round % 3 == 0 ? WordPlaces::kLineStart : static_cast<int>(rnd() % 33) - 16;
    p.solve(before);
    if (p.count() != static_cast<uint32_t>(n) || p.full() != (n == WordPlaces::kMost)) fail("count", n);
    const auto cost = [&](const auto& step) {
      int64_t c = 0;
      for (int i = 0; i < n; ++i) {
        const auto cut = [](int v) { return v < -40 ? -40 : v > 40 ? 40 : v; };
        const int64_t e = cut(off[i]) + step(i) * 16;
        c += e > 16 || e < -16 ? 1 << 18 : 0;
        if (i == 0 && before != WordPlaces::kLineStart) c += e * e + 12 * (e - before) * (e - before);
        else c += (i == 0 ? 16 : i + 1 == n ? 4 : 1) * e * e;
        if (i > 0) {
          const int64_t gap = e - (cut(off[i - 1]) + step(i - 1) * 16);
          c += 32 * gap * gap;
        }
      }
      return c;
    };
    const int64_t mine = cost([&](int i) { return p.step(static_cast<uint32_t>(i)); });
    if (most == 16 && p.end() != off[n - 1] + p.step(static_cast<uint32_t>(n) - 1) * 16) fail("end", n);
    for (int i = 0; i < n; ++i) {
      const int s = p.step(static_cast<uint32_t>(i));
      if (s < -1 || s > 1) fail("step", n);
      if (most == 16) {
        const int e = off[i] + s * 16;
        far += e > 16 || e < -16;
        if (i > 0) {
          ++pairs;
          wide += abs(e - off[i - 1] - p.step(static_cast<uint32_t>(i) - 1) * 16) > 8;
        }
      }
    }
    if (n <= 7) {
      int all = 1;
      for (int i = 0; i < n; ++i) all *= 3;
      for (int k = 0; k < all; ++k) {
        int digits[7];
        for (int i = 0, v = k; i < n; ++i, v /= 3) digits[i] = v % 3 - 1;
        if (cost([&](int i) { return digits[i]; }) < mine) {
          fail("a better word exists", n);
          break;
        }
      }
    }
  }
  if (far != 0) fail("more than 1 px beside its place", 0);
  printf("   places of letters: 60000 words, %d wrong; distances wrong by more than half a pixel: %d of %d\n", bad, wide, pairs);
  return bad != 0;
}
