// A folder with TTF or OTF files as a font family, on the host.
#pragma once

#include <memory>
#include <string>

#include "CpFont.h"

namespace xo {
class TtfFamily;
// For a test that counts its memory (tests/ttf/dump.cpp): the bytes that are left. With
// it, and with XO_TTF_SMALL, an index is made as on the X4, in the lent frame buffer.
extern size_t (*hostMemoryLeft)();
// `cacheDir`: a folder for the index and the images of the family.
// False: no such font, or *error.
bool loadTtfDir(CpFamily& family, const std::string& dir, const std::string& cacheDir, int readingPt, std::string* error);
std::shared_ptr<TtfFamily> openTtfDir(const std::string& dir, const std::string& cacheDir, std::string* error);
}  // namespace xo
