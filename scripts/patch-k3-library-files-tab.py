#!/usr/bin/env python3
"""Patch LibraryListActivity for CinderOS (K3 & DXG) without modifying upstream crosspoint-reader/:
  1. Adds 4th 'Files' tab linking directly to FileBrowserActivity.
  2. Enables 1-press Left/Right tab switching when the tab strip has focus.
  3. Integrates Hide/Unhide Books (Kindle3HiddenBooks.h) across Recent, Title, Author, and Search,
     with instant live refresh on Shift+H reveal and 'Hide Book' / 'Unhide Book' via Menu or long-press Select.
"""
import sys


def replace_once(src: str, old: str, new: str, label: str) -> str:
    if old not in src:
        raise RuntimeError(f"LibraryListActivity patch anchor not found ({label}):\n{old}")
    return src.replace(old, new, 1)


def main() -> None:
    if len(sys.argv) != 3:
        sys.exit("usage: patch-k3-library-files-tab.py <in.cpp> <out.cpp>")

    src_path, dst_path = sys.argv[1], sys.argv[2]
    src = open(src_path, "r", encoding="utf-8").read()

    # 1. Includes & hidden-books state
    src = replace_once(
        src,
        '#include "LibraryListActivity.h"',
        '#include "LibraryListActivity.h"\n'
        '#include <HalGPIO.h>\n'
        '#include "Kindle3BookUnread.h"\n'
        '#include "Kindle3HiddenBooks.h"\n'
        '#include "activities/ActivityManager.h"\n'
        'extern ActivityManager activityManager;\n'
        'extern HalGPIO gpio;\n'
        'namespace {\n'
        'uint32_t gK3LibHiddenGen = 0;\n'
        'std::vector<RecentBook> gK3VisiblePinned;\n'
        'bool gK3HiddenFilterOn = false;\n'
        '}  // namespace',
        "includes",
    )

    # 2. 4th 'Files' tab
    src = replace_once(
        src,
        "constexpr int AUTHOR_TAB = 2;\nconstexpr int TAB_SLOTS = AUTHOR_TAB + 1;",
        "constexpr int AUTHOR_TAB = 2;\nconstexpr int FILES_TAB = 3;\nconstexpr int TAB_SLOTS = FILES_TAB + 1;",
        "FILES_TAB constant",
    )

    src = replace_once(
        src,
        "const char* tabLabelFor(const int tab) {\n"
        "  if (tab == TITLE_TAB) return tr(STR_LIBRARY_TAB_TITLE);\n"
        "  if (tab == AUTHOR_TAB) return tr(STR_LIBRARY_TAB_AUTHOR);\n"
        "  return tr(STR_LIBRARY_TAB_RECENT);\n"
        "}",
        "const char* tabLabelFor(const int tab) {\n"
        "  if (tab == TITLE_TAB) return tr(STR_LIBRARY_TAB_TITLE);\n"
        "  if (tab == AUTHOR_TAB) return tr(STR_LIBRARY_TAB_AUTHOR);\n"
        '  if (tab == FILES_TAB) return "Files";\n'
        "  return tr(STR_LIBRARY_TAB_RECENT);\n"
        "}",
        "tabLabelFor",
    )

    # 3. onEnter: capture hidden generation and apply initial filter after resolvePinned()
    src = replace_once(
        src,
        "  resolvePinned();\n",
        "  gK3LibHiddenGen = kindle3::hidden_books::generation();\n"
        "  resolvePinned();\n"
        "  applyFilter();\n",
        "onEnter hidden filter init",
    )

    # 4. storeBook & resolvePinned: filter hidden books from pinned recent overlay
    src = replace_once(
        src,
        "const RecentBook* LibraryListActivity::storeBook(const int entry) const {\n"
        "  const auto& books = RECENT_BOOKS.getBooks();\n"
        "  const int count = std::min(static_cast<int>(books.size()), static_cast<int>(pinnedTotal));\n"
        "  if (entry < 0 || entry >= count) return nullptr;\n"
        "  return &books[static_cast<size_t>(isDescending(sortOrder) ? entry : count - 1 - entry)];\n"
        "}",
        "const RecentBook* LibraryListActivity::storeBook(const int entry) const {\n"
        "  const int count = std::min(static_cast<int>(gK3VisiblePinned.size()), static_cast<int>(pinnedTotal));\n"
        "  if (entry < 0 || entry >= count) return nullptr;\n"
        "  return &gK3VisiblePinned[static_cast<size_t>(isDescending(sortOrder) ? entry : count - 1 - entry)];\n"
        "}",
        "storeBook visible pinned",
    )

    src = replace_once(
        src,
        "void LibraryListActivity::resolvePinned() {\n"
        "  const auto& books = RECENT_BOOKS.getBooks();\n"
        "  pinnedTotal = static_cast<uint8_t>(std::min<size_t>(books.size(), RecentBooksStore::MAX_RECENT_BOOKS));\n"
        "  for (int i = 0; i < pinnedTotal; i++) pinnedAscRows[i] = 0xFFFF;\n"
        "  if (pinnedTotal > 0 && index.isOpen()) {\n"
        "    library::BookIdentity identities[RecentBooksStore::MAX_RECENT_BOOKS];\n"
        "    for (int i = 0; i < pinnedTotal; i++) {\n"
        "      const std::string& path = books[static_cast<size_t>(i)].path;",
        "void LibraryListActivity::resolvePinned() {\n"
        "  const auto& books = RECENT_BOOKS.getBooks();\n"
        "  gK3VisiblePinned.clear();\n"
        "  gK3VisiblePinned.reserve(std::min<size_t>(books.size(), RecentBooksStore::MAX_RECENT_BOOKS));\n"
        "  for (const auto& b : books) {\n"
        "    if (gK3VisiblePinned.size() >= RecentBooksStore::MAX_RECENT_BOOKS) break;\n"
        "    if (!kindle3::hidden_books::isVisible(b.path)) continue;\n"
        "    gK3VisiblePinned.push_back(b);\n"
        "  }\n"
        "  pinnedTotal = static_cast<uint8_t>(gK3VisiblePinned.size());\n"
        "  for (int i = 0; i < pinnedTotal; i++) pinnedAscRows[i] = 0xFFFF;\n"
        "  if (pinnedTotal > 0 && index.isOpen()) {\n"
        "    library::BookIdentity identities[RecentBooksStore::MAX_RECENT_BOOKS];\n"
        "    for (int i = 0; i < pinnedTotal; i++) {\n"
        "      const std::string& path = gK3VisiblePinned[static_cast<size_t>(i)].path;",
        "resolvePinned visible filter",
    )

    # 5. Generalized book options popup (Open, Hide/Unhide, optional Collapse Groups, optional Remove from Recents, Delete, Rebuild)
    src = replace_once(
        src,
        "  const char* STORE_OPTIONS[] = {tr(STR_OPEN), tr(STR_REMOVE_FROM_RECENTS), tr(STR_DELETE), tr(STR_LIBRARY_REBUILD)};\n"
        "  const char* INDEX_OPTIONS[] = {tr(STR_OPEN), tr(STR_DELETE), tr(STR_LIBRARY_REBUILD)};\n"
        "  app.clearTapFlash();\n"
        "  optionPopup.show(tr(STR_LIBRARY), title.c_str(), isStoreRow ? STORE_OPTIONS : INDEX_OPTIONS, isStoreRow ? 4 : 3, 0,\n"
        "                   [this, path, title, isStoreRow](const int choice) {\n"
        "                     swallowHeldReleases();\n"
        "                     switch (choice) {\n"
        "                       case 0:\n"
        "                         openBookByPath(path);\n"
        "                         break;\n"
        "                       case 1:\n"
        "                         if (isStoreRow) {\n"
        "                           promptRemoveRecentBook(path, title);\n"
        "                         } else {\n"
        "                           promptDeleteBookByPath(path, title);\n"
        "                         }\n"
        "                         break;\n"
        "                       case 2:\n"
        "                         if (isStoreRow)\n"
        "                           promptDeleteBookByPath(path, title);\n"
        "                         else\n"
        "                           promptRebuildIndex();\n"
        "                         break;\n"
        "                       case 3:\n"
        "                         if (isStoreRow) promptRebuildIndex();\n"
        "                         break;\n"
        "                       default:\n"
        "                         break;\n"
        "                     }\n"
        "                   });",
        "  const bool alreadyHidden = kindle3::hidden_books::isHidden(path);\n"
        "  const bool canCollapse = !groupsCollapsed && groupable() && query.empty();\n"
        "  enum class OptAct { Open, MarkUnread, ToggleHide, Collapse, Delete, Rebuild };\n"
        "  const char* optLabels[6];\n"
        "  OptAct optActs[6];\n"
        "  int optCount = 0;\n"
        "  optLabels[optCount] = tr(STR_OPEN); optActs[optCount++] = OptAct::Open;\n"
        '  optLabels[optCount] = "Mark as Unread"; optActs[optCount++] = OptAct::MarkUnread;\n'
        '  optLabels[optCount] = alreadyHidden ? "Unhide Book" : "Hide Book"; optActs[optCount++] = OptAct::ToggleHide;\n'
        "  if (canCollapse) {\n"
        '    optLabels[optCount] = "Jump to Group"; optActs[optCount++] = OptAct::Collapse;\n'
        "  }\n"
        "  optLabels[optCount] = tr(STR_DELETE); optActs[optCount++] = OptAct::Delete;\n"
        '  optLabels[optCount] = "Refresh Library"; optActs[optCount++] = OptAct::Rebuild;\n'
        "  std::vector<OptAct> actsVec(optActs, optActs + optCount);\n"
        "  app.clearTapFlash();\n"
        "  optionPopup.show(tr(STR_LIBRARY), title.c_str(), optLabels, optCount, 0,\n"
        "                   [this, path, title, entry, alreadyHidden, actsVec](const int choice) {\n"
        "                     swallowHeldReleases();\n"
        "                     if (choice < 0 || choice >= static_cast<int>(actsVec.size())) return;\n"
        "                     switch (actsVec[static_cast<size_t>(choice)]) {\n"
        "                       case OptAct::Open:\n"
        "                         openBookByPath(path);\n"
        "                         break;\n"
        "                       case OptAct::MarkUnread:\n"
        "                         kindle3::book_unread::markAsUnread(path);\n"
        "                         resolvePinned();\n"
        "                         applyFilter();\n"
        "                         {\n"
        "                           auto& nav = activeNav();\n"
        "                           const int cnt = listCount();\n"
        "                           if (cnt == 0) nav.selected = 0;\n"
        "                           else if (nav.selected > cnt) nav.selected = cnt;\n"
        "                           nav.followOnBuild = true;\n"
        "                         }\n"
        "                         requestUpdate();\n"
        "                         break;\n"
        "                       case OptAct::ToggleHide:\n"
        "                         if (alreadyHidden) kindle3::hidden_books::unhide(path);\n"
        "                         else kindle3::hidden_books::hide(path);\n"
        "                         break;\n"
        "                       case OptAct::Collapse:\n"
        "                         collapseGroups(entry);\n"
        "                         break;\n"
        "                       case OptAct::Delete:\n"
        "                         promptDeleteBookByPath(path, title);\n"
        "                         break;\n"
        "                       case OptAct::Rebuild:\n"
        "                         promptRebuildIndex();\n"
        "                         break;\n"
        "                     }\n"
        "                   });",
        "showRecentBookOptions hide/unhide",
    )

    # 6. resetAfterRebuild & promptRemoveRecentBook: resolvePinned BEFORE applyFilter
    src = replace_once(
        src,
        "  applyFilter();\n"
        "  resolvePinned();",
        "  resolvePinned();\n"
        "  applyFilter();",
        "resetAfterRebuild order",
    )

    src = replace_once(
        src,
        "    if (!result.isCancelled && RECENT_BOOKS.removeByPath(path)) {\n"
        "      resolvePinned();\n",
        "    if (!result.isCancelled && RECENT_BOOKS.removeByPath(path)) {\n"
        "      resolvePinned();\n"
        "      applyFilter();\n",
        "promptRemoveRecentBook refilter",
    )

    # 7. selectTab: Files tab jump + update activeTabIndex/overlap BEFORE applyFilter
    src = replace_once(
        src,
        "  if (index < 0 || index >= TAB_SLOTS) return;\n"
        "  if (toggleIfActive && index == activeTab()) descendingTabs ^= static_cast<uint8_t>(1u << index);\n"
        "  sortOrder = orderForTab(index, descendingTabs);\n"
        "  // The filter and the overlap rows hold positions in the old order, so they\n"
        "  // must be rebuilt.\n"
        "  applyFilter();\n"
        "  activeTabIndex = index;\n"
        "  refreshOverlap();",
        "  if (index < 0 || index >= TAB_SLOTS) return;\n"
        "  if (index == FILES_TAB) {\n"
        "    app.clearTapFlash();\n"
        "    this->index.close();\n"
        "    activityManager.goToFileBrowser();\n"
        "    return;\n"
        "  }\n"
        "  if (toggleIfActive && index == activeTab()) descendingTabs ^= static_cast<uint8_t>(1u << index);\n"
        "  sortOrder = orderForTab(index, descendingTabs);\n"
        "  activeTabIndex = index;\n"
        "  refreshOverlap();\n"
        "  applyFilter();",
        "selectTab Files & order",
    )

    src = replace_once(
        src,
        "fui::TabIndicator LibraryListActivity::tabIndicator(const int index) const {\n"
        "  if (index != activeTab()) return fui::TabIndicator::None;",
        "fui::TabIndicator LibraryListActivity::tabIndicator(const int index) const {\n"
        "  if (index == FILES_TAB || index != activeTab()) return fui::TabIndicator::None;",
        "tabIndicator Files",
    )

    # 8. bookRowCount & rowFor: respect gK3HiddenFilterOn
    src = replace_once(
        src,
        "int LibraryListActivity::bookRowCount() const {\n"
        "  if (!query.empty()) return static_cast<int>(filteredCount);\n"
        "  if (openedOnly()) return pinnedTotal;\n"
        "  // Pinned books already in the index are skipped below the pins, not doubled;\n"
        "  // pinned books the index missed still show, so the difference stays split.\n"
        "  const int pinned = pinnedCount();\n"
        "  return static_cast<int>(index.bookCount()) + (pinned > 0 ? pinned - overlapCount : 0);\n"
        "}",
        "int LibraryListActivity::bookRowCount() const {\n"
        "  if (!query.empty()) return static_cast<int>(filteredCount);\n"
        "  if (openedOnly()) return pinnedTotal;\n"
        "  const int pinned = pinnedCount();\n"
        "  if (gK3HiddenFilterOn) return pinned + static_cast<int>(filteredCount);\n"
        "  return static_cast<int>(index.bookCount()) + (pinned > 0 ? pinned - overlapCount : 0);\n"
        "}",
        "bookRowCount hidden filter",
    )

    src = replace_once(
        src,
        "int LibraryListActivity::rowFor(const int entry) const {\n"
        "  if (!query.empty()) {\n"
        "    if (entry < 0 || entry >= static_cast<int>(filteredCount) || !filtered) return 0;\n"
        "    return filtered[entry];\n"
        "  }\n"
        "  const int pinned = pinnedCount();",
        "int LibraryListActivity::rowFor(const int entry) const {\n"
        "  if (!query.empty()) {\n"
        "    if (entry < 0 || entry >= static_cast<int>(filteredCount) || !filtered) return 0;\n"
        "    return filtered[entry];\n"
        "  }\n"
        "  const int pinned = pinnedCount();\n"
        "  if (gK3HiddenFilterOn) {\n"
        "    const int idx = entry - pinned;\n"
        "    if (idx < 0 || idx >= static_cast<int>(filteredCount) || !filtered) return 0;\n"
        "    return filtered[idx];\n"
        "  }",
        "rowFor hidden filter",
    )

    # 9. applyFilter: filter hidden books even when query is empty
    src = replace_once(
        src,
        "  headerSearchTitle = query.empty() ? std::string() : \"“\" + query + \"”\";\n"
        "  if (query.empty()) return;\n"
        "\n"
        "  const std::string needle = library::fold(query);\n"
        "  const int total = static_cast<int>(index.bookCount());\n"
        "  if (total <= 0) return;\n"
        "\n"
        "  auto matches = makeUniqueNoThrow<uint16_t[]>(static_cast<size_t>(total));\n"
        "  if (!matches) {\n"
        '    LOG_ERR("LIB", "cannot allocate %u-byte search result buffer", static_cast<unsigned>(total * sizeof(uint16_t)));\n'
        "    filterFailed = true;\n"
        "    return;\n"
        "  }\n"
        "\n"
        "  uint16_t matchCount = 0;\n"
        "  std::string author;\n"
        "  for (int row = 0; row < total; row++) {\n"
        "    const uint16_t ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(row));\n"
        "    library::ClixRecord record{};\n"
        "    if (ordinal == 0xFFFF || !index.readRecord(ordinal, record)) continue;\n"
        "    if (library::matchesQuery(std::string_view(record.fold, record.foldLen), needle)) {\n"
        "      matches[matchCount++] = static_cast<uint16_t>(row);\n"
        "      continue;\n"
        "    }\n"
        "    // The stored fold covers the title only, so the author has to be read and\n"
        "    // folded here. That is the search most worth having: the reader who knows\n"
        "    // the author usually also knows where the book is, while \"emily\" finding\n"
        "    // Alice Hunter is the case the shelf exists to answer.\n"
        "    author.clear();\n"
        "    if (index.readAuthor(record, author) && library::matchesQuery(library::fold(author), needle)) {\n"
        "      matches[matchCount++] = static_cast<uint16_t>(row);\n"
        "    }\n"
        "  }",
        "  headerSearchTitle = query.empty() ? std::string() : \"“\" + query + \"”\";\n"
        "  gK3HiddenFilterOn = kindle3::hidden_books::isFilteringActive();\n"
        "  if (query.empty() && !gK3HiddenFilterOn) return;\n"
        "\n"
        "  const std::string needle = query.empty() ? std::string() : library::fold(query);\n"
        "  const int total = static_cast<int>(index.bookCount());\n"
        "  if (total <= 0) return;\n"
        "\n"
        "  auto matches = makeUniqueNoThrow<uint16_t[]>(static_cast<size_t>(total));\n"
        "  if (!matches) {\n"
        '    LOG_ERR("LIB", "cannot allocate %u-byte search result buffer", static_cast<unsigned>(total * sizeof(uint16_t)));\n'
        "    filterFailed = true;\n"
        "    return;\n"
        "  }\n"
        "\n"
        "  const bool skipPinnedOverlap = query.empty() && pinnedCount() > 0 && overlapCount > 0;\n"
        "  uint16_t matchCount = 0;\n"
        "  std::string author;\n"
        "  std::string recPath;\n"
        "  for (int row = 0; row < total; row++) {\n"
        "    if (skipPinnedOverlap && std::binary_search(overlapRows, overlapRows + overlapCount, static_cast<uint16_t>(row))) {\n"
        "      continue;\n"
        "    }\n"
        "    const uint16_t ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(row));\n"
        "    library::ClixRecord record{};\n"
        "    if (ordinal == 0xFFFF || !index.readRecord(ordinal, record)) continue;\n"
        "    if (gK3HiddenFilterOn) {\n"
        "      recPath.clear();\n"
        "      if (index.readPath(record, recPath) && !kindle3::hidden_books::isVisible(recPath)) continue;\n"
        "    }\n"
        "    if (query.empty()) {\n"
        "      matches[matchCount++] = static_cast<uint16_t>(row);\n"
        "      continue;\n"
        "    }\n"
        "    if (library::matchesQuery(std::string_view(record.fold, record.foldLen), needle)) {\n"
        "      matches[matchCount++] = static_cast<uint16_t>(row);\n"
        "      continue;\n"
        "    }\n"
        "    author.clear();\n"
        "    if (index.readAuthor(record, author) && library::matchesQuery(library::fold(author), needle)) {\n"
        "      matches[matchCount++] = static_cast<uint16_t>(row);\n"
        "    }\n"
        "  }",
        "applyFilter hidden books",
    )

    # 10. rowTextFor: tag hidden books with " (Hidden)" while Shift+H reveal is active
    src = replace_once(
        src,
        "    title = book->title;\n"
        "    author = book->author;\n"
        "    if (fileName) *fileName = book->path;\n"
        "    return true;",
        "    title = book->title;\n"
        "    if (kindle3::hidden_books::isRevealActive() && kindle3::hidden_books::isHidden(book->path)) {\n"
        '      title += " (Hidden)";\n'
        "    }\n"
        "    author = book->author;\n"
        "    if (fileName) *fileName = book->path;\n"
        "    return true;",
        "rowTextFor store hidden tag",
    )

    src = replace_once(
        src,
        "    if (!index.readTitle(record, title) || title.empty()) index.readName(record, title);\n"
        "    if (fileName) index.readName(record, *fileName);",
        "    if (!index.readTitle(record, title) || title.empty()) index.readName(record, title);\n"
        "    if (kindle3::hidden_books::isRevealActive()) {\n"
        "      std::string recPath;\n"
        "      if (index.readPath(record, recPath) && kindle3::hidden_books::isHidden(recPath)) {\n"
        '        title += " (Hidden)";\n'
        "      }\n"
        "    }\n"
        "    if (fileName) index.readName(record, *fileName);",
        "rowTextFor index hidden tag",
    )

    # 11. handleCustomInput: instant Shift+H refresh + Left/Right tab switch + Menu opens book options
    src = replace_once(
        src,
        "bool LibraryListActivity::handleCustomInput() {\n"
        "  if (optionPopup.handleInput(mappedInput, [this] { requestUpdate(); })) return true;",
        "bool LibraryListActivity::handleCustomInput() {\n"
        "  if (optionPopup.handleInput(mappedInput, [this] { requestUpdate(); })) return true;\n"
        "\n"
        "  const uint32_t curHiddenGen = kindle3::hidden_books::generation();\n"
        "  if (gK3LibHiddenGen != curHiddenGen) {\n"
        "    RenderLock lock(*this);\n"
        "    gK3LibHiddenGen = curHiddenGen;\n"
        "    resolvePinned();\n"
        "    applyFilter();\n"
        "    auto& nav = activeNav();\n"
        "    const int cnt = listCount();\n"
        "    if (cnt == 0) nav.selected = 0;\n"
        "    else if (nav.selected > cnt) nav.selected = cnt;\n"
        "    nav.followOnBuild = true;\n"
        "    lock.unlock();\n"
        "    requestUpdate();\n"
        "    return true;\n"
        "  }\n"
        "\n"
        "  if (tabsFocused() && !degraded) {\n"
        "    if (gpio.wasPressed(HalGPIO::BTN_RIGHT)) {\n"
        "      stepTab(1);\n"
        "      return true;\n"
        "    }\n"
        "    if (gpio.wasPressed(HalGPIO::BTN_LEFT)) {\n"
        "      stepTab(-1);\n"
        "      return true;\n"
        "    }\n"
        "  }\n"
        "\n"
        "  if (mappedInput.wasReleased(MappedInputManager::Button::Power)) {\n"
        "    if (!tabsFocused() && !groupsCollapsed && listCount() > 0) {\n"
        "      showRecentBookOptions(selectedEntry());\n"
        "    } else {\n"
        "      const bool rev = kindle3::hidden_books::isRevealActive();\n"
        '      const char* libOpts[3];\n'
        "      int n = 0;\n"
        '      libOpts[n++] = "Refresh Library";\n'
        '      if (!degraded) libOpts[n++] = "Search Books";\n'
        '      libOpts[n++] = rev ? "Hide Hidden Books" : "Show Hidden Books";\n'
        "      const bool hasSearch = !degraded;\n"
        "      app.clearTapFlash();\n"
        '      optionPopup.show("Library", libOpts, n, 0, [this, hasSearch](const int choice) {\n'
        "        swallowHeldReleases();\n"
        "        if (choice == 0) {\n"
        "          promptRebuildIndex();\n"
        "        } else if (hasSearch && choice == 1) {\n"
        "          openSearch();\n"
        "        } else {\n"
        "          kindle3::hidden_books::toggleReveal();\n"
        "        }\n"
        "      });\n"
        "      requestUpdate();\n"
        "    }\n"
        "    return true;\n"
        "  }",
        "handleCustomInput hidden/tabs/menu",
    )

    # 11b. Make Menu -> Refresh Library clearly discoverable in Library's footer help line
    src = replace_once(
        src,
        "  if (tabsFocused() && !degraded)\n"
        "    help = tr(STR_LIBRARY_HOLD_SORT);\n"
        "  else if (!tabsFocused() && isRecentSort(sortOrder) && listCount() > 0)\n"
        "    help = tr(STR_LIBRARY_HOLD_OPTIONS);  // recent rows: hold opens the row menu\n"
        "  else if (!tabsFocused() && deleteEligible() && listCount() > 0)\n"
        "    help = tr(STR_HOLD_OPEN_TO_DELETE);\n"
        "  else if (!tabsFocused() && groupable())\n"
        "    help = tr(STR_LIBRARY_HOLD_GROUPS);",
        "  if (tabsFocused() && !degraded)\n"
        '    help = "Menu: Refresh · Hold: Sort";\n'
        "  else if (!tabsFocused() && listCount() > 0)\n"
        '    help = "Menu: Options / Refresh";\n'
        "  else\n"
        '    help = "Menu: Refresh Library";',
        "drawHoldHelp menu refresh hint",
    )

    # 12. Confirm long-press on any book row opens the unified options menu (including Hide/Unhide)
    src = replace_once(
        src,
        "    } else if (isRecentSort(sortOrder)) {\n"
        "      showRecentBookOptions(selectedEntry());\n"
        "    } else if (deleteEligible()) {\n"
        "      if (count > 0) promptDeleteBook(selectedEntry());\n"
        "    } else if (!groupsCollapsed && groupable()) {\n"
        "      collapseGroups(selectedEntry());",
        "    } else if (!groupsCollapsed && count > 0) {\n"
        "      showRecentBookOptions(selectedEntry());",
        "handleButtons long press options",
    )

    # 13. Header title shows "Library · Hidden" when Shift+H reveal is active
    src = replace_once(
        src,
        "const char* LibraryListActivity::headerTitle() const {\n"
        "  if (!headerSearchTitle.empty()) return headerSearchTitle.c_str();\n"
        "  return degraded ? tr(STR_LIBRARY_TITLE_UNSORTED) : tr(STR_LIBRARY);\n"
        "}",
        "const char* LibraryListActivity::headerTitle() const {\n"
        "  if (!headerSearchTitle.empty()) return headerSearchTitle.c_str();\n"
        '  if (!degraded && kindle3::hidden_books::isRevealActive()) return "Library · Hidden";\n'
        "  return degraded ? tr(STR_LIBRARY_TITLE_UNSORTED) : tr(STR_LIBRARY);\n"
        "}",
        "headerTitle reveal indicator",
    )

    open(dst_path, "w", encoding="utf-8").write(src)


if __name__ == "__main__":
    main()
