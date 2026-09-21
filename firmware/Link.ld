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
        /* RISC-V 小数据节：GCC 默认把 <=8 字节的 const 数组（如 CMSIS-DAP 的
           DAP_FW_Ver、USB 描述符 MyLangDescr）收进 .sdata2。必须显式并入 flash，
           否则它会成为"孤儿节"被 ld 塞到 .text 尾部，而 6 字节的 DAP_FW_Ver 会把
           紧随其后的 .data 载地址挤成非 4 字节对齐；startup_ch32v20x_D8W.S 的
           .data 拷贝循环是 lw/sw 4 字节步进，对 flash 做非对齐字读取会让
           CH32V208 在 csrw mtvec 之前就陷入异常，USB 完全静默。 */
        *(.sdata2 .sdata2.*)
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
    ASSERT(_ebss <= _susrstack, "RAM overflow")
    /* .data 由 startup 的 lw/sw 循环按 4 字节步进从 flash 拷贝，载地址必须 4 对齐 */
    ASSERT((_data_lma & 3) == 0, ".data load address is not 4-byte aligned")
}
