#pragma once

#include <Epub/Page.h>
#include "KindleTouch.h"
#include <HalGPIO.h>
#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>

#include <algorithm>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "CrossPointSettings.h"
#include "Kindle3ClipNoteIntent.h"
#include "MappedInputManager.h"
#include "activities/Activity.h"
#include "activities/ActivityResult.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/Dictionary.h"

// Floating Editorial Dictionary Card rendered directly over the active book page
// without leaving the book. Automatically places itself in the bottom half of the
// screen when the looked-up word is in the top half (or in the top half when the
// word is in the bottom half) so the surrounding sentence remains visible!
class DictionaryPopupActivity final : public Activity {
 public:
  DictionaryPopupActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::unique_ptr<Page> bgPage,
                          int bgMarginLeft, int bgMarginTop, int bgFontId, std::string headword,
                          std::string definition)
      : Activity("DictionaryPopup", renderer, mappedInput),
        bgPage_(std::move(bgPage)),
        bgMarginLeft_(bgMarginLeft),
        bgMarginTop_(bgMarginTop),
        bgFontId_(bgFontId),
        headword_(std::move(headword)),
        definition_(std::move(definition)) {}

  void onEnter() override {
    Activity::onEnter();
    currentPage_ = 0;
    buildWrappedLines();
    requestUpdate();
  }

  void loop() override {
    // Paperwhite touch: swipes page through the definition, a tap closes the card.
    // No-op on Kindle Keyboard 3 / DX.
    kindle3::touch::claimKeyEmulation();
    if (int tx = 0, ty = 0; kindle3::touch::tapped(mappedInput, tx, ty)) {
      kindle3::touch::injectButton(HalGPIO::BTN_BACK);
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      ActivityResult res;
      res.isCancelled = true;  // Return straight to reading the book
      setResult(std::move(res));
      finish();
      return;
    }

    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      ActivityResult res;
      res.isCancelled = false;  // Return to word selection for another lookup on this page
      setResult(std::move(res));
      finish();
      return;
    }

    if (totalPages_ > 1) {
      if (mappedInput.wasPressed(MappedInputManager::Button::Down) ||
          mappedInput.wasPressed(MappedInputManager::Button::Right) ||
          mappedInput.wasPressed(MappedInputManager::Button::PageForward)) {
        if (currentPage_ + 1 < totalPages_) {
          ++currentPage_;
          requestUpdate();
        }
        return;
      }
      if (mappedInput.wasPressed(MappedInputManager::Button::Up) ||
          mappedInput.wasPressed(MappedInputManager::Button::Left) ||
          mappedInput.wasPressed(MappedInputManager::Button::PageBack)) {
        if (currentPage_ > 0) {
          --currentPage_;
          requestUpdate();
        }
        return;
      }
    }
  }

  void render(RenderLock&&) override {
    renderer.clearScreen();

    // 1. Paint the live book page underneath so the user never leaves their book.
    if (bgPage_) {
      auto* fcm = renderer.getFontCacheManager();
      auto scope = fcm ? std::optional<FontCacheManager::PrewarmScope>(fcm->createPrewarmScope()) : std::nullopt;
      bgPage_->render(renderer, bgFontId_, bgMarginLeft_, bgMarginTop_);
      if (scope) scope->endScanAndPrewarm();
      bgPage_->render(renderer, bgFontId_, bgMarginLeft_, bgMarginTop_);
    }

    const auto lay = computeCardLayout();
    const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
    const int headLH = renderer.getLineHeight(UI_12_FONT_ID);

    // 2. Crisp editorial drop-shadow + opaque white paper card + 2px dark frame.
    const int shadow = lay.isDxg ? 6 : 4;
    renderer.fillRect(lay.cardX + shadow, lay.cardY + shadow, lay.cardW, lay.cardH, true);
    renderer.fillRect(lay.cardX, lay.cardY, lay.cardW, lay.cardH, false);
    renderer.drawRect(lay.cardX, lay.cardY, lay.cardW, lay.cardH, true);
    renderer.drawRect(lay.cardX + 1, lay.cardY + 1, lay.cardW - 2, lay.cardH - 2, true);

    // 3. Card Header: bold headword on left, page indicator on right.
    int y = lay.cardY + lay.padV;
    char pageBuf[24] = "";
    int pageW = 0;
    if (totalPages_ > 1) {
      std::snprintf(pageBuf, sizeof(pageBuf), "%d / %d", currentPage_ + 1, totalPages_);
      pageW = renderer.getTextWidth(SMALL_FONT_ID, pageBuf, EpdFontFamily::BOLD);
      renderer.drawText(SMALL_FONT_ID, lay.innerRight - pageW, y + std::max(0, (headLH - smallLH) / 2), pageBuf, true,
                        EpdFontFamily::BOLD);
    }
    const int maxHeadW = std::max(60, lay.innerW - (pageW > 0 ? pageW + 14 : 0));
    const std::string truncHead =
        renderer.truncatedText(UI_12_FONT_ID, headword_.c_str(), maxHeadW, EpdFontFamily::BOLD);
    renderer.drawText(UI_12_FONT_ID, lay.innerLeft, y, truncHead.c_str(), true, EpdFontFamily::BOLD);
    y += headLH + (lay.isDxg ? 10 : 7);
    renderer.drawLine(lay.innerLeft, y, lay.innerRight, y, true);

    // 4. Definition body lines for current page.
    int bodyY = lay.bodyTop;
    const int startLine = currentPage_ * linesPerPage_;
    const int endLine = std::min(static_cast<int>(wrappedLines_.size()), startLine + linesPerPage_);
    for (int i = startLine; i < endLine; ++i) {
      const auto& ln = wrappedLines_[i];
      if (!ln.text.empty()) {
        renderer.drawText(lay.bodyFontId, lay.innerLeft, bodyY, ln.text.c_str(), true,
                          ln.bold ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
      }
      bodyY += lay.lineStep;
    }

    // 5. Compact card footer hint.
    renderer.drawLine(lay.innerLeft, lay.footLineY, lay.innerRight, lay.footLineY, true);
    const char* hint = (totalPages_ > 1) ? "Up/Down: Scroll  ·  Center: Next Word  ·  Back: Return"
                                         : "Center: Look Up Another Word  ·  Back: Return to Book";
    const std::string truncHint = renderer.truncatedText(SMALL_FONT_ID, hint, lay.innerW, EpdFontFamily::REGULAR);
    renderer.drawText(SMALL_FONT_ID, lay.innerLeft, lay.footLineY + (lay.isDxg ? 8 : 6), truncHint.c_str());

    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
  }

 private:
  struct DisplayLine {
    std::string text;
    bool bold = false;
  };

  struct CardLayout {
    bool isDxg = false;
    int cardX = 0;
    int cardY = 0;
    int cardW = 0;
    int cardH = 0;
    int padH = 0;
    int padV = 0;
    int innerLeft = 0;
    int innerRight = 0;
    int innerW = 0;
    int bodyFontId = 0;
    int bodyLH = 0;
    int lineStep = 0;
    int bodyTop = 0;
    int footLineY = 0;
    int bodyH = 0;
  };

  CardLayout computeCardLayout() const {
    CardLayout lay;
    const int pageW = renderer.getScreenWidth();
    const int pageH = renderer.getScreenHeight();
    lay.isDxg = (pageW >= 750 || pageH >= 1000);
    const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
    const int headLH = renderer.getLineHeight(UI_12_FONT_ID);

    lay.bodyFontId = lay.isDxg ? UI_10_FONT_ID : SMALL_FONT_ID;
    lay.bodyLH = renderer.getLineHeight(lay.bodyFontId);
    lay.lineStep = lay.bodyLH + (lay.isDxg ? 8 : 6);

    const int marginX = lay.isDxg ? 28 : 18;
    const int marginY = lay.isDxg ? 28 : 18;
    lay.cardX = marginX;
    lay.cardW = pageW - marginX * 2 - (lay.isDxg ? 6 : 4);
    const int maxCardH = (pageH * 46) / 100;  // cap at ~46% so >50% of book page always stays visible

    lay.padH = lay.isDxg ? 24 : 16;
    lay.padV = lay.isDxg ? 18 : 12;
    lay.innerLeft = lay.cardX + lay.padH;
    lay.innerRight = lay.cardX + lay.cardW - lay.padH;
    lay.innerW = lay.innerRight - lay.innerLeft;

    const int headerBlockH = lay.padV + headLH + (lay.isDxg ? 20 : 14);
    const int footH = smallLH + (lay.isDxg ? 18 : 13);
    const int bodyGapBot = lay.isDxg ? 10 : 8;
    const int maxBodyH = std::max(lay.lineStep, maxCardH - headerBlockH - footH - bodyGapBot);
    const int maxLines = std::max(1, maxBodyH / lay.lineStep);

    // Shrink-wrap card height neatly for short definitions while keeping generous breathing room.
    int desiredH = maxCardH;
    if (!wrappedLines_.empty() && static_cast<int>(wrappedLines_.size()) < maxLines) {
      const int minLines = 3;
      const int usedLines = std::max(minLines, static_cast<int>(wrappedLines_.size()));
      desiredH = std::min(maxCardH, headerBlockH + usedLines * lay.lineStep + bodyGapBot + footH);
    }
    lay.cardH = desiredH;

    // Smart placement: float on the opposite half of the screen from the looked-up word.
    const int wordY = kindle3::clip_note_intent::getLastLookupWordY();
    const bool placeAtTop = (wordY >= 0 && wordY > (pageH * 52) / 100);
    lay.cardY = placeAtTop ? marginY : (pageH - marginY - lay.cardH);

    lay.bodyTop = lay.cardY + headerBlockH;
    lay.footLineY = lay.cardY + lay.cardH - footH;
    lay.bodyH = std::max(lay.lineStep, lay.footLineY - bodyGapBot - lay.bodyTop);
    return lay;
  }

  void buildWrappedLines() {
    wrappedLines_.clear();
    const auto lay = computeCardLayout();
    linesPerPage_ = std::max(1, lay.bodyH / lay.lineStep);

    size_t pos = 0;
    while (pos <= definition_.size()) {
      const size_t nl = definition_.find('\n', pos);
      const bool hasNl = (nl != std::string::npos);
      std::string para = hasNl ? definition_.substr(pos, nl - pos) : definition_.substr(pos);
      if (!para.empty() && para.back() == '\r') para.pop_back();

      bool isBold = false;
      if (!para.empty() && para[0] == DICTIONARY_PLAIN_HEADWORD_MARKER) {
        isBold = true;
        para.erase(0, 1);
      }

      if (para.empty()) {
        // Avoid leading blank lines on a page
        if (!wrappedLines_.empty() && !wrappedLines_.back().text.empty()) {
          wrappedLines_.push_back({"", false});
        }
      } else {
        const auto style = isBold ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
        const auto wrapped = renderer.wrappedText(lay.bodyFontId, para.c_str(), lay.innerW, 64, style);
        for (const auto& l : wrapped) {
          wrappedLines_.push_back({l, isBold});
        }
      }
      if (!hasNl) break;
      pos = nl + 1;
    }

    if (wrappedLines_.empty()) {
      wrappedLines_.push_back({"No definition available.", false});
    }
    totalPages_ = std::max(1, (static_cast<int>(wrappedLines_.size()) + linesPerPage_ - 1) / linesPerPage_);
    currentPage_ = 0;
  }

  std::unique_ptr<Page> bgPage_;
  int bgMarginLeft_ = 0;
  int bgMarginTop_ = 0;
  int bgFontId_ = 0;
  std::string headword_;
  std::string definition_;
  std::vector<DisplayLine> wrappedLines_;
  int linesPerPage_ = 6;
  int currentPage_ = 0;
  int totalPages_ = 1;
};
