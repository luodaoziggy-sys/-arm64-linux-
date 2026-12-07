#include "runtime.h"
#include "uart.h"


// ===================================
// DATA 初始化测试
// ===================================

volatile uint32_t initialized_value = 100;


// ===================================
// BSS 初始化测试
// ===================================

volatile uint32_t zero_value;

volatile uint32_t boot_result;


// ===================================
// 运行库测试
// ===================================

static int runtime_self_test(void)
{
    unsigned char src[4] = {
        0x11, 0x22, 0x33, 0x44
    };

    unsigned char dst[4];

    memset(dst, 0, sizeof(dst));

    memcpy(dst, src, sizeof(src));

    if (memcmp(src, dst, sizeof(src)) != 0)
    {
        return -1;
    }

    if (strlen("ARM64") != 5)
    {
        return -2;
    }

    return 0;
}


// ===================================
// 系统主函数
// ===================================

uint32_t kernel_main(void)
{
    uart_init();

    uart_puts("\n");

    uart_puts("================================\n");
    uart_puts(" ARM64 Edge Gateway Boot\n");
    uart_puts("================================\n\n");

    uart_puts("Stack initialized.\n");

    // 验证 DATA
    if (initialized_value != 100)
    {
        uart_puts("DATA initialization failed!\n");

        boot_result = 1;

        return 1;
    }

    uart_puts("DATA initialized.\n");

    // 验证 BSS
    if (zero_value != 0)
    {
        uart_puts("BSS initialization failed!\n");

        boot_result = 2;

        return 2;
    }

    uart_puts("BSS initialized.\n");

    // 验证运行库
    if (runtime_self_test() != 0)
    {
        uart_puts("Runtime self-test failed!\n");

        boot_result = 3;

        return 3;
    }

    uart_puts("Runtime initialized.\n");

    uart_puts("UART initialized.\n\n");

    uart_puts("Hello ARM64!\n\n");

    boot_result = 0;

    uart_puts("UART echo test started.\n");
    uart_puts("Type any character:\n\n");


    // =================================
    // 串口回显
    // =================================

    while (1)
    {
        char c = uart_getc();

        if (c == '\r' || c == '\n')
        {
            uart_puts("\n");
        }
        else
        {
            uart_putc(c);
        }
    }
}