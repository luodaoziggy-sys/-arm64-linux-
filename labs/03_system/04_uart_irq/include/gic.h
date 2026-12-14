#ifndef GIC_H
#define GIC_H
#include <stdint.h>
#define GIC_TIMER_IRQ 27U
#define GIC_UART_IRQ 33U
#define GIC_INTID_MASK 0x3FFU
#define GIC_SPECIAL_IRQ 1020U
void gic_init(void);
void gic_enable_irq(uint32_t intid);
void gic_disable_irq(uint32_t intid);
void gic_clear_pending(uint32_t intid);
void gic_set_priority(uint32_t intid, uint8_t priority);
void gic_set_target(uint32_t intid, uint8_t cpu_mask);
void gic_set_level_trigger(uint32_t intid);
uint32_t gic_acknowledge(void);
void gic_end_interrupt(uint32_t iar);
uint32_t gic_get_irq_count(void);
#endif
