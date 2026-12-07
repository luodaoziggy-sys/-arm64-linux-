.section .text.boot, "ax"

.balign 4

.global _start
.type _start, %function

_start:

    // 检查异常级别

    mrs x0, CurrentEL
    lsr x0, x0, #2

    cmp x0, #1
    b.ne boot_error


    // 屏蔽 DAIF

    msr DAIFSet, #0xf


    // 初始化 SP

    msr SPSel, #1

    ldr x0, =__stack_top
    mov sp, x0

    mov x29, #0
    mov x30, #0


.global stack_initialized

stack_initialized:

    // 初始化 DATA

    ldr x0, =__data_load_start
    ldr x1, =__data_start
    ldr x2, =__data_end

    cmp x0, x1
    b.eq data_init_done


.Lcopy_data:

    cmp x1, x2
    b.hs data_init_done

    ldrb w3, [x0], #1
    strb w3, [x1], #1

    b .Lcopy_data


.global data_init_done

data_init_done:

    // 清零 BSS

    ldr x0, =__bss_start
    ldr x1, =__bss_end


.Lclear_bss:

    cmp x0, x1
    b.hs bss_init_done

    strb wzr, [x0], #1

    b .Lclear_bss


.global bss_init_done

bss_init_done:

    // 调用 C 语言入口

    bl kernel_main


.global kernel_returned

kernel_returned:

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