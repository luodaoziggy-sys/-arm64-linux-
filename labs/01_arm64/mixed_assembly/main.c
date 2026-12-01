#include <stdio.h>
#include <stdint.h>
#include <inttypes.h>

#include "asm_func.h"
#include "inline_asm.h"

static void print_flags(uint32_t flags)
{
    printf("N=%u Z=%u C=%u V=%u\n",
           (unsigned)((flags >> 3) & 1U),
           (unsigned)((flags >> 2) & 1U),
           (unsigned)((flags >> 1) & 1U),
           (unsigned)(flags & 1U));
}

int main(void)
{
    // 1. C 调用汇编
    printf("asm_add = %d\n",
           asm_add(10, 20));

    // 2. 汇编调用 C
    printf("asm_call_c = %d\n",
           asm_call_c(6, 7));

    // 3. 保存 X19
    printf("asm_multiply_add = %d\n",
           asm_multiply_add(6, 7));

    // 4. 内联汇编加法
    printf("inline_add = %d\n",
           inline_add(100, 200));

    // 5. 位域操作
    uint32_t ctrl = 0xAD;

    printf("Initial CTRL = 0x%02" PRIX32 "\n",
           ctrl);

    ctrl = inline_set_mode(ctrl, 1);

    printf("Modified CTRL = 0x%02" PRIX32 "\n",
           ctrl);

    printf("MODE = %" PRIu32 "\n",
           inline_extract_mode(ctrl));

    // 6. CMP 和 MRS
    printf("Compare 10 and 20: ");
    print_flags(compare_flags(10, 20));

    printf("Compare 20 and 10: ");
    print_flags(compare_flags(20, 10));

    printf("Compare 10 and 10: ");
    print_flags(compare_flags(10, 10));

    // 7. MSR 和 MRS
    uint64_t nzcv =
        write_read_nzcv(UINT64_C(0x60000000));

    printf("MSR/MRS NZCV = 0x%08" PRIX64 "\n",
           nzcv);

    // 8. 特殊指令
    cpu_nop();

    memory_barrier();

    return 0;
}