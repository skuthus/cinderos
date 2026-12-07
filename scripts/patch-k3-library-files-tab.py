#!/usr/bin/env python3
"""Patch LibraryListActivity for CinderOS (K3, DXG, & PW1) without modifying upstream crosspoint-reader/:
  1. Adds 4th 'Files' tab linking directly to FileBrowserActivity.
  2. Enables 1-press Left/Right tab switching when the tab strip has focus.
  3. Integrates Hide/Unhide Books (Kindle3HiddenBooks.h) across Recent, Title, Author, and Search,
     with instant live refresh on Shift+H reveal and 'Hide Book' / 'Unhide Book' via Menu or long-press Select.
  4. Enables PW1 touch support: KeyboardEntryActivity search, 1-tap Back with 72x72 HeaderBackTapTarget,
     generously spaced 56x56 (72x72 hit) Search/Refresh header buttons, strict scroll-vs-back swipe
     disambiguation, and cross-tab coordination from FileBrowserActivity.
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
        '#include <atomic>\n'
        '#include <cstdlib>\n'
        '#include "Kindle3BookUnread.h"\n'
        '#include "Kindle3FinishedBooks.h"\n'
        '#include "Kindle3HiddenBooks.h"\n'
        '#include "KindleKeyboardInput.h"\n'
        '#include "activities/ActivityManager.h"\n'
        '#include "components/HeaderBackTapTarget.h"\n'
        'extern ActivityManager activityManager;\n'
        'extern HalGPIO gpio;\n'
        'namespace kindle3::library_nav {\n'
        'std::atomic<int> pendingTab{-1};\n'
        '}  // namespace kindle3::library_nav\n'
        'namespace {\n'
        'uint32_t gK3LibHiddenGen = 0;\n'
        'uint32_t gK3LibFinishedGen = 0;\n'
        'std::vector<RecentBook> gK3VisiblePinned;\n'
        'bool gK3HiddenFilterOn = false;\n'
        'bool gK3LibLiveSearch = false;\n'
        'std::string gK3LiveHeaderBuf;\n'
        'enum class K3TouchSwipe { None, Back, Vertical, Swallow };\n'
        'K3TouchSwipe classifyTouchSwipe(const MappedInputManager& mappedInput, const GfxRenderer& renderer) {\n'
        '  if (!mappedInput.hasTouch()) return K3TouchSwipe::None;\n'
        '  float nxs = 0.0f, nys = 0.0f, nxe = 0.0f, nye = 0.0f;\n'
        '  if (!gpio.wasSwipe(nxs, nys, nxe, nye)) return K3TouchSwipe::None;\n'
        '  int sx = 0, sy = 0, ex = 0, ey = 0;\n'
        '  renderer.tapToLogical(nxs, nys, sx, sy);\n'
        '  renderer.tapToLogical(nxe, nye, ex, ey);\n'
        '  const int dx = ex - sx;\n'
        '  const int dy = ey - sy;\n'
        '  const int adx = std::abs(dx);\n'
        '  const int ady = std::abs(dy);\n'
        '  if (dx >= 96 && adx >= ady * 2) return K3TouchSwipe::Back;\n'
        '  if (ady >= adx) return K3TouchSwipe::Vertical;\n'
        '  return K3TouchSwipe::Swallow;\n'
        '}\n'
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

    # 3. onEnter / onExit / openBookByPath: hidden & finished generation + clean live-search lifecycle + pending tab
    src = replace_once(
        src,
        "  resolvePinned();\n",
        "  gK3LibLiveSearch = false;\n"
        "  kindle3::keyboard::setTextInputActive(false);\n"
        "  kindle3::keyboard::clearTypeahead();\n"
        "  gK3LibHiddenGen = kindle3::hidden_books::generation();\n"
        "  gK3LibFinishedGen = kindle3::finished_books::generation();\n"
        "  const int pendingTab = kindle3::library_nav::pendingTab.exchange(-1, std::memory_order_acq_rel);\n"
        "  if (pendingTab >= RECENT_TAB && pendingTab < FILES_TAB) {\n"
        "    activeTabIndex = pendingTab;\n"
        "    sortOrder = orderForTab(pendingTab, descendingTabs);\n"
        "  }\n"
        "  resolvePinned();\n"
        "  applyFilter();\n",
        "onEnter hidden filter init",
    )

    src = replace_once(
        src,
        "void LibraryListActivity::onExit() {\n"
        "  index.close();\n"
        "  Activity::onExit();\n"
        "}",
        "void LibraryListActivity::onExit() {\n"
        "  gK3LibLiveSearch = false;\n"
        "  kindle3::keyboard::setTextInputActive(false);\n"
        "  kindle3::keyboard::clearTypeahead();\n"
        "  if (mappedInput.hasTouch()) HeaderBackTapTarget::clear();\n"
        "  index.close();\n"
        "  Activity::onExit();\n"
        "}",
        "onExit live search cleanup",
    )

    src = replace_once(
        src,
        "void LibraryListActivity::openBookByPath(const std::string& path) {\n"
        "  app.clearTapFlash();\n"
        "  index.close();\n"
        "  onSelectBook(path);\n"
        "}",
        "void LibraryListActivity::openBookByPath(const std::string& path) {\n"
        "  gK3LibLiveSearch = false;\n"
        "  kindle3::keyboard::setTextInputActive(false);\n"
        "  kindle3::keyboard::clearTypeahead();\n"
        "  app.clearTapFlash();\n"
        "  index.close();\n"
        "  onSelectBook(path);\n"
        "}",
        "openBookByPath live search cleanup",
    )

    # 3b. openSearch: K3 physical-keyboard inline live search, PW1 KeyboardEntryActivity touch keyboard
    src = replace_once(
        src,
        "void LibraryListActivity::openSearch() {\n"
        "  app.clearTapFlash();\n"
        "  // No key filtering here on purpose. Greying out the letters that lead nowhere\n"
        "  // was built, tested on device and removed: a letter you can see but cannot\n"
        "  // reach reads as a broken keyboard, and the eye keeps returning to it.\n"
        "  auto keyboard = makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, tr(STR_LIBRARY_SEARCH), query, 48,\n"
        "                                                           InputType::Text);\n"
        "  if (!keyboard) {\n"
        '    LOG_ERR("LIB", "OOM: search keyboard");\n'
        "    return;\n"
        "  }\n"
        "  startActivityForResult(std::move(keyboard), [this](const ActivityResult& result) {\n"
        "    swallowHeldReleases();\n"
        "    if (result.isCancelled) return;\n"
        "    query = std::get<KeyboardResult>(result.data).text;\n"
        "    applyFilter();\n"
        "    auto& nav = activeNav();\n"
        "    if (!query.empty() && filteredCount == 0 && !degraded) {\n"
        "      // Up from the tab bar reopens Search even with no results.\n"
        "      nav.selected = 0;\n"
        "    } else {\n"
        "      // A non-empty result belongs to the list: land on\n"
        "      // its first surviving row, not on the strip.\n"
        "      nav.selected = 1;\n"
        "    }\n"
        "    nav.top = 0;\n"
        "    requestUpdate();\n"
        "  });\n"
        "}",
        "void LibraryListActivity::openSearch() {\n"
        "  app.clearTapFlash();\n"
        "  if (!mappedInput.hasTouch()) {\n"
        "    groupsCollapsed = false;\n"
        "    gK3LibLiveSearch = true;\n"
        "    kindle3::keyboard::setTextInputActive(true);\n"
        "    requestUpdate();\n"
        "    return;\n"
        "  }\n"
        "  auto keyboard = makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, tr(STR_LIBRARY_SEARCH), query, 48,\n"
        "                                                           InputType::Text);\n"
        "  if (!keyboard) {\n"
        '    LOG_ERR("LIB", "OOM: search keyboard");\n'
        "    return;\n"
        "  }\n"
        "  startActivityForResult(std::move(keyboard), [this](const ActivityResult& result) {\n"
        "    swallowHeldReleases();\n"
        "    if (result.isCancelled) return;\n"
        "    query = std::get<KeyboardResult>(result.data).text;\n"
        "    applyFilter();\n"
        "    auto& nav = activeNav();\n"
        "    nav.selected = (!query.empty() && listCount() > 0) ? 1 : 0;\n"
        "    nav.top = 0;\n"
        "    requestUpdate();\n"
        "  });\n"
        "}",
        "openSearch inline live search & touch keyboard",
    )

    # 3c. handleBackAction: exit live search & clear query; 1-tap Back to Home on touch
    src = replace_once(
        src,
        "void LibraryListActivity::handleBackAction() {\n"
        "  auto& nav = activeNav();\n"
        "  if (!query.empty()) {\n"
        "    query.clear();\n"
        "    applyFilter();\n"
        "    nav.selected = 0;\n"
        "    nav.top = 0;\n"
        "    requestUpdate();\n"
        "  } else if (groupsCollapsed) {\n"
        "    restoreExpandedList();\n"
        "  } else if (!tabsFocused() && !degraded) {\n"
        "    // Keep the current list and viewport while returning focus to the tabs.\n"
        "    nav.selected = 0;\n"
        "    requestUpdate();\n"
        "  } else {\n"
        "    onGoHome();\n"
        "  }\n"
        "}",
        "void LibraryListActivity::handleBackAction() {\n"
        "  auto& nav = activeNav();\n"
        "  if (gK3LibLiveSearch || !query.empty()) {\n"
        "    gK3LibLiveSearch = false;\n"
        "    kindle3::keyboard::setTextInputActive(false);\n"
        "    kindle3::keyboard::clearTypeahead();\n"
        "    query.clear();\n"
        "    applyFilter();\n"
        "    nav.selected = 0;\n"
        "    nav.top = 0;\n"
        "    requestUpdate();\n"
        "  } else if (groupsCollapsed) {\n"
        "    restoreExpandedList();\n"
        "  } else if (!mappedInput.hasTouch() && !tabsFocused() && !degraded) {\n"
        "    // Keep the current list and viewport while returning focus to the tabs.\n"
        "    nav.selected = 0;\n"
        "    requestUpdate();\n"
        "  } else {\n"
        "    onGoHome();\n"
        "  }\n"
        "}",
        "handleBackAction clear live search & 1-tap touch back",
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
        "  gK3LibLiveSearch = false;\n"
        "  kindle3::keyboard::setTextInputActive(false);\n"
        "  const bool alreadyHidden = kindle3::hidden_books::isHidden(path);\n"
        "  const bool alreadyFinished = kindle3::finished_books::isFinished(path);\n"
        "  const bool canCollapse = !groupsCollapsed && groupable() && query.empty();\n"
        "  enum class OptAct { Open, ToggleFinished, MarkUnread, ToggleHide, Collapse, Delete, Rebuild };\n"
        "  const char* optLabels[7];\n"
        "  OptAct optActs[7];\n"
        "  int optCount = 0;\n"
        "  optLabels[optCount] = tr(STR_OPEN); optActs[optCount++] = OptAct::Open;\n"
        '  optLabels[optCount] = alreadyFinished ? "Unmark Finished" : "Mark as Finished"; optActs[optCount++] = OptAct::ToggleFinished;\n'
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
        "                   [this, path, title, entry, alreadyHidden, alreadyFinished, actsVec](const int choice) {\n"
        "                     swallowHeldReleases();\n"
        "                     if (choice < 0 || choice >= static_cast<int>(actsVec.size())) return;\n"
        "                     switch (actsVec[static_cast<size_t>(choice)]) {\n"
        "                       case OptAct::Open:\n"
        "                         openBookByPath(path);\n"
        "                         break;\n"
        "                       case OptAct::ToggleFinished:\n"
        "                         if (alreadyFinished) kindle3::finished_books::unmarkFinished(path);\n"
        "                         else kindle3::finished_books::markFinished(path);\n"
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

    # 10. rowTextFor: tag finished books with " · Finished" and hidden books with " (Hidden)"
    src = replace_once(
        src,
        "    title = book->title;\n"
        "    author = book->author;\n"
        "    if (fileName) *fileName = book->path;\n"
        "    return true;",
        "    title = book->title;\n"
        "    if (kindle3::finished_books::isFinished(book->path)) {\n"
        '      title += " · Finished";\n'
        "    }\n"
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
        "    {\n"
        "      std::string recPath;\n"
        "      if (index.readPath(record, recPath)) {\n"
        "        if (kindle3::finished_books::isFinished(recPath)) {\n"
        '          title += " · Finished";\n'
        "        }\n"
        "        if (kindle3::hidden_books::isRevealActive() && kindle3::hidden_books::isHidden(recPath)) {\n"
        '          title += " (Hidden)";\n'
        "        }\n"
        "      }\n"
        "    }\n"
        "    if (fileName) index.readName(record, *fileName);",
        "rowTextFor index hidden tag",
    )

    # 11. handleCustomInput: instant Shift+H/Finished refresh + live QWERTY search + Left/Right tab switch + Menu
    src = replace_once(
        src,
        "bool LibraryListActivity::handleCustomInput() {\n"
        "  if (optionPopup.handleInput(mappedInput, [this] { requestUpdate(); })) return true;",
        "bool LibraryListActivity::handleCustomInput() {\n"
        "  if (optionPopup.handleInput(mappedInput, [this] { requestUpdate(); })) return true;\n"
        "\n"
        "  const uint32_t curHiddenGen = kindle3::hidden_books::generation();\n"
        "  const uint32_t curFinishedGen = kindle3::finished_books::generation();\n"
        "  if (gK3LibHiddenGen != curHiddenGen || gK3LibFinishedGen != curFinishedGen) {\n"
        "    RenderLock lock(*this);\n"
        "    gK3LibHiddenGen = curHiddenGen;\n"
        "    gK3LibFinishedGen = curFinishedGen;\n"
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
        "  if (!mappedInput.hasTouch() && !degraded) {\n"
        "    if (gK3LibLiveSearch) {\n"
        "      bool searchChanged = false;\n"
        "      bool searchEnter = false;\n"
        "      kindle3::keyboard::KeyEvent ev;\n"
        "      while (kindle3::keyboard::popKey(ev)) {\n"
        "        if (ev.type == kindle3::keyboard::KeyEventType::Char && ev.ch >= 32 && ev.ch <= 126) {\n"
        "          if (query.size() < 48) {\n"
        "            query.push_back(ev.ch);\n"
        "            searchChanged = true;\n"
        "          }\n"
        "        } else if (ev.type == kindle3::keyboard::KeyEventType::Backspace) {\n"
        "          if (!query.empty()) {\n"
        "            query.pop_back();\n"
        "            searchChanged = true;\n"
        "          }\n"
        "          if (query.empty()) {\n"
        "            gK3LibLiveSearch = false;\n"
        "            kindle3::keyboard::setTextInputActive(false);\n"
        "            searchChanged = true;\n"
        "          }\n"
        "        } else if (ev.type == kindle3::keyboard::KeyEventType::ClearAll) {\n"
        "          query.clear();\n"
        "          gK3LibLiveSearch = false;\n"
        "          kindle3::keyboard::setTextInputActive(false);\n"
        "          searchChanged = true;\n"
        "        } else if (ev.type == kindle3::keyboard::KeyEventType::Enter) {\n"
        "          searchEnter = true;\n"
        "        }\n"
        "      }\n"
        "      if (searchChanged) {\n"
        "        RenderLock lock(*this);\n"
        "        groupsCollapsed = false;\n"
        "        applyFilter();\n"
        "        auto& nav = activeNav();\n"
        "        nav.selected = (!query.empty() && listCount() > 0) ? 1 : 0;\n"
        "        nav.top = 0;\n"
        "        nav.followOnBuild = true;\n"
        "        lock.unlock();\n"
        "        requestUpdate();\n"
        "        return true;\n"
        "      }\n"
        "      if (searchEnter) {\n"
        "        gK3LibLiveSearch = false;\n"
        "        kindle3::keyboard::setTextInputActive(false);\n"
        "        if (!tabsFocused() && listCount() > 0) {\n"
        "          openSelectedBook();\n"
        "        } else if (listCount() > 0) {\n"
        "          auto& nav = activeNav();\n"
        "          nav.selected = 1;\n"
        "          nav.followOnBuild = true;\n"
        "          requestUpdate();\n"
        "        } else {\n"
        "          requestUpdate();\n"
        "        }\n"
        "        return true;\n"
        "      }\n"
        "    } else {\n"
        "      char ch = 0;\n"
        "      bool startedSearch = false;\n"
        "      while (kindle3::keyboard::popTypeahead(ch)) {\n"
        "        const bool isTrigger = (ch == '.' || ch == '/');\n"
        "        const bool isAlnum = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9');\n"
        "        if (!isTrigger && !isAlnum) continue;\n"
        "        if (!startedSearch) {\n"
        "          startedSearch = true;\n"
        "          groupsCollapsed = false;\n"
        "          gK3LibLiveSearch = true;\n"
        "          kindle3::keyboard::setTextInputActive(true);\n"
        "        }\n"
        "        if (!isTrigger && query.size() < 48) {\n"
        "          query.push_back(ch);\n"
        "        }\n"
        "      }\n"
        "      if (startedSearch) {\n"
        "        RenderLock lock(*this);\n"
        "        applyFilter();\n"
        "        auto& nav = activeNav();\n"
        "        nav.selected = (!query.empty() && listCount() > 0) ? 1 : 0;\n"
        "        nav.top = 0;\n"
        "        nav.followOnBuild = true;\n"
        "        lock.unlock();\n"
        "        requestUpdate();\n"
        "        return true;\n"
        "      }\n"
        "    }\n"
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
        "    gK3LibLiveSearch = false;\n"
        "    kindle3::keyboard::setTextInputActive(false);\n"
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

    # 11b. Make Type-to-Search & Menu -> Refresh clearly discoverable in Library's footer help line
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
        "  if (gK3LibLiveSearch)\n"
        '    help = "Type to search · Del: Undo · Back: Clear";\n'
        "  else if (!query.empty())\n"
        '    help = "Type to refine · Back: Clear Search";\n'
        "  else if (tabsFocused() && !degraded)\n"
        '    help = "Type or . to search · Menu: Refresh";\n'
        "  else if (!tabsFocused() && listCount() > 0)\n"
        '    help = "Type to search · Menu: Options";\n'
        "  else\n"
        '    help = "Menu: Refresh Library";',
        "drawHoldHelp menu refresh hint",
    )

    # 12. Strict scroll-vs-back swipe disambiguation + long-press on any book row opens unified options menu
    src = replace_once(
        src,
        "bool LibraryListActivity::handleButtons() {\n"
        "  const int count = listCount();",
        "bool LibraryListActivity::handleButtons() {\n"
        "  const int count = listCount();\n"
        "\n"
        "  switch (classifyTouchSwipe(mappedInput, renderer)) {\n"
        "    case K3TouchSwipe::Back:\n"
        "      if (routingReady()) app.route(fui::InputSnapshot{.touchReleased = true, .touchX = -1, .touchY = -1});\n"
        "      handleBackAction();\n"
        "      return true;\n"
        "    case K3TouchSwipe::Vertical:\n"
        "      return false;\n"
        "    case K3TouchSwipe::Swallow:\n"
        "      if (routingReady()) app.route(fui::InputSnapshot{.touchReleased = true, .touchX = -1, .touchY = -1});\n"
        "      return true;\n"
        "    case K3TouchSwipe::None:\n"
        "      break;\n"
        "  }",
        "handleButtons swipe disambiguation",
    )

    src = replace_once(
        src,
        "  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {\n"
        "    handleBackAction();\n"
        "    return true;\n"
        "  }",
        "  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {\n"
        "    if (mappedInput.hasTouch() && routingReady()) {\n"
        "      app.route(fui::InputSnapshot{.touchReleased = true, .touchX = -1, .touchY = -1});\n"
        "    }\n"
        "    handleBackAction();\n"
        "    return true;\n"
        "  }",
        "handleButtons Back clear active touch",
    )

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

    # 12b. Touch header: generous 72x72 HeaderBackTapTarget + spaced 56x56 (72x72 hit) Refresh/Search buttons
    src = replace_once(
        src,
        "  if (mappedInput.hasTouch()) {\n"
        "    header.leadingIcon = fui::bitmapFromIcon(icon_header_back_32);\n"
        "    header.leadingAction = ACTION_BACK;\n"
        "  }\n"
        "  if (!degraded) {\n"
        "    // Keep both touch actions together on the right; button boards reach\n"
        "    // rebuild through the row options menu.\n"
        "    header.trailingIcon = fui::bitmapFromIcon(icon_search_32);\n"
        "    header.trailingAction = ACTION_SEARCH;\n"
        "    if (mappedInput.hasTouch()) {\n"
        "      header.trailingAdjacentIcon = fui::bitmapFromIcon(icon_refresh_cw_32);\n"
        "      header.trailingAdjacentAction = ACTION_REBUILD;\n"
        "    }\n"
        "    // Vertical placement comes from applyHeaderStatus: buttons center on the\n"
        "    // unified band.\n"
        "  }\n"
        "  const auto frameRect = screen.frame().screen();\n"
        "  // Header and tabs share a screen-relative boundary, independent of bezel insets.\n"
        "  const fui::Rect band = BaseTheme::headerBand(renderer,\n"
        "                                               fui::Rect{frameRect.x, static_cast<int16_t>(metrics.topPadding),\n"
        "                                                         frameRect.width, static_cast<int16_t>(metrics.headerHeight)},\n"
        "                                               header);\n"
        "  fui::header(screen.frame(), band, header);",
        "  if (mappedInput.hasTouch()) {\n"
        "    header.leadingIcon = fui::bitmapFromIcon(icon_header_back_32);\n"
        "    header.leadingAction = ACTION_BACK;\n"
        "    header.leadingStyles = fui::plainStyles(fui::Paint::solid(fui::Color::Black));\n"
        "  }\n"
        "  const bool customTouchHeaderActions = mappedInput.hasTouch() && !degraded;\n"
        "  if (!degraded && !customTouchHeaderActions) {\n"
        "    // Non-touch boards keep the single Search trailing icon; rebuild lives in\n"
        "    // the row/library options menu. Touch boards draw spaced Search & Refresh\n"
        "    // buttons below instead of fui::header()'s 4px-apart trailing pair.\n"
        "    header.trailingIcon = fui::bitmapFromIcon(icon_search_32);\n"
        "    header.trailingAction = ACTION_SEARCH;\n"
        "  }\n"
        "  const auto frameRect = screen.frame().screen();\n"
        "  // Header and tabs share a screen-relative boundary, independent of bezel insets.\n"
        "  const fui::Rect band = BaseTheme::headerBand(renderer,\n"
        "                                               fui::Rect{frameRect.x, static_cast<int16_t>(metrics.topPadding),\n"
        "                                                         frameRect.width, static_cast<int16_t>(metrics.headerHeight)},\n"
        "                                               header);\n"
        "  if (mappedInput.hasTouch()) {\n"
        "    HeaderBackTapTarget::set(band.x + 4, band.y + 4 + header.actionOffsetY, header.leadingSize,\n"
        "                             header.leadingSize);\n"
        "  }\n"
        "  int16_t touchBtnSize = 0;\n"
        "  int16_t touchBtnY = 0;\n"
        "  int16_t searchBtnX = 0;\n"
        "  int16_t refreshBtnX = 0;\n"
        "  if (customTouchHeaderActions) {\n"
        "    const int16_t baseBtnH = header.trailingSize > 0 ? header.trailingSize : static_cast<int16_t>(band.height - 8);\n"
        "    const int16_t minTop = static_cast<int16_t>(band.y + header.status.stripHeight + 2);\n"
        "    const int16_t maxBottom = static_cast<int16_t>(band.bottom() - std::max<int16_t>(2, theme.headerUnderline + 1));\n"
        "    const int16_t availH = std::max<int16_t>(baseBtnH, static_cast<int16_t>(maxBottom - minTop));\n"
        "    touchBtnSize = std::min<int16_t>(std::max<int16_t>(56, baseBtnH), availH);\n"
        "    touchBtnY = static_cast<int16_t>(band.y + 4 + header.actionOffsetY - (touchBtnSize - baseBtnH) / 2);\n"
        "    if (touchBtnY < minTop) touchBtnY = minTop;\n"
        "    if (touchBtnY + touchBtnSize > maxBottom) touchBtnY = static_cast<int16_t>(maxBottom - touchBtnSize);\n"
        "    searchBtnX = static_cast<int16_t>(band.right() - 16 - touchBtnSize);\n"
        "    refreshBtnX = static_cast<int16_t>(searchBtnX - 28 - touchBtnSize);\n"
        "    const int16_t sidePad = header.sidePadding < 0 ? 6 : header.sidePadding;\n"
        "    const int16_t titleRight = static_cast<int16_t>(refreshBtnX - 12);\n"
        "    const int16_t defaultTitleRight = static_cast<int16_t>(band.right() - sidePad);\n"
        "    if (defaultTitleRight > titleRight) {\n"
        "      header.rightReserve = static_cast<int16_t>(defaultTitleRight - titleRight);\n"
        "    }\n"
        "  }\n"
        "  fui::header(screen.frame(), band, header);\n"
        "  if (customTouchHeaderActions) {\n"
        "    const int16_t padTop = std::min<int16_t>(\n"
        "        8, std::max<int16_t>(0, static_cast<int16_t>(touchBtnY - (band.y + header.status.stripHeight))));\n"
        "    const int16_t padBottom = std::min<int16_t>(\n"
        "        8, std::max<int16_t>(0, static_cast<int16_t>(band.bottom() - (touchBtnY + touchBtnSize))));\n"
        "    const int16_t minTouch = std::max<int16_t>(theme.minTouchSize, 68);\n"
        "    const fui::Insets hitPad{padTop, 8, padBottom, 8};\n"
        "    const auto drawHeaderBtn = [&](const freeink::Icon& icon, const fui::ActionId action, const int16_t x) {\n"
        "      fui::ButtonProps btn;\n"
        "      btn.icon = fui::bitmapFromIcon(icon);\n"
        "      btn.action = action;\n"
        "      btn.styles = header.trailingStyles;\n"
        "      btn.minTouchSize = minTouch;\n"
        "      btn.hitPadding = hitPad;\n"
        "      fui::button(screen.frame(), fui::Rect{x, touchBtnY, touchBtnSize, touchBtnSize}, btn);\n"
        "    };\n"
        "    drawHeaderBtn(icon_refresh_cw_32, ACTION_REBUILD, refreshBtnX);\n"
        "    drawHeaderBtn(icon_search_32, ACTION_SEARCH, searchBtnX);\n"
        "  }",
        "buildHeader HeaderBackTapTarget & spaced touch buttons",
    )

    # 13. Header title shows live search query, clean touch search query, or "Library · Hidden" when Shift+H reveal is active
    src = replace_once(
        src,
        "const char* LibraryListActivity::headerTitle() const {\n"
        "  if (!headerSearchTitle.empty()) return headerSearchTitle.c_str();\n"
        "  return degraded ? tr(STR_LIBRARY_TITLE_UNSORTED) : tr(STR_LIBRARY);\n"
        "}",
        "const char* LibraryListActivity::headerTitle() const {\n"
        "  if (gK3LibLiveSearch) {\n"
        '    gK3LiveHeaderBuf = "Search: " + query + "_";\n'
        "    return gK3LiveHeaderBuf.c_str();\n"
        "  }\n"
        "  if (mappedInput.hasTouch() && !query.empty()) {\n"
        '    gK3LiveHeaderBuf = "Search: " + query;\n'
        "    return gK3LiveHeaderBuf.c_str();\n"
        "  }\n"
        "  if (!headerSearchTitle.empty()) return headerSearchTitle.c_str();\n"
        '  if (!degraded && kindle3::hidden_books::isRevealActive()) return "Library · Hidden";\n'
        "  return degraded ? tr(STR_LIBRARY_TITLE_UNSORTED) : tr(STR_LIBRARY);\n"
        "}",
        "headerTitle reveal indicator",
    )

    open(dst_path, "w", encoding="utf-8").write(src)


if __name__ == "__main__":
    main()
