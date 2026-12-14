#include "exception.h"

.macro SAVE_CONTEXT
    sub sp, sp, #TF_SIZE
    stp x0, x1, [sp, #0]
    stp x2, x3, [sp, #16]
    stp x4, x5, [sp, #32]
    stp x6, x7, [sp, #48]
    stp x8, x9, [sp, #64]
    stp x10, x11, [sp, #80]
    stp x12, x13, [sp, #96]
    stp x14, x15, [sp, #112]
    stp x16, x17, [sp, #128]
    stp x18, x19, [sp, #144]
    stp x20, x21, [sp, #160]
    stp x22, x23, [sp, #176]
    stp x24, x25, [sp, #192]
    stp x26, x27, [sp, #208]
    stp x28, x29, [sp, #224]
    str x30, [sp, #240]
    add x9, sp, #TF_SIZE
    str x9, [sp, #TF_SP]
    mrs x9, ELR_EL1
    mrs x10, SPSR_EL1
    stp x9, x10, [sp, #TF_ELR]
    mrs x9, ESR_EL1
    mrs x10, FAR_EL1
    stp x9, x10, [sp, #TF_ESR]
.endm

.macro RESTORE_CONTEXT
    ldp x9, x10, [sp, #TF_ELR]
    msr ELR_EL1, x9
    msr SPSR_EL1, x10
    ldp x0, x1, [sp, #0]
    ldp x2, x3, [sp, #16]
    ldp x4, x5, [sp, #32]
    ldp x6, x7, [sp, #48]
    ldp x8, x9, [sp, #64]
    ldp x10, x11, [sp, #80]
    ldp x12, x13, [sp, #96]
    ldp x14, x15, [sp, #112]
    ldp x16, x17, [sp, #128]
    ldp x18, x19, [sp, #144]
    ldp x20, x21, [sp, #160]
    ldp x22, x23, [sp, #176]
    ldp x24, x25, [sp, #192]
    ldp x26, x27, [sp, #208]
    ldp x28, x29, [sp, #224]
    ldr x30, [sp, #240]
    add sp, sp, #TF_SIZE
.endm

.macro VECTOR target
    b \target
    .balign 128
.endm

.section .text.vectors, "ax"
.balign 2048
.global exception_vectors
exception_vectors:
    /* Current EL with SP0 */
    VECTOR exception_capture
    VECTOR exception_capture
    VECTOR exception_capture
    VECTOR exception_capture
    /* Current EL with SPx */
    VECTOR sync_entry
    VECTOR irq_entry
    VECTOR exception_capture
    VECTOR exception_capture
    /* Lower EL AArch64 */
    VECTOR exception_capture
    VECTOR exception_capture
    VECTOR exception_capture
    VECTOR exception_capture
    /* Lower EL AArch32 */
    VECTOR exception_capture
    VECTOR exception_capture
    VECTOR exception_capture
    VECTOR exception_capture
.global exception_vectors_end
exception_vectors_end:

.section .text, "ax"
.balign 4
.global sync_entry
sync_entry:
    SAVE_CONTEXT
    mov x0, sp
    bl sync_handler
    RESTORE_CONTEXT
.global sync_eret
sync_eret:
    eret

.global irq_entry
irq_entry:
    SAVE_CONTEXT
    mov x0, sp
    bl irq_handler
    RESTORE_CONTEXT
    eret

.global exception_init
.type exception_init, %function
exception_init:
    ldr x0, =exception_vectors
    msr VBAR_EL1, x0
    isb
    ret
.size exception_init, . - exception_init

.global trigger_sync_exception
.type trigger_sync_exception, %function
trigger_sync_exception:
.global exception_trigger_instruction
exception_trigger_instruction:
    svc #0x42
    ret
.size trigger_sync_exception, . - trigger_sync_exception

.global exception_self_test
.type exception_self_test, %function
exception_self_test:
    mov x0, #10
    mov x1, #20
    mov x9, #30
.global exception_test_svc
exception_test_svc:
    svc #0x42
.global exception_test_resume
exception_test_resume:
    add x0, x0, x1
    add x0, x0, x9
    ret
.size exception_self_test, . - exception_self_test

.global exception_capture
exception_capture:
    mrs x19, ESR_EL1
    mrs x20, ELR_EL1
    mrs x21, FAR_EL1
    mrs x22, SPSR_EL1
    mrs x23, CurrentEL
.global exception_halt
exception_halt:
    b exception_halt
.ltorg
.section .note.GNU-stack, "", %progbits
