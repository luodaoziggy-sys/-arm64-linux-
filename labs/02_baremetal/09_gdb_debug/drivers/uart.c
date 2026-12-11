#include <stdint.h>
#include "mmio.h"
#include "uart.h"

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
}

void uart_putc(char c)
{
    while (mmio_read32(UART_FR) & UART_FR_TXFF) {}
    mmio_write32(UART_DR, (uint8_t)c);
}

char uart_getc(void)
{
    for (;;) {
        while (mmio_read32(UART_FR) & UART_FR_RXFE) {}
        uint32_t data = mmio_read32(UART_DR);
        if (data & UART_DR_ERROR_MASK) {
            mmio_write32(UART_ECR, 0);
            continue;
        }
        return (char)(data & UART_DR_DATA_MASK);
    }
}

int uart_try_getc(void)
{
    if (mmio_read32(UART_FR) & UART_FR_RXFE)
        return -1;
    uint32_t data = mmio_read32(UART_DR);
    if (data & UART_DR_ERROR_MASK) {
        mmio_write32(UART_ECR, 0);
        return -2;
    }
    return (int)(data & UART_DR_DATA_MASK);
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
