#!/usr/bin/env python3
"""Patch CrossPoint's MappedInputManager.cpp at compile time for Kindle PW5 (1236x1648 @ 300 PPI).

1. Routes HeaderBackTapTarget.h through angle brackets so PW5's widened 300-PPI hit target
   in kindle-pw5-hal/components/HeaderBackTapTarget.h takes precedence.
2. Tightens top/bottom/side edge-swipe anchor fractions (0.06 top/bottom = ~99px, 0.12 side = ~148px
   instead of FreeInkUI's 0.14 = 231px and 0.25 = 309px) so vertical list scrolls starting near
   the top or bottom of Library/Settings aren't hijacked by the Frontlight Panel or Home gestures.
"""
import sys

if len(sys.argv) != 3:
    print(f"Usage: {sys.argv[0]} <src.cpp> <dst.cpp>", file=sys.stderr)
    sys.exit(2)

src_path, dst_path = sys.argv[1], sys.argv[2]
with open(src_path, "r", encoding="utf-8") as f:
    text = f.read()

old_inc = '#include "components/HeaderBackTapTarget.h"'
new_inc = '#include <components/HeaderBackTapTarget.h>'
if old_inc not in text:
    print(f"PW5 patch error: missing anchor {old_inc!r} in {src_path}", file=sys.stderr)
    sys.exit(1)
text = text.replace(old_inc, new_inc, 1)

old_edge = "  const bool hit = fui::edgeSwipe(edge, sx, sy, ex, ey, renderer.getScreenWidth(), renderer.getScreenHeight());"
new_edge = (
    "  const float pw5EdgeFrac = (edge == fui::ScreenEdge::Left || edge == fui::ScreenEdge::Right) ? 0.12f : 0.06f;\n"
    "  const bool hit = fui::edgeSwipe(edge, sx, sy, ex, ey, renderer.getScreenWidth(), renderer.getScreenHeight(), pw5EdgeFrac);"
)
if old_edge not in text:
    print(f"PW5 patch error: missing edgeSwipe anchor in {src_path}", file=sys.stderr)
    sys.exit(1)
text = text.replace(old_edge, new_edge, 1)

with open(dst_path, "w", encoding="utf-8") as f:
    f.write(text)
