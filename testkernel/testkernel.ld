/* PS2CE test kernel: runs from KSEG0 at 0x80800000 (physical 8 MB). */

ENTRY(_start)

MEMORY
{
    ram (rwx) : ORIGIN = 0x80800000, LENGTH = 0x00100000
}

SECTIONS
{
    .text : {
        KEEP(*(.text.entry))
        *(.text .text.*)
    } > ram

    .rodata : ALIGN(16) {
        *(.rodata .rodata.* .rdata .rdata.*)
    } > ram

    .data : ALIGN(16) {
        *(.data .data.* .sdata .sdata.*)
    } > ram

    .bss (NOLOAD) : ALIGN(16) {
        _bss_start = .;
        *(.sbss .sbss.* .bss .bss.* .scommon COMMON)
        . = ALIGN(16);
        _bss_end = .;
    } > ram

    .stack (NOLOAD) : ALIGN(16) {
        . += 0x4000;
        _stack_top = .;
    } > ram

    /DISCARD/ : {
        *(.reginfo) *(.MIPS.abiflags) *(.MIPS.options) *(.pdr) *(.comment)
        *(.gnu.attributes) *(.mdebug.*) *(.gcc_compiled_long*)
    }
}
