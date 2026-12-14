#ifndef GATEWAY_H
#define GATEWAY_H
#include <stdint.h>
struct GatewayStats {
    uint64_t scan_count, missed_periods, last_scan_tick;
    uint32_t alarm_bitmap;
    uint64_t alarm_transitions;
};
void gateway_init(void);
int gateway_task_poll(void);
void gateway_get_stats(struct GatewayStats *out);
void gateway_run(void) __attribute__((noreturn));
#endif
