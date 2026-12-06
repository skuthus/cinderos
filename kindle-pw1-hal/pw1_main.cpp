// CinderOS main loop for Amazon Kindle Paperwhite 2012.
// Derived from kindle3-hal/kindle3_main.cpp so PW1 runs the exact Kindle Keyboard 3 interface
// (Editorial theme, onboarding, request handling, idle polling). PW1 differences: sleep and USB
// Drive Mode always go through launch.sh (exit 42 / exit 43) instead of the K3's in-RAM suspend
// and einkfb USB screen, and SIGUSR2 from launch.sh's usbPlugIn watcher starts USB Drive Mode.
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
namespace kindle_pw1::input {
bool consumeUsbHandoffRequest();
}
namespace kindle3::display {
bool saveGrayscaleScreenshotBmp(const char *path);
void flashScreenshotBorder();
}

namespace {

volatile sig_atomic_t externalSleepRequested = 0;

void handleSleepSignal(int) {
  externalSleepRequested = 1;
}

// SIGUSR2 from launch.sh's LIPC watcher (com.lab126.hal usbPlugIn): hand off to USB Drive Mode.
volatile sig_atomic_t externalUsbRequested = 0;
void handleUsbSignal(int) { externalUsbRequested = 1; }

[[noreturn]] void handOffToUsbDriveMode(const char *why) {
  std::fprintf(stderr, "[PW1-USB] %s, handing off to USB Drive Mode (exit 43)\n", why);
  std::fflush(stderr);
  kindle3::progress::flushPending();
  sync();
  _exit(43);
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
  std::fprintf(stderr, "[PW1-MAIN] caught signal %d, shutting down cleanly\n", sig);
  quitRequested.store(true);
}

void handleCrashSignal(int sig, siginfo_t *info, void *uctx) {
  crashLogFd = open("/mnt/us/extensions/crosspoint/crash.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
  writeStr("\n[PW1-CRASH] sig=");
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
    std::fprintf(stderr, "[PW1-SYS] %s %s %s\n", u.sysname, u.release, u.machine);
  }
  const unsigned long hwcap = getauxval(AT_HWCAP);
  const char *plat = reinterpret_cast<const char *>(getauxval(AT_PLATFORM));
  std::fprintf(stderr, "[PW1-SYS] hwcap=0x%lx platform=%s\n", hwcap, plat ? plat : "(null)");
}

// Diagnostic (CROSSPOINT_PW1_FONTTEST=1): draw every common character in every style of the
// active UI font at every selectable UI size, and report any glyph that trips the UI font's
// load-failure flag (which makes CinderOS fall back to the built-in fonts).
int runUiFontSelfTest() {
  const std::string family = sdFontSystem.activeUiFontName();
  std::fprintf(stderr, "[PW1-FONTTEST] UI font: '%s'\n", family.empty() ? "built-in Bitter" : family.c_str());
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
      std::fprintf(stderr, "[PW1-FONTTEST] size %u: failed to load UI font\n", size);
      ++failures;
      continue;
    }
    for (size_t slot = 0; slot < 3; ++slot) {
      for (int st = 0; st < 4; ++st) {
        for (uint32_t cp : cps) {
          renderer.drawText(kIds[slot], 10, 10, utf8(cp).c_str(), true, kStyles[st]);
          if (sdFontSystem.uiTtfFailed()) {
            std::fprintf(stderr, "[PW1-FONTTEST] FAIL ui=%upt slot=%zu (%upt) style=%d cp=U+%04X\n", size, slot,
                         kindle3::uifont::slotPointSize(slot), st, cp);
            ++failures;
            sdFontSystem.applyUiFont(renderer, family.c_str());
          }
        }
      }
    }
    std::fprintf(stderr, "[PW1-FONTTEST] ui=%upt done (failures so far: %d)\n", size, failures);
  }
  kindle3::uifont::currentSizeRef() = savedSize;
  sdFontSystem.applyUiFont(renderer, family.c_str());
  std::fprintf(stderr, "[PW1-FONTTEST] total failures: %d\n", failures);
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

// ---- Power button ----
// The PW1 PMIC reports Power presses only to the kernel ("pmic: PWRON1 event"); the stock GUI relays
// them to powerd, but CinderOS stops that GUI, so powerd never fires goingToScreenSaver. Watch the
// kernel message in syslog instead. The firmware rotates /var/log/messages (cron jobs missed during
// suspend run right after wake), so detect a replaced or truncated file and reopen it, draining the
// old one first. Presses in the first 4 s are ignored: the press that woke the Kindle is logged
// around the time CinderOS relaunches.
class PowerButtonLogWatcher {
 public:
  // True once per new Power press.
  bool poll() {
    const unsigned long now = millis();
    if (startMs_ == 0) startMs_ = now ? now : 1;
    if (now - lastPollMs_ < 200) return false;
    lastPollMs_ = now;

    bool pressed = false;
    if (fd_ < 0) {
      if (now - lastOpenAttemptMs_ < 1000 && lastOpenAttemptMs_ != 0) return false;
      lastOpenAttemptMs_ = now;
      // First open starts at the end (old presses are history); a reopen after rotation reads the
      // new file from the start.
      if (!open(firstOpen_)) return false;
      firstOpen_ = false;
    }
    pressed = drain();

    struct stat st{};
    if (stat(path(), &st) != 0) {
      reset();  // file gone; retry open later
    } else if (st.st_ino != ino_ || st.st_size < offset_) {
      std::fprintf(stderr, "[PW1-POWER] %s %s; reopening\n", path(), st.st_ino != ino_ ? "rotated" : "truncated");
      reset();
      if (open(false)) pressed = drain() || pressed;
    }

    if (pressed && now - startMs_ < 4000) {
      std::fprintf(stderr, "[PW1-POWER] ignoring Power press within 4 s of launch/wake\n");
      return false;
    }
    return pressed;
  }

 private:
  static const char *path() {
    const char *p = std::getenv("CROSSPOINT_PW1_SYSLOG");
    return (p && *p) ? p : "/var/log/messages";
  }

  bool open(bool atEnd) {
    fd_ = ::open(path(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd_ < 0) return false;
    struct stat st{};
    if (fstat(fd_, &st) != 0) {
      reset();
      return false;
    }
    ino_ = st.st_ino;
    offset_ = atEnd ? st.st_size : 0;
    lseek(fd_, offset_, SEEK_SET);
    carry_.clear();
    return true;
  }

  void reset() {
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
    carry_.clear();
  }

  // Read everything appended since the last call; true if it contains a PWRON1 line.
  bool drain() {
    bool found = false;
    char buf[4096];
    for (;;) {
      const ssize_t n = read(fd_, buf, sizeof(buf));
      if (n <= 0) break;
      offset_ += n;
      carry_.append(buf, static_cast<size_t>(n));
      if (carry_.find("PWRON1") != std::string::npos) found = true;
      // Keep only a short tail so a match split across reads is still found.
      if (carry_.size() > 16) carry_.erase(0, carry_.size() - 16);
    }
    return found;
  }

  int fd_ = -1;
  ino_t ino_ = 0;
  off_t offset_ = 0;
  std::string carry_;
  bool firstOpen_ = true;
  unsigned long startMs_ = 0;
  unsigned long lastPollMs_ = 0;
  unsigned long lastOpenAttemptMs_ = 0;
};

PowerButtonLogWatcher powerButton;

}  // namespace

int main(int argc, char **argv) {
  (void)argc;
  installCrashHandlers();
  logSystemInfo();

  // Default storage root on Kindle Paperwhite to /mnt/us unless overridden.
  if (const char *customRoot = std::getenv("CROSSPOINT_STORAGE_ROOT"); customRoot && *customRoot) {
    setenv("CROSSPOINT_SIM_SD", customRoot, 1);
  } else if (!std::getenv("CROSSPOINT_SIM_SD") && !std::getenv("CROSSPOINT_EMU_SD")) {
    setenv("CROSSPOINT_SIM_SD", "/mnt/us", 0);
  }

  SimulatorLifecycle::initProcessArgs(argv);

  std::signal(SIGINT, handleTermSignal);
  std::signal(SIGTERM, handleTermSignal);
  std::signal(SIGUSR1, handleSleepSignal);
  std::signal(SIGUSR2, handleUsbSignal);
  std::signal(SIGPIPE, SIG_IGN);

  // launch.sh signals this pid (SIGUSR1 sleep, SIGUSR2 USB). Its own `$!` can be an intermediate
  // busybox ash process rather than this binary, which the signal would kill instead.
  if (FILE *pf = std::fopen("/var/tmp/crosspoint-pw1-app.pid", "w")) {
    std::fprintf(pf, "%d\n", static_cast<int>(getpid()));
    std::fclose(pf);
  }

  setup();
  if (std::getenv("CROSSPOINT_PW1_FONTTEST")) _exit(runUiFontSelfTest() == 0 ? 0 : 1);
  std::fprintf(stderr, "[PW1-FONT] UI font at launch: '%s' (reader: '%s', %d font families found)\n",
               sdFontSystem.activeUiFontName()[0] ? sdFontSystem.activeUiFontName() : "built-in Bitter",
               SETTINGS.sdFontFamilyName, sdFontSystem.registry().getFamilyCount());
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

  while (!display.shouldQuit()) {
    gpio.beginFrame();
    loop();
    if (externalSleepRequested) {
      externalSleepRequested = 0;
      // PW1 sleeps through launch.sh (exit 42 -> /sys/power/state mem -> relaunch on wake).
      std::fprintf(stderr, "[PW1-POWER] received SIGUSR1 from powerd, entering sleep\n");
      std::fflush(stderr);
      kindle3::progress::flushPending();
      enterDeepSleep(false);
      break;
    }
    if (powerButton.poll()) {
      std::fprintf(stderr, "[PW1-POWER] Power button (PWRON1), entering sleep\n");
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
    if (kindle_pw1::input::consumeUsbHandoffRequest()) handOffToUsbDriveMode("computer USB connection detected");
    display.presentIfNeeded();
    if (kindle3::input::consumeScreenshotRequest()) {
      RenderLock lock;
      char filename[256];
      buildScreenshotFilename(activityManager.getScreenshotInfo(), filename, sizeof(filename));
      if (kindle3::display::saveGrayscaleScreenshotBmp(filename)) {
        std::fprintf(stderr, "[PW1-SCR] saved grayscale screenshot: %s\n", filename);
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
      std::fprintf(stderr, "[PW1-HIDDEN] reveal=%d (hidden=%zu)\n", revealed ? 1 : 0,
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
