ENTRY(_start)
__stack_size = 2048;
MEMORY
{
    FLASH (rx) : ORIGIN = 0x00000000, LENGTH = 128K
    RAM (xrw) : ORIGIN = 0x20000000, LENGTH = 32K
}
SECTIONS
{
    .init : { KEEP(*(.init)) } > FLASH
    .vector ALIGN(1024) : { KEEP(*(.vector)) } > FLASH
    .text :
    {
        *(.text .text.*)
        *(.rodata .rodata.*)
        . = ALIGN(4);
    } > FLASH
    .data :
    {
        . = ALIGN(4);
        _data_vma = .;
        *(.data .data.*)
        __global_pointer$ = . + 0x800;
        *(.sdata .sdata.* .srodata .srodata.*)
        . = ALIGN(4);
        _edata = .;
    } > RAM AT > FLASH
    _data_lma = LOADADDR(.data);
    .bss (NOLOAD) :
    {
        . = ALIGN(4);
        _sbss = .;
        *(.sbss .sbss.* .bss .bss.* COMMON)
        . = ALIGN(4);
        _ebss = .;
    } > RAM
    .stack ORIGIN(RAM) + LENGTH(RAM) - __stack_size (NOLOAD) :
    {
        _susrstack = .;
        . += __stack_size;
        _eusrstack = .;
    } > RAM
    ASSERT(_ebss <= _susrstack, "RAM overflow")
}
