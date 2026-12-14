#ifndef UART_H
#define UART_H
#include <stdint.h>
#define UART_RX_EMPTY (-1)
#define UART_RX_LOST (-2)
struct UartRxStats {
    uint64_t irq_count, received, dropped, errors;
    uint32_t buffered;
};
void uart_init(void);
void uart_putc(char c);
void uart_puts(const char *str);
void uart_flush(void);
char uart_getc(void);
int uart_try_getc(void);
int uart_irq_init(void);
void uart_interrupt(void);
void uart_get_rx_stats(struct UartRxStats *out);
#endif
