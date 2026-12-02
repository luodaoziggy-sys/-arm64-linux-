#ifndef SENSOR_ASM_H
#define SENSOR_ASM_H

#include <stdint.h>
#include <stddef.h>

int64_t asm_sum(const int32_t *samples,
                size_t count);

int32_t asm_min(const int32_t *samples,
                size_t count);

int32_t asm_max(const int32_t *samples,
                size_t count);

uint32_t asm_abnormal_bitmap(
    const int32_t *samples,
    size_t count,
    int32_t threshold);

int64_t asm_range(const int32_t *samples,
                  size_t count);


#endif