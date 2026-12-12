#pragma once

#include <cstdint>

// MediaTek MT8110/MT8113 EPDC ("mxcfb" compatibility layer) ioctl ABI for Amazon Kindle
// Paperwhite 5 / Signature Edition (11th Gen, "Bellatrix").
// Verified against Lab126 / KOReader's mxcfb_kindle_h.lua and framebuffer_mxcfb.lua:
// - 96-byte mxcfb_update_data_mtk (MXCFB_SEND_UPDATE_MTK = 0x4060462e)
// - 8-byte mxcfb_update_marker_data (MXCFB_WAIT_FOR_UPDATE_COMPLETE = 0xc008462f)
// - MXCFB_SET_UPDATE_FLAGS_MTK (0x4004463b) with UPDATE_FLAGS_FAST_MODE | UPDATE_FLAGS_MODE_FAST_FLAG
//   to prevent the MTK driver from silently promoting partial updates to REAGL.

namespace kindle_pw5::mxcfb {

inline constexpr uint32_t UPDATE_MODE_PARTIAL = 0;
inline constexpr uint32_t UPDATE_MODE_FULL = 1;

inline constexpr uint32_t WAVEFORM_MODE_INIT = 0;
inline constexpr uint32_t WAVEFORM_MODE_DU = 1;
inline constexpr uint32_t WAVEFORM_MODE_GC16 = 2;
inline constexpr uint32_t WAVEFORM_MODE_GL16 = 3;
inline constexpr uint32_t WAVEFORM_MODE_GLR16 = 4;  // REAGL
inline constexpr uint32_t WAVEFORM_MODE_GLD16 = 5;  // REAGLD
inline constexpr uint32_t WAVEFORM_MODE_A2 = 6;
inline constexpr uint32_t WAVEFORM_MODE_DU4 = 7;
inline constexpr uint32_t WAVEFORM_MODE_GCK16 = 8;
inline constexpr uint32_t WAVEFORM_MODE_GLKW16 = 9;
inline constexpr uint32_t WAVEFORM_MODE_AUTO = 257;

inline constexpr int TEMP_USE_AMBIENT = 4096;

inline constexpr uint32_t EPDC_FLAG_ENABLE_INVERSION = 0x0001;
inline constexpr uint32_t EPDC_FLAG_FORCE_MONOCHROME = 0x0002;
inline constexpr uint32_t MTK_EPDC_FLAG_USE_DITHERING_Y4 = 16384;
inline constexpr uint32_t MTK_EPDC_FLAG_USE_REGAL = 32768;

inline constexpr uint32_t GRAYSCALE_8BIT = 0x1;
inline constexpr uint32_t GRAYSCALE_8BIT_INVERTED = 0x2;

inline constexpr uint32_t UPDATE_FLAGS_FAST_MODE = 0x80000000u;
inline constexpr uint32_t UPDATE_FLAGS_MODE_FAST_FLAG = 1u;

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

struct mxcfb_swipe_data {
  uint32_t direction;
  uint32_t steps;
};

struct mxcfb_update_data_mtk {
  mxcfb_rect update_region;
  uint32_t waveform_mode;
  uint32_t update_mode;
  uint32_t update_marker;
  int temp;
  unsigned int flags;
  int dither_mode;
  int quant_bit;
  mxcfb_alt_buffer_data alt_buffer_data;
  mxcfb_swipe_data swipe_data;
  uint32_t hist_bw_waveform_mode;
  uint32_t hist_gray_waveform_mode;
  uint32_t ts_pxp;
  uint32_t ts_epdc;
};

struct mxcfb_update_marker_data {
  uint32_t update_marker;
  uint32_t collision_test;
};

static_assert(sizeof(mxcfb_rect) == 16, "mxcfb_rect ABI mismatch");
static_assert(sizeof(mxcfb_alt_buffer_data) == 28, "mxcfb_alt_buffer_data ABI mismatch");
static_assert(sizeof(mxcfb_swipe_data) == 8, "mxcfb_swipe_data ABI mismatch");
static_assert(sizeof(mxcfb_update_data_mtk) == 96, "mxcfb_update_data_mtk ABI mismatch");
static_assert(sizeof(mxcfb_update_marker_data) == 8, "mxcfb_update_marker_data ABI mismatch");

inline constexpr unsigned long MXCFB_SEND_UPDATE_MTK = 0x4060462eUL;
inline constexpr unsigned long MXCFB_WAIT_FOR_UPDATE_COMPLETE = 0xc008462fUL;
inline constexpr unsigned long MXCFB_WAIT_FOR_UPDATE_SUBMISSION = 0x40044637UL;
inline constexpr unsigned long MXCFB_SET_UPDATE_FLAGS_MTK = 0x4004463bUL;

}  // namespace kindle_pw5::mxcfb
