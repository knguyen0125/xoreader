#pragma once

// Names of authors, series and titles in the Library: how they sort, how they
// show, and when two spellings are the same person. Pure functions over UTF-8.

#include <cstdint>
#include <string>
#include <string_view>

namespace xolib {

// The settings of the Library. The first value of each is the default.
enum AuthorSort : uint8_t { AUTHOR_FIRST_NAME = 0, AUTHOR_LAST_NAME, AUTHOR_AS_IN_BOOK, AUTHOR_SORT_COUNT };
// "The", "A" and "An" at the start of a series or a title.
enum ArticleSort : uint8_t { ARTICLE_KEEP = 0, ARTICLE_SKIP, ARTICLE_AT_END, ARTICLE_SORT_COUNT };

// "Alexandre Durand" or "Durand, Alexandre". `sortName`: the one of the book, or
// empty. `language`: of the book. Vietnamese, Chinese, Japanese and Korean names
// have the family name first already, so they do not change.
std::string authorName(std::string_view name, std::string_view sortName, std::string_view language, AuthorSort sort);

// The name without a first "The", "A" or "An"; the name itself when it has none,
// has no other word, or is Vietnamese (there "A" is a word).
std::string_view withoutArticle(std::string_view name, std::string_view language);
std::string articleName(std::string_view name, std::string_view language, ArticleSort sort);

// Bytes that sort as the shown name must. Names that start with Đ come after all with D.
std::string sortKey(std::string_view shownName);
std::string articleSortKey(std::string_view name, std::string_view language, ArticleSort sort);
// The group of a shown name: an uppercase letter, Đ for itself, or 0 for all other signs.
uint32_t letterOf(std::string_view shownName);

// Equal for spellings that can be the same person: "Durand, Alexandre",
// "Alexandre Durand" and "ALEXANDRE DURAND". Marks do not count, see marksOf().
std::string personKey(std::string_view name);
// The letters with their marks, for names with an equal personKey: "Nguyễn Anh" and
// "Nguyễn Ánh" are two people. "Lê Văn Hoà" and "Lê Văn Hòe" are one.
std::string marksOf(std::string_view name);
bool hasMarks(std::string_view name);
// Equal for the books of one series, and for the books of one person: the groups of the Library.
std::string seriesGroupKey(std::string_view series, std::string_view language);
std::string personGroupKey(std::string_view name);

// Hundredths, so that 7.1 is exact. kNoNumber when the text has none.
constexpr int32_t kNoNumber = INT32_MIN;
int32_t seriesNumber(std::string_view text);
std::string seriesNumberText(int32_t number);

// At most `bytes`, never in the middle of a letter.
std::string shortened(std::string_view text, size_t bytes);

}  // namespace xolib
