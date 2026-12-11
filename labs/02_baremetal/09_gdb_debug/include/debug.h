#ifndef DEBUG_H
#define DEBUG_H
#include <stdint.h>
#define SENSOR_COUNT 8
#define STATUS_READY (1U << 0)
#define STATUS_ALARM (1U << 1)
#define STATUS_VALID (1U << 2)
struct Sensor {
    uint32_t id;
    int32_t value;
    uint32_t threshold;
    uint32_t status;
};
extern volatile uint32_t processed_count, alarm_count, boot_result, fault_mode;
extern struct Sensor sensors[SENSOR_COUNT];
void exception_init(void);
void trigger_sync_exception(void);
#endif
