#include "runtime.h"



void *memset(void *dst,
             int value,
             size_t n)
{
    unsigned char *d = dst;

    unsigned char byte = (unsigned char)value;

    for (size_t i = 0; i < n; i++)
    {
        d[i] = byte;
    }

    return dst;
}


void *memcpy(void *dst,
             const void *src,
             size_t n)
{
    unsigned char *d = dst;

    const unsigned char *s = src;

    for (size_t i = 0; i < n; i++)
    {
        d[i] = s[i];
    }

    return dst;
}


void *memmove(void *dst,
              const void *src,
              size_t n)
{
    unsigned char *d = dst;

    const unsigned char *s = src;

    if (d == s || n == 0)
    {
        return dst;
    }

    if ((uintptr_t)d < (uintptr_t)s)
    {
        for (size_t i = 0; i < n; i++)
        {
            d[i] = s[i];
        }
    }
    else
    {
        while (n != 0)
        {
            n--;

            d[n] = s[n];
        }
    }

    return dst;
}


int memcmp(const void *a,
           const void *b,
           size_t n)
{
    const unsigned char *p = a;

    const unsigned char *q = b;

    for (size_t i = 0; i < n; i++)
    {
        if (p[i] != q[i])
        {
            return (int)p[i] - (int)q[i];
        }
    }

    return 0;
}