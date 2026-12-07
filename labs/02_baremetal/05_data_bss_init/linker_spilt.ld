OUTPUT_ARCH(aarch64)

ENTRY(_start)

MEMORY
{
    IMAGE (rx) :
        ORIGIN = 0x40080000,
        LENGTH = 512K

    WORK_RAM (rw) :
        ORIGIN = 0x40100000,
        LENGTH = 127M
}

PHDRS
{
    text PT_LOAD FLAGS(5);
    data PT_LOAD FLAGS(6);
}

SECTIONS
{
    . = ORIGIN(IMAGE);

    __image_start = .;


    .text ALIGN(16) :
    {
        __text_start = .;

        KEEP(*(.text.boot))

        *(.text)
        *(.text.*)

        __text_end = .;

    } > IMAGE :text


    .rodata ALIGN(16) :
    {
        __rodata_start = .;

        *(.rodata)
        *(.rodata.*)

        . = ALIGN(16);

        __rodata_end = .;

    } > IMAGE :text


    .data ORIGIN(WORK_RAM) :
    {
        __data_start = .;

        *(.data)
        *(.data.*)

        . = ALIGN(8);

        __data_end = .;

    } > WORK_RAM AT> IMAGE :data

    __data_load_start = LOADADDR(.data);

    __data_load_end =
        LOADADDR(.data) + SIZEOF(.data);


    .bss ALIGN(16) (NOLOAD) :
    {
        __bss_start = .;

        *(.bss)
        *(.bss.*)
        *(COMMON)

        . = ALIGN(8);

        __bss_end = .;

    } > WORK_RAM :NONE


    .stack ALIGN(16) (NOLOAD) :
    {
        __stack_bottom = .;

        . += 64K;

        __stack_top = .;

    } > WORK_RAM :NONE


    __image_end = __data_load_end;

    __runtime_end = __stack_top;


    /DISCARD/ :
    {
        *(.comment)
        *(.note.GNU-stack)
        *(.eh_frame*)
    }


    ASSERT(
        __data_load_start != __data_start,
        "DATA LMA and VMA must differ"
    )

    ASSERT(
        __data_load_end <= ORIGIN(IMAGE) + LENGTH(IMAGE),
        "Initial data exceeds IMAGE"
    )

    ASSERT(
        __runtime_end <=
        ORIGIN(WORK_RAM) + LENGTH(WORK_RAM),
        "Runtime data exceeds RAM"
    )

    ASSERT(
        (__stack_top & 15) == 0,
        "Stack top is not aligned"
    )
}