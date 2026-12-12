ENTRY(Reset_Handler)

MEMORY
{
    FLASH (rx)  : ORIGIN = 0x00000000, LENGTH = 256K
    RAM   (rwx) : ORIGIN = 0x20000000, LENGTH = 64K
}

/* Stack starts at the very top of 64 KB SRAM and grows downward */
_estack = ORIGIN(RAM) + LENGTH(RAM);

SECTIONS
{
    .text :
    {
        KEEP(*(.isr_vector))   /* Vector table MUST sit at 0x00000000 */
        *(.text*)              /* C++ machine code */
        *(.rodata*)            /* Read-only constants */
        . = ALIGN(4);
        _etext = .;            /* End of Flash image (source for .data) */
    } > FLASH

    /* Initialized globals: stored in Flash, copied to RAM at startup */
    .data : AT (_etext)
    {
        . = ALIGN(4);
        _sdata = .;
        *(.data*)
        . = ALIGN(4);
        _edata = .;
    } > RAM

    /* Zero-initialized globals: cleared to 0 in RAM at startup */
    .bss :
    {
        . = ALIGN(4);
        _sbss = .;
        *(.bss*)
        *(COMMON)
        . = ALIGN(4);
        _ebss = .;
    } > RAM
}
