/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/sec/sec.ld — Linker script for Stage-2 EL3 extension (el3_ext.bin).
 */
OUTPUT_ARCH(aarch64)
ENTRY(_start)

SECTIONS {
	. = 0x48300000;
	.text : {
		KEEP(*(.text.header))
		*(.text*)
		*(.rodata*)
	}
	.data : ALIGN(8) {
		__data_start = .;
		*(.data*)
		__data_end = .;
	}
	_ext_end = .;
	ASSERT((_ext_end - 0x48300000) <= 0x40000, "el3_ext exceeds 256 KiB budget")

	.bss 0x48340000 (NOLOAD) : {
		_bss_start = .;
		*(.bss*)
		*(COMMON)
		_bss_end = .;
	}
	ASSERT((_bss_end - _bss_start) <= 0x10000, "el3_ext RW exceeds 64 KiB budget")

	/DISCARD/ : {
		*(.comment)
		*(.note*)
		*(.eh_frame*)
	}
}
