#pragma once

#include <HalStorage.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

namespace kindle3::hidden_books {

inline constexpr const char* kHiddenBooksFile = "/.crosspoint/hidden_books.txt";

struct State {
  std::mutex mtx;
  bool loaded = false;
  bool revealActive = false;
  std::vector<std::string> ordered;
  std::unordered_set<std::string> lookup;
  std::atomic<uint32_t> gen{1};
};

inline State& state() {
  static State s;
  return s;
}

inline std::string normalizePath(const std::string& raw) {
  std::string p = raw;
  while (!p.empty() && (p.back() == '\r' || p.back() == '\n' || p.back() == ' ' || p.back() == '\t')) {
    p.pop_back();
  }
  size_t start = 0;
  while (start < p.size() && (p[start] == ' ' || p[start] == '\t')) ++start;
  if (start > 0) p.erase(0, start);
  if (p.empty()) return {};
  if (p.front() != '/') p.insert(p.begin(), '/');
  while (p.size() > 1 && p.back() == '/') p.pop_back();
  return p;
}

inline void ensureLoadedLocked(State& s) {
  if (s.loaded) return;
  s.loaded = true;
  s.ordered.clear();
  s.lookup.clear();

  std::string content;
  if (!Storage.readFileToString("HID", kHiddenBooksFile, 256 * 1024, content)) {
    return;
  }

  size_t pos = 0;
  while (pos < content.size()) {
    size_t nl = content.find('\n', pos);
    std::string line = (nl == std::string::npos) ? content.substr(pos) : content.substr(pos, nl - pos);
    std::string norm = normalizePath(line);
    if (!norm.empty() && s.lookup.insert(norm).second) {
      s.ordered.push_back(std::move(norm));
    }
    if (nl == std::string::npos) break;
    pos = nl + 1;
  }
}

inline void saveLocked(const State& s) {
  Storage.mkdir("/.crosspoint");
  HalFile f;
  if (!Storage.openFileForWrite("HID", kHiddenBooksFile, f)) return;
  for (const auto& p : s.ordered) {
    if (p.empty()) continue;
    f.write(p.data(), p.size());
    f.write(static_cast<uint8_t>('\n'));
  }
  f.close();
}

inline uint32_t generation() { return state().gen.load(std::memory_order_acquire); }

inline bool isRevealActive() {
  auto& s = state();
  std::lock_guard<std::mutex> lock(s.mtx);
  return s.revealActive;
}

inline bool setRevealActive(const bool reveal) {
  auto& s = state();
  std::lock_guard<std::mutex> lock(s.mtx);
  if (s.revealActive != reveal) {
    s.revealActive = reveal;
    s.gen.fetch_add(1, std::memory_order_acq_rel);
  }
  return s.revealActive;
}

inline bool toggleReveal() {
  auto& s = state();
  std::lock_guard<std::mutex> lock(s.mtx);
  s.revealActive = !s.revealActive;
  s.gen.fetch_add(1, std::memory_order_acq_rel);
  return s.revealActive;
}

inline bool isHidden(const std::string& path) {
  const std::string norm = normalizePath(path);
  if (norm.empty()) return false;
  auto& s = state();
  std::lock_guard<std::mutex> lock(s.mtx);
  ensureLoadedLocked(s);
  return s.lookup.find(norm) != s.lookup.end();
}

inline bool isVisible(const std::string& path) {
  const std::string norm = normalizePath(path);
  if (norm.empty()) return true;
  auto& s = state();
  std::lock_guard<std::mutex> lock(s.mtx);
  ensureLoadedLocked(s);
  if (s.revealActive) return true;
  return s.lookup.find(norm) == s.lookup.end();
}

inline bool isFilteringActive() {
  auto& s = state();
  std::lock_guard<std::mutex> lock(s.mtx);
  ensureLoadedLocked(s);
  return !s.revealActive && !s.ordered.empty();
}

inline size_t hiddenCount() {
  auto& s = state();
  std::lock_guard<std::mutex> lock(s.mtx);
  ensureLoadedLocked(s);
  return s.ordered.size();
}

inline std::vector<std::string> listHidden() {
  auto& s = state();
  std::lock_guard<std::mutex> lock(s.mtx);
  ensureLoadedLocked(s);
  return s.ordered;
}

inline bool hide(const std::string& path) {
  const std::string norm = normalizePath(path);
  if (norm.empty()) return false;
  auto& s = state();
  std::lock_guard<std::mutex> lock(s.mtx);
  ensureLoadedLocked(s);
  if (!s.lookup.insert(norm).second) return false;
  s.ordered.push_back(norm);
  saveLocked(s);
  s.gen.fetch_add(1, std::memory_order_acq_rel);
  return true;
}

inline bool unhide(const std::string& path) {
  const std::string norm = normalizePath(path);
  if (norm.empty()) return false;
  auto& s = state();
  std::lock_guard<std::mutex> lock(s.mtx);
  ensureLoadedLocked(s);
  if (s.lookup.erase(norm) == 0) return false;
  s.ordered.erase(std::remove(s.ordered.begin(), s.ordered.end(), norm), s.ordered.end());
  saveLocked(s);
  s.gen.fetch_add(1, std::memory_order_acq_rel);
  return true;
}

inline size_t unhideAll() {
  auto& s = state();
  std::lock_guard<std::mutex> lock(s.mtx);
  ensureLoadedLocked(s);
  const size_t n = s.ordered.size();
  if (n == 0) return 0;
  s.ordered.clear();
  s.lookup.clear();
  saveLocked(s);
  s.gen.fetch_add(1, std::memory_order_acq_rel);
  return n;
}

inline std::string displayTitleForPath(const std::string& path) {
  const size_t slash = path.find_last_of('/');
  std::string name = (slash == std::string::npos) ? path : path.substr(slash + 1);
  const size_t dot = name.find_last_of('.');
  if (dot != std::string::npos && dot > 0) {
    name.erase(dot);
  }
  return name.empty() ? path : name;
}

}  // namespace kindle3::hidden_books
