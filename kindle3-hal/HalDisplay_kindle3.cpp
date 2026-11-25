#include "HalDisplay.h"

#include "EinkFb.h"
#include "SimScreenText.h"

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

using namespace kindle3::einkfb;

// Kindle 3 physical portrait dimensions (600x800).
constexpr int kPhysWidth = HalDisplay::DISPLAY_HEIGHT;   // 600
constexpr int kPhysHeight = HalDisplay::DISPLAY_WIDTH;   // 800

// 8-bit grayscale levels for internal composition and PGM dumps (255 = white, 0 = black).
constexpr uint8_t kGrayWhite = 255;
constexpr uint8_t kGrayLight = 192;
constexpr uint8_t kGrayDark = 96;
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

std::mutex displayMutex;
GrayscaleState gsState;
std::array<uint8_t, HalDisplay::BUFFER_SIZE> frameBufferStorage{};
bool frameBufferLent = false;
EinkFbDevice fbDev;
// Portrait 8-bit shadow buffer (600x800) used for framebuffer packing and PGM capture.
std::array<uint8_t, kPhysWidth * kPhysHeight> portraitGray{};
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

// Convert CrossPoint's 800x600 1bpp panel buffer to 600x800 portrait 8-bit gray.
// CrossPoint stores Portrait rotated 90 deg CCW (phyX = ly, phyY = 599 - lx),
// so rotating 90 deg CW restores physical portrait (and preserves all 4 orientations).
void renderBwToPortrait(const uint8_t *fb, bool invert) {
  for (int fbY = 0; fbY < kPhysHeight; ++fbY) {
    const int phyX = fbY;
    const int byteCol = phyX >> 3;
    const uint8_t mask = static_cast<uint8_t>(1u << (7 - (phyX & 7)));
    uint8_t *dstRow = portraitGray.data() + fbY * kPhysWidth;
    for (int fbX = 0; fbX < kPhysWidth; ++fbX) {
      const int phyY = (HalDisplay::DISPLAY_HEIGHT - 1) - fbX;
      const bool white = (fb[phyY * HalDisplay::DISPLAY_WIDTH_BYTES + byteCol] & mask) != 0;
      dstRow[fbX] = (white != invert) ? kGrayWhite : kGrayBlack;
    }
  }
}

void renderGrayToPortrait(bool invert) {
  const uint8_t *bwBase = gsState.bwBaseValid ? gsState.bwBase.data() : frameBufferStorage.data();
  for (int fbY = 0; fbY < kPhysHeight; ++fbY) {
    const int phyX = fbY;
    uint8_t *dstRow = portraitGray.data() + fbY * kPhysWidth;
    for (int fbX = 0; fbX < kPhysWidth; ++fbX) {
      const int phyY = (HalDisplay::DISPLAY_HEIGHT - 1) - fbX;
      const bool baseWhite = getBit(bwBase, phyX, phyY);
      const bool lsbActive = gsState.lsbValid && getBit(gsState.lsbPlane.data(), phyX, phyY);
      const bool msbActive = gsState.msbValid && getBit(gsState.msbPlane.data(), phyX, phyY);

      uint8_t level = kGrayWhite;
      if (gsState.absolute) {
        const uint8_t value = static_cast<uint8_t>((lsbActive ? 1 : 0) | (msbActive ? 2 : 0));
        switch (value) {
          case 0:
            level = kGrayBlack;
            break;
          case 1:
            level = kGrayDark;
            break;
          case 2:
            level = kGrayLight;
            break;
          default:
            level = kGrayWhite;
            break;
        }
      } else if (!baseWhite) {
        if (msbActive) {
          level = lsbActive ? kGrayDark : kGrayLight;
        } else if (lsbActive) {
          level = kGrayDark;
        } else {
          level = kGrayBlack;
        }
      }
      if (invert) level = static_cast<uint8_t>(255 - level);
      dstRow[fbX] = level;
    }
  }
}

void dumpPortraitPgmIfRequested() {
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

void blitPortraitToFbDev(int x1, int y1, int x2, int y2, fx_type fx) {
  dumpPortraitPgmIfRequested();

  if (fbDev.fd < 0 || !fbDev.map) return;

  x1 = std::max(0, std::min(x1, fbDev.xres));
  y1 = std::max(0, std::min(y1, fbDev.yres));
  x2 = std::max(x1, std::min(x2, fbDev.xres));
  y2 = std::max(y1, std::min(y2, fbDev.yres));
  if (x1 >= x2 || y1 >= y2) return;

  const int copyW = std::min(x2, kPhysWidth);
  const int copyH = std::min(y2, kPhysHeight);

  if (fbDev.bpp == 4) {
    // Kindle 3 native 4bpp packed: 2 pixels/byte, high nibble = even x, low nibble = odd x.
    // Standard Lab126 einkfb polarity: 0x0 = white, 0xF = black.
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

  update_area_t area{};
  area.x1 = x1;
  area.y1 = y1;
  area.x2 = x2;
  area.y2 = y2;
  area.which_fx = fx;
  area.buffer = nullptr;

  if (ioctl(fbDev.fd, FBIO_EINK_UPDATE_DISPLAY_AREA, &area) != 0) {
    // Fallback to whole-screen update ioctl if area update fails.
    ioctl(fbDev.fd, FBIO_EINK_UPDATE_DISPLAY, static_cast<unsigned long>(fx));
  }
}

fx_type refreshModeToFx(HalDisplay::RefreshMode mode) {
  switch (mode) {
    case HalDisplay::FULL_REFRESH:
    case HalDisplay::HALF_REFRESH:
      // On Kindle 3 Lab126 einkfb, fx_update_full (1) is discarded when the framebuffer
      // matches the previous buffer (SKIP_BUFFERS_EQUAL is only true for fx_update_slow).
      // Passing fx_update_slow (3) forces a genuine flashing full refresh even on an
      // unchanged screen (matches KOReader framebuffer_einkfb.lua).
      return fx_update_slow;
    case HalDisplay::FAST_REFRESH:
    default:
      return fx_update_partial;
  }
}

}  // namespace

namespace kindle3::display {
void forceFullRefresh() {
  std::lock_guard<std::mutex> lock(displayMutex);
  std::fprintf(stderr, "[K3-DISP] manual full screen refresh (fx_update_slow)\n");
  blitPortraitToFbDev(0, 0, kPhysWidth, kPhysHeight, fx_update_slow);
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

const char *HalDisplay::controllerName() const { return "Kindle3 einkfb (600x800 4bpp)"; }

void HalDisplay::begin() {
  std::lock_guard<std::mutex> lock(displayMutex);
  if (fbDev.initialized) return;
  fbDev.initialized = true;

  const char *fbPath = std::getenv("CROSSPOINT_K3_FB");
  if (!fbPath || !*fbPath) fbPath = "/dev/fb0";

  if (const char *pol = std::getenv("CROSSPOINT_K3_FB_POLARITY"); pol && *pol) {
    fbDev.invertFbPolarity = (std::strcmp(pol, "normal") != 0);
  }

  fbDev.fd = open(fbPath, O_RDWR);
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
  const uint16_t imageWidthBytes = w / 8;
  for (uint16_t row = 0; row < h; row++) {
    const uint16_t destY = y + row;
    if (destY >= DISPLAY_HEIGHT) break;
    const uint16_t destOffset = destY * DISPLAY_WIDTH_BYTES + (x / 8);
    const uint16_t srcOffset = row * imageWidthBytes;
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
    const uint16_t destOffset = destY * DISPLAY_WIDTH_BYTES + (x / 8);
    const uint16_t srcOffset = row * imageWidthBytes;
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

void HalDisplay::waitRefreshComplete() {}

bool HalDisplay::supportsAsyncRefresh() const { return false; }

void HalDisplay::displayWindow(int x, int y, int w, int h) {
  std::lock_guard<std::mutex> lock(displayMutex);
  const uint8_t *fb = getFrameBuffer();
  if (!fb) return;
  snapshotBwBase(fb);
  renderBwToPortrait(fb, inverted);
  // Map panel-memory rect (x, y, w, h) in 800x600 -> portrait (fbX, fbY) in 600x800.
  const int fbX1 = std::max(0, static_cast<int>(DISPLAY_HEIGHT) - (y + h));
  const int fbX2 = std::min(kPhysWidth, static_cast<int>(DISPLAY_HEIGHT) - y);
  const int fbY1 = std::max(0, x);
  const int fbY2 = std::min(kPhysHeight, x + w);
  blitPortraitToFbDev(fbX1, fbY1, fbX2, fbY2, fx_update_partial);
  sim_screen_text::flush();
}

void HalDisplay::refreshDisplay(RefreshMode mode, bool /*turnOffScreen*/) {
  std::lock_guard<std::mutex> lock(displayMutex);
  const uint8_t *fb = getFrameBuffer();
  if (!fb) return;
  snapshotBwBase(fb);
  renderBwToPortrait(fb, inverted);
  blitPortraitToFbDev(0, 0, kPhysWidth, kPhysHeight, refreshModeToFx(mode));
  sim_screen_text::flush();
}

void HalDisplay::presentIfNeeded() {}

bool HalDisplay::shouldQuit() const { return quitRequested.load(); }

void HalDisplay::deepSleep() {}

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
  // Push composed 4-level grayscale onto Kindle 3's 4bpp Pearl display in a single refresh.
  blitPortraitToFbDev(0, 0, kPhysWidth, kPhysHeight, refreshModeToFx(gsState.pendingRefreshMode));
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
