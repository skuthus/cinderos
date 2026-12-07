#include "ClockSettingsActivity.h"

#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalGPIO.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <sys/time.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <memory>
#include <string>
#include <thread>

#include "ClockSyncActivity.h"
#include "CrossPointSettings.h"
#include "KindleTouch.h"
#include "MappedInputManager.h"
#include "TimezonePickerActivity.h"
#include "activities/Activity.h"
#include "components/HeaderBackTapTarget.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/ButtonNavigator.h"
#include "util/Timezones.h"

namespace fui = freeink::ui;

namespace {

kindle3::touch::HitList gSetDateHits;

#ifdef KINDLE_PW1_NATIVE
constexpr int kHitUpBase = 100;    // 100..105
constexpr int kHitDownBase = 120;  // 120..125
constexpr int kHitValBase = 140;   // 140..145
constexpr int kHitSave = 200;
#endif

#ifdef KINDLE_PW1_NATIVE
void drawStepperButton(GfxRenderer& renderer, int x, int y, int w, int h, bool up) {
  renderer.drawRect(x, y, w, h, true);
  const int cx = x + w / 2;
  const int cy = y + h / 2;
  constexpr int halfW = 9;
  constexpr int halfH = 5;
  const int xs[3] = {cx, cx - halfW, cx + halfW};
  const int ys[3] = {up ? cy - halfH : cy + halfH, up ? cy + halfH : cy - halfH, up ? cy + halfH : cy - halfH};
  renderer.fillPolygon(xs, ys, 3, true);
}

void drawPrimaryButton(GfxRenderer& renderer, int x, int y, int w, int h, const char* label) {
  const int lh = renderer.getLineHeight(UI_10_FONT_ID);
  const int tw = renderer.getTextWidth(UI_10_FONT_ID, label, EpdFontFamily::BOLD);
  renderer.fillRect(x, y, w, h, true);
  renderer.drawText(UI_10_FONT_ID, x + std::max(0, (w - tw) / 2), y + (h - lh) / 2, label, false,
                    EpdFontFamily::BOLD);
}
#endif

constexpr const char* kMonthNames[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                         "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
constexpr const char* kWeekdayNames[7] = {"Sunday", "Monday", "Tuesday", "Wednesday",
                                          "Thursday", "Friday", "Saturday"};

int daysInMonth(int year, int month) {
  static constexpr int kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (month < 1 || month > 12) return 31;
  if (month == 2) {
    const bool leap = ((year % 4 == 0) && (year % 100 != 0)) || (year % 400 == 0);
    return leap ? 29 : 28;
  }
  return kDays[month - 1];
}

// Offline-friendly Date & Time picker controlled via 5-way D-pad (Up/Down adjust,
// Left/Right switch field, Confirm save to Linux clock + hardware RTC, Back cancel).
class SetDateTimeActivity final : public Activity {
 public:
  SetDateTimeActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("SetDateTime", renderer, mappedInput) {}

  void onEnter() override {
    Activity::onEnter();
    gSetDateHits.clear();
    use12Hour_ = (SETTINGS.clockFormat == 1);
    fieldCount_ = use12Hour_ ? 6 : 5;
    // Focus Hour by default since adjusting time is the most common action.
    activeField_ = 3;

    std::tm lt{};
    if (halClock.localTime(lt) && (lt.tm_year + 1900) >= 2020) {
      year_ = std::clamp(lt.tm_year + 1900, 2020, 2099);
      month_ = std::clamp(lt.tm_mon + 1, 1, 12);
      day_ = std::clamp(lt.tm_mday, 1, daysInMonth(year_, month_));
      hour24_ = std::clamp(lt.tm_hour, 0, 23);
      minute_ = std::clamp(lt.tm_min, 0, 59);
    } else {
      year_ = 2026;
      month_ = 1;
      day_ = 1;
      hour24_ = 12;
      minute_ = 0;
    }
    requestUpdate();
  }

  void onExit() override {
    gSetDateHits.clear();
    Activity::onExit();
  }

  void loop() override {
    kindle3::touch::claimKeyEmulation();

    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      finish();
      return;
    }

#ifdef KINDLE_PW1_NATIVE
    if (int tx = 0, ty = 0; kindle3::touch::tapped(mappedInput, tx, ty)) {
      if (HeaderBackTapTarget::contains(tx, ty)) {
        finish();
        return;
      }
      const int hit = gSetDateHits.at(tx, ty);
      if (hit >= kHitUpBase && hit < kHitUpBase + fieldCount_) {
        activeField_ = hit - kHitUpBase;
        adjustField(+1);
        requestUpdate();
      } else if (hit >= kHitDownBase && hit < kHitDownBase + fieldCount_) {
        activeField_ = hit - kHitDownBase;
        adjustField(-1);
        requestUpdate();
      } else if (hit >= kHitValBase && hit < kHitValBase + fieldCount_) {
        const int col = hit - kHitValBase;
        activeField_ = col;
        if (use12Hour_ && col == 5) {
          adjustField(+1);
        }
        requestUpdate();
      } else if (hit == kHitSave) {
        applyDateTime();
        finish();
      }
      return;
    }
#endif

    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      applyDateTime();
      finish();
      return;
    }

    buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Left}, [this] {
      activeField_ = (activeField_ + fieldCount_ - 1) % fieldCount_;
      requestUpdate();
    });
    buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Right}, [this] {
      activeField_ = (activeField_ + 1) % fieldCount_;
      requestUpdate();
    });
    buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Up}, [this] {
      adjustField(+1);
      requestUpdate();
    });
    buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Down}, [this] {
      adjustField(-1);
      requestUpdate();
    });
  }

  void render(RenderLock&&) override {
    kindle3::touch::HitList::Builder hits(gSetDateHits);

    const auto& metrics = UITheme::getInstance().getMetrics();
    const Rect content = UITheme::getInstance().getContentArea(renderer);
    const int pageWidth = renderer.getScreenWidth();
    const int pageHeight = renderer.getScreenHeight();
    const bool isLarge = (pageHeight >= 1000);
    const int padX = isLarge ? 36 : 24;
    const int leftX = content.x + padX;
    const int innerW = content.width - padX * 2;

    renderer.clearScreen();
    GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, "Set Date & Time", nullptr,
                   true);

    const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
    const int ui10LH = renderer.getLineHeight(UI_10_FONT_ID);
    const int ui12LH = renderer.getLineHeight(UI_12_FONT_ID);

    // Compute weekday for live preview banner
    std::tm previewTm{};
    previewTm.tm_year = year_ - 1900;
    previewTm.tm_mon = month_ - 1;
    previewTm.tm_mday = day_;
    previewTm.tm_hour = hour24_;
    previewTm.tm_min = minute_;
    previewTm.tm_sec = 0;
    previewTm.tm_isdst = -1;
    std::mktime(&previewTm);
    const char* wd = (previewTm.tm_wday >= 0 && previewTm.tm_wday < 7) ? kWeekdayNames[previewTm.tm_wday] : "";

    char previewBuf[96];
    if (use12Hour_) {
      int h12 = hour24_ % 12;
      if (h12 == 0) h12 = 12;
      std::snprintf(previewBuf, sizeof(previewBuf), "%s, %s %d, %04d  ·  %d:%02d %s", wd, kMonthNames[month_ - 1],
                    day_, year_, h12, minute_, hour24_ >= 12 ? "PM" : "AM");
    } else {
      std::snprintf(previewBuf, sizeof(previewBuf), "%s, %s %d, %04d  ·  %02d:%02d", wd, kMonthNames[month_ - 1], day_,
                    year_, hour24_, minute_);
    }

    const int bodyTop = metrics.topPadding + metrics.headerHeight + (isLarge ? 56 : 36);
#ifdef KINDLE_PW1_NATIVE
    const int previewFontId =
        (renderer.getTextWidth(UI_12_FONT_ID, previewBuf, EpdFontFamily::BOLD) > innerW) ? UI_10_FONT_ID : UI_12_FONT_ID;
    const int previewLH = renderer.getLineHeight(previewFontId);
    UITheme::drawCenteredText(renderer, Rect{leftX, bodyTop, innerW, previewLH}, previewFontId, bodyTop, previewBuf,
                              true, EpdFontFamily::BOLD);
#else
    UITheme::drawCenteredText(renderer, Rect{leftX, bodyTop, innerW, ui12LH}, UI_12_FONT_ID, bodyTop, previewBuf, true,
                              EpdFontFamily::BOLD);
#endif

    // Field labels and current formatted values
    struct FieldDesc {
      const char* label;
      char val[12];
    };
    FieldDesc fields[6]{};
    fields[0].label = "YEAR";
    std::snprintf(fields[0].val, sizeof(fields[0].val), "%04d", year_);
    fields[1].label = "MONTH";
    std::snprintf(fields[1].val, sizeof(fields[1].val), "%s", kMonthNames[month_ - 1]);
    fields[2].label = "DAY";
    std::snprintf(fields[2].val, sizeof(fields[2].val), "%02d", day_);
    fields[3].label = "HOUR";
    if (use12Hour_) {
      int h12 = hour24_ % 12;
      if (h12 == 0) h12 = 12;
      std::snprintf(fields[3].val, sizeof(fields[3].val), "%02d", h12);
    } else {
      std::snprintf(fields[3].val, sizeof(fields[3].val), "%02d", hour24_);
    }
    fields[4].label = "MIN";
    std::snprintf(fields[4].val, sizeof(fields[4].val), "%02d", minute_);
    if (use12Hour_) {
      fields[5].label = "AM/PM";
      std::snprintf(fields[5].val, sizeof(fields[5].val), "%s", hour24_ >= 12 ? "PM" : "AM");
    }

#ifdef KINDLE_PW1_NATIVE
    const int gap = isLarge ? 12 : 8;
    const int boxW = (innerW - gap * (fieldCount_ - 1)) / fieldCount_;
    const int totalRowW = fieldCount_ * boxW + (fieldCount_ - 1) * gap;
    const int rowLeftX = leftX + (innerW - totalRowW) / 2;

    const int labelY = bodyTop + previewLH + (isLarge ? 64 : 42);
    const int upBtnH = isLarge ? 48 : 40;
    const int valBoxH = isLarge ? 68 : 54;
    const int dnBtnH = isLarge ? 48 : 40;
    const int stepGap = 6;
    const int upBtnY = labelY + smallLH + (isLarge ? 12 : 8);
    const int valBoxY = upBtnY + upBtnH + stepGap;
    const int dnBtnY = valBoxY + valBoxH + stepGap;

    int valFontId = UI_12_FONT_ID;
    for (int i = 0; i < fieldCount_; ++i) {
      if (renderer.getTextWidth(UI_12_FONT_ID, fields[i].val, EpdFontFamily::BOLD) > boxW - 8) {
        valFontId = UI_10_FONT_ID;
        break;
      }
    }
    if (valFontId == UI_10_FONT_ID) {
      for (int i = 0; i < fieldCount_; ++i) {
        if (renderer.getTextWidth(UI_10_FONT_ID, fields[i].val, EpdFontFamily::BOLD) > boxW - 6) {
          valFontId = SMALL_FONT_ID;
          break;
        }
      }
    }
    const int valLH = renderer.getLineHeight(valFontId);

    for (int i = 0; i < fieldCount_; ++i) {
      const int bx = rowLeftX + i * (boxW + gap);
      const bool active = (i == activeField_);

      const int lw = renderer.getTextWidth(SMALL_FONT_ID, fields[i].label,
                                           active ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
      renderer.drawText(SMALL_FONT_ID, bx + (boxW - lw) / 2, labelY, fields[i].label, true,
                        active ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);

      drawStepperButton(renderer, bx, upBtnY, boxW, upBtnH, true);
      hits.add(kHitUpBase + i, bx, upBtnY, boxW, upBtnH);

      if (active) {
        renderer.fillRect(bx, valBoxY, boxW, valBoxH, true);
      } else {
        renderer.drawRect(bx, valBoxY, boxW, valBoxH, true);
      }
      hits.add(kHitValBase + i, bx, valBoxY, boxW, valBoxH);

      const int vw = renderer.getTextWidth(valFontId, fields[i].val, EpdFontFamily::BOLD);
      renderer.drawText(valFontId, bx + (boxW - vw) / 2, valBoxY + (valBoxH - valLH) / 2, fields[i].val, !active,
                        EpdFontFamily::BOLD);

      drawStepperButton(renderer, bx, dnBtnY, boxW, dnBtnH, false);
      hits.add(kHitDownBase + i, bx, dnBtnY, boxW, dnBtnH);
    }

    const int ruleY = dnBtnY + dnBtnH + (isLarge ? 38 : 26);
    renderer.drawLine(leftX, ruleY, leftX + innerW, ruleY, true);

    const int btnW = isLarge ? 320 : 260;
    const int btnH = isLarge ? 58 : 48;
    const int btnX = leftX + (innerW - btnW) / 2;
    const int btnY = ruleY + (isLarge ? 40 : 28);
    drawPrimaryButton(renderer, btnX, btnY, btnW, btnH, "Save Date & Time");
    hits.add(kHitSave, btnX, btnY, btnW, btnH);

    const int footerY = pageHeight - (isLarge ? 38 : 26) - smallLH;
    UITheme::drawCenteredText(renderer, Rect{leftX, footerY, innerW, smallLH}, SMALL_FONT_ID, footerY,
                              "Tap arrows to adjust · Tap Save or Back", true, EpdFontFamily::REGULAR);
    (void)ui10LH;
    (void)ui12LH;
#else
    const int gap = isLarge ? 14 : 8;
    const int boxW = (innerW - gap * (fieldCount_ - 1)) / fieldCount_;
    const int boxH = isLarge ? 92 : 74;
    const int pickerY = bodyTop + ui12LH + (isLarge ? 72 : 48);

    for (int i = 0; i < fieldCount_; ++i) {
      const int bx = leftX + i * (boxW + gap);
      const bool active = (i == activeField_);

      // Field label above column
      const int lw = renderer.getTextWidth(SMALL_FONT_ID, fields[i].label);
      renderer.drawText(SMALL_FONT_ID, bx + (boxW - lw) / 2, pickerY - smallLH - (isLarge ? 26 : 20), fields[i].label,
                        true, active ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);

      // Up / Down carets on active column
      if (active) {
        const int cx = bx + boxW / 2;
        const int upY = pickerY - (isLarge ? 12 : 10);
        const int dnY = pickerY + boxH + (isLarge ? 12 : 10);
        const int sz = isLarge ? 7 : 6;
        const int upX[3] = {cx, cx - sz, cx + sz};
        const int upPtsY[3] = {upY - sz, upY, upY};
        renderer.fillPolygon(upX, upPtsY, 3, true);
        const int dnX[3] = {cx, cx - sz, cx + sz};
        const int dnPtsY[3] = {dnY + sz, dnY, dnY};
        renderer.fillPolygon(dnX, dnPtsY, 3, true);
      }

      // Value box (inverted solid black when focused, crisp hairline frame when unfocused)
      if (active) {
        renderer.fillRect(bx, pickerY, boxW, boxH, true);
      } else {
        renderer.drawRect(bx, pickerY, boxW, boxH, true);
      }

      const int vw = renderer.getTextWidth(UI_12_FONT_ID, fields[i].val, EpdFontFamily::BOLD);
      renderer.drawText(UI_12_FONT_ID, bx + (boxW - vw) / 2, pickerY + (boxH - ui12LH) / 2, fields[i].val, !active,
                        EpdFontFamily::BOLD);
    }

    // Save / Cancel editorial hint line below picker
    const int hintY = pickerY + boxH + (isLarge ? 70 : 52);
    renderer.drawLine(leftX, hintY - (isLarge ? 22 : 16), leftX + innerW, hintY - (isLarge ? 22 : 16), true);
    UITheme::drawCenteredText(renderer, Rect{leftX, hintY, innerW, ui10LH}, UI_10_FONT_ID, hintY,
                              "Up / Down: Adjust   ·   Left / Right: Field", true, EpdFontFamily::REGULAR);
    UITheme::drawCenteredText(renderer, Rect{leftX, hintY + ui10LH + 10, innerW, ui10LH}, UI_10_FONT_ID,
                              hintY + ui10LH + 10, "Select: Save Time   ·   Back: Cancel", true, EpdFontFamily::BOLD);
#endif

    hits.commit();
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
  }

 private:
  ButtonNavigator buttonNavigator;
  bool use12Hour_ = false;
  int fieldCount_ = 5;
  int activeField_ = 3;
  int year_ = 2026;
  int month_ = 1;
  int day_ = 1;
  int hour24_ = 12;
  int minute_ = 0;

  void adjustField(int delta) {
    switch (activeField_) {
      case 0:  // Year
        year_ = std::clamp(year_ + delta, 2020, 2099);
        day_ = std::min(day_, daysInMonth(year_, month_));
        break;
      case 1:  // Month
        month_ = ((month_ - 1 + delta + 12) % 12) + 1;
        day_ = std::min(day_, daysInMonth(year_, month_));
        break;
      case 2: {  // Day
        const int dim = daysInMonth(year_, month_);
        day_ = ((day_ - 1 + delta + dim) % dim) + 1;
        break;
      }
      case 3:  // Hour
        if (use12Hour_) {
          const bool pm = hour24_ >= 12;
          int h12 = hour24_ % 12;  // 0..11
          h12 = (h12 + delta + 12) % 12;
          hour24_ = h12 + (pm ? 12 : 0);
        } else {
          hour24_ = (hour24_ + delta + 24) % 24;
        }
        break;
      case 4:  // Minute
        minute_ = (minute_ + delta + 60) % 60;
        break;
      case 5:  // AM/PM
        hour24_ = (hour24_ + 12) % 24;
        break;
      default:
        break;
    }
  }

  void applyDateTime() {
    std::tm target{};
    target.tm_year = year_ - 1900;
    target.tm_mon = month_ - 1;
    target.tm_mday = day_;
    target.tm_hour = hour24_;
    target.tm_min = minute_;
    target.tm_sec = 0;
    target.tm_isdst = -1;
    const std::time_t epoch = std::mktime(&target);
    if (epoch != static_cast<std::time_t>(-1)) {
      struct timeval tv {};
      tv.tv_sec = epoch;
      tv.tv_usec = 0;
      if (settimeofday(&tv, nullptr) == 0) {
        LOG_INF("CLKSET", "System clock updated manually to %04d-%02d-%02d %02d:%02d", year_, month_, day_, hour24_,
                minute_);
        // Persist to Kindle hardware RTC asynchronously so reboot/power-off preserves the time.
        std::thread([] {
          const int rc = std::system("hwclock -w -u >/dev/null 2>&1 || hwclock -w >/dev/null 2>&1");
          (void)rc;
        }).detach();
      } else {
        LOG_ERR("CLKSET", "settimeofday failed (requires root on device)");
      }
    }
    SETTINGS.clockHasBeenSynced = 1;
    SETTINGS.saveToFile();
  }
};

enum MenuItem {
  ITEM_TIMEZONE = 0,
  ITEM_DST,
  ITEM_FORMAT,
  ITEM_SHOW_ON_HOME,
  ITEM_SET_MANUAL,
  ITEM_SYNC,
};

const StrId dstNames[CrossPointSettings::CLOCK_DST_MODE_COUNT] = {StrId::STR_CLOCK_DST_AUTO, StrId::STR_STATE_ON,
                                                                  StrId::STR_STATE_OFF};

}  // namespace

ClockSettingsActivity::ClockSettingsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : UiListActivity("ClockSettings", renderer, mappedInput) {}

void ClockSettingsActivity::onEnter() {
  UiListActivity::onEnter();
  rowItems_[ITEM_TIMEZONE].label = I18N.get(StrId::STR_TIMEZONE);
  rowItems_[ITEM_DST].label = I18N.get(StrId::STR_CLOCK_DST);
  rowItems_[ITEM_FORMAT].label = I18N.get(StrId::STR_CLOCK_FORMAT);
  rowItems_[ITEM_SHOW_ON_HOME].label = I18N.get(StrId::STR_CLOCK_IN_HEADER);
  rowItems_[ITEM_SET_MANUAL].label = "Set Date & Time";
  rowItems_[ITEM_SYNC].label = I18N.get(StrId::STR_CLOCK_SYNC_NOW);
  for (int i = 0; i < ITEM_COUNT; i++) {
    rowItems_[i].actionValue = static_cast<int16_t>(i);
  }
}

const char* ClockSettingsActivity::headerTitle() const { return tr(STR_CLOCK); }

void ClockSettingsActivity::activateIndex(const int index) {
  nav.selected = index;
  app.clearTapFlash();
  switch (index) {
    case ITEM_TIMEZONE:
      if (auto activity = makeUniqueNoThrow<TimezonePickerActivity>(renderer, mappedInput)) {
        startActivityForResult(std::move(activity), nullptr);
      } else {
        LOG_ERR("CLKSET", "OOM: TimezonePickerActivity");
      }
      return;
    case ITEM_DST:
      SETTINGS.clockDst = (SETTINGS.clockDst + 1) % CrossPointSettings::CLOCK_DST_MODE_COUNT;
      timezones::applyToClock();
      break;
    case ITEM_FORMAT:
      SETTINGS.clockFormat = (SETTINGS.clockFormat + 1) % 2;
      break;
    case ITEM_SHOW_ON_HOME:
      SETTINGS.clockShowInHeader = (SETTINGS.clockShowInHeader + 1) % 2;
      break;
    case ITEM_SET_MANUAL:
      if (auto activity = makeUniqueNoThrow<SetDateTimeActivity>(renderer, mappedInput)) {
        startActivityForResult(std::move(activity), nullptr);
      } else {
        LOG_ERR("CLKSET", "OOM: SetDateTimeActivity");
      }
      return;
    case ITEM_SYNC:
      if (auto activity = makeUniqueNoThrow<ClockSyncActivity>(renderer, mappedInput)) {
        startActivityForResult(std::move(activity), nullptr);
      } else {
        LOG_ERR("CLKSET", "OOM: ClockSyncActivity");
      }
      return;
    default:
      return;
  }
  SETTINGS.saveToFile();
  requestUpdate();
}

void ClockSettingsActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));

  rowItems_[ITEM_TIMEZONE].value = timezones::table()[timezones::activeIndex()].name;
  const uint8_t dst = SETTINGS.clockDst < CrossPointSettings::CLOCK_DST_MODE_COUNT ? SETTINGS.clockDst : uint8_t{0};
  rowItems_[ITEM_DST].value = I18N.get(dstNames[dst]);
  rowItems_[ITEM_FORMAT].value = SETTINGS.clockFormat == 1 ? tr(STR_CLOCK_FORMAT_12H) : tr(STR_CLOCK_FORMAT_24H);
  GUI.setCheckboxRow(rowItems_[ITEM_SHOW_ON_HOME], SETTINGS.clockShowInHeader);

  // Format current local date & time for the manual Set Date & Time row.
  std::tm lt{};
  if (halClock.localTime(lt) && halClock.formatTime(syncTime_, sizeof(syncTime_), SETTINGS.clockFormat == 1)) {
    std::snprintf(manualDateTime_, sizeof(manualDateTime_), "%s %d · %s",
                  kMonthNames[std::clamp(lt.tm_mon, 0, 11)], lt.tm_mday, syncTime_);
    rowItems_[ITEM_SET_MANUAL].value = manualDateTime_;
  } else {
    rowItems_[ITEM_SET_MANUAL].value = tr(STR_NOT_SET);
  }

  rowItems_[ITEM_SYNC].value =
      SETTINGS.clockHasBeenSynced && halClock.formatTime(syncTime_, sizeof(syncTime_), SETTINGS.clockFormat == 1)
          ? syncTime_
          : tr(STR_NOT_SET);

  fui::ListProps props;
  props.items = rowItems_;
  props.count = ITEM_COUNT;
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;
  props.valueInset = 8;
  props.labelText = screen.theme().smallText;
  props.labelText.maxLines = 2;
  syncListViewport(screen, props);
  screen.list(props);
}
