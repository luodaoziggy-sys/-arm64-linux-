#ifndef SHELL_H
#define SHELL_H
#include <stddef.h>
#define SHELL_LINE_SIZE 128
#define SHELL_MAX_ARGS 8
#define SHELL_POLL_BUDGET 32U
int shell_split(char *line, char *argv[], size_t capacity);
void shell_init(void);
unsigned int shell_poll(void);
#endif
