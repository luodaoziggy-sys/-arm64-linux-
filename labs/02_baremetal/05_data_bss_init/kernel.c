#include <stdint.h>

// ====================================
// 1. .rodata
// ====================================

const char boot_message[] = "ARM64 Init Test";


// ====================================
// 2. .data
// ====================================

volatile uint32_t initialized_value = 100;

volatile uint32_t threshold = 350;

volatile uint32_t initialized_array[4] = {
    10, 20, 30, 40
};


// ====================================
// 3. .bss
// ====================================

volatile uint32_t zero_value;

volatile uint32_t explicit_zero = 0;

volatile uint32_t sample_buffer[8];

volatile uint64_t global_sum;

volatile uint32_t boot_result;


// ====================================
// 4. 静态局部变量
// ====================================

__attribute__((noinline))
uint32_t static_test(void)
{
    static volatile uint32_t count = 5;

    static volatile uint32_t zero_count;

    count++;

    zero_count++;

    return count + zero_count;
}


// ====================================
// 5. 裸机 C 入口
// ====================================

uint32_t kernel_main(void)
{
    uint32_t errors = 0;

    // 检查 .data
    if (initialized_value != 100)
    {
        errors |= 1U << 0;
    }

    if (threshold != 350)
    {
        errors |= 1U << 1;
    }

    for (uint32_t i = 0; i < 4; i++)
    {
        if (initialized_array[i] != (i + 1U) * 10U)
        {
            errors |= 1U << 2;
        }
    }

    // 检查 .bss
    if (zero_value != 0 || explicit_zero != 0)
    {
        errors |= 1U << 3;
    }

    for (uint32_t i = 0; i < 8; i++)
    {
        if (sample_buffer[i] != 0)
        {
            errors |= 1U << 4;
        }
    }

    if (global_sum != 0)
    {
        errors |= 1U << 5;
    }

    // 验证静态局部变量
    if (static_test() != 7)
    {
        errors |= 1U << 6;
    }

    if (static_test() != 9)
    {
        errors |= 1U << 7;
    }

    // 保存初始化检测结果
    boot_result = errors;

    // 验证 .data 和 .bss 可以正常修改
    initialized_value++;

    zero_value++;

    for (uint32_t i = 0; i < 8; i++)
    {
        sample_buffer[i] = i + 1U;

        global_sum += sample_buffer[i];
    }

    return errors;
}