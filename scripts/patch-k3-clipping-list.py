#!/usr/bin/env python3
"""Patch EpubReaderClippingListActivity.cpp at build time for Kindle 3 / DXG:
  1. Add 'Add Note' / 'Edit Note' to each clipping's action popup inside the book,
     launching the multi-line Editorial Notepad (NoteEditorActivity) with the quote pinned.
  2. Display any attached note when opening a clipping inside the book.
  3. Re-sync /notes/ after deleting a clipping inside the book.
"""

import sys


def replace_once(src: str, old: str, new: str, label: str) -> str:
    if old not in src:
        raise RuntimeError(f"K3 EpubReaderClippingListActivity hook mismatch: {label}")
    return src.replace(old, new, 1)


def main() -> None:
    if len(sys.argv) != 3:
        sys.exit("usage: patch-k3-clipping-list.py <in.cpp> <out.cpp>")

    with open(sys.argv[1], "r", encoding="utf-8") as f:
        s = f.read()

    s = replace_once(
        s,
        '#include "EpubReaderClippingListActivity.h"',
        '#include "EpubReaderClippingListActivity.h"\n'
        '#include "Kindle3ClipNoteIntent.h"\n'
        '#include "Kindle3NotesExport.h"\n'
        '#include "Kindle3NotesStore.h"\n'
        '#include "NoteEditorActivity.h"',
        "includes for notepad & notes store",
    )

    s = replace_once(
        s,
        "const char* EpubReaderClippingListActivity::headerTitle() const { return tr(STR_CLIPPINGS); }",
        'const char* EpubReaderClippingListActivity::headerTitle() const { return "Highlights"; }',
        "headerTitle Highlights",
    )

    s = replace_once(
        s,
        "    item.label = clipping && clipping->chapterTitle[0] != '\\0' ? clipping->chapterTitle : tr(STR_CLIPPINGS);",
        '    item.label = clipping && clipping->chapterTitle[0] != \'\\0\' ? clipping->chapterTitle : "Highlight";',
        "row fallback label Highlight",
    )

    s = replace_once(
        s,
        "void EpubReaderClippingListActivity::openSelected() {\n"
        "  if (confirmPopup.isActive() || nav.selected < 0 || nav.selected >= listCount()) return;\n"
        "  const Clipping* clipping = CLIPPINGS.clippingAt(static_cast<size_t>(nav.selected));\n"
        "  if (!clipping) return;\n"
        "  static constexpr StrId OPTIONS[] = {StrId::STR_OPEN, StrId::STR_GO_TO_PASSAGE};\n"
        "  const bool anchored = clipping->startOffset != UINT32_MAX && clipping->endOffset != UINT32_MAX;\n"
        "  confirmPopup.show(StrId::STR_CLIPPINGS, OPTIONS, anchored ? 2 : 1, 0, [this](const int index) {\n"
        "    if (index == 0) {\n"
        "      readSelected();\n"
        "      return;\n"
        "    }\n"
        "    const Clipping* selectedClipping = CLIPPINGS.clippingAt(static_cast<size_t>(nav.selected));\n"
        "    if (!selectedClipping) return;\n"
        "    ProgressChangeResult result;\n"
        "    result.spineIndex = selectedClipping->spineIndex;\n"
        "    result.page = selectedClipping->startPage;\n"
        "    result.hasVisibleTextOffset = true;\n"
        "    result.visibleTextOffset = selectedClipping->startOffset;\n"
        "    setResult(std::move(result));\n"
        "    finish();\n"
        "  });\n"
        "  requestUpdate();\n"
        "}",
        "void EpubReaderClippingListActivity::openSelected() {\n"
        "  if (confirmPopup.isActive() || nav.selected < 0 || nav.selected >= listCount()) return;\n"
        "  const Clipping* clipping = CLIPPINGS.clippingAt(static_cast<size_t>(nav.selected));\n"
        "  if (!clipping) return;\n"
        "  std::string clipText;\n"
        "  CLIPPINGS.readClippingText(static_cast<size_t>(nav.selected), clipText);\n"
        "  kindle3::notes::NoteEntry existingNote;\n"
        "  const bool hasNote = !clipText.empty() && kindle3::notes::findNoteForQuote(clipText, existingNote);\n"
        "  const bool anchored = clipping->startOffset != UINT32_MAX && clipping->endOffset != UINT32_MAX;\n"
        "  const char* options[3] = {tr(STR_OPEN), hasNote ? \"Edit Note\" : \"Add Note\", tr(STR_GO_TO_PASSAGE)};\n"
        "  confirmPopup.show(\"Highlights\", options, anchored ? 3 : 2, 0,\n"
        "                    [this, clipText = std::move(clipText), hasNote, existingId = existingNote.id,\n"
        "                     existingText = std::move(existingNote.text)](const int index) {\n"
        "                      if (index == 0) {\n"
        "                        readSelected();\n"
        "                        return;\n"
        "                      }\n"
        "                      if (index == 1) {\n"
        "                        const auto book = kindle3::clip_note_intent::getActiveReaderBook();\n"
        "                        auto ed = makeUniqueNoThrow<NoteEditorActivity>(\n"
        "                            renderer, mappedInput, hasNote ? \"Edit Highlight Note\" : \"Highlight Note\",\n"
        "                            hasNote ? existingText : \"\", book.title, clipText);\n"
        "                        if (!ed) return;\n"
        "                        startActivityForResult(std::move(ed),\n"
        "                                               [this, hasNote, existingId, book, clipText](const ActivityResult& res) {\n"
        "                                                 if (!res.isCancelled) {\n"
        "                                                   const std::string nt = std::get<KeyboardResult>(res.data).text;\n"
        "                                                   if (!nt.empty()) {\n"
        "                                                     if (hasNote) {\n"
        "                                                       kindle3::notes::updateNote(existingId, nt);\n"
        "                                                     } else {\n"
        "                                                       kindle3::notes::addNote(book.path, book.title, nt, clipText);\n"
        "                                                     }\n"
        "                                                     kindle3::notes_export::syncAllToNotesFolder();\n"
        "                                                   }\n"
        "                                                 }\n"
        "                                                 requestUpdate();\n"
        "                                               });\n"
        "                        return;\n"
        "                      }\n"
        "                      const Clipping* selectedClipping = CLIPPINGS.clippingAt(static_cast<size_t>(nav.selected));\n"
        "                      if (!selectedClipping) return;\n"
        "                      ProgressChangeResult result;\n"
        "                      result.spineIndex = selectedClipping->spineIndex;\n"
        "                      result.page = selectedClipping->startPage;\n"
        "                      result.hasVisibleTextOffset = true;\n"
        "                      result.visibleTextOffset = selectedClipping->startOffset;\n"
        "                      setResult(std::move(result));\n"
        "                      finish();\n"
        "                    });\n"
        "  requestUpdate();\n"
        "}",
        "add/edit note option in openSelected",
    )

    s = replace_once(
        s,
        "  const std::string title = clipping->chapterTitle[0] != '\\0' ? clipping->chapterTitle : tr(STR_CLIPPINGS);\n"
        "  auto detail = makeUniqueNoThrow<DictionaryDefinitionActivity>(renderer, mappedInput, title, std::move(text));",
        "  const std::string title = clipping->chapterTitle[0] != '\\0' ? clipping->chapterTitle : \"Highlight\";\n"
        "  kindle3::notes::NoteEntry attached;\n"
        "  if (kindle3::notes::findNoteForQuote(text, attached) && !attached.text.empty()) {\n"
        "    text += \"\\n\\nNote:\\n\" + attached.text;\n"
        "  }\n"
        "  auto detail = makeUniqueNoThrow<DictionaryDefinitionActivity>(renderer, mappedInput, title, std::move(text));",
        "show attached note in readSelected",
    )

    s = replace_once(
        s,
        "  if (!CLIPPINGS.removeClippingAt(static_cast<size_t>(nav.selected))) {\n"
        "    LOG_ERR(\"CLIP\", \"Failed to delete clipping %d\", static_cast<int>(nav.selected));\n"
        "    return;\n"
        "  }",
        "  if (!CLIPPINGS.removeClippingAt(static_cast<size_t>(nav.selected))) {\n"
        "    LOG_ERR(\"CLIP\", \"Failed to delete clipping %d\", static_cast<int>(nav.selected));\n"
        "    return;\n"
        "  }\n"
        "  kindle3::notes_export::syncAllToNotesFolder();",
        "sync /notes/ on deleteSelected",
    )

    with open(sys.argv[2], "w", encoding="utf-8") as f:
        f.write(s)


if __name__ == "__main__":
    main()
