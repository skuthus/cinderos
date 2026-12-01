#pragma once

#include <cstdint>
#include <mutex>
#include <string>

namespace kindle3::reader_jump {

struct PendingJump {
  std::string bookPath;
  int spineIndex = -1;
  int page = 0;
  int totalPages = 0;
  bool hasVisibleTextOffset = false;
  uint32_t visibleTextOffset = 0;
};

namespace detail {
inline std::mutex& mtx() {
  static std::mutex m;
  return m;
}
inline PendingJump& slot() {
  static PendingJump p;
  return p;
}
inline bool& active() {
  static bool a = false;
  return a;
}
}  // namespace detail

inline void setPending(PendingJump jump) {
  std::lock_guard<std::mutex> lock(detail::mtx());
  detail::slot() = std::move(jump);
  detail::active() = !detail::slot().bookPath.empty();
}

inline void clear() {
  std::lock_guard<std::mutex> lock(detail::mtx());
  detail::active() = false;
  detail::slot() = {};
}

inline bool consumePending(const std::string& bookPath, PendingJump& out) {
  std::lock_guard<std::mutex> lock(detail::mtx());
  if (!detail::active()) return false;
  if (detail::slot().bookPath != bookPath) return false;
  out = std::move(detail::slot());
  detail::slot() = {};
  detail::active() = false;
  return true;
}

}  // namespace kindle3::reader_jump
