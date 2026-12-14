#include "gic.h"
#include "timer.h"
#include "irq.h"
#include "cpu.h"
#include <stddef.h>
#include <stdint.h>
#include "runtime.h"
#include "uart.h"
#include "kprintf.h"
#include "log.h"
#include "exception.h"
#include "sensor.h"
#include "gateway.h"
#define ERR_DATA (1U << 0)
#define ERR_BSS (1U << 1)
#define ERR_MEMORY (1U << 2)
#define ERR_PRINTF (1U << 3)
#define ERR_SENSOR (1U << 4)
enum GatewayState { GATEWAY_BOOTING = 0, GATEWAY_READY = 1, GATEWAY_ERROR = 2 };
volatile uint32_t boot_magic = 0x47575431U;
volatile uint32_t bss_probe, boot_result, gateway_state;
static int bytes_equal(const unsigned char *a, const unsigned char *b, size_t n)
{
    for (size_t i = 0; i < n; i++) if (a[i] != b[i]) return 0;
    return 1;
}
static int memory_self_test(void)
{
    unsigned char src[4] = {0x11, 0x22, 0x33, 0x44}, dst[4];
    memset(dst, 0xA5, sizeof(dst));
    for (size_t i = 0; i < sizeof(dst); i++) if (dst[i] != 0xA5) return -1;
    memcpy(dst, src, sizeof(src));
    if (!bytes_equal(dst, src, sizeof(src))) return -1;
    unsigned char overlap[] = "ABCDE";
    memmove(overlap + 1, overlap, 4);
    if (!bytes_equal(overlap, (const unsigned char *)"AABCD", 6)) return -1;
    if (memcmp(src, dst, sizeof(src)) != 0 || memcmp("A", "B", 1) >= 0) return -1;
    if (strlen("ARM64") != 5) return -1;
    return 0;
}
static int printf_self_test(void)
{
    char buffer[32];
    int n = ksnprintf(buffer, sizeof(buffer), "%d/%02X/%04b", -25, 13U, 5U);
    static const unsigned char expected[] = "-25/0D/0101";
    if (n != 11 || !bytes_equal((const unsigned char *)buffer, expected, sizeof(expected))) return -1;
    char small[4];
    n = ksnprintf(small, sizeof(small), "%s", "ARM64");
    if (n != 5 || !bytes_equal((const unsigned char *)small, (const unsigned char *)"ARM", 4)) return -1;
    return 0;
}
static int sensor_self_test(void)
{
    const struct SensorStats *s = sensor_get_stats();
    if (s->count != 8 || s->sum != 2350 || s->average != 293 || s->min != 248 || s->max != 412 || s->alarm_count != 2 || s->alarm_bitmap != 0x48) return -1;
    if (sensor_get(3)->status != 0x07 || sensor_get(6)->status != 0x07) return -1;
    return 0;
}
__attribute__((noinline)) void gateway_ready_checkpoint(void)
{
    __asm__ volatile("nop" ::: "memory");
}
uint32_t kernel_main(void)
{
    uint32_t errors = 0;
    if (boot_magic != 0x47575431U) errors |= ERR_DATA;
    if (bss_probe != 0 || boot_result != 0 || gateway_state != 0) errors |= ERR_BSS;
    gateway_state = GATEWAY_BOOTING;
    exception_init();
    uart_init();
    uart_puts("\n========================================\n"
              "       ARM64 Edge Gateway V0.2\n"
              "========================================\n");
    uart_puts("[INFO] Stack initialized\n");
    if (!(errors & (ERR_DATA | ERR_BSS))) uart_puts("[INFO] DATA/BSS initialized\n");
    uart_puts("[INFO] Exception vectors initialized\n");
    uart_puts("[INFO] PL011 UART initialized\n");
    if (memory_self_test() != 0) errors |= ERR_MEMORY;
    if (printf_self_test() != 0) errors |= ERR_PRINTF;
    if (!(errors & (ERR_MEMORY | ERR_PRINTF))) uart_puts("[INFO] Runtime self-test passed\n");
    sensor_init();
    if (sensor_self_test() != 0) errors |= ERR_SENSOR;
    else uart_puts("[INFO] Sensor module initialized\n");
    boot_result = errors;
    if (errors != 0) {
        gateway_state = GATEWAY_ERROR;
        uart_puts("[ERROR] Boot self-test failed\n");
        if (!(errors & ERR_PRINTF)) kprintf("Boot error: 0x%08X\n", (unsigned int)errors);
        uart_flush();
        return errors;
    }
    uint64_t count_before = exception_count;
    uint64_t result = exception_self_test();
    kprintf("Exception test result: %llu\n", (unsigned long long)result);
    kprintf("Exception count: %llu\n", (unsigned long long)exception_count);
    if (result != 60 || exception_count != count_before + 1) {
        LOG_ERROR("Exception self-test failed");
        boot_result |= 1U << 5;
        gateway_state = GATEWAY_ERROR;
        uart_flush();
        return boot_result;
    }
    LOG_INFO("Exception self-test passed");
    irq_disable();
    gic_init();
    LOG_INFO("GICv2 initialized, IRQ count: %u", (unsigned int)gic_get_irq_count());
    if (timer_init(TIMER_DEFAULT_HZ) != 0) {
        LOG_ERROR("Timer initialization failed");
        boot_result |= 1U << 6;
        gateway_state = GATEWAY_ERROR;
        uart_flush();
        return boot_result;
    }
    if (uart_irq_init() != 0) {
        timer_stop();
        LOG_ERROR("UART IRQ initialization failed");
        boot_result |= 1U << 7;
        gateway_state = GATEWAY_ERROR;
        uart_flush();
        return boot_result;
    }
    gateway_init();
    LOG_INFO("UART RX IRQ initialized");
    LOG_INFO("RX Ring Buffer: 256 bytes (255 usable)");
    LOG_INFO("Sensor task period: 1000 ms (nominal)");
    LOG_INFO("Timer frequency: %llu Hz", (unsigned long long)timer_get_frequency());
    LOG_INFO("Timer interrupt rate: %u Hz", (unsigned int)timer_get_hz());
    gateway_state = GATEWAY_READY;
    irq_enable();
    LOG_INFO("IRQ enabled");
    LOG_INFO("System ready");
    cpu_show_state();
    gateway_ready_checkpoint();
    gateway_run();
}
