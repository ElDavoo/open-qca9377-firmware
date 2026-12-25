/* SPDX-License-Identifier: MIT */
/* Memory of the QCA9377 as used by our programs.
 * All code on the chip shares one literal base (LITBASE = 0x9bb001, set by the ROM), so our literals must lie in 0x980000-0x983fff,
 * after those of the ROM. The GNU linker takes the page of .lit4 plus 0x40000 as the base: therefore .lit4 starts in the ROM and has a gap. */
ENTRY(start)
SECTIONS
{
	.lit4 0x97b000 : { . = 0x5000; lit_start = .; *(.lit4 .lit4.* .literal .literal.*) }
	ASSERT(SIZEOF(.lit4) <= 0x9000, "too many literals")
	.text 0x984000 : { *(.text.start) *(.text .text.*) text_end = .; }
	.data 0x414800 : { KEEP(*(.data.first)) KEEP(*(.data.keep)) *(.rodata .rodata.*) *(.data .data.*) . = ALIGN(4); }
	.bss MAX(ADDR(.data) + SIZEOF(.data), 0x414800) (NOLOAD) : { . = ALIGN(16); bss_start = .; *(.bss .bss.* COMMON) . = ALIGN(16); bss_end = .; }
	/DISCARD/ : { *(.comment) *(.xtensa.info) *(.xt.*) *(.eh_frame) *(.note*) }
}
