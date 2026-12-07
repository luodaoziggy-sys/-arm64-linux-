.text

.balign 4


// =================================
// uint64_t asm_add(uint64_t a,
//                  uint64_t b)
// =================================

.global asm_add
.type asm_add, %function

asm_add:

    .cfi_startproc

    add x0, x0, x1

    ret

    .cfi_endproc

.size asm_add, . - asm_add


// =================================
// uint64_t asm_compute(uint64_t a,
//                      uint64_t b)
// =================================

.global asm_compute
.type asm_compute, %function

asm_compute:

    .cfi_startproc

    stp x29, x30, [sp, #-32]!

    .cfi_def_cfa_offset 32
    .cfi_offset 29, -32
    .cfi_offset 30, -24

    mov x29, sp

    str x19, [sp, #16]

    .cfi_offset 19, -16

    mov x19, x0

    bl asm_add

    add x0, x0, x19

    ldr x19, [sp, #16]

    .cfi_restore 19

    ldp x29, x30, [sp], #32

    .cfi_restore 29
    .cfi_restore 30

    .cfi_def_cfa_offset 0

    ret

    .cfi_endproc

.size asm_compute, . - asm_compute

.section .note.GNU-stack,"",%progbits