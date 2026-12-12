// CinderOS main loop for Amazon Kindle Paperwhite 5 / Signature Edition (11th Gen, 2021).
// Runs the Kindle touch CinderOS interface (Editorial theme, Home ledger, Notebook, Settings,
// Frontlight + Warmth quick panel, reader patches) on top of PW5 MediaTek MT8110/MT8113 drivers.
#include <cerrno>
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
#include <sys/stat.h>
#include <sys/utsname.h>
#include <ctime>
#include <string>
#include <thread>
#include <ucontext.h>
#include <unistd.h>
#include <vector>

#include "Arduino.h"
#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "FsHelpers.h"
#include "GfxRenderer.h"
#include "HalDisplay.h"
#include "HalGPIO.h"
#include "Kindle3HiddenBooks.h"
#include "Kindle3PageCache.h"
#include "KindleUsbScreen.h"
#include "Kindle3Radio.h"
#include "MappedInputManager.h"
#include "Memory.h"
#include "OnboardingActivity.h"
#include "SdCardFontSystem.h"
#include "KindleUiFontSize.h"
#include "fontIds.h"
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
namespace kindle_pw5::input {
bool consumeUsbHandoffRequest();
}
namespace kindle3::display {
bool saveGrayscaleScreenshotBmp(const char *path);
void flashScreenshotBorder();
}
namespace kindle_pw5::display {
int holdFrame(int seconds);
}

namespace {

volatile sig_atomic_t externalSleepRequested = 0;
void handleSleepSignal(int) { externalSleepRequested = 1; }

volatile sig_atomic_t externalUsbRequested = 0;
void handleUsbSignal(int) { externalUsbRequested = 1; }

[[noreturn]] void handOffToUsbDriveMode(const char *why) {
  std::fprintf(stderr, "[PW5-USB] %s, entering USB Drive Mode (exit 43)\n", why);
  std::fflush(stderr);
  kindle3::usb_ui::enterUsbDriveMode();
}

int blitFb4File(const char *path, int holdSeconds) {
  std::vector<uint8_t> fb4(kindle3::page_cache::kFb4Bytes);
  FILE *f = std::fopen(path, "rb");
  if (!f) {
    std::fprintf(stderr, "[PW5-USB] blit: cannot open %s\n", path);
    return 1;
  }
  const size_t n = std::fread(fb4.data(), 1, fb4.size(), f);
  std::fclose(f);
  if (n != fb4.size()) {
    std::fprintf(stderr, "[PW5-USB] blit: short read %zu/%zu\n", n, fb4.size());
    return 2;
  }
  display.begin();
  std::vector<uint8_t> bw(HalDisplay::BUFFER_SIZE, 0xFF);
  if (!kindle3::display::presentCachedFrame(fb4.data(), bw.data(), false, HalDisplay::FULL_REFRESH)) {
    std::fprintf(stderr, "[PW5-USB] blit: framebuffer unavailable\n");
    return 3;
  }
  display.waitRefreshComplete();
  if (holdSeconds > 0) {
    const int redraws = kindle_pw5::display::holdFrame(holdSeconds);
    std::printf("%d\n", redraws);
  }
  return 0;
}

int waitForTapAndTouchFlag(int argc, char **argv) {
  const char *flag = argv[2];
  struct FdListGuard {
    std::vector<int> fds;
    ~FdListGuard() {
      for (int fd : fds) {
        if (fd >= 0) close(fd);
      }
    }
  } guard;

  if (argc > 3) {
    for (int i = 3; i < argc; ++i) {
      const int fd = open(argv[i], O_RDONLY | O_CLOEXEC | O_NONBLOCK);
      if (fd >= 0) guard.fds.push_back(fd);
    }
  } else if (DIR *d = opendir("/dev/input")) {
    while (dirent *e = readdir(d)) {
      if (std::strncmp(e->d_name, "event", 5) != 0) continue;
      const std::string p = std::string("/dev/input/") + e->d_name;
      const int fd = open(p.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
      if (fd >= 0) guard.fds.push_back(fd);
    }
    closedir(d);
  }
  if (guard.fds.empty()) return 1;

  std::vector<pollfd> pfds;
  pfds.reserve(guard.fds.size());
  for (int fd : guard.fds) pfds.push_back({fd, POLLIN, 0});

  for (;;) {
    const int rc = poll(pfds.data(), pfds.size(), -1);
    if (rc < 0) {
      if (errno == EINTR) continue;
      return 1;
    }
    if (rc == 0) continue;

    size_t activeFds = 0;
    for (size_t i = 0; i < pfds.size(); ++i) {
      auto &p = pfds[i];
      if (p.fd < 0) continue;

      bool dropFd = false;
      if (p.revents & POLLIN) {
        input_event ev{};
        for (;;) {
          const ssize_t n = read(p.fd, &ev, sizeof(ev));
          if (n == static_cast<ssize_t>(sizeof(ev))) {
            if (ev.type == EV_KEY && ev.code == BTN_TOUCH && ev.value == 1) {
              if (FILE *f = std::fopen(flag, "w")) std::fclose(f);
              return 0;
            }
            continue;
          }
          if (n < 0 && errno == EINTR) continue;
          if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) dropFd = true;
          break;
        }
      }
      if (dropFd || (p.revents & (POLLHUP | POLLERR | POLLNVAL))) {
        close(p.fd);
        guard.fds[i] = -1;
        p.fd = -1;
      } else {
        ++activeFds;
      }
    }
    if (activeFds == 0) return 1;
  }
}

int waitForWakeEvent(int timeoutMs, bool sleepByCover) {
  auto monotonicMs = []() -> int64_t {
    struct timespec ts {};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
  };
  auto testBit = [](const unsigned long *bits, int bit) -> bool {
    const size_t bitsPerLong = 8 * sizeof(unsigned long);
    return (bits[bit / bitsPerLong] & (1UL << (bit % bitsPerLong))) != 0;
  };
  auto hallOpened = []() -> bool {
    FILE *f = std::fopen("/sys/devices/platform/eink_hall/hall_detect", "r");
    if (!f) return false;
    int v = 1;
    const bool ok = (std::fscanf(f, "%d", &v) == 1);
    std::fclose(f);
    return ok && v == 0;
  };

  struct FdListGuard {
    std::vector<int> fds;
    ~FdListGuard() {
      for (int fd : fds) {
        if (fd >= 0) {
          ioctl(fd, EVIOCGRAB, 0);
          close(fd);
        }
      }
    }
  } guard;

  for (int idx = 0; idx < 12; ++idx) {
    char path[32];
    std::snprintf(path, sizeof(path), "/dev/input/event%d", idx);
    const int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) continue;

    char name[128] = {};
    ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);
    unsigned long evBits[(EV_MAX + 31) / 32] = {};
    unsigned long keyBits[(KEY_MAX + 31) / 32] = {};
    const bool hasEv = (ioctl(fd, EVIOCGBIT(0, sizeof(evBits)), evBits) >= 0);
    const bool hasKey = hasEv && testBit(evBits, EV_KEY) &&
                        (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keyBits)), keyBits) >= 0);
    const bool isPower =
        (std::strstr(name, "pwrkey") != nullptr) ||
        (std::strstr(name, "onkey") != nullptr) ||
        (hasKey && testBit(keyBits, KEY_POWER));
    if (!isPower) {
      close(fd);
      continue;
    }
    ioctl(fd, EVIOCGRAB, 1);
    input_event drain {};
    while (read(fd, &drain, sizeof(drain)) == static_cast<ssize_t>(sizeof(drain))) {
    }
    guard.fds.push_back(fd);
  }

  const int64_t deadline = (timeoutMs > 0) ? (monotonicMs() + timeoutMs) : 0;
  std::vector<pollfd> pfds;
  pfds.reserve(guard.fds.size());
  for (int fd : guard.fds) pfds.push_back({fd, POLLIN, 0});

  for (;;) {
    if (sleepByCover && hallOpened()) return 0;

    int waitMs = sleepByCover ? 250 : 1000;
    if (timeoutMs > 0) {
      const int64_t rem = deadline - monotonicMs();
      if (rem <= 0) return 2;
      if (rem < waitMs) waitMs = static_cast<int>(rem);
    }

    if (pfds.empty()) {
      usleep(static_cast<useconds_t>(waitMs) * 1000u);
      continue;
    }

    const int rc = poll(pfds.data(), pfds.size(), waitMs);
    if (rc < 0) {
      if (errno == EINTR) continue;
      return 1;
    }
    if (rc == 0) continue;

    for (auto &p : pfds) {
      if (!(p.revents & POLLIN)) continue;
      input_event ev {};
      while (read(p.fd, &ev, sizeof(ev)) == static_cast<ssize_t>(sizeof(ev))) {
        if (ev.type == EV_KEY && ev.code == KEY_POWER && ev.value == 1) {
          return 0;
        }
      }
    }
  }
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

volatile sig_atomic_t termSignalCaught = 0;

void handleTermSignal(int sig) {
  termSignalCaught = sig;
  quitRequested.store(true, std::memory_order_relaxed);
}

void handleCrashSignal(int sig, siginfo_t *info, void *uctx) {
  const char *crashPath = std::getenv("CROSSPOINT_PW5_CRASH_LOG");
  if (!crashPath || !*crashPath) crashPath = "/mnt/us/extensions/crosspoint-pw5/crash.log";
  crashLogFd = open(crashPath, O_WRONLY | O_CREAT | O_APPEND, 0644);
  writeStr("\n[PW5-CRASH] sig=");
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
    std::fprintf(stderr, "[PW5-SYS] %s %s %s\n", u.sysname, u.release, u.machine);
  }
  const unsigned long hwcap = getauxval(AT_HWCAP);
  const char *plat = reinterpret_cast<const char *>(getauxval(AT_PLATFORM));
  std::fprintf(stderr, "[PW5-SYS] hwcap=0x%lx platform=%s\n", hwcap, plat ? plat : "(null)");
}

int runUiFontSelfTest() {
  const std::string family = sdFontSystem.activeUiFontName();
  std::fprintf(stderr, "[PW5-FONTTEST] UI font: '%s'\n", family.empty() ? "built-in Bitter" : family.c_str());
  std::vector<uint32_t> cps;
  for (uint32_t cp = 0x20; cp <= 0x7E; ++cp) cps.push_back(cp);
  for (uint32_t cp = 0xA0; cp <= 0xFF; ++cp) cps.push_back(cp);
  for (uint32_t cp : {0x2013u, 0x2014u, 0x2018u, 0x2019u, 0x201Cu, 0x201Du, 0x2022u, 0x2026u, 0x2190u, 0x2191u,
                      0x2192u, 0x2193u, 0x00B7u, 0x20ACu, 0x2122u, 0x2212u, 0x00D7u}) {
    cps.push_back(cp);
  }
  auto utf8 = [](uint32_t cp) {
    std::string out;
    if (cp < 0x80) {
      out += static_cast<char>(cp);
    } else if (cp < 0x800) {
      out += static_cast<char>(0xC0 | (cp >> 6));
      out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
      out += static_cast<char>(0xE0 | (cp >> 12));
      out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
      out += static_cast<char>(0x80 | (cp & 0x3F));
    }
    return out;
  };
  constexpr int kIds[] = {SMALL_FONT_ID, UI_10_FONT_ID, UI_12_FONT_ID};
  constexpr EpdFontFamily::Style kStyles[] = {EpdFontFamily::REGULAR, EpdFontFamily::BOLD, EpdFontFamily::ITALIC,
                                              EpdFontFamily::BOLD_ITALIC};
  const uint8_t savedSize = kindle3::uifont::getSize();
  int failures = 0;
  RenderLock lock;
  for (uint8_t size : kindle3::uifont::kSelectableSizes) {
    kindle3::uifont::currentSizeRef() = size;
    if (!sdFontSystem.applyUiFont(renderer, family.c_str())) {
      std::fprintf(stderr, "[PW5-FONTTEST] size %u: failed to load UI font\n", size);
      ++failures;
      continue;
    }
    for (size_t slot = 0; slot < 3; ++slot) {
      for (int st = 0; st < 4; ++st) {
        for (uint32_t cp : cps) {
          renderer.drawText(kIds[slot], 10, 10, utf8(cp).c_str(), true, kStyles[st]);
          if (sdFontSystem.uiTtfFailed()) {
            std::fprintf(stderr, "[PW5-FONTTEST] FAIL ui=%upt slot=%zu (%upt) style=%d cp=U+%04X\n", size, slot,
                         kindle3::uifont::slotPointSize(slot), st, cp);
            ++failures;
            sdFontSystem.applyUiFont(renderer, family.c_str());
          }
        }
      }
    }
    std::fprintf(stderr, "[PW5-FONTTEST] ui=%upt done (failures so far: %d)\n", size, failures);
  }
  kindle3::uifont::currentSizeRef() = savedSize;
  sdFontSystem.applyUiFont(renderer, family.c_str());
  std::fprintf(stderr, "[PW5-FONTTEST] total failures: %d\n", failures);
  return failures;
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
    return blitFb4File(argv[2], argc >= 4 ? std::atoi(argv[3]) : 0);
  }
  if (argc >= 3 && std::strcmp(argv[1], "--wait-tap") == 0) return waitForTapAndTouchFlag(argc, argv);
  if (argc >= 2 && std::strcmp(argv[1], "--wait-wake") == 0) {
    const int timeoutMs = (argc >= 3) ? std::atoi(argv[2]) : 0;
    const bool sleepByCover = (argc >= 4) && (std::atoi(argv[3]) != 0);
    return waitForWakeEvent(timeoutMs, sleepByCover);
  }

  installCrashHandlers();
  logSystemInfo();

  if (const char *customRoot = std::getenv("CROSSPOINT_STORAGE_ROOT"); customRoot && *customRoot) {
    setenv("CROSSPOINT_SIM_SD", customRoot, 1);
  } else if (!std::getenv("CROSSPOINT_SIM_SD") && !std::getenv("CROSSPOINT_EMU_SD")) {
    setenv("CROSSPOINT_SIM_SD", "/mnt/us", 0);
  }

  SimulatorLifecycle::initProcessArgs(argv);

  auto installSignal = [](int sig, void (*handler)(int)) {
    struct sigaction sa {};
    sa.sa_handler = handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(sig, &sa, nullptr);
  };
  installSignal(SIGINT, handleTermSignal);
  installSignal(SIGTERM, handleTermSignal);
  installSignal(SIGUSR1, handleSleepSignal);
  installSignal(SIGUSR2, handleUsbSignal);
  std::signal(SIGPIPE, SIG_IGN);

  if (FILE *pf = std::fopen("/var/tmp/crosspoint-pw5-app.pid", "w")) {
    std::fprintf(pf, "%d\n", static_cast<int>(getpid()));
    std::fclose(pf);
  }

  setup();
  if (std::getenv("CROSSPOINT_PW5_FONTTEST")) _exit(runUiFontSelfTest() == 0 ? 0 : 1);
  std::fprintf(stderr, "[PW5-FONT] UI font at launch: '%s' (reader: '%s', %d font families found)\n",
               sdFontSystem.activeUiFontName()[0] ? sdFontSystem.activeUiFontName() : "built-in Bitter",
               SETTINGS.sdFontFamilyName, sdFontSystem.registry().getFamilyCount());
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

  while (!display.shouldQuit()) {
    gpio.beginFrame();
    loop();
    if (externalSleepRequested) {
      externalSleepRequested = 0;
      std::fprintf(stderr, "[PW5-POWER] received SIGUSR1 from powerd, entering sleep\n");
      std::fflush(stderr);
      kindle3::progress::flushPending();
      enterDeepSleep(false);
      break;
    }
    if (gpio.consumeSimulatorSleepRequest()) {
      kindle3::progress::flushPending();
      enterDeepSleep(false);
      break;
    }
    if (externalUsbRequested) handOffToUsbDriveMode("usbPlugIn from launcher");
    if (kindle_pw5::input::consumeUsbHandoffRequest()) handOffToUsbDriveMode("computer USB connection detected");
    display.presentIfNeeded();
    if (kindle3::input::consumeScreenshotRequest()) {
      RenderLock lock;
      char filename[256];
      buildScreenshotFilename(activityManager.getScreenshotInfo(), filename, sizeof(filename));
      if (kindle3::display::saveGrayscaleScreenshotBmp(filename)) {
        std::fprintf(stderr, "[PW5-SCR] saved grayscale screenshot: %s\n", filename);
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
      std::fprintf(stderr, "[PW5-HIDDEN] reveal=%d (hidden=%zu)\n", revealed ? 1 : 0,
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
        gpio.wasUsbStateChanged() || gpio.wasTouchActivity()) {
      lastActiveMs = now;
    }
    if (display.shouldQuit()) break;
    const bool bgPending = kindle3::input::isBackgroundWorkPending();
    const bool recentlyActive = (now - lastActiveMs) < 600;
    const int pollMs = bgPending ? 1 : (recentlyActive ? 12 : 250);
    kindle3::input::waitForEvents(pollMs);
  }

  if (termSignalCaught != 0) {
    std::fprintf(stderr, "[PW5-MAIN] caught signal %d, shutting down cleanly\n",
                 static_cast<int>(termSignalCaught));
  }
  kindle3::progress::flushPending();
  _exit(SimulatorLifecycle::exitCode());
}
