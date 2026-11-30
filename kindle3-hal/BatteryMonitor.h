#pragma once

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>

// Reads Kindle Keyboard 3 ("Luigi") and Kindle DX ("Mario"/"Nell") battery telemetry
// with zero main-thread blocking (sysfs direct reads on K3; async gasgauge-info on DX).
class BatteryMonitor {
 public:
  BatteryMonitor(int /*pin*/ = 0, int /*factor*/ = -1) {}
  void begin() { refresh(true); }
  static bool loadDesignCapacity() { return false; }

  int getVoltage() {
    refresh(false);
    return cachedVoltageMv_.load(std::memory_order_relaxed);
  }

  int getPercentage() {
    refresh(false);
    return cachedPercent_.load(std::memory_order_relaxed);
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
    if (!force && hasSample_ && (now - lastSample_) < std::chrono::seconds(30)) {
      return;
    }
    lastSample_ = now;
    hasSample_ = true;

    int pct = -1;
    if (readSysfsInt("/sys/devices/system/luigi_battery/luigi_battery0/battery_capacity", pct) ||
        readSysfsInt("/sys/devices/system/yoshi_battery/yoshi_battery0/battery_capacity", pct)) {
      if (pct < 0) pct = 0;
      if (pct > 100) pct = 100;
      cachedPercent_.store(pct, std::memory_order_relaxed);
      cachedVoltageMv_.store(3400 + (pct * 800) / 100, std::memory_order_relaxed);
    } else if (!asyncInFlight_.exchange(true, std::memory_order_acq_rel)) {
      // Kindle DX / Mario platform exposes SoC via gasgauge-info; run off the UI thread
      // so fork()/exec() never introduces a 150-300 ms page-turn stutter.
      std::atomic<int> *pctTarget = &cachedPercent_;
      std::atomic<int> *mvTarget = &cachedVoltageMv_;
      std::atomic<bool> *busyFlag = &asyncInFlight_;
      std::thread([pctTarget, mvTarget, busyFlag] {
        if (FILE *p = popen("gasgauge-info -s 2>/dev/null", "r")) {
          int v = -1;
          if (std::fscanf(p, "%d", &v) == 1) {
            if (v < 0) v = 0;
            if (v > 100) v = 100;
            pctTarget->store(v, std::memory_order_relaxed);
            mvTarget->store(3400 + (v * 800) / 100, std::memory_order_relaxed);
          }
          pclose(p);
        }
        busyFlag->store(false, std::memory_order_release);
      }).detach();
    }

    int mv = -1;
    if ((readSysfsInt("/sys/devices/system/luigi_battery/luigi_battery0/battery_voltage", mv) ||
         readSysfsInt("/sys/devices/platform/charger/vbatt", mv)) &&
        mv > 2000) {
      cachedVoltageMv_.store(mv, std::memory_order_relaxed);
    }
  }

  std::atomic<int> cachedPercent_{100};
  std::atomic<int> cachedVoltageMv_{4150};
  std::atomic<bool> asyncInFlight_{false};
  bool hasSample_ = false;
  std::chrono::steady_clock::time_point lastSample_{};
};
