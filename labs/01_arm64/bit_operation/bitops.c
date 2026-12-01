#include "bitops.h"

void set_bits(volatile uint32_t *reg, uint32_t mask){
    *reg |= mask;
}

void clear_bits(volatile uint32_t *reg, uint32_t mask){
    *reg &= ~mask;
}

void toggle_bits(volatile uint32_t *reg, uint32_t mask){
    *reg ^= mask;
}

int test_bits(volatile const uint32_t *reg,
              uint32_t mask)
{
    return (*reg & mask) != 0;
}

uint32_t extract_mode(uint32_t reg)
{
    return (reg >> CTRL_MODE_SHIFT) & 0x03U;
}

uint32_t insert_mode(uint32_t reg,
                     uint32_t mode)
{
    return (reg & ~CTRL_MODE_MASK)
         | ((mode << CTRL_MODE_SHIFT)
            & CTRL_MODE_MASK);
}

void set_mode(volatile uint32_t *reg,
              uint32_t mode)
{
    uint32_t value = *reg;

    value = insert_mode(value, mode);

    *reg = value;
}