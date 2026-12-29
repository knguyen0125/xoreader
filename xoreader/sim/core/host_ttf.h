// A folder with TTF or OTF files as a font family, on the host.
#pragma once

#include <string>

#include "CpFont.h"

namespace xo {
// `cacheDir`: a folder for the index and the images of the family.
// False: no such font, or *error.
bool loadTtfDir(CpFamily& family, const std::string& dir, const std::string& cacheDir, int readingPt, std::string* error);
}  // namespace xo
