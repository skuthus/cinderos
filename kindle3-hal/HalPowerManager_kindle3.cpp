#include "HalPowerManager.h"

#include "BatteryMonitor.h"
#include "HalGPIO.h"

HalPowerManager powerManager;

namespace {
BatteryMonitor kindleBattery;
}

void HalPowerManager::begin() { kindleBattery.begin(); }

void HalPowerManager::startDeepSleep(HalGPIO &gpio, bool /*wakeOnHeldButton*/) const {
  // On Kindle Keyboard 3, entering "sleep" from CrossPoint exits cleanly back
  // to KUAL / Kindle OS (where the launcher restores framework and screensaver).
  gpio.startDeepSleep();
}

void HalPowerManager::setPowerSaving(bool /*enable*/) {}

uint16_t HalPowerManager::getBatteryPercentage() const {
  return static_cast<uint16_t>(kindleBattery.getPercentage());
}

HalPowerManager::Lock::Lock() {}
HalPowerManager::Lock::~Lock() {}
