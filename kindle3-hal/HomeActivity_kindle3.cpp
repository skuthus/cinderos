#include "activities/home/HomeActivity.h"

#include <Bitmap.h>
#include <Epub.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <HalGPIO.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <I18n.h>
#include <LibraryBuilder.h>
#include <LibraryIndexFile.h>
#include <Logging.h>
#include <Memory.h>
#include <Utf8.h>
#include <Xtc.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "HapticFeedback.h"
#include "Kindle3BookUnread.h"
#include "Kindle3FinishedBooks.h"
#include "Kindle3HiddenBooks.h"
#include "Kindle3NotesStore.h"
#include "Kindle3ReadingStats.h"
#include "KindleDeviceName.h"
#include "KindleTouch.h"
#include "MappedInputManager.h"
#include "NotebookActivity.h"
#include "OpdsServerStore.h"
#include "RecentBooksStore.h"
#include "components/OptionPopup.h"
#include "components/UITheme.h"
#include "components/themes/BaseTheme.h"
#include "fontIds.h"
#include "util/BookProgress.h"

namespace {

struct CinderHomeCache {
  kindle3::reading_stats::Summary stats{};
  kindle3::notes::BookAnnotationCounts heroCounts{};
  uint32_t libraryBookCount = 0;
  std::vector<int> recentProgress;  // aligned with HomeActivity::recentBooks
  bool valid = false;
};

CinderHomeCache gCinderHome;
OptionPopup gHomeBookPopup;

// Paperwhite touch: screen rect of every Editorial Home slot (slot == selectorIndex value),
// recorded while rendering so a tap selects and activates exactly what is drawn there.
// Kindle Keyboard 3 / DX builds have no touch and compile none of this.
kindle3::touch::HitList gCinderHits;
uint32_t gHomeHiddenGen = 0;
uint32_t gHomeFinishedGen = 0;

bool useCinderEditorialHome(const std::unique_ptr<CoverGridHomeUi>& coverGridUi) {
  return !coverGridUi && SETTINGS.uiTheme == CrossPointSettings::LYRA;
}

int cinderHeroCoverHeight(int pageHeight) { return (pageHeight >= 1500) ? 410 : ((pageHeight >= 1000) ? 276 : 184); }

int cinderLedgerHeight(const GfxRenderer& renderer, int pageHeight) {
  const bool isHiDpi = (pageHeight >= 1500);
  const bool isDxg = (pageHeight >= 1000);
  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
  const int ui12LH = renderer.getLineHeight(UI_12_FONT_ID);
  const int headPad = isHiDpi ? 18 : (isDxg ? 14 : 10);
  const int valGap = isHiDpi ? 18 : (isDxg ? 16 : 10);
  const int lblGap = isHiDpi ? 8 : (isDxg ? 6 : 3);
  const int botPad = isHiDpi ? 22 : (isDxg ? 14 : 10);
  const int naturalH = headPad + smallLH + valGap + ui12LH + lblGap + smallLH + botPad;
  return std::max(isHiDpi ? 204 : (isDxg ? 132 : 98), naturalH);
}

int cinderMiniCoverHeight(int pageHeight) { return (pageHeight >= 1500) ? 88 : ((pageHeight >= 1000) ? 66 : 52); }

int cinderMaxAlsoReading(int pageHeight) { return (pageHeight >= 1000) ? 6 : 5; }

struct CinderAlsoLayout {
  int alsoTop = 0;
  int listTop = 0;
  int navTop = 0;
  int rowH = 70;
  int maxRows = 0;
};

CinderAlsoLayout computeCinderAlsoLayout(const GfxRenderer& renderer, const Rect& content, int pageHeight) {
  const bool isHiDpi = (pageHeight >= 1500);
  const bool isDxg = (pageHeight >= 1000);
  const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
  const int ui10LH = renderer.getLineHeight(UI_10_FONT_ID);

  const int mastRuleY = isHiDpi ? 92 : (isDxg ? 68 : 50);
  const int heroY = mastRuleY + (isHiDpi ? 28 : (isDxg ? 24 : 14));
  const int heroCoverH = cinderHeroCoverHeight(pageHeight);
  const int heroPadV = isHiDpi ? 24 : (isDxg ? 20 : 14);
  const int heroH = heroCoverH + heroPadV * 2;
  const int ledgerTop = heroY + heroH + (isHiDpi ? 28 : (isDxg ? 24 : 14));
  const int ledgerH = cinderLedgerHeight(renderer, pageHeight);
  const int ledgerBot = ledgerTop + ledgerH;

  const int navH = isHiDpi ? 92 : (isDxg ? 68 : 54);
  const int navTop = content.y + content.height - navH - (isHiDpi ? 18 : (isDxg ? 14 : 10));

  const int alsoTop = ledgerBot + (isHiDpi ? 26 : (isDxg ? 22 : 14));
  const int listTop = alsoTop + smallLH + (isHiDpi ? 14 : (isDxg ? 12 : 8));
  const int avail = (navTop - (isHiDpi ? 16 : (isDxg ? 12 : 8))) - listTop;

  // Natural editorial row height that adapts safely to UI font size and fills down to the bottom bar.
  const int minTextRowH = ui10LH + smallLH + (isHiDpi ? 34 : (isDxg ? 28 : 20));
  const int targetRowH = std::max(isHiDpi ? 114 : (isDxg ? 88 : 68), minTextRowH);
  const int fitRows = (avail > 0) ? std::min(cinderMaxAlsoReading(pageHeight), avail / targetRowH) : 0;
  const int rowH = (fitRows > 0) ? std::min(isHiDpi ? 128 : (isDxg ? 98 : 76), avail / fitRows) : targetRowH;

  return {alsoTop, listTop, navTop, rowH, fitRows};
}

int cinderVisibleBookCount(const GfxRenderer& renderer, int totalRecentBooks) {
  if (totalRecentBooks <= 0) return 0;
  const Rect content = UITheme::getInstance().getContentArea(renderer);
  const auto lay = computeCinderAlsoLayout(renderer, content, renderer.getScreenHeight());
  return std::min(totalRecentBooks, 1 + lay.maxRows);
}

uint32_t readLibraryBookCountFast() {
  library::LibraryIndexFile idx;
  if (!idx.open(library::libraryIndexPath())) return 0;
  uint32_t cnt = idx.bookCount();
  if (kindle3::hidden_books::isFilteringActive() && cnt > 0) {
    uint32_t visible = 0;
    library::ClixRecord rec{};
    std::string path;
    for (uint16_t ord = 0; ord < cnt; ++ord) {
      if (idx.readRecord(ord, rec) && idx.readPath(rec, path)) {
        if (kindle3::hidden_books::isVisible(path)) ++visible;
      } else {
        ++visible;
      }
    }
    cnt = visible;
  }
  idx.close();
  return cnt;
}

void refreshCinderHomeCache(const std::vector<RecentBook>& recentBooks) {
  gCinderHome.stats = kindle3::reading_stats::getSummary();
  gCinderHome.libraryBookCount = readLibraryBookCountFast();
  gCinderHome.recentProgress.clear();
  gCinderHome.recentProgress.reserve(recentBooks.size());
  for (const auto& b : recentBooks) {
    gCinderHome.recentProgress.push_back(loadBookProgress(b.path));
  }
  gCinderHome.heroCounts =
      recentBooks.empty() ? kindle3::notes::BookAnnotationCounts{} : kindle3::notes::countForBook(recentBooks[0].path);
  gCinderHome.valid = true;
}

std::string formatHeaderDate() {
  const std::time_t now = std::time(nullptr);
  if (now < 1577836800) return "";
  struct tm lt {};
  localtime_r(&now, &lt);
  char buf[32];
  std::strftime(buf, sizeof(buf), "%a, %b %e", &lt);
  // Collapse double-space for single-digit day ("%b %e" -> "Nov  5").
  std::string out;
  bool prevSpace = false;
  for (const char* p = buf; *p; ++p) {
    if (*p == ' ') {
      if (!prevSpace) out.push_back(' ');
      prevSpace = true;
    } else {
      out.push_back(*p);
      prevSpace = false;
    }
  }
  return out;
}

std::string formatHeaderClock() {
  const std::time_t now = std::time(nullptr);
  if (now < 1577836800) return "";
  struct tm lt {};
  localtime_r(&now, &lt);
  char buf[16];
  if (SETTINGS.clockFormat == 0) {
    std::snprintf(buf, sizeof(buf), "%02d:%02d", lt.tm_hour, lt.tm_min);
  } else {
    int h = lt.tm_hour % 12;
    if (h == 0) h = 12;
    std::snprintf(buf, sizeof(buf), "%d:%02d %s", h, lt.tm_min, lt.tm_hour >= 12 ? "PM" : "AM");
  }
  return std::string(buf);
}

void drawEditorialCoverSlot(const GfxRenderer& renderer, const RecentBook& book, Rect slot, int thumbHeight,
                            bool drawTitleFallback) {
  // Always draw crisp paper fill + 1px editorial border first.
  renderer.fillRect(slot.x, slot.y, slot.width, slot.height, false);
  bool drawn = false;
  if (!book.coverBmpPath.empty()) {
    const std::string path = UITheme::getCoverThumbPath(book.coverBmpPath, thumbHeight);
    HalFile f;
    if (Storage.openFileForRead("HOM", path, f)) {
      Bitmap bmp(f, true);
      if (bmp.parseHeaders() == BmpReaderError::Ok) {
        drawn = BaseTheme::drawCoverThumbFill(renderer, bmp, slot);
      }
      f.close();
    }
  }
  if (!drawn) {
    // Clean editorial typographic cover placeholder (crisp paper + double frame).
    if (slot.width >= 60 && slot.height >= 80) {
      renderer.drawRect(slot.x + 6, slot.y + 6, slot.width - 12, slot.height - 12, true);
      if (drawTitleFallback && !book.title.empty()) {
        UITheme::drawCenteredWrappedText(renderer,
                                         Rect{slot.x + 12, slot.y + 16, slot.width - 24, slot.height - 32},
                                         SMALL_FONT_ID, book.title.c_str(), 4, true, EpdFontFamily::BOLD,
                                         UITheme::TextVerticalAlignment::CENTER);
      }
    } else if (!book.title.empty()) {
      renderer.drawRect(slot.x + 3, slot.y + 3, slot.width - 6, slot.height - 6, true);
      char mono[2] = {book.title[0], '\0'};
      const int cw = renderer.getTextWidth(SMALL_FONT_ID, mono, EpdFontFamily::BOLD);
      const int ch = renderer.getLineHeight(SMALL_FONT_ID);
      renderer.drawText(SMALL_FONT_ID, slot.x + (slot.width - cw) / 2, slot.y + (slot.height - ch) / 2, mono, true,
                        EpdFontFamily::BOLD);
    }
  }
  renderer.drawRect(slot.x, slot.y, slot.width, slot.height, true);
}

// Crisp solid black charging bolt (drawn cleanly beside the battery, never cracking its body).
void drawChargingBoltIcon(const GfxRenderer& renderer, int x, int y, int w, int h) {
  const int midY = y + h / 2;
  const int upperX[3] = {x + (w * 68) / 100, x + w, x + (w * 20) / 100};
  const int upperY[3] = {y, y, midY + 1};
  renderer.fillPolygon(upperX, upperY, 3, true);
  // Crisp horizontal bridge
  renderer.fillRect(x + (w * 15) / 100, midY - 1, (w * 72) / 100, 3, true);
  const int lowerX[3] = {x + (w * 85) / 100, x + (w * 32) / 100, x};
  const int lowerY[3] = {midY - 1, y + h, y + h};
  renderer.fillPolygon(lowerX, lowerY, 3, true);
}

// Clean editorial battery icon (wide proportional fill + solid right terminal nub).
void drawCinderBattery(const GfxRenderer& renderer, int x, int y, int w, int h, uint16_t pct) {
  const int bodyW = w - 3;
  // Crisp rectangular battery shell
  renderer.drawRect(x, y, bodyW, h, true);
  // Solid positive terminal nub on right
  const int nubH = std::max(4, h - 6);
  const int nubY = y + (h - nubH) / 2;
  renderer.fillRect(x + bodyW, nubY, 3, nubH, true);
  // Proportional fill inside with 2px breathing inset
  const int maxFill = bodyW - 4;
  const int fillH = h - 4;
  if (maxFill > 0 && fillH > 0) {
    const uint16_t clamped = std::min<uint16_t>(pct, 100);
    int fillW = (static_cast<int>(clamped) * maxFill + 50) / 100;
    if (clamped > 0 && fillW < 1) fillW = 1;
    if (fillW > maxFill) fillW = maxFill;
    if (fillW > 0) {
      renderer.fillRect(x + 2, y + 2, fillW, fillH, true);
    }
  }
}

// Mini bookmark ribbon icon (notched bottom).
void drawMiniBookmarkIcon(const GfxRenderer& renderer, int x, int y, int w, int h) {
  const int midX = x + w / 2;
  const int notchY = y + h - std::max(3, h / 3);
  renderer.drawLine(x, y, x + w - 1, y, true);
  renderer.drawLine(x, y, x, y + h - 1, true);
  renderer.drawLine(x + w - 1, y, x + w - 1, y + h - 1, true);
  renderer.drawLine(x, y + h - 1, midX, notchY, true);
  renderer.drawLine(x + w - 1, y + h - 1, midX, notchY, true);
  // Subtle top bar accent
  renderer.drawLine(x + 1, y + 1, x + w - 2, y + 1, true);
}

// Mini highlight / quotation icon (two bold editorial quote marks).
void drawMiniQuoteIcon(const GfxRenderer& renderer, int x, int y, int w, int h) {
  const int colW = std::max(3, (w - 3) / 2);
  const int boxH = std::max(4, h / 2);
  const int topY = y + std::max(1, (h - (boxH + 3)) / 2);
  for (int q = 0; q < 2; ++q) {
    const int qx = x + q * (colW + 3);
    renderer.fillRect(qx, topY, colW, boxH, true);
    // Tail curve down-left
    renderer.drawLine(qx + colW - 1, topY + boxH, qx + 1, topY + boxH + 3, true);
    renderer.drawLine(qx + colW - 2, topY + boxH, qx, topY + boxH + 3, true);
  }
}

// Mini note card icon (clean page outline with 3 ruled text lines).
void drawMiniNoteIcon(const GfxRenderer& renderer, int x, int y, int w, int h) {
  renderer.drawRect(x, y, w, h, true);
  const int lineX1 = x + 2;
  const int lineX2 = x + w - 3;
  if (lineX2 > lineX1) {
    const int y1 = y + std::max(3, h / 4);
    const int y2 = y + h / 2;
    const int y3 = y + std::min(h - 3, (h * 3) / 4);
    renderer.drawLine(lineX1, y1, lineX2, y1, true);
    renderer.drawLine(lineX1, y2, lineX2, y2, true);
    renderer.drawLine(lineX1, y3, lineX1 + (lineX2 - lineX1) * 2 / 3, y3, true);
  }
}

struct BottomNavEntry {
  const char* label;
  HomeMenuItem item;
  bool showCount;
  bool isNotebook;
};

std::vector<BottomNavEntry> buildCinderBottomNav(HomeMenuItem slot) {
  std::vector<BottomNavEntry> nav;
  nav.push_back({"LIBRARY", HomeMenuItem::LIBRARY, true, false});
  nav.push_back({"NOTEBOOK", HomeMenuItem::NONE, false, true});
  if (slot == HomeMenuItem::PLUGINS) {
    nav.push_back({"PLUGINS", HomeMenuItem::PLUGINS, false, false});
  } else if (slot == HomeMenuItem::OPDS_BROWSER) {
    nav.push_back({"OPDS", HomeMenuItem::OPDS_BROWSER, false, false});
  }
  nav.push_back({"SETTINGS", HomeMenuItem::SETTINGS_MENU, false, false});
  return nav;
}

int cinderMenuItemToNavIndex(HomeMenuItem item, const std::vector<BottomNavEntry>& nav) {
  for (size_t i = 0; i < nav.size(); ++i) {
    if (nav[i].item == item) return static_cast<int>(i);
  }
  return 0;
}

}  // namespace

int HomeActivity::getMenuItemCount() const {
  if (useCinderEditorialHome(coverGridUi)) {
    const int shownBooks = cinderVisibleBookCount(renderer, static_cast<int>(recentBooks.size()));
    const auto nav = buildCinderBottomNav(slotItem());
    return shownBooks + 1 + static_cast<int>(nav.size());  // +1 for interactive Ledger band
  }
  int count = 4;  // File Browser, Library, File transfer, Settings
  if (!recentBooks.empty()) {
    count += static_cast<int>(recentBooks.size());
  }
  if (slotItem() != HomeMenuItem::NONE) {
    count++;
  }
  return count;
}

void HomeActivity::loadRecentBooks(int maxBooks) {
  recentBooks.clear();
  const auto& books = RECENT_BOOKS.getBooks();
  recentBooks.reserve(coverGridUi ? maxBooks : std::min(static_cast<int>(books.size()), maxBooks));

  for (const RecentBook& book : books) {
    if (static_cast<int>(recentBooks.size()) >= maxBooks) {
      break;
    }
    if (RecentBooksStore::isMissing(book)) {
      continue;
    }
    if (!kindle3::hidden_books::isVisible(book.path)) {
      continue;
    }
    if (kindle3::finished_books::isFinished(book.path)) {
      continue;
    }
    recentBooks.push_back(book);
  }
}

void HomeActivity::fillCoverGridFromLibrary() {
  if (recentBooks.size() >= CoverGridHomeUi::MAX_BOOKS) return;
  struct LibraryReader {
    library::LibraryIndexFile index;
    library::ClixRecord record;
  };
  auto reader = makeUniqueNoThrow<LibraryReader>();
  if (!reader) {
    LOG_ERR("HOME", "OOM: library index");
    return;
  }
  auto& index = reader->index;
  auto& record = reader->record;
  if (!index.open(library::libraryIndexPath())) {
    index.close();
    GUI.drawPopup(renderer, tr(STR_LIBRARY_REBUILDING));
    library::BuildStats stats;
    if (!library::buildLibraryIndex("/", stats, SETTINGS.libraryUseMetadata != 0) ||
        !index.open(library::libraryIndexPath())) {
      LOG_ERR("HOME", "Cannot populate cover grid from library");
      return;
    }
  }
  for (uint16_t row = 0; row < index.bookCount() && recentBooks.size() < CoverGridHomeUi::MAX_BOOKS; ++row) {
    RecentBook book;
    if (!index.readRecord(index.ordinalForRow(library::SortOrder::RecentDesc, row), record) ||
        !index.readPath(record, book.path))
      continue;
    if (std::any_of(recentBooks.begin(), recentBooks.end(),
                    [&](const RecentBook& existing) { return existing.path == book.path; }) ||
        RecentBooksStore::isMissing(book) || !kindle3::hidden_books::isVisible(book.path) ||
        kindle3::finished_books::isFinished(book.path))
      continue;
    if (!index.readTitle(record, book.title) && !index.readName(record, book.title)) continue;
    index.readAuthor(record, book.author);
    if (index.ioFailed()) break;
    recentBooks.push_back(std::move(book));
  }
}

void HomeActivity::resolveGridCoverPaths() {
  for (auto& book : recentBooks) {
    if (!book.coverBmpPath.empty()) continue;
    if (FsHelpers::hasReflowableBookExtension(book.path)) {
      auto epub = makeUniqueNoThrow<Epub>(book.path, "/.crosspoint");
      if (!epub) continue;
      book.coverBmpPath = epub->getThumbBmpPath();
    } else if (FsHelpers::hasXtcExtension(book.path)) {
      auto xtc = makeUniqueNoThrow<Xtc>(book.path, "/.crosspoint");
      if (!xtc) continue;
      book.coverBmpPath = xtc->getThumbBmpPath();
    }
  }
}

void HomeActivity::loadGridCover(RecentBook& book, int height, bool& showingLoading, Rect& popupRect) {
  if (!book.coverBmpPath.empty() && Storage.exists(UITheme::getCoverThumbPath(book.coverBmpPath, height).c_str()))
    return;
  if (FsHelpers::hasReflowableBookExtension(book.path)) {
    auto epub = makeUniqueNoThrow<Epub>(book.path, "/.crosspoint");
    if (!epub) return;
    book.coverBmpPath = epub->getThumbBmpPath();
    if (Storage.exists(epub->getThumbBmpPath(height).c_str())) return;
    if (!showingLoading) {
      showingLoading = true;
      popupRect = GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
      GUI.fillPopupProgress(renderer, popupRect, 0);
    }
    if (epub->generateThumbBmpFromSource(height)) {
      return;
    }
  } else if (FsHelpers::hasXtcExtension(book.path)) {
    auto xtc = makeUniqueNoThrow<Xtc>(book.path, "/.crosspoint");
    if (!xtc) return;
    book.coverBmpPath = xtc->getThumbBmpPath();
    if (Storage.exists(xtc->getThumbBmpPath(height).c_str())) return;
    if (!showingLoading) {
      showingLoading = true;
      popupRect = GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
      GUI.fillPopupProgress(renderer, popupRect, 0);
    }
    if (xtc->load() && xtc->generateThumbBmp(height)) {
      return;
    }
  }
  book.coverBmpPath.clear();
}

void HomeActivity::loadRecentCovers(int coverHeight) {
  recentsLoading = true;
  bool showingLoading = false;
  Rect popupRect;

  const bool editorial = useCinderEditorialHome(coverGridUi);
  const bool isDxg = (renderer.getScreenHeight() >= 1000);
  const int miniHeight = cinderMiniCoverHeight(renderer.getScreenHeight());

  int progress = 0;
  for (size_t idx = 0; idx < recentBooks.size(); ++idx) {
    if (editorial && idx > 0) {
      progress++;
      continue;
    }
    RecentBook& book = recentBooks[idx];
    const int thumbHeight =
        coverGridUi ? coverGridUi->thumbHeightFor() : (editorial && idx > 0 ? miniHeight : coverHeight);
    if (coverGridUi) {
      loadGridCover(book, thumbHeight, showingLoading, popupRect);
      ++progress;
      if (showingLoading && !recentBooks.empty()) {
        GUI.fillPopupProgress(renderer, popupRect, progress * 100 / static_cast<int>(recentBooks.size()));
      }
      continue;
    }
    if (!book.coverBmpPath.empty()) {
      std::string coverPath = UITheme::getCoverThumbPath(book.coverBmpPath, thumbHeight);
      if (!Storage.exists(coverPath.c_str())) {
        if (FsHelpers::hasReflowableBookExtension(book.path)) {
          Epub epub(book.path, "/.crosspoint");
          const bool cacheLoaded = epub.load(false, true);
          if (!showingLoading) {
            showingLoading = true;
            popupRect = GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
          }
          if (!recentBooks.empty()) {
            GUI.fillPopupProgress(renderer, popupRect,
                                  10 + progress * (90 / static_cast<int>(recentBooks.size())));
          }
          bool success =
              cacheLoaded ? epub.generateThumbBmp(thumbHeight) : epub.generateThumbBmpFromSource(thumbHeight);
          if (!success) {
            RECENT_BOOKS.updateBook(book.path, book.title, book.author, "");
            book.coverBmpPath = "";
          }
          coverRendered = false;
          requestUpdate();
        } else if (FsHelpers::hasXtcExtension(book.path)) {
          Xtc xtc(book.path, "/.crosspoint");
          if (xtc.load()) {
            if (!showingLoading) {
              showingLoading = true;
              popupRect = GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
            }
            if (!recentBooks.empty()) {
              GUI.fillPopupProgress(renderer, popupRect,
                                    10 + progress * (90 / static_cast<int>(recentBooks.size())));
            }
            bool success = xtc.generateThumbBmp(thumbHeight);
            if (!success) {
              RECENT_BOOKS.updateBook(book.path, book.title, book.author, "");
              book.coverBmpPath = "";
            }
            coverRendered = false;
            requestUpdate();
          }
        }
      }
    }
    progress++;
  }

  recentsLoaded = true;
  recentsLoading = false;
}

void HomeActivity::onEnter() {
  Activity::onEnter();
  gHomeBookPopup.dismiss();
  gHomeHiddenGen = kindle3::hidden_books::generation();
  gHomeFinishedGen = kindle3::finished_books::generation();

  hasOpdsServers = OPDS_STORE.hasServers();
  hasPlugins = SETTINGS.pluginsEnabled != 0;

  const auto& metrics = UITheme::getInstance().getMetrics();
  if (UITheme::getInstance().hasCoverGridHome()) {
    coverGridUi = makeUniqueNoThrow<CoverGridHomeUi>(renderer);
    if (!coverGridUi) LOG_ERR("HOME", "OOM: cover grid UI; using standard home");
  }

  const bool editorial = useCinderEditorialHome(coverGridUi);
  const int maxRecents = coverGridUi ? CoverGridHomeUi::MAX_BOOKS
                                     : (editorial ? (1 + cinderMaxAlsoReading(renderer.getScreenHeight()))
                                                  : metrics.homeRecentBooksCount);
  loadRecentBooks(maxRecents);
  hasContinueReading = !recentBooks.empty();

  if (coverGridUi) {
    fillCoverGridFromLibrary();
    resolveGridCoverPaths();
    const HomeMenuItem slot = slotItem();
    coverGridUi->begin(recentBooks,
                       slot == HomeMenuItem::PLUGINS        ? CoverGridHomeUi::SlotTab::PLUGINS
                       : slot == HomeMenuItem::OPDS_BROWSER ? CoverGridHomeUi::SlotTab::OPDS
                                                            : CoverGridHomeUi::SlotTab::NONE,
                       hasContinueReading);
  } else if (editorial) {
    resolveGridCoverPaths();
    refreshCinderHomeCache(recentBooks);
    if (hasContinueReading) {
      continueReadingProgress = gCinderHome.recentProgress.empty() ? -1 : gCinderHome.recentProgress[0];
    }
  } else if (hasContinueReading &&
             (SETTINGS.uiTheme == CrossPointSettings::LYRA || SETTINGS.uiTheme == CrossPointSettings::COVER_GRID)) {
    continueReadingProgress = loadBookProgress(recentBooks.front().path);
  }

  const auto base = static_cast<int>(recentBooks.size());
  if (editorial) {
    const int shownBooks = cinderVisibleBookCount(renderer, base);
    const int navBase = shownBooks + 1;
    const auto nav = buildCinderBottomNav(slotItem());
    if (initialMenuItem == HomeMenuItem::NONE) {
      selectorIndex = (shownBooks > 0) ? 0 : navBase;
    } else {
      selectorIndex = navBase + cinderMenuItemToNavIndex(initialMenuItem, nav);
    }
  } else {
    selectorIndex = initialMenuItem == HomeMenuItem::NONE ? 0 : base + menuItemToIndex(initialMenuItem, slotItem());
  }

  requestUpdate();
}

void HomeActivity::onExit() {
  gHomeBookPopup.dismiss();
  Activity::onExit();
  coverGridUi.reset();
  freeCoverBuffer();
}

bool HomeActivity::storeCoverBuffer() {
  if (coverRectW <= 0 || coverRectH <= 0) return false;
  freeCoverBuffer();
  const size_t needed = renderer.getRegionByteSize(coverRectX, coverRectY, coverRectW, coverRectH);
  if (needed == 0) return false;
  coverBuffer = static_cast<uint8_t*>(malloc(needed));
  if (!coverBuffer) return false;
  coverBufferSize = needed;
  coverBufferInverted = display.isInverted();
  if (!renderer.copyRegionToBuffer(coverRectX, coverRectY, coverRectW, coverRectH, coverBuffer, coverBufferSize)) {
    free(coverBuffer);
    coverBuffer = nullptr;
    coverBufferSize = 0;
    return false;
  }
  return true;
}

bool HomeActivity::restoreCoverBuffer() {
  if (!coverBuffer || coverRectW <= 0 || coverRectH <= 0) return false;
  return renderer.copyBufferToRegion(coverRectX, coverRectY, coverRectW, coverRectH, coverBuffer, coverBufferSize);
}

void HomeActivity::freeCoverBuffer() {
  if (coverBuffer) {
    free(coverBuffer);
    coverBuffer = nullptr;
  }
  coverBufferSize = 0;
  coverBufferStored = false;
}

void HomeActivity::loop() {
  if (gHomeBookPopup.handleInput(mappedInput, [this] { requestUpdate(); })) {
    return;
  }

  // Instantly refresh Home when books are hidden/unhidden, finished, or Shift+H reveal is toggled.
  const uint32_t curHiddenGen = kindle3::hidden_books::generation();
  const uint32_t curFinishedGen = kindle3::finished_books::generation();
  if (gHomeHiddenGen != curHiddenGen || gHomeFinishedGen != curFinishedGen) {
    gHomeHiddenGen = curHiddenGen;
    gHomeFinishedGen = curFinishedGen;
    const auto& m = UITheme::getInstance().getMetrics();
    const bool editorial = useCinderEditorialHome(coverGridUi);
    const int maxRecents = coverGridUi ? CoverGridHomeUi::MAX_BOOKS
                                       : (editorial ? (1 + cinderMaxAlsoReading(renderer.getScreenHeight()))
                                                    : m.homeRecentBooksCount);
    loadRecentBooks(maxRecents);
    hasContinueReading = !recentBooks.empty();
    if (coverGridUi) {
      fillCoverGridFromLibrary();
    }
    resolveGridCoverPaths();
    if (editorial) {
      refreshCinderHomeCache(recentBooks);
      continueReadingProgress =
          (hasContinueReading && !gCinderHome.recentProgress.empty()) ? gCinderHome.recentProgress[0] : -1;
      const int shownBooks = cinderVisibleBookCount(renderer, static_cast<int>(recentBooks.size()));
      const int totalSlots = shownBooks + 1 + static_cast<int>(buildCinderBottomNav(slotItem()).size());
      if (selectorIndex >= totalSlots) selectorIndex = std::max(0, totalSlots - 1);
      if (shownBooks == 0 && selectorIndex == 0) selectorIndex = 1;  // land cleanly on Library if all hidden
    } else {
      const int totalSlots = getMenuItemCount();
      if (selectorIndex >= totalSlots) selectorIndex = std::max(0, totalSlots - 1);
    }
    recentsLoaded = false;
    recentsLoading = false;
    coverRendered = false;
    requestUpdate();
    return;
  }

  const int menuCount = getMenuItemCount();
  const auto& metrics = UITheme::getInstance().getMetrics();

  // ---- Cinder Editorial Home: intuitive 2D D-pad (Hero -> Ledger -> In Progress -> Bottom Bar) ----
  if (useCinderEditorialHome(coverGridUi)) {
    const int bookCount = cinderVisibleBookCount(renderer, static_cast<int>(recentBooks.size()));
    const int ledgerIdx = (bookCount > 0) ? 1 : 0;
    const int navBase = bookCount + 1;
    const auto nav = buildCinderBottomNav(slotItem());
    const int navCount = static_cast<int>(nav.size());

    bool touchBookOptions = false;
#ifdef KINDLE_PW1_NATIVE
    {
      int tx = 0, ty = 0;
      if (mappedInput.wasScreenLongPress(tx, ty)) {
        const int slot = gCinderHits.at(tx, ty);
        const bool isBookSlot = (bookCount > 0 && slot == 0) || (slot > ledgerIdx && slot < navBase);
        if (isBookSlot) {
          selectorIndex = slot;
          touchBookOptions = true;
        }
      }
    }
#endif

    int focusedBookIdx = -1;
    if (bookCount > 0 && selectorIndex == 0) {
      focusedBookIdx = 0;
    } else if (bookCount > 1 && selectorIndex > ledgerIdx && selectorIndex < navBase) {
      const int bi = selectorIndex - 1;
      if (bi >= 1 && bi < bookCount) focusedBookIdx = bi;
    }

    if (focusedBookIdx >= 0 &&
        (touchBookOptions || mappedInput.wasReleased(MappedInputManager::Button::Power) ||
         mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, 750))) {
      const std::string targetPath = recentBooks[focusedBookIdx].path;
      const std::string targetTitle = recentBooks[focusedBookIdx].title;
      const bool alreadyHidden = kindle3::hidden_books::isHidden(targetPath);
      const char* opts[] = {"Open Book", "Mark as Finished", "Mark as Unread",
                            alreadyHidden ? "Unhide Book" : "Hide Book", "Cancel"};
      gHomeBookPopup.show("Book Options", targetTitle.c_str(), opts, 5, 0,
                          [this, targetPath, alreadyHidden](int idx) {
                            if (idx == 0) {
                              onRecentBookSelected(targetPath);
                            } else if (idx == 1) {
                              kindle3::finished_books::markFinished(targetPath);
                              gHomeFinishedGen = 0;
                              requestUpdate();
                            } else if (idx == 2) {
                              kindle3::book_unread::markAsUnread(targetPath);
                              // Force Home reload on next loop tick so the book disappears immediately from In Progress.
                              gHomeHiddenGen = 0;
                              requestUpdate();
                            } else if (idx == 3) {
                              if (alreadyHidden) {
                                kindle3::hidden_books::unhide(targetPath);
                              } else {
                                kindle3::hidden_books::hide(targetPath);
                              }
                            }
                          });
      requestUpdate();
      return;
    }

    auto activateCinderSelection = [this, bookCount, ledgerIdx, navBase, &nav] {
      if (selectorIndex == ledgerIdx) {
        kindle3::reading_stats::cyclePeriod(+1);
        gCinderHome.stats = kindle3::reading_stats::getSummary();
        requestUpdate();
        return;
      }
      if (bookCount > 0 && selectorIndex == 0) {
        onRecentBookSelected(recentBooks[0].path);
        return;
      }
      if (bookCount > 1 && selectorIndex > ledgerIdx && selectorIndex < navBase) {
        const int bookIdx = selectorIndex - 1;  // shift past Ledger slot
        if (bookIdx >= 1 && bookIdx < bookCount) {
          onRecentBookSelected(recentBooks[bookIdx].path);
        }
        return;
      }
      const int navIdx = selectorIndex - navBase;
      if (navIdx < 0 || navIdx >= static_cast<int>(nav.size())) return;
      if (nav[navIdx].isNotebook) {
        const std::string bPath = recentBooks.empty() ? std::string{} : recentBooks[0].path;
        const std::string bTitle = recentBooks.empty() ? std::string{} : recentBooks[0].title;
        auto nb = makeUniqueNoThrow<NotebookActivity>(renderer, mappedInput, NotebookActivity::Tab::Bookmarks, bPath,
                                                      bTitle);
        if (nb) {
          startActivityForResult(std::move(nb), [this](const ActivityResult&) {
            gCinderHome.valid = false;
            requestUpdate();
          });
        }
        return;
      }
      switch (nav[navIdx].item) {
        case HomeMenuItem::LIBRARY:
          onLibraryOpen();
          break;
        case HomeMenuItem::FILE_BROWSER:
          onFileBrowserOpen();
          break;
        case HomeMenuItem::PLUGINS:
          onPluginsOpen();
          break;
        case HomeMenuItem::OPDS_BROWSER:
          onOpdsBrowserOpen();
          break;
        case HomeMenuItem::SETTINGS_MENU:
          onSettingsOpen();
          break;
        default:
          break;
      }
    };

    if (mappedInput.wasReleased(MappedInputManager::Button::Back) && hasContinueReading && !recentBooks.empty()) {
      onRecentBookSelected(recentBooks[0].path);
      return;
    }

#ifdef KINDLE_PW1_NATIVE
    {
      int tx = 0, ty = 0;
      if (mappedInput.wasScreenTapped(tx, ty)) {
        const int slot = gCinderHits.at(tx, ty);
        if (slot >= 0) {
          selectorIndex = slot;
          requestUpdate();
          activateCinderSelection();
          return;
        }
      }
    }
#endif

    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      activateCinderSelection();
      return;
    }

    // Down: Hero -> Ledger -> In Progress -> Bottom Bar (Library); wrap from Bottom Bar -> top.
    buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Down}, [this, navBase] {
      if (selectorIndex < navBase) {
        selectorIndex += 1;  // navBase lands on first bottom-bar tab (Library)
      } else {
        selectorIndex = 0;   // wrap back to top (Hero or Ledger)
      }
      requestUpdate();
    });

    // Up: Bottom Bar -> last In Progress / Ledger -> Hero; wrap from top -> Bottom Bar (Library).
    buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Up}, [this, navBase] {
      if (selectorIndex == 0) {
        selectorIndex = navBase;
      } else if (selectorIndex >= navBase) {
        selectorIndex = navBase - 1;
      } else {
        selectorIndex -= 1;
      }
      requestUpdate();
    });

    // Right: cycle Ledger period when Ledger focused, otherwise cycle Bottom Bar tabs.
    buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Right}, [this, ledgerIdx, navBase, navCount] {
      if (selectorIndex == ledgerIdx) {
        kindle3::reading_stats::cyclePeriod(+1);
        gCinderHome.stats = kindle3::reading_stats::getSummary();
        requestUpdate();
        return;
      }
      if (navCount <= 0) return;
      if (selectorIndex < navBase) {
        selectorIndex = navBase;
      } else {
        const int navIdx = (selectorIndex - navBase + 1) % navCount;
        selectorIndex = navBase + navIdx;
      }
      requestUpdate();
    });

    // Left: cycle Ledger period backward when Ledger focused, otherwise cycle Bottom Bar tabs backward.
    buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Left}, [this, ledgerIdx, navBase, navCount] {
      if (selectorIndex == ledgerIdx) {
        kindle3::reading_stats::cyclePeriod(-1);
        gCinderHome.stats = kindle3::reading_stats::getSummary();
        requestUpdate();
        return;
      }
      if (navCount <= 0) return;
      if (selectorIndex < navBase) {
        selectorIndex = navBase + navCount - 1;
      } else {
        const int navIdx = (selectorIndex - navBase + navCount - 1) % navCount;
        selectorIndex = navBase + navIdx;
      }
      requestUpdate();
    });

    return;
  }

  // ---- Upstream fallback path for non-Cinder themes (Classic, RoundedRaff, Lyra 3 Covers, Cover Grid) ----
  auto activateSelection = [this] {
    if (selectorIndex < static_cast<int>(recentBooks.size())) {
      onRecentBookSelected(recentBooks[selectorIndex].path);
      return;
    }
    const int menuIndex = selectorIndex - static_cast<int>(recentBooks.size());
    switch (indexToMenuItem(menuIndex, slotItem())) {
      case HomeMenuItem::FILE_BROWSER:
        onFileBrowserOpen();
        break;
      case HomeMenuItem::LIBRARY:
        onLibraryOpen();
        break;
      case HomeMenuItem::PLUGINS:
        onPluginsOpen();
        break;
      case HomeMenuItem::OPDS_BROWSER:
        onOpdsBrowserOpen();
        break;
      case HomeMenuItem::FILE_TRANSFER:
        onFileTransferOpen();
        break;
      case HomeMenuItem::SETTINGS_MENU:
        onSettingsOpen();
        break;
      default:
        break;
    }
  };

  if (!coverGridUi) {
    buttonNavigator.onNext([this, menuCount] {
      selectorIndex = ButtonNavigator::nextIndex(selectorIndex, menuCount);
      requestUpdate();
    });
    buttonNavigator.onPrevious([this, menuCount] {
      selectorIndex = ButtonNavigator::previousIndex(selectorIndex, menuCount);
      requestUpdate();
    });
  }

  const auto swipe = mappedInput.wasSwipe();
  if (swipe == MappedInputManager::SwipeDir::Up) {
    selectorIndex = ButtonNavigator::nextIndex(selectorIndex, menuCount);
    requestUpdate();
    return;
  }
  if (swipe == MappedInputManager::SwipeDir::Down) {
    selectorIndex = ButtonNavigator::previousIndex(selectorIndex, menuCount);
    requestUpdate();
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Back) && hasContinueReading && !recentBooks.empty()) {
    onRecentBookSelected(recentBooks[0].path);
    return;
  }

  if (coverGridUi) {
    const int touched = coverGridUi->selectedAction(mappedInput);
    if (touched >= 0 && touched < menuCount) {
      selectorIndex = touched;
      activateSelection();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      activateSelection();
      return;
    }
    const int bookCount = static_cast<int>(recentBooks.size());
    const auto cycleBand = [this](const int base, const int count, const int dir) {
      if (count <= 0) return;
      int idx = selectorIndex - base;
      if (idx < 0 || idx >= count) {
        idx = dir > 0 ? 0 : count - 1;
      } else {
        idx = (idx + count + dir) % count;
      }
      selectorIndex = base + idx;
      requestUpdate();
    };
    buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Up},
                                         [&cycleBand, bookCount] { cycleBand(0, bookCount, -1); });
    buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Down},
                                         [&cycleBand, bookCount] { cycleBand(0, bookCount, +1); });
    buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Left}, [this, &cycleBand] {
      const int bc = static_cast<int>(recentBooks.size());
      cycleBand(bc, getMenuItemCount() - bc, -1);
    });
    buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Right}, [this, &cycleBand] {
      const int bc = static_cast<int>(recentBooks.size());
      cycleBand(bc, getMenuItemCount() - bc, +1);
    });
    return;
  }

  const Rect content = UITheme::getInstance().getContentArea(renderer);
  const int coverColumnCount = std::max(1, metrics.homeRecentBooksCount);
  const int recentCount = std::min(static_cast<int>(recentBooks.size()), coverColumnCount);
  const int coverColumnWidth = (content.width - 2 * metrics.contentSidePadding) / coverColumnCount;
  int touchedBook = -1;
  const auto coverTouch = mappedInput.colTouch(touchedBook, content.x + metrics.contentSidePadding, coverColumnWidth,
                                               recentCount, metrics.homeTopPadding,
                                               metrics.homeTopPadding + metrics.homeCoverTileHeight, coverColumnWidth);
  if (coverTouch != MappedInputManager::RowTouch::None) {
    if (coverTouch == MappedInputManager::RowTouch::Down) {
      if (selectorIndex != touchedBook) {
        selectorIndex = touchedBook;
        requestUpdate();
      }
    } else {
      selectorIndex = touchedBook;
      haptic_feedback::touchAction();
      activateSelection();
    }
    return;
  }

  const int menuTop = metrics.homeTopPadding + metrics.homeCoverTileHeight + metrics.homeMenuTopOffset;
  const int renderedMenuCount =
      menuCount - (metrics.homeContinueReadingInMenu ? 0 : static_cast<int>(recentBooks.size()));
  int menuRow = -1;
  const int menuRowHeight = GUI.getMenuRowHeight(renderer);
  const auto menuTouch = mappedInput.rowTouch(menuRow, menuTop, menuRowHeight + metrics.menuSpacing, renderedMenuCount,
                                              0, INT32_MAX, menuRowHeight);
  if (menuTouch != MappedInputManager::RowTouch::None) {
    const int touchedIndex =
        metrics.homeContinueReadingInMenu ? menuRow : menuRow + static_cast<int>(recentBooks.size());
    if (menuTouch == MappedInputManager::RowTouch::Down) {
      if (selectorIndex != touchedIndex) {
        selectorIndex = touchedIndex;
        requestUpdate();
      }
    } else {
      selectorIndex = touchedIndex;
      haptic_feedback::touchAction();
      activateSelection();
    }
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    activateSelection();
  }
}

void HomeActivity::render(RenderLock&&) {
  if (gHomeBookPopup.processRender(renderer, mappedInput)) return;

  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();
  const Rect content = UITheme::getInstance().getContentArea(renderer);

  renderer.clearScreen();

  // =========================================================================
  // CINDER EDITORIAL HOME (Hero Book + Reading Ledger + Also Reading + Bar)
  // =========================================================================
  if (useCinderEditorialHome(coverGridUi)) {
    if (!gCinderHome.valid) refreshCinderHomeCache(recentBooks);
    kindle3::touch::HitList::Builder hits(gCinderHits);

    const bool isHiDpi = (pageHeight >= 1500);
    const bool isDxg = (pageHeight >= 1000);
    const int padX = isHiDpi ? 44 : (isDxg ? 36 : 24);
    const int leftX = content.x + padX;
    const int rightX = content.x + content.width - padX;
    const int innerW = rightX - leftX;

    const int smallLH = renderer.getLineHeight(SMALL_FONT_ID);
    const int ui10LH = renderer.getLineHeight(UI_10_FONT_ID);
    const int ui12LH = renderer.getLineHeight(UI_12_FONT_ID);

    // ---- 1. Top Editorial Masthead (baseline-aligned across Device Name, Date, Clock & Battery) ----
    const int mastTop = isHiDpi ? 24 : (isDxg ? 20 : 12);
    const int mastRuleY = isHiDpi ? 92 : (isDxg ? 68 : 50);
    const int ui10Asc = renderer.getFontAscenderSize(UI_10_FONT_ID);
    const int smallAsc = renderer.getFontAscenderSize(SMALL_FONT_ID);
    // Anchor all top-bar text on a single shared baseline centered optically in [mastTop, mastRuleY].
    const int mastCenterY = (mastTop + mastRuleY) / 2;
    const int mastBaseY = mastCenterY + (ui10Asc / 2);
    const int mastTextY = mastBaseY - ui10Asc;
    const int statusTextY = mastBaseY - smallAsc;

    // Right status first so we know exact remaining width for custom Device Name + Date.
    const uint16_t battPct = powerManager.getBatteryPercentage();
    const bool charging = gpio.isUsbConnected();
    const int battW = metrics.batteryWidth;
    const int battH = metrics.batteryHeight;
    const int battX = rightX - battW;
    const int battY = mastBaseY - std::max(battH, (smallAsc + battH) / 2);
    drawCinderBattery(renderer, battX, battY, battW, battH, battPct);

    int rightCursor = battX;
    if (charging) {
      const int boltW = isDxg ? 10 : 8;
      const int boltH = battH;
      const int boltX = rightCursor - boltW - (isDxg ? 6 : 5);
      drawChargingBoltIcon(renderer, boltX, battY, boltW, boltH);
      rightCursor = boltX;
    }

    char battBuf[12];
    std::snprintf(battBuf, sizeof(battBuf), "%u%%", static_cast<unsigned>(battPct));
    const int battTextW = renderer.getTextWidth(SMALL_FONT_ID, battBuf);
    rightCursor -= (isDxg ? 9 : 7) + battTextW;
    renderer.drawText(SMALL_FONT_ID, rightCursor, statusTextY, battBuf);

    if (SETTINGS.clockShowInHeader) {
      const std::string clockStr = formatHeaderClock();
      if (!clockStr.empty()) {
        const int clockW = renderer.getTextWidth(SMALL_FONT_ID, clockStr.c_str());
        rightCursor -= (isDxg ? 18 : 12) + clockW;
        renderer.drawText(SMALL_FONT_ID, rightCursor, statusTextY, clockStr.c_str());
      }
    }

    // Left: user-configurable Device Name + current date (baseline-aligned with right status).
    const std::string dateStr = formatHeaderDate();
    const int dateW = dateStr.empty() ? 0 : renderer.getTextWidth(SMALL_FONT_ID, dateStr.c_str());
    const int dateGap = dateStr.empty() ? 0 : (isDxg ? 16 : 12);
    const int maxNameW = std::max(80, rightCursor - leftX - dateW - dateGap - (isDxg ? 18 : 12));
    const std::string devName =
        renderer.truncatedText(UI_10_FONT_ID, kindle3::device_name::get().c_str(), maxNameW, EpdFontFamily::BOLD);
    renderer.drawText(UI_10_FONT_ID, leftX, mastTextY, devName.c_str(), true, EpdFontFamily::BOLD);
    const int nameW = renderer.getTextWidth(UI_10_FONT_ID, devName.c_str(), EpdFontFamily::BOLD);
    if (!dateStr.empty() && (leftX + nameW + dateGap + dateW) < (rightCursor - 8)) {
      renderer.drawText(SMALL_FONT_ID, leftX + nameW + dateGap, statusTextY, dateStr.c_str(), true,
                        EpdFontFamily::REGULAR);
    }

    renderer.drawLine(leftX, mastRuleY, rightX, mastRuleY, true);

    // ---- 2. Hero "Currently Reading" Band ----
    const int heroY = mastRuleY + (isHiDpi ? 28 : (isDxg ? 24 : 14));
    const int heroCoverH = cinderHeroCoverHeight(pageHeight);
    const int heroCoverW = (heroCoverH * 67) / 100;  // classic 2:3 book proportion
    const int heroPadV = isHiDpi ? 24 : (isDxg ? 20 : 14);
    const int heroH = heroCoverH + heroPadV * 2;
    const auto alsoLay = computeCinderAlsoLayout(renderer, content, pageHeight);
    const int bookCount = std::min(static_cast<int>(recentBooks.size()), 1 + alsoLay.maxRows);

    if (bookCount > 0) hits.add(0, leftX, heroY, innerW, heroH);
    if (bookCount > 0) {
      const bool heroFocused = (selectorIndex == 0);
      if (heroFocused) {
        // Pure white paper interior + crisp hairline frame + thick solid left accent bar
        // keeps Bitter typography razor-sharp with zero checkerboard noise or ghosting.
        renderer.drawRect(leftX, heroY, innerW, heroH, true);
        renderer.fillRect(leftX, heroY, isDxg ? 6 : 5, heroH, true);
      }

      const int coverX = leftX + (isDxg ? 22 : 16);
      const int coverY = heroY + heroPadV;
      drawEditorialCoverSlot(renderer, recentBooks[0], Rect{coverX, coverY, heroCoverW, heroCoverH}, heroCoverH, true);

      const int metaX = coverX + heroCoverW + (isDxg ? 28 : 18);
      const int metaW = rightX - metaX - (isDxg ? 18 : 12);
      int curY = coverY + (isDxg ? 8 : 2);

      // Kicker
      const bool heroHidden = kindle3::hidden_books::isHidden(recentBooks[0].path);
      renderer.drawText(SMALL_FONT_ID, metaX, curY,
                        heroHidden ? "CURRENTLY  READING  ·  HIDDEN" : "CURRENTLY  READING", true,
                        EpdFontFamily::REGULAR, BidiUtils::BidiBaseDir::AUTO, 1);
      curY += smallLH + (isDxg ? 12 : 7);

      // Title (wrapped up to 2 lines)
      const auto titleLines =
          renderer.wrappedText(UI_12_FONT_ID, recentBooks[0].title.c_str(), metaW, 2, EpdFontFamily::BOLD);
      for (const auto& line : titleLines) {
        renderer.drawText(UI_12_FONT_ID, metaX, curY, line.c_str(), true, EpdFontFamily::BOLD);
        curY += ui12LH + 2;
      }

      // Author (italic)
      if (!recentBooks[0].author.empty()) {
        curY += isDxg ? 4 : 2;
        const auto authorStr =
            renderer.truncatedText(UI_10_FONT_ID, recentBooks[0].author.c_str(), metaW, EpdFontFamily::ITALIC);
        renderer.drawText(UI_10_FONT_ID, metaX, curY, authorStr.c_str(), true, EpdFontFamily::ITALIC);
        curY += ui10LH;
      }

      // Progress bar + % anchored cleanly toward bottom of cover
      const int pct = (!gCinderHome.recentProgress.empty() && gCinderHome.recentProgress[0] >= 0)
                          ? std::clamp(gCinderHome.recentProgress[0], 0, 100)
                          : 0;
      const int pillH = smallLH + (isHiDpi ? 22 : (isDxg ? 16 : 12));
      const int pillY = coverY + heroCoverH - pillH - (isDxg ? 4 : 0);
      const int barH = isHiDpi ? 8 : (isDxg ? 6 : 5);
      const int barY = pillY - (isHiDpi ? 24 : (isDxg ? 22 : 14)) - barH;
      const int barLabelY = barY - smallLH - (isHiDpi ? 6 : 4);

      if (barLabelY > curY + 4) {
        renderer.drawText(SMALL_FONT_ID, metaX, barLabelY, "Progress");
        char pctBuf[16];
        std::snprintf(pctBuf, sizeof(pctBuf), "%d%%", pct);
        const int pctW = renderer.getTextWidth(SMALL_FONT_ID, pctBuf, EpdFontFamily::BOLD);
        renderer.drawText(SMALL_FONT_ID, metaX + metaW - pctW, barLabelY, pctBuf, true, EpdFontFamily::BOLD);

        renderer.drawRect(metaX, barY, metaW, barH, true);
        const int fillW = (metaW * pct) / 100;
        if (fillW > 0) renderer.fillRect(metaX, barY, fillW, barH, true);
      }

      // Resume CTA pill + per-book Bookmarks / Quotes / Notes counters on the right
      const char* cta = "RESUME  READING";
      const int ctaTextW = renderer.getTextAdvanceX(SMALL_FONT_ID, cta, EpdFontFamily::BOLD, 1);
      const int pillW = std::min(metaW, ctaTextW + (isDxg ? 26 : 18));
      if (heroFocused) {
        renderer.fillRect(metaX, pillY, pillW, pillH, true);
        renderer.drawText(SMALL_FONT_ID, metaX + (pillW - ctaTextW) / 2, pillY + (pillH - smallLH) / 2, cta, false,
                          EpdFontFamily::BOLD, BidiUtils::BidiBaseDir::AUTO, 1);
      } else {
        renderer.fillRect(metaX, pillY, pillW, pillH, false);
        renderer.drawRect(metaX, pillY, pillW, pillH, true);
        renderer.drawText(SMALL_FONT_ID, metaX + (pillW - ctaTextW) / 2, pillY + (pillH - smallLH) / 2, cta, true,
                          EpdFontFamily::BOLD, BidiUtils::BidiBaseDir::AUTO, 1);
      }

      // Draw Bookmark / Quote / Note icons + counts cleanly beside RESUME READING when space allows.
      const int iconH = isHiDpi ? 24 : (isDxg ? 14 : 12);
      const int bmW = isHiDpi ? 16 : (isDxg ? 10 : 9);
      const int qtW = isHiDpi ? 20 : (isDxg ? 12 : 10);
      const int ntW = isHiDpi ? 20 : (isDxg ? 12 : 10);
      const int iconValGap = isHiDpi ? 10 : (isDxg ? 6 : 4);
      const int chipGap = isHiDpi ? 26 : (isDxg ? 18 : 12);

      char bmBuf[12], qtBuf[12], ntBuf[12];
      std::snprintf(bmBuf, sizeof(bmBuf), "%u", static_cast<unsigned>(gCinderHome.heroCounts.bookmarks));
      std::snprintf(qtBuf, sizeof(qtBuf), "%u", static_cast<unsigned>(gCinderHome.heroCounts.quotes));
      std::snprintf(ntBuf, sizeof(ntBuf), "%u", static_cast<unsigned>(gCinderHome.heroCounts.notes));

      const int bmNumW = renderer.getTextWidth(SMALL_FONT_ID, bmBuf, EpdFontFamily::BOLD);
      const int qtNumW = renderer.getTextWidth(SMALL_FONT_ID, qtBuf, EpdFontFamily::BOLD);
      const int ntNumW = renderer.getTextWidth(SMALL_FONT_ID, ntBuf, EpdFontFamily::BOLD);

      const int totalChipsW =
          (bmW + iconValGap + bmNumW) + chipGap + (qtW + iconValGap + qtNumW) + chipGap + (ntW + iconValGap + ntNumW);
      const int availRightW = metaW - pillW - (isDxg ? 16 : 10);

      if (totalChipsW <= availRightW) {
        int cx = metaX + metaW - totalChipsW;
        const int iconY = pillY + std::max(0, (pillH - iconH) / 2);
        const int numY = pillY + std::max(0, (pillH - smallLH) / 2);

        drawMiniBookmarkIcon(renderer, cx, iconY, bmW, iconH);
        cx += bmW + iconValGap;
        renderer.drawText(SMALL_FONT_ID, cx, numY, bmBuf, true, EpdFontFamily::BOLD);
        cx += bmNumW + chipGap;

        drawMiniQuoteIcon(renderer, cx, iconY, qtW, iconH);
        cx += qtW + iconValGap;
        renderer.drawText(SMALL_FONT_ID, cx, numY, qtBuf, true, EpdFontFamily::BOLD);
        cx += qtNumW + chipGap;

        drawMiniNoteIcon(renderer, cx, iconY, ntW, iconH);
        cx += ntW + iconValGap;
        renderer.drawText(SMALL_FONT_ID, cx, numY, ntBuf, true, EpdFontFamily::BOLD);
      }
    } else {
      // Empty state: clean editorial prompt
      renderer.drawRect(leftX, heroY, innerW, heroH, true);
      UITheme::drawCenteredWrappedText(renderer, Rect{leftX + 24, heroY + 24, innerW - 48, heroH - 48}, UI_10_FONT_ID,
                                       "Open Library below to choose a book.", 2, true, EpdFontFamily::ITALIC,
                                       UITheme::TextVerticalAlignment::CENTER);
    }

    // ---- 3. Reading Ledger Band (selectable: Confirm / Left / Right cycles 7d / 30d / 1y / All Time) ----
    const int ledgerIdx = (bookCount > 0) ? 1 : 0;
    const int navBase = bookCount + 1;
    const bool ledgerFocused = (selectorIndex == ledgerIdx);
    const int ledgerTop = heroY + heroH + (isHiDpi ? 28 : (isDxg ? 24 : 14));
    const int ledgerH = cinderLedgerHeight(renderer, pageHeight);
    const int ledgerBot = ledgerTop + ledgerH;
    hits.add(ledgerIdx, leftX, ledgerTop, innerW, ledgerH);

    if (ledgerFocused) {
      renderer.drawRect(leftX, ledgerTop, innerW, ledgerH, true);
      renderer.fillRect(leftX, ledgerTop, isDxg ? 6 : 5, ledgerH, true);
    } else {
      renderer.drawLine(leftX, ledgerTop, rightX, ledgerTop, true);
      renderer.drawLine(leftX, ledgerBot, rightX, ledgerBot, true);
    }

    const int ledgerHeadY = ledgerTop + (isHiDpi ? 18 : (isDxg ? 14 : 10));
    const int ledgerTitleX = ledgerFocused ? (leftX + (isDxg ? 18 : 14)) : leftX;
    renderer.drawText(SMALL_FONT_ID, ledgerTitleX, ledgerHeadY, "LEDGER", true,
                      ledgerFocused ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR, BidiUtils::BidiBaseDir::AUTO, 1);

    const char* scopeLabel = kindle3::reading_stats::periodLabel(gCinderHome.stats.activePeriod);
    if (ledgerFocused) {
      const std::string pillText = std::string("<  ") + scopeLabel + "  >";
      const int pw = renderer.getTextAdvanceX(SMALL_FONT_ID, pillText.c_str(), EpdFontFamily::BOLD, 1);
      const int padPillX = isDxg ? 12 : 8;
      const int padPillY = isDxg ? 4 : 2;
      const int boxW = pw + padPillX * 2;
      const int boxH = smallLH + padPillY * 2;
      const int boxX = rightX - boxW - (isDxg ? 14 : 10);
      const int boxY = ledgerHeadY - padPillY;
      renderer.fillRect(boxX, boxY, boxW, boxH, true);
      renderer.drawText(SMALL_FONT_ID, boxX + padPillX, ledgerHeadY, pillText.c_str(), false, EpdFontFamily::BOLD,
                        BidiUtils::BidiBaseDir::AUTO, 1);
    } else {
      const int scopeW = renderer.getTextAdvanceX(SMALL_FONT_ID, scopeLabel, EpdFontFamily::REGULAR, 1);
      renderer.drawText(SMALL_FONT_ID, rightX - scopeW, ledgerHeadY, scopeLabel, true, EpdFontFamily::REGULAR,
                        BidiUtils::BidiBaseDir::AUTO, 1);
    }

    const std::string pagesVal = kindle3::reading_stats::formatCount(gCinderHome.stats.periodPages);
    const std::string timeVal = kindle3::reading_stats::formatDuration(gCinderHome.stats.periodSeconds);
    const std::string notesVal = kindle3::reading_stats::formatCount(gCinderHome.stats.notesCount);
    const std::string streakVal = std::to_string(gCinderHome.stats.streakDays) + "d";

    struct StatCol {
      const char* label;
      const std::string* val;
    };
    const StatCol cols[4] = {
        {"PAGES", &pagesVal},
        {"TIME", &timeVal},
        {"NOTES", &notesVal},
        {"STREAK", &streakVal},
    };

    const int colW = innerW / 4;
    const int statValY = ledgerHeadY + smallLH + (isHiDpi ? 18 : (isDxg ? 16 : 10));
    const int statLblY = statValY + ui12LH + (isHiDpi ? 8 : (isDxg ? 6 : 3));
    const int divTop = statValY - 2;
    const int divBot = std::min(ledgerBot - (isHiDpi ? 16 : 10), statLblY + smallLH);

    for (int i = 0; i < 4; ++i) {
      const int cx = leftX + i * colW;
      if (i > 0) {
        renderer.drawLine(cx, divTop, cx, divBot, true);
      }
      const int vw = renderer.getTextWidth(UI_12_FONT_ID, cols[i].val->c_str(), EpdFontFamily::BOLD);
      renderer.drawText(UI_12_FONT_ID, cx + (colW - vw) / 2, statValY, cols[i].val->c_str(), true,
                        EpdFontFamily::BOLD);
      const int lw = renderer.getTextAdvanceX(SMALL_FONT_ID, cols[i].label, EpdFontFamily::REGULAR, 1);
      renderer.drawText(SMALL_FONT_ID, cx + (colW - lw) / 2, statLblY, cols[i].label, true, EpdFontFamily::REGULAR,
                        BidiUtils::BidiBaseDir::AUTO, 1);
    }

    // ---- 4. Bottom Navigation Bar (reserved from bottom so Also Reading never collides) ----
    const int navH = isHiDpi ? 92 : (isDxg ? 68 : 54);
    const int navPadB = isHiDpi ? 18 : (isDxg ? 14 : 10);
    const int navTop = content.y + content.height - navH - navPadB;
    renderer.drawLine(leftX, navTop, rightX, navTop, true);

    const auto nav = buildCinderBottomNav(slotItem());
    const int navCount = static_cast<int>(nav.size());
    const int navGap = isHiDpi ? 18 : (isDxg ? 14 : 10);
    const int tabW = (innerW - navGap * std::max(0, navCount - 1)) / std::max(1, navCount);
    const int tabY = navTop + (isHiDpi ? 14 : (isDxg ? 12 : 9));
    const int tabH = navH - (isHiDpi ? 20 : (isDxg ? 16 : 12));

    for (int i = 0; i < navCount; ++i) {
      const int tx = leftX + i * (tabW + navGap);
      const bool active = (selectorIndex == navBase + i);
      hits.add(navBase + i, tx, navTop, tabW + navGap, navH + navPadB);
      std::string lbl = nav[i].label;
      if (nav[i].showCount && gCinderHome.libraryBookCount > 0) {
        lbl += " (" + std::to_string(gCinderHome.libraryBookCount) + ")";
      }
      const int textW = renderer.getTextAdvanceX(UI_10_FONT_ID, lbl.c_str(),
                                                 active ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR, 1);
      const int textX = tx + std::max(4, (tabW - textW) / 2);
      const int textY = tabY + std::max(0, (tabH - ui10LH) / 2);

      if (active) {
        renderer.fillRect(tx, tabY, tabW, tabH, true);
        renderer.drawText(UI_10_FONT_ID, textX, textY, lbl.c_str(), false, EpdFontFamily::BOLD,
                          BidiUtils::BidiBaseDir::AUTO, 1);
      } else {
        renderer.drawText(UI_10_FONT_ID, textX, textY, lbl.c_str(), true, EpdFontFamily::REGULAR,
                          BidiUtils::BidiBaseDir::AUTO, 1);
      }
    }

    // ---- 5. In Progress Band (unified clean editorial list on both K3 and DXG) ----
    const char* inProgressHeading =
        kindle3::hidden_books::isRevealActive() ? "IN  PROGRESS  ·  SHOWING HIDDEN" : "IN  PROGRESS";
    if (bookCount > 1 && alsoLay.maxRows > 0) {
      renderer.drawText(SMALL_FONT_ID, leftX, alsoLay.alsoTop, inProgressHeading, true, EpdFontFamily::REGULAR,
                        BidiUtils::BidiBaseDir::AUTO, 1);

      const int listTop = alsoLay.listTop;
      const int alsoCount = bookCount - 1;
      const int rowH = alsoLay.rowH;

      for (int r = 0; r < alsoCount; ++r) {
        const int bookIdx = r + 1;
        const int ry = listTop + r * rowH;
        if (ry + rowH > alsoLay.navTop - 6) break;

        const bool focused = (selectorIndex == bookIdx + 1);  // shifted +1 past Ledger slot
        hits.add(bookIdx + 1, leftX, ry, innerW, rowH);
        if (focused) {
          renderer.drawRect(leftX, ry, innerW, rowH - 2, true);
          renderer.fillRect(leftX, ry, isDxg ? 6 : 5, rowH - 2, true);
        }

        // Right-aligned % complete (plus Hidden badge when Shift+H reveal is active)
        int pct = (bookIdx < static_cast<int>(gCinderHome.recentProgress.size())) ? gCinderHome.recentProgress[bookIdx]
                                                                                 : -1;
        const bool rowHidden = kindle3::hidden_books::isHidden(recentBooks[bookIdx].path);
        char pctBuf[28] = "";
        if (rowHidden) {
          if (pct > 0) {
            std::snprintf(pctBuf, sizeof(pctBuf), "Hidden · %d%%", std::clamp(pct, 0, 100));
          } else {
            std::snprintf(pctBuf, sizeof(pctBuf), "Hidden");
          }
        } else if (pct > 0) {
          std::snprintf(pctBuf, sizeof(pctBuf), "%d%%", std::clamp(pct, 0, 100));
        } else {
          std::snprintf(pctBuf, sizeof(pctBuf), "New");
        }
        const int pctW = renderer.getTextWidth(SMALL_FONT_ID, pctBuf);
        renderer.drawText(SMALL_FONT_ID, rightX - pctW - (isDxg ? 14 : 8), ry + (rowH - smallLH) / 2, pctBuf);

        // Title + italic author
        const int tx = leftX + (isDxg ? 20 : 16);
        const int maxTextW = std::max(40, rightX - pctW - (isDxg ? 28 : 20) - tx);
        const int blockH = ui10LH + (recentBooks[bookIdx].author.empty() ? 0 : (smallLH + 4));
        const int ty = ry + std::max(4, (rowH - 2 - blockH) / 2);

        const auto tStyle = focused ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
        const auto tStr = renderer.truncatedText(UI_10_FONT_ID, recentBooks[bookIdx].title.c_str(), maxTextW, tStyle);
        renderer.drawText(UI_10_FONT_ID, tx, ty, tStr.c_str(), true, tStyle);

        if (!recentBooks[bookIdx].author.empty()) {
          const auto aStr = renderer.truncatedText(SMALL_FONT_ID, recentBooks[bookIdx].author.c_str(), maxTextW,
                                                   EpdFontFamily::ITALIC);
          renderer.drawText(SMALL_FONT_ID, tx, ty + ui10LH + 4, aStr.c_str(), true, EpdFontFamily::ITALIC);
        }

        if (r + 1 < alsoCount) {
          renderer.drawLine(leftX, ry + rowH - 1, rightX, ry + rowH - 1, true);
        }
      }
    } else if (bookCount <= 1 && alsoLay.maxRows > 0) {
      renderer.drawText(SMALL_FONT_ID, leftX, alsoLay.alsoTop, inProgressHeading, true, EpdFontFamily::REGULAR,
                        BidiUtils::BidiBaseDir::AUTO, 1);
      renderer.drawText(SMALL_FONT_ID, leftX, alsoLay.listTop + (isDxg ? 10 : 6),
                        "Recently opened books will show here", true, EpdFontFamily::ITALIC);
    }

    hits.commit();
    renderer.displayBuffer(cleanInitialRefresh && !firstRenderDone ? HalDisplay::HALF_REFRESH
                                                                   : HalDisplay::FAST_REFRESH);
    firstRenderDone = true;
    if (!recentsLoaded && !recentsLoading) {
      recentsLoading = true;
      loadRecentCovers(heroCoverH);
    }
    return;
  }

  // =========================================================================
  // UPSTREAM FALLBACK RENDER (Classic, RoundedRaff, Lyra 3 Covers, Cover Grid)
  // =========================================================================
  if (coverGridUi) {
    const auto drawGrid = [&] {
      renderer.clearScreen();
      coverGridUi->setSelection(selectorIndex);
      UITheme::getInstance().drawCoverGridHome(*coverGridUi);
      const auto labels = mappedInput.mapLabels(hasContinueReading ? tr(STR_RESUME) : "", tr(STR_SELECT),
                                                tr(STR_DIR_LEFT), tr(STR_DIR_RIGHT));
      GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    };
    drawGrid();
    if (coverGridUi->takeThumbHeightChanged()) {
      coverGridUi->refreshCoverPaths();
      recentsLoaded = false;
    }
    if (!recentsLoaded && !recentsLoading) {
      loadRecentCovers(CoverGridHomeUi::THUMB_HEIGHT);
      coverGridUi->refreshCoverPaths();
      drawGrid();
      if (coverGridUi->takeThumbHeightChanged()) {
        coverGridUi->refreshCoverPaths();
        recentsLoaded = false;
        requestUpdate();
      }
    }
    renderer.displayBuffer(cleanInitialRefresh && !firstRenderDone ? HalDisplay::HALF_REFRESH
                                                                   : HalDisplay::FAST_REFRESH);
    firstRenderDone = true;
    return;
  }

  if (coverBufferStored && coverBufferInverted != display.isInverted()) {
    freeCoverBuffer();
    coverRendered = false;
  }
  bool bufferRestored = coverRendered && coverBufferStored && restoreCoverBuffer();

  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.homeTopPadding - metrics.topPadding},
                 metrics.homeContinueReadingInMenu && !recentBooks.empty() ? recentBooks[0].title.c_str() : nullptr,
                 nullptr, false);

  coverRectX = content.x;
  coverRectY = metrics.homeTopPadding;
  coverRectW = content.width;
  coverRectH = metrics.homeCoverTileHeight;

  GUI.drawRecentBookCover(renderer, Rect{content.x, metrics.homeTopPadding, content.width, metrics.homeCoverTileHeight},
                          recentBooks, selectorIndex, coverRendered, coverBufferStored, bufferRestored,
                          std::bind(&HomeActivity::storeCoverBuffer, this), continueReadingProgress);

  std::vector<const char*> menuItems = {tr(STR_BROWSE_FILES), tr(STR_LIBRARY), tr(STR_FILE_TRANSFER),
                                        tr(STR_SETTINGS_TITLE)};
  std::vector<UIIcon> menuIcons = {Folder, Library, Transfer, Settings};

  if (slotItem() != HomeMenuItem::NONE) {
    menuItems.insert(menuItems.begin() + 2, hasPlugins ? tr(STR_PLUGINS) : tr(STR_OPDS_BROWSER));
    menuIcons.insert(menuIcons.begin() + 2, hasPlugins ? Plugins : Book);
  }
  if (metrics.homeContinueReadingInMenu && !recentBooks.empty()) {
    menuItems.insert(menuItems.begin(), tr(STR_CONTINUE_READING));
    menuIcons.insert(menuIcons.begin(), Book);
  }

  GUI.drawButtonMenu(
      renderer,
      Rect{content.x, metrics.homeTopPadding + metrics.homeCoverTileHeight + metrics.homeMenuTopOffset, content.width,
           pageHeight - (metrics.headerHeight + metrics.homeTopPadding + metrics.verticalSpacing +
                         metrics.homeMenuTopOffset + metrics.buttonHintsHeight)},
      static_cast<int>(menuItems.size()),
      metrics.homeContinueReadingInMenu ? selectorIndex : selectorIndex - static_cast<int>(recentBooks.size()),
      [&menuItems](int index) { return std::string(menuItems[index]); },
      [&menuIcons](int index) { return menuIcons[index]; });

  const auto labels = mappedInput.mapLabels(recentBooks.empty() ? "" : tr(STR_RESUME), tr(STR_SELECT), tr(STR_DIR_UP),
                                            tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);

  renderer.displayBuffer(cleanInitialRefresh && !firstRenderDone ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);

  firstRenderDone = true;
  if (!recentsLoaded && !recentsLoading) {
    recentsLoading = true;
    const int themeThumbHeight = GUI.homeCoverThumbHeight(renderer);
    loadRecentCovers(themeThumbHeight > 0 ? themeThumbHeight : metrics.homeCoverHeight);
  }
}

void HomeActivity::onRecentBookSelected(const std::string& path) { activityManager.goToReader(path); }
void HomeActivity::onFileBrowserOpen() { activityManager.goToFileBrowser(); }
void HomeActivity::onLibraryOpen() { activityManager.goToLibrary(); }
void HomeActivity::onSettingsOpen() { activityManager.goToSettings(); }
void HomeActivity::onFileTransferOpen() { activityManager.goToFileTransfer(); }
void HomeActivity::onOpdsBrowserOpen() { activityManager.goToBrowser(); }
void HomeActivity::onPluginsOpen() { activityManager.goToPlugins(); }
