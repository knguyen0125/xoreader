// The sequence of the chapters that are prepared (sim/core/prepare_plan.h).
#include <cstdio>
#include <string>
#include <vector>

#include "../../sim/core/prepare_plan.h"

static int cases = 0, wrong = 0;

static void check(const char* what, const std::vector<uint32_t>& pages, size_t current, unsigned ahead, unsigned behind,
                  const std::string& want, bool atStart = false) {
  xo::PreparePlan plan(pages.size(), current, ahead, behind, atStart);
  std::string got;
  size_t steps = 0;
  for (size_t i; (i = plan.next()) != xo::PreparePlan::kNone && steps < 2000; ++steps) {
    got += (got.empty() ? "" : " ") + std::to_string(i);
    plan.done(i, pages[i]);
  }
  ++cases;
  if (got == want) return;
  ++wrong;
  printf("   %s: %s, not %s\n", what, got.c_str(), want.c_str());
}

int main() {
  const unsigned all = xo::PreparePlan::kWholeBook;
  const std::vector<uint32_t> novel = {1, 1, 2, 1, 30, 25, 40, 22, 18, 2};  // title pages, chapters, a colophon
  check("from the title page to the first two chapters", novel, 0, 2, 1, "0 1 2 3 4 5");
  check("in the middle: next, before, second next", novel, 6, 2, 1, "6 7 5 8");
  check("at the first page: before, next, second next", novel, 6, 2, 1, "6 5 7 8", true);
  check("at the first page of a short file: next first", novel, 3, 1, 1, "3 4 2 1 0", true);
  check("at the first page of the book", novel, 0, 1, 1, "0 1 2 3 4", true);
  check("the whole book from a first page", novel, 6, all, 1, "6 5 7 8 9 4 3 2 1 0", true);
  check("one ahead", novel, 6, 1, 1, "6 7 5");
  check("none before", novel, 6, 2, 0, "6 7 8");
  check("before the first chapter: the title pages do not count", novel, 4, 1, 1, "4 5 3 2 1 0");
  check("at the end", novel, 9, 2, 1, "9 8");
  check("the last chapter: only a short file follows", novel, 8, 2, 1, "8 9 7");
  check("the whole book", novel, 6, all, 1, "6 7 5 8 9 4 3 2 1 0");
  check("one chapter", {12}, 0, 2, 1, "0");
  check("no chapter", {}, 0, 2, 1, "");
  check("3 pages are short, 4 are not", {9, 3, 4, 9}, 0, 1, 1, "0 1 2");
  check("a file without pages does not stop the plan", {9, 0, 9, 9}, 0, 1, 1, "0 1 2");
  // 60 files with 2 pages: 10 of them count as one chapter.
  const std::vector<uint32_t> verses(60, 2);
  check("many short files in a row", verses, 30, 2, 1,
        "30 31 32 33 34 35 36 37 38 39 40 29 28 27 26 25 24 23 22 21 20 41 42 43 44 45 46 47 48 49 50");
  printf("   sequence of the prepared chapters: %d cases, %d wrong\n", cases, wrong);
  return wrong > 0 ? 1 : 0;
}
