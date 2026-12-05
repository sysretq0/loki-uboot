/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Linker script for bl2_ext dead-code cave patcher.
 *
 * The bl2_ext hook is injected into a cave in the bl2_ext subpartition
 * (offset 0x16800, budget 5888 bytes). It runs in bl2_ext's address
 * space, where subpartition offsets are used as addresses (bl2_ext is
 * mapped at base 0 for this purpose). The stock target is the absolute
 * offset bl2_ext originally called (0x436c4), passed via --defsym.
 */
OUTPUT_ARCH(aarch64)
ENTRY(_start)

PROVIDE(loki_bl2_ext_stock_target = LOKI_CAVE_STOCK_TARGET);

SECTIONS {
	. = LOKI_CAVE_BASE;
	.text : {
		KEEP(*(.text.entry))
		*(.text*)
		*(.rodata*)
	}
	ASSERT((. - LOKI_CAVE_BASE) <= LOKI_CAVE_SIZE, "bl2_ext cave patcher exceeds cave budget")

	/DISCARD/ : {
		*(.comment)
		*(.note*)
		*(.eh_frame*)
	}
}
