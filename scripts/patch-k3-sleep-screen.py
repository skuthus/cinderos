#!/usr/bin/env python3
"""Patch SleepActivity.cpp at compile time for CinderOS (K3, DXG & PW1) without modifying
the upstream crosspoint-reader submodule:
- Replaces the default CrossPoint logo/moniker lock screen with CinderOS's
  bundled full-bleed vortex artwork (/extensions/crosspoint/sleep/cinder-default-*.bmp),
  falling back cleanly to CinderOS branding if the BMP is absent.
"""

import sys

src_path, dst_path = sys.argv[1], sys.argv[2]
with open(src_path, "r", encoding="utf-8") as f:
    s = f.read()

target = """void SleepActivity::renderDefaultSleepScreen() const {
  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();

  renderer.clearScreen();
  renderer.drawImage(Logo120, (pageWidth - 120) / 2, (pageHeight - 120) / 2, 120, 120);
  renderer.drawCenteredText(UI_10_FONT_ID, pageHeight / 2 + 70, tr(STR_CROSSPOINT), true, EpdFontFamily::BOLD);
  renderer.drawCenteredText(SMALL_FONT_ID, pageHeight / 2 + 95, tr(STR_SLEEPING));

  // Make sleep screen dark unless light is selected in settings
  if (SETTINGS.sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::LIGHT) {
    renderer.invertScreen();
  }

  renderer.displayBuffer(kSleepClean);
}"""

replacement = """void SleepActivity::renderDefaultSleepScreen() const {
#ifdef KINDLE_DX_NATIVE
  if (renderCustomSleepBmp("/extensions/crosspoint/sleep/cinder-default-dxg.bmp")) return;
  if (renderCustomSleepBmp("/extensions/crosspoint/sleep/cinder-default-k3.bmp")) return;
#elif defined(KINDLE_PW1_NATIVE)
  // The bundled artwork is full-bleed but not 758x1024: always crop it to fill the Paperwhite
  // screen (no bars), whatever the book-cover Fit/Crop setting says. The 824x1200 DXG version
  // is downscaled (sharper) rather than upscaling the 600x800 K3 one.
  {
    auto& settings = SETTINGS;
    const uint8_t savedCoverMode = settings.sleepScreenCoverMode;
    settings.sleepScreenCoverMode = CrossPointSettings::SLEEP_SCREEN_COVER_MODE::CROP;
    const bool drawn = renderCustomSleepBmp("/extensions/crosspoint-pw5/sleep/cinder-default-dxg.bmp") ||
                       renderCustomSleepBmp("/extensions/crosspoint/sleep/cinder-default-dxg.bmp") ||
                       renderCustomSleepBmp("/extensions/crosspoint/sleep/cinder-default-k3.bmp");
    settings.sleepScreenCoverMode = savedCoverMode;
    if (drawn) return;
  }
#else
  if (renderCustomSleepBmp("/extensions/crosspoint/sleep/cinder-default-k3.bmp")) return;
  if (renderCustomSleepBmp("/extensions/crosspoint/sleep/cinder-default-dxg.bmp")) return;
#endif

  const auto pageHeight = renderer.getScreenHeight();
  renderer.clearScreen();
  renderer.drawCenteredText(UI_12_FONT_ID, pageHeight / 2 - 20, "CinderOS", true, EpdFontFamily::BOLD);
  renderer.drawCenteredText(SMALL_FONT_ID, pageHeight / 2 + 22, tr(STR_SLEEPING));

  if (SETTINGS.sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::LIGHT) {
    renderer.invertScreen();
  }

  renderer.displayBuffer(kSleepClean);
}"""

assert target in s, "SleepActivity::renderDefaultSleepScreen() anchor not found!"
s = s.replace(target, replacement, 1)

with open(dst_path, "w", encoding="utf-8") as f:
    f.write(s)
