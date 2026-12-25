/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/hyp/hyp.ld - Linker script for the EL2 Loki hyp image.
 * Linked at RKP_NS 0xD0200000, max 128 KiB. No mutable .data/.bss:
 * all runtime state is in fixed RKP_NS/ring addresses.
 */
OUTPUT_ARCH(aarch64)
ENTRY(_start)

SECTIONS
{
	. = 0xD0200000;
	.text : {
		KEEP(*(.text.header))
		*(.text .text.*)
		*(.rodata .rodata.*)
	}
	_hyp_end = .;
	ASSERT((_hyp_end - 0xD0200000) <= 0x20000, "loki_hyp exceeds 128 KiB budget")

	/DISCARD/ : {
		*(.comment)
		*(.note*)
		*(.eh_frame*)
	}
}
