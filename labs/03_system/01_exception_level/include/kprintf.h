#ifndef KPRINTF_H
#define KPRINTF_H
#include <stdarg.h>
#include <stddef.h>
typedef void (*putchar_fn)(char c, void *ctx);
int kvformat(putchar_fn emit, void *ctx, const char *fmt, va_list args);
int kvprintf(const char *fmt, va_list args);
int kprintf(const char *fmt, ...);
int ksnprintf(char *buffer, size_t size, const char *fmt, ...);
#endif
