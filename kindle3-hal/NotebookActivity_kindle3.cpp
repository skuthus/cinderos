#include "NotebookActivity.h"

#include <ClippingStore.h>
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
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "MappedInputManager.h"
#include "RecentBooksStore.h"
#include "activities/ActivityManager.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/BookmarkFile.h"

extern ActivityManager activityManager;

namespace {

std::string sdRoot() {
  if (const char* p = std::getenv("CROSSPOINT_SIM_SD"); p && *p) return std::string(p);
  if (const char* p = std::getenv("CROSSPOINT_STORAGE_ROOT"); p && *p) return std::string(p);
  return "/mnt/us";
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

}  // namespace

NotebookActivity::NotebookActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, Tab initialTab,
                                   std::string activeBookPath, std::string activeBookTitle)
    : Activity("Notebook", renderer, mappedInput),
      activeTab_(initialTab),
      activeBookPath_(std::move(activeBookPath)),
      activeBookTitle_(std::move(activeBookTitle)) {}

void NotebookActivity::onEnter() {
  Activity::onEnter();
  inDetail_ = false;
  deleteConfirm_ = false;
  reloadAll();
  requestUpdate();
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
    for (const auto& bm : bms) {
      BookmarkRow row;
      row.bookPath = path;
      row.bookTitle = cleanTitle;
      if (!bm.name.empty()) {
        row.label = bm.name;
      } else if (!bm.summary.empty()) {
        row.label = bm.summary;
      } else {
        row.label = "Bookmark";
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
}

void NotebookActivity::loadQuotes() {
  quotes_.clear();
  std::set<std::string> dedupeKeys;

  // 1. Read all CrossPoint binary clipping stores (/.crosspoint/clippings/*.bin).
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
          const std::string key = displayTitle + "|" + txt.substr(0, 64);
          if (dedupeKeys.insert(key).second) {
            QuoteRow qr;
            qr.bookPath = storedPath;
            qr.bookTitle = displayTitle;
            qr.chapter = c.chapterTitle;
            qr.text = std::move(txt);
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
        std::string title = trimCopy(block[0]);
        // Strip UTF-8 BOM if present.
        if (title.size() >= 3 && static_cast<unsigned char>(title[0]) == 0xEF &&
            static_cast<unsigned char>(title[1]) == 0xBB && static_cast<unsigned char>(title[2]) == 0xBF) {
          title.erase(0, 3);
        }
        std::string body;
        for (size_t i = 2; i < block.size(); ++i) {
          std::string t = trimCopy(block[i]);
          if (t.empty()) continue;
          if (!body.empty()) body.push_back(' ');
          body += t;
        }
        if (!title.empty() && !body.empty()) {
          const std::string key = title + "|" + body.substr(0, 64);
          if (dedupeKeys.insert(key).second) {
            QuoteRow qr;
            qr.bookTitle = std::move(title);
            qr.text = std::move(body);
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
}

void NotebookActivity::loadNotes() { notes_ = kindle3::notes::loadAll(); }

int NotebookActivity::currentCount() const {
  switch (activeTab_) {
    case Tab::Bookmarks:
      return static_cast<int>(bookmarks_.size());
    case Tab::Quotes:
      return static_cast<int>(quotes_.size());
    case Tab::Notes:
      return static_cast<int>(notes_.size()) + 1;  // Row 0 is "+ New Note"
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
  const int listTop = metrics.topPadding + metrics.headerHeight + tabH + (isDxg ? 14 : 10);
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

void NotebookActivity::openNewNoteKeyboard() {
  std::string title = "New Note";
  if (!activeBookTitle_.empty()) {
    title = "Note: " + activeBookTitle_;
  }
  auto kb = makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, title, "", 240, InputType::Text);
  if (!kb) return;
  startActivityForResult(std::move(kb), [this](const ActivityResult& res) {
    if (!res.isCancelled) {
      const std::string text = trimCopy(std::get<KeyboardResult>(res.data).text);
      if (!text.empty()) {
        kindle3::notes::addNote(activeBookPath_, activeBookTitle_, text);
        loadNotes();
        sel_[static_cast<int>(Tab::Notes)] = 1;  // Focus newly created note
      }
    }
    requestUpdate();
  });
}

void NotebookActivity::openEditNoteKeyboard(const kindle3::notes::NoteEntry& note) {
  const uint64_t noteId = note.id;
  auto kb = makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, "Edit Note", note.text, 240, InputType::Text);
  if (!kb) return;
  startActivityForResult(std::move(kb), [this, noteId](const ActivityResult& res) {
    if (!res.isCancelled) {
      const std::string text = trimCopy(std::get<KeyboardResult>(res.data).text);
      if (!text.empty()) {
        kindle3::notes::updateNote(noteId, text);
        loadNotes();
      }
    }
    requestUpdate();
  });
}

void NotebookActivity::loop() {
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
      if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
        const std::string path = quotes_[detailIndex_].bookPath;
        if (!path.empty() && Storage.exists(path.c_str())) {
          activityManager.goToReader(path);
          return;
        }
        inDetail_ = false;
        requestUpdate();
      }
      return;
    }

    if (activeTab_ == Tab::Notes && detailIndex_ >= 0 && detailIndex_ < static_cast<int>(notes_.size())) {
      if (deleteConfirm_) {
        if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
          kindle3::notes::deleteNote(notes_[detailIndex_].id);
          loadNotes();
          deleteConfirm_ = false;
          inDetail_ = false;
          clampSelection(renderer.getScreenHeight());
          requestUpdate();
        }
        return;
      }
      if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
        openEditNoteKeyboard(notes_[detailIndex_]);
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

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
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
        const std::string path = bookmarks_[sel_[t]].bookPath;
        if (!path.empty() && Storage.exists(path.c_str())) {
          activityManager.goToReader(path);
          return;
        }
      } else if (activeTab_ == Tab::Quotes) {
        detailIndex_ = sel_[t];
        inDetail_ = true;
        requestUpdate();
        return;
      } else if (activeTab_ == Tab::Notes) {
        if (sel_[t] == 0) {
          openNewNoteKeyboard();
          return;
        }
        detailIndex_ = sel_[t] - 1;
        deleteConfirm_ = false;
        inDetail_ = true;
        requestUpdate();
        return;
      }
    }
  }
}

void NotebookActivity::render(RenderLock&&) {
  const Rect content = UITheme::getInstance().getContentArea(renderer);
  const int pageWidth = renderer.getScreenWidth();
  const int pageHeight = renderer.getScreenHeight();

  renderer.clearScreen();
  if (inDetail_) {
    renderDetail(content, pageWidth, pageHeight);
  } else {
    renderList(content, pageWidth, pageHeight);
  }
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
      "QUOTES (" + std::to_string(quotes_.size()) + ")",
      "NOTES (" + std::to_string(notes_.size()) + ")",
  };

  for (int i = 0; i < 3; ++i) {
    const int tx = leftX + i * (tabW + tabGap);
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

  // ---- List Body ----
  const int listTop = ruleY + (isDxg ? 10 : 6);
  const int footH = smallLH + (isDxg ? 24 : 16);
  const int footTop = content.y + content.height - footH - (isDxg ? 10 : 6);
  const int rowH = std::max(isDxg ? 86 : 66, ui10LH + smallLH + (isDxg ? 26 : 18));

  clampSelection(pageHeight);
  const int t = static_cast<int>(activeTab_);
  const int cnt = currentCount();
  const int vis = visibleRowCount(pageHeight);

  if (cnt == 0) {
    const char* emptyMsg = (activeTab_ == Tab::Bookmarks)
                               ? "No bookmarks saved yet.\nOpen a book and add a bookmark from the reader menu."
                               : "No quotes or highlights saved yet.\nHighlight a passage while reading to see it here.";
    UITheme::drawCenteredWrappedText(renderer, Rect{leftX + 20, listTop + 20, innerW - 40, footTop - listTop - 40},
                                     UI_10_FONT_ID, emptyMsg, 4, true, EpdFontFamily::ITALIC,
                                     UITheme::TextVerticalAlignment::CENTER);
  } else {
    for (int i = 0; i < vis; ++i) {
      const int idx = top_[t] + i;
      if (idx >= cnt) break;
      const int ry = listTop + i * rowH;
      if (ry + rowH > footTop) break;

      const bool focused = (sel_[t] == idx);
      if (focused) {
        renderer.drawRect(leftX, ry, innerW, rowH - 4, true);
        renderer.fillRect(leftX, ry, isDxg ? 6 : 5, rowH - 4, true);
      }

      const int tx = leftX + (isDxg ? 20 : 14);
      if (activeTab_ == Tab::Bookmarks) {
        const auto& bm = bookmarks_[idx];
        char pctBuf[16];
        std::snprintf(pctBuf, sizeof(pctBuf), "%d%%", bm.percent);
        const int pctW = renderer.getTextWidth(SMALL_FONT_ID, pctBuf, EpdFontFamily::BOLD);
        renderer.drawText(SMALL_FONT_ID, rightX - pctW - (isDxg ? 14 : 10), ry + (rowH - 4 - smallLH) / 2, pctBuf, true,
                          EpdFontFamily::BOLD);

        const int maxW = std::max(60, rightX - pctW - (isDxg ? 28 : 20) - tx);
        const int blockH = ui10LH + smallLH + 4;
        const int ty = ry + std::max(4, (rowH - 4 - blockH) / 2);
        const auto style = focused ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
        const auto lbl = renderer.truncatedText(UI_10_FONT_ID, bm.label.c_str(), maxW, style);
        const auto sub = renderer.truncatedText(SMALL_FONT_ID, bm.bookTitle.c_str(), maxW, EpdFontFamily::ITALIC);
        renderer.drawText(UI_10_FONT_ID, tx, ty, lbl.c_str(), true, style);
        renderer.drawText(SMALL_FONT_ID, tx, ty + ui10LH + 4, sub.c_str(), true, EpdFontFamily::ITALIC);
      } else if (activeTab_ == Tab::Quotes) {
        const auto& qr = quotes_[idx];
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
          // "+ New Note" action row
          const int ty = ry + std::max(4, (rowH - 4 - ui10LH) / 2);
          renderer.drawText(UI_10_FONT_ID, tx, ty, "+  New Note", true, EpdFontFamily::BOLD);
          const std::string ctx = activeBookTitle_.empty() ? "General note" : activeBookTitle_;
          const int maxCtxW = innerW / 2;
          const auto ctxStr = renderer.truncatedText(SMALL_FONT_ID, ctx.c_str(), maxCtxW, EpdFontFamily::ITALIC);
          const int cw = renderer.getTextWidth(SMALL_FONT_ID, ctxStr.c_str(), EpdFontFamily::ITALIC);
          renderer.drawText(SMALL_FONT_ID, rightX - cw - (isDxg ? 14 : 10), ry + (rowH - 4 - smallLH) / 2,
                            ctxStr.c_str(), true, EpdFontFamily::ITALIC);
        } else {
          const auto& note = notes_[idx - 1];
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
          const auto lbl = renderer.truncatedText(UI_10_FONT_ID, note.text.c_str(), maxW, style);
          const std::string subRaw = note.bookTitle.empty() ? "General" : note.bookTitle;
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
  renderer.drawText(SMALL_FONT_ID, leftX, footTextY, "Left/Right: Tab  ·  Back: Home");
  if (cnt > 0) {
    char posBuf[32];
    std::snprintf(posBuf, sizeof(posBuf), "%d / %d", sel_[t] + 1, cnt);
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

  const char* hdrTitle = (activeTab_ == Tab::Quotes) ? "Quote" : "Reading Note";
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
    if (!qr.chapter.empty()) {
      const auto ch = renderer.truncatedText(SMALL_FONT_ID, qr.chapter.c_str(), innerW, EpdFontFamily::ITALIC);
      renderer.drawText(SMALL_FONT_ID, leftX, y + 2, ch.c_str(), true, EpdFontFamily::ITALIC);
      y += smallLH + 6;
    }
    y += isDxg ? 14 : 10;
    renderer.drawLine(leftX, y, rightX, y, true);
    y += isDxg ? 20 : 14;

    // Editorial left-ruled blockquote
    const int quoteX = leftX + (isDxg ? 22 : 16);
    const int quoteW = rightX - quoteX;
    const int maxLines = std::max(3, (footTop - y - 16) / (ui10LH + 6));
    const auto lines = renderer.wrappedText(UI_10_FONT_ID, qr.text.c_str(), quoteW, maxLines, EpdFontFamily::REGULAR);
    const int blockTop = y;
    for (const auto& l : lines) {
      renderer.drawText(UI_10_FONT_ID, quoteX, y, l.c_str());
      y += ui10LH + 6;
    }
    renderer.fillRect(leftX, blockTop, isDxg ? 4 : 3, std::max(ui10LH, y - blockTop - 4), true);

    renderer.drawLine(leftX, footTop, rightX, footTop, true);
    const bool canOpen = !qr.bookPath.empty() && Storage.exists(qr.bookPath.c_str());
    renderer.drawText(SMALL_FONT_ID, leftX, footTop + (isDxg ? 10 : 7),
                      canOpen ? "Confirm: Open Book  ·  Back: Return" : "Back: Return");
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
    y += isDxg ? 20 : 14;

    const int maxLines = std::max(3, (footTop - y - 16) / (ui10LH + 6));
    const auto lines = renderer.wrappedText(UI_10_FONT_ID, note.text.c_str(), innerW, maxLines, EpdFontFamily::REGULAR);
    for (const auto& l : lines) {
      renderer.drawText(UI_10_FONT_ID, leftX, y, l.c_str());
      y += ui10LH + 6;
    }

    renderer.drawLine(leftX, footTop, rightX, footTop, true);
    const char* hint = deleteConfirm_ ? "Confirm: Delete this note  ·  Back: Cancel"
                                      : "Confirm: Edit  ·  Left: Delete  ·  Back: Return";
    renderer.drawText(SMALL_FONT_ID, leftX, footTop + (isDxg ? 10 : 7), hint, true,
                      deleteConfirm_ ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
  }
}
