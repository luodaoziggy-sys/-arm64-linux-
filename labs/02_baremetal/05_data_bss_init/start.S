.section .text.boot, "ax"

.balign 4

.global _start
.type _start, %function

_start:

    // =================================
    // 1. 检查当前异常级别
    // =================================

    mrs x0, CurrentEL

    lsr x0, x0, #2

    cmp x0, #1

    b.ne boot_error


    // =================================
    // 2. 屏蔽 DAIF 对应异常
    // =================================

    msr DAIFSet, #0xf


    // =================================
    // 3. 初始化 SP
    // =================================

    msr SPSel, #1

    ldr x0, =__stack_top

    mov sp, x0

    mov x29, #0

    mov x30, #0


.global stack_initialized

stack_initialized:

    // =================================
    // 4. 获取 DATA 初始化地址
    // =================================

    ldr x0, =__data_load_start

    ldr x1, =__data_start

    ldr x2, =__data_end


.global data_init_begin

data_init_begin:

    // LMA == VMA 时不需要复制
    cmp x0, x1

    b.eq data_init_done


.global data_copy_loop

data_copy_loop:

    cmp x1, x2

    b.hs data_init_done

    ldrb w3, [x0], #1

    strb w3, [x1], #1

    b data_copy_loop


.global data_init_done

data_init_done:

    // =================================
    // 5. 获取 BSS 边界
    // =================================

    ldr x0, =__bss_start

    ldr x1, =__bss_end


.global bss_init_begin

bss_init_begin:


.global bss_clear_loop

bss_clear_loop:

    cmp x0, x1

    b.hs bss_init_done

    strb wzr, [x0], #1

    b bss_clear_loop


.global bss_init_done

bss_init_done:

    // =================================
    // 6. 调用裸机 C 程序
    // =================================

    bl kernel_main


.global kernel_returned

kernel_returned:

    // 保存 C 函数返回值
    mov w20, w0

    cbnz w20, boot_error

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