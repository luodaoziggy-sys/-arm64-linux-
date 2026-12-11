.section .text.vectors,"ax"
.balign 2048
.global exception_vectors
exception_vectors:
    .rept 16
        b exception_capture
        .balign 128
    .endr
.global exception_vectors_end
exception_vectors_end:

.section .text,"ax"
.balign 4
.global exception_init
.type exception_init,%function
exception_init:
    ldr x0, =exception_vectors
    msr VBAR_EL1, x0
    isb
    ret
.size exception_init, .-exception_init

.global trigger_sync_exception
.type trigger_sync_exception,%function
trigger_sync_exception:
.global exception_trigger_instruction
exception_trigger_instruction:
    svc #0x42
    ret
.size trigger_sync_exception, .-trigger_sync_exception

.global exception_capture
.type exception_capture,%function
exception_capture:
    mrs x19, ESR_EL1
    mrs x20, ELR_EL1
    mrs x21, FAR_EL1
    mrs x22, SPSR_EL1
    mrs x23, CurrentEL
.global exception_halt
exception_halt:
    b exception_halt
.size exception_capture, .-exception_capture
.ltorg
.section .note.GNU-stack,"",%progbits
