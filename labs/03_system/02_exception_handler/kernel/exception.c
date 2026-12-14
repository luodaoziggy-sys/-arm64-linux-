#include <stdint.h>
#include "exception.h"
#include "kprintf.h"
#include "uart.h"
#define EC_SVC64 0x15U
#define TEST_SVC 0x42U
volatile uint64_t exception_count;
static void exception_panic(const char *reason, const struct TrapFrame *tf)
    __attribute__((noreturn));
static void exception_panic(const char *reason, const struct TrapFrame *tf)
{
    kprintf("\n[PANIC] %s\n", reason);
    kprintf("ESR  = 0x%016llX\n", (unsigned long long)tf->esr);
    kprintf("ELR  = 0x%016llX\n", (unsigned long long)tf->elr);
    kprintf("SPSR = 0x%016llX\n", (unsigned long long)tf->spsr);
    kprintf("FAR(raw) = 0x%016llX\n", (unsigned long long)tf->far);
    kprintf("SP   = 0x%016llX\n", (unsigned long long)tf->sp);
    uart_flush();
    for (;;) __asm__ volatile("wfe");
}
void sync_handler(struct TrapFrame *tf)
{
    uint32_t ec = (uint32_t)((tf->esr >> 26) & 0x3F);
    uint32_t iss = (uint32_t)(tf->esr & 0x1FFFFFF);
    if (ec == EC_SVC64 && (iss & 0xFFFFU) == TEST_SVC) {
        exception_count++;
        return;
    }
    exception_panic("Unhandled synchronous exception", tf);
}
void irq_handler(struct TrapFrame *tf)
{
    exception_panic("Unexpected IRQ", tf);
}
