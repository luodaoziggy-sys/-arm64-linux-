#include <stdio.h>
#include <stdint.h>
#include <inttypes.h>

#include "sensor.h"
#include "sensor_asm.h"

static void print_binary(uint32_t value)
{
    for (int i = 7; i >= 0; i--)
    {
        printf("%u",
               (unsigned)((value >> i) & 1U));
    }
}


int main(void)
{
    int32_t samples[] = {
        253, 261, 248, 385,
        270, 264, 412, 257
    };

    size_t count =
        sizeof(samples) / sizeof(samples[0]);

    int32_t threshold = 350;

    SensorResult result = {0};

    int ret = sensor_process(
        samples,
        count,
        threshold,
        &result
    );

    if (ret != 0)
    {
        printf("Sensor process failed\n");

        return 1;
    }

    printf("===== SENSOR REPORT =====\n");

    printf("Samples       : %" PRIu32 "\n",
           result.count);

    printf("Sum           : %" PRId64 "\n",
           result.sum);

    printf("Average (x10) : %" PRId32 "\n",
           result.average);

    printf("Min (x10)     : %" PRId32 "\n",
           result.min);

    printf("Max (x10)     : %" PRId32 "\n",
           result.max);

    printf("Range (x10)   : %" PRId64 "\n",
           asm_range(samples, count));

    printf("Threshold     : %" PRId32 "\n",
           threshold);

    printf("Abnormal count: %" PRIu32 "\n",
           result.abnormal_count);

    printf("Bitmap        : 0x%08" PRIX32 " (",
           result.abnormal_bitmap);

    print_binary(result.abnormal_bitmap);

    printf(")\n");

    printf("Status        : 0x%08" PRIX32 " (",
           result.status);

    print_binary(result.status);

    printf(")\n");

    printf("Abnormal indices: ");

    for (size_t i = 0; i < count; i++)
    {
        if (result.abnormal_bitmap &
            (UINT32_C(1) << i))
        {
            printf("%zu ", i);
        }
    }

    printf("\n");

    printf("sizeof(SensorResult) = %zu\n",
           sizeof(SensorResult));

    return 0;
}