#include "HalPowerManager.h"

#include <BatteryMonitor.h>
#include "HalGPIO.h"

HalPowerManager powerManager;

namespace {
BatteryMonitor pw1Battery;
}

void HalPowerManager::begin() { pw1Battery.begin(); }

void HalPowerManager::startDeepSleep(HalGPIO &gpio, bool /*wakeOnHeldButton*/) const {
  gpio.startDeepSleep();
}

void HalPowerManager::setPowerSaving(bool /*enable*/) {}

uint16_t HalPowerManager::getBatteryPercentage() const {
  return static_cast<uint16_t>(pw1Battery.getPercentage());
}

HalPowerManager::Lock::Lock() {}
HalPowerManager::Lock::~Lock() {}
