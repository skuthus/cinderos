#pragma once

#include <ClippingStore.h>
#include <Epub.h>
#include <FsHelpers.h>
#include <HalStorage.h>
#include <LibraryBuilder.h>
#include <LibraryIndexFile.h>
#include <Memory.h>
#include <Serialization.h>
#include <dirent.h>
#include <sys/stat.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "Kindle3NotesStore.h"
#include "RecentBooksStore.h"
#include "util/BookmarkFile.h"

// Automatically exports all CinderOS highlights/quotes, reading notes, and bookmarks
// into clean, human-readable plain-text files inside /notes/ on the Kindle USB drive
// (one file per book + General Notes.txt) so users can plug in over USB and grab them directly.
namespace kindle3::notes_export {

namespace detail {

inline std::string sdRoot() {
  if (const char* p = std::getenv("CROSSPOINT_SIM_SD"); p && *p) return std::string(p);
  if (const char* p = std::getenv("CROSSPOINT_STORAGE_ROOT"); p && *p) return std::string(p);
  return "/mnt/us";
}

inline std::string trim(const std::string& s) {
  size_t a = 0;
  while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
  size_t b = s.size();
  while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
  return s.substr(a, b - a);
}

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

inline std::string fallbackTitle(const std::string& path) {
  const size_t slash = path.find_last_of('/');
  std::string name = (slash == std::string::npos) ? path : path.substr(slash + 1);
  const size_t dot = name.find_last_of('.');
  if (dot != std::string::npos && dot > 0) name.resize(dot);
  return name.empty() ? "Untitled" : name;
}

inline std::string sanitizeFileName(const std::string& raw) {
  std::string out;
  out.reserve(std::min<size_t>(raw.size(), 96));
  for (unsigned char ch : raw) {
    if (ch < 32 || ch == '/' || ch == '\\' || ch == ':' || ch == '*' || ch == '?' || ch == '"' || ch == '<' ||
        ch == '>' || ch == '|') {
      if (!out.empty() && out.back() != ' ') out.push_back(' ');
    } else {
      out.push_back(static_cast<char>(ch));
    }
    if (out.size() >= 96) break;
  }
  out = trim(out);
  while (!out.empty() && (out.back() == '.' || out.back() == ' ')) out.pop_back();
  return out.empty() ? "Untitled" : out;
}

inline std::string formatDateIso(uint64_t epoch) {
  if (epoch < 1577836800ull) return "";
  std::time_t t = static_cast<std::time_t>(epoch);
  struct tm lt {};
  if (!localtime_r(&t, &lt)) return "";
  char buf[24];
  std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d", lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday);
  return std::string(buf);
}

inline void writeIfChanged(const std::string& fullPath, const std::string& content) {
  // Skip rewriting identical files to avoid unnecessary flash writes on vfat.
  std::ifstream existing(fullPath, std::ios::binary);
  if (existing) {
    std::ostringstream ss;
    ss << existing.rdbuf();
    if (ss.str() == content) return;
  }
  const std::string tmp = fullPath + ".tmp";
  FILE* f = std::fopen(tmp.c_str(), "wb");
  if (!f) return;
  const bool ok = (std::fwrite(content.data(), 1, content.size(), f) == content.size());
  std::fflush(f);
  std::fclose(f);
  if (ok) {
    std::rename(tmp.c_str(), fullPath.c_str());
  } else {
    std::remove(tmp.c_str());
  }
}

inline void writeIndented(std::ostringstream& out, const char* firstPrefix, const char* contPrefix,
                          const std::string& text) {
  size_t pos = 0;
  bool first = true;
  while (pos <= text.size()) {
    const size_t nl = text.find('\n', pos);
    const bool hasNl = (nl != std::string::npos);
    const std::string line = hasNl ? text.substr(pos, nl - pos) : text.substr(pos);
    out << (first ? firstPrefix : contPrefix) << line << "\n";
    first = false;
    if (!hasNl) break;
    pos = nl + 1;
  }
}

struct BookBundle {
  std::string title;
  std::string author;
  std::vector<std::pair<std::string, std::string>> quotes;  // (text, chapter)
  std::vector<std::pair<std::string, std::string>> notes;   // (text, date)
  std::vector<std::string> bookmarks;
};

}  // namespace detail

inline void syncAllToNotesFolder() {
  const std::string root = detail::sdRoot();
  std::map<std::string, detail::BookBundle> bundles;  // key = sanitized filename stem
  std::vector<std::pair<std::string, std::string>> generalNotes;
  std::set<std::string> seenQuotes;

  auto getBundle = [&](const std::string& title, const std::string& author) -> detail::BookBundle& {
    const std::string cleanTitle = detail::trim(title).empty() ? "Untitled" : detail::trim(title);
    const std::string stem = detail::sanitizeFileName(cleanTitle);
    auto& b = bundles[stem];
    if (b.title.empty()) b.title = cleanTitle;
    if (b.author.empty() && !author.empty()) b.author = detail::trim(author);
    return b;
  };

  // 1. Highlights & Quotes from /.crosspoint/clippings/*.bin
  const std::string clipDir = root + "/.crosspoint/clippings";
  if (DIR* d = opendir(clipDir.c_str())) {
    while (struct dirent* ent = readdir(d)) {
      if (ent->d_name[0] == '.') continue;
      const std::string name = ent->d_name;
      if (name.size() < 4 || name.compare(name.size() - 4, 4, ".bin") != 0) continue;

      HalFile f;
      if (!Storage.openFileForRead("EXP", "/.crosspoint/clippings/" + name, f)) continue;
      uint8_t version = 0;
      uint16_t count = 0;
      std::string title, author, storedPath;
      const bool hdrOk = serialization::tryReadPod(f, version) && (version >= 1 && version <= 4) &&
                         serialization::tryReadPod(f, count) && count <= CLIPPING_MAX_PER_BOOK &&
                         serialization::tryReadString(f, title, CLIPPING_TEXT_MAX) &&
                         serialization::tryReadString(f, author, CLIPPING_TEXT_MAX) &&
                         serialization::tryReadString(f, storedPath, CLIPPING_TEXT_MAX);
      if (!hdrOk) {
        f.close();
        continue;
      }

      const std::string bookTitle = !title.empty() ? title : detail::fallbackTitle(storedPath);
      for (uint16_t i = 0; i < count; ++i) {
        Clipping c;
        bool ok = serialization::tryReadPod(f, c.spineIndex) && serialization::tryReadPod(f, c.startPage) &&
                  serialization::tryReadPod(f, c.endPage) && serialization::tryReadPod(f, c.pageCount) &&
                  serialization::tryReadPod(f, c.startWordIndex) && serialization::tryReadPod(f, c.endWordIndex) &&
                  serialization::tryReadPod(f, c.wordCount) && serialization::tryReadPod(f, c.paragraphIndex) &&
                  serialization::tryReadPod(f, c.timestamp);
        if (ok && version >= 3) ok = serialization::tryReadPod(f, c.layoutSignature);
        if (ok && version >= 4) {
          ok = serialization::tryReadPod(f, c.startOffset) && serialization::tryReadPod(f, c.endOffset) &&
               serialization::tryReadPod(f, c.syncRevision) && serialization::tryReadPod(f, c.pendingUpload) &&
               f.read(reinterpret_cast<uint8_t*>(c.id), sizeof(c.id)) == sizeof(c.id);
        }
        if (ok) {
          ok = f.read(reinterpret_cast<uint8_t*>(c.chapterTitle), sizeof(c.chapterTitle)) == sizeof(c.chapterTitle);
        }
        if (!ok) break;
        c.chapterTitle[sizeof(c.chapterTitle) - 1] = '\0';

        uint32_t textLen = 0;
        if (version == 1) {
          if (!serialization::tryReadPod(f, textLen)) break;
        } else {
          uint16_t len16 = 0;
          if (!serialization::tryReadPod(f, len16)) break;
          textLen = len16;
        }
        if (textLen > CLIPPING_TEXT_MAX || textLen > static_cast<uint32_t>(f.available())) break;

        std::string txt(textLen, '\0');
        if (textLen > 0 && f.read(reinterpret_cast<uint8_t*>(txt.data()), textLen) != static_cast<int>(textLen)) {
          break;
        }
        txt = detail::trim(txt);
        const std::string key = detail::normalizeQuoteKey(txt);
        if (!key.empty() && seenQuotes.insert(key).second) {
          getBundle(bookTitle, author).quotes.emplace_back(std::move(txt), std::string(c.chapterTitle));
        }
      }
      f.close();
    }
    closedir(d);
  }

  // 2. Also include any quotes from /My Clippings.txt (deduplicated against .bin above).
  {
    std::ifstream in(root + "/My Clippings.txt");
    if (in) {
      std::string line;
      std::vector<std::string> block;
      auto flush = [&] {
        if (block.size() >= 3) {
          std::string rawTitle = detail::trim(block[0]);
          if (rawTitle.size() >= 3 && static_cast<unsigned char>(rawTitle[0]) == 0xEF &&
              static_cast<unsigned char>(rawTitle[1]) == 0xBB && static_cast<unsigned char>(rawTitle[2]) == 0xBF) {
            rawTitle.erase(0, 3);
          }
          std::string body;
          for (size_t i = 2; i < block.size(); ++i) {
            std::string t = detail::trim(block[i]);
            if (t.empty()) continue;
            if (!body.empty()) body.push_back(' ');
            body += t;
          }
          const std::string key = detail::normalizeQuoteKey(body);
          if (!rawTitle.empty() && !key.empty() && seenQuotes.insert(key).second) {
            std::string t = rawTitle, a;
            if (rawTitle.size() >= 4 && rawTitle.back() == ')') {
              const size_t open = rawTitle.rfind(" (");
              if (open != std::string::npos && open > 0 && open + 2 < rawTitle.size() - 1) {
                t = detail::trim(rawTitle.substr(0, open));
                a = detail::trim(rawTitle.substr(open + 2, rawTitle.size() - open - 3));
              }
            }
            getBundle(t, a).quotes.emplace_back(std::move(body), std::string{});
          }
        }
        block.clear();
      };
      while (std::getline(in, line)) {
        if (line.rfind("==========", 0) == 0) flush();
        else block.push_back(line);
      }
      flush();
    }
  }

  // 3. Reading Notes from /.crosspoint/notes.json
  // Map quote-attached notes by normalized quote key so they nest right under their quote.
  std::map<std::string, std::vector<std::string>> quoteNotes;
  for (const auto& n : kindle3::notes::loadAll()) {
    if (!n.quoteText.empty()) {
      const std::string qk = detail::normalizeQuoteKey(n.quoteText);
      if (!qk.empty() && seenQuotes.count(qk) > 0) {
        quoteNotes[qk].push_back(n.text);
        continue;
      }
    }
    const std::string dateStr = detail::formatDateIso(n.createdAt);
    if (n.bookTitle.empty() && n.bookPath.empty()) {
      generalNotes.emplace_back(n.text, dateStr);
    } else {
      const std::string title = n.bookTitle.empty() ? detail::fallbackTitle(n.bookPath) : n.bookTitle;
      getBundle(title, "").notes.emplace_back(n.text, dateStr);
    }
  }

  // 4. Bookmarks across recent & indexed books
  {
    std::set<std::string> visited;
    auto scanBookmarks = [&](const std::string& path, const std::string& title, const std::string& author) {
      if (path.empty() || !visited.insert(path).second) return;
      std::vector<BookmarkEntry> bms;
      if (!BookmarkFile::load(path, bms) || bms.empty()) return;

      std::unique_ptr<Epub> epubMeta;
      if (FsHelpers::hasEpubExtension(path)) {
        auto ep = makeUniqueNoThrow<Epub>(path, "/.crosspoint");
        if (ep && ep->load(false, true)) epubMeta = std::move(ep);
      }
      auto& bundle = getBundle(title.empty() ? detail::fallbackTitle(path) : title, author);
      for (const auto& bm : bms) {
        std::string chap;
        if (epubMeta) {
          const int tocIdx = epubMeta->getTocIndexForSpineIndex(bm.computedSpineIndex);
          if (tocIdx >= 0) chap = detail::trim(epubMeta->getTocItem(tocIdx).title);
        }
        if (chap.empty()) chap = "Section " + std::to_string(static_cast<unsigned>(bm.computedSpineIndex) + 1u);
        std::string line = chap + " · Page " + std::to_string(static_cast<unsigned>(bm.computedChapterProgress) + 1u);
        if (bm.computedChapterPageCount > 0) {
          line += " of " + std::to_string(static_cast<unsigned>(bm.computedChapterPageCount));
        }
        const int pct = std::clamp(static_cast<int>(bm.percentage * 100.0f + 0.5f), 0, 100);
        line += " (" + std::to_string(pct) + "%)";
        bundle.bookmarks.push_back(std::move(line));
      }
    };

    for (const auto& rb : RECENT_BOOKS.getBooks()) {
      scanBookmarks(rb.path, rb.title, rb.author);
    }
    library::LibraryIndexFile idx;
    if (idx.open(library::libraryIndexPath())) {
      const uint16_t n = idx.bookCount();
      library::ClixRecord rec{};
      std::string path, title, author;
      for (uint16_t i = 0; i < n; ++i) {
        if (!idx.readRecord(i, rec) || !idx.readPath(rec, path)) continue;
        title.clear();
        author.clear();
        if (!idx.readTitle(rec, title) || title.empty()) idx.readName(rec, title);
        idx.readAuthor(rec, author);
        scanBookmarks(path, title, author);
      }
      idx.close();
    }
  }

  if (bundles.empty() && generalNotes.empty()) return;

  const std::string notesDir = root + "/notes";
  mkdir(notesDir.c_str(), 0755);

  for (const auto& kv : bundles) {
    const auto& stem = kv.first;
    const auto& b = kv.second;
    if (b.quotes.empty() && b.notes.empty() && b.bookmarks.empty()) continue;

    std::ostringstream out;
    out << b.title << "\n";
    if (!b.author.empty()) out << "by " << b.author << "\n";
    out << "========================================\n\n";

    if (!b.quotes.empty()) {
      out << "HIGHLIGHTS & QUOTES\n----------------------------------------\n";
      for (const auto& q : b.quotes) {
        out << "- \"" << q.first << "\"\n";
        if (!q.second.empty()) out << "  (" << q.second << ")\n";
        const auto qnIt = quoteNotes.find(detail::normalizeQuoteKey(q.first));
        if (qnIt != quoteNotes.end()) {
          for (const auto& nt : qnIt->second) {
            detail::writeIndented(out, "  Note: ", "        ", nt);
          }
        }
        out << "\n";
      }
    }
    if (!b.notes.empty()) {
      out << "BOOK NOTES\n----------------------------------------\n";
      for (const auto& n : b.notes) {
        detail::writeIndented(out, "- ", "  ", n.first);
        if (!n.second.empty()) out << "  [" << n.second << "]\n";
        out << "\n";
      }
    }
    if (!b.bookmarks.empty()) {
      out << "BOOKMARKS\n----------------------------------------\n";
      for (const auto& bm : b.bookmarks) {
        out << "- " << bm << "\n";
      }
      out << "\n";
    }
    detail::writeIfChanged(notesDir + "/" + stem + ".txt", out.str());
  }

  if (!generalNotes.empty()) {
    std::ostringstream out;
    out << "General Notes\n========================================\n\n";
    for (const auto& n : generalNotes) {
      detail::writeIndented(out, "- ", "  ", n.first);
      if (!n.second.empty()) out << "  [" << n.second << "]\n";
      out << "\n";
    }
    detail::writeIfChanged(notesDir + "/General Notes.txt", out.str());
  }
}

}  // namespace kindle3::notes_export
