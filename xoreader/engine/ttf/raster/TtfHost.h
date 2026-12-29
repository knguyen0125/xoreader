// What the rasterizer's files need from a firmware: no log, and memory that can be refused.
#pragma once

#include <memory>
#include <new>
#include <type_traits>
#include <utility>

#define LOG_ERR(...) ((void)0)

namespace ttf {
template <typename T, typename... Args>
std::enable_if_t<!std::is_array_v<T>, std::unique_ptr<T>> makeUniqueNoThrow(Args&&... args) {
  return std::unique_ptr<T>(new (std::nothrow) T(std::forward<Args>(args)...));
}
template <typename T>
std::enable_if_t<std::is_array_v<T>, std::unique_ptr<T>> makeUniqueNoThrow(size_t count) {
  return std::unique_ptr<T>(new (std::nothrow) std::remove_extent_t<T>[count]());
}
}  // namespace ttf
