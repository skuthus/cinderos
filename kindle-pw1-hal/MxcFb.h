#pragma once

#include <cstdint>

// Freescale i.MX50 EPDC ("mxcfb") ioctl ABI for Amazon Kindle Paperwhite 2012 ("Celeste"/"Yoshi").
// Lab126's FW 5.x kernel uses the same 72-byte mxcfb_update_data as later Kindles, but the
// pre-Carta "Pearl" wait-for-complete ioctl takes a bare uint32_t marker and there is no REAGL
// waveform (verified against KOReader's mxcfb_kindle_h.lua / framebuffer_mxcfb.lua, which drive
// KindlePaperWhite with refresh_k51 + kindle_pearl_mxc_wait_for_update_complete).

namespace kindle_pw1::mxcfb {

inline constexpr uint32_t UPDATE_MODE_PARTIAL = 0;
inline constexpr uint32_t UPDATE_MODE_FULL = 1;

inline constexpr uint32_t WAVEFORM_MODE_INIT = 0;
inline constexpr uint32_t WAVEFORM_MODE_DU = 1;
inline constexpr uint32_t WAVEFORM_MODE_GC16 = 2;
inline constexpr uint32_t WAVEFORM_MODE_GC16_FAST = 3;
inline constexpr uint32_t WAVEFORM_MODE_A2 = 4;
inline constexpr uint32_t WAVEFORM_MODE_GL16 = 5;
inline constexpr uint32_t WAVEFORM_MODE_GL16_FAST = 6;
inline constexpr uint32_t WAVEFORM_MODE_DU4 = 7;
inline constexpr uint32_t WAVEFORM_MODE_REAGL = 8;
inline constexpr uint32_t WAVEFORM_MODE_REAGLD = 9;
inline constexpr uint32_t WAVEFORM_MODE_GL16_INV = 11;
inline constexpr uint32_t WAVEFORM_MODE_AUTO = 257;

inline constexpr int TEMP_USE_AMBIENT = 4096;
inline constexpr int TEMP_USE_AUTO = 4097;

inline constexpr uint32_t EPDC_FLAG_ENABLE_INVERSION = 0x0001;
inline constexpr uint32_t EPDC_FLAG_FORCE_MONOCHROME = 0x0002;

inline constexpr uint32_t GRAYSCALE_8BIT = 0x1;
inline constexpr uint32_t GRAYSCALE_8BIT_INVERTED = 0x2;

struct mxcfb_rect {
  uint32_t top;
  uint32_t left;
  uint32_t width;
  uint32_t height;
};

struct mxcfb_alt_buffer_data {
  uint32_t phys_addr;
  uint32_t width;
  uint32_t height;
  mxcfb_rect alt_update_region;
};

struct mxcfb_update_data {
  mxcfb_rect update_region;
  uint32_t waveform_mode;
  uint32_t update_mode;
  uint32_t update_marker;
  uint32_t hist_bw_waveform_mode;
  uint32_t hist_gray_waveform_mode;
  int temp;
  unsigned int flags;
  mxcfb_alt_buffer_data alt_buffer_data;
};

struct mxcfb_update_marker_data {
  uint32_t update_marker;
  uint32_t collision_test;
};

static_assert(sizeof(mxcfb_rect) == 16, "mxcfb_rect ABI mismatch");
static_assert(sizeof(mxcfb_alt_buffer_data) == 28, "mxcfb_alt_buffer_data ABI mismatch");
static_assert(sizeof(mxcfb_update_data) == 72, "mxcfb_update_data ABI mismatch");
static_assert(sizeof(mxcfb_update_marker_data) == 8, "mxcfb_update_marker_data ABI mismatch");

inline constexpr unsigned long MXCFB_SEND_UPDATE = 0x4048462eUL;
// Pearl (KT / PW1) variant: _IOW('F', 0x2F, __u32).
inline constexpr unsigned long MXCFB_WAIT_FOR_UPDATE_COMPLETE_PEARL = 0x4004462fUL;
inline constexpr unsigned long MXCFB_WAIT_FOR_UPDATE_SUBMISSION = 0x40044637UL;

}  // namespace kindle_pw1::mxcfb
