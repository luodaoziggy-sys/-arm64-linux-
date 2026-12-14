#include <stddef.h>
#include <stdint.h>
#include "shell.h"
#include "command.h"
#include "uart.h"
#include "kprintf.h"
static int is_space(char c) { return c == ' ' || c == '\t'; }
int shell_split(char *line, char *argv[], size_t capacity)
{
    size_t argc = 0;
    char *p = line;
    while (*p != '\0') {
        while (is_space(*p)) p++;
        if (*p == '\0') break;
        if (argc >= capacity) return -1;
        argv[argc++] = p;
        while (*p != '\0' && !is_space(*p)) p++;
        if (*p != '\0') *p++ = '\0';
    }
    return (int)argc;
}

enum DiscardReason { DISCARD_NONE, DISCARD_OVERFLOW, DISCARD_RX_LOST };
struct ShellState {
    char line[SHELL_LINE_SIZE];
    size_t len;
    enum DiscardReason discard;
    int skip_lf;
};
static struct ShellState shell;

void shell_init(void)
{
    shell.len = 0;
    shell.line[0] = '\0';
    shell.discard = DISCARD_NONE;
    shell.skip_lf = 0;
    uart_puts("gateway> ");
}
static void shell_execute_line(void)
{
    char *argv[SHELL_MAX_ARGS];
    shell.line[shell.len] = '\0';
    int argc = shell_split(shell.line, argv, SHELL_MAX_ARGS);
    if (argc < 0) kprintf("Error: too many arguments\n");
    else if (argc > 0) command_execute(argc, argv);
}
static void shell_on_rx_lost(void)
{
    shell.len = 0;
    shell.line[0] = '\0';
    shell.discard = DISCARD_RX_LOST;
    shell.skip_lf = 0;
}
static void shell_process_char(unsigned char c)
{
    if (shell.skip_lf) {
        shell.skip_lf = 0;
        if (c == '\n') return;
    }
    if (c == '\r' || c == '\n') {
        if (c == '\r') shell.skip_lf = 1;
        uart_puts("\n");
        if (shell.discard == DISCARD_OVERFLOW)
            kprintf("Error: input too long\n");
        else if (shell.discard == DISCARD_RX_LOST)
            kprintf("Error: UART RX data lost; line discarded\n");
        else shell_execute_line();
        shell.len = 0;
        shell.line[0] = '\0';
        shell.discard = DISCARD_NONE;
        uart_puts("gateway> ");
        return;
    }
    if (shell.discard != DISCARD_NONE) return;
    if (c == 0x08 || c == 0x7F) {
        if (shell.len > 0) {
            shell.line[--shell.len] = '\0';
            uart_puts("\b \b");
        }
        return;
    }
    if (c == '\t') c = ' ';
    if (c < 0x20 || c > 0x7E) return;
    if (shell.len >= SHELL_LINE_SIZE - 1U) {
        shell.discard = DISCARD_OVERFLOW;
        uart_putc('\a');
        return;
    }
    shell.line[shell.len++] = (char)c;
    shell.line[shell.len] = '\0';
    uart_putc((char)c);
}
unsigned int shell_poll(void)
{
    unsigned int handled = 0;
    while (handled < SHELL_POLL_BUDGET) {
        int value = uart_try_getc();
        if (value == UART_RX_EMPTY) break;
        handled++;
        if (value == UART_RX_LOST) {
            shell_on_rx_lost();
            continue;
        }
        shell_process_char((unsigned char)value);
    }
    return handled;
}
