#include "HalDisplay.h"

#include <HalStorage.h>

#include "EinkFb.h"
#include "Kindle3PageCache.h"
#include "Kindle3TextTone.h"
#include "SimScreenText.h"

#include <fcntl.h>
#include <linux/fb.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

std::atomic<bool> quitRequested{false};

namespace {

using namespace kindle3::einkfb;

// Kindle 3 physical portrait dimensions (600x800).
constexpr int kPhysWidth = HalDisplay::DISPLAY_HEIGHT;   // 600
constexpr int kPhysHeight = HalDisplay::DISPLAY_WIDTH;   // 800

// 8-bit grayscale levels for PGM capture and 8bpp fallback (255 = white, 0 = black).
constexpr uint8_t kGrayWhite = 255;
constexpr uint8_t kGrayLight = 192;
constexpr uint8_t kGrayDark = 96;
constexpr uint8_t kGrayBlack = 0;

// 4-bit Pearl grayscale levels before polarity inversion (15 = white, 0 = black).
// Lab126 einkfb polarity inverts nibbles (0x0 = white, 0xF = black).
constexpr uint8_t kNibbleWhite = 15;
constexpr uint8_t kNibbleLight = 11;
constexpr uint8_t kNibbleDark = 5;
constexpr uint8_t kNibbleBlack = 0;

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

struct EinkFbDevice {
  int fd = -1;
  uint8_t *map = nullptr;
  size_t mapSize = 0;
  int xres = kPhysWidth;
  int yres = kPhysHeight;
  int bpp = 4;
  int lineLength = kPhysWidth / 2;
  bool invertFbPolarity = true;  // Kindle 3 einkfb: 0x0 = white, 0xF = black
  bool initialized = false;
};

EinkFbDevice fbDev;

// Dedicated 1-slot worker thread for blocking FBIO_EINK_UPDATE_DISPLAY_AREA ioctls.
// Lets CrossPoint save progress.bin, run chapter prewarm, and poll page-turn buttons
// in parallel while the Broadsheet controller drives the e-ink glass (~400-500 ms).
struct AsyncRefreshWorker {
  std::mutex mtx;
  std::condition_variable cv;
  std::thread worker;
  bool started = false;
  bool stop = false;
  bool pending = false;
  bool busy = false;
  update_area_t area{};

  void ensureStarted() {
    if (started) return;
    started = true;
    worker = std::thread([this] { run(); });
  }

  void run() {
    std::unique_lock<std::mutex> lock(mtx);
    while (true) {
      cv.wait(lock, [this] { return stop || pending; });
      if (stop && !pending) break;
      const update_area_t job = area;
      pending = false;
      busy = true;
      lock.unlock();

      if (fbDev.fd >= 0) {
        update_area_t local = job;
#ifdef KINDLE_DX_NATIVE
        // Kindle DX (Linux 2.6.22 einkfb) only implements fx_update_partial (0) and
        // fx_update_full (1); fx_update_fast (2) and fx_update_slow (3) were added in 2.6.26
        // and cause 2.6.22 UPDATE_DISPLAY_AREA to reject or fall back slowly.
        if (local.which_fx == fx_update_fast) local.which_fx = fx_update_partial;
        if (local.which_fx == fx_update_slow) local.which_fx = fx_update_full;
        const bool isFullScreen =
            (local.x1 <= 0 && local.y1 <= 0 && local.x2 >= fbDev.xres && local.y2 >= fbDev.yres);
        if (isFullScreen) {
          ioctl(fbDev.fd, FBIO_EINK_UPDATE_DISPLAY, static_cast<unsigned long>(local.which_fx));
        } else if (ioctl(fbDev.fd, FBIO_EINK_UPDATE_DISPLAY_AREA, &local) != 0) {
          ioctl(fbDev.fd, FBIO_EINK_UPDATE_DISPLAY, static_cast<unsigned long>(local.which_fx));
        }
#else
        if (ioctl(fbDev.fd, FBIO_EINK_UPDATE_DISPLAY_AREA, &local) != 0) {
          ioctl(fbDev.fd, FBIO_EINK_UPDATE_DISPLAY, static_cast<unsigned long>(local.which_fx));
        }
#endif
      }

      lock.lock();
      busy = false;
      cv.notify_all();
    }
  }

  void waitIdle() {
    std::unique_lock<std::mutex> lock(mtx);
    cv.wait(lock, [this] { return !pending && !busy; });
  }

  void submit(const update_area_t &job, bool synchronous) {
    ensureStarted();
    {
      std::lock_guard<std::mutex> lock(mtx);
      area = job;
      pending = true;
    }
    cv.notify_one();
    if (synchronous) {
      waitIdle();
    }
  }

  void shutdown() {
    if (!started) return;
    {
      std::lock_guard<std::mutex> lock(mtx);
      stop = true;
    }
    cv.notify_one();
    if (worker.joinable()) worker.join();
    started = false;
    stop = false;
    pending = false;
    busy = false;
  }
};

std::mutex displayMutex;
GrayscaleState gsState;
std::array<uint8_t, HalDisplay::BUFFER_SIZE> frameBufferStorage{};
bool frameBufferLent = false;
AsyncRefreshWorker refreshWorker;
// Portrait 8-bit shadow buffer (600x800) populated only for PGM capture or 8bpp fallback.
std::array<uint8_t, kPhysWidth * kPhysHeight> portraitGray{};
// Cached DDR shadow buffers (4bpp packed: 240 KB on K3, 494 KB on DX).
// All blits & dirty-rect diffs operate purely in fast cacheable RAM (zero reads
// from uncached /dev/fb0 mmap), then burst-copy ONLY the dirty rows to fbDev.map.
alignas(32) std::array<uint8_t, static_cast<size_t>(kPhysWidth / 2) * kPhysHeight> curFb4{};
alignas(32) std::array<uint8_t, static_cast<size_t>(kPhysWidth / 2) * kPhysHeight> prevFb4{};
bool prevFb4Valid = false;
std::chrono::steady_clock::time_point lastGrayPageTurnTime{};
bool hasLastGrayPageTurnTime = false;
bool lastFrameWasFullBwUi = false;
std::atomic<int> dumpFrameCounter{0};

bool dumpRequested() {
  static const bool enabled = [] {
    const char *p = std::getenv("CROSSPOINT_K3_DUMP_FB");
    return p && *p;
  }();
  return enabled;
}

bool profileEnabled() {
  static const bool enabled = [] {
    const char *p = std::getenv("CROSSPOINT_K3_PROFILE");
    return p && p[0] == '1';
  }();
  return enabled;
}

inline uint8_t encodeNibble(uint8_t grayNibble) {
  return fbDev.invertFbPolarity ? static_cast<uint8_t>(0x0Fu - grayNibble) : grayNibble;
}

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

// Fast L1-cache-tiled B/W blitter into cached 4bpp RAM buffer.
// CrossPoint stores Portrait rotated 90 deg CCW (phyX = fbY, phyY = (W - 1) - fbX).
// Tiling byteCol in 4-byte chunks (32 output rows = ~13 KB on DX / ~9.6 KB on K3)
// keeps every vertical write 100% inside ARM1136's 16 KB L1 D-cache.
void packBwToFb4(const uint8_t *fb, bool invert, uint8_t *dstBase, int stride, int maxX, int copyH) {
  const uint8_t bgNib = encodeNibble(invert ? kNibbleBlack : kNibbleWhite);
  const uint8_t fgNib = encodeNibble(invert ? kNibbleWhite : kNibbleBlack);
  const uint8_t bgByte = static_cast<uint8_t>((bgNib << 4) | bgNib);
  std::memset(dstBase, bgByte, static_cast<size_t>(stride) * copyH);

  constexpr int kTileBytes = 4;  // 32 output rows per L1-resident tile
  for (int tileCol = 0; tileCol < HalDisplay::DISPLAY_WIDTH_BYTES; tileCol += kTileBytes) {
    const int colEnd = std::min(tileCol + kTileBytes, static_cast<int>(HalDisplay::DISPLAY_WIDTH_BYTES));
    for (int phyY = 0; phyY < HalDisplay::DISPLAY_HEIGHT; ++phyY) {
      const int fbX = (HalDisplay::DISPLAY_HEIGHT - 1) - phyY;
      if (fbX >= maxX) continue;
      const int dstColByte = fbX >> 1;
      const bool highNib = (fbX & 1) == 0;
      const uint8_t nibMask = highNib ? 0x0Fu : 0xF0u;
      const uint8_t fgShifted = highNib ? static_cast<uint8_t>(fgNib << 4) : fgNib;
      const uint8_t *srcRow = fb + static_cast<size_t>(phyY) * HalDisplay::DISPLAY_WIDTH_BYTES;

      for (int byteCol = tileCol; byteCol < colEnd; ++byteCol) {
        const uint8_t b = srcRow[byteCol];
        if (b == 0xFF) continue;
        const int baseFbY = byteCol << 3;
        uint8_t inv = static_cast<uint8_t>(~b);
        while (inv) {
          const int bit = __builtin_clz(static_cast<unsigned int>(inv)) - (sizeof(unsigned int) * 8 - 8);
          const int fbY = baseFbY + bit;
          if (fbY < copyH) {
            uint8_t &dst = dstBase[static_cast<size_t>(fbY) * stride + dstColByte];
            dst = static_cast<uint8_t>((dst & nibMask) | fgShifted);
          }
          inv &= static_cast<uint8_t>(~(0x80u >> bit));
        }
      }
    }
  }
}

void renderBwToCurFb4(const uint8_t *fb, bool invert) {
  constexpr int kStride = kPhysWidth / 2;
  packBwToFb4(fb, invert, curFb4.data(), kStride, kPhysWidth, kPhysHeight);
}

void packOverlayGrayToFb4(const uint8_t *bwBase, const uint8_t *lsbData, const uint8_t *msbData, bool invert,
                          uint8_t *dstBase, int stride, int maxX, int copyH) {
  uint8_t rawDark = kNibbleDark;
  uint8_t rawLight = kNibbleLight;
  kindle3::text_tone::textNibbleLevels(rawDark, rawLight);
  const uint8_t nBg = encodeNibble(invert ? kNibbleBlack : kNibbleWhite);
  const uint8_t nBlack = encodeNibble(invert ? kNibbleWhite : kNibbleBlack);
  const uint8_t nDark = encodeNibble(invert ? static_cast<uint8_t>(15 - rawDark) : rawDark);
  const uint8_t nLight = encodeNibble(invert ? static_cast<uint8_t>(15 - rawLight) : rawLight);
  // LUT indexed by (msb << 1) | lsb for ink pixels (bw bit == 0):
  //   00 -> Black, 01 -> Dark, 10 -> Light, 11 -> Dark
  const uint8_t lutLow[4] = {nBlack, nDark, nLight, nDark};
  const uint8_t lutHigh[4] = {static_cast<uint8_t>(nBlack << 4), static_cast<uint8_t>(nDark << 4),
                              static_cast<uint8_t>(nLight << 4), static_cast<uint8_t>(nDark << 4)};

  std::memset(dstBase, static_cast<uint8_t>((nBg << 4) | nBg), static_cast<size_t>(stride) * copyH);

  constexpr int kTileBytes = 4;  // 32 output rows per L1-resident tile
  for (int tileCol = 0; tileCol < HalDisplay::DISPLAY_WIDTH_BYTES; tileCol += kTileBytes) {
    const int colEnd = std::min(tileCol + kTileBytes, static_cast<int>(HalDisplay::DISPLAY_WIDTH_BYTES));
    for (int phyY = 0; phyY < HalDisplay::DISPLAY_HEIGHT; ++phyY) {
      const int fbX = (HalDisplay::DISPLAY_HEIGHT - 1) - phyY;
      if (fbX >= maxX) continue;
      const int dstColByte = fbX >> 1;
      const bool highNib = (fbX & 1) == 0;
      const uint8_t nibMask = highNib ? 0x0Fu : 0xF0u;
      const uint8_t *lut = highNib ? lutHigh : lutLow;

      const size_t rowOff = static_cast<size_t>(phyY) * HalDisplay::DISPLAY_WIDTH_BYTES;
      const uint8_t *bwRow = bwBase + rowOff;
      const uint8_t *lsbRow = lsbData ? (lsbData + rowOff) : nullptr;
      const uint8_t *msbRow = msbData ? (msbData + rowOff) : nullptr;

      for (int byteCol = tileCol; byteCol < colEnd; ++byteCol) {
        const uint8_t bwByte = bwRow[byteCol];
        if (bwByte == 0xFF) continue;  // All 8 pixels pure white (already filled)
        const uint8_t lsbByte = lsbRow ? lsbRow[byteCol] : 0;
        const uint8_t msbByte = msbRow ? msbRow[byteCol] : 0;
        const int baseFbY = byteCol << 3;
        uint8_t inkMask = static_cast<uint8_t>(~bwByte);
        while (inkMask) {
          const int bit = __builtin_clz(static_cast<unsigned int>(inkMask)) - (sizeof(unsigned int) * 8 - 8);
          const int fbY = baseFbY + bit;
          if (fbY < copyH) {
            const uint8_t m = static_cast<uint8_t>(0x80u >> bit);
            const uint8_t idx = static_cast<uint8_t>(((msbByte & m) ? 2 : 0) | ((lsbByte & m) ? 1 : 0));
            uint8_t &dst = dstBase[static_cast<size_t>(fbY) * stride + dstColByte];
            dst = static_cast<uint8_t>((dst & nibMask) | lut[idx]);
          }
          inkMask &= static_cast<uint8_t>(~(0x80u >> bit));
        }
      }
    }
  }
}

// Fast L1-cache-tiled 4-level grayscale blitter into cached RAM curFb4 (zero uncached fb reads).
void renderGrayToCurFb4(bool invert, bool forceBwSkim) {
  const uint8_t *bwBase = gsState.bwBaseValid ? gsState.bwBase.data() : frameBufferStorage.data();
  const uint8_t *lsbData = gsState.lsbValid ? gsState.lsbPlane.data() : nullptr;
  const uint8_t *msbData = gsState.msbValid ? gsState.msbPlane.data() : nullptr;
  constexpr int kStride = kPhysWidth / 2;
  uint8_t *dstBase = curFb4.data();

  if (!gsState.absolute) {
    if (forceBwSkim) {
      packBwToFb4(bwBase, invert, dstBase, kStride, kPhysWidth, kPhysHeight);
    } else {
      packOverlayGrayToFb4(bwBase, lsbData, msbData, invert, dstBase, kStride, kPhysWidth, kPhysHeight);
    }
    return;
  }

  // Absolute 2-bit plane mode (images / book covers):
  const uint8_t rawAbs[4] = {kNibbleBlack, kNibbleDark, kNibbleLight, kNibbleWhite};
  uint8_t absLow[4];
  uint8_t absHigh[4];
  for (int i = 0; i < 4; ++i) {
    const uint8_t n = encodeNibble(invert ? static_cast<uint8_t>(15 - rawAbs[i]) : rawAbs[i]);
    absLow[i] = n;
    absHigh[i] = static_cast<uint8_t>(n << 4);
  }
  const uint8_t whiteByte = static_cast<uint8_t>(absHigh[3] | absLow[3]);
  std::memset(dstBase, whiteByte, static_cast<size_t>(kStride) * kPhysHeight);

  constexpr int kTileBytes = 4;
  for (int tileCol = 0; tileCol < HalDisplay::DISPLAY_WIDTH_BYTES; tileCol += kTileBytes) {
    const int colEnd = std::min(tileCol + kTileBytes, static_cast<int>(HalDisplay::DISPLAY_WIDTH_BYTES));
    for (int phyY = 0; phyY < HalDisplay::DISPLAY_HEIGHT; ++phyY) {
      const int fbX = (HalDisplay::DISPLAY_HEIGHT - 1) - phyY;
      const int dstColByte = fbX >> 1;
      const bool highNib = (fbX & 1) == 0;
      const uint8_t nibMask = highNib ? 0x0Fu : 0xF0u;
      const uint8_t *lut = highNib ? absHigh : absLow;

      const size_t rowOff = static_cast<size_t>(phyY) * HalDisplay::DISPLAY_WIDTH_BYTES;
      const uint8_t *lsbRow = lsbData ? (lsbData + rowOff) : nullptr;
      const uint8_t *msbRow = msbData ? (msbData + rowOff) : nullptr;

      for (int byteCol = tileCol; byteCol < colEnd; ++byteCol) {
        const uint8_t lsbByte = lsbRow ? lsbRow[byteCol] : 0;
        const uint8_t msbByte = msbRow ? msbRow[byteCol] : 0;
        if ((lsbByte & msbByte) == 0xFF) continue;  // All 8 pixels pure white (3)
        const int baseFbY = byteCol << 3;
        for (int bit = 0; bit < 8; ++bit) {
          const int fbY = baseFbY + bit;
          if (fbY >= kPhysHeight) break;
          const uint8_t m = static_cast<uint8_t>(0x80u >> bit);
          const uint8_t val = static_cast<uint8_t>(((lsbByte & m) ? 1 : 0) | ((msbByte & m) ? 2 : 0));
          if (val == 3) continue;
          uint8_t &dst = dstBase[static_cast<size_t>(fbY) * kStride + dstColByte];
          dst = static_cast<uint8_t>((dst & nibMask) | lut[val]);
        }
      }
    }
  }
}

// Row-major sequential portraitGray composition (used only for PGM dumps or 8bpp fallback).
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
        if (fbY < kPhysHeight) dstBase[static_cast<size_t>(fbY) * kPhysWidth + fbX] = fg;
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
    uint8_t rawDark = kGrayDark;
    uint8_t rawLight = kGrayLight;
    kindle3::text_tone::textGrayLevels(rawDark, rawLight);
    const uint8_t bg = invert ? kGrayBlack : kGrayWhite;
    const uint8_t cBlack = invert ? kGrayWhite : kGrayBlack;
    const uint8_t cDark = invert ? static_cast<uint8_t>(255 - rawDark) : rawDark;
    const uint8_t cLight = invert ? static_cast<uint8_t>(255 - rawLight) : rawLight;
    const uint8_t lut[4] = {cBlack, cDark, cLight, cDark};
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
            const uint8_t idx = static_cast<uint8_t>(((msbByte & m) ? 2 : 0) | ((lsbByte & m) ? 1 : 0));
            dstBase[static_cast<size_t>(fbY) * kPhysWidth + fbX] = lut[idx];
          }
          inkMask &= static_cast<uint8_t>(~(0x80u >> bit));
        }
      }
    }
    return;
  }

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
  if (!dumpRequested()) return;
  const char *prefix = std::getenv("CROSSPOINT_K3_DUMP_FB");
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

void submitFbUpdate(int x1, int y1, int x2, int y2, fx_type fx, bool synchronous) {
  if (fbDev.fd < 0 || !fbDev.map) return;

  x1 = std::max(0, std::min(x1, fbDev.xres));
  y1 = std::max(0, std::min(y1, fbDev.yres));
  x2 = std::max(x1, std::min(x2, fbDev.xres));
  y2 = std::max(y1, std::min(y2, fbDev.yres));
  if (x1 >= x2 || y1 >= y2) return;

  update_area_t area{};
  area.x1 = x1;
  area.y1 = y1;
  area.x2 = x2;
  area.y2 = y2;
  area.which_fx = fx;
  area.buffer = nullptr;
  refreshWorker.submit(area, synchronous);
}

void copyPortraitToFbDev(int x1, int y1, int x2, int y2) {
  if (fbDev.fd < 0 || !fbDev.map) return;
  const int copyW = std::min(x2, kPhysWidth);
  const int copyH = std::min(y2, kPhysHeight);
  if (fbDev.bpp == 4) {
    const int xStartEven = x1 & ~1;
    for (int y = y1; y < copyH; ++y) {
      const uint8_t *src = portraitGray.data() + y * kPhysWidth;
      uint8_t *dst = fbDev.map + y * fbDev.lineLength;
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
  } else if (fbDev.bpp == 8) {
    for (int y = y1; y < copyH; ++y) {
      const uint8_t *src = portraitGray.data() + y * kPhysWidth;
      uint8_t *dst = fbDev.map + y * fbDev.lineLength;
      for (int x = x1; x < copyW; ++x) {
        dst[x] = fbDev.invertFbPolarity ? static_cast<uint8_t>(255 - src[x]) : src[x];
      }
    }
  }
}

bool skipSplashEnabled() {
  static const bool enabled = [] {
    const char *p = std::getenv("CROSSPOINT_K3_SKIP_SPLASH");
    return p && p[0] == '1';
  }();
  return enabled;
}

// Compute tight 8-pixel-aligned dirty bounding box between cached srcFb4 and cached prevFb4
// using 32-bit word comparisons (~0.3 ms, ZERO reads from uncached /dev/fb0), sync prevFb4,
// and return false if zero pixels changed.
bool computeDirtyRectAndSync(const uint8_t *srcFb4, int &x1, int &y1, int &x2, int &y2, fx_type &fx) {
  constexpr int kStride = kPhysWidth / 2;
  constexpr int kWordsPerRow = kStride / 4;
  if (!srcFb4 || !fbDev.map || fbDev.bpp != 4 || fbDev.lineLength != kStride) {
    return true;
  }

  // On splash-free Native Boot, promote the very first frame to fx_update_full so the
  // Amazon tree boot screen & progress bar are wiped 100% cleanly on first paint.
  if (!prevFb4Valid && skipSplashEnabled() && fx != fx_update_slow) {
    fx = fx_update_full;
  }

  // Full / slow flashes must always update the entire panel and re-sync the shadow.
  if (fx == fx_update_full || fx == fx_update_slow || !prevFb4Valid) {
    std::memcpy(prevFb4.data(), srcFb4, prevFb4.size());
    prevFb4Valid = true;
    x1 = 0;
    y1 = 0;
    x2 = kPhysWidth;
    y2 = kPhysHeight;
    return true;
  }

  const int scanY1 = std::max(0, std::min(y1, kPhysHeight));
  const int scanY2 = std::max(scanY1, std::min(y2, kPhysHeight));
  int minY = kPhysHeight;
  int maxY = -1;
  int minWord = kWordsPerRow;
  int maxWord = -1;

  for (int y = scanY1; y < scanY2; ++y) {
    const auto *curRow = reinterpret_cast<const uint32_t *>(srcFb4 + static_cast<size_t>(y) * kStride);
    auto *prevRow = reinterpret_cast<uint32_t *>(prevFb4.data() + static_cast<size_t>(y) * kStride);
    int rowFirst = -1;
    int rowLast = -1;
    for (int w = 0; w < kWordsPerRow; ++w) {
      if (curRow[w] != prevRow[w]) {
        if (rowFirst < 0) rowFirst = w;
        rowLast = w;
        prevRow[w] = curRow[w];
      }
    }
    if (rowFirst >= 0) {
      if (y < minY) minY = y;
      maxY = y;
      if (rowFirst < minWord) minWord = rowFirst;
      if (rowLast > maxWord) maxWord = rowLast;
    }
  }

  if (maxY < minY) {
    return false;  // Identical frame: skip e-ink refresh completely!
  }

  // Each 32-bit word spans 4 bytes = 8 pixels at 4bpp (guarantees Broadsheet DMA alignment).
  const int dx1 = std::max(x1, minWord * 8);
  const int dx2 = std::min(x2, std::min(kPhysWidth, (maxWord + 1) * 8));
  x1 = dx1;
  y1 = minY;
  x2 = dx2;
  y2 = maxY + 1;
  return x1 < x2 && y1 < y2;
}

// Write-only burst copy of only the dirty rows [y1..y2) from cached RAM -> uncached /dev/fb0.
void flushDirtyRowsToFbDev(const uint8_t *srcFb4, int y1, int y2) {
  if (!fbDev.map || !srcFb4) return;
  constexpr int kStride = kPhysWidth / 2;
  const int cy1 = std::max(0, std::min(y1, kPhysHeight));
  const int cy2 = std::max(cy1, std::min(y2, kPhysHeight));
  if (cy1 >= cy2) return;
  const size_t offset = static_cast<size_t>(cy1) * kStride;
  const size_t bytes = static_cast<size_t>(cy2 - cy1) * kStride;
  std::memcpy(fbDev.map + offset, srcFb4 + offset, bytes);
}

void presentBwFrame(const uint8_t *fb, bool invert, int x1, int y1, int x2, int y2, fx_type fx, bool synchronous) {
  const auto t0 = profileEnabled() ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
  const bool fastFb4 = (fbDev.fd >= 0 && fbDev.map && fbDev.bpp == 4 && fbDev.lineLength == (kPhysWidth / 2) &&
                        !dumpRequested());

  if (fastFb4) {
    // Render & dirty-diff purely in cached DDR RAM while previous e-ink ioctl finishes!
    renderBwToCurFb4(fb, invert);
    if (!computeDirtyRectAndSync(curFb4.data(), x1, y1, x2, y2, fx)) {
      return;
    }
    refreshWorker.waitIdle();
    flushDirtyRowsToFbDev(curFb4.data(), y1, y2);
  } else {
    refreshWorker.waitIdle();
    renderBwToPortrait(fb, invert);
    dumpPortraitPgmIfRequested();
    copyPortraitToFbDev(x1, y1, x2, y2);
  }

  // Only mark full-screen UI screens (Home/Library/Settings/Chapters, >= 40% height)
  // for a clean return-to-book flash; keep small popups/toasts/Aa previews instant.
  if ((y2 - y1) >= (kPhysHeight * 2 / 5)) {
    lastFrameWasFullBwUi = true;
  }
  submitFbUpdate(x1, y1, x2, y2, fx, synchronous);
  if (profileEnabled()) {
    const auto dt =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    std::fprintf(stderr, "[K3-DISP] bw fx=%d rect=(%d,%d)-(%d,%d) sync=%d blit+submit=%lldms\n", static_cast<int>(fx),
                 x1, y1, x2, y2, synchronous ? 1 : 0, static_cast<long long>(dt));
  }
}

// Track rapid page-flip skimming:
//   - Kindle 3 (2.6.26): switches to hardware DU (fx_update_fast, ~220 ms) within 650 ms
//   - Kindle DX (2.6.22): quantizes to pure 1-bit B&W so Broadsheet auto-engages hardware
//     MU (~250 ms vs ~650 ms GU/GC16) within 700 ms; normal reading stays crisp 4-level AA.
bool checkAndMarkRapidPageTurn(int windowMs) {
  const auto now = std::chrono::steady_clock::now();
  bool rapid = false;
  if (hasLastGrayPageTurnTime) {
    const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastGrayPageTurnTime).count();
    if (elapsedMs >= 0 && elapsedMs < windowMs) {
      rapid = true;
    }
  }
  lastGrayPageTurnTime = now;
  hasLastGrayPageTurnTime = true;
  return rapid;
}

fx_type applyAdaptiveSkimFx(fx_type fx, bool rapidTurn) {
#ifdef KINDLE_DX_NATIVE
  (void)rapidTurn;
  return fx;
#else
  if (fx == fx_update_partial && rapidTurn) {
    return fx_update_fast;
  }
  return fx;
#endif
}

void presentGrayFrame(bool invert, fx_type fx, bool synchronous) {
  const auto t0 = profileEnabled() ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
  const bool rapidTurn = checkAndMarkRapidPageTurn(700);
#ifdef KINDLE_DX_NATIVE
  if (lastFrameWasFullBwUi && fx == fx_update_partial) {
    fx = fx_update_full;
  }
  const bool dxBwSkim = (fx == fx_update_partial && rapidTurn && !gsState.absolute);
#else
  const bool dxBwSkim = false;
#endif
  lastFrameWasFullBwUi = false;
  fx = applyAdaptiveSkimFx(fx, rapidTurn);

  int x1 = 0, y1 = 0, x2 = kPhysWidth, y2 = kPhysHeight;
  const bool fastFb4 = (fbDev.fd >= 0 && fbDev.map && fbDev.bpp == 4 && fbDev.lineLength == (kPhysWidth / 2) &&
                        !dumpRequested());

  if (fastFb4) {
    // Render & dirty-diff in cached DDR RAM in parallel with previous e-ink refresh!
    renderGrayToCurFb4(invert, dxBwSkim);
    if (!computeDirtyRectAndSync(curFb4.data(), x1, y1, x2, y2, fx)) {
      return;
    }
    refreshWorker.waitIdle();
    flushDirtyRowsToFbDev(curFb4.data(), y1, y2);
  } else {
    refreshWorker.waitIdle();
    renderGrayToPortrait(invert);
    dumpPortraitPgmIfRequested();
    copyPortraitToFbDev(0, 0, kPhysWidth, kPhysHeight);
  }

  submitFbUpdate(x1, y1, x2, y2, fx, synchronous);
  if (profileEnabled()) {
    const auto dt =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    std::fprintf(stderr, "[K3-DISP] gray skim=%d fx=%d rect=(%d,%d)-(%d,%d) sync=%d blit+submit=%lldms\n",
                 dxBwSkim ? 1 : 0, static_cast<int>(fx), x1, y1, x2, y2, synchronous ? 1 : 0,
                 static_cast<long long>(dt));
  }
}

fx_type refreshModeToFx(HalDisplay::RefreshMode mode) {
  switch (mode) {
    case HalDisplay::FULL_REFRESH:
    case HalDisplay::HALF_REFRESH:
      // fx_update_full (1) is faster than fx_update_slow (3) whenever page contents
      // changed; forceFullRefresh() uses fx_update_slow (3) for same-frame clears.
      return fx_update_full;
    case HalDisplay::FAST_REFRESH:
    default:
      return fx_update_partial;
  }
}

#ifdef KINDLE_DX_NATIVE
// Guarantee a full-screen flashing GC16 refresh on Kindle DX (Linux 2.6.22 einkfb).
// 2.6.22 einkfb skips FBIO_EINK_UPDATE_DISPLAY(fx_update_full) whenever skip_buffers_equal
// sees fb == vfb. Earlier code flipped lastIdx and immediately reverted it, which left
// vfb[lastIdx] == (orig ^ 1) so the next press matched vfb and was silently skipped.
// Here we: (1) disable skip_buffers_equal around the ioctl, (2) permanently toggle the
// invisible bottom-right 1-bit pixel without reverting (keeping prevFb4 synced), and
// (3) msync before issuing synchronous FBIO_EINK_UPDATE_DISPLAY(fx_update_full).
void writeDxSkipBuffersEqual(const char *val) {
  if (FILE *f = std::fopen("/sys/devices/platform/eink_fb.0/skip_buffers_equal", "w")) {
    std::fputs(val, f);
    std::fclose(f);
  }
}

void dxGuaranteedFullFlash() {
  if (fbDev.fd < 0 || !fbDev.map || fbDev.lineLength <= 0 || fbDev.yres <= 0) return;
  const size_t fbBytes = static_cast<size_t>(fbDev.lineLength) * static_cast<size_t>(fbDev.yres);
  const size_t lastIdx = fbBytes - 1;
  const uint8_t nextByte = static_cast<uint8_t>(fbDev.map[lastIdx] ^ 0x01u);
  fbDev.map[lastIdx] = nextByte;
  if (prevFb4Valid && lastIdx < prevFb4.size()) {
    prevFb4[lastIdx] = nextByte;
  }
  msync(fbDev.map, fbBytes, MS_SYNC);
  writeDxSkipBuffersEqual("0\n");
  ioctl(fbDev.fd, FBIO_EINK_UPDATE_DISPLAY, static_cast<unsigned long>(fx_update_full));
  writeDxSkipBuffersEqual("1\n");
}
#endif

}  // namespace

namespace kindle3::display {
void forceFullRefresh() {
  std::lock_guard<std::mutex> lock(displayMutex);
  refreshWorker.waitIdle();
#ifdef KINDLE_DX_NATIVE
  std::fprintf(stderr, "[DX-DISP] manual full screen refresh (guaranteed fx_update_full)\n");
  dxGuaranteedFullFlash();
#else
  std::fprintf(stderr, "[K3-DISP] manual full screen refresh (fx_update_slow)\n");
  submitFbUpdate(0, 0, kPhysWidth, kPhysHeight, fx_update_slow, true);
#endif
}

void packPlanesToFb4(const uint8_t *bwBuf, const uint8_t *lsbBuf, const uint8_t *msbBuf, bool isGrayscale,
                     bool invert, uint8_t *dstFb4) {
  if (!bwBuf || !dstFb4) return;
  constexpr int kStride = kPhysWidth / 2;
  if (isGrayscale) {
    packOverlayGrayToFb4(bwBuf, lsbBuf, msbBuf, invert, dstFb4, kStride, kPhysWidth, kPhysHeight);
  } else {
    packBwToFb4(bwBuf, invert, dstFb4, kStride, kPhysWidth, kPhysHeight);
  }
}

bool snapshotCurrentFb4(uint8_t *dstFb4, uint8_t *dstBwFb) {
  if (!dstFb4 || !dstBwFb) return false;
  std::lock_guard<std::mutex> lock(displayMutex);
  if (fbDev.fd < 0 || !fbDev.map || fbDev.bpp != 4 || fbDev.lineLength != (kPhysWidth / 2) || dumpRequested()) {
    return false;
  }
  // Copy from fast cached DDR shadow (zero uncached reads from /dev/fb0).
  const uint8_t *src = prevFb4Valid ? prevFb4.data() : fbDev.map;
  std::memcpy(dstFb4, src, static_cast<size_t>(kPhysWidth / 2) * kPhysHeight);
  std::memcpy(dstBwFb, frameBufferStorage.data(), HalDisplay::BUFFER_SIZE);
  return true;
}

bool presentCachedFrame(const uint8_t *srcFb4, const uint8_t *srcBwFb, bool isGrayscale,
                        HalDisplay::RefreshMode mode) {
  if (!srcFb4 || !srcBwFb) return false;
  std::lock_guard<std::mutex> lock(displayMutex);
  if (fbDev.fd < 0 || !fbDev.map || fbDev.bpp != 4 || fbDev.lineLength != (kPhysWidth / 2) || dumpRequested()) {
    return false;
  }
  const auto t0 = profileEnabled() ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};

  // Keep logical BW framebuffer synchronized so overlays/toolbar/screenshots see the exact page.
  std::memcpy(frameBufferStorage.data(), srcBwFb, HalDisplay::BUFFER_SIZE);
  snapshotBwBase(srcBwFb);

  fx_type fx =
      (mode == HalDisplay::FULL_REFRESH || mode == HalDisplay::HALF_REFRESH)
          ? fx_update_full
          : (isGrayscale ? fx_update_partial : fx_update_fast);
  const bool rapidTurn = isGrayscale && checkAndMarkRapidPageTurn(700);
#ifdef KINDLE_DX_NATIVE
  if (lastFrameWasFullBwUi && fx == fx_update_partial) {
    fx = fx_update_full;
  }
  const bool dxBwSkim = (isGrayscale && fx == fx_update_partial && rapidTurn);
#else
  const bool dxBwSkim = false;
#endif
  lastFrameWasFullBwUi = false;
  if (isGrayscale) {
    fx = applyAdaptiveSkimFx(fx, rapidTurn);
  }

  const uint8_t *presentSrc = srcFb4;
  if (dxBwSkim) {
    // Rapid-flipping on DX: pack pure 1-bit B&W into cached curFb4 so Broadsheet engages ~250ms MU.
    renderBwToCurFb4(srcBwFb, ::display.isInverted());
    presentSrc = curFb4.data();
  }

  int x1 = 0, y1 = 0, x2 = kPhysWidth, y2 = kPhysHeight;
  if (!computeDirtyRectAndSync(presentSrc, x1, y1, x2, y2, fx)) {
    return true;
  }
  refreshWorker.waitIdle();
  flushDirtyRowsToFbDev(presentSrc, y1, y2);

  const bool syncWait = (mode == HalDisplay::FULL_REFRESH);
  submitFbUpdate(x1, y1, x2, y2, fx, syncWait);
  sim_screen_text::flush();

  if (profileEnabled()) {
    const auto dt =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    std::fprintf(stderr, "[K3-DISP] CACHED-HIT gray=%d skim=%d fx=%d rect=(%d,%d)-(%d,%d) blit+submit=%lldms\n",
                 isGrayscale ? 1 : 0, dxBwSkim ? 1 : 0, static_cast<int>(fx), x1, y1, x2, y2,
                 static_cast<long long>(dt));
  }
  return true;
}

// Instant post-sleep restore: blits pre-sleep 240 KB 4bpp page back to /dev/fb0 in ~0.4ms
// with a clean full-screen refresh (or skips ioctl if Quick Resume left screen unchanged).
bool restorePostSleepFb4(const uint8_t *srcFb4, const uint8_t *srcBwFb) {
  if (!srcFb4 || !srcBwFb) return false;
  std::lock_guard<std::mutex> lock(displayMutex);
  if (fbDev.fd < 0 || !fbDev.map || fbDev.bpp != 4 || fbDev.lineLength != (kPhysWidth / 2)) {
    return false;
  }
  refreshWorker.waitIdle();
  std::memcpy(frameBufferStorage.data(), srcBwFb, HalDisplay::BUFFER_SIZE);
  snapshotBwBase(srcBwFb);
  std::memcpy(fbDev.map, srcFb4, prevFb4.size());
  std::memcpy(prevFb4.data(), srcFb4, prevFb4.size());
  prevFb4Valid = true;
  hasLastGrayPageTurnTime = false;
  msync(fbDev.map, prevFb4.size(), MS_SYNC);
#ifdef KINDLE_DX_NATIVE
  // Guaranteed full-screen GC16 flash on Kindle DX (bypasses skip_buffers_equal).
  dxGuaranteedFullFlash();
#else
  // Guaranteed full-screen black/white GC16 flash on Kindle 3 (fx_update_slow clears
  // any screensaver ghosting/watermark left on the panel during sleep). Retry briefly
  // if einkfb is still waking its hardware power rail right after resume.
  update_area_t area{};
  area.x1 = 0;
  area.y1 = 0;
  area.x2 = kPhysWidth;
  area.y2 = kPhysHeight;
  area.which_fx = fx_update_slow;
  area.buffer = nullptr;
  bool flashed = false;
  for (int attempt = 0; attempt < 4; ++attempt) {
    if (ioctl(fbDev.fd, FBIO_EINK_UPDATE_DISPLAY_AREA, &area) == 0) {
      flashed = true;
      break;
    }
    usleep(120000);
    std::memcpy(fbDev.map, srcFb4, prevFb4.size());
    msync(fbDev.map, prevFb4.size(), MS_SYNC);
  }
  if (!flashed) {
    ioctl(fbDev.fd, FBIO_EINK_UPDATE_DISPLAY, static_cast<unsigned long>(fx_update_full));
  }
#endif
  return true;
}

bool saveGrayscaleScreenshotBmp(const char *path) {
  if (!path || !*path) return false;
  std::lock_guard<std::mutex> lock(displayMutex);
  refreshWorker.waitIdle();

  const bool useFb4 = prevFb4Valid;
  const bool invPol = fbDev.invertFbPolarity;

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
  putU32(38, 2835u);    // ~72 DPI X
  putU32(42, 2835u);    // ~72 DPI Y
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
  constexpr int kFb4Stride = kPhysWidth / 2;
  for (int y = kPhysHeight - 1; ok && y >= 0; --y) {
    row.fill(0);
    if (useFb4) {
      const uint8_t *src = prevFb4.data() + static_cast<size_t>(y) * kFb4Stride;
      for (int x = 0; x < kPhysWidth; x += 2) {
        const uint8_t b = src[x >> 1];
        uint8_t p0 = static_cast<uint8_t>((b >> 4) & 0x0Fu);
        uint8_t p1 = static_cast<uint8_t>(b & 0x0Fu);
        if (invPol) {
          p0 = static_cast<uint8_t>(0x0Fu - p0);
          p1 = static_cast<uint8_t>(0x0Fu - p1);
        }
        row[x] = static_cast<uint8_t>(p0 * 17u);
        if (x + 1 < kPhysWidth) row[x + 1] = static_cast<uint8_t>(p1 * 17u);
      }
    } else {
      const uint8_t *src = portraitGray.data() + static_cast<size_t>(y) * kPhysWidth;
      std::memcpy(row.data(), src, kPhysWidth);
    }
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
  if (fbDev.fd < 0 || !fbDev.map || fbDev.bpp != 4 || !prevFb4Valid) return;
  constexpr int kStride = kPhysWidth / 2;
  if (fbDev.lineLength != kStride) return;
  refreshWorker.waitIdle();

  const uint8_t blackNib = encodeNibble(kNibbleBlack);
  const uint8_t blackByte = static_cast<uint8_t>((blackNib << 4) | blackNib);
  constexpr int kBorder = 4;

  // Draw crisp 4px black perimeter directly onto /dev/fb0 without altering prevFb4.
  for (int y = 0; y < kBorder; ++y) {
    std::memset(fbDev.map + static_cast<size_t>(y) * kStride, blackByte, kStride);
    std::memset(fbDev.map + static_cast<size_t>(kPhysHeight - 1 - y) * kStride, blackByte, kStride);
  }
  for (int y = kBorder; y < kPhysHeight - kBorder; ++y) {
    uint8_t *dst = fbDev.map + static_cast<size_t>(y) * kStride;
    dst[0] = blackByte;
    dst[1] = blackByte;
    dst[kStride - 2] = blackByte;
    dst[kStride - 1] = blackByte;
  }
  submitFbUpdate(0, 0, kPhysWidth, kPhysHeight, fx_update_partial, true);
  usleep(280000);

  // Restore exact 16-level grayscale frame from prevFb4.
  std::memcpy(fbDev.map, prevFb4.data(), prevFb4.size());
  submitFbUpdate(0, 0, kPhysWidth, kPhysHeight, fx_update_partial, true);
}
}  // namespace kindle3::display

HalDisplay::HalDisplay() { frameBufferStorage.fill(0xFF); }

HalDisplay::~HalDisplay() {
  refreshWorker.shutdown();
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

const char *HalDisplay::controllerName() const {
#ifdef KINDLE_DX_NATIVE
  return "KindleDX einkfb (824x1200 4bpp)";
#else
  return "Kindle3 einkfb (600x800 4bpp)";
#endif
}

void HalDisplay::begin() {
  std::lock_guard<std::mutex> lock(displayMutex);
  if (fbDev.initialized) return;
  fbDev.initialized = true;

  const char *fbPath = std::getenv("CROSSPOINT_K3_FB");
  if (!fbPath || !*fbPath) fbPath = "/dev/fb0";

  if (const char *pol = std::getenv("CROSSPOINT_K3_FB_POLARITY"); pol && *pol) {
    fbDev.invertFbPolarity = (std::strcmp(pol, "normal") != 0);
  }

  fbDev.fd = open(fbPath, O_RDWR | O_CLOEXEC);
  if (fbDev.fd < 0) {
    std::fprintf(stderr, "[K3-DISP] %s unavailable (running headless / PGM dump mode)\n", fbPath);
    return;
  }

  fb_var_screeninfo vinfo{};
  fb_fix_screeninfo finfo{};
  if (ioctl(fbDev.fd, FBIOGET_VSCREENINFO, &vinfo) == 0 && ioctl(fbDev.fd, FBIOGET_FSCREENINFO, &finfo) == 0) {
    fbDev.xres = static_cast<int>(vinfo.xres);
    fbDev.yres = static_cast<int>(vinfo.yres);
    fbDev.bpp = static_cast<int>(vinfo.bits_per_pixel);
    fbDev.lineLength = static_cast<int>(finfo.line_length);
    fbDev.mapSize = finfo.smem_len > 0 ? finfo.smem_len : static_cast<size_t>(fbDev.lineLength) * fbDev.yres;
  } else {
    fbDev.xres = kPhysWidth;
    fbDev.yres = kPhysHeight;
    fbDev.bpp = 4;
    fbDev.lineLength = kPhysWidth / 2;
    fbDev.mapSize = static_cast<size_t>(fbDev.lineLength) * fbDev.yres;
  }

  void *mapped = mmap(nullptr, fbDev.mapSize, PROT_READ | PROT_WRITE, MAP_SHARED, fbDev.fd, 0);
  if (mapped == MAP_FAILED) {
    std::fprintf(stderr, "[K3-DISP] mmap(%s, %zu) failed; falling back to headless\n", fbPath, fbDev.mapSize);
    close(fbDev.fd);
    fbDev.fd = -1;
    return;
  }
  fbDev.map = static_cast<uint8_t *>(mapped);
  std::fprintf(stderr, "[K3-DISP] opened %s (%dx%d @ %dbpp, stride=%d)\n", fbPath, fbDev.xres, fbDev.yres, fbDev.bpp,
               fbDev.lineLength);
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
  const size_t imageWidthBytes = static_cast<size_t>(w) / 8;
  for (uint16_t row = 0; row < h; row++) {
    const uint16_t destY = y + row;
    if (destY >= DISPLAY_HEIGHT) break;
    const size_t destOffset = static_cast<size_t>(destY) * DISPLAY_WIDTH_BYTES + (static_cast<size_t>(x) / 8);
    const size_t srcOffset = static_cast<size_t>(row) * imageWidthBytes;
    for (size_t col = 0; col < imageWidthBytes; col++) {
      if ((static_cast<size_t>(x) / 8 + col) >= DISPLAY_WIDTH_BYTES) break;
      fb[destOffset + col] = imageData[srcOffset + col];
    }
  }
}

void HalDisplay::drawImageTransparent(const uint8_t *imageData, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                                      bool) const {
  uint8_t *fb = getFrameBuffer();
  if (!fb || !imageData) return;
  const size_t imageWidthBytes = static_cast<size_t>(w) / 8;
  for (uint16_t row = 0; row < h; row++) {
    const uint16_t destY = y + row;
    if (destY >= DISPLAY_HEIGHT) break;
    const size_t destOffset = static_cast<size_t>(destY) * DISPLAY_WIDTH_BYTES + (static_cast<size_t>(x) / 8);
    const size_t srcOffset = static_cast<size_t>(row) * imageWidthBytes;
    for (size_t col = 0; col < imageWidthBytes; col++) {
      if ((static_cast<size_t>(x) / 8 + col) >= DISPLAY_WIDTH_BYTES) break;
      fb[destOffset + col] &= imageData[srcOffset + col];
    }
  }
}

void HalDisplay::setInverted(bool value) {
  if (inverted != value) kindle3::page_cache::invalidate();
  inverted = value;
}
bool HalDisplay::toggleInverted() {
  inverted = !inverted;
  kindle3::page_cache::invalidate();
  return inverted;
}
bool HalDisplay::isInverted() const { return inverted; }

void HalDisplay::displayBuffer(RefreshMode mode, bool turnOffScreen) { refreshDisplay(mode, turnOffScreen); }

void HalDisplay::displayBufferAsync(RefreshMode mode) { refreshDisplay(mode, false); }

void HalDisplay::waitRefreshComplete() { refreshWorker.waitIdle(); }

bool HalDisplay::supportsAsyncRefresh() const { return false; }

void HalDisplay::displayWindow(int x, int y, int w, int h) {
  std::lock_guard<std::mutex> lock(displayMutex);
  const uint8_t *fb = getFrameBuffer();
  if (!fb) return;
  snapshotBwBase(fb);
  // Map panel-memory rect (x, y, w, h) in 800x600 -> portrait (fbX, fbY) in 600x800.
  const int fbX1 = std::max(0, static_cast<int>(DISPLAY_HEIGHT) - (y + h));
  const int fbX2 = std::min(kPhysWidth, static_cast<int>(DISPLAY_HEIGHT) - y);
  const int fbY1 = std::max(0, x);
  const int fbY2 = std::min(kPhysHeight, x + w);
  // Small B/W partial window updates (cursor/keyboard) use fx_update_fast for snappier response.
  presentBwFrame(fb, inverted, fbX1, fbY1, fbX2, fbY2, fx_update_fast, false);
  sim_screen_text::flush();
}

void HalDisplay::refreshDisplay(RefreshMode mode, bool /*turnOffScreen*/) {
  std::lock_guard<std::mutex> lock(displayMutex);
  const uint8_t *fb = getFrameBuffer();
  if (!fb) return;
  snapshotBwBase(fb);
  // Pure B/W screens (UI menus, lists, keyboard, and non-AA reading pages) have only
  // black & white pixels, so fx_update_fast (~220ms DU waveform) is ~2x faster than
  // fx_update_partial (~450ms) while FULL/HALF refreshes still use crisp fx_update_full.
  const fx_type fx = (mode == FAST_REFRESH) ? fx_update_fast : refreshModeToFx(mode);
  const bool syncWait = (mode == FULL_REFRESH);
  presentBwFrame(fb, inverted, 0, 0, kPhysWidth, kPhysHeight, fx, syncWait);
  sim_screen_text::flush();
}

void HalDisplay::presentIfNeeded() {}

bool HalDisplay::shouldQuit() const { return quitRequested.load(); }

void HalDisplay::deepSleep() {
  // Ensure the sleep-screen waveform finishes driving to the e-ink glass before powerd suspends RAM.
  refreshWorker.waitIdle();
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
  const fx_type fx = refreshModeToFx(gsState.pendingRefreshMode);
  const bool syncWait = (gsState.pendingRefreshMode == FULL_REFRESH);
  presentGrayFrame(inverted, fx, syncWait);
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

// Combined single-pass full-frame strip uploads (STRIP_ROWS = gh via K3 Makefile hook):
// 1 BW + 1 LSB + 1 MSB pass total (instead of 17) AND zero double-refresh on periodic cleanups.
bool HalDisplay::supportsStripGrayscale() const { return true; }
bool HalDisplay::supportsAsyncGrayscaleBase() const { return false; }
bool HalDisplay::combinesGrayscaleBase() const { return true; }

uint16_t HalDisplay::getDisplayWidth() const { return DISPLAY_WIDTH; }
uint16_t HalDisplay::getDisplayHeight() const { return DISPLAY_HEIGHT; }
uint16_t HalDisplay::getDisplayWidthBytes() const { return DISPLAY_WIDTH_BYTES; }
uint32_t HalDisplay::getBufferSize() const { return BUFFER_SIZE; }

HalDisplay display;
