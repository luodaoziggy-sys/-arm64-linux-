#include <stdint.h>

#include "mmio.h"
#include "uart.h"


// ===================================
// 1. UART 基地址
// ===================================

#define UART_BASE       0x09000000UL


// ===================================
// 2. 寄存器地址
// ===================================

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


// ===================================
// 3. UARTFR 状态位
// ===================================

#define UART_FR_BUSY    (1U << 3)
#define UART_FR_RXFE    (1U << 4)
#define UART_FR_TXFF    (1U << 5)
#define UART_FR_RXFF    (1U << 6)
#define UART_FR_TXFE    (1U << 7)


// ===================================
// 4. UARTLCR_H 配置位
// ===================================

#define UART_LCRH_FEN       (1U << 4)
#define UART_LCRH_WLEN_8    (3U << 5)


// ===================================
// 5. UARTCR 控制位
// ===================================

#define UART_CR_UARTEN      (1U << 0)
#define UART_CR_TXE         (1U << 8)
#define UART_CR_RXE         (1U << 9)


// ===================================
// 6. UARTDR 数据及错误位
// ===================================

#define UART_DR_DATA_MASK   0xFFU
#define UART_DR_ERROR_MASK  (0xFU << 8)


// ===================================
// 7. 初始化 UART
// ===================================

void uart_init(void)
{
    while (mmio_read32(UART_FR)
           & UART_FR_BUSY)
    {
    }

    // 禁用 UART
    mmio_write32(UART_CR, 0);

    // 禁用 FIFO
    mmio_write32(UART_LCRH, 0);

    // 禁用中断及 DMA
    mmio_write32(UART_IMSC, 0);
    mmio_write32(UART_DMACR, 0);

    // 清除错误与中断状态
    mmio_write32(UART_ECR, 0);
    mmio_write32(UART_ICR, 0x7FFU);

    // UARTCLK = 24 MHz
    // Baud rate = 115200
    mmio_write32(UART_IBRD, 13);
    mmio_write32(UART_FBRD, 1);

    // 8N1 + FIFO
    mmio_write32(
        UART_LCRH,
        UART_LCRH_WLEN_8 |
        UART_LCRH_FEN
    );

    // 启用 UART、TX、RX
    mmio_write32(
        UART_CR,
        UART_CR_UARTEN |
        UART_CR_TXE |
        UART_CR_RXE
    );
}


// ===================================
// 8. 发送单个字符
// ===================================

void uart_putc(char c)
{
    while (mmio_read32(UART_FR)
           & UART_FR_TXFF)
    {
    }

    mmio_write32(UART_DR, (uint8_t)c);
}


// ===================================
// 9. 阻塞式接收单个字符
// ===================================

char uart_getc(void)
{
    uint32_t data;

    for (;;)
    {
        while (mmio_read32(UART_FR)
               & UART_FR_RXFE)
        {
        }

        data = mmio_read32(UART_DR);

        if (data & UART_DR_ERROR_MASK)
        {
            mmio_write32(UART_ECR, 0);

            continue;
        }

        return (char)(data & UART_DR_DATA_MASK);
    }
}


// ===================================
// 10. 非阻塞式接收
// ===================================

int uart_try_getc(void)
{
    if (mmio_read32(UART_FR)
        & UART_FR_RXFE)
    {
        return -1;
    }

    uint32_t data = mmio_read32(UART_DR);

    if (data & UART_DR_ERROR_MASK)
    {
        mmio_write32(UART_ECR, 0);

        return -2;
    }

    return (int)(data & UART_DR_DATA_MASK);
}


// ===================================
// 11. 发送字符串
// ===================================

void uart_puts(const char *str)
{
    while (*str != '\0')
    {
        if (*str == '\n')
        {
            uart_putc('\r');
        }

        uart_putc(*str);

        str++;
    }
}


// ===================================
// 12. 等待发送完成
// ===================================

void uart_flush(void)
{
    while (mmio_read32(UART_FR)
           & UART_FR_BUSY)
    {
    }
}