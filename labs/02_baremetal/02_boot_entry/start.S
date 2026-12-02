.section .text.boot, "ax"

.balign 4

.global _start
.type _start, %function

_start:

    // 1. 基础寄存器运算
    mov x0, #10
    mov x1, #20
    add x2, x0, x1

    // 2. 读取当前异常级别
    mrs x3, CurrentEL
    lsr x3, x3, #2

    // 3. 构造 RAM 测试地址
    movz x4, #0x4020, lsl #16

    // 4. 向 RAM 写入结果
    str x2, [x4]

    // 5. 从 RAM 读取结果
    ldr x5, [x4]

    // 6. 比较写入与读取的结果
    cmp x2, x5
    b.ne .Lerror

.global boot_success

boot_success:

    mov x6, #1

.Lsuccess_loop:

    b .Lsuccess_loop


.Lerror:

    mov x6, #0

.Lerror_loop:

    b .Lerror_loop

.size _start, . - _start

.section .note.GNU-stack,"",%progbits