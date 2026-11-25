#pragma once

#include_next <esp_heap_caps.h>

#ifndef KINDLE3_HEAP_CAPS_CALLOC_DEFINED
#define KINDLE3_HEAP_CAPS_CALLOC_DEFINED
inline void *heap_caps_calloc(const size_t n, const size_t size, unsigned /*caps*/) {
  return std::calloc(n, size);
}
#endif
