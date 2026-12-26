// shelf.bin (lib/XoLibrary/XoShelf.h): random changes against a map in memory, the
// limit of books, damaged files, and a card that fails at any access.
#include <cstdio>
#include <map>
#include <random>
#include <string>

#include "HalStorage.h"
#include "XoBooks.h"
#include "XoShelf.h"

using namespace xolib;
static int faults = 0;
static void fault(const std::string& what) {
  if (++faults <= 12) printf("   %s\n", what.c_str());
}
using Marks = std::map<uint64_t, ShelfMark>;

static Marks all() {
  Marks out;
  Shelf::each([&](const uint64_t hash, const ShelfMark& m) {
    if (!out.emplace(hash, m).second) fault("a book is there twice");
  });
  return out;
}
static void check(const Marks& want, const char* when) {
  if (!(all() == want)) fault(std::string(when) + ": other marks");
}
static std::vector<uint8_t>& bytes() { return fake::files.at(kShelfFile)->bytes; }

int main() {
  std::mt19937_64 random(7);
  const auto below = [&](const uint64_t n) { return random() % n; };
  fake::reset();

  // 1. No file.
  uint64_t none[2] = {5, 6};
  ShelfMark marks[2];
  bool known[2] = {true, true};
  Shelf::find(none, marks, 2, known);
  if (known[0] || known[1] || marks[0].opened()) fault("marks without a file");
  if (!Shelf::forget(5) || !Shelf::forgetProgress() || fake::files.count(kShelfFile)) fault("forget makes a file");
  if (Shelf::change(0, [](ShelfMark&) {})) fault("a book without a hash");

  // 2. The values and their limits.
  Shelf::change(5, [](ShelfMark& m) { m.percent = 100; });
  Shelf::change(6, [](ShelfMark& m) { m.percent = 101; });
  Shelf::find(none, marks, 2, known);
  if (!known[0] || !known[1] || !marks[0].finished()) fault("a mark is wrong");
  if (marks[1].opened() || marks[1].finished()) fault("101 % is a place");
  // The same book twice in one question: two rows of the screen.
  const uint64_t twice[2] = {5, 5};
  Shelf::find(twice, marks, 2);
  if (!marks[0].finished() || !(marks[0] == marks[1])) fault("the second row of a book has no mark");
  // Nothing new: nothing is written.
  fake::writesByPath.clear();
  Shelf::change(5, [](ShelfMark& m) { m.percent = 100; });
  if (fake::writesByPath[kShelfFile] != 0) fault("a mark is written again");
  // One change is one write of one record, and no record lies in two sectors.
  Shelf::change(5, [](ShelfMark& m) { m.percent = 3; });
  if (fake::writesByPath[kShelfFile] != 1 || bytes().size() != 48) fault("a change writes too much");

  // 3. Random changes.
  for (int round = 0; round < 40; ++round) {
    fake::reset();
    Marks want;
    const uint64_t books = 1 + below(round < 30 ? 70 : 600);
    for (int k = 0; k < 400; ++k) {
      const uint64_t hash = 1 + below(books);
      switch (below(8)) {
        case 0:
          want.erase(hash);
          if (!Shelf::forget(hash)) fault("forget fails");
          break;
        case 1:
          if (below(20) != 0) break;
          for (auto& [h, m] : want) m.percent = ShelfMark::kUnknown;
          if (!Shelf::forgetProgress()) fault("forgetProgress fails");
          break;
        default: {
          const auto percent = static_cast<uint8_t>(below(101));
          want[hash].percent = percent;
          if (!Shelf::change(hash, [&](ShelfMark& m) { m.percent = percent; })) fault("change fails");
        }
      }
    }
    if (fake::files.count(kShelfFile)) check(want, "random");
    else if (!want.empty()) fault("no file");
    if (fake::files.count(kShelfFile) && bytes().size() > 16 * (books + 1)) fault("free places are not used again");
  }

  // 4. The limit: one below, at, and above.
  fake::reset();
  Marks want;
  for (uint64_t i = 1; i <= kMaxBooks; ++i) {
    want[i * 977].percent = static_cast<uint8_t>(i % 101);
  }
  {  // quickly: the first by hand, the last ones by the program
    size_t n = 0;
    for (const auto& [hash, m] : want) {
      if (n++ < 3 || n > kMaxBooks - 2) continue;
      if (n % 64 != 0) continue;
      Shelf::change(hash, [&](ShelfMark& x) { x = m; });
    }
  }
  for (const auto& [hash, m] : want) Shelf::change(hash, [&](ShelfMark& x) { x = m; });
  check(want, "4,096 books");
  if (bytes().size() != 16u * (kMaxBooks + 1)) fault("a wrong size with 4,096 books");
  fake::resetIoCounters();
  Shelf::find(none, marks, 2);
  if (fake::reads > kMaxBooks / 32 + 3) fault("too many reads: " + std::to_string(fake::reads));
  for (uint64_t extra = 1; extra <= 50; ++extra) {
    Shelf::change(extra, [](ShelfMark& m) { m.percent = 50; });
    Shelf::find(&extra, marks, 1, known);
    if (!known[0] || marks[0].percent != 50) fault("a book above the limit has no mark");
  }
  if (bytes().size() != 16u * (kMaxBooks + 1) || all().size() != kMaxBooks) fault("the file grows above the limit");

  // 5. A damaged file: the good records stay, and the file works again.
  for (int round = 0; round < 3000; ++round) {
    fake::reset();
    want.clear();
    for (uint64_t i = below(80); i > 0; --i) {
      ShelfMark m;
      m.percent = static_cast<uint8_t>(below(101));
      want[random() | 1] = m;
    }
    for (const auto& [hash, m] : want) Shelf::change(hash, [&](ShelfMark& x) { x = m; });
    if (want.empty()) fake::add(kShelfFile, "x");
    auto& file = bytes();
    const bool cut = below(2) == 0;
    if (cut) file.resize(below(file.size() + 1));
    else for (uint64_t n = 1 + below(6); n > 0; --n) file[below(file.size())] = static_cast<uint8_t>(random());
    size_t strange = 0;
    for (const auto& [hash, m] : all()) strange += !want.count(hash) || !(want[hash] == m);
    if (strange > 0) fault("a damaged record is believed");
    const uint64_t mine = random() | 1;
    if (!Shelf::change(mine, [](ShelfMark& m) { m.percent = 42; })) fault("no change in a damaged file");
    Shelf::find(&mine, marks, 1, known);
    if (!known[0] || marks[0].percent != 42) fault("a damaged file does not work again");
    if ((bytes().size() % 16) != 0) fault("a torn end stays");
  }

  // 6. The card or the memory fails: every other book keeps its mark.
  for (int round = 0; round < 3000; ++round) {
    fake::reset();
    want.clear();
    for (uint64_t i = 1 + below(70); i > 0; --i) want[i].percent = static_cast<uint8_t>(below(101));
    for (const auto& [hash, m] : want) Shelf::change(hash, [&](ShelfMark& x) { x = m; });
    int* const at[] = {&fake::failRead, &fake::failWrite, &fake::failAlloc, &fake::shortWrite};
    const uint64_t kind = below(4);
    *at[kind] = static_cast<int>(below(kind == 3 ? 16 : 5));
    const uint64_t mine = 1 + below(90);
    const uint64_t what = below(3);
    const bool ok = what == 0 ? Shelf::forget(mine) : what == 1 ? Shelf::forgetProgress() : Shelf::change(mine, [](ShelfMark& m) { m.percent = 77; });
    const bool failed = fake::failureTriggered;
    fake::failRead = fake::failWrite = fake::failAlloc = fake::shortWrite = -1;
    const Marks now = all();
    for (const auto& [hash, m] : now) {
      const bool changed = hash == mine || what == 1;
      if (!changed && (!want.count(hash) || !(want[hash] == m))) fault("another book changed");
    }
    // A header that cannot be read makes the file new: the marks are gone, none is wrong.
    if (!failed && kind != 3 && !ok) fault("a failure without a reason");
    if (!Shelf::change(mine, [](ShelfMark& m) { m.percent = 12; })) fault("no change after a fault");
    Shelf::find(&mine, marks, 1);
    if (marks[0].percent != 12) fault("a wrong mark after a fault");
  }
  // A folder with this name.
  fake::reset();
  Storage.mkdir(kShelfFile);
  Shelf::find(none, marks, 2);
  if (marks[0].opened()) fault("a folder has marks");
  printf("%s shelf: marks of opened books\n", faults == 0 ? "ok  " : "FAIL");
  return faults != 0;
}
