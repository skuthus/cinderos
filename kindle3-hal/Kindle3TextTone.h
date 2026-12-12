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

namespace kindle3::text_tone {

inline constexpr const char* kWeightConfigPath = "/.crosspoint/text_weight.txt";
inline constexpr const char* kContrastConfigPath = "/.crosspoint/text_contrast.txt";

inline constexpr uint8_t kWeightCount = 6;  // 0 (Default) .. +5 (Extra Heavy)
inline constexpr uint8_t kDefaultWeight = 0;

inline constexpr uint8_t kContrastCount = 5;  // Light, Normal, Dark, Extra Dark, Max
inline constexpr uint8_t kDefaultContrast = 4;  // Max: crispest black ink on classic Pearl E-Ink panels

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
    if (Storage.openFileForRead("K3TN", kWeightConfigPath, f)) {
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
  if (Storage.openFileForWrite("K3TN", kWeightConfigPath, f)) {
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

// FreeType outline emboldening strength (26.6 fixed-point pixels) for a Font Weight level,
// tuned for 167 PPI Pearl.
inline int32_t weightStrength26_6(uint8_t w, int32_t px26_6) {
  switch (w) {
    case 0:
      return 0;
    case 1:
      return std::max<int32_t>(14, px26_6 / 128);
    case 2:
      return std::max<int32_t>(24, px26_6 / 78);
    case 3:
      return std::max<int32_t>(36, px26_6 / 52);
    case 4:
      return std::max<int32_t>(50, px26_6 / 38);
    case 5:
    default:
      return std::max<int32_t>(64, px26_6 / 28);
  }
}

// Emboldening for one font face. UI chrome fonts ignore the Font Weight setting so menus stay crisp.
inline int32_t embolden26_6ForFont(const void* ttfFontPtr, uint16_t sizePx) {
  if (sizePx == 0) return 0;
  const int32_t px26_6 = static_cast<int32_t>(sizePx) * 64;
#if defined(KINDLE_PW5_NATIVE)
  // Paperwhite 5 (300 PPI Carta 1200, 270 DPI raster): light baseline emboldening so fine stems
  // hold crisp print weight without over-darkening high-DPI glyphs.
  const int32_t base = weightStrength26_6(1, px26_6);
#elif defined(KINDLE_PW1_NATIVE)
  // Paperwhite (212 PPI): fonts are rasterized at 190 DPI to keep K3 physical sizes, but the
  // auto-hinter still snaps stems to ~2 whole pixels, which is physically ~20% thinner than the
  // same 2 px on the 167-PPI K3. Every font (UI included) gets the "+2 (Medium)" strength on top,
  // so the PW1's Default weight measures the same stroke width as the K3's Default.
  const int32_t base = weightStrength26_6(2, px26_6);
#else
  const int32_t base = 0;
#endif
  if (isUiFont(ttfFontPtr)) return base;
  return base + weightStrength26_6(getWeight(), px26_6);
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
    if (Storage.openFileForRead("K3TN", kContrastConfigPath, f)) {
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
  if (Storage.openFileForWrite("K3TN", kContrastConfigPath, f)) {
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
      return "Normal";
    case 2:
      return "Dark";
    case 3:
      return "Extra Dark";
    case 4:
      return "Max (Default)";
    default:
      return "Max (Default)";
  }
}

inline std::vector<std::string> contrastOptionLabels() {
  std::vector<std::string> out;
  out.reserve(kContrastCount);
  for (uint8_t i = 0; i < kContrastCount; ++i) out.push_back(contrastLabel(i));
  return out;
}

// 4-bit Pearl anti-aliased text tone curve (0=black .. 15=white before einkfb inversion).
inline void textNibbleLevels(uint8_t& darkOut, uint8_t& lightOut) {
  switch (getContrast()) {
    case 0:  // Light
      darkOut = 6;
      lightOut = 12;
      break;
    case 1:  // Normal (Default)
      darkOut = 4;
      lightOut = 10;
      break;
    case 2:  // Dark
      darkOut = 2;
      lightOut = 8;
      break;
    case 3:  // Extra Dark
      darkOut = 1;
      lightOut = 6;
      break;
    case 4:  // Max
    default:
      darkOut = 0;
      lightOut = 3;
      break;
  }
}

// 8-bit equivalent for PGM capture / 8bpp fallback.
inline void textGrayLevels(uint8_t& darkOut, uint8_t& lightOut) {
  uint8_t dn = 4, ln = 10;
  textNibbleLevels(dn, ln);
  darkOut = static_cast<uint8_t>(dn * 17u);
  lightOut = static_cast<uint8_t>(ln * 17u);
}

}  // namespace kindle3::text_tone

class GfxRenderer;
namespace kindle3::fonts {
void reloadReaderFontsForWeight(GfxRenderer& renderer);
}
