#!/usr/bin/env python3
"""Scale ReaderToolbarUi.cpp geometry and icons for 300 PPI Kindle Paperwhite 5."""

import sys


def replace_once(text: str, old: str, new: str, label: str) -> str:
    count = text.count(old)
    if count != 1:
        raise SystemExit(
            f"patch-pw5-reader-toolbar.py: anchor '{label}' matched {count} times (expected 1)"
        )
    return text.replace(old, new, 1)


def main() -> None:
    if len(sys.argv) != 3:
        raise SystemExit("Usage: patch-pw5-reader-toolbar.py <input.cpp> <output.cpp>")

    src_path, dst_path = sys.argv[1], sys.argv[2]
    with open(src_path, "r", encoding="utf-8") as f:
        text = f.read()

    # 1. Scale scrub row + tool row dimensions for 300 PPI touch comfort.
    text = replace_once(
        text,
        "constexpr int16_t kScrubButton = 36;  // chapter step buttons (square)\n"
        "constexpr int16_t kScrubKnob = 16;    // round knob on the 2px progress track\n"
        "constexpr int16_t kScrubGap = 12;     // air between the buttons and the track\n"
        "// Tool row: a 24px glyph centred in each slot, the active slot in an outline\n"
        "// pill. The whole slot is the tap target; the row height sets its size.\n"
        "constexpr int16_t kToolRowH = 80;\n"
        "constexpr int16_t kToolPillInset = 10;",
        "constexpr int16_t kScrubButton = 72;  // chapter step buttons (square, 300 PPI)\n"
        "constexpr int16_t kScrubKnob = 30;    // round knob on the 4px progress track\n"
        "constexpr int16_t kScrubGap = 22;     // air between the buttons and the track\n"
        "// Tool row: a 48px (2x integer-scaled) glyph centred in each slot, the active\n"
        "// slot in an outline pill. The whole slot is the tap target.\n"
        "constexpr int16_t kToolRowH = 124;\n"
        "constexpr int16_t kToolPillInset = 18;\n"
        "constexpr int16_t kToolIconSize = 48;",
        "scrub & tool constants",
    )

    # 2. Scale bottom tool-row icons 2x (24px -> 48px via BitmapMode::Contain) and thicker pill outline.
    text = replace_once(
        text,
        "    if (i == model_.activeTool) {\n"
        "      screen.target().stroke(slot.inset(fui::Insets{4, kToolPillInset, 4, kToolPillInset}),\n"
        "                             fui::Paint::solid(fui::Color::Black), 2, pillRadius);\n"
        "    }\n"
        "    const fui::Rect iconRect{static_cast<int16_t>(slot.x + (slot.width - 24) / 2),\n"
        "                             static_cast<int16_t>(slot.y + (slot.height - 24) / 2), 24, 24};\n"
        "    screen.target().bitmap(iconRect, icons[i], fui::BitmapMode::Center);",
        "    if (i == model_.activeTool) {\n"
        "      screen.target().stroke(slot.inset(fui::Insets{6, kToolPillInset, 6, kToolPillInset}),\n"
        "                             fui::Paint::solid(fui::Color::Black), 3, pillRadius);\n"
        "    }\n"
        "    const fui::Rect iconRect{static_cast<int16_t>(slot.x + (slot.width - kToolIconSize) / 2),\n"
        "                             static_cast<int16_t>(slot.y + (slot.height - kToolIconSize) / 2), kToolIconSize,\n"
        "                             kToolIconSize};\n"
        "    screen.target().bitmap(iconRect, icons[i], fui::BitmapMode::Contain);",
        "tool row icons",
    )

    # 3. Scale sheet grabber handle on toolbar sheet.
    text = replace_once(
        text,
        "  sheetProps.grabberMargin = tokens.spaceLg;\n"
        "  sheetProps.grabberInset = static_cast<int16_t>(tokens.spaceLg + tokens.spaceMd);\n"
        "  const int16_t grabberBand =",
        "  sheetProps.grabberWidth = 120;\n"
        "  sheetProps.grabberHeight = 7;\n"
        "  sheetProps.grabberMargin = tokens.spaceLg;\n"
        "  sheetProps.grabberInset = static_cast<int16_t>(tokens.spaceLg + tokens.spaceMd);\n"
        "  const int16_t grabberBand =",
        "toolbar grabber",
    )

    # 4. Scale chapter prev/next step button icons (2x -> 48px) and border thickness.
    text = replace_once(
        text,
        "    stepProps_.styles.normal.borderWidth = 1;",
        "    stepProps_.iconSize = 48;\n"
        "    stepProps_.styles.normal.borderWidth = 2;",
        "step button iconSize",
    )

    # 5. Thicken scrub progress track from 2px to 4px.
    text = replace_once(
        text,
        "    screen.target().fill(fui::Rect{trackX, static_cast<int16_t>(trackY - 1), trackW, 2}, ink);",
        "    screen.target().fill(fui::Rect{trackX, static_cast<int16_t>(trackY - 2), trackW, 4}, ink);",
        "scrub track thickness",
    )

    # 6. Scale sheet grabber handle on panel sheet.
    text = replace_once(
        text,
        "  // Same grabber air as the toolbar sheet / frontlight panel.\n"
        "  sheetProps.grabberMargin = tokens.spaceLg;",
        "  // Same grabber air as the toolbar sheet / frontlight panel.\n"
        "  sheetProps.grabberWidth = 120;\n"
        "  sheetProps.grabberHeight = 7;\n"
        "  sheetProps.grabberMargin = tokens.spaceLg;",
        "panel grabber",
    )

    # 7. Scale panel toggle checkboxes for 300 PPI.
    text = replace_once(
        text,
        "  listProps_.toggleWidth = 28;\n"
        "  listProps_.toggleHeight = 28;",
        "  listProps_.toggleWidth = 44;\n"
        "  listProps_.toggleHeight = 44;",
        "panel toggle checkbox size",
    )

    with open(dst_path, "w", encoding="utf-8") as f:
        f.write(text)


if __name__ == "__main__":
    main()
