#!/usr/bin/env python3
"""Reuse existing FontDecompressor page slots for the same fontData during accumulating prewarm."""

import sys


def replace_once(text: str, old: str, new: str, label: str) -> str:
    count = text.count(old)
    if count != 1:
        raise SystemExit(
            f"patch-pw5-font-decompressor.py: anchor '{label}' matched {count} times (expected 1)"
        )
    return text.replace(old, new, 1)


def main() -> None:
    if len(sys.argv) != 3:
        raise SystemExit("Usage: patch-pw5-font-decompressor.py <input.cpp> <output.cpp>")

    src_path, dst_path = sys.argv[1], sys.argv[2]
    with open(src_path, "r", encoding="utf-8") as f:
        text = f.read()

    text = replace_once(
        text,
        "  // Allocate the next available slot (caller must call freePageBuffer/clearCache to reset)\n"
        "  if (pageSlotCount >= MAX_PAGE_SLOTS) {\n"
        "    LOG_ERR(\"FDC\", \"All %u page buffer slots full, cannot prewarm fontData=%p\", MAX_PAGE_SLOTS, (void*)fontData);\n"
        "    return -1;\n"
        "  }\n"
        "  PageSlot& slot = pageSlots[pageSlotCount];",
        "  // Reuse an existing slot for the same fontData (or an empty slot) so accumulating\n"
        "  // PrewarmScope passes across page turns do not exhaust MAX_PAGE_SLOTS.\n"
        "  int slotIdx = -1;\n"
        "  int emptyIdx = -1;\n"
        "  for (uint8_t s = 0; s < pageSlotCount; s++) {\n"
        "    if (pageSlots[s].fontData == fontData) {\n"
        "      fiFontFree(pageSlots[s].buffer);\n"
        "      fiFontFree(pageSlots[s].glyphs);\n"
        "      pageSlots[s] = {};\n"
        "      slotIdx = s;\n"
        "      break;\n"
        "    }\n"
        "    if (emptyIdx < 0 && pageSlots[s].fontData == nullptr) {\n"
        "      emptyIdx = s;\n"
        "    }\n"
        "  }\n"
        "  bool appendSlot = false;\n"
        "  if (slotIdx < 0) {\n"
        "    if (emptyIdx >= 0) {\n"
        "      slotIdx = emptyIdx;\n"
        "    } else if (pageSlotCount < MAX_PAGE_SLOTS) {\n"
        "      slotIdx = pageSlotCount;\n"
        "      appendSlot = true;\n"
        "    } else {\n"
        "      LOG_ERR(\"FDC\", \"All %u page buffer slots full, cannot prewarm fontData=%p\", MAX_PAGE_SLOTS, (void*)fontData);\n"
        "      return -1;\n"
        "    }\n"
        "  }\n"
        "  PageSlot& slot = pageSlots[slotIdx];",
        "allocate/reuse page slot",
    )

    text = replace_once(
        text,
        "  slot.fontData = fontData;\n"
        "  slot.glyphCount = glyphCount;\n"
        "  pageSlotCount++;",
        "  slot.fontData = fontData;\n"
        "  slot.glyphCount = glyphCount;\n"
        "  if (appendSlot) pageSlotCount++;",
        "commit pageSlotCount",
    )

    with open(dst_path, "w", encoding="utf-8") as f:
        f.write(text)


if __name__ == "__main__":
    main()
