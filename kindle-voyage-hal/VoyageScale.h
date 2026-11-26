#pragma once

#include <algorithm>
#include <cstdint>

// 300-PPI scaling helpers for Amazon Kindle Voyage (1072x1448 @ 300 PPI).
// CrossPoint's baseline FONT_RASTER_DPI is 150 DPI:
//   - Reader fonts use 2.0x (300 / 150) so "11 pt" is true physical 11 pt at 300 PPI.
//   - UI chrome & UI fonts use 2.1x / 2.2x so menus, lists, headers, and touch targets
//     feel generously sized and effortless to read & tap on the 6.0" 300-PPI glass.
namespace kindle_voyage::scale {

inline constexpr int kPxNum = 21;
inline constexpr int kPxDen = 10;

inline constexpr int kUiPtNum = 17;
inline constexpr int kUiPtDen = 10;

inline constexpr int kReaderPtNum = 2;
inline constexpr int kReaderPtDen = 1;

inline constexpr int px(int value) {
  if (value == 0) return 0;
  if (value > 0) return (value * kPxNum + kPxDen / 2) / kPxDen;
  return -((-value * kPxNum + kPxDen / 2) / kPxDen);
}

inline uint8_t uiRasterPointSize(uint8_t logicalPt) {
  const int scaled = (static_cast<int>(logicalPt) * kUiPtNum + kUiPtDen / 2) / kUiPtDen;
  return static_cast<uint8_t>(std::clamp(scaled, 12, 72));
}

inline uint8_t readerRasterPointSize(uint8_t logicalPt) {
  const int scaled = (static_cast<int>(logicalPt) * kReaderPtNum + kReaderPtDen / 2) / kReaderPtDen;
  return static_cast<uint8_t>(std::clamp(scaled, 12, 72));
}

// Backwards-compatible alias defaulting to reader scale.
inline uint8_t rasterPointSize(uint8_t logicalPt) { return readerRasterPointSize(logicalPt); }

// Scale logical reader screen margin (e.g. 20 -> 40 px at 300 PPI) to match K3 / Xteink physical width.
inline constexpr int readerMargin(int logicalMargin) {
  return (logicalMargin * kReaderPtNum + kReaderPtDen / 2) / kReaderPtDen;
}

}  // namespace kindle_voyage::scale
