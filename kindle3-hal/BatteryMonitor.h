#pragma once

#include <chrono>
#include <cstdio>
#include <cstdlib>

// Reads Kindle Keyboard 3 ("Luigi") battery telemetry from sysfs, with
// graceful fallback to gasgauge-info or defaults when running off-device.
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
    if (readSysfsInt("/sys/devices/system/luigi_battery/luigi_battery0/battery_capacity", pct) ||
        readSysfsInt("/sys/devices/system/yoshi_battery/yoshi_battery0/battery_capacity", pct)) {
      if (pct < 0) pct = 0;
      if (pct > 100) pct = 100;
      cachedPercent_ = pct;
      cachedVoltageMv_ = 3400 + (pct * 800) / 100;
    } else if (FILE *p = popen("gasgauge-info -s 2>/dev/null", "r")) {
      // Kindle DX / Mario platform exposes battery SoC via gasgauge-info (cached 30 s).
      if (std::fscanf(p, "%d", &pct) == 1) {
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        cachedPercent_ = pct;
        cachedVoltageMv_ = 3400 + (pct * 800) / 100;
      }
      pclose(p);
    }

    int mv = -1;
    if ((readSysfsInt("/sys/devices/system/luigi_battery/luigi_battery0/battery_voltage", mv) ||
         readSysfsInt("/sys/devices/platform/charger/vbatt", mv)) &&
        mv > 2000) {
      cachedVoltageMv_ = mv;
    }
  }

  int cachedPercent_ = 100;
  int cachedVoltageMv_ = 4150;
  bool hasSample_ = false;
  std::chrono::steady_clock::time_point lastSample_{};
};
