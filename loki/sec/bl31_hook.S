/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/sec/bl31_hook.S — Freestanding AArch64 EL3 BL31 hook entry stubs.
 *
 * Adapted from old Loki payload/sec/bl31_hook.S (WRAP_SIP_ENTRY path).
 *
 * The hook is installed by bl2_ext at BL31 load time (see
 * docs/loki-sec-design.md). bl2_ext patches BL31's SIP entry
 * (0x4820f880) with a B to loki_el3_sip_entry here (0x48220800).
 *
 * loki_el3_sip_entry:
 *   - Inits the EL3 state on first call (zeroes 64 bytes, sets init flag).
 *   - If the FID is Loki's private SiP FID (0x82000FF0), jumps to the
 *     ctrl trampoline, which calls loki_el3_ctrl_dispatch.
 *   - Marks U-Boot boot stage when 0xC2000115 targets U-Boot PA so Stage-2
 *     loading stays allowed during U-Boot and locks cleanly before Linux.
 *   - Otherwise, if tracing is enabled and the ring is mapped, calls the
 *     stock SIP handler and logs the SMC via loki_el3_log_smc.
 *
 * The hook must fit in the 2 KiB BL31 RX tail budget.
 */
#include "el3_abi.h"
#include "target_config.h"

	.extern loki_bl31_sip_handler_resume

	.section .text.vector, "ax"
	.global _start
_start:
	b	loki_el3_sip_entry		/* +0x00 */

	.section .text, "ax"

loki_el3_sip_entry:
	/* Init the EL3 state on first call. */
	mov	x8, #(LOKI_EL3_BL31_STATE_ADDR & 0xffff)
	movk	x8, #((LOKI_EL3_BL31_STATE_ADDR >> 16) & 0xffff), lsl #16
	/* Init the EL3 state on first call (init_done lives at +60). */
	ldr	w9, [x8, #60]
	cbnz	w9, .Lstate_ready
	stp	xzr, xzr, [x8, #0]
	stp	xzr, xzr, [x8, #16]
	stp	xzr, xzr, [x8, #32]
	stp	xzr, xzr, [x8, #48]
	mov	w9, #1
	str	w9, [x8, #60]
	dmb	ishst
.Lstate_ready:
	/* Is this Loki's private FID? Mask off bit 30 (32/64-bit flag). */
	and	w9, w0, #0xbfffffff
	mov	w8, #(LOKI_EL3_SIP_FID32 & 0xffff)
	movk	w8, #((LOKI_EL3_SIP_FID32 >> 16) & 0xffff), lsl #16
	cmp	w9, w8
	b.eq	loki_el3_ctrl_trampoline

	/*
	 * Detect loki-stub's handoff SMC (0xC2000115 -> U-Boot PA) while
	 * stock KERNEL_BOOTED_FLAG is still 0 so Stage-2 / FW_GATE stay
	 * unlocked inside U-Boot while stealth LK->Android locks immediately.
	 */
	mov	w8, #(LOKI_EL3_FID_KERNEL_BOOT32 & 0xffff)
	movk	w8, #((LOKI_EL3_FID_KERNEL_BOOT32 >> 16) & 0xffff), lsl #16
	cmp	w9, w8
	b.ne	.Lcheck_trace
	mov	x8, #(LOKI_EL3_BL31_KERNEL_BOOTED_FLAG & 0xffff)
	movk	x8, #((LOKI_EL3_BL31_KERNEL_BOOTED_FLAG >> 16) & 0xffff), lsl #16
	ldrb	w9, [x8]
	cbnz	w9, .Lcheck_trace
	mov	x8, #(LOKI_EL3_UBOOT_PHYS_BASE & 0xffff)
	movk	x8, #((LOKI_EL3_UBOOT_PHYS_BASE >> 16) & 0xffff), lsl #16
	cmp	x1, x8
	b.ne	.Lcheck_trace
	mov	x8, #(LOKI_EL3_BL31_STATE_ADDR & 0xffff)
	movk	x8, #((LOKI_EL3_BL31_STATE_ADDR >> 16) & 0xffff), lsl #16
	ldr	w9, [x8, #56]
	cbnz	w9, .Lcheck_trace
	mov	w9, #1				/* LOKI_BOOT_STAGE_UBOOT */
	str	w9, [x8, #56]
	dmb	ishst

.Lcheck_trace:
	/* Trace only once Stage-2 has enabled tracing AND mapped the ring. */
	mov	x8, #(LOKI_EL3_BL31_STATE_ADDR & 0xffff)
	movk	x8, #((LOKI_EL3_BL31_STATE_ADDR >> 16) & 0xffff), lsl #16
	ldp	w9, w10, [x8]
	cbz	w9, .Lcall_stock_sip
	cbnz	w10, .Lwrap_trace_sip
.Lcall_stock_sip:
	.word	LOKI_EL3_BL31_EXPECT_SIP_ENTRY
	b	loki_bl31_sip_handler_resume

.Lwrap_trace_sip:
	stp	x29, x30, [sp, #-80]!
	mov	x29, sp
	stp	x19, x20, [sp, #16]
	stp	x0,  x1,  [sp, #32]
	stp	x2,  x3,  [sp, #48]
	stp	x4,  x6,  [sp, #64]
	mov	x19, x6

	bl	.Lcall_stock_sip

	mov	x20, x0
	ldp	x0,  x1,  [sp, #32]
	ldp	x2,  x3,  [sp, #48]
	ldr	x4,       [sp, #64]
	ldp	x5,  x6,  [x19, #0]
	bl	loki_el3_log_smc

	mov	x0, x20
	ldp	x19, x20, [sp, #16]
	ldp	x29, x30, [sp], #80
	ret

loki_el3_ctrl_trampoline:
	stp	x29, x30, [sp, #-32]!
	stp	x19, xzr, [sp, #16]
	mov	x29, sp
	mov	x19, x6
	mov	x0, x1
	mov	x1, x2
	mov	x2, x3
	mov	x3, x4
	mov	x4, x19
	mov	x5, x7
	bl	loki_el3_ctrl_dispatch
	/* Return the TF-A rt_svc handle in x0, like old Loki.
	 * The dispatch writes the SMC return values into the
	 * handle (the cpu_context's GP registers, handle[0..3]).
	 * BL31 restores x0..x3 from the handle after the handler
	 * returns. If this returned out[0] (the magic) in x0
	 * instead, BL31 would treat the magic as a context
	 * pointer and restore garbage, so PING never answered. */
	mov	x0, x19
	ldp	x19, xzr, [sp, #16]
	ldp	x29, x30, [sp], #32
	ret

	.global loki_atomic_inc_u64
loki_atomic_inc_u64:
1:
	ldaxr	x1, [x0]
	add	x2, x1, #1
	stlxr	w3, x2, [x0]
	cbnz	w3, 1b
	mov	x0, x1
	ret
