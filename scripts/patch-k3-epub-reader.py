#!/usr/bin/env python3
"""Inject Kindle Keyboard 3 optimizations into EpubReaderActivity.cpp at build time
without modifying the upstream crosspoint-reader submodule:
  1. Single-pass full-frame grayscale (STRIP_ROWS = gh: 17 passes -> 3 passes)
  2. Snappy consecutive page turns (kMinManualTurnGapMs = 40)
  3. 4-slot bidirectional 4bpp page cache (N-1, N, N+1, N+2 -> ~0.5 ms CPU turn latency)
  4. Debounced progress.bin writes (~1.5 s) with guaranteed flush on chapter change/exit/sleep/USB
  5. Adaptive idle poll() background-work signaling for low idle battery drain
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

    # 1. Includes & deferred progress saver helper
    s = replace_once(
        s,
        '#include "EpubReaderActivity.h"',
        '#include "EpubReaderActivity.h"\n'
        '#include "EpubReaderUtils.h"\n'
        '#include "Kindle3PageCache.h"\n'
        '#include "Kindle3TextTone.h"\n'
        '#include <HalPowerManager.h>\n'
        '#include <ctime>\n'
        'namespace kindle3::input {\n'
        'void setBackgroundWorkPending(bool pending);\n'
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
        'void k3FlushProgressThunk() { gK3Progress.flush(); }\n'
        '}  // namespace',
        "header includes & deferred progress",
    )

    # 2. Flush & unregister deferred progress in ~EpubReaderActivity() before epub.reset()
    s = replace_once(
        s,
        "EpubReaderActivity::~EpubReaderActivity() {\n"
        "  ImageBlock::setExtractor(nullptr, nullptr);",
        "EpubReaderActivity::~EpubReaderActivity() {\n"
        "  gK3Progress.flush();\n"
        "  gK3Progress.epub = nullptr;\n"
        "  kindle3::progress::registerFlushCallback(nullptr);\n"
        "  ImageBlock::setExtractor(nullptr, nullptr);",
        "destructor progress flush",
    )

    # 3. Snappy manual turn gap (200 ms -> 40 ms)
    s = replace_once(
        s,
        "constexpr unsigned long kMinManualTurnGapMs = 200;",
        "constexpr unsigned long kMinManualTurnGapMs = 40;",
        "kMinManualTurnGapMs",
    )

    # 4. Single-pass full-frame grayscale (STRIP_ROWS = gh)
    s = replace_once(
        s,
        "constexpr int STRIP_ROWS = 80;\n    const int gh = renderer.getDisplayHeight();",
        "const int gh = renderer.getDisplayHeight();\n    const int STRIP_ROWS = gh;",
        "STRIP_ROWS",
    )

    # 5. Ensure at least 2 lookahead pages so both N+1 and N+2 get pre-rendered into the 4-slot cache
    s = replace_once(
        s,
        "const int maxLookahead = fcm->getIdleLookaheadPages(SETTINGS.getReaderFontId());",
        "const int maxLookahead = std::max(2, fcm->getIdleLookaheadPages(SETTINGS.getReaderFontId()));",
        "maxLookahead",
    )

    # 6. Off-screen 4bpp pre-render of N+1 and N+2 into the 4-slot LRU cache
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

    # 7. Idle loop: flush debounced progress.bin after 1.5s + signal adaptive poll()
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
        "    const bool moreBg = builtMore || backgroundBuildWanted() ||\n"
        "                        (section && !section->isBuilding() && overlay == Overlay::None &&\n"
        "                         lastRenderCompleteMs != 0 && (section->currentPage + 1) < static_cast<int>(section->pageCount) &&\n"
        "                         (idlePrewarmSpine != currentSpineIndex || idlePrewarmPage != section->currentPage ||\n"
        "                          idlePrewarmOffset < 2));\n"
        "    kindle3::input::setBackgroundWorkPending(moreBg);\n"
        "    return;",
        "background work signaling & debounced flush",
    )

    # 8. Debounce intra-chapter progress.bin writes in renderBook() (flush immediately on chapter change)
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

    # 9. Fast ~0.5 ms bidirectional cache-hit path in renderContents() + cache-miss snapshot for Prev Page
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
