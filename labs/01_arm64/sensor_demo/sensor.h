#ifndef SENSOR_H
#define SENSOR_H

#include <stdint.h>
#include <stddef.h>

#define SENSOR_READY       (1U << 0)
#define SENSOR_RUNNING     (1U << 1)
#define SENSOR_DATA_VALID  (1U << 2)
#define SENSOR_ALARM       (1U << 3)
#define SENSOR_ERROR       (1U << 4)

#define SENSOR_MAX_SAMPLES 32U

typedef struct
{
    int64_t  sum;

    int32_t  average;
    int32_t  min;
    int32_t  max;

    uint32_t count;
    uint32_t abnormal_count;
    uint32_t abnormal_bitmap;
    uint32_t status;

} SensorResult;

extern volatile uint32_t sensor_status;

int sensor_process(const int32_t *samples,
                   size_t count,
                   int32_t threshold,
                   SensorResult *result);

#endif