/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/stub/entry.S — Loader stub entry and MMU-off jump.
 *
 * Ported from original Loki payload/stage1/arch/arm64/entry.S.
 *
 * loki_stub_entry, at the cave address 0xFFFF000050F1F240:
 *   1. Call loki_stub_main(). It loads U-Boot, calls loki_entry().
 *   2. Return to stock LK. The link register still points at
 *      the instruction after the hijacked `bl` in bootstrap2().
 *   No target_init call: stock target_init is an empty `ret`
 *   stub. There is nothing to run, so the stub does not call it.
 *
 * arch_mmu_off_jump(), ported verbatim from the original:
 *   identity L1 PT in TTBR0, clear WXN, T0SZ=25, TLB invalidate,
 *   pivot to low physical addresses, clean+invalidate all D-cache
 *   levels, MMU and I-cache off, record 0xCAFE0002 in WDT_NONRST,
 *   then BL31 SiP MTK_SIP_KERNEL_BOOT_AARCH64 to EL2h, or direct
 *   jump if already EL2.
 */
.macro mov_imm32 reg, val
	mov	\reg, #((\val) & 0xFFFF)
	.if ((\val) >> 16) != 0
	movk	\reg, #((\val) >> 16), lsl #16
	.endif
.endm

	.section .text.entry, "ax"
	.global loki_stub_entry
loki_stub_entry:
	stp	x29, x30, [sp, #-32]!
	mov	x29, sp
	stp	x19, x20, [sp, #16]

	/* 1. Loader stub main: load U-Boot, call loki_entry() */
	bl	loki_stub_main

	/* 2. Resume stock LK normally */
	ldp	x19, x20, [sp, #16]
	ldp	x29, x30, [sp], #32
	ret

	.global arch_mmu_off_jump
	.type arch_mmu_off_jump, %function
arch_mmu_off_jump:
	msr	daifset, #0xf
	isb

	mov	x19, x0
	mov	x20, x2
	mov	x21, x3

	mrs	x3, CurrentEL
	ubfx	x3, x3, #2, #2
	cmp	x3, #2
	b.eq	.Lhand_el2

	msr	ttbr0_el1, x1
	isb

	mrs	x2, sctlr_el1
	bic	x2, x2, #(1 << 19)
	msr	sctlr_el1, x2
	isb

	mrs	x2, tcr_el1
	mov	w3, #0xFFFF
	bic	x2, x2, x3
	mov	w3, #0x3519
	orr	x2, x2, x3
	msr	tcr_el1, x2
	isb

	tlbi	vmalle1
	dsb	ish
	isb

	adr	x4, .Lphys_mmu_off
	uxtw	x4, w4
	br	x4

.Lhand_el2:
	msr	ttbr0_el2, x1
	isb

	mrs	x2, sctlr_el2
	bic	x2, x2, #(1 << 19)
	msr	sctlr_el2, x2
	isb

	tlbi	alle2
	dsb	ish
	isb

	adr	x4, .Lphys_mmu_off
	uxtw	x4, w4
	br	x4

.Lphys_mmu_off:
	mrs	x3, CurrentEL
	ubfx	x3, x3, #2, #2
	cmp	x3, #2
	b.eq	.Ldisable_c_el2

	mrs	x2, sctlr_el1
	bic	x2, x2, #(1 << 2)
	msr	sctlr_el1, x2
	isb
	b	.Lclean_inv_dcache_all

.Ldisable_c_el2:
	mrs	x2, sctlr_el2
	bic	x2, x2, #(1 << 2)
	msr	sctlr_el2, x2
	isb

.Lclean_inv_dcache_all:
	mrs	x0, clidr_el1
	ubfx	x3, x0, #24, #3
	cbz	x3, .Ldcache_done
	lsl	x3, x3, #1
	mov	x10, xzr

	mrs	x12, id_aa64mmfr2_el1
	ubfx	x12, x12, #20, #4

.Llevel_loop:
	add	x2, x10, x10, lsr #1
	lsr	x1, x0, x2
	and	x1, x1, #7
	cmp	x1, #2
	b.lt	.Lnext_level

	msr	csselr_el1, x10
	isb
	mrs	x1, ccsidr_el1
	and	x2, x1, #7
	add	x2, x2, #4

	cbnz	x12, .Lccsidr_ccidx
	ubfx	x4, x1, #3, #10
	ubfx	x7, x1, #13, #15
	b	.Lccsidr_ready
.Lccsidr_ccidx:
	ubfx	x4, x1, #3, #21
	ubfx	x7, x1, #32, #24
.Lccsidr_ready:
	clz	w5, w4

.Lway_loop:
	mov	x9, x7
.Lset_loop:
	lsl	x11, x4, x5
	orr	x11, x11, x10
	lsl	x6, x9, x2
	orr	x11, x11, x6
	dc	cisw, x11
	subs	x9, x9, #1
	b.ge	.Lset_loop
	subs	x4, x4, #1
	b.ge	.Lway_loop

.Lnext_level:
	add	x10, x10, #2
	cmp	x10, x3
	b.lt	.Llevel_loop

.Ldcache_done:
	mov	x10, xzr
	msr	csselr_el1, x10
	dsb	sy
	isb

	mrs	x3, CurrentEL
	ubfx	x3, x3, #2, #2
	cmp	x3, #2
	b.eq	.Loff_el2

	mrs	x2, sctlr_el1
	bic	x2, x2, #(1 << 0)
	bic	x2, x2, #(1 << 12)
	msr	sctlr_el1, x2
	isb

	tlbi	vmalle1
	dsb	sy
	isb
	ic	iallu
	dsb	sy
	isb
	b	.Ljump_target

.Loff_el2:
	mrs	x2, sctlr_el2
	bic	x2, x2, #(1 << 0)
	bic	x2, x2, #(1 << 12)
	msr	sctlr_el2, x2
	isb

	tlbi	alle2
	dsb	sy
	isb
	ic	iallu
	dsb	sy
	isb

.Ljump_target:
	mov_imm32 w2, 0x10007020
	mov_imm32 w3, 0xCAFE0002
	str	w3, [x2]
	dsb	sy

	mrs	x3, CurrentEL
	ubfx	x3, x3, #2, #2
	cmp	x3, #2
	b.eq	.Ldirect_el2

	mov_imm32 w0, 0xC2000115
	mov	x1, x19
	mov	x2, x20
	mov	x3, x21
	mov	x4, #1
	smc	#0
1:	wfi
	b	1b

.Ldirect_el2:
	mov	x0, x20
	mov	x1, x21
	mov	x2, xzr
	mov	x3, xzr
	mov	x4, xzr
	br	x19
	.size arch_mmu_off_jump, . - arch_mmu_off_jump
