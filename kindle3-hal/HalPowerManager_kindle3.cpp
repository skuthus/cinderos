#include "HalPowerManager.h"

#include "Arduino.h"
#include "BatteryMonitor.h"
#include "HalGPIO.h"

HalPowerManager powerManager;

namespace {
BatteryMonitor kindleBattery;
bool cachedBatteryValid = false;
uint16_t cachedBatteryPct = 100;
unsigned long cachedBatteryAtMs = 0;
constexpr unsigned long kBatteryCacheMs = 30000;
}  // namespace

void HalPowerManager::begin() {
  kindleBattery.begin();
  cachedBatteryPct = static_cast<uint16_t>(kindleBattery.getPercentage());
  cachedBatteryAtMs = millis();
  cachedBatteryValid = true;
}

void HalPowerManager::startDeepSleep(HalGPIO &gpio, bool /*wakeOnHeldButton*/) const {
  // On Kindle Keyboard 3, entering "sleep" from CrossPoint exits cleanly back
  // to KUAL / Kindle OS (where the launcher restores framework and screensaver).
  gpio.startDeepSleep();
}

void HalPowerManager::setPowerSaving(bool /*enable*/) {}

uint16_t HalPowerManager::getBatteryPercentage() const {
  const unsigned long now = millis();
  if (!cachedBatteryValid || (now - cachedBatteryAtMs) >= kBatteryCacheMs) {
    cachedBatteryPct = static_cast<uint16_t>(kindleBattery.getPercentage());
    cachedBatteryAtMs = now;
    cachedBatteryValid = true;
  }
  return cachedBatteryPct;
}

HalPowerManager::Lock::Lock() {}
HalPowerManager::Lock::~Lock() {}
