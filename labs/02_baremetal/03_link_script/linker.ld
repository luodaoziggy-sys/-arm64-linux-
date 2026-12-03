OUTPUT_ARCH(aarch64)

ENTRY(_start)

MEMORY
{
    RAM (rwx) :
        ORIGIN = 0x40080000,
        LENGTH = 0x07F80000
}

PHDRS
{
    text PT_LOAD FLAGS(5);
    data PT_LOAD FLAGS(6);
}

SECTIONS
{
    . = ORIGIN(RAM);

    __image_start = .;

    /* =========================
       1. 代码段
       ========================= */

    .text ALIGN(16) :
    {
        __text_start = .;

        KEEP(*(.text.boot))

        *(.text)
        *(.text.*)

        __text_end = .;

    } > RAM :text


    /* =========================
       2. 只读数据段
       ========================= */

    .rodata ALIGN(16) :
    {
        __rodata_start = .;

        *(.rodata)
        *(.rodata.*)

        __rodata_end = .;

    } > RAM :text


    /* =========================
       3. 初始化数据段
       ========================= */

    .data ALIGN(0x1000) :
    {
        __data_start = .;

        *(.data)
        *(.data.*)

        . = ALIGN(8);

        __data_end = .;

    } > RAM :data

    __data_load_start = LOADADDR(.data);


    /* =========================
       4. BSS 段
       ========================= */

    .bss ALIGN(16) (NOLOAD) :
    {
        __bss_start = .;

        *(.bss)
        *(.bss.*)
        *(COMMON)

        . = ALIGN(8);

        __bss_end = .;

    } > RAM :data


    /* =========================
       5. 栈空间
       ========================= */

    .stack ALIGN(16) (NOLOAD) :
    {
        __stack_bottom = .;

        . += 64K;

        __stack_top = .;

    } > RAM :data


    /* =========================
       6. 程序内存边界
       ========================= */

    __image_end = .;

    __ram_end = ORIGIN(RAM) + LENGTH(RAM);

    __image_size = __image_end - __image_start;


    /* =========================
       7. 不需要的输入节
       ========================= */

    /DISCARD/ :
    {
        *(.comment)
        *(.note.GNU-stack)
        *(.eh_frame*)
    }


    /* =========================
       8. 链接时检查
       ========================= */

    ASSERT(
        __image_end <= __ram_end,
        "Error: image exceeds RAM"
    )

    ASSERT(
        (__stack_top & 15) == 0,
        "Error: stack is not 16-byte aligned"
    )
}