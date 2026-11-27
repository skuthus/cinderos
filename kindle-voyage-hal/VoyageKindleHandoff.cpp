#include "VoyageKindleBooks.h"

#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <HalStorage.h>
#include <LibraryBuilder.h>
#include <Logging.h>

#include <cstdio>
#include <string>
#include <unistd.h>

#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "RecentBooksStore.h"
#include "fontIds.h"

extern HalDisplay display;

namespace kindle_voyage::kindle_handoff {

void openInKindleReader(GfxRenderer& renderer, const std::string& relPath) {
  kindle_voyage::kindle_books::KindleBookEntry entry;
  std::string title;
  std::string author;
  std::string fullPath;
  std::string thumbBase;

  if (kindle_voyage::kindle_books::lookupEntry(relPath, entry)) {
    title = entry.title;
    author = entry.author;
    fullPath = entry.fullPath;
    if (!entry.thumbJpgRel.empty()) {
      thumbBase = kindle_voyage::kindle_books::getThumbBmpPath(entry.relPath);
    }
  } else {
    const std::string norm = kindle_voyage::kindle_books::normalizeRelPath(relPath);
    fullPath = "/mnt/us" + norm;
    title = FsHelpers::getFileNameWithoutExtension(norm);
  }

  // Record in Recent Books so the Kindle book appears right at the top of Home when returning,
  // with a clear "Kindle" tag on the author line, and clear APP_STATE.openEpubPath so
  // CrossPoint never loops back into Kindle on return!
  const std::string recentAuthor = author.empty() ? "Kindle" : (author + " · Kindle");
  RECENT_BOOKS.addBook(kindle_voyage::kindle_books::normalizeRelPath(relPath), title, recentAuthor, thumbBase);
  APP_STATE.openEpubPath.clear();
  APP_STATE.saveToFile();
  SETTINGS.saveToFile();

  // Paint a clean, non-flashing 300-PPI "Loading Kindle book..." screen that stays
  // undisturbed while awesome is paused and Amazon's reader opens the book underneath.
  display.setInverted(false);
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  renderer.clearScreen(0xFF);
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();
  const int midY = h / 2;

  const std::string shownTitle = renderer.truncatedText(UI_12_FONT_ID, title.c_str(), w - 120, EpdFontFamily::BOLD);
  renderer.drawCenteredText(UI_12_FONT_ID, midY - 64, shownTitle.c_str(), true, EpdFontFamily::BOLD);
  if (!author.empty()) {
    const std::string shownAuthor = renderer.truncatedText(UI_10_FONT_ID, author.c_str(), w - 140);
    renderer.drawCenteredText(UI_10_FONT_ID, midY - 4, shownAuthor.c_str(), true);
  }
  renderer.drawCenteredText(UI_10_FONT_ID, midY + 72, "Loading Kindle book...", true);
  renderer.displayBuffer(HalDisplay::HALF_REFRESH);
  display.deepSleep();  // Wait for EPDC waveform completion before exiting

  // Persist target physical file path for detached /var/tmp/crosspoint-kindle-handoff.sh
  if (FILE* f = std::fopen("/var/tmp/crosspoint-kindle-open.txt", "w")) {
    std::fprintf(f, "%s\n", fullPath.c_str());
    std::fclose(f);
  }

  LOG_INF("KHD", "Handing off to Kindle Reader: %s (exit 46)", fullPath.c_str());
  std::fflush(stderr);
  sync();
  _exit(46);
}

void openKindleStore(GfxRenderer& renderer) {
  // Clear openEpubPath so returning from Store lands cleanly on CrossPoint Home,
  // and mark the library index dirty so any newly downloaded Kindle Store books
  // appear automatically in CrossPoint's Library upon return.
  APP_STATE.openEpubPath.clear();
  APP_STATE.saveToFile();
  SETTINGS.saveToFile();
  library::markLibraryIndexDirty();

  display.setInverted(false);
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  renderer.clearScreen(0xFF);
  const int h = renderer.getScreenHeight();
  renderer.drawCenteredText(UI_12_FONT_ID, h / 2 - 20, "Loading Kindle Store...", true, EpdFontFamily::BOLD);
  renderer.displayBuffer(HalDisplay::HALF_REFRESH);
  display.deepSleep();

  if (FILE* f = std::fopen("/var/tmp/crosspoint-kindle-open.txt", "w")) {
    std::fprintf(f, "app://com.lab126.store\n");
    std::fclose(f);
  }

  LOG_INF("KHD", "Handing off to Kindle Store (exit 46)");
  std::fflush(stderr);
  sync();
  _exit(46);
}

}  // namespace kindle_voyage::kindle_handoff
