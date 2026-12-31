ENTRY(_start)

__stack_size = 2048;
PROVIDE(_stack_size = __stack_size);

/* MoePCB Bootloader-hosted Application linker script (CH32V208WBU6):
 * - Bootloader: 0x00000000 .. 0x00003FFF (16 KiB)
 * - Slot A:     0x00004000 .. 0x0003BFFF (224 KiB) <- this image
 * - Slot B:     0x0003C000 .. 0x00073FFF (224 KiB, OTA staging)
 * - Reserved:   0x00074000 .. 0x00075FFF (8 KiB)
 * - OTA Meta:   0x00076000 .. 0x00076FFF (4 KiB)
 * - Config:     0x00077000 .. 0x00077FFF (4 KiB)
 * - RAM:        0x20004000 .. 0x2000FFEF (48 KiB - 16 B; top 16 B is boot mailbox)
 */
MEMORY
{
    FLASH (rx) : ORIGIN = 0x00004000, LENGTH = 224K
    RAM (xrw)  : ORIGIN = 0x20004000, LENGTH = 48K - 16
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

    .highcode :
    {
        . = ALIGN(4);
        *(.highcode)
        *(.highcode.*)
        . = ALIGN(4);
    } > FLASH AT > FLASH

    .text :
    {
        . = ALIGN(4);
        *(.text .text.*)
        *(.sdata2 .sdata2.*)
        *(.rodata .rodata.*)
        *(.glue_7)
        *(.glue_7t)
        *(.gnu.linkonce.t.*)
        . = ALIGN(4);
    } > FLASH AT > FLASH

    .fini :
    {
        KEEP(*(SORT_NONE(.fini)))
        . = ALIGN(4);
    } > FLASH AT > FLASH

    PROVIDE(_etext = .);
    PROVIDE(_eitcm = .);

    .preinit_array :
    {
        PROVIDE_HIDDEN(__preinit_array_start = .);
        KEEP(*(.preinit_array))
        PROVIDE_HIDDEN(__preinit_array_end = .);
    } > FLASH AT > FLASH

    .init_array :
    {
        PROVIDE_HIDDEN(__init_array_start = .);
        KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*) SORT_BY_INIT_PRIORITY(.ctors.*)))
        KEEP(*(.init_array EXCLUDE_FILE(*crtbegin.o *crtbegin?.o *crtend.o *crtend?.o) .ctors))
        PROVIDE_HIDDEN(__init_array_end = .);
    } > FLASH AT > FLASH

    .fini_array :
    {
        PROVIDE_HIDDEN(__fini_array_start = .);
        KEEP(*(SORT_BY_INIT_PRIORITY(.fini_array.*) SORT_BY_INIT_PRIORITY(.dtors.*)))
        KEEP(*(.fini_array EXCLUDE_FILE(*crtbegin.o *crtbegin?.o *crtend.o *crtend?.o) .dtors))
        PROVIDE_HIDDEN(__fini_array_end = .);
    } > FLASH AT > FLASH

    .ctors :
    {
        KEEP(*crtbegin.o(.ctors))
        KEEP(*crtbegin?.o(.ctors))
        KEEP(*(EXCLUDE_FILE(*crtend.o *crtend?.o) .ctors))
        KEEP(*(SORT(.ctors.*)))
        KEEP(*(.ctors))
    } > FLASH AT > FLASH

    .dtors :
    {
        KEEP(*crtbegin.o(.dtors))
        KEEP(*crtbegin?.o(.dtors))
        KEEP(*(EXCLUDE_FILE(*crtend.o *crtend?.o) .dtors))
        KEEP(*(SORT(.dtors.*)))
        KEEP(*(.dtors))
    } > FLASH AT > FLASH

    .data :
    {
        . = ALIGN(4);
        _data_vma = .;
        *(.gnu.linkonce.r.*)
        *(.data .data.*)
        *(.gnu.linkonce.d.*)
        . = ALIGN(8);
        PROVIDE(__global_pointer$ = . + 0x800);
        *(.sdata .sdata.*)
        *(.gnu.linkonce.s.*)
        *(.srodata.cst16)
        *(.srodata.cst8)
        *(.srodata.cst4)
        *(.srodata.cst2)
        *(.srodata .srodata.*)
        . = ALIGN(4);
        _edata = .;
    } > RAM AT > FLASH

    _data_lma = LOADADDR(.data);

    .bss (NOLOAD) :
    {
        . = ALIGN(4);
        _sbss = .;
        *(.sbss*)
        *(.gnu.linkonce.sb.*)
        *(.bss*)
        *(.gnu.linkonce.b.*)
        *(COMMON*)
        . = ALIGN(4);
        _ebss = .;
    } > RAM

    .noinit (NOLOAD) :
    {
        . = ALIGN(4);
        KEEP(*(.noinit))
        KEEP(*(.noinit.*))
        . = ALIGN(4);
        PROVIDE(_enoinit = .);
    } > RAM

    PROVIDE(_end = _ebss);
    PROVIDE(end = .);

    .stack ORIGIN(RAM) + LENGTH(RAM) - __stack_size (NOLOAD) :
    {
        PROVIDE(_heap_end = .);
        . = ALIGN(4);
        PROVIDE(_susrstack = .);
        . = . + __stack_size;
        PROVIDE(_eusrstack = .);
    } > RAM

    ASSERT((_data_lma + (_edata - _data_vma)) <= (ORIGIN(FLASH) + LENGTH(FLASH)),
           "Slot A application exceeds 224 KiB")
    ASSERT(_ebss <= _susrstack, "BLE application RAM overflow")
    ASSERT(_enoinit <= _susrstack, ".noinit overlaps the stack")
    ASSERT((_data_lma & 3) == 0, ".data load address is not 4-byte aligned")
}
