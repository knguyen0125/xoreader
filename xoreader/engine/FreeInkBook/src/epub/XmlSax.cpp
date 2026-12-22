// FreeInkBook — expat-backed streaming XML parse of ZIP entries.

#include <stdlib.h>
#include "epub/XmlSax.h"

#include <expat.h>

#include <new>

#include "text/EntityFilter.h"

namespace freeink {
namespace book {

#include <cstring>

#include <cstdint>

#include <cstddef>

namespace {

// XOReader: expat allocates from the heap, outside the arenas. Count it, so
// the X4 budget includes it (xmlHeapPeak()).
size_t gXmlHeapNow = 0;
size_t gXmlHeapPeak = 0;
// Each block has a 2-word header: [0] = size, [1] = kPoolTag for a pool
// block (else 0). The pool is a bump allocator: a free of the last block
// gives its memory back, and the pool is empty again when no block lives.
constexpr size_t kPoolTag = 0x504F4F4Cu;
uint8_t* gPool = nullptr;
size_t gPoolSize = 0;
size_t gPoolUsed = 0;
size_t gPoolLast = SIZE_MAX;  // offset of the last block's header
size_t gPoolLive = 0;
size_t gPoolPeak = 0;
constexpr size_t kHeader = sizeof(size_t) * 2;
constexpr size_t kAlign = alignof(max_align_t) > kHeader ? alignof(max_align_t) : kHeader;

size_t* poolAlloc(size_t size) {
  if (gPool == nullptr) return nullptr;
  const size_t need = (kHeader + size + kAlign - 1) / kAlign * kAlign;
  if (gPoolUsed + need > gPoolSize) return nullptr;
  size_t* p = reinterpret_cast<size_t*>(gPool + gPoolUsed);
  gPoolLast = gPoolUsed;
  gPoolUsed += need;
  if (gPoolUsed > gPoolPeak) gPoolPeak = gPoolUsed;
  ++gPoolLive;
  p[0] = size;
  p[1] = kPoolTag;
  return p;
}
bool inPool(const size_t* p) {
  return gPool != nullptr && reinterpret_cast<const uint8_t*>(p) >= gPool &&
         reinterpret_cast<const uint8_t*>(p) < gPool + gPoolSize && p[1] == kPoolTag;
}
void poolFree(size_t* p) {
  const size_t off = static_cast<size_t>(reinterpret_cast<uint8_t*>(p) - gPool);
  if (off == gPoolLast) {
    gPoolUsed = off;
    gPoolLast = SIZE_MAX;
  }
  if (--gPoolLive == 0) {
    gPoolUsed = 0;
    gPoolLast = SIZE_MAX;
  }
}

void* countingMalloc(size_t size) {
  if (size_t* q = poolAlloc(size)) return q + 2;
  size_t* p = static_cast<size_t*>(malloc(size + kHeader));
  if (p == nullptr) return nullptr;
  p[0] = size;
  p[1] = 0;
  gXmlHeapNow += size;
  if (gXmlHeapNow > gXmlHeapPeak) gXmlHeapPeak = gXmlHeapNow;
  return p + 2;
}
void countingFree(void* ptr) {
  if (ptr == nullptr) return;
  size_t* p = static_cast<size_t*>(ptr) - 2;
  if (inPool(p)) {
    poolFree(p);
    return;
  }
  gXmlHeapNow -= p[0];
  free(p);
}
void* countingRealloc(void* ptr, size_t size) {
  if (ptr == nullptr) return countingMalloc(size);
  size_t* p = static_cast<size_t*>(ptr) - 2;
  const size_t old = p[0];
  if (inPool(p)) {
    const size_t off = static_cast<size_t>(reinterpret_cast<uint8_t*>(p) - gPool);
    const size_t need = (kHeader + size + kAlign - 1) / kAlign * kAlign;
    if (off == gPoolLast && off + need <= gPoolSize) {  // the last block grows in place
      gPoolUsed = off + need;
      if (gPoolUsed > gPoolPeak) gPoolPeak = gPoolUsed;
      p[0] = size;
      return ptr;
    }
    void* q = countingMalloc(size);
    if (q == nullptr) return nullptr;
    memcpy(q, ptr, old < size ? old : size);
    countingFree(ptr);
    return q;
  }
  size_t* q = static_cast<size_t*>(realloc(p, size + kHeader));
  if (q == nullptr) return nullptr;
  q[0] = size;
  gXmlHeapNow = gXmlHeapNow - old + size;
  if (gXmlHeapNow > gXmlHeapPeak) gXmlHeapPeak = gXmlHeapNow;
  return q + 2;
}
const XML_Memory_Handling_Suite kCountingMemory = {countingMalloc, countingRealloc, countingFree};

constexpr uint32_t kParseChunk = 512;

void XMLCALL startElement(void* userData, const XML_Char* name, const XML_Char** atts) {
  static_cast<XmlHandler*>(userData)->onStartElement(name, atts);
}

void XMLCALL endElement(void* userData, const XML_Char* name) {
  static_cast<XmlHandler*>(userData)->onEndElement(name);
}

void XMLCALL characterData(void* userData, const XML_Char* text, int len) {
  static_cast<XmlHandler*>(userData)->onText(text, len);
}

}  // namespace

void XmlSax::setPool(void* mem, size_t size) {
  // Only between parsers: blocks still in the old pool would be lost.
  gPool = static_cast<uint8_t*>(mem);
  gPoolSize = mem != nullptr ? size : 0;
  gPoolUsed = 0;
  gPoolLast = SIZE_MAX;
  gPoolLive = 0;
  gPoolPeak = 0;
}
size_t XmlSax::poolPeak() { return gPoolPeak; }
size_t XmlSax::heapNow() { return gXmlHeapNow; }
size_t XmlSax::heapPeak() { return gXmlHeapPeak; }
void XmlSax::resetHeapPeak() { gXmlHeapPeak = gXmlHeapNow; }

BookStatus XmlSaxSession::open(BookSource& source, const ZipEntry& entry, Arena& scratch,
                               XmlHandler& handler, bool filterHtmlEntities) {
  close();
  handler_ = &handler;
  bytesConsumed_ = 0;
  finished_ = false;

  BookStatus status = reader_.open(source, entry, scratch);
  if (status != BookStatus::Ok) return status;

  buf_ = static_cast<char*>(scratch.alloc(kParseChunk, 1));
  filter_ = nullptr;
  if (filterHtmlEntities) {
    filter_ = static_cast<EntityFilter*>(scratch.alloc(sizeof(EntityFilter), alignof(EntityFilter)));
    if (filter_ != nullptr) {
      filter_ = new (filter_) EntityFilter();
      filter_->reset();
    }
  }
  if (buf_ == nullptr || (filterHtmlEntities && filter_ == nullptr)) {
    return BookStatus::OutOfMemory;
  }

  XML_Parser parser = XML_ParserCreate_MM(nullptr, &kCountingMemory, nullptr);
  if (parser == nullptr) return BookStatus::OutOfMemory;
  XML_SetUserData(parser, &handler);
  XML_SetElementHandler(parser, startElement, endElement);
  XML_SetCharacterDataHandler(parser, characterData);
  XO_SetLenient(parser, filterHtmlEntities);  // chapters: HTML habits of some books
  parser_ = parser;
  return BookStatus::Ok;
}

BookStatus XmlSaxSession::feedChunk(bool* atEnd) {
  if (atEnd != nullptr) *atEnd = finished_;
  if (parser_ == nullptr || finished_) return BookStatus::Unsupported;

  const int32_t n = filter_ != nullptr ? filter_->read(reader_, buf_, kParseChunk)
                                       : reader_.read(buf_, kParseChunk);
  if (n < 0) return BookStatus::IoError;
  if (XML_Parse(static_cast<XML_Parser>(parser_), buf_, n, n == 0) == XML_STATUS_ERROR) {
    return BookStatus::ParseError;
  }
  bytesConsumed_ += static_cast<uint64_t>(n);
  if (n == 0) {
    finished_ = true;
    if (atEnd != nullptr) *atEnd = true;
  }
  return BookStatus::Ok;
}

void XmlSaxSession::close() {
  if (parser_ != nullptr) {
    XML_ParserFree(static_cast<XML_Parser>(parser_));
    parser_ = nullptr;
  }
  // buf_/filter_ are arena allocations — reclaimed by the arena owner.
  buf_ = nullptr;
  filter_ = nullptr;
  handler_ = nullptr;
  finished_ = false;
}

BookStatus XmlSax::parseEntry(BookSource& source, const ZipEntry& entry, Arena& scratch,
                              XmlHandler& handler, bool filterHtmlEntities) {
  // One-shot = the session pumped to completion; a single code path keeps
  // stepped and blocking parses behaviorally identical.
  const size_t marked = scratch.mark();
  XmlSaxSession session;
  BookStatus status = session.open(source, entry, scratch, handler, filterHtmlEntities);
  if (status == BookStatus::Ok) {
    bool atEnd = false;
    while (!atEnd && !handler.stopParse) {
      status = session.feedChunk(&atEnd);
      if (status != BookStatus::Ok) break;
    }
  }
  session.close();
  scratch.release(marked);
  return status;
}

}  // namespace book
}  // namespace freeink
