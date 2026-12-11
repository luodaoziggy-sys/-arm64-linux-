#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include <limits.h>
#include "kprintf.h"
#include "uart.h"

struct output {
    putchar_fn emit;
    void *ctx;
    int count;
    int error;
};

static void out_char(struct output *out, char c)
{
    if (out->error) return;
    if (out->count == INT_MAX) {
        out->error = 1;
        return;
    }
    out->emit(c, out->ctx);
    out->count++;
}

static void out_repeat(struct output *out, char c, unsigned int count)
{
    while (count > 0 && !out->error) {
        out_char(out, c);
        count--;
    }
}

static void out_string(struct output *out, const char *str, unsigned int width)
{
    if (str == NULL) str = "(null)";
    size_t len = 0;
    while (str[len] != '\0') len++;
    if (width > len) out_repeat(out, ' ', width - (unsigned int)len);
    while (*str != '\0' && !out->error) out_char(out, *str++);
}

static void out_number(struct output *out, uint64_t value,
                       unsigned int base, unsigned int width,
                       int zero_pad, int negative, int uppercase,
                       int pointer_prefix)
{
    const char *digits = uppercase ? "0123456789ABCDEF" : "0123456789abcdef";
    char buffer[64];
    unsigned int len = 0;
    /* Internal callers only use base 2, 10, 16. */
    do {
        buffer[len++] = digits[value % base];
        value /= base;
    } while (value != 0);
    unsigned int total = len + (negative ? 1U : 0U) + (pointer_prefix ? 2U : 0U);
    unsigned int padding = width > total ? width - total : 0;
    if (!zero_pad) out_repeat(out, ' ', padding);
    if (negative) out_char(out, '-');
    if (pointer_prefix) {
        out_char(out, '0');
        out_char(out, 'x');
    }
    if (zero_pad) out_repeat(out, '0', padding);
    while (len > 0 && !out->error) out_char(out, buffer[--len]);
}

static void out_signed(struct output *out, int64_t value,
                       unsigned int width, int zero_pad)
{
    int negative = value < 0;
    uint64_t magnitude = negative ? 0ULL - (uint64_t)value : (uint64_t)value;
    out_number(out, magnitude, 10, width, zero_pad, negative, 0, 0);
}

enum length_modifier { LEN_DEFAULT, LEN_LONG, LEN_LONG_LONG };

int kvformat(putchar_fn emit, void *ctx, const char *fmt, va_list args)
{
    if (emit == NULL || fmt == NULL) return -1;
    struct output out = { .emit = emit, .ctx = ctx, .count = 0, .error = 0 };
    va_list ap;
    va_copy(ap, args);
    while (*fmt != '\0' && !out.error) {
        if (*fmt != '%') {
            out_char(&out, *fmt++);
            continue;
        }
        fmt++;
        if (*fmt == '%') {
            out_char(&out, '%');
            fmt++;
            continue;
        }
        int zero_pad = 0;
        if (*fmt == '0') { zero_pad = 1; fmt++; }
        unsigned int width = 0;
        while (*fmt >= '0' && *fmt <= '9') {
            unsigned int digit = (unsigned int)(*fmt - '0');
            if (width > (1024U - digit) / 10U) {
                out.error = 1;
                break;
            }
            width = width * 10U + digit;
            fmt++;
        }
        if (out.error) break;
        enum length_modifier length = LEN_DEFAULT;
        if (*fmt == 'l') {
            fmt++;
            length = LEN_LONG;
            if (*fmt == 'l') { fmt++; length = LEN_LONG_LONG; }
        }
        if (*fmt == '\0') { out.error = 1; break; }
        char spec = *fmt++;
        switch (spec) {
        case 'd': case 'i': {
            int64_t value;
            if (length == LEN_LONG_LONG) value = va_arg(ap, long long);
            else if (length == LEN_LONG) value = va_arg(ap, long);
            else value = va_arg(ap, int);
            out_signed(&out, value, width, zero_pad);
            break;
        }
        case 'u': case 'x': case 'X': case 'b': {
            uint64_t value;
            if (length == LEN_LONG_LONG) value = va_arg(ap, unsigned long long);
            else if (length == LEN_LONG) value = va_arg(ap, unsigned long);
            else value = va_arg(ap, unsigned int);
            unsigned int base = spec == 'b' ? 2 : (spec == 'u' ? 10 : 16);
            out_number(&out, value, base, width, zero_pad, 0, spec == 'X', 0);
            break;
        }
        case 'c': {
            if (length != LEN_DEFAULT || zero_pad) { out.error = 1; break; }
            int value = va_arg(ap, int);
            if (width > 1) out_repeat(&out, ' ', width - 1);
            out_char(&out, (unsigned char)value);
            break;
        }
        case 's': {
            if (length != LEN_DEFAULT || zero_pad) { out.error = 1; break; }
            const char *str = va_arg(ap, const char *);
            out_string(&out, str, width);
            break;
        }
        case 'p': {
            if (length != LEN_DEFAULT || zero_pad || width != 0) {
                out.error = 1; break;
            }
            void *ptr = va_arg(ap, void *);
            out_number(&out, (uintptr_t)ptr, 16, 2 + sizeof(uintptr_t) * 2,
                       1, 0, 0, 1);
            break;
        }
        default:
            out.error = 1;
            break;
        }
    }
    va_end(ap);
    return out.error ? -1 : out.count;
}

static void uart_emit(char c, void *ctx)
{
    (void)ctx;
    if (c == '\n') uart_putc('\r');
    uart_putc(c);
}

int kvprintf(const char *fmt, va_list args)
{
    return kvformat(uart_emit, NULL, fmt, args);
}

int kprintf(const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    int result = kvprintf(fmt, args);
    va_end(args);
    return result;
}

struct buffer_context { char *buffer; size_t size; size_t used; };

static void buffer_emit(char c, void *ctx)
{
    struct buffer_context *b = ctx;
    if (b->size > 0 && b->used < b->size - 1)
        b->buffer[b->used++] = c;
}

int ksnprintf(char *buffer, size_t size, const char *fmt, ...)
{
    if (buffer == NULL && size != 0) return -1;
    struct buffer_context ctx = { .buffer = buffer, .size = size, .used = 0 };
    va_list args;
    va_start(args, fmt);
    int result = kvformat(buffer_emit, &ctx, fmt, args);
    va_end(args);
    if (size > 0) buffer[ctx.used] = '\0';
    return result;
}
