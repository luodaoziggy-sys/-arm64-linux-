.text
.balign 4

// ========================================
// C 调用汇编函数
// int asm_add(int a, int b)
// ========================================

.global asm_add
.type asm_add, %function

asm_add:
    .cfi_startproc

    add w0, w0, w1
    ret

    .cfi_endproc

.size asm_add, . - asm_add


// ========================================
// 汇编调用 C 函数
// int asm_call_c(int a, int b)
// ========================================

.balign 4

.global asm_call_c
.type asm_call_c, %function

asm_call_c:
    .cfi_startproc

    stp x29, x30, [sp, #-16]!

    .cfi_def_cfa_offset 16
    .cfi_offset 29, -16
    .cfi_offset 30, -8

    mov x29, sp

    bl c_multiply

    ldp x29, x30, [sp], #16

    .cfi_restore 29
    .cfi_restore 30
    .cfi_def_cfa_offset 0

    ret

    .cfi_endproc

.size asm_call_c, . - asm_call_c


// ========================================
// 保存 X19，实现 a * b + a
// int asm_multiply_add(int a, int b)
// ========================================

.balign 4

.global asm_multiply_add
.type asm_multiply_add, %function

asm_multiply_add:
    .cfi_startproc

    stp x29, x30, [sp, #-32]!

    .cfi_def_cfa_offset 32
    .cfi_offset 29, -32
    .cfi_offset 30, -24

    mov x29, sp

    str x19, [sp, #16]

    .cfi_offset 19, -16

    mov w19, w0

    bl c_multiply

    add w0, w0, w19

    ldr x19, [sp, #16]

    .cfi_restore 19

    ldp x29, x30, [sp], #32

    .cfi_restore 29
    .cfi_restore 30
    .cfi_def_cfa_offset 0

    ret

    .cfi_endproc

.size asm_multiply_add, . - asm_multiply_add


.section .note.GNU-stack,"",%progbits