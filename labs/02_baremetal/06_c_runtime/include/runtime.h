#ifndef RUNTIME_H
#define RUNTIME_H

#include <stddef.h>
#include <stdint.h>

void *memset(void *dst,
             int value,
             size_t n);

void *memcpy(void *dst,
             const void *src,
             size_t n);

void *memmove(void *dst,
              const void *src,
              size_t n);

int memcmp(const void *a,
           const void *b,
           size_t n);

size_t strlen(const char *str);

#endif