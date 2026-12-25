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
#ifdef LOKI_EL3_UNIV_SMC_TAP
	b	loki_el3_trace_trampoline	/* +0x04 */
#endif

	.section .text, "ax"

loki_el3_sip_entry:
	/* bl2_ext zeroes the 64-byte EL3 state at install time, before BL31. */
#ifndef LOKI_EL3_UNIV_SMC_TAP
	mov	x8, #(LOKI_EL3_BL31_STATE_ADDR & 0xffff)
	movk	x8, #((LOKI_EL3_BL31_STATE_ADDR >> 16) & 0xffff), lsl #16
	/* Auto-init the tracer once, at the first SIP call after BL31 is up. */
	ldr	w9, [x8, #12]		/* state->flags */
	tbnz	w9, #31, .Lauto_init_done
	ldr	w9, [x8, #0]		/* state->trace_enabled */
	cbnz	w9, .Lauto_init_done
	stp	x29, x30, [sp, #-96]!
	mov	x29, sp
	stp	x0, x1, [sp, #16]
	stp	x2, x3, [sp, #32]
	stp	x4, x5, [sp, #48]
	stp	x6, x7, [sp, #64]
	bl	loki_el3_auto_init
	ldp	x0, x1, [sp, #16]
	ldp	x2, x3, [sp, #32]
	ldp	x4, x5, [sp, #48]
	ldp	x6, x7, [sp, #64]
	ldp	x29, x30, [sp], #96
	mov	x8, #(LOKI_EL3_BL31_STATE_ADDR & 0xffff)
	movk	x8, #((LOKI_EL3_BL31_STATE_ADDR >> 16) & 0xffff), lsl #16
.Lauto_init_done:
#endif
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
	b.ne	.Ltry_hyp_handoff
	mov	x8, #(LOKI_EL3_BL31_STATE_ADDR & 0xffff)
	movk	x8, #((LOKI_EL3_BL31_STATE_ADDR >> 16) & 0xffff), lsl #16
	ldr	w9, [x8, #56]
	cbnz	w9, .Lcheck_trace
	mov	w9, #1				/* LOKI_BOOT_STAGE_UBOOT */
	str	w9, [x8, #56]
	dmb	ishst
	b	.Lcheck_trace

	/*
	 * Stock LK is EL1h. Redirect its KERNEL_BOOT handoff so BL31 erets
	 * to the Loki EL2 hyp entry instead of the kernel entry at EL1h.
	 * The real entry/args are saved in the mapped ring tail page; the
	 * hyp drops to EL1h after taking ownership of EL2/RKP_NS. The stub
	 * only enables this for the stock-LK/Android path, never U-Boot.
	 */
.Ltry_hyp_handoff:
	cbz	x4, .Lcheck_trace
	mov	x8, #(LOKI_EL3_BL31_STATE_ADDR & 0xffff)
	movk	x8, #((LOKI_EL3_BL31_STATE_ADDR >> 16) & 0xffff), lsl #16
	ldr	w9, [x8, #0x48]		/* state->hyp_enabled */
	cbz	w9, .Lcheck_trace
	ldr	x9, [x8, #0x40]		/* state->hyp_entry */
	cbz	x9, .Lcheck_trace
	mov	x10, #(LOKI_EL3_HYP_BOOT_INFO_PA & 0xffff)
	movk	x10, #((LOKI_EL3_HYP_BOOT_INFO_PA >> 16) & 0xffff), lsl #16
	mov	w11, #(LOKI_HYP_BOOT_MAGIC & 0xffff)
	movk	w11, #((LOKI_HYP_BOOT_MAGIC >> 16) & 0xffff), lsl #16
	str	w11, [x10, #0]
	str	wzr, [x10, #4]
	stp	x1, x2, [x10, #8]	/* real_entry, real_arg0 */
	stp	x3, x4, [x10, #24]	/* real_arg1, real_aarch64 */
	dmb	sy
	mov	x1, x9			/* redirect EL3->EL2 handoff */

.Lcheck_trace:
#ifdef LOKI_EL3_UNIV_SMC_TAP
	/* Universal tap logs after the stock handler; still resume stock SIP. */
	/* (fall through to .Lcall_stock_sip) */
#else
	/* Trace only once tracing is enabled AND the ring is mapped. */
	mov	x8, #(LOKI_EL3_BL31_STATE_ADDR & 0xffff)
	movk	x8, #((LOKI_EL3_BL31_STATE_ADDR >> 16) & 0xffff), lsl #16
	ldp	w9, w10, [x8]
	cbz	w9, .Lcall_stock_sip
	cbnz	w10, .Lwrap_trace_sip
#endif
.Lcall_stock_sip:
	.word	LOKI_EL3_BL31_EXPECT_SIP_ENTRY
	b	loki_bl31_sip_handler_resume

#ifndef LOKI_EL3_UNIV_SMC_TAP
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
			mov	x5, x19			/* handle: r0..r3 live in GP regs */
			bl	loki_el3_log_smc

	mov	x0, x20
	ldp	x19, x20, [sp, #16]
	ldp	x29, x30, [sp], #80
	ret
#endif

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

#ifdef LOKI_EL3_UNIV_SMC_TAP
/*
 * Replaces universal smc_handler64 `blr x15` dispatch. Captures Normal-World
 * and Secure-World/Trusted-OS SMCs: MediaTek SiP, Trustonic/tbase, PSCI, Arch.
 * Entry: w0=fid, x1..x4 args, x5=cookie, x6=handle, x7=flags (bit0=NS),
 * x15=stock handler. Auto-init the ring on the first universal SMC.
 */
loki_el3_trace_trampoline:
	mov	x9, #(LOKI_EL3_BL31_STATE_ADDR & 0xffff)
	movk	x9, #((LOKI_EL3_BL31_STATE_ADDR >> 16) & 0xffff), lsl #16
	ldr	w10, [x9, #12]
	tbnz	w10, #31, .Luniv_auto_done
	ldr	w10, [x9]
	cbnz	w10, .Luniv_auto_done
	stp	x29, x30, [sp, #-112]!
	mov	x29, sp
	stp	x0, x1, [sp, #16]
	stp	x2, x3, [sp, #32]
	stp	x4, x5, [sp, #48]
	stp	x6, x7, [sp, #64]
	str	x15, [sp, #80]
	bl	loki_el3_auto_init
	ldr	x15, [sp, #80]
	ldp	x6, x7, [sp, #64]
	ldp	x4, x5, [sp, #48]
	ldp	x2, x3, [sp, #32]
	ldp	x0, x1, [sp, #16]
	ldp	x29, x30, [sp], #112
	mov	x9, #(LOKI_EL3_BL31_STATE_ADDR & 0xffff)
	movk	x9, #((LOKI_EL3_BL31_STATE_ADDR >> 16) & 0xffff), lsl #16
.Luniv_auto_done:
	ldr	w10, [x9]
	cbz	w10, .Luniv_tail
	/* Never self-log Loki's internal control FID. */
	and	w9, w0, #0xbfffffff
	mov	w10, #(LOKI_EL3_SIP_FID32 & 0xffff)
	movk	w10, #((LOKI_EL3_SIP_FID32 >> 16) & 0xffff), lsl #16
	cmp	w9, w10
	b.eq	.Luniv_tail
	/* Secure-world Trusted-OS calls may longjmp; log those pre-call. */
	tbnz	w7, #0, .Luniv_post
	tbz	w0, #31, .Luniv_pre
	ubfx	w9, w0, #24, #6
	cmp	w9, #50
	b.lo	.Luniv_post
.Luniv_pre:
	stp	x29, x30, [sp, #-96]!
	stp	x0, x1, [sp, #16]
	stp	x2, x3, [sp, #32]
	stp	x4, x5, [sp, #48]
			stp	x6, x7, [sp, #64]
			str	x15, [sp, #80]
			mov	x5, xzr			/* pre-call: no return registers */
			mov	x6, x7
			orr	x6, x6, #0x100
			bl	loki_el3_log_smc_ex
	ldr	x15, [sp, #80]
	ldp	x6, x7, [sp, #64]
	ldp	x4, x5, [sp, #48]
	ldp	x2, x3, [sp, #32]
	ldp	x0, x1, [sp, #16]
	ldp	x29, x30, [sp], #96
.Luniv_tail:
	br	x15
.Luniv_post:
	stp	x29, x30, [sp, #-80]!
	stp	x19, x0, [sp, #16]
	stp	x1, x2, [sp, #32]
	stp	x3, x4, [sp, #48]
	stp	x6, x7, [sp, #64]
			blr	x15
			mov	x19, x0
			ldp	x9, x7, [sp, #64]
			mov	x5, x9			/* handle: r0..r3 live in GP regs */
			mov	x6, x7
			ldr	x0, [sp, #24]
			ldp	x1, x2, [sp, #32]
			ldp	x3, x4, [sp, #48]
			bl	loki_el3_log_smc_ex
	mov	x0, x19
	ldr	x19, [sp, #16]
	ldp	x29, x30, [sp], #80
	ret
#endif

	.global loki_atomic_inc_u64
loki_atomic_inc_u64:
1:
	ldaxr	x1, [x0]
	add	x2, x1, #1
	stlxr	w3, x2, [x0]
	cbnz	w3, 1b
	mov	x0, x1
	ret
