// FreeInkBook — Liang pattern matcher over FIBH data (version 2, a tree: tools/hyphc.py).

#include "text/Hyphenator.h"

#include <string.h>

namespace freeink {
namespace book {

namespace {

uint32_t getU32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

// Case folding for the scripts hyphenation patterns cover (Latin incl.
// accents, Greek, Cyrillic). Every mapping here preserves UTF-8 byte length,
// so folding in place keeps all byte offsets stable.
uint32_t foldCase(uint32_t cp) {
  if (cp >= 'A' && cp <= 'Z') return cp + 0x20;
  if (cp >= 0x00C0 && cp <= 0x00DE && cp != 0x00D7) return cp + 0x20;  // Latin-1
  // Latin Extended-A: upper/lower pairs (with the three parity flips).
  if (cp >= 0x0100 && cp <= 0x0137 && (cp & 1) == 0) return cp + 1;
  if (cp >= 0x0139 && cp <= 0x0148 && (cp & 1) == 1) return cp + 1;
  if (cp >= 0x014A && cp <= 0x0177 && (cp & 1) == 0) return cp + 1;
  if (cp == 0x0178) return 0x00FF;  // Ÿ
  if (cp >= 0x0179 && cp <= 0x017E && (cp & 1) == 1) return cp + 1;
  if (cp >= 0x0391 && cp <= 0x03A9 && cp != 0x03A2) return cp + 0x20;  // Greek
  if (cp >= 0x0410 && cp <= 0x042F) return cp + 0x20;                  // Cyrillic
  if (cp >= 0x0400 && cp <= 0x040F) return cp + 0x50;                  // Ё etc.
  if (cp == 0x0490) return 0x0491;                                     // Ґ
  return cp;
}

uint32_t decodeUtf8At(const uint8_t* s, uint32_t len, uint32_t& i) {
  const uint8_t b = s[i];
  uint32_t cp = b;
  uint32_t extra = b >= 0xF0 ? 3 : b >= 0xE0 ? 2 : b >= 0xC0 ? 1 : 0;
  if (extra == 1) cp = b & 0x1F;
  if (extra == 2) cp = b & 0x0F;
  if (extra == 3) cp = b & 0x07;
  if (i + 1 + extra > len) extra = len - i - 1;  // clamp a truncated tail
  for (uint32_t k = 0; k < extra; ++k) {
    cp = (cp << 6) | (s[i + 1 + k] & 0x3F);
  }
  i += 1 + extra;
  return cp;
}

uint32_t encodeUtf8To(uint32_t cp, uint8_t* out) {
  if (cp < 0x80) {
    out[0] = static_cast<uint8_t>(cp);
    return 1;
  }
  if (cp < 0x800) {
    out[0] = static_cast<uint8_t>(0xC0 | (cp >> 6));
    out[1] = static_cast<uint8_t>(0x80 | (cp & 0x3F));
    return 2;
  }
  out[0] = static_cast<uint8_t>(0xE0 | (cp >> 12));
  out[1] = static_cast<uint8_t>(0x80 | ((cp >> 6) & 0x3F));
  out[2] = static_cast<uint8_t>(0x80 | (cp & 0x3F));
  return 3;
}

}  // namespace

bool Hyphenator::init(const uint8_t* data, uint32_t len) {
  data_ = nullptr;
  if (data == nullptr || len < 16 || memcmp(data, "FIBH", 4) != 0 || data[4] != 2) return false;
  root_ = getU32(data + 8);
  values_ = getU32(data + 12);
  if (root_ < 16 || root_ >= len || values_ + 2 > len) return false;
  listsAt_ = (static_cast<uint32_t>(data[values_]) | static_cast<uint32_t>(data[values_ + 1]) << 8) * 2;
  values_ += 2;
  leftMin_ = data[5];
  rightMin_ = data[6];
  data_ = data;
  return true;
}

uint8_t Hyphenator::breakPositions(const char* word, uint32_t wordLen, uint8_t* out,
                                   uint8_t outCap) const {
  if (!ready() || wordLen < 4u || wordLen > kMaxWord - 2) return 0;

  // Boundary-marked case-folded copy: ".word.". Folding is codepoint-wise
  // but byte-length preserving, so offsets into `marked` match `word`.
  // charIndex[byte] = 0-based character ordinal (patterns' typesetting
  // minimums count characters, not bytes).
  uint8_t marked[kMaxWord + 2];
  uint8_t charIndex[kMaxWord + 2];
  marked[0] = '.';
  uint32_t charCount = 0;
  {
    const uint8_t* src = reinterpret_cast<const uint8_t*>(word);
    uint32_t i = 0;
    while (i < wordLen) {
      const uint32_t at = i;
      const uint32_t cp = decodeUtf8At(src, wordLen, i);
      const uint32_t n = encodeUtf8To(foldCase(cp), marked + 1 + at);
      if (at + n > wordLen) return 0;  // truncated/invalid input
      for (uint32_t b = at; b < i && b < wordLen; ++b) {
        charIndex[b] = static_cast<uint8_t>(charCount);
      }
      ++charCount;
    }
  }
  marked[wordLen + 1] = '.';
  const uint32_t markedLen = wordLen + 2;
  if (charCount < static_cast<uint32_t>(leftMin_) + rightMin_) return 0;

  uint8_t values[kMaxWord + 3];
  memset(values, 0, sizeof(values));

  // For every start position, walk the tree one letter at a time; a node where
  // a pattern ends applies its inter-character values (max-merge).
  for (uint32_t start = 0; start < markedLen; ++start) {
    const uint8_t* node = data_ + root_;
    for (uint32_t at = start;; ++at) {
      const uint8_t* p = node;
      const uint8_t head = *p++;
      uint32_t children = head & 31u;
      if (children == 31) children = *p++;
      if ((head & 32) != 0) {
        const uint32_t list = static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8;
        p += 2;
        const uint8_t* offsets = data_ + values_;
        // The lists start after the offsets: the first list has the offset 0.
        const uint8_t* v = offsets + listsAt_ + (static_cast<uint32_t>(offsets[list * 2]) | static_cast<uint32_t>(offsets[list * 2 + 1]) << 8);
        uint32_t pos = start;
        for (uint8_t k = *v++; k > 0; --k, ++v) {
          pos += *v >> 4;
          const uint8_t value = *v & 15;
          if (pos < sizeof(values) && value > values[pos]) values[pos] = value;
        }
      }
      if (at >= markedLen) break;
      uint32_t k = 0;
      while (k < children && p[k] < marked[at]) ++k;
      if (k == children || p[k] != marked[at]) break;
      const uint32_t size = head >> 6;
      const uint8_t* o = p + children + k * size;
      uint32_t back = o[0];
      if (size > 1) back |= static_cast<uint32_t>(o[1]) << 8;
      if (size > 2) back |= static_cast<uint32_t>(o[2]) << 16;
      node -= back;
    }
  }

  // values index v corresponds to a break between marked[v-1] and marked[v];
  // map back to word byte offsets and apply the typesetting minimums in
  // CHARACTERS. Breaks land only on character starts (multi-byte patterns
  // carry zeros at continuation-byte positions by construction).
  uint8_t found = 0;
  for (uint32_t v = 1; v < markedLen - 1 && found < outCap; ++v) {
    const uint32_t wordPos = v - 1;  // break BEFORE word[wordPos]
    if ((values[v] & 1) == 0) continue;
    if ((static_cast<uint8_t>(word[wordPos]) & 0xC0) == 0x80) continue;  // mid-codepoint
    const uint32_t leftChars = charIndex[wordPos];
    if (leftChars < leftMin_ || charCount - leftChars < rightMin_) continue;
    out[found++] = static_cast<uint8_t>(wordPos);
  }
  return found;
}

}  // namespace book
}  // namespace freeink
