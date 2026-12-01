#ifndef BITOPS_H
#define BITOPS_H

#include <stdint.h>

#define BIT(n) (UINT32_C(1)<<(n))

#define CTRL_EN         BIT(0)
#define CTRL_IRQ_EN     BIT(1)
#define CTRL_RX_EN      BIT(2)
#define CTRL_TX_EN      BIT(3)

#define CTRL_MODE_SHIFT 4U
#define CTRL_MODE_MASK  (0x03U << CTRL_MODE_SHIFT)

void set_bits(volatile uint32_t *reg,
              uint32_t mask);

void clear_bits(volatile uint32_t *reg,
                uint32_t mask);

void toggle_bits(volatile uint32_t *reg,
                 uint32_t mask);

int test_bits(volatile const uint32_t *reg,
              uint32_t mask);

uint32_t extract_mode(uint32_t reg);

uint32_t insert_mode(uint32_t reg,
                     uint32_t mode);

void set_mode(volatile uint32_t *reg,
              uint32_t mode);

#endif