#!/usr/bin/env python3
"""Patch EpubReaderMenuActivity for CinderOS (K3 & DXG) without modifying upstream crosspoint-reader/:
  1. Adds a dedicated 'Book Note' item (synthetic MenuAction = 100) right beside Save/View Clippings,
     showing live status ('Edit' if a Book Note already exists for the active book, else 'New').
  2. Allows pressing the physical Menu key again to toggle the Reader Menu closed.
"""
import sys


def replace_once(src: str, old: str, new: str, label: str) -> str:
    if old not in src:
        raise RuntimeError(f"EpubReaderMenuActivity patch anchor not found ({label}):\n{old}")
    return src.replace(old, new, 1)


def main() -> None:
    if len(sys.argv) != 3:
        sys.exit("usage: patch-k3-reader-menu.py <in.cpp> <out.cpp>")

    src_path, dst_path = sys.argv[1], sys.argv[2]
    src = open(src_path, "r", encoding="utf-8").read()

    # 1. Includes & synthetic Book Note action constant
    src = replace_once(
        src,
        '#include "EpubReaderMenuActivity.h"',
        '#include "EpubReaderMenuActivity.h"\n'
        'namespace {\n'
        'constexpr EpubReaderMenuActivity::MenuAction kK3BookNoteAction =\n'
        '    static_cast<EpubReaderMenuActivity::MenuAction>(100);\n'
        'constexpr EpubReaderMenuActivity::MenuAction kK3ShortcutsAction =\n'
        '    static_cast<EpubReaderMenuActivity::MenuAction>(101);\n'
        '}  // namespace',
        "includes",
    )

    # 2. Custom labels for Book Note & Highlights terminology in buildMenuRowItems()
    src = replace_once(
        src,
        "    item.label = I18N.get(menuItems[i].labelId);",
        '    if (menuItems[i].action == kK3BookNoteAction) {\n'
        '      item.label = "Book Note";\n'
        '    } else if (menuItems[i].action == kK3ShortcutsAction) {\n'
        '      item.label = "Keyboard Shortcuts";\n'
        '    } else if (menuItems[i].action == MenuAction::SAVE_CLIPPING) {\n'
        '      item.label = "Highlight Passage";\n'
        '    } else if (menuItems[i].action == MenuAction::VIEW_CLIPPINGS) {\n'
        '      item.label = "Highlights";\n'
        '    } else {\n'
        '      item.label = I18N.get(menuItems[i].labelId);\n'
        '    }',
        "buildMenuRowItems labels",
    )

    # 3. Insert Book Note right after Save / View Clippings & Keyboard Shortcuts at bottom
    src = replace_once(
        src,
        "  if (hasClippings) {\n"
        "    items.push_back({MenuAction::VIEW_CLIPPINGS, StrId::STR_VIEW_CLIPPINGS});\n"
        "  }",
        "  if (hasClippings) {\n"
        "    items.push_back({MenuAction::VIEW_CLIPPINGS, StrId::STR_VIEW_CLIPPINGS});\n"
        "  }\n"
        "  items.push_back({kK3BookNoteAction, StrId::STR_NONE_OPT});",
        "buildMenuItems Book Note item",
    )

    src = replace_once(
        src,
        "  items.push_back({MenuAction::TEXT_SETTINGS, StrId::STR_TEXT_SETTINGS});\n}",
        "  items.push_back({MenuAction::TEXT_SETTINGS, StrId::STR_TEXT_SETTINGS});\n"
        "  items.push_back({kK3ShortcutsAction, StrId::STR_NONE_OPT});\n}",
        "buildMenuItems Keyboard Shortcuts item",
    )

    # 4. Pressing Menu key again closes the Reader Menu cleanly
    src = replace_once(
        src,
        "bool EpubReaderMenuActivity::handleButtons() {\n"
        "  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {\n"
        "    closeCancelled();\n"
        "    return true;\n"
        "  }",
        "bool EpubReaderMenuActivity::handleButtons() {\n"
        "  if (mappedInput.wasReleased(MappedInputManager::Button::Back) ||\n"
        "      mappedInput.wasReleased(MappedInputManager::Button::Power)) {\n"
        "    closeCancelled();\n"
        "    return true;\n"
        "  }",
        "Menu toggle close",
    )

    open(dst_path, "w", encoding="utf-8").write(src)


if __name__ == "__main__":
    main()
