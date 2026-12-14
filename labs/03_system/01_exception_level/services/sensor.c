#include <stddef.h>
#include <stdint.h>
#include "../include/sensor.h"
_Static_assert(SENSOR_COUNT > 0 && SENSOR_COUNT <= 32, "Invalid sensor count");
_Static_assert(sizeof(struct Sensor) == 12, "Unexpected Sensor layout");
static const int32_t default_samples[SENSOR_COUNT] = {
    253, 261, 248, 385, 270, 264, 412, 257
};
static struct Sensor sensors[SENSOR_COUNT];
static struct SensorStats stats;
static uint32_t threshold = SENSOR_DEFAULT_THRESHOLD;
void sensor_init(void)
{
    threshold = SENSOR_DEFAULT_THRESHOLD;
    for (uint32_t i = 0; i < SENSOR_COUNT; i++) {
        sensors[i].id = i;
        sensors[i].value = default_samples[i];
        sensors[i].status = SENSOR_READY | SENSOR_VALID;
    }
    sensor_scan();
}
void sensor_scan(void)
{
    stats.count = SENSOR_COUNT;
    stats.sum = 0;
    stats.alarm_count = 0;
    stats.alarm_bitmap = 0;
    stats.min = stats.max = sensors[0].value;
    for (uint32_t i = 0; i < SENSOR_COUNT; i++) {
        struct Sensor *sensor = &sensors[i];
        int32_t value = sensor->value;
        stats.sum += value;
        if (value < stats.min) stats.min = value;
        if (value > stats.max) stats.max = value;
        sensor->status &= ~SENSOR_ALARM;
        if (value >= 0 && (uint32_t)value > threshold) {
            sensor->status |= SENSOR_ALARM;
            stats.alarm_count++;
            stats.alarm_bitmap |= 1U << i;
        }
    }
    stats.average = (int32_t)(stats.sum / (int64_t)stats.count);
}
int sensor_set_value(uint32_t id, int32_t value)
{
    if (id >= SENSOR_COUNT) return -1;
    sensors[id].value = value;
    sensor_scan();
    return 0;
}
int sensor_set_threshold(uint32_t value)
{
    if (value > INT32_MAX) return -1;
    threshold = value;
    sensor_scan();
    return 0;
}
uint32_t sensor_get_threshold(void) { return threshold; }
const struct Sensor *sensor_get(uint32_t id)
{
    return id < SENSOR_COUNT ? &sensors[id] : NULL;
}
const struct SensorStats *sensor_get_stats(void) { return &stats; }
