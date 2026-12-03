.section .text.boot, "ax"

.balign 4

.global _start
.type _start, %function

_start:

    // 获取各个节的起始地址
    ldr x0, =__text_start
    ldr x1, =__rodata_start
    ldr x2, =__data_start
    ldr x3, =__bss_start

    // 获取栈空间边界
    ldr x4, =__stack_bottom
    ldr x5, =__stack_top

    // 获取整个程序内存区域的结束位置
    ldr x6, =__image_end

    // 计算 BSS 大小
    ldr x7, =__bss_end
    sub x7, x7, x3

    // 计算栈空间大小
    sub x8, x5, x4

    // 读取已初始化的全局变量
    ldr x9, =initialized_value
    ldr w10, [x9]

.global layout_done

layout_done:

    b layout_done

.ltorg

.size _start, . - _start

.section .note.GNU-stack,"",%progbits