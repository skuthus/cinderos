#include "AboutActivity.h"
#include "KindleTouch.h"
#include "components/HeaderBackTapTarget.h"
#include <HalGPIO.h>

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

#ifndef CINDEROS_VERSION
#define CINDEROS_VERSION "0.1.0"
#endif

namespace {

constexpr const char* kCinderOsVersion = "v" CINDEROS_VERSION;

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
     "TrueType and OpenType font rasterization, native hinting, and anti-aliased glyph rendering."},
    {"stb (stb_truetype / stb_image)", "MIT / Public Domain",
     "Single-header font and image helpers by Sean Barrett used inside FreeInk."},
    {"MiniBidi & OtShaper", "MIT / BSD",
     "Lightweight Unicode bidirectional text layout and OpenType shaping libraries."},
    {"Literata Typeface", "SIL OFL 1.1",
     "Default editorial book serif designed by TypeTogether (Burian, Scaglione, Evstafieva, Vlachou)."},
    {"Bitter Typeface", "SIL OFL 1.1",
     "Editorial slab-serif UI and reading typeface designed by Sol Matas (Huerta Tipografica)."},
    {"Source Serif 4", "SIL OFL 1.1",
     "Transitional serif book typeface designed by Frank Griesshammer (Adobe)."},
    {"Lexend Typeface", "SIL OFL 1.1",
     "Reading-fluency sans-serif typeface designed by Bonnie Shaver-Troup & Thomas Jockin."},
    {"Noto Sans", "SIL OFL 1.1",
     "Built-in fallback UI typeface by Google."},
    {"WordNet 3.1", "WordNet License",
     "Princeton University lexical English dictionary (149,400 entries) powering offline lookup."},
    {"ArduinoJson", "MIT License",
     "Compact JSON parser and serializer by Benoit Blanchon for stats, bookmarks, notes, and state."},
    {"Expat XML Parser", "MIT License",
     "Streaming XML and XHTML parser powering EPUB spine, metadata, and chapter parsing."},
    {"miniz & uzlib", "MIT / Zlib License",
     "ZIP container reader and deflate decompression for EPUB archives and compressed assets."},
    {"AnimatedGIF & PNG/JPEG", "Apache 2.0 / PD",
     "Larry Bank's AnimatedGIF and lightweight PNG/JPEG decoders for covers and illustrations."},
    {"musl libc & Zig Toolchain", "MIT License",
     "Static ARM Linux C library and cross-compilation toolchain for classic Kindles."},
    {"NiLuJe 0.13.N & KindleTool", "GPLv3 / MIT",
     "Legacy Kindle jailbreak and OTA package tooling by NiLuJe and Yifan Lu."},
    {"Linux & MobileRead Community", "GPLv2 / MIT",
     "Linux kernel and the MobileRead community (KUAL, einkfb docs) keeping classic Kindles open."},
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
#if defined(KINDLE_PW5_NATIVE)
  const char* soc = "MediaTek MT8110/MT8113 (Cortex-A53)";
  const int fallbackMhz = 1000;
#elif defined(KINDLE_PW1_NATIVE)
  const char* soc = "Freescale i.MX50 (Cortex-A8)";
  const int fallbackMhz = 800;
#elif defined(KINDLE_VOYAGE_NATIVE)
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

constexpr const char* kLicenseIntro =
    "CinderOS is built on these open-source projects, typefaces, and community tools:";

struct LicensePageRange {
  int start = 0;
  int end = 0;
};

// Dynamically paginate Acknowledgements & Licenses by exact measured entry height
// so every page fills cleanly down to the footer rule across K3, DXG, Voyage, PW1, and any UI font size.
std::vector<LicensePageRange> computeLicensePages(const GfxRenderer& renderer, const Rect& content, int pageHeight) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const bool isLarge = (pageHeight >= 1000);
  const int padX = isLarge ? 36 : 24;
  const int innerW = std::max(80, content.width - padX * 2);

  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
  const int ui10LH = renderer.getLineHeight(UI_10_FONT_ID);
  const int titleLH = ui10LH;
  const int descLH = ui10LH;

  const int baseTop = metrics.topPadding + metrics.headerHeight + (isLarge ? 14 : 10);
  const int footH = smallLH + (isLarge ? 22 : 14);
  const int footTop = content.y + content.height - footH - (isLarge ? 8 : 4);
  const auto introLines = renderer.wrappedText(UI_10_FONT_ID, kLicenseIntro, innerW, 3, EpdFontFamily::ITALIC);
  const int introH = static_cast<int>(introLines.size()) * (ui10LH + 2) + (isLarge ? 10 : 7) + (isLarge ? 12 : 8);
  const int divStep = (isLarge ? 10 : 7) + (isLarge ? 10 : 7);

  std::vector<LicensePageRange> pages;
  int idx = 0;
  while (idx < kLicenseCount) {
    const bool firstPage = pages.empty();
    int y = baseTop + (firstPage ? introH : 0);
    const int pageStart = idx;
    while (idx < kLicenseCount) {
      const auto descLines =
          renderer.wrappedText(UI_10_FONT_ID, kLicenses[idx].desc, innerW, 3, EpdFontFamily::REGULAR);
      const int itemH = titleLH + (isLarge ? 4 : 3) + static_cast<int>(descLines.size()) * (descLH + 2);
      const int needed = itemH + ((idx > pageStart) ? divStep : 0);
      if (idx > pageStart && y + needed > footTop - (isLarge ? 6 : 4)) {
        break;
      }
      y += needed;
      ++idx;
    }
    pages.push_back({pageStart, idx});
  }
  if (pages.empty()) pages.push_back({0, 0});
  return pages;
}

#ifdef KINDLE_PW1_NATIVE
constexpr int kHitLicenses = 1;
constexpr int kHitLicensePrev = 2;
constexpr int kHitLicenseNext = 3;
kindle3::touch::HitList gAboutHits;
kindle3::touch::HitList::Builder* gAboutDraft = nullptr;
#endif

}  // namespace

AboutActivity::AboutActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : Activity("About", renderer, mappedInput) {}

void AboutActivity::onEnter() {
  Activity::onEnter();
  showingLicenses_ = false;
  licensePage_ = 0;
#ifdef KINDLE_PW1_NATIVE
  gAboutHits.clear();
#endif
  collectSystemInfo();
  requestUpdate();
}

void AboutActivity::collectSystemInfo() {
  info_.deviceName = kindle3::device_name::get();

#if defined(KINDLE_PW5_NATIVE)
  info_.modelName = "Amazon Kindle Paperwhite (11th Gen)";
  info_.displayLine = "1236x1648 · 300 PPI";
#elif defined(KINDLE_PW1_NATIVE)
  info_.modelName = "Amazon Kindle Paperwhite";
  info_.displayLine = "758x1024 · 212 PPI";
#elif defined(KINDLE_VOYAGE_NATIVE)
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
  const Rect content = UITheme::getInstance().getContentArea(renderer);
  return static_cast<int>(computeLicensePages(renderer, content, pageHeight).size());
}

void AboutActivity::loop() {
  // Paperwhite touch: swipes act as keys (left-edge swipe = Back); taps hit-test against
  // rendered targets. No-op on Kindle Keyboard 3 / DX.
  kindle3::touch::claimKeyEmulation();
#ifdef KINDLE_PW1_NATIVE
  if (int tx = 0, ty = 0; kindle3::touch::tapped(mappedInput, tx, ty)) {
    if (HeaderBackTapTarget::contains(tx, ty)) {
      if (showingLicenses_) {
        showingLicenses_ = false;
        requestUpdate();
      } else {
        kindle3::touch::injectButton(HalGPIO::BTN_BACK);
      }
      return;
    }
    const int hit = gAboutHits.at(tx, ty);
    if (showingLicenses_) {
      const int pages = licensePageCount(renderer.getScreenHeight());
      if (hit == kHitLicensePrev) {
        if (licensePage_ > 0) {
          licensePage_--;
          requestUpdate();
        }
      } else if (hit == kHitLicenseNext) {
        if (licensePage_ + 1 < pages) {
          licensePage_++;
          requestUpdate();
        }
      }
      return;
    }
    if (hit == kHitLicenses) {
      showingLicenses_ = true;
      licensePage_ = 0;
      requestUpdate();
    }
    return;
  }
#endif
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
#ifdef KINDLE_PW1_NATIVE
  kindle3::touch::HitList::Builder hits(gAboutHits);
  gAboutDraft = &hits;
#endif
  if (showingLicenses_) {
    renderLicenses(content, pageWidth, pageHeight);
  } else {
    renderAbout(content, pageWidth, pageHeight);
  }
#ifdef KINDLE_PW1_NATIVE
  gAboutDraft = nullptr;
  hits.commit();
#endif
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

  y += isLarge ? 14 : 9;
  renderer.drawLine(leftX, y, rightX, y, true);
  y += isLarge ? 14 : 9;

  // ---- 2. Bottom Interactive Row: Acknowledgements & Licenses ----
  const int marginBot = isLarge ? 22 : 12;
  const int licRowH = ui10LH + (isLarge ? 26 : 18);
  const int licRowY = content.y + content.height - marginBot - licRowH;

  renderer.drawRect(leftX, licRowY, innerW, licRowH, true);
  renderer.fillRect(leftX, licRowY, isLarge ? 6 : 5, licRowH, true);
#ifdef KINDLE_PW1_NATIVE
  if (gAboutDraft) gAboutDraft->add(kHitLicenses, leftX, licRowY, innerW, licRowH);
#endif
  const int licTextY = licRowY + std::max(0, (licRowH - ui10LH) / 2);
  renderer.drawText(UI_10_FONT_ID, leftX + (isLarge ? 20 : 14), licTextY, "Acknowledgements & Licenses", true,
                    EpdFontFamily::BOLD);
  const char* openLbl = "Open  >";
  const int openW = renderer.getTextWidth(SMALL_FONT_ID, openLbl, EpdFontFamily::REGULAR);
  renderer.drawText(SMALL_FONT_ID, rightX - openW - (isLarge ? 18 : 12),
                    licRowY + std::max(0, (licRowH - smallLH) / 2), openLbl);

  // ---- 3. Unified Editorial System & Device Info List (single page, zero redundancy) ----
  struct InfoRow {
    const char* key;
    const std::string* val;
  };
  const InfoRow rows[] = {
      {"Device Name", &info_.deviceName},
      {"Hardware", &info_.modelName},
      {"Display", &info_.displayLine},
      {"Processor", &info_.cpuLine},
      {"Kernel", &info_.kernelLine},
      {"Memory", &info_.memoryLine},
      {"Storage", &info_.storageLine},
      {"Uptime", &info_.uptimeLine},
      {"Battery", &info_.batteryLine},
      {"UI Typeface", &info_.uiFontLine},
      {"Reading Log", &info_.readingLine},
  };
  constexpr int kRowCount = static_cast<int>(sizeof(rows) / sizeof(rows[0]));

  const int listBot = licRowY - (isLarge ? 18 : 12);
  const int availH = std::max(0, listBot - y);
  const int rowFontId = isLarge ? UI_10_FONT_ID : SMALL_FONT_ID;
  const int rowLH = isLarge ? ui10LH : smallLH;
  const int naturalStep = rowLH + (isLarge ? 22 : 16);
  const int fittedStep = (kRowCount > 0 && availH > rowLH) ? (availH / kRowCount) : naturalStep;
  const int rowStep = std::max(rowLH + 6, std::min(naturalStep, fittedStep));

  for (int i = 0; i < kRowCount; ++i) {
    if (y + rowLH > listBot) break;
    const auto& r = rows[i];
    renderer.drawText(rowFontId, leftX, y, r.key, true, EpdFontFamily::BOLD);
    const int kw = renderer.getTextWidth(rowFontId, r.key, EpdFontFamily::BOLD);
    const int maxValW = std::max(60, innerW - kw - 18);
    const auto vStr = renderer.truncatedText(rowFontId, r.val->c_str(), maxValW, EpdFontFamily::REGULAR);
    const int vw = renderer.getTextWidth(rowFontId, vStr.c_str(), EpdFontFamily::REGULAR);
    renderer.drawText(rowFontId, rightX - vw, y, vStr.c_str());

    if (i + 1 < kRowCount) {
      const int ruleY = y + rowLH + std::max(2, (rowStep - rowLH) / 2);
      if (ruleY < listBot) {
        for (int dx = leftX; dx <= rightX; dx += 6) {
          renderer.drawPixel(dx, ruleY, true);
        }
      }
    }
    y += rowStep;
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

#ifdef KINDLE_PW1_NATIVE
  if (gAboutDraft) {
    const int areaTop = metrics.topPadding + metrics.headerHeight;
    const int areaH = std::max(0, content.y + content.height - areaTop);
    const int leftThirdW = content.width / 3;
    gAboutDraft->add(kHitLicensePrev, content.x, areaTop, leftThirdW, areaH);
    gAboutDraft->add(kHitLicenseNext, content.x + leftThirdW, areaTop, content.width - leftThirdW, areaH);
  }
#endif

  const auto pages = computeLicensePages(renderer, content, pageHeight);
  const int totalPages = static_cast<int>(pages.size());
  licensePage_ = std::clamp(licensePage_, 0, totalPages - 1);

  const int startIdx = pages[static_cast<size_t>(licensePage_)].start;
  const int endIdx = pages[static_cast<size_t>(licensePage_)].end;

  int y = metrics.topPadding + metrics.headerHeight + (isLarge ? 14 : 10);
  const int footH = smallLH + (isLarge ? 22 : 14);
  const int footTop = content.y + content.height - footH - (isLarge ? 8 : 4);

  if (licensePage_ == 0) {
    const auto introLines = renderer.wrappedText(UI_10_FONT_ID, kLicenseIntro, innerW, 3, EpdFontFamily::ITALIC);
    for (const auto& il : introLines) {
      renderer.drawText(UI_10_FONT_ID, leftX, y, il.c_str(), true, EpdFontFamily::ITALIC);
      y += ui10LH + 2;
    }
    y += isLarge ? 10 : 7;
    renderer.drawLine(leftX, y, rightX, y, true);
    y += isLarge ? 12 : 8;
  }

  for (int i = startIdx; i < endIdx; ++i) {
    const auto& entry = kLicenses[i];
    if (y + ui10LH > footTop) break;

    const int licW = renderer.getTextWidth(SMALL_FONT_ID, entry.license, EpdFontFamily::REGULAR);
    const int maxNameW = std::max(80, innerW - licW - 14);
    const auto nameStr = renderer.truncatedText(UI_10_FONT_ID, entry.name, maxNameW, EpdFontFamily::BOLD);
    renderer.drawText(UI_10_FONT_ID, leftX, y, nameStr.c_str(), true, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, rightX - licW, y + std::max(0, (ui10LH - smallLH) / 2), entry.license);
    y += ui10LH + (isLarge ? 4 : 3);

    const auto descLines = renderer.wrappedText(UI_10_FONT_ID, entry.desc, innerW, 3, EpdFontFamily::REGULAR);
    for (const auto& dl : descLines) {
      if (y + ui10LH > footTop) break;
      renderer.drawText(UI_10_FONT_ID, leftX, y, dl.c_str());
      y += ui10LH + 2;
    }

    y += isLarge ? 10 : 7;
    if (i + 1 < endIdx && y < footTop - 6) {
      renderer.drawLine(leftX, y, rightX, y, true);
      y += isLarge ? 10 : 7;
    }
  }

  // Footer with Back hint + page indicator
  renderer.drawLine(leftX, footTop, rightX, footTop, true);
  const int footTextY = footTop + (isLarge ? 12 : 8);
#ifdef KINDLE_PW1_NATIVE
  renderer.drawText(SMALL_FONT_ID, leftX, footTextY, "Tap left/right: Page  ·  Back: Return");
#else
  renderer.drawText(SMALL_FONT_ID, leftX, footTextY, "Back: Return  ·  Up/Down: Page");
#endif
  char pageBuf[32];
  std::snprintf(pageBuf, sizeof(pageBuf), "Page %d of %d", licensePage_ + 1, totalPages);
  const int pw = renderer.getTextWidth(SMALL_FONT_ID, pageBuf, EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, rightX - pw, footTextY, pageBuf, true, EpdFontFamily::BOLD);
}
