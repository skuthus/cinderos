#include "components/UITheme.h"

#include <Bitmap.h>
#include <BoardConfig.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalGPIO.h>
#include <HalMemory.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cstdio>
#include <memory>

#include "MappedInputManager.h"
#include "RecentBooksStore.h"
#include "VoyageScale.h"
#include "components/CoverGridHomeUi.h"
#include "components/HeaderBackTapTarget.h"
#include "components/icons/blocks.h"
#include "components/icons/book.h"
#include "components/icons/folder.h"
#include "components/icons/library.h"
#include "components/icons/settings2.h"
#include "components/icons/transfer.h"
#include "components/themes/BaseTheme.h"
#include "components/themes/lyra/Lyra3CoversTheme.h"
#include "components/themes/lyra/LyraTheme.h"
#include "components/themes/roundedraff/RoundedRaffTheme.h"
#include "fontIds.h"

namespace {

const uint8_t* voyageMenuIconFor(UIIcon icon) {
  switch (icon) {
    case UIIcon::Folder:
      return FolderIcon;
    case UIIcon::Book:
      return BookIcon;
    case UIIcon::Library:
      return LibraryIcon;
    case UIIcon::Settings:
      return Settings2Icon;
    case UIIcon::Transfer:
      return TransferIcon;
    case UIIcon::Plugins:
      return BlocksIcon;
    default:
      return nullptr;
  }
}

// Draw a 1bpp square CrossPoint UI icon scaled 2x (e.g. 32x32 -> 64x64) for crisp 300-PPI visibility.
void drawIcon2x(const GfxRenderer& renderer, const uint8_t bitmap[], int x, int y, int srcSize) {
  const int rowBytes = (srcSize + 7) / 8;
  for (int row = 0; row < srcSize; ++row) {
    for (int col = 0; col < srcSize; ++col) {
      const uint8_t byte = bitmap[row * rowBytes + (col >> 3)];
      const bool ink = ((byte >> (7 - (col & 7))) & 1) == 0;
      if (ink) {
        const int dx = x + (srcSize - 1 - row) * 2;
        const int dy = y + col * 2;
        renderer.drawPixel(dx, dy, true);
        renderer.drawPixel(dx + 1, dy, true);
        renderer.drawPixel(dx, dy + 1, true);
        renderer.drawPixel(dx + 1, dy + 1, true);
      }
    }
  }
}

// Expand HeaderBackTapTarget on 300-PPI Voyage so tapping anywhere on the
// back arrow OR the header title ("<- Settings", "<- Display", etc.) reliably triggers Back.
void expandVoyageHeaderBackTarget(const GfxRenderer& renderer, Rect rect, const char* title, bool backButton) {
  if (!backButton || title == nullptr || !gpio.hasTouch()) return;
  const int titleW = renderer.getTextWidth(UI_12_FONT_ID, title, EpdFontFamily::BOLD);
  const int minW = kindle_voyage::scale::px(140);
  const int desiredW = std::max(minW, kindle_voyage::scale::px(64) + titleW + kindle_voyage::scale::px(24));
  const int maxW = std::max(minW, rect.width / 2);
  const int hitW = std::min(desiredW, maxW);
  HeaderBackTapTarget::set(rect.x, rect.y, hitW, rect.height);
}

// Scaled Lyra theme for Kindle Voyage 1072x1448 @ 300 PPI:
// Uses live UITheme::getInstance().getMetrics() so visuals and HomeActivity touch hit-testing
// match pixel-for-pixel at full 2.1x scale (instead of upstream LyraTheme's compile-time constants).
class VoyageLyraTheme final : public LyraTheme {
 public:
  void drawHeader(const GfxRenderer& renderer, Rect rect, const char* title, const char* subtitle = nullptr,
                  bool backButton = true) const override {
    LyraTheme::drawHeader(renderer, rect, title, subtitle, backButton);
    expandVoyageHeaderBackTarget(renderer, rect, title, backButton);
  }

  int getMenuRowHeight(const GfxRenderer&) const override {
    return UITheme::getInstance().getMetrics().menuRowHeight;
  }

  void drawButtonMenu(GfxRenderer& renderer, Rect rect, int buttonCount, int selectedIndex,
                      const std::function<std::string(int index)>& buttonLabel,
                      const std::function<UIIcon(int index)>& rowIcon) const override {
    const auto& metrics = UITheme::getInstance().getMetrics();
    const int sidePad = metrics.contentSidePadding;
    const int rowH = metrics.menuRowHeight;
    const int rowGap = metrics.menuSpacing;
    const int radius = std::max(8, metrics.controlRadius);
    constexpr int kSrcIcon = 32;
    constexpr int kScaledIcon = kSrcIcon * 2;  // 64x64 crisp icon at 300 PPI

    for (int i = 0; i < buttonCount; ++i) {
      const int tileWidth = rect.width - sidePad * 2;
      const Rect tileRect{rect.x + sidePad, rect.y + i * (rowH + rowGap), tileWidth, rowH};
      const bool selected = (selectedIndex == i);

      if (selected) {
        renderer.fillRoundedRect(tileRect.x, tileRect.y, tileRect.width, tileRect.height, radius, Color::LightGray);
      }

      std::string labelStr = buttonLabel(i);
      const char* label = labelStr.c_str();
      int textX = tileRect.x + kindle_voyage::scale::px(16);
      const int lineHeight = renderer.getLineHeight(UI_12_FONT_ID);
      const int textY = tileRect.y + (rowH - lineHeight) / 2;

      if (rowIcon != nullptr) {
        if (const uint8_t* iconBitmap = voyageMenuIconFor(rowIcon(i))) {
          const int iconY = tileRect.y + (rowH - kScaledIcon) / 2;
          drawIcon2x(renderer, iconBitmap, textX, iconY, kSrcIcon);
          textX += kScaledIcon + kindle_voyage::scale::px(12);
        }
      }

      renderer.drawText(UI_12_FONT_ID, textX, textY, label, true);
    }
  }

  void drawRecentBookCover(GfxRenderer& renderer, Rect rect, const std::vector<RecentBook>& recentBooks,
                           const int selectorIndex, bool& coverRendered, bool& coverBufferStored,
                           bool& bufferRestored, std::function<bool()> storeCoverBuffer,
                           int progress) const override {
    (void)bufferRestored;
    const auto& metrics = UITheme::getInstance().getMetrics();
    const int sidePad = metrics.contentSidePadding;
    const int hPad = kindle_voyage::scale::px(8);
    const int vSpace = metrics.verticalSpacing;
    const int coverH = metrics.homeCoverHeight;
    const int radius = std::max(8, metrics.controlRadius);
    const int tileWidth = rect.width - 2 * sidePad;
    const int tileHeight = rect.height;
    const int tileY = rect.y;

    if (recentBooks.empty()) {
      const int pad = kindle_voyage::scale::px(48);
      renderer.drawText(UI_12_FONT_ID, rect.x + pad,
                        rect.y + rect.height / 2 - renderer.getLineHeight(UI_12_FONT_ID) - 4,
                        tr(STR_NO_OPEN_BOOK), true, EpdFontFamily::BOLD);
      renderer.drawText(UI_10_FONT_ID, rect.x + pad, rect.y + rect.height / 2 + 4, tr(STR_START_READING), true);
      return;
    }

    int coverWidth = static_cast<int>(coverH * 0.6f);
    const RecentBook& book = recentBooks[0];
    const int tileX = rect.x + sidePad;

    if (!coverRendered) {
      bool hasCover = !book.coverBmpPath.empty();
      if (hasCover) {
        const std::string coverBmpPath = UITheme::getCoverThumbPath(book.coverBmpPath, coverH);
        HalFile file;
        if (Storage.openFileForRead("HOME", coverBmpPath, file)) {
          Bitmap bitmap(file);
          if (bitmap.parseHeaders() == BmpReaderError::Ok) {
            coverWidth = bitmap.getWidth();
            drawCoverThumbFill(renderer, bitmap, Rect{tileX + hPad, tileY + hPad, coverWidth, coverH});
          } else {
            hasCover = false;
          }
          file.close();
        } else {
          hasCover = false;
        }
      }
      renderer.drawRect(tileX + hPad, tileY + hPad, coverWidth, coverH, true);
      if (!hasCover) {
        drawCoverPlaceholder(renderer, Rect{tileX + hPad, tileY + hPad, coverWidth, coverH});
      }
      coverBufferStored = storeCoverBuffer();
      coverRendered = coverBufferStored;
    } else if (!book.coverBmpPath.empty()) {
      const std::string coverBmpPath = UITheme::getCoverThumbPath(book.coverBmpPath, coverH);
      HalFile file;
      if (Storage.openFileForRead("HOME", coverBmpPath, file)) {
        Bitmap bitmap(file);
        if (bitmap.parseHeaders() == BmpReaderError::Ok) {
          coverWidth = bitmap.getWidth();
        }
        file.close();
      }
    }

    const bool bookSelected = (selectorIndex == 0);
    const int textWidth = std::max(40, tileWidth - 2 * hPad - vSpace - coverWidth);

    if (bookSelected) {
      renderer.fillRoundedRect(tileX, tileY, tileWidth, hPad, radius, true, true, false, false, Color::LightGray);
      renderer.fillRectDither(tileX, tileY + hPad, hPad, coverH, Color::LightGray);
      renderer.fillRectDither(tileX + hPad + coverWidth, tileY + hPad, tileWidth - hPad - coverWidth, coverH,
                              Color::LightGray);
      renderer.fillRoundedRect(tileX, tileY + coverH + hPad, tileWidth, hPad, radius, false, false, true, true,
                               Color::LightGray);
    }

    auto titleLines = renderer.wrappedText(UI_12_FONT_ID, book.title.c_str(), textWidth, 3, EpdFontFamily::BOLD);
    auto author = renderer.truncatedText(UI_10_FONT_ID, book.author.c_str(), textWidth);
    const int titleLineHeight = renderer.getLineHeight(UI_12_FONT_ID);
    const int smallLineHeight = renderer.getLineHeight(UI_10_FONT_ID);
    const int titleBlockHeight = titleLineHeight * static_cast<int>(titleLines.size());
    const int authorHeight = book.author.empty() ? 0 : smallLineHeight * 3 / 2;
    const int progressGap = kindle_voyage::scale::px(12);
    const int barGap = kindle_voyage::scale::px(2);
    const int barHeight = kindle_voyage::scale::px(4);
    const bool showProgress =
        progress >= 0 && textWidth >= renderer.getTextWidth(UI_10_FONT_ID, "100%", EpdFontFamily::BOLD);
    const int progressHeight = showProgress ? progressGap + smallLineHeight + barGap + barHeight : 0;
    const int totalBlockHeight = titleBlockHeight + authorHeight + progressHeight;
    int titleY = tileY + tileHeight / 2 - totalBlockHeight / 2;
    const int textX = tileX + hPad + coverWidth + vSpace;

    for (const auto& line : titleLines) {
      renderer.drawText(UI_12_FONT_ID, textX, titleY, line.c_str(), true, EpdFontFamily::BOLD);
      titleY += titleLineHeight;
    }
    if (!book.author.empty()) {
      titleY += smallLineHeight / 2;
      renderer.drawText(UI_10_FONT_ID, textX, titleY, author.c_str(), true);
      titleY += smallLineHeight;
    }
    if (showProgress) {
      const int progressY = titleY + progressGap;
      char label[12];
      std::snprintf(label, sizeof(label), "%d%%", progress);
      renderer.drawText(UI_10_FONT_ID, textX, progressY, label, true, EpdFontFamily::BOLD);
      const int barY = progressY + smallLineHeight + barGap;
      renderer.drawRect(textX, barY, textWidth, barHeight);
      renderer.fillRect(textX + 1, barY + 1, textWidth - 2, barHeight - 2, false);
      renderer.fillRect(textX + 1, barY + 1, (textWidth - 2) * progress / 100, barHeight - 2);
    }
  }
};

class VoyageBaseTheme final : public BaseTheme {
 public:
  void drawHeader(const GfxRenderer& renderer, Rect rect, const char* title, const char* subtitle = nullptr,
                  bool backButton = true) const override {
    BaseTheme::drawHeader(renderer, rect, title, subtitle, backButton);
    expandVoyageHeaderBackTarget(renderer, rect, title, backButton);
  }

  int getMenuRowHeight(const GfxRenderer&) const override {
    return UITheme::getInstance().getMetrics().menuRowHeight;
  }

  void drawButtonMenu(GfxRenderer& renderer, Rect rect, int buttonCount, int selectedIndex,
                      const std::function<std::string(int index)>& buttonLabel,
                      const std::function<UIIcon(int index)>&) const override {
    const auto& metrics = UITheme::getInstance().getMetrics();
    const int sidePad = metrics.contentSidePadding;
    const int rowH = metrics.menuRowHeight;
    const int rowGap = metrics.menuSpacing;
    for (int i = 0; i < buttonCount; ++i) {
      const int tileY = rect.y + i * (rowH + rowGap);
      if (selectedIndex == i) {
        renderer.fillRect(rect.x + sidePad, tileY, rect.width - sidePad * 2, rowH);
      } else {
        renderer.drawRect(rect.x + sidePad, tileY, rect.width - sidePad * 2, rowH);
      }
      std::string labelStr = buttonLabel(i);
      const char* label = labelStr.c_str();
      const int textWidth = renderer.getTextWidth(UI_10_FONT_ID, label);
      const int textX = rect.x + (rect.width - textWidth) / 2;
      const int lineHeight = renderer.getLineHeight(UI_10_FONT_ID);
      const int textY = tileY + (rowH - lineHeight) / 2;
      renderer.drawText(UI_10_FONT_ID, textX, textY, label, selectedIndex != i);
    }
  }
};

class VoyageRoundedRaffTheme final : public RoundedRaffTheme {
 public:
  void drawHeader(const GfxRenderer& renderer, Rect rect, const char* title, const char* subtitle = nullptr,
                  bool backButton = true) const override {
    RoundedRaffTheme::drawHeader(renderer, rect, title, subtitle, backButton);
    expandVoyageHeaderBackTarget(renderer, rect, title, backButton);
  }
};

class VoyageLyra3CoversTheme final : public Lyra3CoversTheme {
 public:
  void drawHeader(const GfxRenderer& renderer, Rect rect, const char* title, const char* subtitle = nullptr,
                  bool backButton = true) const override {
    Lyra3CoversTheme::drawHeader(renderer, rect, title, subtitle, backButton);
    expandVoyageHeaderBackTarget(renderer, rect, title, backButton);
  }
};

// Scale pixel-valued ThemeMetrics for Kindle Voyage's 1072x1448 (300 PPI) screen.
// Wrapped themes (Lyra, CoverGrid, Classic) also scale home menu & cover metrics so
// both drawing and HomeActivity touch hit-testing enlarge together cleanly.
ThemeMetrics scaleMetricsForVoyage(ThemeMetrics m, bool scaleWrappedHomeMetrics) {
  using kindle_voyage::scale::px;
  m.batteryWidth = px(m.batteryWidth);
  m.batteryHeight = px(m.batteryHeight);
  m.topPadding = px(m.topPadding);
  m.batteryBarHeight = px(m.batteryBarHeight);
  m.headerHeight = px(m.headerHeight);
  m.verticalSpacing = px(m.verticalSpacing);
  m.previewPadding = px(m.previewPadding);
  m.listRowHeight = px(m.listRowHeight);
  m.listWithSubtitleRowHeight = px(m.listWithSubtitleRowHeight);
  m.listRowGap = px(m.listRowGap);
  m.listRowRadius = px(m.listRowRadius);
  m.listInset = px(m.listInset);
  m.listSidePadding = px(m.listSidePadding);
  m.listScrollWidth = px(m.listScrollWidth);
  m.headerSidePadding = px(m.headerSidePadding);
  m.headerUnderlineSize = px(m.headerUnderlineSize);
  m.tabSpacing = px(m.tabSpacing);
  m.tabBarHeight = px(m.tabBarHeight);
  m.coverGridTabBarHeight = px(m.coverGridTabBarHeight);
  m.homeTopPadding = px(m.homeTopPadding);
  m.homeMenuTopOffset = px(m.homeMenuTopOffset);
  if (scaleWrappedHomeMetrics) {
    m.contentSidePadding = px(m.contentSidePadding);
    m.menuRowHeight = px(m.menuRowHeight);
    m.menuSpacing = px(m.menuSpacing);
    m.homeCoverHeight = px(m.homeCoverHeight);
    m.homeCoverTileHeight = px(m.homeCoverTileHeight);
  }
  m.buttonHintsHeight = px(m.buttonHintsHeight);
  m.sideButtonHintsWidth = px(m.sideButtonHintsWidth);
  m.progressBarHeight = px(m.progressBarHeight);
  m.progressBarMarginTop = px(m.progressBarMarginTop);
  m.statusBarHorizontalMargin = px(m.statusBarHorizontalMargin);
  m.statusBarVerticalMargin = px(m.statusBarVerticalMargin);
  m.keyboardKeyHeight = px(m.keyboardKeyHeight);
  m.keyboardKeySpacing = px(m.keyboardKeySpacing);
  m.keyboardVerticalOffset = px(m.keyboardVerticalOffset);
  m.popupMarginX = px(m.popupMarginX);
  m.popupMarginY = px(m.popupMarginY);
  m.popupFrameThickness = px(m.popupFrameThickness);
  m.popupCornerRadius = px(m.popupCornerRadius);
  m.popupTextBaselineOffsetY = px(m.popupTextBaselineOffsetY);
  m.popupProgressBarHeight = px(m.popupProgressBarHeight);
  m.optionPopupItemSpacing = px(m.optionPopupItemSpacing);
  m.optionPopupInnerPadding = px(m.optionPopupInnerPadding);
  m.optionPopupSelectionVPadding = px(m.optionPopupSelectionVPadding);
  m.optionPopupDialogSideMargin = px(m.optionPopupDialogSideMargin);
  m.textFieldHorizontalPadding = px(m.textFieldHorizontalPadding);
  m.textFieldNormalThickness = px(m.textFieldNormalThickness);
  m.textFieldCursorThickness = px(m.textFieldCursorThickness);
  m.controlRadius = px(m.controlRadius);
  m.sheetRadius = px(m.sheetRadius);
  m.capsuleRadius = px(m.capsuleRadius);
  return m;
}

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
      LOG_DBG("UI", "Using Classic theme (Voyage 300-PPI)");
      currentTheme = std::make_unique<VoyageBaseTheme>();
      currentMetrics = &BaseMetrics::values;
      break;
    case CrossPointSettings::UI_THEME::COVER_GRID:
    case CrossPointSettings::UI_THEME::LYRA: {
      auto theme = makeUniqueNoThrow<VoyageLyraTheme>();
      if (!theme) {
        LOG_ERR("UI", "OOM: Lyra theme");
        return;
      }
      currentTheme = std::move(theme);
      currentMetrics = &LyraMetrics::values;
      LOG_DBG("UI", "Using Lyra theme (Voyage 300-PPI)");
      break;
    }
    case CrossPointSettings::UI_THEME::ROUNDEDRAFF:
      LOG_DBG("UI", "Using RoundedRaff theme (Voyage 300-PPI)");
      currentTheme = std::make_unique<VoyageRoundedRaffTheme>();
      currentMetrics = &RoundedRaffMetrics::values;
      break;
    case CrossPointSettings::UI_THEME::LYRA_3_COVERS:
      LOG_DBG("UI", "Using Lyra 3 Covers theme (Voyage 300-PPI)");
      currentTheme = std::make_unique<VoyageLyra3CoversTheme>();
      currentMetrics = &Lyra3CoversMetrics::values;
      break;
  }
  metricsValid = false;
}

const ThemeMetrics& UITheme::getMetrics() const {
  const bool touch = gpio.hasTouch();
  if (!metricsValid || touch != metricsForTouch) {
    const bool wrappedHome = (currentMetrics == &LyraMetrics::values || currentMetrics == &BaseMetrics::values);
    adjustedMetrics = scaleMetricsForVoyage(*currentMetrics, wrappedHome);
    if (touch) {
      adjustedMetrics.buttonHintsHeight = 0;
    }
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
  if (FsHelpers::hasEpubExtension(filename) || FsHelpers::hasXtcExtension(filename) ||
      FsHelpers::checkFileExtension(filename, ".kfx") || FsHelpers::checkFileExtension(filename, ".azw3") ||
      FsHelpers::checkFileExtension(filename, ".azw") || FsHelpers::checkFileExtension(filename, ".mobi") ||
      FsHelpers::checkFileExtension(filename, ".prc")) {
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

  if (renderer.getTextWidth(fontId, text, style) <= bounds.width) {
    drawCenteredText(renderer, bounds, fontId, alignedTop(lineHeight), text, black, style);
    return;
  }

  const auto lines = renderer.wrappedText(fontId, text, bounds.width, lineLimit, style);
  int y = alignedTop(static_cast<int>(lines.size()) * lineHeight);
  for (const auto& line : lines) {
    drawCenteredText(renderer, bounds, fontId, y, line.c_str(), black, style);
    y += lineHeight;
  }
}
