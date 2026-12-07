#pragma once

#include <string>

#include "KindleTouch.h"
#include "activities/Activity.h"
#include "util/ButtonNavigator.h"

namespace kindle3::onboarding {

// Relative path under the Kindle storage root (/mnt/us) used by ActivityManager::goToReader().
inline constexpr const char* kWelcomeGuideRelPath = "/documents/Welcome to CinderOS.epub";

bool isCompleted();
void markCompleted();
void resetCompleted();

// Ensures /documents/Welcome to CinderOS.epub exists on user storage by copying from the
// bundled extension copy if available. Returns true if the guide file is ready to open.
bool ensureWelcomeGuideInstalled();

}  // namespace kindle3::onboarding

class OnboardingActivity final : public Activity {
 public:
  OnboardingActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  enum class Step : uint8_t {
    Welcome = 0,
    DeviceName = 1,
    DateTime = 2,
    Ready = 3,
  };

  ButtonNavigator buttonNavigator;
  Step step_ = Step::Welcome;

  // Step 2: Device Name
  std::string deviceName_;

  // Step 3: Date & Time
  bool use12Hour_ = true;
  int activeField_ = 3;  // 0=Year, 1=Month, 2=Day, 3=Hour, 4=Min, 5=AM/PM (12h), last=FMT (12h/24h)
  int year_ = 2026;
  int month_ = 12;
  int day_ = 1;
  int hour24_ = 12;
  int minute_ = 0;

  // Step 4: Ready choice (0 = Open Welcome Guide, 1 = Go to Home Screen)
  int readyChoice_ = 0;

  void enterStep(Step next);
  void saveDeviceName();
  void initDateTimeFields();
  void adjustDateTimeField(int delta);
  void saveDateTime();
  void finishAndLaunch(bool openGuide);

  void renderStepRail(int leftX, int topY, int innerW, bool isLarge, kindle3::touch::HitList::Builder& hits);
  void renderWelcome(int leftX, int topY, int innerW, int bottomY, bool isLarge,
                     kindle3::touch::HitList::Builder& hits);
  void renderDeviceName(int leftX, int topY, int innerW, int bottomY, bool isLarge,
                        kindle3::touch::HitList::Builder& hits);
  void renderDateTime(int leftX, int topY, int innerW, int bottomY, bool isLarge,
                      kindle3::touch::HitList::Builder& hits);
  void renderReady(int leftX, int topY, int innerW, int bottomY, bool isLarge, kindle3::touch::HitList::Builder& hits);
};
