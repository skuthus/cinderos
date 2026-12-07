#include "HalGPIO.h"

#include <fcntl.h>
#include <poll.h>
#include <linux/input.h>
#undef BTN_BACK
#undef BTN_CONFIRM
#undef BTN_LEFT
#undef BTN_RIGHT
#undef BTN_UP
#undef BTN_DOWN
#undef BTN_POWER
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "HalDisplay.h"

extern std::atomic<bool> quitRequested;

namespace kindle_pw1::display {
void forceFullRefresh();
}

namespace {

constexpr int kNumButtons = 7;
// Physical portrait panel dimensions on Kindle Paperwhite 2012 (758x1024 @ 212 PPI).
constexpr int kPhysWidth = HalDisplay::DISPLAY_HEIGHT;   // 758
constexpr int kPhysHeight = HalDisplay::DISPLAY_WIDTH;   // 1024

// Touch thresholds tuned for 300 PPI so taps stay crisp while vertical list
// scrolling responds reliably to both quick flicks and relaxed finger drags.
constexpr float kTouchTapSlopPx = 30.0f;   // Voyage 42 px @ 300 PPI scaled to 212 PPI
constexpr float kTouchSwipeMinPx = 48.0f;  // Voyage 68 px @ 300 PPI scaled to 212 PPI
constexpr unsigned long kTouchSwipeMaxMs = 1500;
constexpr unsigned long kTouchLongPressMs = 500;

struct EvdevNode {
  int fd = -1;
  bool isTouch = false;
  bool isFsrKeypad = false;
  bool isPowerKey = false;
  int absMinX = 0;
  int absMaxX = kPhysWidth - 1;
  int absMinY = 0;
  int absMaxY = kPhysHeight - 1;
  // Multi-touch frame accumulator (MT Protocol B + Protocol A/BTN_TOUCH fallback)
  bool hasMtSlot = false;
  bool hasTrackingId = false;
  int curSlot = 0;
  int primarySlot = -1;
  uint32_t activeSlotMask = 0;
  int maxSimultaneousFingers = 0;
  unsigned long multiTouchStartMs = 0;
  bool multiTouchSuppressed = false;
  bool sawMtSlot = false;
  bool sawTrackingId = false;
  bool sawMtReport = false;
  bool sawMtPosition = false;
  bool btnTouchDown = false;
  int protoAContactCount = 0;
  bool protoAContactHasData = false;
  bool pendingDown = false;
  bool pendingUp = false;
  bool pendingPos = false;
  bool pendingFullRefresh = false;
  unsigned long pendingFullRefreshHeldMs = 0;
  int rawX = 0;
  int rawY = 0;
  int slotX[32] = {};
  int slotY[32] = {};
  bool sawSlotX[32] = {};
  bool sawSlotY[32] = {};
};

struct TouchState {
  bool down = false;
  bool pressedThisFrame = false;
  bool releasedThisFrame = false;
  bool movedBeyondTapSlop = false;
  bool longPressThisFrame = false;
  bool longPressFired = false;
  bool suppressed = false;
  bool activityThisFrame = false;
  float startNx = 0.0f;
  float startNy = 0.0f;
  float currentNx = 0.0f;
  float currentNy = 0.0f;
  unsigned long pressedAt = 0;
  unsigned long lastHeldMs = 0;
};

struct ScriptEvent {
  unsigned long atMs = 0;
  enum class Type { Press, Release, TouchDown, TouchUp, Sleep, Usb, Quit } type = Type::Quit;
  int button = -1;
  float x1 = 0.0f, y1 = 0.0f;
  bool handled = false;
};

std::vector<EvdevNode> evdevNodes;
bool inputInitialized = false;

bool buttonDown[kNumButtons] = {};
bool pressedThisFrame[kNumButtons] = {};
bool releasedThisFrame[kNumButtons] = {};
unsigned long buttonPressTime[kNumButtons] = {};
bool capacitivePageDown[kNumButtons] = {};
bool capacitivePagePressedThisFrame = false;

TouchState touchState;
bool powerKeyDown = false;
unsigned long powerKeyPressedAt = 0;
bool sleepRequested = false;
bool usbHandoffRequested = false;

bool lastUsbCharging = false;
bool usbStateChanged = false;
bool lastComputerConnected = false;
int computerConnectedStreak = 0;
unsigned long lastUsbPollMs = 0;

bool lastHallCoverClosed = false;
int hallClosedStreak = 0;
unsigned long lastHallPollMs = 0;

std::vector<ScriptEvent> scriptEvents;
bool scriptParsed = false;

// Key emulation for the key-only Kindle Keyboard 3 screens (kindle3-hal/KindleTouch.h).
unsigned long frameCounter = 0;
unsigned long keyEmulationClaimFrame = 0;
uint32_t pendingInjectedButtons = 0;

inline bool testBit(const unsigned long *bits, int bit) {
  const size_t bitsPerLong = 8 * sizeof(unsigned long);
  return (bits[bit / bitsPerLong] & (1UL << (bit % bitsPerLong))) != 0;
}

inline float clamp01(float v) { return std::max(0.0f, std::min(1.0f, v)); }

// Convert physical portrait pixel (fbX in 0..757, fbY in 0..1023) into CrossPoint's
// panel-normalized coordinates expected by GfxRenderer::tapToLogical().
// Portrait orientation maps: outX = panelHeight - 1 - phyY, outY = phyX,
// where panelWidth = 1024, panelHeight = 758.
void portraitPixelToPanelNorm(int fbX, int fbY, float &panelNx, float &panelNy) {
  fbX = std::clamp(fbX, 0, kPhysWidth - 1);
  fbY = std::clamp(fbY, 0, kPhysHeight - 1);
  panelNx = clamp01(static_cast<float>(fbY) / static_cast<float>(kPhysHeight - 1));
  panelNy = clamp01(static_cast<float>((kPhysWidth - 1) - fbX) / static_cast<float>(kPhysWidth - 1));
}

void beginTouchPortrait(int fbX, int fbY) {
  float nx = 0.0f, ny = 0.0f;
  portraitPixelToPanelNorm(fbX, fbY, nx, ny);
  touchState.down = true;
  touchState.pressedThisFrame = true;
  touchState.activityThisFrame = true;
  touchState.movedBeyondTapSlop = false;
  touchState.longPressThisFrame = false;
  touchState.longPressFired = false;
  touchState.suppressed = false;
  touchState.startNx = nx;
  touchState.startNy = ny;
  touchState.currentNx = nx;
  touchState.currentNy = ny;
  touchState.pressedAt = millis();
}

void moveTouchPortrait(int fbX, int fbY) {
  if (!touchState.down) return;
  float nx = 0.0f, ny = 0.0f;
  portraitPixelToPanelNorm(fbX, fbY, nx, ny);
  touchState.currentNx = nx;
  touchState.currentNy = ny;
  const float dx = (touchState.currentNx - touchState.startNx) * static_cast<float>(HalDisplay::DISPLAY_WIDTH);
  const float dy = (touchState.currentNy - touchState.startNy) * static_cast<float>(HalDisplay::DISPLAY_HEIGHT);
  if (std::abs(dx) > kTouchTapSlopPx || std::abs(dy) > kTouchTapSlopPx) {
    touchState.movedBeyondTapSlop = true;
  }
}

void endTouchPortrait(bool hasPos, int fbX, int fbY) {
  if (!touchState.down) return;
  if (hasPos) moveTouchPortrait(fbX, fbY);
  touchState.down = false;
  touchState.releasedThisFrame = true;
  touchState.activityThisFrame = true;
  touchState.lastHeldMs = millis() - touchState.pressedAt;
}

void suppressTouchState() {
  touchState.down = false;
  touchState.pressedThisFrame = false;
  touchState.releasedThisFrame = false;
  touchState.longPressThisFrame = false;
  touchState.longPressFired = true;
  touchState.movedBeyondTapSlop = true;
  touchState.suppressed = true;
  touchState.activityThisFrame = true;
}

void enterMultiTouch(EvdevNode &node, int fingers) {
  if (fingers < 2) return;
  if (!node.multiTouchSuppressed) {
    node.multiTouchSuppressed = true;
    node.multiTouchStartMs = millis();
  }
  if (fingers > node.maxSimultaneousFingers) {
    node.maxSimultaneousFingers = fingers;
  }
  node.pendingDown = false;
  node.pendingUp = false;
  node.pendingPos = false;
  suppressTouchState();
}

void clearNodeTransientTouchState(EvdevNode &node) {
  node.primarySlot = -1;
  node.activeSlotMask = 0;
  node.maxSimultaneousFingers = 0;
  node.multiTouchStartMs = 0;
  node.multiTouchSuppressed = false;
  node.btnTouchDown = false;
  node.protoAContactCount = 0;
  node.protoAContactHasData = false;
  node.pendingDown = false;
  node.pendingUp = false;
  node.pendingPos = false;
  node.pendingFullRefresh = false;
  node.pendingFullRefreshHeldMs = 0;
}

bool hasActiveContact(const EvdevNode &node) {
  return (node.activeSlotMask != 0) || (node.protoAContactCount > 0) ||
         (!node.sawTrackingId && !node.sawMtReport && node.btnTouchDown);
}

void recordMtPositionAxis(EvdevNode &node, int value, bool isY, bool suppressActions) {
  node.sawMtPosition = true;
  if (node.sawMtReport) node.protoAContactHasData = true;
  int &rawCoord = isY ? node.rawY : node.rawX;
  if (node.hasMtSlot || node.sawMtSlot) {
    if (node.curSlot >= 0 && node.curSlot < 32) {
      int *slotCoords = isY ? node.slotY : node.slotX;
      bool *sawSlotCoords = isY ? node.sawSlotY : node.sawSlotX;
      slotCoords[node.curSlot] = value;
      sawSlotCoords[node.curSlot] = true;
    }
    if (!suppressActions && !node.multiTouchSuppressed &&
        (node.curSlot == node.primarySlot || node.primarySlot < 0)) {
      rawCoord = value;
      node.pendingPos = true;
    }
  } else if (!suppressActions && !node.multiTouchSuppressed && node.protoAContactCount == 0) {
    rawCoord = value;
    node.pendingPos = true;
  }
}

void recordLegacyAxis(EvdevNode &node, int value, bool isY, bool suppressActions) {
  if (!suppressActions && !node.multiTouchSuppressed &&
      (!node.sawMtPosition || __builtin_popcount(node.activeSlotMask) <= 1)) {
    int &rawCoord = isY ? node.rawY : node.rawX;
    rawCoord = value;
    node.pendingPos = true;
  }
}

void emitButtonEdge(int btn, bool down, bool isCapacitivePage) {
  if (btn < 0 || btn >= kNumButtons) return;
  if (down) {
    if (isCapacitivePage) {
      capacitivePageDown[btn] = true;
      capacitivePagePressedThisFrame = true;
    }
    if (!buttonDown[btn]) {
      buttonDown[btn] = true;
      pressedThisFrame[btn] = true;
      buttonPressTime[btn] = millis();
    }
  } else {
    if (isCapacitivePage) {
      capacitivePageDown[btn] = false;
    }
    if (buttonDown[btn]) {
      buttonDown[btn] = false;
      releasedThisFrame[btn] = true;
    }
  }
}

void openEvdevDevices() {
  if (inputInitialized) return;
  inputInitialized = true;

  for (int idx = 0; idx < 8; ++idx) {
    char path[32];
    std::snprintf(path, sizeof(path), "/dev/input/event%d", idx);
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) continue;

    char name[128] = {};
    ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);

    unsigned long evBits[(EV_MAX + 31) / 32] = {};
    unsigned long absBits[(ABS_MAX + 31) / 32] = {};
    unsigned long keyBits[(KEY_MAX + 31) / 32] = {};
    const bool hasEv = (ioctl(fd, EVIOCGBIT(0, sizeof(evBits)), evBits) >= 0);
    const bool hasAbs = hasEv && testBit(evBits, EV_ABS) &&
                        (ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(absBits)), absBits) >= 0);
    const bool hasKey = hasEv && testBit(evBits, EV_KEY) &&
                        (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keyBits)), keyBits) >= 0);

    const bool isTouch =
        hasAbs && (testBit(absBits, ABS_MT_POSITION_X) || testBit(absBits, ABS_X));
    const bool isFsr =
        (std::strstr(name, "fsr") != nullptr) ||
        (hasKey && (testBit(keyBits, 104) || testBit(keyBits, 109)));
    const bool isPower =
        (std::strstr(name, "onkey") != nullptr) ||
        (hasKey && testBit(keyBits, KEY_POWER));

    if (!isTouch && !isFsr && !isPower) {
      close(fd);
      continue;
    }

    EvdevNode node{};
    node.fd = fd;
    node.isTouch = isTouch;
    node.isFsrKeypad = isFsr;
    node.isPowerKey = isPower;

    if (isTouch) {
      node.hasMtSlot = testBit(absBits, ABS_MT_SLOT);
      node.hasTrackingId = testBit(absBits, ABS_MT_TRACKING_ID);
      // Grab touch input exclusively so Xorg never queues ghost taps while Kindle UI is warm-paused.
      if (ioctl(fd, EVIOCGRAB, 1) != 0) {
        std::fprintf(stderr, "[PW1-INPUT] warning: EVIOCGRAB failed on %s\n", path);
      }
      struct input_absinfo absX{}, absY{};
      const int codeX = testBit(absBits, ABS_MT_POSITION_X) ? ABS_MT_POSITION_X : ABS_X;
      const int codeY = testBit(absBits, ABS_MT_POSITION_Y) ? ABS_MT_POSITION_Y : ABS_Y;
      if (ioctl(fd, EVIOCGABS(codeX), &absX) == 0 && absX.maximum > absX.minimum) {
        node.absMinX = absX.minimum;
        node.absMaxX = absX.maximum;
      }
      if (ioctl(fd, EVIOCGABS(codeY), &absY) == 0 && absY.maximum > absY.minimum) {
        node.absMinY = absY.minimum;
        node.absMaxY = absY.maximum;
      }
      std::fprintf(stderr, "[PW1-INPUT] touch %s (%s) X=[%d..%d] Y=[%d..%d] (grabbed)\n", path, name,
                   node.absMinX, node.absMaxX, node.absMinY, node.absMaxY);
    } else if (isPower) {
      std::fprintf(stderr, "[PW1-INPUT] power key %s (%s)\n", path, name);
    } else {
      // Grab PagePress bezel buttons exclusively while CrossPoint owns the screen.
      if (ioctl(fd, EVIOCGRAB, 1) != 0) {
        std::fprintf(stderr, "[PW1-INPUT] warning: EVIOCGRAB failed on %s\n", path);
      }
      std::fprintf(stderr, "[PW1-INPUT] keypad %s (%s) (grabbed)\n", path, name);
    }

    evdevNodes.push_back(node);
  }
}

void processTouchSync(EvdevNode &node, bool suppressActions) {
  const bool useMtSlots = node.hasMtSlot || node.sawMtSlot;
  if (node.sawMtReport && !useMtSlots && node.protoAContactHasData) {
    ++node.protoAContactCount;
    node.protoAContactHasData = false;
    if (!suppressActions && node.protoAContactCount >= 2) {
      enterMultiTouch(node, node.protoAContactCount);
    }
  }

  const bool anyContactActive = hasActiveContact(node);

  if (suppressActions) {
    node.pendingDown = false;
    node.pendingUp = false;
    node.pendingPos = false;
    node.protoAContactCount = 0;
    node.protoAContactHasData = false;
    if (!anyContactActive) {
      node.maxSimultaneousFingers = 0;
      node.multiTouchSuppressed = false;
      node.primarySlot = -1;
      node.btnTouchDown = false;
    } else {
      node.multiTouchSuppressed = true;
    }
    suppressTouchState();
    return;
  }

  if (node.multiTouchSuppressed || node.maxSimultaneousFingers >= 2) {
    suppressTouchState();
    node.pendingDown = false;
    node.pendingUp = false;
    node.pendingPos = false;
    node.protoAContactCount = 0;
    node.protoAContactHasData = false;
    if (!anyContactActive) {
      if (node.maxSimultaneousFingers >= 2) {
        const unsigned long held = millis() - node.multiTouchStartMs;
        if (held < 700) {
          node.pendingFullRefresh = true;
          node.pendingFullRefreshHeldMs = held;
        }
      }
      node.maxSimultaneousFingers = 0;
      node.multiTouchSuppressed = false;
      node.primarySlot = -1;
      node.btnTouchDown = false;
    }
    return;
  }

  if (node.sawMtReport && !node.sawTrackingId) {
    if (node.protoAContactCount == 1 && !touchState.down) {
      node.pendingDown = true;
    } else if (node.protoAContactCount == 0 && touchState.down) {
      node.pendingUp = true;
    }
  }

  const int useRawX = (useMtSlots && node.primarySlot >= 0 && node.primarySlot < 32 && node.sawSlotX[node.primarySlot])
                          ? node.slotX[node.primarySlot]
                          : node.rawX;
  const int useRawY = (useMtSlots && node.primarySlot >= 0 && node.primarySlot < 32 && node.sawSlotY[node.primarySlot])
                          ? node.slotY[node.primarySlot]
                          : node.rawY;

  const int spanX = std::max(1, node.absMaxX - node.absMinX);
  const int spanY = std::max(1, node.absMaxY - node.absMinY);
  const int fbX = static_cast<int>(
      clamp01(static_cast<float>(useRawX - node.absMinX) / static_cast<float>(spanX)) *
      static_cast<float>(kPhysWidth - 1));
  const int fbY = static_cast<int>(
      clamp01(static_cast<float>(useRawY - node.absMinY) / static_cast<float>(spanY)) *
      static_cast<float>(kPhysHeight - 1));

  if (node.pendingDown) {
    beginTouchPortrait(fbX, fbY);
  }
  if (node.pendingUp) {
    endTouchPortrait(node.pendingPos && !node.pendingDown, fbX, fbY);
  } else if (!node.pendingDown && node.pendingPos && touchState.down) {
    moveTouchPortrait(fbX, fbY);
  }

  if (!anyContactActive) {
    node.primarySlot = -1;
    node.btnTouchDown = false;
  }

  node.pendingDown = false;
  node.pendingUp = false;
  node.pendingPos = false;
  node.protoAContactCount = 0;
  node.protoAContactHasData = false;
}

void handleEvdevEvent(EvdevNode &node, const struct input_event &ev, bool suppressActions = false) {
  if (node.isTouch) {
    if (ev.type == EV_ABS) {
      switch (ev.code) {
        case ABS_MT_SLOT:
          node.sawMtSlot = true;
          node.curSlot = ev.value;
          break;
        case ABS_MT_TRACKING_ID: {
          node.sawTrackingId = true;
          const bool useMtSlots = node.hasMtSlot || node.sawMtSlot;
          if (!useMtSlots && node.sawMtReport) {
            if (ev.value >= 0) node.protoAContactHasData = true;
            break;
          }
          const int slot = useMtSlots ? node.curSlot : 0;
          if (slot >= 0 && slot < 32) {
            const uint32_t bit = (1u << slot);
            if (ev.value >= 0) {
              const bool wasDown = (node.activeSlotMask & bit) != 0;
              node.activeSlotMask |= bit;
              const int fingers = __builtin_popcount(node.activeSlotMask);
              if (suppressActions) {
                // Keep slot state synchronized while post-refresh draining without emitting touches.
              } else if (fingers >= 2) {
                enterMultiTouch(node, fingers);
              } else if (!wasDown && !node.multiTouchSuppressed && !touchState.down) {
                node.primarySlot = slot;
                node.pendingDown = true;
              }
            } else {
              const bool wasDown = (node.activeSlotMask & bit) != 0;
              node.activeSlotMask &= ~bit;
              if (!suppressActions && wasDown && !node.multiTouchSuppressed && slot == node.primarySlot &&
                  node.activeSlotMask == 0) {
                node.pendingUp = true;
              }
            }
          }
          break;
        }
        case ABS_MT_POSITION_X:
          recordMtPositionAxis(node, ev.value, /*isY=*/false, suppressActions);
          break;
        case ABS_MT_POSITION_Y:
          recordMtPositionAxis(node, ev.value, /*isY=*/true, suppressActions);
          break;
        case ABS_X:
          recordLegacyAxis(node, ev.value, /*isY=*/false, suppressActions);
          break;
        case ABS_Y:
          recordLegacyAxis(node, ev.value, /*isY=*/true, suppressActions);
          break;
        default:
          break;
      }
    } else if (ev.type == EV_KEY && ev.code == BTN_TOUCH) {
      // Fallback for drivers that signal lift via BTN_TOUCH=0 without ABS_MT_TRACKING_ID=-1.
      if (ev.value != 0) {
        node.btnTouchDown = true;
        if (!suppressActions && !(node.hasTrackingId || node.sawTrackingId) && !node.sawMtReport &&
            !node.multiTouchSuppressed && !touchState.down) {
          node.pendingDown = true;
        }
      } else {
        node.btnTouchDown = false;
        node.activeSlotMask = 0;
        node.protoAContactCount = 0;
        node.protoAContactHasData = false;
        if (suppressActions || node.multiTouchSuppressed || node.maxSimultaneousFingers >= 2) {
          node.pendingDown = false;
          node.pendingUp = false;
          node.pendingPos = false;
          suppressTouchState();
        } else if (touchState.down || node.pendingDown) {
          node.pendingUp = true;
          node.primarySlot = -1;
        }
      }
    } else if (ev.type == EV_SYN) {
      if (ev.code == SYN_MT_REPORT) {
        if (!(node.hasMtSlot || node.sawMtSlot)) {
          node.sawMtReport = true;
          if (node.protoAContactHasData) {
            ++node.protoAContactCount;
            node.protoAContactHasData = false;
            if (!suppressActions && node.protoAContactCount >= 2) {
              enterMultiTouch(node, node.protoAContactCount);
            }
          }
        }
      } else if (ev.code == SYN_REPORT) {
        processTouchSync(node, suppressActions);
      }
    }
    return;
  }

  if (node.isPowerKey && ev.type == EV_KEY && ev.code == KEY_POWER) {
    if (ev.value == 2) return;
    const unsigned long now = millis();
    if (ev.value != 0) {
      // Ignore wake-key bounce during the first 1.5s after launch/resume.
      if (now >= 1500) {
        powerKeyDown = true;
        powerKeyPressedAt = now;
      }
    } else if (powerKeyDown) {
      const unsigned long held = now - powerKeyPressedAt;
      powerKeyDown = false;
      // Short press (< 3.5s) enters real sleep; leave long holds untouched for hardware reset.
      if (held < 3500) {
        std::fprintf(stderr, "[PW1-POWER] power button pressed (%lu ms), requesting sleep\n", held);
        sleepRequested = true;
      }
    }
    return;
  }

  if (node.isFsrKeypad && ev.type == EV_KEY) {
    if (ev.value == 2) return;  // ignore autorepeat
    const bool down = (ev.value != 0);
    // Kindle Voyage PagePress bezel buttons (verified from KOReader device.lua):
    //   104 (KEY_PAGEUP)   -> PageBack -> CrossPoint BTN_UP
    //   109 (KEY_PAGEDOWN) -> PageFwd  -> CrossPoint BTN_DOWN
    if (ev.code == 104) {
      emitButtonEdge(HalGPIO::BTN_UP, down, true);
    } else if (ev.code == 109) {
      emitButtonEdge(HalGPIO::BTN_DOWN, down, true);
    }
  }
}

bool readSysfsInt(const char *path, int &out) {
  FILE *f = std::fopen(path, "r");
  if (!f) return false;
  int v = 0;
  const bool ok = (std::fscanf(f, "%d", &v) == 1);
  std::fclose(f);
  if (ok) out = v;
  return ok;
}

bool readUsbChargingSysfs() {
  int v = 0;
  if (readSysfsInt("/sys/devices/platform/aplite_charger.0/charging", v)) return v != 0;  // PW1
  if (readSysfsInt("/sys/devices/system/wario_charger/wario_charger0/charging", v)) return v != 0;
  if (readSysfsInt("/sys/devices/platform/fsl-usb2-udc/charging", v)) return v != 0;
  return false;
}

// True only when a computer/USB host (not a wall charger) is connected on the cable.
bool readComputerConnectedSysfs() {
  int v = 0;
  if (readSysfsInt("/sys/devices/platform/fsl-usb2-udc/gadget/connected", v)) return v == 1;
  return false;
}

// True when a Wario-style Hall-effect sensor reports a closed cover. PW1 has no such sysfs
// node, so this stays false and cover-close sleep is left to powerd (goingToScreenSaver watcher).
bool readHallCoverClosedSysfs() {
  int v = 0;
  if (readSysfsInt("/sys/devices/system/wario_hall/wario_hall0/hall_detect", v)) return v != 0;
  return false;
}

void pollHallCover() {
  const unsigned long now = millis();
  if (now - lastHallPollMs < 120) return;
  lastHallPollMs = now;

  const bool closed = readHallCoverClosedSysfs();
  if (now < 1200) {
    // Let post-wake Hall transitions settle before arming cover-close sleep.
    lastHallCoverClosed = closed;
    hallClosedStreak = 0;
    return;
  }

  if (closed) {
    if (!lastHallCoverClosed) {
      if (++hallClosedStreak >= 2) {
        lastHallCoverClosed = true;
        hallClosedStreak = 0;
        std::fprintf(stderr, "[PW1-HALL] magnetic cover closed (hall_detect=1), requesting sleep\n");
        sleepRequested = true;
      }
    }
  } else {
    lastHallCoverClosed = false;
    hallClosedStreak = 0;
  }
}

void pollVoyageUsbState() {
  const unsigned long now = millis();
  if (now - lastUsbPollMs < 1000) return;
  lastUsbPollMs = now;

  const bool charging = readUsbChargingSysfs();
  if (charging != lastUsbCharging) {
    lastUsbCharging = charging;
    usbStateChanged = true;
  }

  // Require a 5-second startup settle and 2 consecutive polls of connected==1
  // after previously seeing connected==0 so cable bounces during boot or after
  // USB handoff can never trigger a reconnect loop.
  const bool computer = readComputerConnectedSysfs();
  if (now < 5000) {
    lastComputerConnected = computer;
    computerConnectedStreak = 0;
    return;
  }
  if (computer) {
    if (!lastComputerConnected) {
      if (++computerConnectedStreak >= 2) {
        lastComputerConnected = true;
        computerConnectedStreak = 0;
        usbHandoffRequested = true;
      }
    }
  } else {
    lastComputerConnected = false;
    computerConnectedStreak = 0;
  }
}

// Optional headless test script for automated QEMU verification:
//   CROSSPOINT_PW1_SCRIPT="1500:TAP:379,975;2500:SWIPE:5,500,400,500;3000:QUIT"
void parseTestScriptIfNeeded() {
  if (scriptParsed) return;
  scriptParsed = true;
  const char *spec = std::getenv("CROSSPOINT_PW1_SCRIPT");
  if (!spec || !*spec) return;

  std::string s(spec);
  size_t pos = 0;
  while (pos < s.size()) {
    size_t semi = s.find(';', pos);
    std::string tok = s.substr(pos, semi == std::string::npos ? std::string::npos : semi - pos);
    size_t c1 = tok.find(':');
    if (c1 != std::string::npos && c1 + 1 < tok.size()) {
      unsigned long atMs = std::strtoul(tok.substr(0, c1).c_str(), nullptr, 10);
      size_t c2 = tok.find(':', c1 + 1);
      std::string act = tok.substr(c1 + 1, c2 == std::string::npos ? std::string::npos : c2 - c1 - 1);
      std::string detail = (c2 == std::string::npos) ? "" : tok.substr(c2 + 1);
      if (act == "QUIT") {
        scriptEvents.push_back({atMs, ScriptEvent::Type::Quit});
      } else if (act == "SLEEP") {
        scriptEvents.push_back({atMs, ScriptEvent::Type::Sleep});
      } else if (act == "USB") {
        scriptEvents.push_back({atMs, ScriptEvent::Type::Usb});
      } else if (act == "TAP") {
        float x = 0, y = 0;
        if (std::sscanf(detail.c_str(), "%f,%f", &x, &y) == 2) {
          scriptEvents.push_back({atMs, ScriptEvent::Type::TouchDown, -1, x, y, false});
          scriptEvents.push_back({atMs + 60, ScriptEvent::Type::TouchUp, -1, x, y, false});
        }
      } else if (act == "SWIPE") {
        float x1 = 0, y1 = 0, x2 = 0, y2 = 0;
        if (std::sscanf(detail.c_str(), "%f,%f,%f,%f", &x1, &y1, &x2, &y2) == 4) {
          scriptEvents.push_back({atMs, ScriptEvent::Type::TouchDown, -1, x1, y1, false});
          scriptEvents.push_back({atMs + 200, ScriptEvent::Type::TouchUp, -1, x2, y2, false});
        }
      } else if (act == "UP") {
        scriptEvents.push_back({atMs, ScriptEvent::Type::Press, HalGPIO::BTN_UP});
        scriptEvents.push_back({atMs + 80, ScriptEvent::Type::Release, HalGPIO::BTN_UP});
      } else if (act == "DOWN") {
        scriptEvents.push_back({atMs, ScriptEvent::Type::Press, HalGPIO::BTN_DOWN});
        scriptEvents.push_back({atMs + 80, ScriptEvent::Type::Release, HalGPIO::BTN_DOWN});
      }
    }
    if (semi == std::string::npos) break;
    pos = semi + 1;
  }
}

}  // namespace

// ---- Kindle Keyboard 3 interface hooks (kindle3_main.cpp, reader patches) ----
// The K3 raises Shortcuts / Onboarding / Text Settings / screenshot requests from physical key
// chords. PW1 has no keyboard, so those requests never fire; the rest mirrors HalGPIO_kindle3.cpp.
namespace kindle3::progress {
void (*gFlushFn)() = nullptr;
void registerFlushCallback(void (*fn)()) { gFlushFn = fn; }
void flushPending() {
  if (gFlushFn) gFlushFn();
}
}  // namespace kindle3::progress

namespace kindle3::input {
std::atomic<bool> bgWorkPending{false};

void setBackgroundWorkPending(bool pending) { bgWorkPending.store(pending, std::memory_order_relaxed); }
bool isBackgroundWorkPending() {
  return bgWorkPending.load(std::memory_order_relaxed) || touchState.down || pendingInjectedButtons != 0;
}
bool consumeScreenshotRequest() { return false; }
bool consumeOnboardingRequest() { return false; }
bool consumeTextSettingsRequest() { return false; }
bool consumeToggleRevealHiddenRequest() { return false; }
bool consumeShortcutsRequest() { return false; }

void waitForEvents(int timeoutMs) {
  if (evdevNodes.empty()) {
    usleep(static_cast<useconds_t>(timeoutMs > 0 ? timeoutMs : 10) * 1000u);
    return;
  }
  struct pollfd pfds[8];
  const size_t n = evdevNodes.size() < 8 ? evdevNodes.size() : 8;
  for (size_t i = 0; i < n; ++i) {
    pfds[i].fd = evdevNodes[i].fd;
    pfds[i].events = POLLIN;
    pfds[i].revents = 0;
  }
  poll(pfds, static_cast<nfds_t>(n), timeoutMs);
}

void drainEvents() {
  for (auto &node : evdevNodes) {
    struct input_event ev{};
    while (read(node.fd, &ev, sizeof(ev)) == static_cast<ssize_t>(sizeof(ev))) {
    }
    if (node.isTouch) clearNodeTransientTouchState(node);
  }
  std::memset(buttonDown, 0, sizeof(buttonDown));
  std::memset(pressedThisFrame, 0, sizeof(pressedThisFrame));
  std::memset(releasedThisFrame, 0, sizeof(releasedThisFrame));
  touchState = TouchState{};
  powerKeyDown = false;
  sleepRequested = false;
}
}  // namespace kindle3::input

namespace kindle3::touch {
void claimKeyEmulation() { keyEmulationClaimFrame = frameCounter; }
void injectButton(uint8_t gpioButton) {
  if (gpioButton < kNumButtons) pendingInjectedButtons |= (1u << gpioButton);
}
}  // namespace kindle3::touch

namespace kindle_pw1::input {
bool consumeUsbHandoffRequest() {
  const bool req = usbHandoffRequested;
  usbHandoffRequested = false;
  return req;
}
}  // namespace kindle_pw1::input

void HalGPIO::begin() {
  openEvdevDevices();
  parseTestScriptIfNeeded();
  lastUsbCharging = readUsbChargingSysfs();
  lastComputerConnected = readComputerConnectedSysfs();
  usbStateChanged = false;
  usbHandoffRequested = false;
  lastUsbPollMs = millis();

  lastHallCoverClosed = readHallCoverClosedSysfs();
  hallClosedStreak = 0;
  lastHallPollMs = millis();
}

void HalGPIO::beginFrame() {
  ++frameCounter;
  std::memset(pressedThisFrame, 0, sizeof(pressedThisFrame));
  std::memset(releasedThisFrame, 0, sizeof(releasedThisFrame));
  capacitivePagePressedThisFrame = false;
  touchState.pressedThisFrame = false;
  touchState.releasedThisFrame = false;
  touchState.activityThisFrame = false;
  touchState.longPressThisFrame = false;
  usbStateChanged = false;
}

void HalGPIO::update() {
  if (!inputInitialized) openEvdevDevices();
  parseTestScriptIfNeeded();

  bool triggerFullRefresh = false;
  unsigned long fullRefreshHeldMs = 0;

  for (auto &node : evdevNodes) {
    struct input_event ev{};
    while (true) {
      ssize_t n = read(node.fd, &ev, sizeof(ev));
      if (n != static_cast<ssize_t>(sizeof(ev))) break;
      handleEvdevEvent(node, ev, node.pendingFullRefresh);
    }
    if (node.isTouch && node.pendingFullRefresh) {
      triggerFullRefresh = true;
      fullRefreshHeldMs = node.pendingFullRefreshHeldMs;
      node.pendingFullRefresh = false;
      node.pendingFullRefreshHeldMs = 0;
    }
  }

  if (triggerFullRefresh) {
    std::fprintf(stderr, "[PW1-INPUT] multi-finger tap (%lu ms) -> full screen refresh\n", fullRefreshHeldMs);
    kindle_pw1::display::forceFullRefresh();
    // Drain any bounce or trailing contact events that queued while the ~500 ms EPDC full
    // refresh blocked, keeping slot/button state synchronized without emitting touches.
    for (auto &node : evdevNodes) {
      if (!node.isTouch) continue;
      struct input_event ev{};
      while (true) {
        ssize_t n = read(node.fd, &ev, sizeof(ev));
        if (n != static_cast<ssize_t>(sizeof(ev))) break;
        handleEvdevEvent(node, ev, /*suppressActions=*/true);
      }
      if (hasActiveContact(node)) {
        node.multiTouchSuppressed = true;
      } else {
        clearNodeTransientTouchState(node);
      }
      node.pendingDown = false;
      node.pendingUp = false;
      node.pendingPos = false;
      node.pendingFullRefresh = false;
      suppressTouchState();
    }
  }

  const unsigned long now = millis();
  for (auto &ev : scriptEvents) {
    if (ev.handled || ev.atMs > now) continue;
    ev.handled = true;
    switch (ev.type) {
      case ScriptEvent::Type::Press:
        emitButtonEdge(ev.button, true, true);
        break;
      case ScriptEvent::Type::Release:
        emitButtonEdge(ev.button, false, true);
        break;
      case ScriptEvent::Type::TouchDown:
        beginTouchPortrait(static_cast<int>(ev.x1), static_cast<int>(ev.y1));
        break;
      case ScriptEvent::Type::TouchUp:
        endTouchPortrait(true, static_cast<int>(ev.x1), static_cast<int>(ev.y1));
        break;
      case ScriptEvent::Type::Sleep:
        sleepRequested = true;
        break;
      case ScriptEvent::Type::Usb:
        usbHandoffRequested = true;
        break;
      case ScriptEvent::Type::Quit:
        quitRequested.store(true);
        break;
      default:
        break;
    }
  }

  // Taps that asked for a key press last frame (kindle3::touch::injectButton).
  if (pendingInjectedButtons) {
    for (int b = 0; b < kNumButtons; ++b) {
      if (pendingInjectedButtons & (1u << b)) {
        emitButtonEdge(b, true, false);
        emitButtonEdge(b, false, false);
      }
    }
    pendingInjectedButtons = 0;
  }

  // While a key-only K3 screen holds key emulation, turn swipes into the keys it handles.
  const bool keyEmulation = keyEmulationClaimFrame != 0 && keyEmulationClaimFrame + 1 >= frameCounter;
  if (keyEmulation && touchState.releasedThisFrame && !touchState.suppressed &&
      touchState.lastHeldMs <= kTouchSwipeMaxMs) {
    // Panel-normalized -> portrait pixels (inverse of portraitPixelToPanelNorm).
    const float w = static_cast<float>(kPhysWidth - 1);
    const float h = static_cast<float>(kPhysHeight - 1);
    const float sx = (1.0f - touchState.startNy) * w, sy = touchState.startNx * h;
    const float ex = (1.0f - touchState.currentNy) * w, ey = touchState.currentNx * h;
    const float dx = ex - sx, dy = ey - sy;
    const bool edgeY = sy < 0.08f * h || sy > 0.92f * h;  // top: light panel, bottom: Home gesture
    if (!edgeY && std::max(std::abs(dx), std::abs(dy)) >= kTouchSwipeMinPx) {
      int btn = -1;
      if (std::abs(dx) >= std::abs(dy)) {
        if (sx < 0.1f * w && dx > 0) {
          btn = HalGPIO::BTN_BACK;
        } else {
          btn = dx < 0 ? HalGPIO::BTN_RIGHT : HalGPIO::BTN_LEFT;
        }
      } else {
        btn = dy < 0 ? HalGPIO::BTN_DOWN : HalGPIO::BTN_UP;
      }
      emitButtonEdge(btn, true, false);
      emitButtonEdge(btn, false, false);
    }
  }

  // Classify touch long-press.
  if (touchState.down && !touchState.movedBeyondTapSlop && !touchState.longPressFired && !touchState.suppressed &&
      (now - touchState.pressedAt) >= kTouchLongPressMs) {
    touchState.longPressFired = true;
    touchState.longPressThisFrame = true;
  }

  pollHallCover();
  pollVoyageUsbState();
}

bool HalGPIO::isXteinkDevice() const { return false; }
bool HalGPIO::hasEdgeSideButtons() const { return false; }
bool HalGPIO::wasCapacitivePagePressed() const { return capacitivePagePressedThisFrame; }
bool HalGPIO::isCapacitivePagePressed(uint8_t buttonIndex) const {
  return buttonIndex < kNumButtons && capacitivePageDown[buttonIndex];
}
bool HalGPIO::hasTouch() const { return BoardConfig::hasTouch(); }
bool HalGPIO::hasHomeKey() const { return BoardConfig::hasHomeKey(); }
bool HalGPIO::hasToggleSwitch() const { return false; }
bool HalGPIO::isToggleSwitchOn() const { return false; }
bool HalGPIO::wasHomeKeyPressed() const { return false; }
bool HalGPIO::wasHomeKeyTapped() const { return false; }
bool HalGPIO::wasHomeKeyLongPressed() const { return false; }
void HalGPIO::setSharedConfirmPowerShortPressEmitsPower(bool) {}
bool HalGPIO::verifyPowerButtonWakeup() { return true; }
HalGPIO::WakeupReason HalGPIO::getWakeupReason() const { return WakeupReason::PowerButton; }

bool HalGPIO::isPressed(uint8_t buttonIndex) const { return buttonIndex < kNumButtons && buttonDown[buttonIndex]; }
bool HalGPIO::wasPressed(uint8_t buttonIndex) const {
  return buttonIndex < kNumButtons && pressedThisFrame[buttonIndex];
}
bool HalGPIO::wasAnyPressed() const {
  for (int i = 0; i < kNumButtons; ++i) {
    if (pressedThisFrame[i]) return true;
  }
  return false;
}
bool HalGPIO::wasReleased(uint8_t buttonIndex) const {
  return buttonIndex < kNumButtons && releasedThisFrame[buttonIndex];
}
bool HalGPIO::wasAnyReleased() const {
  for (int i = 0; i < kNumButtons; ++i) {
    if (releasedThisFrame[i]) return true;
  }
  return false;
}

unsigned long HalGPIO::getHeldTime() const {
  const unsigned long now = millis();
  unsigned long maxHeld = 0;
  for (int i = 0; i < kNumButtons; ++i) {
    if (buttonDown[i]) {
      const unsigned long held = now - buttonPressTime[i];
      if (held > maxHeld) maxHeld = held;
    }
  }
  return maxHeld;
}

unsigned long HalGPIO::getPowerButtonHeldTime() const { return 0; }

bool HalGPIO::rawInputActive() {
  for (int i = 0; i < kNumButtons; ++i) {
    if (buttonDown[i]) return true;
  }
  if (touchState.down) return true;
  for (const auto &node : evdevNodes) {
    if (node.isTouch && hasActiveContact(node)) return true;
  }
  return false;
}

bool HalGPIO::wasTouchTap(float &nx, float &ny) const {
  if (!touchState.releasedThisFrame || touchState.movedBeyondTapSlop || touchState.suppressed) return false;
  nx = touchState.startNx;
  ny = touchState.startNy;
  return true;
}

bool HalGPIO::wasTouchDown(float &nx, float &ny) const {
  if (!touchState.pressedThisFrame || touchState.suppressed) return false;
  nx = touchState.startNx;
  ny = touchState.startNy;
  return true;
}

bool HalGPIO::wasTouchReleased() const { return touchState.releasedThisFrame && !touchState.suppressed; }

bool HalGPIO::wasTouchReleasedAt(float &nx, float &ny) const {
  if (!touchState.releasedThisFrame || touchState.suppressed) return false;
  nx = touchState.currentNx;
  ny = touchState.currentNy;
  return true;
}

bool HalGPIO::isTouchTapCandidate(float &nx, float &ny, unsigned long &heldMs) const {
  if (!touchState.down || touchState.movedBeyondTapSlop || touchState.suppressed) {
    heldMs = 0;
    return false;
  }
  nx = touchState.startNx;
  ny = touchState.startNy;
  heldMs = millis() - touchState.pressedAt;
  return true;
}

bool HalGPIO::isTouchHeldAt(float &nx, float &ny) const {
  if (!touchState.down || touchState.suppressed) return false;
  nx = touchState.currentNx;
  ny = touchState.currentNy;
  return true;
}

bool HalGPIO::wasTouchLongPress(float &nx, float &ny) const {
  if (!touchState.longPressThisFrame || touchState.suppressed) return false;
  nx = touchState.startNx;
  ny = touchState.startNy;
  return true;
}

void HalGPIO::suppressTouchContact() {
  if (touchState.down || touchState.releasedThisFrame || touchState.pressedThisFrame || touchState.longPressThisFrame) {
    touchState.suppressed = true;
    touchState.pressedThisFrame = false;
    touchState.releasedThisFrame = false;
    touchState.longPressThisFrame = false;
  }
}

unsigned long HalGPIO::lastTouchHeldMs() const { return touchState.lastHeldMs; }

bool HalGPIO::wasSwipe(float &nxStart, float &nyStart, float &nxEnd, float &nyEnd) const {
  if (!touchState.releasedThisFrame || touchState.suppressed || touchState.lastHeldMs > kTouchSwipeMaxMs) return false;
  const float dx = (touchState.currentNx - touchState.startNx) * static_cast<float>(HalDisplay::DISPLAY_WIDTH);
  const float dy = (touchState.currentNy - touchState.startNy) * static_cast<float>(HalDisplay::DISPLAY_HEIGHT);
  if (std::abs(dx) < kTouchSwipeMinPx && std::abs(dy) < kTouchSwipeMinPx) return false;
  nxStart = touchState.startNx;
  nyStart = touchState.startNy;
  nxEnd = touchState.currentNx;
  nyEnd = touchState.currentNy;
  return true;
}

bool HalGPIO::wasTouchActivity() const { return touchState.activityThisFrame; }

bool HalGPIO::consumeSimulatorSleepRequest() {
  const bool req = sleepRequested;
  sleepRequested = false;
  return req;
}

void HalGPIO::startDeepSleep() {
  // Exit with code 42 so launch.sh puts the Kindle Voyage into real hardware
  // suspend-to-RAM via powerd (preserving CrossPoint's sleep screen) and
  // relaunches CrossPoint instantly on wake.
  std::fprintf(stderr, "[PW1-POWER] entering real hardware sleep (exit 42)\n");
  std::fflush(stderr);
  sync();
  quitRequested.store(true);
  _exit(42);
}

bool HalGPIO::isUsbConnected() const { return lastUsbCharging; }
bool HalGPIO::wasUsbStateChanged() const { return usbStateChanged; }

HalGPIO gpio;
