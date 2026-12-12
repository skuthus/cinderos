#!/usr/bin/env python3
"""Patch upstream TtfEpdFont.cpp during compilation (without touching submodule):
1. Inject device-specific FreeType embolden26_6 (optional: kindle3 | kindle3-pw1 | kindle3-pw5 | voyage | none)
2. Synthesize invisible blank/space glyphs for missing Unicode typographic spaces
   and zero-width joiners (U+202F, U+2060, U+200A, U+2002, U+2003, U+200B, U+FEFF, etc.)
   so Standard Ebooks and fine-typeset EPUBs never render tofu boxes before ellipses.
"""
import sys

if len(sys.argv) != 4:
    sys.exit("Usage: patch-ttf-epdfont.py <mode: kindle3|kindle3-pw1|kindle3-pw5|voyage|none> <in.cpp> <out.cpp>")

mode, src_path, dst_path = sys.argv[1], sys.argv[2], sys.argv[3]
src = open(src_path, "r", encoding="utf-8").read()

# kindle3-pw1 / kindle3-pw5: the Kindle Keyboard 3 interface on 212-PPI PW1 (190 DPI) or
# 300-PPI PW5 (270 DPI = 150 * 300/167), so UI and reading fonts keep K3 physical sizes.
if mode in ("kindle3-pw1", "kindle3-pw5"):
    dpi_anchor = "FONT_RASTER_DPI * 64u"
    assert src.count(dpi_anchor) == 2, "FONT_RASTER_DPI anchors not found in TtfEpdFont.cpp"
    raster_dpi = "270u" if mode == "kindle3-pw5" else "190u"
    src = src.replace(dpi_anchor, f"{raster_dpi} * 64u")
    mode = "kindle3"

inc_anchor = '#include "TtfEpdFont.h"'
assert inc_anchor in src, "TtfEpdFont.h include anchor not found"
extra_incs = '#include "TtfEpdFont.h"\n#include "KindleUnicodeSpaceFallback.h"'
if mode == "kindle3":
    extra_incs += '\n#include "Kindle3TextTone.h"'
elif mode == "voyage":
    extra_incs += '\n#include "VoyageTextTone.h"'
elif mode != "none":
    sys.exit(f"Unknown mode: {mode}")
src = src.replace(inc_anchor, extra_incs, 1)

if mode in ("kindle3", "voyage"):
    stem_anchor = "ro.stemDarkening = true;"
    assert stem_anchor in src, "stemDarkening anchor not found"
    if mode == "kindle3":
        tone_expr = "kindle3::text_tone::embolden26_6ForFont(this, f.sizePx)"
    else:
        tone_expr = "kindle_voyage::text_tone::embolden26_6ForFont(this, f.sizePx)"
    src = src.replace(stem_anchor, f"ro.stemDarkening = true; ro.embolden26_6 = {tone_expr};", 1)

# Synthesize blank/space glyph when a TTF lacks a standard Unicode space or zero-width joiner
gid_anchor = "  if (gid == 0 && cp != REPLACEMENT_GLYPH) return nullptr;"
assert gid_anchor in src, "gid == 0 anchor not found in TtfEpdFont.cpp"

tbl_need = "f.maxGlyphs" if mode == "kindle3" else "f.glyphs.size() + 1"
tbl_step = "f.maxGlyphs" if mode == "kindle3" else "64"
fallback_block = f"""  if (gid == 0 && cp != REPLACEMENT_GLYPH) {{
    uint16_t blankPct = 0;
    if (cinder::unicode_fallback::syntheticBlankAdvancePercent(cp, blankPct)) {{
      uint16_t adv12_4 = 0;
      if (blankPct > 0) {{
        const freeink::font::FtFont::GlyphId spGid = f.ft->glyphId(0x20u);
        freeink::font::FtFont::GlyphMetrics spGm;
        if (spGid != 0 && f.ft->metricsGlyph26_6(spGid, f.owner->size26_6_, spGm)) {{
          const int32_t spAdv = fp4::truncate26_6_to_4(spGm.advance26_6);
          if (spAdv > 0) {{
            const int32_t scaled = (spAdv * static_cast<int32_t>(blankPct) + 50) / 100;
            adv12_4 = static_cast<uint16_t>(scaled > 0 ? scaled : 1);
          }}
        }}
      }}
      if (f.glyphs.size() < f.maxGlyphs &&
          reserveChecked(f.glyphs, {tbl_need}, {tbl_step}, f.maxGlyphs) &&
          reserveChecked(f.cps, {tbl_need}, {tbl_step}, f.maxGlyphs) &&
          reserveChecked(f.slot, {tbl_need}, {tbl_step}, f.maxGlyphs)) {{
        EpdGlyph blank{{}};
        blank.advanceX = adv12_4;
        blank.dataLength = 0;
        f.glyphs.push_back(blank);
        if (!f.coreFull && f.coreCap > 0 && f.coreCount < f.maxCoreGlyphs) f.coreCount++;
        const uint16_t newIdx = static_cast<uint16_t>(f.glyphs.size() - 1);
        const auto it = std::lower_bound(f.cps.begin(), f.cps.end(), cp);
        const size_t pos = static_cast<size_t>(it - f.cps.begin());
        f.cps.insert(it, cp);
        f.slot.insert(f.slot.begin() + pos, newIdx);
        return &f.glyphs[newIdx];
      }}
    }}
    return nullptr;
  }}"""

src = src.replace(gid_anchor, fallback_block, 1)

# kindle3 / kindle3-pw1: make the glyph/kerning caches safe across threads. The render task draws
# under RenderLock, but some code measures or draws text from the main loop without it, and two
# threads faulting into the same face corrupted its caches (a SIGSEGV inside the kerning cache
# insert, and a tripped glyph-failure flag that left uncached letters blank). Every TtfEpdFont entry
# point now takes one process-wide recursive mutex (recursive: they call each other; one lock for
# all fonts, so eviction across fonts cannot deadlock; ComplexShaper is only reached through these,
# so its own mutex always nests inside). Glyph tables and bitmap arenas are reserved at their full
# cap, so a pointer handed to the renderer is never moved by another thread's fault.
if mode == "kindle3":
    import re
    src = src.replace(extra_incs, extra_incs + "\n#include <mutex>", 1)
    lock_def = (
        "\nnamespace {\n"
        "std::recursive_mutex& cinderFontMutex() {\n"
        "  static std::recursive_mutex m;\n"
        "  return m;\n"
        "}\n"
        "}  // namespace\n"
        "#define CINDER_FONT_LOCK std::lock_guard<std::recursive_mutex> cinderFontLock_(cinderFontMutex());\n"
    )
    # After the include block: before the first namespace/definition that follows the includes.
    first_ns = src.index("\nnamespace {")
    src = src[:first_ns] + lock_def + src[first_ns:]
    locked = ["load", "loadVariantOf", "faultGlyph", "faultKern", "shapeThunk", "advanceThunk",
              "bitmapThunk", "coverageThunk", "loadTable", "build", "addCoverage", "clearCache",
              "releaseResidentCaches"]
    for name in locked:
        m = re.search(r"\n[^\n;]*TtfEpdFont::" + name + r"\([^{;]*\)\s*(const\s*)?\{\n", src)
        assert m, "TtfEpdFont::" + name + " definition not found"
        src = src[:m.end()] + "  CINDER_FONT_LOCK\n" + src[m.end():]
    table_old = ("reserveChecked(f.glyphs, f.glyphs.size() + 1, kTableStep, f.maxGlyphs) &&\n"
                 "           reserveChecked(f.cps, f.cps.size() + 1, kTableStep, f.maxGlyphs) &&\n"
                 "           reserveChecked(f.slot, f.slot.size() + 1, kTableStep, f.maxGlyphs)")
    assert src.count(table_old) == 1, "glyph table reserve anchor not found"
    src = src.replace(table_old,
                      "reserveChecked(f.glyphs, f.maxGlyphs, f.maxGlyphs, f.maxGlyphs) &&\n"
                      "           reserveChecked(f.cps, f.maxGlyphs, f.maxGlyphs, f.maxGlyphs) &&\n"
                      "           reserveChecked(f.slot, f.maxGlyphs, f.maxGlyphs, f.maxGlyphs)")
    arena_old = "reserveChecked(bmpVec, bmpUsed + bytes, 4096, bmpCap)"
    assert src.count(arena_old) == 2, "bitmap arena reserve anchors not found"
    src = src.replace(arena_old, "reserveChecked(bmpVec, std::max(bmpCap, bmpUsed + bytes), bmpCap, bmpCap)")

open(dst_path, "w", encoding="utf-8").write(src)
