#ifndef TIMER_H
#define TIMER_H
#include <stdint.h>
#define TIMER_DEFAULT_HZ 10U
int timer_init(uint32_t hz);
void timer_stop(void);
void timer_interrupt(void);
uint64_t timer_get_ticks(void);
uint64_t timer_get_frequency(void);
uint32_t timer_get_hz(void);
uint64_t timer_get_counter(void);
#endif
