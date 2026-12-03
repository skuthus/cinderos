#!/usr/bin/env python3
"""Patch upstream TtfEpdFont.cpp during compilation (without touching submodule):
1. Inject device-specific FreeType embolden26_6 (optional: kindle3 | voyage | none)
2. Synthesize invisible blank/space glyphs for missing Unicode typographic spaces
   and zero-width joiners (U+202F, U+2060, U+200A, U+2002, U+2003, U+200B, U+FEFF, etc.)
   so Standard Ebooks and fine-typeset EPUBs never render tofu boxes before ellipses.
"""
import sys

if len(sys.argv) != 4:
    sys.exit("Usage: patch-ttf-epdfont.py <mode: kindle3|voyage|none> <in.cpp> <out.cpp>")

mode, src_path, dst_path = sys.argv[1], sys.argv[2], sys.argv[3]
src = open(src_path, "r", encoding="utf-8").read()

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

fallback_block = """  if (gid == 0 && cp != REPLACEMENT_GLYPH) {
    uint16_t blankPct = 0;
    if (cinder::unicode_fallback::syntheticBlankAdvancePercent(cp, blankPct)) {
      uint16_t adv12_4 = 0;
      if (blankPct > 0) {
        const freeink::font::FtFont::GlyphId spGid = f.ft->glyphId(0x20u);
        freeink::font::FtFont::GlyphMetrics spGm;
        if (spGid != 0 && f.ft->metricsGlyph26_6(spGid, f.owner->size26_6_, spGm)) {
          const int32_t spAdv = fp4::truncate26_6_to_4(spGm.advance26_6);
          if (spAdv > 0) {
            const int32_t scaled = (spAdv * static_cast<int32_t>(blankPct) + 50) / 100;
            adv12_4 = static_cast<uint16_t>(scaled > 0 ? scaled : 1);
          }
        }
      }
      if (f.glyphs.size() < f.maxGlyphs &&
          reserveChecked(f.glyphs, f.glyphs.size() + 1, 64, f.maxGlyphs) &&
          reserveChecked(f.cps, f.cps.size() + 1, 64, f.maxGlyphs) &&
          reserveChecked(f.slot, f.slot.size() + 1, 64, f.maxGlyphs)) {
        EpdGlyph blank{};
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
      }
    }
    return nullptr;
  }"""

src = src.replace(gid_anchor, fallback_block, 1)
open(dst_path, "w", encoding="utf-8").write(src)
