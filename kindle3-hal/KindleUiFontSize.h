#pragma once

#include <HalStorage.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace kindle3::uifont {

inline constexpr const char* kConfigPath = "/.crosspoint/ui_font_size.txt";
inline constexpr uint8_t kDefaultPointSize = 11;
inline constexpr uint8_t kSelectableSizes[] = {8, 9, 10, 11, 12, 13, 14, 16};
inline constexpr size_t kSelectableCount = sizeof(kSelectableSizes) / sizeof(kSelectableSizes[0]);

inline uint8_t& currentSizeRef() {
  static uint8_t size = kDefaultPointSize;
  return size;
}

inline bool& loadedRef() {
  static bool loaded = false;
  return loaded;
}

inline uint8_t clampToSelectable(int pt) {
  uint8_t best = kDefaultPointSize;
  int bestDelta = 999;
  for (uint8_t s : kSelectableSizes) {
    const int d = std::abs(static_cast<int>(s) - pt);
    if (d < bestDelta) {
      bestDelta = d;
      best = s;
    }
  }
  return best;
}

inline uint8_t load() {
  if (!loadedRef()) {
    loadedRef() = true;
    currentSizeRef() = kDefaultPointSize;
    HalFile f;
    if (Storage.openFileForRead("UIFS", kConfigPath, f)) {
      char buf[16] = {};
      const int n = f.read(reinterpret_cast<uint8_t*>(buf), sizeof(buf) - 1);
      f.close();
      if (n > 0) {
        const int parsed = std::atoi(buf);
        if (parsed >= 6 && parsed <= 24) {
          currentSizeRef() = clampToSelectable(parsed);
        }
      }
    }
  }
  return currentSizeRef();
}

inline uint8_t getSize() { return load(); }

inline size_t getSizeIndex() {
  const uint8_t cur = getSize();
  for (size_t i = 0; i < kSelectableCount; ++i) {
    if (kSelectableSizes[i] == cur) return i;
  }
  return 3;  // 11 pt
}

inline void setSize(uint8_t pt) {
  const uint8_t clamped = clampToSelectable(pt);
  currentSizeRef() = clamped;
  loadedRef() = true;

  HalFile f;
  if (Storage.openFileForWrite("UIFS", kConfigPath, f)) {
    char buf[16];
    const int n = std::snprintf(buf, sizeof(buf), "%u\n", static_cast<unsigned>(clamped));
    if (n > 0) f.write(reinterpret_cast<const uint8_t*>(buf), static_cast<size_t>(n));
    f.close();
  }
}

// Compute the target point size for each of CrossPoint's 3 UI font slots:
//   slot 0 = SMALL_FONT_ID (default 8pt)
//   slot 1 = UI_10_FONT_ID (default 10pt)
//   slot 2 = UI_12_FONT_ID (default 12pt)
inline uint8_t slotPointSize(size_t slot) {
  const int base = static_cast<int>(getSize());
  switch (slot) {
    case 0:
      return static_cast<uint8_t>(std::clamp(base - 4, 6, 12));
    case 1:
      return static_cast<uint8_t>(std::clamp(base - 2, 6, 14));
    case 2:
    default:
      return static_cast<uint8_t>(std::clamp(base, 8, 16));
  }
}

inline std::vector<std::string> sizeOptionLabels() {
  std::vector<std::string> out;
  out.reserve(kSelectableCount);
  for (uint8_t s : kSelectableSizes) {
    if (s == kDefaultPointSize) {
      out.push_back(std::to_string(s) + " pt (Default)");
    } else {
      out.push_back(std::to_string(s) + " pt");
    }
  }
  return out;
}

}  // namespace kindle3::uifont

namespace kindle3::keyboard_ui {

inline constexpr const char* kConfigPath = "/.crosspoint/onscreen_keyboard.txt";

inline bool& enabledRef() {
  static bool enabled = false;  // Default Off on Kindle Keyboard 3 (physical QWERTY)
  return enabled;
}

inline bool& loadedRef() {
  static bool loaded = false;
  return loaded;
}

inline bool isOnScreenKeyboardEnabled() {
  if (!loadedRef()) {
    loadedRef() = true;
    enabledRef() = false;
    HalFile f;
    if (Storage.openFileForRead("OSKB", kConfigPath, f)) {
      char buf[8] = {};
      const int n = f.read(reinterpret_cast<uint8_t*>(buf), sizeof(buf) - 1);
      f.close();
      if (n > 0) {
        enabledRef() = (buf[0] == '1');
      }
    }
  }
  return enabledRef();
}

inline void setOnScreenKeyboardEnabled(bool enabled) {
  enabledRef() = enabled;
  loadedRef() = true;

  HalFile f;
  if (Storage.openFileForWrite("OSKB", kConfigPath, f)) {
    const uint8_t v[2] = {static_cast<uint8_t>(enabled ? '1' : '0'), '\n'};
    f.write(v, sizeof(v));
    f.close();
  }
}

}  // namespace kindle3::keyboard_ui

namespace kindle3::volume_keys {

inline constexpr const char* kConfigPath = "/.crosspoint/volume_page_turn.txt";

inline bool& enabledRef() {
  static bool enabled = false;  // Default Off on Kindle Keyboard 3 / Kindle DX
  return enabled;
}

inline bool& loadedRef() {
  static bool loaded = false;
  return loaded;
}

inline bool isPageTurnEnabled() {
  if (!loadedRef()) {
    loadedRef() = true;
    enabledRef() = false;
    HalFile f;
    if (Storage.openFileForRead("VOLK", kConfigPath, f)) {
      char buf[8] = {};
      const int n = f.read(reinterpret_cast<uint8_t*>(buf), sizeof(buf) - 1);
      f.close();
      if (n > 0) {
        enabledRef() = (buf[0] == '1');
      }
    }
  }
  return enabledRef();
}

inline void setPageTurnEnabled(bool enabled) {
  enabledRef() = enabled;
  loadedRef() = true;

  HalFile f;
  if (Storage.openFileForWrite("VOLK", kConfigPath, f)) {
    const uint8_t v[2] = {static_cast<uint8_t>(enabled ? '1' : '0'), '\n'};
    f.write(v, sizeof(v));
    f.close();
  }
}

}  // namespace kindle3::volume_keys
