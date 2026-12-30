// The heap of the X4 for xo-render: linked in place of the normal operator new.
// XO_HEAP=KB: so much is left for blocks under 40 KB (the lent frame buffer and the
// pictures of the test do not count). More fails: std::nothrow gives nullptr, and any
// other request stops the X4, thus the test too (exit 9).
#include <malloc/malloc.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <new>

namespace xo {
extern size_t (*hostMemoryLeft)();
}

namespace {
constexpr size_t kLarge = 40000;
size_t now = 0, peak = 0, most = SIZE_MAX;
size_t left() { return most > now ? most - now : 0; }

struct Start {
  Start() {
    const char* kb = getenv("XO_HEAP");
    if (kb == nullptr) return;
    most = now + static_cast<size_t>(atoi(kb)) * 1024;
    xo::hostMemoryLeft = left;
  }
  ~Start() {
    fprintf(stderr, "[heap] peak %zu KB\n", peak / 1024);
    most = SIZE_MAX;
  }
} start;

void* take(size_t n, bool must) {
  if (n < kLarge && most != SIZE_MAX && now + n > most) {
    if (!must) return nullptr;
    fprintf(stderr, "[heap] OUT OF MEMORY: %zu bytes, %zu left\n", n, left());
    _Exit(9);
  }
  void* p = malloc(n > 0 ? n : 1);
  if (malloc_size(p) < kLarge) now += malloc_size(p);
  if (now > peak) peak = now;
  return p;
}
}  // namespace

void* operator new(size_t n) { return take(n, true); }
void* operator new[](size_t n) { return take(n, true); }
void* operator new(size_t n, const std::nothrow_t&) noexcept { return take(n, false); }
void* operator new[](size_t n, const std::nothrow_t&) noexcept { return take(n, false); }
void operator delete(void* p) noexcept {
  if (p == nullptr) return;
  const size_t n = malloc_size(p);
  if (n < kLarge) now = now > n ? now - n : 0;
  free(p);
}
void operator delete[](void* p) noexcept { operator delete(p); }
void operator delete(void* p, size_t) noexcept { operator delete(p); }
void operator delete[](void* p, size_t) noexcept { operator delete(p); }
