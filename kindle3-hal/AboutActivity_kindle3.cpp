#include "AboutActivity.h"

#include <GfxRenderer.h>
#include <HalPowerManager.h>
#include <LibraryBuilder.h>
#include <LibraryIndexFile.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>

#include "CrossPointSettings.h"
#include "Kindle3ReadingStats.h"
#include "KindleDeviceName.h"
#include "MappedInputManager.h"
#include "SdCardFontSystem.h"
#include "components/UITheme.h"
#include "fontIds.h"

namespace {

std::string formatBytesHuman(uint64_t bytes) {
  char buf[32];
  constexpr uint64_t MIB = 1024ull * 1024ull;
  constexpr uint64_t GIB = 1024ull * MIB;
  if (bytes >= GIB) {
    const uint64_t tenths = (bytes * 10 + GIB / 2) / GIB;
    std::snprintf(buf, sizeof(buf), "%u.%u GB", static_cast<unsigned>(tenths / 10),
                  static_cast<unsigned>(tenths % 10));
  } else {
    std::snprintf(buf, sizeof(buf), "%u MB", static_cast<unsigned>((bytes + MIB / 2) / MIB));
  }
  return std::string(buf);
}

std::string readKernelRelease() {
  struct utsname uts {};
  if (uname(&uts) == 0) {
    return std::string(uts.sysname) + " " + uts.release;
  }
  return "Linux (Kindle)";
}

std::string readCpuSummary() {
  int curKhz = 0;
  if (FILE* f = std::fopen("/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq", "r")) {
    if (std::fscanf(f, "%d", &curKhz) != 1) curKhz = 0;
    std::fclose(f);
  }
#if defined(KINDLE_VOYAGE_NATIVE)
  const char* soc = "Freescale i.MX6SL (Cortex-A9)";
  const int fallbackMhz = 1000;
#elif defined(KINDLE_DX_NATIVE)
  const char* soc = "Freescale i.MX31 (ARM1136)";
  const int fallbackMhz = 532;
#else
  const char* soc = "Freescale i.MX35 (ARM1136)";
  const int fallbackMhz = 532;
#endif
  const int mhz = (curKhz >= 100000) ? ((curKhz + 500) / 1000) : fallbackMhz;
  char buf[64];
  std::snprintf(buf, sizeof(buf), "%s @ %d MHz", soc, mhz);
  return std::string(buf);
}

std::string readMemorySummary() {
  uint64_t totalKb = 0;
  uint64_t availKb = 0;
  uint64_t freeKb = 0;
  uint64_t bufKb = 0;
  uint64_t cacheKb = 0;
  std::ifstream in("/proc/meminfo");
  std::string key;
  uint64_t val = 0;
  std::string unit;
  while (in >> key >> val) {
    std::getline(in, unit);
    if (key == "MemTotal:") totalKb = val;
    else if (key == "MemAvailable:") availKb = val;
    else if (key == "MemFree:") freeKb = val;
    else if (key == "Buffers:") bufKb = val;
    else if (key == "Cached:") cacheKb = val;
  }
  if (totalKb == 0) return "N/A";
  const uint64_t freeTotalKb = (availKb > 0) ? availKb : (freeKb + bufKb + cacheKb);
  const uint64_t usedKb = (totalKb > freeTotalKb) ? (totalKb - freeTotalKb) : 0;
  char buf[48];
  std::snprintf(buf, sizeof(buf), "%u MB / %u MB", static_cast<unsigned>((usedKb + 512) / 1024),
                static_cast<unsigned>((totalKb + 512) / 1024));
  return std::string(buf);
}

std::string readStorageSummary() {
  const char* env = std::getenv("CROSSPOINT_SIM_SD");
  const char* root = (env && *env) ? env : "/mnt/us";
  struct statvfs st {};
  if (statvfs(root, &st) != 0 || st.f_blocks == 0) return "N/A";
  const uint64_t total = static_cast<uint64_t>(st.f_blocks) * static_cast<uint64_t>(st.f_frsize);
  const uint64_t avail = static_cast<uint64_t>(st.f_bavail) * static_cast<uint64_t>(st.f_frsize);
  const uint64_t used = (total > avail) ? (total - avail) : 0;
  return formatBytesHuman(used) + " / " + formatBytesHuman(total);
}

std::string readUptimeSummary() {
  double upSec = 0.0;
  if (FILE* f = std::fopen("/proc/uptime", "r")) {
    if (std::fscanf(f, "%lf", &upSec) != 1) upSec = 0.0;
    std::fclose(f);
  }
  const uint32_t secs = static_cast<uint32_t>(std::max(0.0, upSec));
  const uint32_t days = secs / 86400;
  const uint32_t hrs = (secs % 86400) / 3600;
  const uint32_t mins = (secs % 3600) / 60;
  char buf[40];
  if (days > 0) {
    std::snprintf(buf, sizeof(buf), "%ud %uh %um", days, hrs, mins);
  } else if (hrs > 0) {
    std::snprintf(buf, sizeof(buf), "%uh %um", hrs, mins);
  } else {
    std::snprintf(buf, sizeof(buf), "%um", mins);
  }
  return std::string(buf);
}

uint32_t readBookCountFast() {
  library::LibraryIndexFile idx;
  if (!idx.open(library::libraryIndexPath())) return 0;
  const uint32_t cnt = idx.bookCount();
  idx.close();
  return cnt;
}

// Draw a crisp geometric Cinder emblem (open book + rising ember diamond) for the fetch block.
void drawCinderEmblem(const GfxRenderer& renderer, int x, int y, int w, int h) {
  const int cx = x + w / 2;

  // Outer ember flame diamond
  const int flameTop = y + h / 10;
  const int flameMidY = y + (h * 44) / 100;
  const int flameBotY = y + (h * 66) / 100;
  const int flameHalfW = (w * 28) / 100;

  const int outerX[4] = {cx, cx + flameHalfW, cx, cx - flameHalfW};
  const int outerY[4] = {flameTop, flameMidY, flameBotY, flameMidY};
  renderer.fillPolygon(outerX, outerY, 4, true);

  // Inner carved paper spark
  const int inTop = y + (h * 26) / 100;
  const int inMidY = y + (h * 46) / 100;
  const int inBotY = y + (h * 58) / 100;
  const int inHalfW = (w * 12) / 100;
  const int innerX[4] = {cx, cx + inHalfW, cx, cx - inHalfW};
  const int innerY[4] = {inTop, inMidY, inBotY, inMidY};
  renderer.fillPolygon(innerX, innerY, 4, false);

  // Open editorial book base beneath the ember
  const int bookTop = y + (h * 72) / 100;
  const int bookBot = y + (h * 84) / 100;
  const int bookHalfW = (w * 38) / 100;
  renderer.drawLine(cx, bookTop + 4, cx - bookHalfW, bookTop, 2, true);
  renderer.drawLine(cx, bookTop + 4, cx + bookHalfW, bookTop, 2, true);
  renderer.drawLine(cx, bookBot, cx - bookHalfW, bookBot - 4, 2, true);
  renderer.drawLine(cx, bookBot, cx + bookHalfW, bookBot - 4, 2, true);
  renderer.drawLine(cx - bookHalfW, bookTop, cx - bookHalfW, bookBot - 4, 2, true);
  renderer.drawLine(cx + bookHalfW, bookTop, cx + bookHalfW, bookBot - 4, 2, true);
  renderer.drawLine(cx, bookTop + 4, cx, bookBot, 2, true);
}

}  // namespace

AboutActivity::AboutActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : Activity("About", renderer, mappedInput) {}

void AboutActivity::onEnter() {
  Activity::onEnter();
  collectSystemInfo();
  requestUpdate();
}

void AboutActivity::collectSystemInfo() {
  info_.deviceName = kindle3::device_name::get();
  info_.hostSlug = kindle3::device_name::hostnameSlug();

#if defined(KINDLE_VOYAGE_NATIVE)
  info_.modelName = "Amazon Kindle Voyage";
  info_.displayLine = "1072x1448 @ 300 PPI (Carta)";
#elif defined(KINDLE_DX_NATIVE)
  info_.modelName = "Amazon Kindle DX Graphite";
  info_.displayLine = "824x1200 @ 150 PPI (4bpp Pearl)";
#else
  info_.modelName = "Amazon Kindle Keyboard 3";
  info_.displayLine = "600x800 @ 167 PPI (4bpp Pearl)";
#endif

  info_.osLine = "Cinder OS (" CROSSPOINT_VERSION ")";
  info_.kernelLine = readKernelRelease();
  info_.cpuLine = readCpuSummary();
  info_.memoryLine = readMemorySummary();
  info_.storageLine = readStorageSummary();
  info_.uptimeLine = readUptimeSummary();

  char battBuf[32];
  std::snprintf(battBuf, sizeof(battBuf), "%u%%", static_cast<unsigned>(powerManager.getBatteryPercentage()));
  info_.batteryLine = battBuf;

  const char* activeUi = sdFontSystem.activeUiFontName();
  info_.uiFontLine = (activeUi && activeUi[0] != '\0') ? activeUi : "Built-in";

  const uint32_t books = readBookCountFast();
  const auto st = kindle3::reading_stats::getSummary();
  info_.readingLine = std::to_string(books) + " books · " + kindle3::reading_stats::formatCount(st.totalPages) +
                      " pages · " + kindle3::reading_stats::formatDuration(st.totalSeconds);
}

void AboutActivity::loop() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back) ||
      mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    finish();
  }
}

void AboutActivity::render(RenderLock&&) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect content = UITheme::getInstance().getContentArea(renderer);
  const int pageWidth = renderer.getScreenWidth();
  const int pageHeight = renderer.getScreenHeight();
  const bool isLarge = (pageHeight >= 1000);
  const int padX = isLarge ? 36 : 24;
  const int leftX = content.x + padX;
  const int rightX = content.x + content.width - padX;
  const int innerW = rightX - leftX;

  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
  const int ui10LH = renderer.getLineHeight(UI_10_FONT_ID);
  const int ui12LH = renderer.getLineHeight(UI_12_FONT_ID);

  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, "About Cinder", nullptr, true);

  // ---- 1. Top Editorial OS Section ----
  int y = metrics.topPadding + metrics.headerHeight + (isLarge ? 26 : 16);

  renderer.drawText(UI_12_FONT_ID, leftX, y, "Cinder OS", true, EpdFontFamily::BOLD);
  const char* edTag = "KINDLE  EDITION";
  const int tagW = renderer.getTextAdvanceX(SMALL_FONT_ID, edTag, EpdFontFamily::REGULAR, 1);
  renderer.drawText(SMALL_FONT_ID, rightX - tagW, y + std::max(0, (ui12LH - smallLH) / 2), edTag, true,
                    EpdFontFamily::REGULAR, BidiUtils::BidiBaseDir::AUTO, 1);
  y += ui12LH + (isLarge ? 12 : 8);

  const char* blurb =
      "A fast native Linux e-reader operating system for classic Kindles, built on the CrossPoint Reader engine with "
      "Bitter slab-serif typography.";
  const auto blurbLines = renderer.wrappedText(UI_10_FONT_ID, blurb, innerW, 3, EpdFontFamily::REGULAR);
  for (const auto& line : blurbLines) {
    renderer.drawText(UI_10_FONT_ID, leftX, y, line.c_str());
    y += ui10LH + 2;
  }

  y += isLarge ? 18 : 10;
  renderer.drawLine(leftX, y, rightX, y, true);
  y += isLarge ? 14 : 10;

  struct InfoRow {
    const char* key;
    const std::string* val;
  };
  const InfoRow osRows[4] = {
      {"Device Name", &info_.deviceName},
      {"Hardware", &info_.modelName},
      {"UI Typeface", &info_.uiFontLine},
      {"Reading Log", &info_.readingLine},
  };
  const int rowStep = ui10LH + (isLarge ? 14 : 9);
  for (const auto& r : osRows) {
    renderer.drawText(UI_10_FONT_ID, leftX, y, r.key, true, EpdFontFamily::BOLD);
    const int kw = renderer.getTextWidth(UI_10_FONT_ID, r.key, EpdFontFamily::BOLD);
    const int maxValW = std::max(60, innerW - kw - 18);
    const auto vStr = renderer.truncatedText(UI_10_FONT_ID, r.val->c_str(), maxValW, EpdFontFamily::REGULAR);
    const int vw = renderer.getTextWidth(UI_10_FONT_ID, vStr.c_str());
    renderer.drawText(UI_10_FONT_ID, rightX - vw, y, vStr.c_str());
    y += rowStep;
  }

  // ---- 2. Bottom Fetch Panel (neofetch / fastfetch style) ----
  const int fetchMarginBot = isLarge ? 26 : 16;
  const int fetchTop = std::max(y + (isLarge ? 20 : 12),
                                content.y + content.height - fetchMarginBot - (isLarge ? 470 : 334));
  const int fetchH = (content.y + content.height - fetchMarginBot) - fetchTop;

  if (fetchH >= 200) {
    // Crisp editorial terminal box with inverted top bar
    renderer.drawRect(leftX, fetchTop, innerW, fetchH, true);
    const int barH = smallLH + (isLarge ? 16 : 10);
    renderer.fillRect(leftX, fetchTop, innerW, barH, true);
    const char* fetchTitle = "$ cinderfetch";
    renderer.drawText(SMALL_FONT_ID, leftX + (isLarge ? 16 : 12), fetchTop + (barH - smallLH) / 2, fetchTitle, false,
                      EpdFontFamily::BOLD);
    const std::string hostBadge = "kindle@" + info_.hostSlug;
    const int hbW = renderer.getTextWidth(SMALL_FONT_ID, hostBadge.c_str());
    renderer.drawText(SMALL_FONT_ID, rightX - hbW - (isLarge ? 16 : 12), fetchTop + (barH - smallLH) / 2,
                      hostBadge.c_str(), false, EpdFontFamily::REGULAR);

    const int bodyY = fetchTop + barH + (isLarge ? 18 : 12);
    const int bodyH = fetchH - barH - (isLarge ? 28 : 18);

    // Left column: Cinder geometric ember-and-book emblem
    const int artW = isLarge ? 176 : 118;
    const int artX = leftX + (isLarge ? 18 : 10);
    const int artH = std::min(bodyH - smallLH - 10, isLarge ? 210 : 148);
    const int artY = bodyY + std::max(0, (bodyH - artH - smallLH - 10) / 2);
    drawCinderEmblem(renderer, artX, artY, artW, artH);
    const char* cap = "CINDER";
    const int capW = renderer.getTextAdvanceX(SMALL_FONT_ID, cap, EpdFontFamily::BOLD, 2);
    renderer.drawText(SMALL_FONT_ID, artX + (artW - capW) / 2, artY + artH + 6, cap, true, EpdFontFamily::BOLD,
                      BidiUtils::BidiBaseDir::AUTO, 2);

    // Vertical hairline divider between emblem and fetch specs
    const int divX = artX + artW + (isLarge ? 18 : 10);
    renderer.drawLine(divX, bodyY, divX, fetchTop + fetchH - (isLarge ? 18 : 12), true);

    // Right column: live Linux fetch lines
    const int specX = divX + (isLarge ? 20 : 12);
    const int specW = rightX - specX - (isLarge ? 14 : 10);
    int sy = bodyY;

    const std::string headerLine = "kindle@" + info_.hostSlug;
    renderer.drawText(SMALL_FONT_ID, specX, sy, headerLine.c_str(), true, EpdFontFamily::BOLD);
    sy += smallLH + 4;
    renderer.drawLine(specX, sy, specX + std::min(specW, isLarge ? 220 : 150), sy, true);
    sy += isLarge ? 12 : 7;

    struct FetchLine {
      const char* k;
      const std::string* v;
    };
    const FetchLine lines[] = {
        {"OS", &info_.osLine},
        {"Host", &info_.modelName},
        {"Kernel", &info_.kernelLine},
        {"CPU", &info_.cpuLine},
        {"Display", &info_.displayLine},
        {"Memory", &info_.memoryLine},
        {"Storage", &info_.storageLine},
        {"Uptime", &info_.uptimeLine},
        {"Battery", &info_.batteryLine},
    };

    const int swatchH = isLarge ? 18 : 14;
    const int swatchReserve = swatchH + (isLarge ? 22 : 14);
    const int maxSpecBot = fetchTop + fetchH - swatchReserve - (isLarge ? 10 : 6);
    const int keyColW = isLarge ? 86 : 66;
    const int lineStep = smallLH + (isLarge ? 9 : 4);

    for (const auto& fl : lines) {
      if (sy + smallLH > maxSpecBot) break;
      renderer.drawText(SMALL_FONT_ID, specX, sy, fl.k, true, EpdFontFamily::BOLD);
      const int valMaxW = std::max(40, specW - keyColW);
      const auto vStr = renderer.truncatedText(SMALL_FONT_ID, fl.v->c_str(), valMaxW, EpdFontFamily::REGULAR);
      renderer.drawText(SMALL_FONT_ID, specX + keyColW, sy, vStr.c_str());
      sy += lineStep;
    }

    // 4-shade Pearl E-Ink grayscale palette bar (E-Ink equivalent of neofetch color blocks)
    const int swY = fetchTop + fetchH - swatchH - (isLarge ? 16 : 12);
    const int swW = isLarge ? 38 : 28;
    const int swGap = isLarge ? 8 : 6;
    renderer.fillRect(specX, swY, swW, swatchH, true);  // Black
    renderer.fillRectDither(specX + (swW + swGap) * 1, swY, swW, swatchH, Color::DarkGray);
    renderer.drawRect(specX + (swW + swGap) * 1, swY, swW, swatchH, true);
    renderer.fillRectDither(specX + (swW + swGap) * 2, swY, swW, swatchH, Color::LightGray);
    renderer.drawRect(specX + (swW + swGap) * 2, swY, swW, swatchH, true);
    renderer.fillRect(specX + (swW + swGap) * 3, swY, swW, swatchH, false);
    renderer.drawRect(specX + (swW + swGap) * 3, swY, swW, swatchH, true);  // Paper White

    const char* palLbl = "4-LEVEL PEARL";
    renderer.drawText(SMALL_FONT_ID, specX + (swW + swGap) * 4 + (isLarge ? 10 : 6),
                      swY + std::max(0, (swatchH - smallLH) / 2), palLbl);
  }

  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
