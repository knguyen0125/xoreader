// The rules of "Select" on a page: src/activities/reader/XoSelect.h.
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "../../src/activities/reader/XoSelect.h"

using namespace xoSelect;

#define CHECK(x) \
  do { \
    if (!(x)) std::printf("line %d: %s\n", __LINE__, #x), std::exit(1); \
  } while (0)

int main() {
  // The circle, and pages where something is missing.
  CHECK(next(Kind::Words, true, true) == Kind::Notes);
  CHECK(next(Kind::Notes, true, true) == Kind::Clip);
  CHECK(next(Kind::Clip, true, true) == Kind::Words);
  CHECK(next(Kind::Words, true, false) == Kind::Clip);
  CHECK(next(Kind::Clip, true, false) == Kind::Words);
  for (Kind k : {Kind::Words, Kind::Notes, Kind::Clip}) CHECK(next(k, false, true) == Kind::Notes);

  // Where the notes start.
  const auto first = [](std::vector<uint32_t> ids, uint32_t last) {
    return firstNote(ids.size(), last, [&](size_t i) { return ids[i]; });
  };
  CHECK(first({5, 6, 7}, 0) == 0);   // no note was read
  CHECK(first({5, 6, 7}, 5) == 1);   // the next one
  CHECK(first({5, 6, 7}, 7) == 2);   // all were read: the last one stays
  CHECK(first({5, 6, 7}, 99) == 0);  // it is on another page
  CHECK(first({5, 6, 5, 7}, 5) == 3);  // two links to one note: go on after the second one
  CHECK(first({5}, 5) == 0);

  // Note numbers are no words.
  for (const char* mark : {"1", "12", "[3]", "*", "**", "\u2020", "\u2021\u2021", "\u00B2", "\u00A7", "1a", "(b)"}) CHECK(isNoteMark(mark));
  for (const char* word : {"", "a", "letter", "ab1", "caf\u00E9", "\u5B57", "\u201Cto", "\xE2", "\xE2\x80", "\xC2"}) CHECK(!isNoteMark(word));

  // Names of notes.
  CHECK(noteId("a.xhtml", "n1") != noteId("a.xhtml", "n2"));
  CHECK(noteId("a", "bc") != noteId("ab", "c"));
  CHECK(noteId("", "") != 0);

  // The file: each value comes back, and no damaged file is taken.
  for (Kind k : {Kind::Words, Kind::Notes}) {
    for (uint32_t last : {0u, 1u, 0x80000000u, 0xFFFFFFFFu, 0x12345678u}) {
      uint8_t bytes[Memory::kBytes];
      Memory{k, last}.write(bytes);
      Memory m;
      CHECK(m.read(bytes, sizeof bytes) && m.kind == k && m.lastNote == last);
      CHECK(!m.read(bytes, sizeof bytes - 1) && !m.read(bytes, 0));
      for (size_t i = 0; i < sizeof bytes; ++i) {
        for (int bit = 0; bit < 8; ++bit) {
          bytes[i] ^= 1 << bit;
          Memory d{Kind::Notes, 42};
          CHECK(!d.read(bytes, sizeof bytes) && d.kind == Kind::Notes && d.lastNote == 42);
          bytes[i] ^= 1 << bit;
        }
      }
    }
  }
  // A clipping is never the start of the next selection.
  uint8_t bytes[Memory::kBytes];
  Memory{Kind::Clip, 3}.write(bytes);
  Memory m{Kind::Notes, 0};
  CHECK(m.read(bytes, sizeof bytes) && m.kind == Kind::Words);
  std::puts("Select on a page: ok");
}
