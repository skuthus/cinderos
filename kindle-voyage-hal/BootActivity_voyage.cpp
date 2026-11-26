#include "BootActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>

#include "fontIds.h"
#include "images/Logo120.h"

void BootActivity::onEnter() {
  Activity::onEnter();

  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();

  renderer.clearScreen();
  // Scale the 120x120 CrossPoint logo 2x (240x240) for crisp 300-PPI visibility
  // and space title/subtitle/version from actual scaled font metrics so they never overlap.
  constexpr int kSrcSize = 120;
  constexpr int kScaledSize = kSrcSize * 2;
  constexpr int kRowBytes = kSrcSize / 8;
  const int logoX = (pageWidth - kScaledSize) / 2;
  const int logoY = pageHeight / 2 - kScaledSize / 2 - 40;
  for (int row = 0; row < kSrcSize; ++row) {
    for (int col = 0; col < kSrcSize; ++col) {
      const uint8_t byte = Logo120[row * kRowBytes + (col >> 3)];
      const bool ink = ((byte >> (7 - (col & 7))) & 1) == 0;
      if (ink) {
        const int dx = logoX + (kSrcSize - 1 - row) * 2;
        const int dy = logoY + col * 2;
        renderer.drawPixel(dx, dy, true);
        renderer.drawPixel(dx + 1, dy, true);
        renderer.drawPixel(dx, dy + 1, true);
        renderer.drawPixel(dx + 1, dy + 1, true);
      }
    }
  }

  const int titleY = logoY + kScaledSize + 36;
  const int bootY = titleY + renderer.getLineHeight(UI_10_FONT_ID) + 16;
  const int versionY = pageHeight - renderer.getLineHeight(SMALL_FONT_ID) - 24;
  renderer.drawCenteredText(UI_10_FONT_ID, titleY, tr(STR_CROSSPOINT), true, EpdFontFamily::BOLD);
  renderer.drawCenteredText(SMALL_FONT_ID, bootY, tr(STR_BOOTING));
  renderer.drawCenteredText(SMALL_FONT_ID, versionY, CROSSPOINT_VERSION);
  renderer.displayBuffer();
}
