// The rules for names in the Library (lib/XoLibrary/XoNames.h).
#include <cstdio>
#include <vector>

#include "XoNames.h"

using namespace xolib;
static int cases = 0, wrong = 0;
static void is(const std::string& got, const std::string& want, const char* what) {
  ++cases;
  if (got == want) return;
  ++wrong;
  printf("   %s: \"%s\", not \"%s\"\n", what, got.c_str(), want.c_str());
}
static void yes(const bool ok, const char* what) { is(ok ? "yes" : "no", "yes", what); }

int main() {
  // Shown names of authors.
  is(authorName("Alexandre Durand", "Durand, Alexandre", "en", AUTHOR_FIRST_NAME), "Alexandre Durand", "first name");
  is(authorName("Durand, Alexandre", "", "en", AUTHOR_FIRST_NAME), "Alexandre Durand", "first name of a turned name");
  is(authorName("Alexandre Durand", "", "en", AUTHOR_LAST_NAME), "Durand, Alexandre", "last name");
  is(authorName("Honoré de Balzac", "de Balzac, Honoré", "fr", AUTHOR_LAST_NAME), "de Balzac, Honoré", "last name of the book");
  is(authorName("Kurt Vonnegut Jr.", "", "en", AUTHOR_LAST_NAME), "Vonnegut, Kurt Jr", "Jr. is no last name");
  is(authorName("Nguyễn Dũng", "Dũng, Nguyễn", "vi", AUTHOR_LAST_NAME), "Nguyễn Dũng", "a Vietnamese name stays");
  is(authorName("Homer", "", "en", AUTHOR_LAST_NAME), "Homer", "one word");
  is(authorName("Nguyễn Dũng", "Nguyễn, Dũng", "vi-VN", AUTHOR_AS_IN_BOOK), "Nguyễn, Dũng", "as in the book");
  is(authorName("Homer", " ", "en", AUTHOR_AS_IN_BOOK), "Homer", "as in a book without a sort name");
  is(authorName("", "", "", AUTHOR_LAST_NAME), "", "no name");
  is(authorName("Jr.", "", "", AUTHOR_LAST_NAME), "Jr", "only a suffix");
  is(authorName(" Jr.", "", "", AUTHOR_LAST_NAME), "Jr", "only a suffix with a space");

  // Articles.
  is(articleName("The Invented Cycle", "en", ARTICLE_KEEP), "The Invented Cycle", "keep");
  is(articleName("The Invented Cycle", "en", ARTICLE_SKIP), "The Invented Cycle", "skip shows the whole name");
  is(articleName("The Invented Cycle", "en", ARTICLE_AT_END), "Invented Cycle, The", "at the end");
  is(articleName("A Tale", "en-GB", ARTICLE_AT_END), "Tale, A", "A at the end");
  is(articleName("AN Old Man", "", ARTICLE_AT_END), "Old Man, AN", "capitals");
  is(articleName("The", "en", ARTICLE_AT_END), "The", "only an article");
  is(articleName("The  ", "en", ARTICLE_AT_END), "The", "only an article and spaces");
  is(articleName("The !!!", "en", ARTICLE_AT_END), "The !!!", "nothing to sort behind it");
  is(articleName("Theory", "en", ARTICLE_AT_END), "Theory", "The is no part of a word");
  is(articleName("A Di Đà", "vi", ARTICLE_AT_END), "A Di Đà", "a Vietnamese word");
  is(articleSortKey("The Hermit", "en", ARTICLE_KEEP), "the hermit", "key with the article");
  is(articleSortKey("The Hermit", "en", ARTICLE_SKIP), "hermit", "key without it");
  is(articleSortKey("The Hermit", "en", ARTICLE_AT_END), "hermit", "key with it at the end");

  // Letters and their sequence.
  const auto letter = [](const char* s) { return static_cast<int>(letterOf(s)); };
  yes(letter("Alexandre") == 'A' && letter("élan") == 'E' && letter("Ế") == 'E' && letter("“Quoted”") == 'Q', "letters without marks");
  yes(letter("Đào") == 0x110 && letter("đào") == 0x110 && letter("Dao") == 'D' && letter("«Đ»") == 0x110, "Đ is a letter of its own");
  yes(letter("1999") == 0 && letter("...") == 0 && letter("") == 0, "digits and signs");
  yes(letter("Жизнь") != 0 && letter("水滸傳") != 0, "other scripts");
  const std::vector<const char*> row = {"1999", "Ánh", "Dzung", "Đào", "Em", "Ưu tư", "Zola"};
  for (size_t i = 0; i + 1 < row.size(); ++i) yes(sortKey(row[i]) < sortKey(row[i + 1]), row[i + 1]);

  // The same person.
  yes(personKey("Durand, Alexandre") == personKey("ALEXANDRE DURAND"), "turned and in capitals");
  yes(personKey("Herbert G. Wells") == personKey("Herbert Wells"), "initials do not count");
  yes(!personKey("J. K.").empty(), "only initials");
  yes(personKey("Nguyễn Minh Ánh") != personKey("Nguyễn Anh Nhi"), "long Vietnamese names differ");
  yes(personKey("Nguyễn Anh") == personKey("Nguyễn Ánh") && marksOf("Nguyễn Anh") != marksOf("Nguyễn Ánh"), "marks make two people");
  yes(marksOf("Lê Văn Hoà") == marksOf("Lê Văn Hòa") && marksOf("Thuỷ") == marksOf("Thủy") && marksOf("Hoà") == marksOf("Hòa"), "the place of a tone does not");
  yes(marksOf("NGUYỄN DŨNG") == marksOf("Nguyễn Dũng") && marksOf("ĐỖ PHỦ") == marksOf("Đỗ Phủ"), "nor capitals");
  yes(marksOf("Dũng, Nguyễn") == marksOf("Nguyễn Dũng"), "nor the sequence");
  yes(marksOf("Nguye\u0302\u0303n Du\u0303ng") == marksOf("Nguyễn Dũng"), "nor marks apart from the letter");

  // Numbers of a series.
  is(seriesNumberText(seriesNumber("3")), "3", "3");
  is(seriesNumberText(seriesNumber("2.0")), "2", "2.0");
  is(seriesNumberText(seriesNumber(" 7.1 ")), "7.1", "7.1");
  is(seriesNumberText(seriesNumber("0.05")), "0.05", "0.05");
  is(seriesNumberText(seriesNumber("1.999")), "1.99", "1.999");
  is(seriesNumberText(seriesNumber("-1")), "-1", "-1");
  is(seriesNumberText(seriesNumber("3 of 5")), "3", "3 of 5");
  for (const char* none : {"", "-", ".", "IV", "nan", "99999999999999999999"}) yes(seriesNumber(none) == kNoNumber, none);
  yes(seriesNumber("2") < seriesNumber("10"), "2 before 10");

  is(shortened("Nguyễn", 5), "Nguy", "a letter is not cut");
  is(shortened("Nguyễn", 7), "Nguyễ", "a letter at the limit");
  // Broken bytes: no crash, no endless work.
  for (int a = 0; a < 256; ++a) {
    for (int b = 0; b < 256; b += 5) {
      const std::string s = {static_cast<char>(a), static_cast<char>(b), 'x', static_cast<char>(a)};
      for (const std::string& t : {s, "The " + s, s + " " + s}) {
        sortKey(t), letterOf(t), personKey(t), marksOf(t), shortened(t, 3), seriesNumber(t);
        for (int m = 0; m < 3; ++m) authorName(t, s, "en", AuthorSort(m)), articleName(t, "en", ArticleSort(m));
      }
    }
  }
  printf("   names: %d cases, %d wrong\n", cases, wrong);
  return wrong > 0;
}
