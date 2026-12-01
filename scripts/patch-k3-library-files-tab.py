#!/usr/bin/env python3
"""Inject a 4th 'Files' tab into LibraryListActivity for CinderOS (K3 & DXG)
without modifying upstream crosspoint-reader/ submodule files."""
import sys

src_path, dst_path = sys.argv[1], sys.argv[2]
src = open(src_path, "r", encoding="utf-8").read()

replacements = [
    (
        '#include "LibraryListActivity.h"',
        '#include "LibraryListActivity.h"\n#include "activities/ActivityManager.h"\nextern ActivityManager activityManager;',
    ),
    (
        "constexpr int AUTHOR_TAB = 2;\nconstexpr int TAB_SLOTS = AUTHOR_TAB + 1;",
        "constexpr int AUTHOR_TAB = 2;\nconstexpr int FILES_TAB = 3;\nconstexpr int TAB_SLOTS = FILES_TAB + 1;",
    ),
    (
        "const char* tabLabelFor(const int tab) {\n"
        "  if (tab == TITLE_TAB) return tr(STR_LIBRARY_TAB_TITLE);\n"
        "  if (tab == AUTHOR_TAB) return tr(STR_LIBRARY_TAB_AUTHOR);\n"
        "  return tr(STR_LIBRARY_TAB_RECENT);\n"
        "}",
        "const char* tabLabelFor(const int tab) {\n"
        "  if (tab == TITLE_TAB) return tr(STR_LIBRARY_TAB_TITLE);\n"
        "  if (tab == AUTHOR_TAB) return tr(STR_LIBRARY_TAB_AUTHOR);\n"
        "  if (tab == FILES_TAB) return \"Files\";\n"
        "  return tr(STR_LIBRARY_TAB_RECENT);\n"
        "}",
    ),
    (
        "  if (index < 0 || index >= TAB_SLOTS) return;\n",
        "  if (index < 0 || index >= TAB_SLOTS) return;\n"
        "  if (index == FILES_TAB) {\n"
        "    app.clearTapFlash();\n"
        "    this->index.close();\n"
        "    activityManager.goToFileBrowser();\n"
        "    return;\n"
        "  }\n",
    ),
    (
        "fui::TabIndicator LibraryListActivity::tabIndicator(const int index) const {\n"
        "  if (index != activeTab()) return fui::TabIndicator::None;",
        "fui::TabIndicator LibraryListActivity::tabIndicator(const int index) const {\n"
        "  if (index == FILES_TAB || index != activeTab()) return fui::TabIndicator::None;",
    ),
]

for old, new in replacements:
    assert old in src, f"LibraryListActivity patch anchor not found:\n{old}"
    src = src.replace(old, new, 1)

open(dst_path, "w", encoding="utf-8").write(src)
