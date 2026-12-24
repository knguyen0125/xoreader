#pragma once

#include <string>

#include "XoBookDetails.h"

namespace xolib {

// The details in an EPUB file on the card. False: no EPUB, or it cannot be read.
bool readEpubDetails(const std::string& path, BookDetails& out);

}  // namespace xolib
