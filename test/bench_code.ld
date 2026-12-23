/* Runs at 4, after the instruction that chooses the loop (emu/bench.c). */
SECTIONS
{
    . = 4;
    .text : { *(.text.first) *(.text*) *(.rodata*) }
    . = 0x20000000;
    .bss (NOLOAD) : { *(.bss*) *(COMMON) }
}
