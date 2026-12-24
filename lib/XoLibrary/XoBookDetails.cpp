#include "XoBookDetails.h"

#include <LibraryText.h>
#include <Utf8.h>
#include <expat.h>

#include <cstring>

namespace xolib {
namespace {

constexpr size_t kMaxCreators = 12, kMaxCollections = 16, kMaxRefinements = 48;

const char* localName(const char* name) {
  const char* colon = strrchr(name, ':');
  return colon != nullptr ? colon + 1 : name;
}

const char* attribute(const char** atts, const char* name) {
  for (int i = 0; atts[i] != nullptr; i += 2) {
    if (strcmp(localName(atts[i]), name) == 0) return atts[i + 1];
  }
  return "";
}

}  // namespace

// White space as in HTML: line ends and indents of the file are one space.
std::string tidyText(const std::string& text) {
  std::string out;
  for (const char c : text) {
    const bool space = c == ' ' || c == '\t' || c == '\n' || c == '\r';
    if (space && (out.empty() || out.back() == ' ')) continue;
    out += space ? ' ' : c;
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  // Marks apart from their letters have no place in the fonts of the menus.
  return shortened(utf8ComposeNfc(out), kMaxText);
}

// "A & B" and "A; B" are two people in one element.
std::vector<std::string> splitPeople(const std::string& text) {
  std::vector<std::string> out;
  size_t from = 0;
  while (from <= text.size()) {
    size_t to = text.size(), next = text.size() + 1;
    for (const char* mark : {" & ", ";"}) {
      const size_t at = text.find(mark, from);
      if (at != std::string::npos && at < to) to = at, next = at + strlen(mark);
    }
    std::string one = tidyText(text.substr(from, to - from));
    if (!one.empty()) out.push_back(std::move(one));
    from = next;
  }
  return out;
}

PackageReader::PackageReader() : parser_(XML_ParserCreate(nullptr)) {
  if (parser_ == nullptr) {
    done_ = true;
    return;
  }
  XML_SetUserData(parser_, this);
  XML_SetElementHandler(parser_, onStart, onEnd);
  XML_SetCharacterDataHandler(parser_, onText);
}

PackageReader::~PackageReader() {
  if (parser_ != nullptr) XML_ParserFree(parser_);
}

bool PackageReader::feed(const char* bytes, const size_t count) {
  if (done_) return false;
  if (XML_Parse(parser_, bytes, static_cast<int>(count), 0) == XML_STATUS_ERROR) done_ = true;
  return !done_;
}

void PackageReader::onStart(void* user, const char* name, const char** atts) { static_cast<PackageReader*>(user)->start(name, atts); }
void PackageReader::onEnd(void* user, const char* name) { static_cast<PackageReader*>(user)->end(name); }
void PackageReader::onText(void* user, const char* text, const int length) {
  auto* self = static_cast<PackageReader*>(user);
  if (self->reading_ != Text::None && self->text_.size() < 2 * kMaxText) self->text_.append(text, static_cast<size_t>(length));
}

void PackageReader::start(const char* fullName, const char** atts) {
  const char* name = localName(fullName);
  if (done_) return;
  if (strcmp(name, "metadata") == 0) {
    inMetadata_ = true;
    return;
  }
  if (!inMetadata_) return;
  const auto read = [&](const Text what) {
    reading_ = what;
    text_.clear();
  };
  if (strcmp(name, "title") == 0 && title_.empty()) {
    read(Text::Title);
  } else if (strcmp(name, "language") == 0 && language_.empty()) {
    read(Text::Language);
  } else if (strcmp(name, "creator") == 0 && creators_.size() < kMaxCreators) {
    creator_ = {shortened(attribute(atts, "id"), kMaxText), {}, tidyText(attribute(atts, "file-as")), attribute(atts, "role")};
    read(Text::Creator);
  } else if (strcmp(name, "meta") == 0) {
    const char* key = attribute(atts, "name");
    if (strcmp(key, "calibre:series") == 0 && calibreSeries_.empty()) calibreSeries_ = tidyText(attribute(atts, "content"));
    if (strcmp(key, "calibre:series_index") == 0 && calibreNumber_.empty()) calibreNumber_ = tidyText(attribute(atts, "content"));
    metaProperty_ = attribute(atts, "property");
    for (const char* wanted : {"belongs-to-collection", "collection-type", "group-position", "role", "file-as"}) {
      if (metaProperty_ != wanted) continue;
      metaId_ = shortened(attribute(atts, "id"), kMaxText);
      const char* refines = attribute(atts, "refines");
      metaRefines_ = shortened(refines[0] == '#' ? refines + 1 : refines, kMaxText);
      read(Text::Meta);
    }
  }
}

void PackageReader::end(const char* fullName) {
  const char* name = localName(fullName);
  if (done_) return;
  if (strcmp(name, "metadata") == 0) {
    done_ = true;
    XML_StopParser(parser_, XML_FALSE);
    return;
  }
  const Text what = reading_;
  reading_ = Text::None;
  switch (what) {
    case Text::Title:
      title_ = tidyText(text_);
      break;
    case Text::Language:
      language_ = shortened(tidyText(text_), 16);
      break;
    case Text::Creator:
      creator_.name = tidyText(text_);
      if (!creator_.name.empty()) creators_.push_back(std::move(creator_));
      creator_ = {};
      break;
    case Text::Meta: {
      std::string value = tidyText(text_);
      if (value.empty()) break;
      if (metaProperty_ == "belongs-to-collection") {
        // A collection inside another one has no place of its own in a list.
        if (collections_.size() < kMaxCollections) collections_.push_back({metaId_, std::move(value)});
      } else if (!metaRefines_.empty()) {
        // A book can have hundreds for its contributors: they must not fill the list.
        bool known = false;
        for (const auto& c : creators_) known = known || c.id == metaRefines_;
        for (const auto& c : collections_) known = known || c.id == metaRefines_;
        if (refinements_.size() < (known ? kMaxRefinements : kMaxRefinements / 2)) {
          refinements_.push_back({metaRefines_, metaProperty_, std::move(value)});
        }
      }
      break;
    }
    case Text::None:
      break;
  }
}

const std::string* PackageReader::refined(const std::string& id, const char* property) const {
  if (id.empty()) return nullptr;
  for (const auto& r : refinements_) {
    if (r.id == id && r.property == property) return &r.value;
  }
  return nullptr;
}

BookDetails PackageReader::details() const {
  BookDetails d;
  d.title = title_;
  d.language = language_;

  // Translators and illustrators can be creators too. Without an author, everybody counts.
  bool anyAuthor = false;
  const auto isAuthor = [&](const Creator& c) {
    const std::string* role = refined(c.id, "role");
    const std::string& r = role != nullptr ? *role : c.role;
    return r.empty() || r == "aut";
  };
  for (const auto& c : creators_) anyAuthor = anyAuthor || isAuthor(c);
  std::vector<Person> found;
  std::vector<std::string> allSorts;
  for (const auto& c : creators_) {
    if (anyAuthor && !isAuthor(c)) continue;
    const std::string* sort = refined(c.id, "file-as");
    const std::vector<std::string> names = splitPeople(c.name), sorts = splitPeople(sort != nullptr ? *sort : c.sortName);
    for (size_t i = 0; i < names.size(); ++i) found.push_back({names[i], sorts.size() == names.size() ? sorts[i] : std::string()});
    allSorts.insert(allSorts.end(), sorts.begin(), sorts.end());
  }
  // Calibre gives the first author the sort names of all: "Herbert, Brian & Anderson, Kevin J."
  if (allSorts.size() == found.size()) {
    for (size_t i = 0; i < found.size(); ++i) found[i].sortName = allSorts[i];
  }
  for (auto& p : found) {
    const std::string folded = library::fold(p.name);
    if (d.authors.size() >= kMaxAuthors || folded.empty() || folded == "unknown") continue;
    bool twice = false;
    for (const auto& other : d.authors) twice = twice || other.name == p.name;
    if (!twice) d.authors.push_back(std::move(p));
  }

  for (const auto& c : collections_) {
    const std::string* type = refined(c.id, "collection-type");
    if (type == nullptr || library::fold(*type) != "series") continue;
    d.series = c.name;
    if (const std::string* position = refined(c.id, "group-position")) d.number = seriesNumber(*position);
    break;
  }
  if (d.series.empty()) {
    d.series = calibreSeries_;
    if (!d.series.empty()) d.number = seriesNumber(calibreNumber_);
  }
  return d;
}

}  // namespace xolib
