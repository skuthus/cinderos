#include "OnboardingActivity.h"
#include "KindleTouch.h"
#include "components/HeaderBackTapTarget.h"
#include <HalGPIO.h>

#include <GfxRenderer.h>
#include <HalClock.h>
#include <Logging.h>
#include <sys/stat.h>
#include <sys/time.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <string>
#include <thread>

#include "CrossPointSettings.h"
#include "KindleDeviceName.h"
#include "KindleKeyboardInput.h"
#include "MappedInputManager.h"
#include "activities/ActivityManager.h"
#ifdef KINDLE_PW1_NATIVE
#include "activities/util/KeyboardEntryActivity.h"
#endif
#include "components/UITheme.h"
#include "fontIds.h"

extern ActivityManager activityManager;

namespace {

kindle3::touch::HitList gOnboardingHits;

#ifdef KINDLE_PW1_NATIVE
constexpr int kHitStepBase = 100;       // 100..103 (4 top step rail tabs)
constexpr int kHitWelcomeBegin = 200;   // Step 1: Begin Setup CTA
constexpr int kHitNameInput = 300;      // Step 2: Device Name box
constexpr int kHitNameContinue = 301;   // Step 2: Continue CTA
constexpr int kHitClockUpBase = 400;    // Step 3: Up stepper per column
constexpr int kHitClockDownBase = 420;  // Step 3: Down stepper per column
constexpr int kHitClockValBase = 440;   // Step 3: Value box per column
constexpr int kHitClockSave = 460;      // Step 3: Save & Continue CTA
constexpr int kHitReadyGuide = 500;     // Step 4: Open Welcome Guide CTA
constexpr int kHitReadyHome = 501;      // Step 4: Go to Home Screen CTA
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

std::string storageRoot() {
  const char* env = std::getenv("CROSSPOINT_SIM_SD");
  std::string root = (env && *env) ? env : "/mnt/us";
  while (root.size() > 1 && root.back() == '/') root.pop_back();
  return root;
}

std::string markerPath() { return storageRoot() + "/.crosspoint/onboarding_done"; }

bool fileExists(const std::string& path) {
  struct stat st {};
  return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0;
}

bool copyFileBytes(const std::string& src, const std::string& dst) {
  FILE* in = std::fopen(src.c_str(), "rb");
  if (!in) return false;
  FILE* out = std::fopen(dst.c_str(), "wb");
  if (!out) {
    std::fclose(in);
    return false;
  }
  char buf[8192];
  size_t n = 0;
  bool ok = true;
  while ((n = std::fread(buf, 1, sizeof(buf), in)) > 0) {
    if (std::fwrite(buf, 1, n, out) != n) {
      ok = false;
      break;
    }
  }
  std::fflush(out);
  std::fclose(out);
  std::fclose(in);
  if (!ok) std::remove(dst.c_str());
  return ok;
}

void drawButtonBox(GfxRenderer& renderer, int x, int y, int w, int h, const char* label, bool focused, int fontId) {
  const int lh = renderer.getLineHeight(fontId);
  const int tw = renderer.getTextWidth(fontId, label, EpdFontFamily::BOLD);
  if (focused) {
    renderer.fillRect(x, y, w, h, true);
  } else {
    renderer.drawRect(x, y, w, h, true);
  }
  renderer.drawText(fontId, x + std::max(0, (w - tw) / 2), y + (h - lh) / 2, label, !focused, EpdFontFamily::BOLD);
}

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
#endif

void drawEmberDiamond(GfxRenderer& renderer, int cx, int cy, int outerR) {
  const int ox[4] = {cx, cx + outerR, cx, cx - outerR};
  const int oy[4] = {cy - outerR, cy, cy + outerR, cy};
  renderer.fillPolygon(ox, oy, 4, true);

  const int midR = (outerR * 55) / 100;
  const int mx[4] = {cx, cx + midR, cx, cx - midR};
  const int my[4] = {cy - midR, cy, cy + midR, cy};
  renderer.fillPolygon(mx, my, 4, false);

  const int inR = std::max(3, (outerR * 25) / 100);
  const int ix[4] = {cx, cx + inR, cx, cx - inR};
  const int iy[4] = {cy - inR, cy, cy + inR, cy};
  renderer.fillPolygon(ix, iy, 4, true);
}

}  // namespace

namespace kindle3::onboarding {

bool isCompleted() {
  struct stat st {};
  return stat(markerPath().c_str(), &st) == 0;
}

void markCompleted() {
  const std::string dir = storageRoot() + "/.crosspoint";
  mkdir(dir.c_str(), 0755);
  if (FILE* f = std::fopen(markerPath().c_str(), "wb")) {
    std::fputs("1\n", f);
    std::fflush(f);
    std::fclose(f);
  }
}

void resetCompleted() { std::remove(markerPath().c_str()); }

bool ensureWelcomeGuideInstalled() {
  const std::string root = storageRoot();
  const std::string dstDir = root + "/documents";
  const std::string dst = dstDir + "/Welcome to CinderOS.epub";
  const std::string bundled = root + "/extensions/crosspoint/books/Welcome to CinderOS.epub";

  struct stat dstSt {};
  struct stat bunSt {};
  const bool hasDst = (stat(dst.c_str(), &dstSt) == 0 && S_ISREG(dstSt.st_mode) && dstSt.st_size > 0);
  const bool hasBun = (stat(bundled.c_str(), &bunSt) == 0 && S_ISREG(bunSt.st_mode) && bunSt.st_size > 0);

  if (hasDst && (!hasBun || dstSt.st_size == bunSt.st_size)) return true;

  mkdir(dstDir.c_str(), 0755);
  if (hasBun) {
    if (copyFileBytes(bundled, dst)) {
      LOG_INF("ONBOARD", "Installed bundled Welcome to CinderOS.epub to %s", dst.c_str());
      return true;
    }
  }
  return hasDst;
}

}  // namespace kindle3::onboarding

OnboardingActivity::OnboardingActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : Activity("Onboarding", renderer, mappedInput) {}

void OnboardingActivity::onEnter() {
  Activity::onEnter();
  gOnboardingHits.clear();
  deviceName_ = kindle3::device_name::get();
  initDateTimeFields();
  readyChoice_ = 0;
  enterStep(Step::Welcome);
}

void OnboardingActivity::onExit() {
  gOnboardingHits.clear();
  kindle3::keyboard::setTextInputActive(false);
  Activity::onExit();
}

void OnboardingActivity::saveDeviceName() {
  kindle3::device_name::set(deviceName_);
  deviceName_ = kindle3::device_name::get();
}

void OnboardingActivity::enterStep(Step next) {
  step_ = next;
  const bool wantKeyboard = (step_ == Step::DeviceName);
  kindle3::keyboard::setTextInputActive(wantKeyboard);
  if (step_ == Step::DateTime) {
    // Keep field index valid for current 12h/24h mode (7 fields in 12h, 6 in 24h).
    const int fieldCount = use12Hour_ ? 7 : 6;
    if (activeField_ >= fieldCount) activeField_ = fieldCount - 1;
  }
  requestUpdate();
}

void OnboardingActivity::initDateTimeFields() {
  // Default to 12-hour format on fresh install unless user already configured 24-hour.
  use12Hour_ = (SETTINGS.clockHasBeenSynced == 0) ? true : (SETTINGS.clockFormat == 1);
  activeField_ = 3;  // Focus Hour by default

  std::tm lt{};
  if (halClock.localTime(lt) && (lt.tm_year + 1900) >= 2024) {
    year_ = std::clamp(lt.tm_year + 1900, 2020, 2099);
    month_ = std::clamp(lt.tm_mon + 1, 1, 12);
    day_ = std::clamp(lt.tm_mday, 1, daysInMonth(year_, month_));
    hour24_ = std::clamp(lt.tm_hour, 0, 23);
    minute_ = std::clamp(lt.tm_min, 0, 59);
  } else {
    year_ = 2026;
    month_ = 12;
    day_ = 1;
    hour24_ = 12;
    minute_ = 0;
  }
}

void OnboardingActivity::adjustDateTimeField(int delta) {
  switch (activeField_) {
    case 0:
      year_ = std::clamp(year_ + delta, 2020, 2099);
      day_ = std::min(day_, daysInMonth(year_, month_));
      break;
    case 1:
      month_ = ((month_ - 1 + delta + 12) % 12) + 1;
      day_ = std::min(day_, daysInMonth(year_, month_));
      break;
    case 2: {
      const int dim = daysInMonth(year_, month_);
      day_ = ((day_ - 1 + delta + dim) % dim) + 1;
      break;
    }
    case 3:
      if (use12Hour_) {
        const bool pm = hour24_ >= 12;
        int h12 = hour24_ % 12;
        h12 = (h12 + delta + 12) % 12;
        hour24_ = h12 + (pm ? 12 : 0);
      } else {
        hour24_ = (hour24_ + delta + 24) % 24;
      }
      break;
    case 4:
      minute_ = (minute_ + delta + 60) % 60;
      break;
    case 5:
      if (use12Hour_) {
        hour24_ = (hour24_ + 12) % 24;
      } else {
        // Format field in 24h mode -> toggle to 12h and keep focus on Format column (index 6)
        use12Hour_ = true;
        activeField_ = 6;
      }
      break;
    case 6:
      // Format field in 12h mode -> toggle to 24h and keep focus on Format column (index 5)
      use12Hour_ = false;
      activeField_ = 5;
      break;
    default:
      break;
  }
}

void OnboardingActivity::saveDateTime() {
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
      LOG_INF("ONBOARD", "System clock set to %04d-%02d-%02d %02d:%02d", year_, month_, day_, hour24_, minute_);
      std::thread([] {
        const int rc = std::system("hwclock -w -u >/dev/null 2>&1 || hwclock -w >/dev/null 2>&1");
        (void)rc;
      }).detach();
    }
  }
  SETTINGS.clockFormat = use12Hour_ ? 1 : 0;
  SETTINGS.clockHasBeenSynced = 1;
  SETTINGS.saveToFile();
}

void OnboardingActivity::finishAndLaunch(bool openGuide) {
  kindle3::keyboard::setTextInputActive(false);
  kindle3::onboarding::markCompleted();
  if (openGuide && kindle3::onboarding::ensureWelcomeGuideInstalled()) {
    activityManager.goToReader(kindle3::onboarding::kWelcomeGuideRelPath);
  } else {
    activityManager.goHome();
  }
}

void OnboardingActivity::loop() {
  // Paperwhite touch: swipes act as keys (left-edge swipe = Back), while taps
  // are routed explicitly through gOnboardingHits (stray whitespace taps do nothing).
  // No-op on Kindle Keyboard 3 / DX.
  kindle3::touch::claimKeyEmulation();
#ifdef KINDLE_PW1_NATIVE
  if (int tx = 0, ty = 0; kindle3::touch::tapped(mappedInput, tx, ty)) {
    const int hit = gOnboardingHits.at(tx, ty);
    if (hit >= kHitStepBase && hit < kHitStepBase + 4) {
      const Step target = static_cast<Step>(hit - kHitStepBase);
      if (target != step_) {
        if (step_ == Step::DeviceName) {
          saveDeviceName();
        } else if (step_ == Step::DateTime) {
          saveDateTime();
        }
        enterStep(target);
        requestUpdate();
      }
      return;
    }

    switch (step_) {
      case Step::Welcome:
        if (hit == kHitWelcomeBegin) {
          enterStep(Step::DeviceName);
        }
        return;

      case Step::DeviceName:
        if (hit == kHitNameInput) {
          startActivityForResult(
              std::make_unique<KeyboardEntryActivity>(renderer, mappedInput, "Device Name", deviceName_,
                                                      kindle3::device_name::kMaxLength, InputType::Text),
              [this](const ActivityResult& result) {
                if (!result.isCancelled) {
                  const auto& kb = std::get<KeyboardResult>(result.data);
                  deviceName_ = kb.text;
                }
                requestUpdate();
              });
        } else if (hit == kHitNameContinue) {
          saveDeviceName();
          enterStep(Step::DateTime);
        }
        return;

      case Step::DateTime: {
        const int fieldCount = use12Hour_ ? 7 : 6;
        if (hit >= kHitClockUpBase && hit < kHitClockUpBase + fieldCount) {
          activeField_ = hit - kHitClockUpBase;
          adjustDateTimeField(+1);
          requestUpdate();
        } else if (hit >= kHitClockDownBase && hit < kHitClockDownBase + fieldCount) {
          activeField_ = hit - kHitClockDownBase;
          adjustDateTimeField(-1);
          requestUpdate();
        } else if (hit >= kHitClockValBase && hit < kHitClockValBase + fieldCount) {
          const int col = hit - kHitClockValBase;
          activeField_ = col;
          if (col >= 5) {
            adjustDateTimeField(+1);
          }
          requestUpdate();
        } else if (hit == kHitClockSave) {
          saveDateTime();
          enterStep(Step::Ready);
        }
        return;
      }

      case Step::Ready:
        if (hit == kHitReadyGuide) {
          readyChoice_ = 0;
          finishAndLaunch(true);
        } else if (hit == kHitReadyHome) {
          readyChoice_ = 1;
          finishAndLaunch(false);
        }
        return;
    }
  }
#endif
  // NOTE: On Kindle 3/DXG, MappedInputManager aliases PageBack/PageForward to Up/Down,
  // so NEVER bind PageBack or PageForward separately from Up/Down here!
  if (step_ == Step::Welcome) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm) ||
        mappedInput.wasReleased(MappedInputManager::Button::Right)) {
      enterStep(Step::DeviceName);
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      // Allow experienced users to skip straight to Home.
      finishAndLaunch(false);
      return;
    }
    return;
  }

  if (step_ == Step::DeviceName) {
    bool changed = false;
    bool advance = false;
    kindle3::keyboard::KeyEvent ev{};
    while (kindle3::keyboard::popKey(ev)) {
      switch (ev.type) {
        case kindle3::keyboard::KeyEventType::Char:
          if (deviceName_.size() < kindle3::device_name::kMaxLength &&
              static_cast<unsigned char>(ev.ch) >= 0x20 && ev.ch != 0x7F) {
            deviceName_.push_back(ev.ch);
            changed = true;
          }
          break;
        case kindle3::keyboard::KeyEventType::Backspace:
          if (!deviceName_.empty()) {
            deviceName_.pop_back();
            changed = true;
          }
          break;
        case kindle3::keyboard::KeyEventType::ClearAll:
          if (!deviceName_.empty()) {
            deviceName_.clear();
            changed = true;
          }
          break;
        case kindle3::keyboard::KeyEventType::Enter:
          advance = true;
          break;
        default:
          break;
      }
    }

    if (advance || mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      saveDeviceName();
      enterStep(Step::DateTime);
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      enterStep(Step::Welcome);
      return;
    }
    if (changed) {
      requestUpdate();
    }
    return;
  }

  if (step_ == Step::DateTime) {
    const int fieldCount = use12Hour_ ? 7 : 6;
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      enterStep(Step::DeviceName);
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      saveDateTime();
      enterStep(Step::Ready);
      return;
    }

    buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Left}, [this, fieldCount] {
      activeField_ = (activeField_ + fieldCount - 1) % fieldCount;
      requestUpdate();
    });
    buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Right}, [this, fieldCount] {
      activeField_ = (activeField_ + 1) % fieldCount;
      requestUpdate();
    });
    buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Up}, [this] {
      adjustDateTimeField(+1);
      requestUpdate();
    });
    buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Down}, [this] {
      adjustDateTimeField(-1);
      requestUpdate();
    });
    return;
  }

  if (step_ == Step::Ready) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      enterStep(Step::DateTime);
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Up) ||
        mappedInput.wasReleased(MappedInputManager::Button::Down) ||
        mappedInput.wasReleased(MappedInputManager::Button::Left) ||
        mappedInput.wasReleased(MappedInputManager::Button::Right)) {
      readyChoice_ = 1 - readyChoice_;
      requestUpdate();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      finishAndLaunch(readyChoice_ == 0);
      return;
    }
  }
}

void OnboardingActivity::renderStepRail(int leftX, int topY, int innerW, bool isLarge,
                                        kindle3::touch::HitList::Builder& hits) {
  static constexpr const char* kLabels[4] = {"1 WELCOME", "2 NAME", "3 CLOCK", "4 READY"};
  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
  const int segW = innerW / 4;
  const int cur = static_cast<int>(step_);

  for (int i = 0; i < 4; ++i) {
    const int sx = leftX + i * segW;
    const int tabW = (i == 3) ? (leftX + innerW - sx) : segW;
    const bool active = (i == cur);
    const bool done = (i < cur);
    const EpdFontFamily::Style st = active ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
    const int tw = renderer.getTextWidth(SMALL_FONT_ID, kLabels[i], st);
    renderer.drawText(SMALL_FONT_ID, sx + std::max(0, (segW - tw) / 2), topY, kLabels[i], true, st);

    const int barY = topY + smallLH + (isLarge ? 10 : 7);
    if (active) {
      renderer.fillRect(sx + 4, barY, segW - 8, 4, true);
    } else if (done) {
      renderer.fillRect(sx + 4, barY + 1, segW - 8, 2, true);
    } else {
      renderer.drawLine(sx + 4, barY + 2, sx + segW - 5, barY + 2, true);
    }

#ifdef KINDLE_PW1_NATIVE
    const int hitTop = std::max(0, topY - 14);
    const int hitH = std::max(56, smallLH + 36);
    hits.add(kHitStepBase + i, sx, hitTop, tabW, hitH);
#else
    (void)tabW;
    (void)hits;
#endif
  }
}

void OnboardingActivity::renderWelcome(int leftX, int topY, int innerW, int bottomY, bool isLarge,
                                       kindle3::touch::HitList::Builder& hits) {
  const int cx = leftX + innerW / 2;
  const int ui10LH = renderer.getLineHeight(UI_10_FONT_ID);
  const int ui12LH = renderer.getLineHeight(UI_12_FONT_ID);
  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);

  // Editorial ember mark + title
  const int diamondR = isLarge ? 30 : 22;
  const int diamondY = topY + (isLarge ? 84 : 52);
  drawEmberDiamond(renderer, cx, diamondY, diamondR);

  int y = diamondY + diamondR + (isLarge ? 36 : 24);
  UITheme::drawCenteredText(renderer, Rect{leftX, y, innerW, ui12LH}, UI_12_FONT_ID, y, "Welcome to CinderOS", true,
                            EpdFontFamily::BOLD);
  y += ui12LH + (isLarge ? 14 : 10);

  const int ruleW = isLarge ? 200 : 140;
  renderer.fillRect(cx - ruleW / 2, y, ruleW, 2, true);
  y += (isLarge ? 24 : 16);

  UITheme::drawCenteredText(renderer, Rect{leftX, y, innerW, ui10LH}, UI_10_FONT_ID, y,
                            "A quiet, fast reading OS for classic Kindles.", true, EpdFontFamily::ITALIC);
  y += ui10LH + (isLarge ? 48 : 32);

  // Three clean editorial feature cards
  static constexpr const char* kTitles[3] = {
      "Personalize Your Device",
      "Offline Clock & Hardware RTC",
      "Built-In Guide & WordNet Dictionary",
  };
  static constexpr const char* kSubs[3] = {
      "Choose a custom name for your Home screen masthead.",
      "Set date and time once — saved directly to your Kindle clock.",
      "Starts with Bitter fonts, 149,400 words, and a quick-start guide.",
  };

  const int cardH = isLarge ? 102 : 76;
  const int cardGap = isLarge ? 18 : 12;
  const int cardPadX = isLarge ? 24 : 16;

  for (int i = 0; i < 3; ++i) {
    renderer.drawRect(leftX, y, innerW, cardH, true);
    renderer.fillRect(leftX, y, 5, cardH, true);
    const int ty = y + (cardH - (ui10LH + smallLH + (isLarge ? 10 : 6))) / 2;
    renderer.drawText(UI_10_FONT_ID, leftX + cardPadX, ty, kTitles[i], true, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, leftX + cardPadX, ty + ui10LH + (isLarge ? 10 : 6), kSubs[i], true,
                      EpdFontFamily::REGULAR);
    y += cardH + cardGap;
  }

  // Primary CTA button anchored cleanly above footer
  const int btnW = isLarge ? 320 : 260;
  const int btnH = isLarge ? 60 : 48;
  const int btnY = bottomY - btnH - (isLarge ? 48 : 34);
  const int btnX = cx - btnW / 2;
  drawButtonBox(renderer, btnX, btnY, btnW, btnH, "Begin Setup  ->", true, UI_10_FONT_ID);
#ifdef KINDLE_PW1_NATIVE
  hits.add(kHitWelcomeBegin, btnX, btnY, btnW, btnH);
#else
  (void)hits;
#endif

  UITheme::drawCenteredText(renderer, Rect{leftX, bottomY - smallLH, innerW, smallLH}, SMALL_FONT_ID,
                            bottomY - smallLH, "Select: Begin Setup   ·   Back: Skip to Home", true,
                            EpdFontFamily::REGULAR);
}

void OnboardingActivity::renderDeviceName(int leftX, int topY, int innerW, int bottomY, bool isLarge,
                                          kindle3::touch::HitList::Builder& hits) {
  const int cx = leftX + innerW / 2;
  const int ui10LH = renderer.getLineHeight(UI_10_FONT_ID);
  const int ui12LH = renderer.getLineHeight(UI_12_FONT_ID);
  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);

#ifdef KINDLE_PW1_NATIVE
  int y = topY + (isLarge ? 64 : 42);
  UITheme::drawCenteredText(renderer, Rect{leftX, y, innerW, ui12LH}, UI_12_FONT_ID, y, "Name Your Kindle", true,
                            EpdFontFamily::BOLD);
  y += ui12LH + (isLarge ? 18 : 12);

  UITheme::drawCenteredText(renderer, Rect{leftX, y, innerW, ui10LH}, UI_10_FONT_ID, y,
                            "Displayed in your Home masthead and About screen.", true, EpdFontFamily::REGULAR);
  y += ui10LH + (isLarge ? 36 : 24);

  UITheme::drawCenteredText(renderer, Rect{leftX, y, innerW, ui10LH}, UI_10_FONT_ID, y,
                            "Tap the box below to edit your Kindle's name.", true, EpdFontFamily::ITALIC);
  y += ui10LH + (isLarge ? 26 : 18);

  const int boxH = isLarge ? 86 : 68;
  renderer.drawRect(leftX, y, innerW, boxH, true);
  renderer.drawRect(leftX + 1, y + 1, innerW - 2, boxH - 2, true);
  hits.add(kHitNameInput, leftX, y, innerW, boxH);

  const int padX = isLarge ? 24 : 18;
  const std::string displayStr =
      deviceName_.empty()
          ? std::string("|")
          : renderer.truncatedText(UI_12_FONT_ID, deviceName_.c_str(), innerW - padX * 2, EpdFontFamily::BOLD);
  renderer.drawText(UI_12_FONT_ID, leftX + padX, y + (boxH - ui12LH) / 2, displayStr.c_str(), true,
                    EpdFontFamily::BOLD);

  y += boxH + (isLarge ? 16 : 12);
  char countBuf[48];
  std::snprintf(countBuf, sizeof(countBuf), "%u / %u characters   (leave blank for \"Cinder\")",
                static_cast<unsigned>(deviceName_.size()), static_cast<unsigned>(kindle3::device_name::kMaxLength));
  UITheme::drawCenteredText(renderer, Rect{leftX, y, innerW, smallLH}, SMALL_FONT_ID, y, countBuf, true,
                            EpdFontFamily::REGULAR);

  const int btnW = isLarge ? 300 : 240;
  const int btnH = isLarge ? 58 : 46;
  const int btnY = bottomY - btnH - (isLarge ? 48 : 34);
  const int btnX = cx - btnW / 2;
  drawButtonBox(renderer, btnX, btnY, btnW, btnH, "Continue  ->", true, UI_10_FONT_ID);
  hits.add(kHitNameContinue, btnX, btnY, btnW, btnH);

  UITheme::drawCenteredText(renderer, Rect{leftX, bottomY - smallLH, innerW, smallLH}, SMALL_FONT_ID,
                            bottomY - smallLH, "Tap Continue when ready", true, EpdFontFamily::REGULAR);
#else
  (void)hits;
  int y = topY + (isLarge ? 70 : 42);
  UITheme::drawCenteredText(renderer, Rect{leftX, y, innerW, ui12LH}, UI_12_FONT_ID, y, "Name Your Kindle", true,
                            EpdFontFamily::BOLD);
  y += ui12LH + (isLarge ? 18 : 12);

  UITheme::drawCenteredText(renderer, Rect{leftX, y, innerW, ui10LH}, UI_10_FONT_ID, y,
                            "Displayed in your Home masthead and About screen.", true, EpdFontFamily::REGULAR);
  y += ui10LH + (isLarge ? 56 : 36);

  // Live QWERTY input frame
  const int boxH = isLarge ? 86 : 68;
  renderer.drawRect(leftX, y, innerW, boxH, true);
  renderer.drawRect(leftX + 1, y + 1, innerW - 2, boxH - 2, true);

  const std::string displayStr = deviceName_ + "|";
  const int padX = isLarge ? 24 : 18;
  renderer.drawText(UI_12_FONT_ID, leftX + padX, y + (boxH - ui12LH) / 2, displayStr.c_str(), true,
                    EpdFontFamily::BOLD);

  y += boxH + (isLarge ? 16 : 12);
  char countBuf[48];
  std::snprintf(countBuf, sizeof(countBuf), "%u / %u characters   (leave blank for \"Cinder\")",
                static_cast<unsigned>(deviceName_.size()), static_cast<unsigned>(kindle3::device_name::kMaxLength));
  UITheme::drawCenteredText(renderer, Rect{leftX, y, innerW, smallLH}, SMALL_FONT_ID, y, countBuf, true,
                            EpdFontFamily::REGULAR);

  y += smallLH + (isLarge ? 42 : 28);
  UITheme::drawCenteredText(renderer, Rect{leftX, y, innerW, ui10LH}, UI_10_FONT_ID, y,
                            "Type directly on the physical keyboard below.", true, EpdFontFamily::ITALIC);

  const int btnW = isLarge ? 300 : 240;
  const int btnH = isLarge ? 58 : 46;
  const int btnY = bottomY - btnH - (isLarge ? 48 : 34);
  drawButtonBox(renderer, cx - btnW / 2, btnY, btnW, btnH, "Continue  ->", true, UI_10_FONT_ID);

  UITheme::drawCenteredText(renderer, Rect{leftX, bottomY - smallLH, innerW, smallLH}, SMALL_FONT_ID,
                            bottomY - smallLH, "Del: Erase   ·   Enter / Select: Continue   ·   Back: Previous", true,
                            EpdFontFamily::REGULAR);
#endif
}

void OnboardingActivity::renderDateTime(int leftX, int topY, int innerW, int bottomY, bool isLarge,
                                        kindle3::touch::HitList::Builder& hits) {
  const int cx = leftX + innerW / 2;
  const int ui10LH = renderer.getLineHeight(UI_10_FONT_ID);
  const int ui12LH = renderer.getLineHeight(UI_12_FONT_ID);
  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);

  int y = topY + (isLarge ? 48 : 34);
#ifndef KINDLE_PW1_NATIVE
  y = topY + (isLarge ? 60 : 34);
#endif
  UITheme::drawCenteredText(renderer, Rect{leftX, y, innerW, ui12LH}, UI_12_FONT_ID, y, "Set Date & Time", true,
                            EpdFontFamily::BOLD);
  y += ui12LH + (isLarge ? 18 : 12);

  // Live formatted preview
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
    std::snprintf(previewBuf, sizeof(previewBuf), "%s, %s %d, %04d  ·  %d:%02d %s", wd, kMonthNames[month_ - 1], day_,
                  year_, h12, minute_, hour24_ >= 12 ? "PM" : "AM");
  } else {
    std::snprintf(previewBuf, sizeof(previewBuf), "%s, %s %d, %04d  ·  %02d:%02d", wd, kMonthNames[month_ - 1], day_,
                  year_, hour24_, minute_);
  }

  UITheme::drawCenteredText(renderer, Rect{leftX, y, innerW, ui10LH}, UI_10_FONT_ID, y, previewBuf, true,
                            EpdFontFamily::BOLD);

  struct FieldDesc {
    const char* label;
    char val[12];
  };
  const int fieldCount = use12Hour_ ? 7 : 6;
  FieldDesc fields[7]{};
  fields[0].label = "YEAR";
  std::snprintf(fields[0].val, sizeof(fields[0].val), "%04d", year_);
#ifdef KINDLE_PW1_NATIVE
  fields[1].label = "MON";
#else
  fields[1].label = "MONTH";
#endif
  std::snprintf(fields[1].val, sizeof(fields[1].val), "%s", kMonthNames[month_ - 1]);
  fields[2].label = "DAY";
  std::snprintf(fields[2].val, sizeof(fields[2].val), "%02d", day_);
#ifdef KINDLE_PW1_NATIVE
  fields[3].label = "HR";
#else
  fields[3].label = "HOUR";
#endif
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
    fields[6].label = "FMT";
    std::snprintf(fields[6].val, sizeof(fields[6].val), "12H");
  } else {
    fields[5].label = "FMT";
    std::snprintf(fields[5].val, sizeof(fields[5].val), "24H");
  }

#ifdef KINDLE_PW1_NATIVE
  const int gridMaxW = std::min(renderer.getScreenWidth() - 68, innerW + 28);
  const int colGap = (fieldCount >= 7) ? 8 : 12;
  const int boxW = (gridMaxW - colGap * (fieldCount - 1)) / fieldCount;
  const int totalGridW = fieldCount * boxW + (fieldCount - 1) * colGap;
  const int gridLeftX = leftX + (innerW - totalGridW) / 2;

  const int labelY = y + ui10LH + (isLarge ? 68 : 42);
  const int upBtnH = isLarge ? 48 : 40;
  const int valBoxH = isLarge ? 66 : 54;
  const int dnBtnH = isLarge ? 48 : 40;
  const int stepGap = 6;
  const int upBtnY = labelY + smallLH + (isLarge ? 10 : 8);
  const int valBoxY = upBtnY + upBtnH + stepGap;
  const int dnBtnY = valBoxY + valBoxH + stepGap;

  int valFontId = UI_12_FONT_ID;
  for (int i = 0; i < fieldCount; ++i) {
    if (renderer.getTextWidth(UI_12_FONT_ID, fields[i].val, EpdFontFamily::BOLD) > boxW - 8) {
      valFontId = UI_10_FONT_ID;
      break;
    }
  }
  if (valFontId == UI_10_FONT_ID) {
    for (int i = 0; i < fieldCount; ++i) {
      if (renderer.getTextWidth(UI_10_FONT_ID, fields[i].val, EpdFontFamily::BOLD) > boxW - 6) {
        valFontId = SMALL_FONT_ID;
        break;
      }
    }
  }
  const int valLH = renderer.getLineHeight(valFontId);

  for (int i = 0; i < fieldCount; ++i) {
    const int bx = gridLeftX + i * (boxW + colGap);
    const bool active = (i == activeField_);

    const int lw = renderer.getTextWidth(SMALL_FONT_ID, fields[i].label,
                                         active ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
    renderer.drawText(SMALL_FONT_ID, bx + (boxW - lw) / 2, labelY, fields[i].label, true,
                      active ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);

    drawStepperButton(renderer, bx, upBtnY, boxW, upBtnH, true);
    hits.add(kHitClockUpBase + i, bx, upBtnY, boxW, upBtnH);

    if (active) {
      renderer.fillRect(bx, valBoxY, boxW, valBoxH, true);
    } else {
      renderer.drawRect(bx, valBoxY, boxW, valBoxH, true);
    }
    hits.add(kHitClockValBase + i, bx, valBoxY, boxW, valBoxH);

    const int vw = renderer.getTextWidth(valFontId, fields[i].val, EpdFontFamily::BOLD);
    renderer.drawText(valFontId, bx + (boxW - vw) / 2, valBoxY + (valBoxH - valLH) / 2, fields[i].val, !active,
                      EpdFontFamily::BOLD);

    drawStepperButton(renderer, bx, dnBtnY, boxW, dnBtnH, false);
    hits.add(kHitClockDownBase + i, bx, dnBtnY, boxW, dnBtnH);
  }

  const int hintY = dnBtnY + dnBtnH + (isLarge ? 44 : 30);
  UITheme::drawCenteredText(renderer, Rect{leftX, hintY, innerW, smallLH}, SMALL_FONT_ID, hintY,
                            "Tap arrows to adjust · Tap Save & Continue when done", true, EpdFontFamily::REGULAR);

  const int btnW = isLarge ? 300 : 250;
  const int btnH = isLarge ? 58 : 46;
  const int btnY = bottomY - btnH - (isLarge ? 48 : 34);
  const int btnX = cx - btnW / 2;
  drawButtonBox(renderer, btnX, btnY, btnW, btnH, "Save & Continue  ->", true, UI_10_FONT_ID);
  hits.add(kHitClockSave, btnX, btnY, btnW, btnH);
#else
  (void)hits;
  y += ui10LH + (isLarge ? 74 : 52);

  const int gap = isLarge ? 12 : 6;
  const int boxW = (innerW - gap * (fieldCount - 1)) / fieldCount;
  const int boxH = isLarge ? 92 : 74;
  const int valFontId = (fieldCount >= 7 && !isLarge) ? UI_10_FONT_ID : UI_12_FONT_ID;
  const int valLH = renderer.getLineHeight(valFontId);

  for (int i = 0; i < fieldCount; ++i) {
    const int bx = leftX + i * (boxW + gap);
    const bool active = (i == activeField_);

    const int lw = renderer.getTextWidth(SMALL_FONT_ID, fields[i].label);
    renderer.drawText(SMALL_FONT_ID, bx + (boxW - lw) / 2, y - smallLH - (isLarge ? 26 : 20), fields[i].label, true,
                      active ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);

    if (active) {
      const int fcx = bx + boxW / 2;
      const int upY = y - (isLarge ? 12 : 10);
      const int dnY = y + boxH + (isLarge ? 12 : 10);
      const int sz = isLarge ? 7 : 6;
      const int upX[3] = {fcx, fcx - sz, fcx + sz};
      const int upPtsY[3] = {upY - sz, upY, upY};
      renderer.fillPolygon(upX, upPtsY, 3, true);
      const int dnX[3] = {fcx, fcx - sz, fcx + sz};
      const int dnPtsY[3] = {dnY + sz, dnY, dnY};
      renderer.fillPolygon(dnX, dnPtsY, 3, true);
      renderer.fillRect(bx, y, boxW, boxH, true);
    } else {
      renderer.drawRect(bx, y, boxW, boxH, true);
    }

    const int vw = renderer.getTextWidth(valFontId, fields[i].val, EpdFontFamily::BOLD);
    renderer.drawText(valFontId, bx + (boxW - vw) / 2, y + (boxH - valLH) / 2, fields[i].val, !active,
                      EpdFontFamily::BOLD);
  }

  const int fmtY = y + boxH + (isLarge ? 56 : 40);
  UITheme::drawCenteredText(renderer, Rect{leftX, fmtY, innerW, smallLH}, SMALL_FONT_ID, fmtY,
                            "Select FMT column and press Up/Down to switch 12H / 24H", true, EpdFontFamily::REGULAR);

  const int btnW = isLarge ? 300 : 250;
  const int btnH = isLarge ? 58 : 46;
  const int btnY = bottomY - btnH - (isLarge ? 48 : 34);
  drawButtonBox(renderer, cx - btnW / 2, btnY, btnW, btnH, "Save & Continue  ->", true, UI_10_FONT_ID);

  UITheme::drawCenteredText(renderer, Rect{leftX, bottomY - smallLH, innerW, smallLH}, SMALL_FONT_ID,
                            bottomY - smallLH, "Up/Down: Adjust   ·   Left/Right: Field   ·   Select: Save", true,
                            EpdFontFamily::REGULAR);
#endif
}

void OnboardingActivity::renderReady(int leftX, int topY, int innerW, int bottomY, bool isLarge,
                                     kindle3::touch::HitList::Builder& hits) {
  const int cx = leftX + innerW / 2;
  const int ui10LH = renderer.getLineHeight(UI_10_FONT_ID);
  const int ui12LH = renderer.getLineHeight(UI_12_FONT_ID);
  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);

  const int diamondR = isLarge ? 26 : 20;
  const int diamondY = topY + (isLarge ? 76 : 46);
  drawEmberDiamond(renderer, cx, diamondY, diamondR);

  int y = diamondY + diamondR + (isLarge ? 32 : 20);
  UITheme::drawCenteredText(renderer, Rect{leftX, y, innerW, ui12LH}, UI_12_FONT_ID, y, "You're All Set", true,
                            EpdFontFamily::BOLD);
  y += ui12LH + (isLarge ? 14 : 10);

  UITheme::drawCenteredText(renderer, Rect{leftX, y, innerW, ui10LH}, UI_10_FONT_ID, y,
                            "Open the short CinderOS guide to learn the key shortcuts.", true, EpdFontFamily::ITALIC);
  y += ui10LH + (isLarge ? 38 : 26);

  // Summary box
  char timeBuf[64];
  if (use12Hour_) {
    int h12 = hour24_ % 12;
    if (h12 == 0) h12 = 12;
    std::snprintf(timeBuf, sizeof(timeBuf), "%s %d, %04d  ·  %d:%02d %s", kMonthNames[month_ - 1], day_, year_, h12,
                  minute_, hour24_ >= 12 ? "PM" : "AM");
  } else {
    std::snprintf(timeBuf, sizeof(timeBuf), "%s %d, %04d  ·  %02d:%02d", kMonthNames[month_ - 1], day_, year_, hour24_,
                  minute_);
  }

  const int rowH = isLarge ? 56 : 44;
  const int sumH = rowH * 3;
  const int padX = isLarge ? 22 : 16;
  renderer.drawRect(leftX, y, innerW, sumH, true);

  struct SumRow {
    const char* k;
    const char* v;
  };
  const SumRow rows[3] = {
      {"Device Name", deviceName_.c_str()},
      {"Date & Time", timeBuf},
      {"Starter Guide", "Welcome to CinderOS (EPUB)"},
  };
  for (int i = 0; i < 3; ++i) {
    const int ry = y + i * rowH;
    if (i > 0) renderer.drawLine(leftX, ry, leftX + innerW, ry, true);
    const int ty = ry + (rowH - ui10LH) / 2;
    renderer.drawText(UI_10_FONT_ID, leftX + padX, ty, rows[i].k, true, EpdFontFamily::REGULAR);
    const int vw = renderer.getTextWidth(UI_10_FONT_ID, rows[i].v, EpdFontFamily::BOLD);
    renderer.drawText(UI_10_FONT_ID, leftX + innerW - padX - vw, ty, rows[i].v, true, EpdFontFamily::BOLD);
  }

  // Two clear action buttons
  const int btnW = isLarge ? 360 : 300;
  const int btnH = isLarge ? 58 : 48;
  const int btnGap = isLarge ? 16 : 12;
  const int btn2Y = bottomY - btnH - (isLarge ? 44 : 30);
  const int btn1Y = btn2Y - btnH - btnGap;
  const int btnX = cx - btnW / 2;

  drawButtonBox(renderer, btnX, btn1Y, btnW, btnH, "Open Welcome Guide", readyChoice_ == 0, UI_10_FONT_ID);
  drawButtonBox(renderer, btnX, btn2Y, btnW, btnH, "Go to Home Screen", readyChoice_ == 1, UI_10_FONT_ID);
#ifdef KINDLE_PW1_NATIVE
  hits.add(kHitReadyGuide, btnX, btn1Y, btnW, btnH);
  hits.add(kHitReadyHome, btnX, btn2Y, btnW, btnH);
#else
  (void)hits;
#endif

  UITheme::drawCenteredText(renderer, Rect{leftX, bottomY - smallLH, innerW, smallLH}, SMALL_FONT_ID,
                            bottomY - smallLH, "Up/Down: Choose   ·   Select: Finish   ·   Back: Previous", true,
                            EpdFontFamily::REGULAR);
}

void OnboardingActivity::render(RenderLock&&) {
#ifdef KINDLE_PW1_NATIVE
  HeaderBackTapTarget::clear();
#endif
  kindle3::touch::HitList::Builder hits(gOnboardingHits);

  const int pageW = renderer.getScreenWidth();
  const int pageH = renderer.getScreenHeight();
  const bool isLarge = (pageH >= 1000);
  const int padX = isLarge ? 48 : 30;
  const int topY = isLarge ? 42 : 28;
  const int innerW = pageW - padX * 2;
  const int bottomY = pageH - (isLarge ? 38 : 26);

  renderer.clearScreen();

  // Top editorial frame bar + step rail
  renderStepRail(padX, topY, innerW, isLarge, hits);
  const int railBottom = topY + renderer.getLineHeight(SMALL_FONT_ID) + (isLarge ? 26 : 18);

  switch (step_) {
    case Step::Welcome:
      renderWelcome(padX, railBottom, innerW, bottomY, isLarge, hits);
      break;
    case Step::DeviceName:
      renderDeviceName(padX, railBottom, innerW, bottomY, isLarge, hits);
      break;
    case Step::DateTime:
      renderDateTime(padX, railBottom, innerW, bottomY, isLarge, hits);
      break;
    case Step::Ready:
      renderReady(padX, railBottom, innerW, bottomY, isLarge, hits);
      break;
  }

  hits.commit();
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
