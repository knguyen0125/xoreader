#include "XoCorrections.h"

#include <ArduinoJson.h>
#include <HalStorage.h>
#include <LibraryFormat.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cstring>

#include "XoBooks.h"

namespace xolib {
namespace {

constexpr const char* kNewFile = "/.crosspoint/xo/corrections.new";
constexpr uint16_t kMaxLines = 4096;
constexpr uint32_t kMaxLine = 6000;

uint32_t hashOf(const std::string& path) { return static_cast<uint32_t>(library::clixPathHash(path.data(), path.size())); }

struct Fix {
  bool set = false;
  std::string book, now;
};
struct Correction {
  std::string path;
  uint32_t size = 0;
  Fix title, author, series, number;
  bool any() const { return title.set || author.set || series.set || number.set; }
};
struct Field {
  const char* name;
  Fix Correction::*fix;
  std::string DetailsText::*text;
};
const Field kFields[] = {{"title", &Correction::title, &DetailsText::title},
                         {"author", &Correction::author, &DetailsText::author},
                         {"series", &Correction::series, &DetailsText::series},
                         {"number", &Correction::number, &DetailsText::number}};

bool parse(const std::string& line, Correction& out) {
  out = {};
  JsonDocument doc;
  if (deserializeJson(doc, line) || !doc["path"].is<const char*>()) return false;
  out.path = doc["path"].as<const char*>();
  out.size = doc["size"] | 0u;
  if (out.path.empty()) return false;
  for (const Field& f : kFields) {
    const JsonVariantConst v = doc[f.name];
    if (!v["now"].is<const char*>()) continue;
    Fix& fix = out.*f.fix;
    fix.set = true;
    fix.now = tidyText(v["now"].as<const char*>());
    fix.book = v["book"].is<const char*>() ? v["book"].as<const char*>() : "";
  }
  return true;
}

std::string lineOf(const Correction& c) {
  JsonDocument doc;
  doc["path"] = c.path;
  doc["size"] = c.size;
  for (const Field& f : kFields) {
    const Fix& fix = c.*f.fix;
    if (!fix.set) continue;
    doc[f.name]["book"] = fix.book;
    doc[f.name]["now"] = fix.now;
  }
  std::string line;
  serializeJson(doc, line);
  return line + "\n";
}

// The old file goes away when the new one is complete.
bool install(HalFile& file, const bool written) {
  if (!file.close() || !written) {
    Storage.remove(kNewFile);
    return false;
  }
  if (Storage.exists(kCorrectionsFile) && !Storage.remove(kCorrectionsFile)) return false;
  return Storage.rename(kNewFile, kCorrectionsFile);
}
void recover() {  // power went away between the two steps
  if (!Storage.exists(kCorrectionsFile) && Storage.exists(kNewFile)) Storage.rename(kNewFile, kCorrectionsFile);
}

}  // namespace

DetailsText textOf(const BookDetails& d) {
  DetailsText t{d.title, {}, d.series, d.series.empty() ? std::string() : seriesNumberText(d.number)};
  for (const auto& p : d.authors) {
    if (!t.author.empty()) t.author += " & ";
    t.author += p.name;
  }
  return t;
}

std::string shownAuthors(std::string author) {
  for (size_t i; (i = author.find(" & ")) != std::string::npos;) author.replace(i, 3, ", ");
  return author;
}

void setText(BookDetails& d, const DetailsText& text) {
  const DetailsText before = textOf(d);
  d.title = text.title;
  d.series = text.series;
  d.number = seriesNumber(text.number);
  if (text.author == before.author) return;
  std::vector<Person> people;
  for (const std::string& name : splitPeople(text.author)) {
    if (people.size() == kMaxAuthors) break;
    Person p{name, {}};
    for (const auto& old : d.authors) {
      if (old.name == name) p.sortName = old.sortName;
    }
    people.push_back(std::move(p));
  }
  d.authors = std::move(people);
}

Corrections::~Corrections() = default;

bool Corrections::load() {
  count_ = 0;
  changes_.clear();
  recover();
  if (!Storage.exists(kCorrectionsFile)) return true;
  file_ = makeUniqueNoThrow<WindowFile>();
  if (!file_ || !file_->open(kCorrectionsFile)) return false;
  // Two passes: the number of lines, then the lines.
  for (int pass = 0; pass < 2; ++pass) {
    uint32_t from = 0, n = 0;
    std::string text;
    for (uint32_t at = 0; at <= file_->size(); ++at) {
      char c = '\n';
      if (at < file_->size() && !file_->read(at, &c, 1)) return false;
      if (c != '\n') continue;
      const uint32_t length = at - from;
      if (length > 1 && n < kMaxLines) {
        if (pass == 1) {
          Line line{0, from, 0, static_cast<uint16_t>(std::min(length, kMaxLine + 1)), false};
          Correction c2;
          if (length <= kMaxLine && readLine(line, text) && parse(text, c2)) {
            line.hash = hashOf(c2.path);
            line.size = c2.size;
          } else {
            line.found = true;  // damaged: it stays in the file, and no book has it
          }
          for (uint16_t k = 0; k < count_; ++k) {  // the last line of a book counts
            if (!line.found && lines_[k].hash == line.hash) lines_[k].length = 0;
          }
          lines_[count_++] = line;
        }
        ++n;
      }
      from = at + 1;
    }
    if (pass == 0) {
      lines_ = makeUniqueNoThrow<Line[]>(n + 1);
      if (!lines_) return false;
    }
  }
  return true;
}

bool Corrections::readLine(const Line& line, std::string& out) {
  out.resize(line.length);
  return line.length > 0 && line.length <= kMaxLine && file_ && file_->read(line.at, out.data(), line.length);
}

bool Corrections::apply(const std::string& path, const uint32_t size, const bool fromFile, BookDetails& d) {
  if (count_ == 0) return false;
  const uint32_t hash = hashOf(path);
  const DetailsText book = textOf(d);
  std::string text;
  Correction c;
  Line* mine = nullptr;
  for (uint16_t i = 0; i < count_ && mine == nullptr; ++i) {
    Line& line = lines_[i];
    if (line.length > 0 && line.hash == hash && readLine(line, text) && parse(text, c) && c.path == path) mine = &line;
  }
  bool moved = false;
  for (uint16_t i = 0; i < count_ && mine == nullptr && fromFile; ++i) {
    Line& line = lines_[i];
    if (line.found || line.length == 0 || line.size != size || size == 0 || !readLine(line, text) || !parse(text, c)) continue;
    bool same = true;
    for (const Field& f : kFields) same = same && (!(c.*f.fix).set || (c.*f.fix).book == book.*f.text);
    if (!same || Storage.exists(c.path.c_str())) continue;
    mine = &line;
    moved = true;
  }
  if (mine == nullptr) return false;
  mine->found = true;

  bool changed = moved;
  DetailsText now = book;
  for (const Field& f : kFields) {
    Fix& fix = c.*f.fix;
    if (!fix.set) continue;
    if (fromFile && fix.book != book.*f.text) {
      fix.set = false;  // the file has other details now: they win
      changed = true;
    } else {
      now.*f.text = fix.now;
    }
  }
  if (changed) {
    Correction gone;
    gone.path = c.path;
    changes_ += lineOf(gone);
    c.path = path;
    c.size = size;
    if (c.any()) changes_ += lineOf(c);
  }
  if (now == book) return false;
  setText(d, now);
  return true;
}

// Copies the lines of the books that are not in `changes`, then `changes` itself.
// Lines without a field only say that a correction went away.
static bool rewrite(WindowFile* old, const std::string& changes) {
  std::vector<uint32_t> hashes;
  std::string kept;
  for (size_t from = 0; from < changes.size();) {
    const size_t to = changes.find('\n', from);
    Correction c;
    const std::string line = changes.substr(from, to - from);
    if (parse(line, c)) {
      hashes.push_back(hashOf(c.path));
      if (c.any()) kept += line + "\n";
    }
    from = to + 1;
  }
  HalFile file;
  if (!Storage.openFileForWrite("XOLIB", kNewFile, file)) return false;
  bool ok = true;
  if (old != nullptr && old->isOpen()) {
    std::string line;
    for (uint32_t at = 0; ok && at < old->size(); ++at) {
      char c = 0;
      ok = old->read(at, &c, 1);
      if (c != '\n' && line.size() <= kMaxLine) line += c;
      if (c != '\n' && at + 1 < old->size()) continue;
      Correction known;
      const bool drop = line.size() < 2 || (parse(line, known) && (!known.any() || std::find(hashes.begin(), hashes.end(), hashOf(known.path)) != hashes.end()));
      line += '\n';
      if (!drop) ok = ok && file.write(reinterpret_cast<const uint8_t*>(line.data()), line.size()) == line.size();
      line.clear();
    }
    old->close();
  }
  ok = ok && (kept.empty() || file.write(reinterpret_cast<const uint8_t*>(kept.data()), kept.size()) == kept.size());
  return install(file, ok);
}

bool Corrections::finish() {
  if (changes_.empty()) return true;
  const bool ok = rewrite(file_.get(), changes_);
  changes_.clear();
  count_ = 0;
  if (!ok) LOG_ERR("XOLIB", "corrections cannot be written");
  return ok;
}

bool Corrections::save(const std::string& path, const uint32_t size, const DetailsText& inBook, const DetailsText& now) {
  Storage.mkdir("/.crosspoint");
  Storage.mkdir(kFolder);
  recover();
  Correction c;
  c.path = path;
  c.size = size;
  for (const Field& f : kFields) {
    if (inBook.*f.text != now.*f.text) c.*f.fix = {true, inBook.*f.text, now.*f.text};
  }
  WindowFile old;
  if (Storage.exists(kCorrectionsFile) && !old.open(kCorrectionsFile)) return false;
  return rewrite(&old, lineOf(c));
}

bool Corrections::applyTo(const std::string& path, std::string& title, std::string& author) {
  recover();
  if (!Storage.exists(kCorrectionsFile)) return false;
  WindowFile file;
  if (!file.open(kCorrectionsFile)) return false;
  std::string line;
  bool changed = false;
  for (uint32_t at = 0; at < file.size(); ++at) {
    char ch = 0;
    if (!file.read(at, &ch, 1)) return changed;
    if (ch != '\n' && line.size() <= kMaxLine) line += ch;
    if (ch != '\n' && at + 1 < file.size()) continue;
    Correction c;
    if (line.find("\"path\"") != std::string::npos && parse(line, c) && c.path == path) {
      if (c.title.set && c.title.book == title) title = c.title.now, changed = true;
      if (c.author.set) author = shownAuthors(c.author.now), changed = true;
    }
    line.clear();
  }
  return changed;
}

}  // namespace xolib
