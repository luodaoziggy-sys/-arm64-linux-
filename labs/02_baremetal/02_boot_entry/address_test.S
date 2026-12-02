.text

.global _start

_start:

    // 加载 label 的绝对链接地址
    ldr x0, =label

    // 计算 label 的 PC 相对地址
    adr x1, label

    cmp x0, x1

    cset x2, eq

.Lloop:

    b .Lloop

.balign 4

label:

    .word 0x12345678

.ltorg

.section .note.GNU-stack,"",%progbits