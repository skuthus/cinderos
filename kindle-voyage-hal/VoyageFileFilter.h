#pragma once

#include <FsHelpers.h>
#include <HalStorage.h>
#include "VoyageKindleBooks.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

namespace kindle_voyage::file_filter {

inline constexpr const char* kConfigPath = "/.crosspoint/show_all_files.txt";
inline constexpr const char* kKindleBooksConfigPath = "/.crosspoint/show_kindle_books.txt";

inline bool& showAllRef() {
  static bool enabled = false;  // Default Off: hide non-ebook files & Kindle system clutter
  return enabled;
}

inline bool& loadedRef() {
  static bool loaded = false;
  return loaded;
}

inline bool& showKindleBooksRef() {
  static bool enabled = true;  // Default On: show cataloged Kindle Store books with handoff
  return enabled;
}

inline bool& kindleBooksLoadedRef() {
  static bool loaded = false;
  return loaded;
}

inline bool isShowAllFiles() {
  if (!loadedRef()) {
    loadedRef() = true;
    showAllRef() = false;
    HalFile f;
    if (Storage.openFileForRead("VFLT", kConfigPath, f)) {
      char buf[8] = {};
      const int n = f.read(reinterpret_cast<uint8_t*>(buf), sizeof(buf) - 1);
      f.close();
      if (n > 0) {
        showAllRef() = (buf[0] == '1');
      }
    }
  }
  return showAllRef();
}

inline void setShowAllFiles(bool enabled) {
  showAllRef() = enabled;
  loadedRef() = true;
  HalFile f;
  if (Storage.openFileForWrite("VFLT", kConfigPath, f)) {
    const uint8_t v[2] = {static_cast<uint8_t>(enabled ? '1' : '0'), '\n'};
    f.write(v, sizeof(v));
    f.close();
  }
}

inline bool isShowKindleBooks() {
  if (!kindleBooksLoadedRef()) {
    kindleBooksLoadedRef() = true;
    showKindleBooksRef() = true;
    HalFile f;
    if (Storage.openFileForRead("VFLT", kKindleBooksConfigPath, f)) {
      char buf[8] = {};
      const int n = f.read(reinterpret_cast<uint8_t*>(buf), sizeof(buf) - 1);
      f.close();
      if (n > 0) {
        showKindleBooksRef() = (buf[0] != '0');
      }
    }
  }
  return showKindleBooksRef();
}

inline void setShowKindleBooks(bool enabled) {
  showKindleBooksRef() = enabled;
  kindleBooksLoadedRef() = true;
  HalFile f;
  if (Storage.openFileForWrite("VFLT", kKindleBooksConfigPath, f)) {
    const uint8_t v[2] = {static_cast<uint8_t>(enabled ? '1' : '0'), '\n'};
    f.write(v, sizeof(v));
    f.close();
  }
}

inline bool equalsLowerAscii(const std::string_view name, const std::string_view lower) {
  return std::equal(name.begin(), name.end(), lower.begin(), lower.end(), [](const char a, const char b) {
    return (a >= 'A' && a <= 'Z' ? static_cast<char>(a + ('a' - 'A')) : a) == b;
  });
}

inline std::string_view firstPathComponent(std::string_view relPath) {
  while (!relPath.empty() && relPath.front() == '/') relPath.remove_prefix(1);
  const size_t slash = relPath.find('/');
  return relPath.substr(0, slash);
}

inline bool isKindleSystemDir(const std::string_view name) {
  static constexpr std::string_view kAlwaysSkip[] = {
      "system",
      "active_content_sandbox",
      "voice",
      "audible",
  };
  for (const auto d : kAlwaysSkip) {
    if (equalsLowerAscii(name, d)) return true;
  }
  return false;
}

inline bool isKindleClutterDir(const std::string_view name) {
  static constexpr std::string_view kClutter[] = {
      "extensions",
      "koreader",
      "screensavers",
      "linkss",
      "usbnet",
      "python",
      "mrpackages",
      "rp",
      "fonts",
      "dictionaries",
      "plugins",
      "sleep",
      "sleep-overlay",
  };
  for (const auto d : kClutter) {
    if (equalsLowerAscii(name, d)) return true;
  }
  return false;
}

inline bool isEbookExtension(const std::string_view path) {
  return FsHelpers::hasEpubExtension(path) || FsHelpers::hasXtcExtension(path);
}

// Library index walker filter (LibraryBuilder.cpp):
inline bool isSkippedLibraryDir(const std::string_view relPath) {
  const std::string_view top = firstPathComponent(relPath);
  if (top.empty()) return false;
  if (isKindleSystemDir(top)) return true;
  if (!isShowAllFiles() && isKindleClutterDir(top)) return true;
  // Also skip Kindle / KOReader .sdr reading-metadata sidecar folders anywhere in the tree.
  const size_t lastSlash = relPath.rfind('/');
  const std::string_view leaf = (lastSlash == std::string_view::npos) ? relPath : relPath.substr(lastSlash + 1);
  if (!isShowAllFiles() && FsHelpers::checkFileExtension(leaf, ".sdr")) return true;
  return false;
}

inline bool isAllowedLibraryExtension(const std::string_view path) {
  if (isEbookExtension(path)) return true;
  if (isShowKindleBooks() && kindle_voyage::kindle_books::isCatalogedKindleBook(path)) return true;
  if (!isShowAllFiles()) return false;
  return FsHelpers::hasTxtExtension(path) || FsHelpers::hasMarkdownExtension(path);
}

// File browser filter (FileBrowserActivity.cpp):
inline bool shouldShowDirectory(const std::string& basepath, const char* dirName) {
  if (!dirName || !*dirName) return false;
  if (isShowAllFiles()) return true;
  const std::string_view name{dirName};
  if (FsHelpers::checkFileExtension(name, ".sdr")) return false;
  const bool atRoot = basepath.empty() || basepath == "/";
  if (atRoot && (isKindleSystemDir(name) || isKindleClutterDir(name))) {
    return false;
  }
  return true;
}

inline bool shouldShowFile(const std::string_view filename) {
  if (isEbookExtension(filename)) return true;
  if (kindle_voyage::kindle_books::isKindleBookExtension(filename)) {
    if (!isShowKindleBooks() && !isShowAllFiles()) return false;
    // Hide AppleDouble (._*) and .sdr metadata.kfx sidecar files.
    if (!filename.empty() && filename.front() == '.') return false;
    if (equalsLowerAscii(filename, "metadata.kfx")) return false;
    return true;
  }
  if (!isShowAllFiles()) return false;
  return FsHelpers::hasReflowableBookExtension(filename) || FsHelpers::hasImageExtension(filename);
}

}  // namespace kindle_voyage::file_filter
