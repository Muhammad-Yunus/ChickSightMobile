#if defined(__riscv) && defined(CHICKSIGHT_SG2002_TDL) && CHICKSIGHT_SG2002_TDL

#include <stdbool.h>
#include <stdint.h>

/*
 * Sophgo reCamera SG2002 vendor libs (e.g. libsys.so) have undefined references
 * to GCC libatomic sub-word helpers such as __atomic_compare_exchange_1 while
 * declaring only libc.so as DT_NEEDED (and no libatomic.so is shipped on the
 * device). On RV64A, 32-bit aligned lr.w/sc.w are native lock-free atomics, so
 * we export exact GCC libatomic ABI shims (no `weak` argument) from the main
 * executable via -Wl,--export-dynamic.
 */

static inline volatile uint32_t *cs_align4_mut(volatile void *p, unsigned *shift_out) {
    uintptr_t addr = (uintptr_t)p;
    uintptr_t base = addr & ~(uintptr_t)3U;
    *shift_out = (unsigned)((addr - base) * 8U);
    return (volatile uint32_t *)base;
}

static inline const volatile uint32_t *cs_align4_const(const volatile void *p, unsigned *shift_out) {
    uintptr_t addr = (uintptr_t)p;
    uintptr_t base = addr & ~(uintptr_t)3U;
    *shift_out = (unsigned)((addr - base) * 8U);
    return (const volatile uint32_t *)base;
}

/* Symbol aliases avoid conflicting with GCC's internal builtin declarations. */
__attribute__((visibility("default")))
bool cs_libatomic_cas_1(volatile void *ptr, void *expected, uint8_t desired,
                        int success_memorder, int failure_memorder)
    __asm__("__atomic_compare_exchange_1");

__attribute__((visibility("default")))
uint8_t cs_libatomic_load_1(const volatile void *ptr, int memorder)
    __asm__("__atomic_load_1");

__attribute__((visibility("default")))
void cs_libatomic_store_1(volatile void *ptr, uint8_t val, int memorder)
    __asm__("__atomic_store_1");

__attribute__((visibility("default")))
uint8_t cs_libatomic_exchange_1(volatile void *ptr, uint8_t val, int memorder)
    __asm__("__atomic_exchange_1");

__attribute__((visibility("default")))
uint8_t cs_libatomic_fetch_add_1(volatile void *ptr, uint8_t val, int memorder)
    __asm__("__atomic_fetch_add_1");

__attribute__((visibility("default")))
uint8_t cs_libatomic_fetch_sub_1(volatile void *ptr, uint8_t val, int memorder)
    __asm__("__atomic_fetch_sub_1");

__attribute__((visibility("default")))
uint8_t cs_libatomic_fetch_and_1(volatile void *ptr, uint8_t val, int memorder)
    __asm__("__atomic_fetch_and_1");

__attribute__((visibility("default")))
uint8_t cs_libatomic_fetch_or_1(volatile void *ptr, uint8_t val, int memorder)
    __asm__("__atomic_fetch_or_1");

__attribute__((visibility("default")))
uint8_t cs_libatomic_fetch_xor_1(volatile void *ptr, uint8_t val, int memorder)
    __asm__("__atomic_fetch_xor_1");

__attribute__((visibility("default")))
bool cs_libatomic_cas_2(volatile void *ptr, void *expected, uint16_t desired,
                        int success_memorder, int failure_memorder)
    __asm__("__atomic_compare_exchange_2");

__attribute__((visibility("default")))
uint16_t cs_libatomic_load_2(const volatile void *ptr, int memorder)
    __asm__("__atomic_load_2");

__attribute__((visibility("default")))
void cs_libatomic_store_2(volatile void *ptr, uint16_t val, int memorder)
    __asm__("__atomic_store_2");

__attribute__((visibility("default")))
uint16_t cs_libatomic_exchange_2(volatile void *ptr, uint16_t val, int memorder)
    __asm__("__atomic_exchange_2");

bool cs_libatomic_cas_1(volatile void *ptr, void *expected, uint8_t desired,
                        int success_memorder, int failure_memorder) {
    (void)success_memorder;
    (void)failure_memorder;
    unsigned shift = 0;
    volatile uint32_t *wp = cs_align4_mut(ptr, &shift);
    uint32_t mask = 0xFFU << shift;
    uint8_t exp = *(const uint8_t *)expected;
    uint32_t cur = __atomic_load_n(wp, __ATOMIC_SEQ_CST);
    for (;;) {
        uint8_t cur_b = (uint8_t)((cur >> shift) & 0xFFU);
        if (cur_b != exp) {
            *(uint8_t *)expected = cur_b;
            return false;
        }
        uint32_t next = (cur & ~mask) | ((uint32_t)desired << shift);
        if (__atomic_compare_exchange_n(wp, &cur, next, false,
                                        __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
            return true;
        }
    }
}

uint8_t cs_libatomic_load_1(const volatile void *ptr, int memorder) {
    (void)memorder;
    unsigned shift = 0;
    const volatile uint32_t *wp = cs_align4_const(ptr, &shift);
    return (uint8_t)((__atomic_load_n(wp, __ATOMIC_SEQ_CST) >> shift) & 0xFFU);
}

void cs_libatomic_store_1(volatile void *ptr, uint8_t val, int memorder) {
    (void)memorder;
    unsigned shift = 0;
    volatile uint32_t *wp = cs_align4_mut(ptr, &shift);
    uint32_t mask = 0xFFU << shift;
    uint32_t cur = __atomic_load_n(wp, __ATOMIC_SEQ_CST);
    for (;;) {
        uint32_t next = (cur & ~mask) | ((uint32_t)val << shift);
        if (__atomic_compare_exchange_n(wp, &cur, next, false,
                                        __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
            return;
        }
    }
}

uint8_t cs_libatomic_exchange_1(volatile void *ptr, uint8_t val, int memorder) {
    (void)memorder;
    unsigned shift = 0;
    volatile uint32_t *wp = cs_align4_mut(ptr, &shift);
    uint32_t mask = 0xFFU << shift;
    uint32_t cur = __atomic_load_n(wp, __ATOMIC_SEQ_CST);
    for (;;) {
        uint32_t next = (cur & ~mask) | ((uint32_t)val << shift);
        if (__atomic_compare_exchange_n(wp, &cur, next, false,
                                        __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
            return (uint8_t)((cur >> shift) & 0xFFU);
        }
    }
}

static inline uint8_t cs_atomic_rmw_1(volatile void *ptr, uint8_t val, int op) {
    unsigned shift = 0;
    volatile uint32_t *wp = cs_align4_mut(ptr, &shift);
    uint32_t mask = 0xFFU << shift;
    uint32_t cur = __atomic_load_n(wp, __ATOMIC_SEQ_CST);
    for (;;) {
        uint8_t old_b = (uint8_t)((cur >> shift) & 0xFFU);
        uint8_t new_b = old_b;
        switch (op) {
            case 0: new_b = (uint8_t)(old_b + val); break;
            case 1: new_b = (uint8_t)(old_b - val); break;
            case 2: new_b = (uint8_t)(old_b & val); break;
            case 3: new_b = (uint8_t)(old_b | val); break;
            default: new_b = (uint8_t)(old_b ^ val); break;
        }
        uint32_t next = (cur & ~mask) | ((uint32_t)new_b << shift);
        if (__atomic_compare_exchange_n(wp, &cur, next, false,
                                        __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
            return old_b;
        }
    }
}

uint8_t cs_libatomic_fetch_add_1(volatile void *ptr, uint8_t val, int memorder) {
    (void)memorder;
    return cs_atomic_rmw_1(ptr, val, 0);
}

uint8_t cs_libatomic_fetch_sub_1(volatile void *ptr, uint8_t val, int memorder) {
    (void)memorder;
    return cs_atomic_rmw_1(ptr, val, 1);
}

uint8_t cs_libatomic_fetch_and_1(volatile void *ptr, uint8_t val, int memorder) {
    (void)memorder;
    return cs_atomic_rmw_1(ptr, val, 2);
}

uint8_t cs_libatomic_fetch_or_1(volatile void *ptr, uint8_t val, int memorder) {
    (void)memorder;
    return cs_atomic_rmw_1(ptr, val, 3);
}

uint8_t cs_libatomic_fetch_xor_1(volatile void *ptr, uint8_t val, int memorder) {
    (void)memorder;
    return cs_atomic_rmw_1(ptr, val, 4);
}

bool cs_libatomic_cas_2(volatile void *ptr, void *expected, uint16_t desired,
                        int success_memorder, int failure_memorder) {
    (void)success_memorder;
    (void)failure_memorder;
    unsigned shift = 0;
    volatile uint32_t *wp = cs_align4_mut(ptr, &shift);
    uint32_t mask = 0xFFFFU << shift;
    uint16_t exp = *(const uint16_t *)expected;
    uint32_t cur = __atomic_load_n(wp, __ATOMIC_SEQ_CST);
    for (;;) {
        uint16_t cur_h = (uint16_t)((cur >> shift) & 0xFFFFU);
        if (cur_h != exp) {
            *(uint16_t *)expected = cur_h;
            return false;
        }
        uint32_t next = (cur & ~mask) | ((uint32_t)desired << shift);
        if (__atomic_compare_exchange_n(wp, &cur, next, false,
                                        __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
            return true;
        }
    }
}

uint16_t cs_libatomic_load_2(const volatile void *ptr, int memorder) {
    (void)memorder;
    unsigned shift = 0;
    const volatile uint32_t *wp = cs_align4_const(ptr, &shift);
    return (uint16_t)((__atomic_load_n(wp, __ATOMIC_SEQ_CST) >> shift) & 0xFFFFU);
}

void cs_libatomic_store_2(volatile void *ptr, uint16_t val, int memorder) {
    (void)memorder;
    unsigned shift = 0;
    volatile uint32_t *wp = cs_align4_mut(ptr, &shift);
    uint32_t mask = 0xFFFFU << shift;
    uint32_t cur = __atomic_load_n(wp, __ATOMIC_SEQ_CST);
    for (;;) {
        uint32_t next = (cur & ~mask) | ((uint32_t)val << shift);
        if (__atomic_compare_exchange_n(wp, &cur, next, false,
                                        __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
            return;
        }
    }
}

uint16_t cs_libatomic_exchange_2(volatile void *ptr, uint16_t val, int memorder) {
    (void)memorder;
    unsigned shift = 0;
    volatile uint32_t *wp = cs_align4_mut(ptr, &shift);
    uint32_t mask = 0xFFFFU << shift;
    uint32_t cur = __atomic_load_n(wp, __ATOMIC_SEQ_CST);
    for (;;) {
        uint32_t next = (cur & ~mask) | ((uint32_t)val << shift);
        if (__atomic_compare_exchange_n(wp, &cur, next, false,
                                        __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
            return (uint16_t)((cur >> shift) & 0xFFFFU);
        }
    }
}

/*
 * Workaround for a T-Head C906 ld-musl-riscv64xthead.so.1 memcpy bug:
 * the tail loop emits an unaligned 8-byte `sdia` store after a 4-byte-aligned
 * main loop, triggering SIGBUS (cause=6) when libisp.so copies into uncached
 * (pgprot_noncached) tuning_buf memory. Exporting strictly aligned memcpy /
 * memmove / memset from the main executable (-Wl,--export-dynamic) guarantees
 * all vendor .so PLT calls avoid unaligned accesses on MMIO/uncached memory.
 */
#include <stddef.h>

__attribute__((visibility("default")))
void *cs_safe_memcpy(void *dst, const void *src, size_t n) __asm__("memcpy");

__attribute__((visibility("default")))
void *cs_safe_memmove(void *dst, const void *src, size_t n) __asm__("memmove");

__attribute__((visibility("default")))
void *cs_safe_memset(void *dst, int c, size_t n) __asm__("memset");

static inline void cs_copy_aligned_8(unsigned char *d, const unsigned char *s, size_t *rem) {
    size_t n = *rem;
    while (n >= 32) {
        uint64_t v0, v1, v2, v3;
        __asm__ volatile("ld %0, 0(%1)" : "=r"(v0) : "r"(s) : "memory");
        __asm__ volatile("ld %0, 8(%1)" : "=r"(v1) : "r"(s) : "memory");
        __asm__ volatile("ld %0, 16(%1)" : "=r"(v2) : "r"(s) : "memory");
        __asm__ volatile("ld %0, 24(%1)" : "=r"(v3) : "r"(s) : "memory");
        __asm__ volatile("sd %0, 0(%1)" :: "r"(v0), "r"(d) : "memory");
        __asm__ volatile("sd %0, 8(%1)" :: "r"(v1), "r"(d) : "memory");
        __asm__ volatile("sd %0, 16(%1)" :: "r"(v2), "r"(d) : "memory");
        __asm__ volatile("sd %0, 24(%1)" :: "r"(v3), "r"(d) : "memory");
        s += 32;
        d += 32;
        n -= 32;
    }
    while (n >= 8) {
        uint64_t v;
        __asm__ volatile("ld %0, 0(%1)" : "=r"(v) : "r"(s) : "memory");
        __asm__ volatile("sd %0, 0(%1)" :: "r"(v), "r"(d) : "memory");
        s += 8;
        d += 8;
        n -= 8;
    }
    *rem = n;
}

static inline void cs_copy_aligned_4(unsigned char *d, const unsigned char *s, size_t *rem) {
    size_t n = *rem;
    while (n >= 16) {
        uint32_t v0, v1, v2, v3;
        __asm__ volatile("lw %0, 0(%1)" : "=r"(v0) : "r"(s) : "memory");
        __asm__ volatile("lw %0, 4(%1)" : "=r"(v1) : "r"(s) : "memory");
        __asm__ volatile("lw %0, 8(%1)" : "=r"(v2) : "r"(s) : "memory");
        __asm__ volatile("lw %0, 12(%1)" : "=r"(v3) : "r"(s) : "memory");
        __asm__ volatile("sw %0, 0(%1)" :: "r"(v0), "r"(d) : "memory");
        __asm__ volatile("sw %0, 4(%1)" :: "r"(v1), "r"(d) : "memory");
        __asm__ volatile("sw %0, 8(%1)" :: "r"(v2), "r"(d) : "memory");
        __asm__ volatile("sw %0, 12(%1)" :: "r"(v3), "r"(d) : "memory");
        s += 16;
        d += 16;
        n -= 16;
    }
    while (n >= 4) {
        uint32_t v;
        __asm__ volatile("lw %0, 0(%1)" : "=r"(v) : "r"(s) : "memory");
        __asm__ volatile("sw %0, 0(%1)" :: "r"(v), "r"(d) : "memory");
        s += 4;
        d += 4;
        n -= 4;
    }
    *rem = n;
}

void *cs_safe_memcpy(void *dst, const void *src, size_t n) {
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    if (n == 0 || d == s) return dst;

    uintptr_t ud = (uintptr_t)d;
    uintptr_t us = (uintptr_t)s;

    if (((ud ^ us) & 7U) == 0 && n >= 8) {
        while (n > 0 && (((uintptr_t)d) & 7U) != 0) {
            *(volatile unsigned char *)d = *(const volatile unsigned char *)s;
            d++; s++; n--;
        }
        size_t before = n;
        cs_copy_aligned_8(d, s, &n);
        size_t done = before - n;
        d += done; s += done;
    }
    if ((((uintptr_t)d | (uintptr_t)s) & 3U) == 0 && n >= 4) {
        size_t before = n;
        cs_copy_aligned_4(d, s, &n);
        size_t done = before - n;
        d += done; s += done;
    } else if ((((uintptr_t)d ^ (uintptr_t)s) & 3U) == 0 && n >= 8) {
        while (n > 0 && (((uintptr_t)d) & 3U) != 0) {
            *(volatile unsigned char *)d = *(const volatile unsigned char *)s;
            d++; s++; n--;
        }
        size_t before = n;
        cs_copy_aligned_4(d, s, &n);
        size_t done = before - n;
        d += done; s += done;
    }
    if ((((uintptr_t)d | (uintptr_t)s) & 1U) == 0) {
        while (n >= 2) {
            uint16_t v;
            __asm__ volatile("lhu %0, 0(%1)" : "=r"(v) : "r"(s) : "memory");
            __asm__ volatile("sh %0, 0(%1)" :: "r"(v), "r"(d) : "memory");
            s += 2; d += 2; n -= 2;
        }
    }
    while (n > 0) {
        *(volatile unsigned char *)d = *(const volatile unsigned char *)s;
        d++; s++; n--;
    }
    return dst;
}

void *cs_safe_memmove(void *dst, const void *src, size_t n) {
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    if (n == 0 || d == s) return dst;
    if (d < s || (uintptr_t)(d - s) >= n) {
        return cs_safe_memcpy(dst, src, n);
    }
    d += n;
    s += n;
    if ((((uintptr_t)d | (uintptr_t)s) & 7U) == 0) {
        while (n >= 8) {
            d -= 8; s -= 8; n -= 8;
            uint64_t v;
            __asm__ volatile("ld %0, 0(%1)" : "=r"(v) : "r"(s) : "memory");
            __asm__ volatile("sd %0, 0(%1)" :: "r"(v), "r"(d) : "memory");
        }
    } else if ((((uintptr_t)d | (uintptr_t)s) & 3U) == 0) {
        while (n >= 4) {
            d -= 4; s -= 4; n -= 4;
            uint32_t v;
            __asm__ volatile("lw %0, 0(%1)" : "=r"(v) : "r"(s) : "memory");
            __asm__ volatile("sw %0, 0(%1)" :: "r"(v), "r"(d) : "memory");
        }
    }
    while (n > 0) {
        d--; s--; n--;
        *(volatile unsigned char *)d = *(const volatile unsigned char *)s;
    }
    return dst;
}

void *cs_safe_memset(void *dst, int c, size_t n) {
    unsigned char *d = (unsigned char *)dst;
    if (n == 0) return dst;
    unsigned char b = (unsigned char)c;

    while (n > 0 && (((uintptr_t)d) & 7U) != 0) {
        *(volatile unsigned char *)d = b;
        d++; n--;
    }
    if (n >= 8) {
        uint64_t w = (uint64_t)b * 0x0101010101010101ULL;
        while (n >= 32) {
            __asm__ volatile("sd %0, 0(%1)" :: "r"(w), "r"(d) : "memory");
            __asm__ volatile("sd %0, 8(%1)" :: "r"(w), "r"(d) : "memory");
            __asm__ volatile("sd %0, 16(%1)" :: "r"(w), "r"(d) : "memory");
            __asm__ volatile("sd %0, 24(%1)" :: "r"(w), "r"(d) : "memory");
            d += 32; n -= 32;
        }
        while (n >= 8) {
            __asm__ volatile("sd %0, 0(%1)" :: "r"(w), "r"(d) : "memory");
            d += 8; n -= 8;
        }
    }
    while (n > 0) {
        *(volatile unsigned char *)d = b;
        d++; n--;
    }
    return dst;
}

#endif /* __riscv && CHICKSIGHT_SG2002_TDL */
