.section .text.boot, "ax"

.balign 4

.global _start
.type _start, %function

_start:

    // =================================
    // 1. 确认当前异常级别为 EL1
    // =================================

    mrs x0, CurrentEL

    lsr x0, x0, #2

    cmp x0, #1

    b.ne boot_error


    // =================================
    // 2. 暂时屏蔽 DAIF 异常
    // =================================

    msr DAIFSet, #0xf


    // =================================
    // 3. 选择 SP_EL1
    // =================================

    msr SPSel, #1


    // =================================
    // 4. 初始化 SP
    // =================================

    ldr x0, =__stack_top

    mov sp, x0

    mov x29, #0

    mov x30, #0


.global stack_initialized

stack_initialized:

    // =================================
    // 5. 基础入栈实验
    // =================================

    mov x0, #0x1111

    mov x1, #0x2222

    stp x0, x1, [sp, #-16]!


.global stack_push_done

stack_push_done:

    // =================================
    // 6. 基础出栈实验
    // =================================

    ldp x2, x3, [sp], #16


.global stack_pop_done

stack_pop_done:

    // =================================
    // 7. 嵌套汇编函数调用
    // =================================

    mov x19, #0x3333

    mov x0, #10

    mov x1, #20

    bl asm_compute


.global asm_call_done

asm_call_done:

    // X0 预期为 40
    mov x20, x0


    // =================================
    // 8. 第一次调用裸机 C 函数
    // =================================

    mov w0, #6

    mov w1, #7

    bl kernel_test


.global c_call_done

c_call_done:

    // X0 预期为 42
    mov x21, x0


    // =================================
    // 9. 验证最终结果
    // =================================

    cmp x20, #40

    b.ne boot_error

    cmp x21, #42

    b.ne boot_error

    cmp x19, #0x333

    // 上面不是完整的 X19 检查，
    // 使用通用寄存器加载完整常量
    mov x9, #0x3333

    cmp x19, x9

    b.ne boot_error

    ldr x9, =__stack_top

    mov x10, sp

    cmp x9, x10

    b.ne boot_error

    mov x22, #1


.global boot_success

boot_success:

    b boot_success


.global boot_error

boot_error:

    mov x22, #0

.Lerror_loop:

    b .Lerror_loop

.ltorg

.size _start, . - _start

.section .note.GNU-stack,"",%progbits