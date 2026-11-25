#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>

namespace kindle3::keyboard {

enum class KeyEventType : uint8_t {
  Char,
  Backspace,
  ClearAll,
  Enter,
  ToggleSymbols,
  CursorLeft,
  CursorRight,
};

struct KeyEvent {
  KeyEventType type = KeyEventType::Char;
  char ch = '\0';
};

namespace detail {
inline std::atomic<bool> textInputActive{false};
inline std::mutex queueMutex;
inline constexpr size_t kQueueCap = 64;
inline KeyEvent queueBuf[kQueueCap];
inline size_t queueHead = 0;
inline size_t queueTail = 0;
}  // namespace detail

inline void clear() {
  std::lock_guard<std::mutex> lock(detail::queueMutex);
  detail::queueHead = 0;
  detail::queueTail = 0;
}

inline void setTextInputActive(bool active) {
  detail::textInputActive.store(active, std::memory_order_release);
  clear();
}

inline bool isTextInputActive() {
  return detail::textInputActive.load(std::memory_order_acquire);
}

inline void pushKey(KeyEvent ev) {
  std::lock_guard<std::mutex> lock(detail::queueMutex);
  const size_t nextTail = (detail::queueTail + 1) % detail::kQueueCap;
  if (nextTail == detail::queueHead) {
    // Drop oldest if buffer overflows.
    detail::queueHead = (detail::queueHead + 1) % detail::kQueueCap;
  }
  detail::queueBuf[detail::queueTail] = ev;
  detail::queueTail = nextTail;
}

inline bool popKey(KeyEvent &out) {
  std::lock_guard<std::mutex> lock(detail::queueMutex);
  if (detail::queueHead == detail::queueTail) return false;
  out = detail::queueBuf[detail::queueHead];
  detail::queueHead = (detail::queueHead + 1) % detail::kQueueCap;
  return true;
}

}  // namespace kindle3::keyboard
