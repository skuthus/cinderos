#!/usr/bin/env python3
"""Patch FileBrowserActivity for CinderOS (K3 & DXG) without modifying upstream crosspoint-reader/:
  1. Applies Kindle3FileFilter (hides Kindle system folders & non-ebook clutter unless Show All Files is On).
  2. Adds matching Library tab bar ('Recent | Title | Author | [Files]') in Books mode.
  3. Makes returning to Library effortless:
     - D-pad Left from any folder immediately returns to Library.
     - Back at root '/' returns to Library (physical Home key always goes Home).
     - Menu key opens entry actions (including 'Back to Library').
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
        '#include "Kindle3FileFilter.h"\n'
        '#include "activities/ActivityManager.h"\n'
        'extern ActivityManager activityManager;\n'
        'extern HalGPIO gpio;\n'
        'namespace {\n'
        'int k3FilesTabBarHeight(const GfxRenderer& renderer) {\n'
        '  return renderer.getLineHeight(UI_10_FONT_ID) + (renderer.getScreenHeight() >= 1000 ? 18 : 14);\n'
        '}\n'
        '}  // namespace',
        "includes",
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

    # 3. handleCustomInput: Left -> instant return to Library; Menu -> entry actions (or Back to Library if empty)
    src = replace_once(
        src,
        "bool FileBrowserActivity::handleCustomInput() {\n"
        "  if (optionPopup.handleInput(mappedInput, [this] { requestUpdate(); })) return true;",
        "bool FileBrowserActivity::handleCustomInput() {\n"
        "  if (optionPopup.handleInput(mappedInput, [this] { requestUpdate(); })) return true;\n"
        "\n"
        "  if (mode == Mode::Books) {\n"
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
        "  }",
        "handleCustomInput Left/Menu",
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

    # 5. Back at root '/' in Books mode returns directly to Library (physical Home key always goes Home)
    src = replace_once(
        src,
        "      } else {\n"
        "        onGoHome();\n"
        "      }",
        "      } else {\n"
        "        app.clearTapFlash();\n"
        "        activityManager.goToLibrary();\n"
        "      }",
        "Back at root -> Library",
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

    # 7. drawChrome: render matching 'Recent | Title | Author | [Files]' tab bar in Books mode
    src = replace_once(
        src,
        "  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, folderName.c_str());\n"
        "}",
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
        "    }\n"
        "    renderer.drawLine(sidePad, tabY + tabH - 1, pageWidth - sidePad, tabY + tabH - 1, true);\n"
        "  }\n"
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
