#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/auxv.h>
#include <sys/utsname.h>
#include <thread>
#include <ucontext.h>
#include <unistd.h>

#include "Arduino.h"
#include "HalDisplay.h"
#include "HalGPIO.h"
#include "SimulatorLifecycle.h"

extern void setup();
extern void loop();
extern void enterDeepSleep(bool fromTimeout = false);
extern HalDisplay display;
extern std::atomic<bool> quitRequested;

namespace kindle_voyage::input {
bool consumeUsbHandoffRequest();
}

namespace {

volatile sig_atomic_t externalSleepRequested = 0;

void handleSleepSignal(int) { externalSleepRequested = 1; }

void writeStr(const char *s) {
  if (!s) return;
  ssize_t ignored = write(STDERR_FILENO, s, std::strlen(s));
  (void)ignored;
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
  std::fprintf(stderr, "[KV-MAIN] caught signal %d, shutting down cleanly\n", sig);
  quitRequested.store(true);
}

void handleCrashSignal(int sig, siginfo_t *info, void *uctx) {
  writeStr("\n[KV-CRASH] sig=");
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
  }
#else
  (void)uctx;
#endif
  writeStr("\n");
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
    std::fprintf(stderr, "[KV-SYS] %s %s %s\n", u.sysname, u.release, u.machine);
  }
  const unsigned long hwcap = getauxval(AT_HWCAP);
  const char *plat = reinterpret_cast<const char *>(getauxval(AT_PLATFORM));
  std::fprintf(stderr, "[KV-SYS] hwcap=0x%lx platform=%s\n", hwcap, plat ? plat : "(null)");
}

}  // namespace

int main(int argc, char **argv) {
  (void)argc;

  installCrashHandlers();
  logSystemInfo();

  // Default storage root on Kindle Voyage to /mnt/us unless overridden.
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

  while (!display.shouldQuit()) {
    gpio.beginFrame();
    loop();
    if (externalSleepRequested) {
      externalSleepRequested = 0;
      std::fprintf(stderr, "[KV-POWER] received SIGUSR1 from powerd, entering sleep\n");
      std::fflush(stderr);
      enterDeepSleep(false);
      break;
    }
    if (kindle_voyage::input::consumeUsbHandoffRequest()) {
      std::fprintf(stderr, "[KV-USB] computer USB connection detected, handing off (exit 43)\n");
      std::fflush(stderr);
      sync();
      _exit(43);
    }
    if (gpio.consumeSimulatorSleepRequest()) {
      enterDeepSleep(false);
      break;
    }
    display.presentIfNeeded();
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }

  _exit(SimulatorLifecycle::exitCode());
}
