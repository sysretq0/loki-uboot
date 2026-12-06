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
 *   - Otherwise, if tracing is enabled, calls the stock SIP handler
 *     and then logs the SMC (FID, args, return values) via
 *     loki_el3_log_smc. If tracing is off, calls the stock handler
 *     directly with no logging.
 *
 * Only the SIP entry is patched in this version. That captures the
 * SiP firmware loading SMCs (SCP 0xC200040F, SPM 0x82000410, modem
 * 0xC200040B) and any other SiP SMCs, from both normal world and
 * secure world (the NS flag in the record distinguishes them).
 * The universal tap (patching smc_handler64 to capture PSCI and all
 * other SMCs) is a later enhancement, not implemented here.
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
	/* The init flag lives just before the state; use the state word
	 * itself as the flag: if the whole state is zero, init it.
	 * Simpler: always check a dedicated flag word at state + 56. */
	ldr	w9, [x8, #56]
	cbnz	w9, .Lstate_ready
	stp	xzr, xzr, [x8, #0]
	stp	xzr, xzr, [x8, #16]
	stp	xzr, xzr, [x8, #32]
	stp	xzr, xzr, [x8, #48]
	mov	w9, #1
	str	w9, [x8, #56]
#ifdef LOKI_EL3_TRACE_ON_BOOT
	/* Trace on boot: enable tracing from the first SIP call,
	 * before U-Boot runs. The ring is mapped lazily by
	 * loki_el3_log_smc on the first SMC that needs logging.
	 * This proves the hook works independently of U-Boot. */
	mov	w9, #1
	str	w9, [x8, #0]
#endif
	dmb	ishst
.Lstate_ready:
	/* Is this Loki's private FID? Mask off bit 30 (32/64-bit flag). */
	and	w9, w0, #0xbfffffff
	mov	w8, #(LOKI_EL3_SIP_FID32 & 0xffff)
	movk	w8, #((LOKI_EL3_SIP_FID32 >> 16) & 0xffff), lsl #16
	cmp	w9, w8
	b.eq	loki_el3_ctrl_trampoline

	/* Not Loki's FID. If tracing is on, wrap the stock call and log. */
	mov	x8, #(LOKI_EL3_BL31_STATE_ADDR & 0xffff)
	movk	x8, #((LOKI_EL3_BL31_STATE_ADDR >> 16) & 0xffff), lsl #16
	ldr	w9, [x8]
	cbnz	w9, .Lwrap_trace_sip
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
