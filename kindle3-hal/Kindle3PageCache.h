#pragma once

#include <HalDisplay.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>

namespace kindle3::display {
void packPlanesToFb4(const uint8_t* bwBuf, const uint8_t* lsbBuf, const uint8_t* msbBuf, bool isGrayscale,
                     bool invert, uint8_t* dstFb4);
bool presentCachedFrame(const uint8_t* srcFb4, const uint8_t* srcBwFb, bool isGrayscale,
                        HalDisplay::RefreshMode mode);
bool snapshotCurrentFb4(uint8_t* dstFb4, uint8_t* dstBwFb);
}  // namespace kindle3::display

namespace kindle3::page_cache {

inline constexpr size_t kFb4Bytes =
    static_cast<size_t>(HalDisplay::DISPLAY_HEIGHT / 2) * static_cast<size_t>(HalDisplay::DISPLAY_WIDTH);  // 240,000 B
// 4-slot bidirectional LRU cache (~1.2 MB of 256 MB RAM): holds N-1, N, N+1, and N+2
// simultaneously so both backward turns and rapid double-taps forward are ~0.5 ms hits.
inline constexpr size_t kNumSlots = 4;

struct Key {
  uint64_t bookHash = 0;
  int spineIndex = -1;
  int pageNumber = -1;
  int pageCount = 0;
  int fontId = 0;
  int marginTop = 0;
  int marginRight = 0;
  int marginBottom = 0;
  int marginLeft = 0;
  uint8_t orientation = 0;
  uint8_t textAntiAliasing = 0;
  uint8_t imageRendering = 0;
  uint8_t inverted = 0;
  uint8_t contrast = 0;
  uint8_t weight = 0;
  uint8_t bookmarked = 0;
  uint8_t batteryBucket = 0;
  uint32_t statusMinute = 0;
  uint32_t generation = 0;

  bool operator==(const Key& o) const {
    return bookHash == o.bookHash && spineIndex == o.spineIndex && pageNumber == o.pageNumber &&
           pageCount == o.pageCount && fontId == o.fontId && marginTop == o.marginTop &&
           marginRight == o.marginRight && marginBottom == o.marginBottom && marginLeft == o.marginLeft &&
           orientation == o.orientation && textAntiAliasing == o.textAntiAliasing &&
           imageRendering == o.imageRendering && inverted == o.inverted && contrast == o.contrast &&
           weight == o.weight && bookmarked == o.bookmarked && batteryBucket == o.batteryBucket &&
           statusMinute == o.statusMinute && generation == o.generation;
  }
};

struct Margins {
  int top = 0;
  int right = 0;
  int bottom = 0;
  int left = 0;
  bool valid = false;
};

struct Slot {
  bool valid = false;
  bool isGrayscale = false;
  uint64_t lruTick = 0;
  Key key{};
  std::array<uint8_t, kFb4Bytes> fb4{};
  std::array<uint8_t, HalDisplay::BUFFER_SIZE> bwFb{};
};

struct CacheData {
  std::mutex mtx;
  uint64_t tick = 0;
  Margins lastMargins{};
  std::array<Slot, kNumSlots> slots{};
  std::array<uint8_t, HalDisplay::BUFFER_SIZE> savedBw{};
  std::array<uint8_t, HalDisplay::BUFFER_SIZE> scratchLsb{};
  std::array<uint8_t, HalDisplay::BUFFER_SIZE> scratchMsb{};
  std::atomic<uint32_t> generation{1};
};

inline CacheData& state() {
  static CacheData s;
  return s;
}

inline uint64_t hashString(const std::string& s) {
  uint64_t h = 14695981039346656037ULL;
  for (unsigned char c : s) {
    h ^= c;
    h *= 1099511628211ULL;
  }
  return h;
}

inline uint32_t currentGeneration() { return state().generation.load(std::memory_order_acquire); }

inline void invalidate() {
  auto& st = state();
  st.generation.fetch_add(1, std::memory_order_acq_rel);
  std::lock_guard<std::mutex> lock(st.mtx);
  for (auto& slot : st.slots) {
    slot.valid = false;
  }
}

inline void recordMargins(int top, int right, int bottom, int left) {
  auto& st = state();
  std::lock_guard<std::mutex> lock(st.mtx);
  st.lastMargins = {top, right, bottom, left, true};
}

inline Margins getLastMargins() {
  auto& st = state();
  std::lock_guard<std::mutex> lock(st.mtx);
  return st.lastMargins;
}

inline bool hasKey(const Key& k) {
  auto& st = state();
  std::lock_guard<std::mutex> lock(st.mtx);
  for (const auto& slot : st.slots) {
    if (slot.valid && slot.key == k) return true;
  }
  return false;
}

// Pick either an existing matching slot, an empty slot, or the least-recently-used slot.
// Caller must hold st.mtx.
inline Slot& pickSlotLocked(CacheData& st, const Key& k) {
  for (auto& slot : st.slots) {
    if (slot.valid && slot.key == k) return slot;
  }
  for (auto& slot : st.slots) {
    if (!slot.valid) return slot;
  }
  size_t oldest = 0;
  for (size_t i = 1; i < kNumSlots; ++i) {
    if (st.slots[i].lruTick < st.slots[oldest].lruTick) oldest = i;
  }
  return st.slots[oldest];
}

// Cache the just-rendered current page directly from /dev/fb0 so flipping backward (Prev Page)
// is also an instant ~0.5 ms hit.
inline void storeCurrentFromDisplay(const Key& k, bool isGrayscale) {
  auto& st = state();
  std::lock_guard<std::mutex> lock(st.mtx);
  Slot& slot = pickSlotLocked(st, k);
  if (kindle3::display::snapshotCurrentFb4(slot.fb4.data(), slot.bwFb.data())) {
    slot.key = k;
    slot.isGrayscale = isGrayscale;
    slot.lruTick = ++st.tick;
    slot.valid = true;
  }
}

inline bool tryPresent(const Key& k, HalDisplay::RefreshMode mode) {
  auto& st = state();
  std::lock_guard<std::mutex> lock(st.mtx);
  for (auto& slot : st.slots) {
    if (slot.valid && slot.key == k) {
      const bool ok = kindle3::display::presentCachedFrame(slot.fb4.data(), slot.bwFb.data(), slot.isGrayscale, mode);
      if (ok) {
        slot.lruTick = ++st.tick;  // Keep in LRU ring so flipping back (N-1) hits cache too!
      }
      return ok;
    }
  }
  return false;
}

}  // namespace kindle3::page_cache
