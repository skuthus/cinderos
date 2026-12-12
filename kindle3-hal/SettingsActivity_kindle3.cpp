#include "SettingsActivity.h"

#include <BlePageTurner.h>
#include <BoardConfig.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalDisplay.h>
#include <HalStorage.h>
#include <LibraryBuilder.h>
#include <Logging.h>
#include <Memory.h>
#include <WiFi.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <unistd.h>

#include "AboutActivity.h"
#include "BleSettingsActivity.h"
#include "ButtonRemapActivity.h"
#include "ClearCacheActivity.h"
#include "ClockSettingsActivity.h"
#include "CrossPointSettings.h"
#include "Kindle3FileFilter.h"
#include "Kindle3HiddenBooks.h"
#include "Kindle3PageCache.h"
#include "Kindle3Radio.h"
#include "Kindle3TextTone.h"
#include "KindleDeviceName.h"
#include "KindleUiFontSize.h"
#include "KindleUsbScreen.h"
#include "OnboardingActivity.h"
#include "ShortcutsActivity.h"
#include "activities/ActivityManager.h"
#include "activities/util/KeyboardEntryActivity.h"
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
#include "activities/util/IntervalSelectionActivity.h"
#include "components/UITheme.h"
#include "components/UIThemeTokens.h"
#include "components/UiAppHelpers.h"
#include "fontIds.h"
#include "util/PluginEvents.h"

namespace kindle3::progress {
void flushPending();
}

namespace fui = freeink::ui;

#ifdef KINDLE_PW1_NATIVE
namespace {
// Full-screen status line for Exit/Reboot, which leave the last frame up for many seconds otherwise.
void showPowerSessionMessage(const char* text) {
  RenderLock lock;
  renderer.clearScreen();
  renderer.drawCenteredText(UI_12_FONT_ID, renderer.getScreenHeight() / 2, text, true, EpdFontFamily::BOLD);
  renderer.displayBuffer(HalDisplay::FULL_REFRESH);
  display.waitRefreshComplete();
}
}  // namespace
#endif

namespace {

#ifdef KINDLE_PW5_NATIVE
constexpr const char* kCinderExtDir = "/mnt/us/extensions/crosspoint-pw5";
#else
constexpr const char* kCinderExtDir = "/mnt/us/extensions/crosspoint";
#endif

// Native/parallel boot marker: SysV rc5.d link on Kindle Keyboard 3 / DX, Upstart job on Paperwhite.
bool cinderEarlyBootInstalled() {
#ifdef KINDLE_PW5_NATIVE
  return access("/etc/upstart/crosspoint-autostart.conf", F_OK) == 0 &&
         (access("/mnt/us/extensions/crosspoint-pw5/native_boot", F_OK) == 0 ||
          access("/mnt/us/extensions/crosspoint-pw5/native_boot_trial", F_OK) == 0);
#elif defined(KINDLE_PW1_NATIVE)
  return access("/etc/upstart/crosspoint-autostart.conf", F_OK) == 0 &&
         access("/mnt/us/extensions/crosspoint/native_boot", F_OK) == 0;
#else
  return access("/etc/rc5.d/S01crosspoint-early", F_OK) == 0;
#endif
}
// Shared-list filtering for this board; false drops the row from the device UI
// (it stays in the shared list for the web settings API).
SettingsSection sectionFor(const SettingInfo& setting);

bool showOnDevice(const SettingInfo& setting) {
  if (sectionFor(setting) == SettingsSection::End || home_button::isSetting(setting.valuePtr)) return false;
  if (setting.valuePtr == &CrossPointSettings::uiTheme) return false;
  if (setting.valuePtr == &CrossPointSettings::sleepScreen) return false;
  if (setting.valuePtr == &CrossPointSettings::sleepScreenCoverMode ||
      setting.valuePtr == &CrossPointSettings::sleepScreenCoverFilter) {
    const uint8_t m = SETTINGS.sleepScreen;
    const bool usesImage = (m == CrossPointSettings::SLEEP_SCREEN_MODE::COVER ||
                            m == CrossPointSettings::SLEEP_SCREEN_MODE::CUSTOM ||
                            m == CrossPointSettings::SLEEP_SCREEN_MODE::COVER_CUSTOM);
    if (!usesImage) return false;
  }
  if (setting.valuePtr == &CrossPointSettings::fadingFix && !CrossPointSettings::fadingFixSupported()) return false;
  // Merged into the Text Settings screen.
  if (setting.category == StrId::STR_CAT_READER && setting.inTextSettings) return false;
  if (setting.valuePtr == &CrossPointSettings::pwrBtnFootnoteBack &&
      SETTINGS.shortPwrBtn != CrossPointSettings::SHORT_PWRBTN::FOOTNOTES &&
      !(CrossPointSettings::hasPowerDoubleClick() && SETTINGS.doublePwrBtn == CrossPointSettings::FOOTNOTES)) {
    return false;
  }
  return true;
}

// End = not a row here: other categories (KOReader Sync, Status Bar, ...)
// only group the web UI; their rows live on their own sub-screens.
SettingsSection sectionFor(const SettingInfo& setting) {
  if (setting.valuePtr == &CrossPointSettings::libraryUseMetadata ||
      setting.valuePtr == &CrossPointSettings::libraryRecentOpenedOnly ||
      setting.valuePtr == &CrossPointSettings::removeReadBooksFromRecents ||
      setting.valuePtr == &CrossPointSettings::moveFinishedToReadFolder ||
      setting.valuePtr == &CrossPointSettings::showHiddenFiles ||
      setting.valuePtr == &CrossPointSettings::showFileExtensions) {
    return SettingsSection::Library;
  }
  if (setting.valuePtr == &CrossPointSettings::sleepTimeoutMinutes) return SettingsSection::Display;
  if (setting.category == StrId::STR_CAT_DISPLAY) return SettingsSection::Display;
  if (setting.category == StrId::STR_CAT_READER) return SettingsSection::Reader;
  if (setting.category == StrId::STR_CAT_CONTROLS) return SettingsSection::Controls;
  if (setting.category == StrId::STR_CAT_SYSTEM) return SettingsSection::General;
  return SettingsSection::End;
}

// The shared long-press setting deliberately appears in both button groups.
bool belongsToControlsGroup(const SettingInfo& setting, ControlsGroup group) {
  const auto field = setting.valuePtr;
  const bool power =
      setting.key && (std::strcmp(setting.key, "shortPwrBtn") == 0 || std::strcmp(setting.key, "doublePwrBtn") == 0);
  const bool menu = setting.key && std::strcmp(setting.key, "longPressMenuFunction") == 0;
  const bool shared = field == &CrossPointSettings::longPressButtonBehavior;
  switch (group) {
    case ControlsGroup::Power:
      return power || field == &CrossPointSettings::pwrBtnFootnoteBack;
    case ControlsGroup::Front:
      return shared || menu || field == &CrossPointSettings::frontButtonFollowOrientation ||
             field == &CrossPointSettings::backShortToFileBrowser;
    case ControlsGroup::Side:
      return shared || field == &CrossPointSettings::sideButtonLayout ||
             field == &CrossPointSettings::sideButtonFollowOrientation;
    case ControlsGroup::Touch:
      return field == &CrossPointSettings::touchReaderControls || field == &CrossPointSettings::pageTurnGesture ||
             field == &CrossPointSettings::previousPageGesture || field == &CrossPointSettings::showReaderMenu;
    case ControlsGroup::Root:
      return !belongsToControlsGroup(setting, ControlsGroup::Power) &&
             !belongsToControlsGroup(setting, ControlsGroup::Front) &&
             !belongsToControlsGroup(setting, ControlsGroup::Side) &&
             !belongsToControlsGroup(setting, ControlsGroup::Touch);
  }
  return false;
}

// Device-only action rows added per section, beyond the shared list.
constexpr size_t EXTRA_ROWS_PER_SECTION = 12;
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

  const auto include = [this](const SettingInfo& setting) {
    return sectionFor(setting) == section && showOnDevice(setting) &&
           (section != SettingsSection::Controls || belongsToControlsGroup(setting, controlsGroup));
  };
  const size_t count = std::count_if(all.begin(), all.end(), include);
  settings.clear();
  settings.reserve(count + EXTRA_ROWS_PER_SECTION);

  const auto addAction = [this](SettingsSection target, StrId name, SettingAction action) {
    if (target == section) settings.push_back(SettingInfo::Action(name, action));
  };
  const auto addK3Action = [this](const char* key) {
    SettingInfo s = SettingInfo::Action(StrId::STR_NONE_OPT, SettingAction::None);
    s.key = key;
    settings.push_back(std::move(s));
  };

  // System (General): clean, compact single-page layout tailored for CinderOS on Kindle.
  if (section == SettingsSection::General) {
    addK3Action("k3DeviceName");
    if (halClock.isAvailable()) {
      addAction(SettingsSection::General, StrId::STR_CLOCK, SettingAction::ClockSettings);
    }
    addAction(SettingsSection::General, StrId::STR_LANGUAGE, SettingAction::Language);
    if (kindle3::keyboard_ui::isOnScreenKeyboardEnabled()) {
      addAction(SettingsSection::General, StrId::STR_KEYBOARD_LAYOUTS, SettingAction::KeyboardLayouts);
    }
  }
  addAction(SettingsSection::Reader, StrId::STR_TEXT_SETTINGS, SettingAction::TextSettings);
  addAction(SettingsSection::Reader, StrId::STR_MANAGE_FONTS, SettingAction::DownloadFonts);
  if (section == SettingsSection::Reader) {
    SettingInfo weightSetting = SettingInfo::DynamicEnum(
        StrId::STR_NONE_OPT, {}, []() -> uint8_t { return kindle3::text_tone::getWeight(); },
        [this](uint8_t idx) {
          if (idx >= kindle3::text_tone::kWeightCount) return;
          if (idx == kindle3::text_tone::getWeight()) return;
          RenderLock lock;
          kindle3::text_tone::setWeight(idx);
          kindle3::fonts::reloadReaderFontsForWeight(renderer);
        },
        "k3FontWeight", StrId::STR_CAT_READER);
    weightSetting.enumStringValues = kindle3::text_tone::weightOptionLabels();
    settings.push_back(std::move(weightSetting));

    SettingInfo contrastSetting = SettingInfo::DynamicEnum(
        StrId::STR_NONE_OPT, {}, []() -> uint8_t { return kindle3::text_tone::getContrast(); },
        [](uint8_t idx) {
          if (idx >= kindle3::text_tone::kContrastCount) return;
          kindle3::text_tone::setContrast(idx);
          kindle3::page_cache::invalidate();
        },
        "k3TextContrast", StrId::STR_CAT_READER);
    contrastSetting.enumStringValues = kindle3::text_tone::contrastOptionLabels();
    settings.push_back(std::move(contrastSetting));
  }
  if (section == SettingsSection::Controls) {
    if (controlsGroup == ControlsGroup::Root) {
      if (BoardConfig::hasHomeKey()) {
        addAction(section, StrId::STR_HOME_BUTTON, SettingAction::HomeButton);
      }
      const auto addGroup = [&](ControlsGroup group, StrId title, SettingAction action) {
        if (std::any_of(all.begin(), all.end(),
                        [&](const SettingInfo& setting) {
                          return sectionFor(setting) == section && showOnDevice(setting) &&
                                 belongsToControlsGroup(setting, group);
                        }) ||
            (group == ControlsGroup::Front && !BoardConfig::hasTouch())) {
          addAction(section, title, action);
        }
      };
      addGroup(ControlsGroup::Power, StrId::STR_POWER_BUTTON, SettingAction::ControlsPower);
      if (!BoardConfig::hasTouch()) {
        addGroup(ControlsGroup::Front, StrId::STR_FRONT_BUTTONS, SettingAction::ControlsFront);
      }
      addGroup(ControlsGroup::Side, StrId::STR_SIDE_BUTTONS, SettingAction::ControlsSide);
      addGroup(ControlsGroup::Touch, StrId::STR_TAPS_AND_GESTURES, SettingAction::ControlsTouch);
      settings.push_back(SettingInfo::DynamicEnum(
          StrId::STR_NONE_OPT, {StrId::STR_STATE_OFF, StrId::STR_STATE_ON},
          []() -> uint8_t { return kindle3::volume_keys::isPageTurnEnabled() ? 1 : 0; },
          [](uint8_t val) { kindle3::volume_keys::setPageTurnEnabled(val != 0); },
          "k3VolumePageTurn", StrId::STR_CAT_CONTROLS));
      addK3Action("k3Shortcuts");
    } else if (controlsGroup == ControlsGroup::Front && !BoardConfig::hasTouch()) {
      addAction(section, StrId::STR_REMAP_FRONT_BUTTONS, SettingAction::RemapFrontButtons);
    }
  }

  if (section == SettingsSection::Display) {
    addAction(SettingsSection::Display, StrId::STR_UI_FONT, SettingAction::UiFont);
    SettingInfo uiSize = SettingInfo::DynamicEnum(
        StrId::STR_FONT_SIZE, {}, []() -> uint8_t { return static_cast<uint8_t>(kindle3::uifont::getSizeIndex()); },
        [this](uint8_t idx) {
          if (idx >= kindle3::uifont::kSelectableCount) return;
          const uint8_t newPt = kindle3::uifont::kSelectableSizes[idx];
          if (newPt == kindle3::uifont::getSize()) return;
          RenderLock lock;
          kindle3::uifont::setSize(newPt);
          sdFontSystem.applyUiFont(renderer, SETTINGS.uiFontFamilyName);
          resetUi();
        },
        "uiFontSize", StrId::STR_CAT_DISPLAY);
    uiSize.enumStringValues = kindle3::uifont::sizeOptionLabels();
    settings.push_back(std::move(uiSize));

    settings.push_back(SettingInfo::DynamicEnum(
        StrId::STR_KEYBOARD_LAYOUTS, {StrId::STR_STATE_OFF, StrId::STR_STATE_ON},
        []() -> uint8_t { return kindle3::keyboard_ui::isOnScreenKeyboardEnabled() ? 1 : 0; },
        [](uint8_t val) { kindle3::keyboard_ui::setOnScreenKeyboardEnabled(val != 0); },
        "onScreenKeyboard", StrId::STR_CAT_DISPLAY));

    SettingInfo sleepPicker = SettingInfo::DynamicEnum(
        StrId::STR_SLEEP_SCREEN, {},
        []() -> uint8_t {
          switch (SETTINGS.sleepScreen) {
            case CrossPointSettings::SLEEP_SCREEN_MODE::COVER:
            case CrossPointSettings::SLEEP_SCREEN_MODE::COVER_CUSTOM:
            case CrossPointSettings::SLEEP_SCREEN_MODE::COVER_TRANSPARENT:
              return 1;
            case CrossPointSettings::SLEEP_SCREEN_MODE::CUSTOM:
            case CrossPointSettings::SLEEP_SCREEN_MODE::TRANSPARENT_CUSTOM:
              return 2;
            case CrossPointSettings::SLEEP_SCREEN_MODE::BLANK:
              return 3;
            default:
              return 0;
          }
        },
        [](uint8_t idx) {
          switch (idx) {
            case 1:
              SETTINGS.sleepScreen = CrossPointSettings::SLEEP_SCREEN_MODE::COVER;
              break;
            case 2:
              SETTINGS.sleepScreen = CrossPointSettings::SLEEP_SCREEN_MODE::CUSTOM;
              Storage.mkdir("/sleep");
              break;
            case 3:
              SETTINGS.sleepScreen = CrossPointSettings::SLEEP_SCREEN_MODE::BLANK;
              break;
            default:
              SETTINGS.sleepScreen = CrossPointSettings::SLEEP_SCREEN_MODE::DARK;
              break;
          }
        },
        "k3SleepScreen", StrId::STR_CAT_DISPLAY);
    sleepPicker.enumStringValues = {"Vortex", "Book Cover", "Custom (/sleep/)", "Blank"};
    settings.push_back(std::move(sleepPicker));
  }

  for (auto& setting : all) {
    if (!include(setting)) continue;
    if (section == SettingsSection::Controls && setting.valuePtr == &CrossPointSettings::longPressButtonBehavior) {
      setting.nameId = StrId::STR_PAGE_TURN_LONG_PRESS;
    }
    settings.push_back(std::move(setting));
  }

  if (section == SettingsSection::Controls && controlsGroup == ControlsGroup::Front) {
    for (const char* key : {"longPressButtonBehavior", "longPressMenuFunction"}) {
      const auto row = std::find_if(settings.begin(), settings.end(), [key](const SettingInfo& setting) {
        return setting.key && std::strcmp(setting.key, key) == 0;
      });
      if (row != settings.end()) std::rotate(row, row + 1, settings.end());
    }
  }

  addAction(SettingsSection::Reader, StrId::STR_CUSTOMISE_STATUS_BAR, SettingAction::CustomiseStatusBar);
  addAction(SettingsSection::Reader, StrId::STR_CLEAR_READING_CACHE, SettingAction::ClearCache);

  if (section == SettingsSection::Library) {
    addK3Action("k3ShowAllFiles");
    addK3Action("k3ViewHiddenBooks");
    addK3Action("k3UnhideAllBooks");
  }
  addAction(SettingsSection::Library, StrId::STR_LIBRARY_REBUILD, SettingAction::RefreshLibrary);

  if (section == SettingsSection::Network) {
    SettingInfo wifiToggle = SettingInfo::Action(StrId::STR_NONE_OPT, SettingAction::None);
    wifiToggle.key = "k3WifiToggle";
    settings.push_back(std::move(wifiToggle));
  }
  addAction(SettingsSection::Network, StrId::STR_WIFI_NETWORKS, SettingAction::Network);
  if (bleturner::status().compiledIn) {
    addAction(SettingsSection::Network, StrId::STR_BT_PAGE_TURNER, SettingAction::Bluetooth);
  }
  addAction(SettingsSection::Network, StrId::STR_KOREADER_SYNC, SettingAction::KOReaderSync);
  addAction(SettingsSection::Network, StrId::STR_OPDS_SERVERS, SettingAction::OPDSBrowser);
  addAction(SettingsSection::Network, StrId::STR_PLUGINS, SettingAction::Plugins);

  // Device lifecycle & system controls (ESP32 OTA Check for Updates / SD Firmware Update omitted on Kindle).
  if (section == SettingsSection::General) {
    addK3Action("k3UsbDriveMode");
    addK3Action("k3ParallelBoot");
    addK3Action("k3PowerSession");
    addK3Action("k3ResetUninstall");
  }
  addAction(SettingsSection::General, StrId::STR_ABOUT, SettingAction::About);
  rebuildRowItems();
}

SettingsActivity::SettingsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                   const SettingsSection section, const ControlsGroup controlsGroup)
    : UiListActivity("Settings", renderer, mappedInput), section(section), controlsGroup(controlsGroup) {}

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
    if (settings[i].key && std::strcmp(settings[i].key, "uiFontSize") == 0) {
      item.label = "UI Font Size";
    } else if (settings[i].key && std::strcmp(settings[i].key, "onScreenKeyboard") == 0) {
      item.label = "On-Screen Keyboard";
    } else if (settings[i].key && std::strcmp(settings[i].key, "k3FontWeight") == 0) {
      item.label = "Font Weight";
    } else if (settings[i].key && std::strcmp(settings[i].key, "k3TextContrast") == 0) {
      item.label = "Text Contrast";
    } else if (settings[i].key && std::strcmp(settings[i].key, "k3WifiToggle") == 0) {
      item.label = "Wi-Fi";
    } else if (settings[i].key && std::strcmp(settings[i].key, "k3DeviceName") == 0) {
      item.label = "Device Name";
    } else if (settings[i].key && std::strcmp(settings[i].key, "k3ShowAllFiles") == 0) {
      item.label = "Show All Files";
    } else if (settings[i].key && std::strcmp(settings[i].key, "k3ViewHiddenBooks") == 0) {
      item.label = "View Hidden Books";
    } else if (settings[i].key && std::strcmp(settings[i].key, "k3UnhideAllBooks") == 0) {
      item.label = "Unhide All Books";
    } else if (settings[i].key && std::strcmp(settings[i].key, "k3ParallelBoot") == 0) {
      item.label = "Parallel Boot";
    } else if (settings[i].key && std::strcmp(settings[i].key, "k3UsbDriveMode") == 0) {
      item.label = "USB Drive Mode";
    } else if (settings[i].key && std::strcmp(settings[i].key, "k3PowerSession") == 0) {
      item.label = "Power & Session";
    } else if (settings[i].key && std::strcmp(settings[i].key, "k3ResetUninstall") == 0) {
      item.label = "Reset & Uninstall";
    } else if (settings[i].key && std::strcmp(settings[i].key, "k3VolumePageTurn") == 0) {
      item.label = "Volume Keys Turn Pages";
    } else if (settings[i].key && std::strcmp(settings[i].key, "k3Shortcuts") == 0) {
      item.label = "Keyboard Shortcuts";
    } else if (settings[i].key && std::strcmp(settings[i].key, "k3SleepScreen") == 0) {
      item.label = "Sleep Screen";
    } else {
      item.label = I18N.get(settings[i].nameId);
    }
    item.actionValue = static_cast<int16_t>(i);
    rowItems_.push_back(item);
  }
}

const char* SettingsActivity::headerTitle() const {
  switch (controlsGroup) {
    case ControlsGroup::Power:
      return tr(STR_POWER_BUTTON);
    case ControlsGroup::Front:
      return tr(STR_FRONT_BUTTONS);
    case ControlsGroup::Side:
      return tr(STR_SIDE_BUTTONS);
    case ControlsGroup::Touch:
      return tr(STR_TAPS_AND_GESTURES);
    case ControlsGroup::Root:
      break;
  }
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

void SettingsActivity::applyUiSettingChange(uint8_t CrossPointSettings::* valuePtr) {
  // Theme changes take effect immediately, on this screen — reload the theme
  // and re-derive the app's tokens so the very next repaint is in the new look.
  if (valuePtr != &CrossPointSettings::uiTheme) {
    return;
  }
  UITheme::getInstance().reload();
  // Re-derive the shared tokens for the new look; the gate stays closed until
  // the repaint that rebuilds the interaction table in the new layout.
  resetUi();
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

  // Open CinderOS Keyboard Shortcuts reference card (Settings -> Controls)
  if (setting.key && std::strcmp(setting.key, "k3Shortcuts") == 0) {
    if (auto sc = makeUniqueNoThrow<ShortcutsActivity>(renderer, mappedInput)) {
      startActivityForResult(std::move(sc), [this](const ActivityResult&) { requestUpdate(); });
    }
    return;
  }

  // Hardware Wi-Fi radio On/Off toggle (Settings -> Network)
  if (setting.key && std::strcmp(setting.key, "k3WifiToggle") == 0) {
    const bool nextOn = !kindle3::radio::isRadioEnabled();
    kindle3::radio::setRadioEnabled(nextOn);
    requestUpdate();
    return;
  }

  // Toggle showing non-ebook formats & Kindle system folders in Library / File Browser
  if (setting.key && std::strcmp(setting.key, "k3ShowAllFiles") == 0) {
    const bool nextVal = !kindle3::file_filter::isShowAllFiles();
    kindle3::file_filter::setShowAllFiles(nextVal);
    library::markLibraryIndexDirty();
    requestUpdate();
    return;
  }

  // View hidden books list (select any hidden book to unhide it)
  if (setting.key && std::strcmp(setting.key, "k3ViewHiddenBooks") == 0) {
    const auto hidden = kindle3::hidden_books::listHidden();
    if (hidden.empty()) {
      static constexpr const char* kOk[] = {"OK"};
      optionPopup.showMessage(
          "Hidden Books",
          "No hidden books. Press Menu or hold Select on any book in Home or Library to hide it, or Shift+H to reveal.",
          kOk, 1, 0, nullptr);
      requestUpdate();
      return;
    }
    std::vector<std::string> labels;
    labels.reserve(hidden.size() + 1);
    for (const auto& p : hidden) {
      labels.push_back(kindle3::hidden_books::displayTitleForPath(p));
    }
    if (hidden.size() > 1) {
      labels.emplace_back("Unhide All");
    }
    std::vector<const char*> ptrs;
    ptrs.reserve(labels.size());
    for (const auto& l : labels) ptrs.push_back(l.c_str());
    optionPopup.show("Hidden Books", "Select a book to unhide", ptrs.data(), static_cast<int>(ptrs.size()), 0,
                     [this, hidden](int idx) {
                       if (idx < 0) return;
                       if (static_cast<size_t>(idx) < hidden.size()) {
                         kindle3::hidden_books::unhide(hidden[static_cast<size_t>(idx)]);
                       } else {
                         kindle3::hidden_books::unhideAll();
                       }
                       requestUpdate();
                     });
    requestUpdate();
    return;
  }

  // Unhide all hidden books at once
  if (setting.key && std::strcmp(setting.key, "k3UnhideAllBooks") == 0) {
    const size_t n = kindle3::hidden_books::hiddenCount();
    if (n == 0) {
      static constexpr const char* kOk[] = {"OK"};
      optionPopup.showMessage("Hidden Books", "There are no hidden books.", kOk, 1, 0, nullptr);
      requestUpdate();
      return;
    }
    std::string title = "Unhide all " + std::to_string(n) + (n == 1 ? " book?" : " books?");
    static constexpr const char* kOpts[] = {"Unhide All", "Cancel"};
    optionPopup.show(title.c_str(), kOpts, 2, 0, [this](int idx) {
      if (idx == 0) {
        kindle3::hidden_books::unhideAll();
        requestUpdate();
      }
    });
    requestUpdate();
    return;
  }

  // Toggle Early Parallel Boot (launches CinderOS at S01 while stock rc5.d boots in background)
  if (setting.key && std::strcmp(setting.key, "k3ParallelBoot") == 0) {
    const bool currentlyOn = cinderEarlyBootInstalled();
    if (currentlyOn) {
      static constexpr const char* kOpts[] = {"Disable Parallel Boot", "Cancel"};
      optionPopup.show("Disable Early Parallel Boot?", kOpts, 2, 0, [this](int idx) {
        if (idx != 0) return;
        const std::string cmd = std::string("/bin/sh ") + kCinderExtDir + "/bin/autostart-ctl.sh disable-early >/dev/null 2>&1";
        std::system(cmd.c_str());
        requestUpdate();
      });
    } else {
      static constexpr const char* kOpts[] = {"Enable Parallel Boot", "Cancel"};
      optionPopup.show("Start CinderOS Early (S01)?", kOpts, 2, 0, [this](int idx) {
        if (idx != 0) return;
        const std::string cmd = std::string("/bin/sh ") + kCinderExtDir + "/bin/autostart-ctl.sh enable-early >/dev/null 2>&1";
        std::system(cmd.c_str());
        requestUpdate();
      });
    }
    requestUpdate();
    return;
  }

  // Direct USB Drive Mode & power/session controls (Settings -> System)
  if (setting.key && std::strcmp(setting.key, "k3DeviceName") == 0) {
    startActivityForResult(
        std::make_unique<KeyboardEntryActivity>(renderer, mappedInput, "Device Name", kindle3::device_name::get(),
                                                kindle3::device_name::kMaxLength, InputType::Text),
        [this](const ActivityResult& result) {
          if (!result.isCancelled) {
            const auto& kb = std::get<KeyboardResult>(result.data);
            kindle3::device_name::set(kb.text);
          }
          requestUpdate();
        });
    return;
  }
  if (setting.key && std::strcmp(setting.key, "k3UsbDriveMode") == 0) {
    static constexpr const char* kOpts[] = {"Enter USB Mode", "Cancel"};
    optionPopup.show("Enter USB Drive Mode?", kOpts, 2, 0, [](int idx) {
      if (idx != 0) return;
      kindle3::usb_ui::enterUsbDriveMode();
    });
    requestUpdate();
    return;
  }
  if (setting.key && std::strcmp(setting.key, "k3PowerSession") == 0) {
    static constexpr const char* kPowerOpts[] = {"Restart CinderOS", "Exit to Kindle OS", "Reboot Kindle",
                                                 "Power Down"};
    optionPopup.show("Power & Session", kPowerOpts, 4, 0, [this](int idx) {
      if (idx == 0) {
        SETTINGS.saveToFile();
        sync();
        _exit(44);
      } else if (idx == 1) {
#ifdef KINDLE_PW1_NATIVE
        // The stock UI takes ~30 s to cold-start: save progress and say what is happening.
        kindle3::progress::flushPending();
        SETTINGS.saveToFile();
        showPowerSessionMessage("Starting Kindle OS...");
#else
        SETTINGS.saveToFile();
#endif
        sync();
        _exit(0);
      } else if (idx == 2) {
        kindle3::progress::flushPending();
        SETTINGS.saveToFile();
#ifdef KINDLE_PW1_NATIVE
        showPowerSessionMessage("Restarting...");
#endif
        sync();
        _exit(45);
      } else if (idx == 3) {
        kindle3::progress::flushPending();
        SETTINGS.saveToFile();
        {
          RenderLock lock;
          renderer.clearScreen();
          renderer.drawCenteredText(UI_12_FONT_ID, renderer.getScreenHeight() / 2, "Powering off...", true,
                                    EpdFontFamily::BOLD);
          renderer.displayBuffer(HalDisplay::FULL_REFRESH);
          display.waitRefreshComplete();
        }
        sync();
        _exit(46);
      }
    });
    requestUpdate();
    return;
  }
  if (setting.key && std::strcmp(setting.key, "k3ResetUninstall") == 0) {
    static constexpr const char* kResetOpts[] = {"Run Welcome Setup", "Restore Stock (Keep Files)",
                                                 "Full Uninstall (Keep Jailbreak)",
                                                 "Full Uninstall + Remove Jailbreak"};
#ifdef KINDLE_PW1_NATIVE
    // Paperwhite: CinderOS never removes the WinterBreak jailbreak itself, so the last option is hidden.
    constexpr int kResetOptCount = 3;
#else
    constexpr int kResetOptCount = 4;
#endif
    optionPopup.show("Reset & Uninstall", "Your books & notes are never deleted", kResetOpts, kResetOptCount, 0,
                     [this](int idx) {
      if (idx == 0) {
        extern ActivityManager activityManager;
        kindle3::onboarding::ensureWelcomeGuideInstalled();
        if (auto onboard = makeUniqueNoThrow<OnboardingActivity>(renderer, mappedInput)) {
          activityManager.replaceActivity(std::move(onboard));
        }
        return;
      }
      if (idx < 1 || idx > 3) return;
      const char* confirmTitle = (idx == 3) ? "Remove CinderOS & Jailbreak?"
                                            : ((idx == 2) ? "Full Uninstall CinderOS?" : "Restore Stock Kindle OS?");
      const char* confirmSub = (idx == 3) ? "Restores 100% factory stock. Books & notes stay safe."
                                          : ((idx == 2) ? "Removes CinderOS app & hooks. Books & notes stay safe."
                                                        : "Disables Parallel Boot & reboots to Stock Kindle OS.");
      const char* confirmBtn = (idx == 3) ? "Remove Both & Reboot"
                                          : ((idx == 2) ? "Uninstall & Reboot" : "Restore Stock & Reboot");
      const char* cOpts[] = {confirmBtn, "Cancel"};
      optionPopup.show(confirmTitle, confirmSub, cOpts, 2, 1, [this, idx](int cIdx) {
        if (cIdx != 0) return;
        kindle3::progress::flushPending();
        SETTINGS.saveToFile();
        {
          RenderLock lock;
          renderer.clearScreen();
          const int cy = renderer.getScreenHeight() / 2;
          renderer.drawCenteredText(
              UI_12_FONT_ID, cy - 18,
              idx == 3 ? "Restoring Factory Stock OS..." : "Restoring Stock Kindle OS...", true, EpdFontFamily::BOLD);
          renderer.drawCenteredText(SMALL_FONT_ID, cy + 20, "Rebooting into Amazon Kindle OS");
          renderer.displayBuffer(HalDisplay::FULL_REFRESH);
          display.waitRefreshComplete();
        }
        const char* subcmd = (idx == 3) ? "uninstall-factory" : (idx == 2 ? "uninstall-full" : "uninstall");
        const std::string cmd =
            std::string("/bin/sh ") + kCinderExtDir + "/bin/autostart-ctl.sh " + subcmd + " >/dev/null 2>&1";
        std::system(cmd.c_str());
        sync();
        _exit(45);
      });
      requestUpdate();
    });
    requestUpdate();
    return;
  }

  const bool sleepScreenChanged = setting.valuePtr == &CrossPointSettings::sleepScreen ||
                                  (setting.key && std::strcmp(setting.key, "k3SleepScreen") == 0);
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
      auto onSelect = [this, valuePtr, sleepScreenChanged, quickResumeTimeoutChanged](int idx) {
        SETTINGS.*valuePtr = idx;
        syncQuickResumeTimeoutForSleepScreen(sleepScreenChanged, quickResumeTimeoutChanged);
        SETTINGS.saveToFile();
        rebuildSettings();
        applyUiSettingChange(valuePtr);
      };
      if (valuePtr == &CrossPointSettings::uiTheme) {
        std::vector<std::string> themeOpts;
        themeOpts.reserve(enumLabels.size());
        for (size_t i = 0; i < enumLabels.size(); ++i) {
          themeOpts.emplace_back(i == CrossPointSettings::LYRA ? "Editorial" : I18N.get(enumLabels[i]));
        }
        optionPopup.show(setting.nameId, std::move(themeOpts), currentValue, std::move(onSelect));
      } else {
        optionPopup.show(setting.nameId, enumLabels.data(), static_cast<int>(enumLabels.size()), currentValue,
                         std::move(onSelect));
      }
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
        if (setting.key &&
            (std::strcmp(setting.key, "k3FontWeight") == 0 || std::strcmp(setting.key, "k3TextContrast") == 0 ||
             std::strcmp(setting.key, "k3SleepScreen") == 0)) {
          const char* title = (std::strcmp(setting.key, "k3FontWeight") == 0)
                                  ? "Font Weight"
                                  : ((std::strcmp(setting.key, "k3TextContrast") == 0) ? "Text Contrast"
                                                                                       : "Sleep Screen");
          std::vector<const char*> ptrs;
          ptrs.reserve(setting.enumStringValues.size());
          for (const auto& s : setting.enumStringValues) ptrs.push_back(s.c_str());
          optionPopup.show(title, ptrs.data(), static_cast<int>(ptrs.size()), cur, std::move(onSelect));
        } else {
          optionPopup.show(setting.nameId, setting.enumStringValues, cur, std::move(onSelect));
        }
      } else {
        const auto enumLabels = setting.enumLabels();
        optionPopup.show(setting.nameId, enumLabels.data(), static_cast<int>(enumLabels.size()), cur,
                         std::move(onSelect));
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
      case SettingAction::ControlsPower:
      case SettingAction::ControlsFront:
      case SettingAction::ControlsSide:
      case SettingAction::ControlsTouch: {
        ControlsGroup group = ControlsGroup::Root;
        switch (setting.action) {
          case SettingAction::ControlsPower:
            group = ControlsGroup::Power;
            break;
          case SettingAction::ControlsFront:
            group = ControlsGroup::Front;
            break;
          case SettingAction::ControlsSide:
            group = ControlsGroup::Side;
            break;
          case SettingAction::ControlsTouch:
            group = ControlsGroup::Touch;
            break;
          default:
            break;  // Only the four group actions reach this branch.
        }
        // The activity stack owns the child until Back returns to this menu.
        auto activity = makeUniqueNoThrow<SettingsActivity>(renderer, mappedInput, SettingsSection::Controls, group);
        if (!activity) {
          LOG_ERR("SET", "OOM: Controls settings (%u bytes)", static_cast<unsigned>(sizeof(SettingsActivity)));
          return;
        }
        startActivityForResult(std::move(activity), [this](const ActivityResult&) { requestUpdate(); });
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
      case SettingAction::CheckForUpdates:
        startActivityForResult(std::make_unique<OtaUpdateActivity>(renderer, mappedInput), resultHandler);
        break;
      case SettingAction::SdFirmwareUpdate:
        startActivityForResult(std::make_unique<SdFirmwareUpdateActivity>(renderer, mappedInput), resultHandler);
        break;
      case SettingAction::DownloadFonts:
        startActivityForResult(std::make_unique<FontDownloadActivity>(renderer, mappedInput),
                               [this](const ActivityResult&) {
                                 SETTINGS.saveToFile();
                                 rebuildSettings();
                               });
        break;
      case SettingAction::TextSettings:
        startActivityForResult(std::make_unique<TextSettingsActivity>(renderer, mappedInput, &sdFontSystem.registry(),
                                                                      TextSettingsActivity::Tab::Family),
                               [this](const ActivityResult&) {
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
  applyUiSettingChange(valuePtr);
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

std::string SettingsActivity::settingValueText(const SettingInfo& setting) {
  if (setting.key && std::strcmp(setting.key, "uiFontSize") == 0) {
    return std::to_string(kindle3::uifont::getSize()) + " pt";
  }
  if (setting.key && std::strcmp(setting.key, "k3WifiToggle") == 0) {
    return kindle3::radio::radioStatusSummary();
  }
  if (setting.key && std::strcmp(setting.key, "k3DeviceName") == 0) {
    return kindle3::device_name::get();
  }
  if (setting.key && std::strcmp(setting.key, "k3ShowAllFiles") == 0) {
    return kindle3::file_filter::isShowAllFiles() ? tr(STR_STATE_ON) : tr(STR_STATE_OFF);
  }
  if (setting.key && std::strcmp(setting.key, "k3ViewHiddenBooks") == 0) {
    const size_t n = kindle3::hidden_books::hiddenCount();
    return n == 0 ? "None" : std::to_string(n);
  }
  if (setting.key && std::strcmp(setting.key, "k3UnhideAllBooks") == 0) {
    const size_t n = kindle3::hidden_books::hiddenCount();
    return n == 0 ? "None" : (std::to_string(n) + " hidden");
  }
  if (setting.key && std::strcmp(setting.key, "k3ParallelBoot") == 0) {
    return cinderEarlyBootInstalled() ? tr(STR_STATE_ON) : tr(STR_STATE_OFF);
  }
  if (setting.action == SettingAction::UiFont) {
    const char* name = sdFontSystem.activeUiFontName();
    return name[0] == '\0' ? tr(STR_DEFAULT_VALUE) : name;
  }
  if (setting.action == SettingAction::Plugins) return SETTINGS.pluginsEnabled ? tr(STR_ENABLED) : tr(STR_DISABLED);
  if (setting.type == SettingType::ENUM && setting.valuePtr != nullptr) {
    // Guard like the valueGetter branch below: a corrupt/migrated settings
    // byte must not index past the enum table.
    const uint8_t value = SETTINGS.*(setting.valuePtr);
    const auto enumLabels = setting.enumLabels();
    if (value >= enumLabels.size()) return "";
    if (setting.valuePtr == &CrossPointSettings::uiTheme && value == CrossPointSettings::LYRA) {
      return "Editorial";
    }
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
      (settings[selected].type == SettingType::ACTION || settings[selected].nameId == StrId::STR_TIME_TO_SLEEP);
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
