#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include "shell.h"
#include "gateway.h"
#include "sensor.h"
#include "uart.h"
#include "timer.h"
static int input[512];
static unsigned rd, wr, commands;
static char last[128];
static uint64_t ticks;
int uart_try_getc(void) { return rd == wr ? UART_RX_EMPTY : input[rd++]; }
void uart_putc(char c) { (void)c; }
void uart_puts(const char *s) { (void)s; }
int kprintf(const char *fmt, ...) { (void)fmt; return 0; }
uint64_t timer_get_ticks(void) { return ticks; }
uint32_t timer_get_hz(void) { return 10; }
void command_execute(int argc, char *argv[]) {
    commands++; last[0] = 0;
    for (int i = 0; i < argc; i++) { if (i) strcat(last, " "); strcat(last, argv[i]); }
}
static void feed(const char *s) { while (*s) input[wr++] = (unsigned char)*s++; }
static void drain(void) { while (shell_poll()) {} rd = wr = 0; }
int main(void) {
    sensor_init(); gateway_init(); shell_init();
    assert(shell_poll() == 0);
    feed("thres"); drain(); assert(commands == 0);
    ticks = 10; assert(gateway_task_poll());
    feed("hold 400\r\n"); drain(); assert(commands == 1 && !strcmp(last, "threshold 400"));
    feed("statx\bs\r"); drain(); assert(commands == 2 && !strcmp(last, "stats"));
    feed("sample 0 "); drain(); input[wr++] = UART_RX_LOST; feed("50\r"); drain(); assert(commands == 2);
    feed("stats\r"); drain(); assert(commands == 3 && !strcmp(last, "stats"));
    for (int i = 0; i < 128; i++) input[wr++] = 'x';
    feed("\r"); assert(shell_poll() == 32); drain(); assert(commands == 3);
    feed("a b c d e f g h i\r"); drain(); assert(commands == 3);
    sensor_set_value(0, 500); ticks = 45; assert(gateway_task_poll());
    struct GatewayStats s; gateway_get_stats(&s);
    assert(s.scan_count == 2 && s.missed_periods == 2 && s.last_scan_tick == 45);
    assert(s.alarm_bitmap == 0x49 && s.alarm_transitions == 1);
    ticks = 49; assert(!gateway_task_poll()); ticks = 50; assert(gateway_task_poll());
    puts("Shell and gateway event-loop test: PASS");
    return 0;
}
