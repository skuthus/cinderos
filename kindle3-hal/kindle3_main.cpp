#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <linux/fb.h>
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
#include "GfxRenderer.h"
#include "HalDisplay.h"
#include "HalGPIO.h"
#include "Kindle3PageCache.h"
#include "Kindle3Radio.h"
#include "MappedInputManager.h"
#include "SimulatorLifecycle.h"
#include "activities/ActivityManager.h"
#include "activities/boot_sleep/SleepActivity.h"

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
}
namespace kindle3::progress {
void flushPending();
}
namespace kindle3::display {
bool restorePostSleepFb4(const uint8_t *srcFb4, const uint8_t *srcBwFb);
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
      usleep(250000);
    }
  }

  pstate =
      kindle3::radio::trimOutput(kindle3::radio::runCmdCapture("/usr/bin/lipc-get-prop com.lab126.powerd state 2>/dev/null"));
  if (!containsCaseInsensitive(pstate, "active")) {
    // Blocks in kernel until physical Power slider wakes from hardware suspend-to-RAM.
    kindle3::radio::runCmdCapture("/usr/bin/lipc-wait-event com.lab126.powerd outOfScreenSaver 2>/dev/null");
  }

  // Hardware woke up! Unlock input devices and restore the exact pre-sleep page in ~0.4 ms.
  writeProcText("/proc/keypad", "unlock\n");
  writeProcText("/proc/fiveway", "unlock\n");
  usleep(80000);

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

  kindle3::input::drainEvents();
  externalSleepRequested = 0;
  return true;
}

int blitRawFb4AndRefresh(const char *fb4Path) {
  FILE *f = std::fopen(fb4Path, "rb");
  if (!f) return 1;
  std::vector<uint8_t> buf(kindle3::page_cache::kFb4Bytes);
  const size_t nread = std::fread(buf.data(), 1, buf.size(), f);
  std::fclose(f);
  if (nread != buf.size()) return 2;

  const int fd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
  if (fd < 0) return 3;
  struct fb_fix_screeninfo finfo {};
  size_t mapSize = buf.size();
  if (ioctl(fd, FBIOGET_FSCREENINFO, &finfo) == 0 && finfo.smem_len >= buf.size()) {
    mapSize = finfo.smem_len;
  }
  void *mapped = mmap(nullptr, mapSize, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (mapped == MAP_FAILED) {
    close(fd);
    return 4;
  }
  std::memcpy(mapped, buf.data(), buf.size());
  ioctl(fd, kindle3::einkfb::FBIO_EINK_UPDATE_DISPLAY,
        static_cast<unsigned long>(kindle3::einkfb::fx_update_partial));
  munmap(mapped, mapSize);
  close(fd);
  return 0;
}

}  // namespace

int main(int argc, char **argv) {
  if (argc >= 3 && std::strcmp(argv[1], "--blit-fb4") == 0) {
    return blitRawFb4AndRefresh(argv[2]);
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
  std::thread([] { kindle3::radio::applySavedRadioPreference(); }).detach();

  unsigned long lastActiveMs = millis();

  while (!display.shouldQuit()) {
    gpio.beginFrame();
    loop();
    if (externalSleepRequested) {
      externalSleepRequested = 0;
      std::fprintf(stderr, "[K3-POWER] received SIGUSR1 from powerd, entering in-RAM suspend\n");
      std::fflush(stderr);
      if (!performInRamSleep()) {
        kindle3::progress::flushPending();
        enterDeepSleep(false);
        break;
      }
      lastActiveMs = millis();
      continue;
    }
    if (gpio.consumeSimulatorSleepRequest()) {
      if (!performInRamSleep()) {
        kindle3::progress::flushPending();
        enterDeepSleep(false);
        break;
      }
      lastActiveMs = millis();
      continue;
    }
    display.presentIfNeeded();
    const unsigned long now = millis();
    if (gpio.rawInputActive() || gpio.wasAnyPressed() || gpio.wasAnyReleased() || gpio.wasHomeKeyPressed() ||
        gpio.wasUsbStateChanged()) {
      lastActiveMs = now;
    }
    // Use 1 ms poll cadence while background page pre-rendering or chapter builds are
    // running (so N+1/N+2 cache fills immediately between turns), 12 ms shortly after
    // input, and 250 ms when idle (waking in <0.1 ms on any button interrupt).
    const bool bgPending = kindle3::input::isBackgroundWorkPending();
    const bool recentlyActive = (now - lastActiveMs) < 600;
    const int pollMs = bgPending ? 1 : (recentlyActive ? 12 : 250);
    kindle3::input::waitForEvents(pollMs);
  }

  kindle3::progress::flushPending();
  _exit(SimulatorLifecycle::exitCode());
}
