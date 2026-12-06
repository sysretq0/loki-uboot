/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/sec/bl31_hook.ld — Linker script for the EL3 BL31 Stage-1 hook.
 *
 * The hook is a freestanding blob. It is loaded by bl2_ext into BL31's
 * RX tail at 0x48220800 (LOKI_EL3_BL31_OFF_HOOK_DST). It must fit in
 * the 2 KiB budget (LOKI_EL3_BL31_HOOK_BUDGET).
 *
 * loki_bl31_sip_handler_resume is the address to jump back to after
 * executing the original SIP entry instruction. It is the instruction
 * right after the SIP entry prologue (0x4820f884).
 */
ENTRY(_start)

SECTIONS {
	. = 0x48220800;
	.text : {
		KEEP(*(.text.vector))
		*(.text*)
	}
	.rodata : {
		*(.rodata*)
	}
	_hook_end = .;
	ASSERT((_hook_end - 0x48220800) <= 0x800, "loki-sec-hook exceeds 2 KiB budget")
	/* No .data, no .bss. The hook is stateless except for the EL3
	 * state struct, which lives at LOKI_EL3_BL31_STATE_ADDR (0x48230800),
	 * zeroed by bl2_ext at install time. */
	/DISCARD/ : {
		*(.note*)
		*(.comment)
		*(.eh_frame*)
	}
}

loki_bl31_sip_handler_resume = 0x4820f884;
