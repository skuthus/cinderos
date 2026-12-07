#include "ShortcutsActivity.h"
#include "KindleTouch.h"
#include "components/HeaderBackTapTarget.h"
#include <HalGPIO.h>

#include <GfxRenderer.h>
#include <HalDisplay.h>

#include <algorithm>
#include <cstdio>

#include "KindleKeyboardInput.h"
#include "MappedInputManager.h"
#include "components/UITheme.h"
#include "fontIds.h"

namespace kindle3::input {
bool consumeShortcutsRequest();
}

namespace {

struct ShortcutRow {
  const char* keys;
  const char* desc;
};

struct ShortcutGroup {
  const char* heading;
  const ShortcutRow* rows;
  size_t count;
};

constexpr ShortcutRow kReadingRows[] = {
    {"Select / D", "Look up word in dictionary"},
    {"Menu", "Open Reader Menu (chapters, notes, settings)"},
    {"H", "Highlight passage or view page highlights"},
    {"N", "Open running Book Note"},
    {"B", "Toggle bookmark on current page"},
    {"Aa", "Open Text & Typography settings"},
};

constexpr ShortcutRow kLibraryRows[] = {
    {"Type or .", "Live search Library by title or author"},
    {"Menu", "Book options, refresh, filter & sort"},
    {"Shift + H", "Reveal or re-hide hidden books"},
    {"Home", "Return to Home screen"},
};

constexpr ShortcutRow kSystemRows[] = {
    {"R", "Full e-ink screen refresh"},
    {"Shift + Space", "Save 16-level grayscale screenshot"},
    {"Shift / Alt + U", "Enter USB Drive Mode"},
    {"Shift + Back", "Exit CinderOS to Stock Kindle OS"},
    {"Shift + .", "Open or close this Shortcuts card"},
};

constexpr ShortcutGroup kGroups[] = {
    {"WHILE  READING", kReadingRows, sizeof(kReadingRows) / sizeof(kReadingRows[0])},
    {"LIBRARY  &  NOTEBOOK", kLibraryRows, sizeof(kLibraryRows) / sizeof(kLibraryRows[0])},
    {"SYSTEM  &  DISPLAY", kSystemRows, sizeof(kSystemRows) / sizeof(kSystemRows[0])},
};

}  // namespace

ShortcutsActivity::ShortcutsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : Activity("Shortcuts", renderer, mappedInput) {}

void ShortcutsActivity::onEnter() {
  Activity::onEnter();
  kindle3::keyboard::setTextInputActive(false);
  kindle3::keyboard::clearTypeahead();
  swallowInitialRelease_ = mappedInput.isPressed(MappedInputManager::Button::Confirm) ||
                           mappedInput.isPressed(MappedInputManager::Button::Power) ||
                           mappedInput.isPressed(MappedInputManager::Button::Back);
  requestUpdate(true);
}

void ShortcutsActivity::onExit() {
  kindle3::keyboard::clearTypeahead();
  Activity::onExit();
}

void ShortcutsActivity::loop() {
  // Paperwhite touch: swipes act as keys (left-edge swipe = Back), a tap acts as Confirm
  // (or Back on the header arrow). No-op on Kindle Keyboard 3 / DX.
  kindle3::touch::claimKeyEmulation();
  if (int tx = 0, ty = 0; kindle3::touch::tapped(mappedInput, tx, ty)) {
    kindle3::touch::injectButton(HeaderBackTapTarget::contains(tx, ty) ? HalGPIO::BTN_BACK : HalGPIO::BTN_CONFIRM);
  }
  if (swallowInitialRelease_) {
    if (!mappedInput.isPressed(MappedInputManager::Button::Confirm) &&
        !mappedInput.isPressed(MappedInputManager::Button::Power) &&
        !mappedInput.isPressed(MappedInputManager::Button::Back)) {
      swallowInitialRelease_ = false;
    }
    return;
  }

  if (kindle3::input::consumeShortcutsRequest() ||
      mappedInput.wasReleased(MappedInputManager::Button::Back) ||
      mappedInput.wasReleased(MappedInputManager::Button::Confirm) ||
      mappedInput.wasReleased(MappedInputManager::Button::Power)) {
    finish();
    return;
  }
}

void ShortcutsActivity::render(RenderLock&&) {
  renderer.clearScreen();

  const int pageW = renderer.getScreenWidth();
  const int pageH = renderer.getScreenHeight();
  const bool isDxg = (pageH >= 1000);
  const Rect content = UITheme::getInstance().getContentArea(renderer);

  const int padX = isDxg ? 44 : 28;
  const int leftX = content.x + padX;
  const int rightX = content.x + content.width - padX;
  const int innerW = rightX - leftX;

  const int ui12LH = renderer.getLineHeight(UI_12_FONT_ID);
  const int ui10LH = renderer.getLineHeight(UI_10_FONT_ID);
  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);

  // Masthead
  int y = content.y + (isDxg ? 24 : 16);
  renderer.drawText(UI_12_FONT_ID, leftX, y, "Keyboard Shortcuts", true, EpdFontFamily::BOLD);
  const char* brand = "CinderOS";
  const int brandW = renderer.getTextWidth(SMALL_FONT_ID, brand, EpdFontFamily::ITALIC);
  renderer.drawText(SMALL_FONT_ID, rightX - brandW, y + (ui12LH - smallLH) / 2, brand, true, EpdFontFamily::ITALIC);
  y += ui12LH + (isDxg ? 14 : 10);
  renderer.fillRect(leftX, y, innerW, isDxg ? 2 : 1, true);
  y += isDxg ? 22 : 14;

  const int keyColW = isDxg ? 230 : 172;
  const int descX = leftX + keyColW + (isDxg ? 20 : 14);
  const int descW = rightX - descX;
  const int rowStep = std::max(ui10LH + (isDxg ? 14 : 9), isDxg ? 42 : 30);
  const int groupGap = isDxg ? 24 : 15;
  const int footerH = smallLH + (isDxg ? 26 : 18);
  const int maxY = content.y + content.height - footerH;

  for (size_t gi = 0; gi < sizeof(kGroups) / sizeof(kGroups[0]); ++gi) {
    const auto& g = kGroups[gi];
    if (y + smallLH + rowStep > maxY) break;

    renderer.drawText(SMALL_FONT_ID, leftX, y, g.heading, true, EpdFontFamily::BOLD);
    y += smallLH + (isDxg ? 8 : 5);
    renderer.drawLine(leftX, y, rightX, y, true);
    y += isDxg ? 10 : 7;

    for (size_t ri = 0; ri < g.count; ++ri) {
      if (y + ui10LH > maxY) break;
      const auto& r = g.rows[ri];

      // Editorial key badge box
      const int pillH = ui10LH + (isDxg ? 8 : 6);
      const int pillY = y - (isDxg ? 3 : 2);
      const int keyW = std::min(keyColW - 4, renderer.getTextWidth(SMALL_FONT_ID, r.keys, EpdFontFamily::BOLD) +
                                                 (isDxg ? 20 : 14));
      renderer.drawRect(leftX, pillY, keyW, pillH, true);
      renderer.fillRect(leftX, pillY, isDxg ? 4 : 3, pillH, true);
      const int keyTextX = leftX + (isDxg ? 11 : 8);
      const int keyTextY = pillY + (pillH - smallLH) / 2;
      renderer.drawText(SMALL_FONT_ID, keyTextX, keyTextY, r.keys, true, EpdFontFamily::BOLD);

      const auto trunc = renderer.truncatedText(UI_10_FONT_ID, r.desc, descW, EpdFontFamily::REGULAR);
      renderer.drawText(UI_10_FONT_ID, descX, y, trunc.c_str(), true, EpdFontFamily::REGULAR);

      y += rowStep;
    }

    y += groupGap;
  }

  // Footer rule & hint
  const int footRuleY = content.y + content.height - footerH;
  renderer.drawLine(leftX, footRuleY, rightX, footRuleY, true);
  const char* foot = "Press Back, Select, Menu, or Shift + . to close";
  const int footW = renderer.getTextWidth(SMALL_FONT_ID, foot);
  renderer.drawText(SMALL_FONT_ID, leftX + (innerW - footW) / 2, footRuleY + (footerH - smallLH) / 2, foot, true);

  renderer.displayBuffer(HalDisplay::HALF_REFRESH);
}
