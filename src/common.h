#ifndef CY_COMMON_H
#define CY_COMMON_H

#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__has_include)
#  if __has_include(<stdbit.h>)
#    include <stdbit.h>
#    define CY_HAS_STDBIT 1
#  endif
#endif

static inline uint32_t cy_next_pow2_u32(uint32_t v) {
    if (v <= 1u) {
        return 1u;
    }
#if defined(CY_HAS_STDBIT)
    return stdc_bit_ceil_ui(v);
#elif defined(__GNUC__) || defined(__clang__)
    return 1u << (32u - (uint32_t)__builtin_clz(v - 1u));
#else
    v--;
    v |= v >> 1;
    v |= v >> 2;
    v |= v >> 4;
    v |= v >> 8;
    v |= v >> 16;
    return v + 1u;
#endif
}

static inline uint32_t cy_hash_bytes(const char* data, size_t len) {
    /* FNV-1a 32-bit */
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; i++) {
        h ^= (uint8_t)data[i];
        h *= 16777619u;
    }
    return h;
}

static inline uint32_t cy_hash_u64(uint64_t x) {
    /* SplitMix64 finalizer folded to 32-bit */
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebULL;
    x ^= x >> 31;
    return (uint32_t)(x ^ (x >> 32));
}

#endif /* CY_COMMON_H */
