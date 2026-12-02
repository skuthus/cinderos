#pragma once

#include <ArduinoJson.h>
#include <HalStorage.h>
#include <Serialization.h>
#include <sys/stat.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

#include "util/BookmarkFile.h"

namespace kindle3::notes {

struct NoteEntry {
  uint64_t id = 0;
  std::string bookPath;
  std::string bookTitle;
  std::string quoteText;  // Optional: attached highlight/quote text
  std::string text;
  uint64_t createdAt = 0;  // epoch seconds (or monotonic counter when clock unset)
};

inline std::string normalizeQuoteKey(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  bool prevSpace = true;
  for (unsigned char ch : s) {
    if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
      if (!prevSpace) {
        out.push_back(' ');
        prevSpace = true;
      }
    } else {
      if (ch >= 'A' && ch <= 'Z') ch = static_cast<unsigned char>(ch + ('a' - 'A'));
      out.push_back(static_cast<char>(ch));
      prevSpace = false;
    }
  }
  while (!out.empty() && (out.back() == ' ' || out.back() == '"')) out.pop_back();
  size_t st = 0;
  while (st < out.size() && (out[st] == ' ' || out[st] == '"')) ++st;
  return out.substr(st);
}

struct BookAnnotationCounts {
  uint32_t bookmarks = 0;
  uint32_t quotes = 0;
  uint32_t notes = 0;
};

namespace detail {

inline std::string sdRoot() {
  if (const char* p = std::getenv("CROSSPOINT_SIM_SD"); p && *p) return std::string(p);
  if (const char* p = std::getenv("CROSSPOINT_STORAGE_ROOT"); p && *p) return std::string(p);
  return "/mnt/us";
}

inline std::string notesFilePath() { return sdRoot() + "/.crosspoint/notes.json"; }

inline uint32_t readClippingBinCount(const std::string& virtualPath) {
  HalFile f;
  if (!Storage.openFileForRead("NOT", virtualPath, f)) return 0;
  uint8_t version = 0;
  uint16_t count = 0;
  bool ok = serialization::tryReadPod(f, version) && version >= 1 && version <= 10 &&
            serialization::tryReadPod(f, count) && count <= 2048;
  f.close();
  return ok ? static_cast<uint32_t>(count) : 0u;
}

}  // namespace detail

inline std::vector<NoteEntry> loadAll() {
  std::vector<NoteEntry> out;
  std::ifstream in(detail::notesFilePath());
  if (!in) return out;
  JsonDocument doc;
  if (deserializeJson(doc, in)) return out;
  JsonArrayConst arr = doc["notes"].as<JsonArrayConst>();
  if (arr.isNull()) return out;
  out.reserve(arr.size());
  for (JsonObjectConst obj : arr) {
    NoteEntry n;
    n.id = obj["id"] | 0ull;
    n.bookPath = obj["bookPath"] | "";
    n.bookTitle = obj["bookTitle"] | "";
    n.quoteText = obj["quote"] | "";
    n.text = obj["text"] | "";
    n.createdAt = obj["createdAt"] | 0ull;
    if (!n.text.empty()) out.push_back(std::move(n));
  }
  return out;
}

inline bool saveAll(const std::vector<NoteEntry>& notes) {
  const std::string root = detail::sdRoot();
  mkdir((root + "/.crosspoint").c_str(), 0755);
  const std::string path = detail::notesFilePath();
  const std::string tmp = path + ".tmp";

  JsonDocument doc;
  doc["version"] = 1;
  JsonArray arr = doc["notes"].to<JsonArray>();
  for (const auto& n : notes) {
    JsonObject obj = arr.add<JsonObject>();
    obj["id"] = n.id;
    if (!n.bookPath.empty()) obj["bookPath"] = n.bookPath;
    if (!n.bookTitle.empty()) obj["bookTitle"] = n.bookTitle;
    if (!n.quoteText.empty()) obj["quote"] = n.quoteText;
    obj["text"] = n.text;
    obj["createdAt"] = n.createdAt;
  }

  std::ofstream out(tmp, std::ios::trunc);
  if (!out) return false;
  serializeJson(doc, out);
  out.flush();
  if (!out.good()) {
    out.close();
    std::remove(tmp.c_str());
    return false;
  }
  out.close();
  return std::rename(tmp.c_str(), path.c_str()) == 0;
}

inline bool addNote(const std::string& bookPath, const std::string& bookTitle, const std::string& text,
                    const std::string& quoteText = {}) {
  if (text.empty()) return false;
  auto notes = loadAll();
  uint64_t nextId = static_cast<uint64_t>(std::time(nullptr)) * 1000ull;
  for (const auto& n : notes) {
    if (n.id >= nextId) nextId = n.id + 1;
  }
  if (nextId == 0) nextId = 1;
  NoteEntry entry;
  entry.id = nextId;
  entry.bookPath = bookPath;
  entry.bookTitle = bookTitle;
  entry.quoteText = quoteText;
  entry.text = text;
  const std::time_t now = std::time(nullptr);
  entry.createdAt = (now > 1577836800) ? static_cast<uint64_t>(now) : 0ull;
  notes.insert(notes.begin(), std::move(entry));
  return saveAll(notes);
}

inline bool isClippingNote(const NoteEntry& n) { return !n.quoteText.empty(); }

inline bool isBookNote(const NoteEntry& n) {
  return n.quoteText.empty() && (!n.bookPath.empty() || !n.bookTitle.empty());
}

inline bool findBookNote(const std::string& bookPath, NoteEntry& out) {
  if (bookPath.empty()) return false;
  for (const auto& n : loadAll()) {
    if (n.quoteText.empty() && n.bookPath == bookPath) {
      out = n;
      return true;
    }
  }
  return false;
}

inline bool upsertBookNote(const std::string& bookPath, const std::string& bookTitle, const std::string& text) {
  if (bookPath.empty() || text.empty()) return false;
  auto notes = loadAll();
  const std::time_t now = std::time(nullptr);
  const uint64_t ts = (now > 1577836800) ? static_cast<uint64_t>(now) : 0ull;
  for (size_t i = 0; i < notes.size(); ++i) {
    if (notes[i].quoteText.empty() && notes[i].bookPath == bookPath) {
      NoteEntry updated = std::move(notes[i]);
      notes.erase(notes.begin() + static_cast<ptrdiff_t>(i));
      updated.bookTitle = bookTitle.empty() ? updated.bookTitle : bookTitle;
      updated.text = text;
      if (ts != 0) updated.createdAt = ts;
      notes.insert(notes.begin(), std::move(updated));
      return saveAll(notes);
    }
  }
  return addNote(bookPath, bookTitle, text, {});
}

inline bool findNoteForQuote(const std::string& quoteText, NoteEntry& out) {
  const std::string key = normalizeQuoteKey(quoteText);
  if (key.empty()) return false;
  for (const auto& n : loadAll()) {
    if (!n.quoteText.empty() && normalizeQuoteKey(n.quoteText) == key) {
      out = n;
      return true;
    }
  }
  return false;
}

inline bool updateNote(uint64_t id, const std::string& newText) {
  if (newText.empty()) return false;
  auto notes = loadAll();
  for (auto& n : notes) {
    if (n.id == id) {
      n.text = newText;
      return saveAll(notes);
    }
  }
  return false;
}

inline bool deleteNote(uint64_t id) {
  auto notes = loadAll();
  const size_t before = notes.size();
  notes.erase(std::remove_if(notes.begin(), notes.end(), [id](const NoteEntry& n) { return n.id == id; }),
              notes.end());
  if (notes.size() == before) return false;
  return saveAll(notes);
}

inline uint32_t totalCount() { return static_cast<uint32_t>(loadAll().size()); }

inline uint32_t countNotesForBook(const std::string& bookPath) {
  if (bookPath.empty()) return 0;
  const auto notes = loadAll();
  uint32_t cnt = 0;
  for (const auto& n : notes) {
    if (n.bookPath == bookPath) ++cnt;
  }
  return cnt;
}

inline uint32_t countQuotesForBook(const std::string& bookPath) {
  if (bookPath.empty()) return 0;
  const std::string h = std::to_string(std::hash<std::string>{}(bookPath));
  uint32_t total = 0;
  total += detail::readClippingBinCount("/.crosspoint/clippings/epub_" + h + ".bin");
  total += detail::readClippingBinCount("/.crosspoint/clippings/txt_" + h + ".bin");
  total += detail::readClippingBinCount("/.crosspoint/clippings/xtc_" + h + ".bin");
  return total;
}

inline uint32_t countBookmarksForBook(const std::string& bookPath) {
  if (bookPath.empty()) return 0;
  std::vector<BookmarkEntry> bms;
  if (!BookmarkFile::load(bookPath, bms)) return 0;
  return static_cast<uint32_t>(bms.size());
}

inline BookAnnotationCounts countForBook(const std::string& bookPath) {
  BookAnnotationCounts c;
  if (bookPath.empty()) return c;
  c.bookmarks = countBookmarksForBook(bookPath);
  c.quotes = countQuotesForBook(bookPath);
  c.notes = countNotesForBook(bookPath);
  return c;
}

}  // namespace kindle3::notes
