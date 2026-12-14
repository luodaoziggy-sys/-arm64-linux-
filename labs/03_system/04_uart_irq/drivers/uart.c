#include <stdint.h>
#include "mmio.h"
#include "uart.h"
#include "gic.h"
#include "irq.h"
#include "ringbuf.h"

#define UART_BASE       0x09000000UL
#define UART_DR         (UART_BASE + 0x00)
#define UART_ECR        (UART_BASE + 0x04)
#define UART_FR         (UART_BASE + 0x18)
#define UART_IBRD       (UART_BASE + 0x24)
#define UART_FBRD       (UART_BASE + 0x28)
#define UART_LCRH       (UART_BASE + 0x2C)
#define UART_CR         (UART_BASE + 0x30)
#define UART_IFLS       (UART_BASE + 0x34)
#define UART_IMSC       (UART_BASE + 0x38)
#define UART_RIS        (UART_BASE + 0x3C)
#define UART_MIS        (UART_BASE + 0x40)
#define UART_ICR        (UART_BASE + 0x44)
#define UART_DMACR      (UART_BASE + 0x48)

#define UART_FR_BUSY    (1U << 3)
#define UART_FR_RXFE    (1U << 4)
#define UART_FR_TXFF    (1U << 5)
#define UART_FR_RXFF    (1U << 6)
#define UART_FR_TXFE    (1U << 7)
#define UART_LCRH_FEN       (1U << 4)
#define UART_LCRH_WLEN_8    (3U << 5)
#define UART_CR_UARTEN      (1U << 0)
#define UART_CR_TXE         (1U << 8)
#define UART_CR_RXE         (1U << 9)
#define UART_DR_DATA_MASK   0xFFU
#define UART_DR_ERROR_MASK  (0xFU << 8)

#define UART_INT_RX (1U << 4)
#define UART_INT_RT (1U << 6)
#define UART_INT_ERRORS (0xFU << 7)
#define UART_RX_IRQ_MASK (UART_INT_RX | UART_INT_RT | UART_INT_ERRORS)
#define UART_ISR_BUDGET 64U
static struct RingBuffer rx_ring;
static volatile uint64_t rx_irq_count, rx_received, rx_dropped, rx_errors;
static volatile uint32_t rx_stream_lost;
static uint32_t irq_mode;

void uart_init(void)
{
    // 冷启动教学场景；不是通用运行时重配置流程。
    while (mmio_read32(UART_FR) & UART_FR_BUSY) {}
    mmio_write32(UART_CR, 0);
    mmio_write32(UART_LCRH, 0);
    mmio_write32(UART_IMSC, 0);
    mmio_write32(UART_DMACR, 0);
    mmio_write32(UART_ECR, 0);
    mmio_write32(UART_ICR, 0x7FFU);
    // 24 MHz / 115200 baud
    mmio_write32(UART_IBRD, 13);
    mmio_write32(UART_FBRD, 1);
    mmio_write32(UART_LCRH, UART_LCRH_WLEN_8 | UART_LCRH_FEN);
    mmio_write32(UART_CR, UART_CR_UARTEN | UART_CR_TXE | UART_CR_RXE);
    irq_mode = 0;
}

void uart_putc(char c)
{
    while (mmio_read32(UART_FR) & UART_FR_TXFF) {}
    mmio_write32(UART_DR, (uint8_t)c);
}

void uart_puts(const char *str)
{
    while (*str != '\0') {
        if (*str == '\n')
            uart_putc('\r');
        uart_putc(*str++);
    }
}

void uart_flush(void)
{
    while (mmio_read32(UART_FR) & UART_FR_BUSY) {}
}

/* Requires initialized GIC and masked CPU IRQ. */
int uart_irq_init(void)
{
    if (gic_get_irq_count() <= GIC_UART_IRQ) return -1;
    gic_disable_irq(GIC_UART_IRQ);
    mmio_write32(UART_IMSC, 0);
    ring_init(&rx_ring);
    rx_irq_count = rx_received = rx_dropped = rx_errors = 0;
    rx_stream_lost = 0;
    for (uint32_t i = 0; i < UART_ISR_BUDGET; i++) {
        if (mmio_read32(UART_FR) & UART_FR_RXFE) break;
        (void)mmio_read32(UART_DR);
    }
    mmio_write32(UART_ECR, 0);
    mmio_write32(UART_ICR, 0x7FFU);
    uint32_t ifls = mmio_read32(UART_IFLS);
    mmio_write32(UART_IFLS, ifls & ~(7U << 3));
    gic_clear_pending(GIC_UART_IRQ);
    gic_set_priority(GIC_UART_IRQ, 0x40U);
    gic_set_target(GIC_UART_IRQ, 0x01U);
    gic_set_level_trigger(GIC_UART_IRQ);
    irq_mode = 1;
    mmio_write32(UART_IMSC, UART_RX_IRQ_MASK);
    gic_enable_irq(GIC_UART_IRQ);
    __asm__ volatile("dsb sy\nisb" ::: "memory");
    return 0;
}

void uart_interrupt(void)
{
    rx_irq_count++;
    uint32_t mis = mmio_read32(UART_MIS);
    if (mis & UART_INT_ERRORS) {
        rx_errors++;
        rx_stream_lost = 1;
    }
    for (uint32_t i = 0; i < UART_ISR_BUDGET; i++) {
        if (mmio_read32(UART_FR) & UART_FR_RXFE) break;
        uint32_t data = mmio_read32(UART_DR);
        if (data & UART_DR_ERROR_MASK) {
            rx_errors++;
            rx_stream_lost = 1;
            continue;
        }
        rx_received++;
        if (!ring_push(&rx_ring, (uint8_t)(data & UART_DR_DATA_MASK))) {
            rx_dropped++;
            rx_stream_lost = 1;
        }
    }
    mmio_write32(UART_ECR, 0);
    /* Drain RX condition; do not explicitly clear RX while data remain. */
    mmio_write32(UART_ICR, UART_INT_RT | UART_INT_ERRORS);
}

int uart_try_getc(void)
{
    if (!irq_mode) {
        if (mmio_read32(UART_FR) & UART_FR_RXFE) return UART_RX_EMPTY;
        uint32_t data = mmio_read32(UART_DR);
        if (data & UART_DR_ERROR_MASK) {
            mmio_write32(UART_ECR, 0);
            return UART_RX_LOST;
        }
        return (int)(data & UART_DR_DATA_MASK);
    }
    uint64_t flags = irq_save();
    if (rx_stream_lost) {
        rx_stream_lost = 0;
        ring_init(&rx_ring);
        irq_restore(flags);
        return UART_RX_LOST;
    }
    uint8_t value;
    int result = ring_pop(&rx_ring, &value);
    irq_restore(flags);
    return result ? (int)value : UART_RX_EMPTY;
}

/* Compatibility only: do not use for command framing in IRQ mode. */
char uart_getc(void)
{
    for (;;) {
        int value = uart_try_getc();
        if (value >= 0) return (char)value;
    }
}

void uart_get_rx_stats(struct UartRxStats *out)
{
    uint64_t flags = irq_save();
    out->irq_count = rx_irq_count;
    out->received = rx_received;
    out->dropped = rx_dropped;
    out->errors = rx_errors;
    out->buffered = ring_count(&rx_ring);
    irq_restore(flags);
}
