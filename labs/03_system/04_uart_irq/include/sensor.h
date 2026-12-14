#ifndef SENSOR_H
#define SENSOR_H
#include <stdint.h>
#define SENSOR_COUNT 8U
#define SENSOR_DEFAULT_THRESHOLD 350U
#define SENSOR_READY (1U << 0)
#define SENSOR_ALARM (1U << 1)
#define SENSOR_VALID (1U << 2)
struct Sensor {
    uint32_t id;
    int32_t value;
    uint32_t status;
};
struct SensorStats {
    uint32_t count;
    int64_t sum;
    int32_t average, min, max;
    uint32_t alarm_count, alarm_bitmap;
};
void sensor_init(void);
void sensor_scan(void);
int sensor_set_value(uint32_t id, int32_t value);
int sensor_set_threshold(uint32_t threshold);
uint32_t sensor_get_threshold(void);
const struct Sensor *sensor_get(uint32_t id);
const struct SensorStats *sensor_get_stats(void);
#endif
