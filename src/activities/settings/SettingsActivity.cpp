#include "SettingsActivity.h"

#include <BlePageTurner.h>
#include <BoardConfig.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalDisplay.h>
#include <LibraryBuilder.h>
#include <Logging.h>
#include <Memory.h>
#include <WiFi.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "AboutActivity.h"
#include "BleSettingsActivity.h"
#include "ButtonRemapActivity.h"
#include "ClearCacheActivity.h"
#include "ClockSettingsActivity.h"
#include "CrossPointSettings.h"
#include "FontDownloadActivity.h"
#include "HomeButtonSettingsActivity.h"
#include "KOReaderSettingsActivity.h"
#include "KeyboardLayoutsActivity.h"
#include "LanguageSelectActivity.h"
#include "MappedInputManager.h"
#include "OpdsServerListActivity.h"
#include "OtaUpdateActivity.h"
#include "SdCardFontSystem.h"
#include "SdFirmwareUpdateActivity.h"
#include "SettingsList.h"
#include "SilentRestart.h"
#include "StatusBarSettingsActivity.h"
#include "TextSettingsActivity.h"
#include "activities/network/WifiSelectionActivity.h"
#if XO_ENGINE
#include "activities/reader/XoPrepareActivity.h"
#endif
#include "activities/util/IntervalSelectionActivity.h"
#if XO_ENGINE
#include "activities/library/XoLibraryBuild.h"
#endif
#include "components/UITheme.h"
#include "components/UIThemeTokens.h"
#include "components/UiAppHelpers.h"
#include "fontIds.h"
#include "util/PluginEvents.h"

namespace fui = freeink::ui;

namespace {
// Shared-list filtering for this board; false drops the row from the device UI
// (it stays in the shared list for the web settings API).
SettingsSection sectionFor(const SettingInfo& setting);

bool showOnDevice(const SettingInfo& setting) {
  if (sectionFor(setting) == SettingsSection::End || home_button::isSetting(setting.valuePtr)) return false;
  if (setting.valuePtr == &CrossPointSettings::fadingFix && !CrossPointSettings::fadingFixSupported()) return false;
  // Merged into the Text Settings screen.
  if (setting.category == StrId::STR_CAT_READER && setting.inTextSettings) return false;
  // "Reverse the sequence" in the Library.
  if (setting.valuePtr == &CrossPointSettings::libraryAuthorDesc || setting.valuePtr == &CrossPointSettings::librarySeriesDesc ||
      setting.valuePtr == &CrossPointSettings::libraryTitleDesc) {
    return false;
  }
  return true;
}
// End = not a row here: other categories (KOReader Sync, Status Bar, ...)
// only group the web UI; their rows live on their own sub-screens.
SettingsSection sectionFor(const SettingInfo& setting) {
  if (setting.valuePtr == &CrossPointSettings::libraryUseMetadata ||
      setting.valuePtr == &CrossPointSettings::libraryRecentOpenedOnly ||
      setting.valuePtr == &CrossPointSettings::libraryAuthorSort || setting.valuePtr == &CrossPointSettings::librarySeriesSort ||
      setting.valuePtr == &CrossPointSettings::libraryTitleSort || setting.valuePtr == &CrossPointSettings::libraryAuthorDesc ||
      setting.valuePtr == &CrossPointSettings::librarySeriesDesc || setting.valuePtr == &CrossPointSettings::libraryTitleDesc ||
      setting.valuePtr == &CrossPointSettings::libraryLetters ||
      setting.valuePtr == &CrossPointSettings::removeReadBooksFromRecents ||
      setting.valuePtr == &CrossPointSettings::moveFinishedToReadFolder ||
      setting.valuePtr == &CrossPointSettings::showHiddenFiles || setting.valuePtr == &CrossPointSettings::showFileExtensions) {
    return SettingsSection::Library;
  }
  if (setting.valuePtr == &CrossPointSettings::sleepTimeoutMinutes) return SettingsSection::Display;
  if (setting.category == StrId::STR_CAT_DISPLAY) return SettingsSection::Display;
  if (setting.category == StrId::STR_CAT_READER) return SettingsSection::Reader;
  if (setting.category == StrId::STR_CAT_CONTROLS) return SettingsSection::Controls;
  if (setting.category == StrId::STR_CAT_SYSTEM) return SettingsSection::System;
  return SettingsSection::End;
}

// The rows of each section, in the sequence of their use. A row is a setting of the
// shared list (its name) or a screen (its action). What this board does not have is
// left out, and a setting that has no place here comes at the end of its section.
struct Row {
  SettingsSection section;
  StrId heading;  // STR_NONE_OPT: the same group as the row above
  StrId name;
  SettingAction action = SettingAction::None;
};
constexpr StrId kSame = StrId::STR_NONE_OPT;
constexpr Row kRows[] = {
    {SettingsSection::Reader, kSame, StrId::STR_TEXT_SETTINGS, SettingAction::TextSettings},
    {SettingsSection::Reader, kSame, StrId::STR_ORIENTATION},
    {SettingsSection::Reader, kSame, StrId::STR_DICTIONARY},
    {SettingsSection::Reader, kSame, StrId::STR_SAVE_VOCABULARY_LOOKUPS},
    {SettingsSection::Reader, kSame, StrId::STR_IMAGES},
    {SettingsSection::Reader, kSame, StrId::STR_CUSTOMISE_STATUS_BAR, SettingAction::CustomiseStatusBar},
    {SettingsSection::Reader, StrId::STR_SECTION_CACHE, StrId::STR_PREPARE_AHEAD},
    {SettingsSection::Reader, kSame, StrId::STR_PREPARE_BOOKS, SettingAction::PrepareBooks},
    {SettingsSection::Reader, StrId::STR_SECTION_RESET, StrId::STR_CLEAR_READING_CACHE, SettingAction::ClearCache},

    {SettingsSection::Library, StrId::STR_SECTION_SORTING, StrId::STR_LIBRARY_AUTHOR_SORT},
    {SettingsSection::Library, kSame, StrId::STR_LIBRARY_SERIES_SORT},
    {SettingsSection::Library, kSame, StrId::STR_LIBRARY_TITLE_SORT},
    {SettingsSection::Library, kSame, StrId::STR_LIBRARY_LETTERS},
    {SettingsSection::Library, kSame, StrId::STR_LIBRARY_USE_METADATA},
    {SettingsSection::Library, StrId::STR_SECTION_RECENT, StrId::STR_LIBRARY_RECENT_OPENED_ONLY},
    {SettingsSection::Library, kSame, StrId::STR_REMOVE_READ_FROM_RECENTS},
    {SettingsSection::Library, StrId::STR_SECTION_FILES, StrId::STR_MOVE_FINISHED_TO_READ},
    {SettingsSection::Library, kSame, StrId::STR_SHOW_HIDDEN_FILES},
    {SettingsSection::Library, kSame, StrId::STR_SHOW_FILE_EXTENSIONS},
    {SettingsSection::Library, kSame, StrId::STR_LIBRARY_REBUILD, SettingAction::RefreshLibrary},

    {SettingsSection::Network, kSame, StrId::STR_WIFI_NETWORKS, SettingAction::Network},
    {SettingsSection::Network, kSame, StrId::STR_KOREADER_SYNC, SettingAction::KOReaderSync},
    {SettingsSection::Network, kSame, StrId::STR_OPDS_SERVERS, SettingAction::OPDSBrowser},
    {SettingsSection::Network, kSame, StrId::STR_BT_PAGE_TURNER, SettingAction::Bluetooth},
    {SettingsSection::Network, kSame, StrId::STR_PLUGINS, SettingAction::Plugins},

    {SettingsSection::System, kSame, StrId::STR_CAT_DISPLAY, SettingAction::Display},
    {SettingsSection::System, kSame, StrId::STR_CAT_CONTROLS, SettingAction::Controls},
    {SettingsSection::System, kSame, StrId::STR_LANGUAGE, SettingAction::Language},
    {SettingsSection::System, kSame, StrId::STR_KEYBOARD_LAYOUTS, SettingAction::KeyboardLayouts},
    {SettingsSection::System, kSame, StrId::STR_CLOCK, SettingAction::ClockSettings},
    {SettingsSection::System, StrId::STR_SECTION_FIRMWARE, StrId::STR_CHECK_UPDATES, SettingAction::CheckForUpdates},
    {SettingsSection::System, kSame, StrId::STR_SD_FIRMWARE_UPDATE, SettingAction::SdFirmwareUpdate},
    {SettingsSection::System, kSame, StrId::STR_ABOUT, SettingAction::About},

    {SettingsSection::Display, kSame, StrId::STR_NIGHT_MODE},
    {SettingsSection::Display, kSame, StrId::STR_STATS_ON_HOME},
    {SettingsSection::Display, kSame, StrId::STR_HIDE_BATTERY},
    {SettingsSection::Display, kSame, StrId::STR_REFRESH_FREQ},
    {SettingsSection::Display, kSame, StrId::STR_SUNLIGHT_FADING_FIX},
    {SettingsSection::Display, kSame, StrId::STR_RESTORE_LIGHT_ON_WAKE},
    {SettingsSection::Display, StrId::STR_SECTION_SLEEP, StrId::STR_TIME_TO_SLEEP},
    {SettingsSection::Display, kSame, StrId::STR_SLEEP_SCREEN},
    {SettingsSection::Display, kSame, StrId::STR_SLEEP_COVER_MODE},
    {SettingsSection::Display, kSame, StrId::STR_SLEEP_COVER_FILTER},
    {SettingsSection::Display, kSame, StrId::STR_QUICK_RESUME_TIMEOUT},

    {SettingsSection::Controls, StrId::STR_SECTION_TOUCH, StrId::STR_TOUCH_READER_CONTROLS},
    {SettingsSection::Controls, kSame, StrId::STR_NEXT_PAGE_GESTURE},
    {SettingsSection::Controls, kSame, StrId::STR_PREV_PAGE_GESTURE},
    {SettingsSection::Controls, kSame, StrId::STR_SHOW_READER_MENU},
    {SettingsSection::Controls, kSame, StrId::STR_HOME_BUTTON, SettingAction::HomeButton},
    {SettingsSection::Controls, StrId::STR_SECTION_PAGE_BUTTONS, StrId::STR_SIDE_BTN_LAYOUT},
    {SettingsSection::Controls, kSame, StrId::STR_LONG_PRESS_BEHAVIOR},
    {SettingsSection::Controls, kSame, StrId::STR_TILT_PAGE_TURN},
    {SettingsSection::Controls, StrId::STR_POWER_BUTTON, StrId::STR_SHORT_PWR_BTN},
    {SettingsSection::Controls, kSame, StrId::STR_POWER_DOUBLE_CLICK},
    {SettingsSection::Controls, StrId::STR_FRONT_BUTTONS, StrId::STR_BACK_SHORT_TO_FILE_BROWSER},
    {SettingsSection::Controls, kSame, StrId::STR_REMAP_FRONT_BUTTONS, SettingAction::RemapFrontButtons},
    {SettingsSection::Controls, StrId::STR_SECTION_ALL_BUTTONS, StrId::STR_HOLD_ACTIONS},
    {SettingsSection::Controls, kSame, StrId::STR_HOLD_TIME},
    {SettingsSection::Controls, kSame, StrId::STR_FRONT_BTN_FOLLOW_ORIENTATION},
    {SettingsSection::Controls, kSame, StrId::STR_SIDE_BTN_FOLLOW_ORIENTATION},
};

bool boardHas(const SettingAction action) {
  switch (action) {
    case SettingAction::Bluetooth: return bleturner::status().compiledIn;
    case SettingAction::ClockSettings: return halClock.isAvailable();  // the clock chip answered at the start
    case SettingAction::CheckForUpdates:
    case SettingAction::SdFirmwareUpdate: return !BoardConfig::isPicco();  // it has one app slot
    case SettingAction::HomeButton: return BoardConfig::hasHomeKey();
    case SettingAction::RemapFrontButtons: return !BoardConfig::hasTouch();
    default: return true;
  }
}
}  // namespace

void SettingsActivity::rebuildSettings() {
  // Pick up any fonts uploaded/deleted over the web server since the last
  // reader activity ran — otherwise the font-family picker shows stale list.
  sdFontSystem.refreshIfDirty();

  // Rescan /dictionaries on every rebuild to pick up dictionaries copied to the
  // SD card since the last visit. Only the Reader section shows the row.
  std::vector<DictionaryEntry> dictionaries;
  if (section == SettingsSection::Reader) DictionaryRegistry::discover(dictionaries);

  auto all = getSettingsList(&sdFontSystem.registry(), &dictionaries);

  settings.clear();
  settings.reserve(all.size() < 24 ? all.size() : 24);
  std::vector<bool> placed(all.size(), false);
  StrId heading = kSame;  // stays for the next row when the first one of a group is not there
  for (const Row& row : kRows) {
    const auto found = std::find_if(all.begin(), all.end(), [&](const SettingInfo& s) { return s.nameId == row.name; });
    if (row.action == SettingAction::None && found != all.end()) placed[static_cast<size_t>(found - all.begin())] = true;
    if (row.section != section) continue;
    if (row.heading != kSame) heading = row.heading;
    if (row.action != SettingAction::None) {
      if (!boardHas(row.action)) continue;
      settings.push_back(SettingInfo::Action(row.name, row.action));
    } else {
      if (found == all.end() || !showOnDevice(*found)) continue;
      settings.push_back(std::move(*found));
      if (row.name == StrId::STR_LONG_PRESS_BEHAVIOR) settings.back().nameId = StrId::STR_PAGE_TURN_LONG_PRESS;
    }
    settings.back().heading = std::exchange(heading, kSame);
  }
  for (size_t i = 0; i < all.size(); ++i) {  // what only other boards have
    if (!placed[i] && sectionFor(all[i]) == section && showOnDevice(all[i])) settings.push_back(std::move(all[i]));
  }
  rebuildRowItems();
}

SettingsActivity::SettingsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                   const SettingsSection section)
    : UiListActivity("Settings", renderer, mappedInput), section(section) {}

void SettingsActivity::onEnter() {
  UiListActivity::onEnter();

  preserveQuickResumeTimeoutOn =
      SETTINGS.quickResumeSleepScreen == CrossPointSettings::QUICK_RESUME_SLEEP_SCREEN::QUICK_RESUME_AFTER_TIMEOUT;
  quickResumeTimeoutAutoEnabled = false;
  syncQuickResumeTimeoutForSleepScreen(/*sleepScreenChanged=*/true, /*quickResumeTimeoutChanged=*/false);

  rebuildSettings();
}

// Rebuilds rowValues_/rowItems_ (label + actionValue) for settings.
// Structural — call only when the setting list changes, never from
// buildScreen(), which only refreshes rowValues_ content and rowItems_[].value
// pointers in place.
void SettingsActivity::rebuildRowItems() {
  rowValues_.assign(settings.size(), std::string());
  rowItems_.clear();
  rowItems_.reserve(settings.size());
  for (size_t i = 0; i < settings.size(); i++) {
    fui::ListItem item;
    item.label = I18N.get(settings[i].nameId);
    if (settings[i].heading != kSame) item.sectionHeading = I18N.get(settings[i].heading);
    item.actionValue = static_cast<int16_t>(i);
    rowItems_.push_back(item);
  }
}

const char* SettingsActivity::headerTitle() const {
  return I18N.get(SETTINGS_SECTION_TITLES[static_cast<size_t>(section)]);
}

void SettingsActivity::activateIndex(const int index) {
  if (optionPopup.isActive()) return;
  // Most rows repaint a different surface (popup, sub-activity, new value);
  // a lingering tap flash would gray an unrelated element.
  app.clearTapFlash();
  nav.selected = index;
  toggleSelectedSetting();
  requestUpdate();
}

bool SettingsActivity::handleCustomInput() {
  return optionPopup.handleInput(mappedInput, [this] { requestUpdate(); });
}

void SettingsActivity::toggleSelectedSetting() {
  mappedInput.resetHomeButtonInput();
  const int selectedSetting = nav.selected;
  if (selectedSetting < 0 || selectedSetting >= static_cast<int>(settings.size())) {
    return;
  }

  const auto& setting = settings[selectedSetting];
  const bool sleepScreenChanged = setting.valuePtr == &CrossPointSettings::sleepScreen;
  const bool quickResumeTimeoutChanged = setting.valuePtr == &CrossPointSettings::quickResumeSleepScreen;

  if (setting.nameId == StrId::STR_TIME_TO_SLEEP) {
    openSleepTimeoutPicker();
    return;
  }

  if (setting.type == SettingType::TOGGLE && setting.valuePtr != nullptr) {
    // Toggle the boolean value using the member pointer
    const bool currentValue = SETTINGS.*(setting.valuePtr);
    SETTINGS.*(setting.valuePtr) = !currentValue;
  } else if (setting.type == SettingType::ENUM && setting.valuePtr != nullptr) {
    const uint8_t currentValue = SETTINGS.*(setting.valuePtr);
    const auto enumLabels = setting.enumLabels();
    if (enumLabels.size() > 2) {
      const auto valuePtr = setting.valuePtr;
      optionPopup.show(setting.nameId, enumLabels.data(), static_cast<int>(enumLabels.size()), currentValue,
                       [this, valuePtr, sleepScreenChanged, quickResumeTimeoutChanged](int idx) {
                         SETTINGS.*valuePtr = idx;
                         syncQuickResumeTimeoutForSleepScreen(sleepScreenChanged, quickResumeTimeoutChanged);
                         SETTINGS.saveToFile();
                         rebuildSettings();
                       });
#if XO_ENGINE
      optionPopup.asList(/*marks=*/true);
#endif
      requestUpdate();
      return;
    }
    SETTINGS.*(setting.valuePtr) = (currentValue + 1) % static_cast<uint8_t>(enumLabels.size());
  } else if (setting.type == SettingType::ENUM && setting.valueGetter && setting.valueSetter) {
    const uint8_t totalValues = setting.enumStringValues.empty()
                                    ? static_cast<uint8_t>(setting.enumLabels().size())
                                    : static_cast<uint8_t>(setting.enumStringValues.size());
    const uint8_t cur = setting.valueGetter();
    if (totalValues > 2) {
      const auto valueSetter = setting.valueSetter;
      auto onSelect = [this, valueSetter, sleepScreenChanged, quickResumeTimeoutChanged](int idx) {
        valueSetter(idx);
        syncQuickResumeTimeoutForSleepScreen(sleepScreenChanged, quickResumeTimeoutChanged);
        SETTINGS.saveToFile();
        rebuildSettings();
      };
      if (!setting.enumStringValues.empty()) {
        optionPopup.show(setting.nameId, setting.enumStringValues, cur, std::move(onSelect));
#if XO_ENGINE
        optionPopup.asList(/*marks=*/true);
#endif
      } else {
        const auto enumLabels = setting.enumLabels();
        optionPopup.show(setting.nameId, enumLabels.data(), static_cast<int>(enumLabels.size()), cur,
                         std::move(onSelect));
#if XO_ENGINE
        optionPopup.asList(/*marks=*/true);
#endif
      }
      requestUpdate();
      return;
    }
    setting.valueSetter((cur + 1) % totalValues);
  } else if (setting.type == SettingType::VALUE && setting.valuePtr != nullptr) {
    const int8_t currentValue = SETTINGS.*(setting.valuePtr);
    if (currentValue + setting.valueRange.step > setting.valueRange.max) {
      SETTINGS.*(setting.valuePtr) = setting.valueRange.min;
    } else {
      SETTINGS.*(setting.valuePtr) = currentValue + setting.valueRange.step;
    }
  } else if (setting.type == SettingType::ACTION) {
    auto resultHandler = [this](const ActivityResult&) { SETTINGS.saveToFile(); };

    switch (setting.action) {
      case SettingAction::Display:
      case SettingAction::Controls: {
        auto activity = makeUniqueNoThrow<SettingsActivity>(
            renderer, mappedInput,
            setting.action == SettingAction::Display ? SettingsSection::Display : SettingsSection::Controls);
        if (activity) startActivityForResult(std::move(activity), [this](const ActivityResult&) { requestUpdate(); });
        return;
      }
      case SettingAction::HomeButton: {
        // Activities must outlive this call and are owned by the activity stack.
        auto activity = makeUniqueNoThrow<HomeButtonSettingsActivity>(renderer, mappedInput);
        if (!activity) {
          LOG_ERR("SET", "OOM: Home button settings");
          return;
        }
        startActivityForResult(std::move(activity), [this](const ActivityResult&) { requestUpdate(); });
        return;
      }
      case SettingAction::RemapFrontButtons:
        startActivityForResult(std::make_unique<ButtonRemapActivity>(renderer, mappedInput), resultHandler);
        break;
      case SettingAction::CustomiseStatusBar:
        startActivityForResult(std::make_unique<StatusBarSettingsActivity>(renderer, mappedInput), resultHandler);
        break;
      case SettingAction::ClockSettings:
        if (auto activity = makeUniqueNoThrow<ClockSettingsActivity>(renderer, mappedInput)) {
          startActivityForResult(std::move(activity), resultHandler);
        } else {
          LOG_ERR("SETTINGS", "OOM: ClockSettingsActivity");
        }
        break;
      case SettingAction::KOReaderSync:
        startActivityForResult(std::make_unique<KOReaderSettingsActivity>(renderer, mappedInput), resultHandler);
        break;
      case SettingAction::OPDSBrowser:
        startActivityForResult(std::make_unique<OpdsServerListActivity>(renderer, mappedInput), resultHandler);
        break;
      case SettingAction::Network: {
        auto activity = makeUniqueNoThrow<WifiSelectionActivity>(renderer, mappedInput, false);
        if (!activity) {
          LOG_ERR("SETTINGS", "OOM: WifiSelectionActivity");
          return;
        }
        startActivityForResult(std::move(activity), [](const ActivityResult&) {
          SETTINGS.saveToFile();
          // Every other WiFi consumer hands the radio to a session it owns;
          // these rows only save credentials, so nothing here would ever
          // release the driver's heap. The scan alone brings it up, so tear
          // down whether or not the user joined a network.
          if (WiFi.getMode() == WIFI_MODE_NULL) return;
          WiFi.disconnect(false);
          delay(30);
          // Unlike the onExit() teardowns, this runs from the loop task with
          // no lock held; the restart popup paints straight to the panel.
          RenderLock lock;
          silentRestartToSettings();
        });
        break;
      }
      case SettingAction::Bluetooth: {
        auto activity = makeUniqueNoThrow<BleSettingsActivity>(renderer, mappedInput);
        if (!activity) {
          LOG_ERR("SETTINGS", "OOM: BleSettingsActivity");
          return;
        }
        startActivityForResult(std::move(activity), resultHandler);
        break;
      }
      case SettingAction::ClearCache:
        startActivityForResult(std::make_unique<ClearCacheActivity>(renderer, mappedInput), resultHandler);
        break;
#if XO_ENGINE
      case SettingAction::PrepareBooks:
        if (auto activity = XoPrepareActivity::forRecentBooks(renderer, mappedInput)) {
          startActivityForResult(std::move(activity), resultHandler);
        }
        break;
#endif
#if XO_ENGINE
      case SettingAction::RefreshLibrary: {
        RenderLock lock;
        const bool ok = xoBuildLibrary(renderer, XoLibraryWork::Refresh);
        GUI.drawPopup(renderer, ok ? tr(STR_LIBRARY_REBUILD_DONE) : tr(STR_LIBRARY_REBUILD_FAILED));
        delay(1000);
        requestUpdate();
        break;
      }
#else
      case SettingAction::RefreshLibrary: {
        // Blocking, like the Library screen's own rebuild: the walk needs the
        // card to itself, so the render task stays locked out.
        RenderLock lock;
        GUI.drawPopup(renderer, tr(STR_LIBRARY_REBUILDING));
        library::BuildStats stats;
        const bool ok = library::buildLibraryIndex("/", stats, SETTINGS.libraryUseMetadata != 0);
        if (!ok) LOG_ERR("SET", "library index build failed");
        GUI.drawPopup(renderer, ok ? tr(STR_LIBRARY_REBUILD_DONE) : tr(STR_LIBRARY_REBUILD_FAILED));
        delay(1000);
        requestUpdate();
        break;
      }
#endif
      case SettingAction::CheckForUpdates:
        startActivityForResult(std::make_unique<OtaUpdateActivity>(renderer, mappedInput), resultHandler);
        break;
      case SettingAction::SdFirmwareUpdate:
        startActivityForResult(std::make_unique<SdFirmwareUpdateActivity>(renderer, mappedInput), resultHandler);
        break;
      case SettingAction::DownloadFonts:
#if !XO_ENGINE || XO_CPFONT
        startActivityForResult(std::make_unique<FontDownloadActivity>(renderer, mappedInput),
                               [this](const ActivityResult&) {
                                 SETTINGS.saveToFile();
                                 rebuildSettings();
                               });
#endif
        break;
      case SettingAction::TextSettings:
        startActivityForResult(makeTextSettings(renderer, mappedInput), [this](const ActivityResult&) {
          // TextSettingsActivity saves on each change; no save needed here.
          rebuildSettings();
        });
        break;
      case SettingAction::Language:
        // Row labels are translated once in rebuildRowItems() and don't
        // re-run on Pop (see ActivityManager::loop()), so a language switch
        // needs an explicit rebuild here rather than the generic resultHandler.
        startActivityForResult(std::make_unique<LanguageSelectActivity>(renderer, mappedInput),
                               [this](const ActivityResult&) {
                                 SETTINGS.saveToFile();
                                 rebuildSettings();
                               });
        break;
      case SettingAction::UiFont: {
        const auto& families = sdFontSystem.registry().getFamilies();
        std::vector<std::string> options;
        options.reserve(families.size() + 1);
        options.emplace_back(tr(STR_DEFAULT_VALUE));
        int current = 0;
        for (const auto& fam : families) {
          if (!SdCardFontSystem::supportsUiFont(fam)) continue;
          if (fam.name == sdFontSystem.activeUiFontName()) current = static_cast<int>(options.size());
          options.push_back(fam.name);
        }
        optionPopup.show(StrId::STR_UI_FONT, std::move(options), current, [this](const int idx) {
          const char* name = idx == 0 ? "" : optionPopup.optionLabel(idx);
          bool applied;
          {
            RenderLock lock;
            if (strcmp(name, sdFontSystem.activeUiFontName()) == 0 && strcmp(name, SETTINGS.uiFontFamilyName) == 0)
              return;
            char previous[sizeof(SETTINGS.uiFontFamilyName)];
            snprintf(previous, sizeof(previous), "%s", sdFontSystem.activeUiFontName());
            applied = sdFontSystem.applyUiFont(renderer, name);
            if (!applied && previous[0] != '\0') sdFontSystem.applyUiFont(renderer, previous);
            resetUi();
            if (!applied) {
              const char* const errorOptions[] = {tr(STR_OK_BUTTON)};
              optionPopup.showMessage("", tr(STR_UI_FONT_LOAD_FAILED), errorOptions, 1, 0, nullptr);
              redrawFontPopupBackground = true;
            }
          }
          if (!applied) return;
          if (strcmp(name, SETTINGS.uiFontFamilyName) != 0) {
            snprintf(SETTINGS.uiFontFamilyName, sizeof(SETTINGS.uiFontFamilyName), "%s", name);
            SETTINGS.saveToFile();
          }
          rebuildSettings();
        });
#if XO_ENGINE
        optionPopup.asList(/*marks=*/true);
#endif
        requestUpdate();
        return;
      }
      case SettingAction::Plugins: {
        static constexpr StrId OPTIONS[] = {StrId::STR_ENABLED, StrId::STR_DISABLED, StrId::STR_CANCEL};
        optionPopup.show(StrId::STR_PLUGINS, OPTIONS, 3, SETTINGS.pluginsEnabled ? 0 : 1, [this](const int idx) {
          if (idx == 2) return;
          SETTINGS.pluginsEnabled = idx == 0 ? 1 : 0;
          // Turning plugins on brings back a dismissed Plugin Hub install row.
          if (SETTINGS.pluginsEnabled) SETTINGS.pluginHubPromptHidden = 0;
          SETTINGS.saveToFile();
          // Applies to event delivery now, not after a reboot.
          pluginevents::refreshSubscriptions();
          rebuildSettings();
        });
#if XO_ENGINE
        optionPopup.asList(/*marks=*/true);
#endif
        requestUpdate();
        return;
      }
      case SettingAction::KeyboardLayouts:
        if (auto activity = makeUniqueNoThrow<KeyboardLayoutsActivity>(renderer, mappedInput)) {
          startActivityForResult(std::move(activity), nullptr);
        } else {
          LOG_ERR("SETTINGS", "OOM: KeyboardLayoutsActivity");
        }
        break;
      case SettingAction::About:
        if (auto activity = makeUniqueNoThrow<AboutActivity>(renderer, mappedInput)) {
          startActivityForResult(std::move(activity), nullptr);
        } else {
          LOG_ERR("SETTINGS", "OOM: AboutActivity");
        }
        break;
      case SettingAction::None:
        // Do nothing
        break;
    }
    return;  // Results will be handled in the result handler, so we can return early here
  } else {
    return;
  }

  syncQuickResumeTimeoutForSleepScreen(sleepScreenChanged, quickResumeTimeoutChanged);
  SETTINGS.saveToFile();
  const auto valuePtr = setting.valuePtr;  // rebuildSettings() replaces `setting`
  rebuildSettings();
  // Rows can appear/disappear with a change (e.g. the footnote-back toggle).
  nav.selected = std::min(selectedSetting, static_cast<int>(settings.size()) - 1);
}

void SettingsActivity::syncQuickResumeTimeoutForSleepScreen(bool sleepScreenChanged, bool quickResumeTimeoutChanged) {
  if (quickResumeTimeoutChanged) {
    preserveQuickResumeTimeoutOn =
        SETTINGS.quickResumeSleepScreen == CrossPointSettings::QUICK_RESUME_SLEEP_SCREEN::QUICK_RESUME_AFTER_TIMEOUT;
    quickResumeTimeoutAutoEnabled = false;
  }

  if (SETTINGS.sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::QUICK_RESUME) {
    if (SETTINGS.quickResumeSleepScreen != CrossPointSettings::QUICK_RESUME_SLEEP_SCREEN::QUICK_RESUME_AFTER_TIMEOUT) {
      SETTINGS.quickResumeSleepScreen = CrossPointSettings::QUICK_RESUME_SLEEP_SCREEN::QUICK_RESUME_AFTER_TIMEOUT;
      quickResumeTimeoutAutoEnabled = !preserveQuickResumeTimeoutOn;
    } else if (sleepScreenChanged && !preserveQuickResumeTimeoutOn) {
      quickResumeTimeoutAutoEnabled = true;
    }
    return;
  }

  if (sleepScreenChanged && quickResumeTimeoutAutoEnabled && !preserveQuickResumeTimeoutOn) {
    SETTINGS.quickResumeSleepScreen = CrossPointSettings::QUICK_RESUME_SLEEP_SCREEN::QUICK_RESUME_NEVER;
    quickResumeTimeoutAutoEnabled = false;
  }
}

void SettingsActivity::openSleepTimeoutPicker() {
  startActivityForResult(
      std::make_unique<IntervalSelectionActivity>(
          renderer, mappedInput, "SleepTimeoutInterval", StrId::STR_TIME_TO_SLEEP, SETTINGS.sleepTimeoutMinutes,
          CrossPointSettings::MIN_SLEEP_TIMEOUT_MINUTES, CrossPointSettings::MAX_SLEEP_TIMEOUT_MINUTES, 1, 5,
          StrId::STR_SLEEP_TIMER_VALUE_FORMAT, false, StrId::STR_SLEEP_NEVER),
      [this](const ActivityResult& result) {
        if (!result.isCancelled) {
          SETTINGS.sleepTimeoutMinutes = static_cast<uint8_t>(std::get<IntervalResult>(result.data).value);
          SETTINGS.saveToFile();
        }
        requestUpdate();
      });
}

namespace {
// This row opens a screen, or a list of more than two choices.
bool opensScreen(const SettingInfo& setting) {
  if (setting.type == SettingType::ACTION) return setting.action != SettingAction::RefreshLibrary;
  const size_t choices = setting.enumStringValues.empty() ? setting.enumLabels().size() : setting.enumStringValues.size();
  return (setting.type == SettingType::ENUM && choices > 2) || setting.nameId == StrId::STR_TIME_TO_SLEEP;
}
}  // namespace

std::string SettingsActivity::settingValueText(const SettingInfo& setting) {
  if (setting.action == SettingAction::UiFont) {
    const char* name = sdFontSystem.activeUiFontName();
    return name[0] == '\0' ? tr(STR_DEFAULT_VALUE) : name;
  }
  if (setting.action == SettingAction::Plugins) return SETTINGS.pluginsEnabled ? tr(STR_STATE_ON) : tr(STR_STATE_OFF);
  if (setting.type == SettingType::ENUM && setting.valuePtr != nullptr) {
    // Guard like the valueGetter branch below: a corrupt/migrated settings
    // byte must not index past the enum table.
    const uint8_t value = SETTINGS.*(setting.valuePtr);
    const auto enumLabels = setting.enumLabels();
    if (value >= enumLabels.size()) return "";
    return I18N.get(enumLabels[value]);
  }
  if (setting.type == SettingType::ENUM && setting.valueGetter) {
    const uint8_t value = setting.valueGetter();
    if (!setting.enumStringValues.empty() && value < setting.enumStringValues.size()) {
      return setting.enumStringValues[value];
    }
    const auto enumLabels = setting.enumLabels();
    if (value < enumLabels.size()) {
      return I18N.get(enumLabels[value]);
    }
    return "";
  }
  if (setting.type == SettingType::VALUE && setting.valuePtr != nullptr) {
    if (setting.nameId == StrId::STR_TIME_TO_SLEEP) {
      if (SETTINGS.sleepTimeoutMinutes >= CrossPointSettings::SLEEP_TIMEOUT_NEVER_MINUTES) {
        return tr(STR_SLEEP_NEVER);
      }
      char valueBuffer[32];
      snprintf(valueBuffer, sizeof(valueBuffer), tr(STR_SLEEP_TIMER_VALUE_FORMAT),
               static_cast<unsigned int>(SETTINGS.*(setting.valuePtr)));
      return valueBuffer;
    }
    return std::to_string(SETTINGS.*(setting.valuePtr));
  }
  return "";
}

void SettingsActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  // Content below the GUI.drawHeader band, above the button hints.
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));

  // rowItems_ (label/actionValue) was built by rebuildRowItems(); only the
  // live value text needs refreshing here, by assigning into the existing
  // rowValues_ strings (no vector growth).
  for (size_t i = 0; i < settings.size(); i++) {
    const auto& setting = settings[i];
    const auto labels = setting.enumLabels();
    const bool checkbox = setting.type == SettingType::TOGGLE ||
                          (setting.type == SettingType::ENUM && setting.enumStringValues.empty() &&
                           labels.size() == 2 && labels[0] == StrId::STR_STATE_OFF && labels[1] == StrId::STR_STATE_ON);
    if (checkbox && (setting.valuePtr || setting.valueGetter)) {
      const bool checked = setting.valuePtr ? SETTINGS.*(setting.valuePtr) != 0 : setting.valueGetter() != 0;
      rowValues_[i].clear();
      GUI.setCheckboxRow(rowItems_[i], checked);
    } else {
      rowValues_[i] = settingValueText(setting);
#if XO_ENGINE
      // "›": this row opens a screen or a list of choices.
      if (opensScreen(setting)) rowValues_[i] += rowValues_[i].empty() ? "\u203A" : " \u203A";
#endif
      rowItems_[i].value = rowValues_[i].empty() ? nullptr : rowValues_[i].c_str();
    }
  }

  fui::ListProps props;
  props.items = rowItems_.data();
  props.count = static_cast<uint16_t>(rowItems_.size());
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;  // physical buttons stay in loop()
  props.valueInset = 8;               // air between the value and the row edge
  // Touch uses the standard list sizing, as in Bluetooth; buttons keep compact labels.
  // maxLines also marks smallText as explicit so the list does not replace it with bodyText.
  props.labelText = mappedInput.hasTouch() ? screen.theme().bodyText : screen.theme().smallText;
  props.labelText.maxLines = 2;
  syncListViewport(screen, props);
  screen.list(props);
}

void SettingsActivity::drawFooter() {
  const int selected = nav.selected;
  const bool picker =
      selected >= 0 && selected < static_cast<int>(settings.size()) &&
      (settings[selected].type == SettingType::ACTION || opensScreen(settings[selected]) ||
       settings[selected].nameId == StrId::STR_TIME_TO_SLEEP);
  const auto labels =
      mappedInput.mapLabels(tr(STR_BACK), picker ? tr(STR_SELECT) : tr(STR_TOGGLE), tr(STR_DIR_UP), tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}

void SettingsActivity::render(RenderLock&& lock) {
  if (std::exchange(redrawFontPopupBackground, false) && optionPopup.isActive()) {
    renderer.clearScreen();
    drawChrome();
    renderUi();
  }
  if (optionPopup.processRender(renderer, mappedInput)) return;
  UiListActivity::render(std::move(lock));
}
