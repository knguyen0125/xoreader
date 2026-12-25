#pragma once

#include <XoLists.h>

class GfxRenderer;

// The files behind XOReader's Library, with the settings of the reader:
//   library.idx   CrossPoint's index of the card
//   books.bin     the details of the books (lib/XoLibrary)
//   lists.bin     authors, series and titles in their sequence
enum class XoLibraryWork : uint8_t {
  Missing,  // only what is missing or belongs to other settings
  Refresh,  // also looks for new, changed and deleted books
  Check,    // the same, and the message shows only when it takes long
};
xolib::ListSettings xoListSettings();
// Behind a message on the screen, when there is work. The caller holds the render lock and has
// none of the files open. False: a file could not be made.
bool xoBuildLibrary(GfxRenderer& renderer, XoLibraryWork work);
