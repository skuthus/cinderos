#pragma once

#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <string>

#include "CrossPointSettings.h"
#include "KindleDeviceName.h"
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

// Draw a crisp geometric USB trident icon centered inside (x, y, w, h).
inline void drawUsbTridentIcon(const GfxRenderer& r, int cx, int cy, int size) {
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

  // Bottom circle (plug base)
  const int baseR = std::max(6, size / 10);
  r.fillRect(cx - baseR, stemBot - baseR / 2, baseR * 2, baseR * 2, true);
  r.fillRect(cx - baseR + 3, stemBot - baseR / 2 + 3, std::max(2, baseR * 2 - 6), std::max(2, baseR * 2 - 6), false);

  // Left branch -> circle node
  const int leftStartY = cy + size / 8;
  const int leftEndY = cy - size / 10;
  const int leftX = cx - branchW;
  r.drawLine(cx, leftStartY, leftX, leftStartY - branchW / 2, 2, true);
  r.drawLine(leftX, leftStartY - branchW / 2, leftX, leftEndY, 2, true);
  const int nodeR = std::max(4, size / 15);
  r.fillRect(leftX - nodeR, leftEndY - nodeR * 2, nodeR * 2, nodeR * 2, true);

  // Right branch -> square node
  const int rightStartY = cy + size / 24;
  const int rightEndY = cy - size / 6;
  const int rightX = cx + branchW;
  r.drawLine(cx, rightStartY, rightX, rightStartY - branchW / 2, 2, true);
  r.drawLine(rightX, rightStartY - branchW / 2, rightX, rightEndY, 2, true);
  r.fillRect(rightX - nodeR, rightEndY - nodeR * 2, nodeR * 2, nodeR * 2, true);
}

inline void paintUsbDriveScreen() {
  RenderLock lock;
  const Rect content = UITheme::getInstance().getContentArea(renderer);
  const int pageHeight = renderer.getScreenHeight();
  const bool isLarge = (pageHeight >= 1000);
  const int padX = isLarge ? 36 : 24;
  const int leftX = content.x + padX;
  const int rightX = content.x + content.width - padX;
  const int innerW = rightX - leftX;

  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
  const int ui10LH = renderer.getLineHeight(UI_10_FONT_ID);
  const int ui12LH = renderer.getLineHeight(UI_12_FONT_ID);

  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  renderer.clearScreen();

  // ---- 1. Top Editorial Masthead ----
  const int mastTop = isLarge ? 20 : 12;
  const int mastRuleY = isLarge ? 68 : 50;
  const int mastTextY = mastTop + std::max(0, (mastRuleY - mastTop - ui10LH) / 2);

  const char* modeTag = "USB  MODE";
  const int tagW = renderer.getTextAdvanceX(SMALL_FONT_ID, modeTag, EpdFontFamily::BOLD, 1);
  renderer.drawText(SMALL_FONT_ID, rightX - tagW, mastTop + std::max(0, (mastRuleY - mastTop - smallLH) / 2), modeTag,
                    true, EpdFontFamily::BOLD, BidiUtils::BidiBaseDir::AUTO, 1);

  const int maxNameW = std::max(80, innerW - tagW - 24);
  const std::string devName =
      renderer.truncatedText(UI_10_FONT_ID, kindle3::device_name::get().c_str(), maxNameW, EpdFontFamily::BOLD);
  renderer.drawText(UI_10_FONT_ID, leftX, mastTextY, devName.c_str(), true, EpdFontFamily::BOLD);
  renderer.drawLine(leftX, mastRuleY, rightX, mastRuleY, true);

  // ---- 2. Centered Editorial USB Card ----
  const int cardH = isLarge ? 560 : 410;
  const int footRuleY = content.y + content.height - (isLarge ? 58 : 44);
  const int cardY = mastRuleY + std::max(24, (footRuleY - mastRuleY - cardH) / 2);
  const int cardW = innerW;

  // Crisp editorial outer border + thick left accent bar
  renderer.drawRect(leftX, cardY, cardW, cardH, true);
  renderer.fillRect(leftX, cardY, isLarge ? 8 : 6, cardH, true);

  const int cardInnerX = leftX + (isLarge ? 42 : 28);
  const int cardInnerW = cardW - (isLarge ? 76 : 52);
  const int iconSize = isLarge ? 124 : 92;
  const int iconCy = cardY + (isLarge ? 110 : 80);
  drawUsbTridentIcon(renderer, cardInnerX + cardInnerW / 2, iconCy, iconSize);

  int y = iconCy + iconSize / 2 + (isLarge ? 30 : 20);
  UITheme::drawCenteredText(renderer, Rect{cardInnerX, y, cardInnerW, ui12LH}, UI_12_FONT_ID, y, "USB Drive Mode", true,
                            EpdFontFamily::BOLD);
  y += ui12LH + (isLarge ? 20 : 14);
  renderer.drawLine(cardInnerX + cardInnerW / 5, y, cardInnerX + (cardInnerW * 4) / 5, y, true);
  y += isLarge ? 24 : 16;

  const char* body1 = "Connect your Kindle to a computer via USB to transfer EPUB books and files.";
  const auto lines1 = renderer.wrappedText(UI_10_FONT_ID, body1, cardInnerW, 3, EpdFontFamily::REGULAR);
  for (const auto& line : lines1) {
    UITheme::drawCenteredText(renderer, Rect{cardInnerX, y, cardInnerW, ui10LH}, UI_10_FONT_ID, y, line.c_str(), true,
                              EpdFontFamily::REGULAR);
    y += ui10LH + 4;
  }

  y += isLarge ? 16 : 10;
  const char* body2 = "Safely eject from your computer when finished — Cinder resumes automatically.";
  const auto lines2 = renderer.wrappedText(UI_10_FONT_ID, body2, cardInnerW, 3, EpdFontFamily::ITALIC);
  for (const auto& line : lines2) {
    UITheme::drawCenteredText(renderer, Rect{cardInnerX, y, cardInnerW, ui10LH}, UI_10_FONT_ID, y, line.c_str(), true,
                              EpdFontFamily::ITALIC);
    y += ui10LH + 4;
  }

  // Inverted editorial status pill anchored cleanly at bottom of card
  const int pillH = smallLH + (isLarge ? 20 : 14);
  const int pillY = cardY + cardH - pillH - (isLarge ? 34 : 24);
  const char* pillTxt = "READY  FOR  USB  ·  AUTO-RESUMES  IF  UNPLUGGED";
  const int pillTextW = renderer.getTextAdvanceX(SMALL_FONT_ID, pillTxt, EpdFontFamily::BOLD, 1);
  const int pillW = std::min(cardInnerW, pillTextW + (isLarge ? 36 : 24));
  const int pillX = cardInnerX + (cardInnerW - pillW) / 2;
  renderer.fillRect(pillX, pillY, pillW, pillH, true);
  const std::string truncPill =
      renderer.truncatedText(SMALL_FONT_ID, pillTxt, std::max(40, pillW - 16), EpdFontFamily::BOLD);
  const int finalPillW = renderer.getTextWidth(SMALL_FONT_ID, truncPill.c_str(), EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, pillX + (pillW - finalPillW) / 2, pillY + (pillH - smallLH) / 2, truncPill.c_str(),
                    false, EpdFontFamily::BOLD);

  // ---- 3. Quiet Editorial Footer ----
  renderer.drawLine(leftX, footRuleY, rightX, footRuleY, true);
  const int footTextY = footRuleY + (isLarge ? 16 : 12);
  renderer.drawText(SMALL_FONT_ID, leftX, footTextY, "Cinder OS", true, EpdFontFamily::BOLD);
#ifdef KINDLE_DX_NATIVE
  const char* model = "Kindle DX Graphite";
#else
  const char* model = "Kindle Keyboard 3";
#endif
  const int modelW = renderer.getTextWidth(SMALL_FONT_ID, model);
  renderer.drawText(SMALL_FONT_ID, rightX - modelW, footTextY, model);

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
  SETTINGS.saveToFile();
  detail::paintUsbDriveScreen();
  sync();
  quitRequested.store(true);
  _exit(43);
}

}  // namespace kindle3::usb_ui
