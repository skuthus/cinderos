#pragma once

#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <string>
#include <vector>

#include "CrossPointSettings.h"
#include "Kindle3NotesExport.h"
#include "Kindle3PageCache.h"
#include "KindleDeviceName.h"
#ifdef KINDLE_PW1_NATIVE
#include "SdCardFontSystem.h"
#endif
#include "activities/RenderLock.h"
#include "components/UITheme.h"
#include "fontIds.h"

extern GfxRenderer renderer;
extern HalDisplay display;
extern std::atomic<bool> quitRequested;

namespace kindle3::progress {
void flushPending();
}

namespace kindle3::usb_ui {

namespace detail {

// Draw a crisp geometric USB trident icon centered at (cx, cy).
// When connected=true, fills the base plug solid and adds a crisp side badge ring.
inline void drawUsbTridentIcon(const GfxRenderer& r, int cx, int cy, int size, bool connected) {
  const int stemTop = cy - size / 2 + 6;
  const int stemBot = cy + size / 2 - 10;
  const int branchW = (size * 30) / 100;

  // Main vertical stem
  r.drawLine(cx, stemTop + 6, cx, stemBot, 3, true);

  // Top arrow head
  const int aSz = std::max(6, size / 11);
  const int ax[3] = {cx, cx - aSz, cx + aSz};
  const int ay[3] = {stemTop - 4, stemTop + aSz + 2, stemTop + aSz + 2};
  r.fillPolygon(ax, ay, 3, true);

  // Bottom plug base (solid when connected, outlined when waiting)
  const int baseR = std::max(6, size / 10);
  r.fillRect(cx - baseR, stemBot - baseR / 2, baseR * 2, baseR * 2, true);
  if (!connected) {
    r.fillRect(cx - baseR + 3, stemBot - baseR / 2 + 3, std::max(2, baseR * 2 - 6), std::max(2, baseR * 2 - 6), false);
  }

  // Left branch -> node
  const int leftStartY = cy + size / 8;
  const int leftEndY = cy - size / 10;
  const int leftX = cx - branchW;
  r.drawLine(cx, leftStartY, leftX, leftStartY - branchW / 2, 2, true);
  r.drawLine(leftX, leftStartY - branchW / 2, leftX, leftEndY, 2, true);
  const int nodeR = std::max(4, size / 15);
  r.fillRect(leftX - nodeR, leftEndY - nodeR * 2, nodeR * 2, nodeR * 2, true);

  // Right branch -> node
  const int rightStartY = cy + size / 24;
  const int rightEndY = cy - size / 6;
  const int rightX = cx + branchW;
  r.drawLine(cx, rightStartY, rightX, rightStartY - branchW / 2, 2, true);
  r.drawLine(rightX, rightStartY - branchW / 2, rightX, rightEndY, 2, true);
  r.fillRect(rightX - nodeR, rightEndY - nodeR * 2, nodeR * 2, nodeR * 2, true);
}

inline void drawUsbScreenToFramebuffer(bool connected) {
  const Rect content = UITheme::getInstance().getContentArea(renderer);
  const int pageHeight = renderer.getScreenHeight();
  const bool isHiDpi = (pageHeight >= 1500);
  const bool isLarge = (pageHeight >= 1000);
  const int padX = isHiDpi ? 48 : (isLarge ? 36 : 24);
  const int leftX = content.x + padX;
  const int rightX = content.x + content.width - padX;
  const int innerW = rightX - leftX;

  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
  const int ui10LH = renderer.getLineHeight(UI_10_FONT_ID);
  const int ui12LH = renderer.getLineHeight(UI_12_FONT_ID);

  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  renderer.clearScreen();

  // ---- 1. Top Editorial Masthead ----
  const int mastTop = isHiDpi ? 26 : (isLarge ? 20 : 12);
  const int mastRuleY = isHiDpi ? 92 : (isLarge ? 68 : 50);
  const int mastTextY = mastTop + std::max(0, (mastRuleY - mastTop - ui10LH) / 2);

  const char* modeTag = connected ? "USB  CONNECTED" : "USB  MODE";
  const int tagW = renderer.getTextAdvanceX(SMALL_FONT_ID, modeTag, EpdFontFamily::BOLD, 1);
  const int badgePadX = connected ? (isLarge ? 12 : 8) : 0;
  const int badgeW = tagW + badgePadX * 2;
  const int badgeH = smallLH + (connected ? (isLarge ? 10 : 6) : 0);
  const int badgeY = mastTop + std::max(0, (mastRuleY - mastTop - badgeH) / 2);
  if (connected) {
    renderer.fillRect(rightX - badgeW, badgeY, badgeW, badgeH, true);
    renderer.drawText(SMALL_FONT_ID, rightX - badgeW + badgePadX, badgeY + (badgeH - smallLH) / 2, modeTag, false,
                      EpdFontFamily::BOLD, BidiUtils::BidiBaseDir::AUTO, 1);
  } else {
    renderer.drawText(SMALL_FONT_ID, rightX - tagW, mastTop + std::max(0, (mastRuleY - mastTop - smallLH) / 2), modeTag,
                      true, EpdFontFamily::BOLD, BidiUtils::BidiBaseDir::AUTO, 1);
  }

  const int maxNameW = std::max(80, innerW - badgeW - 24);
  const std::string devName =
      renderer.truncatedText(UI_10_FONT_ID, kindle3::device_name::get().c_str(), maxNameW, EpdFontFamily::BOLD);
  renderer.drawText(UI_10_FONT_ID, leftX, mastTextY, devName.c_str(), true, EpdFontFamily::BOLD);
  renderer.drawLine(leftX, mastRuleY, rightX, mastRuleY, true);

  // ---- 2. Centered Editorial USB Card ----
  const int cardH = isHiDpi ? 760 : (isLarge ? 560 : 410);
  const int footRuleY = content.y + content.height - (isHiDpi ? 84 : (isLarge ? 58 : 44));
  const int cardY = mastRuleY + std::max(24, (footRuleY - mastRuleY - cardH) / 2);
  const int cardW = innerW;

  renderer.drawRect(leftX, cardY, cardW, cardH, true);
  renderer.fillRect(leftX, cardY, isHiDpi ? 10 : (isLarge ? 8 : 6), cardH, true);

  const int cardInnerX = leftX + (isHiDpi ? 54 : (isLarge ? 42 : 28));
  const int cardInnerW = cardW - (isHiDpi ? 96 : (isLarge ? 76 : 52));
  const int iconSize = isHiDpi ? 156 : (isLarge ? 124 : 92);
  const int iconCy = cardY + (isHiDpi ? 136 : (isLarge ? 110 : 80));
  drawUsbTridentIcon(renderer, cardInnerX + cardInnerW / 2, iconCy, iconSize, connected);

  int y = iconCy + iconSize / 2 + (isHiDpi ? 38 : (isLarge ? 30 : 20));
  const char* heading = connected ? "USB Connected" : "USB Drive Mode";
  UITheme::drawCenteredText(renderer, Rect{cardInnerX, y, cardInnerW, ui12LH}, UI_12_FONT_ID, y, heading, true,
                            EpdFontFamily::BOLD);
  y += ui12LH + (isHiDpi ? 26 : (isLarge ? 20 : 14));
  renderer.drawLine(cardInnerX + cardInnerW / 5, y, cardInnerX + (cardInnerW * 4) / 5, y, true);
  y += isHiDpi ? 32 : (isLarge ? 24 : 16);

  const char* body1 = connected ? "Your Kindle is mounted on your computer. Copy EPUB books into /documents."
                                : "Connect your Kindle to a computer via USB to transfer EPUB books and files.";
  const auto lines1 = renderer.wrappedText(UI_10_FONT_ID, body1, cardInnerW, 3, EpdFontFamily::REGULAR);
  for (const auto& line : lines1) {
    UITheme::drawCenteredText(renderer, Rect{cardInnerX, y, cardInnerW, ui10LH}, UI_10_FONT_ID, y, line.c_str(), true,
                              EpdFontFamily::REGULAR);
    y += ui10LH + 4;
  }

  y += isLarge ? 16 : 10;
#ifdef KINDLE_PW1_NATIVE
  // The Paperwhite has no Back key: a tap cancels (launch.sh runs `--wait-tap` while waiting).
  const char* waitHint = "Tap the screen to cancel and return to Cinder right away.";
  const char* waitPill = "WAITING  FOR  USB  ·  TAP  TO  CANCEL";
#else
  const char* waitHint = "Press Back to cancel and return to Cinder right away.";
  const char* waitPill = "WAITING  FOR  USB  ·  PRESS  BACK  TO  CANCEL";
#endif
  const char* body2 =
      connected ? "Safely eject from your computer when finished — Cinder resumes automatically." : waitHint;
  const auto lines2 = renderer.wrappedText(UI_10_FONT_ID, body2, cardInnerW, 3, EpdFontFamily::ITALIC);
  for (const auto& line : lines2) {
    UITheme::drawCenteredText(renderer, Rect{cardInnerX, y, cardInnerW, ui10LH}, UI_10_FONT_ID, y, line.c_str(), true,
                              EpdFontFamily::ITALIC);
    y += ui10LH + 4;
  }

  // Bottom status pill: crisp outline while waiting, solid black inverted when connected!
  const int pillH = smallLH + (isHiDpi ? 26 : (isLarge ? 20 : 14));
  const int pillMinY = y + (isHiDpi ? 28 : (isLarge ? 18 : 12));
  const int pillBottomY = cardY + cardH - pillH - (isHiDpi ? 42 : (isLarge ? 34 : 24));
  const int pillY = std::min(cardY + cardH - pillH - 12, std::max(pillMinY, pillBottomY));
  const char* pillTxt = connected ? "USB  CONNECTED  ·  SAFELY  EJECT  WHEN  DONE" : waitPill;
  const std::string truncPill =
      renderer.truncatedText(SMALL_FONT_ID, pillTxt, std::max(40, cardInnerW - 24), EpdFontFamily::BOLD);
  const int finalPillW = renderer.getTextWidth(SMALL_FONT_ID, truncPill.c_str(), EpdFontFamily::BOLD);
  const int pillW = std::min(cardInnerW, finalPillW + (isLarge ? 36 : 24));
  const int pillX = cardInnerX + (cardInnerW - pillW) / 2;

  if (connected) {
    renderer.fillRect(pillX, pillY, pillW, pillH, true);
    renderer.drawText(SMALL_FONT_ID, pillX + (pillW - finalPillW) / 2, pillY + (pillH - smallLH) / 2, truncPill.c_str(),
                      false, EpdFontFamily::BOLD);
  } else {
    renderer.drawRect(pillX, pillY, pillW, pillH, true);
    renderer.drawText(SMALL_FONT_ID, pillX + (pillW - finalPillW) / 2, pillY + (pillH - smallLH) / 2, truncPill.c_str(),
                      true, EpdFontFamily::BOLD);
  }

  // ---- 3. Quiet Editorial Footer ----
  renderer.drawLine(leftX, footRuleY, rightX, footRuleY, true);
  const int footTextY = footRuleY + (isHiDpi ? 20 : (isLarge ? 16 : 12));
  renderer.drawText(SMALL_FONT_ID, leftX, footTextY, "CinderOS", true, EpdFontFamily::BOLD);
#if defined(KINDLE_DX_NATIVE)
  const char* model = "Kindle DX Graphite";
#elif defined(KINDLE_PW5_NATIVE)
  const char* model = "Kindle Paperwhite 5";
#elif defined(KINDLE_PW1_NATIVE)
  const char* model = "Kindle Paperwhite";
#else
  const char* model = "Kindle Keyboard 3";
#endif
  const int modelW = renderer.getTextWidth(SMALL_FONT_ID, model);
  renderer.drawText(SMALL_FONT_ID, rightX - modelW, footTextY, model);
}

#ifdef KINDLE_PW1_NATIVE
// Once a UI glyph fails to load, the font returns nothing for every glyph it has not cached yet, so
// those letters come out blank (seen on the PW1: "w en finis ed"). The activity loop recovers from
// that before its next render, but these screens are drawn directly, so recover here.
inline void recoverUiFontIfFailed() {
  if (sdFontSystem.uiTtfFailed()) sdFontSystem.recoverUiFont(renderer);
}

// Draw a USB screen; if a glyph failed while drawing it, recover the UI font and draw it again.
inline void drawUsbScreenReliably(bool connected) {
  recoverUiFontIfFailed();
  drawUsbScreenToFramebuffer(connected);
  if (sdFontSystem.uiTtfFailed()) {
    recoverUiFontIfFailed();
    drawUsbScreenToFramebuffer(connected);
  }
}
#else
inline void drawUsbScreenReliably(bool connected) { drawUsbScreenToFramebuffer(connected); }
#endif

inline void paintUsbDriveScreen() {
  RenderLock lock;

  // 1. Pre-render the "USB Connected" Bitter Editorial screen into /var/tmp (RAM tmpfs)
  //    while /mnt/us and Bitter-TTF are still mounted, so launch.sh can blit it to /dev/fb0
  //    the instant volumd mounts the Kindle on a computer!
  drawUsbScreenReliably(/*connected=*/true);
  if (const uint8_t* bwFb = ::display.getFrameBuffer()) {
    std::vector<uint8_t> fb4(kindle3::page_cache::kFb4Bytes);
    kindle3::display::packPlanesToFb4(bwFb, nullptr, nullptr, false, ::display.isInverted(), fb4.data());
    if (FILE* f = std::fopen("/var/tmp/cinder-usb-connected.fb4", "wb")) {
      std::fwrite(fb4.data(), 1, fb4.size(), f);
      std::fflush(f);
      std::fclose(f);
    }
  }

  // 2. Render and display the initial "Waiting for USB" screen on the e-ink glass.
  drawUsbScreenReliably(/*connected=*/false);
  renderer.displayBuffer(HalDisplay::FULL_REFRESH);
  ::display.waitRefreshComplete();

  if (FILE* f = std::fopen("/var/tmp/cinder-usb-screen-painted", "wb")) {
    std::fputs("1\n", f);
    std::fclose(f);
  }
}

}  // namespace detail

[[noreturn]] inline void enterUsbDriveMode() {
  kindle3::progress::flushPending();
  kindle3::notes_export::syncAllToNotesFolder();
  SETTINGS.saveToFile();
  detail::paintUsbDriveScreen();
  sync();
  quitRequested.store(true);
  _exit(43);
}

}  // namespace kindle3::usb_ui
