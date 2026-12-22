// One heap block for an arena or a file's data.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>

namespace xo {

// A failed allocation is an empty block (a std::vector would abort a
// firmware built without exceptions).
class MemBlock {
 public:
  MemBlock() = default;
  ~MemBlock() { release(); }
  MemBlock(const MemBlock&) = delete;
  MemBlock& operator=(const MemBlock&) = delete;
  bool allocate(size_t n) {
    release();
    p_ = static_cast<uint8_t*>(calloc(1, n));
    size_ = p_ != nullptr ? n : 0;
    return p_ != nullptr;
  }
  void release() {
    free(p_);
    p_ = nullptr;
    size_ = 0;
  }
  uint8_t* data() const { return p_; }
  size_t size() const { return size_; }

 private:
  uint8_t* p_ = nullptr;
  size_t size_ = 0;
};

}  // namespace xo
