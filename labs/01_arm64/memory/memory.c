#include "memory.h"

int get_element(const int *arr, int index)
{
    return arr[index];
}

int sum_array(const int *arr, int len)
{
    int sum = 0;

    for (int i = 0; i < len; i++)
    {
        sum += arr[i];
    }

    return sum;
}

int sum_pointer(const int *p, int len)
{
    int sum = 0;

    for (int i = 0; i < len; i++)
    {
        sum += *p;
        p++;
    }

    return sum;
}

int read_signed(const int8_t *p)
{
    return *p;
}

int read_unsigned(const uint8_t *p)
{
    return *p;
}

uint32_t get_sensor_value(
    const struct SensorData *sensor)
{
    return sensor->value;
}

void copy_bytes(uint8_t *dst,
                const uint8_t *src,
                size_t len)
{
    while (len != 0)
    {
        *dst++ = *src++;
        len--;
    }
}