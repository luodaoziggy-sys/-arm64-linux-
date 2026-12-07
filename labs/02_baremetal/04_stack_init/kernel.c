#include <stdint.h>

__attribute__((noinline))
uint32_t kernel_test(uint32_t a, uint32_t b)
{
    volatile uint32_t value_a = a;

    volatile uint32_t value_b = b;

    return value_a * value_b;
}