#pragma once

// XOReader's own releases. An update of CrossPoint would replace XOReader, so the
// update function never looks at CrossPoint's releases.
//
// A release: raise kVersion, build env:xoreader, and publish the tag "0.2.0" (or
// "v0.2.0") with the file "xoreader-<tag>-x3-x4.bin".
// Test: test/xo_release/run.sh.

#include <cstdio>
#include <cstring>

namespace xoRelease {

inline constexpr char kVersion[] = "0.1.0";
inline constexpr char kLatestUrl[] = "https://api.github.com/repos/knguyen0125/xoreader/releases/latest";

// The name of the firmware file of a release. A name that does not fit is empty: no file matches it.
inline void assetName(char* out, size_t cap, const char* tag, const char* boardSuffix) {
  const int n = snprintf(out, cap, "xoreader-%s%s.bin", tag, boardSuffix);
  if (n < 0 || static_cast<size_t>(n) >= cap) out[0] = '\0';
}

// "1.2.3" or "v1.2.3", and nothing else: a test version ("0.2.0-rc1") is not for all readers.
inline bool parse(const char* s, unsigned (&out)[3]) {
  if (*s == 'v') ++s;
  for (int k = 0; k < 3; ++k) {
    if (*s < '0' || *s > '9') return false;
    out[k] = 0;
    for (int digits = 0; *s >= '0' && *s <= '9'; ++s) {
      if (++digits > 6) return false;
      out[k] = out[k] * 10 + static_cast<unsigned>(*s - '0');
    }
    if (*s++ != (k < 2 ? '.' : '\0')) return false;
  }
  return true;
}

inline bool isNewer(const char* tag, const char* current = kVersion) {
  unsigned a[3], b[3];
  if (!parse(tag, a) || !parse(current, b)) return false;
  for (int k = 0; k < 3; ++k) {
    if (a[k] != b[k]) return a[k] > b[k];
  }
  return false;
}

}  // namespace xoRelease
