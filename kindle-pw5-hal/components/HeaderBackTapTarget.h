#pragma once

// Kindle Paperwhite 5 (300 PPI) override of HeaderBackTapTarget.h:
// At 300 PPI, BaseTheme's 48px leading back icon is only 0.16" wide, and users naturally
// tap either the arrow or the adjacent header title (x up to ~200px). Asymmetric right
// padding (+160px) covers the arrow + title start while keeping vertical padding bounded
// above the first list row below the 151px header.
namespace HeaderBackTapTarget {
inline int x = 0;
inline int y = 0;
inline int w = 0;
inline int h = 0;

inline void set(const int newX, const int newY, const int newW, const int newH) {
  x = newX;
  y = newY;
  w = newW;
  h = newH;
}

inline void clear() { w = 0; }

inline bool containsUnpadded(const int tx, const int ty) {
  return w > 0 && tx >= x && tx < x + w && ty >= y && ty < y + h;
}

inline bool contains(const int tx, const int ty) {
  constexpr int PAD_LEFT = 48;
  constexpr int PAD_RIGHT = 160;
  constexpr int PAD_Y = 44;
  return w > 0 && tx >= x - PAD_LEFT && tx < x + w + PAD_RIGHT && ty >= y - PAD_Y &&
         ty < y + h + PAD_Y;
}
}  // namespace HeaderBackTapTarget
