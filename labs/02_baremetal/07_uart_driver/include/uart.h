#ifndef UART_H
#define UART_H

void uart_init(void);

void uart_putc(char c);

char uart_getc(void);

int uart_try_getc(void);

void uart_puts(const char *str);

void uart_flush(void);

#endif