#include "uart.h"
#include "gateway.h"
#include "timer.h"
#include <stdint.h>
#include <stddef.h>
#include <limits.h>
#include "command.h"
#include "sensor.h"
#include "kprintf.h"
#include "log.h"
typedef void (*command_fn)(int argc, char *argv[]);
struct Command {
    const char *name, *usage, *description;
    int expected_argc;
    command_fn handler;
};
static void cmd_help(int argc, char *argv[]);
static void cmd_version(int argc, char *argv[]);
static void cmd_status(int argc, char *argv[]);
static void cmd_sensor(int argc, char *argv[]);
static void cmd_stats(int argc, char *argv[]);
static void cmd_threshold(int argc, char *argv[]);
static void cmd_sample(int argc, char *argv[]);
static void cmd_scan(int argc, char *argv[]);
static void cmd_reset(int argc, char *argv[]);
static void cmd_ticks(int argc, char *argv[]);
static void cmd_uart(int argc, char *argv[]);
static void cmd_tasks(int argc, char *argv[]);
static const struct Command commands[] = {
    {"uart", "uart", "Show UART RX statistics", 1, cmd_uart},
    {"tasks", "tasks", "Show background task statistics", 1, cmd_tasks},
    {"ticks", "ticks", "Show timer information", 1, cmd_ticks},
    {"help", "help", "Show commands", 1, cmd_help},
    {"version", "version", "Show version", 1, cmd_version},
    {"status", "status", "Show system status", 1, cmd_status},
    {"sensor", "sensor", "Show sensor data", 1, cmd_sensor},
    {"stats", "stats", "Show statistics", 1, cmd_stats},
    {"threshold", "threshold <n>", "Set alarm threshold", 2, cmd_threshold},
    {"sample", "sample <id> <value>", "Update sensor value", 3, cmd_sample},
    {"scan", "scan", "Scan sensors", 1, cmd_scan},
    {"reset", "reset", "Reset sensor data", 1, cmd_reset}
};
#define COMMAND_COUNT (sizeof(commands) / sizeof(commands[0]))
static int str_equal(const char *a, const char *b)
{
    while (*a != '\0' && *a == *b) { a++; b++; }
    return *a == *b;
}
static int parse_magnitude(const char *str, uint32_t limit, uint32_t *result)
{
    uint32_t value = 0;
    if (*str == '\0') return -1;
    while (*str != '\0') {
        if (*str < '0' || *str > '9') return -1;
        uint32_t digit = (uint32_t)(*str - '0');
        if (digit > limit || value > (limit - digit) / 10U) return -1;
        value = value * 10U + digit;
        str++;
    }
    *result = value;
    return 0;
}
static int parse_i32(const char *str, int32_t *result)
{
    int negative = 0;
    if (*str == '-' || *str == '+') { negative = (*str == '-'); str++; }
    uint32_t limit = negative ? (uint32_t)INT32_MAX + 1U : (uint32_t)INT32_MAX;
    uint32_t magnitude;
    if (parse_magnitude(str, limit, &magnitude) != 0) return -1;
    if (negative) {
        if (magnitude == (uint32_t)INT32_MAX + 1U) *result = INT32_MIN;
        else *result = -(int32_t)magnitude;
    } else *result = (int32_t)magnitude;
    return 0;
}
static void cmd_help(int argc, char *argv[])
{
    (void)argc; (void)argv;
    kprintf("\nAvailable commands:\n");
    for (size_t i = 0; i < COMMAND_COUNT; i++)
        kprintf("  %s\n      %s\n", commands[i].usage, commands[i].description);
    kprintf("\n");
}
static void cmd_version(int argc, char *argv[])
{
    (void)argc; (void)argv;
    kprintf("Edge Gateway Bare-Metal V0.2\n");
    kprintf("Architecture: AArch64\n");
    kprintf("Platform: QEMU virt / Cortex-A57\n");
}
static void cmd_status(int argc, char *argv[])
{
    (void)argc; (void)argv;
    const struct SensorStats *s = sensor_get_stats();
    kprintf("System    : READY\nMode      : Bare Metal\nUART      : PL011\n");
    kprintf("Threshold : %u\n", (unsigned int)sensor_get_threshold());
    kprintf("Sensors   : %u\n", (unsigned int)s->count);
    kprintf("Alarms    : %u\n", (unsigned int)s->alarm_count);
}
static void cmd_sensor(int argc, char *argv[])
{
    (void)argc; (void)argv;
    kprintf("ID   Value         Status\n");
    for (uint32_t i = 0; i < SENSOR_COUNT; i++) {
        const struct Sensor *s = sensor_get(i);
        kprintf("%2u   %11d   0x%02X %s\n", (unsigned int)s->id,
                (int)s->value, (unsigned int)s->status,
                (s->status & SENSOR_ALARM) ? "ALARM" : "NORMAL");
    }
}
static void cmd_stats(int argc, char *argv[])
{
    (void)argc; (void)argv;
    const struct SensorStats *s = sensor_get_stats();
    int64_t range = (int64_t)s->max - (int64_t)s->min;
    kprintf("Count   : %u\n", (unsigned int)s->count);
    kprintf("Sum     : %lld\n", (long long)s->sum);
    kprintf("Average : %d\n", (int)s->average);
    kprintf("Min     : %d\n", (int)s->min);
    kprintf("Max     : %d\n", (int)s->max);
    kprintf("Range   : %lld\n", (long long)range);
    kprintf("Alarms  : %u\n", (unsigned int)s->alarm_count);
    kprintf("Bitmap  : %08b (0x%02X)\n", (unsigned int)s->alarm_bitmap,
            (unsigned int)s->alarm_bitmap);
}
static void cmd_threshold(int argc, char *argv[])
{
    (void)argc;
    uint32_t value;
    if (parse_magnitude(argv[1], (uint32_t)INT32_MAX, &value) != 0) {
        kprintf("Error: invalid threshold\n"); return;
    }
    if (sensor_set_threshold(value) != 0) {
        kprintf("Error: threshold rejected\n"); return;
    }
    LOG_INFO("Threshold updated: %u", (unsigned int)value);
    LOG_INFO("Alarms: %u", (unsigned int)sensor_get_stats()->alarm_count);
}
static void cmd_sample(int argc, char *argv[])
{
    (void)argc;
    uint32_t id;
    int32_t value;
    if (parse_magnitude(argv[1], SENSOR_COUNT - 1U, &id) != 0) {
        kprintf("Error: invalid sensor ID\n"); return;
    }
    if (parse_i32(argv[2], &value) != 0) {
        kprintf("Error: invalid sample value\n"); return;
    }
    if (sensor_set_value(id, value) != 0) {
        kprintf("Error: sample rejected\n"); return;
    }
    LOG_INFO("Sensor %u updated: %d", (unsigned int)id, (int)value);
    if (sensor_get(id)->status & SENSOR_ALARM)
        LOG_WARN("Sensor %u exceeds threshold", (unsigned int)id);
}
static void cmd_scan(int argc, char *argv[])
{
    (void)argc; (void)argv;
    sensor_scan();
    LOG_INFO("Sensor scan completed");
    LOG_INFO("Alarms: %u", (unsigned int)sensor_get_stats()->alarm_count);
}
static void cmd_reset(int argc, char *argv[])
{
    (void)argc; (void)argv;
    sensor_init();
    LOG_INFO("Sensor data reset");
    LOG_INFO("Threshold: %u", (unsigned int)sensor_get_threshold());
}
void command_execute(int argc, char *argv[])
{
    if (argc <= 0 || argv == NULL) return;
    for (size_t i = 0; i < COMMAND_COUNT; i++) {
        const struct Command *cmd = &commands[i];
        if (!str_equal(argv[0], cmd->name)) continue;
        if (argc != cmd->expected_argc) {
            kprintf("Usage: %s\n", cmd->usage); return;
        }
        cmd->handler(argc, argv);
        return;
    }
    kprintf("Unknown command: %s\n", argv[0]);
    kprintf("Type 'help' for commands.\n");
}

static void cmd_ticks(int argc, char *argv[])
{
    (void)argc; (void)argv;
    uint64_t ticks = timer_get_ticks();
    uint32_t hz = timer_get_hz();
    uint64_t counter = timer_get_counter();
    kprintf("Timer frequency : %llu Hz\n", (unsigned long long)timer_get_frequency());
    kprintf("Interrupt rate  : %u Hz\n", (unsigned int)hz);
    kprintf("Ticks           : %llu\n", (unsigned long long)ticks);
    kprintf("Virtual counter : %llu\n", (unsigned long long)counter);
    if (hz != 0) kprintf("Nominal seconds : %llu\n", (unsigned long long)(ticks / hz));
}

static void cmd_uart(int argc, char *argv[])
{
    (void)argc; (void)argv;
    struct UartRxStats s;
    uart_get_rx_stats(&s);
    kprintf("RX IRQ count : %llu\n", (unsigned long long)s.irq_count);
    kprintf("RX received  : %llu\n", (unsigned long long)s.received);
    kprintf("RX dropped   : %llu\n", (unsigned long long)s.dropped);
    kprintf("RX errors    : %llu\n", (unsigned long long)s.errors);
    kprintf("RX buffered  : %u\n", (unsigned int)s.buffered);
}
static void cmd_tasks(int argc, char *argv[])
{
    (void)argc; (void)argv;
    struct GatewayStats s;
    gateway_get_stats(&s);
    kprintf("Sensor scans      : %llu\n", (unsigned long long)s.scan_count);
    kprintf("Missed periods    : %llu\n", (unsigned long long)s.missed_periods);
    kprintf("Last scan tick    : %llu\n", (unsigned long long)s.last_scan_tick);
    kprintf("Last alarm bitmap : 0x%02X\n", (unsigned int)s.alarm_bitmap);
    kprintf("Alarm transitions : %llu\n", (unsigned long long)s.alarm_transitions);
}
