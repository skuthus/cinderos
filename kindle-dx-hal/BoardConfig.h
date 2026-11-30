#pragma once

#include <cstdint>

// BoardConfig for the Amazon Kindle DX / DX Graphite ("Nell" / "Mario", B004/B005/B009)
// port of CrossPoint Reader (9.7" 824x1200 @ 150 PPI 4bpp Pearl/Vizplex E-Ink panel).

#define FREEINK_LOG_TRANSPORT_HWCDC 0
#define FREEINK_LOG_TRANSPORT_ROM_PRINTF 1
#define FREEINK_LOG_TRANSPORT FREEINK_LOG_TRANSPORT_HWCDC

#undef FREEINK_DEVICE_X4
#undef FREEINK_DEVICE_X3
#undef FREEINK_DEVICE_X4PRO
#undef FREEINK_DEVICE_X4CLASSIC
#undef FREEINK_DEVICE_STICKY
#undef FREEINK_DEVICE_PAPERMONO
#undef FREEINK_DEVICE_METALIO_EINK4
#undef FREEINK_DEVICE_METALIO_EINK4_PLUS
#undef FREEINK_DEVICE_EEGO_A4
#undef FREEINK_DEVICE_PICCO
#undef FREEINK_DEVICE_KINDLE3
#undef FREEINK_DEVICE_KINDLE_DX

#define FREEINK_DEVICE_X4 0
#define FREEINK_DEVICE_X3 0
#define FREEINK_DEVICE_X4PRO 0
#define FREEINK_DEVICE_X4CLASSIC 0
#define FREEINK_DEVICE_STICKY 0
#define FREEINK_DEVICE_PAPERMONO 0
#define FREEINK_DEVICE_METALIO_EINK4 0
#define FREEINK_DEVICE_METALIO_EINK4_PLUS 0
#define FREEINK_DEVICE_EEGO_A4 0
#define FREEINK_DEVICE_PICCO 0
#define FREEINK_DEVICE_KINDLE3 1
#define FREEINK_DEVICE_KINDLE_DX 1

#define FREEINK_CAP_TOUCH 0
#define FREEINK_CAP_FRONTLIGHT 0
#define FREEINK_CAP_HAPTIC 0
#define FREEINK_CAP_WARMLIGHT 0
#define FREEINK_MCU_C3 0

namespace BoardConfig {

enum class Board {
  XteinkX4,
  XteinkX3,
  XteinkX3Uc8279,
  XteinkX4Pro,
  XteinkX4Classic,
  Sticky,
  PaperMono,
  MetalioEInk4,
  MetalioEInk4Plus,
  EegoA4,
  Picco,
  KindleKeyboard3,
  KindleDX,
};

enum class InputStyle : uint8_t {
  XteinkAdcLadder,
  DigitalButtons,
  DigitalConfirmBackHold,
  DigitalConfirmPowerHold,
  DigitalFiveKey,
  DigitalTwoButton,
  OnePageAdcLadder,
};

enum class DisplayController {
  SSD1677 = 0,
  UC8253 = 2,
  ED2208 = 3,
  LgfxEpd = 4,
  IT8951 = 5,
  UC8279 = 6,
  UC8179 = 7,
  UC8279C = 8,
  Epdiy = 9,
  KindleEinkFb = 10,
};

enum class TouchController : uint8_t {
  None,
  Chsc6x,
  Gt911,
  Ft5x06,
  Ft6336u,
  Gslx680,
  Cst816s,
  Tma525c
};

struct TouchConfig {
  TouchController controller = TouchController::None;
};

struct ViewableInsets {
  uint8_t top = 0;
  uint8_t right = 0;
  uint8_t bottom = 0;
  uint8_t left = 0;
};

struct BoardProfile {
  Board board;
  const char *name;
  InputStyle inputStyle;
  DisplayController displayController;
  uint8_t displayControllerVariant;
  struct {
    int8_t up;
    int8_t down;
    int8_t toggleSwitch = -1;
  } input;
  ViewableInsets viewableInsets = {};
  uint16_t displayWidth = 1200;
  uint16_t displayHeight = 824;
  TouchConfig touch = {};
  int8_t headerOffsetY = 0;
  uint8_t cornerRadius = 0;
  uint8_t bottomCornerRadius = 0;
  int8_t statusBarOffsetY = 0;
  int8_t tabBarOffsetY = 0;
  uint8_t tabBarHeightPct = 100;
  uint8_t tabBarWidthPct = 100;
  uint8_t wifiMaxTxPower = 0;
  float uiScale = 1.0f;
};

// Kindle DX / DX Graphite: 9.7" 824x1200 portrait Pearl/Vizplex E-Ink panel (~150 ppi).
// CrossPoint's internal framebuffer uses landscape orientation (1200x824),
// which HalDisplay rotates 90 deg CW into Kindle DX's 824x1200 4bpp /dev/fb0.
inline constexpr BoardProfile KINDLE_DX = {
    .board = Board::KindleDX,
    .name = "kindle_dx",
    .inputStyle = InputStyle::DigitalButtons,
    .displayController = DisplayController::KindleEinkFb,
    .displayControllerVariant = 0,
    .input = {4, 5, -1},
    .viewableInsets = {0, 0, 0, 0},
    .displayWidth = 1200,
    .displayHeight = 824,
    .touch = {TouchController::None},
    .headerOffsetY = 0,
    .cornerRadius = 0,
    .bottomCornerRadius = 0,
    .statusBarOffsetY = 0,
    .tabBarOffsetY = 0,
    .tabBarHeightPct = 100,
    .tabBarWidthPct = 100,
    .wifiMaxTxPower = 0,
    .uiScale = 1.0f,
};

inline constexpr BoardProfile DEFAULT_DEVICE = KINDLE_DX;
inline BoardProfile ACTIVE = DEFAULT_DEVICE;

inline bool selectDevice(Board board) {
  if (board == Board::KindleDX) {
    ACTIVE = KINDLE_DX;
    return true;
  }
  return false;
}

inline bool isX4Pro() { return false; }
inline bool isX4Classic() { return false; }
inline bool isSticky() { return false; }
inline bool isPaperMono() { return false; }
inline bool isMetalioEInk4() { return false; }
inline bool isMetalioEInk4Plus() { return false; }
inline bool isEegoA4() { return false; }
inline bool isPicco() { return false; }
inline bool isOnePage() { return false; }
inline bool isKindleKeyboard3() { return false; }
inline bool isKindleDX() { return ACTIVE.board == Board::KindleDX; }
inline bool hasTouch() { return false; }
inline bool hasHomeKey() { return true; }
inline bool hasPwmFrontlight() { return false; }
inline bool hasI2cFrontlight() { return false; }

inline void holdPowerRails() {}

}  // namespace BoardConfig

namespace freeink::metalioplus {
inline bool powerKeyHeld() { return true; }
}  // namespace freeink::metalioplus
