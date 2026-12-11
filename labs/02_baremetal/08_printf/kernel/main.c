#include <stdint.h>
#include <limits.h>
#include "runtime.h"
#include "uart.h"
#include "kprintf.h"
#include "log.h"

volatile uint32_t initialized_value = 100;
volatile uint32_t zero_value;
volatile uint32_t boot_result;
char test_buffer[128];
volatile int test_length;

static int equal(const char *a, const char *b)
{
    size_t n = strlen(b);
    return strlen(a) == n && memcmp(a, b, n) == 0;
}

static int runtime_self_test(void)
{
    unsigned char src[4] = {0x11, 0x22, 0x33, 0x44}, dst[4];
    memset(dst, 0, sizeof(dst));
    memcpy(dst, src, sizeof(src));
    return memcmp(src, dst, sizeof(src)) == 0 && strlen("ARM64") == 5;
}

__attribute__((noinline))
uint32_t printf_self_test(void)
{
    uint32_t errors = 0;
    char b[128];
    int n = ksnprintf(b, sizeof(b), "%d %u %x %X %b %c %s %%",
                      -253, 253U, 253U, 253U, 13U, 'A', (const char *)"Sensor");
    if (!equal(b, "-253 253 fd FD 1101 A Sensor %") || n != (int)strlen(b)) errors |= 1U << 3;
    n = ksnprintf(b, sizeof(b), "%d %lld %llu", INT_MIN, LLONG_MIN, ULLONG_MAX);
    if (!equal(b, "-2147483648 -9223372036854775808 18446744073709551615")) errors |= 1U << 4;
    n = ksnprintf(b, sizeof(b), "%06d %08x %8s %4d", -253, 253U, (const char *)"ARM", 123456);
    if (!equal(b, "-00253 000000fd      ARM 123456")) errors |= 1U << 5;
    char small[6] = {'?', '?', '?', '?', '?', 'Z'};
    n = ksnprintf(small, 5, "%s", (const char *)"ARM64");
    if (n != 5 || !equal(small, "ARM6") || small[5] != 'Z' ||
        ksnprintf(NULL, 0, "%d", 253) != 3) errors |= 1U << 6;
    if (ksnprintf(b, sizeof(b), "abc%") != -1 || !equal(b, "abc") ||
        ksnprintf(b, sizeof(b), "%f") != -1 ||
        ksnprintf(b, sizeof(b), "%1025d", 1) != -1) errors |= 1U << 7;
    n = ksnprintf(b, sizeof(b), "%p %ld %lu %llx", (void *)(uintptr_t)0x09000000,
                  -25L, 10000UL, 0x123456789abcdef0ULL);
    if (!equal(b, "0x0000000009000000 -25 10000 123456789abcdef0")) errors |= 1U << 8;
    n = ksnprintf(b, sizeof(b), "%d %d %d %d %d %d %d %d %d", 1,2,3,4,5,6,7,8,9);
    if (n != 17 || !equal(b, "1 2 3 4 5 6 7 8 9")) errors |= 1U << 9;
    n = ksnprintf(b, sizeof(b), "%d %b %s", 0, 0U, (const char *)NULL);
    if (!equal(b, "0 0 (null)")) errors |= 1U << 10;
    return errors;
}

uint32_t kernel_main(void)
{
    uart_init();
    kprintf("\n================================\n ARM64 Edge Gateway Boot\n================================\n\n");
    LOG_INFO("CPU initialized");
    LOG_INFO("Stack initialized");
    LOG_INFO("UART initialized");
    uint32_t errors = 0;
    if (initialized_value != 100) errors |= 1U << 0;
    if (zero_value != 0) errors |= 1U << 1;
    if (!runtime_self_test()) errors |= 1U << 2;
    errors |= printf_self_test();
    boot_result = errors;
    test_length = ksnprintf(test_buffer, sizeof(test_buffer), "Temp=%d S=%02X", 253, 13U);
    if (errors) {
        LOG_ERROR("Self-test failed: 0x%08x", (unsigned int)errors);
        return errors;
    }
    LOG_INFO("Self-test passed");
    kprintf("UART Base: %p\n", (void *)(uintptr_t)0x09000000);
    kprintf("Temperature: %d\n", 253);
    kprintf("Temperature Offset: %d\n", -25);
    kprintf("Sensor Status: 0x%02X\n", 13U);
    kprintf("Sensor Bitmap: %08b\n", 0x48U);
    kprintf("Sample Count: %lu\n", 10000UL);
    LOG_DEBUG("ABI: %d %d %d %d %d %d %d %d %d", 1,2,3,4,5,6,7,8,9);
    if (385 > 350) LOG_WARN("Temperature exceeds threshold: %d > %d", 385, 350);
    LOG_INFO("System ready");
    uart_flush();
    return 0;
}
