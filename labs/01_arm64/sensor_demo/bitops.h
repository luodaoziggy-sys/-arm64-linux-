#ifndef BITOPS_H
#define BITOPS_H

#include <stdint.h>

static inline uint32_t bit_set(
    uint32_t value,
    uint32_t mask)
{
    __asm__(
        "orr %w0, %w0, %w1"
        : "+r"(value)
        : "r"(mask)
    );

    return value;
}

static inline uint32_t bit_clear(
    uint32_t value,
    uint32_t mask)
{
    __asm__(
        "bic %w0, %w0, %w1"
        : "+r"(value)
        : "r"(mask)
    );

    return value;
}

static inline void reg_set_bits(
    volatile uint32_t *reg,
    uint32_t mask)
{
    uint32_t value = *reg;

    value = bit_set(value, mask);

    *reg = value;
}

static inline void reg_clear_bits(
    volatile uint32_t *reg,
    uint32_t mask)
{
    uint32_t value = *reg;

    value = bit_clear(value, mask);

    *reg = value;
}

#endif