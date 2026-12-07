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

    .text ALIGN(16) :
    {
        __text_start = .;

        KEEP(*(.text.boot))

        *(.text)
        *(.text.*)

        __text_end = .;

    } > RAM :text


    .rodata ALIGN(16) :
    {
        __rodata_start = .;

        *(.rodata)
        *(.rodata.*)

        __rodata_end = .;

    } > RAM :text


    .eh_frame ALIGN(8) :
    {
        KEEP(*(.eh_frame))
        KEEP(*(.eh_frame.*))

    } > RAM :text


    .data ALIGN(0x1000) :
    {
        __data_start = .;

        *(.data)
        *(.data.*)

        . = ALIGN(8);

        __data_end = .;

    } > RAM :data

    __data_load_start = LOADADDR(.data);


    .bss ALIGN(16) (NOLOAD) :
    {
        __bss_start = .;

        *(.bss)
        *(.bss.*)
        *(COMMON)

        . = ALIGN(8);

        __bss_end = .;

    } > RAM :data


    .stack ALIGN(16) (NOLOAD) :
    {
        __stack_bottom = .;

        . += 64K;

        __stack_top = .;

    } > RAM :data


    __image_end = .;

    __ram_end = ORIGIN(RAM) + LENGTH(RAM);

    __image_size = __image_end - __image_start;


    /DISCARD/ :
    {
        *(.comment)
        *(.note.GNU-stack)
    }


    ASSERT(
        __image_end <= __ram_end,
        "Image exceeds RAM"
    )

    ASSERT(
        (__stack_top & 15) == 0,
        "Stack top is not aligned"
    )

    ASSERT(
        __stack_top - __stack_bottom == 64K,
        "Incorrect stack size"
    )
}