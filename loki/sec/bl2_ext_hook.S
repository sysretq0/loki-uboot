/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/sec/bl2_ext_hook.S — bl2_ext cave patcher for the EL3 hook.
 *
 * Adapted from old Loki payload/sec/bl2_ext_hook.S.
 *
 * bl2_ext runs before BL31, at EL3. It loads BL31 into memory.
 * This hook runs inside bl2_ext (injected into a dead-code cave in
 * the bl2_ext subpartition) when bl2_ext calls the stock target.
 * It patches the BL31 image in memory, before BL31 starts:
 *
 *   - Checks the BL31 SIP entry opcode matches the expected value.
 *     Fail-closed: if it does not match, do nothing.
 *   - Copies the BL31 hook blob into BL31's RX tail (offset 0x20800).
 *   - Zeroes the EL3 state (offset 0x30800).
 *   - Patches the SIP entry with a B to the hook.
 *   - Cleans the dcache, then branches to the stock target.
 *
 * Only the SIP entry is patched. The universal tap (SIP call site)
 * is not used by this hook, so it is not patched.
 *
 * The hook blob (loki-sec-hook.bin) is embedded via .incbin.
 * Total size must fit the bl2_ext cave budget (5888 bytes).
 *
 * Inputs (from bl2_ext, as old Loki):
 *   x0 = unused, x1 = BL31 image base (in bl2_ext's mapping).
 * The stock target is the address bl2_ext originally called.
 */
#include "el3_abi.h"
#include "target_config.h"

	.extern loki_bl2_ext_stock_target

	.section .text.entry, "ax"
	.global _start
_start:
	stp	x29, x30, [sp, #-32]!
	stp	x0, x1, [sp, #16]
	mov	x29, sp

	/* Check the SIP entry opcode. Fail closed if it does not match. */
	mov	x2, #(LOKI_EL3_BL31_OFF_SIP_ENTRY & 0xffff)
	movk	x2, #((LOKI_EL3_BL31_OFF_SIP_ENTRY >> 16) & 0xffff), lsl #16
	ldr	w3, [x1, x2]
	mov	w4, #(LOKI_EL3_BL31_EXPECT_SIP_ENTRY & 0xffff)
	movk	w4, #((LOKI_EL3_BL31_EXPECT_SIP_ENTRY >> 16) & 0xffff), lsl #16
	cmp	w3, w4
	b.ne	.Ldone

#ifdef LOKI_EL3_UNIV_SMC_TAP
	/* Fail-closed guard #2: universal smc_handler64 dispatch blr x15. */
	mov	x5, #(LOKI_EL3_BL31_OFF_SIP_CALL & 0xffff)
	movk	x5, #((LOKI_EL3_BL31_OFF_SIP_CALL >> 16) & 0xffff), lsl #16
	ldr	w3, [x1, x5]
	mov	w4, #(LOKI_EL3_BL31_EXPECT_SIP_CALL & 0xffff)
	movk	w4, #((LOKI_EL3_BL31_EXPECT_SIP_CALL >> 16) & 0xffff), lsl #16
	cmp	w3, w4
	b.ne	.Ldone
#endif

	/* Copy the hook blob into BL31's RX tail. */
	adr	x6, bl31_hook_blob_start
	adr	x7, bl31_hook_blob_end
	mov	x8, #(LOKI_EL3_BL31_OFF_HOOK_DST & 0xffff)
	movk	x8, #((LOKI_EL3_BL31_OFF_HOOK_DST >> 16) & 0xffff), lsl #16
	add	x8, x1, x8
1:
	cmp	x6, x7
	b.hs	2f
	ldr	w9, [x6], #4
	str	w9, [x8], #4
	b	1b
2:

	/* Zero the EL3 state. */
	mov	x8, #(LOKI_EL3_BL31_OFF_STATE & 0xffff)
	movk	x8, #((LOKI_EL3_BL31_OFF_STATE >> 16) & 0xffff), lsl #16
	add	x8, x1, x8
	stp	xzr, xzr, [x8, #0]
	stp	xzr, xzr, [x8, #16]
	stp	xzr, xzr, [x8, #32]
	stp	xzr, xzr, [x8, #48]
	stp	xzr, xzr, [x8, #64]

	/* Patch the SIP entry with a B to the hook. */
	mov	w4, #(LOKI_EL3_BL31_PATCH_SIP_ENTRY & 0xffff)
	movk	w4, #((LOKI_EL3_BL31_PATCH_SIP_ENTRY >> 16) & 0xffff), lsl #16
	str	w4, [x1, x2]

#ifdef LOKI_EL3_UNIV_SMC_TAP
	/* Patch universal smc_handler64 blr x15 with a BL to vector+0x04. */
	mov	w4, #(LOKI_EL3_BL31_PATCH_SIP_CALL & 0xffff)
	movk	w4, #((LOKI_EL3_BL31_PATCH_SIP_CALL >> 16) & 0xffff), lsl #16
	str	w4, [x1, x5]
	add	x9, x1, x5
	dc	cvac, x9
#endif

	/* Clean the patched SIP entry and the hook region. */
	add	x9, x1, x2
	dc	cvac, x9

	mov	x9, #(LOKI_EL3_BL31_OFF_HOOK_DST & 0xffff)
	movk	x9, #((LOKI_EL3_BL31_OFF_HOOK_DST >> 16) & 0xffff), lsl #16
	add	x9, x1, x9
	add	x10, x9, #LOKI_EL3_BL31_HOOK_BUDGET
3:
	dc	cvac, x9
	add	x9, x9, #64
	cmp	x9, x10
	b.lo	3b

	mov	x9, #(LOKI_EL3_BL31_OFF_STATE & 0xffff)
	movk	x9, #((LOKI_EL3_BL31_OFF_STATE >> 16) & 0xffff), lsl #16
	add	x9, x1, x9
	dc	cvac, x9

	dsb	sy
	isb

.Ldone:
	ldp	x0, x1, [sp, #16]
	ldp	x29, x30, [sp], #32
	b	loki_bl2_ext_stock_target

	.section .rodata.blob, "a"
	.balign 4
bl31_hook_blob_start:
	.incbin BL31_HOOK_BIN_PATH
	.balign 4
bl31_hook_blob_end:
