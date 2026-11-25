// ARMv5TE Linux __sync_* atomic helpers using the kernel's __kuser_cmpxchg
// helper at 0xffff0fc0 (available since Linux 2.6.12, zero user-mode ldrex/strex).
//
// Needed when statically linking Zig's compiler-rt for arm-linux-musleabi
// with -mcpu=arm926ej_s (ARMv5TE) on Kindle Keyboard 3 (Linux 2.6.26-rt-lab126).

#include <stdint.h>

typedef int (*kuser_cmpxchg_t)(uint32_t oldval, uint32_t newval, volatile uint32_t *ptr);
#define KUSER_CMPXCHG ((kuser_cmpxchg_t)0xffff0fc0)

static inline int kuser_cas32(volatile uint32_t *ptr, uint32_t oldval, uint32_t newval) {
  return KUSER_CMPXCHG(oldval, newval, ptr);
}

void k3_sync_synchronize(void) __asm__("__sync_synchronize");
void k3_sync_synchronize(void) {
  volatile uint32_t dummy = 0;
  (void)kuser_cas32(&dummy, 0, 0);
}

// ---- 4-byte atomics ----

uint32_t k3_sync_val_cas_4(volatile uint32_t *ptr, uint32_t oldval, uint32_t newval)
    __asm__("__sync_val_compare_and_swap_4");
uint32_t k3_sync_val_cas_4(volatile uint32_t *ptr, uint32_t oldval, uint32_t newval) {
  for (;;) {
    uint32_t cur = *ptr;
    if (cur != oldval) return cur;
    if (kuser_cas32(ptr, oldval, newval) == 0) return oldval;
  }
}

uint32_t k3_sync_tas_4(volatile uint32_t *ptr, uint32_t val)
    __asm__("__sync_lock_test_and_set_4");
uint32_t k3_sync_tas_4(volatile uint32_t *ptr, uint32_t val) {
  for (;;) {
    uint32_t cur = *ptr;
    if (kuser_cas32(ptr, cur, val) == 0) return cur;
  }
}

#define DEFINE_FETCH_OP_4(name, op_expr) \
  uint32_t k3_sync_fetch_##name##_4(volatile uint32_t *ptr, uint32_t val) \
      __asm__("__sync_fetch_and_" #name "_4"); \
  uint32_t k3_sync_fetch_##name##_4(volatile uint32_t *ptr, uint32_t val) { \
    for (;;) { \
      uint32_t cur = *ptr; \
      uint32_t nxt = (op_expr); \
      if (kuser_cas32(ptr, cur, nxt) == 0) return cur; \
    } \
  }

DEFINE_FETCH_OP_4(add,  cur + val)
DEFINE_FETCH_OP_4(sub,  cur - val)
DEFINE_FETCH_OP_4(or,   cur | val)
DEFINE_FETCH_OP_4(and,  cur & val)
DEFINE_FETCH_OP_4(xor,  cur ^ val)
DEFINE_FETCH_OP_4(nand, ~(cur & val))
DEFINE_FETCH_OP_4(umax, cur > val ? cur : val)
DEFINE_FETCH_OP_4(umin, cur < val ? cur : val)
DEFINE_FETCH_OP_4(max,  (int32_t)cur > (int32_t)val ? cur : val)
DEFINE_FETCH_OP_4(min,  (int32_t)cur < (int32_t)val ? cur : val)

// ---- Sub-word (1-byte and 2-byte) atomics via aligned 32-bit kuser_cmpxchg ----

#define DEFINE_SUBWORD_CAS(bytes, utype, mask_const) \
  utype k3_sync_val_cas_##bytes(volatile utype *ptr, utype oldval, utype newval) \
      __asm__("__sync_val_compare_and_swap_" #bytes); \
  utype k3_sync_val_cas_##bytes(volatile utype *ptr, utype oldval, utype newval) { \
    uintptr_t addr = (uintptr_t)ptr; \
    volatile uint32_t *word = (volatile uint32_t *)(addr & ~(uintptr_t)3); \
    unsigned shift = (unsigned)((addr & 3u) * 8u); \
    uint32_t mask = ((uint32_t)(mask_const)) << shift; \
    for (;;) { \
      uint32_t oldw = *word; \
      utype cur = (utype)((oldw >> shift) & (mask_const)); \
      if (cur != oldval) return cur; \
      uint32_t neww = (oldw & ~mask) | (((uint32_t)newval << shift) & mask); \
      if (kuser_cas32(word, oldw, neww) == 0) return oldval; \
    } \
  } \
  utype k3_sync_tas_##bytes(volatile utype *ptr, utype val) \
      __asm__("__sync_lock_test_and_set_" #bytes); \
  utype k3_sync_tas_##bytes(volatile utype *ptr, utype val) { \
    uintptr_t addr = (uintptr_t)ptr; \
    volatile uint32_t *word = (volatile uint32_t *)(addr & ~(uintptr_t)3); \
    unsigned shift = (unsigned)((addr & 3u) * 8u); \
    uint32_t mask = ((uint32_t)(mask_const)) << shift; \
    for (;;) { \
      uint32_t oldw = *word; \
      utype cur = (utype)((oldw >> shift) & (mask_const)); \
      uint32_t neww = (oldw & ~mask) | (((uint32_t)val << shift) & mask); \
      if (kuser_cas32(word, oldw, neww) == 0) return cur; \
    } \
  }

DEFINE_SUBWORD_CAS(1, uint8_t,  0xffu)
DEFINE_SUBWORD_CAS(2, uint16_t, 0xffffu)

#define DEFINE_SUBWORD_FETCH_OP(bytes, utype, stype, mask_const, name, op_expr) \
  utype k3_sync_fetch_##name##_##bytes(volatile utype *ptr, utype val) \
      __asm__("__sync_fetch_and_" #name "_" #bytes); \
  utype k3_sync_fetch_##name##_##bytes(volatile utype *ptr, utype val) { \
    uintptr_t addr = (uintptr_t)ptr; \
    volatile uint32_t *word = (volatile uint32_t *)(addr & ~(uintptr_t)3); \
    unsigned shift = (unsigned)((addr & 3u) * 8u); \
    uint32_t mask = ((uint32_t)(mask_const)) << shift; \
    for (;;) { \
      uint32_t oldw = *word; \
      utype cur = (utype)((oldw >> shift) & (mask_const)); \
      utype nxt = (utype)(op_expr); \
      uint32_t neww = (oldw & ~mask) | (((uint32_t)nxt << shift) & mask); \
      if (kuser_cas32(word, oldw, neww) == 0) return cur; \
    } \
  }

#define DEFINE_SUBWORD_OPS(bytes, utype, stype, mask_const) \
  DEFINE_SUBWORD_FETCH_OP(bytes, utype, stype, mask_const, add,  cur + val) \
  DEFINE_SUBWORD_FETCH_OP(bytes, utype, stype, mask_const, sub,  cur - val) \
  DEFINE_SUBWORD_FETCH_OP(bytes, utype, stype, mask_const, or,   cur | val) \
  DEFINE_SUBWORD_FETCH_OP(bytes, utype, stype, mask_const, and,  cur & val) \
  DEFINE_SUBWORD_FETCH_OP(bytes, utype, stype, mask_const, xor,  cur ^ val) \
  DEFINE_SUBWORD_FETCH_OP(bytes, utype, stype, mask_const, nand, ~(cur & val)) \
  DEFINE_SUBWORD_FETCH_OP(bytes, utype, stype, mask_const, umax, cur > val ? cur : val) \
  DEFINE_SUBWORD_FETCH_OP(bytes, utype, stype, mask_const, umin, cur < val ? cur : val) \
  DEFINE_SUBWORD_FETCH_OP(bytes, utype, stype, mask_const, max,  (stype)cur > (stype)val ? cur : val) \
  DEFINE_SUBWORD_FETCH_OP(bytes, utype, stype, mask_const, min,  (stype)cur < (stype)val ? cur : val)

DEFINE_SUBWORD_OPS(1, uint8_t,  int8_t,  0xffu)
DEFINE_SUBWORD_OPS(2, uint16_t, int16_t, 0xffffu)

// ---- 8-byte atomics (spinlock on kuser_cmpxchg; Linux 2.6.26 lacks kuser_cmpxchg64) ----

static volatile uint32_t g_atomic64_lock = 0;

static inline void atomic64_acquire(void) {
  while (kuser_cas32(&g_atomic64_lock, 0, 1) != 0) {
  }
}

static inline void atomic64_release(void) {
  (void)kuser_cas32(&g_atomic64_lock, 1, 0);
}

uint64_t k3_sync_val_cas_8(volatile uint64_t *ptr, uint64_t oldval, uint64_t newval)
    __asm__("__sync_val_compare_and_swap_8");
uint64_t k3_sync_val_cas_8(volatile uint64_t *ptr, uint64_t oldval, uint64_t newval) {
  atomic64_acquire();
  uint64_t cur = *ptr;
  if (cur == oldval) *ptr = newval;
  atomic64_release();
  return cur;
}

uint64_t k3_sync_tas_8(volatile uint64_t *ptr, uint64_t val)
    __asm__("__sync_lock_test_and_set_8");
uint64_t k3_sync_tas_8(volatile uint64_t *ptr, uint64_t val) {
  atomic64_acquire();
  uint64_t cur = *ptr;
  *ptr = val;
  atomic64_release();
  return cur;
}

#define DEFINE_FETCH_OP_8(name, op_expr) \
  uint64_t k3_sync_fetch_##name##_8(volatile uint64_t *ptr, uint64_t val) \
      __asm__("__sync_fetch_and_" #name "_8"); \
  uint64_t k3_sync_fetch_##name##_8(volatile uint64_t *ptr, uint64_t val) { \
    atomic64_acquire(); \
    uint64_t cur = *ptr; \
    *ptr = (op_expr); \
    atomic64_release(); \
    return cur; \
  }

DEFINE_FETCH_OP_8(add,  cur + val)
DEFINE_FETCH_OP_8(sub,  cur - val)
DEFINE_FETCH_OP_8(or,   cur | val)
DEFINE_FETCH_OP_8(and,  cur & val)
DEFINE_FETCH_OP_8(xor,  cur ^ val)
DEFINE_FETCH_OP_8(nand, ~(cur & val))
DEFINE_FETCH_OP_8(umax, cur > val ? cur : val)
DEFINE_FETCH_OP_8(umin, cur < val ? cur : val)
DEFINE_FETCH_OP_8(max,  (int64_t)cur > (int64_t)val ? cur : val)
DEFINE_FETCH_OP_8(min,  (int64_t)cur < (int64_t)val ? cur : val)
