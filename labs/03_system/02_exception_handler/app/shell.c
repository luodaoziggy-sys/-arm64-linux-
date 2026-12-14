#include <stddef.h>
#include <stdint.h>
#include "shell.h"
#include "command.h"
#include "uart.h"
#include "kprintf.h"
static int is_space(char c) { return c == ' ' || c == '\t'; }
int shell_readline(char *line, size_t size)
{
    static int skip_lf;
    size_t len = 0;
    int overflow = 0;
    if (line == NULL || size == 0) return -1;
    line[0] = '\0';
    for (;;) {
        unsigned char c = (unsigned char)uart_getc();
        if (skip_lf) {
            skip_lf = 0;
            if (c == '\n') continue;
        }
        if (c == '\r' || c == '\n') {
            if (c == '\r') skip_lf = 1;
            uart_puts("\n");
            if (overflow) { line[0] = '\0'; return -1; }
            line[len] = '\0';
            return (int)len;
        }
        if (overflow) continue;
        if (c == 0x08 || c == 0x7f) {
            if (len > 0) {
                line[--len] = '\0';
                uart_puts("\b \b");
            }
            continue;
        }
        if (c == '\t') c = ' ';
        if (c < 0x20 || c > 0x7e) continue;
        if (len >= size - 1) {
            overflow = 1;
            uart_putc('\a');
            continue;
        }
        line[len++] = (char)c;
        line[len] = '\0';
        uart_putc((char)c);
    }
}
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
void shell_run(void)
{
    char line[SHELL_LINE_SIZE];
    char *argv[SHELL_MAX_ARGS];
    for (;;) {
        uart_puts("gateway> ");
        int len = shell_readline(line, sizeof(line));
        if (len < 0) { kprintf("Error: input too long\n"); continue; }
        int argc = shell_split(line, argv, SHELL_MAX_ARGS);
        if (argc < 0) { kprintf("Error: too many arguments\n"); continue; }
        if (argc == 0) continue;
        command_execute(argc, argv);
    }
}
