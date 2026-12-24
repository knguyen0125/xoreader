#include "XoLists.h"

#include <Arduino.h>
#include <BufferedFile.h>
#include <LibraryText.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cstring>

namespace xolib {
namespace {

constexpr char kMagic[4] = {'X', 'O', 'L', '1'};
constexpr uint16_t kVersion = 1;
constexpr const char* kNewFile = "/.crosspoint/xo/lists.new";
constexpr uint32_t kMaxPairs = 6000;  // a book and one of its authors
constexpr uint32_t kMaxKey = 264;  // more than a name can have
constexpr uint8_t kNobody = 0xFF;
constexpr uint16_t kSame = 0x8000;
constexpr size_t kMaxSpellings = 16;
constexpr uint32_t kMaxLetters = 1024;  // Chinese names can have as many first letters

struct GroupRecord {
  uint32_t nameAt, letter;
  uint16_t first, count;
};
static_assert(sizeof(GroupRecord) == 12 && sizeof(Lists::Letter) == 8);

uint32_t sumOf(const void* p, const size_t n) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < n; ++i) h = (h ^ static_cast<const uint8_t*>(p)[i]) * 16777619u;
  return h;
}

// Numbers in a key: no byte is 0, because 0 ends a key.
void putNumber(std::string& key, const uint32_t v, const int bytes) {
  for (int i = bytes - 1; i >= 0; --i) key += static_cast<char>(0x80 | ((v >> (7 * i)) & 0x7F));
}

}  // namespace

struct ListsBuilder {
  // 14 bytes for each pair: with 4,096 books, 57 KB in one piece.
  struct Item {
    char window[12];
    uint16_t pair;  // kSame: equal to the one before
  };
  struct Pair {
    uint16_t book;
    uint8_t who;      // the author of the book, or kNobody
    uint8_t spare;
    uint16_t canon;   // the pair whose spelling the group shows
  };

  BooksFile books;
  ListSettings settings;
  std::unique_ptr<Item[]> items;
  std::unique_ptr<Pair[]> pairs;
  uint32_t count = 0;
  bool failed = false;
  uint32_t work = 0;

  // The last two books: a key needs the book, and the one with the spelling.
  BookEntry cache[2];
  int cached[2] = {-1, -1};
  int older = 0;
  const BookDetails& book(const uint16_t b) {
    for (int i = 0; i < 2; ++i) {
      if (cached[i] == b) {
        older = 1 - i;
        return cache[i].shown;
      }
    }
    const int i = older;
    older = 1 - i;
    cached[i] = b;
    if (!books.read(b, cache[i])) {
      failed = true;
      cache[i] = {};
    }
    if ((++work & 31u) == 0) delay(1);
    return cache[i].shown;
  }

  // Sorts by keys of any length with 12 bytes of each in memory: pairs that are
  // equal there are sorted again by their next 12 bytes.
  template <typename Key>
  void sort(Item* first, const uint32_t n, const uint32_t depth, const Key& keyOf) {
    std::string key;
    for (uint32_t i = 0; i < n && !failed; ++i) {
      key.clear();
      keyOf(static_cast<uint16_t>(first[i].pair & ~kSame), key);
      if (key.size() > kMaxKey) key.resize(kMaxKey);
      memset(first[i].window, 0, sizeof(first[i].window));
      if (key.size() > depth) memcpy(first[i].window, key.data() + depth, std::min<size_t>(sizeof(first[i].window), key.size() - depth));
      first[i].pair = static_cast<uint16_t>(first[i].pair & ~kSame);
    }
    if (failed) return;
    std::sort(first, first + n, [](const Item& a, const Item& b) {
      const int c = memcmp(a.window, b.window, sizeof(a.window));
      return c != 0 ? c < 0 : a.pair < b.pair;
    });
    for (uint32_t i = 0; i < n;) {
      uint32_t to = i + 1;
      while (to < n && memcmp(first[i].window, first[to].window, sizeof(first[i].window)) == 0) ++to;
      if (to - i > 1) {
        if (first[i].window[sizeof(first[i].window) - 1] == 0 || depth + sizeof(first[i].window) >= kMaxKey) {
          for (uint32_t k = i + 1; k < to; ++k) first[k].pair |= kSame;
        } else {
          sort(first + i, to - i, depth + sizeof(first[i].window), keyOf);
        }
      }
      i = to;
    }
  }

  const std::string& authorOf(const Pair& p, const std::string** sortName = nullptr) {
    static const std::string none;
    const auto& people = book(p.book).authors;
    if (p.who >= people.size()) return none;
    if (sortName != nullptr) *sortName = &people[p.who].sortName;
    return people[p.who].name;
  }

  std::string groupName(const List kind, const Pair& canon) {
    if (kind == List::Series) {
      const BookDetails& d = book(canon.book);
      return articleName(d.series, d.language, static_cast<ArticleSort>(settings.seriesSort));
    }
    const std::string none;
    const std::string* sortName = &none;
    const std::string& name = authorOf(canon, &sortName);
    return authorName(name, *sortName, book(canon.book).language, static_cast<AuthorSort>(settings.authorSort));
  }
  uint32_t groupLetter(const List kind, const Pair& canon, const std::string& name) {
    if (kind == List::Authors) return canon.who == kNobody ? kNoAuthor : letterOf(name);
    if (settings.seriesSort != ARTICLE_SKIP) return letterOf(name);
    return letterOf(withoutArticle(name, book(canon.book).language));
  }

  std::string titleKey(const BookDetails& d) { return articleSortKey(d.title, d.language, static_cast<ArticleSort>(settings.titleSort)); }
  static void numberKey(std::string& key, const int32_t number) {
    if (number == kNoNumber) key += '\xFF';
    else putNumber(key, static_cast<uint32_t>(number) ^ 0x80000000u, 5);
  }

  // Which spelling a group of equal names shows: the most frequent one, then the
  // shortest. Names with other marks are other people ("Nguyễn Anh", "Nguyễn Ánh"),
  // but a name without marks belongs to the most frequent one with marks.
  void choose(const List kind, const uint32_t from, const uint32_t to) {
    struct Spelling {
      std::string text, marks;
      uint16_t count, pair;
    };
    if (to - from == 1) {
      const uint16_t p = items[from].pair & ~kSame;
      pairs[p].canon = p;
      return;
    }
    const auto textOf = [&](const Pair& p) -> std::string {
      return kind == List::Series ? tidyText(book(p.book).series) : library::cleanPersonName(authorOf(p));
    };
    std::vector<Spelling> found;
    for (uint32_t i = from; i < to && !failed; ++i) {
      const uint16_t p = items[i].pair & ~kSame;
      const std::string text = textOf(pairs[p]);
      auto s = std::find_if(found.begin(), found.end(), [&](const Spelling& x) { return x.text == text; });
      if (s != found.end()) ++s->count;
      else if (found.size() < kMaxSpellings) found.push_back({text, kind == List::Authors && hasMarks(text) ? marksOf(text) : std::string(), 1, p});
    }
    const auto better = [](const Spelling& a, const Spelling& b) {
      if (a.count != b.count) return a.count > b.count;
      if (a.text.size() != b.text.size()) return a.text.size() < b.text.size();
      return a.text < b.text;
    };
    std::sort(found.begin(), found.end(), better);
    const Spelling* marked = nullptr;
    for (const auto& s : found) {
      if (marked == nullptr && !s.marks.empty()) marked = &s;
    }
    const auto shownBy = [&](const Spelling& s) -> const Spelling& {
      const std::string& marks = s.marks.empty() && marked != nullptr ? marked->marks : s.marks;
      for (const auto& x : found) {
        if (x.marks == marks) return x;  // the best one: they are sorted
      }
      return s;
    };
    for (uint32_t i = from; i < to && !failed; ++i) {
      const uint16_t p = items[i].pair & ~kSame;
      const std::string text = textOf(pairs[p]);
      const auto s = std::find_if(found.begin(), found.end(), [&](const Spelling& x) { return x.text == text; });
      pairs[p].canon = shownBy(s != found.end() ? *s : found.front()).pair;
    }
  }

  bool collect(const List kind) {
    const uint16_t n = books.count();
    count = 0;
    if (kind == List::Titles) {
      for (uint16_t b = 0; b < n; ++b) items[count] = {{}, b}, pairs[count++] = {b, 0, 0, b};
      return true;
    }
    uint32_t extra = kMaxPairs - n;
    for (uint16_t b = 0; b < n && !failed; ++b) {
      const BookDetails& d = book(b);
      if (kind == List::Series) {
        if (!d.series.empty()) pairs[count++] = {b, 0, 0, 0};
        continue;
      }
      if (d.authors.empty()) pairs[count++] = {b, kNobody, 0, 0};
      for (size_t a = 0; a < d.authors.size(); ++a) {
        if (a > 0 && extra == 0) break;
        if (a > 0) --extra;
        pairs[count++] = {b, static_cast<uint8_t>(a), 0, 0};
      }
    }
    for (uint32_t i = 0; i < count; ++i) items[i] = {{}, static_cast<uint16_t>(i)};
    return !failed;
  }

  // Sorted rows of a tab, with the groups in `canon`.
  bool order(const List kind) {
    if (!collect(kind)) return false;
    if (kind == List::Titles) {
      sort(items.get(), count, 0, [&](const uint16_t p, std::string& key) { key = titleKey(book(pairs[p].book)); });
      return !failed;
    }
    sort(items.get(), count, 0, [&](const uint16_t p, std::string& key) {
      if (kind == List::Series) {
        const BookDetails& d = book(pairs[p].book);
        key = library::fold(withoutArticle(d.series, d.language));
        if (key.empty()) key = "\x02" + d.series;
      } else if (pairs[p].who == kNobody) {
        key = "\x01";
      } else {
        key = personKey(authorOf(pairs[p]));
        if (key.empty()) key = "\x02" + authorOf(pairs[p]);
      }
    });
    for (uint32_t i = 0; i < count && !failed;) {
      uint32_t to = i + 1;
      while (to < count && (items[to].pair & kSame) != 0) ++to;
      choose(kind, i, to);
      i = to;
    }
    if (failed) return false;
    // One sort for the groups and for the books in each group.
    sort(items.get(), count, 0, [&](const uint16_t p, std::string& key) {
      const Pair& canon = pairs[pairs[p].canon];
      if (canon.who == kNobody) {
        key = "\xFF\xFF\xFF";
      } else if (kind == List::Series) {
        const BookDetails& d = book(canon.book);
        key = articleSortKey(d.series, d.language, static_cast<ArticleSort>(settings.seriesSort));
      } else {
        key = sortKey(groupName(kind, canon));
      }
      if (key.size() > 120) key.resize(120);
      key += '\x01';
      putNumber(key, pairs[p].canon, 3);
      const BookDetails& d = book(pairs[p].book);
      if (kind == List::Series) {
        numberKey(key, d.number);
      } else if (!d.series.empty()) {
        std::string series = articleSortKey(d.series, d.language, static_cast<ArticleSort>(settings.seriesSort));
        if (series.size() > 60) series.resize(60);
        key += '\x02' + series + '\x01';
        numberKey(key, d.number);
      } else {
        key += '\x03';
      }
      key += titleKey(d);
    });
    return !failed;
  }

  bool write(const List kind, serialization::BufferedFileWriter& out, Lists::Part& part) {
    const auto pad = [&] {
      static constexpr char kZero[4] = {};
      out.write(kZero, (4 - out.position() % 4) % 4);
    };
    const auto canonOf = [&](const uint32_t i) { return pairs[items[i].pair & ~kSame].canon; };
    const auto groupEnd = [&](uint32_t i) {
      const uint16_t canon = canonOf(i);
      while (++i < count && canonOf(i) == canon) {
      }
      return i;
    };
    std::unique_ptr<Lists::Letter[]> letters = makeUniqueNoThrow<Lists::Letter[]>(kMaxLetters);
    if (!letters) return false;
    uint32_t letterCount = 0;
    const auto addLetter = [&](const uint32_t letter, const uint16_t at) {
      if (letterCount > 0 && letters[letterCount - 1].letter == letter) {
        ++letters[letterCount - 1].count;
      } else if (letterCount == kMaxLetters) {  // the rest is one group
        letters[letterCount - 1].letter = 0;
        ++letters[letterCount - 1].count;
      } else {
        letters[letterCount++] = {letter, at, 1};
      }
    };

    part = {};
    part.rows = static_cast<uint16_t>(count);
    if (kind == List::Titles) {
      for (uint32_t i = 0; i < count && !failed; ++i) {
        const BookDetails& d = book(pairs[items[i].pair & ~kSame].book);
        const bool keep = settings.titleSort == ARTICLE_KEEP;
        addLetter(letterOf(keep ? std::string_view(d.title) : withoutArticle(d.title, d.language)), static_cast<uint16_t>(i));
      }
    } else {
      uint32_t groups = 0;
      for (uint32_t i = 0; i < count; i = groupEnd(i)) ++groups;
      part.groups = static_cast<uint16_t>(groups);
      part.groupsAt = static_cast<uint32_t>(out.position());
      uint32_t nameAt = part.groupsAt + groups * sizeof(GroupRecord);
      uint16_t g = 0;
      for (uint32_t i = 0; i < count && !failed; ++g) {
        const uint32_t to = groupEnd(i);
        const Pair& canon = pairs[canonOf(i)];
        const std::string name = shortened(groupName(kind, canon), 255);
        const GroupRecord record{nameAt, groupLetter(kind, canon, name), static_cast<uint16_t>(i), static_cast<uint16_t>(to - i)};
        out.write(&record, sizeof(record));
        nameAt += 1 + static_cast<uint32_t>(name.size());
        addLetter(record.letter, g);
        i = to;
      }
      for (uint32_t i = 0; i < count && !failed; i = groupEnd(i)) {
        const std::string name = shortened(groupName(kind, pairs[canonOf(i)]), 255);
        const auto length = static_cast<uint8_t>(name.size());
        out.write(&length, 1);
        out.write(name.data(), length);
      }
      if (out.position() != nameAt) return false;
      pad();
    }
    part.lettersAt = static_cast<uint32_t>(out.position());
    part.letters = static_cast<uint16_t>(letterCount);
    if (letterCount > 0) out.write(letters.get(), letterCount * sizeof(Lists::Letter));
    part.rowsAt = static_cast<uint32_t>(out.position());
    for (uint32_t i = 0; i < count; ++i) {
      const uint16_t b = pairs[items[i].pair & ~kSame].book;
      out.write(&b, 2);
    }
    pad();
    return !failed;
  }

  bool build() {
    const uint32_t most = std::min(kMaxPairs, books.count() * static_cast<uint32_t>(kMaxAuthors) + 1);
    // As many pairs as there are, or fewer: extra authors go first when memory is short.
    uint32_t total = 0;
    for (uint16_t b = 0; b < books.count() && !failed; ++b) total += std::max<size_t>(1, book(b).authors.size());
    total = std::min(most, total + 1);
    items = makeUniqueNoThrow<Item[]>(total);
    pairs = makeUniqueNoThrow<Pair[]>(total);
    if (failed || !items || !pairs) {
      LOG_ERR("XOLIB", "no memory for the lists: %u rows", static_cast<unsigned>(total));
      return false;
    }
    books.keepMore(40 * 1024);
    Storage.remove(kNewFile);
    HalFile file;
    if (!Storage.openFileForWrite("XOLIB", kNewFile, file)) return false;
    Lists::Header h{};
    memcpy(h.magic, kMagic, 4);
    h.version = kVersion;
    h.settings[0] = settings.authorSort, h.settings[1] = settings.seriesSort, h.settings[2] = settings.titleSort;
    h.books = books.count();
    h.stamp = books.stamp();
    bool ok = true;
    {
      serialization::BufferedFileWriter out(file, 2048);
      out.write(&h, sizeof(h));
      for (const List kind : {List::Authors, List::Series, List::Titles}) {
        ok = ok && order(kind) && write(kind, out, h.parts[static_cast<int>(kind)]);
      }
      h.fileSize = static_cast<uint32_t>(out.position());
      ok = out.flush() && ok;
    }
    h.sum = sumOf(&h, offsetof(Lists::Header, sum));
    ok = ok && file.seekSet(0) && file.write(reinterpret_cast<const uint8_t*>(&h), sizeof(h)) == sizeof(h);
    ok = file.close() && ok;
    if (ok) ok = Storage.rename(kNewFile, kListsFile);
    if (!ok) Storage.remove(kNewFile);
    return ok;
  }
};

bool Lists::build(const ListSettings& settings) {
  Storage.remove(kListsFile);
  auto builder = makeUniqueNoThrow<ListsBuilder>();
  if (!builder || !builder->books.open()) return false;
  builder->settings = settings;
  return builder->build();
}

bool Lists::open(const ListSettings& settings, const uint32_t booksStamp) {
  failed_ = false;
  bool ok = file_.open(kListsFile) && file_.read(0, &head_, sizeof(head_)) && memcmp(head_.magic, kMagic, 4) == 0 &&
            head_.version == kVersion && head_.sum == sumOf(&head_, offsetof(Header, sum)) && head_.fileSize == file_.size() &&
            head_.stamp == booksStamp && head_.settings[0] == settings.authorSort && head_.settings[1] == settings.seriesSort &&
            head_.settings[2] == settings.titleSort;
  if (!ok) {
    file_.close();
    head_ = {};
  }
  return ok;
}

bool Lists::letter(const List l, const uint16_t i, Letter& out) {
  return i < part(l).letters && read(part(l).lettersAt + i * sizeof(Letter), &out, sizeof(Letter));
}

bool Lists::group(const List l, const uint16_t i, Group& out) {
  GroupRecord record{};
  uint8_t length = 0;
  if (i >= part(l).groups || !read(part(l).groupsAt + i * sizeof(GroupRecord), &record, sizeof(record)) || !read(record.nameAt, &length, 1)) return false;
  out.letter = record.letter, out.first = record.first, out.count = record.count;
  out.name.resize(length);
  return length == 0 || read(record.nameAt + 1, out.name.data(), length);
}

uint16_t Lists::rowBook(const List l, const uint16_t row) {
  uint16_t b = kMaxBooks;
  return row < part(l).rows && read(part(l).rowsAt + row * 2u, &b, 2) ? b : kMaxBooks;
}

}  // namespace xolib
