#include <stdint.h>
#include "gateway.h"
#include "timer.h"
#include "sensor.h"
#include "shell.h"
#define SENSOR_PERIOD_SECONDS 1U
static struct GatewayStats task_stats;
static uint64_t task_period, last_tick;
void gateway_init(void)
{
    task_period = (uint64_t)timer_get_hz() * SENSOR_PERIOD_SECONDS;
    last_tick = timer_get_ticks();
    task_stats.scan_count = 0;
    task_stats.missed_periods = 0;
    task_stats.last_scan_tick = last_tick;
    task_stats.alarm_bitmap = sensor_get_stats()->alarm_bitmap;
    task_stats.alarm_transitions = 0;
}
int gateway_task_poll(void)
{
    if (task_period == 0) return 0;
    uint64_t now = timer_get_ticks();
    uint64_t elapsed = now - last_tick;
    if (elapsed < task_period) return 0;
    uint64_t periods = elapsed / task_period;
    last_tick += periods * task_period;
    task_stats.missed_periods += periods - 1U;
    sensor_scan();
    task_stats.scan_count++;
    task_stats.last_scan_tick = now;
    uint32_t bitmap = sensor_get_stats()->alarm_bitmap;
    if (bitmap != task_stats.alarm_bitmap) {
        task_stats.alarm_transitions++;
        task_stats.alarm_bitmap = bitmap;
    }
    return 1;
}
void gateway_get_stats(struct GatewayStats *out) { *out = task_stats; }
void gateway_run(void)
{
    shell_init();
    for (;;) {
        shell_poll();
        gateway_task_poll();
    }
}
