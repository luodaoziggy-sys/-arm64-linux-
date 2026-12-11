#include <stddef.h>
#include "debug.h"
#include "uart.h"
#include "kprintf.h"
#include "log.h"

volatile uint32_t processed_count;
volatile uint32_t alarm_count;
volatile uint32_t boot_result;
volatile uint32_t fault_mode;
struct Sensor sensors[SENSOR_COUNT] = {
    {0,253,350,0}, {1,261,350,0}, {2,248,350,0}, {3,385,350,0},
    {4,270,350,0}, {5,264,350,0}, {6,412,350,0}, {7,257,350,0}
};
_Static_assert(sizeof(struct Sensor) == 16, "Unexpected Sensor layout");

__attribute__((noinline))
int sensor_check(int32_t value, uint32_t threshold)
{
    if (value < 0) return 0;
    return (uint32_t)value > threshold;
}

__attribute__((noinline))
void sensor_update(struct Sensor *sensor)
{
    sensor->status = STATUS_READY | STATUS_VALID;
    int alarm = sensor_check(sensor->value, sensor->threshold);
    if (alarm) {
        sensor->status |= STATUS_ALARM;
        alarm_count++;
    }
    processed_count++;
}

__attribute__((noinline))
void sensor_report(const struct Sensor *sensor)
{
    kprintf("Sensor %u: value=%d threshold=%u status=0x%02X\n",
            (unsigned int)sensor->id, (int)sensor->value,
            (unsigned int)sensor->threshold, (unsigned int)sensor->status);
}

__attribute__((noinline))
void sensor_process_all(void)
{
    for (size_t i = 0; i < SENSOR_COUNT; i++) {
        sensor_update(&sensors[i]);
        sensor_report(&sensors[i]);
    }
}

__attribute__((noinline))
void debug_checkpoint(void)
{
    __asm__ volatile("nop" ::: "memory");
}

uint32_t kernel_main(void)
{
    exception_init();
    uart_init();
    LOG_INFO("ARM64 Debug Lab started");
    LOG_INFO("Sensor count = %u", (unsigned int)SENSOR_COUNT);
    sensor_process_all();
    kprintf("\nProcessed: %u\n", (unsigned int)processed_count);
    kprintf("Alarms: %u\n", (unsigned int)alarm_count);
    uint32_t errors = 0;
    if (processed_count != SENSOR_COUNT) errors |= 1U << 0;
    if (alarm_count != 2) errors |= 1U << 1;
    if (sensors[3].status != 0x07 || sensors[6].status != 0x07)
        errors |= 1U << 2;
    boot_result = errors;
    kprintf("Boot result: 0x%08X\n", (unsigned int)boot_result);
    debug_checkpoint();
    if (fault_mode == 1) trigger_sync_exception();
    if (errors != 0) LOG_ERROR("Self-test failed");
    else LOG_INFO("Self-test passed");
    uart_flush();
    return errors;
}
