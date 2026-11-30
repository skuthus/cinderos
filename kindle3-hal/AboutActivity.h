#pragma once

#include <string>

#include "activities/Activity.h"

// Editorial Cinder OS About screen with an embedded live hardware fetch panel
// (OS, kernel, host, CPU clock, resolution, memory, storage, uptime, battery,
// and 4-shade Pearl grayscale palette swatches).
class AboutActivity final : public Activity {
 public:
  explicit AboutActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  struct SystemFetchInfo {
    std::string deviceName;
    std::string hostSlug;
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

  SystemFetchInfo info_{};
  void collectSystemInfo();
};
