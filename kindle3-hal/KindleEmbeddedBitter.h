#pragma once

#include <cstdint>

// Bitter (SIL OFL), the CinderOS Editorial UI typeface, compiled into the binary.
// SdCardFontSystem uses it as the built-in UI font, so the UI never depends on finding font
// files on the userstore and every "use the built-in font" path still renders in Bitter.
namespace kindle3::embedded_bitter {

struct Face {
  const uint8_t* data;
  uint32_t len;
};

// Indexed by style role: 0 = regular, 1 = bold, 2 = italic, 3 = bold-italic.
const Face* faces();

}  // namespace kindle3::embedded_bitter
