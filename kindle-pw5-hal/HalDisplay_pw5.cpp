#include "HalDisplay.h"

#include <HalStorage.h>
#include "MxcFb.h"
#include "SimScreenText.h"
#include "Kindle3TextTone.h"

#include <fcntl.h>
#include <linux/fb.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

std::atomic<bool> quitRequested{false};

namespace {

using namespace kindle_pw5::mxcfb;

// Kindle Paperwhite 5 physical portrait dimensions (1236x1648 @ 300 PPI Carta 1200).
constexpr int kPhysWidth = HalDisplay::DISPLAY_HEIGHT;   // 1236
constexpr int kPhysHeight = HalDisplay::DISPLAY_WIDTH;   // 1648

// 8-bit grayscale levels (255 = white, 0 = black).
constexpr uint8_t kGrayWhite = 255;
constexpr uint8_t kGrayLight = 168;
constexpr uint8_t kGrayDark = 68;
constexpr uint8_t kGrayBlack = 0;

struct GrayscaleState {
  std::array<uint8_t, HalDisplay::BUFFER_SIZE> bwBase{};
  std::array<uint8_t, HalDisplay::BUFFER_SIZE> lsbPlane{};
  std::array<uint8_t, HalDisplay::BUFFER_SIZE> msbPlane{};
  bool bwBaseValid = false;
  bool lsbValid = false;
  bool msbValid = false;
  bool absolute = false;
  HalDisplay::RefreshMode pendingRefreshMode = HalDisplay::FAST_REFRESH;
};

struct MxcFbDevice {
  int fd = -1;
  uint8_t *map = nullptr;
  size_t mapSize = 0;
  int xres = kPhysWidth;
  int yres = kPhysHeight;
  int bpp = 8;
  int lineLength = kPhysWidth;
  bool invertFbPolarity = false;  // Detected automatically from vinfo.grayscale
  bool initialized = false;
  uint32_t marker = 0;
  uint32_t lastWaitedMarker = 0;
  uint32_t loggedUpdates = 0;
};

std::mutex displayMutex;
GrayscaleState gsState;
std::array<uint8_t, HalDisplay::BUFFER_SIZE> frameBufferStorage{};
bool frameBufferLent = false;
MxcFbDevice fbDev;
// Portrait 8-bit shadow buffer (1236x1648 = ~2.0 MB) for framebuffer blitting & PGM capture.
std::array<uint8_t, static_cast<size_t>(kPhysWidth) * kPhysHeight> portraitGray{};
// Last frame sent to /dev/fb0 for fast dirty-rect partial updates on list scrolls & UI taps.
std::array<uint8_t, static_cast<size_t>(kPhysWidth) * kPhysHeight> lastBlittedGray{};
bool lastBlittedValid = false;
bool lastFrameHadGrayscale = true;
std::atomic<int> dumpFrameCounter{0};

void clearGrayscalePlanes() {
  gsState.lsbPlane.fill(0);
  gsState.msbPlane.fill(0);
  gsState.lsbValid = false;
  gsState.msbValid = false;
}

void snapshotBwBase(const uint8_t *fb) {
  if (!fb) return;
  std::memcpy(gsState.bwBase.data(), fb, HalDisplay::BUFFER_SIZE);
  gsState.bwBaseValid = true;
  clearGrayscalePlanes();
}

void copyPlane(std::array<uint8_t, HalDisplay::BUFFER_SIZE> &dst, const uint8_t *src, bool &valid) {
  if (!src) {
    valid = false;
    dst.fill(0);
    return;
  }
  std::memcpy(dst.data(), src, HalDisplay::BUFFER_SIZE);
  valid = true;
}

// Convert CrossPoint's 1648x1236 1bpp panel buffer to 1236x1648 portrait 8-bit gray.
void renderBwToPortrait(const uint8_t *fb, bool invert) {
  const uint8_t bg = invert ? kGrayBlack : kGrayWhite;
  const uint8_t fg = invert ? kGrayWhite : kGrayBlack;
  std::memset(portraitGray.data(), bg, portraitGray.size());

  uint8_t *dstBase = portraitGray.data();
  for (int phyY = 0; phyY < HalDisplay::DISPLAY_HEIGHT; ++phyY) {
    const int fbX = (HalDisplay::DISPLAY_HEIGHT - 1) - phyY;
    const uint8_t *srcRow = fb + static_cast<size_t>(phyY) * HalDisplay::DISPLAY_WIDTH_BYTES;
    for (int byteCol = 0; byteCol < HalDisplay::DISPLAY_WIDTH_BYTES; ++byteCol) {
      const uint8_t b = srcRow[byteCol];
      if (b == 0xFF) continue;
      const int baseFbY = byteCol << 3;
      uint8_t inv = static_cast<uint8_t>(~b);
      while (inv) {
        const int bit = __builtin_clz(static_cast<unsigned int>(inv)) - (sizeof(unsigned int) * 8 - 8);
        const int fbY = baseFbY + bit;
        if (fbY < kPhysHeight) {
          dstBase[static_cast<size_t>(fbY) * kPhysWidth + fbX] = fg;
        }
        inv &= static_cast<uint8_t>(~(0x80u >> bit));
      }
    }
  }
}

void renderGrayToPortrait(bool invert) {
  const uint8_t *bwBase = gsState.bwBaseValid ? gsState.bwBase.data() : frameBufferStorage.data();
  const uint8_t *lsbData = gsState.lsbValid ? gsState.lsbPlane.data() : nullptr;
  const uint8_t *msbData = gsState.msbValid ? gsState.msbPlane.data() : nullptr;
  uint8_t *dstBase = portraitGray.data();

  if (!gsState.absolute) {
    uint8_t textDark = kGrayDark;
    uint8_t textLight = kGrayLight;
    kindle3::text_tone::textGrayLevels(textDark, textLight);
    const uint8_t bg = invert ? kGrayBlack : kGrayWhite;
    const uint8_t cBlack = invert ? kGrayWhite : kGrayBlack;
    const uint8_t cDark = invert ? static_cast<uint8_t>(255 - textDark) : textDark;
    const uint8_t cLight = invert ? static_cast<uint8_t>(255 - textLight) : textLight;
    std::memset(dstBase, bg, portraitGray.size());

    for (int phyY = 0; phyY < HalDisplay::DISPLAY_HEIGHT; ++phyY) {
      const int fbX = (HalDisplay::DISPLAY_HEIGHT - 1) - phyY;
      const size_t rowOff = static_cast<size_t>(phyY) * HalDisplay::DISPLAY_WIDTH_BYTES;
      const uint8_t *bwRow = bwBase + rowOff;
      const uint8_t *lsbRow = lsbData ? (lsbData + rowOff) : nullptr;
      const uint8_t *msbRow = msbData ? (msbData + rowOff) : nullptr;

      for (int byteCol = 0; byteCol < HalDisplay::DISPLAY_WIDTH_BYTES; ++byteCol) {
        const uint8_t bwByte = bwRow[byteCol];
        if (bwByte == 0xFF) continue;
        const uint8_t lsbByte = lsbRow ? lsbRow[byteCol] : 0;
        const uint8_t msbByte = msbRow ? msbRow[byteCol] : 0;
        const int baseFbY = byteCol << 3;
        uint8_t inkMask = static_cast<uint8_t>(~bwByte);
        while (inkMask) {
          const int bit = __builtin_clz(static_cast<unsigned int>(inkMask)) - (sizeof(unsigned int) * 8 - 8);
          const int fbY = baseFbY + bit;
          if (fbY < kPhysHeight) {
            const uint8_t m = static_cast<uint8_t>(0x80u >> bit);
            const bool msb = (msbByte & m) != 0;
            const bool lsb = (lsbByte & m) != 0;
            uint8_t level = cBlack;
            if (msb) {
              level = lsb ? cDark : cLight;
            } else if (lsb) {
              level = cDark;
            }
            dstBase[static_cast<size_t>(fbY) * kPhysWidth + fbX] = level;
          }
          inkMask &= static_cast<uint8_t>(~(0x80u >> bit));
        }
      }
    }
    return;
  }

  // Absolute 2-bit plane mode (images / sleep covers).
  static constexpr uint8_t kAbsLut[4] = {kGrayBlack, kGrayDark, kGrayLight, kGrayWhite};
  for (int phyY = 0; phyY < HalDisplay::DISPLAY_HEIGHT; ++phyY) {
    const int fbX = (HalDisplay::DISPLAY_HEIGHT - 1) - phyY;
    const size_t rowOff = static_cast<size_t>(phyY) * HalDisplay::DISPLAY_WIDTH_BYTES;
    const uint8_t *lsbRow = lsbData ? (lsbData + rowOff) : nullptr;
    const uint8_t *msbRow = msbData ? (msbData + rowOff) : nullptr;
    for (int byteCol = 0; byteCol < HalDisplay::DISPLAY_WIDTH_BYTES; ++byteCol) {
      const uint8_t lsbByte = lsbRow ? lsbRow[byteCol] : 0;
      const uint8_t msbByte = msbRow ? msbRow[byteCol] : 0;
      const int baseFbY = byteCol << 3;
      for (int bit = 0; bit < 8; ++bit) {
        const int fbY = baseFbY + bit;
        if (fbY >= kPhysHeight) break;
        const uint8_t m = static_cast<uint8_t>(0x80u >> bit);
        const uint8_t val = static_cast<uint8_t>(((lsbByte & m) ? 1 : 0) | ((msbByte & m) ? 2 : 0));
        uint8_t level = kAbsLut[val];
        if (invert) level = static_cast<uint8_t>(255 - level);
        dstBase[static_cast<size_t>(fbY) * kPhysWidth + fbX] = level;
      }
    }
  }
}

void dumpPortraitPgmIfRequested() {
  const char *prefix = std::getenv("CROSSPOINT_PW5_DUMP_FB");
  if (!prefix || !*prefix) prefix = std::getenv("CROSSPOINT_K3_DUMP_FB");
  if (!prefix || !*prefix) return;

  const int idx = dumpFrameCounter.fetch_add(1) + 1;
  char numberedPath[512];
  std::snprintf(numberedPath, sizeof(numberedPath), "%s_%04d.pgm", prefix, idx);
  if (FILE *f = std::fopen(numberedPath, "wb")) {
    std::fprintf(f, "P5\n%d %d\n255\n", kPhysWidth, kPhysHeight);
    std::fwrite(portraitGray.data(), 1, portraitGray.size(), f);
    std::fclose(f);
  }

  char latestPath[512];
  std::snprintf(latestPath, sizeof(latestPath), "%s_latest.pgm", prefix);
  if (FILE *f = std::fopen(latestPath, "wb")) {
    std::fprintf(f, "P5\n%d %d\n255\n", kPhysWidth, kPhysHeight);
    std::fwrite(portraitGray.data(), 1, portraitGray.size(), f);
    std::fclose(f);
  }
}

uint32_t nextMarker() {
  if (++fbDev.marker == 0) fbDev.marker = 1;
  return fbDev.marker;
}

void waitSubmission(uint32_t marker) {
  if (fbDev.fd < 0 || marker == 0 || marker == fbDev.lastWaitedMarker) return;
  uint32_t m = marker;
  ioctl(fbDev.fd, MXCFB_WAIT_FOR_UPDATE_SUBMISSION, &m);
}

void waitComplete(uint32_t marker) {
  if (fbDev.fd < 0 || marker == 0 || marker == fbDev.lastWaitedMarker) return;
  mxcfb_update_marker_data md{marker, 0};
  ioctl(fbDev.fd, MXCFB_WAIT_FOR_UPDATE_COMPLETE, &md);
  fbDev.lastWaitedMarker = marker;
}

bool computeDirtyRect(int &x1, int &y1, int &x2, int &y2) {
  int minX = kPhysWidth;
  int maxX = -1;
  int minY = kPhysHeight;
  int maxY = -1;
  for (int y = 0; y < kPhysHeight; ++y) {
    const uint8_t *cur = portraitGray.data() + static_cast<size_t>(y) * kPhysWidth;
    const uint8_t *prev = lastBlittedGray.data() + static_cast<size_t>(y) * kPhysWidth;
    if (std::memcmp(cur, prev, kPhysWidth) == 0) continue;
    if (y < minY) minY = y;
    maxY = y;
    int lx = 0;
    while (lx < minX && cur[lx] == prev[lx]) ++lx;
    if (lx < minX) minX = lx;
    int rx = kPhysWidth - 1;
    while (rx > maxX && cur[rx] == prev[rx]) --rx;
    if (rx > maxX) maxX = rx;
  }
  if (maxY < minY || maxX < minX) return false;
  x1 = minX;
  y1 = minY;
  x2 = maxX + 1;
  y2 = maxY + 1;
  // Kindle EPDC drivers can hang on 1x1 pixel updates; pad to at least 2x2.
  if (x2 - x1 < 2) {
    if (x2 < kPhysWidth) ++x2;
    else if (x1 > 0) --x1;
  }
  if (y2 - y1 < 2) {
    if (y2 < kPhysHeight) ++y2;
    else if (y1 > 0) --y1;
  }
  return true;
}

void copyInvertedRow(uint8_t *dst, const uint8_t *src, int len) {
  int i = 0;
  constexpr uint64_t kInvMask = 0xFFFFFFFFFFFFFFFFULL;
  for (; i + 8 <= len; i += 8) {
    uint64_t v = 0;
    std::memcpy(&v, src + i, 8);
    v ^= kInvMask;
    std::memcpy(dst + i, &v, 8);
  }
  for (; i < len; ++i) {
    dst[i] = static_cast<uint8_t>(~src[i]);
  }
}

void blitPortraitToMxcFb(int x1, int y1, int x2, int y2, uint32_t waveform, bool fullMode) {
  dumpPortraitPgmIfRequested();

  if (fbDev.fd < 0 || !fbDev.map) return;

  // Narrow full-frame non-flashing updates to the exact changed bounding box for fast scrolling.
  if (!fullMode && lastBlittedValid && x1 == 0 && y1 == 0 && x2 == kPhysWidth && y2 == kPhysHeight) {
    if (!computeDirtyRect(x1, y1, x2, y2)) return;
  }

  x1 = std::max(0, std::min(x1, fbDev.xres));
  y1 = std::max(0, std::min(y1, fbDev.yres));
  x2 = std::max(x1, std::min(x2, fbDev.xres));
  y2 = std::max(y1, std::min(y2, fbDev.yres));
  const int w = x2 - x1;
  const int h = y2 - y1;
  // Kindle EPDC drivers can hang on 1x1 pixel updates (KOReader #1299/#1486).
  if (w <= 1 || h <= 1) return;

  const int copyW = std::min(x2, kPhysWidth);
  const int copyH = std::min(y2, kPhysHeight);

  // Fence previous update before mutating /dev/fb0.
  const uint32_t prevMarker = fbDev.marker;
  if (fullMode || waveform == WAVEFORM_MODE_GC16) {
    waitComplete(prevMarker);
  } else {
    waitSubmission(prevMarker);
  }

  if (fbDev.bpp == 8) {
    const int span = copyW - x1;
    for (int y = y1; y < copyH; ++y) {
      const uint8_t *src = portraitGray.data() + static_cast<size_t>(y) * kPhysWidth + x1;
      uint8_t *dst = fbDev.map + static_cast<size_t>(y) * fbDev.lineLength + x1;
      if (fbDev.invertFbPolarity) {
        copyInvertedRow(dst, src, span);
      } else {
        std::memcpy(dst, src, static_cast<size_t>(span));
      }
      std::memcpy(lastBlittedGray.data() + static_cast<size_t>(y) * kPhysWidth + x1, src, static_cast<size_t>(span));
    }
    if (x1 == 0 && y1 == 0 && copyW == kPhysWidth && copyH == kPhysHeight) {
      lastBlittedValid = true;
    }
  } else if (fbDev.bpp == 32) {
    for (int y = y1; y < copyH; ++y) {
      const uint8_t *src = portraitGray.data() + static_cast<size_t>(y) * kPhysWidth;
      uint32_t *dst = reinterpret_cast<uint32_t *>(fbDev.map + static_cast<size_t>(y) * fbDev.lineLength);
      for (int x = x1; x < copyW; ++x) {
        const uint8_t g = fbDev.invertFbPolarity ? static_cast<uint8_t>(255 - src[x]) : src[x];
        dst[x] = 0xFF000000u | (static_cast<uint32_t>(g) << 16) | (static_cast<uint32_t>(g) << 8) | g;
      }
    }
  } else if (fbDev.bpp == 4) {
    const int xStartEven = x1 & ~1;
    for (int y = y1; y < copyH; ++y) {
      const uint8_t *src = portraitGray.data() + static_cast<size_t>(y) * kPhysWidth;
      uint8_t *dst = fbDev.map + static_cast<size_t>(y) * fbDev.lineLength;
      for (int x = xStartEven; x < copyW; x += 2) {
        uint8_t p0 = src[x] >> 4;
        uint8_t p1 = (x + 1 < copyW) ? (src[x + 1] >> 4) : p0;
        if (fbDev.invertFbPolarity) {
          p0 = static_cast<uint8_t>(0x0F - p0);
          p1 = static_cast<uint8_t>(0x0F - p1);
        }
        dst[x >> 1] = static_cast<uint8_t>((p0 << 4) | p1);
      }
    }
  }

  mxcfb_update_data_mtk upd{};
  upd.update_region.left = static_cast<uint32_t>(x1);
  upd.update_region.top = static_cast<uint32_t>(y1);
  upd.update_region.width = static_cast<uint32_t>(w);
  upd.update_region.height = static_cast<uint32_t>(h);
  upd.waveform_mode = waveform;
  upd.update_mode = fullMode ? UPDATE_MODE_FULL : UPDATE_MODE_PARTIAL;
  upd.update_marker = nextMarker();
  upd.temp = TEMP_USE_AMBIENT;
  upd.flags = (waveform == WAVEFORM_MODE_DU) ? EPDC_FLAG_FORCE_MONOCHROME : 0;
  if (waveform == WAVEFORM_MODE_GLR16 || waveform == WAVEFORM_MODE_GLD16) {
    upd.hist_bw_waveform_mode = waveform;
    upd.hist_gray_waveform_mode = waveform;
  } else {
    upd.hist_bw_waveform_mode = WAVEFORM_MODE_DU;
    upd.hist_gray_waveform_mode = WAVEFORM_MODE_GC16;
  }

  int rc = ioctl(fbDev.fd, MXCFB_SEND_UPDATE_MTK, &upd);
  if (rc != 0) {
    const int err1 = errno;
    std::fprintf(stderr, "[PW5-DISP] MXCFB_SEND_UPDATE_MTK(wf=%u, mode=%u, %dx%d+%d+%d) failed: errno=%d (%s); retrying AUTO\n",
                 waveform, upd.update_mode, w, h, x1, y1, err1, std::strerror(err1));
    upd.waveform_mode = WAVEFORM_MODE_AUTO;
    upd.flags = 0;
    rc = ioctl(fbDev.fd, MXCFB_SEND_UPDATE_MTK, &upd);
    if (rc != 0) {
      const int err2 = errno;
      std::fprintf(stderr, "[PW5-DISP] MXCFB_SEND_UPDATE_MTK(AUTO) failed: errno=%d (%s)\n", err2,
                   std::strerror(err2));
    }
  } else if (fbDev.loggedUpdates < 5) {
    ++fbDev.loggedUpdates;
    std::fprintf(stderr, "[PW5-DISP] update #%u ok (wf=%u, mode=%u, %dx%d+%d+%d, marker=%u)\n",
                 fbDev.loggedUpdates, waveform, upd.update_mode, w, h, x1, y1, upd.update_marker);
  }

  if (fullMode) {
    waitComplete(upd.update_marker);
  }
}

void chooseWaveform(HalDisplay::RefreshMode mode, uint32_t &waveform, bool &fullMode) {
  switch (mode) {
    case HalDisplay::FULL_REFRESH:
      waveform = WAVEFORM_MODE_GC16;
      fullMode = true;
      break;
    case HalDisplay::HALF_REFRESH:
      // Carta 1200 REAGL (GLR16) for crisp non-flashing 16-level text & UI transitions.
      waveform = WAVEFORM_MODE_GLR16;
      fullMode = false;
      break;
    case HalDisplay::FAST_REFRESH:
    default:
      waveform = WAVEFORM_MODE_GL16;
      fullMode = false;
      break;
  }
}

}  // namespace

namespace kindle_pw5::display {
void forceFullRefresh() {
  std::lock_guard<std::mutex> lock(displayMutex);
  std::fprintf(stderr, "[PW5-DISP] manual full screen refresh (GC16 FULL)\n");
  blitPortraitToMxcFb(0, 0, kPhysWidth, kPhysHeight, WAVEFORM_MODE_GC16, true);
}

int holdFrame(int seconds) {
  if (fbDev.fd < 0 || !fbDev.map || fbDev.bpp != 8) return 0;
  int redraws = 0;
  const int polls = seconds * 10;
  for (int i = 0; i < polls; ++i) {
    usleep(100000);
    std::lock_guard<std::mutex> lock(displayMutex);
    int diff = 0;
    for (int y = 0; y < kPhysHeight && diff < 64; y += 4) {
      const uint8_t *want = portraitGray.data() + static_cast<size_t>(y) * kPhysWidth;
      const uint8_t *have = fbDev.map + static_cast<size_t>(y) * fbDev.lineLength;
      for (int x = 0; x < kPhysWidth; x += 7) {
        const uint8_t w = fbDev.invertFbPolarity ? static_cast<uint8_t>(255 - want[x]) : want[x];
        if ((have[x] ^ w) & 0xF0) ++diff;
      }
    }
    if (diff >= 64) {
      ++redraws;
      blitPortraitToMxcFb(0, 0, kPhysWidth, kPhysHeight, WAVEFORM_MODE_GC16, true);
    }
  }
  return redraws;
}
}  // namespace kindle_pw5::display

// ---- Kindle Keyboard 3 interface hooks (kindle3-hal/Kindle3PageCache.h, pw5_main) ----
namespace {

constexpr int kFb4Stride = kPhysWidth / 2;  // 618
static_assert(kPhysWidth % 2 == 0, "PW5 portrait width must be even for 4bpp packing");

bool cacheDisabledForDumps() {
  const char *p = std::getenv("CROSSPOINT_PW5_DUMP_FB");
  return p && *p;
}

void renderPlanesToGray(const uint8_t *bw, const uint8_t *lsb, const uint8_t *msb, bool isGrayscale, bool invert,
                        uint8_t *dst) {
  uint8_t textDark = kGrayDark;
  uint8_t textLight = kGrayLight;
  if (isGrayscale) kindle3::text_tone::textGrayLevels(textDark, textLight);
  const uint8_t bg = invert ? kGrayBlack : kGrayWhite;
  const uint8_t cBlack = invert ? kGrayWhite : kGrayBlack;
  const uint8_t cDark = invert ? static_cast<uint8_t>(255 - textDark) : textDark;
  const uint8_t cLight = invert ? static_cast<uint8_t>(255 - textLight) : textLight;
  std::memset(dst, bg, static_cast<size_t>(kPhysWidth) * kPhysHeight);

  for (int phyY = 0; phyY < HalDisplay::DISPLAY_HEIGHT; ++phyY) {
    const int fbX = (HalDisplay::DISPLAY_HEIGHT - 1) - phyY;
    const size_t rowOff = static_cast<size_t>(phyY) * HalDisplay::DISPLAY_WIDTH_BYTES;
    const uint8_t *lsbRow = (isGrayscale && lsb) ? lsb + rowOff : nullptr;
    const uint8_t *msbRow = (isGrayscale && msb) ? msb + rowOff : nullptr;
    for (int byteCol = 0; byteCol < HalDisplay::DISPLAY_WIDTH_BYTES; ++byteCol) {
      const uint8_t bwByte = bw[rowOff + byteCol];
      if (bwByte == 0xFF) continue;
      const uint8_t lsbByte = lsbRow ? lsbRow[byteCol] : 0;
      const uint8_t msbByte = msbRow ? msbRow[byteCol] : 0;
      const int baseFbY = byteCol << 3;
      uint8_t inkMask = static_cast<uint8_t>(~bwByte);
      while (inkMask) {
        const int bit = __builtin_clz(static_cast<unsigned int>(inkMask)) - (sizeof(unsigned int) * 8 - 8);
        const int fbY = baseFbY + bit;
        if (fbY < kPhysHeight) {
          const uint8_t m = static_cast<uint8_t>(0x80u >> bit);
          uint8_t level = cBlack;
          if (msbByte & m) {
            level = (lsbByte & m) ? cDark : cLight;
          } else if (lsbByte & m) {
            level = cDark;
          }
          dst[static_cast<size_t>(fbY) * kPhysWidth + fbX] = level;
        }
        inkMask &= static_cast<uint8_t>(~(0x80u >> bit));
      }
    }
  }
}

void grayToFb4(const uint8_t *gray, uint8_t *dstFb4) {
  for (int y = 0; y < kPhysHeight; ++y) {
    const uint8_t *src = gray + static_cast<size_t>(y) * kPhysWidth;
    uint8_t *dst = dstFb4 + static_cast<size_t>(y) * kFb4Stride;
    for (int x = 0; x < kFb4Stride; ++x) {
      dst[x] = static_cast<uint8_t>((src[2 * x] & 0xF0) | (src[2 * x + 1] >> 4));
    }
  }
}

void fb4ToGray(const uint8_t *srcFb4, uint8_t *gray) {
  for (int y = 0; y < kPhysHeight; ++y) {
    const uint8_t *src = srcFb4 + static_cast<size_t>(y) * kFb4Stride;
    uint8_t *dst = gray + static_cast<size_t>(y) * kPhysWidth;
    for (int x = 0; x < kFb4Stride; ++x) {
      dst[2 * x] = static_cast<uint8_t>((src[x] >> 4) * 17);
      dst[2 * x + 1] = static_cast<uint8_t>((src[x] & 0x0F) * 17);
    }
  }
}

std::mutex packScratchMutex;
std::array<uint8_t, static_cast<size_t>(kPhysWidth) * kPhysHeight> packScratch{};

}  // namespace

namespace kindle3::display {

void forceFullRefresh() { kindle_pw5::display::forceFullRefresh(); }

void packPlanesToFb4(const uint8_t *bwBuf, const uint8_t *lsbBuf, const uint8_t *msbBuf, bool isGrayscale,
                     bool invert, uint8_t *dstFb4) {
  if (!bwBuf || !dstFb4) return;
  std::lock_guard<std::mutex> lock(packScratchMutex);
  renderPlanesToGray(bwBuf, lsbBuf, msbBuf, isGrayscale, invert, packScratch.data());
  grayToFb4(packScratch.data(), dstFb4);
}

bool snapshotCurrentFb4(uint8_t *dstFb4, uint8_t *dstBwFb) {
  if (!dstFb4 || !dstBwFb) return false;
  std::lock_guard<std::mutex> lock(displayMutex);
  if (fbDev.fd < 0 || !fbDev.map || cacheDisabledForDumps()) return false;
  grayToFb4(portraitGray.data(), dstFb4);
  std::memcpy(dstBwFb, frameBufferStorage.data(), HalDisplay::BUFFER_SIZE);
  return true;
}

bool presentCachedFrame(const uint8_t *srcFb4, const uint8_t *srcBwFb, bool /*isGrayscale*/,
                        HalDisplay::RefreshMode mode) {
  if (!srcFb4 || !srcBwFb) return false;
  std::lock_guard<std::mutex> lock(displayMutex);
  if (fbDev.fd < 0 || !fbDev.map || cacheDisabledForDumps()) return false;
  std::memcpy(frameBufferStorage.data(), srcBwFb, HalDisplay::BUFFER_SIZE);
  snapshotBwBase(srcBwFb);
  fb4ToGray(srcFb4, portraitGray.data());
  uint32_t wf = WAVEFORM_MODE_GL16;
  bool full = false;
  chooseWaveform(mode, wf, full);
  blitPortraitToMxcFb(0, 0, kPhysWidth, kPhysHeight, wf, full);
  lastFrameHadGrayscale = true;
  return true;
}

bool saveGrayscaleScreenshotBmp(const char *path) {
  if (!path || !*path) return false;
  std::lock_guard<std::mutex> lock(displayMutex);

  // Ensure /screenshots and any book subdirectory exist before writing.
  std::string fullPath(path);
  for (size_t pos = 1; pos < fullPath.size(); ++pos) {
    if (fullPath[pos] == '/') {
      std::string dir = fullPath.substr(0, pos);
      if (!Storage.exists(dir.c_str())) {
        if (!Storage.mkdir(dir.c_str())) return false;
      }
    }
  }

  HalFile file;
  if (!Storage.openFileForWrite("SCR", path, file)) {
    return false;
  }

  constexpr uint32_t kWidth = static_cast<uint32_t>(kPhysWidth);
  constexpr uint32_t kHeight = static_cast<uint32_t>(kPhysHeight);
  constexpr uint32_t kRowStride = (kWidth + 3u) & ~3u;
  constexpr uint32_t kPixelDataSize = kRowStride * kHeight;
  constexpr uint32_t kHeaderSize = 14u + 40u + 256u * 4u;  // 1078 bytes
  constexpr uint32_t kFileSize = kHeaderSize + kPixelDataSize;

  uint8_t hdr[54] = {};
  auto putU16 = [&](size_t off, uint16_t v) {
    hdr[off] = static_cast<uint8_t>(v & 0xFFu);
    hdr[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
  };
  auto putU32 = [&](size_t off, uint32_t v) {
    hdr[off] = static_cast<uint8_t>(v & 0xFFu);
    hdr[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    hdr[off + 2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    hdr[off + 3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
  };

  // BITMAPFILEHEADER
  hdr[0] = 'B';
  hdr[1] = 'M';
  putU32(2, kFileSize);
  putU32(10, kHeaderSize);
  // BITMAPINFOHEADER
  putU32(14, 40u);
  putU32(18, kWidth);
  putU32(22, kHeight);  // positive = bottom-up rows
  putU16(26, 1u);       // planes
  putU16(28, 8u);       // 8bpp indexed grayscale
  putU32(30, 0u);       // BI_RGB uncompressed
  putU32(34, kPixelDataSize);
  putU32(38, 11811u);   // 300 DPI X
  putU32(42, 11811u);   // 300 DPI Y
  putU32(46, 256u);     // colors used
  putU32(50, 256u);     // important colors

  uint8_t palette[256 * 4];
  for (int i = 0; i < 256; ++i) {
    palette[i * 4 + 0] = static_cast<uint8_t>(i);
    palette[i * 4 + 1] = static_cast<uint8_t>(i);
    palette[i * 4 + 2] = static_cast<uint8_t>(i);
    palette[i * 4 + 3] = 0u;
  }

  bool ok = (file.write(hdr, sizeof(hdr)) == sizeof(hdr)) &&
            (file.write(palette, sizeof(palette)) == sizeof(palette));

  std::array<uint8_t, kRowStride> row{};
  for (int y = kPhysHeight - 1; ok && y >= 0; --y) {
    row.fill(0);
    const uint8_t *src = portraitGray.data() + static_cast<size_t>(y) * kPhysWidth;
    std::memcpy(row.data(), src, kPhysWidth);
    if (file.write(row.data(), kRowStride) != kRowStride) {
      ok = false;
    }
  }

  file.close();
  if (!ok) {
    Storage.remove(path);
    return false;
  }
  return true;
}

void flashScreenshotBorder() {
  std::lock_guard<std::mutex> lock(displayMutex);
  if (fbDev.fd < 0 || !fbDev.map || fbDev.bpp != 8) return;

  waitComplete(fbDev.marker);
  const uint8_t blackVal = fbDev.invertFbPolarity ? 255u : 0u;
  constexpr int kBorder = 8;

  // Draw crisp 8px black perimeter directly onto /dev/fb0 without altering portraitGray.
  for (int y = 0; y < kBorder; ++y) {
    std::memset(fbDev.map + static_cast<size_t>(y) * fbDev.lineLength, blackVal, kPhysWidth);
    std::memset(fbDev.map + static_cast<size_t>(kPhysHeight - 1 - y) * fbDev.lineLength, blackVal, kPhysWidth);
  }
  for (int y = kBorder; y < kPhysHeight - kBorder; ++y) {
    uint8_t *dst = fbDev.map + static_cast<size_t>(y) * fbDev.lineLength;
    std::memset(dst, blackVal, kBorder);
    std::memset(dst + kPhysWidth - kBorder, blackVal, kBorder);
  }

  mxcfb_update_data_mtk upd{};
  upd.update_region.width = static_cast<uint32_t>(kPhysWidth);
  upd.update_region.height = static_cast<uint32_t>(kPhysHeight);
  upd.waveform_mode = WAVEFORM_MODE_DU;
  upd.update_mode = UPDATE_MODE_PARTIAL;
  upd.update_marker = nextMarker();
  upd.temp = TEMP_USE_AMBIENT;
  upd.flags = EPDC_FLAG_FORCE_MONOCHROME;
  upd.hist_bw_waveform_mode = WAVEFORM_MODE_DU;
  upd.hist_gray_waveform_mode = WAVEFORM_MODE_DU;
  if (ioctl(fbDev.fd, MXCFB_SEND_UPDATE_MTK, &upd) == 0) {
    waitComplete(upd.update_marker);
  }
  usleep(220000);

  // Restore exact grayscale pixels from portraitGray.
  for (int y = 0; y < kPhysHeight; ++y) {
    const uint8_t *src = portraitGray.data() + static_cast<size_t>(y) * kPhysWidth;
    uint8_t *dst = fbDev.map + static_cast<size_t>(y) * fbDev.lineLength;
    if (fbDev.invertFbPolarity) {
      for (int x = 0; x < kPhysWidth; ++x) dst[x] = static_cast<uint8_t>(255 - src[x]);
    } else {
      std::memcpy(dst, src, kPhysWidth);
    }
  }
  upd.waveform_mode = WAVEFORM_MODE_GL16;
  upd.update_marker = nextMarker();
  upd.flags = 0;
  upd.hist_gray_waveform_mode = WAVEFORM_MODE_GL16;
  ioctl(fbDev.fd, MXCFB_SEND_UPDATE_MTK, &upd);
}

}  // namespace kindle3::display

HalDisplay::HalDisplay() { frameBufferStorage.fill(0xFF); }

HalDisplay::~HalDisplay() {
  std::lock_guard<std::mutex> lock(displayMutex);
  if (fbDev.map && fbDev.map != MAP_FAILED) {
    munmap(fbDev.map, fbDev.mapSize);
    fbDev.map = nullptr;
  }
  if (fbDev.fd >= 0) {
    close(fbDev.fd);
    fbDev.fd = -1;
  }
}

HalDisplay::Controller HalDisplay::getController() const { return BoardConfig::ACTIVE.displayController; }

const char *HalDisplay::controllerName() const { return "Kindle Paperwhite 5 MTK EPDC (1236x1648)"; }

void HalDisplay::begin() {
  std::lock_guard<std::mutex> lock(displayMutex);
  if (fbDev.initialized) return;
  fbDev.initialized = true;

  const char *fbPath = std::getenv("CROSSPOINT_PW5_FB");
  if (!fbPath || !*fbPath) fbPath = "/dev/fb0";

  fbDev.fd = open(fbPath, O_RDWR | O_CLOEXEC);
  if (fbDev.fd < 0) {
    std::fprintf(stderr, "[PW5-DISP] %s unavailable (running headless / PGM dump mode)\n", fbPath);
    return;
  }

  fb_var_screeninfo vinfo{};
  fb_fix_screeninfo finfo{};
  if (ioctl(fbDev.fd, FBIOGET_VSCREENINFO, &vinfo) == 0 && ioctl(fbDev.fd, FBIOGET_FSCREENINFO, &finfo) == 0) {
    fbDev.xres = static_cast<int>(vinfo.xres);
    fbDev.yres = static_cast<int>(vinfo.yres);
    fbDev.bpp = static_cast<int>(vinfo.bits_per_pixel);
    fbDev.lineLength = static_cast<int>(finfo.line_length);
    const size_t activeBytes = static_cast<size_t>(fbDev.lineLength) * fbDev.yres;
    const size_t pageAligned = (activeBytes + 4095u) & ~static_cast<size_t>(4095u);
    fbDev.mapSize = (finfo.smem_len > 0 && finfo.smem_len < pageAligned) ? finfo.smem_len : pageAligned;
    fbDev.invertFbPolarity = (vinfo.grayscale == GRAYSCALE_8BIT_INVERTED);
    std::fprintf(stderr,
                 "[PW5-DISP] vinfo: %ux%u (virt %ux%u) bpp=%u grayscale=%u rotate=%u finfo: stride=%u smem=%u\n",
                 vinfo.xres, vinfo.yres, vinfo.xres_virtual, vinfo.yres_virtual, vinfo.bits_per_pixel,
                 vinfo.grayscale, vinfo.rotate, finfo.line_length, finfo.smem_len);
  } else {
    fbDev.xres = kPhysWidth;
    fbDev.yres = kPhysHeight;
    fbDev.bpp = 8;
    fbDev.lineLength = kPhysWidth;
    fbDev.mapSize = (static_cast<size_t>(fbDev.lineLength) * fbDev.yres + 4095u) & ~static_cast<size_t>(4095u);
    fbDev.invertFbPolarity = false;
  }

  if (const char *pol = std::getenv("CROSSPOINT_PW5_FB_POLARITY"); pol && *pol) {
    fbDev.invertFbPolarity = (std::strcmp(pol, "inverted") == 0);
  }

  void *mapped = mmap(nullptr, fbDev.mapSize, PROT_READ | PROT_WRITE, MAP_SHARED, fbDev.fd, 0);
  if (mapped == MAP_FAILED) {
    std::fprintf(stderr, "[PW5-DISP] mmap(%s, %zu) failed; falling back to headless\n", fbPath, fbDev.mapSize);
    close(fbDev.fd);
    fbDev.fd = -1;
    return;
  }
  fbDev.map = static_cast<uint8_t *>(mapped);

  // Enable MTK fast-mode flag so partial updates are honored instead of silently promoted to REAGL.
  uint32_t mtkFlags = UPDATE_FLAGS_FAST_MODE | UPDATE_FLAGS_MODE_FAST_FLAG;
  if (ioctl(fbDev.fd, MXCFB_SET_UPDATE_FLAGS_MTK, &mtkFlags) != 0) {
    std::fprintf(stderr, "[PW5-DISP] MXCFB_SET_UPDATE_FLAGS_MTK(0x%08x) failed: errno=%d (%s)\n", mtkFlags, errno,
                 std::strerror(errno));
  } else {
    std::fprintf(stderr, "[PW5-DISP] MXCFB_SET_UPDATE_FLAGS_MTK(0x%08x) ok\n", mtkFlags);
  }

  std::fprintf(stderr, "[PW5-DISP] opened %s (%dx%d @ %dbpp, stride=%d, inverted=%d)\n", fbPath, fbDev.xres, fbDev.yres,
               fbDev.bpp, fbDev.lineLength, fbDev.invertFbPolarity ? 1 : 0);
}

void HalDisplay::begin(bool /*seamless*/) { begin(); }

void HalDisplay::clearScreen(uint8_t color) const {
  if (uint8_t *fb = getFrameBuffer()) {
    std::memset(fb, color, BUFFER_SIZE);
  }
  sim_screen_text::clear();
}

void HalDisplay::drawImage(const uint8_t *imageData, uint16_t x, uint16_t y, uint16_t w, uint16_t h, bool) const {
  uint8_t *fb = getFrameBuffer();
  if (!fb || !imageData) return;
  const uint16_t imageWidthBytes = w / 8;
  for (uint16_t row = 0; row < h; row++) {
    const uint16_t destY = y + row;
    if (destY >= DISPLAY_HEIGHT) break;
    const uint32_t destOffset = static_cast<uint32_t>(destY) * DISPLAY_WIDTH_BYTES + (x / 8);
    const uint32_t srcOffset = static_cast<uint32_t>(row) * imageWidthBytes;
    for (uint16_t col = 0; col < imageWidthBytes; col++) {
      if ((x / 8 + col) >= DISPLAY_WIDTH_BYTES) break;
      fb[destOffset + col] = imageData[srcOffset + col];
    }
  }
}

void HalDisplay::drawImageTransparent(const uint8_t *imageData, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                                      bool) const {
  uint8_t *fb = getFrameBuffer();
  if (!fb || !imageData) return;
  const uint16_t imageWidthBytes = w / 8;
  for (uint16_t row = 0; row < h; row++) {
    const uint16_t destY = y + row;
    if (destY >= DISPLAY_HEIGHT) break;
    const uint32_t destOffset = static_cast<uint32_t>(destY) * DISPLAY_WIDTH_BYTES + (x / 8);
    const uint32_t srcOffset = static_cast<uint32_t>(row) * imageWidthBytes;
    for (uint16_t col = 0; col < imageWidthBytes; col++) {
      if ((x / 8 + col) >= DISPLAY_WIDTH_BYTES) break;
      fb[destOffset + col] &= imageData[srcOffset + col];
    }
  }
}

void HalDisplay::setInverted(bool value) { inverted = value; }
bool HalDisplay::toggleInverted() {
  inverted = !inverted;
  return inverted;
}
bool HalDisplay::isInverted() const { return inverted; }

void HalDisplay::displayBuffer(RefreshMode mode, bool turnOffScreen) { refreshDisplay(mode, turnOffScreen); }

void HalDisplay::displayBufferAsync(RefreshMode mode) { refreshDisplay(mode, false); }

void HalDisplay::waitRefreshComplete() {
  std::lock_guard<std::mutex> lock(displayMutex);
  waitComplete(fbDev.marker);
}

bool HalDisplay::supportsAsyncRefresh() const { return false; }

void HalDisplay::displayWindow(int x, int y, int w, int h) {
  std::lock_guard<std::mutex> lock(displayMutex);
  const uint8_t *fb = getFrameBuffer();
  if (!fb) return;
  snapshotBwBase(fb);
  renderBwToPortrait(fb, inverted);
  // Map panel-memory rect (x, y, w, h) in 1648x1236 -> portrait (fbX, fbY) in 1236x1648.
  const int fbX1 = std::max(0, static_cast<int>(DISPLAY_HEIGHT) - (y + h));
  const int fbX2 = std::min(kPhysWidth, static_cast<int>(DISPLAY_HEIGHT) - y);
  const int fbY1 = std::max(0, x);
  const int fbY2 = std::min(kPhysHeight, x + w);
  blitPortraitToMxcFb(fbX1, fbY1, fbX2, fbY2, WAVEFORM_MODE_DU, false);
  sim_screen_text::flush();
}

void HalDisplay::refreshDisplay(RefreshMode mode, bool /*turnOffScreen*/) {
  std::lock_guard<std::mutex> lock(displayMutex);
  const uint8_t *fb = getFrameBuffer();
  if (!fb) return;
  snapshotBwBase(fb);
  renderBwToPortrait(fb, inverted);
  uint32_t wf = WAVEFORM_MODE_GL16;
  bool full = false;
  if (mode == FAST_REFRESH && !lastFrameHadGrayscale) {
    // Pure 1-bit B&W UI frames (Library/Settings scrolling) use fast DU (~120ms vs ~350ms GL16).
    wf = WAVEFORM_MODE_DU;
    full = false;
  } else {
    chooseWaveform(mode, wf, full);
  }
  blitPortraitToMxcFb(0, 0, kPhysWidth, kPhysHeight, wf, full);
  lastFrameHadGrayscale = false;
  sim_screen_text::flush();
}

void HalDisplay::presentIfNeeded() {}

bool HalDisplay::shouldQuit() const { return quitRequested.load(); }

void HalDisplay::deepSleep() {
  std::lock_guard<std::mutex> lock(displayMutex);
  waitComplete(fbDev.marker);
}

uint8_t *HalDisplay::getFrameBuffer() const {
  if (frameBufferLent) return nullptr;
  return frameBufferStorage.data();
}

uint8_t *HalDisplay::lendFrameBufferStorage(uint32_t *sizeOut) {
  if (sizeOut) *sizeOut = frameBufferLent ? 0 : BUFFER_SIZE;
  if (frameBufferLent) return nullptr;
  frameBufferLent = true;
  return frameBufferStorage.data();
}

void HalDisplay::returnFrameBufferStorage() {
  if (!frameBufferLent) return;
  frameBufferStorage.fill(0xFF);
  frameBufferLent = false;
}

HalDisplay::GrayscaleCapabilities HalDisplay::grayscaleCapabilities(GrayscaleMode mode) const {
  if (mode == GrayscaleMode::Absolute || mode == GrayscaleMode::Direct) {
    return {GrayscaleEncoding::AbsolutePlanes, GrayscaleBase::Combined, true, false, false};
  }
  return {GrayscaleEncoding::OverlayMasks, GrayscaleBase::Combined, true, false, false};
}

void HalDisplay::copyGrayscaleBuffers(const uint8_t *lsbBuffer, const uint8_t *msbBuffer) {
  copyGrayscaleLsbBuffers(lsbBuffer);
  copyGrayscaleMsbBuffers(msbBuffer);
}

void HalDisplay::displayGrayscaleBase(RefreshMode fallback, bool /*turnOffScreen*/) {
  std::lock_guard<std::mutex> lock(displayMutex);
  gsState.absolute = false;
  gsState.pendingRefreshMode = fallback;
  snapshotBwBase(getFrameBuffer());
}

bool HalDisplay::displayGrayscaleBase(GrayscaleMode mode, RefreshMode fallback, bool /*turnOffScreen*/) {
  if (!grayscaleCapabilities(mode).supported()) return false;
  std::lock_guard<std::mutex> lock(displayMutex);
  gsState.absolute = (mode != GrayscaleMode::Overlay);
  gsState.pendingRefreshMode = fallback;
  snapshotBwBase(getFrameBuffer());
  return true;
}

void HalDisplay::preconditionGrayscale() {}
void HalDisplay::preconditionGrayscale(uint16_t, uint16_t, uint16_t, uint16_t) {}

void HalDisplay::copyGrayscaleLsbBuffers(const uint8_t *lsbBuffer) {
  std::lock_guard<std::mutex> lock(displayMutex);
  copyPlane(gsState.lsbPlane, lsbBuffer, gsState.lsbValid);
}

void HalDisplay::copyGrayscaleMsbBuffers(const uint8_t *msbBuffer) {
  std::lock_guard<std::mutex> lock(displayMutex);
  copyPlane(gsState.msbPlane, msbBuffer, gsState.msbValid);
}

void HalDisplay::cleanupGrayscaleBuffers(const uint8_t *bwBuffer) {
  std::lock_guard<std::mutex> lock(displayMutex);
  if (bwBuffer) {
    snapshotBwBase(bwBuffer);
  } else {
    gsState.bwBaseValid = false;
    gsState.bwBase.fill(0);
    clearGrayscalePlanes();
  }
}

void HalDisplay::displayGrayBuffer(bool /*turnOffScreen*/, const unsigned char * /*lut*/, bool /*factoryMode*/) {
  std::lock_guard<std::mutex> lock(displayMutex);
  renderGrayToPortrait(inverted);
  uint32_t wf = WAVEFORM_MODE_GL16;
  bool full = false;
  if (gsState.pendingRefreshMode == FULL_REFRESH) {
    wf = WAVEFORM_MODE_GC16;
    full = true;
  } else if (gsState.pendingRefreshMode == HALF_REFRESH) {
    wf = WAVEFORM_MODE_GLR16;
    full = false;
  }
  blitPortraitToMxcFb(0, 0, kPhysWidth, kPhysHeight, wf, full);
  lastFrameHadGrayscale = true;
  gsState.pendingRefreshMode = FAST_REFRESH;
}

void HalDisplay::writeGrayscalePlaneStrip(bool lsbPlane, const uint8_t *rows, uint16_t yStart, uint16_t numRows) {
  if (!rows || numRows == 0 || yStart >= DISPLAY_HEIGHT) return;
  std::lock_guard<std::mutex> lock(displayMutex);
  const uint16_t rowsToCopy = (yStart + numRows > DISPLAY_HEIGHT) ? (DISPLAY_HEIGHT - yStart) : numRows;
  const size_t offset = static_cast<size_t>(yStart) * DISPLAY_WIDTH_BYTES;
  const size_t byteCount = static_cast<size_t>(rowsToCopy) * DISPLAY_WIDTH_BYTES;
  auto &plane = lsbPlane ? gsState.lsbPlane : gsState.msbPlane;
  std::memcpy(plane.data() + offset, rows, byteCount);
  if (lsbPlane) {
    gsState.lsbValid = true;
  } else {
    gsState.msbValid = true;
  }
}

bool HalDisplay::supportsStripGrayscale() const { return true; }
bool HalDisplay::supportsAsyncGrayscaleBase() const { return false; }
bool HalDisplay::combinesGrayscaleBase() const { return true; }

uint16_t HalDisplay::getDisplayWidth() const { return DISPLAY_WIDTH; }
uint16_t HalDisplay::getDisplayHeight() const { return DISPLAY_HEIGHT; }
uint16_t HalDisplay::getDisplayWidthBytes() const { return DISPLAY_WIDTH_BYTES; }
uint32_t HalDisplay::getBufferSize() const { return BUFFER_SIZE; }

HalDisplay display;
