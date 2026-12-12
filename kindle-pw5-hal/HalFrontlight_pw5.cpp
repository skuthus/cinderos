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

// Kindle Paperwhite 5 ("Bellatrix") dual-channel frontlight (fp9966 LED driver):
// - Brightness (0..24): com.lab126.powerd flIntensity (canTurnFrontlightOff = true)
// - Warmth (0..24):     com.lab126.powerd currentAmberLevel
constexpr const char *kLipcGetProp = "/usr/bin/lipc-get-prop";
constexpr const char *kLipcSetProp = "/usr/bin/lipc-set-prop";

bool getLipcPowerdInt(const char *prop, int &out) {
  if (access(kLipcGetProp, X_OK) != 0) return false;
  char cmd[128];
  std::snprintf(cmd, sizeof(cmd), "%s com.lab126.powerd %s 2>/dev/null", kLipcGetProp, prop);
  FILE *p = popen(cmd, "r");
  if (!p) return false;
  int v = -1;
  const bool ok = (std::fscanf(p, "%d", &v) == 1);
  pclose(p);
  if (ok) out = v;
  return ok;
}

struct FrontlightWorker {
  std::mutex mu;
  std::condition_variable cv;
  bool started = false;
  bool dirty = false;
  bool targetOn = false;
  uint8_t targetPercent = 0;
  uint8_t targetWarmth = 0;

  static void setLipcPowerdInt(const char *prop, int level) {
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
      execl(kLipcSetProp, kLipcSetProp, "-i", "com.lab126.powerd", prop, buf, nullptr);
      _exit(127);
    } else if (pid > 0) {
      int status = 0;
      waitpid(pid, &status, 0);
    }
  }

  static void applyHardware(bool on, uint8_t percent, uint8_t warmth) {
    const int warmLevel = std::clamp((static_cast<int>(warmth) * 24 + 50) / 100, 0, 24);
    if (!on || percent == 0) {
      setLipcPowerdInt("flIntensity", 0);
      return;
    }
    const int brightLevel = std::clamp((static_cast<int>(percent) * 24 + 50) / 100, 1, 24);
    setLipcPowerdInt("flIntensity", brightLevel);
    setLipcPowerdInt("currentAmberLevel", warmLevel);
  }

  void ensureStartedLocked() {
    if (started) return;
    started = true;
    std::thread([this]() {
      while (true) {
        bool on = false;
        uint8_t pct = 0;
        uint8_t warm = 0;
        {
          std::unique_lock<std::mutex> lock(mu);
          cv.wait(lock, [this]() { return dirty; });
          on = targetOn;
          pct = targetPercent;
          warm = targetWarmth;
          dirty = false;
        }
        applyHardware(on, pct, warm);
      }
    }).detach();
  }

  void schedule(bool on, uint8_t percent, uint8_t warmth) {
    std::lock_guard<std::mutex> lock(mu);
    targetOn = on;
    targetPercent = percent;
    targetWarmth = warmth;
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

void HalFrontlight::begin(uint8_t brightness, uint8_t warmth, bool on) {
  if (!present()) return;
  lastBrightness = std::min<uint8_t>(brightness, 100);
  lastWarmth = std::min<uint8_t>(warmth, 100);
  lit = on && lastBrightness > 0;

  // If CinderOS is launching with saved frontlight off (e.g. first run or KUAL launch),
  // inherit the Kindle's live powerd frontlight + warmth levels instead of turning off the light.
  if (!lit) {
    int hwIntensity = -1;
    int hwAmber = -1;
    if (getLipcPowerdInt("flIntensity", hwIntensity) && hwIntensity > 0) {
      lit = true;
      lastBrightness = static_cast<uint8_t>(std::clamp((hwIntensity * 100 + 12) / 24, 1, 100));
      if (getLipcPowerdInt("currentAmberLevel", hwAmber) && hwAmber >= 0) {
        lastWarmth = static_cast<uint8_t>(std::clamp((hwAmber * 100 + 12) / 24, 0, 100));
      }
      std::fprintf(stderr, "[PW5-FL] inherited live powerd state: on, brightness=%u%% (%d/24), warmth=%u%% (%d/24)\n",
                   static_cast<unsigned>(lastBrightness), hwIntensity, static_cast<unsigned>(lastWarmth), hwAmber);
      return;
    }
  }

  std::fprintf(stderr, "[PW5-FL] init: %s, brightness=%u%%, warmth=%u%%\n", lit ? "on" : "off",
               static_cast<unsigned>(lastBrightness), static_cast<unsigned>(lastWarmth));
  worker().schedule(lit, lastBrightness, lastWarmth);
}

bool HalFrontlight::present() const { return BoardConfig::hasPwmFrontlight(); }

bool HalFrontlight::hasColorTemperature() const { return true; }

void HalFrontlight::setBrightness(uint8_t percent) {
  lastBrightness = std::min<uint8_t>(percent, 100);
  if (lastBrightness == 0) {
    lit = false;
  }
  worker().schedule(lit, lastBrightness, lastWarmth);
}

void HalFrontlight::setWarmth(uint8_t warmPercent) {
  lastWarmth = std::min<uint8_t>(warmPercent, 100);
  worker().schedule(lit, lastBrightness, lastWarmth);
}

void HalFrontlight::setOn(bool on) {
  lit = present() && on;
  if (lit && lastBrightness == 0) {
    lastBrightness = 10;
  }
  worker().schedule(lit, lastBrightness, lastWarmth);
}

uint8_t HalFrontlight::brightness() const { return lastBrightness; }

uint8_t HalFrontlight::warmth() const { return lastWarmth; }

bool HalFrontlight::isOn() const { return lit; }
