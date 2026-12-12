#include "HalPowerManager.h"

#include <BatteryMonitor.h>
#include "HalGPIO.h"

HalPowerManager powerManager;

namespace {
BatteryMonitor pw5Battery;
}

void HalPowerManager::begin() { pw5Battery.begin(); }

void HalPowerManager::startDeepSleep(HalGPIO &gpio, bool /*wakeOnHeldButton*/) const {
  gpio.startDeepSleep();
}

void HalPowerManager::setPowerSaving(bool /*enable*/) {}

uint16_t HalPowerManager::getBatteryPercentage() const {
  return static_cast<uint16_t>(pw5Battery.getPercentage());
}

HalPowerManager::Lock::Lock() {}
HalPowerManager::Lock::~Lock() {}
