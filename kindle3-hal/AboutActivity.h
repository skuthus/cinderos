#pragma once

#include <string>

#include "activities/Activity.h"
#include "components/UITheme.h"

// Editorial About CinderOS screen with live hardware/system information and a
// built-in Acknowledgements & Licenses viewer.
class AboutActivity final : public Activity {
 public:
  explicit AboutActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  struct SystemInfo {
    std::string deviceName;
    std::string modelName;
    std::string osLine;
    std::string kernelLine;
    std::string cpuLine;
    std::string displayLine;
    std::string memoryLine;
    std::string storageLine;
    std::string uptimeLine;
    std::string batteryLine;
    std::string uiFontLine;
    std::string readingLine;
  };

  SystemInfo info_{};
  bool showingLicenses_ = false;
  int licensePage_ = 0;

  void collectSystemInfo();
  void renderAbout(const Rect& content, int pageWidth, int pageHeight);
  void renderLicenses(const Rect& content, int pageWidth, int pageHeight);
  int licensePageCount(int pageHeight) const;
};
