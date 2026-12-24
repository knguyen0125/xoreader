#pragma once

// What the Library knows about a book: from the package file (OPF) of an EPUB.

#include <cstdint>
#include <string>
#include <vector>

#include "XoNames.h"

struct XML_ParserStruct;

namespace xolib {

constexpr size_t kMaxText = 250;  // bytes of one title or name
constexpr size_t kMaxAuthors = 8;

struct Person {
  std::string name;
  std::string sortName;  // of the book ("Durand, Alexandre"), or empty
  bool operator==(const Person&) const = default;
};

struct BookDetails {
  std::string title;
  std::vector<Person> authors;
  std::string series;
  int32_t number = kNoNumber;  // in the series, in hundredths
  std::string language;
  bool operator==(const BookDetails&) const = default;
};

// "A & B" and "A; B" are two people. White space becomes tidy.
std::vector<std::string> splitPeople(const std::string& text);
std::string tidyText(const std::string& text);

// Reads the <metadata> of a package file, in parts of any size. The series of
// EPUB 3 (belongs-to-collection with the type "series") wins over the tag of
// Calibre, as in Calibre itself. A collection of another type is no series.
class PackageReader {
 public:
  PackageReader();
  ~PackageReader();
  PackageReader(const PackageReader&) = delete;
  PackageReader& operator=(const PackageReader&) = delete;

  // False: it needs no more bytes (the end of <metadata>, or a fault).
  bool feed(const char* bytes, size_t count);
  // What was read until now. The title is the first one.
  BookDetails details() const;

 private:
  struct Creator {
    std::string id, name, sortName, role;
  };
  struct Collection {
    std::string id, name;
  };
  struct Refinement {  // <meta refines="#id" property="...">
    std::string id, property, value;
  };
  static void onStart(void* user, const char* name, const char** atts);
  static void onEnd(void* user, const char* name);
  static void onText(void* user, const char* text, int length);
  void start(const char* name, const char** atts);
  void end(const char* name);
  const std::string* refined(const std::string& id, const char* property) const;

  enum class Text : uint8_t { None, Title, Language, Creator, Meta };
  XML_ParserStruct* parser_ = nullptr;
  bool inMetadata_ = false, done_ = false;
  Text reading_ = Text::None;
  std::string text_;
  Creator creator_;
  std::string metaId_, metaRefines_, metaProperty_;
  std::string title_, language_, calibreSeries_, calibreNumber_;
  std::vector<Creator> creators_;
  std::vector<Collection> collections_;
  std::vector<Refinement> refinements_;
};

}  // namespace xolib
