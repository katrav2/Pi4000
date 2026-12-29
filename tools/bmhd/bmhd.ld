/* one block from address 0: code, constants, (read-only) data, end marker */
SECTIONS
{
    . = 0;
    .text   : { */stubs.o(.text) */net_stubs.o(.text)
                rtg_card_lo = .; */rtg_stubs.o(.text) */rtg.o(.text*) rtg_card_hi = .;
                *(.text*) }
    .rodata : { *(.rodata*) }
    .data   : { *(.data*) }
    .bss    : { *(.bss*) *(COMMON) }
    .endskip : { *(.endskip) }
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
