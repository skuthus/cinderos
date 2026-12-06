#pragma once
#include <cstdint>

#ifndef EPD_SCLK
#define EPD_SCLK 0
#endif
#ifndef EPD_MOSI
#define EPD_MOSI 0
#endif
#ifndef EPD_CS
#define EPD_CS 0
#endif
#ifndef EPD_DC
#define EPD_DC 0
#endif
#ifndef EPD_RST
#define EPD_RST 0
#endif
#ifndef EPD_BUSY
#define EPD_BUSY 0
#endif

class EInkDisplay {
 public:
  // Kindle Paperwhite (2012): 758x1024 portrait Pearl E-Ink panel (212 PPI).
  // Represented as a 1024x758 landscape internal panel buffer in CrossPoint
  // (row width 1024 = 128*8 bytes-aligned; the 758 row count needs no alignment).
  static constexpr uint16_t DISPLAY_WIDTH = 1024;
  static constexpr uint16_t DISPLAY_HEIGHT = 758;

  enum RefreshMode { FULL_REFRESH, HALF_REFRESH, FAST_REFRESH };

  EInkDisplay() = default;
  EInkDisplay(int, int, int, int, int, int) {}
  void begin() {}
  void clearScreen(uint8_t) {}
  void drawImage(const uint8_t *, uint16_t, uint16_t, uint16_t, uint16_t, bool = false) {}
  void drawImageTransparent(const uint8_t *, uint16_t, uint16_t, uint16_t, uint16_t, bool = false) {}
  void displayBuffer(RefreshMode, bool) {}
  void refreshDisplay(RefreshMode, bool) {}
  void deepSleep() {}
  uint8_t *getFrameBuffer() {
    static uint8_t buf[DISPLAY_WIDTH * DISPLAY_HEIGHT / 8];
    return buf;
  }
  void copyGrayscaleBuffers(const uint8_t *, const uint8_t *) {}
  void copyGrayscaleLsbBuffers(const uint8_t *) {}
  void copyGrayscaleMsbBuffers(const uint8_t *) {}
  void cleanupGrayscaleBuffers(const uint8_t *) {}
  void displayGrayBuffer(bool = false, const unsigned char * = nullptr, bool = false) {}
};

inline const unsigned char lut_factory_fast[] = {0};
inline const unsigned char lut_factory_quality[] = {0};
