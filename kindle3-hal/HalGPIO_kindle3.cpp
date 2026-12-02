#include "HalGPIO.h"

#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#undef BTN_BACK
#undef BTN_CONFIRM
#undef BTN_LEFT
#undef BTN_RIGHT
#undef BTN_UP
#undef BTN_DOWN
#undef BTN_POWER
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "HalDisplay.h"
#include "Kindle3ClipNoteIntent.h"
#include "KindleKeyboardInput.h"
#include "KindleUiFontSize.h"
#include "KindleUsbScreen.h"

extern std::atomic<bool> quitRequested;

namespace kindle3::display {
void forceFullRefresh();
}

namespace kindle3::progress {
void (*gFlushFn)() = nullptr;
void registerFlushCallback(void (*fn)()) { gFlushFn = fn; }
void flushPending() {
  if (gFlushFn) gFlushFn();
}
}  // namespace kindle3::progress

namespace {

constexpr int kNumButtons = 7;
constexpr unsigned long kHomeLongPressMs = 700;
constexpr unsigned long kMenuUsbHoldMs = 850;

struct ScriptEvent {
  unsigned long atMs = 0;
  enum class Type { Press, Release, HomeTap, Sleep, Usb, Quit } type = Type::Quit;
  int button = -1;
  bool handled = false;
};

std::vector<int> evdevFds;
bool inputInitialized = false;
bool buttonDown[kNumButtons] = {};
bool pressedThisFrame[kNumButtons] = {};
bool releasedThisFrame[kNumButtons] = {};
unsigned long buttonPressTime[kNumButtons] = {};

bool homeKeyDown = false;
bool homeKeyPressedThisFrame = false;
bool homeKeyTappedThisFrame = false;
bool homeKeyLongPressedThisFrame = false;
bool homeKeyLongFired = false;
unsigned long homeKeyPressedAt = 0;

bool menuKeyDown = false;
bool menuUsbFired = false;
bool menuShortTapReleasePending = false;
unsigned long menuKeyPressedAt = 0;

bool altHeld = false;
bool shiftHeld = false;
bool symHeld = false;
bool symUsedAsChord = false;
bool spaceSwallowedForScreenshot = false;
std::atomic<bool> screenshotRequested{false};
std::atomic<bool> onboardingRequested{false};
std::atomic<bool> textSettingsRequested{false};
std::atomic<bool> toggleRevealHiddenRequested{false};
std::atomic<bool> shortcutsRequested{false};
bool powerSliderDown = false;
unsigned long powerSliderPressedAt = 0;
bool sleepRequested = false;

bool lastUsbState = false;
bool usbChanged = false;
unsigned long lastUsbPollMs = 0;

std::vector<ScriptEvent> scriptEvents;
bool scriptParsed = false;

bool hasEvKeySupport(int fd) {
  unsigned long evBits[(EV_MAX + 31) / 32] = {};
  if (ioctl(fd, EVIOCGBIT(0, sizeof(evBits)), evBits) < 0) return true;
  return (evBits[EV_KEY / (8 * sizeof(unsigned long))] &
          (1UL << (EV_KEY % (8 * sizeof(unsigned long))))) != 0;
}

void openEvdevDevices() {
  if (inputInitialized) return;
  inputInitialized = true;

  // Optional explicit colon-separated list of input devices.
  if (const char *envDevs = std::getenv("CROSSPOINT_K3_INPUT"); envDevs && *envDevs) {
    std::string spec(envDevs);
    size_t start = 0;
    while (start < spec.size()) {
      size_t end = spec.find(':', start);
      std::string path = spec.substr(start, end == std::string::npos ? std::string::npos : end - start);
      if (!path.empty()) {
        int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd >= 0) evdevFds.push_back(fd);
      }
      if (end == std::string::npos) break;
      start = end + 1;
    }
    return;
  }

  // Auto-discover Kindle 3 keypad & fiveway controllers under /dev/input/event*.
  for (int idx = 0; idx < 8; ++idx) {
    char path[32];
    std::snprintf(path, sizeof(path), "/dev/input/event%d", idx);
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) continue;
    if (!hasEvKeySupport(fd)) {
      close(fd);
      continue;
    }
    // Grab device exclusively when CROSSPOINT_K3_GRAB=1 (optional; launcher normally pauses cvm).
    if (const char *grab = std::getenv("CROSSPOINT_K3_GRAB"); grab && grab[0] == '1') {
      ioctl(fd, EVIOCGRAB, 1);
    }
    evdevFds.push_back(fd);
  }
  std::fprintf(stderr, "[K3-INPUT] opened %zu evdev input device(s)\n", evdevFds.size());
}

// Parse optional headless test script: CROSSPOINT_K3_SCRIPT="1500:DOWN;1650:DOWN_UP;3000:QUIT"
void parseTestScriptIfNeeded() {
  if (scriptParsed) return;
  scriptParsed = true;
  const char *spec = std::getenv("CROSSPOINT_K3_SCRIPT");
  if (!spec || !*spec) return;

  auto nameToBtn = [](const std::string &name) -> int {
    if (name == "BACK") return HalGPIO::BTN_BACK;
    if (name == "CONFIRM") return HalGPIO::BTN_CONFIRM;
    if (name == "LEFT") return HalGPIO::BTN_LEFT;
    if (name == "RIGHT") return HalGPIO::BTN_RIGHT;
    if (name == "UP") return HalGPIO::BTN_UP;
    if (name == "DOWN") return HalGPIO::BTN_DOWN;
    if (name == "POWER") return HalGPIO::BTN_POWER;
    return -1;
  };

  std::string s(spec);
  size_t pos = 0;
  while (pos < s.size()) {
    size_t semi = s.find(';', pos);
    std::string tok = s.substr(pos, semi == std::string::npos ? std::string::npos : semi - pos);
    size_t colon = tok.find(':');
    if (colon != std::string::npos && colon + 1 < tok.size()) {
      unsigned long atMs = std::strtoul(tok.substr(0, colon).c_str(), nullptr, 10);
      std::string act = tok.substr(colon + 1);
      if (act == "QUIT") {
        scriptEvents.push_back({atMs, ScriptEvent::Type::Quit, -1, false});
      } else if (act == "SLEEP") {
        scriptEvents.push_back({atMs, ScriptEvent::Type::Sleep, -1, false});
      } else if (act == "USB") {
        scriptEvents.push_back({atMs, ScriptEvent::Type::Usb, -1, false});
      } else if (act == "HOME") {
        scriptEvents.push_back({atMs, ScriptEvent::Type::HomeTap, -1, false});
      } else if (act.size() > 3 && act.substr(act.size() - 3) == "_UP") {
        int b = nameToBtn(act.substr(0, act.size() - 3));
        if (b >= 0) scriptEvents.push_back({atMs, ScriptEvent::Type::Release, b, false});
      } else {
        int b = nameToBtn(act);
        if (b >= 0) scriptEvents.push_back({atMs, ScriptEvent::Type::Press, b, false});
      }
    }
    if (semi == std::string::npos) break;
    pos = semi + 1;
  }
}

void emitButtonEdge(int btn, bool down) {
  if (btn < 0 || btn >= kNumButtons) return;
  if (down) {
    if (!buttonDown[btn]) {
      buttonDown[btn] = true;
      pressedThisFrame[btn] = true;
      buttonPressTime[btn] = millis();
    }
  } else {
    if (buttonDown[btn]) {
      buttonDown[btn] = false;
      releasedThisFrame[btn] = true;
    }
  }
}

void emitHomeKey(bool down) {
  if (down) {
    if (!homeKeyDown) {
      homeKeyDown = true;
      homeKeyPressedThisFrame = true;
      homeKeyLongFired = false;
      homeKeyPressedAt = millis();
    }
  } else {
    if (homeKeyDown) {
      homeKeyDown = false;
      if (!homeKeyLongFired) {
        homeKeyTappedThisFrame = true;
      }
      homeKeyLongFired = false;
    }
  }
}

// Map Kindle Keyboard 3 physical QWERTY keys to ASCII when text entry is active.
char mapKindleQwertyChar(uint16_t code, bool shift, bool alt) {
  switch (code) {
    // Top row: Q-P (Alt -> 1-0, matching Kindle Keyboard 3 keycap markings; Alt+Shift -> !-) )
    case 16: return alt ? (shift ? '!' : '1') : (shift ? 'Q' : 'q');
    case 17: return alt ? (shift ? '@' : '2') : (shift ? 'W' : 'w');
    case 18: return alt ? (shift ? '#' : '3') : (shift ? 'E' : 'e');
    case 19: return alt ? (shift ? '$' : '4') : (shift ? 'R' : 'r');
    case 20: return alt ? (shift ? '%' : '5') : (shift ? 'T' : 't');
    case 21: return alt ? (shift ? '^' : '6') : (shift ? 'Y' : 'y');
    case 22: return alt ? (shift ? '&' : '7') : (shift ? 'U' : 'u');
    case 23: return alt ? (shift ? '*' : '8') : (shift ? 'I' : 'i');
    case 24: return alt ? (shift ? '(' : '9') : (shift ? 'O' : 'o');
    case 25: return alt ? (shift ? ')' : '0') : (shift ? 'P' : 'p');

    // Middle row: A-L (Alt -> common URL / punctuation symbols)
    case 30: return alt ? '@'  : (shift ? 'A' : 'a');
    case 31: return alt ? '-'  : (shift ? 'S' : 's');
    case 32: return alt ? '_'  : (shift ? 'D' : 'd');
    case 33: return alt ? ':'  : (shift ? 'F' : 'f');
    case 34: return alt ? '/'  : (shift ? 'G' : 'g');
    case 35: return alt ? '?'  : (shift ? 'H' : 'h');
    case 36: return alt ? '!'  : (shift ? 'J' : 'j');
    case 37: return alt ? '\'' : (shift ? 'K' : 'k');
    case 38: return alt ? '"'  : (shift ? 'L' : 'l');

    // Bottom row: Z-M + '.'
    case 44: return alt ? '(' : (shift ? 'Z' : 'z');
    case 45: return alt ? ')' : (shift ? 'X' : 'x');
    case 46: return alt ? '+' : (shift ? 'C' : 'c');
    case 47: return alt ? '=' : (shift ? 'V' : 'v');
    case 48: return alt ? '&' : (shift ? 'B' : 'b');
    case 49: return alt ? '%' : (shift ? 'N' : 'n');
    case 50: return alt ? '#' : (shift ? 'M' : 'm');
    case 52: return alt ? ':' : (shift ? ',' : '.');

    // Dedicated Space + standard punctuation/digit fallbacks
    case 57: return ' ';
    case 2:  return shift ? '!' : '1';
    case 3:  return shift ? '@' : '2';
    case 4:  return shift ? '#' : '3';
    case 5:  return shift ? '$' : '4';
    case 6:  return shift ? '%' : '5';
    case 7:  return shift ? '^' : '6';
    case 8:  return shift ? '&' : '7';
    case 9:  return shift ? '*' : '8';
    case 10: return shift ? '(' : '9';
    case 11: return shift ? ')' : '0';
    case 12: return shift ? '_' : '-';
    case 13: return shift ? '+' : '=';
    case 39: return shift ? ':' : ';';
    case 40: return shift ? '"' : '\'';
    case 51: return shift ? '<' : ',';
    case 53: return shift ? '?' : '/';
    default: return '\0';
  }
}

// Map Kindle Keyboard 3 (FW 3.x & FW 2.x fallback) Linux evdev keycodes
// to CrossPoint's 7 buttons + Home key + physical QWERTY typing + clean exit chords.
void handleKindleKey(uint16_t code, int32_t value) {
  const bool textActive = kindle3::keyboard::isTextInputActive();
  // value: 0 = release, 1 = press, 2 = autorepeat
  if (value == 2) {
    // Allow smooth key repeat while typing on the physical keyboard.
    if (!textActive) return;
    if (code == 14) {
      kindle3::keyboard::pushKey({kindle3::keyboard::KeyEventType::Backspace, '\0'});
      return;
    }
    if (altHeld && code == 105) {
      kindle3::keyboard::pushKey({kindle3::keyboard::KeyEventType::CursorLeft, '\0'});
      return;
    }
    if (altHeld && code == 106) {
      kindle3::keyboard::pushKey({kindle3::keyboard::KeyEventType::CursorRight, '\0'});
      return;
    }
    if (char ch = mapKindleQwertyChar(code, shiftHeld, altHeld); ch != '\0') {
      kindle3::keyboard::pushKey({kindle3::keyboard::KeyEventType::Char, ch});
    }
    return;
  }

  const bool down = (value != 0);

  // Track modifier keys for clean exit chords and QWERTY typing.
  if (code == 56) {  // Alt
    altHeld = down;
    return;
  }
  if (code == 42) {  // Shift
    shiftHeld = down;
    return;
  }
  if (code == 126 || code == 94) {  // Sym (FW 3.x / 2.x)
    if (down) {
      symHeld = true;
      symUsedAsChord = false;
    } else {
      if (symHeld && !symUsedAsChord && textActive) {
        kindle3::keyboard::pushKey({kindle3::keyboard::KeyEventType::ToggleSymbols, '\0'});
      }
      symHeld = false;
      symUsedAsChord = false;
    }
    return;
  }

  // Exit chords: Shift+Back or Sym+Back everywhere; Alt+Q outside text entry
  // (inside text entry Alt+Q types '1' per the Kindle Keyboard 3 keycap).
  const bool isBackKey = (code == 158 || code == 91);
  const bool isDelKey = (code == 14);
  if (down && (((!textActive) && altHeld && code == 16) ||
               ((shiftHeld || symHeld) && (isBackKey || (!textActive && isDelKey))))) {
    if (symHeld) symUsedAsChord = true;
    std::fprintf(stderr, "[K3-INPUT] exit chord pressed, exiting CrossPoint\n");
    quitRequested.store(true);
    return;
  }

  // Direct USB Drive Mode chord: Shift+U, Sym+U, or Alt+U outside text entry (exit code 43).
  // (Kindle Keyboard 3 has physical Shift and Sym keys rather than Alt; inside text entry
  // Shift+U types 'U' and Alt+U types '7'.)
  if (down && !textActive && (altHeld || shiftHeld || symHeld) && code == 22) {
    if (symHeld) symUsedAsChord = true;
    std::fprintf(stderr, "[K3-INPUT] USB drive mode requested (exit 43)\n");
    std::fflush(stderr);
    kindle3::usb_ui::enterUsbDriveMode();
  }

  // Instant full-screen e-ink refresh shortcut: R (or Shift+R / Sym+R / Alt+G) outside text entry.
  if (down && !textActive && (code == 19 || (altHeld && code == 34))) {
    if (symHeld) symUsedAsChord = true;
    kindle3::display::forceFullRefresh();
    return;
  }

  // Toggle showing/hiding hidden books: Shift+H outside text entry.
  if (down && !textActive && shiftHeld && !altHeld && !symHeld && code == 35) {
    toggleRevealHiddenRequested.store(true, std::memory_order_relaxed);
    return;
  }

  // Keyboard Shortcuts cheat-sheet card: Shift+. / Sym+. / Alt+. (K3 & DXG) or ? (Shift+/) outside text entry.
  if (down && !textActive &&
      (((shiftHeld || symHeld || altHeld) && code == 52) || (shiftHeld && code == 53))) {
    if (symHeld) symUsedAsChord = true;
    shortcutsRequested.store(true, std::memory_order_relaxed);
    return;
  }

  // Reader 1-key shortcuts + Library type-to-search typeahead outside text entry.
  // H = Highlights, N = Book Note, D = Dictionary Lookup, B = Toggle Bookmark.
  if (down && !textActive && !altHeld && !shiftHeld && !symHeld) {
    if (code == 35) {  // H
      kindle3::clip_note_intent::postReaderKeyAction(kindle3::clip_note_intent::ReaderKeyAction::Highlights);
      kindle3::keyboard::pushTypeahead('h');
      return;
    }
    if (code == 49) {  // N
      kindle3::clip_note_intent::postReaderKeyAction(kindle3::clip_note_intent::ReaderKeyAction::Note);
      kindle3::keyboard::pushTypeahead('n');
      return;
    }
    if (code == 32) {  // D
      kindle3::clip_note_intent::postReaderKeyAction(kindle3::clip_note_intent::ReaderKeyAction::Lookup);
      kindle3::keyboard::pushTypeahead('d');
      return;
    }
    if (code == 48) {  // B
      kindle3::clip_note_intent::postReaderKeyAction(kindle3::clip_note_intent::ReaderKeyAction::Bookmark);
      kindle3::keyboard::pushTypeahead('b');
      return;
    }
    if (code != 57) {  // Exclude Space so Space still acts as page/nav if mapped; allow letters, digits, '.', '/'
      if (char ch = mapKindleQwertyChar(code, false, false); ch != '\0') {
        kindle3::keyboard::pushTypeahead(ch);
      }
    }
  }

  // Summon Onboarding chord: Sym+Shift+O (Kindle 3) or Alt+Shift+O (DXG) from anywhere.
  if (down && code == 24 && shiftHeld && (symHeld || altHeld)) {
    if (symHeld) symUsedAsChord = true;
    onboardingRequested.store(true, std::memory_order_relaxed);
    return;
  }

  // Screenshot chord: Shift+Space anywhere (saves 16-level grayscale BMP to /screenshots/).
  if (code == 57) {
    if (down && shiftHeld) {
      spaceSwallowedForScreenshot = true;
      screenshotRequested.store(true, std::memory_order_relaxed);
      return;
    }
    if (!down && spaceSwallowedForScreenshot) {
      spaceSwallowedForScreenshot = false;
      return;
    }
  }

  // Physical QWERTY keyboard routing when KeyboardEntryActivity is active.
  if (textActive) {
    if (code == 14) {  // Del -> Backspace (Shift+Del or Alt+Del clears all)
      if (down) {
        kindle3::keyboard::pushKey({(shiftHeld || altHeld) ? kindle3::keyboard::KeyEventType::ClearAll
                                                           : kindle3::keyboard::KeyEventType::Backspace,
                                    '\0'});
      }
      return;
    }
    if (code == 28) {  // Enter -> submit text entry
      if (down) {
        kindle3::keyboard::pushKey({kindle3::keyboard::KeyEventType::Enter, '\0'});
      }
      return;
    }
    if (altHeld && (code == 105 || code == 106)) {  // Alt+Left / Alt+Right -> move text cursor
      if (down) {
        kindle3::keyboard::pushKey({code == 105 ? kindle3::keyboard::KeyEventType::CursorLeft
                                                : kindle3::keyboard::KeyEventType::CursorRight,
                                    '\0'});
      }
      return;
    }
    if (char ch = mapKindleQwertyChar(code, shiftHeld, altHeld); ch != '\0') {
      if (down) {
        kindle3::keyboard::pushKey({kindle3::keyboard::KeyEventType::Char, ch});
      }
      return;
    }
  }

  switch (code) {
    // Home key (FW 3.x = 102, FW 2.x = 98)
    case 102:
    case 98:
      emitHomeKey(down);
      break;

    // Back key (FW 3.x = 158, FW 2.x = 91) + Del (14) + Esc (1)
    case 158:
    case 91:
    case 14:
    case 1:
      emitButtonEdge(HalGPIO::BTN_BACK, down);
      break;

    // Confirm: 5-way center press (FW 3.x = 194, FW 2.x = 92) + Enter (28) + Space (57)
    case 194:
    case 92:
    case 28:
    case 57:
      emitButtonEdge(HalGPIO::BTN_CONFIRM, down);
      break;

    // 5-way Left (105)
    case 105:
      emitButtonEdge(HalGPIO::BTN_LEFT, down);
      break;

    // 5-way Right (106)
    case 106:
      emitButtonEdge(HalGPIO::BTN_RIGHT, down);
      break;

    // Previous Page & Up: 5-way Up (FW 3.x = 103, FW 2.x = 122),
    // Left Prev Page (193), Right Prev Page (109)
    case 103:
    case 122:
    case 193:
    case 109:
      emitButtonEdge(HalGPIO::BTN_UP, down);
      break;

    // Next Page & Down: 5-way Down (FW 3.x = 108, FW 2.x = 123),
    // Left Next Page (104), Right Next Page (FW 3.x = 191, FW 2.x = 124)
    case 108:
    case 123:
    case 104:
    case 191:
    case 124:
      emitButtonEdge(HalGPIO::BTN_DOWN, down);
      break;

    // Volume Up (115) / Volume Down (114): opt-in page turn (default Off)
    case 115:
      if (kindle3::volume_keys::isPageTurnEnabled() || !down) {
        emitButtonEdge(HalGPIO::BTN_UP, down);
      }
      break;

    case 114:
      if (kindle3::volume_keys::isPageTurnEnabled() || !down) {
        emitButtonEdge(HalGPIO::BTN_DOWN, down);
      }
      break;

    // Menu (139): short press -> CrossPoint BTN_POWER (opens menu);
    // hold (~850 ms) -> direct USB Drive Mode (exit code 43) on both K3 and DXG.
    case 139:
      if (down) {
        if (!menuKeyDown) {
          menuKeyDown = true;
          menuUsbFired = false;
          menuKeyPressedAt = millis();
        }
      } else {
        if (menuKeyDown && !menuUsbFired) {
          // Emit a clean short BTN_POWER tap (pressed this frame, released next frame)
          // so holding Menu never accidentally triggers CrossPoint's long-press sleep.
          emitButtonEdge(HalGPIO::BTN_POWER, true);
          menuShortTapReleasePending = true;
        }
        menuKeyDown = false;
        menuUsbFired = false;
      }
      break;

    // Aa (190 on K3 FW 3.x / 90 on DXG FW 2.x) -> open Text Settings directly from anywhere.
    case 190:
    case 90:
      if (down && !textActive) {
        textSettingsRequested.store(true, std::memory_order_relaxed);
      }
      break;

    // Physical Power slider (KEY_POWER = 116): quick flick enters real Kindle hardware sleep
    // on release (so the slider is already released before powerd suspends).
    case 116:
      if (down) {
        powerSliderDown = true;
        powerSliderPressedAt = millis();
      } else if (powerSliderDown) {
        const unsigned long held = millis() - powerSliderPressedAt;
        powerSliderDown = false;
        if (held < 4000) {
          std::fprintf(stderr, "[K3-POWER] power slider flicked (%lu ms), requesting sleep\n", held);
          sleepRequested = true;
        }
      }
      break;

    default:
      break;
  }
}

bool readUsbChargingSysfs() {
  const char *paths[] = {
      "/sys/devices/platform/fsl-usb2-udc/charging",
      "/sys/devices/system/luigi_battery/luigi_battery0/battery_charging",
      "/sys/devices/platform/charger/charging",
      "/sys/devices/platform/arc_udc/connected",
  };
  for (const char *p : paths) {
    if (FILE *f = std::fopen(p, "r")) {
      int v = 0;
      bool ok = (std::fscanf(f, "%d", &v) == 1);
      std::fclose(f);
      if (ok) return v != 0;
    }
  }
  return false;
}

void pollKindleUsbState() {
  const unsigned long now = millis();
  if (now - lastUsbPollMs < 2000) return;
  lastUsbPollMs = now;
  const bool cur = readUsbChargingSysfs();
  if (cur != lastUsbState) {
    lastUsbState = cur;
    usbChanged = true;
  }
}

}  // namespace

namespace kindle3::input {
std::atomic<bool> bgWorkPending{false};

void setBackgroundWorkPending(bool pending) { bgWorkPending.store(pending, std::memory_order_relaxed); }
bool isBackgroundWorkPending() {
  return bgWorkPending.load(std::memory_order_relaxed) || menuKeyDown || menuShortTapReleasePending;
}
bool consumeScreenshotRequest() { return screenshotRequested.exchange(false, std::memory_order_relaxed); }

bool consumeOnboardingRequest() { return onboardingRequested.exchange(false, std::memory_order_relaxed); }

bool consumeTextSettingsRequest() { return textSettingsRequested.exchange(false, std::memory_order_relaxed); }

bool consumeToggleRevealHiddenRequest() {
  return toggleRevealHiddenRequested.exchange(false, std::memory_order_relaxed);
}
bool consumeShortcutsRequest() { return shortcutsRequested.exchange(false, std::memory_order_relaxed); }

void waitForEvents(int timeoutMs) {
  if (evdevFds.empty()) {
    usleep(static_cast<useconds_t>(timeoutMs > 0 ? timeoutMs : 10) * 1000u);
    return;
  }
  struct pollfd pfds[8];
  const size_t n = evdevFds.size() < 8 ? evdevFds.size() : 8;
  for (size_t i = 0; i < n; ++i) {
    pfds[i].fd = evdevFds[i];
    pfds[i].events = POLLIN;
    pfds[i].revents = 0;
  }
  poll(pfds, static_cast<nfds_t>(n), timeoutMs);
}

void drainEvents() {
  for (int fd : evdevFds) {
    struct input_event ev{};
    while (read(fd, &ev, sizeof(ev)) == static_cast<ssize_t>(sizeof(ev))) {
    }
  }
  std::memset(buttonDown, 0, sizeof(buttonDown));
  std::memset(pressedThisFrame, 0, sizeof(pressedThisFrame));
  std::memset(releasedThisFrame, 0, sizeof(releasedThisFrame));
  homeKeyDown = false;
  homeKeyPressedThisFrame = false;
  homeKeyTappedThisFrame = false;
  homeKeyLongPressedThisFrame = false;
  menuKeyDown = false;
  menuUsbFired = false;
  menuShortTapReleasePending = false;
  altHeld = false;
  shiftHeld = false;
  symHeld = false;
  spaceSwallowedForScreenshot = false;
  screenshotRequested.store(false, std::memory_order_relaxed);
  onboardingRequested.store(false, std::memory_order_relaxed);
  textSettingsRequested.store(false, std::memory_order_relaxed);
  toggleRevealHiddenRequested.store(false, std::memory_order_relaxed);
  shortcutsRequested.store(false, std::memory_order_relaxed);
  powerSliderDown = false;
  sleepRequested = false;
}
}  // namespace kindle3::input

void HalGPIO::begin() {
  openEvdevDevices();
  parseTestScriptIfNeeded();
  lastUsbState = readUsbChargingSysfs();
  usbChanged = false;
  lastUsbPollMs = millis();
}

void HalGPIO::beginFrame() {
  std::memset(pressedThisFrame, 0, sizeof(pressedThisFrame));
  std::memset(releasedThisFrame, 0, sizeof(releasedThisFrame));
  homeKeyPressedThisFrame = false;
  homeKeyTappedThisFrame = false;
  homeKeyLongPressedThisFrame = false;
  usbChanged = false;
  kindle3::input::setBackgroundWorkPending(false);
}

void HalGPIO::update() {
  if (!inputInitialized) openEvdevDevices();
  parseTestScriptIfNeeded();

  // Finish synthetic short Menu tap release from previous frame.
  if (menuShortTapReleasePending) {
    menuShortTapReleasePending = false;
    emitButtonEdge(HalGPIO::BTN_POWER, false);
  }

  // Poll all opened Kindle evdev nodes without blocking.
  for (int fd : evdevFds) {
    struct input_event ev{};
    while (true) {
      ssize_t n = read(fd, &ev, sizeof(ev));
      if (n != static_cast<ssize_t>(sizeof(ev))) break;
      if (ev.type == EV_KEY) {
        handleKindleKey(ev.code, ev.value);
      }
    }
  }

  // Run optional headless script events (used for automated QEMU verification).
  const unsigned long now = millis();
  for (auto &ev : scriptEvents) {
    if (ev.handled || ev.atMs > now) continue;
    ev.handled = true;
    switch (ev.type) {
      case ScriptEvent::Type::Press:
        emitButtonEdge(ev.button, true);
        break;
      case ScriptEvent::Type::Release:
        emitButtonEdge(ev.button, false);
        break;
      case ScriptEvent::Type::HomeTap:
        homeKeyPressedThisFrame = true;
        homeKeyTappedThisFrame = true;
        break;
      case ScriptEvent::Type::Sleep:
        std::fprintf(stderr, "[K3-POWER] scripted sleep requested\n");
        sleepRequested = true;
        break;
      case ScriptEvent::Type::Usb:
        std::fprintf(stderr, "[K3-INPUT] scripted USB drive mode requested (exit 43)\n");
        std::fflush(stderr);
        kindle3::usb_ui::enterUsbDriveMode();
      case ScriptEvent::Type::Quit:
        quitRequested.store(true);
        break;
    }
  }

  // Classify Home key long-press.
  if (homeKeyDown && !homeKeyLongFired && (now - homeKeyPressedAt) >= kHomeLongPressMs) {
    homeKeyLongFired = true;
    homeKeyLongPressedThisFrame = true;
  }

  // Classify Menu key hold (~850 ms) -> direct USB Drive Mode (exit code 43).
  if (menuKeyDown && !menuUsbFired && (now - menuKeyPressedAt) >= kMenuUsbHoldMs) {
    menuUsbFired = true;
    std::fprintf(stderr, "[K3-INPUT] Menu held (%lu ms) -> USB drive mode requested (exit 43)\n",
                 now - menuKeyPressedAt);
    std::fflush(stderr);
    kindle3::usb_ui::enterUsbDriveMode();
  }

  pollKindleUsbState();
}

bool HalGPIO::isXteinkDevice() const { return false; }
bool HalGPIO::hasEdgeSideButtons() const { return false; }
bool HalGPIO::wasCapacitivePagePressed() const { return false; }
bool HalGPIO::isCapacitivePagePressed(uint8_t) const { return false; }
bool HalGPIO::hasTouch() const { return false; }
bool HalGPIO::hasHomeKey() const { return BoardConfig::hasHomeKey(); }
bool HalGPIO::hasToggleSwitch() const { return false; }
bool HalGPIO::isToggleSwitchOn() const { return false; }
bool HalGPIO::wasTouchTap(float &, float &) const { return false; }
bool HalGPIO::wasTouchDown(float &, float &) const { return false; }
bool HalGPIO::wasTouchReleased() const { return false; }
bool HalGPIO::wasTouchReleasedAt(float &, float &) const { return false; }
bool HalGPIO::isTouchTapCandidate(float &, float &, unsigned long &) const { return false; }
bool HalGPIO::isTouchHeldAt(float &, float &) const { return false; }
bool HalGPIO::wasTouchLongPress(float &, float &) const { return false; }
void HalGPIO::suppressTouchContact() {}
unsigned long HalGPIO::lastTouchHeldMs() const { return 0; }
bool HalGPIO::wasSwipe(float &, float &, float &, float &) const { return false; }
bool HalGPIO::wasTouchActivity() const { return false; }
void HalGPIO::setSharedConfirmPowerShortPressEmitsPower(bool) {}
bool HalGPIO::verifyPowerButtonWakeup() { return true; }
HalGPIO::WakeupReason HalGPIO::getWakeupReason() const { return WakeupReason::PowerButton; }

bool HalGPIO::isPressed(uint8_t buttonIndex) const {
  return buttonIndex < kNumButtons && buttonDown[buttonIndex];
}

bool HalGPIO::wasPressed(uint8_t buttonIndex) const {
  return buttonIndex < kNumButtons && pressedThisFrame[buttonIndex];
}

bool HalGPIO::wasAnyPressed() const {
  for (int i = 0; i < kNumButtons; ++i) {
    if (pressedThisFrame[i]) return true;
  }
  return homeKeyPressedThisFrame;
}

bool HalGPIO::wasReleased(uint8_t buttonIndex) const {
  return buttonIndex < kNumButtons && releasedThisFrame[buttonIndex];
}

bool HalGPIO::wasAnyReleased() const {
  for (int i = 0; i < kNumButtons; ++i) {
    if (releasedThisFrame[i]) return true;
  }
  return false;
}

unsigned long HalGPIO::getHeldTime() const {
  const unsigned long now = millis();
  unsigned long maxHeld = 0;
  for (int i = 0; i < kNumButtons; ++i) {
    if (buttonDown[i]) {
      const unsigned long held = now - buttonPressTime[i];
      if (held > maxHeld) maxHeld = held;
    }
  }
  return maxHeld;
}

unsigned long HalGPIO::getPowerButtonHeldTime() const {
  if (!buttonDown[BTN_POWER]) return 0;
  // Kindle Keyboard 3 has a dedicated physical Power slider for hardware sleep
  // (handled via powerd goingToScreenSaver -> SIGUSR1). Cap BTN_POWER (Menu/Aa)
  // held duration below PowerButtonInput::LONG_PRESS_MS (400ms) so holding Menu
  // does not sleep by default, while preserving configurable short-press actions
  // (including explicit Short Power Button = Sleep, which uses a 10ms threshold).
  const unsigned long held = millis() - buttonPressTime[BTN_POWER];
  return held > 350 ? 350 : held;
}

bool HalGPIO::rawInputActive() {
  for (int i = 0; i < kNumButtons; ++i) {
    if (buttonDown[i]) return true;
  }
  return homeKeyDown;
}

bool HalGPIO::wasHomeKeyPressed() const { return homeKeyPressedThisFrame; }
bool HalGPIO::wasHomeKeyTapped() const { return homeKeyTappedThisFrame; }
bool HalGPIO::wasHomeKeyLongPressed() const { return homeKeyLongPressedThisFrame; }

bool HalGPIO::consumeSimulatorSleepRequest() {
  const bool req = sleepRequested;
  sleepRequested = false;
  return req;
}

void HalGPIO::startDeepSleep() {
  // Flush any debounced reading progress before hardware suspend.
  kindle3::progress::flushPending();
  // Ensure any in-flight async e-ink sleep-screen waveform finishes before suspend.
  display.waitRefreshComplete();
  // Exit with code 42 so launch.sh puts the Kindle Keyboard 3 into real
  // hardware suspend-to-RAM via powerd (preserving CrossPoint's sleep screen)
  // and relaunches CrossPoint instantly on wake.
  std::fprintf(stderr, "[K3-POWER] entering real hardware sleep (exit 42)\n");
  std::fflush(stderr);
  sync();
  quitRequested.store(true);
  _exit(42);
}

bool HalGPIO::isUsbConnected() const { return lastUsbState; }
bool HalGPIO::wasUsbStateChanged() const { return usbChanged; }

HalGPIO gpio;
