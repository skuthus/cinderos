#!/usr/bin/env python3
"""Patch FileBrowserActivity for CinderOS (K3, DXG, & PW1) without modifying upstream crosspoint-reader/:
  1. Applies Kindle3FileFilter (hides Kindle system folders & non-ebook clutter unless Show All Files is On).
  2. Adds matching Library tab bar ('Recent | Title | Author | [Files]') in Books mode.
  3. Makes returning to Library effortless:
     - D-pad Left from any folder immediately returns to Library.
     - Back at root '/' returns to Library (physical Home key always goes Home).
     - Menu key opens entry actions (including 'Back to Library').
  4. Enables PW1 touch support: tappable Library tab strip (0=Recent, 1=Title, 2=Author, 3=Files)
     via KindleTouch.h HitList and strict scroll-vs-back swipe disambiguation.
"""
import sys


def replace_once(src: str, old: str, new: str, label: str) -> str:
    if old not in src:
        raise RuntimeError(f"FileBrowserActivity patch anchor not found ({label}):\n{old}")
    return src.replace(old, new, 1)


def main() -> None:
    if len(sys.argv) != 3:
        sys.exit("usage: patch-k3-file-browser.py <in.cpp> <out.cpp>")

    src_path, dst_path = sys.argv[1], sys.argv[2]
    src = open(src_path, "r", encoding="utf-8").read()

    # 1. Includes & helper geometry
    src = replace_once(
        src,
        '#include "FileBrowserActivity.h"',
        '#include "FileBrowserActivity.h"\n'
        '#include <HalGPIO.h>\n'
        '#include <atomic>\n'
        '#include <cstdlib>\n'
        '#include "Kindle3FileFilter.h"\n'
        '#include "KindleTouch.h"\n'
        '#include "activities/ActivityManager.h"\n'
        'extern ActivityManager activityManager;\n'
        'extern HalGPIO gpio;\n'
        'namespace kindle3::library_nav {\n'
        'extern std::atomic<int> pendingTab;\n'
        '}  // namespace kindle3::library_nav\n'
        'namespace {\n'
        'kindle3::touch::HitList gFilesTabHits;\n'
        'int k3FilesTabBarHeight(const GfxRenderer& renderer) {\n'
        '  return renderer.getLineHeight(UI_10_FONT_ID) + (renderer.getScreenHeight() >= 1000 ? 18 : 14);\n'
        '}\n'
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

    # 1b. Clear tab hit list on onEnter/onExit so stale rects never linger
    src = replace_once(
        src,
        "void FileBrowserActivity::onEnter() {\n"
        "  UiListActivity::onEnter();",
        "void FileBrowserActivity::onEnter() {\n"
        "  gFilesTabHits.clear();\n"
        "  UiListActivity::onEnter();",
        "onEnter clear hit list",
    )

    src = replace_once(
        src,
        "void FileBrowserActivity::onExit() {\n"
        "  Activity::onExit();",
        "void FileBrowserActivity::onExit() {\n"
        "  gFilesTabHits.clear();\n"
        "  Activity::onExit();",
        "onExit clear hit list",
    )

    # 2. Kindle3FileFilter directory & file filtering
    src = replace_once(
        src,
        'files.emplace_back(std::string(fileNameBuffer.get()) + "/");',
        'if (kindle3::file_filter::shouldShowDirectory(basepath, fileNameBuffer.get())) '
        'files.emplace_back(std::string(fileNameBuffer.get()) + "/");',
        "dir filter",
    )

    src = replace_once(
        src,
        "} else if (FsHelpers::hasReflowableBookExtension(filename) || FsHelpers::hasXtcExtension(filename) ||\n"
        "                 FsHelpers::hasImageExtension(filename)) {",
        "} else if (kindle3::file_filter::shouldShowFile(filename) && "
        "(true || FsHelpers::hasReflowableBookExtension(filename) || FsHelpers::hasXtcExtension(filename) ||\n"
        "                 FsHelpers::hasImageExtension(filename))) {",
        "file filter",
    )

    # 3. handleCustomInput: PW1 tappable tab strip + K3 Left -> Library + Menu -> entry actions + gate long-press Back
    src = replace_once(
        src,
        "bool FileBrowserActivity::handleCustomInput() {\n"
        "  if (optionPopup.handleInput(mappedInput, [this] { requestUpdate(); })) return true;\n"
        "\n"
        "  // Long press BACK (1s+) goes to root folder (Books mode only).\n"
        "  // In firmware-pick mode we keep navigation simple: short Back = up dir / cancel.\n"
        "  if (mode == Mode::Books && mappedInput.wasReleased(MappedInputManager::Button::Back) &&\n"
        '      mappedInput.getHeldTime() >= GO_HOME_MS && basepath != "/") {',
        "bool FileBrowserActivity::handleCustomInput() {\n"
        "  if (optionPopup.handleInput(mappedInput, [this] { requestUpdate(); })) return true;\n"
        "\n"
        "  if (mode == Mode::Books) {\n"
        "#ifdef KINDLE_PW1_NATIVE\n"
        "    if (int tx = 0, ty = 0; kindle3::touch::tapped(mappedInput, tx, ty)) {\n"
        "      const int hitTab = gFilesTabHits.at(tx, ty);\n"
        "      if (hitTab >= 0 && hitTab < 3) {\n"
        "        kindle3::library_nav::pendingTab.store(hitTab, std::memory_order_release);\n"
        "        app.clearTapFlash();\n"
        "        activityManager.goToLibrary();\n"
        "        return true;\n"
        "      }\n"
        "      if (hitTab == 3) {\n"
        "#if FREEINK_CAP_TOUCH\n"
        "        closeSwipeDelete();\n"
        "#endif\n"
        "        return true;\n"
        "      }\n"
        "    }\n"
        "#endif\n"
        "    if (gpio.wasPressed(HalGPIO::BTN_LEFT)) {\n"
        "      app.clearTapFlash();\n"
        "      activityManager.goToLibrary();\n"
        "      return true;\n"
        "    }\n"
        "    if (mappedInput.wasReleased(MappedInputManager::Button::Power)) {\n"
        "      if (!files.empty()) {\n"
        "        showEntryActions();\n"
        "      } else {\n"
        "        activityManager.goToLibrary();\n"
        "      }\n"
        "      return true;\n"
        "    }\n"
        "  }\n"
        "\n"
        "  // Long press BACK (1s+) goes to root folder (Books mode only, non-touch buttons).\n"
        "  // In firmware-pick mode we keep navigation simple: short Back = up dir / cancel.\n"
        "  if (!mappedInput.hasTouch() && mode == Mode::Books &&\n"
        "      mappedInput.wasReleased(MappedInputManager::Button::Back) && mappedInput.getHeldTime() >= GO_HOME_MS &&\n"
        '      basepath != "/") {',
        "handleCustomInput tabs/Left/Menu/BackHold",
    )

    # 4. showEntryActions: include "Back to Library" option
    src = replace_once(
        src,
        "  const char* fileActionOptions[] = {tr(STR_OPEN), tr(STR_DELETE), tr(STR_RENAME)};\n"
        "  RenderLock lock(*this);\n"
        '  optionPopup.show("", fileNameBuffer.get(), fileActionOptions, isDirectory ? 2 : 3, /*currentIndex=*/0,\n'
        "                   [this](const int index) {\n"
        "                     if (index == 0) {\n"
        "                       activateSelected();\n"
        "                     } else if (index == 1) {\n"
        "                       deleteSelected();\n"
        "                     } else if (index == 2) {\n"
        "                       startRename();\n"
        "                     }\n"
        "                   });",
        '  const char* dirActionOptions[] = {tr(STR_OPEN), "Back to Library", tr(STR_DELETE)};\n'
        '  const char* fileActionOptions[] = {tr(STR_OPEN), "Back to Library", tr(STR_DELETE), tr(STR_RENAME)};\n'
        "  RenderLock lock(*this);\n"
        '  optionPopup.show("", fileNameBuffer.get(), isDirectory ? dirActionOptions : fileActionOptions,\n'
        "                   isDirectory ? 3 : 4, /*currentIndex=*/0,\n"
        "                   [this](const int index) {\n"
        "                     if (index == 0) {\n"
        "                       activateSelected();\n"
        "                     } else if (index == 1) {\n"
        "                       app.clearTapFlash();\n"
        "                       activityManager.goToLibrary();\n"
        "                     } else if (index == 2) {\n"
        "                       deleteSelected();\n"
        "                     } else if (index == 3) {\n"
        "                       startRename();\n"
        "                     }\n"
        "                   });",
        "showEntryActions Back to Library",
    )

    # 5. handleButtons: strict scroll-vs-back swipe disambiguation + Back at root '/' returns to Library
    src = replace_once(
        src,
        "bool FileBrowserActivity::handleButtons() {\n"
        "  if (mode == Mode::Books && mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, GO_HOME_MS)) {\n"
        "    app.clearTapFlash();\n"
        "    showEntryActions();\n"
        "    return true;\n"
        "  }\n"
        "\n"
        "  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {\n"
        "    activateSelected();\n"
        "    return true;\n"
        "  }\n"
        "\n"
        "  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {\n"
        "    // Short press: go up one directory, or go home if at root\n"
        "    if (mappedInput.getHeldTime() < GO_HOME_MS) {\n"
        '      if (basepath != "/") {\n'
        "        const std::string oldPath = basepath;\n"
        "\n"
        "        {\n"
        "          // buildScreen() runs on the render task and reads basepath plus `files`\n"
        "          // through the row provider; mutate only under the render lock.\n"
        "          RenderLock lock(*this);\n"
        "          basepath.replace(basepath.find_last_of('/'), std::string::npos, \"\");\n"
        '          if (basepath.empty()) basepath = "/";\n'
        "          loadFiles();\n"
        "\n"
        "          const auto pos = oldPath.find_last_of('/');\n"
        '          const std::string dirName = oldPath.substr(pos + 1) + "/";\n'
        "          nav.selected = static_cast<int>(findEntry(dirName));\n"
        "          nav.top = 0;\n"
        "          nav.follow(listCount());\n"
        "        }\n"
        "\n"
        "        requestUpdate();\n"
        "      } else if (mode == Mode::PickFirmware) {\n"
        "        // Firmware picker at root: cancel back to caller instead of going home.\n"
        "        ActivityResult res;\n"
        "        res.isCancelled = true;\n"
        "        setResult(std::move(res));\n"
        "        finish();\n"
        "      } else {\n"
        "        onGoHome();\n"
        "      }\n"
        "    }\n"
        "    return true;\n"
        "  }\n"
        "\n"
        "  return false;\n"
        "}",
        "bool FileBrowserActivity::handleButtons() {\n"
        "  auto performBack = [this]() {\n"
        '    if (basepath != "/") {\n'
        "      const std::string oldPath = basepath;\n"
        "\n"
        "      {\n"
        "        // buildScreen() runs on the render task and reads basepath plus `files`\n"
        "        // through the row provider; mutate only under the render lock.\n"
        "        RenderLock lock(*this);\n"
        "        basepath.replace(basepath.find_last_of('/'), std::string::npos, \"\");\n"
        '        if (basepath.empty()) basepath = "/";\n'
        "        loadFiles();\n"
        "\n"
        "        const auto pos = oldPath.find_last_of('/');\n"
        '        const std::string dirName = oldPath.substr(pos + 1) + "/";\n'
        "        nav.selected = static_cast<int>(findEntry(dirName));\n"
        "        nav.top = 0;\n"
        "        nav.follow(listCount());\n"
        "      }\n"
        "\n"
        "      requestUpdate();\n"
        "    } else if (mode == Mode::PickFirmware) {\n"
        "      // Firmware picker at root: cancel back to caller instead of going home.\n"
        "      ActivityResult res;\n"
        "      res.isCancelled = true;\n"
        "      setResult(std::move(res));\n"
        "      finish();\n"
        "    } else {\n"
        "      app.clearTapFlash();\n"
        "      activityManager.goToLibrary();\n"
        "    }\n"
        "  };\n"
        "\n"
        "  switch (classifyTouchSwipe(mappedInput, renderer)) {\n"
        "    case K3TouchSwipe::Back:\n"
        "      if (routingReady()) app.route(fui::InputSnapshot{.touchReleased = true, .touchX = -1, .touchY = -1});\n"
        "      performBack();\n"
        "      return true;\n"
        "    case K3TouchSwipe::Vertical:\n"
        "      return false;\n"
        "    case K3TouchSwipe::Swallow:\n"
        "      if (routingReady()) app.route(fui::InputSnapshot{.touchReleased = true, .touchX = -1, .touchY = -1});\n"
        "      return true;\n"
        "    case K3TouchSwipe::None:\n"
        "      break;\n"
        "  }\n"
        "\n"
        "  if (mode == Mode::Books && mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, GO_HOME_MS)) {\n"
        "    app.clearTapFlash();\n"
        "    showEntryActions();\n"
        "    return true;\n"
        "  }\n"
        "\n"
        "  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {\n"
        "    activateSelected();\n"
        "    return true;\n"
        "  }\n"
        "\n"
        "  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {\n"
        "    // Short press: go up one directory, or return to Library / cancel if at root\n"
        "    if (mappedInput.getHeldTime() < GO_HOME_MS) {\n"
        "      if (mappedInput.hasTouch() && routingReady()) {\n"
        "        app.route(fui::InputSnapshot{.touchReleased = true, .touchX = -1, .touchY = -1});\n"
        "      }\n"
        "      performBack();\n"
        "    }\n"
        "    return true;\n"
        "  }\n"
        "\n"
        "  return false;\n"
        "}",
        "handleButtons swipe disambiguation & Back -> Library",
    )

    # 6. buildScreen: reserve room for the Library tab bar in Books mode
    src = replace_once(
        src,
        "  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,\n"
        "                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});",
        "  const int tabOffset = (mode == Mode::Books) ? k3FilesTabBarHeight(renderer) : 0;\n"
        "  screen.setContentMarginFromScreen(\n"
        "      fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight + tabOffset), 0,\n"
        "                  static_cast<int16_t>(metrics.buttonHintsHeight), 0});",
        "buildScreen tab margin",
    )

    # 7. drawChrome: render matching 'Recent | Title | Author | [Files]' tab bar + PW1 touch hit rects
    src = replace_once(
        src,
        "  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, folderName.c_str());\n"
        "}",
        "#ifdef KINDLE_PW1_NATIVE\n"
        "  kindle3::touch::HitList::Builder tabHits(gFilesTabHits);\n"
        "#endif\n"
        "  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, folderName.c_str());\n"
        "  if (mode == Mode::Books) {\n"
        "    const int tabY = metrics.topPadding + metrics.headerHeight;\n"
        "    const int tabH = k3FilesTabBarHeight(renderer);\n"
        "    const int sidePad = metrics.contentSidePadding;\n"
        "    const int barW = pageWidth - sidePad * 2;\n"
        "    const int slotW = barW / 4;\n"
        "    const int ui10LH = renderer.getLineHeight(UI_10_FONT_ID);\n"
        "    const int textY = tabY + (tabH - ui10LH) / 2;\n"
        '    const char* labels[4] = {tr(STR_LIBRARY_TAB_RECENT), tr(STR_LIBRARY_TAB_TITLE), tr(STR_LIBRARY_TAB_AUTHOR), "Files"};\n'
        "    renderer.fillRect(0, tabY, pageWidth, tabH, false);\n"
        "    for (int i = 0; i < 4; ++i) {\n"
        "      const int sx = sidePad + i * slotW;\n"
        "      const bool active = (i == 3);\n"
        "      const auto style = active ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;\n"
        "      const int tw = renderer.getTextWidth(UI_10_FONT_ID, labels[i], style);\n"
        "      const int tx = sx + std::max(0, (slotW - tw) / 2);\n"
        "      if (active) {\n"
        "        const int pillPad = 12;\n"
        "        const int pw = std::min(slotW - 4, tw + pillPad * 2);\n"
        "        const int px = sx + (slotW - pw) / 2;\n"
        "        const int py = tabY + 3;\n"
        "        const int ph = tabH - 6;\n"
        "        renderer.fillRect(px, py, pw, ph, true);\n"
        "        renderer.drawText(UI_10_FONT_ID, tx, textY, labels[i], false, style);\n"
        "      } else {\n"
        "        renderer.drawText(UI_10_FONT_ID, tx, textY, labels[i], true, style);\n"
        "      }\n"
        "#ifdef KINDLE_PW1_NATIVE\n"
        "      tabHits.add(i, sx, tabY, slotW, tabH);\n"
        "#endif\n"
        "    }\n"
        "    renderer.drawLine(sidePad, tabY + tabH - 1, pageWidth - sidePad, tabY + tabH - 1, true);\n"
        "  }\n"
        "#ifdef KINDLE_PW1_NATIVE\n"
        "  tabHits.commit();\n"
        "#endif\n"
        "}",
        "drawChrome Library tab strip",
    )

    # 8. drawFooter: show 'Library' at root '/' instead of 'Home'
    src = replace_once(
        src,
        '  const char* backLabel = (basepath == "/") ? (mode == Mode::PickFirmware ? tr(STR_BACK) : tr(STR_HOME)) : tr(STR_BACK);',
        '  const char* backLabel = (basepath == "/") ? (mode == Mode::PickFirmware ? tr(STR_BACK) : tr(STR_LIBRARY)) : tr(STR_BACK);',
        "drawFooter backLabel Library",
    )

    open(dst_path, "w", encoding="utf-8").write(src)


if __name__ == "__main__":
    main()
