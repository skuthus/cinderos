#!/usr/bin/env python3
"""Inject Kindle Keyboard 3 optimizations into EpubReaderActivity.cpp at build time
without modifying the upstream crosspoint-reader submodule:
  1. Single-pass full-frame grayscale (STRIP_ROWS = gh: 17 passes -> 3 passes)
  2. Snappy consecutive page turns (kMinManualTurnGapMs = 40)
  3. 4-slot bidirectional 4bpp page cache (N-1, N, N+1, N+2 -> ~0.5 ms CPU turn latency)
  4. Zero-stall background next-chapter pre-indexing (spine + 1 when within last 2 pages)
  5. Background EPUB RAM page-cache pre-warming (POSIX_FADV_WILLNEED + <= 8 MB sequential read)
  6. Debounced progress.bin writes (~1.5 s) with guaranteed flush on chapter change/exit/sleep/USB
  7. Adaptive idle poll() background-work signaling for low idle battery drain
"""

import sys


def replace_once(src: str, old: str, new: str, label: str) -> str:
    if old not in src:
        raise RuntimeError(f"K3 EpubReaderActivity hook mismatch: {label}")
    return src.replace(old, new, 1)


def main() -> None:
    if len(sys.argv) != 3:
        sys.exit("usage: patch-k3-epub-reader.py <in.cpp> <out.cpp>")

    with open(sys.argv[1], "r", encoding="utf-8") as f:
        s = f.read()

    # 1. Includes, deferred progress saver, next-chapter prebuilder & EPUB RAM page-cache warmer
    s = replace_once(
        s,
        '#include "EpubReaderActivity.h"',
        '#include "EpubReaderActivity.h"\n'
        '#include "EpubReaderUtils.h"\n'
        '#include "Kindle3ClipNoteIntent.h"\n'
        '#include "Kindle3NotesExport.h"\n'
        '#include "Kindle3PageCache.h"\n'
        '#include "Kindle3ReaderJump.h"\n'
        '#include "Kindle3ReadingStats.h"\n'
        '#include "Kindle3TextTone.h"\n'
        '#include "NoteEditorActivity.h"\n'
        '#include "PageHighlightsActivity.h"\n'
        '#include "ShortcutsActivity.h"\n'
        '#include <HalPowerManager.h>\n'
        '#include <ctime>\n'
        '#include <fcntl.h>\n'
        '#include <sys/stat.h>\n'
        '#include <thread>\n'
        '#include <unistd.h>\n'
        'namespace kindle3::input {\n'
        'void setBackgroundWorkPending(bool pending);\n'
        'bool consumeTextSettingsRequest();\n'
        '}\n'
        'namespace kindle3::progress {\n'
        'void registerFlushCallback(void (*fn)());\n'
        '}\n'
        'namespace {\n'
        'struct K3DeferredProgress {\n'
        '  Epub* epub = nullptr;\n'
        '  int spine = -1;\n'
        '  int page = -1;\n'
        '  int pageCount = 0;\n'
        '  std::optional<uint32_t> offset;\n'
        '  unsigned long dirtyAtMs = 0;\n'
        '  bool dirty = false;\n'
        '  void schedule(Epub* e, int sp, int pg, int cnt, std::optional<uint32_t> off) {\n'
        '    epub = e;\n'
        '    spine = sp;\n'
        '    page = pg;\n'
        '    pageCount = cnt;\n'
        '    offset = off;\n'
        '    dirtyAtMs = millis();\n'
        '    dirty = (e != nullptr);\n'
        '  }\n'
        '  void flush() {\n'
        '    if (!dirty || !epub) {\n'
        '      dirty = false;\n'
        '      return;\n'
        '    }\n'
        '    Epub* e = epub;\n'
        '    const int sp = spine;\n'
        '    const int pg = page;\n'
        '    const int cnt = pageCount;\n'
        '    const auto off = offset;\n'
        '    dirty = false;\n'
        '    EpubReaderUtils::saveProgress(*e, sp, pg, cnt, off);\n'
        '  }\n'
        '};\n'
        'K3DeferredProgress gK3Progress;\n'
        'void k3FlushProgressThunk() { gK3Progress.flush(); kindle3::reading_stats::flush(); }\n'
        '\n'
        'struct K3NextChapterPrebuild {\n'
        '  std::unique_ptr<Section> sec;\n'
        '  std::string bookPath;\n'
        '  int spine = -1;\n'
        '  uint32_t specSig = 0;\n'
        '  bool done = false;\n'
        '  bool failed = false;\n'
        '  void reset() {\n'
        '    if (sec) {\n'
        '      sec->abandonBuild();\n'
        '      sec.reset();\n'
        '    }\n'
        '    spine = -1;\n'
        '    specSig = 0;\n'
        '    done = false;\n'
        '    failed = false;\n'
        '  }\n'
        '};\n'
        'K3NextChapterPrebuild gK3NextChapter;\n'
        '\n'
        'void k3WarmEpubIntoLinuxPageCache(std::string logicalPath) {\n'
        '  std::thread([p = std::move(logicalPath)] {\n'
        '    const char* root = std::getenv("CROSSPOINT_SIM_SD");\n'
        '    if (!root || !*root) root = "/mnt/us";\n'
        '    std::string full(root);\n'
        '    while (full.size() > 1 && full.back() == \'/\') full.pop_back();\n'
        '    if (!p.empty() && p.front() != \'/\') full.push_back(\'/\');\n'
        '    full += p;\n'
        '    int fd = ::open(full.c_str(), O_RDONLY | O_CLOEXEC);\n'
        '    if (fd < 0) return;\n'
        '    struct stat st{};\n'
        '    if (::fstat(fd, &st) == 0 && st.st_size > 0) {\n'
        '      ::posix_fadvise(fd, 0, st.st_size, POSIX_FADV_WILLNEED);\n'
        '      // Warm <= 8 MB EPUBs directly into Linux 256 MB RAM page cache so subsequent\n'
        '      // chapter/image reads never stall on FUSE+vfat flash I/O.\n'
        '      if (st.st_size <= 8 * 1024 * 1024) {\n'
        '        uint8_t buf[65536];\n'
        '        while (::read(fd, buf, sizeof(buf)) > 0) {}\n'
        '      }\n'
        '    }\n'
        '    ::close(fd);\n'
        '  }).detach();\n'
        '}\n'
        '}  // namespace',
        "header includes & K3 helpers",
    )

    # 1b. On Kindle DX (824x1200), use TOC_WINDOW=48 chapter selection header to match
    #     EpubReaderChapterSelectionActivity.o and prevent OOB reads past row 24.
    s = replace_once(
        s,
        '#include "EpubReaderChapterSelectionActivity.h"',
        '#ifdef KINDLE_DX_NATIVE\n'
        '#include "EpubReaderChapterSelectionActivity_dx.h"\n'
        '#else\n'
        '#include "EpubReaderChapterSelectionActivity.h"\n'
        '#endif',
        "DX chapter selection header",
    )

    # 1b2. Consume optional pending Bookmark / Quote exact-page jump from CinderOS Notebook
    s = replace_once(
        s,
        '  loadLinkStack();\n',
        '  kindle3::clip_note_intent::setActiveReaderBook(epub->getPath(), epub->getTitle());\n'
        '  kindle3::clip_note_intent::clearReaderKeyAction();\n'
        '  kindle3::clip_note_intent::clearExistingAction();\n'
        '  {\n'
        '    kindle3::reader_jump::PendingJump pendingJump{};\n'
        '    if (kindle3::reader_jump::consumePending(epub->getPath(), pendingJump) &&\n'
        '        pendingJump.spineIndex >= 0 && pendingJump.spineIndex < epub->getSpineItemsCount()) {\n'
        '      currentSpineIndex = pendingJump.spineIndex;\n'
        '      nextPageNumber = std::max(0, pendingJump.page);\n'
        '      cachedSpineIndex = currentSpineIndex;\n'
        '      cachedChapterTotalPageCount = pendingJump.totalPages;\n'
        '      cachedVisibleTextOffset.reset();\n'
        '      if (pendingJump.hasVisibleTextOffset) {\n'
        '        pendingOffsetJump = pendingJump.visibleTextOffset;\n'
        '      } else {\n'
        '        pendingOffsetJump.reset();\n'
        '      }\n'
        '      progressLoaded = true;\n'
        '      LOG_DBG("ERS", "Notebook jump: spine=%d page=%d hasOffset=%d offset=%u",\n'
        '              currentSpineIndex, nextPageNumber, pendingJump.hasVisibleTextOffset ? 1 : 0,\n'
        '              pendingJump.visibleTextOffset);\n'
        '    }\n'
        '  }\n'
        '  loadLinkStack();\n',
        "notebook pending exact-page jump in loadBook",
    )

    # 1b2b. Share current page's highlights with ClipSelectionActivity and handle direct
    #       Edit Note / Delete actions chosen on an existing highlight under the cursor.
    #       Also invalidate page cache / sync notes if touch long-press deletes a highlight.
    s = replace_once(
        s,
        '    if (pageOffset == 0 && initialX >= 0 && CLIPPINGS.hasClippings()) {\n'
        '      RenderLock lock;\n'
        '      const int clippingIndex = clippingAtPoint(*page, initialX, initialY);\n'
        '      if (clippingIndex >= 0) {\n'
        '        const bool removed = CLIPPINGS.removeClippingAt(static_cast<size_t>(clippingIndex));\n'
        '        if (!removed) LOG_ERR("CLIP", "Failed to delete highlighted clipping %d", clippingIndex);\n'
        '        clippingMessage = removed ? StrId::STR_CLIPPING_REMOVED : StrId::STR_CLIPPING_DELETE_FAILED;\n'
        '        showClippingMessage = true;\n'
        '        clippingMessageTime = millis();\n'
        '        requestUpdate();\n'
        '        return;\n'
        '      }\n'
        '    }',
        '    if (pageOffset == 0 && initialX >= 0 && CLIPPINGS.hasClippings()) {\n'
        '      RenderLock lock;\n'
        '      const int clippingIndex = clippingAtPoint(*page, initialX, initialY);\n'
        '      if (clippingIndex >= 0) {\n'
        '        const bool removed = CLIPPINGS.removeClippingAt(static_cast<size_t>(clippingIndex));\n'
        '        if (removed) {\n'
        '          kindle3::page_cache::invalidate();\n'
        '          kindle3::notes_export::syncAllToNotesFolder();\n'
        '        } else {\n'
        '          LOG_ERR("CLIP", "Failed to delete highlighted clipping %d", clippingIndex);\n'
        '        }\n'
        '        clippingMessage = removed ? StrId::STR_CLIPPING_REMOVED : StrId::STR_CLIPPING_DELETE_FAILED;\n'
        '        showClippingMessage = true;\n'
        '        clippingMessageTime = millis();\n'
        '        requestUpdate();\n'
        '        return;\n'
        '      }\n'
        '    }',
        "invalidate page cache on touch highlight delete",
    )

    s = replace_once(
        s,
        '  auto activity = makeUniqueNoThrow<ClipSelectionActivity>(renderer, mappedInput, std::move(pages), marginLeft,\n'
        '                                                           marginTop, initialX, initialY, mode);\n'
        '  if (activity && restoreSelection.valid) activity->setInitialSelection(restoreSelection);\n'
        '  if (!activity) {\n'
        '    LOG_ERR("CLIP", "Failed to allocate clipping selection activity");\n'
        '    requestUpdate();\n'
        '    return;\n'
        '  }\n'
        '  startActivityForResult(std::move(activity), [this, spineIndex, pageNumber, pageCount, layoutSignature,\n'
        '                                               bookTitle = std::move(bookTitle), author = std::move(author),\n'
        '                                               chapterTitle = std::move(chapterTitle)](const ActivityResult& result) {\n'
        '    if (result.isCancelled) {\n'
        '      requestUpdate();\n'
        '      return;\n'
        '    }',
        '  kindle3::clip_note_intent::clearExistingAction();\n'
        '  {\n'
        '    std::vector<kindle3::clip_note_intent::PageHighlightSpan> pageSpans;\n'
        '    for (size_t ci = 0; ci < CLIPPINGS.clippingCount(); ++ci) {\n'
        '      const Clipping* c = CLIPPINGS.clippingAt(ci);\n'
        '      if (!c || c->spineIndex != spineIndex) continue;\n'
        '      if (pageNumber < c->startPage || pageNumber > c->endPage) continue;\n'
        '      kindle3::clip_note_intent::PageHighlightSpan sp{};\n'
        '      sp.clippingIndex = ci;\n'
        '      sp.startWord = (pageNumber == c->startPage) ? c->startWordIndex : 0;\n'
        '      sp.endWord = (pageNumber == c->endPage) ? c->endWordIndex : UINT16_MAX;\n'
        '      sp.startOffset = c->startOffset;\n'
        '      sp.endOffset = c->endOffset;\n'
        '      std::string cTxt;\n'
        '      kindle3::notes::NoteEntry tmpNote;\n'
        '      if (CLIPPINGS.readClippingText(ci, cTxt)) {\n'
        '        sp.hasNote = kindle3::notes::findNoteForQuote(cTxt, tmpNote);\n'
        '      }\n'
        '      pageSpans.push_back(sp);\n'
        '    }\n'
        '    kindle3::clip_note_intent::setPageHighlights(std::move(pageSpans));\n'
        '  }\n'
        '  auto activity = makeUniqueNoThrow<ClipSelectionActivity>(renderer, mappedInput, std::move(pages), marginLeft,\n'
        '                                                           marginTop, initialX, initialY, mode);\n'
        '  if (activity && restoreSelection.valid) activity->setInitialSelection(restoreSelection);\n'
        '  if (!activity) {\n'
        '    LOG_ERR("CLIP", "Failed to allocate clipping selection activity");\n'
        '    requestUpdate();\n'
        '    return;\n'
        '  }\n'
        '  startActivityForResult(std::move(activity), [this, spineIndex, pageNumber, pageCount, layoutSignature,\n'
        '                                               bookTitle = std::move(bookTitle), author = std::move(author),\n'
        '                                               chapterTitle = std::move(chapterTitle)](const ActivityResult& result) {\n'
        '    kindle3::clip_note_intent::clearPageHighlights();\n'
        '    if (result.isCancelled) {\n'
        '      kindle3::clip_note_intent::consumeAddNoteAfterClip();\n'
        '      kindle3::clip_note_intent::ExistingClipAction exAct = kindle3::clip_note_intent::ExistingClipAction::None;\n'
        '      size_t exIdx = 0;\n'
        '      if (kindle3::clip_note_intent::consumeExistingAction(exAct, exIdx)) {\n'
        '        if (exAct == kindle3::clip_note_intent::ExistingClipAction::Delete) {\n'
        '          const bool removed = CLIPPINGS.removeClippingAt(exIdx);\n'
        '          if (removed) {\n'
        '            kindle3::page_cache::invalidate();\n'
        '            kindle3::notes_export::syncAllToNotesFolder();\n'
        '          }\n'
        '          clippingMessage = removed ? StrId::STR_CLIPPING_REMOVED : StrId::STR_CLIPPING_DELETE_FAILED;\n'
        '          showClippingMessage = true;\n'
        '          clippingMessageTime = millis();\n'
        '          requestUpdate();\n'
        '          return;\n'
        '        }\n'
        '        if (exAct == kindle3::clip_note_intent::ExistingClipAction::EditNote) {\n'
        '          std::string qTxt;\n'
        '          if (CLIPPINGS.readClippingText(exIdx, qTxt) && !qTxt.empty()) {\n'
        '            kindle3::notes::NoteEntry existing;\n'
        '            const bool hasEx = kindle3::notes::findNoteForQuote(qTxt, existing);\n'
        '            const uint64_t exId = existing.id;\n'
        '            const std::string savedPath = epub ? epub->getPath() : std::string{};\n'
        '            const std::string savedTitle = bookTitle;\n'
        '            auto ed = makeUniqueNoThrow<NoteEditorActivity>(\n'
        '                renderer, mappedInput, hasEx ? "Edit Highlight Note" : "Highlight Note",\n'
        '                hasEx ? existing.text : "", savedTitle, qTxt);\n'
        '            if (ed) {\n'
        '              startActivityForResult(std::move(ed), [this, hasEx, exId, savedPath, savedTitle, qTxt](\n'
        '                                                        const ActivityResult& edRes) {\n'
        '                if (!edRes.isCancelled) {\n'
        '                  const std::string nt = std::get<KeyboardResult>(edRes.data).text;\n'
        '                  if (!nt.empty()) {\n'
        '                    if (hasEx) kindle3::notes::updateNote(exId, nt);\n'
        '                    else kindle3::notes::addNote(savedPath, savedTitle, nt, qTxt);\n'
        '                    kindle3::notes_export::syncAllToNotesFolder();\n'
        '                  }\n'
        '                }\n'
        '                requestUpdate();\n'
        '              });\n'
        '              return;\n'
        '            }\n'
        '          }\n'
        '        }\n'
        '      }\n'
        '      requestUpdate();\n'
        '      return;\n'
        '    }',
        "existing highlight actions in startClipSelection",
    )

    # 1b2b2. Bottom-left corner tap-to-bookmark on touch devices (runs after showBookmarkMessage auto-clear
    #        so the popup expires cleanly, and returns early before overlay/links/page turns).
    s = replace_once(
        s,
        "  if (showFontDamagedMessage && (millis() - fontDamagedMessageTime) >= ReaderUtils::BOOKMARK_MESSAGE_DURATION_MS) {\n"
        "    showFontDamagedMessage = false;\n"
        "    requestUpdate();\n"
        "  }",
        "  if (showFontDamagedMessage && (millis() - fontDamagedMessageTime) >= ReaderUtils::BOOKMARK_MESSAGE_DURATION_MS) {\n"
        "    showFontDamagedMessage = false;\n"
        "    requestUpdate();\n"
        "  }\n"
        "\n"
        "  if (!atEndOfBook && overlay == Overlay::None && SETTINGS.touchReaderControls && mappedInput.hasTouch() && section) {\n"
        "    int bmTapX = 0;\n"
        "    int bmTapY = 0;\n"
        "    if (mappedInput.wasScreenTapped(bmTapX, bmTapY)) {\n"
        "      const int bmW = std::max(120, renderer.getScreenWidth() / 5);\n"
        "      const int bmH = std::max(110, renderer.getScreenHeight() / 8);\n"
        "      if (bmTapX >= 0 && bmTapX < bmW && bmTapY >= renderer.getScreenHeight() - bmH) {\n"
        "        automaticPageTurnActive = false;\n"
        "        pendingManualTurn = 0;\n"
        "        addBookmark();\n"
        "        showBookmarkMessage = true;\n"
        "        bookmarkMessageTime = millis();\n"
        "        kindle3::page_cache::invalidate();\n"
        "        kindle3::notes_export::syncAllToNotesFolder();\n"
        "        haptic_feedback::touchAction();\n"
        "        return;\n"
        "      }\n"
        "    }\n"
        "  }",
        "touch bottom-left corner bookmark tap zone",
    )

    # 1b2c. 1-key physical keyboard shortcuts while reading: Aa = Text Settings, H = Page Highlights / Highlight, N = Quick Note, D = Dictionary
    s = replace_once(
        s,
        '  const bool endOfBookMenuOpen = endOfBookMenuActive();\n',
        '  const bool endOfBookMenuOpen = endOfBookMenuActive();\n'
        '  if (!endOfBookMenuOpen && overlay == Overlay::None && epub && kindle3::input::consumeTextSettingsRequest()) {\n'
        '    gK3NextChapter.reset();\n'
        '    sdFontSystem.refreshIfDirty();\n'
        '    startActivityForResult(std::make_unique<TextSettingsActivity>(renderer, mappedInput, &sdFontSystem.registry(),\n'
        '                                                                  TextSettingsActivity::Tab::Family),\n'
        '                           [this](const ActivityResult&) {\n'
        '                             {\n'
        '                               RenderLock lock;\n'
        '                               if (section) {\n'
        '                                 rememberCurrentContentOffset();\n'
        '                                 cachedSpineIndex = currentSpineIndex;\n'
        '                                 cachedChapterTotalPageCount = section->pageCount;\n'
        '                                 nextPageNumber = section->currentPage;\n'
        '                               }\n'
        '                               gK3NextChapter.reset();\n'
        '                               section.reset();\n'
        '                               kindle3::page_cache::invalidate();\n'
        '                             }\n'
        '                             requestUpdate();\n'
        '                           });\n'
        '    return;\n'
        '  }\n'
        '  if (!endOfBookMenuOpen && overlay == Overlay::None && epub && section) {\n'
        '    const auto rKey = kindle3::clip_note_intent::consumeReaderKeyAction();\n'
        '    if (rKey != kindle3::clip_note_intent::ReaderKeyAction::None) {\n'
        '      const int curPg = section->currentPage;\n'
        '      std::vector<PageHighlightsActivity::Item> pageItems;\n'
        '      for (size_t ci = 0; ci < CLIPPINGS.clippingCount(); ++ci) {\n'
        '        const Clipping* c = CLIPPINGS.clippingAt(ci);\n'
        '        if (!c || c->spineIndex != currentSpineIndex) continue;\n'
        '        if (curPg < c->startPage || curPg > c->endPage) continue;\n'
        '        std::string txt;\n'
        '        if (!CLIPPINGS.readClippingText(ci, txt) || txt.empty()) continue;\n'
        '        kindle3::notes::NoteEntry tmp;\n'
        '        const bool hasNote = kindle3::notes::findNoteForQuote(txt, tmp);\n'
        '        pageItems.push_back({ci, std::move(txt), hasNote});\n'
        '      }\n'
        '      const std::string savedPath = epub->getPath();\n'
        '      const std::string savedTitle = epub->getTitle();\n'
        '      if (rKey == kindle3::clip_note_intent::ReaderKeyAction::Lookup) {\n'
        '        openDictionaryWordSelect();\n'
        '        return;\n'
        '      }\n'
        '      if (rKey == kindle3::clip_note_intent::ReaderKeyAction::Bookmark) {\n'
        '        addBookmark();\n'
        '        kindle3::page_cache::invalidate();\n'
        '        kindle3::notes_export::syncAllToNotesFolder();\n'
        '        return;\n'
        '      }\n'
        '      if (rKey == kindle3::clip_note_intent::ReaderKeyAction::Highlights) {\n'
        '        if (pageItems.empty()) {\n'
        '          startClipSelection();\n'
        '          return;\n'
        '        }\n'
        '        auto ph = makeUniqueNoThrow<PageHighlightsActivity>(renderer, mappedInput, savedPath, savedTitle,\n'
        '                                                            std::move(pageItems), false);\n'
        '        if (ph) {\n'
        '          startActivityForResult(std::move(ph), [this](const ActivityResult& res) {\n'
        '            if (!res.isCancelled && std::get<KeyboardResult>(res.data).text == "new_highlight") {\n'
        '              startClipSelection();\n'
        '              return;\n'
        '            }\n'
        '            requestUpdate();\n'
        '          });\n'
        '          return;\n'
        '        }\n'
        '      } else if (rKey == kindle3::clip_note_intent::ReaderKeyAction::Note) {\n'
        '        kindle3::notes::NoteEntry existing;\n'
        '        const bool hasBookNote = kindle3::notes::findBookNote(savedPath, existing);\n'
        '        auto ed = makeUniqueNoThrow<NoteEditorActivity>(\n'
        '            renderer, mappedInput, "Book Note", hasBookNote ? existing.text : "", savedTitle, "");\n'
        '        if (ed) {\n'
        '          startActivityForResult(std::move(ed), [this, savedPath, savedTitle](const ActivityResult& edRes) {\n'
        '            if (!edRes.isCancelled) {\n'
        '              const std::string nt = std::get<KeyboardResult>(edRes.data).text;\n'
        '              if (!nt.empty()) {\n'
        '                kindle3::notes::upsertBookNote(savedPath, savedTitle, nt);\n'
        '                kindle3::notes_export::syncAllToNotesFolder();\n'
        '              }\n'
        '            }\n'
        '            requestUpdate();\n'
        '          });\n'
        '          return;\n'
        '        }\n'
        '      }\n'
        '    }\n'
        '  }\n',
        "reader H and N direct highlight/note shortcuts",
    )

    # 1b2d. Classic Kindle reader ergonomics:
    #       - D-pad Select (Confirm) triggers Dictionary Lookup by default.
    #       - Physical Menu key (Button::Power) opens the Reader Menu (Chapters / Bookmarks / Text Settings / etc.).
    s = replace_once(
        s,
        "  const bool touchMenu = ReaderUtils::isTouchMenuGesture(renderer, mappedInput);\n"
        "  if (confirmReleased || touchMenu) {",
        "  const bool touchMenu = ReaderUtils::isTouchMenuGesture(renderer, mappedInput);\n"
        "  const bool menuKeyReleased = !endOfBookMenuOpen &&\n"
        "                               mappedInput.wasReleased(MappedInputManager::Button::Power) &&\n"
        "                               !mappedInput.wasReleased(MappedInputManager::Button::Down);\n"
        "  if (confirmReleased && !endOfBookMenuOpen && !atEndOfBook && section) {\n"
        "    openDictionaryWordSelect();\n"
        "    return;\n"
        "  }\n"
        "  if (menuKeyReleased || touchMenu) {",
        "swap Select (Dictionary) and Menu (Reader Menu)",
    )

    # 1b2e. Handle synthetic MenuAction = 100 ('Book Note') & 101 ('Keyboard Shortcuts') from Reader Menu
    s = replace_once(
        s,
        "  switch (action) {\n"
        "    case EpubReaderMenuActivity::MenuAction::SELECT_CHAPTER: {",
        "  if (static_cast<int>(action) == 101) {\n"
        "    if (auto sc = makeUniqueNoThrow<ShortcutsActivity>(renderer, mappedInput)) {\n"
        "      startActivityForResult(std::move(sc), [this](const ActivityResult&) { requestUpdate(); });\n"
        "      return;\n"
        "    }\n"
        "  }\n"
        "  if (static_cast<int>(action) == 100 && epub) {\n"
        "    const std::string savedPath = epub->getPath();\n"
        "    const std::string savedTitle = epub->getTitle();\n"
        "    kindle3::notes::NoteEntry existing;\n"
        "    const bool hasBookNote = kindle3::notes::findBookNote(savedPath, existing);\n"
        "    auto ed = makeUniqueNoThrow<NoteEditorActivity>(\n"
        '        renderer, mappedInput, "Book Note", hasBookNote ? existing.text : "", savedTitle, "");\n'
        "    if (ed) {\n"
        "      startActivityForResult(std::move(ed), [this, savedPath, savedTitle](const ActivityResult& edRes) {\n"
        "        if (!edRes.isCancelled) {\n"
        "          const std::string nt = std::get<KeyboardResult>(edRes.data).text;\n"
        "          if (!nt.empty()) {\n"
        "            kindle3::notes::upsertBookNote(savedPath, savedTitle, nt);\n"
        "            kindle3::notes_export::syncAllToNotesFolder();\n"
        "          }\n"
        "        }\n"
        "        requestUpdate();\n"
        "      });\n"
        "      return;\n"
        "    }\n"
        "  }\n"
        "\n"
        "  switch (action) {\n"
        "    case EpubReaderMenuActivity::MenuAction::SELECT_CHAPTER: {",
        "Reader Menu Book Note & Shortcuts handler",
    )

    s = replace_once(
        s,
        "    case EpubReaderMenuActivity::MenuAction::TOGGLE_BOOKMARK: {\n"
        "      addBookmark();\n"
        "      break;\n"
        "    }",
        "    case EpubReaderMenuActivity::MenuAction::TOGGLE_BOOKMARK: {\n"
        "      addBookmark();\n"
        "      kindle3::page_cache::invalidate();\n"
        "      kindle3::notes_export::syncAllToNotesFolder();\n"
        "      break;\n"
        "    }",
        "Reader Menu TOGGLE_BOOKMARK cache & notes sync",
    )

    # 1b3. Open multi-line Editorial Notepad right after highlighting if user chose "Highlight & Add Note"
    s = replace_once(
        s,
        '    bool exported = false;\n'
        '    if (addResult == ClippingStore::AddResult::Added) {\n'
        '      exported = ClippingsManager::saveClipping(bookTitle, author, chapterTitle, startPage + 1, clipping.text);\n'
        '    }\n'
        '    clippingMessage = addResult == ClippingStore::AddResult::LimitReached ? StrId::STR_CLIPPING_LIMIT_REACHED\n'
        '                      : exported                                          ? StrId::STR_CLIPPING_SAVED\n'
        '                      : addResult == ClippingStore::AddResult::Added      ? StrId::STR_CLIPPING_EXPORT_FAILED\n'
        '                                                                          : StrId::STR_CLIPPING_FAILED;\n'
        '    showClippingMessage = true;\n'
        '    clippingMessageTime = millis();\n'
        '    requestUpdate();',
        '    bool exported = false;\n'
        '    const bool wantNote = kindle3::clip_note_intent::consumeAddNoteAfterClip();\n'
        '    if (addResult == ClippingStore::AddResult::Added) {\n'
        '      exported = ClippingsManager::saveClipping(bookTitle, author, chapterTitle, startPage + 1, clipping.text);\n'
        '      kindle3::page_cache::invalidate();\n'
        '      kindle3::notes_export::syncAllToNotesFolder();\n'
        '      if (wantNote) {\n'
        '        const std::string savedPath = epub ? epub->getPath() : std::string{};\n'
        '        const std::string savedTitle = bookTitle;\n'
        '        const std::string savedQuote = clipping.text;\n'
        '        kindle3::notes::NoteEntry existing;\n'
        '        const bool hasEx = kindle3::notes::findNoteForQuote(savedQuote, existing);\n'
        '        const uint64_t exId = existing.id;\n'
        '        auto ed = makeUniqueNoThrow<NoteEditorActivity>(\n'
        '            renderer, mappedInput, hasEx ? "Edit Highlight Note" : "Highlight Note",\n'
        '            hasEx ? existing.text : "", savedTitle, savedQuote);\n'
        '        if (ed) {\n'
        '          startActivityForResult(std::move(ed), [this, hasEx, exId, savedPath, savedTitle, savedQuote, exported](\n'
        '                                                    const ActivityResult& edRes) {\n'
        '            if (!edRes.isCancelled) {\n'
        '              const std::string nt = std::get<KeyboardResult>(edRes.data).text;\n'
        '              if (!nt.empty()) {\n'
        '                if (hasEx) kindle3::notes::updateNote(exId, nt);\n'
        '                else kindle3::notes::addNote(savedPath, savedTitle, nt, savedQuote);\n'
        '                kindle3::notes_export::syncAllToNotesFolder();\n'
        '              }\n'
        '            }\n'
        '            clippingMessage = exported ? StrId::STR_CLIPPING_SAVED : StrId::STR_CLIPPING_EXPORT_FAILED;\n'
        '            showClippingMessage = true;\n'
        '            clippingMessageTime = millis();\n'
        '            requestUpdate();\n'
        '          });\n'
        '          return;\n'
        '        }\n'
        '      }\n'
        '    }\n'
        '    clippingMessage = addResult == ClippingStore::AddResult::LimitReached ? StrId::STR_CLIPPING_LIMIT_REACHED\n'
        '                      : exported                                          ? StrId::STR_CLIPPING_SAVED\n'
        '                      : addResult == ClippingStore::AddResult::Added      ? StrId::STR_CLIPPING_EXPORT_FAILED\n'
        '                                                                          : StrId::STR_CLIPPING_FAILED;\n'
        '    showClippingMessage = true;\n'
        '    clippingMessageTime = millis();\n'
        '    requestUpdate();',
        "open notepad after Highlight & Add Note",
    )

    # 1c. Cancel any in-flight next-chapter prebuild before opening TOC or jumping chapters
    s = replace_once(
        s,
        "        section.reset();\n"
        "      }\n"
        "      startActivityForResult(\n"
        "          std::make_unique<EpubReaderChapterSelectionActivity>",
        "        gK3NextChapter.reset();\n"
        "        section.reset();\n"
        "      }\n"
        "      startActivityForResult(\n"
        "          std::make_unique<EpubReaderChapterSelectionActivity>",
        "reset next-chapter prebuild on TOC open",
    )

    # 2. Flush deferred progress & drop next-chapter prebuild in ~EpubReaderActivity() before epub.reset()
    s = replace_once(
        s,
        "EpubReaderActivity::~EpubReaderActivity() {\n"
        "  ImageBlock::setExtractor(nullptr, nullptr);",
        "EpubReaderActivity::~EpubReaderActivity() {\n"
        "  gK3NextChapter.reset();\n"
        "  gK3Progress.flush();\n"
        "  kindle3::reading_stats::onReaderExit();\n"
        "  kindle3::notes_export::syncAllToNotesFolder();\n"
        "  kindle3::clip_note_intent::clearActiveReaderBook();\n"
        "  gK3Progress.epub = nullptr;\n"
        "  kindle3::progress::registerFlushCallback(nullptr);\n"
        "  ImageBlock::setExtractor(nullptr, nullptr);",
        "destructor cleanup",
    )

    # 3. Pre-warm EPUB into Linux RAM page cache when opening a book
    s = replace_once(
        s,
        'bool EpubReaderActivity::loadBook() {\n'
        '  auto loadedEpub = makeUniqueNoThrow<Epub>(bookPath, "/.crosspoint");',
        'bool EpubReaderActivity::loadBook() {\n'
        '  kindle3::reading_stats::onReaderEnter();\n'
        '  k3WarmEpubIntoLinuxPageCache(bookPath);\n'
        '  auto loadedEpub = makeUniqueNoThrow<Epub>(bookPath, "/.crosspoint");',
        "loadBook page-cache warmer",
    )

    # 4. Snappy manual turn gap (200 ms -> 40 ms)
    s = replace_once(
        s,
        "constexpr unsigned long kMinManualTurnGapMs = 200;",
        "constexpr unsigned long kMinManualTurnGapMs = 40;",
        "kMinManualTurnGapMs",
    )

    # 5. Single-pass full-frame grayscale (STRIP_ROWS = gh)
    s = replace_once(
        s,
        "constexpr int STRIP_ROWS = 80;\n    const int gh = renderer.getDisplayHeight();",
        "const int gh = renderer.getDisplayHeight();\n    const int STRIP_ROWS = gh;",
        "STRIP_ROWS",
    )

    # 6. Ensure at least 2 lookahead pages so both N+1 and N+2 get pre-rendered into the 4-slot cache,
    #    and when within the last 2 pages of a chapter, pre-build chapter (spine + 1) in the background!
    s = replace_once(
        s,
        "  const int maxLookahead = fcm->getIdleLookaheadPages(SETTINGS.getReaderFontId());\n"
        "  if (idlePrewarmOffset >= maxLookahead) return;",
        "  const int maxLookahead = std::max(2, fcm->getIdleLookaheadPages(SETTINGS.getReaderFontId()));\n"
        "  if (idlePrewarmOffset >= maxLookahead) {\n"
        "    // Zero-stall next-chapter pre-indexing: once N+1/N+2 are cached and we are within\n"
        "    // the final 2 pages of this chapter, quietly build spine+1's .sec cache on disk.\n"
        "    if (epub && buildViewportWidth > 0 && buildViewportHeight > 0 &&\n"
        "        section->currentPage + 2 >= static_cast<int>(section->pageCount) &&\n"
        "        currentSpineIndex + 1 < epub->getSpineItemsCount() &&\n"
        "        !buttonContactClosed() && !anyButtonPressed() && pendingManualTurn == 0) {\n"
        "      const int nextSpine = currentSpineIndex + 1;\n"
        "      const auto spec = SETTINGS.readerRenderSpec(buildViewportWidth, buildViewportHeight);\n"
        "      const uint32_t sig = readerRenderSpecSignature(spec);\n"
        "      if (gK3NextChapter.bookPath != epub->getPath() || gK3NextChapter.spine != nextSpine ||\n"
        "          gK3NextChapter.specSig != sig) {\n"
        "        gK3NextChapter.reset();\n"
        "        gK3NextChapter.bookPath = epub->getPath();\n"
        "        gK3NextChapter.spine = nextSpine;\n"
        "        gK3NextChapter.specSig = sig;\n"
        "      }\n"
        "      if (!gK3NextChapter.done && !gK3NextChapter.failed) {\n"
        "        if (!gK3NextChapter.sec) {\n"
        "          auto cand = makeUniqueNoThrow<Section>(epub, nextSpine, renderer);\n"
        "          if (!cand) {\n"
        "            gK3NextChapter.failed = true;\n"
        "          } else if (cand->loadSectionFile(spec)) {\n"
        "            gK3NextChapter.done = true;\n"
        "          } else {\n"
        "            auto& st = kindle3::page_cache::state();\n"
        "            uint8_t* fb = display.getFrameBuffer();\n"
        "            const uint32_t loansBefore = renderer.frameBufferLoanCount();\n"
        "            if (fb) std::memcpy(st.savedBw.data(), fb, HalDisplay::BUFFER_SIZE);\n"
        "            const bool ok = cand->startBuild(spec);\n"
        "            if (fb && renderer.frameBufferLoanCount() != loansBefore) {\n"
        "              std::memcpy(fb, st.savedBw.data(), HalDisplay::BUFFER_SIZE);\n"
        "            }\n"
        "            if (ok) {\n"
        "              gK3NextChapter.sec = std::move(cand);\n"
        "            } else {\n"
        "              gK3NextChapter.failed = true;\n"
        "            }\n"
        "          }\n"
        "        } else {\n"
        "          auto& st = kindle3::page_cache::state();\n"
        "          uint8_t* fb = display.getFrameBuffer();\n"
        "          const uint32_t loansBefore = renderer.frameBufferLoanCount();\n"
        "          if (fb) std::memcpy(st.savedBw.data(), fb, HalDisplay::BUFFER_SIZE);\n"
        "          const bool ok = gK3NextChapter.sec->buildSomeMore(4, &buttonContactClosed);\n"
        "          if (fb && renderer.frameBufferLoanCount() != loansBefore) {\n"
        "            std::memcpy(fb, st.savedBw.data(), HalDisplay::BUFFER_SIZE);\n"
        "          }\n"
        "          if (!ok) {\n"
        "            gK3NextChapter.reset();\n"
        "            gK3NextChapter.failed = true;\n"
        "          } else if (gK3NextChapter.sec->isBuildComplete()) {\n"
        "            gK3NextChapter.sec.reset();\n"
        "            gK3NextChapter.done = true;\n"
        "          }\n"
        "        }\n"
        "      }\n"
        "    }\n"
        "    return;\n"
        "  }",
        "maxLookahead & next-chapter pre-indexing",
    )

    # 7. Off-screen 4bpp pre-render of N+1 and N+2 into the 4-slot LRU cache
    s = replace_once(
        s,
        '    LOG_DBG("ERS", "Idle prewarm: page %d in %lums", targetPage, millis() - t0);\n'
        '    ++idlePrewarmOffset;',
        '    LOG_DBG("ERS", "Idle prewarm: page %d in %lums", targetPage, millis() - t0);\n'
        '    if (idlePrewarmOffset < 2 && epub && !p->hasImages() && !automaticPageTurnActive &&\n'
        '        overlay == Overlay::None && renderer.hasFrameBuffer() &&\n'
        '        !buttonContactClosed() && !anyButtonPressed() && pendingManualTurn == 0) {\n'
        '      const auto margins = kindle3::page_cache::getLastMargins();\n'
        '      if (margins.valid) {\n'
        '        const int savedPage = section->currentPage;\n'
        '        const bool savedBookmarked = currentPageBookmarked;\n'
        '        section->currentPage = targetPage;\n'
        '        updateBookmarkFlag();\n'
        '        kindle3::page_cache::Key key{};\n'
        '        key.bookHash = kindle3::page_cache::hashString(epub->getPath());\n'
        '        key.spineIndex = currentSpineIndex;\n'
        '        key.pageNumber = targetPage;\n'
        '        key.pageCount = static_cast<int>(section->pageCount);\n'
        '        key.fontId = SETTINGS.getReaderFontId();\n'
        '        key.marginTop = margins.top;\n'
        '        key.marginRight = margins.right;\n'
        '        key.marginBottom = margins.bottom;\n'
        '        key.marginLeft = margins.left;\n'
        '        key.orientation = SETTINGS.orientation;\n'
        '        key.textAntiAliasing = SETTINGS.textAntiAliasing;\n'
        '        key.imageRendering = SETTINGS.imageRendering;\n'
        '        key.inverted = display.isInverted() ? 1 : 0;\n'
        '        key.contrast = kindle3::text_tone::getContrast();\n'
        '        key.weight = kindle3::text_tone::getWeight();\n'
        '        key.bookmarked = currentPageBookmarked ? 1 : 0;\n'
        '        key.batteryBucket = static_cast<uint8_t>(powerManager.getBatteryPercentage());\n'
        '        key.statusMinute = static_cast<uint32_t>(std::time(nullptr) / 60);\n'
        '        key.generation = kindle3::page_cache::currentGeneration();\n'
        '        if (!kindle3::page_cache::hasKey(key)) {\n'
        '          if (uint8_t* fb = display.getFrameBuffer()) {\n'
        '            auto& st = kindle3::page_cache::state();\n'
        '            std::lock_guard<std::mutex> cacheLock(st.mtx);\n'
        '            auto& slot = kindle3::page_cache::pickSlotLocked(st, key);\n'
        '            std::memcpy(st.savedBw.data(), fb, HalDisplay::BUFFER_SIZE);\n'
        '            renderer.setRenderMode(GfxRenderer::BW);\n'
        '            renderer.clearScreen();\n'
        '            drawClippingHighlights(*p, key.fontId, margins.top, margins.left);\n'
        '            p->render(renderer, key.fontId, margins.left, margins.top);\n'
        '            renderStatusBar();\n'
        '            std::memcpy(slot.bwFb.data(), fb, HalDisplay::BUFFER_SIZE);\n'
        '            if (SETTINGS.textAntiAliasing) {\n'
        '              const int gh = renderer.getDisplayHeight();\n'
        '              renderer.setRenderMode(GfxRenderer::GRAYSCALE_LSB);\n'
        '              renderer.beginStripTarget(st.scratchLsb.data(), 0, gh);\n'
        '              renderer.clearScreen(0x00);\n'
        '              p->render(renderer, key.fontId, margins.left, margins.top);\n'
        '              renderer.endStripTarget();\n'
        '              renderer.setRenderMode(GfxRenderer::GRAYSCALE_MSB);\n'
        '              renderer.beginStripTarget(st.scratchMsb.data(), 0, gh);\n'
        '              renderer.clearScreen(0x00);\n'
        '              p->render(renderer, key.fontId, margins.left, margins.top);\n'
        '              renderer.endStripTarget();\n'
        '              renderer.setRenderMode(GfxRenderer::BW);\n'
        '              kindle3::display::packPlanesToFb4(slot.bwFb.data(), st.scratchLsb.data(), st.scratchMsb.data(),\n'
        '                                                true, display.isInverted(), slot.fb4.data());\n'
        '              slot.isGrayscale = true;\n'
        '            } else {\n'
        '              kindle3::display::packPlanesToFb4(slot.bwFb.data(), nullptr, nullptr,\n'
        '                                                false, display.isInverted(), slot.fb4.data());\n'
        '              slot.isGrayscale = false;\n'
        '            }\n'
        '            std::memcpy(fb, st.savedBw.data(), HalDisplay::BUFFER_SIZE);\n'
        '            slot.key = key;\n'
        '            slot.lruTick = ++st.tick;\n'
        '            slot.valid = true;\n'
        '          }\n'
        '        }\n'
        '        section->currentPage = savedPage;\n'
        '        currentPageBookmarked = savedBookmarked;\n'
        '      }\n'
        '    }\n'
        '    ++idlePrewarmOffset;',
        "idlePrewarmTick next-page pre-render",
    )

    # 8. Idle loop: flush debounced progress.bin after 1.5s + signal adaptive poll()
    s = replace_once(
        s,
        "    // Nothing to act on in this frame: build more of the chapter or prewarm ahead.\n"
        "    if (!backgroundBuildTick()) {\n"
        "      idlePrewarmTick();\n"
        "    }\n"
        "    return;",
        "    // Nothing to act on in this frame: build more of the chapter, prewarm ahead, or flush debounced progress.\n"
        "    if (gK3Progress.dirty && (millis() - gK3Progress.dirtyAtMs) >= 1500UL) {\n"
        "      gK3Progress.flush();\n"
        "    }\n"
        "    const bool builtMore = backgroundBuildTick();\n"
        "    if (!builtMore) {\n"
        "      idlePrewarmTick();\n"
        "    }\n"
        "    const bool nextChapWorking = (gK3NextChapter.sec != nullptr && !gK3NextChapter.done && !gK3NextChapter.failed);\n"
        "    const bool moreBg = builtMore || backgroundBuildWanted() || nextChapWorking ||\n"
        "                        (section && !section->isBuilding() && overlay == Overlay::None &&\n"
        "                         lastRenderCompleteMs != 0 && (section->currentPage + 1) < static_cast<int>(section->pageCount) &&\n"
        "                         (idlePrewarmSpine != currentSpineIndex || idlePrewarmPage != section->currentPage ||\n"
        "                          idlePrewarmOffset < 2));\n"
        "    kindle3::input::setBackgroundWorkPending(moreBg);\n"
        "    return;",
        "background work signaling & debounced flush",
    )

    # 9. Debounce intra-chapter progress.bin writes in renderBook() (flush immediately on chapter change)
    s = replace_once(
        s,
        "  const int estimatedTotalPages = section->estimatedTotalPages();\n"
        "  if (currentSpineIndex != lastSavedSpineIndex || section->currentPage != lastSavedPage ||\n"
        "      estimatedTotalPages != lastSavedPageCount) {\n"
        "    if (saveProgress(currentSpineIndex, section->currentPage, estimatedTotalPages)) {\n"
        "      lastSavedSpineIndex = currentSpineIndex;\n"
        "      lastSavedPage = section->currentPage;\n"
        "      lastSavedPageCount = estimatedTotalPages;\n"
        "    }\n"
        "  }",
        "  const int estimatedTotalPages = section->estimatedTotalPages();\n"
        "  if (currentSpineIndex != lastSavedSpineIndex || section->currentPage != lastSavedPage ||\n"
        "      estimatedTotalPages != lastSavedPageCount) {\n"
        "    if (lastSavedSpineIndex >= 0 && (currentSpineIndex != lastSavedSpineIndex || section->currentPage != lastSavedPage)) {\n"
        "      kindle3::reading_stats::onPageTurn();\n"
        "    }\n"
        "    kindle3::progress::registerFlushCallback(k3FlushProgressThunk);\n"
        "    if (currentSpineIndex != lastSavedSpineIndex || lastSavedSpineIndex < 0) {\n"
        "      gK3Progress.dirty = false;\n"
        "      if (saveProgress(currentSpineIndex, section->currentPage, estimatedTotalPages)) {\n"
        "        lastSavedSpineIndex = currentSpineIndex;\n"
        "        lastSavedPage = section->currentPage;\n"
        "        lastSavedPageCount = estimatedTotalPages;\n"
        "      }\n"
        "    } else {\n"
        "      gK3Progress.schedule(epub.get(), currentSpineIndex, section->currentPage, estimatedTotalPages,\n"
        "                           currentPageVisibleOffset);\n"
        "      lastSavedSpineIndex = currentSpineIndex;\n"
        "      lastSavedPage = section->currentPage;\n"
        "      lastSavedPageCount = estimatedTotalPages;\n"
        "    }\n"
        "  }",
        "debounced progress.bin save",
    )

    # 10. Fast ~0.5 ms bidirectional cache-hit path in renderContents() + cache-miss snapshot for Prev Page
    s = replace_once(
        s,
        "  const ReaderUtils::ReaderRefreshScope readerRefresh;\n"
        "  const auto t0 = millis();\n"
        "  const int fontId = SETTINGS.getReaderFontId();",
        "  const ReaderUtils::ReaderRefreshScope readerRefresh;\n"
        "  const auto t0 = millis();\n"
        "  const int fontId = SETTINGS.getReaderFontId();\n"
        "  kindle3::page_cache::recordMargins(orientedMarginTop, orientedMarginRight, orientedMarginBottom,\n"
        "                                     orientedMarginLeft);\n"
        "  const bool k3CacheEligible = epub && section && overlay == Overlay::None && !page->hasImages() &&\n"
        "                               !pendingScreenshot && !automaticPageTurnActive;\n"
        "  kindle3::page_cache::Key k3PageKey{};\n"
        "  if (k3CacheEligible) {\n"
        "    k3PageKey.bookHash = kindle3::page_cache::hashString(epub->getPath());\n"
        "    k3PageKey.spineIndex = currentSpineIndex;\n"
        "    k3PageKey.pageNumber = section->currentPage;\n"
        "    k3PageKey.pageCount = static_cast<int>(section->pageCount);\n"
        "    k3PageKey.fontId = fontId;\n"
        "    k3PageKey.marginTop = orientedMarginTop;\n"
        "    k3PageKey.marginRight = orientedMarginRight;\n"
        "    k3PageKey.marginBottom = orientedMarginBottom;\n"
        "    k3PageKey.marginLeft = orientedMarginLeft;\n"
        "    k3PageKey.orientation = SETTINGS.orientation;\n"
        "    k3PageKey.textAntiAliasing = SETTINGS.textAntiAliasing;\n"
        "    k3PageKey.imageRendering = SETTINGS.imageRendering;\n"
        "    k3PageKey.inverted = display.isInverted() ? 1 : 0;\n"
        "    k3PageKey.contrast = kindle3::text_tone::getContrast();\n"
        "    k3PageKey.weight = kindle3::text_tone::getWeight();\n"
        "    k3PageKey.bookmarked = currentPageBookmarked ? 1 : 0;\n"
        "    k3PageKey.batteryBucket = static_cast<uint8_t>(powerManager.getBatteryPercentage());\n"
        "    k3PageKey.statusMinute = static_cast<uint32_t>(std::time(nullptr) / 60);\n"
        "    k3PageKey.generation = kindle3::page_cache::currentGeneration();\n"
        "    if (!forcedRefreshPending) {\n"
        "      const auto mode = (pagesUntilFullRefresh <= 1) ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH;\n"
        "      if (kindle3::page_cache::tryPresent(k3PageKey, mode)) {\n"
        "        if (pagesUntilFullRefresh <= 1) {\n"
        "          pagesUntilFullRefresh = SETTINGS.getRefreshFrequency();\n"
        "        } else {\n"
        "          pagesUntilFullRefresh--;\n"
        "        }\n"
        "        return;\n"
        "      }\n"
        "    }\n"
        "  }\n"
        "  struct K3MissCacheGuard {\n"
        "    bool active;\n"
        "    bool gray;\n"
        "    const kindle3::page_cache::Key& key;\n"
        "    ~K3MissCacheGuard() {\n"
        "      if (active) kindle3::page_cache::storeCurrentFromDisplay(key, gray);\n"
        "    }\n"
        "  } k3MissGuard{k3CacheEligible, SETTINGS.textAntiAliasing != 0, k3PageKey};",
        "renderContents cache-hit & cache-miss snapshot",
    )

    with open(sys.argv[2], "w", encoding="utf-8") as f:
        f.write(s)


if __name__ == "__main__":
    main()
