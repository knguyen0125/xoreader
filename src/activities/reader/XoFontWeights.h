#pragma once

// XOReader: each reading font keeps its own weights for the text and for bold
// (only variable fonts have them). The file is plain text, one line for a font:
// "Bitter Variable=500,700". The font of the firmware is "(built-in)".

#if XO_ENGINE

#include <cstdint>
#include <string>

namespace xoWeights {

struct Weights {
  uint8_t text = 40, bold = 70;  // in tens: 40 is 400
};
// `family`: its name in the registry, empty: the font of the firmware.
Weights of(const std::string& family);
// `save` false: until the restart.
void set(const std::string& family, const Weights& weights, bool save = true);

}  // namespace xoWeights

#endif  // XO_ENGINE
