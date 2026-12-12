#pragma once

#include <chrono>
#include <cstdio>
#include <cstdlib>

// Reads Kindle Paperwhite 5 ("Bellatrix", bd71827 PMIC) battery telemetry from sysfs,
// with graceful fallbacks when running off-device.
class BatteryMonitor {
 public:
  BatteryMonitor(int /*pin*/ = 0, int /*factor*/ = -1) {}
  void begin() { refresh(true); }
  static bool loadDesignCapacity() { return false; }

  int getVoltage() {
    refresh(false);
    return cachedVoltageMv_;
  }

  int getPercentage() {
    refresh(false);
    return cachedPercent_;
  }

 private:
  static bool readSysfsInt(const char *path, int &out) {
    FILE *f = std::fopen(path, "r");
    if (!f) return false;
    int v = 0;
    const bool ok = (std::fscanf(f, "%d", &v) == 1);
    std::fclose(f);
    if (ok) out = v;
    return ok;
  }

  void refresh(bool force) {
    using clock = std::chrono::steady_clock;
    const auto now = clock::now();
    if (!force && hasSample_ && (now - lastSample_) < std::chrono::seconds(15)) {
      return;
    }
    lastSample_ = now;
    hasSample_ = true;

    int pct = -1;
    if (readSysfsInt("/sys/class/power_supply/bd71827_bat/capacity", pct) ||
        readSysfsInt("/sys/class/power_supply/max77796-battery/capacity", pct) ||
        readSysfsInt("/sys/class/power_supply/battery/capacity", pct)) {
      if (pct < 0) pct = 0;
      if (pct > 100) pct = 100;
      cachedPercent_ = pct;
      cachedVoltageMv_ = 3400 + (pct * 800) / 100;
    }

    int mv = -1;
    if ((readSysfsInt("/sys/class/power_supply/bd71827_bat/voltage_now", mv) ||
         readSysfsInt("/sys/class/power_supply/max77796-battery/voltage_now", mv) ||
         readSysfsInt("/sys/class/power_supply/battery/voltage_now", mv)) &&
        mv > 2000) {
      if (mv > 100000) mv /= 1000;  // microvolts -> millivolts
      cachedVoltageMv_ = mv;
    }
  }

  int cachedPercent_ = 100;
  int cachedVoltageMv_ = 4150;
  bool hasSample_ = false;
  std::chrono::steady_clock::time_point lastSample_{};
};
