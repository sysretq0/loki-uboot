/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/stub/stub.ld — Linker script for the loader stub in the LK cave.
 *
 * Ported from original Loki payload/stage1/cave.ld.
 * Enforces cave capacity AND strictly 0-byte .data/.bss,
 * because stock LK maps the cave RX without zero-initializing BSS.
 */
ENTRY(loki_stub_entry)

SECTIONS
{
	. = 0xFFFF000050F1F240;

	.text : {
		*(.text.entry)
		*(.text .text.*)
	}

	.rodata : ALIGN(8) {
		*(.rodata .rodata.*)
	}

	.data : ALIGN(8) {
		*(.data .data.*)
	}

	.bss (NOLOAD) : ALIGN(8) {
		*(.bss .bss.*)
		*(COMMON)
	}

	_cave_end = .;
	ASSERT(loki_stub_entry == 0xFFFF000050F1F240,
	       "ERROR: loki_stub_entry drifted from cave address!")
	ASSERT(ADDR(.text) == 0xFFFF000050F1F240,
	       "ERROR: .text start drifted from cave address!")
	ASSERT(SIZEOF(.data) == 0,
	       "ERROR: stub must not contain mutable .data in RX memory!")
	ASSERT(SIZEOF(.bss) == 0,
	       "ERROR: stub must not contain .bss in RX memory!")
	ASSERT((_cave_end - 0xFFFF000050F1F240) <= 27552,
	       "ERROR: stub exceeds cave size!")

	/DISCARD/ : {
		*(.comment)
		*(.note*)
		*(.eh_frame*)
	}
}
