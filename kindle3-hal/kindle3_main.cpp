#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#undef BTN_BACK
#undef BTN_CONFIRM
#undef BTN_LEFT
#undef BTN_RIGHT
#undef BTN_UP
#undef BTN_DOWN
#undef BTN_POWER
#include <poll.h>
#include <sys/auxv.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/utsname.h>
#include <thread>
#include <ucontext.h>
#include <unistd.h>
#include <vector>

#include "Arduino.h"
#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "EinkFb.h"
#include "FsHelpers.h"
#include "GfxRenderer.h"
#include "HalDisplay.h"
#include "HalGPIO.h"
#include "Kindle3HiddenBooks.h"
#include "Kindle3PageCache.h"
#include "Kindle3Radio.h"
#include "MappedInputManager.h"
#include "Memory.h"
#include "OnboardingActivity.h"
#include "SdCardFontSystem.h"
#include "ShortcutsActivity.h"
#include "SimulatorLifecycle.h"
#include "activities/ActivityManager.h"
#include "activities/boot_sleep/SleepActivity.h"
#include "activities/settings/TextSettingsActivity.h"
#include "components/UITheme.h"
#include "util/ScreenshotUtil.h"

extern void setup();
extern void loop();
extern void enterDeepSleep(bool fromTimeout = false);
extern HalDisplay display;
extern GfxRenderer renderer;
extern MappedInputManager mappedInputManager;
extern ActivityManager activityManager;
extern std::atomic<bool> quitRequested;

namespace kindle3::input {
void waitForEvents(int timeoutMs);
bool isBackgroundWorkPending();
void drainEvents();
bool consumeScreenshotRequest();
bool consumeOnboardingRequest();
bool consumeTextSettingsRequest();
bool consumeToggleRevealHiddenRequest();
bool consumeShortcutsRequest();
}
namespace kindle3::progress {
void flushPending();
}
namespace kindle3::display {
bool restorePostSleepFb4(const uint8_t *srcFb4, const uint8_t *srcBwFb);
bool saveGrayscaleScreenshotBmp(const char *path);
void flashScreenshotBorder();
}

namespace {

volatile sig_atomic_t externalSleepRequested = 0;

void handleSleepSignal(int) {
  externalSleepRequested = 1;
}

int crashLogFd = -1;

void writeStr(const char *s) {
  if (!s) return;
  const size_t len = std::strlen(s);
  ssize_t ignored = write(STDERR_FILENO, s, len);
  (void)ignored;
  if (crashLogFd >= 0) {
    ignored = write(crashLogFd, s, len);
    (void)ignored;
  }
}

void writeHex32(uint32_t v) {
  char buf[11];
  buf[0] = '0';
  buf[1] = 'x';
  static constexpr char hex[] = "0123456789abcdef";
  for (int i = 0; i < 8; ++i) {
    buf[2 + i] = hex[(v >> (28 - i * 4)) & 0xF];
  }
  buf[10] = '\0';
  writeStr(buf);
}

void handleTermSignal(int sig) {
  std::fprintf(stderr, "[K3-MAIN] caught signal %d, shutting down cleanly\n", sig);
  quitRequested.store(true);
}

void handleCrashSignal(int sig, siginfo_t *info, void *uctx) {
  crashLogFd = open("/mnt/us/extensions/crosspoint/crash.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
  writeStr("\n[K3-CRASH] sig=");
  writeHex32(static_cast<uint32_t>(sig));
  writeStr(" code=");
  writeHex32(info ? static_cast<uint32_t>(info->si_code) : 0);
  writeStr(" addr=");
  writeHex32(info ? static_cast<uint32_t>(reinterpret_cast<uintptr_t>(info->si_addr)) : 0);
#if defined(__arm__)
  if (uctx) {
    const auto *uc = static_cast<const ucontext_t *>(uctx);
    writeStr(" pc=");
    writeHex32(static_cast<uint32_t>(uc->uc_mcontext.arm_pc));
    writeStr(" lr=");
    writeHex32(static_cast<uint32_t>(uc->uc_mcontext.arm_lr));
    writeStr(" sp=");
    writeHex32(static_cast<uint32_t>(uc->uc_mcontext.arm_sp));
    writeStr(" r0=");
    writeHex32(static_cast<uint32_t>(uc->uc_mcontext.arm_r0));
    writeStr(" r1=");
    writeHex32(static_cast<uint32_t>(uc->uc_mcontext.arm_r1));
    writeStr(" r2=");
    writeHex32(static_cast<uint32_t>(uc->uc_mcontext.arm_r2));
    writeStr(" r3=");
    writeHex32(static_cast<uint32_t>(uc->uc_mcontext.arm_r3));
    writeStr(" r4=");
    writeHex32(static_cast<uint32_t>(uc->uc_mcontext.arm_r4));
    writeStr(" r12=");
    writeHex32(static_cast<uint32_t>(uc->uc_mcontext.arm_ip));
    const auto *stk = reinterpret_cast<const uint32_t *>(uc->uc_mcontext.arm_sp);
    if (uc->uc_mcontext.arm_sp > 0x10000 && uc->uc_mcontext.arm_sp < 0xbf000000) {
      writeStr(" stk0=");
      writeHex32(stk[0]);
      writeStr(" stk1=");
      writeHex32(stk[1]);
      writeStr(" stk2=");
      writeHex32(stk[2]);
      writeStr(" stk3=");
      writeHex32(stk[3]);
    }
  }
#else
  (void)uctx;
#endif
  writeStr("\n");
  if (crashLogFd >= 0) {
    close(crashLogFd);
    crashLogFd = -1;
  }
  _exit(128 + sig);
}

void installCrashHandlers() {
  struct sigaction sa{};
  sa.sa_sigaction = handleCrashSignal;
  sa.sa_flags = SA_SIGINFO;
  sigemptyset(&sa.sa_mask);
  sigaction(SIGSEGV, &sa, nullptr);
  sigaction(SIGILL, &sa, nullptr);
  sigaction(SIGBUS, &sa, nullptr);
  sigaction(SIGABRT, &sa, nullptr);
  sigaction(SIGFPE, &sa, nullptr);
}

void logSystemInfo() {
  struct utsname u{};
  if (uname(&u) == 0) {
    std::fprintf(stderr, "[K3-SYS] %s %s %s\n", u.sysname, u.release, u.machine);
  }
  const unsigned long hwcap = getauxval(AT_HWCAP);
  const char *plat = reinterpret_cast<const char *>(getauxval(AT_PLATFORM));
  std::fprintf(stderr, "[K3-SYS] hwcap=0x%lx platform=%s\n", hwcap, plat ? plat : "(null)");
}

void writeProcText(const char *path, const char *val) {
  if (FILE *f = std::fopen(path, "w")) {
    std::fputs(val, f);
    std::fclose(f);
  }
}

bool containsCaseInsensitive(const std::string &haystack, const char *needle) {
  if (!needle || !*needle) return false;
  const size_t nlen = std::strlen(needle);
  if (haystack.size() < nlen) return false;
  for (size_t i = 0; i + nlen <= haystack.size(); ++i) {
    bool match = true;
    for (size_t j = 0; j < nlen; ++j) {
      char a = haystack[i + j];
      char b = needle[j];
      if (a >= 'A' && a <= 'Z') a = static_cast<char>(a + ('a' - 'A'));
      if (b >= 'A' && b <= 'Z') b = static_cast<char>(b + ('a' - 'A'));
      if (a != b) {
        match = false;
        break;
      }
    }
    if (match) return true;
  }
  return false;
}

// Instant In-RAM Suspend/Resume (~0.4s wake, zero process restart):
// Keeps CrossPoint, loaded RAM fonts, open EPUB, and the 4-slot page cache hot in RAM
// while powerd puts the Kindle 3 into real micro-watt hardware suspend-to-RAM.
// Falls back to exit-42 enterDeepSleep() if lipc/powerd is unavailable (e.g. QEMU).
bool performInRamSleep() {
  if (access("/usr/bin/lipc-get-prop", X_OK) != 0 || access("/usr/bin/lipc-wait-event", X_OK) != 0) {
    return false;
  }

  static std::array<uint8_t, kindle3::page_cache::kFb4Bytes> preSleepFb4{};
  static std::array<uint8_t, HalDisplay::BUFFER_SIZE> preSleepBwFb{};

  // Flush debounced reading progress & app state so battery depletion during multi-week
  // sleep never loses a single page.
  kindle3::progress::flushPending();
  APP_STATE.lastSleepFromReader = activityManager.isReaderActivity();
  APP_STATE.saveToFile();

  bool haveSnapshot = false;
  bool savedInverted = false;
  GfxRenderer::Orientation savedOrientation = GfxRenderer::Portrait;
  {
    RenderLock lock;
    savedInverted = display.isInverted();
    savedOrientation = renderer.getOrientation();
    haveSnapshot = kindle3::display::snapshotCurrentFb4(preSleepFb4.data(), preSleepBwFb.data());

    // Render user's configured book-cover / custom / Quick Resume sleep screen directly
    // onto the panel without destroying the live reader activity in RAM.
    SleepActivity sleepAct(renderer, mappedInputManager, false);
    sleepAct.onEnter();
    display.waitRefreshComplete();
  }

  sync();
  usleep(220000);

  kindle3::radio::runCmdCapture("/usr/bin/lipc-set-prop com.lab126.powerd preventScreenSaver 0 2>/dev/null");
  std::string pstate =
      kindle3::radio::trimOutput(kindle3::radio::runCmdCapture("/usr/bin/lipc-get-prop com.lab126.powerd state 2>/dev/null"));
  if (!containsCaseInsensitive(pstate, "screensaver") && !containsCaseInsensitive(pstate, "suspend")) {
    if (access("/usr/bin/powerd_test", X_OK) == 0) {
      kindle3::radio::runCmdCapture("/usr/bin/powerd_test -p 2>/dev/null");
      // Wait up to 1.5s for powerd to leave Active state before waiting for outOfScreenSaver.
      for (int w = 0; w < 15; ++w) {
        usleep(100000);
        pstate = kindle3::radio::trimOutput(
            kindle3::radio::runCmdCapture("/usr/bin/lipc-get-prop com.lab126.powerd state 2>/dev/null"));
        if (!containsCaseInsensitive(pstate, "active")) break;
      }
    }
  }

  // Block until powerd genuinely returns to Active (guards against premature lipc-wait-event
  // exits on EINTR / D-Bus resume hiccups while still in Screen Saver / Ready for Suspend).
  for (int attempt = 0; attempt < 12; ++attempt) {
    pstate = kindle3::radio::trimOutput(
        kindle3::radio::runCmdCapture("/usr/bin/lipc-get-prop com.lab126.powerd state 2>/dev/null"));
    if (containsCaseInsensitive(pstate, "active")) break;
    kindle3::radio::runCmdCapture("/usr/bin/lipc-wait-event com.lab126.powerd outOfScreenSaver 2>/dev/null");
    usleep(120000);
  }

  // Hardware woke up! Unlock input devices and let powerd's einkfb rail finish powering on,
  // then restore the exact pre-sleep page with a guaranteed full-screen refresh.
  writeProcText("/proc/keypad", "unlock\n");
  writeProcText("/proc/fiveway", "unlock\n");
  usleep(260000);

  {
    RenderLock lock;
    display.setInverted(savedInverted);
    renderer.setOrientation(savedOrientation);
    if (haveSnapshot) {
      kindle3::display::restorePostSleepFb4(preSleepFb4.data(), preSleepBwFb.data());
    } else {
      activityManager.requestUpdate();
    }
  }

  // Second unlock after refresh in case powerd ran a late post-resume keypad lock/unlock cycle.
  usleep(80000);
  writeProcText("/proc/keypad", "unlock\n");
  writeProcText("/proc/fiveway", "unlock\n");
  kindle3::input::drainEvents();
  externalSleepRequested = 0;
  return true;
}

int blitRawFb4AndRefresh(const char *fb4Path) {
  FILE *f = std::fopen(fb4Path, "rb");
  if (!f) {
    std::fprintf(stderr, "[K3-USB] blit: cannot open %s\n", fb4Path);
    return 1;
  }
  std::vector<uint8_t> buf(kindle3::page_cache::kFb4Bytes);
  const size_t nread = std::fread(buf.data(), 1, buf.size(), f);
  std::fclose(f);
  if (nread != buf.size()) {
    std::fprintf(stderr, "[K3-USB] blit: short read %zu/%zu\n", nread, buf.size());
    return 2;
  }

  const int fd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
  if (fd < 0) {
    std::fprintf(stderr, "[K3-USB] blit: cannot open /dev/fb0\n");
    return 3;
  }
  struct fb_var_screeninfo vinfo {};
  struct fb_fix_screeninfo finfo {};
  int xres = HalDisplay::DISPLAY_HEIGHT;
  int yres = HalDisplay::DISPLAY_WIDTH;
  size_t mapSize = buf.size();
  if (ioctl(fd, FBIOGET_VSCREENINFO, &vinfo) == 0 && vinfo.xres > 0 && vinfo.yres > 0) {
    xres = static_cast<int>(vinfo.xres);
    yres = static_cast<int>(vinfo.yres);
  }
  if (ioctl(fd, FBIOGET_FSCREENINFO, &finfo) == 0 && finfo.smem_len >= buf.size()) {
    mapSize = finfo.smem_len;
  }
  void *mapped = mmap(nullptr, mapSize, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (mapped == MAP_FAILED) {
    std::fprintf(stderr, "[K3-USB] blit: mmap(%zu) failed\n", mapSize);
    close(fd);
    return 4;
  }
  std::memcpy(mapped, buf.data(), buf.size());
  msync(mapped, buf.size(), MS_SYNC);

#ifdef KINDLE_DX_NATIVE
  // Kindle DX (2.6.22 einkfb): full-screen refresh via FBIO_EINK_UPDATE_DISPLAY.
  if (ioctl(fd, kindle3::einkfb::FBIO_EINK_UPDATE_DISPLAY,
            static_cast<unsigned long>(kindle3::einkfb::fx_update_full)) != 0) {
    ioctl(fd, kindle3::einkfb::FBIO_EINK_UPDATE_DISPLAY,
          static_cast<unsigned long>(kindle3::einkfb::fx_update_partial));
  }
#else
  // Kindle 3 (2.6.26 einkfb): use FBIO_EINK_UPDATE_DISPLAY_AREA (matching HalDisplay_kindle3.cpp)
  // with fx_update_full so the screen unmistakably transitions to "USB Connected".
  kindle3::einkfb::update_area_t area{};
  area.x1 = 0;
  area.y1 = 0;
  area.x2 = xres;
  area.y2 = yres;
  area.which_fx = kindle3::einkfb::fx_update_full;
  area.buffer = nullptr;
  if (ioctl(fd, kindle3::einkfb::FBIO_EINK_UPDATE_DISPLAY_AREA, &area) != 0) {
    ioctl(fd, kindle3::einkfb::FBIO_EINK_UPDATE_DISPLAY,
          static_cast<unsigned long>(kindle3::einkfb::fx_update_full));
  }
#endif

  munmap(mapped, mapSize);
  close(fd);
  return 0;
}

int waitForBackKeyAndTouchFlag(const char *flagPath) {
  // Ensure keypad/fiveway are unlocked and drain any stale release events (e.g. Menu hold).
  writeProcText("/proc/keypad", "unlock\n");
  writeProcText("/proc/fiveway", "unlock\n");

  std::vector<int> fds;
  if (DIR *dir = opendir("/dev/input")) {
    while (struct dirent *ent = readdir(dir)) {
      if (std::strncmp(ent->d_name, "event", 5) != 0) continue;
      std::string devPath = std::string("/dev/input/") + ent->d_name;
      const int fd = open(devPath.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
      if (fd >= 0) fds.push_back(fd);
    }
    closedir(dir);
  }
  if (fds.empty()) return 1;

  // Brief settle + drain so releasing the Menu key never fires immediately.
  usleep(250000);
  for (int fd : fds) {
    struct input_event ev {};
    while (read(fd, &ev, sizeof(ev)) == static_cast<ssize_t>(sizeof(ev))) {}
  }

  std::vector<struct pollfd> pfds(fds.size());
  for (size_t i = 0; i < fds.size(); ++i) {
    pfds[i].fd = fds[i];
    pfds[i].events = POLLIN;
    pfds[i].revents = 0;
  }

  while (true) {
    const int rc = poll(pfds.data(), static_cast<nfds_t>(pfds.size()), 500);
    if (rc <= 0) continue;
    for (size_t i = 0; i < pfds.size(); ++i) {
      if (!(pfds[i].revents & POLLIN)) continue;
      struct input_event ev {};
      while (read(pfds[i].fd, &ev, sizeof(ev)) == static_cast<ssize_t>(sizeof(ev))) {
        // Back key: 158 (Kindle 3 FW 3.x), 91 (Kindle DX / FW 2.x), 1 (Esc)
        if (ev.type == EV_KEY && ev.value == 1 && (ev.code == 158 || ev.code == 91 || ev.code == 1)) {
          if (FILE *f = std::fopen(flagPath, "wb")) {
            std::fputs("1\n", f);
            std::fclose(f);
          }
          for (int fd : fds) close(fd);
          return 0;
        }
      }
    }
  }
}

void buildScreenshotFilename(const ScreenshotInfo &info, char *buf, size_t bufSize) {
  char stamp[32];
  const time_t now = std::time(nullptr);
  struct tm lt {};
  if (now > 1577836800 && localtime_r(&now, &lt) != nullptr) {
    std::snprintf(stamp, sizeof(stamp), "%04d%02d%02d_%02d%02d%02d", lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday,
                  lt.tm_hour, lt.tm_min, lt.tm_sec);
  } else {
    std::snprintf(stamp, sizeof(stamp), "%lu", millis());
  }

  if (info.readerType != ScreenshotInfo::ReaderType::None && info.title[0] != '\0') {
    char sanitized[64];
    FsHelpers::sanitizePathComponentForFat32(info.title, sanitized, sizeof(sanitized));
    if (sanitized[0] != '\0') {
      const int pct = std::max(0, std::min(100, info.progressPercent));
      if (info.readerType == ScreenshotInfo::ReaderType::Epub && info.spineIndex >= 0) {
        std::snprintf(buf, bufSize, "/screenshots/%s/%s_ch%d_p%d_%dpct_%s.bmp", sanitized, sanitized,
                      info.spineIndex + 1, info.currentPage, pct, stamp);
      } else {
        std::snprintf(buf, bufSize, "/screenshots/%s/%s_p%d_%dpct_%s.bmp", sanitized, sanitized, info.currentPage, pct,
                      stamp);
      }
      return;
    }
  }
  std::snprintf(buf, bufSize, "/screenshots/cinder_%s.bmp", stamp);
}

}  // namespace

int main(int argc, char **argv) {
  if (argc >= 3 && std::strcmp(argv[1], "--blit-fb4") == 0) {
    return blitRawFb4AndRefresh(argv[2]);
  }
  if (argc >= 3 && std::strcmp(argv[1], "--wait-back-key") == 0) {
    return waitForBackKeyAndTouchFlag(argv[2]);
  }

  installCrashHandlers();
  logSystemInfo();

  // Default storage root on Kindle Keyboard 3 to /mnt/us unless overridden.
  if (const char *customRoot = std::getenv("CROSSPOINT_STORAGE_ROOT"); customRoot && *customRoot) {
    setenv("CROSSPOINT_SIM_SD", customRoot, 1);
  } else if (!std::getenv("CROSSPOINT_SIM_SD") && !std::getenv("CROSSPOINT_EMU_SD")) {
    setenv("CROSSPOINT_SIM_SD", "/mnt/us", 0);
  }

  SimulatorLifecycle::initProcessArgs(argv);

  std::signal(SIGINT, handleTermSignal);
  std::signal(SIGTERM, handleTermSignal);
  std::signal(SIGUSR1, handleSleepSignal);
  std::signal(SIGPIPE, SIG_IGN);

  setup();
  // CinderOS always runs in its native Editorial theme (Lyra).
  if (SETTINGS.uiTheme != CrossPointSettings::LYRA) {
    SETTINGS.uiTheme = CrossPointSettings::LYRA;
    SETTINGS.saveToFile();
    UITheme::getInstance().reload();
  }
  if (!kindle3::onboarding::isCompleted()) {
    kindle3::onboarding::ensureWelcomeGuideInstalled();
    if (auto onboard = makeUniqueNoThrow<OnboardingActivity>(renderer, mappedInputManager)) {
      activityManager.replaceActivity(std::move(onboard));
    }
  }
  std::thread([] { kindle3::radio::applySavedRadioPreference(); }).detach();

  unsigned long lastActiveMs = millis();
  unsigned long lastWakeMs = 0;
  constexpr unsigned long kPostWakeSleepCooldownMs = 1200;

  while (!display.shouldQuit()) {
    gpio.beginFrame();
    loop();
    if (externalSleepRequested) {
      externalSleepRequested = 0;
      if (lastWakeMs != 0 && (millis() - lastWakeMs) < kPostWakeSleepCooldownMs) {
        continue;
      }
      std::fprintf(stderr, "[K3-POWER] received SIGUSR1 from powerd, entering in-RAM suspend\n");
      std::fflush(stderr);
      if (!performInRamSleep()) {
        kindle3::progress::flushPending();
        enterDeepSleep(false);
        break;
      }
      lastWakeMs = millis();
      lastActiveMs = lastWakeMs;
      continue;
    }
    if (gpio.consumeSimulatorSleepRequest()) {
      if (lastWakeMs != 0 && (millis() - lastWakeMs) < kPostWakeSleepCooldownMs) {
        continue;
      }
      if (!performInRamSleep()) {
        kindle3::progress::flushPending();
        enterDeepSleep(false);
        break;
      }
      lastWakeMs = millis();
      lastActiveMs = lastWakeMs;
      continue;
    }
    display.presentIfNeeded();
    if (kindle3::input::consumeScreenshotRequest()) {
      RenderLock lock;
      char filename[256];
      buildScreenshotFilename(activityManager.getScreenshotInfo(), filename, sizeof(filename));
      if (kindle3::display::saveGrayscaleScreenshotBmp(filename)) {
        std::fprintf(stderr, "[K3-SCR] saved grayscale screenshot: %s\n", filename);
        kindle3::display::flashScreenshotBorder();
      } else {
        ScreenshotUtil::takeScreenshot(renderer);
      }
      lastActiveMs = millis();
    }
    if (kindle3::input::consumeOnboardingRequest()) {
      kindle3::onboarding::ensureWelcomeGuideInstalled();
      if (auto onboard = makeUniqueNoThrow<OnboardingActivity>(renderer, mappedInputManager)) {
        activityManager.replaceActivity(std::move(onboard));
      }
      lastActiveMs = millis();
    }
    if (kindle3::input::consumeTextSettingsRequest()) {
      sdFontSystem.refreshIfDirty();
      if (auto ts = makeUniqueNoThrow<TextSettingsActivity>(renderer, mappedInputManager, &sdFontSystem.registry(),
                                                            TextSettingsActivity::Tab::Family)) {
        activityManager.pushActivity(std::move(ts));
      }
      lastActiveMs = millis();
    }
    if (kindle3::input::consumeToggleRevealHiddenRequest()) {
      const bool revealed = kindle3::hidden_books::toggleReveal();
      std::fprintf(stderr, "[K3-HIDDEN] reveal=%d (hidden=%zu)\n", revealed ? 1 : 0,
                   kindle3::hidden_books::hiddenCount());
      activityManager.requestUpdate();
      lastActiveMs = millis();
    }
    if (kindle3::input::consumeShortcutsRequest()) {
      if (auto sc = makeUniqueNoThrow<ShortcutsActivity>(renderer, mappedInputManager)) {
        activityManager.pushActivity(std::move(sc));
      }
      lastActiveMs = millis();
    }
    const unsigned long now = millis();
    if (gpio.rawInputActive() || gpio.wasAnyPressed() || gpio.wasAnyReleased() || gpio.wasHomeKeyPressed() ||
        gpio.wasUsbStateChanged()) {
      lastActiveMs = now;
    }
    // Use 1 ms poll cadence while background page pre-rendering or chapter builds are
    // running (so N+1/N+2 cache fills immediately between turns), 12 ms shortly after
    // input, and 1000 ms when idle (waking in <0.1 ms on any button interrupt via poll()).
    const bool bgPending = kindle3::input::isBackgroundWorkPending();
    const bool recentlyActive = (now - lastActiveMs) < 600;
    const int pollMs = bgPending ? 1 : (recentlyActive ? 12 : 1000);
    kindle3::input::waitForEvents(pollMs);
  }

  kindle3::progress::flushPending();
  _exit(SimulatorLifecycle::exitCode());
}
