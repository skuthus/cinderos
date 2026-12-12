#include "components/UITheme.h"

#include <BoardConfig.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalGPIO.h>
#include <HalMemory.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cstring>
#include <memory>

#include "MappedInputManager.h"
#include "RecentBooksStore.h"
#include "components/CoverGridHomeUi.h"
#include "components/themes/BaseTheme.h"
#include "components/themes/lyra/Lyra3CoversTheme.h"
#include "components/themes/lyra/LyraTheme.h"
#include "components/themes/roundedraff/RoundedRaffTheme.h"
#include "fontIds.h"

namespace {

// Responsive Cinder Editorial theme metrics tailored per Kindle screen class:
// sharp print rules, generous margins, comfortable row heights, and low-ghosting
// light-gray selection bands (zero solid-black flash when moving through lists).
namespace CinderMetrics {
#ifdef KINDLE_DX_NATIVE
// Kindle DX / DXG (824x1200 @ 150 PPI, 9.7" Pearl)
constexpr ThemeMetrics values = {
    .batteryWidth = 34,
    .batteryHeight = 16,
    .topPadding = 14,
    .batteryBarHeight = 22,
    .headerHeight = 96,
    .verticalSpacing = 18,
    .previewPadding = 16,
    .previewHeightPercent = 30,
    .contentSidePadding = 36,
    .listRowHeight = 52,
    .listWithSubtitleRowHeight = 76,
    .listRowGap = 0,
    .listRowRadius = 0,
    .listInset = 32,
    .listSidePadding = 14,
    .listSelectionStyle = 1,  // LightPill (0px radius = crisp editorial highlight)
    .listScrollWidth = 4,
    .listScrollSide = 0,
    .listTitleBold = false,
    .headerSidePadding = 36,
    .headerUnderlineSize = 1,  // Crisp 1px editorial rule
    .headerTitleAlign = 0,     // Left-aligned
    .headerBatterySide = 0,
    .headerClockCentered = false,
    .menuRowHeight = 68,
    .menuSpacing = 8,
    .tabSpacing = 12,
    .tabBarHeight = 52,
    .scrollBarWidth = 4,
    .scrollBarRightOffset = 8,
    .homeTopPadding = 74,
    .homeCoverHeight = 276,
    .homeCoverTileHeight = 320,
    .homeRecentBooksCount = 6,  // 1 Hero + up to 5 "Also Reading"
    .homeContinueReadingInMenu = false,
    .homeMenuTopOffset = 16,
    .buttonHintsHeight = 0,
    .sideButtonHintsWidth = 0,
    .progressBarHeight = 16,
    .progressBarMarginTop = 2,
    .statusBarHorizontalMargin = 8,
    .statusBarVerticalMargin = 20,
    .keyboardKeyHeight = 64,
    .keyboardKeySpacing = 0,
    .keyboardCenteredText = false,
    .keyboardVerticalOffset = -7,
    .keyboardTextFieldWidthPercent = 85,
    .keyboardWidthPercent = 94,
    .popupTopOffsetRatio = 0.165f,
    .popupMarginX = 24,
    .popupMarginY = 16,
    .popupFrameThickness = 2,
    .popupCornerRadius = 0,
    .popupTextBold = false,
    .popupTextInverted = true,
    .popupTextBaselineOffsetY = -2,
    .popupProgressBarHeight = 4,
    .popupProgressDrawOutline = false,
    .popupProgressClampPercent = false,
    .popupProgressFillInverted = true,
    .popupProgressOutlineInverted = true,
    .optionPopupItemSpacing = 10,
    .optionPopupInnerPadding = 24,
    .optionPopupSelectionVPadding = 14,
    .optionPopupDialogSideMargin = 32,
    .textFieldHorizontalPadding = 8,
    .textFieldNormalThickness = 1,
    .textFieldCursorThickness = 3,
    .textFieldLineEndOffset = 0,
    .controlRadius = 0,
    .sheetRadius = 0,
    .capsuleRadius = 0,
};
#elif defined(KINDLE_PW5_NATIVE)
// Kindle Paperwhite 5 / SE (1236x1648 @ 300 PPI, 6.8" Carta 1200): the Kindle Keyboard 3
// metrics scaled by 300/167 so every element keeps comfortable physical touch proportions.
constexpr ThemeMetrics values = {
    .batteryWidth = 50,
    .batteryHeight = 25,
    .topPadding = 18,
    .batteryBarHeight = 36,
    .headerHeight = 151,
    .verticalSpacing = 25,
    .previewPadding = 22,
    .previewHeightPercent = 30,
    .contentSidePadding = 43,
    .listRowHeight = 76,
    .listWithSubtitleRowHeight = 115,
    .listRowGap = 0,
    .listRowRadius = 0,
    .listInset = 36,
    .listSidePadding = 22,
    .listSelectionStyle = 1,  // LightPill (0px radius = crisp editorial highlight)
    .listScrollWidth = 7,
    .listScrollSide = 0,
    .listTitleBold = false,
    .headerSidePadding = 43,
    .headerUnderlineSize = 1,  // Crisp 1px editorial rule
    .headerTitleAlign = 0,     // Left-aligned
    .headerBatterySide = 0,
    .headerClockCentered = false,
    .menuRowHeight = 100,
    .menuSpacing = 14,
    .tabSpacing = 18,
    .tabBarHeight = 82,
    .scrollBarWidth = 7,
    .scrollBarRightOffset = 11,
    .homeTopPadding = 100,
    .homeCoverHeight = 330,
    .homeCoverTileHeight = 392,
    .homeRecentBooksCount = 6,  // 1 Hero + up to 5 "Also Reading"
    .homeContinueReadingInMenu = false,
    .homeMenuTopOffset = 25,
    .buttonHintsHeight = 0,
    .sideButtonHintsWidth = 0,
    .progressBarHeight = 28,
    .progressBarMarginTop = 2,
    .statusBarHorizontalMargin = 24,
    .statusBarVerticalMargin = 54,
    .keyboardKeyHeight = 100,
    .keyboardKeySpacing = 0,
    .keyboardCenteredText = false,
    .keyboardVerticalOffset = -12,
    .keyboardTextFieldWidthPercent = 85,
    .keyboardWidthPercent = 94,
    .popupTopOffsetRatio = 0.165f,
    .popupMarginX = 32,
    .popupMarginY = 25,
    .popupFrameThickness = 4,
    .popupCornerRadius = 0,
    .popupTextBold = false,
    .popupTextInverted = true,
    .popupTextBaselineOffsetY = -4,
    .popupProgressBarHeight = 7,
    .popupProgressDrawOutline = false,
    .popupProgressClampPercent = false,
    .popupProgressFillInverted = true,
    .popupProgressOutlineInverted = true,
    .optionPopupItemSpacing = 14,
    .optionPopupInnerPadding = 36,
    .optionPopupSelectionVPadding = 22,
    .optionPopupDialogSideMargin = 43,
    .textFieldHorizontalPadding = 11,
    .textFieldNormalThickness = 2,
    .textFieldCursorThickness = 5,
    .textFieldLineEndOffset = 0,
    .controlRadius = 0,
    .sheetRadius = 0,
    .capsuleRadius = 0,
};
#elif defined(KINDLE_PW1_NATIVE)
// Kindle Paperwhite 2012 (758x1024 @ 212 PPI, 6.0" Pearl): the Kindle Keyboard 3 metrics scaled
// by 212/167 so every element keeps the K3's physical size (1px rules stay 1px).
constexpr ThemeMetrics values = {
    .batteryWidth = 36,
    .batteryHeight = 18,
    .topPadding = 13,
    .batteryBarHeight = 25,
    .headerHeight = 107,
    .verticalSpacing = 18,
    .previewPadding = 15,
    .previewHeightPercent = 30,
    .contentSidePadding = 30,
    .listRowHeight = 53,
    .listWithSubtitleRowHeight = 81,
    .listRowGap = 0,
    .listRowRadius = 0,
    .listInset = 25,
    .listSidePadding = 15,
    .listSelectionStyle = 1,  // LightPill (0px radius = crisp editorial highlight)
    .listScrollWidth = 5,
    .listScrollSide = 0,
    .listTitleBold = false,
    .headerSidePadding = 30,
    .headerUnderlineSize = 1,  // Crisp 1px editorial rule
    .headerTitleAlign = 0,     // Left-aligned
    .headerBatterySide = 0,
    .headerClockCentered = false,
    .menuRowHeight = 71,
    .menuSpacing = 10,
    .tabSpacing = 13,
    .tabBarHeight = 58,
    .scrollBarWidth = 5,
    .scrollBarRightOffset = 8,
    .homeTopPadding = 71,
    .homeCoverHeight = 234,
    .homeCoverTileHeight = 277,
    .homeRecentBooksCount = 5,  // 1 Hero + up to 4 "Also Reading"
    .homeContinueReadingInMenu = false,
    .homeMenuTopOffset = 18,
    .buttonHintsHeight = 0,
    .sideButtonHintsWidth = 0,
    .progressBarHeight = 20,
    .progressBarMarginTop = 1,
    .statusBarHorizontalMargin = 8,
    .statusBarVerticalMargin = 24,
    .keyboardKeyHeight = 71,
    .keyboardKeySpacing = 0,
    .keyboardCenteredText = false,
    .keyboardVerticalOffset = -9,
    .keyboardTextFieldWidthPercent = 85,
    .keyboardWidthPercent = 94,
    .popupTopOffsetRatio = 0.165f,
    .popupMarginX = 23,
    .popupMarginY = 18,
    .popupFrameThickness = 3,
    .popupCornerRadius = 0,
    .popupTextBold = false,
    .popupTextInverted = true,
    .popupTextBaselineOffsetY = -3,
    .popupProgressBarHeight = 5,
    .popupProgressDrawOutline = false,
    .popupProgressClampPercent = false,
    .popupProgressFillInverted = true,
    .popupProgressOutlineInverted = true,
    .optionPopupItemSpacing = 10,
    .optionPopupInnerPadding = 25,
    .optionPopupSelectionVPadding = 15,
    .optionPopupDialogSideMargin = 30,
    .textFieldHorizontalPadding = 8,
    .textFieldNormalThickness = 1,
    .textFieldCursorThickness = 4,
    .textFieldLineEndOffset = 0,
    .controlRadius = 0,
    .sheetRadius = 0,
    .capsuleRadius = 0,
};
#else
// Kindle Keyboard 3 (600x800 @ 167 PPI, 6.0" Pearl)
constexpr ThemeMetrics values = {
    .batteryWidth = 28,
    .batteryHeight = 14,
    .topPadding = 10,
    .batteryBarHeight = 20,
    .headerHeight = 84,
    .verticalSpacing = 14,
    .previewPadding = 12,
    .previewHeightPercent = 30,
    .contentSidePadding = 24,
    .listRowHeight = 42,
    .listWithSubtitleRowHeight = 64,
    .listRowGap = 0,
    .listRowRadius = 0,
    .listInset = 20,
    .listSidePadding = 12,
    .listSelectionStyle = 1,  // LightPill (0px radius = crisp editorial highlight)
    .listScrollWidth = 4,
    .listScrollSide = 0,
    .listTitleBold = false,
    .headerSidePadding = 24,
    .headerUnderlineSize = 1,  // Crisp 1px editorial rule
    .headerTitleAlign = 0,     // Left-aligned
    .headerBatterySide = 0,
    .headerClockCentered = false,
    .menuRowHeight = 56,
    .menuSpacing = 8,
    .tabSpacing = 10,
    .tabBarHeight = 46,
    .scrollBarWidth = 4,
    .scrollBarRightOffset = 6,
    .homeTopPadding = 56,
    .homeCoverHeight = 184,
    .homeCoverTileHeight = 218,
    .homeRecentBooksCount = 5,  // 1 Hero + up to 4 "Also Reading"
    .homeContinueReadingInMenu = false,
    .homeMenuTopOffset = 14,
    .buttonHintsHeight = 0,
    .sideButtonHintsWidth = 0,
    .progressBarHeight = 16,
    .progressBarMarginTop = 1,
    .statusBarHorizontalMargin = 6,
    .statusBarVerticalMargin = 19,
    .keyboardKeyHeight = 56,
    .keyboardKeySpacing = 0,
    .keyboardCenteredText = false,
    .keyboardVerticalOffset = -7,
    .keyboardTextFieldWidthPercent = 85,
    .keyboardWidthPercent = 94,
    .popupTopOffsetRatio = 0.165f,
    .popupMarginX = 18,
    .popupMarginY = 14,
    .popupFrameThickness = 2,
    .popupCornerRadius = 0,
    .popupTextBold = false,
    .popupTextInverted = true,
    .popupTextBaselineOffsetY = -2,
    .popupProgressBarHeight = 4,
    .popupProgressDrawOutline = false,
    .popupProgressClampPercent = false,
    .popupProgressFillInverted = true,
    .popupProgressOutlineInverted = true,
    .optionPopupItemSpacing = 8,
    .optionPopupInnerPadding = 20,
    .optionPopupSelectionVPadding = 12,
    .optionPopupDialogSideMargin = 24,
    .textFieldHorizontalPadding = 6,
    .textFieldNormalThickness = 1,
    .textFieldCursorThickness = 3,
    .textFieldLineEndOffset = 0,
    .controlRadius = 0,
    .sheetRadius = 0,
    .capsuleRadius = 0,
};
#endif
}  // namespace CinderMetrics

// Kindle Keyboard 3 / DX do not have the 4 unlabeled Xteink bezel buttons under the
// display (they have a labeled 5-way D-pad, Back/Home/Menu keys, and QWERTY keyboard).
// Suppressing the Xteink bottom/side button hint strips removes the unselectable
// bottom boxes and reclaims 40px of usable height on every screen.
template <typename ThemeT>
class Kindle3ThemeWrapper : public ThemeT {
 public:
  void drawButtonHints(GfxRenderer&, const char*, const char*, const char*, const char*) const override {}
  void drawSideButtonHints(const GfxRenderer&, const char*, const char*) const override {}
  Rect drawPopup(const GfxRenderer& renderer, const char* message) const override {
    // Sleep renders straight to the sleep screen without flashing an intermediate popup box.
    if (message != nullptr && std::strcmp(message, tr(STR_ENTERING_SLEEP)) == 0) {
      return Rect{0, 0, 0, 0};
    }
    return ThemeT::drawPopup(renderer, message);
  }
};

// Cinder Editorial theme: sharp rules, generous Kindle-scaled margins, crisp subheaders.
class CinderEditorialTheme final : public Kindle3ThemeWrapper<LyraTheme> {
 public:
  void fillBatteryIcon(const GfxRenderer& renderer, Rect rect, uint16_t percentage) const override {
    const int maxFillWidth = rect.width - 5;
    const int fillHeight = rect.height - 4;
    if (maxFillWidth <= 0 || fillHeight <= 0) return;
    const uint16_t pct = std::min<uint16_t>(percentage, 100);
    int filledWidth = (static_cast<int>(pct) * maxFillWidth + 50) / 100;
    if (pct > 0 && filledWidth < 1) filledWidth = 1;
    if (filledWidth > maxFillWidth) filledWidth = maxFillWidth;
    if (filledWidth > 0) {
      renderer.fillRect(rect.x + 2, rect.y + 2, filledWidth, fillHeight, true);
    }
  }

  void drawSubHeader(const GfxRenderer& renderer, Rect rect, const char* label,
                     const char* rightLabel = nullptr) const override {
    const int pad = CinderMetrics::values.contentSidePadding;
    const int contentWidth = std::max(0, rect.width - pad * 2);
    int labelWidth = contentWidth;
    if (rightLabel && rightLabel[0] != '\0') {
      auto truncRight = renderer.truncatedText(SMALL_FONT_ID, rightLabel, contentWidth, EpdFontFamily::REGULAR);
      const int rightW = renderer.getTextWidth(SMALL_FONT_ID, truncRight.c_str());
      const int rightY = rect.y + std::max(0, (rect.height - renderer.getLineHeight(SMALL_FONT_ID)) / 2);
      renderer.drawText(SMALL_FONT_ID, rect.x + rect.width - pad - rightW, rightY, truncRight.c_str());
      labelWidth = std::max(0, contentWidth - rightW - 12);
    }
    if (label && label[0] != '\0' && labelWidth > 0) {
      auto truncLabel = renderer.truncatedText(UI_10_FONT_ID, label, labelWidth, EpdFontFamily::REGULAR);
      const int labelY = rect.y + std::max(0, (rect.height - renderer.getLineHeight(UI_10_FONT_ID)) / 2);
      renderer.drawText(UI_10_FONT_ID, rect.x + pad, labelY, truncLabel.c_str(), true, EpdFontFamily::REGULAR);
    }
    renderer.drawLine(rect.x + pad, rect.y + rect.height - 1, rect.x + rect.width - pad, rect.y + rect.height - 1,
                      true);
  }
};

}  // namespace

UITheme UITheme::instance;

UITheme::UITheme() {
  auto themeType = static_cast<CrossPointSettings::UI_THEME>(SETTINGS.uiTheme);
  setTheme(themeType);
}

void UITheme::reload() {
  auto themeType = static_cast<CrossPointSettings::UI_THEME>(SETTINGS.uiTheme);
  setTheme(themeType);
}

bool UITheme::supportsCoverGrid() { return HalMemory::getPsramHeap().totalBytes > 0; }

bool UITheme::hasCoverGridHome() { return SETTINGS.uiTheme == CrossPointSettings::COVER_GRID && supportsCoverGrid(); }

void UITheme::drawCoverGridHome(CoverGridHomeUi& home) { home.renderUi(); }

void UITheme::setTheme(CrossPointSettings::UI_THEME type) {
  if (type == CrossPointSettings::COVER_GRID && !supportsCoverGrid()) type = CrossPointSettings::LYRA;

  switch (type) {
    case CrossPointSettings::UI_THEME::CLASSIC:
      LOG_DBG("UI", "Using Classic theme");
      currentTheme = std::make_unique<Kindle3ThemeWrapper<BaseTheme>>();
      currentMetrics = &BaseMetrics::values;
      break;
    case CrossPointSettings::UI_THEME::COVER_GRID: {
      auto theme = makeUniqueNoThrow<Kindle3ThemeWrapper<LyraTheme>>();
      if (!theme) {
        LOG_ERR("UI", "OOM: Cover Grid theme");
        return;
      }
      currentTheme = std::move(theme);
      currentMetrics = &LyraMetrics::values;
      LOG_DBG("UI", "Using Cover Grid theme");
      break;
    }
    case CrossPointSettings::UI_THEME::LYRA: {
      auto theme = makeUniqueNoThrow<CinderEditorialTheme>();
      if (!theme) {
        LOG_ERR("UI", "OOM: Cinder Editorial theme");
        return;
      }
      currentTheme = std::move(theme);
      currentMetrics = &CinderMetrics::values;
      LOG_DBG("UI", "Using Cinder Editorial theme");
      break;
    }
    case CrossPointSettings::UI_THEME::ROUNDEDRAFF:
      LOG_DBG("UI", "Using RoundedRaff theme");
      currentTheme = std::make_unique<Kindle3ThemeWrapper<RoundedRaffTheme>>();
      currentMetrics = &RoundedRaffMetrics::values;
      break;
    case CrossPointSettings::UI_THEME::LYRA_3_COVERS:
      LOG_DBG("UI", "Using Lyra 3 Covers theme");
      currentTheme = std::make_unique<Kindle3ThemeWrapper<Lyra3CoversTheme>>();
      currentMetrics = &Lyra3CoversMetrics::values;
      break;
  }
  metricsValid = false;
}

const ThemeMetrics& UITheme::getMetrics() const {
  const bool touch = gpio.hasTouch();
  if (!metricsValid || touch != metricsForTouch) {
    adjustedMetrics = *currentMetrics;
    // Always reclaim the 40px Xteink front-button hint bar on Kindle Keyboard 3 / DX.
    adjustedMetrics.buttonHintsHeight = 0;
    metricsForTouch = touch;
    metricsValid = true;
  }
  return adjustedMetrics;
}

Rect UITheme::getContentArea(const GfxRenderer& renderer) {
  int viTop = 0, viRight = 0, viBottom = 0, viLeft = 0;
  renderer.getOrientedViewableTRBL(&viTop, &viRight, &viBottom, &viLeft);
  return Rect{viLeft, viTop, renderer.getScreenWidth() - viLeft - viRight,
              renderer.getScreenHeight() - viTop - viBottom};
}

Rect UITheme::getScreenSafeArea(const GfxRenderer& renderer, bool hasFrontButtonHints, bool hasSideButtonHints) {
  (void)hasSideButtonHints;
  auto orientation = renderer.getOrientation();
  Rect safeArea = getContentArea(renderer);
  const ThemeMetrics metrics = getMetrics();
  switch (orientation) {
    case GfxRenderer::Orientation::Portrait:
      if (hasFrontButtonHints) {
        safeArea.height -= metrics.buttonHintsHeight;
      }
      break;
    case GfxRenderer::Orientation::LandscapeClockwise:
      if (hasFrontButtonHints) {
        safeArea.x += metrics.buttonHintsHeight;
        safeArea.width -= metrics.buttonHintsHeight;
      }
      break;
    case GfxRenderer::Orientation::PortraitInverted:
      if (hasFrontButtonHints) {
        safeArea.y += metrics.buttonHintsHeight;
        safeArea.height -= metrics.buttonHintsHeight;
      }
      break;
    case GfxRenderer::Orientation::LandscapeCounterClockwise:
      if (hasFrontButtonHints) {
        safeArea.width -= metrics.buttonHintsHeight;
      }
      break;
  }
  return safeArea;
}

Rect UITheme::getHeaderRect(const GfxRenderer& renderer, bool hasFrontButtonHints, bool hasSideButtonHints) {
  const Rect safe = getScreenSafeArea(renderer, hasFrontButtonHints, hasSideButtonHints);
  const Rect content = getContentArea(renderer);
  const ThemeMetrics metrics = getMetrics();
  return Rect{safe.x - content.x, safe.y - content.y + metrics.topPadding,
              safe.width + renderer.getScreenWidth() - content.width, metrics.headerHeight};
}

std::string UITheme::getCoverThumbPath(std::string coverBmpPath, int coverHeight) {
  size_t pos = coverBmpPath.find("[HEIGHT]", 0);
  if (pos != std::string::npos) {
    coverBmpPath.replace(pos, 8, std::to_string(coverHeight));
  }
  return coverBmpPath;
}

UIIcon UITheme::getFileIcon(const std::string& filename) {
  if (filename.back() == '/') {
    return Folder;
  }
  if (FsHelpers::hasEpubExtension(filename) || FsHelpers::hasXtcExtension(filename)) {
    return Book;
  }
  if (FsHelpers::hasTxtExtension(filename) || FsHelpers::hasMarkdownExtension(filename)) {
    return Text;
  }
  if (FsHelpers::hasImageExtension(filename)) {
    return Image;
  }
  return File;
}

int UITheme::getStatusBarHeight() {
  const ThemeMetrics metrics = UITheme::getInstance().getMetrics();
  const auto sb = SETTINGS.statusBarSpec();

  return (sb.textLaneVisible(true) ? (metrics.statusBarVerticalMargin) : 0) +
         (sb.showsProgressBar() ? (sb.progressBarHeightPx + metrics.progressBarMarginTop) : 0);
}

int UITheme::getProgressBarHeight() {
  const ThemeMetrics metrics = UITheme::getInstance().getMetrics();
  const auto sb = SETTINGS.statusBarSpec();
  return sb.showsProgressBar() ? (sb.progressBarHeightPx + metrics.progressBarMarginTop) : 0;
}

int UITheme::getReaderStatusBarHeight() {
  return getStatusBarHeight() - (BoardConfig::isEegoA4() ? getProgressBarHeight() : 0);
}

void UITheme::drawCenteredText(const GfxRenderer& renderer, Rect screen, int fontId, int y, const char* text,
                               bool black, EpdFontFamily::Style style) {
  const int x = screen.x + (screen.width - renderer.getTextWidth(fontId, text, style)) / 2;
  renderer.drawText(fontId, x, y, text, black, style);
}

void UITheme::drawCenteredWrappedText(const GfxRenderer& renderer, Rect bounds, int fontId, const char* text,
                                      int maxLines, bool black, EpdFontFamily::Style style,
                                      TextVerticalAlignment verticalAlignment) {
  if (!text || *text == '\0' || bounds.width <= 0 || bounds.height <= 0 || maxLines <= 0) return;

  const int lineHeight = renderer.getLineHeight(fontId);
  if (lineHeight <= 0) return;

  const int lineLimit = std::min(maxLines, bounds.height / lineHeight);
  if (lineLimit <= 0) return;

  const auto alignedTop = [&](const int textHeight) {
    switch (verticalAlignment) {
      case TextVerticalAlignment::CENTER:
        return bounds.y + (bounds.height - textHeight) / 2;
      case TextVerticalAlignment::BOTTOM:
        return bounds.y + bounds.height - textHeight;
      case TextVerticalAlignment::TOP:
      default:
        return bounds.y;
    }
  };

  // Respect explicit '\n' line breaks before wrapping each paragraph so callers
  // like "No bookmarks saved yet.\nPress B..." never collapse across the newline.
  std::vector<std::string> lines;
  const char* p = text;
  while (true) {
    const char* nl = std::strchr(p, '\n');
    const std::string para = nl ? std::string(p, static_cast<size_t>(nl - p)) : std::string(p);
    if (para.empty()) {
      lines.emplace_back();
    } else if (renderer.getTextWidth(fontId, para.c_str(), style) <= bounds.width) {
      lines.push_back(para);
    } else {
      const int remaining = lineLimit - static_cast<int>(lines.size());
      if (remaining <= 0) break;
      auto wrapped = renderer.wrappedText(fontId, para.c_str(), bounds.width, remaining, style);
      for (auto& w : wrapped) lines.push_back(std::move(w));
    }
    if (!nl || static_cast<int>(lines.size()) >= lineLimit) break;
    p = nl + 1;
  }

  if (static_cast<int>(lines.size()) > lineLimit) {
    lines.resize(static_cast<size_t>(lineLimit));
  }
  int y = alignedTop(static_cast<int>(lines.size()) * lineHeight);
  for (const auto& line : lines) {
    if (!line.empty()) {
      drawCenteredText(renderer, bounds, fontId, y, line.c_str(), black, style);
    }
    y += lineHeight;
  }
}
