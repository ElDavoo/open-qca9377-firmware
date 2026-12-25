/* SPDX-License-Identifier: MIT */
/* The program lives in instruction RAM that the vendor's firmware leaves free (word accesses only); its literals in the gap after those of the firmware */
ENTRY(start)
SECTIONS
{
	.lit4 0x97b000 : { . = 0x8740; lit_start = .; *(.lit4 .lit4.* .literal .literal.*) }
	ASSERT(SIZEOF(.lit4) <= 0x8c00, "too many literals")
	.text 0xa02c00 : { *(.text.start) *(.text .text.*) }
	ASSERT(SIZEOF(.text) <= 0x400, "too long")
	.bad : { *(.rodata .rodata.* .data .data.* .bss .bss.* COMMON) }
	ASSERT(SIZEOF(.bad) == 0, "it cannot have variables")
	/DISCARD/ : { *(.comment) *(.xtensa.info) *(.xt.*) *(.eh_frame) *(.note*) }
}
