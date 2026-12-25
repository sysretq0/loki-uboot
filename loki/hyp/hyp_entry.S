/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/hyp/hyp_entry.S - minimal MT6789 EL2 Loki hyp entry.
 *
 * Entered from BL31 ERET after the EL3 KERNEL_BOOT redirect. EL3 saved
 * the real kernel entry/args at LOKI_HYP_BOOT_INFO_PA. Hyp:
 *   - claims EL2 and RKP_NS,
 *   - increments a persistent boot counter in RKP_NS (survives warm
 *     reset and is not visible to the kernel linear map),
 *   - publishes hyp presence/heartbeat in the SMC ring header,
 *   - configures EL2 passthrough state for EL1,
 *   - drops to the real kernel at EL1h with the original args.
 *
 * This first cut is a passive EL2 owner: it does not install Stage-2
 * translation or trap SMCs yet. EL1 SMCs still go directly to EL3, so
 * tracing and firmware behavior remain unchanged.
 */
#include "hyp_config.h"

.macro mov_imm32 reg, val
	mov	\reg, #((\val) & 0xFFFF)
	movk	\reg, #(((\val) >> 16) & 0xFFFF), lsl #16
.endm

	.section .text.header, "ax"
	.global _start
_start:
	b	loki_hyp_primary_entry		/* +0x00: EL3 KERNEL_BOOT redirect */
	.word	LOKI_HYP_IMAGE_MAGIC		/* +0x04: "LKH2" */
	.word	LOKI_HYP_IMAGE_VERSION		/* +0x08 */
	.word	LOKI_HYP_CODE_BUDGET		/* +0x0C */

	.section .text, "ax"
loki_hyp_primary_entry:
	msr	daifset, #0xf
	isb

	/* Per-CPU EL2 stack (primary runs with CPU0 stack; 8 x 4 KiB
	 * reserved at 0xD0220000..0xD0228000 growing down). */
	mrs	x10, mpidr_el1
	lsr	x10, x10, #8
	and	x10, x10, #7
	mov_imm32 x11, LOKI_HYP_STACK_BASE
	add	x10, x10, #1
	add	x11, x11, x10, lsl #12
	mov	sp, x11

	/* Load the real kernel handoff saved by EL3. */
	mov_imm32 x12, LOKI_HYP_BOOT_INFO_PA
	ldr	w13, [x12, #0]
	mov_imm32 w14, LOKI_HYP_BOOT_MAGIC
	cmp	w13, w14
	b.ne	.Lhyp_bad_handoff
	ldr	x19, [x12, #8]		/* real_entry */
	ldr	x20, [x12, #16]		/* real_arg0 */
	ldr	x21, [x12, #24]		/* real_arg1 */
	ldr	x22, [x12, #32]		/* aarch64 flag */

	/* Persistent RKP_NS boot record: survive warm reset. */
	mov_imm32 x14, LOKI_HYP_PERSIST_PA
	ldr	w15, [x14, #0]
	mov_imm32 w16, LOKI_HYP_PERSIST_MAGIC
	cmp	w15, w16
	b.ne	.Lpersist_init
	ldr	w15, [x14, #4]
	mov	w16, #LOKI_HYP_PERSIST_VERSION
	cmp	w15, w16
	b.ne	.Lpersist_init
	ldr	w17, [x14, #8]
	add	w17, w17, #1
	b	.Lpersist_store

.Lpersist_init:
	mov	w17, #1
	mov_imm32 w15, LOKI_HYP_PERSIST_MAGIC
	str	w15, [x14, #0]
	mov	w15, #LOKI_HYP_PERSIST_VERSION
	str	w15, [x14, #4]

.Lpersist_store:
	str	w17, [x14, #8]		/* boot_count */
	mov_imm32 x15, LOKI_HYP_RING_PA
	ldr	w16, [x15, #24]		/* ring boot_id */
	str	w16, [x14, #12]
	mrs	x16, cntpct_el0
	str	x16, [x14, #16]
	str	x19, [x14, #24]		/* last real_entry */
	str	x20, [x14, #32]		/* last real_arg0 */
	str	x21, [x14, #40]		/* last real_arg1 */
	mov_imm32 x16, LOKI_HYP_BASE
	str	x16, [x14, #48]		/* last hyp entry */

	/* Publish presence/heartbeat in both ring headers. Fields are
	 * outside hdr_crc (bytes 0..31), so verify/CRC stay valid. */
	mov	w16, #1
	str	w16, [x15, #44]		/* hyp_present */
	str	w16, [x15, #48]		/* hyp_version */
	str	w17, [x15, #52]		/* hyp_heartbeat = boot_count */
	mov_imm32 x16, LOKI_HYP_CPU_STATE_PA
	str	x16, [x15, #72]		/* hyp_slot_pa */
	add	x15, x15, #0x10000	/* continuous ring header */
	mov	w16, #1
	str	w16, [x15, #44]		/* hyp_present */
	str	w16, [x15, #48]		/* hyp_version */
	str	w17, [x15, #52]		/* hyp_heartbeat = boot_count */
	mov_imm32 x16, LOKI_HYP_CPU_STATE_PA
	str	x16, [x15, #72]		/* hyp_slot_pa */
	dsb	sy
	isb

	/* Minimal EL2 passthrough setup for EL1. No Stage-2 (HCR_EL2.VM=0)
	 * and TSC=0: EL1 SMCs continue to go directly to EL3. */
	mov	x9, #3
	msr	cnthctl_el2, x9
	msr	cntvoff_el2, xzr
	mov_imm32 x9, 0x33ff
	msr	cptr_el2, x9
	mrs	x9, pmcr_el0
	ubfx	x9, x9, #11, #5
	msr	mdcr_el2, x9
	msr	hstr_el2, xzr

	/* Allow EL1 direct GICv3 ICC_*_EL1 sysreg access. */
	mrs	x9, S3_4_C12_C9_5	/* ICC_SRE_EL2 */
	orr	x9, x9, #1		/* SRE */
	orr	x9, x9, #8		/* Enable */
	msr	S3_4_C12_C9_5, x9
	msr	S3_4_C12_C11_0, xzr	/* ICH_HCR_EL2 = 0 */

	mrs	x9, midr_el1
	msr	vpidr_el2, x9
	mrs	x9, mpidr_el1
	msr	vmpidr_el2, x9

	/* Clean EL1 reset state (MMU/caches off). */
	mov_imm32 x9, 0x30D00800
	msr	sctlr_el1, x9
	isb

	/* RW=1, SWIO=1; VM=0, TSC=0. Do NOT set VM (bit0): hyp has no
	 * Stage-2 page tables, so VM=1 makes the kernel's first EL1
	 * fetch fault into EL2 and watchdog-reset. */
	mov_imm32 x9, 0x80000002
	msr	hcr_el2, x9
	isb

	/* Drop to the real kernel at EL1h with original boot args. */
	msr	elr_el2, x19
	mov	x9, #0x3C5
	msr	spsr_el2, x9
	mov	x0, x20
	mov	x1, x21
	mov	x2, xzr
	mov	x3, xzr
	mov	x4, xzr
	dsb	sy
	isb
	eret

.Lhyp_bad_handoff:
	/* Should be unreachable: the EL3 hook only redirects after writing
	 * a valid LKHP record. Fail closed instead of jumping anywhere. */
	wfi
	b	.Lhyp_bad_handoff

	.section .rodata, "a"
	.balign 8
