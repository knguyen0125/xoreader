#pragma once

// XOReader: the engine reads EPUB files only. A TXT or Markdown file becomes
// a small EPUB in its cache folder: one chapter, with the XHTML that CrossPoint
// makes from the file (so the places in the text are the same).

#if XO_ENGINE

#include <functional>
#include <string>

// The file for the engine: `path` itself when it is no TXT or Markdown file,
// else its EPUB in `cacheDir`, made when it is missing or old (`beforeBuild`
// runs first: a long text takes some seconds). "" when that failed.
std::string xoBookFile(const std::string& path, const std::string& cacheDir, const std::function<void()>& beforeBuild);

#endif  // XO_ENGINE
