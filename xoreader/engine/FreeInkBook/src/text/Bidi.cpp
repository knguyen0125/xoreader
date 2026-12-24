#include "text/Bidi.h"

#include <initializer_list>

namespace freeink {
namespace book {
namespace bidi {
namespace {

#include "BidiData.inc"

constexpr uint8_t kMaxDepth = 125;
constexpr uint8_t kClass = 0x1F;
constexpr uint8_t kWasNsm = 0x20;  // before rule W1
constexpr uint16_t kNone = 0x7FFF;     // no partner
constexpr uint16_t kOpen = 0x7FFE;     // the start of an isolate without an end
constexpr uint16_t kBracket = 0x8000;  // in `partner`: a bracket (pair << 1 | closes), or kPaired
constexpr uint16_t kPaired = 0x4000;   // and its partner is known, kept as a distance

uint32_t decode(const char* s, uint32_t len, uint32_t& i) {
  const auto* u = reinterpret_cast<const uint8_t*>(s);
  const uint32_t c = u[i++];
  if (c < 0x80) return c;
  const int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
  uint32_t cp = more == 3 ? c & 7 : more == 2 ? c & 15 : c & 31;
  for (int k = 0; k < more; ++k) {
    if (i >= len || (u[i] & 0xC0) != 0x80) return 0xFFFD;
    cp = cp << 6 | (u[i++] & 0x3F);
  }
  return more == 0 ? 0xFFFD : cp;
}

bool isolateStart(uint8_t c) { return c == kLRI || c == kRLI || c == kFSI; }
bool removed(uint8_t c) { return c == kBN || (c >= kLRE && c <= kPDF); }  // rule X9
bool neutral(uint8_t c) { return c == kB || c == kS || c == kWS || c == kON || c >= kLRI; }

// The paragraph as a row of characters and marks.
struct Text {
  uint8_t* cls;       // class, and kWasNsm
  uint8_t* level;
  uint16_t* partner;  // of an isolate; for a bracket see above
  uint32_t n;

  uint8_t at(uint32_t u) const { return cls[u] & kClass; }
  bool gone(uint32_t u) const { return level[u] == 0xFF; }

  // The next character of an isolating run sequence (BD13), or n.
  uint32_t next(uint32_t u, uint32_t end) const {
    const uint8_t own = level[u];
    uint32_t v = u + 1;
    while (v < end && gone(v)) ++v;
    if (v < end && level[v] == own) return v;
    const uint16_t p = partner[u];
    return p < kOpen && p > u ? p : n;
  }
};

uint8_t direction(uint8_t level) { return level & 1 ? kR : kL; }
// For the rules N0 to N2, numbers count as R. kON: no direction.
uint8_t strong(uint8_t c) { return c == kL ? kL : c == kR || c == kEN || c == kAN ? kR : kON; }

// Rules W1 to W7 and N0 to N2 for the sequence that starts at `first`.
void resolveSequence(Text& t, uint32_t first, uint8_t base) {
  const uint8_t own = t.level[first], embedding = direction(own);
  uint32_t last = first;
  for (uint32_t u = first; u < t.n; u = t.next(u, t.n)) last = u;
  const auto levelBeside = [&](uint32_t u, int step) {
    for (int64_t v = static_cast<int64_t>(u) + step; v >= 0 && v < t.n; v += step) {
      if (!t.gone(static_cast<uint32_t>(v))) return t.level[v];
    }
    return base;
  };
  const uint8_t before = levelBeside(first, -1);
  const uint8_t behind = t.partner[last] == kOpen ? base : levelBeside(last, 1);
  const uint8_t sos = direction(before > own ? before : own), eos = direction(behind > own ? behind : own);

  // W1 to W3, W7 in one pass where no later character matters; W4 to W6 look
  // at the neighbours, so they come between.
  uint8_t previous = sos, lastStrong = sos;
  for (uint32_t u = first; u < t.n; u = t.next(u, t.n)) {
    uint8_t c = t.at(u);
    uint8_t flag = 0;
    if (c == kNSM) {  // W1
      c = isolateStart(previous) || previous == kPDI ? static_cast<uint8_t>(kON) : previous;
      flag = kWasNsm;
      previous = c;
    } else {
      previous = c;
    }
    if (c == kL || c == kR || c == kAL) lastStrong = c;
    if (c == kEN && lastStrong == kAL) c = kAN;  // W2
    t.cls[u] = static_cast<uint8_t>(c | flag);
  }
  for (uint32_t u = first; u < t.n; u = t.next(u, t.n)) {
    if (t.at(u) == kAL) t.cls[u] = static_cast<uint8_t>((t.cls[u] & kWasNsm) | kR);  // W3
  }
  previous = kON;
  for (uint32_t u = first; u < t.n;) {  // W4: 1.5 and 1+2
    const uint32_t v = t.next(u, t.n);
    const uint8_t c = t.at(u);
    if (v < t.n && (c == kES || c == kCS) && (previous == kEN || (previous == kAN && c == kCS)) && t.at(v) == previous) {
      t.cls[u] = static_cast<uint8_t>((t.cls[u] & kWasNsm) | previous);
    }
    previous = t.at(u);
    u = v;
  }
  uint32_t signs = t.n;  // where a row of ET starts
  previous = kON;
  const auto set = [&](uint32_t from, uint32_t to, uint8_t c) {
    for (uint32_t u = from; u != to && u < t.n; u = t.next(u, t.n)) t.cls[u] = static_cast<uint8_t>((t.cls[u] & kWasNsm) | c);
  };
  for (uint32_t u = first; u < t.n; u = t.next(u, t.n)) {  // W5: $5 and 5 %
    const uint8_t c = t.at(u);
    if (c == kET) {
      if (previous == kEN) {
        t.cls[u] = static_cast<uint8_t>((t.cls[u] & kWasNsm) | kEN);
        continue;
      }
      if (signs == t.n) signs = u;
    } else {
      if (c == kEN && signs != t.n) set(signs, u, kEN);
      signs = t.n;
    }
    previous = c;
  }
  lastStrong = sos;
  for (uint32_t u = first; u < t.n; u = t.next(u, t.n)) {
    uint8_t c = t.at(u);
    if (c == kES || c == kET || c == kCS) c = kON;  // W6
    if (c == kL || c == kR) lastStrong = c;
    if (c == kEN && lastStrong == kL) c = kL;  // W7
    t.cls[u] = static_cast<uint8_t>((t.cls[u] & kWasNsm) | c);
  }

  // N0: the brackets of a pair have the same direction.
  struct {
    uint8_t pair;
    uint16_t at;
  } open[63];
  uint32_t depth = 0;
  bool pairs = false;
  for (uint32_t u = first; u < t.n; u = t.next(u, t.n)) {
    if ((t.partner[u] & kBracket) == 0 || t.at(u) != kON) continue;
    const uint8_t pair = static_cast<uint8_t>((t.partner[u] & 0xFF) >> 1);
    if ((t.partner[u] & 1) == 0) {
      if (depth == 63) break;  // BD16
      open[depth++] = {pair, static_cast<uint16_t>(u)};
      continue;
    }
    for (uint32_t k = depth; k-- > 0;) {
      if (open[k].pair != pair) continue;
      t.partner[open[k].at] = static_cast<uint16_t>(kBracket | kPaired | (u - open[k].at));
      pairs = true;
      depth = k;
      break;
    }
  }
  uint8_t context = sos;
  for (uint32_t u = first; pairs && u < t.n; u = t.next(u, t.n)) {
    if ((t.partner[u] & (kBracket | kPaired)) == (kBracket | kPaired) && t.at(u) == kON) {
      const uint32_t close = u + (t.partner[u] & 0x3FFF);
      bool same = false, other = false;
      for (uint32_t v = t.next(u, t.n); v < close && !same; v = t.next(v, t.n)) {
        const uint8_t s = strong(t.at(v));
        if (s == embedding) same = true;
        else if (s != kON) other = true;
      }
      if (same || other) {
        const uint8_t c = !same && context != embedding ? context : embedding;
        for (uint32_t b : {u, close}) {
          t.cls[b] = c;
          for (uint32_t v = t.next(b, t.n); v < t.n && (t.cls[v] & kWasNsm) != 0; v = t.next(v, t.n)) t.cls[v] = static_cast<uint8_t>(kWasNsm | c);
        }
      }
    }
    if (strong(t.at(u)) != kON) context = strong(t.at(u));
  }

  // N1, N2: between two letters of one direction, signs have it too.
  uint8_t left = sos;
  for (uint32_t u = first; u < t.n;) {
    if (!neutral(t.at(u))) {
      left = strong(t.at(u));
      u = t.next(u, t.n);
      continue;
    }
    uint32_t v = u;
    while (v < t.n && neutral(t.at(v))) v = t.next(v, t.n);
    const uint8_t right = v < t.n ? strong(t.at(v)) : eos;
    const uint8_t c = left == right ? left : embedding;
    while (u < t.n && u != v) {
      const uint32_t after = t.next(u, t.n);
      t.cls[u] = c;
      u = after;
    }
  }
}

}  // namespace

Class classOf(uint32_t cp) {
  if (cp < 128) return static_cast<Class>(kAscii[cp]);
  if (cp > 0x10FFFF) return kL;
  const uint32_t key = cp << 5 | 31;
  uint32_t lo = 0, hi = sizeof(kRuns) / sizeof(kRuns[0]);
  while (hi - lo > 1) {
    const uint32_t mid = (lo + hi) / 2;
    if (kRuns[mid] <= key) lo = mid;
    else hi = mid;
  }
  return static_cast<Class>(kRuns[lo] & 31);
}

bool isRtl(uint32_t cp) {
  if (cp < 0x590) return false;
  const Class c = classOf(cp);
  return c == kR || c == kAL;
}

bool rtlLanguage(const char* tag) {
  if (tag == nullptr) return false;
  static constexpr char kLanguages[][4] = {"he", "iw", "ar", "fa", "ur", "yi", "ji", "ps", "sd", "ug", "dv", "ckb", "syr", "arc", "nqo", "heb", "ara", "fas", "per", "urd", "yid"};
  for (const char* l : kLanguages) {
    size_t k = 0;
    while (l[k] != 0 && (tag[k] | 0x20) == l[k]) ++k;
    if (l[k] == 0 && (tag[k] == 0 || tag[k] == '-' || tag[k] == '_')) return true;
  }
  return false;
}

uint32_t mirror(uint32_t cp) {
  if (cp > 0xFFFF) return cp;
  uint32_t lo = 0, hi = sizeof(kMirror) / sizeof(kMirror[0]);
  while (lo < hi) {
    const uint32_t mid = (lo + hi) / 2;
    if (kMirror[mid][0] < cp) lo = mid + 1;
    else hi = mid;
  }
  return lo < sizeof(kMirror) / sizeof(kMirror[0]) && kMirror[lo][0] == cp ? kMirror[lo][1] : cp;
}

bool needed(const char* text, uint32_t len) {
  for (uint32_t i = 0; i < len;) {
    const uint8_t c = static_cast<uint8_t>(text[i]);
    if (c < 0xD6) {  // before U+0580
      ++i;
      continue;
    }
    const Class k = classOf(decode(text, len, i));
    if (k == kR || k == kAL || k == kAN || k >= kLRE) return true;
  }
  return false;
}

uint8_t resolve(const char* text, uint32_t len, Base base, Mark* marks, uint32_t markCount, uint8_t* levels, void* work,
                uint32_t objects, uint32_t objectCount) {
  Text t;
  const uint32_t most = len + markCount;
  t.partner = static_cast<uint16_t*>(work);
  t.cls = reinterpret_cast<uint8_t*>(t.partner + most);
  t.level = t.cls + most;
  t.n = 0;
  uint32_t m = 0;
  for (uint32_t i = 0; i < len || m < markCount;) {
    if (m < markCount && (marks[m].at <= i || i >= len)) {
      t.partner[t.n] = kNone;
      t.cls[t.n++] = marks[m++].kind;
      continue;
    }
    const uint32_t cp = decode(text, len, i);
    t.partner[t.n] = kNone;
    t.cls[t.n] = cp >= objects && cp - objects < objectCount ? kON : classOf(cp);
    if (t.cls[t.n] == kON && cp < 0x10000) {
      uint32_t lo = 0, hi = sizeof(kBrackets) / sizeof(kBrackets[0]);
      const uint32_t count = hi;
      while (lo < hi) {
        const uint32_t mid = (lo + hi) / 2;
        if (kBrackets[mid].cp < cp) lo = mid + 1;
        else hi = mid;
      }
      if (lo < count && kBrackets[lo].cp == cp) t.partner[t.n] = static_cast<uint16_t>(kBracket | kBrackets[lo].pair);
    }
    ++t.n;
  }

  // BD9: the end of each isolate. The open ones are a list through `partner`.
  uint16_t top = kNone;
  for (uint32_t u = 0; u < t.n; ++u) {
    if (isolateStart(t.cls[u])) {
      t.partner[u] = top;
      top = static_cast<uint16_t>(u);
    } else if (t.cls[u] == kPDI && top != kNone) {
      const uint16_t start = top;
      top = t.partner[start];
      t.partner[start] = static_cast<uint16_t>(u);
      t.partner[u] = start;
    }
  }
  while (top != kNone) {
    const uint16_t start = top;
    top = t.partner[start];
    t.partner[start] = kOpen;
  }

  // P2, P3: the first strong character from `u`, isolates are skipped.
  const auto firstStrong = [&t](uint32_t u, uint32_t end) -> int {
    while (u < end) {
      const uint8_t c = t.cls[u];
      if (c == kL) return 0;
      if (c == kR || c == kAL) return 1;
      if (isolateStart(c)) {
        if (t.partner[u] == kOpen) return -1;
        u = t.partner[u];
      }
      ++u;
    }
    return -1;
  };
  const uint8_t para = base == Base::Auto ? (firstStrong(0, t.n) == 1 ? 1 : 0) : static_cast<uint8_t>(base);

  // X1 to X8: levels from the controls and the markup.
  struct {
    uint8_t level, override;
    bool isolate;
  } stack[kMaxDepth + 2];
  uint32_t depth = 1;
  stack[0] = {para, kON, false};
  uint32_t overIsolates = 0, overEmbeddings = 0, validIsolates = 0;
  for (uint32_t u = 0; u < t.n; ++u) {
    const uint8_t c = t.cls[u];
    const auto up = [&](bool rtl) {
      const uint8_t l = stack[depth - 1].level;
      return static_cast<uint8_t>(rtl ? (l + 1) | 1 : (l + 2) & ~1);
    };
    if (c == kRLE || c == kLRE || c == kRLO || c == kLRO) {
      const uint8_t next = up(c == kRLE || c == kRLO);
      if (next <= kMaxDepth && overIsolates == 0 && overEmbeddings == 0) {
        stack[depth++] = {next, static_cast<uint8_t>(c == kRLO ? kR : c == kLRO ? kL : kON), false};
      } else if (overIsolates == 0) {
        ++overEmbeddings;
      }
      t.level[u] = 0xFF;
    } else if (isolateStart(c)) {
      const auto& now = stack[depth - 1];
      t.level[u] = now.level;
      const bool rtl = c == kRLI || (c == kFSI && firstStrong(u + 1, t.partner[u] == kOpen ? t.n : t.partner[u]) == 1);
      const uint8_t next = up(rtl);
      if (now.override != kON) t.cls[u] = now.override;
      if (next <= kMaxDepth && overIsolates == 0 && overEmbeddings == 0) {
        ++validIsolates;
        stack[depth++] = {next, kON, true};
      } else {
        ++overIsolates;
      }
    } else if (c == kPDI) {
      if (overIsolates > 0) {
        --overIsolates;
      } else if (validIsolates > 0) {
        overEmbeddings = 0;
        while (!stack[depth - 1].isolate) --depth;
        --depth;
        --validIsolates;
      }
      t.level[u] = stack[depth - 1].level;
      if (stack[depth - 1].override != kON) t.cls[u] = stack[depth - 1].override;
    } else if (c == kPDF) {
      if (overIsolates == 0) {
        if (overEmbeddings > 0) --overEmbeddings;
        else if (!stack[depth - 1].isolate && depth >= 2) --depth;
      }
      t.level[u] = 0xFF;
    } else if (c == kBN) {
      t.level[u] = 0xFF;
    } else if (c == kB) {
      t.level[u] = para;
    } else {
      t.level[u] = stack[depth - 1].level;
      if (stack[depth - 1].override != kON) t.cls[u] = stack[depth - 1].override;
    }
  }

  // X10: each isolating run sequence. The levels stay as they are until all are done.
  uint8_t before = 0xFF;
  for (uint32_t u = 0; u < t.n; ++u) {
    if (t.gone(u)) continue;
    const bool starts = t.level[u] != before;
    before = t.level[u];
    const bool goesOn = (t.partner[u] & kBracket) == 0 && t.partner[u] < u;  // the end of an isolate
    if (starts && !goesOn) resolveSequence(t, u, para);
  }

  // I1, I2 and L1, and back to the bytes.
  uint32_t u = 0;
  uint8_t last = para;
  m = 0;
  uint32_t spaces = 0, spaceMarks = 0;  // where spaces start that can be the end of the line
  const auto resetMarks = [&] {
    for (uint32_t k = spaceMarks; k < m; ++k) {
      if (marks[k].level != Mark::kNoLevel) marks[k].level = para;
    }
  };
  const auto levelOf = [&t](uint32_t v) {
    if (t.gone(v)) return Mark::kNoLevel;
    const uint8_t c = t.at(v), l = t.level[v];
    return static_cast<uint8_t>((l & 1) == 0 ? l + (c == kR ? 1 : c == kAN || c == kEN ? 2 : 0) : l + (c == kR ? 0 : 1));
  };
  for (uint32_t i = 0; i < len;) {
    for (; m < markCount && marks[m].at <= i; ++m, ++u) marks[m].level = levelOf(u);
    const uint32_t from = i;
    const Class was = classOf(decode(text, len, i));
    uint8_t level = last;
    if (!t.gone(u)) level = levelOf(u);
    ++u;
    if (was == kB || was == kS) {
      for (uint32_t b = spaces; b < from; ++b) levels[b] = para;
      resetMarks();
      level = para;
    }
    for (uint32_t b = from; b < i; ++b) levels[b] = level;
    last = level;
    if (was != kWS && was != kB && was != kS && !isolateStart(was) && was != kPDI && !removed(was)) spaces = i, spaceMarks = m;
  }
  for (; m < markCount; ++m, ++u) marks[m].level = levelOf(u);
  resetMarks();
  for (uint32_t b = spaces; b < len; ++b) levels[b] = para;
  return para;
}

}  // namespace bidi
}  // namespace book
}  // namespace freeink
