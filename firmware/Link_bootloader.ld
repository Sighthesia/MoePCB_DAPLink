ENTRY(_start)

__stack_size = 2048;
PROVIDE(_stack_size = __stack_size);

/* MoePCB 16 KiB Bootloader linker script (CH32V208WBU6):
 * - FLASH: 0x00000000 .. 0x00003FFF (16 KiB)
 * - RAM:   0x20000000 .. 0x2000FFEF (64 KiB - 16 B; top 16 B is boot mailbox)
 */
MEMORY
{
    FLASH (rx) : ORIGIN = 0x00000000, LENGTH = 16K
    RAM (xrw)  : ORIGIN = 0x20000000, LENGTH = 64K - 16
}

SECTIONS
{
    .init :
    {
        _sinit = .;
        . = ALIGN(4);
        KEEP(*(SORT_NONE(.init)))
        . = ALIGN(4);
        _einit = .;
    } > FLASH AT > FLASH

    .vector :
    {
        . = ALIGN(1024);
        KEEP(*(.vector))
        . = ALIGN(64);
        KEEP(*(SORT_NONE(.handle_reset)))
    } > FLASH AT > FLASH

    .text :
    {
        . = ALIGN(4);
        *(.text .text.*)
        *(.sdata2 .sdata2.*)
        *(.rodata .rodata.*)
        *(.gnu.linkonce.t.*)
        . = ALIGN(4);
    } > FLASH AT > FLASH

    .data :
    {
        . = ALIGN(4);
        _data_vma = .;
        *(.data .data.*)
        . = ALIGN(8);
        PROVIDE(__global_pointer$ = . + 0x800);
        *(.sdata .sdata.*)
        *(.srodata .srodata.*)
        . = ALIGN(4);
        _edata = .;
    } > RAM AT > FLASH

    _data_lma = LOADADDR(.data);

    .bss (NOLOAD) :
    {
        . = ALIGN(4);
        _sbss = .;
        *(.sbss .sbss.* .sbss2 .sbss2.* .bss .bss.* COMMON)
        . = ALIGN(4);
        _ebss = .;
    } > RAM

    .stack ORIGIN(RAM) + LENGTH(RAM) - __stack_size (NOLOAD) :
    {
        _susrstack = .;
        . += __stack_size;
        _eusrstack = .;
    } > RAM

    ASSERT(_ebss <= _susrstack, "Bootloader RAM overflow")
    ASSERT((_data_lma & 3) == 0, ".data load address is not 4-byte aligned")
    ASSERT((_data_lma + (_edata - _data_vma)) <= (ORIGIN(FLASH) + LENGTH(FLASH)),
           "Bootloader exceeds 16 KiB")
}
