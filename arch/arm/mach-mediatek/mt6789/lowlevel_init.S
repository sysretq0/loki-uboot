/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Low-level boot parameter capture for MediaTek MT6789.
 *
 * Stash the active framebuffer physical address passed in x0 by an earlier
 * bootloader stage in .data so BSS zeroing does not wipe it before
 * board_fix_fdt() runs.
 */

#include <linux/linkage.h>

.section .data
.align 2
.globl mt6789_boot_fb
mt6789_boot_fb:
	.word	0

.section .text
ENTRY(save_boot_params)
	adrp	x9, mt6789_boot_fb
	add	x9, x9, :lo12:mt6789_boot_fb
	str	w0, [x9]
	b	save_boot_params_ret
ENDPROC(save_boot_params)
