#pragma once

#include <HalStorage.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

#include "CrossPointState.h"
#include "RecentBooksStore.h"

namespace kindle3::finished_books {

inline constexpr const char* kFinishedBooksFile = "/.crosspoint/finished_books.txt";

struct State {
  std::mutex mtx;
  bool loaded = false;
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
  if (!Storage.readFileToString("FIN", kFinishedBooksFile, 256 * 1024, content)) {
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
  if (!Storage.openFileForWrite("FIN", kFinishedBooksFile, f)) return;
  for (const auto& p : s.ordered) {
    if (p.empty()) continue;
    f.write(p.data(), p.size());
    f.write(static_cast<uint8_t>('\n'));
  }
  f.close();
}

inline uint32_t generation() { return state().gen.load(std::memory_order_acquire); }

inline bool isFinished(const std::string& path) {
  const std::string norm = normalizePath(path);
  if (norm.empty()) return false;
  auto& s = state();
  std::lock_guard<std::mutex> lock(s.mtx);
  ensureLoadedLocked(s);
  return s.lookup.find(norm) != s.lookup.end();
}

inline size_t finishedCount() {
  auto& s = state();
  std::lock_guard<std::mutex> lock(s.mtx);
  ensureLoadedLocked(s);
  return s.ordered.size();
}

inline std::vector<std::string> listFinished() {
  auto& s = state();
  std::lock_guard<std::mutex> lock(s.mtx);
  ensureLoadedLocked(s);
  return s.ordered;
}

// Marks a book as Finished:
//   1. Persists it to /.crosspoint/finished_books.txt (displays " · Finished" in Library).
//   2. Removes it from RecentBooksStore (moves it cleanly out of Home Hero / In Progress).
//   3. Clears APP_STATE.openEpubPath if it pointed to this book.
//   4. Preserves all bookmarks, highlights, and notes untouched.
inline bool markFinished(const std::string& path) {
  const std::string norm = normalizePath(path);
  if (norm.empty()) return false;

  bool changed = false;
  {
    auto& s = state();
    std::lock_guard<std::mutex> lock(s.mtx);
    ensureLoadedLocked(s);
    if (s.lookup.insert(norm).second) {
      s.ordered.push_back(norm);
      saveLocked(s);
      changed = true;
    }
    s.gen.fetch_add(1, std::memory_order_acq_rel);
  }

  if (RECENT_BOOKS.removeByPath(norm)) {
    changed = true;
  }
  if (path != norm && RECENT_BOOKS.removeByPath(path)) {
    changed = true;
  }

  if (APP_STATE.openEpubPath == norm || APP_STATE.openEpubPath == path) {
    APP_STATE.openEpubPath.clear();
    APP_STATE.saveToFile();
    changed = true;
  }

  return changed;
}

inline bool unmarkFinished(const std::string& path) {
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

}  // namespace kindle3::finished_books
