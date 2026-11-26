#pragma once

#include <HalStorage.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

namespace kindle_voyage::text_tone {

inline constexpr const char* kWeightConfigPath = "/.crosspoint/text_weight.txt";
inline constexpr const char* kContrastConfigPath = "/.crosspoint/text_contrast.txt";

inline constexpr uint8_t kWeightCount = 6;  // 0 (Default) .. +5 (Extra Heavy)
inline constexpr uint8_t kDefaultWeight = 0;

inline constexpr uint8_t kContrastCount = 5;  // Light, Normal, Dark, Extra Dark, Max
inline constexpr uint8_t kDefaultContrast = 1;

inline std::mutex& registryMutex() {
  static std::mutex m;
  return m;
}

inline std::unordered_set<const void*>& uiFontRegistry() {
  static std::unordered_set<const void*> s;
  return s;
}

inline void registerUiFont(const void* ptr) {
  if (!ptr) return;
  std::lock_guard<std::mutex> lock(registryMutex());
  uiFontRegistry().insert(ptr);
}

inline void unregisterUiFont(const void* ptr) {
  if (!ptr) return;
  std::lock_guard<std::mutex> lock(registryMutex());
  uiFontRegistry().erase(ptr);
}

inline bool isUiFont(const void* ptr) {
  if (!ptr) return false;
  std::lock_guard<std::mutex> lock(registryMutex());
  return uiFontRegistry().find(ptr) != uiFontRegistry().end();
}

inline uint8_t& weightRef() {
  static uint8_t v = kDefaultWeight;
  return v;
}
inline bool& weightLoadedRef() {
  static bool loaded = false;
  return loaded;
}

inline uint8_t getWeight() {
  if (!weightLoadedRef()) {
    weightLoadedRef() = true;
    weightRef() = kDefaultWeight;
    HalFile f;
    if (Storage.openFileForRead("VTON", kWeightConfigPath, f)) {
      char buf[16] = {};
      const int n = f.read(reinterpret_cast<uint8_t*>(buf), sizeof(buf) - 1);
      f.close();
      if (n > 0) {
        const int parsed = std::atoi(buf);
        if (parsed >= 0 && parsed < kWeightCount) {
          weightRef() = static_cast<uint8_t>(parsed);
        }
      }
    }
  }
  return weightRef();
}

inline void setWeight(uint8_t level) {
  if (level >= kWeightCount) level = kDefaultWeight;
  weightRef() = level;
  weightLoadedRef() = true;
  HalFile f;
  if (Storage.openFileForWrite("VTON", kWeightConfigPath, f)) {
    char buf[16];
    const int n = std::snprintf(buf, sizeof(buf), "%u\n", static_cast<unsigned>(level));
    if (n > 0) f.write(reinterpret_cast<const uint8_t*>(buf), static_cast<size_t>(n));
    f.close();
  }
}

inline const char* weightLabel(uint8_t level) {
  switch (level) {
    case 0:
      return "0 (Default)";
    case 1:
      return "+1 (Light)";
    case 2:
      return "+2 (Medium)";
    case 3:
      return "+3 (Bold)";
    case 4:
      return "+4 (Heavy)";
    case 5:
      return "+5 (Extra Heavy)";
    default:
      return "0 (Default)";
  }
}

inline std::vector<std::string> weightOptionLabels() {
  std::vector<std::string> out;
  out.reserve(kWeightCount);
  for (uint8_t i = 0; i < kWeightCount; ++i) out.push_back(weightLabel(i));
  return out;
}

// Compute FreeType outline emboldening strength (26.6 fixed-point pixels) scaled cleanly
// to the active glyph pixel size. Returns 0 for UI chrome fonts so menus stay crisp.
inline int32_t embolden26_6ForFont(const void* ttfFontPtr, uint16_t sizePx) {
  if (isUiFont(ttfFontPtr)) return 0;
  const uint8_t w = getWeight();
  if (w == 0 || sizePx == 0) return 0;
  const int32_t px26_6 = static_cast<int32_t>(sizePx) * 64;
  switch (w) {
    case 1:
      return std::max<int32_t>(12, px26_6 / 140);
    case 2:
      return std::max<int32_t>(22, px26_6 / 85);
    case 3:
      return std::max<int32_t>(34, px26_6 / 56);
    case 4:
      return std::max<int32_t>(48, px26_6 / 40);
    case 5:
    default:
      return std::max<int32_t>(64, px26_6 / 30);
  }
}

inline uint8_t& contrastRef() {
  static uint8_t v = kDefaultContrast;
  return v;
}
inline bool& contrastLoadedRef() {
  static bool loaded = false;
  return loaded;
}

inline uint8_t getContrast() {
  if (!contrastLoadedRef()) {
    contrastLoadedRef() = true;
    contrastRef() = kDefaultContrast;
    HalFile f;
    if (Storage.openFileForRead("VTON", kContrastConfigPath, f)) {
      char buf[16] = {};
      const int n = f.read(reinterpret_cast<uint8_t*>(buf), sizeof(buf) - 1);
      f.close();
      if (n > 0) {
        const int parsed = std::atoi(buf);
        if (parsed >= 0 && parsed < kContrastCount) {
          contrastRef() = static_cast<uint8_t>(parsed);
        }
      }
    }
  }
  return contrastRef();
}

inline void setContrast(uint8_t level) {
  if (level >= kContrastCount) level = kDefaultContrast;
  contrastRef() = level;
  contrastLoadedRef() = true;
  HalFile f;
  if (Storage.openFileForWrite("VTON", kContrastConfigPath, f)) {
    char buf[16];
    const int n = std::snprintf(buf, sizeof(buf), "%u\n", static_cast<unsigned>(level));
    if (n > 0) f.write(reinterpret_cast<const uint8_t*>(buf), static_cast<size_t>(n));
    f.close();
  }
}

inline const char* contrastLabel(uint8_t level) {
  switch (level) {
    case 0:
      return "Light";
    case 1:
      return "Normal (Default)";
    case 2:
      return "Dark";
    case 3:
      return "Extra Dark";
    case 4:
      return "Max";
    default:
      return "Normal (Default)";
  }
}

inline std::vector<std::string> contrastOptionLabels() {
  std::vector<std::string> out;
  out.reserve(kContrastCount);
  for (uint8_t i = 0; i < kContrastCount; ++i) out.push_back(contrastLabel(i));
  return out;
}

// Carta 300-PPI anti-aliased text tone curve (dark & light mid-gray levels, 0=black..255=white).
inline void textGrayLevels(uint8_t& darkOut, uint8_t& lightOut) {
  switch (getContrast()) {
    case 0:  // Light
      darkOut = 96;
      lightOut = 192;
      break;
    case 1:  // Normal (Default)
      darkOut = 68;
      lightOut = 168;
      break;
    case 2:  // Dark
      darkOut = 38;
      lightOut = 132;
      break;
    case 3:  // Extra Dark
      darkOut = 16;
      lightOut = 96;
      break;
    case 4:  // Max
    default:
      darkOut = 0;
      lightOut = 56;
      break;
  }
}

}  // namespace kindle_voyage::text_tone

class GfxRenderer;
namespace kindle_voyage::fonts {
void reloadReaderFontsForWeight(GfxRenderer& renderer);
}
