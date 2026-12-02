.text
.balign 4

.global asm_sum
.type asm_sum, %function

asm_sum:
    mov x2, #0

    cbz x1, .Lsum_done

.Lsum_loop:

    ldrsw x3, [x0], #4

    add x2, x2, x3

    subs x1, x1, #1

    b.ne .Lsum_loop

.Lsum_done:

    mov x0, x2

    ret

.size asm_sum, . - asm_sum

.global asm_max
.type asm_max, %function

asm_max:

    ldr w2, [x0], #4

    subs x1, x1, #1

    b.eq .Lmax_done

.Lmax_loop:

    ldr w3, [x0], #4

    cmp w3, w2

    csel w2, w3, w2, gt

    subs x1, x1, #1

    b.ne .Lmax_loop

.Lmax_done:

    mov w0, w2

    ret

.size asm_max, . - asm_max


.global asm_min
.type asm_min, %function

asm_min:

    ldr w2, [x0], #4

    subs x1, x1, #1

    b.eq .Lmin_done

.Lmin_loop:

    ldr w3, [x0], #4

    cmp w3, w2

    csel w2, w3, w2, lt

    subs x1, x1, #1

    b.ne .Lmin_loop

.Lmin_done:

    mov w0, w2

    ret

.size asm_min, . - asm_min



.global asm_abnormal_bitmap
.type asm_abnormal_bitmap, %function

asm_abnormal_bitmap:

    mov w3, #0
    mov w4, #0

    cbz x1, .Lbitmap_done

.Lbitmap_loop:

    ldr w5, [x0], #4

    cmp w5, w2

    b.le .Lbitmap_next

    mov w6, #1

    lsl w6, w6, w4

    orr w3, w3, w6

.Lbitmap_next:

    add w4, w4, #1

    subs x1, x1, #1

    b.ne .Lbitmap_loop

.Lbitmap_done:

    mov w0, w3

    ret

.size asm_abnormal_bitmap, . - asm_abnormal_bitmap



.global asm_range
.type asm_range, %function

asm_range:

    .cfi_startproc

    stp x29, x30, [sp, #-48]!

    .cfi_def_cfa_offset 48
    .cfi_offset 29, -48
    .cfi_offset 30, -40

    mov x29, sp

    stp x19, x20, [sp, #16]

    .cfi_offset 19, -32
    .cfi_offset 20, -24

    str x21, [sp, #32]

    .cfi_offset 21, -16

    // 保存原始参数
    mov x19, x0
    mov x20, x1

    // 第一次调用
    bl asm_max

    // 保存最大值
    sxtw x21, w0

    // 恢复参数
    mov x0, x19
    mov x1, x20

    // 第二次调用
    bl asm_min

    // 最大值 - 最小值
    sxtw x0, w0

    sub x0, x21, x0

    // 恢复被调用者保存寄存器
    ldr x21, [sp, #32]

    .cfi_restore 21

    ldp x19, x20, [sp, #16]

    .cfi_restore 19
    .cfi_restore 20

    ldp x29, x30, [sp], #48

    .cfi_restore 29
    .cfi_restore 30
    .cfi_def_cfa_offset 0

    ret

    .cfi_endproc

.size asm_range, . - asm_range

.section .note.GNU-stack,"",%progbits