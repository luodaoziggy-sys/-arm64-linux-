#include <stdio.h>
#include "memory.h"

int main(void)
{
    int arr[5] = {10, 20, 30, 40, 50};

    printf("arr[2] = %d\n",
           get_element(arr, 2));

    printf("sum_array = %d\n",
           sum_array(arr, 5));

    printf("sum_pointer = %d\n",
           sum_pointer(arr, 5));

    int8_t signed_value = -1;
    uint8_t unsigned_value = 0xff;

    printf("signed = %d\n",
           read_signed(&signed_value));

    printf("unsigned = %d\n",
           read_unsigned(&unsigned_value));

    struct SensorData sensor = {
        .id = 1,
        .value = 300,
        .status = 2
    };

    printf("sizeof(SensorData) = %zu\n",
           sizeof(struct SensorData));

    printf("offset id = %zu\n",
           offsetof(struct SensorData, id));

    printf("offset value = %zu\n",
           offsetof(struct SensorData, value));

    printf("offset status = %zu\n",
           offsetof(struct SensorData, status));

    printf("sensor value = %u\n",
           get_sensor_value(&sensor));

    uint32_t endian_value = 0x12345678;

    unsigned char *bytes =
        (unsigned char *)&endian_value;

    printf("Memory bytes: ");

    for (size_t i = 0; i < sizeof(endian_value); i++)
    {
        printf("%02x ", (unsigned int)bytes[i]);
    }

    printf("\n");

    uint8_t src[4] = {
        0x11, 0x22, 0x33, 0x44
    };

    uint8_t dst[4] = {0};

    copy_bytes(dst, src, sizeof(src));

    printf("Copied bytes: ");

    for (int i = 0; i < 4; i++)
    {
        printf("%02x ", (unsigned int)dst[i]);
    }

    printf("\n");

    return 0;
}