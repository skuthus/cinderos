#include "HalDisplay.h"

#include "MxcFb.h"
#include "SimScreenText.h"
#include "VoyageTextTone.h"

#include <fcntl.h>
#include <linux/fb.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

std::atomic<bool> quitRequested{false};

namespace {

using namespace kindle_voyage::mxcfb;

// Kindle Voyage physical portrait dimensions (1072x1448 @ 300 PPI).
constexpr int kPhysWidth = HalDisplay::DISPLAY_HEIGHT;   // 1072
constexpr int kPhysHeight = HalDisplay::DISPLAY_WIDTH;   // 1448

// 8-bit grayscale levels tuned for Kindle Voyage Carta 300-PPI optical gamma (255 = white, 0 = black).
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
};

std::mutex displayMutex;
GrayscaleState gsState;
std::array<uint8_t, HalDisplay::BUFFER_SIZE> frameBufferStorage{};
bool frameBufferLent = false;
MxcFbDevice fbDev;
// Portrait 8-bit shadow buffer (1072x1448 = ~1.55 MB) for framebuffer blitting & PGM capture.
std::array<uint8_t, static_cast<size_t>(kPhysWidth) * kPhysHeight> portraitGray{};
std::atomic<int> dumpFrameCounter{0};

inline bool getBit(const uint8_t *buffer, int x, int y) {
  const int byteIdx = (y * HalDisplay::DISPLAY_WIDTH + x) / 8;
  const int bitIdx = 7 - (x & 7);
  return (buffer[byteIdx] & (1u << bitIdx)) != 0;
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

// Convert CrossPoint's 1448x1072 1bpp panel buffer to 1072x1448 portrait 8-bit gray.
// Iterates sequentially across source rows with fast 8-pixel white-byte skipping
// (~90% of a typical book page is white), cutting conversion time ~15x on Cortex-A9.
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
      if (b == 0xFF) continue;  // All 8 pixels white (already filled with bg)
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
    kindle_voyage::text_tone::textGrayLevels(textDark, textLight);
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
        if (bwByte == 0xFF) continue;  // All 8 pixels pure white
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

  // Absolute 2-bit plane mode (images / sleep covers): sequential over source rows.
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
  const char *prefix = std::getenv("CROSSPOINT_VOYAGE_DUMP_FB");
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
  mxcfb_update_marker_data md{};
  md.update_marker = marker;
  md.collision_test = 0;
  ioctl(fbDev.fd, MXCFB_WAIT_FOR_UPDATE_COMPLETE, &md);
  fbDev.lastWaitedMarker = marker;
}

void blitPortraitToMxcFb(int x1, int y1, int x2, int y2, uint32_t waveform, bool fullMode) {
  dumpPortraitPgmIfRequested();

  if (fbDev.fd < 0 || !fbDev.map) return;

  x1 = std::max(0, std::min(x1, fbDev.xres));
  y1 = std::max(0, std::min(y1, fbDev.yres));
  x2 = std::max(x1, std::min(x2, fbDev.xres));
  y2 = std::max(y1, std::min(y2, fbDev.yres));
  const int w = x2 - x1;
  const int h = y2 - y1;
  // Kindle Voyage EPDC driver can hang on 1x1 pixel updates (KOReader #1299/#1486).
  if (w <= 1 || h <= 1) return;

  const int copyW = std::min(x2, kPhysWidth);
  const int copyH = std::min(y2, kPhysHeight);

  if (fbDev.bpp == 8) {
    for (int y = y1; y < copyH; ++y) {
      const uint8_t *src = portraitGray.data() + static_cast<size_t>(y) * kPhysWidth;
      uint8_t *dst = fbDev.map + static_cast<size_t>(y) * fbDev.lineLength;
      if (fbDev.invertFbPolarity) {
        for (int x = x1; x < copyW; ++x) {
          dst[x] = static_cast<uint8_t>(255 - src[x]);
        }
      } else {
        std::memcpy(dst + x1, src + x1, static_cast<size_t>(copyW - x1));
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

  // Fence previous update before overwriting /dev/fb0:
  // - waitSubmission only blocks until the EPDC has latched the previous frame (fast, non-stalling)
  // - waitComplete is reserved for explicit flashing FULL_REFRESH / GC16 transitions.
  const uint32_t prevMarker = fbDev.marker;
  if (fullMode || waveform == WAVEFORM_MODE_GC16) {
    waitComplete(prevMarker);
  } else {
    waitSubmission(prevMarker);
  }

  mxcfb_update_data upd{};
  upd.update_region.left = static_cast<uint32_t>(x1);
  upd.update_region.top = static_cast<uint32_t>(y1);
  upd.update_region.width = static_cast<uint32_t>(w);
  upd.update_region.height = static_cast<uint32_t>(h);
  upd.waveform_mode = waveform;
  // REAGL updates on Kindle Voyage Carta must be submitted with UPDATE_MODE_FULL (non-flashing).
  const bool sendFull = fullMode || (waveform == WAVEFORM_MODE_REAGL);
  upd.update_mode = sendFull ? UPDATE_MODE_FULL : UPDATE_MODE_PARTIAL;
  upd.update_marker = nextMarker();
  if (waveform == WAVEFORM_MODE_REAGL) {
    upd.hist_bw_waveform_mode = WAVEFORM_MODE_REAGL;
    upd.hist_gray_waveform_mode = WAVEFORM_MODE_REAGL;
  } else {
    upd.hist_bw_waveform_mode = WAVEFORM_MODE_DU;
    upd.hist_gray_waveform_mode = (waveform == WAVEFORM_MODE_GC16) ? WAVEFORM_MODE_GC16 : WAVEFORM_MODE_GC16_FAST;
  }
  upd.temp = TEMP_USE_AUTO;
  upd.flags = (waveform == WAVEFORM_MODE_DU) ? EPDC_FLAG_FORCE_MONOCHROME : 0;

  if (ioctl(fbDev.fd, MXCFB_SEND_UPDATE, &upd) != 0) {
    // Fallback to AUTO partial update if driver rejected a specific waveform.
    upd.waveform_mode = WAVEFORM_MODE_AUTO;
    upd.flags = 0;
    ioctl(fbDev.fd, MXCFB_SEND_UPDATE, &upd);
  }

  // Only block until waveform completion on explicit full-flash updates (e.g. Sleep screen,
  // periodic clean refresh, manual full refresh); fast page turns return immediately so the
  // next input is accepted right away without stalling for 400-600 ms.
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
      // Non-flashing high-contrast Carta REAGL update for clean text & grayscale transitions.
      waveform = WAVEFORM_MODE_REAGL;
      fullMode = false;
      break;
    case HalDisplay::FAST_REFRESH:
    default:
      waveform = WAVEFORM_MODE_GC16_FAST;
      fullMode = false;
      break;
  }
}

}  // namespace

namespace kindle_voyage::display {
void forceFullRefresh() {
  std::lock_guard<std::mutex> lock(displayMutex);
  std::fprintf(stderr, "[KV-DISP] manual full screen refresh (GC16 FULL)\n");
  blitPortraitToMxcFb(0, 0, kPhysWidth, kPhysHeight, WAVEFORM_MODE_GC16, true);
}
}  // namespace kindle_voyage::display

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

const char *HalDisplay::controllerName() const { return "Kindle Voyage mxcfb (1072x1448 8bpp)"; }

void HalDisplay::begin() {
  std::lock_guard<std::mutex> lock(displayMutex);
  if (fbDev.initialized) return;
  fbDev.initialized = true;

  const char *fbPath = std::getenv("CROSSPOINT_VOYAGE_FB");
  if (!fbPath || !*fbPath) fbPath = "/dev/fb0";

  fbDev.fd = open(fbPath, O_RDWR | O_CLOEXEC);
  if (fbDev.fd < 0) {
    std::fprintf(stderr, "[KV-DISP] %s unavailable (running headless / PGM dump mode)\n", fbPath);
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
  } else {
    fbDev.xres = kPhysWidth;
    fbDev.yres = kPhysHeight;
    fbDev.bpp = 8;
    fbDev.lineLength = kPhysWidth;
    fbDev.mapSize = (static_cast<size_t>(fbDev.lineLength) * fbDev.yres + 4095u) & ~static_cast<size_t>(4095u);
    fbDev.invertFbPolarity = false;
  }

  if (const char *pol = std::getenv("CROSSPOINT_VOYAGE_FB_POLARITY"); pol && *pol) {
    fbDev.invertFbPolarity = (std::strcmp(pol, "inverted") == 0);
  }

  void *mapped = mmap(nullptr, fbDev.mapSize, PROT_READ | PROT_WRITE, MAP_SHARED, fbDev.fd, 0);
  if (mapped == MAP_FAILED) {
    std::fprintf(stderr, "[KV-DISP] mmap(%s, %zu) failed; falling back to headless\n", fbPath, fbDev.mapSize);
    close(fbDev.fd);
    fbDev.fd = -1;
    return;
  }
  fbDev.map = static_cast<uint8_t *>(mapped);
  std::fprintf(stderr, "[KV-DISP] opened %s (%dx%d @ %dbpp, stride=%d, inverted=%d)\n", fbPath, fbDev.xres, fbDev.yres,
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
  // Map panel-memory rect (x, y, w, h) in 1448x1072 -> portrait (fbX, fbY) in 1072x1448.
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
  uint32_t wf = WAVEFORM_MODE_GC16_FAST;
  bool full = false;
  chooseWaveform(mode, wf, full);
  blitPortraitToMxcFb(0, 0, kPhysWidth, kPhysHeight, wf, full);
  sim_screen_text::flush();
}

void HalDisplay::presentIfNeeded() {}

bool HalDisplay::shouldQuit() const { return quitRequested.load(); }

void HalDisplay::deepSleep() {
  std::lock_guard<std::mutex> lock(displayMutex);
  // Ensure the final sleep screen / screensaver waveform has physically completed on
  // the EPDC panel before launch.sh suspends the SoC via /sys/power/state mem.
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
  // Use fast non-flashing 16-level GC16_FAST for snappy normal page turns (~260 ms),
  // REAGL for HALF_REFRESH transitions, and flashing GC16 for FULL_REFRESH clean passes.
  uint32_t wf = WAVEFORM_MODE_GC16_FAST;
  bool full = false;
  if (gsState.pendingRefreshMode == FULL_REFRESH) {
    wf = WAVEFORM_MODE_GC16;
    full = true;
  } else if (gsState.pendingRefreshMode == HALF_REFRESH) {
    wf = WAVEFORM_MODE_REAGL;
    full = false;
  }
  blitPortraitToMxcFb(0, 0, kPhysWidth, kPhysHeight, wf, full);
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
