#include <stdint.h>
#include <limits.h>
#include "gic.h"
#include "timer.h"
#include "irq.h"
static volatile uint64_t timer_ticks;
static uint64_t timer_frequency;
static uint32_t timer_hz;
static uint32_t timer_interval;
static uint64_t read_counter_frequency(void)
{
    uint64_t value;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(value));
    return value;
}
uint64_t timer_get_counter(void)
{
    uint64_t value;
    __asm__ volatile("isb\nmrs %0, cntvct_el0" : "=r"(value) :: "memory");
    return value;
}
static void timer_set_tval(uint32_t value)
{
    __asm__ volatile("msr cntv_tval_el0, %0\nisb" :: "r"((uint64_t)value) : "memory");
}
static void timer_set_control(uint64_t value)
{
    __asm__ volatile("msr cntv_ctl_el0, %0\nisb" :: "r"(value) : "memory");
}
/* Requires CPU IRQ masked and GIC initialized. */
int timer_init(uint32_t hz)
{
    timer_stop();
    if (hz == 0 || gic_get_irq_count() <= GIC_TIMER_IRQ) return -1;
    timer_frequency = read_counter_frequency();
    uint64_t interval = timer_frequency / hz;
    if (interval == 0 || interval > INT32_MAX) return -1;
    timer_interval = (uint32_t)interval;
    timer_hz = hz;
    timer_ticks = 0;
    gic_disable_irq(GIC_TIMER_IRQ);
    gic_clear_pending(GIC_TIMER_IRQ);
    gic_set_priority(GIC_TIMER_IRQ, 0x80U);
    timer_set_tval(timer_interval);
    gic_enable_irq(GIC_TIMER_IRQ);
    timer_set_control(1);
    __asm__ volatile("dsb sy\nisb" ::: "memory");
    return 0;
}
void timer_interrupt(void)
{
    timer_set_tval(timer_interval);
    timer_ticks++;
}
void timer_stop(void)
{
    uint64_t flags = irq_save();
    timer_set_control(0);
    gic_disable_irq(GIC_TIMER_IRQ);
    gic_clear_pending(GIC_TIMER_IRQ);
    __asm__ volatile("dsb sy" ::: "memory");
    irq_restore(flags);
}
uint64_t timer_get_ticks(void)
{
    uint64_t flags = irq_save();
    uint64_t value = timer_ticks;
    irq_restore(flags);
    return value;
}
uint64_t timer_get_frequency(void) { return timer_frequency; }
uint32_t timer_get_hz(void) { return timer_hz; }
