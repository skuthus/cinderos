#!/usr/bin/env python3
"""Patch ClipSelectionActivity.cpp at build time for Kindle 3 / DXG:
When finishing a non-lookup text selection on non-touch Kindles, show an inline
OptionPopup directly over the highlighted page ("Highlight" / "Highlight & Add Note")
instead of a blank post-selection confirmation screen.
"""

import sys


def replace_once(src: str, old: str, new: str, label: str) -> str:
    if old not in src:
        raise RuntimeError(f"K3 ClipSelectionActivity hook mismatch: {label}")
    return src.replace(old, new, 1)


def main() -> None:
    if len(sys.argv) != 3:
        sys.exit("usage: patch-k3-clip-selection.py <in.cpp> <out.cpp>")

    with open(sys.argv[1], "r", encoding="utf-8") as f:
        s = f.read()

    s = replace_once(
        s,
        '#include "ClipSelectionActivity.h"',
        '#include "ClipSelectionActivity.h"\n#include "Kindle3ClipNoteIntent.h"',
        "include Kindle3ClipNoteIntent.h",
    )

    s = replace_once(
        s,
        "  if (buttons & Input::INPUT_CONFIRM) {\n"
        "    confirmSelection(isLookup() ? ClippingResult::Action::Lookup : ClippingResult::Action::Clip);\n"
        "    return true;\n"
        "  }",
        "  if (buttons & Input::INPUT_CONFIRM) {\n"
        "    if (!isLookup() && rangeStart >= 0) {\n"
        "      static const char* const CLIP_NOTE_OPTS[] = {\"Highlight\", \"Highlight & Add Note\"};\n"
        "      actionPopup.show(\"Selection\", CLIP_NOTE_OPTS, 2, 0, [this](const int idx) {\n"
        "        kindle3::clip_note_intent::setAddNoteAfterClip(idx == 1);\n"
        "        confirmSelection(ClippingResult::Action::Clip);\n"
        "      });\n"
        "      requestUpdate();\n"
        "      return true;\n"
        "    }\n"
        "    kindle3::clip_note_intent::setAddNoteAfterClip(false);\n"
        "    confirmSelection(isLookup() ? ClippingResult::Action::Lookup : ClippingResult::Action::Clip);\n"
        "    return true;\n"
        "  }",
        "inline Highlight / Highlight & Add Note chooser",
    )

    with open(sys.argv[2], "w", encoding="utf-8") as f:
        f.write(s)


if __name__ == "__main__":
    main()
