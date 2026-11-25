#pragma once

#include <cstdint>

// Lab126 einkfb Linux kernel framebuffer definitions for Kindle 2/DX/3/4.
// Matches linux-2.6.26-rt-lab126/include/linux/einkfb.h and KOReader einkfb_h.

namespace kindle3::einkfb {

enum fx_type : int {
  fx_none = -1,
  fx_update_partial = 0,
  fx_update_full = 1,
  fx_update_fast = 2,
  fx_update_slow = 3,
  fx_mask = 11,
  fx_buf_is_mask = 14,
  fx_flash = 20,
  fx_invert = 21,
  fx_buffer_load = 99,
  fx_buffer_display_partial = 100,
  fx_buffer_display_full = 101,
};

struct update_area_t {
  int x1;
  int y1;
  int x2;
  int y2;
  fx_type which_fx;
  uint8_t *buffer;
};

static constexpr unsigned long FBIO_EINK_UPDATE_DISPLAY = 0x46db;       // 18139
static constexpr unsigned long FBIO_EINK_UPDATE_DISPLAY_AREA = 0x46dd;  // 18141
static constexpr unsigned long FBIO_EINK_SET_DISPLAY_ORIENTATION = 0x46f0;  // 18160
static constexpr unsigned long FBIO_EINK_GET_DISPLAY_ORIENTATION = 0x46f1;  // 18161

}  // namespace kindle3::einkfb
