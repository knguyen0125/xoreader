#pragma once

// XOReader: the rules of "Select" on a page (XoPanelActivity), without the
// screen. Test: test/xo_select/run.sh.

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace xoSelect {

// What is selected. The strip on the screen shows it.
enum class Kind : uint8_t { Words, Notes, Clip };

// A hold of button 2 goes to the next one. A page without notes has no Notes, a
// page with only pictures and links has only Notes.
constexpr Kind next(const Kind kind, const bool words, const bool notes) {
  if (!words) return Kind::Notes;
  if (kind == Kind::Words) return notes ? Kind::Notes : Kind::Clip;
  return kind == Kind::Notes ? Kind::Clip : Kind::Words;
}

// FNV-1a of the file and the place of a note: the name of a note that stays
// the same with all text settings. Never 0.
inline uint32_t noteId(const char* file, const char* place) {
  uint32_t h = 2166136261u;
  for (const char* p = file; *p != 0; ++p) h = (h ^ static_cast<uint8_t>(*p)) * 16777619u;
  h = (h ^ '#') * 16777619u;
  for (const char* p = place; *p != 0; ++p) h = (h ^ static_cast<uint8_t>(*p)) * 16777619u;
  return h == 0 ? 1 : h;
}

// The note to start with: the one after the last note that was read, when this
// page has it, else the first one. `idOf(i)` is the noteId of link `i`.
template <typename IdOf>
size_t firstNote(const size_t count, const uint32_t lastRead, IdOf idOf) {
  if (lastRead == 0) return 0;
  for (size_t i = count; i > 0; --i) {
    if (idOf(i - 1) == lastRead) return i < count ? i : count - 1;
  }
  return 0;
}

// The text of a link to a note, such as "12", "[3]" or "*": no word to look up.
// A letter ("a") counts as one only together with a digit or a sign.
inline bool isNoteMark(const char* text) {
  bool sign = false;
  size_t letters = 0;
  for (const char* p = text; *p != 0; ++p) {
    const auto c = static_cast<uint8_t>(*p);
    if (c >= 0x80) {  // of the signs above ASCII, only the dagger and its double, and the raised 1, 2, 3
      const auto d = static_cast<uint8_t>(p[1]), e = d != 0 ? static_cast<uint8_t>(p[2]) : uint8_t{0};
      if (c == 0xE2 && d == 0x80 && (e == 0xA0 || e == 0xA1)) {
        p += 2;
      } else if (c == 0xC2 && (d == 0xB2 || d == 0xB3 || d == 0xB9 || d == 0xA7)) {
        ++p;
      } else {
        return false;
      }
      sign = true;
    } else if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) {
      if (++letters > 1) return false;
    } else {
      sign = true;
    }
  }
  return sign;
}

// What a book remembers (`select.bin`): Words or Notes, and the last note.
struct Memory {
  Kind kind = Kind::Words;
  uint32_t lastNote = 0;

  static constexpr size_t kBytes = 12;
  void write(uint8_t (&out)[kBytes]) const {
    std::memcpy(out, "XOS1", 4);
    out[4] = kind == Kind::Notes ? 1 : 0;
    out[5] = out[6] = 0;
    for (int i = 0; i < 4; ++i) out[8 + i] = static_cast<uint8_t>(lastNote >> (8 * i));
    out[7] = sum(out);
  }
  // False: no such file, or a damaged one. Nothing changes then.
  bool read(const uint8_t* in, const size_t size) {
    if (size != kBytes || std::memcmp(in, "XOS1", 4) != 0 || in[4] > 1 || in[7] != sum(in)) return false;
    kind = in[4] == 1 ? Kind::Notes : Kind::Words;
    lastNote = 0;
    for (int i = 0; i < 4; ++i) lastNote |= static_cast<uint32_t>(in[8 + i]) << (8 * i);
    return true;
  }

 private:
  static uint8_t sum(const uint8_t* in) {
    uint8_t s = 0x5A;
    for (size_t i = 0; i < kBytes; ++i) {
      if (i != 7) s = static_cast<uint8_t>((s << 1 | s >> 7) ^ in[i]);
    }
    return s;
  }
};

}  // namespace xoSelect
