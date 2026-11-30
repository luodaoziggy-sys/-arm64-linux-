#include <stdio.h>

int main(void)
{
#ifdef __aarch64__
    printf("Architecture: ARM64\n");
#elif defined(__x86_64__)
    printf("Architecture: x86_64\n");
#endif

    printf("Hello, Embedded Edge Gateway!\n");

    printf("Pointer size: %zu bytes\n", sizeof(void *));

    return 0;
}