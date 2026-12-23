// XOReader: the hyphenation patterns in the firmware, by language.
// Licenses: hyph/LICENSES.md. Czech is missing: its patterns are under the GPL.

#include <string.h>

#include "hyph/da.h"
#include "hyph/de.h"
#include "hyph/en_gb.h"
#include "hyph/en_us.h"
#include "hyph/es.h"
#include "hyph/fi.h"
#include "hyph/fr.h"
#include "hyph/it.h"
#include "hyph/nb.h"
#include "hyph/nl.h"
#include "hyph/pl.h"
#include "hyph/pt.h"
#include "hyph/ru.h"
#include "hyph/sv.h"
#include "hyph/uk.h"
#include "text/Hyphenator.h"

namespace freeink {
namespace book {

namespace {

struct Language {
  char tags[5][4];  // ISO 639: two letters, then the codes of three letters
  const uint8_t* data;
  uint32_t len;
};
#define XO_HYPH(name) hyph::name, sizeof(hyph::name)
constexpr Language kLanguages[] = {
    {{"en", "eng"}, XO_HYPH(en_us)},       {{"de", "deu", "ger"}, XO_HYPH(de)}, {{"fr", "fra", "fre"}, XO_HYPH(fr)},
    {{"es", "spa"}, XO_HYPH(es)},          {{"it", "ita"}, XO_HYPH(it)},        {{"pt", "por"}, XO_HYPH(pt)},
    {{"nl", "nld", "dut"}, XO_HYPH(nl)},   {{"sv", "swe"}, XO_HYPH(sv)},        {{"da", "dan"}, XO_HYPH(da)},
    {{"nb", "no", "nn", "nob", "nor"}, XO_HYPH(nb)}, {{"fi", "fin"}, XO_HYPH(fi)}, {{"pl", "pol"}, XO_HYPH(pl)},
    {{"ru", "rus"}, XO_HYPH(ru)},          {{"uk", "ukr"}, XO_HYPH(uk)},
};

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; }

// The part before the first "-" or "_", in small letters.
void primaryOf(const char* tag, char (&out)[4]) {
  int n = 0;
  while (*tag == ' ') ++tag;
  for (; n < 3 && lower(tag[n]) >= 'a' && lower(tag[n]) <= 'z'; ++n) out[n] = lower(tag[n]);
  if (lower(tag[n]) >= 'a' && lower(tag[n]) <= 'z') n = 0;  // no code: longer
  out[n] = '\0';
}

const Language* find(const char* tag) {
  char primary[4];
  primaryOf(tag, primary);
  if (primary[0] == '\0') return nullptr;
  for (const Language& l : kLanguages) {
    for (const auto& t : l.tags) {
      if (strcmp(t, primary) == 0) return &l;
    }
  }
  return nullptr;
}

}  // namespace

const uint8_t* hyphenationFor(const char* language, uint32_t* len) {
  const Language* l = language != nullptr ? find(language) : nullptr;
  if (l == nullptr) return nullptr;
  if (l == kLanguages) {  // British words break in other places
    const char* region = strpbrk(language, "-_");
    if (region != nullptr && lower(region[1]) == 'g' && lower(region[2]) == 'b') {
      *len = sizeof(hyph::en_gb);
      return hyph::en_gb;
    }
  }
  *len = l->len;
  return l->data;
}

bool sameLanguage(const char* a, const char* b) {
  char x[4], y[4];
  primaryOf(a, x);
  primaryOf(b, y);
  if (strcmp(x, y) == 0) return true;
  const Language* l = find(a);
  return l != nullptr && l == find(b);
}

}  // namespace book
}  // namespace freeink
