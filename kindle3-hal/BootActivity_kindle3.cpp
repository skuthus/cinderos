#include "activities/boot_sleep/BootActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>

#include <cstdlib>

#include "fontIds.h"

#ifndef CINDEROS_VERSION
#define CINDEROS_VERSION "0.1.0"
#endif

void BootActivity::onEnter() {
  Activity::onEnter();

  // In Native Boot, skip the transient splash paint/refresh so CinderOS
  // jumps straight from the boot screen into the user's open book or Home screen.
  if (const char* skip = std::getenv("CROSSPOINT_K3_SKIP_SPLASH"); skip && skip[0] == '1') {
    return;
  }

  const auto pageHeight = renderer.getScreenHeight();

  renderer.clearScreen();
  renderer.drawCenteredText(UI_12_FONT_ID, pageHeight / 2 - 20, "CinderOS", true, EpdFontFamily::BOLD);
  renderer.drawCenteredText(SMALL_FONT_ID, pageHeight / 2 + 18, tr(STR_BOOTING));
  renderer.drawCenteredText(SMALL_FONT_ID, pageHeight - 30, "v" CINDEROS_VERSION);
  renderer.displayBuffer();
}
