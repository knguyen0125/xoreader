#pragma once

// XOReader: a folder with TTF or OTF files as the reading font. The engine
// (xoreader/engine/ttf) draws each letter once; its files are on the card in
// /.crosspoint/xo/ttf/<folder>/.

#if XO_ENGINE

#include <HalStorage.h>
#include <TtfFamily.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

class GfxRenderer;

namespace xoTtf {

// In place of a folder: the Noto Sans in the firmware.
inline constexpr const char* kBuiltIn = "flash:";

// Makes the index of a family that is new, with a message. It takes some
// seconds, once. To call before the engine takes its memory.
// Back stops it (stopIndex, from the main loop). Then there is no index, and the
// next opening tries again. A font that stopped the X4 two times is not tried again.
bool makingIndex();
void stopIndex();
bool indexStopped();  // the last one ended this way
void makeIndexIfNew(const std::string& fontDir, const xo::TtfFamily::Weights& weights, GfxRenderer& renderer);
// The index exists: open() needs little memory and time.
bool ready(const std::string& fontDir, const xo::TtfFamily::Weights& weights, GfxRenderer& renderer);
// The paths and sizes of the files of a family: in its folder, or directly in /fonts.
std::vector<std::pair<std::string, uint32_t>> files(const std::string& fontDir);
// The regular font of a family; empty: it has none.
std::string regularFile(const std::string& fontDir);
// Which of these letters a font file has, a bit for each (at most 32). `shapes`: the shaper can use it.
uint32_t letters(HalFile& file, const uint32_t* letters, int count, bool* shapes);
// nullptr: no TTF or OTF font in the folder.
// `weights`: for a variable font.
std::shared_ptr<xo::TtfFamily> open(const std::string& fontDir, const xo::TtfFamily::Weights& weights, GfxRenderer& renderer);
// One log line when letters were drawn since the last one.
void log(const xo::TtfFamily* family, const char* what);

}  // namespace xoTtf

#endif  // XO_ENGINE
