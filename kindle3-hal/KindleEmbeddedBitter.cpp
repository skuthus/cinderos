#include "KindleEmbeddedBitter.h"

// The TTF files are pulled in with .incbin; paths are relative to the repository root, where
// make runs the compiler. The Makefile lists them as prerequisites so edits trigger a rebuild.
#define CINDER_BITTER_DIR "kual-extension/crosspoint/fonts/Bitter-TTF/"
#if defined(__APPLE__)
#define CINDER_BITTER_SECTION ".section __TEXT,__const\n"
#define CINDER_BITTER_SYM_PREFIX "_"
#else
#define CINDER_BITTER_SECTION ".section .rodata.cinder_bitter,\"a\"\n"
#define CINDER_BITTER_SYM_PREFIX ""
#endif

#define CINDER_EMBED(sym, file)                         \
  CINDER_BITTER_SECTION                                 \
  ".balign 16\n"                                        \
  ".globl " CINDER_BITTER_SYM_PREFIX #sym "\n"          \
  CINDER_BITTER_SYM_PREFIX #sym ":\n"                   \
  ".incbin \"" CINDER_BITTER_DIR file "\"\n"            \
  ".globl " CINDER_BITTER_SYM_PREFIX #sym "_end\n"      \
  CINDER_BITTER_SYM_PREFIX #sym "_end:\n"               \
  ".previous\n"

__asm__(CINDER_EMBED(cinder_bitter_regular, "Bitter-Regular.ttf")
            CINDER_EMBED(cinder_bitter_bold, "Bitter-Bold.ttf")
                CINDER_EMBED(cinder_bitter_italic, "Bitter-Italic.ttf")
                    CINDER_EMBED(cinder_bitter_bold_italic, "Bitter-BoldItalic.ttf"));

extern "C" {
extern const uint8_t cinder_bitter_regular[], cinder_bitter_regular_end[];
extern const uint8_t cinder_bitter_bold[], cinder_bitter_bold_end[];
extern const uint8_t cinder_bitter_italic[], cinder_bitter_italic_end[];
extern const uint8_t cinder_bitter_bold_italic[], cinder_bitter_bold_italic_end[];
}

namespace kindle3::embedded_bitter {

const Face* faces() {
  static const Face kFaces[4] = {
      {cinder_bitter_regular, static_cast<uint32_t>(cinder_bitter_regular_end - cinder_bitter_regular)},
      {cinder_bitter_bold, static_cast<uint32_t>(cinder_bitter_bold_end - cinder_bitter_bold)},
      {cinder_bitter_italic, static_cast<uint32_t>(cinder_bitter_italic_end - cinder_bitter_italic)},
      {cinder_bitter_bold_italic, static_cast<uint32_t>(cinder_bitter_bold_italic_end - cinder_bitter_bold_italic)},
  };
  return kFaces;
}

}  // namespace kindle3::embedded_bitter
