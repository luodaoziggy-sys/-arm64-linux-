#ifndef INLINE_ASM_H
#define INLINE_ASM_H

#include <stdint.h>

static inline int inline_add(int a, int b)
{
    int result;

    __asm__(
        "add %w0, %w1, %w2"
        : "=r"(result)
        : "r"(a), "r"(b)
    );

    return result;
}


static inline uint32_t inline_set_mode(
    uint32_t reg,
    uint32_t mode)
{
    __asm__(
        "bfi %w0, %w1, #4, #2"
        : "+r"(reg)
        : "r"(mode)
    );

    return reg;
}


static inline uint32_t inline_extract_mode(
    uint32_t reg)
{
    uint32_t result;

    __asm__(
        "ubfx %w0, %w1, #4, #2"
        : "=r"(result)
        : "r"(reg)
    );

    return result;
}


static inline uint32_t compare_flags(
    uint32_t a,
    uint32_t b)
{
    uint64_t flags;

    __asm__(
        "cmp %w1, %w2\n\t"
        "mrs %x0, nzcv"
        : "=r"(flags)
        : "r"(a), "r"(b)
        : "cc"
    );

    return (uint32_t)((flags >> 28) & 0x0FU);
}


static inline uint64_t write_read_nzcv(
    uint64_t value)
{
    uint64_t result;
    uint64_t old;

    __asm__ volatile(
        "mrs %x1, nzcv\n\t"
        "msr nzcv, %x2\n\t"
        "mrs %x0, nzcv\n\t"
        "msr nzcv, %x1"
        : "=&r"(result), "=&r"(old)
        : "r"(value)
        : "cc"
    );

    return result;
}


static inline void cpu_nop(void)
{
    __asm__ volatile("nop");
}


static inline void memory_barrier(void)
{
    __asm__ volatile(
        "dmb ish"
        :
        :
        : "memory"
    );
}

#endif