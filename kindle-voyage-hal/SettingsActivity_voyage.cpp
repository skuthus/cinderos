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
#include <unistd.h>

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
#include "KindleUiFontSize.h"
#include "VoyageFileFilter.h"
#include "VoyageTextTone.h"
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

namespace fui = freeink::ui;

namespace {
SettingsSection sectionFor(const SettingInfo& setting);

std::string runVoyageSshCtl(const char* arg) {
  const char* script = (access("/var/tmp/crosspoint-ssh-ctl.sh", X_OK) == 0)
                           ? "/var/tmp/crosspoint-ssh-ctl.sh"
                           : "/mnt/us/extensions/crosspoint/bin/ssh-ctl.sh";
  char cmd[256];
  std::snprintf(cmd, sizeof(cmd), "/bin/sh %s %s 2>/dev/null", script, arg ? arg : "status");
  FILE* p = popen(cmd, "r");
  if (!p) return "OFF";
  char buf[128] = {};
  if (fgets(buf, sizeof(buf), p) == nullptr) buf[0] = '\0';
  pclose(p);
  std::string out(buf);
  while (!out.empty() && (out.back() == '\n' || out.back() == '\r' || out.back() == ' ')) out.pop_back();
  return out.empty() ? "OFF" : out;
}

std::string formatVoyageSshStatus(const std::string& raw) {
  if (raw.rfind("ON ", 0) == 0 && raw.size() > 3) {
    return "On (" + raw.substr(3) + ")";
  }
  if (raw == "ON") return "On (:2222)";
  return "Off";
}

bool showOnDevice(const SettingInfo& setting) {
  if (sectionFor(setting) == SettingsSection::End || home_button::isSetting(setting.valuePtr)) return false;
  if (setting.valuePtr == &CrossPointSettings::fadingFix && !CrossPointSettings::fadingFixSupported()) return false;
  if (setting.category == StrId::STR_CAT_READER && setting.inTextSettings) return false;
  if (setting.valuePtr == &CrossPointSettings::pwrBtnFootnoteBack &&
      SETTINGS.shortPwrBtn != CrossPointSettings::SHORT_PWRBTN::FOOTNOTES &&
      !(CrossPointSettings::hasPowerDoubleClick() && SETTINGS.doublePwrBtn == CrossPointSettings::FOOTNOTES)) {
    return false;
  }
  return true;
}

SettingsSection sectionFor(const SettingInfo& setting) {
  if (setting.valuePtr == &CrossPointSettings::libraryUseMetadata ||
      setting.valuePtr == &CrossPointSettings::libraryRecentOpenedOnly ||
      setting.valuePtr == &CrossPointSettings::removeReadBooksFromRecents ||
      setting.valuePtr == &CrossPointSettings::moveFinishedToReadFolder) {
    return SettingsSection::Library;
  }
  if (setting.valuePtr == &CrossPointSettings::sleepTimeoutMinutes) return SettingsSection::Display;
  if (setting.category == StrId::STR_CAT_DISPLAY) return SettingsSection::Display;
  if (setting.category == StrId::STR_CAT_READER) return SettingsSection::Reader;
  if (setting.category == StrId::STR_CAT_CONTROLS) return SettingsSection::Controls;
  if (setting.category == StrId::STR_CAT_SYSTEM) return SettingsSection::General;
  return SettingsSection::End;
}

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

constexpr size_t EXTRA_ROWS_PER_SECTION = 6;
}  // namespace

void SettingsActivity::rebuildSettings() {
  sdFontSystem.refreshIfDirty();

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

  addAction(SettingsSection::General, StrId::STR_LANGUAGE, SettingAction::Language);
  addAction(SettingsSection::General, StrId::STR_KEYBOARD_LAYOUTS, SettingAction::KeyboardLayouts);
  addAction(SettingsSection::Reader, StrId::STR_TEXT_SETTINGS, SettingAction::TextSettings);
  addAction(SettingsSection::Reader, StrId::STR_MANAGE_FONTS, SettingAction::DownloadFonts);
  if (section == SettingsSection::Reader) {
    SettingInfo weightSetting = SettingInfo::DynamicEnum(
        StrId::STR_NONE_OPT, {}, []() -> uint8_t { return kindle_voyage::text_tone::getWeight(); },
        [this](uint8_t idx) {
          if (idx >= kindle_voyage::text_tone::kWeightCount) return;
          if (idx == kindle_voyage::text_tone::getWeight()) return;
          RenderLock lock;
          kindle_voyage::text_tone::setWeight(idx);
          kindle_voyage::fonts::reloadReaderFontsForWeight(renderer);
        },
        "voyageFontWeight", StrId::STR_CAT_READER);
    weightSetting.enumStringValues = kindle_voyage::text_tone::weightOptionLabels();
    settings.push_back(std::move(weightSetting));

    SettingInfo contrastSetting = SettingInfo::DynamicEnum(
        StrId::STR_NONE_OPT, {}, []() -> uint8_t { return kindle_voyage::text_tone::getContrast(); },
        [](uint8_t idx) {
          if (idx >= kindle_voyage::text_tone::kContrastCount) return;
          kindle_voyage::text_tone::setContrast(idx);
        },
        "voyageTextContrast", StrId::STR_CAT_READER);
    contrastSetting.enumStringValues = kindle_voyage::text_tone::contrastOptionLabels();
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
    } else if (controlsGroup == ControlsGroup::Front && !BoardConfig::hasTouch()) {
      addAction(section, StrId::STR_REMAP_FRONT_BUTTONS, SettingAction::RemapFrontButtons);
    }
  }

  for (auto& setting : all) {
    if (!include(setting)) continue;
    if (section == SettingsSection::Controls && setting.valuePtr == &CrossPointSettings::longPressButtonBehavior) {
      setting.nameId = StrId::STR_PAGE_TURN_LONG_PRESS;
    }
    const bool isUiTheme = setting.nameId == StrId::STR_UI_THEME;
    settings.push_back(std::move(setting));
    if (isUiTheme) {
      addAction(SettingsSection::Display, StrId::STR_UI_FONT, SettingAction::UiFont);
      if (section == SettingsSection::Display) {
        // Same UI Font Size setting as Kindle Keyboard 3 (no On-Screen Keyboard toggle on touch Voyage).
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
      }
    }
  }

  if (section == SettingsSection::Controls && controlsGroup == ControlsGroup::Front) {
    for (const char* key : {"longPressButtonBehavior", "longPressMenuFunction"}) {
      const auto row = std::find_if(settings.begin(), settings.end(), [key](const SettingInfo& setting) {
        return setting.key && std::strcmp(setting.key, key) == 0;
      });
      if (row != settings.end()) std::rotate(row, row + 1, settings.end());
    }
  }

  if (halClock.isAvailable()) {
    addAction(SettingsSection::General, StrId::STR_CLOCK, SettingAction::ClockSettings);
  }
  addAction(SettingsSection::Reader, StrId::STR_CUSTOMISE_STATUS_BAR, SettingAction::CustomiseStatusBar);
  addAction(SettingsSection::Reader, StrId::STR_CLEAR_READING_CACHE, SettingAction::ClearCache);

  if (section == SettingsSection::Library) {
    SettingInfo kindleBooksToggle = SettingInfo::Action(StrId::STR_NONE_OPT, SettingAction::None);
    kindleBooksToggle.key = "voyageShowKindleBooks";
    settings.push_back(std::move(kindleBooksToggle));

    SettingInfo kindleStoreAction = SettingInfo::Action(StrId::STR_NONE_OPT, SettingAction::None);
    kindleStoreAction.key = "voyageOpenKindleStore";
    settings.push_back(std::move(kindleStoreAction));
  }
  addAction(SettingsSection::Library, StrId::STR_LIBRARY_REBUILD, SettingAction::RefreshLibrary);

  if (section == SettingsSection::Network) {
    SettingInfo wifiToggle = SettingInfo::Action(StrId::STR_NONE_OPT, SettingAction::None);
    wifiToggle.key = "voyageWifiToggle";
    settings.push_back(std::move(wifiToggle));
  }
  addAction(SettingsSection::Network, StrId::STR_WIFI_NETWORKS, SettingAction::Network);
  if (section == SettingsSection::Network) {
    SettingInfo sshSetting = SettingInfo::Action(StrId::STR_NONE_OPT, SettingAction::None);
    sshSetting.key = "voyageSshServer";
    settings.push_back(std::move(sshSetting));
  }
  if (bleturner::status().compiledIn) {
    addAction(SettingsSection::Network, StrId::STR_BT_PAGE_TURNER, SettingAction::Bluetooth);
  }
  addAction(SettingsSection::Network, StrId::STR_KOREADER_SYNC, SettingAction::KOReaderSync);
  addAction(SettingsSection::Network, StrId::STR_OPDS_SERVERS, SettingAction::OPDSBrowser);
  addAction(SettingsSection::Network, StrId::STR_PLUGINS, SettingAction::Plugins);

  if (!BoardConfig::isPicco()) {
    addAction(SettingsSection::General, StrId::STR_CHECK_UPDATES, SettingAction::CheckForUpdates);
    addAction(SettingsSection::General, StrId::STR_SD_FIRMWARE_UPDATE, SettingAction::SdFirmwareUpdate);
  }
  if (section == SettingsSection::General) {
    auto addVoyagePowerAction = [this](const char* key) {
      SettingInfo s = SettingInfo::Action(StrId::STR_NONE_OPT, SettingAction::None);
      s.key = key;
      settings.push_back(std::move(s));
    };
    addVoyagePowerAction("voyageShowAllFiles");
    addVoyagePowerAction("voyageRestartCrossPoint");
    addVoyagePowerAction("voyageExitToKindle");
    addVoyagePowerAction("voyageRebootKindle");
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

void SettingsActivity::rebuildRowItems() {
  rowValues_.assign(settings.size(), std::string());
  rowItems_.clear();
  rowItems_.reserve(settings.size());
  for (size_t i = 0; i < settings.size(); i++) {
    fui::ListItem item;
    if (settings[i].key && std::strcmp(settings[i].key, "uiFontSize") == 0) {
      item.label = "UI Font Size";
    } else if (settings[i].key && std::strcmp(settings[i].key, "voyageFontWeight") == 0) {
      item.label = "Font Weight";
    } else if (settings[i].key && std::strcmp(settings[i].key, "voyageTextContrast") == 0) {
      item.label = "Text Contrast";
    } else if (settings[i].key && std::strcmp(settings[i].key, "voyageShowKindleBooks") == 0) {
      item.label = "Show Kindle Books";
    } else if (settings[i].key && std::strcmp(settings[i].key, "voyageOpenKindleStore") == 0) {
      item.label = "Open Kindle Store";
    } else if (settings[i].key && std::strcmp(settings[i].key, "voyageShowAllFiles") == 0) {
      item.label = "Show All Files";
    } else if (settings[i].key && std::strcmp(settings[i].key, "voyageRestartCrossPoint") == 0) {
      item.label = "Restart CrossPoint";
    } else if (settings[i].key && std::strcmp(settings[i].key, "voyageExitToKindle") == 0) {
      item.label = "Exit to Kindle";
    } else if (settings[i].key && std::strcmp(settings[i].key, "voyageRebootKindle") == 0) {
      item.label = "Reboot Kindle";
    } else if (settings[i].key && std::strcmp(settings[i].key, "voyageWifiToggle") == 0) {
      item.label = "Wi-Fi";
    } else if (settings[i].key && std::strcmp(settings[i].key, "voyageSshServer") == 0) {
      item.label = "Wi-Fi SSH Server";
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
  app.clearTapFlash();
  nav.selected = index;
  toggleSelectedSetting();
  requestUpdate();
}

void SettingsActivity::applyUiSettingChange(uint8_t CrossPointSettings::* valuePtr) {
  if (valuePtr != &CrossPointSettings::uiTheme) {
    return;
  }
  UITheme::getInstance().reload();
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

  // Hardware Wi-Fi radio On/Off toggle (Settings -> Network)
  if (setting.key && std::strcmp(setting.key, "voyageWifiToggle") == 0) {
    const bool nextOn = !kindle_voyage::wifi::isRadioEnabled();
    if (!nextOn) {
      runVoyageSshCtl("stop");
    }
    kindle_voyage::wifi::setRadioEnabled(nextOn);
    requestUpdate();
    return;
  }

  // Standalone built-in Dropbear Wi-Fi SSH server toggle (Settings -> Network)
  if (setting.key && std::strcmp(setting.key, "voyageSshServer") == 0) {
    runVoyageSshCtl("toggle");
    requestUpdate();
    return;
  }

  // Toggle showing cataloged Amazon Kindle Store books in Library, Home & File Browser
  if (setting.key && std::strcmp(setting.key, "voyageShowKindleBooks") == 0) {
    const bool nextVal = !kindle_voyage::file_filter::isShowKindleBooks();
    kindle_voyage::file_filter::setShowKindleBooks(nextVal);
    library::markLibraryIndexDirty();
    requestUpdate();
    return;
  }

  // Seamless handoff to Amazon's native Kindle Store (returns automatically to CrossPoint on exit)
  if (setting.key && std::strcmp(setting.key, "voyageOpenKindleStore") == 0) {
    kindle_voyage::kindle_handoff::openKindleStore(renderer);
    return;
  }

  // Toggle showing non-ebook formats & Kindle system folders in Library / File Browser
  if (setting.key && std::strcmp(setting.key, "voyageShowAllFiles") == 0) {
    const bool nextVal = !kindle_voyage::file_filter::isShowAllFiles();
    kindle_voyage::file_filter::setShowAllFiles(nextVal);
    library::markLibraryIndexDirty();
    requestUpdate();
    return;
  }

  // Kindle Voyage power / lifecycle controls (Settings -> General)
  if (setting.key && std::strcmp(setting.key, "voyageRestartCrossPoint") == 0) {
    static constexpr const char* kOpts[] = {"Restart CrossPoint", "Cancel"};
    optionPopup.show("Restart CrossPoint?", kOpts, 2, 0, [](int idx) {
      if (idx != 0) return;
      SETTINGS.saveToFile();
      sync();
      _exit(44);
    });
    requestUpdate();
    return;
  }
  if (setting.key && std::strcmp(setting.key, "voyageExitToKindle") == 0) {
    static constexpr const char* kOpts[] = {"Exit to Kindle", "Cancel"};
    optionPopup.show("Exit CrossPoint to Kindle OS?", kOpts, 2, 0, [](int idx) {
      if (idx != 0) return;
      SETTINGS.saveToFile();
      sync();
      _exit(0);
    });
    requestUpdate();
    return;
  }
  if (setting.key && std::strcmp(setting.key, "voyageRebootKindle") == 0) {
    static constexpr const char* kOpts[] = {"Reboot Kindle", "Cancel"};
    optionPopup.show("Reboot Kindle Voyage?", kOpts, 2, 1, [](int idx) {
      if (idx != 0) return;
      SETTINGS.saveToFile();
      sync();
      _exit(45);
    });
    requestUpdate();
    return;
  }

  const bool sleepScreenChanged = setting.valuePtr == &CrossPointSettings::sleepScreen;
  const bool quickResumeTimeoutChanged = setting.valuePtr == &CrossPointSettings::quickResumeSleepScreen;

  if (setting.nameId == StrId::STR_TIME_TO_SLEEP) {
    openSleepTimeoutPicker();
    return;
  }

  if (setting.type == SettingType::TOGGLE && setting.valuePtr != nullptr) {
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
                         applyUiSettingChange(valuePtr);
                       });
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
        if (setting.key && (std::strcmp(setting.key, "voyageFontWeight") == 0 ||
                            std::strcmp(setting.key, "voyageTextContrast") == 0)) {
          const char* title = (std::strcmp(setting.key, "voyageFontWeight") == 0) ? "Font Weight" : "Text Contrast";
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
            break;
        }
        auto activity = makeUniqueNoThrow<SettingsActivity>(renderer, mappedInput, SettingsSection::Controls, group);
        if (!activity) {
          LOG_ERR("SET", "OOM: Controls settings (%u bytes)", static_cast<unsigned>(sizeof(SettingsActivity)));
          return;
        }
        startActivityForResult(std::move(activity), [this](const ActivityResult&) { requestUpdate(); });
        return;
      }
      case SettingAction::HomeButton: {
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
        startActivityForResult(std::move(activity), [this](const ActivityResult&) {
          SETTINGS.saveToFile();
          requestUpdate();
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
                               [this](const ActivityResult&) { rebuildSettings(); });
        break;
      case SettingAction::Language:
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
          if (SETTINGS.pluginsEnabled) SETTINGS.pluginHubPromptHidden = 0;
          SETTINGS.saveToFile();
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
        break;
    }
    return;
  } else {
    return;
  }

  syncQuickResumeTimeoutForSleepScreen(sleepScreenChanged, quickResumeTimeoutChanged);
  SETTINGS.saveToFile();
  const auto valuePtr = setting.valuePtr;
  rebuildSettings();
  applyUiSettingChange(valuePtr);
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
  if (setting.key && std::strcmp(setting.key, "voyageWifiToggle") == 0) {
    return kindle_voyage::wifi::radioStatusSummary();
  }
  if (setting.key && std::strcmp(setting.key, "voyageSshServer") == 0) {
    return formatVoyageSshStatus(runVoyageSshCtl("status"));
  }
  if (setting.key && std::strcmp(setting.key, "voyageShowKindleBooks") == 0) {
    return kindle_voyage::file_filter::isShowKindleBooks() ? tr(STR_STATE_ON) : tr(STR_STATE_OFF);
  }
  if (setting.key && std::strcmp(setting.key, "voyageShowAllFiles") == 0) {
    return kindle_voyage::file_filter::isShowAllFiles() ? tr(STR_STATE_ON) : tr(STR_STATE_OFF);
  }
  if (setting.action == SettingAction::UiFont) {
    const char* name = sdFontSystem.activeUiFontName();
    return name[0] == '\0' ? tr(STR_DEFAULT_VALUE) : name;
  }
  if (setting.action == SettingAction::Plugins) return SETTINGS.pluginsEnabled ? tr(STR_ENABLED) : tr(STR_DISABLED);
  if (setting.type == SettingType::ENUM && setting.valuePtr != nullptr) {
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
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));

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
  props.inputMask = fui::InputTouch;
  props.valueInset = 14;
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
