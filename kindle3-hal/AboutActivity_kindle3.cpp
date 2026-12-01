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
#include <vector>

#include "CrossPointSettings.h"
#include "Kindle3ReadingStats.h"
#include "KindleDeviceName.h"
#include "MappedInputManager.h"
#include "SdCardFontSystem.h"
#include "components/UITheme.h"
#include "fontIds.h"

namespace {

constexpr const char* kCinderOsVersion = "v0.1.0";

struct LicenseEntry {
  const char* name;
  const char* license;
  const char* desc;
};

constexpr LicenseEntry kLicenses[] = {
    {"CrossPoint Reader", "MIT License",
     "Core EPUB/XTC reading engine, activity framework, and e-reader UI foundation."},
    {"FreeInk SDK", "MIT License",
     "E-ink typography pipeline, tone mapping, progressive image decoding, and UI primitives."},
    {"FreeType", "FTL / GPLv2",
     "TrueType and OpenType font rasterization, hinting, and anti-aliased glyph rendering."},
    {"Bitter Typeface", "SIL OFL 1.1",
     "Editorial slab-serif UI typeface designed by Sol Matas (Huerta Tipografica)."},
    {"ArduinoJson", "MIT License",
     "Compact JSON parser and serializer used for reading stats, bookmarks, notes, and state."},
    {"Expat XML Parser", "MIT License",
     "Streaming XML and XHTML parser powering EPUB spine, metadata, and chapter parsing."},
    {"miniz & uzlib", "MIT / Zlib License",
     "ZIP container reader and deflate decompression for EPUB archives and compressed assets."},
    {"AnimatedGIF", "Apache 2.0",
     "Lightweight GIF image decoder for embedded book illustrations."},
    {"musl libc & Zig Toolchain", "MIT License",
     "Static ARM Linux C library and cross-compilation toolchain for classic Kindles."},
    {"Linux & MobileRead / KUAL", "GPLv2 / MIT",
     "Linux kernel and the MobileRead community tooling that keep classic Kindles open."},
};

constexpr int kLicenseCount = static_cast<int>(sizeof(kLicenses) / sizeof(kLicenses[0]));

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

// Draw a crisp geometric Cinder emblem (open book + rising ember diamond).
void drawCinderEmblem(const GfxRenderer& renderer, int x, int y, int w, int h) {
  const int cx = x + w / 2;

  const int flameTop = y + h / 10;
  const int flameMidY = y + (h * 44) / 100;
  const int flameBotY = y + (h * 66) / 100;
  const int flameHalfW = (w * 28) / 100;

  const int outerX[4] = {cx, cx + flameHalfW, cx, cx - flameHalfW};
  const int outerY[4] = {flameTop, flameMidY, flameBotY, flameMidY};
  renderer.fillPolygon(outerX, outerY, 4, true);

  const int inTop = y + (h * 26) / 100;
  const int inMidY = y + (h * 46) / 100;
  const int inBotY = y + (h * 58) / 100;
  const int inHalfW = (w * 12) / 100;
  const int innerX[4] = {cx, cx + inHalfW, cx, cx - inHalfW};
  const int innerY[4] = {inTop, inMidY, inBotY, inMidY};
  renderer.fillPolygon(innerX, innerY, 4, false);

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

int licensesPerPage(int pageHeight) { return (pageHeight >= 1000) ? 10 : 8; }

}  // namespace

AboutActivity::AboutActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : Activity("About", renderer, mappedInput) {}

void AboutActivity::onEnter() {
  Activity::onEnter();
  showingLicenses_ = false;
  licensePage_ = 0;
  collectSystemInfo();
  requestUpdate();
}

void AboutActivity::collectSystemInfo() {
  info_.deviceName = kindle3::device_name::get();

#if defined(KINDLE_VOYAGE_NATIVE)
  info_.modelName = "Amazon Kindle Voyage";
  info_.displayLine = "1072x1448 · 300 PPI";
#elif defined(KINDLE_DX_NATIVE)
  info_.modelName = "Amazon Kindle DX Graphite";
  info_.displayLine = "824x1200 · 150 PPI";
#else
  info_.modelName = "Amazon Kindle Keyboard 3";
  info_.displayLine = "600x800 · 167 PPI";
#endif

  info_.osLine = std::string("CinderOS ") + kCinderOsVersion;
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

int AboutActivity::licensePageCount(int pageHeight) const {
  const int perPage = licensesPerPage(pageHeight);
  return std::max(1, (kLicenseCount + perPage - 1) / perPage);
}

void AboutActivity::loop() {
  if (showingLicenses_) {
    const int pages = licensePageCount(renderer.getScreenHeight());
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      showingLicenses_ = false;
      requestUpdate();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Down) ||
        mappedInput.wasReleased(MappedInputManager::Button::Right) ||
        mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      if (licensePage_ + 1 < pages) {
        licensePage_++;
        requestUpdate();
      }
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Up) ||
        mappedInput.wasReleased(MappedInputManager::Button::Left)) {
      if (licensePage_ > 0) {
        licensePage_--;
        requestUpdate();
      }
      return;
    }
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    finish();
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    showingLicenses_ = true;
    licensePage_ = 0;
    requestUpdate();
  }
}

void AboutActivity::render(RenderLock&&) {
  const Rect content = UITheme::getInstance().getContentArea(renderer);
  const int pageWidth = renderer.getScreenWidth();
  const int pageHeight = renderer.getScreenHeight();

  renderer.clearScreen();
  if (showingLicenses_) {
    renderLicenses(content, pageWidth, pageHeight);
  } else {
    renderAbout(content, pageWidth, pageHeight);
  }
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

void AboutActivity::renderAbout(const Rect& content, int pageWidth, int pageHeight) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const bool isLarge = (pageHeight >= 1000);
  const int padX = isLarge ? 36 : 24;
  const int leftX = content.x + padX;
  const int rightX = content.x + content.width - padX;
  const int innerW = rightX - leftX;

  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
  const int ui10LH = renderer.getLineHeight(UI_10_FONT_ID);
  const int ui12LH = renderer.getLineHeight(UI_12_FONT_ID);

  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, "About CinderOS", nullptr,
                 true);

  // ---- 1. Top Editorial OS Section ----
  int y = metrics.topPadding + metrics.headerHeight + (isLarge ? 24 : 14);

  renderer.drawText(UI_12_FONT_ID, leftX, y, "CinderOS", true, EpdFontFamily::BOLD);
  const int verW = renderer.getTextWidth(UI_10_FONT_ID, kCinderOsVersion, EpdFontFamily::BOLD);
  renderer.drawText(UI_10_FONT_ID, rightX - verW, y + std::max(0, (ui12LH - ui10LH) / 2), kCinderOsVersion, true,
                    EpdFontFamily::BOLD);
  y += ui12LH + (isLarge ? 12 : 8);

  const char* blurb = "A fast native Linux e-reader operating system, built for Kindle.";
  const auto blurbLines = renderer.wrappedText(UI_10_FONT_ID, blurb, innerW, 3, EpdFontFamily::REGULAR);
  for (const auto& line : blurbLines) {
    renderer.drawText(UI_10_FONT_ID, leftX, y, line.c_str());
    y += ui10LH + 2;
  }

  y += isLarge ? 16 : 10;
  renderer.drawLine(leftX, y, rightX, y, true);
  y += isLarge ? 14 : 9;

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
  const int rowStep = ui10LH + (isLarge ? 13 : 8);
  for (const auto& r : osRows) {
    renderer.drawText(UI_10_FONT_ID, leftX, y, r.key, true, EpdFontFamily::BOLD);
    const int kw = renderer.getTextWidth(UI_10_FONT_ID, r.key, EpdFontFamily::BOLD);
    const int maxValW = std::max(60, innerW - kw - 20);
    const auto vStr = renderer.truncatedText(UI_10_FONT_ID, r.val->c_str(), maxValW, EpdFontFamily::REGULAR);
    const int vw = renderer.getTextWidth(UI_10_FONT_ID, vStr.c_str());
    renderer.drawText(UI_10_FONT_ID, rightX - vw, y, vStr.c_str());
    y += rowStep;
  }

  // ---- 2. Bottom Interactive Row: Acknowledgements & Licenses ----
  const int marginBot = isLarge ? 24 : 14;
  const int licRowH = ui10LH + (isLarge ? 28 : 20);
  const int licRowY = content.y + content.height - marginBot - licRowH;

  renderer.drawRect(leftX, licRowY, innerW, licRowH, true);
  renderer.fillRect(leftX, licRowY, isLarge ? 6 : 5, licRowH, true);
  const int licTextY = licRowY + std::max(0, (licRowH - ui10LH) / 2);
  renderer.drawText(UI_10_FONT_ID, leftX + (isLarge ? 20 : 14), licTextY, "Acknowledgements & Licenses", true,
                    EpdFontFamily::BOLD);
  const char* openLbl = "Open  >";
  const int openW = renderer.getTextWidth(SMALL_FONT_ID, openLbl, EpdFontFamily::REGULAR);
  renderer.drawText(SMALL_FONT_ID, rightX - openW - (isLarge ? 18 : 12),
                    licRowY + std::max(0, (licRowH - smallLH) / 2), openLbl);

  // ---- 3. Clean Editorial System Information Section ----
  const int sysTop = y + (isLarge ? 14 : 8);
  const int sysBot = licRowY - (isLarge ? 20 : 12);
  const int sysH = sysBot - sysTop;

  if (sysH >= 150) {
    renderer.drawLine(leftX, sysTop, rightX, sysTop, true);
    const int kickY = sysTop + (isLarge ? 14 : 9);
    renderer.drawText(SMALL_FONT_ID, leftX, kickY, "SYSTEM  INFORMATION", true, EpdFontFamily::REGULAR,
                      BidiUtils::BidiBaseDir::AUTO, 1);

    const int bodyY = kickY + smallLH + (isLarge ? 16 : 10);
    const int bodyH = sysBot - bodyY;

    // Right: clean generously-spaced spec table (compute its height first so emblem + divider align cleanly)
    const int artW = isLarge ? 156 : 106;
    const int artX = leftX + (isLarge ? 8 : 2);
    const int divX = artX + artW + (isLarge ? 18 : 10);
    const int specX = divX + (isLarge ? 22 : 14);
    const int specW = rightX - specX;

    struct SpecLine {
      const char* k;
      const std::string* v;
    };
    const SpecLine specs[] = {
        {"OS", &info_.osLine},           {"Host", &info_.modelName},     {"Kernel", &info_.kernelLine},
        {"CPU", &info_.cpuLine},         {"Display", &info_.displayLine}, {"Memory", &info_.memoryLine},
        {"Storage", &info_.storageLine}, {"Uptime", &info_.uptimeLine},  {"Battery", &info_.batteryLine},
    };

    // Measure widest key label and add generous spacing so keys never crowd values.
    int maxKeyW = 0;
    for (const auto& sp : specs) {
      maxKeyW = std::max(maxKeyW, renderer.getTextWidth(SMALL_FONT_ID, sp.k, EpdFontFamily::BOLD));
    }
    const int keyColW = maxKeyW + (isLarge ? 30 : 22);
    const int valMaxW = std::max(40, specW - keyColW);

    const int count = static_cast<int>(sizeof(specs) / sizeof(specs[0]));
    const int naturalStep = smallLH + (isLarge ? 12 : 7);
    const int fittedStep = (count > 0 && bodyH > smallLH) ? std::min(naturalStep, bodyH / count) : naturalStep;
    const int lineStep = std::max(smallLH + 2, fittedStep);

    int sy = bodyY;
    int drawnCount = 0;
    for (const auto& sp : specs) {
      if (sy + smallLH > sysBot) break;
      renderer.drawText(SMALL_FONT_ID, specX, sy, sp.k, true, EpdFontFamily::BOLD);
      const auto vStr = renderer.truncatedText(SMALL_FONT_ID, sp.v->c_str(), valMaxW, EpdFontFamily::REGULAR);
      renderer.drawText(SMALL_FONT_ID, specX + keyColW, sy, vStr.c_str());
      sy += lineStep;
      ++drawnCount;
    }

    const int specsBlockH = (drawnCount > 0) ? ((drawnCount - 1) * lineStep + smallLH) : bodyH;
    const int artH = std::min(specsBlockH, isLarge ? 188 : 132);
    const int artY = bodyY + std::max(0, (specsBlockH - artH) / 2);
    drawCinderEmblem(renderer, artX, artY, artW, artH);
    renderer.drawLine(divX, bodyY, divX, bodyY + specsBlockH, true);
  }
}

void AboutActivity::renderLicenses(const Rect& content, int pageWidth, int pageHeight) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const bool isLarge = (pageHeight >= 1000);
  const int padX = isLarge ? 36 : 24;
  const int leftX = content.x + padX;
  const int rightX = content.x + content.width - padX;
  const int innerW = rightX - leftX;

  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
  const int ui10LH = renderer.getLineHeight(UI_10_FONT_ID);

  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, "Acknowledgements & Licenses",
                 nullptr, true);

  const int perPage = licensesPerPage(pageHeight);
  const int totalPages = licensePageCount(pageHeight);
  licensePage_ = std::clamp(licensePage_, 0, totalPages - 1);

  const int startIdx = licensePage_ * perPage;
  const int endIdx = std::min(kLicenseCount, startIdx + perPage);

  int y = metrics.topPadding + metrics.headerHeight + (isLarge ? 14 : 8);
  const int footH = smallLH + (isLarge ? 22 : 14);
  const int footTop = content.y + content.height - footH - (isLarge ? 8 : 4);

  if (licensePage_ == 0) {
    const char* intro = "CinderOS builds on the following open-source projects and community work:";
    const auto introStr = renderer.truncatedText(SMALL_FONT_ID, intro, innerW, EpdFontFamily::ITALIC);
    renderer.drawText(SMALL_FONT_ID, leftX, y, introStr.c_str(), true, EpdFontFamily::ITALIC);
    y += smallLH + (isLarge ? 8 : 5);
    renderer.drawLine(leftX, y, rightX, y, true);
    y += isLarge ? 10 : 6;
  }

  const int titleFontId = isLarge ? UI_10_FONT_ID : SMALL_FONT_ID;
  const int titleLH = isLarge ? ui10LH : smallLH;

  for (int i = startIdx; i < endIdx; ++i) {
    const auto& entry = kLicenses[i];
    if (y + titleLH + smallLH > footTop) break;

    renderer.drawText(titleFontId, leftX, y, entry.name, true, EpdFontFamily::BOLD);
    const int licW = renderer.getTextWidth(SMALL_FONT_ID, entry.license, EpdFontFamily::REGULAR);
    renderer.drawText(SMALL_FONT_ID, rightX - licW, y + std::max(0, (titleLH - smallLH) / 2), entry.license);
    y += titleLH + (isLarge ? 3 : 2);

    const auto descLines = renderer.wrappedText(SMALL_FONT_ID, entry.desc, innerW, isLarge ? 2 : 2, EpdFontFamily::REGULAR);
    for (const auto& dl : descLines) {
      if (y + smallLH > footTop) break;
      renderer.drawText(SMALL_FONT_ID, leftX, y, dl.c_str());
      y += smallLH + 1;
    }

    y += isLarge ? 8 : 5;
    if (i + 1 < endIdx && y < footTop - 6) {
      renderer.drawLine(leftX, y, rightX, y, true);
      y += isLarge ? 9 : 6;
    }
  }

  // Footer with Back hint + page indicator
  renderer.drawLine(leftX, footTop, rightX, footTop, true);
  const int footTextY = footTop + (isLarge ? 12 : 8);
  renderer.drawText(SMALL_FONT_ID, leftX, footTextY, "Back: Return  ·  Up/Down: Page");
  char pageBuf[32];
  std::snprintf(pageBuf, sizeof(pageBuf), "Page %d of %d", licensePage_ + 1, totalPages);
  const int pw = renderer.getTextWidth(SMALL_FONT_ID, pageBuf, EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, rightX - pw, footTextY, pageBuf, true, EpdFontFamily::BOLD);
}
