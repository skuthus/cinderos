#include "NotebookActivity.h"

#include <ClippingStore.h>
#include <Epub.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <LibraryBuilder.h>
#include <LibraryIndexFile.h>
#include <Memory.h>
#include <Serialization.h>
#include <dirent.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "Kindle3HiddenBooks.h"
#include "Kindle3NotesExport.h"
#include "Kindle3ReaderJump.h"
#include "KindleKeyboardInput.h"
#include "KindleTouch.h"
#include "MappedInputManager.h"
#include "NoteEditorActivity.h"
#include "RecentBooksStore.h"
#include "activities/ActivityManager.h"
#include "components/HeaderBackTapTarget.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/BookmarkFile.h"
#include "util/QrUtils.h"

extern ActivityManager activityManager;

namespace {

// Touch targets drawn this frame (Paperwhite only; empty no-op on Kindle Keyboard 3 / DX).
// Ids: list row = row index, tab = kTabHit + tab, note row = kNoteRowHit + row, picker row = kPickerHit + row.
kindle3::touch::HitList gNotebookHits;
kindle3::touch::HitList::Builder* gNotebookDraft = nullptr;

struct NotebookHitScope {
  kindle3::touch::HitList::Builder builder{gNotebookHits};
  kindle3::touch::HitList::Builder* prev;
  NotebookHitScope() : prev(gNotebookDraft) { gNotebookDraft = &builder; }
  ~NotebookHitScope() {
    gNotebookDraft = prev;
    builder.commit();
  }
  void commit() { builder.commit(); }
};

void notebookHitAdd(int id, int x, int y, int w, int h) {
  if (gNotebookDraft) {
    gNotebookDraft->add(id, x, y, w, h);
  } else {
    gNotebookHits.add(id, x, y, w, h);
  }
}
constexpr int kTabHit = 200000;
constexpr int kNoteRowHit = 300000;
constexpr int kPickerHit = 400000;

std::string sdRoot() {
  if (const char* p = std::getenv("CROSSPOINT_SIM_SD"); p && *p) return std::string(p);
  if (const char* p = std::getenv("CROSSPOINT_STORAGE_ROOT"); p && *p) return std::string(p);
  return "/mnt/us";
}

std::vector<std::string> wrapParagraphs(const GfxRenderer& renderer, const int fontId, const std::string& text,
                                        const int maxWidth, const int maxLines,
                                        const EpdFontFamily::Style style = EpdFontFamily::REGULAR) {
  std::vector<std::string> out;
  if (maxLines <= 0) return out;
  size_t pos = 0;
  while (pos <= text.size() && static_cast<int>(out.size()) < maxLines) {
    const size_t nl = text.find('\n', pos);
    const bool hasNl = (nl != std::string::npos);
    const std::string para = hasNl ? text.substr(pos, nl - pos) : text.substr(pos);
    const int rem = maxLines - static_cast<int>(out.size());
    if (para.empty()) {
      out.emplace_back();
    } else {
      auto wrapped = renderer.wrappedText(fontId, para.c_str(), maxWidth, rem, style);
      for (auto& l : wrapped) {
        if (static_cast<int>(out.size()) < maxLines) out.push_back(std::move(l));
      }
    }
    if (!hasNl) break;
    pos = nl + 1;
  }
  return out;
}

std::string trimCopy(const std::string& s) {
  size_t a = 0;
  while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
  size_t b = s.size();
  while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
  return s.substr(a, b - a);
}

std::string formatShortDate(uint64_t epoch) {
  if (epoch < 1577836800ull) return "";
  std::time_t t = static_cast<std::time_t>(epoch);
  struct tm lt {};
  if (!localtime_r(&t, &lt)) return "";
  char buf[32];
  std::strftime(buf, sizeof(buf), "%b %e", &lt);
  return trimCopy(buf);
}

std::string fallbackTitleFromPath(const std::string& path) {
  const size_t slash = path.find_last_of('/');
  std::string name = (slash == std::string::npos) ? path : path.substr(slash + 1);
  const size_t dot = name.find_last_of('.');
  if (dot != std::string::npos && dot > 0) name.resize(dot);
  return name.empty() ? path : name;
}

// Normalize quote text for deduplication across /.crosspoint/clippings/*.bin and /My Clippings.txt
// (which format book titles differently, e.g. "Dune" vs "Dune (Frank Herbert)").
std::string normalizeQuoteForDedupe(const std::string& s) {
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
  size_t start = 0;
  while (start < out.size() && (out[start] == ' ' || out[start] == '"')) ++start;
  return out.substr(start);
}

void splitTitleAndAuthor(const std::string& raw, std::string& outTitle, std::string& outAuthor) {
  outTitle = raw;
  outAuthor.clear();
  if (raw.size() >= 4 && raw.back() == ')') {
    const size_t open = raw.rfind(" (");
    if (open != std::string::npos && open > 0 && open + 2 < raw.size() - 1) {
      outTitle = trimCopy(raw.substr(0, open));
      outAuthor = trimCopy(raw.substr(open + 2, raw.size() - open - 3));
    }
  }
}

std::string buildQuoteSharePayload(const std::string& text, const std::string& title, const std::string& author) {
  std::string payload = "\"" + text + "\"";
  if (!title.empty()) {
    payload += "\n— " + title;
    if (!author.empty()) payload += ", " + author;
  }
  return payload;
}

}  // namespace

NotebookActivity::NotebookActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, Tab initialTab,
                                   std::string activeBookPath, std::string activeBookTitle)
    : Activity("Notebook", renderer, mappedInput),
      activeTab_(initialTab),
      activeBookPath_(std::move(activeBookPath)),
      activeBookTitle_(std::move(activeBookTitle)) {}

void NotebookActivity::onEnter() {
  Activity::onEnter();
  highlightPopup_.dismiss();
  highlightBookFilter_.clear();
  inBookPicker_ = false;
  bookPickerQuery_.clear();
  allBookChoices_.clear();
  filteredBookChoices_.clear();
  bookPickerSel_ = 0;
  bookPickerTop_ = 0;
  kindle3::keyboard::setTextInputActive(false);
  inNoteBook_ = false;
  selectedNoteGroupKey_.clear();
  noteBookSel_ = 0;
  noteBookTop_ = 0;
  inDetail_ = false;
  showingQr_ = false;
  deleteConfirm_ = false;
  reloadAll();
  kindle3::notes_export::syncAllToNotesFolder();
  requestUpdate();
}

void NotebookActivity::onExit() {
  highlightPopup_.dismiss();
  kindle3::keyboard::setTextInputActive(false);
  inBookPicker_ = false;
  Activity::onExit();
}

void NotebookActivity::reloadAll() {
  loadBookmarks();
  loadQuotes();
  loadNotes();
}

void NotebookActivity::loadBookmarks() {
  bookmarks_.clear();
  std::set<std::string> visitedPaths;

  auto scanBook = [&](const std::string& path, const std::string& title) {
    if (path.empty() || !visitedPaths.insert(path).second) return;
    std::vector<BookmarkEntry> bms;
    if (!BookmarkFile::load(path, bms) || bms.empty()) return;
    const std::string cleanTitle = title.empty() ? fallbackTitleFromPath(path) : title;

    // Fast cached TOC lookup (no CSS parsing, no cache rebuild) to resolve exact chapter titles.
    std::unique_ptr<Epub> epubMeta;
    if (FsHelpers::hasEpubExtension(path)) {
      auto ep = makeUniqueNoThrow<Epub>(path, "/.crosspoint");
      if (ep && ep->load(false, true)) {
        epubMeta = std::move(ep);
      }
    }

    for (const auto& bm : bms) {
      BookmarkRow row;
      row.bookPath = path;
      row.bookTitle = cleanTitle;
      row.spineIndex = static_cast<int>(bm.computedSpineIndex);
      row.page = static_cast<int>(bm.computedChapterProgress);
      row.totalPages = static_cast<int>(bm.computedChapterPageCount);
      row.hasVisibleTextOffset = bm.hasVisibleTextOffset;
      row.visibleTextOffset = bm.visibleTextOffset;

      std::string chapter;
      if (epubMeta) {
        const int tocIdx = epubMeta->getTocIndexForSpineIndex(bm.computedSpineIndex);
        if (tocIdx >= 0) {
          chapter = trimCopy(epubMeta->getTocItem(tocIdx).title);
        }
      }
      if (chapter.empty()) {
        chapter = "Section " + std::to_string(static_cast<unsigned>(bm.computedSpineIndex) + 1u);
      }
      row.chapterTitle = std::move(chapter);

      if (bm.computedChapterPageCount > 0) {
        row.pageLabel = "Page " + std::to_string(static_cast<unsigned>(bm.computedChapterProgress) + 1u) + " of " +
                        std::to_string(static_cast<unsigned>(bm.computedChapterPageCount));
      } else {
        row.pageLabel = "Page " + std::to_string(static_cast<unsigned>(bm.computedChapterProgress) + 1u);
      }
      row.percent = std::clamp(static_cast<int>(bm.percentage * 100.0f + 0.5f), 0, 100);
      bookmarks_.push_back(std::move(row));
    }
  };

  for (const auto& rb : RECENT_BOOKS.getBooks()) {
    scanBook(rb.path, rb.title);
  }

  library::LibraryIndexFile idx;
  if (idx.open(library::libraryIndexPath())) {
    const uint16_t n = idx.bookCount();
    library::ClixRecord rec{};
    std::string path;
    std::string title;
    for (uint16_t i = 0; i < n; ++i) {
      if (!idx.readRecord(i, rec) || !idx.readPath(rec, path)) continue;
      title.clear();
      if (!idx.readTitle(rec, title) || title.empty()) idx.readName(rec, title);
      scanBook(path, title);
    }
    idx.close();
  }
  rebuildVisibleBookmarks();
}

void NotebookActivity::rebuildVisibleBookmarks() {
  visibleBookmarkIndices_.clear();
  if (!bookmarkBookFilter_.empty()) {
    bool found = false;
    for (const auto& bm : bookmarks_) {
      if (bm.bookTitle == bookmarkBookFilter_) {
        found = true;
        break;
      }
    }
    if (!found) bookmarkBookFilter_.clear();
  }

  visibleBookmarkIndices_.reserve(bookmarks_.size());
  for (size_t i = 0; i < bookmarks_.size(); ++i) {
    if (!bookmarkBookFilter_.empty() && bookmarks_[i].bookTitle != bookmarkBookFilter_) continue;
    visibleBookmarkIndices_.push_back(i);
  }

  auto ciLess = [](const std::string& a, const std::string& b) {
    const size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; ++i) {
      const char ca = static_cast<char>(std::tolower(static_cast<unsigned char>(a[i])));
      const char cb = static_cast<char>(std::tolower(static_cast<unsigned char>(b[i])));
      if (ca != cb) return ca < cb;
    }
    return a.size() < b.size();
  };

  switch (bookmarkSort_) {
    case BookmarkSort::Recent:
      // Preserve natural load order (recent books first, newest bookmarks first per book).
      break;
    case BookmarkSort::BookAZ:
      std::stable_sort(visibleBookmarkIndices_.begin(), visibleBookmarkIndices_.end(), [&](size_t a, size_t b) {
        const auto& ba = bookmarks_[a];
        const auto& bb = bookmarks_[b];
        if (ba.bookTitle != bb.bookTitle) return ciLess(ba.bookTitle, bb.bookTitle);
        if (ba.spineIndex != bb.spineIndex) return ba.spineIndex < bb.spineIndex;
        return ba.page < bb.page;
      });
      break;
    case BookmarkSort::Progress:
      std::stable_sort(visibleBookmarkIndices_.begin(), visibleBookmarkIndices_.end(), [&](size_t a, size_t b) {
        const auto& ba = bookmarks_[a];
        const auto& bb = bookmarks_[b];
        if (ba.percent != bb.percent) return ba.percent < bb.percent;
        return ciLess(ba.bookTitle, bb.bookTitle);
      });
      break;
  }
}

void NotebookActivity::openBookmarkBookFilterPicker() {
  std::map<std::string, int> counts;
  for (const auto& bm : bookmarks_) {
    counts[bm.bookTitle]++;
  }
  std::vector<std::string> titles;
  titles.reserve(counts.size());
  for (const auto& kv : counts) titles.push_back(kv.first);
  std::sort(titles.begin(), titles.end(), [](const std::string& a, const std::string& b) {
    const size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; ++i) {
      const char ca = static_cast<char>(std::tolower(static_cast<unsigned char>(a[i])));
      const char cb = static_cast<char>(std::tolower(static_cast<unsigned char>(b[i])));
      if (ca != cb) return ca < cb;
    }
    return a.size() < b.size();
  });

  std::vector<std::string> labels;
  labels.reserve(titles.size() + 1);
  labels.push_back("All Books (" + std::to_string(bookmarks_.size()) + ")");
  int currentIdx = 0;
  for (size_t i = 0; i < titles.size(); ++i) {
    if (titles[i] == bookmarkBookFilter_) currentIdx = static_cast<int>(i + 1);
    labels.push_back(titles[i] + " (" + std::to_string(counts[titles[i]]) + ")");
  }

  std::vector<const char*> ptrs;
  ptrs.reserve(labels.size());
  for (const auto& l : labels) ptrs.push_back(l.c_str());

  highlightPopup_.show("Filter Bookmarks", "Choose a book", ptrs.data(), static_cast<int>(ptrs.size()), currentIdx,
                       [this, titles](int picked) {
                         if (picked <= 0) {
                           bookmarkBookFilter_.clear();
                         } else if (static_cast<size_t>(picked - 1) < titles.size()) {
                           bookmarkBookFilter_ = titles[static_cast<size_t>(picked - 1)];
                         }
                         rebuildVisibleBookmarks();
                         sel_[static_cast<int>(Tab::Bookmarks)] = 0;
                         top_[static_cast<int>(Tab::Bookmarks)] = 0;
                         requestUpdate();
                       });
  requestUpdate();
}

void NotebookActivity::openBookmarkFilterMenu() {
  const bool filtered = !bookmarkBookFilter_.empty();
  std::vector<std::string> labels;
  enum class Act { FilterBook, ClearFilter, SortRecent, SortBook, SortProgress };
  std::vector<Act> acts;

  labels.push_back(filtered ? ("Filter by Book (" + bookmarkBookFilter_ + ")") : "Filter by Book (All)");
  acts.push_back(Act::FilterBook);
  if (filtered) {
    labels.push_back("Show All Books");
    acts.push_back(Act::ClearFilter);
  }
  labels.push_back(bookmarkSort_ == BookmarkSort::Recent ? "Sort: Recent  [Active]" : "Sort: Recent");
  acts.push_back(Act::SortRecent);
  labels.push_back(bookmarkSort_ == BookmarkSort::BookAZ ? "Sort: Book (A-Z)  [Active]" : "Sort: Book (A-Z)");
  acts.push_back(Act::SortBook);
  labels.push_back(bookmarkSort_ == BookmarkSort::Progress ? "Sort: Progress  [Active]" : "Sort: Progress");
  acts.push_back(Act::SortProgress);

  std::vector<const char*> ptrs;
  ptrs.reserve(labels.size());
  for (const auto& l : labels) ptrs.push_back(l.c_str());

  highlightPopup_.show("Bookmarks", ptrs.data(), static_cast<int>(ptrs.size()), 0, [this, acts](int picked) {
    if (picked < 0 || static_cast<size_t>(picked) >= acts.size()) return;
    switch (acts[static_cast<size_t>(picked)]) {
      case Act::FilterBook:
        openBookmarkBookFilterPicker();
        return;
      case Act::ClearFilter:
        bookmarkBookFilter_.clear();
        break;
      case Act::SortRecent:
        bookmarkSort_ = BookmarkSort::Recent;
        break;
      case Act::SortBook:
        bookmarkSort_ = BookmarkSort::BookAZ;
        break;
      case Act::SortProgress:
        bookmarkSort_ = BookmarkSort::Progress;
        break;
    }
    rebuildVisibleBookmarks();
    sel_[static_cast<int>(Tab::Bookmarks)] = 0;
    top_[static_cast<int>(Tab::Bookmarks)] = 0;
    requestUpdate();
  });
  requestUpdate();
}

void NotebookActivity::loadQuotes() {
  quotes_.clear();
  std::set<std::string> dedupeKeys;

  // 1. Read all CinderOS binary clipping stores (/.crosspoint/clippings/*.bin).
  const std::string clipDir = sdRoot() + "/.crosspoint/clippings";
  if (DIR* d = opendir(clipDir.c_str())) {
    while (struct dirent* ent = readdir(d)) {
      if (ent->d_name[0] == '.') continue;
      const std::string name = ent->d_name;
      if (name.size() < 4 || name.compare(name.size() - 4, 4, ".bin") != 0) continue;

      HalFile f;
      const std::string vpath = "/.crosspoint/clippings/" + name;
      if (!Storage.openFileForRead("NOT", vpath, f)) continue;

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

      const std::string displayTitle = !title.empty() ? title : fallbackTitleFromPath(storedPath);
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
        txt = trimCopy(txt);
        if (!txt.empty()) {
          const std::string key = normalizeQuoteForDedupe(txt);
          if (!key.empty() && dedupeKeys.insert(key).second) {
            QuoteRow qr;
            qr.bookPath = storedPath;
            qr.bookTitle = displayTitle;
            qr.bookAuthor = trimCopy(author);
            qr.chapter = c.chapterTitle;
            qr.text = std::move(txt);
            qr.timestamp = c.timestamp;
            qr.loadOrder = quotes_.size();
            qr.spineIndex = static_cast<int>(c.spineIndex);
            qr.page = static_cast<int>(c.startPage);
            qr.totalPages = static_cast<int>(c.pageCount);
            qr.hasVisibleTextOffset = (c.startOffset != UINT32_MAX);
            qr.visibleTextOffset = c.startOffset;
            quotes_.push_back(std::move(qr));
          }
        }
      }
      f.close();
    }
    closedir(d);
  }

  // 2. Also surface exported / native Kindle clippings from /My Clippings.txt.
  std::ifstream in(sdRoot() + "/My Clippings.txt");
  if (in) {
    std::string line;
    std::vector<std::string> block;
    auto flushBlock = [&] {
      if (block.size() >= 3) {
        std::string rawTitle = trimCopy(block[0]);
        // Strip UTF-8 BOM if present.
        if (rawTitle.size() >= 3 && static_cast<unsigned char>(rawTitle[0]) == 0xEF &&
            static_cast<unsigned char>(rawTitle[1]) == 0xBB && static_cast<unsigned char>(rawTitle[2]) == 0xBF) {
          rawTitle.erase(0, 3);
        }
        std::string body;
        for (size_t i = 2; i < block.size(); ++i) {
          std::string t = trimCopy(block[i]);
          if (t.empty()) continue;
          if (!body.empty()) body.push_back(' ');
          body += t;
        }
        if (!rawTitle.empty() && !body.empty()) {
          const std::string key = normalizeQuoteForDedupe(body);
          if (!key.empty() && dedupeKeys.insert(key).second) {
            QuoteRow qr;
            splitTitleAndAuthor(rawTitle, qr.bookTitle, qr.bookAuthor);
            qr.text = std::move(body);
            qr.loadOrder = quotes_.size();
            quotes_.push_back(std::move(qr));
          }
        }
      }
      block.clear();
    };
    while (std::getline(in, line)) {
      if (line.rfind("==========", 0) == 0) {
        flushBlock();
        if (quotes_.size() >= 256) break;
      } else {
        block.push_back(line);
      }
    }
    flushBlock();
  }

  rebuildVisibleQuotes();
}

void NotebookActivity::rebuildVisibleQuotes() {
  visibleQuoteIndices_.clear();
  visibleQuoteIndices_.reserve(quotes_.size());
  for (size_t i = 0; i < quotes_.size(); ++i) {
    if (!highlightBookFilter_.empty() && quotes_[i].bookTitle != highlightBookFilter_) {
      continue;
    }
    visibleQuoteIndices_.push_back(i);
  }

  // If the filtered book no longer has any highlights (e.g. last highlight deleted), reset filter.
  if (!highlightBookFilter_.empty() && visibleQuoteIndices_.empty() && !quotes_.empty()) {
    highlightBookFilter_.clear();
    for (size_t i = 0; i < quotes_.size(); ++i) visibleQuoteIndices_.push_back(i);
  }

  auto ciLess = [](const std::string& a, const std::string& b) {
    const size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; ++i) {
      unsigned char ca = static_cast<unsigned char>(a[i]);
      unsigned char cb = static_cast<unsigned char>(b[i]);
      if (ca >= 'A' && ca <= 'Z') ca = static_cast<unsigned char>(ca + ('a' - 'A'));
      if (cb >= 'A' && cb <= 'Z') cb = static_cast<unsigned char>(cb + ('a' - 'A'));
      if (ca != cb) return ca < cb;
    }
    return a.size() < b.size();
  };

  std::stable_sort(visibleQuoteIndices_.begin(), visibleQuoteIndices_.end(), [this, &ciLess](size_t ia, size_t ib) {
    const auto& a = quotes_[ia];
    const auto& b = quotes_[ib];
    if (highlightSort_ == HighlightSort::BookAZ) {
      if (a.bookTitle != b.bookTitle) return ciLess(a.bookTitle, b.bookTitle);
      if (a.spineIndex != b.spineIndex) return a.spineIndex < b.spineIndex;
      if (a.page != b.page) return a.page < b.page;
      return a.loadOrder < b.loadOrder;
    }
    if (highlightSort_ == HighlightSort::Oldest) {
      if (a.timestamp != b.timestamp) {
        if (a.timestamp == 0) return false;
        if (b.timestamp == 0) return true;
        return a.timestamp < b.timestamp;
      }
      return a.loadOrder < b.loadOrder;
    }
    // HighlightSort::Recent (newest first)
    if (a.timestamp != b.timestamp) return a.timestamp > b.timestamp;
    return a.loadOrder > b.loadOrder;
  });
}

void NotebookActivity::openHighlightBookFilterPicker() {
  std::map<std::string, int> counts;
  for (const auto& q : quotes_) {
    if (!q.bookTitle.empty()) counts[q.bookTitle]++;
  }

  std::vector<std::string> titles;
  titles.reserve(counts.size());
  for (const auto& kv : counts) titles.push_back(kv.first);

  std::vector<std::string> labels;
  labels.reserve(titles.size() + 1);
  labels.push_back("All Books (" + std::to_string(quotes_.size()) + ")");
  int currentIdx = 0;
  for (size_t i = 0; i < titles.size(); ++i) {
    if (titles[i] == highlightBookFilter_) currentIdx = static_cast<int>(i + 1);
    labels.push_back(titles[i] + " (" + std::to_string(counts[titles[i]]) + ")");
  }

  std::vector<const char*> ptrs;
  ptrs.reserve(labels.size());
  for (const auto& l : labels) ptrs.push_back(l.c_str());

  highlightPopup_.show("Filter Highlights", "Choose a book", ptrs.data(), static_cast<int>(ptrs.size()), currentIdx,
                       [this, titles](int picked) {
                         if (picked <= 0) {
                           highlightBookFilter_.clear();
                         } else if (static_cast<size_t>(picked - 1) < titles.size()) {
                           highlightBookFilter_ = titles[static_cast<size_t>(picked - 1)];
                         }
                         rebuildVisibleQuotes();
                         sel_[static_cast<int>(Tab::Quotes)] = 0;
                         top_[static_cast<int>(Tab::Quotes)] = 0;
                         requestUpdate();
                       });
  requestUpdate();
}

void NotebookActivity::openHighlightFilterMenu() {
  const bool filtered = !highlightBookFilter_.empty();
  std::vector<std::string> labels;
  enum class Act { FilterBook, ClearFilter, SortRecent, SortBook, SortOldest };
  std::vector<Act> acts;

  labels.push_back(filtered ? ("Filter by Book (" + highlightBookFilter_ + ")") : "Filter by Book (All)");
  acts.push_back(Act::FilterBook);
  if (filtered) {
    labels.push_back("Show All Books");
    acts.push_back(Act::ClearFilter);
  }
  labels.push_back(highlightSort_ == HighlightSort::Recent ? "Sort: Recent  [Active]" : "Sort: Recent");
  acts.push_back(Act::SortRecent);
  labels.push_back(highlightSort_ == HighlightSort::BookAZ ? "Sort: Book (A-Z)  [Active]" : "Sort: Book (A-Z)");
  acts.push_back(Act::SortBook);
  labels.push_back(highlightSort_ == HighlightSort::Oldest ? "Sort: Oldest  [Active]" : "Sort: Oldest");
  acts.push_back(Act::SortOldest);

  std::vector<const char*> ptrs;
  ptrs.reserve(labels.size());
  for (const auto& l : labels) ptrs.push_back(l.c_str());

  highlightPopup_.show("Highlights", ptrs.data(), static_cast<int>(ptrs.size()), 0, [this, acts](int picked) {
    if (picked < 0 || static_cast<size_t>(picked) >= acts.size()) return;
    switch (acts[static_cast<size_t>(picked)]) {
      case Act::FilterBook:
        openHighlightBookFilterPicker();
        return;
      case Act::ClearFilter:
        highlightBookFilter_.clear();
        break;
      case Act::SortRecent:
        highlightSort_ = HighlightSort::Recent;
        break;
      case Act::SortBook:
        highlightSort_ = HighlightSort::BookAZ;
        break;
      case Act::SortOldest:
        highlightSort_ = HighlightSort::Oldest;
        break;
    }
    rebuildVisibleQuotes();
    sel_[static_cast<int>(Tab::Quotes)] = 0;
    top_[static_cast<int>(Tab::Quotes)] = 0;
    requestUpdate();
  });
  requestUpdate();
}

void NotebookActivity::loadNotes() {
  notes_ = kindle3::notes::loadAll();
  rebuildNoteGroups();
}

void NotebookActivity::rebuildNoteGroups() {
  noteGroups_.clear();
  std::map<std::string, size_t> keyToIdx;

  for (size_t i = 0; i < notes_.size(); ++i) {
    const auto& n = notes_[i];
    const bool general = n.bookPath.empty() && n.bookTitle.empty();
    std::string key;
    std::string title;
    if (general) {
      key = "";
      title = "General Notes";
    } else if (!n.bookPath.empty()) {
      key = n.bookPath;
      title = n.bookTitle.empty() ? fallbackTitleFromPath(n.bookPath) : n.bookTitle;
    } else {
      key = "title:" + n.bookTitle;
      title = n.bookTitle;
    }

    auto it = keyToIdx.find(key);
    if (it == keyToIdx.end()) {
      NoteBookGroup g;
      g.key = key;
      g.bookPath = n.bookPath;
      g.bookTitle = title;
      g.isGeneral = general;
      g.latestAt = n.createdAt;
      const size_t gi = noteGroups_.size();
      noteGroups_.push_back(std::move(g));
      keyToIdx[key] = gi;
      it = keyToIdx.find(key);
    }

    auto& grp = noteGroups_[it->second];
    if (grp.bookTitle.empty() && !title.empty()) grp.bookTitle = title;
    if (grp.bookPath.empty() && !n.bookPath.empty()) grp.bookPath = n.bookPath;
    if (n.createdAt > grp.latestAt) grp.latestAt = n.createdAt;
    if (kindle3::notes::isClippingNote(n)) {
      grp.clippingNoteCount++;
    } else if (kindle3::notes::isBookNote(n)) {
      grp.bookNoteCount++;
    }
    grp.noteIndices.push_back(i);
  }

  // Within each book: show Book Notes first, then Clipping Notes.
  for (auto& g : noteGroups_) {
    std::stable_sort(g.noteIndices.begin(), g.noteIndices.end(), [this](size_t a, size_t b) {
      const bool aClip = kindle3::notes::isClippingNote(notes_[a]);
      const bool bClip = kindle3::notes::isClippingNote(notes_[b]);
      if (aClip != bClip) return !aClip;  // Book Notes before Clipping Notes
      return a < b;
    });
  }

  // Most recently updated books first; General Notes at the end.
  std::stable_sort(noteGroups_.begin(), noteGroups_.end(), [](const NoteBookGroup& a, const NoteBookGroup& b) {
    if (a.isGeneral != b.isGeneral) return !a.isGeneral;
    if (a.latestAt != b.latestAt) return a.latestAt > b.latestAt;
    return a.bookTitle < b.bookTitle;
  });

  if (inNoteBook_ && !findSelectedNoteGroup()) {
    inNoteBook_ = false;
    selectedNoteGroupKey_.clear();
  }
}

const NotebookActivity::NoteBookGroup* NotebookActivity::findSelectedNoteGroup() const {
  if (!inNoteBook_) return nullptr;
  for (const auto& g : noteGroups_) {
    if (g.key == selectedNoteGroupKey_) return &g;
  }
  return nullptr;
}

int NotebookActivity::currentCount() const {
  switch (activeTab_) {
    case Tab::Bookmarks:
      return static_cast<int>(visibleBookmarkIndices_.size());
    case Tab::Quotes:
      return static_cast<int>(visibleQuoteIndices_.size());
    case Tab::Notes:
      return static_cast<int>(noteGroups_.size()) + 1;  // Row 0 is "+ New Book Note"
  }
  return 0;
}

int NotebookActivity::visibleRowCount(int pageHeight) const {
  const bool isDxg = (pageHeight >= 1000);
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect content = UITheme::getInstance().getContentArea(renderer);
  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
  const int ui10LH = renderer.getLineHeight(UI_10_FONT_ID);
  const int tabH = isDxg ? 52 : 42;
  const int filterBarH =
      ((activeTab_ == Tab::Bookmarks || activeTab_ == Tab::Quotes) && !inNoteBook_) ? (smallLH + (isDxg ? 18 : 14)) : 0;
  const int listTop = metrics.topPadding + metrics.headerHeight + tabH + filterBarH + (isDxg ? 14 : 10);
  const int footH = smallLH + (isDxg ? 24 : 16);
  const int listBot = content.y + content.height - footH - (isDxg ? 10 : 6);
  const int rowH = std::max(isDxg ? 86 : 66, ui10LH + smallLH + (isDxg ? 26 : 18));
  return std::max(1, (listBot - listTop) / rowH);
}

void NotebookActivity::clampSelection(int pageHeight) {
  const int t = static_cast<int>(activeTab_);
  const int cnt = currentCount();
  if (cnt <= 0) {
    sel_[t] = 0;
    top_[t] = 0;
    return;
  }
  sel_[t] = std::clamp(sel_[t], 0, cnt - 1);
  const int vis = visibleRowCount(pageHeight);
  if (sel_[t] < top_[t]) top_[t] = sel_[t];
  if (sel_[t] >= top_[t] + vis) top_[t] = sel_[t] - vis + 1;
  top_[t] = std::clamp(top_[t], 0, std::max(0, cnt - vis));
}

void NotebookActivity::clampNoteBookSelection(int pageHeight) {
  const auto* grp = findSelectedNoteGroup();
  const int cnt = grp ? static_cast<int>(grp->noteIndices.size()) + 1 : 0;
  if (cnt <= 0) {
    noteBookSel_ = 0;
    noteBookTop_ = 0;
    return;
  }
  noteBookSel_ = std::clamp(noteBookSel_, 0, cnt - 1);
  const int vis = visibleRowCount(pageHeight);
  if (noteBookSel_ < noteBookTop_) noteBookTop_ = noteBookSel_;
  if (noteBookSel_ >= noteBookTop_ + vis) noteBookTop_ = noteBookSel_ - vis + 1;
  noteBookTop_ = std::clamp(noteBookTop_, 0, std::max(0, cnt - vis));
}

int NotebookActivity::bookPickerVisibleRowCount(int pageHeight) const {
  const bool isDxg = (pageHeight >= 1000);
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect content = UITheme::getInstance().getContentArea(renderer);
  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
  const int ui10LH = renderer.getLineHeight(UI_10_FONT_ID);
  const int searchH = ui10LH + (isDxg ? 24 : 18);
  const int listTop = metrics.topPadding + metrics.headerHeight + (isDxg ? 16 : 10) + searchH + (isDxg ? 14 : 10);
  const int footH = smallLH + (isDxg ? 24 : 16);
  const int listBot = content.y + content.height - footH - (isDxg ? 10 : 6);
  const int rowH = std::max(isDxg ? 62 : 48, ui10LH + (isDxg ? 22 : 16));
  return std::max(1, (listBot - listTop) / rowH);
}

void NotebookActivity::clampBookPickerSelection(int pageHeight) {
  const int cnt = static_cast<int>(filteredBookChoices_.size());
  if (cnt <= 0) {
    bookPickerSel_ = 0;
    bookPickerTop_ = 0;
    return;
  }
  bookPickerSel_ = std::clamp(bookPickerSel_, 0, cnt - 1);
  const int vis = bookPickerVisibleRowCount(pageHeight);
  if (bookPickerSel_ < bookPickerTop_) bookPickerTop_ = bookPickerSel_;
  if (bookPickerSel_ >= bookPickerTop_ + vis) bookPickerTop_ = bookPickerSel_ - vis + 1;
  bookPickerTop_ = std::clamp(bookPickerTop_, 0, std::max(0, cnt - vis));
}

void NotebookActivity::filterBookChoices() {
  filteredBookChoices_.clear();
  std::string needle;
  needle.reserve(bookPickerQuery_.size());
  for (unsigned char ch : bookPickerQuery_) {
    needle.push_back((ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch + ('a' - 'A')) : static_cast<char>(ch));
  }
  for (size_t i = 0; i < allBookChoices_.size(); ++i) {
    if (needle.empty()) {
      filteredBookChoices_.push_back(i);
      continue;
    }
    const std::string& t = allBookChoices_[i].title;
    std::string hay;
    hay.reserve(t.size());
    for (unsigned char ch : t) {
      hay.push_back((ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch + ('a' - 'A')) : static_cast<char>(ch));
    }
    if (hay.find(needle) != std::string::npos) {
      filteredBookChoices_.push_back(i);
    }
  }
  bookPickerSel_ = 0;
  bookPickerTop_ = 0;
}

void NotebookActivity::closeBookPicker() {
  inBookPicker_ = false;
  bookPickerQuery_.clear();
  kindle3::keyboard::setTextInputActive(false);
}

void NotebookActivity::openBookNotePicker() {
  allBookChoices_.clear();
  std::set<std::string> seenPaths;

  auto addChoice = [&](const std::string& path, const std::string& rawTitle) {
    if (path.empty() || !seenPaths.insert(path).second) return;
    if (!kindle3::hidden_books::isVisible(path)) return;
    std::string t = trimCopy(rawTitle);
    if (t.empty()) t = fallbackTitleFromPath(path);
    allBookChoices_.push_back({path, std::move(t), false});
  };

  // 1. Currently active book first, then recently read books.
  if (!activeBookPath_.empty() && Storage.exists(activeBookPath_.c_str())) {
    addChoice(activeBookPath_, activeBookTitle_);
  }
  for (const auto& rb : RECENT_BOOKS.getBooks()) {
    if (!RecentBooksStore::isMissing(rb)) {
      addChoice(rb.path, rb.title);
    }
  }

  // 2. All remaining visible books from Library index (alphabetical).
  std::vector<BookChoice> libChoices;
  library::LibraryIndexFile idx;
  if (idx.open(library::libraryIndexPath())) {
    const uint16_t n = idx.bookCount();
    library::ClixRecord rec{};
    std::string path, title;
    for (uint16_t i = 0; i < n; ++i) {
      if (!idx.readRecord(i, rec) || !idx.readPath(rec, path)) continue;
      if (seenPaths.count(path) > 0 || !kindle3::hidden_books::isVisible(path)) continue;
      title.clear();
      if (!idx.readTitle(rec, title) || title.empty()) idx.readName(rec, title);
      title = trimCopy(title);
      if (title.empty()) title = fallbackTitleFromPath(path);
      libChoices.push_back({path, title, false});
    }
    idx.close();
  }
  std::sort(libChoices.begin(), libChoices.end(),
            [](const BookChoice& a, const BookChoice& b) { return a.title < b.title; });
  for (auto& c : libChoices) {
    if (seenPaths.insert(c.path).second) allBookChoices_.push_back(std::move(c));
  }

  allBookChoices_.push_back({"", "General Note (No Book)", true});

  bookPickerQuery_.clear();
  filterBookChoices();
  inBookPicker_ = true;
  kindle3::keyboard::KeyEvent stale{};
  while (kindle3::keyboard::popKey(stale)) {}
  kindle3::keyboard::setTextInputActive(true);
  requestUpdate();
}

void NotebookActivity::openBookNoteEditor(const std::string& bookPath, const std::string& bookTitle) {
  kindle3::notes::NoteEntry existing;
  const bool hasExisting = !bookPath.empty() && kindle3::notes::findBookNote(bookPath, existing);
  auto ed = makeUniqueNoThrow<NoteEditorActivity>(renderer, mappedInput, "Book Note",
                                                  hasExisting ? existing.text : "", bookTitle, "");
  if (!ed) return;
  startActivityForResult(std::move(ed), [this, bookPath, bookTitle](const ActivityResult& res) {
    if (!res.isCancelled) {
      const std::string text = trimCopy(std::get<KeyboardResult>(res.data).text);
      if (!text.empty()) {
        if (!bookPath.empty()) {
          kindle3::notes::upsertBookNote(bookPath, bookTitle, text);
          selectedNoteGroupKey_ = bookPath;
          inNoteBook_ = true;
          noteBookSel_ = 1;
          noteBookTop_ = 0;
        } else {
          kindle3::notes::addNote("", bookTitle, text);
        }
        kindle3::notes_export::syncAllToNotesFolder();
        loadNotes();
      }
    }
    requestUpdate();
  });
}

void NotebookActivity::openNewGeneralNoteEditor() {
  auto ed = makeUniqueNoThrow<NoteEditorActivity>(renderer, mappedInput, "General Note", "", "", "");
  if (!ed) return;
  startActivityForResult(std::move(ed), [this](const ActivityResult& res) {
    if (!res.isCancelled) {
      const std::string text = trimCopy(std::get<KeyboardResult>(res.data).text);
      if (!text.empty()) {
        kindle3::notes::addNote("", "", text);
        kindle3::notes_export::syncAllToNotesFolder();
        selectedNoteGroupKey_.clear();
        inNoteBook_ = true;
        noteBookSel_ = 1;
        noteBookTop_ = 0;
        loadNotes();
      }
    }
    requestUpdate();
  });
}

void NotebookActivity::openEditNoteKeyboard(const kindle3::notes::NoteEntry& note) {
  const uint64_t noteId = note.id;
  const char* edTitle = kindle3::notes::isClippingNote(note)
                            ? "Edit Highlight Note"
                            : (kindle3::notes::isBookNote(note) ? "Book Note" : "Edit Note");
  auto ed = makeUniqueNoThrow<NoteEditorActivity>(renderer, mappedInput, edTitle, note.text, note.bookTitle,
                                                  note.quoteText);
  if (!ed) return;
  startActivityForResult(std::move(ed), [this, noteId](const ActivityResult& res) {
    if (!res.isCancelled) {
      const std::string text = trimCopy(std::get<KeyboardResult>(res.data).text);
      if (!text.empty()) {
        kindle3::notes::updateNote(noteId, text);
        kindle3::notes_export::syncAllToNotesFolder();
        loadNotes();
      }
    }
    requestUpdate();
  });
}

void NotebookActivity::openQuoteNoteKeyboard(const QuoteRow& quote) {
  kindle3::notes::NoteEntry existing;
  const bool hasExisting = kindle3::notes::findNoteForQuote(quote.text, existing);
  const uint64_t existingId = existing.id;
  const std::string bPath = quote.bookPath;
  const std::string bTitle = quote.bookTitle;
  const std::string qText = quote.text;

  auto ed = makeUniqueNoThrow<NoteEditorActivity>(renderer, mappedInput,
                                                  hasExisting ? "Edit Highlight Note" : "Highlight Note",
                                                  hasExisting ? existing.text : "", bTitle, qText);
  if (!ed) return;
  startActivityForResult(std::move(ed), [this, hasExisting, existingId, bPath, bTitle, qText](const ActivityResult& res) {
    if (!res.isCancelled) {
      const std::string text = trimCopy(std::get<KeyboardResult>(res.data).text);
      if (!text.empty()) {
        if (hasExisting) {
          kindle3::notes::updateNote(existingId, text);
        } else {
          kindle3::notes::addNote(bPath, bTitle, text, qText);
        }
        kindle3::notes_export::syncAllToNotesFolder();
        loadNotes();
      }
    }
    requestUpdate();
  });
}

void NotebookActivity::deleteQuote(const QuoteRow& quote) {
  const std::string targetKey = normalizeQuoteForDedupe(quote.text);
  if (targetKey.empty()) return;

  // 1. Remove from binary clipping store (/.crosspoint/clippings/*.bin) if backed by a book file.
  if (!quote.bookPath.empty()) {
    for (const char* btype : {"epub", "txt", "xtc"}) {
      if (CLIPPINGS.loadForBook(quote.bookPath, quote.bookTitle, quote.bookAuthor, btype)) {
        for (size_t i = CLIPPINGS.clippingCount(); i > 0; --i) {
          std::string cText;
          if (CLIPPINGS.readClippingText(i - 1, cText) && normalizeQuoteForDedupe(cText) == targetKey) {
            CLIPPINGS.removeClippingAt(i - 1);
          }
        }
        CLIPPINGS.unload();
      }
    }
  }

  // 2. Also remove any matching clipping block from /My Clippings.txt so it never reappears.
  const std::string clipTxtPath = sdRoot() + "/My Clippings.txt";
  std::ifstream in(clipTxtPath);
  if (in) {
    std::string line;
    std::vector<std::string> block;
    std::ostringstream rebuilt;
    bool changed = false;
    auto flushBlock = [&] {
      if (block.empty()) return;
      std::string body;
      for (size_t i = 2; i < block.size(); ++i) {
        std::string t = trimCopy(block[i]);
        if (t.empty()) continue;
        if (!body.empty()) body.push_back(' ');
        body += t;
      }
      if (normalizeQuoteForDedupe(body) == targetKey) {
        changed = true;
      } else {
        for (const auto& l : block) rebuilt << l << "\n";
        rebuilt << "==========\n";
      }
      block.clear();
    };
    while (std::getline(in, line)) {
      if (!line.empty() && line.back() == '\r') line.pop_back();
      if (line.rfind("==========", 0) == 0) {
        flushBlock();
      } else {
        block.push_back(line);
      }
    }
    flushBlock();
    in.close();
    if (changed) {
      const std::string tmp = clipTxtPath + ".tmp";
      std::ofstream out(tmp, std::ios::trunc);
      if (out) {
        out << rebuilt.str();
        out.flush();
        out.close();
        std::rename(tmp.c_str(), clipTxtPath.c_str());
      }
    }
  }

  kindle3::notes_export::syncAllToNotesFolder();
  loadQuotes();
}

void NotebookActivity::loop() {
  if (highlightPopup_.handleInput(mappedInput, [this] { requestUpdate(); })) {
    return;
  }

  // Paperwhite touch: swipes act as keys; a tap selects the tab/row under it and confirms.
  kindle3::touch::claimKeyEmulation();
  if (int tx = 0, ty = 0; kindle3::touch::tapped(mappedInput, tx, ty)) {
    if (HeaderBackTapTarget::contains(tx, ty)) {
      kindle3::touch::injectButton(HalGPIO::BTN_BACK);
      return;
    }
    const int hit = gNotebookHits.at(tx, ty);
    if (inBookPicker_) {
      if (hit >= kPickerHit) {
        bookPickerSel_ = hit - kPickerHit;
        kindle3::touch::injectButton(HalGPIO::BTN_CONFIRM);
        requestUpdate();
      }
      return;
    }
    if (showingQr_ || inDetail_) {
      kindle3::touch::injectButton(HalGPIO::BTN_CONFIRM);
      return;
    }
    if (activeTab_ == Tab::Notes && inNoteBook_) {
      if (hit >= kNoteRowHit && hit < kPickerHit) {
        noteBookSel_ = hit - kNoteRowHit;
        kindle3::touch::injectButton(HalGPIO::BTN_CONFIRM);
        requestUpdate();
      }
      return;
    }
    if (hit >= kTabHit && hit < kTabHit + 3) {
      activeTab_ = static_cast<Tab>(hit - kTabHit);
      clampSelection(renderer.getScreenHeight());
      requestUpdate();
      return;
    }
    if (hit >= 0 && hit < kTabHit) {
      sel_[static_cast<int>(activeTab_)] = hit;
      kindle3::touch::injectButton(HalGPIO::BTN_CONFIRM);
      requestUpdate();
      return;
    }
  }

  if (inBookPicker_) {
    bool changed = false;
    bool submit = false;
    kindle3::keyboard::KeyEvent ev{};
    while (kindle3::keyboard::popKey(ev)) {
      if (ev.type == kindle3::keyboard::KeyEventType::Char && ev.ch >= 32 && ev.ch < 127) {
        if (bookPickerQuery_.size() < 48) {
          bookPickerQuery_.push_back(ev.ch);
          filterBookChoices();
          changed = true;
        }
      } else if (ev.type == kindle3::keyboard::KeyEventType::Backspace) {
        if (!bookPickerQuery_.empty()) {
          bookPickerQuery_.pop_back();
          filterBookChoices();
          changed = true;
        }
      } else if (ev.type == kindle3::keyboard::KeyEventType::ClearAll) {
        if (!bookPickerQuery_.empty()) {
          bookPickerQuery_.clear();
          filterBookChoices();
          changed = true;
        }
      } else if (ev.type == kindle3::keyboard::KeyEventType::Enter) {
        submit = true;
      }
    }

    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      if (!bookPickerQuery_.empty()) {
        bookPickerQuery_.clear();
        filterBookChoices();
        requestUpdate();
      } else {
        closeBookPicker();
        requestUpdate();
      }
      return;
    }

    const int cnt = static_cast<int>(filteredBookChoices_.size());
    if (cnt > 0) {
      if (mappedInput.wasReleased(MappedInputManager::Button::Down)) {
        bookPickerSel_ = (bookPickerSel_ + 1) % cnt;
        clampBookPickerSelection(renderer.getScreenHeight());
        requestUpdate();
        return;
      }
      if (mappedInput.wasReleased(MappedInputManager::Button::Up)) {
        bookPickerSel_ = (bookPickerSel_ + cnt - 1) % cnt;
        clampBookPickerSelection(renderer.getScreenHeight());
        requestUpdate();
        return;
      }
      if (submit || mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
        const BookChoice chosen = allBookChoices_[filteredBookChoices_[static_cast<size_t>(bookPickerSel_)]];
        closeBookPicker();
        if (chosen.isGeneral) {
          openNewGeneralNoteEditor();
        } else {
          openBookNoteEditor(chosen.path, chosen.title);
        }
        return;
      }
    }

    if (changed) {
      clampBookPickerSelection(renderer.getScreenHeight());
      requestUpdate();
    }
    return;
  }

  if (showingQr_) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back) ||
        mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      showingQr_ = false;
      requestUpdate();
    }
    return;
  }

  if (inDetail_) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      if (deleteConfirm_) {
        deleteConfirm_ = false;
      } else {
        inDetail_ = false;
      }
      requestUpdate();
      return;
    }

    if (activeTab_ == Tab::Quotes && detailIndex_ >= 0 && detailIndex_ < static_cast<int>(quotes_.size())) {
      const auto& qr = quotes_[detailIndex_];
      if (deleteConfirm_) {
        if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
          const QuoteRow copy = qr;
          deleteQuote(copy);
          deleteConfirm_ = false;
          inDetail_ = false;
          clampSelection(renderer.getScreenHeight());
          clampNoteBookSelection(renderer.getScreenHeight());
          requestUpdate();
        }
        return;
      }
      const bool canJump = !qr.bookPath.empty() && qr.spineIndex >= 0 && Storage.exists(qr.bookPath.c_str());
      const int numBtns = canJump ? 4 : 3;
      if (mappedInput.wasReleased(MappedInputManager::Button::Left)) {
        detailBtn_ = (detailBtn_ + numBtns - 1) % numBtns;
        requestUpdate();
        return;
      }
      if (mappedInput.wasReleased(MappedInputManager::Button::Right)) {
        detailBtn_ = (detailBtn_ + 1) % numBtns;
        requestUpdate();
        return;
      }
      if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
        // Button order: [GO TO PAGE (if canJump)], ADD/EDIT NOTE, SHARE QR, DELETE
        const int actionSlot = canJump ? detailBtn_ : (detailBtn_ + 1);
        if (actionSlot == 0 && canJump) {
          kindle3::reader_jump::PendingJump jmp;
          jmp.bookPath = qr.bookPath;
          jmp.spineIndex = qr.spineIndex;
          jmp.page = qr.page;
          jmp.totalPages = qr.totalPages;
          jmp.hasVisibleTextOffset = qr.hasVisibleTextOffset;
          jmp.visibleTextOffset = qr.visibleTextOffset;
          kindle3::reader_jump::setPending(std::move(jmp));
          activityManager.goToReader(qr.bookPath);
          return;
        }
        if (actionSlot == 1) {
          openQuoteNoteKeyboard(qr);
          return;
        }
        if (actionSlot == 2) {
          qrHeading_ = "Share Highlight";
          qrPayload_ = buildQuoteSharePayload(qr.text, qr.bookTitle, qr.bookAuthor);
          qrPreview_ = qr.bookTitle + (qr.bookAuthor.empty() ? "" : (" · " + qr.bookAuthor));
          showingQr_ = true;
          requestUpdate();
          return;
        }
        if (actionSlot == 3) {
          deleteConfirm_ = true;
          requestUpdate();
          return;
        }
      }
      return;
    }

    if (activeTab_ == Tab::Notes && detailIndex_ >= 0 && detailIndex_ < static_cast<int>(notes_.size())) {
      const auto& note = notes_[detailIndex_];
      if (deleteConfirm_) {
        if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
          kindle3::notes::deleteNote(note.id);
          kindle3::notes_export::syncAllToNotesFolder();
          loadNotes();
          deleteConfirm_ = false;
          inDetail_ = false;
          clampSelection(renderer.getScreenHeight());
          clampNoteBookSelection(renderer.getScreenHeight());
          requestUpdate();
        }
        return;
      }
      if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
        openEditNoteKeyboard(note);
        return;
      }
      if (mappedInput.wasReleased(MappedInputManager::Button::Right)) {
        qrHeading_ = "Share Note";
        qrPayload_ = note.bookTitle.empty() ? note.text : (note.text + "\n— " + note.bookTitle);
        qrPreview_ = note.bookTitle.empty() ? "Reading Note" : note.bookTitle;
        showingQr_ = true;
        requestUpdate();
        return;
      }
      if (mappedInput.wasReleased(MappedInputManager::Button::Left)) {
        deleteConfirm_ = true;
        requestUpdate();
        return;
      }
    }
    return;
  }

  // Inside a single book's notes sub-list
  if (activeTab_ == Tab::Notes && inNoteBook_) {
    const auto* grp = findSelectedNoteGroup();
    if (!grp) {
      inNoteBook_ = false;
      requestUpdate();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      inNoteBook_ = false;
      requestUpdate();
      return;
    }
    const int cnt = static_cast<int>(grp->noteIndices.size()) + 1;
    if (mappedInput.wasReleased(MappedInputManager::Button::Down)) {
      noteBookSel_ = (noteBookSel_ + 1) % cnt;
      clampNoteBookSelection(renderer.getScreenHeight());
      requestUpdate();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Up)) {
      noteBookSel_ = (noteBookSel_ + cnt - 1) % cnt;
      clampNoteBookSelection(renderer.getScreenHeight());
      requestUpdate();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      if (noteBookSel_ == 0) {
        if (grp->isGeneral) {
          openNewGeneralNoteEditor();
        } else {
          openBookNoteEditor(grp->bookPath, grp->bookTitle);
        }
        return;
      }
      const size_t listIdx = static_cast<size_t>(noteBookSel_ - 1);
      if (listIdx < grp->noteIndices.size()) {
        detailIndex_ = static_cast<int>(grp->noteIndices[listIdx]);
        deleteConfirm_ = false;
        inDetail_ = true;
        requestUpdate();
      }
      return;
    }
    return;
  }

  if (activeTab_ == Tab::Bookmarks && mappedInput.wasReleased(MappedInputManager::Button::Power)) {
    openBookmarkFilterMenu();
    return;
  }

  if (activeTab_ == Tab::Quotes && mappedInput.wasReleased(MappedInputManager::Button::Power)) {
    openHighlightFilterMenu();
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    if (activeTab_ == Tab::Bookmarks && !bookmarkBookFilter_.empty()) {
      bookmarkBookFilter_.clear();
      rebuildVisibleBookmarks();
      sel_[static_cast<int>(Tab::Bookmarks)] = 0;
      top_[static_cast<int>(Tab::Bookmarks)] = 0;
      requestUpdate();
      return;
    }
    if (activeTab_ == Tab::Quotes && !highlightBookFilter_.empty()) {
      highlightBookFilter_.clear();
      rebuildVisibleQuotes();
      sel_[static_cast<int>(Tab::Quotes)] = 0;
      top_[static_cast<int>(Tab::Quotes)] = 0;
      requestUpdate();
      return;
    }
    finish();
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Left)) {
    activeTab_ = static_cast<Tab>((static_cast<int>(activeTab_) + 2) % 3);
    clampSelection(renderer.getScreenHeight());
    requestUpdate();
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Right)) {
    activeTab_ = static_cast<Tab>((static_cast<int>(activeTab_) + 1) % 3);
    clampSelection(renderer.getScreenHeight());
    requestUpdate();
    return;
  }

  const int t = static_cast<int>(activeTab_);
  const int cnt = currentCount();
  if (cnt > 0) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Down)) {
      sel_[t] = (sel_[t] + 1) % cnt;
      clampSelection(renderer.getScreenHeight());
      requestUpdate();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Up)) {
      sel_[t] = (sel_[t] + cnt - 1) % cnt;
      clampSelection(renderer.getScreenHeight());
      requestUpdate();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      if (activeTab_ == Tab::Bookmarks) {
        if (sel_[t] < 0 || static_cast<size_t>(sel_[t]) >= visibleBookmarkIndices_.size()) return;
        const auto& bm = bookmarks_[visibleBookmarkIndices_[static_cast<size_t>(sel_[t])]];
        if (!bm.bookPath.empty() && Storage.exists(bm.bookPath.c_str())) {
          if (bm.spineIndex >= 0) {
            kindle3::reader_jump::PendingJump jmp;
            jmp.bookPath = bm.bookPath;
            jmp.spineIndex = bm.spineIndex;
            jmp.page = bm.page;
            jmp.totalPages = bm.totalPages;
            jmp.hasVisibleTextOffset = bm.hasVisibleTextOffset;
            jmp.visibleTextOffset = bm.visibleTextOffset;
            kindle3::reader_jump::setPending(std::move(jmp));
          }
          activityManager.goToReader(bm.bookPath);
          return;
        }
      } else if (activeTab_ == Tab::Quotes) {
        if (sel_[t] >= 0 && static_cast<size_t>(sel_[t]) < visibleQuoteIndices_.size()) {
          detailIndex_ = static_cast<int>(visibleQuoteIndices_[static_cast<size_t>(sel_[t])]);
          detailBtn_ = 0;  // Focus first action ("Go to Page" if book exists, else "Add/Edit Note")
          deleteConfirm_ = false;
          inDetail_ = true;
          requestUpdate();
        }
        return;
      } else if (activeTab_ == Tab::Notes) {
        if (sel_[t] == 0) {
          openBookNotePicker();
          return;
        }
        const size_t gIdx = static_cast<size_t>(sel_[t] - 1);
        if (gIdx < noteGroups_.size()) {
          selectedNoteGroupKey_ = noteGroups_[gIdx].key;
          inNoteBook_ = true;
          noteBookSel_ = 0;
          noteBookTop_ = 0;
          requestUpdate();
        }
        return;
      }
    }
  }
}

void NotebookActivity::render(RenderLock&&) {
  if (highlightPopup_.processRender(renderer, mappedInput)) {
    return;
  }

  const Rect content = UITheme::getInstance().getContentArea(renderer);
  const int pageWidth = renderer.getScreenWidth();
  const int pageHeight = renderer.getScreenHeight();

  renderer.clearScreen();
  NotebookHitScope hitScope;
  if (inBookPicker_) {
    renderBookPicker(content, pageWidth, pageHeight);
    hitScope.commit();
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    return;
  }
  if (showingQr_) {
    renderQrShare(content, pageWidth, pageHeight);
    hitScope.commit();
    renderer.displayBuffer(HalDisplay::HALF_REFRESH);
    return;
  }
  if (inDetail_) {
    renderDetail(content, pageWidth, pageHeight);
  } else if (activeTab_ == Tab::Notes && inNoteBook_) {
    renderNoteBookList(content, pageWidth, pageHeight);
  } else {
    renderList(content, pageWidth, pageHeight);
  }
  hitScope.commit();
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

void NotebookActivity::renderList(const Rect& content, int pageWidth, int pageHeight) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const bool isDxg = (pageHeight >= 1000);
  const int padX = isDxg ? 36 : 24;
  const int leftX = content.x + padX;
  const int rightX = content.x + content.width - padX;
  const int innerW = rightX - leftX;

  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
  const int ui10LH = renderer.getLineHeight(UI_10_FONT_ID);

  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, "Notebook", nullptr, true);

  // ---- 3 Editorial Tabs: BOOKMARKS | QUOTES | NOTES ----
  const int tabY = metrics.topPadding + metrics.headerHeight + (isDxg ? 10 : 6);
  const int tabH = isDxg ? 46 : 38;
  const int tabGap = isDxg ? 12 : 8;
  const int tabW = (innerW - tabGap * 2) / 3;

  std::string tabLabels[3] = {
      "BOOKMARKS (" + std::to_string(bookmarks_.size()) + ")",
      "HIGHLIGHTS (" + std::to_string(quotes_.size()) + ")",
      "NOTES (" + std::to_string(notes_.size()) + ")",
  };

  for (int i = 0; i < 3; ++i) {
    const int tx = leftX + i * (tabW + tabGap);
    notebookHitAdd(kTabHit + i, tx, tabY, tabW, tabH);
    const bool active = (static_cast<int>(activeTab_) == i);
    const auto style = active ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
    const auto trunc = renderer.truncatedText(SMALL_FONT_ID, tabLabels[i].c_str(), tabW - 10, style);
    const int tw = renderer.getTextWidth(SMALL_FONT_ID, trunc.c_str(), style);
    const int textX = tx + std::max(4, (tabW - tw) / 2);
    const int textY = tabY + std::max(0, (tabH - smallLH) / 2);
    if (active) {
      renderer.fillRect(tx, tabY, tabW, tabH, true);
      renderer.drawText(SMALL_FONT_ID, textX, textY, trunc.c_str(), false, EpdFontFamily::BOLD);
    } else {
      renderer.drawRect(tx, tabY, tabW, tabH, true);
      renderer.drawText(SMALL_FONT_ID, textX, textY, trunc.c_str(), true, EpdFontFamily::REGULAR);
    }
  }

  const int ruleY = tabY + tabH + (isDxg ? 12 : 8);
  renderer.drawLine(leftX, ruleY, rightX, ruleY, true);

  // ---- Optional Sort & Filter Status Strip for Bookmarks & Highlights Tabs ----
  int listTop = ruleY + (isDxg ? 10 : 6);
  if (activeTab_ == Tab::Bookmarks || activeTab_ == Tab::Quotes) {
    const int barY = ruleY + (isDxg ? 8 : 6);
    const bool isBm = (activeTab_ == Tab::Bookmarks);
    const char* sortLbl =
        isBm ? ((bookmarkSort_ == BookmarkSort::BookAZ)
                    ? "Sort: Book A-Z"
                    : ((bookmarkSort_ == BookmarkSort::Progress) ? "Sort: Progress" : "Sort: Recent"))
             : ((highlightSort_ == HighlightSort::BookAZ)
                    ? "Sort: Book A-Z"
                    : ((highlightSort_ == HighlightSort::Oldest) ? "Sort: Oldest" : "Sort: Recent"));
    const int sortW = renderer.getTextWidth(SMALL_FONT_ID, sortLbl, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, rightX - sortW, barY, sortLbl, true, EpdFontFamily::BOLD);

    const std::string& activeFilter = isBm ? bookmarkBookFilter_ : highlightBookFilter_;
    const std::string bookStr = activeFilter.empty() ? "Book: All Books" : ("Book: " + activeFilter);
    const int maxBookW = std::max(60, innerW - sortW - 16);
    const auto bookTrunc = renderer.truncatedText(
        SMALL_FONT_ID, bookStr.c_str(), maxBookW,
        activeFilter.empty() ? EpdFontFamily::REGULAR : EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, leftX, barY, bookTrunc.c_str(), true,
                      activeFilter.empty() ? EpdFontFamily::REGULAR : EpdFontFamily::BOLD);

    const int subRuleY = barY + smallLH + (isDxg ? 8 : 6);
    renderer.drawLine(leftX, subRuleY, rightX, subRuleY, true);
    listTop = subRuleY + (isDxg ? 8 : 6);
  }

  // ---- List Body ----
  const int footH = smallLH + (isDxg ? 24 : 16);
  const int footTop = content.y + content.height - footH - (isDxg ? 10 : 6);
  const int rowH = std::max(isDxg ? 86 : 66, ui10LH + smallLH + (isDxg ? 26 : 18));

  clampSelection(pageHeight);
  const int t = static_cast<int>(activeTab_);
  const int cnt = currentCount();
  const int vis = visibleRowCount(pageHeight);

  if (cnt == 0) {
    const char* emptyMsg = (activeTab_ == Tab::Bookmarks)
                               ? "No bookmarks saved yet.\nPress B while reading (or use Reader Menu) to save a page."
                               : "No highlights saved yet.\nHighlight a passage while reading to see it here.";
    UITheme::drawCenteredWrappedText(renderer, Rect{leftX + 20, listTop + 20, innerW - 40, footTop - listTop - 40},
                                     UI_10_FONT_ID, emptyMsg, 4, true, EpdFontFamily::ITALIC,
                                     UITheme::TextVerticalAlignment::CENTER);
  } else {
    for (int i = 0; i < vis; ++i) {
      const int idx = top_[t] + i;
      if (idx >= cnt) break;
      const int ry = listTop + i * rowH;
      if (ry + rowH > footTop) break;

      notebookHitAdd(idx, leftX, ry, innerW, rowH);
      const bool focused = (sel_[t] == idx);
      if (focused) {
        renderer.drawRect(leftX, ry, innerW, rowH - 4, true);
        renderer.fillRect(leftX, ry, isDxg ? 6 : 5, rowH - 4, true);
      }

      const int tx = leftX + (isDxg ? 20 : 14);
      if (activeTab_ == Tab::Bookmarks) {
        const auto& bm = bookmarks_[visibleBookmarkIndices_[static_cast<size_t>(idx)]];
        char pctBuf[16];
        std::snprintf(pctBuf, sizeof(pctBuf), "%d%%", bm.percent);
        const int pctW = renderer.getTextWidth(SMALL_FONT_ID, pctBuf, EpdFontFamily::BOLD);
        renderer.drawText(SMALL_FONT_ID, rightX - pctW - (isDxg ? 14 : 10), ry + (rowH - 4 - smallLH) / 2, pctBuf, true,
                          EpdFontFamily::BOLD);

        const int maxW = std::max(60, rightX - pctW - (isDxg ? 28 : 20) - tx);
        const int blockH = ui10LH + smallLH + 4;
        const int ty = ry + std::max(4, (rowH - 4 - blockH) / 2);
        const auto style = focused ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
        const auto bookLbl = renderer.truncatedText(UI_10_FONT_ID, bm.bookTitle.c_str(), maxW, style);
        const std::string loc = bm.chapterTitle + " · " + bm.pageLabel;
        const auto sub = renderer.truncatedText(SMALL_FONT_ID, loc.c_str(), maxW, EpdFontFamily::ITALIC);
        renderer.drawText(UI_10_FONT_ID, tx, ty, bookLbl.c_str(), true, style);
        renderer.drawText(SMALL_FONT_ID, tx, ty + ui10LH + 4, sub.c_str(), true, EpdFontFamily::ITALIC);
      } else if (activeTab_ == Tab::Quotes) {
        const auto& qr = quotes_[visibleQuoteIndices_[static_cast<size_t>(idx)]];
        const int maxW = std::max(60, rightX - (isDxg ? 16 : 12) - tx);
        const int blockH = ui10LH + smallLH + 4;
        const int ty = ry + std::max(4, (rowH - 4 - blockH) / 2);
        const auto style = focused ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
        const std::string quoted = "\"" + qr.text + "\"";
        const auto lbl = renderer.truncatedText(UI_10_FONT_ID, quoted.c_str(), maxW, style);
        std::string meta = qr.bookTitle;
        if (!qr.chapter.empty()) meta += " · " + qr.chapter;
        const auto sub = renderer.truncatedText(SMALL_FONT_ID, meta.c_str(), maxW, EpdFontFamily::ITALIC);
        renderer.drawText(UI_10_FONT_ID, tx, ty, lbl.c_str(), true, style);
        renderer.drawText(SMALL_FONT_ID, tx, ty + ui10LH + 4, sub.c_str(), true, EpdFontFamily::ITALIC);
      } else {
        if (idx == 0) {
          // "+ New Book Note" action row (opens book picker for any book in library)
          const int ty = ry + std::max(4, (rowH - 4 - ui10LH) / 2);
          renderer.drawText(UI_10_FONT_ID, tx, ty, "+  New Book Note", true, EpdFontFamily::BOLD);
          const char* hint = "Choose a book";
          const int cw = renderer.getTextWidth(SMALL_FONT_ID, hint, EpdFontFamily::ITALIC);
          renderer.drawText(SMALL_FONT_ID, rightX - cw - (isDxg ? 14 : 10), ry + (rowH - 4 - smallLH) / 2, hint, true,
                            EpdFontFamily::ITALIC);
        } else {
          const auto& grp = noteGroups_[static_cast<size_t>(idx - 1)];
          const size_t totalInBook = grp.noteIndices.size();
          char cntBuf[28];
          std::snprintf(cntBuf, sizeof(cntBuf), "%u %s  >", static_cast<unsigned>(totalInBook),
                        totalInBook == 1 ? "note" : "notes");
          const int dw = renderer.getTextWidth(SMALL_FONT_ID, cntBuf, EpdFontFamily::BOLD);
          renderer.drawText(SMALL_FONT_ID, rightX - dw - (isDxg ? 14 : 10), ry + (rowH - 4 - smallLH) / 2, cntBuf, true,
                            EpdFontFamily::BOLD);

          const int maxW = std::max(60, rightX - dw - (isDxg ? 28 : 20) - tx);
          const int blockH = ui10LH + smallLH + 4;
          const int ty = ry + std::max(4, (rowH - 4 - blockH) / 2);
          const auto style = focused ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
          const auto lbl = renderer.truncatedText(UI_10_FONT_ID, grp.bookTitle.c_str(), maxW, style);

          std::string subRaw;
          if (grp.isGeneral) {
            subRaw = "General Notes";
          } else {
            if (grp.bookNoteCount > 0) {
              subRaw = (grp.bookNoteCount == 1) ? "Book Note" : (std::to_string(grp.bookNoteCount) + " Book Notes");
            }
            if (grp.clippingNoteCount > 0) {
              if (!subRaw.empty()) subRaw += " · ";
              subRaw += std::to_string(grp.clippingNoteCount) +
                        (grp.clippingNoteCount == 1 ? " Highlight Note" : " Highlight Notes");
            }
          }
          const auto sub = renderer.truncatedText(SMALL_FONT_ID, subRaw.c_str(), maxW, EpdFontFamily::ITALIC);
          renderer.drawText(UI_10_FONT_ID, tx, ty, lbl.c_str(), true, style);
          renderer.drawText(SMALL_FONT_ID, tx, ty + ui10LH + 4, sub.c_str(), true, EpdFontFamily::ITALIC);
        }
      }

      if (!focused && i + 1 < vis && idx + 1 < cnt) {
        renderer.drawLine(leftX, ry + rowH - 2, rightX, ry + rowH - 2, true);
      }
    }
  }

  // ---- Footer ----
  renderer.drawLine(leftX, footTop, rightX, footTop, true);
  const int footTextY = footTop + (isDxg ? 10 : 7);
  const char* footHint = "Left/Right: Tab  ·  Back: Home";
  if (activeTab_ == Tab::Bookmarks) {
    footHint = bookmarkBookFilter_.empty() ? "Menu: Sort & Filter  ·  Left/Right: Tab"
                                           : "Menu: Sort & Filter  ·  Back: All Books";
  } else if (activeTab_ == Tab::Quotes) {
    footHint = highlightBookFilter_.empty() ? "Menu: Sort & Filter  ·  Left/Right: Tab"
                                            : "Menu: Sort & Filter  ·  Back: All Books";
  }
  renderer.drawText(SMALL_FONT_ID, leftX, footTextY, footHint);
  if (cnt > 0) {
    char posBuf[32];
    std::snprintf(posBuf, sizeof(posBuf), "%d / %d", sel_[t] + 1, cnt);
    const int pw = renderer.getTextWidth(SMALL_FONT_ID, posBuf, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, rightX - pw, footTextY, posBuf, true, EpdFontFamily::BOLD);
  }
}

void NotebookActivity::renderNoteBookList(const Rect& content, int pageWidth, int pageHeight) {
  const auto* grp = findSelectedNoteGroup();
  if (!grp) {
    renderList(content, pageWidth, pageHeight);
    return;
  }

  const auto& metrics = UITheme::getInstance().getMetrics();
  const bool isDxg = (pageHeight >= 1000);
  const int padX = isDxg ? 36 : 24;
  const int leftX = content.x + padX;
  const int rightX = content.x + content.width - padX;
  const int innerW = rightX - leftX;

  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
  const int ui10LH = renderer.getLineHeight(UI_10_FONT_ID);

  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, grp->bookTitle.c_str(),
                 nullptr, true);

  const int subBarY = metrics.topPadding + metrics.headerHeight + (isDxg ? 12 : 8);
  std::string summary;
  if (grp->isGeneral) {
    summary = "GENERAL NOTES";
  } else {
    summary = "BOOK & HIGHLIGHT NOTES";
  }
  renderer.drawText(SMALL_FONT_ID, leftX, subBarY, summary.c_str(), true, EpdFontFamily::REGULAR,
                    BidiUtils::BidiBaseDir::AUTO, 1);
  const int ruleY = subBarY + smallLH + (isDxg ? 10 : 6);
  renderer.drawLine(leftX, ruleY, rightX, ruleY, true);

  const int listTop = ruleY + (isDxg ? 10 : 6);
  const int footH = smallLH + (isDxg ? 24 : 16);
  const int footTop = content.y + content.height - footH - (isDxg ? 10 : 6);
  const int rowH = std::max(isDxg ? 86 : 66, ui10LH + smallLH + (isDxg ? 26 : 18));

  clampNoteBookSelection(pageHeight);
  const int cnt = static_cast<int>(grp->noteIndices.size()) + 1;
  const int vis = visibleRowCount(pageHeight);

  for (int i = 0; i < vis; ++i) {
    const int idx = noteBookTop_ + i;
    if (idx >= cnt) break;
    const int ry = listTop + i * rowH;
    if (ry + rowH > footTop) break;

    notebookHitAdd(kNoteRowHit + idx, leftX, ry, innerW, rowH);
    const bool focused = (noteBookSel_ == idx);
    if (focused) {
      renderer.drawRect(leftX, ry, innerW, rowH - 4, true);
      renderer.fillRect(leftX, ry, isDxg ? 6 : 5, rowH - 4, true);
    }

    const int tx = leftX + (isDxg ? 20 : 14);
    if (idx == 0) {
      const char* actionLbl = grp->isGeneral ? "+  New General Note"
                                             : (grp->bookNoteCount > 0 ? "+  Add to Book Note" : "+  Add Book Note");
      const int ty = ry + std::max(4, (rowH - 4 - ui10LH) / 2);
      renderer.drawText(UI_10_FONT_ID, tx, ty, actionLbl, true, EpdFontFamily::BOLD);
    } else {
      const auto& note = notes_[grp->noteIndices[static_cast<size_t>(idx - 1)]];
      const std::string dateStr = formatShortDate(note.createdAt);
      const int dw = dateStr.empty() ? 0 : renderer.getTextWidth(SMALL_FONT_ID, dateStr.c_str());
      if (!dateStr.empty()) {
        renderer.drawText(SMALL_FONT_ID, rightX - dw - (isDxg ? 14 : 10), ry + (rowH - 4 - smallLH) / 2,
                          dateStr.c_str());
      }
      const int maxW = std::max(60, rightX - dw - (isDxg ? 28 : 20) - tx);
      const int blockH = ui10LH + smallLH + 4;
      const int ty = ry + std::max(4, (rowH - 4 - blockH) / 2);
      const auto style = focused ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
      std::string oneLine = note.text;
      for (char& ch : oneLine) {
        if (ch == '\n' || ch == '\r') ch = ' ';
      }
      const auto lbl = renderer.truncatedText(UI_10_FONT_ID, oneLine.c_str(), maxW, style);

      std::string subRaw;
      if (kindle3::notes::isClippingNote(note)) {
        std::string qSnippet = note.quoteText;
        for (char& ch : qSnippet) {
          if (ch == '\n' || ch == '\r') ch = ' ';
        }
        subRaw = "Highlight Note · \"" + qSnippet + "\"";
      } else if (kindle3::notes::isBookNote(note)) {
        subRaw = "Book Note";
      } else {
        subRaw = "General Note";
      }
      const auto sub = renderer.truncatedText(SMALL_FONT_ID, subRaw.c_str(), maxW, EpdFontFamily::ITALIC);
      renderer.drawText(UI_10_FONT_ID, tx, ty, lbl.c_str(), true, style);
      renderer.drawText(SMALL_FONT_ID, tx, ty + ui10LH + 4, sub.c_str(), true, EpdFontFamily::ITALIC);
    }

    if (!focused && i + 1 < vis && idx + 1 < cnt) {
      renderer.drawLine(leftX, ry + rowH - 2, rightX, ry + rowH - 2, true);
    }
  }

  renderer.drawLine(leftX, footTop, rightX, footTop, true);
  const int footTextY = footTop + (isDxg ? 10 : 7);
  renderer.drawText(SMALL_FONT_ID, leftX, footTextY, "Select: Open / Edit  ·  Back: All Books");
  char posBuf[32];
  std::snprintf(posBuf, sizeof(posBuf), "%d / %d", noteBookSel_ + 1, cnt);
  const int pw = renderer.getTextWidth(SMALL_FONT_ID, posBuf, EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, rightX - pw, footTextY, posBuf, true, EpdFontFamily::BOLD);
}

void NotebookActivity::renderBookPicker(const Rect& content, int pageWidth, int pageHeight) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const bool isDxg = (pageHeight >= 1000);
  const int padX = isDxg ? 36 : 24;
  const int leftX = content.x + padX;
  const int rightX = content.x + content.width - padX;
  const int innerW = rightX - leftX;

  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
  const int ui10LH = renderer.getLineHeight(UI_10_FONT_ID);

  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, "Choose a Book", nullptr,
                 true);

  // ---- Search Bar ----
  const int searchY = metrics.topPadding + metrics.headerHeight + (isDxg ? 16 : 10);
  const int searchH = ui10LH + (isDxg ? 24 : 18);
  renderer.drawRect(leftX, searchY, innerW, searchH, true);
  renderer.fillRect(leftX, searchY, isDxg ? 5 : 4, searchH, true);

  const int textPadX = isDxg ? 16 : 12;
  const int textY = searchY + (searchH - ui10LH) / 2;
  const int cnt = static_cast<int>(filteredBookChoices_.size());

  char cntBuf[24];
  std::snprintf(cntBuf, sizeof(cntBuf), "%d", cnt);
  const int cntW = renderer.getTextWidth(SMALL_FONT_ID, cntBuf, EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, rightX - cntW - textPadX, searchY + (searchH - smallLH) / 2, cntBuf, true,
                    EpdFontFamily::BOLD);

  const int queryMaxW = std::max(60, innerW - textPadX * 3 - cntW - 8);
  if (bookPickerQuery_.empty()) {
    const auto ph = renderer.truncatedText(UI_10_FONT_ID, "Type to search books...", queryMaxW, EpdFontFamily::ITALIC);
    renderer.drawText(UI_10_FONT_ID, leftX + textPadX, textY, ph.c_str(), true, EpdFontFamily::ITALIC);
  } else {
    const std::string shown = "Search: " + bookPickerQuery_;
    const auto trunc = renderer.truncatedText(UI_10_FONT_ID, shown.c_str(), queryMaxW - 8, EpdFontFamily::BOLD);
    renderer.drawText(UI_10_FONT_ID, leftX + textPadX, textY, trunc.c_str(), true, EpdFontFamily::BOLD);
    const int tw = renderer.getTextWidth(UI_10_FONT_ID, trunc.c_str(), EpdFontFamily::BOLD);
    renderer.fillRect(leftX + textPadX + tw + 3, textY + 2, 2, std::max(8, ui10LH - 4), true);
  }

  // ---- Filtered Book List ----
  const int listTop = searchY + searchH + (isDxg ? 14 : 10);
  const int footH = smallLH + (isDxg ? 24 : 16);
  const int footTop = content.y + content.height - footH - (isDxg ? 10 : 6);
  const int rowH = std::max(isDxg ? 62 : 48, ui10LH + (isDxg ? 22 : 16));

  clampBookPickerSelection(pageHeight);
  const int vis = bookPickerVisibleRowCount(pageHeight);

  if (cnt == 0) {
    UITheme::drawCenteredWrappedText(renderer, Rect{leftX + 20, listTop + 20, innerW - 40, footTop - listTop - 40},
                                     UI_10_FONT_ID, "No matching books.\nPress Del to edit search.", 3, true,
                                     EpdFontFamily::ITALIC, UITheme::TextVerticalAlignment::CENTER);
  } else {
    for (int i = 0; i < vis; ++i) {
      const int idx = bookPickerTop_ + i;
      if (idx >= cnt) break;
      const int ry = listTop + i * rowH;
      if (ry + rowH > footTop) break;

      notebookHitAdd(kPickerHit + idx, leftX, ry, innerW, rowH);
      const bool focused = (bookPickerSel_ == idx);
      if (focused) {
        renderer.drawRect(leftX, ry, innerW, rowH - 4, true);
        renderer.fillRect(leftX, ry, isDxg ? 6 : 5, rowH - 4, true);
      }

      const auto& choice = allBookChoices_[filteredBookChoices_[static_cast<size_t>(idx)]];
      const int tx = leftX + (isDxg ? 20 : 14);
      const int maxW = std::max(60, rightX - (isDxg ? 16 : 12) - tx);
      const auto style =
          choice.isGeneral ? EpdFontFamily::ITALIC : (focused ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
      const auto lbl = renderer.truncatedText(UI_10_FONT_ID, choice.title.c_str(), maxW, style);
      renderer.drawText(UI_10_FONT_ID, tx, ry + (rowH - 4 - ui10LH) / 2, lbl.c_str(), true, style);

      if (!focused && i + 1 < vis && idx + 1 < cnt) {
        renderer.drawLine(leftX, ry + rowH - 2, rightX, ry + rowH - 2, true);
      }
    }
  }

  renderer.drawLine(leftX, footTop, rightX, footTop, true);
  const int footTextY = footTop + (isDxg ? 10 : 7);
  renderer.drawText(SMALL_FONT_ID, leftX, footTextY,
                    bookPickerQuery_.empty() ? "Type to filter  ·  Select: Open  ·  Back: Cancel"
                                             : "Del: Erase  ·  Select: Open  ·  Back: Clear");
  if (cnt > 0) {
    char posBuf[32];
    std::snprintf(posBuf, sizeof(posBuf), "%d / %d", bookPickerSel_ + 1, cnt);
    const int pw = renderer.getTextWidth(SMALL_FONT_ID, posBuf, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, rightX - pw, footTextY, posBuf, true, EpdFontFamily::BOLD);
  }
}

void NotebookActivity::renderDetail(const Rect& content, int pageWidth, int pageHeight) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const bool isDxg = (pageHeight >= 1000);
  const int padX = isDxg ? 36 : 24;
  const int leftX = content.x + padX;
  const int rightX = content.x + content.width - padX;
  const int innerW = rightX - leftX;

  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
  const int ui10LH = renderer.getLineHeight(UI_10_FONT_ID);
  const int ui12LH = renderer.getLineHeight(UI_12_FONT_ID);

  const char* hdrTitle = "Reading Note";
  if (activeTab_ == Tab::Quotes) {
    hdrTitle = "Highlight";
  } else if (activeTab_ == Tab::Notes && detailIndex_ >= 0 && detailIndex_ < static_cast<int>(notes_.size())) {
    const auto& n = notes_[detailIndex_];
    hdrTitle = kindle3::notes::isClippingNote(n)
                   ? "Highlight Note"
                   : (kindle3::notes::isBookNote(n) ? "Book Note" : "General Note");
  }
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, hdrTitle, nullptr, true);

  int y = metrics.topPadding + metrics.headerHeight + (isDxg ? 24 : 16);
  const int footH = smallLH + (isDxg ? 24 : 16);
  const int footTop = content.y + content.height - footH - (isDxg ? 10 : 6);

  if (activeTab_ == Tab::Quotes && detailIndex_ >= 0 && detailIndex_ < static_cast<int>(quotes_.size())) {
    const auto& qr = quotes_[detailIndex_];
    const auto titleLines = renderer.wrappedText(UI_12_FONT_ID, qr.bookTitle.c_str(), innerW, 2, EpdFontFamily::BOLD);
    for (const auto& tl : titleLines) {
      renderer.drawText(UI_12_FONT_ID, leftX, y, tl.c_str(), true, EpdFontFamily::BOLD);
      y += ui12LH + 2;
    }
    if (!qr.chapter.empty() || !qr.bookAuthor.empty()) {
      std::string meta;
      if (!qr.bookAuthor.empty()) meta = qr.bookAuthor;
      if (!qr.chapter.empty()) {
        if (!meta.empty()) meta += " · ";
        meta += qr.chapter;
      }
      const auto ch = renderer.truncatedText(SMALL_FONT_ID, meta.c_str(), innerW, EpdFontFamily::ITALIC);
      renderer.drawText(SMALL_FONT_ID, leftX, y + 2, ch.c_str(), true, EpdFontFamily::ITALIC);
      y += smallLH + 6;
    }
    y += isDxg ? 14 : 10;
    renderer.drawLine(leftX, y, rightX, y, true);
    y += isDxg ? 20 : 14;

    // Reserve room at bottom for crisp action bar above footer.
    const int btnH = smallLH + (isDxg ? 20 : 14);
    const int btnY = footTop - btnH - (isDxg ? 16 : 12);

    // Check if a note is attached to this highlight.
    kindle3::notes::NoteEntry attachedNote;
    const bool hasAttachedNote = kindle3::notes::findNoteForQuote(qr.text, attachedNote);

    // Editorial left-ruled blockquote
    const int quoteX = leftX + (isDxg ? 22 : 16);
    const int quoteW = rightX - quoteX;
    const int noteReserve = hasAttachedNote ? (isDxg ? 140 : 100) : 0;
    const int maxLines = std::max(2, (btnY - noteReserve - y - 16) / (ui10LH + 6));
    const auto lines = renderer.wrappedText(UI_10_FONT_ID, qr.text.c_str(), quoteW, maxLines, EpdFontFamily::REGULAR);
    const int blockTop = y;
    for (const auto& l : lines) {
      renderer.drawText(UI_10_FONT_ID, quoteX, y, l.c_str());
      y += ui10LH + 6;
    }
    renderer.fillRect(leftX, blockTop, isDxg ? 4 : 3, std::max(ui10LH, y - blockTop - 4), true);

    if (hasAttachedNote && y + smallLH + ui10LH + 16 < btnY) {
      y += isDxg ? 18 : 12;
      renderer.drawLine(leftX, y, rightX, y, true);
      y += isDxg ? 14 : 9;
      renderer.drawText(SMALL_FONT_ID, leftX, y, "NOTE", true, EpdFontFamily::BOLD, BidiUtils::BidiBaseDir::AUTO, 1);
      y += smallLH + (isDxg ? 8 : 5);
      const int maxNoteLines = std::max(1, (btnY - y - 10) / (ui10LH + 4));
      const auto noteLines = wrapParagraphs(renderer, UI_10_FONT_ID, attachedNote.text, innerW, maxNoteLines);
      for (const auto& nl : noteLines) {
        if (!nl.empty()) renderer.drawText(UI_10_FONT_ID, leftX, y, nl.c_str());
        y += ui10LH + 4;
      }
    }

    // Action bar: [GO TO PAGE (if canJump)] | [ADD/EDIT NOTE] | [SHARE QR] | [DELETE]
    const bool canJump = !qr.bookPath.empty() && qr.spineIndex >= 0 && Storage.exists(qr.bookPath.c_str());
    std::vector<const char*> btnLabels;
    if (canJump) btnLabels.push_back("GO TO PAGE");
    btnLabels.push_back(hasAttachedNote ? "EDIT NOTE" : "ADD NOTE");
    btnLabels.push_back("SHARE QR");
    btnLabels.push_back("DELETE");

    const int nBtns = static_cast<int>(btnLabels.size());
    const int btnGap = isDxg ? 12 : 8;
    const int btnW = (innerW - btnGap * (nBtns - 1)) / nBtns;
    for (int i = 0; i < nBtns; ++i) {
      const int bx = leftX + i * (btnW + btnGap);
      const bool active = (detailBtn_ == i);
      const auto style = active ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
      const auto trunc = renderer.truncatedText(SMALL_FONT_ID, btnLabels[i], btnW - 8, style);
      const int tw = renderer.getTextWidth(SMALL_FONT_ID, trunc.c_str(), style);
      const int tx = bx + std::max(3, (btnW - tw) / 2);
      const int ty = btnY + std::max(0, (btnH - smallLH) / 2);
      if (active) {
        renderer.fillRect(bx, btnY, btnW, btnH, true);
        renderer.drawText(SMALL_FONT_ID, tx, ty, trunc.c_str(), false, EpdFontFamily::BOLD);
      } else {
        renderer.fillRect(bx, btnY, btnW, btnH, false);
        renderer.drawRect(bx, btnY, btnW, btnH, true);
        renderer.drawText(SMALL_FONT_ID, tx, ty, trunc.c_str(), true, EpdFontFamily::REGULAR);
      }
    }

    renderer.drawLine(leftX, footTop, rightX, footTop, true);
    const char* qHint = deleteConfirm_ ? "Confirm: Delete this highlight  ·  Back: Cancel"
                                       : "Left/Right: Action  ·  Confirm: Select  ·  Back: Return";
    renderer.drawText(SMALL_FONT_ID, leftX, footTop + (isDxg ? 10 : 7), qHint, true,
                      deleteConfirm_ ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
  } else if (activeTab_ == Tab::Notes && detailIndex_ >= 0 && detailIndex_ < static_cast<int>(notes_.size())) {
    const auto& note = notes_[detailIndex_];
    const std::string heading = note.bookTitle.empty() ? "General Note" : note.bookTitle;
    const auto titleLines = renderer.wrappedText(UI_12_FONT_ID, heading.c_str(), innerW, 2, EpdFontFamily::BOLD);
    for (const auto& tl : titleLines) {
      renderer.drawText(UI_12_FONT_ID, leftX, y, tl.c_str(), true, EpdFontFamily::BOLD);
      y += ui12LH + 2;
    }
    const std::string dateStr = formatShortDate(note.createdAt);
    if (!dateStr.empty()) {
      renderer.drawText(SMALL_FONT_ID, leftX, y + 2, dateStr.c_str(), true, EpdFontFamily::ITALIC);
      y += smallLH + 6;
    }
    y += isDxg ? 14 : 10;
    renderer.drawLine(leftX, y, rightX, y, true);
    y += isDxg ? 18 : 12;

    if (!note.quoteText.empty()) {
      const int quoteX = leftX + (isDxg ? 20 : 14);
      const int quoteW = rightX - quoteX;
      const auto qLines =
          renderer.wrappedText(SMALL_FONT_ID, note.quoteText.c_str(), quoteW, 3, EpdFontFamily::ITALIC);
      const int qTop = y;
      for (const auto& ql : qLines) {
        renderer.drawText(SMALL_FONT_ID, quoteX, y, ql.c_str(), true, EpdFontFamily::ITALIC);
        y += smallLH + 4;
      }
      renderer.fillRect(leftX, qTop, isDxg ? 4 : 3, std::max(smallLH, y - qTop - 2), true);
      y += isDxg ? 16 : 10;
    }

    const int maxLines = std::max(3, (footTop - y - 16) / (ui10LH + 6));
    const auto lines = wrapParagraphs(renderer, UI_10_FONT_ID, note.text, innerW, maxLines);
    for (const auto& l : lines) {
      if (!l.empty()) renderer.drawText(UI_10_FONT_ID, leftX, y, l.c_str());
      y += ui10LH + 6;
    }

    renderer.drawLine(leftX, footTop, rightX, footTop, true);
    const char* hint = deleteConfirm_ ? "Confirm: Delete this note  ·  Back: Cancel"
                                      : "Confirm: Edit  ·  Right: Share QR  ·  Left: Delete";
    renderer.drawText(SMALL_FONT_ID, leftX, footTop + (isDxg ? 10 : 7), hint, true,
                      deleteConfirm_ ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
  }
}

void NotebookActivity::renderQrShare(const Rect& content, int pageWidth, int pageHeight) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const bool isDxg = (pageHeight >= 1000);
  const int padX = isDxg ? 36 : 24;
  const int leftX = content.x + padX;
  const int rightX = content.x + content.width - padX;
  const int innerW = rightX - leftX;

  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
  const int ui10LH = renderer.getLineHeight(UI_10_FONT_ID);

  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight},
                 qrHeading_.empty() ? "Share Highlight" : qrHeading_.c_str(), nullptr, true);

  const int topY = metrics.topPadding + metrics.headerHeight + (isDxg ? 24 : 16);
  const int footH = smallLH + (isDxg ? 24 : 16);
  const int footTop = content.y + content.height - footH - (isDxg ? 10 : 6);

  // Reserve space below QR for scan prompt + book attribution.
  const int captionH = ui10LH + smallLH + (isDxg ? 36 : 24);
  const int qrAreaH = std::max(180, (footTop - captionH) - topY);
  const int framePad = isDxg ? 24 : 16;
  const int frameSide = std::min(innerW - (isDxg ? 80 : 40), qrAreaH);
  const int frameX = leftX + (innerW - frameSide) / 2;
  const int frameY = topY + std::max(0, (qrAreaH - frameSide) / 2);

  // Crisp paper frame with generous quiet zone so phone cameras lock onto the QR instantly.
  renderer.fillRect(frameX, frameY, frameSide, frameSide, false);
  renderer.drawRect(frameX, frameY, frameSide, frameSide, true);
  const Rect qrBounds{frameX + framePad, frameY + framePad, frameSide - framePad * 2, frameSide - framePad * 2};
  QrUtils::drawQrCode(renderer, qrBounds, qrPayload_);

  int capY = frameY + frameSide + (isDxg ? 22 : 14);
  const char* scanPrompt = "Plain-text QR  ·  Also saved in /notes/";
  const int spW = renderer.getTextWidth(UI_10_FONT_ID, scanPrompt, EpdFontFamily::BOLD);
  renderer.drawText(UI_10_FONT_ID, leftX + std::max(0, (innerW - spW) / 2), capY, scanPrompt, true,
                    EpdFontFamily::BOLD);
  capY += ui10LH + (isDxg ? 8 : 5);

  if (!qrPreview_.empty() && capY + smallLH < footTop - 4) {
    const auto trunc = renderer.truncatedText(SMALL_FONT_ID, qrPreview_.c_str(), innerW, EpdFontFamily::ITALIC);
    const int tw = renderer.getTextWidth(SMALL_FONT_ID, trunc.c_str(), EpdFontFamily::ITALIC);
    renderer.drawText(SMALL_FONT_ID, leftX + std::max(0, (innerW - tw) / 2), capY, trunc.c_str(), true,
                      EpdFontFamily::ITALIC);
  }

  renderer.drawLine(leftX, footTop, rightX, footTop, true);
  renderer.drawText(SMALL_FONT_ID, leftX, footTop + (isDxg ? 10 : 7), "Back / Confirm: Return");
}
