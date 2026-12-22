// FreeInkBook — HTML named-entity to UTF-8 stream filter.

#include "text/EntityFilter.h"

#include <string.h>

namespace freeink {
namespace book {

namespace {

struct NamedEntity {
  const char* name;
  const char* utf8;
};

// The names that actually occur in books; anything rarer degrades to U+FFFD
// rather than a parse failure. Kept sorted only for readability — lookup is
// linear over a table this size.
constexpr NamedEntity kEntities[] = {
    {"aelig", "æ"},  {"agrave", "à"}, {"auml", "ä"},   {"bull", "•"},
    {"ccedil", "ç"}, {"cent", "¢"},   {"copy", "©"},   {"dagger", "†"},
    {"Dagger", "‡"}, {"deg", "°"},    {"divide", "÷"}, {"eacute", "é"},
    {"egrave", "è"}, {"euro", "€"},   {"frac12", "½"}, {"frac14", "¼"},
    {"hellip", "…"}, {"laquo", "«"},  {"ldquo", "“"},  {"lsquo", "‘"},
    {"mdash", "—"},  {"middot", "·"}, {"minus", "−"},  {"nbsp", "\xC2\xA0"},
    {"ndash", "–"},  {"ntilde", "ñ"}, {"oelig", "œ"},  {"ouml", "ö"},
    {"para", "¶"},   {"permil", "‰"}, {"plusmn", "±"}, {"pound", "£"},
    {"prime", "′"},  {"Prime", "″"},  {"raquo", "»"},  {"rdquo", "”"},
    {"reg", "®"},    {"rsquo", "’"},  {"sect", "§"},   {"shy", "\xC2\xAD"},
    {"sup2", "²"},   {"sup3", "³"},   {"szlig", "ß"},  {"times", "×"},
    {"trade", "™"},  {"uuml", "ü"},   {"yen", "¥"},
};

// XML's own entities and numeric references pass through for expat itself.
bool passesThrough(const char* name, uint8_t len) {
  if (len > 0 && name[0] == '#') return true;
  return (len == 3 && memcmp(name, "amp", 3) == 0) || (len == 2 && memcmp(name, "lt", 2) == 0) ||
         (len == 2 && memcmp(name, "gt", 2) == 0) || (len == 4 && memcmp(name, "quot", 4) == 0) ||
         (len == 4 && memcmp(name, "apos", 4) == 0);
}

bool isEntityChar(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
         c == '#' || (c == 'x');
}

}  // namespace

void EntityFilter::emitPending(const char* bytes, uint32_t len) {
  // Callers only queue expansions bounded by kMaxEntity + "&amp;"; the
  // pending buffer is sized so this never overflows between drains.
  if (pendingLen_ + len > sizeof(pending_)) len = sizeof(pending_) - pendingLen_;
  memcpy(pending_ + pendingLen_, bytes, len);
  pendingLen_ += static_cast<uint8_t>(len);
}

void EntityFilter::resolveEntity() {
  // entity_ holds the name without '&' or ';'.
  entity_[entityLen_] = '\0';
  if (passesThrough(entity_, entityLen_)) {
    emitPending("&", 1);
    emitPending(entity_, entityLen_);
    emitPending(";", 1);
  } else {
    for (const NamedEntity& e : kEntities) {
      if (strcmp(e.name, entity_) == 0) {
        emitPending(e.utf8, static_cast<uint32_t>(strlen(e.utf8)));
        entityLen_ = 0;
        inEntity_ = false;
        return;
      }
    }
    emitPending("�", 3);  // unknown name — degrade, don't fail the parse
  }
  entityLen_ = 0;
  inEntity_ = false;
}

// --- XOReader: tags -----------------------------------------------------------

namespace {
bool isVoid(const char* name, uint8_t len) {
  static constexpr const char* kVoid[] = {"img", "br", "hr", "meta", "link", "col", "input", "area", "embed", "param", "source", "track", "wbr"};
  for (const char* v : kVoid) {
    if (strlen(v) == len && memcmp(v, name, len) == 0) return true;
  }
  return false;
}
bool isSpace(char c) { return c == ' ' || c == '\n' || c == '\t' || c == '\r'; }
}  // namespace

void EntityFilter::startTagEnds(bool empty) {
  tag_ = Tag::Text;
  if (empty) return;
  if (nameLen_ <= kMaxName && isVoid(name_, nameLen_)) {
    emitPending("/", 1);
    return;
  }
  if (tooDeep_ > 0 || nameLen_ > kMaxName || depth_ == UINT8_MAX || namesUsed_ + nameLen_ + 1u > sizeof(names_)) {
    ++tooDeep_;
    return;
  }
  memcpy(names_ + namesUsed_, name_, nameLen_);
  namesUsed_ = static_cast<uint16_t>(namesUsed_ + nameLen_);
  names_[namesUsed_++] = static_cast<char>(nameLen_);
  closeTo_ = ++depth_;
}

void EntityFilter::closeOne() {
  const auto len = static_cast<uint8_t>(names_[namesUsed_ - 1]);
  namesUsed_ = static_cast<uint16_t>(namesUsed_ - 1 - len);
  --depth_;
  emitPending("</", 2);
  emitPending(names_ + namesUsed_, len);
  emitPending(">", 1);
}

void EntityFilter::endTagEnds() {
  tag_ = Tag::Text;
  if (tooDeep_ > 0) {
    --tooDeep_;
    emitPending("</", 2);
    emitPending(name_, nameLen_);
    emitPending(">", 1);
    return;
  }
  uint16_t at = namesUsed_;
  for (uint8_t d = depth_; d > 0; --d) {
    const auto len = static_cast<uint8_t>(names_[at - 1]);
    at = static_cast<uint16_t>(at - 1 - len);
    if (len == nameLen_ && memcmp(names_ + at, name_, len) == 0) {
      closeTo_ = static_cast<uint8_t>(d - 1);
      return;
    }
  }
}

bool EntityFilter::tagByte(char c, bool* again) {
  switch (tag_) {
    case Tag::Text:
      if (c != '<') return true;
      tag_ = Tag::Open;
      return false;
    case Tag::Open:
      nameLen_ = 0;
      if (c == '/') {
        tag_ = Tag::EndName;
        return false;
      }
      if (c == '!' || c == '?') {
        tag_ = c == '!' ? Tag::Bang : Tag::Instruction;
        last_[0] = last_[1] = 0;
      } else if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == ':' || (c & 0x80) != 0) {
        tag_ = Tag::StartName;
      } else {
        tag_ = Tag::Text;
        emitPending("&lt;", 4);
        *again = true;
        return false;
      }
      emitPending("<", 1);
      *again = tag_ == Tag::StartName;
      if (!*again) emitPending(&c, 1);
      return false;
    case Tag::StartName:
      if (!isSpace(c) && c != '/' && c != '>') {
        if (nameLen_ < kMaxName) name_[nameLen_] = c;
        if (nameLen_ <= kMaxName) ++nameLen_;
        return true;
      }
      tag_ = Tag::InTag;
      last_[0] = 0;
      [[fallthrough]];
    case Tag::InTag:
      if (c == '>') {
        startTagEnds(last_[0] == '/');
        if (pendingLen_ == 0) return true;
        emitPending(">", 1);
        return false;
      }
      if (c == '"' || c == '\'') {
        quote_ = c;
        tag_ = Tag::Quote;
      }
      last_[0] = c;
      return true;
    case Tag::Quote:
      if (c == quote_) tag_ = Tag::InTag;
      return true;
    case Tag::EndName:
      if (c == '>') {
        endTagEnds();
      } else if (nameLen_ == kMaxName) {
        tag_ = Tag::EndLong;
        emitPending("</", 2);
        emitPending(name_, nameLen_);
        *again = true;
      } else if (!isSpace(c)) {
        name_[nameLen_++] = c;
      }
      return false;
    case Tag::EndLong:
      if (c == '>') {
        tag_ = Tag::Text;
        if (tooDeep_ > 0) --tooDeep_;
      }
      return true;
    case Tag::Bang:
      brackets_ = 0;
      if (c == '[') {
        tag_ = Tag::CData;
      } else if (c == '-') {
        tag_ = Tag::Comment;
      } else {
        tag_ = Tag::DocType;
      }
      last_[0] = last_[1] = 0;
      return true;
    case Tag::Comment:
    case Tag::CData: {
      const char mark = tag_ == Tag::Comment ? '-' : ']';
      if (c == '>' && last_[0] == mark && last_[1] == mark) tag_ = Tag::Text;
      last_[0] = last_[1];
      last_[1] = c;
      return true;
    }
    case Tag::DocType:
      if (c == '[') ++brackets_;
      if (c == ']' && brackets_ > 0) --brackets_;
      if (c == '>' && brackets_ == 0) tag_ = Tag::Text;
      return true;
    case Tag::Instruction:
      if (c == '>' && last_[1] == '?') tag_ = Tag::Text;
      last_[1] = c;
      return true;
  }
  return true;
}

int32_t EntityFilter::read(ZipEntryReader& reader, char* dst, uint32_t cap) {
  uint32_t produced = 0;
  for (;;) {
    // Drain expanded output first.
    while (pendingPos_ < pendingLen_ && produced < cap) {
      dst[produced++] = pending_[pendingPos_++];
    }
    if (pendingPos_ >= pendingLen_) pendingPos_ = pendingLen_ = 0;
    if (produced == cap) return static_cast<int32_t>(produced);
    if (depth_ > closeTo_) {
      closeOne();
      continue;
    }

    if (rawPos_ >= rawLen_) {
      if (sourceDone_) {
        if (inEntity_) {
          // Truncated entity at end of stream: repair the '&' and flush the
          // rest literally.
          emitPending("&amp;", 5);
          emitPending(entity_, entityLen_);
          entityLen_ = 0;
          inEntity_ = false;
          continue;
        }
        if (closeTo_ > 0 && tag_ == Tag::Text && tooDeep_ == 0) {  // the file ends too early
          closeTo_ = 0;
          continue;
        }
        return static_cast<int32_t>(produced);
      }
      const int32_t n = reader.read(raw_, kRawSize);
      if (n < 0) return -1;
      if (n == 0) {
        sourceDone_ = true;
        continue;
      }
      rawPos_ = 0;
      rawLen_ = static_cast<uint32_t>(n);
    }

    while (rawPos_ < rawLen_ && produced < cap && pendingLen_ == 0) {
      if (!inEntity_ && (tag_ == Tag::Text || tag_ == Tag::Quote)) {
        // Text, and the values of attributes: nearly all bytes. As one piece.
        const char stop = tag_ == Tag::Text ? '<' : quote_;
        const uint32_t most = rawLen_ - rawPos_ < cap - produced ? rawLen_ - rawPos_ : cap - produced;
        const char* from = raw_ + rawPos_;
        uint32_t n = 0;
        while (n < most && from[n] != stop && from[n] != '&') ++n;
        memcpy(dst + produced, from, n);
        produced += n;
        rawPos_ += n;
        if (n == most) continue;
      }
      const char c = raw_[rawPos_];
      if (!inEntity_) {
        if (c == '&' && tag_ != Tag::Open) {
          inEntity_ = true;
          entityLen_ = 0;
        } else if (tag_ == Tag::Text && c != '<') {
          dst[produced++] = c;
        } else {
          bool again = false;
          if (tagByte(c, &again)) dst[produced++] = c;
          if (again) continue;
          if (depth_ > closeTo_) {
            ++rawPos_;
            break;
          }
        }
        ++rawPos_;
        continue;
      }
      if (c == ';') {
        ++rawPos_;
        resolveEntity();
        break;  // drain pending
      }
      if (!isEntityChar(c) || entityLen_ >= kMaxEntity - 2) {
        // Not an entity after all (bare '&', or something too long): repair
        // the ampersand so expat survives, replay what we swallowed.
        emitPending("&amp;", 5);
        emitPending(entity_, entityLen_);
        entityLen_ = 0;
        inEntity_ = false;
        break;  // drain pending; current byte reprocessed next pass
      }
      entity_[entityLen_++] = c;
      ++rawPos_;
    }
  }
}

}  // namespace book
}  // namespace freeink
