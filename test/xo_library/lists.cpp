// The files of the Library (lib/XoLibrary): books.bin, corrections.jsonl and
// lists.bin, with random libraries, limits, damaged files and a card that fails.
// The lists are compared with a second, simple way to sort.
#include <cstdio>
#include <map>
#include <random>

#include <LibraryText.h>

#include "HalStorage.h"
#include "XoBooks.h"
#include "XoCorrections.h"
#include "XoLists.h"

using namespace xolib;
static int faults = 0;
static void fault(const std::string& what) {
  if (++faults <= 12) printf("   %s\n", what.c_str());
}

struct TestBook {
  BookSource source;
  BookDetails details;
  bool readable = true;
};
static std::vector<TestBook> books;
static unsigned parsed = 0;

static bool buildAll(Corrections* corrections = nullptr, BooksBuild* result = nullptr) {
  BooksBuild b;
  b.count = static_cast<uint16_t>(books.size());
  b.source = [](const uint16_t i, BookSource& s) { return s = books[i].source, true; };
  b.readDetails = [](const std::string& path, BookDetails& d) {
    ++parsed;
    for (const auto& x : books) {
      if (x.source.path == path) return d = x.details, x.readable;
    }
    return false;
  };
  b.corrections = corrections;
  const bool ok = buildBooks(b);
  if (result != nullptr) *result = b;
  return ok;
}

// What the lists must say, from the details of the books in memory.
struct Want {
  struct G {
    std::string name;
    uint32_t letter;
    std::vector<uint16_t> rows;
  };
  std::vector<G> groups;
};
static std::vector<BookDetails> shown() {
  std::vector<BookDetails> out;
  BooksFile f;
  BookEntry e;
  if (!f.open()) return out;
  for (uint16_t i = 0; i < f.count(); ++i) {
    if (!f.read(i, e)) fault("a book cannot be read");
    out.push_back(e.shown);
  }
  return out;
}
static std::string titleKeyOf(const BookDetails& d, const ListSettings& s) { return articleSortKey(d.title, d.language, ArticleSort(s.titleSort)); }

static void checkLists(const ListSettings& s, const char* when) {
  const std::vector<BookDetails> all = shown();
  BooksFile f;
  if (!f.open() || !Lists::build(s)) return fault(std::string(when) + ": no lists");
  Lists lists;
  if (!lists.open(s, f.stamp())) return fault(std::string(when) + ": the lists do not open");
  ListSettings other = s;
  other.titleSort = (s.titleSort + 1) % 3;
  Lists wrong;
  if (wrong.open(other, f.stamp()) || wrong.open(s, f.stamp() + 1)) fault("lists of other settings or books open");
  if (!lists.open(s, f.stamp())) return fault("they do not open again");

  // Each book is in the groups of its authors and of its series, and in no other.
  for (const List l : {List::Authors, List::Series}) {
    std::map<uint16_t, int> seen;
    uint16_t row = 0;
    std::string before;
    std::vector<uint32_t> letters;
    std::map<std::string, std::string> nameOf;  // identity of a group -> its name
    for (uint16_t g = 0; g < lists.groupCount(l); ++g) {
      Lists::Group group;
      if (!lists.group(l, g, group)) return fault("a group cannot be read");
      if (group.first != row || group.count == 0) fault("the rows of the groups have gaps");
      row = static_cast<uint16_t>(group.first + group.count);
      // The book whose spelling the group shows.
      const BookDetails* speller = nullptr;
      for (uint16_t r = group.first; l == List::Series && r < row && speller == nullptr; ++r) {
        const uint16_t b = lists.rowBook(l, r);
        if (b < all.size() && articleName(all[b].series, all[b].language, ArticleSort(s.seriesSort)) == group.name) speller = &all[b];
      }
      if (l == List::Series && speller == nullptr) return fault("a series has a name that no book has: " + group.name);
      std::string key = group.letter == kNoAuthor ? "\xFF\xFF\xFF" : l == List::Series ? articleSortKey(speller->series, speller->language, ArticleSort(s.seriesSort)) : sortKey(group.name);
      if (key.size() > 120) key.resize(120);
      if (key < before) fault(std::string(when) + ": \"" + group.name + "\" comes too late");
      before = key;
      if (letters.empty() || letters.back() != group.letter) letters.push_back(group.letter);
      std::string bookBefore;
      for (uint16_t r = group.first; r < row; ++r) {
        const uint16_t b = lists.rowBook(l, r);
        if (b >= all.size()) return fault("a row has no book");
        const BookDetails& d = all[b];
        ++seen[b];
        // Its own name or another spelling of it.
        bool mine = false;
        if (l == List::Series) {
          mine = library::fold(withoutArticle(d.series, d.language)) == library::fold(withoutArticle(speller->series, speller->language));
        } else {
          // One person that all books of the group have.
          if (group.letter == kNoAuthor) mine = d.authors.empty();
          for (const auto& p : all[lists.rowBook(l, group.first)].authors) {
            for (const auto& q : d.authors) mine = mine || personKey(p.name) == personKey(q.name);
          }
        }
        if (!mine) fault(std::string(when) + ": \"" + d.title + "\" is no book of \"" + group.name + "\"");
        // The sequence of the books of a group.
        std::string sort;
        char number[16];
        snprintf(number, sizeof(number), "%012lld", d.number == kNoNumber ? 999999999999LL : 500000000000LL + d.number);
        if (l == List::Series) sort = std::string(number) + titleKeyOf(d, s);
        else sort = (d.series.empty() ? "2" : "1" + articleSortKey(d.series, d.language, ArticleSort(s.seriesSort)) + "\x01" + number) + titleKeyOf(d, s);
        if (sort < bookBefore && sort.size() < 60) fault(std::string(when) + ": the books of \"" + group.name + "\" have a wrong sequence");
        bookBefore = sort;
      }
    }
    if (row != lists.rowCount(l)) fault("rows without a group");
    uint32_t want = 0;
    for (size_t b = 0; b < all.size(); ++b) {
      const size_t n = l == List::Series ? !all[b].series.empty() : std::max<size_t>(1, all[b].authors.size());
      want += static_cast<uint32_t>(n);
      if (static_cast<size_t>(seen[static_cast<uint16_t>(b)]) != n && all.size() < 1000) fault(std::string(when) + ": \"" + all[b].title + "\" shows " + std::to_string(seen[static_cast<uint16_t>(b)]) + " times");
    }
    if (all.size() < 1000 && want != row) fault("a wrong number of rows");
    // The letters.
    uint16_t at = 0;
    if (lists.letterCount(l) != letters.size() && letters.size() < 1000) fault("a wrong number of letters");
    for (uint16_t i = 0; i < lists.letterCount(l); ++i) {
      Lists::Letter letter;
      if (!lists.letter(l, i, letter) || letter.first != at) return fault("the letters have gaps");
      at = static_cast<uint16_t>(at + letter.count);
    }
    if (at != lists.groupCount(l)) fault("groups without a letter");
  }
  // All titles once, in their sequence.
  std::vector<bool> seen(all.size());
  std::string before;
  for (uint16_t r = 0; r < lists.rowCount(List::Titles); ++r) {
    const uint16_t b = lists.rowBook(List::Titles, r);
    if (b >= all.size() || seen[b]) return fault("a title is there twice");
    seen[b] = true;
    std::string key = titleKeyOf(all[b], s);
    if (key.size() > 240) key.resize(240);
    if (key < before) fault(std::string(when) + ": title \"" + all[b].title + "\" comes too late");
    before = key;
  }
  if (lists.rowCount(List::Titles) != all.size()) fault("titles are missing");
  uint16_t at = 0;
  for (uint16_t i = 0; i < lists.letterCount(List::Titles); ++i) {
    Lists::Letter letter;
    if (!lists.letter(List::Titles, i, letter) || letter.first != at) return fault("the letters of the titles have gaps");
    at = static_cast<uint16_t>(at + letter.count);
  }
  if (at != all.size() || lists.failed()) fault("titles without a letter");
}

static void add(const std::string& title, std::vector<Person> authors, const std::string& series = "", const char* number = "", const char* language = "en") {
  TestBook b;
  b.source = {"/b" + std::to_string(books.size()) + ".epub", 1000 + static_cast<uint32_t>(books.size()), 77, "file " + std::to_string(books.size()), ""};
  b.details = {title, std::move(authors), series, seriesNumber(number), language};
  fake::add(b.source.path, "x");
  books.push_back(b);
}

static std::string outline(const ListSettings& s, const List l) {
  std::string out;
  const auto all = shown();
  BooksFile f;
  Lists lists;
  if (!f.open() || !Lists::build(s) || !lists.open(s, f.stamp())) return "no lists";
  for (uint16_t i = 0; i < lists.letterCount(l); ++i) {
    Lists::Letter x;
    lists.letter(l, i, x);
    std::string name;
    if (x.letter == 0x110) name = "Đ";
    else if (x.letter == kNoAuthor) name = "?";
    else name = x.letter == 0 ? "#" : x.letter < 0x80 ? std::string(1, static_cast<char>(x.letter)) : "x";
    out += "[" + name + "]";
    for (uint16_t g = x.first; g < x.first + x.count; ++g) {
      if (l == List::Titles) {
        out += " " + articleName(all[lists.rowBook(l, g)].title, "en", ArticleSort(s.titleSort)) + ";";
        continue;
      }
      Lists::Group group;
      lists.group(l, g, group);
      out += " " + group.name + ":";
      for (uint16_t r = group.first; r < group.first + group.count; ++r) out += " " + all[lists.rowBook(l, r)].title + (r + 1 < group.first + group.count ? "," : ";");
    }
    out += " ";
  }
  return out;
}
static void is(const std::string& got, const std::string& want, const char* what) {
  if (got != want) fault(std::string(what) + ":\n     " + got + "\n     not " + want);
}

int main(int argc, char** argv) {
  if (argc > 2) {  // package files of real books: how much work are they?
    fake::reset();
    for (int i = 1; i < argc; ++i) {
      std::string xml;
      if (FILE* f = fopen(argv[i], "rb")) {
        char part[4096];
        for (size_t n; (n = fread(part, 1, sizeof(part), f)) > 0;) xml.append(part, n);
        fclose(f);
      }
      PackageReader reader;
      reader.feed(xml.data(), xml.size());
      const BookDetails d = reader.details();
      add(d.title, d.authors, d.series, seriesNumberText(d.number).c_str(), d.language.c_str());
    }
    buildAll();
    printf("books.bin: %zu bytes\n", fake::files.at(kBooksFile)->bytes.size());
    for (uint8_t mode = 0; mode < 3; ++mode) {
      fake::resetIoCounters();
      Lists::build({mode, mode, mode});
      printf("lists %u: %u reads, %zu bytes\n", mode, fake::reads, fake::files.at(kListsFile)->bytes.size());
    }
    checkLists({}, "real books");
    printf("%s\n\n%s\n", outline({}, List::Series).c_str(), outline({}, List::Authors).c_str());
    return faults;
  }
  const unsigned seeds = argc > 1 ? static_cast<unsigned>(atoi(argv[1])) : 60;
  // 1. A small library that a person can check.
  fake::reset();
  const Person durand{"Alexandre Durand", "Durand, Alexandre"}, du{"Nguyễn Dũng", ""}, le{"Lê Văn Hoà", ""};
  add("Brindlet", {{"Christopher Pennyman", "Pennyman, Christopher"}}, "The Invented Cycle", "3");
  add("Elderleaf", {{"Christopher Pennyman", ""}}, "Invented Cycle", "1");
  add("Mulberry", {{"Pennyman, Christopher", ""}}, "The Invented Cycle", "10");
  add("Farwater", {{"Christopher Pennyman", ""}});
  add("The Black Teapot", {durand});
  add("Truyện Kể", {du, le}, "", "", "vi");
  add("Đoạn đường", {{"Nguyen Dung", ""}}, "", "", "vi");
  add("Đi", {{"Nguyễn Anh", ""}}, "", "", "vi");
  add("Một", {{"Nguyễn Ánh", ""}}, "", "", "vi");
  add("1999", {}, "", "");
  if (!buildAll()) fault("the small library cannot be built");
  is(outline({}, List::Authors), "[A] Alexandre Durand: The Black Teapot; [C] Christopher Pennyman: Elderleaf, Brindlet, Mulberry, Farwater; [L] Lê Văn Hoà: Truyện Kể; [N] Nguyễn Anh: Đi; Nguyễn Ánh: Một; Nguyễn Dũng: Đoạn đường, Truyện Kể; [?] : 1999; ", "authors");
  is(outline({AUTHOR_LAST_NAME, 0, 0}, List::Authors), "[D] Durand, Alexandre: The Black Teapot; [L] Lê Văn Hoà: Truyện Kể; [N] Nguyễn Anh: Đi; Nguyễn Ánh: Một; Nguyễn Dũng: Đoạn đường, Truyện Kể; [P] Pennyman, Christopher: Elderleaf, Brindlet, Mulberry, Farwater; [?] : 1999; ", "authors by last name");
  is(outline({}, List::Series), "[T] The Invented Cycle: Elderleaf, Brindlet, Mulberry; ", "series");
  is(outline({0, ARTICLE_SKIP, 0}, List::Series), "[I] The Invented Cycle: Elderleaf, Brindlet, Mulberry; ", "series without the article");
  is(outline({0, ARTICLE_AT_END, 0}, List::Series), "[I] Invented Cycle, The: Elderleaf, Brindlet, Mulberry; ", "series with it at the end");
  is(outline({}, List::Titles), "[#] 1999; [B] Brindlet; [Đ] Đi; Đoạn đường; [E] Elderleaf; [F] Farwater; [M] Một; Mulberry; [T] The Black Teapot; Truyện Kể; ", "titles");
  is(outline({0, 0, ARTICLE_AT_END}, List::Titles), "[#] 1999; [B] Black Teapot, The; Brindlet; [Đ] Đi; Đoạn đường; [E] Elderleaf; [F] Farwater; [M] Một; Mulberry; [T] Truyện Kể; ", "titles with the article at the end");

  // 2. The second build reads no book again, and one that changed.
  parsed = 0;
  buildAll();
  if (parsed != 0) fault("books are read again: " + std::to_string(parsed));
  books[3].source.time = 78;
  books[3].details.title = "Far Noise";
  BooksBuild result;
  buildAll(nullptr, &result);
  if (parsed != 1 || result.reused != 9 || shown()[3].title != "Far Noise") fault("a changed book is not read");
  books[4].readable = false, books[4].source.time = 79;
  buildAll();
  if (shown()[4].title != "file 4") fault("a book that cannot be read has no file name");
  books[4].readable = true;
  parsed = 0;
  buildAll();
  if (parsed != 1 || shown()[4].title != "The Black Teapot") fault("a book that could not be read is not tried again");

  // Two people with one sort key, and books in turn: two groups, not four.
  {
    const auto kept = books;
    books.clear();
    add("A", {{"Nguyễn Anh", ""}}, "", "", "vi"), add("B", {{"Nguyễn Ánh", ""}}, "", "", "vi");
    add("C", {{"Nguyễn Anh", ""}}, "", "", "vi"), add("D", {{"Nguyễn Ánh", ""}}, "", "", "vi"), add("E", {{"Nguyen Anh", ""}}, "", "", "vi");
    for (auto& b : books) b.source.time = 500;
    buildAll();
    is(outline({}, List::Authors), "[N] Nguyễn Anh: A, C, E; Nguyễn Ánh: B, D; ", "people that differ only in their marks");
    books = kept;
    buildAll();
  }

  // 3. Corrections.
  const auto textOfBook = [&](const int i) { return textOf(books[static_cast<size_t>(i)].details); };
  DetailsText t = textOfBook(9);
  t.author = "Gerald Oakley & \"A\" {B}\\", t.series = "Loose\nLines", t.number = "2.5";
  if (!Corrections::save(books[9].source.path, books[9].source.size, textOfBook(9), t)) fault("a correction cannot be saved");
  t = textOfBook(0), t.title = "Brindlet!";
  Corrections::save(books[0].source.path, books[0].source.size, textOfBook(0), t);
  const auto corrected = [&](BooksBuild* r = nullptr) {
    Corrections c;
    if (!c.load() || !buildAll(&c, r) || !c.finish()) fault("the build with corrections fails");
    return shown();
  };
  auto now = corrected();
  if (now[9].authors.size() != 2 || now[9].authors[1].name != "\"A\" {B}\\" || now[9].series != "Loose Lines" || seriesNumberText(now[9].number) != "2.5" || now[0].title != "Brindlet!") fault("a correction does not show");
  parsed = 0;
  now = corrected();
  if (parsed != 0 || now[0].title != "Brindlet!") fault("a correction is lost in the second build");
  checkLists({}, "with corrections");
  std::string title = "Brindlet", author = "x";
  if (!Corrections::applyTo(books[0].source.path, title, author) || title != "Brindlet!" || author != "x") fault("no correction for one book");
  // The file moves: the correction moves with it.
  fake::files.erase(books[0].source.path);
  books[0].source.path = "/new/b0.epub";
  fake::add(books[0].source.path, "x");
  now = corrected();
  if (now[0].title != "Brindlet!") fault("a correction does not move with its book");
  now = corrected();
  if (now[0].title != "Brindlet!") fault("a moved correction is not saved");
  title = "Brindlet";
  if (!Corrections::applyTo("/new/b0.epub", title, author)) fault("no correction at the new place");
  // The book comes again with other details: they win, field by field.
  t = textOfBook(9), t.title = "Nineteen Ninety-Nine", t.author = "Oakley";
  Corrections::save(books[9].source.path, books[9].source.size, textOfBook(9), t);
  books[9].details.authors = {{"Gerald Oakley", ""}};
  books[9].source.time = 90;
  now = corrected();
  if (now[9].title != "Nineteen Ninety-Nine" || now[9].authors.size() != 1 || now[9].authors[0].name != "Gerald Oakley") fault("new details of the file do not win");
  // Back to the details of the book.
  Corrections::save(books[9].source.path, books[9].source.size, textOfBook(9), textOfBook(9));
  Corrections::save(books[0].source.path, books[0].source.size, textOfBook(0), textOfBook(0));
  now = corrected();
  if (now[9].title != "1999" || now[0].title != "Brindlet" || !fake::files.at(kCorrectionsFile)->bytes.empty()) fault("a correction cannot be taken back");
  // A person edits the file: damaged lines stay, the others work.
  const std::string byHand = "\n{\"path\":\"/new/b0.epub\",\"title\":{\"now\":\"X\"}\n// a note\n{\"path\":\"/b1.epub\",\"size\":1001,\"title\":{\"book\":\"Elderleaf\",\"now\":\"Elderleaf 1\"}}\r\n{\"path\":\"/b2.epub\"}\n[]\n{\"path\":7}\n" + std::string(9000, 'z') +
                             "\n{\"path\":\"/b1.epub\",\"size\":1001,\"title\":{\"book\":\"Elderleaf\",\"now\":\"Elderleaf 2\"}}";
  fake::add(kCorrectionsFile, byHand);
  now = corrected();
  if (now[1].title != "Elderleaf 2" || now[0].title != "Brindlet") fault("a file with damaged lines does not work: " + now[1].title);
  t = textOfBook(5), t.title = "Kể";
  Corrections::save(books[5].source.path, books[5].source.size, textOfBook(5), t);
  now = corrected();
  if (now[1].title != "Elderleaf 2" || now[5].title != "Kể") fault("a new line harms the others");
  const auto& kept = fake::files.at(kCorrectionsFile)->bytes;
  if (std::string(kept.begin(), kept.end()).find("// a note") == std::string::npos) fault("the note of a person is gone");

  // 4. Random libraries: many equal names, long ones, all scripts, nonsense.
  const std::vector<std::string> pool = {"The ", "A ", "An ", "Đ", "đ", "Nguyễn ", "Nguyen ", "Ánh", "Anh", "von ", "J. ", "Smith", "Smith, John", "John Smith", "水滸傳", "Жизнь ", "\xFF\xFE", "\"", "'", "  ", "1999", "zzz", "Ünal ", "O’Brien ", "Jr.", "&", "the the ", "\n", "E\u0302\u0301"};
  std::mt19937 random(3);
  const auto below = [&](const uint32_t n) { return static_cast<uint32_t>(random() % n); };
  const auto word = [&] {
    std::string s;
    for (uint32_t n = 1 + below(4); n > 0; --n) s += pool[below(static_cast<uint32_t>(pool.size()))];
    if (below(40) == 0) s += std::string(300, 'x') + std::to_string(below(3)) + "vi";
    return s;
  };
  const auto randomBook = [&] {
    std::vector<Person> people;
    for (uint32_t n = below(4); n > 0; --n) {
      const std::string name = tidyText(word());
      if (!library::fold(name).empty()) people.push_back({name, below(3) == 0 ? tidyText(word()) : ""});
    }
    add(tidyText(word()), people, below(2) == 0 ? tidyText(word()) : "", below(3) == 0 ? "" : std::to_string(below(12)).c_str(), below(4) == 0 ? "vi" : "en");
  };
  for (unsigned seed = 0; seed < seeds; ++seed) {
    fake::reset();
    books.clear();
    for (uint32_t n = below(3) == 0 ? below(4) : below(300); n > 0; --n) randomBook();
    if (!buildAll()) fault("a random library cannot be built");
    checkLists({static_cast<uint8_t>(below(3)), static_cast<uint8_t>(below(3)), static_cast<uint8_t>(below(3))}, ("random " + std::to_string(seed)).c_str());
    // The card or the memory fails at some moment: the old file or a new one, never a mix.
    const auto before = shown();
    for (int k = 0; k < 12; ++k) {
      if (!books.empty()) books[below(static_cast<uint32_t>(books.size()))].source.time += 1;
      int* const at[] = {&fake::failRead, &fake::failWrite, &fake::failRename, &fake::failAlloc, &fake::shortWrite};
      *at[below(5)] = static_cast<int>(below(k < 6 ? 6 : 60));
      const bool built = buildAll();
      const bool listed = Lists::build({});
      fake::failRead = fake::failWrite = fake::failRename = fake::failAlloc = fake::shortWrite = -1;
      BooksFile f;
      Lists lists;
      if (f.open() && !(shown() == before)) fault("other books after a fault of the card");
      if (!f.isOpen() && built) fault("a build that worked has no file");
      if (f.isOpen() && lists.open({}, f.stamp()) && listed) checkLists({}, "after a fault");
      if (!buildAll()) fault("no build after a fault");
    }
    // Damaged files: open or read says no. No crash.
    for (const char* path : {kBooksFile, kListsFile}) {
      Lists::build({});
      if (!fake::files.count(path)) continue;
      const auto whole = fake::files.at(path)->bytes;
      for (int k = 0; k < 20 && !whole.empty(); ++k) {
        auto& bytes = fake::files.at(path)->bytes;
        bytes = whole;
        if (below(2) == 0) bytes.resize(below(static_cast<uint32_t>(whole.size())));
        else for (uint32_t n = 1 + below(5); n > 0; --n) bytes[below(static_cast<uint32_t>(bytes.size()))] = static_cast<uint8_t>(random());
        BooksFile f;
        BookEntry e;
        const bool open = f.open();
        for (uint16_t i = 0; open && i < f.count(); ++i) f.read(i, e);
        Lists lists;
        if (lists.open({}, f.stamp())) {
          for (const List l : {List::Authors, List::Series, List::Titles}) {
            Lists::Group g;
            Lists::Letter x;
            for (uint16_t i = 0; i < lists.groupCount(l); ++i) lists.group(l, i, g);
            for (uint16_t i = 0; i < lists.letterCount(l); ++i) lists.letter(l, i, x);
            for (uint16_t i = 0; i < lists.rowCount(l); ++i) lists.rowBook(l, i);
          }
        }
        Lists::build({});
      }
      buildAll();
      Lists::build({});
    }
  }

  // 5. Power goes away between two steps of an exchange.
  fake::reset();
  books.clear();
  for (int i = 0; i < 20; ++i) randomBook();
  buildAll();
  fake::files["/.crosspoint/xo/books.new"] = fake::files.at(kBooksFile);
  fake::files.erase(kBooksFile);
  parsed = 0;
  buildAll();
  if (parsed != 0) fault("a complete new file is not used");
  Corrections::save(books[1].source.path, 5, {}, {"T", "", "", ""});
  fake::files["/.crosspoint/xo/corrections.new"] = fake::files.at(kCorrectionsFile);
  fake::files.erase(kCorrectionsFile);
  title = "", author = "";
  if (!Corrections::applyTo(books[1].source.path, title, author) || title != "T") fault("corrections are lost with the power");

  // 6. The largest library, and one where all books are equal.
  for (const int kind : {0, 1}) {
    fake::reset();
    books.clear();
    for (int i = 0; i < kMaxBooks; ++i) {
      if (kind == 0) randomBook();
      else add("The Same Title of a Book That Is Long Enough to Need More Than One Part", {{"One Author", ""}, {"Another Author", ""}}, "The Same Series", "1");
    }
    fake::resetIoCounters();
    if (!buildAll()) fault("4,096 books cannot be built");
    if (!Lists::build({})) fault("4,096 books have no lists");
    printf("   4,096 %s books: %u reads of the card\n", kind == 0 ? "random" : "equal", fake::reads);
    checkLists({}, "4,096 books");
  }
  printf("   lists: %u random libraries, %d faults\n", seeds, faults);
  return faults > 0;
}
