#pragma once

#include <ArduinoJson.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <map>
#include <mutex>
#include <string>

namespace kindle3::reading_stats {

enum class Period : uint8_t {
  Days7 = 0,
  Days30 = 1,
  Year1 = 2,
  AllTime = 3,
};

inline const char* periodLabel(Period p) {
  switch (p) {
    case Period::Days7:
      return "PAST  7  DAYS";
    case Period::Days30:
      return "PAST  30  DAYS";
    case Period::Year1:
      return "PAST  1  YEAR";
    case Period::AllTime:
    default:
      return "ALL  TIME";
  }
}

struct DayBucket {
  uint32_t pages = 0;
  uint32_t seconds = 0;
};

struct Summary {
  uint32_t periodPages = 0;
  uint32_t periodSeconds = 0;
  uint32_t totalPages = 0;
  uint32_t totalSeconds = 0;
  uint32_t streakDays = 0;
  uint32_t notesCount = 0;  // highlights (clippings) + bookmarks + notes
  Period activePeriod = Period::Days7;
  bool showingAllTime = false;
};

namespace detail {

inline std::string sdRoot() {
  const char* env = std::getenv("CROSSPOINT_SIM_SD");
  std::string root = (env && *env) ? env : "/mnt/us";
  while (root.size() > 1 && root.back() == '/') root.pop_back();
  return root;
}

inline std::string statsFilePath() { return sdRoot() + "/.crosspoint/reading_stats.json"; }

inline std::string formatDateFromTime(std::time_t t) {
  struct tm lt {};
  localtime_r(&t, &lt);
  char buf[16];
  std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d", lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday);
  return std::string(buf);
}

inline std::string todayDateString() {
  const std::time_t now = std::time(nullptr);
  // Guard against uninitialized 1970 RTC so stats don't pollute dates.
  if (now < 1577836800) return "2026-01-01";
  return formatDateFromTime(now);
}

inline std::string dateDaysAgo(int daysAgo) {
  std::time_t now = std::time(nullptr);
  if (now < 1577836800) now = 1767225600;
  struct tm lt {};
  localtime_r(&now, &lt);
  lt.tm_hour = 12;
  lt.tm_min = 0;
  lt.tm_sec = 0;
  lt.tm_mday -= daysAgo;
  std::time_t adjusted = mktime(&lt);
  return formatDateFromTime(adjusted);
}

inline uint32_t countBookmarksAndHighlights() {
  uint32_t total = 0;
  const std::string root = sdRoot();

  // 1. Count saved clippings/highlights (/.crosspoint/clippings/*.bin).
  // Format header: uint8_t version (1..4), uint16_t count (little-endian).
  const std::string clipDir = root + "/.crosspoint/clippings";
  if (DIR* d = opendir(clipDir.c_str())) {
    while (struct dirent* ent = readdir(d)) {
      if (ent->d_name[0] == '.') continue;
      const std::string name = ent->d_name;
      if (name.size() < 4 || name.compare(name.size() - 4, 4, ".bin") != 0) continue;
      const std::string full = clipDir + "/" + name;
      if (FILE* f = std::fopen(full.c_str(), "rb")) {
        uint8_t hdr[3] = {};
        if (std::fread(hdr, 1, 3, f) == 3 && hdr[0] >= 1 && hdr[0] <= 10) {
          const uint16_t cnt = static_cast<uint16_t>(hdr[1]) | (static_cast<uint16_t>(hdr[2]) << 8);
          if (cnt <= 2048) total += cnt;
        }
        std::fclose(f);
      }
    }
    closedir(d);
  }

  // 2. Count saved bookmarks (/.crosspoint/bookmarks/*).
  const std::string bmDir = root + "/.crosspoint/bookmarks";
  if (DIR* d = opendir(bmDir.c_str())) {
    while (struct dirent* ent = readdir(d)) {
      if (ent->d_name[0] == '.') continue;
      const std::string full = bmDir + "/" + ent->d_name;
      struct stat st {};
      if (stat(full.c_str(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > 65536) continue;
      std::ifstream in(full);
      if (!in) continue;
      JsonDocument doc;
      if (!deserializeJson(doc, in)) {
        JsonArrayConst arr = doc["bookmarks"].as<JsonArrayConst>();
        if (!arr.isNull()) total += static_cast<uint32_t>(arr.size());
      }
    }
    closedir(d);
  }

  // 3. Count saved CinderOS reading notes (/.crosspoint/notes.json).
  {
    std::ifstream in(root + "/.crosspoint/notes.json");
    if (in) {
      JsonDocument doc;
      if (!deserializeJson(doc, in)) {
        JsonArrayConst arr = doc["notes"].as<JsonArrayConst>();
        if (!arr.isNull()) total += static_cast<uint32_t>(arr.size());
      }
    }
  }

  return total;
}

struct State {
  std::mutex mtx;
  bool loaded = false;
  bool dirty = false;
  uint32_t totalPages = 0;
  uint32_t totalSeconds = 0;
  Period selectedPeriod = Period::Days7;
  std::map<std::string, DayBucket> days;

  bool sessionActive = false;
  std::chrono::steady_clock::time_point lastEventTime{};
  uint32_t turnsSinceFlush = 0;

  void ensureLoadedLocked() {
    if (loaded) return;
    loaded = true;
    const std::string path = statsFilePath();
    std::ifstream in(path);
    if (!in) return;
    JsonDocument doc;
    if (deserializeJson(doc, in)) return;
    totalPages = doc["totalPages"] | 0u;
    totalSeconds = doc["totalSeconds"] | 0u;
    const uint8_t pRaw = doc["period"] | 0u;
    selectedPeriod = (pRaw <= 3u) ? static_cast<Period>(pRaw) : Period::Days7;
    JsonObjectConst daysObj = doc["days"].as<JsonObjectConst>();
    if (!daysObj.isNull()) {
      for (JsonPairConst kv : daysObj) {
        DayBucket b;
        b.pages = kv.value()["pages"] | 0u;
        b.seconds = kv.value()["seconds"] | 0u;
        if (b.pages > 0 || b.seconds > 0) {
          days[kv.key().c_str()] = b;
        }
      }
    }
    pruneOldDaysLocked();
  }

  void pruneOldDaysLocked() {
    // Keep up to 366 days so 7d / 30d / 1y windows and long streaks remain exact (~10 KB max).
    while (days.size() > 366) {
      days.erase(days.begin());
    }
  }

  void saveLocked() {
    if (!dirty) return;
    const std::string dir = sdRoot() + "/.crosspoint";
    mkdir(dir.c_str(), 0755);
    const std::string finalPath = statsFilePath();
    const std::string tmpPath = finalPath + ".tmp";

    JsonDocument doc;
    doc["totalPages"] = totalPages;
    doc["totalSeconds"] = totalSeconds;
    doc["period"] = static_cast<uint8_t>(selectedPeriod);
    JsonObject daysObj = doc["days"].to<JsonObject>();
    for (const auto& kv : days) {
      JsonObject b = daysObj[kv.first].to<JsonObject>();
      b["pages"] = kv.second.pages;
      b["seconds"] = kv.second.seconds;
    }

    FILE* f = std::fopen(tmpPath.c_str(), "wb");
    if (!f) return;
    std::string serialized;
    serializeJson(doc, serialized);
    const bool ok = (std::fwrite(serialized.data(), 1, serialized.size(), f) == serialized.size());
    std::fflush(f);
    std::fclose(f);
    if (ok) {
      std::rename(tmpPath.c_str(), finalPath.c_str());
      dirty = false;
      turnsSinceFlush = 0;
    } else {
      std::remove(tmpPath.c_str());
    }
  }

  uint32_t computeStreakLocked() const {
    uint32_t streak = 0;
    // Allow streak to start from today OR yesterday (so morning before reading keeps streak).
    int startOffset = 0;
    const auto todayIt = days.find(dateDaysAgo(0));
    if (todayIt == days.end() || todayIt->second.pages == 0) {
      startOffset = 1;
    }
    for (int d = startOffset; d < 366; ++d) {
      const auto it = days.find(dateDaysAgo(d));
      if (it == days.end() || it->second.pages == 0) break;
      ++streak;
    }
    return streak;
  }
};

inline State& state() {
  static State s;
  return s;
}

}  // namespace detail

inline void onReaderEnter() {
  auto& st = detail::state();
  std::lock_guard<std::mutex> lock(st.mtx);
  st.ensureLoadedLocked();
  st.sessionActive = true;
  st.lastEventTime = std::chrono::steady_clock::now();
}

inline void onPageTurn() {
  auto& st = detail::state();
  std::lock_guard<std::mutex> lock(st.mtx);
  st.ensureLoadedLocked();
  const auto now = std::chrono::steady_clock::now();
  uint32_t dtSec = 0;
  if (st.sessionActive) {
    const auto raw = std::chrono::duration_cast<std::chrono::seconds>(now - st.lastEventTime).count();
    // Clamp idle gaps to 5 minutes so leaving the Kindle open doesn't inflate reading time.
    if (raw > 0) dtSec = static_cast<uint32_t>(std::min<long long>(raw, 300));
  } else {
    st.sessionActive = true;
  }
  st.lastEventTime = now;

  const std::string today = detail::todayDateString();
  auto& bucket = st.days[today];
  bucket.pages += 1;
  bucket.seconds += dtSec;
  st.totalPages += 1;
  st.totalSeconds += dtSec;
  st.pruneOldDaysLocked();
  st.dirty = true;
  st.turnsSinceFlush += 1;
  if (st.turnsSinceFlush >= 8) {
    st.saveLocked();
  }
}

inline void onReaderExit() {
  auto& st = detail::state();
  std::lock_guard<std::mutex> lock(st.mtx);
  st.ensureLoadedLocked();
  if (st.sessionActive) {
    const auto now = std::chrono::steady_clock::now();
    const auto raw = std::chrono::duration_cast<std::chrono::seconds>(now - st.lastEventTime).count();
    if (raw >= 5) {
      const uint32_t dtSec = static_cast<uint32_t>(std::min<long long>(raw, 180));
      const std::string today = detail::todayDateString();
      st.days[today].seconds += dtSec;
      st.totalSeconds += dtSec;
      st.dirty = true;
    }
    st.sessionActive = false;
  }
  st.saveLocked();
}

inline void flush() {
  auto& st = detail::state();
  std::lock_guard<std::mutex> lock(st.mtx);
  st.ensureLoadedLocked();
  st.saveLocked();
}

inline Period cyclePeriod(int delta = 1) {
  auto& st = detail::state();
  std::lock_guard<std::mutex> lock(st.mtx);
  st.ensureLoadedLocked();
  const int cur = static_cast<int>(st.selectedPeriod);
  const int next = ((cur + delta) % 4 + 4) % 4;
  st.selectedPeriod = static_cast<Period>(next);
  st.dirty = true;
  st.saveLocked();
  return st.selectedPeriod;
}

inline Summary getSummary() {
  Summary out{};
  {
    auto& st = detail::state();
    std::lock_guard<std::mutex> lock(st.mtx);
    st.ensureLoadedLocked();
    out.totalPages = st.totalPages;
    out.totalSeconds = st.totalSeconds;
    out.activePeriod = st.selectedPeriod;
    out.showingAllTime = (st.selectedPeriod == Period::AllTime);
    if (st.selectedPeriod == Period::AllTime) {
      out.periodPages = st.totalPages;
      out.periodSeconds = st.totalSeconds;
    } else {
      const int windowDays =
          (st.selectedPeriod == Period::Days7) ? 7 : ((st.selectedPeriod == Period::Days30) ? 30 : 365);
      uint32_t wPages = 0;
      uint32_t wSeconds = 0;
      for (int d = 0; d < windowDays; ++d) {
        const auto it = st.days.find(detail::dateDaysAgo(d));
        if (it != st.days.end()) {
          wPages += it->second.pages;
          wSeconds += it->second.seconds;
        }
      }
      out.periodPages = wPages;
      out.periodSeconds = wSeconds;
    }
    out.streakDays = st.computeStreakLocked();
  }
  out.notesCount = detail::countBookmarksAndHighlights();
  return out;
}

inline std::string formatDuration(uint32_t seconds) {
  if (seconds == 0) return "0m";
  if (seconds < 60) return "<1m";
  const uint32_t totalMin = seconds / 60;
  const uint32_t hrs = totalMin / 60;
  const uint32_t mins = totalMin % 60;
  char buf[32];
  if (hrs > 0) {
    if (mins == 0) {
      std::snprintf(buf, sizeof(buf), "%uh", hrs);
    } else {
      std::snprintf(buf, sizeof(buf), "%uh %um", hrs, mins);
    }
  } else {
    std::snprintf(buf, sizeof(buf), "%um", mins);
  }
  return std::string(buf);
}

inline std::string formatCount(uint32_t n) {
  char buf[32];
  if (n >= 1000) {
    std::snprintf(buf, sizeof(buf), "%u,%03u", n / 1000, n % 1000);
  } else {
    std::snprintf(buf, sizeof(buf), "%u", n);
  }
  return std::string(buf);
}

}  // namespace kindle3::reading_stats
