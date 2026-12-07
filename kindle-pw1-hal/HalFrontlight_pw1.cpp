#include "HalFrontlight.h"

#include <BoardConfig.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>

namespace {

// PW1 (2012) frontlight driver; the max77696 path is kept as a harmless fallback.
constexpr const char *kBacklightSysfsPaths[] = {
    "/sys/devices/system/fl_tps6116x/fl_tps6116x0/fl_intensity",
    "/sys/class/backlight/max77696-bl/brightness",
};
constexpr const char *kLipcSetProp = "/usr/bin/lipc-set-prop";

struct FrontlightWorker {
  std::mutex mu;
  std::condition_variable cv;
  bool started = false;
  bool dirty = false;
  bool targetOn = false;
  uint8_t targetPercent = 0;

  static void writeSysfsZero() {
    for (const char *path : kBacklightSysfsPaths) {
      const int fd = open(path, O_WRONLY);
      if (fd < 0) continue;
      ssize_t ignored = write(fd, "0\n", 2);
      (void)ignored;
      close(fd);
      return;
    }
  }

  static void setLipcFlIntensity(int level) {
    if (access(kLipcSetProp, X_OK) != 0) return;
    char buf[8];
    std::snprintf(buf, sizeof(buf), "%d", level);
    const pid_t pid = fork();
    if (pid == 0) {
      const int devnull = open("/dev/null", O_WRONLY);
      if (devnull >= 0) {
        dup2(devnull, STDOUT_FILENO);
        dup2(devnull, STDERR_FILENO);
        close(devnull);
      }
      execl(kLipcSetProp, kLipcSetProp, "-i", "com.lab126.powerd", "flIntensity", buf, nullptr);
      _exit(127);
    } else if (pid > 0) {
      int status = 0;
      waitpid(pid, &status, 0);
    }
  }

  static void applyHardware(bool on, uint8_t percent) {
    if (!on || percent == 0) {
      // On PW1-PW3 powerd flIntensity=0 leaves the LED dimly lit; set both
      // powerd (so resume stays consistent) and sysfs=0 (to truly cut power).
      setLipcFlIntensity(0);
      writeSysfsZero();
      return;
    }
    const int level = std::clamp((static_cast<int>(percent) * 24 + 50) / 100, 1, 24);
    setLipcFlIntensity(level);
  }

  void ensureStartedLocked() {
    if (started) return;
    started = true;
    std::thread([this]() {
      while (true) {
        bool on = false;
        uint8_t pct = 0;
        {
          std::unique_lock<std::mutex> lock(mu);
          cv.wait(lock, [this]() { return dirty; });
          on = targetOn;
          pct = targetPercent;
          dirty = false;
        }
        applyHardware(on, pct);
      }
    }).detach();
  }

  void schedule(bool on, uint8_t percent) {
    std::lock_guard<std::mutex> lock(mu);
    targetOn = on;
    targetPercent = percent;
    dirty = true;
    ensureStartedLocked();
    cv.notify_one();
  }
};

FrontlightWorker &worker() {
  static FrontlightWorker w;
  return w;
}

}  // namespace

HalFrontlight &HalFrontlight::getInstance() {
  static HalFrontlight instance;
  return instance;
}

void HalFrontlight::begin(uint8_t brightness, uint8_t /*warmth*/, bool on) {
  if (!present()) return;
  lastBrightness = std::min<uint8_t>(brightness, 100);
  lastWarmth = 0;
  lit = on && lastBrightness > 0;
  std::fprintf(stderr, "[PW1-FL] init: %s, brightness=%u%%\n", lit ? "on" : "off",
               static_cast<unsigned>(lastBrightness));
  worker().schedule(lit, lastBrightness);
}

bool HalFrontlight::present() const { return BoardConfig::hasPwmFrontlight(); }

bool HalFrontlight::hasColorTemperature() const { return false; }

void HalFrontlight::setBrightness(uint8_t percent) {
  lastBrightness = std::min<uint8_t>(percent, 100);
  if (lastBrightness == 0) {
    lit = false;
  }
  worker().schedule(lit, lastBrightness);
}

void HalFrontlight::setWarmth(uint8_t /*warmPercent*/) {}

void HalFrontlight::setOn(bool on) {
  lit = present() && on;
  if (lit && lastBrightness == 0) {
    lastBrightness = 10;
  }
  worker().schedule(lit, lastBrightness);
}

uint8_t HalFrontlight::brightness() const { return lastBrightness; }

uint8_t HalFrontlight::warmth() const { return 0; }

bool HalFrontlight::isOn() const { return lit; }
