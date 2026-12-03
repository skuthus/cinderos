#pragma once

#include <cstdint>

namespace cinder::unicode_fallback {

// Classify Unicode zero-width control characters and typographic spaces that are
// frequently omitted from Latin serif TTF cmaps (e.g. Standard Ebooks' U+202F
// narrow no-break space, U+200A hair space, and U+2060 word joiner before ellipses).
// Returns true if `cp` should synthesize an invisible blank glyph instead of falling
// back to a missing-glyph tofu box (U+FFFD).
// `advanceNum / 100` scales the face's regular ASCII space (U+0020) advance width
// (0 = zero-width invisible control, 50 = half-space, 100 = full space, etc.).
inline bool syntheticBlankAdvancePercent(const uint32_t cp, uint16_t& advancePctOut) {
  switch (cp) {
    // Zero-width invisibles / format controls
    case 0x00ADu:  // Soft hyphen
    case 0x200Bu:  // Zero-width space
    case 0x200Cu:  // Zero-width non-joiner
    case 0x200Du:  // Zero-width joiner
    case 0x200Eu:  // Left-to-right mark
    case 0x200Fu:  // Right-to-left mark
    case 0x2060u:  // Word joiner (used heavily by Standard Ebooks before ellipses)
    case 0xFEFFu:  // Zero-width no-break space / BOM
      advancePctOut = 0;
      return true;

    // Hair / thin / narrow no-break spaces
    case 0x200Au:  // Hair space
      advancePctOut = 35;
      return true;
    case 0x2009u:  // Thin space
    case 0x202Fu:  // Narrow no-break space (Standard Ebooks: "that …")
    case 0x205Fu:  // Medium mathematical space
      advancePctOut = 55;
      return true;

    // Standard / figure / punctuation / fractional em spaces
    case 0x00A0u:  // No-break space
    case 0x2006u:  // Six-per-em space
    case 0x2008u:  // Punctuation space
      advancePctOut = 100;
      return true;
    case 0x2005u:  // Four-per-em space
      advancePctOut = 110;
      return true;
    case 0x2004u:  // Three-per-em space
    case 0x2007u:  // Figure space
      advancePctOut = 135;
      return true;
    case 0x2002u:  // En space
      advancePctOut = 160;
      return true;
    case 0x2003u:  // Em space
      advancePctOut = 260;
      return true;

    default:
      return false;
  }
}

}  // namespace cinder::unicode_fallback
