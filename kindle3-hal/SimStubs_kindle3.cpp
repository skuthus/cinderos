// Desktop simulator stubs for Kindle 3 device-only hooks.
//
// These functions are defined in HalGPIO_kindle3.cpp / HalDisplay_kindle3.cpp,
// which talk to the real einkfb and input devices and are not compiled into
// `make sim`. Shared CinderOS code still references them, so the simulator
// gets harmless no-op versions here.
#include <cstdint>

namespace kindle3::progress {
void flushPending() {}
}  // namespace kindle3::progress

namespace kindle3::input {
// The Shortcuts card is opened by a physical key chord on the device; the
// simulator never raises that request.
bool consumeShortcutsRequest() { return false; }
}  // namespace kindle3::input

namespace kindle3::display {
// Only used by the USB drive-mode screen and the page cache on real hardware,
// neither of which runs in the simulator.
void packPlanesToFb4(const uint8_t*, const uint8_t*, const uint8_t*, bool, bool, uint8_t*) {}
}  // namespace kindle3::display
