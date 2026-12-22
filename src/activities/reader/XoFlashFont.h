#pragma once

// XOReader: the reading font of the firmware (Noto Sans, CrossPoint's font
// data in flash) for the engine. Each size looks like a .cpfont file: the
// engine reads it as the files on the SD card.

#if XO_ENGINE

#include <GfxRenderer.h>

#include <cstdint>

#include "CpFont.h"

// Adds every size of Noto Sans; the number of sizes.
int addFlashFont(xo::CpFamily& family, const GfxRenderer& renderer);

#endif  // XO_ENGINE
