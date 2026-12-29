// XOReader: random use of the flash store for layout tables and word lists
// (lib/EpdFont/FlashBlobCache.cpp with XO_ENGINE): blobs of one to four places,
// some in use, bit faults, and writes that stop in the middle (no power).
//   random ROUNDS
#include <FlashBlobCache.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <random>
#include <vector>

namespace {
constexpr uint32_t kSize = 0x360000;  // the partition of the X4
std::vector<uint8_t> flash(kSize, 0xFF);
int writesLeft = -1;  // then each write fails
uint32_t handles = 0, mapped = 0, faults = 0, copies = 0;
void fault(const char* what, unsigned round) {
  if (++faults <= 10) printf("   FAULT in round %u: %s\n", round, what);
}
}  // namespace

namespace FlashBlobCache::backend {
bool open(uint32_t* size) { return *size = kSize, true; }
bool read(uint32_t at, void* buf, uint32_t n) { return at + n <= kSize && (memcpy(buf, flash.data() + at, n), true); }
bool erase(uint32_t at, uint32_t n) {
  if (at % 4096 != 0 || n % 4096 != 0 || at + n > kSize) return ++faults, false;
  if (writesLeft == 0) return false;
  memset(flash.data() + at, 0xFF, n);
  return true;
}
bool write(uint32_t at, const void* buf, uint32_t n) {
  if (at + n > kSize) return ++faults, false;
  if (writesLeft == 0) return false;
  if (writesLeft > 0) --writesLeft;
  for (uint32_t k = 0; k < n; ++k) flash[at + k] &= static_cast<const uint8_t*>(buf)[k];
  return true;
}
const uint8_t* map(uint32_t at, uint32_t n, uint32_t* handle) {
  if (at + n > kSize) return ++faults, nullptr;
  *handle = ++handles;
  ++mapped;
  return flash.data() + at;
}
void unmap(uint32_t) { --mapped; }
}  // namespace FlashBlobCache::backend

int main(int argc, char** argv) {
  std::mt19937 r(7);
  const auto any = [&](uint32_t n) { return static_cast<uint32_t>(r() % n); };
  std::vector<std::vector<uint8_t>> blobs;
  std::vector<uint32_t> keys;
  for (uint32_t k = 0; k < 40; ++k) {
    static constexpr uint32_t kLimits[] = {1, 4096, 131071, 131072, 131073, 262144, 262145, 393216, 524287, 524288};
    std::vector<uint8_t> b(k < 10 ? kLimits[k] : 1 + any(k % 3 == 0 ? 524288 : 131072));
    for (auto& x : b) x = static_cast<uint8_t>(r());
    uint32_t h = 2166136261u;
    for (const uint8_t x : b) h = (h ^ x) * 16777619u;
    blobs.push_back(std::move(b));
    keys.push_back(h | 1u);
  }
  struct Use {
    const uint8_t* data;
    uint32_t blob;
  };
  std::vector<Use> uses;
  uint32_t refused = 0, kept = 0;
  const unsigned rounds = argc > 1 ? static_cast<unsigned>(atoi(argv[1])) : 3000;
  for (unsigned round = 0; round < rounds; ++round) {
    if (!uses.empty() && (uses.size() > 9 || any(2) == 0)) {
      const uint32_t k = any(static_cast<uint32_t>(uses.size()));
      FlashBlobCache::release(const_cast<uint8_t*>(uses[k].data));
      uses.erase(uses.begin() + k);
      continue;
    }
    if (any(20) == 0 && uses.empty()) flash[any(kSize)] ^= static_cast<uint8_t>(1u << any(8));
    const uint32_t k = any(40);
    // A blob that failed is not tried again before a restart: only the last ten fail.
    writesLeft = k >= 30 && any(30) == 0 ? static_cast<int>(any(140)) : -1;
    static uint32_t reads;
    reads = 0;
    const uint8_t* data = FlashBlobCache::acquire(keys[k], static_cast<uint32_t>(blobs[k].size()), [](void* ctx, uint32_t at, uint8_t* buf, uint32_t n) {
      ++reads;
      const auto& b = *static_cast<std::vector<uint8_t>*>(ctx);
      return at + n <= b.size() && (memcpy(buf, b.data() + at, n), true);
    }, &blobs[k]);
    writesLeft = -1;
    if (data == nullptr) {
      ++refused;
      if (k < 30 && uses.empty()) fault("refused with no blob in use", round);
      continue;
    }
    reads > 0 ? ++copies : ++kept;
    uses.push_back({data, k});
    for (const Use& u : uses) {
      if (memcmp(u.data, blobs[u.blob].data(), blobs[u.blob].size()) != 0) fault("a blob in use has other bytes", round);
    }
  }
  for (const Use& u : uses) FlashBlobCache::release(const_cast<uint8_t*>(u.data));
  if (mapped != 0) fault("a mapping is left", rounds);
  if (kept == 0) fault("nothing was found again", rounds);
  uint8_t none = 0;
  if (FlashBlobCache::acquire(5, 524289, [](void*, uint32_t, uint8_t*, uint32_t) { return true; }, &none) != nullptr) fault("too large", rounds);
  printf("   flash store: %u copies, %u found again, %u refused, %u faults\n", copies, kept, refused, faults);
  return faults == 0 ? 0 : 1;
}
