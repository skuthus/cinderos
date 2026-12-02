#pragma once

#include <Epub.h>
#include <FsHelpers.h>
#include <HalStorage.h>
#include <Memory.h>
#include <Xtc.h>

#include <string>

#include "CrossPointState.h"
#include "Kindle3FinishedBooks.h"
#include "RecentBooksStore.h"

namespace kindle3::book_unread {

// Marks a book as completely unread:
//   1. Removes its saved reading progress file (progress.bin).
//   2. Removes it from RecentBooksStore (removes it from Home Hero / In Progress & Library Recent pins).
//   3. Clears APP_STATE.openEpubPath if it pointed to this book so Quick Resume does not reopen it.
inline bool markAsUnread(const std::string& path) {
  if (path.empty()) return false;

  bool changed = false;
  if (FsHelpers::hasReflowableBookExtension(path)) {
    if (auto epub = makeUniqueNoThrow<Epub>(path, "/.crosspoint")) {
      const std::string progPath = epub->getCachePath() + "/progress.bin";
      if (Storage.exists(progPath.c_str()) && Storage.remove(progPath.c_str())) {
        changed = true;
      }
    }
  } else if (FsHelpers::hasXtcExtension(path)) {
    if (auto xtc = makeUniqueNoThrow<Xtc>(path, "/.crosspoint")) {
      const std::string progPath = xtc->getCachePath() + "/progress.bin";
      if (Storage.exists(progPath.c_str()) && Storage.remove(progPath.c_str())) {
        changed = true;
      }
    }
  }

  if (RECENT_BOOKS.removeByPath(path)) {
    changed = true;
  }

  if (kindle3::finished_books::unmarkFinished(path)) {
    changed = true;
  }

  if (APP_STATE.openEpubPath == path) {
    APP_STATE.openEpubPath.clear();
    APP_STATE.saveToFile();
    changed = true;
  }

  return changed;
}

}  // namespace kindle3::book_unread
