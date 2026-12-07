#pragma once

#include <cstdint>

// BoardConfig for the Amazon Kindle Paperwhite (5th Generation, 2012, codename "Celeste" / "Yoshi")
// port of CrossPoint Reader. Keeps full compatibility with the FreeInk SDK surface
// expected by CrossPoint firmware sources while enabling native touch + frontlight.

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
#undef FREEINK_DEVICE_KINDLE_PW1
#undef FREEINK_DEVICE_KINDLE_VOYAGE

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
#define FREEINK_DEVICE_KINDLE3 0
#define FREEINK_DEVICE_KINDLE_VOYAGE 0
#define FREEINK_DEVICE_KINDLE_PW1 1

#define FREEINK_CAP_TOUCH 1
#define FREEINK_CAP_FRONTLIGHT 1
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
  KindleVoyage,
  KindlePaperWhite,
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
  KindleMxcFb = 11,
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
  uint16_t displayWidth = 1024;
  uint16_t displayHeight = 758;
  TouchConfig touch = {};
  int8_t headerOffsetY = 0;
  uint8_t cornerRadius = 0;
  uint8_t bottomCornerRadius = 0;
  int8_t statusBarOffsetY = 0;
  int8_t tabBarOffsetY = 0;
  uint8_t tabBarHeightPct = 100;
  uint8_t tabBarWidthPct = 100;
  uint8_t wifiMaxTxPower = 0;
  float uiScale = 1.3f;
};

// Kindle Paperwhite (5th Gen, 2012, "Celeste"/"Yoshi"): 6.0" 758x1024 Pearl E-Ink (212 ppi),
// zForce IR touchscreen, no page-turn buttons, single-channel frontlight
// (fl_tps6116x / powerd flIntensity 0..24), Freescale i.MX50 (Cortex-A8), FW 5.x (Upstart).
// CrossPoint's internal framebuffer uses landscape orientation (1024x758),
// which HalDisplay rotates 90 deg CW into the physical 758x1024 /dev/fb0.
// (1024 = 128*8 keeps every packed 1bpp row byte-aligned; 758 rows need no alignment.)
inline constexpr BoardProfile KINDLE_PAPERWHITE = {
    .board = Board::KindlePaperWhite,
    .name = "kindle_paperwhite",
    .inputStyle = InputStyle::DigitalButtons,
    .displayController = DisplayController::KindleMxcFb,
    .displayControllerVariant = 0,
    .input = {4, 5, -1},
    .viewableInsets = {0, 0, 0, 0},
    .displayWidth = 1024,
    .displayHeight = 758,
    .touch = {TouchController::Ft5x06},
    .headerOffsetY = 0,
    .cornerRadius = 0,
    .bottomCornerRadius = 0,
    .statusBarOffsetY = 0,
    .tabBarOffsetY = 0,
    .tabBarHeightPct = 100,
    .tabBarWidthPct = 100,
    .wifiMaxTxPower = 0,
    .uiScale = 1.3f,
};

inline constexpr BoardProfile DEFAULT_DEVICE = KINDLE_PAPERWHITE;
inline BoardProfile ACTIVE = DEFAULT_DEVICE;

inline bool selectDevice(Board board) {
  if (board == Board::KindlePaperWhite) {
    ACTIVE = KINDLE_PAPERWHITE;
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
inline bool isKindleVoyage() { return false; }
inline bool isKindlePaperWhite() { return ACTIVE.board == Board::KindlePaperWhite; }
inline bool hasTouch() { return true; }
inline bool hasHomeKey() { return false; }
inline bool hasPwmFrontlight() { return true; }
inline bool hasI2cFrontlight() { return false; }

inline void holdPowerRails() {}

}  // namespace BoardConfig

namespace freeink::metalioplus {
inline bool powerKeyHeld() { return true; }
}  // namespace freeink::metalioplus
