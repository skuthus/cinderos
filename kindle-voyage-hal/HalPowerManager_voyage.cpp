#include "HalPowerManager.h"

#include <BatteryMonitor.h>
#include "HalGPIO.h"

HalPowerManager powerManager;

namespace {
BatteryMonitor voyageBattery;
}

void HalPowerManager::begin() { voyageBattery.begin(); }

void HalPowerManager::startDeepSleep(HalGPIO &gpio, bool /*wakeOnHeldButton*/) const {
  gpio.startDeepSleep();
}

void HalPowerManager::setPowerSaving(bool /*enable*/) {}

uint16_t HalPowerManager::getBatteryPercentage() const {
  return static_cast<uint16_t>(voyageBattery.getPercentage());
}

HalPowerManager::Lock::Lock() {}
HalPowerManager::Lock::~Lock() {}
