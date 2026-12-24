#pragma once

// The Unicode bidirectional algorithm (UAX #9): in which direction each
// character of a paragraph stands. Books in Hebrew and Arabic need it, and
// quotations of them. tests/bidi compares it with the tests of Unicode.

#include <stddef.h>
#include <stdint.h>

namespace freeink {
namespace book {
namespace bidi {

enum class Base : uint8_t { Ltr = 0, Rtl = 1, Auto = 2 };  // Auto: the first strong character decides

// What the markup says in place of a control character (<span dir="rtl">,
// <bdo>, <bdi>): it stands before the byte `at`. In the sequence of the text.
struct Mark {
  uint16_t at;
  uint8_t kind;  // a class: kLRI, kRLI, kFSI, kPDI, kLRO, kRLO, kPDF
  // From resolve(). The border of an isolate keeps the text at its two sides
  // apart when a line is put in order. kNoLevel: this mark has no place there.
  uint8_t level = kNoLevel;
  static constexpr uint8_t kNoLevel = 0xFF;
};

// The classes of UAX #9, table 4.
enum Class : uint8_t { kL, kR, kAL, kEN, kAN, kES, kET, kCS, kNSM, kBN, kB, kS, kWS, kON, kLRE, kLRO, kRLE, kRLO, kPDF, kLRI, kRLI, kFSI, kPDI };

Class classOf(uint32_t cp);
// The character that stands in its place in text from right to left.
uint32_t mirror(uint32_t cp);

// Whether the text has a character that is not simply from left to right.
// Fast: nearly all books have none, and then all levels are 0.
bool needed(const char* text, uint32_t len);
bool isRtl(uint32_t cp);  // a strong letter
bool rtlLanguage(const char* bcp47);  // "he", "ar-EG" and others; nullptr: false

// Memory that resolve() needs for `len` bytes and `marks` marks.
constexpr size_t workBytes(uint32_t len, uint32_t marks) { return (static_cast<size_t>(len) + marks) * 4; }

// Writes the level of each byte (even: from left to right). `work` is
// workBytes() large, for 2 bytes aligned. Returns the level of the paragraph.
// Spaces at the end have the level of the paragraph (rule L1); for the end of
// a line in the middle, the caller does it. Code points from `objects` on, as
// many as `objectCount`, are images in the text: they have no direction.
uint8_t resolve(const char* text, uint32_t len, Base base, Mark* marks, uint32_t markCount, uint8_t* levels, void* work,
                uint32_t objects = 0, uint32_t objectCount = 0);

}  // namespace bidi
}  // namespace book
}  // namespace freeink
