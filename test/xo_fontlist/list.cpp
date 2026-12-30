// The list of the font families (lib/EpdFont/XoFontList.h): what goes in comes out,
// and a damaged file gives no list.
#include <cstdio>
#include <cstdlib>
#include <random>

#include "XoFontList.h"

using xo::FontList;
#define CHECK(x) \
  if (!(x)) return printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #x), 1

static uint32_t printOf(const std::vector<std::pair<std::string, int64_t>>& names) {
  FontList::Print p;
  p.root(0), p.root(1);
  for (const auto& [name, bytes] : names) p.entry(name.c_str(), bytes < 0, bytes < 0 ? 0 : static_cast<uint32_t>(bytes));
  return p.value();
}

int main(int argc, char** argv) {
  const int rounds = argc > 1 ? atoi(argv[1]) : 20000;
  // Each change of the names gives another number.
  const auto base = printOf({{"Bitter", -1}, {"Lora", -1}, {"Inter.ttf", 1000}});
  CHECK(base == printOf({{"Bitter", -1}, {"Lora", -1}, {"Inter.ttf", 1000}}));
  CHECK(base != printOf({{"Bitter", -1}, {"Inter.ttf", 1000}}));
  CHECK(base != printOf({{"Bitter", -1}, {"Lora", -1}, {"Inter.ttf", 1001}}));
  CHECK(base != printOf({{"Bitter", -1}, {"Lora", 0}, {"Inter.ttf", 1000}}));
  CHECK(base != printOf({{"BitterL", -1}, {"ora", -1}, {"Inter.ttf", 1000}}));
  CHECK(base != printOf({{"Bitter", -1}, {"Lora", -1}, {"Inter.ttf", 1000}, {"New", -1}}));

  std::mt19937 rnd(7);
  const auto upTo = [&](uint32_t n) { return static_cast<uint32_t>(rnd() % n); };
  int damaged = 0;
  for (int round = 0; round < rounds; ++round) {
    std::vector<FontList::Family> in(round == 0 ? 0 : round == 1 ? 128 : upTo(90)), out;
    for (auto& f : in) {
      f.name.resize(round == 1 ? 127 : 1 + upTo(40));
      for (char& c : f.name) c = static_cast<char>(1 + upTo(255));
      f.root = upTo(2), f.loose = upTo(2);
    }
    const uint32_t print = rnd();
    std::string bytes = FontList::write(in, print);
    CHECK(!bytes.empty());
    CHECK(FontList::read(bytes, print, &out) && out.size() == in.size());
    for (size_t i = 0; i < in.size(); ++i) CHECK(in[i].name == out[i].name && in[i].root == out[i].root && in[i].loose == out[i].loose);
    CHECK(!FontList::read(bytes, print + 1, &out) && out.empty());
    // Damage: other bytes, a cut end, more bytes.
    const std::string good = bytes;
    switch (upTo(3)) {
      case 0: for (uint32_t n = 1 + upTo(4); n > 0; --n) bytes[upTo(static_cast<uint32_t>(bytes.size()))] = static_cast<char>(rnd()); break;
      case 1: bytes.resize(upTo(static_cast<uint32_t>(bytes.size()))); break;
      default: bytes += std::string(1 + upTo(300), static_cast<char>(rnd())); break;
    }
    if (bytes == good) continue;
    ++damaged;
    CHECK(!FontList::read(bytes, print, &out) && out.empty());
  }
  // Limits: one more family, a longer name, no name.
  std::vector<FontList::Family> many(129);
  for (auto& f : many) f.name = "a";
  CHECK(FontList::write(many, 1).empty());
  CHECK(FontList::write({{std::string(128, 'a'), 0, false}}, 1).empty());
  CHECK(FontList::write({{"", 0, false}}, 1).empty());
  std::vector<FontList::Family> out;
  CHECK(!FontList::read("", 0, &out));
  CHECK(!FontList::read(std::string(30000, 'x'), 0, &out));
  printf("   font list: %d lists, %d damaged files refused\n", rounds, damaged);
  return 0;
}
