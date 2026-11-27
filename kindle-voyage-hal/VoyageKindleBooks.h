#pragma once

#include <FsHelpers.h>
#include <HalStorage.h>
#include <JpegToBmpConverter.h>

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>

namespace kindle_voyage::kindle_books {

struct KindleBookEntry {
  std::string relPath;       // Storage-relative path (e.g. "/documents/Pushing Ice_B0819W1L1W.kfx")
  std::string fullPath;      // Physical path (e.g. "/mnt/us/documents/Pushing Ice_B0819W1L1W.kfx")
  std::string title;         // Human title from cc.db (e.g. "Pushing Ice")
  std::string author;        // Normalized author (e.g. "Alastair Reynolds")
  std::string thumbJpgRel;   // Storage-relative thumbnail JPEG path (e.g. "/system/thumbnails/...")
};

inline bool isKindleBookExtension(const std::string_view path) {
  return FsHelpers::checkFileExtension(path, ".kfx") || FsHelpers::checkFileExtension(path, ".azw3") ||
         FsHelpers::checkFileExtension(path, ".azw") || FsHelpers::checkFileExtension(path, ".mobi") ||
         FsHelpers::checkFileExtension(path, ".prc");
}

inline std::string normalizeRelPath(std::string_view path) {
  if (path.rfind("/mnt/us/", 0) == 0) {
    path.remove_prefix(7);  // keep leading '/'
  }
  std::string out(path);
  if (!out.empty() && out.front() != '/') {
    out.insert(out.begin(), '/');
  }
  return out;
}

inline std::string trimWs(std::string s) {
  while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ' || s.back() == '\t')) s.pop_back();
  size_t i = 0;
  while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
  return s.substr(i);
}

// Parse first author's display name from cc.db j_credits JSON:
//   [{"name":{"display":"Dawkins, Richard",...},"kind":"Author"}]
// Converts "Last, First" -> "First Last" for clean sorting & display.
inline std::string parseAuthorFromCreditsJson(const std::string& json) {
  const size_t keyPos = json.find("\"display\":\"");
  if (keyPos == std::string::npos) return {};
  size_t pos = keyPos + 11;
  std::string raw;
  while (pos < json.size()) {
    const char c = json[pos++];
    if (c == '\\' && pos < json.size()) {
      const char esc = json[pos++];
      if (esc == '"' || esc == '\\' || esc == '/') {
        raw.push_back(esc);
      } else {
        raw.push_back(esc);
      }
      continue;
    }
    if (c == '"') break;
    raw.push_back(c);
  }
  raw = trimWs(raw);
  const size_t comma = raw.find(',');
  if (comma != std::string::npos && comma + 1 < raw.size()) {
    const std::string last = trimWs(raw.substr(0, comma));
    const std::string first = trimWs(raw.substr(comma + 1));
    if (!first.empty() && !last.empty() && first.find(',') == std::string::npos) {
      return first + " " + last;
    }
  }
  return raw;
}

struct CatalogCache {
  std::mutex mtx;
  time_t lastMtime = 0;
  bool loadedOnce = false;
  std::unordered_map<std::string, KindleBookEntry> byRelPath;
  std::unordered_map<std::string, KindleBookEntry> byBaseName;
};

inline CatalogCache& cache() {
  static CatalogCache c;
  return c;
}

inline void ensureCatalogLoadedLocked(CatalogCache& c) {
  static constexpr const char* kCcDb = "/var/local/cc.db";
  struct stat st{};
  if (stat(kCcDb, &st) != 0) {
    if (!c.loadedOnce) {
      c.loadedOnce = true;
      c.byRelPath.clear();
      c.byBaseName.clear();
    }
    return;
  }
  if (c.loadedOnce && st.st_mtime == c.lastMtime) {
    return;
  }
  c.loadedOnce = true;
  c.lastMtime = st.st_mtime;
  c.byRelPath.clear();
  c.byBaseName.clear();

  if (access("/usr/bin/sqlite3", X_OK) != 0) return;

  // Use unit-separator (0x1F) delimiter so pipes/commas inside book titles never split fields.
  static constexpr const char* kCmd =
      "/usr/bin/sqlite3 -separator $'\\x1f' /var/local/cc.db "
      "\"SELECT replace(ifnull(p_titles_0_nominal,''), char(10), ' '), "
      "replace(ifnull(j_credits,''), char(10), ' '), "
      "ifnull(p_location,''), "
      "ifnull(p_thumbnail,'') "
      "FROM Entries "
      "WHERE p_location LIKE '/mnt/us/documents/%' "
      "AND p_isArchived = 0 "
      "AND p_type = 'Entry:Item' "
      "AND p_mimeType IN ("
      "'application/x-kfx-ebook',"
      "'application/x-mobi8-ebook',"
      "'application/x-mobipocket-ebook',"
      "'application/x-topaz-ebook');\" 2>/dev/null";

  // BusyBox /bin/sh may not expand $'\x1f', so pass ASCII tab via printf instead.
  (void)kCmd;
  static constexpr const char* kPosixCmd =
      "/usr/bin/sqlite3 -separator \"$(printf '\\t')\" /var/local/cc.db "
      "\"SELECT replace(replace(ifnull(p_titles_0_nominal,''), char(10), ' '), char(9), ' '), "
      "replace(replace(ifnull(j_credits,''), char(10), ' '), char(9), ' '), "
      "ifnull(p_location,''), "
      "ifnull(p_thumbnail,'') "
      "FROM Entries "
      "WHERE p_location LIKE '/mnt/us/documents/%' "
      "AND p_isArchived = 0 "
      "AND p_type = 'Entry:Item' "
      "AND p_mimeType IN ("
      "'application/x-kfx-ebook',"
      "'application/x-mobi8-ebook',"
      "'application/x-mobipocket-ebook',"
      "'application/x-topaz-ebook');\" 2>/dev/null";

  FILE* p = popen(kPosixCmd, "r");
  if (!p) return;

  char lineBuf[2048];
  while (fgets(lineBuf, sizeof(lineBuf), p) != nullptr) {
    std::string line(lineBuf);
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
    if (line.empty()) continue;

    const size_t t1 = line.find('\t');
    if (t1 == std::string::npos) continue;
    const size_t t2 = line.find('\t', t1 + 1);
    if (t2 == std::string::npos) continue;
    const size_t t3 = line.find('\t', t2 + 1);
    if (t3 == std::string::npos) continue;

    KindleBookEntry entry;
    entry.title = trimWs(line.substr(0, t1));
    entry.author = parseAuthorFromCreditsJson(line.substr(t1 + 1, t2 - t1 - 1));
    entry.fullPath = trimWs(line.substr(t2 + 1, t3 - t2 - 1));
    const std::string thumbFull = trimWs(line.substr(t3 + 1));

    if (entry.fullPath.empty() || !isKindleBookExtension(entry.fullPath)) continue;
    entry.relPath = normalizeRelPath(entry.fullPath);
    if (!thumbFull.empty()) {
      entry.thumbJpgRel = normalizeRelPath(thumbFull);
    }
    const size_t lastSlash = entry.relPath.rfind('/');
    const std::string base = (lastSlash == std::string::npos) ? entry.relPath : entry.relPath.substr(lastSlash + 1);
    c.byBaseName[base] = entry;
    c.byRelPath[entry.relPath] = std::move(entry);
  }
  pclose(p);
}

inline bool lookupEntry(const std::string_view path, KindleBookEntry& out) {
  if (!isKindleBookExtension(path)) return false;
  const std::string rel = normalizeRelPath(path);
  auto& c = cache();
  std::lock_guard<std::mutex> lock(c.mtx);
  ensureCatalogLoadedLocked(c);
  const auto it = c.byRelPath.find(rel);
  if (it != c.byRelPath.end()) {
    out = it->second;
    return true;
  }
  const size_t lastSlash = path.rfind('/');
  const std::string base(lastSlash == std::string_view::npos ? path : path.substr(lastSlash + 1));
  const auto it2 = c.byBaseName.find(base);
  if (it2 != c.byBaseName.end()) {
    out = it2->second;
    return true;
  }
  return false;
}

inline bool isCatalogedKindleBook(const std::string_view path) {
  KindleBookEntry entry;
  return lookupEntry(path, entry);
}

inline bool lookupMetadata(const std::string_view path, std::string& titleOut, std::string& authorOut) {
  KindleBookEntry entry;
  if (!lookupEntry(path, entry)) return false;
  titleOut = entry.title;
  authorOut = entry.author;
  return !titleOut.empty() || !authorOut.empty();
}

inline std::string thumbCacheHash(const std::string_view path) {
  const std::string rel = normalizeRelPath(path);
  return std::to_string(std::hash<std::string>{}(rel));
}

// Matches UITheme::getCoverThumbPath("[HEIGHT]") convention used by HomeActivity & CoverGridHomeUi.
inline std::string getThumbBmpPath(const std::string_view path) {
  return "/.crosspoint/kindle_thumb_" + thumbCacheHash(path) + "_[HEIGHT].bmp";
}

inline std::string getThumbBmpPathForHeight(const std::string_view path, int height) {
  return "/.crosspoint/kindle_thumb_" + thumbCacheHash(path) + "_" + std::to_string(height) + ".bmp";
}

inline bool generateThumbBmp(const std::string_view path, int height) {
  if (height <= 0) return false;
  const std::string dstPath = getThumbBmpPathForHeight(path, height);
  if (Storage.exists(dstPath.c_str())) return true;

  KindleBookEntry entry;
  if (!lookupEntry(path, entry) || entry.thumbJpgRel.empty()) return false;

  HalFile jpg;
  if (!Storage.openFileForRead("KHD", entry.thumbJpgRel, jpg)) return false;

  const std::string tmpPath = dstPath + ".tmp";
  HalFile out;
  const int maxW = std::max(64, (height * 3) / 4);
  bool ok = Storage.openFileForWrite("KHD", tmpPath, out) &&
            JpegToBmpConverter::jpegFileTo1BitBmpStreamWithSize(jpg, out, maxW, height);
  jpg.close();
  if (out.isOpen()) ok = out.close() && ok;
  if (ok) {
    ok = Storage.rename(tmpPath.c_str(), dstPath.c_str());
  }
  if (!ok) {
    Storage.remove(tmpPath.c_str());
  }
  return ok;
}

}  // namespace kindle_voyage::kindle_books

class GfxRenderer;
namespace kindle_voyage::kindle_handoff {
void openInKindleReader(GfxRenderer& renderer, const std::string& relPath);
void openKindleStore(GfxRenderer& renderer);
}
