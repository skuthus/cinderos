#pragma once

#include <Arduino.h>
#include <HalGPIO.h>
#include <InputManager.h>
#include <Logging.h>
#include <freertos/semphr.h>

#include <cassert>
#include <cstdlib>

class HalPowerManager;
extern HalPowerManager powerManager;

class HalPowerManager {
  int normalFreq = 0;
  bool isLowPower = false;

  enum LockMode { None, NormalSpeed };
  LockMode currentLockMode = None;
  SemaphoreHandle_t modeMutex = nullptr;

 public:
  static constexpr int LOW_POWER_FREQ = 10;
  static constexpr unsigned long IDLE_POWER_SAVING_MS = 3000;
  static constexpr unsigned long IDLE_DOWNCLOCK_MS = 500;
  static constexpr unsigned long IDLE_LIGHT_SLEEP_MS = 1000;
  static constexpr unsigned long BATTERY_POLL_MS = 1500;
  static constexpr unsigned long LIGHT_SLEEP_SLICE_MS = 50;
  static constexpr unsigned long BUSY_SLEEP_SLICE_MS = 20;

  void begin();
  void setPowerSaving(bool enabled);

  bool lightSleep(const HalGPIO &) const {
    delay(50);
    return true;
  }
  bool onEinkBusyWaitSlice(int8_t, uint8_t) { return false; }
  void noteMainLoopIteration() {}
  void noteRenderWaitBegin() {}
  void noteRenderWaitEnd() {}

  void startDeepSleep(HalGPIO &gpio, bool wakeOnHeldButton = false) const;
  [[noreturn]] void sleepOnExpanderKey() const { std::abort(); }

  uint16_t getBatteryPercentage() const;
  bool readBatteryPercentage(uint16_t &percent) const {
    percent = getBatteryPercentage();
    return true;
  }

  class Lock {
    friend class HalPowerManager;
    bool valid = false;

   public:
    explicit Lock();
    ~Lock();

    Lock(const Lock &) = delete;
    Lock &operator=(const Lock &) = delete;
    Lock(Lock &&) = delete;
    Lock &operator=(Lock &&) = delete;
  };
};
