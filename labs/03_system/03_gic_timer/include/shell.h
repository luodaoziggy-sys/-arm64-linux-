#ifndef SHELL_H
#define SHELL_H
#include <stddef.h>
#define SHELL_LINE_SIZE 128
#define SHELL_MAX_ARGS 8
int shell_readline(char *line, size_t size);
int shell_split(char *line, char *argv[], size_t capacity);
void shell_run(void) __attribute__((noreturn));
#endif
