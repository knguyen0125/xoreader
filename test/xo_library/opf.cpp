// The package file of a book (lib/XoLibrary/XoBookDetails.h).
//   opf               the cases below
//   opf FILE.opf...   prints what it finds, one line for each file
#include <cstdio>
#include <fstream>
#include <random>
#include <sstream>

#include "XoBookDetails.h"

using namespace xolib;
static int cases = 0, wrong = 0;

static BookDetails read(const std::string& xml, const size_t part = 1024) {
  PackageReader r;
  for (size_t at = 0; at < xml.size(); at += part) {
    if (!r.feed(xml.data() + at, std::min(part, xml.size() - at))) break;
  }
  return r.details();
}
static std::string line(const BookDetails& d) {
  std::string s = d.title + "|" + d.language + "|" + d.series + "|" + seriesNumberText(d.number);
  for (const auto& p : d.authors) s += "|" + p.name + "=" + p.sortName;
  return s;
}
static void is(const std::string& metadata, const std::string& want, const char* what) {
  const std::string xml = "<?xml version=\"1.0\"?><package><metadata xmlns:dc=\"d\" xmlns:opf=\"o\">" + metadata + "</metadata><manifest><meta name=\"calibre:series\" content=\"No\"/></manifest></package>";
  for (const size_t part : {size_t(1), size_t(7), size_t(1024)}) {
    ++cases;
    const std::string got = line(read(xml, part));
    if (got == want) continue;
    ++wrong;
    printf("   %s (parts of %zu): %s, not %s\n", what, part, got.c_str(), want.c_str());
  }
}

int main(int argc, char** argv) {
  if (argc > 1) {
    for (int i = 1; i < argc; ++i) {
      std::ifstream f(argv[i], std::ios::binary);
      std::stringstream s;
      s << f.rdbuf();
      printf("%s\t%s\n", argv[i], line(read(s.str())).c_str());
    }
    return 0;
  }
  const std::string col = "<meta id=\"c\" property=\"belongs-to-collection\">Cycle</meta>", type = "<meta property=\"collection-type\" refines=\"#c\">series</meta>",
                    pos = "<meta property=\"group-position\" refines=\"#c\">3</meta>", calibre = "<meta name=\"calibre:series\" content=\"Tag\"/><meta name=\"calibre:series_index\" content=\"2.0\"/>";
  is("<dc:title>\n  The\n  Title </dc:title><dc:language>vi</dc:language>" + calibre, "The Title|vi|Tag|2", "Calibre");
  is(col + type + pos, "||Cycle|3", "EPUB 3");
  is(pos + type + col, "||Cycle|3", "EPUB 3 in another sequence");
  is(calibre + col + type + pos, "||Cycle|3", "both: EPUB 3 wins");
  is("<meta id=\"c\" property=\"belongs-to-collection\">List</meta><meta property=\"collection-type\" refines=\"#c\">set</meta>" + pos, "|||", "a set is no series");
  is(col + pos, "|||", "a collection without a type");
  is("<meta id=\"x\" property=\"belongs-to-collection\">List</meta><meta property=\"collection-type\" refines=\"#x\">set</meta>" + col + type, "||Cycle|", "a set, then a series without a number");
  is("<meta id=\"c\" property=\"belongs-to-collection\">Set</meta><meta property=\"collection-type\" refines=\"#c\">set</meta>" + calibre, "||Tag|2", "a set and the tag");
  is("<dc:creator opf:file-as=\"Durand, Alexandre\" opf:role=\"aut\">Alexandre Durand</dc:creator><dc:creator opf:role=\"trl\">T</dc:creator>", "||||Alexandre Durand=Durand, Alexandre", "EPUB 2 author, and a translator");
  is("<dc:creator id=\"a\">A B</dc:creator><dc:creator id=\"i\">I L</dc:creator><meta refines=\"#a\" property=\"file-as\">B, A</meta><meta refines=\"#i\" property=\"role\">ill</meta>", "||||A B=B, A", "EPUB 3 author, and an illustrator");
  is("<dc:creator opf:role=\"edt\">Editor</dc:creator>", "||||Editor=", "only an editor");
  is("<dc:creator opf:file-as=\"One, An &amp; Two, Bo\">An One &amp; Bo Two</dc:creator><dc:creator>C; D</dc:creator>", "||||An One=One, An|Bo Two=Two, Bo|C=|D=", "more people in one element");
  is("<dc:creator>Unknown</dc:creator><dc:creator>A</dc:creator><dc:creator>A</dc:creator><dc:creator> </dc:creator>", "||||A=", "nobody, and somebody twice");
  is("<dc:title>Nguye\xCC\x82\xCC\x83n</dc:title><dc:title>Second</dc:title>", "Nguyễn|||", "marks apart, and a second title");
  is("<dc:creator opf:file-as=\"One, An &amp; Two, Bo\">An One</dc:creator><dc:creator>Bo Two</dc:creator>", "||||An One=One, An|Bo Two=Two, Bo", "all sort names at the first author");
  std::string many;
  for (int i = 0; i < 40; ++i) many += "<dc:creator>P" + std::to_string(i) + "</dc:creator>";
  for (int i = 0; i < 300; ++i) many += "<meta refines=\"#w" + std::to_string(i) + "\" property=\"role\">wat</meta>";
  is(many + col + type, "||Cycle||P0=|P1=|P2=|P3=|P4=|P5=|P6=|P7=", "hundreds of contributors before the series");
  is("<dc:title>" + std::string(5000, 'x') + "</dc:title>", std::string(kMaxText, 'x') + "|||", "a very long title");

  // Damaged files: random bytes changed or missing. No crash, no endless work.
  std::mt19937 random(7);
  const std::string whole = "<package><metadata xmlns:dc=\"d\">" + col + type + pos + calibre + many + "</metadata></package>";
  for (int k = 0; k < 4000; ++k) {
    std::string x = whole.substr(0, 1 + random() % whole.size());
    for (int n = random() % 6; n > 0; --n) x[random() % x.size()] = static_cast<char>(random());
    read(x, 1 + random() % 900);
  }
  printf("   package files: %d cases, %d wrong, 4000 damaged ones\n", cases, wrong);
  return wrong > 0;
}
