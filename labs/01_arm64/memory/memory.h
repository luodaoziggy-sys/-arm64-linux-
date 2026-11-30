#ifndef MEMORY_H
#define MEMORY_H

#include <stdint.h>
#include <stddef.h>

struct SensorData
{
    uint8_t  id;
    uint32_t value;
    uint16_t status;
};

int get_element(const int *arr, int index);

int sum_array(const int *arr, int len);

int sum_pointer(const int *p, int len);

int read_signed(const int8_t *p);

int read_unsigned(const uint8_t *p);

uint32_t get_sensor_value(
    const struct SensorData *sensor);

void copy_bytes(uint8_t *dst,
                const uint8_t *src,
                size_t len);

#endif