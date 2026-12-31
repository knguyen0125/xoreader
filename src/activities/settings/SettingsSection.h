#pragma once

#include <I18n.h>

#include <cstddef>
#include <cstdint>

// The groups on the Settings screen, in the sequence of their use. Display and
// Controls are in System. End doubles as "no section" where one is optional.
enum class SettingsSection : uint8_t { Reader, Library, Network, System, Display, Controls, End };

inline constexpr size_t SETTINGS_SECTION_COUNT = 4;  // on the first screen

inline constexpr StrId SETTINGS_SECTION_TITLES[static_cast<size_t>(SettingsSection::End)] = {
    StrId::STR_CAT_READER,       StrId::STR_LIBRARY,     StrId::STR_SETTINGS_NETWORK,
    StrId::STR_SETTINGS_GENERAL, StrId::STR_CAT_DISPLAY, StrId::STR_CAT_CONTROLS,
};
