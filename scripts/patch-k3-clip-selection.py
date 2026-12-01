#!/usr/bin/env python3
"""Patch ClipSelectionActivity.cpp at build time for Kindle 3 / DXG:
  1. Shade existing highlights on the page inside ClipSelectionActivity so users can see
     them clearly while navigating with the D-pad cursor.
  2. Pressing Confirm when the cursor is on an existing highlighted word (before anchoring
     a new range) pops up an inline action menu right over the page:
     "Edit Note" / "Add Note", "Delete Highlight", "New Selection Here".
  3. Finishing a new non-lookup text selection pops up an inline OptionPopup right over
     the highlighted page ("Highlight" / "Highlight & Add Note").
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
        "    if (!isLookup() && rangeStart < 0 && selected >= 0 && selected < static_cast<int>(wordCount) &&\n"
        "        words[selected].pageOffset == 0) {\n"
        "      const WordBox& curWord = words[selected];\n"
        "      const auto& spans = kindle3::clip_note_intent::getPageHighlights();\n"
        "      for (const auto& sp : spans) {\n"
        "        bool hit = false;\n"
        "        if (sp.startOffset != UINT32_MAX && curWord.startOffset != UINT32_MAX && curWord.endOffset != UINT32_MAX) {\n"
        "          hit = (curWord.endOffset > sp.startOffset && curWord.startOffset < sp.endOffset);\n"
        "        } else {\n"
        "          hit = (curWord.pageWordIndex >= sp.startWord && curWord.pageWordIndex <= sp.endWord);\n"
        "        }\n"
        "        if (hit) {\n"
        "          const char* opts[3] = {sp.hasNote ? \"Edit Note\" : \"Add Note\", \"Delete Highlight\",\n"
        "                                 \"New Selection Here\"};\n"
        "          const size_t hitIdx = sp.clippingIndex;\n"
        "          actionPopup.show(\"Highlight\", opts, 3, 0, [this, hitIdx](const int idx) {\n"
        "            if (idx == 0) {\n"
        "              kindle3::clip_note_intent::setExistingAction(\n"
        "                  kindle3::clip_note_intent::ExistingClipAction::EditNote, hitIdx);\n"
        "              cancel();\n"
        "            } else if (idx == 1) {\n"
        "              kindle3::clip_note_intent::setExistingAction(\n"
        "                  kindle3::clip_note_intent::ExistingClipAction::Delete, hitIdx);\n"
        "              cancel();\n"
        "            } else {\n"
        "              rangeStart = selected;\n"
        "              requestUpdate();\n"
        "            }\n"
        "          });\n"
        "          requestUpdate();\n"
        "          return true;\n"
        "        }\n"
        "      }\n"
        "    }\n"
        "    if (isLookup()) {\n"
        "      if (rangeStart < 0) rangeStart = selected;\n"
        "      if (selected >= 0 && selected < static_cast<int>(wordCount)) {\n"
        "        kindle3::clip_note_intent::setLastLookupWordY(words[selected].y + textOffset());\n"
        "      }\n"
        "      kindle3::clip_note_intent::setAddNoteAfterClip(false);\n"
        "      confirmSelection(ClippingResult::Action::Lookup);\n"
        "      return true;\n"
        "    }\n"
        "    if (!isLookup() && rangeStart >= 0) {\n"
        "      if (rangeStart == selected && lookupAvailable) {\n"
        "        static const char* const CLIP_LOOKUP_OPTS[] = {\"Highlight\", \"Highlight & Add Note\", \"Look Up Word\"};\n"
        "        actionPopup.show(\"Selection\", CLIP_LOOKUP_OPTS, 3, 0, [this](const int idx) {\n"
        "          if (idx == 2) {\n"
        "            if (selected >= 0 && selected < static_cast<int>(wordCount)) {\n"
        "              kindle3::clip_note_intent::setLastLookupWordY(words[selected].y + textOffset());\n"
        "            }\n"
        "            kindle3::clip_note_intent::setAddNoteAfterClip(false);\n"
        "            confirmSelection(ClippingResult::Action::Lookup);\n"
        "          } else {\n"
        "            kindle3::clip_note_intent::setAddNoteAfterClip(idx == 1);\n"
        "            confirmSelection(ClippingResult::Action::Clip);\n"
        "          }\n"
        "        });\n"
        "      } else {\n"
        "        static const char* const CLIP_NOTE_OPTS[] = {\"Highlight\", \"Highlight & Add Note\"};\n"
        "        actionPopup.show(\"Selection\", CLIP_NOTE_OPTS, 2, 0, [this](const int idx) {\n"
        "          kindle3::clip_note_intent::setAddNoteAfterClip(idx == 1);\n"
        "          confirmSelection(ClippingResult::Action::Clip);\n"
        "        });\n"
        "      }\n"
        "      requestUpdate();\n"
        "      return true;\n"
        "    }\n"
        "    kindle3::clip_note_intent::setAddNoteAfterClip(false);\n"
        "    confirmSelection(isLookup() ? ClippingResult::Action::Lookup : ClippingResult::Action::Clip);\n"
        "    return true;\n"
        "  }",
        "existing-highlight popup & new-selection chooser",
    )

    s = replace_once(
        s,
        "void ClipSelectionActivity::drawSelection() const {\n"
        "  const int offset = textOffset();\n"
        "  const int offsetX = textXOffset();\n"
        "  const int first = rangeStart < 0 ? selected : std::min(rangeStart, selected);",
        "void ClipSelectionActivity::drawSelection() const {\n"
        "  const int offset = textOffset();\n"
        "  const int offsetX = textXOffset();\n"
        "  if (currentPageOffset == 0 && !isLookup()) {\n"
        "    const auto& spans = kindle3::clip_note_intent::getPageHighlights();\n"
        "    if (!spans.empty()) {\n"
        "      for (size_t i = 0; i < wordCount; ++i) {\n"
        "        const WordBox& w = words[i];\n"
        "        if (w.pageOffset != 0) break;\n"
        "        for (const auto& sp : spans) {\n"
        "          const bool hit = (sp.startOffset != UINT32_MAX && w.startOffset != UINT32_MAX &&\n"
        "                            w.endOffset != UINT32_MAX)\n"
        "                               ? (w.endOffset > sp.startOffset && w.startOffset < sp.endOffset)\n"
        "                               : (w.pageWordIndex >= sp.startWord && w.pageWordIndex <= sp.endWord);\n"
        "          if (hit) {\n"
        "            renderer.fillRectDither(w.x + offsetX, w.y + offset, w.width, w.height, Color::LightGray,\n"
        "                                    GfxRenderer::DitherMode::PreserveInk);\n"
        "            break;\n"
        "          }\n"
        "        }\n"
        "      }\n"
        "    }\n"
        "  }\n"
        "  const int first = rangeStart < 0 ? selected : std::min(rangeStart, selected);",
        "shade existing page highlights in ClipSelectionActivity",
    )

    with open(sys.argv[2], "w", encoding="utf-8") as f:
        f.write(s)


if __name__ == "__main__":
    main()
