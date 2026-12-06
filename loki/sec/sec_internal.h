/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/sec/sec_internal.h — Shared EL3 state layout and helpers for
 * Stage-1 BL31 hook and Stage-2 loki_sec subpartition (el3_ext.bin).
 */
#ifndef LOKI_SEC_INTERNAL_H
#define LOKI_SEC_INTERNAL_H

#include <stdint.h>
#include "el3_abi.h"
#include "target_config.h"

typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int64_t  s64;

struct loki_el3_state {
	volatile u32 trace_enabled;	/* +0x00 */
	volatile u32 ring_mapped;	/* +0x04 */
	volatile u32 filter_mask;	/* +0x08 */
	volatile u32 flags;		/* +0x0C */
	volatile u32 map_err;		/* +0x10 */
	volatile u32 early_frozen;	/* +0x14 */
	volatile u64 write_seq;		/* +0x18 */
	volatile u64 early_seq;		/* +0x20 */
	volatile u64 cont_seq;		/* +0x28 */
	volatile u64 ext_entry;		/* +0x30 */
	volatile u32 boot_stage;	/* +0x38: 0=LK, 1=U-Boot, 2=OS-locked */
	volatile u32 init_done;		/* +0x3C: 1 once zeroed by entry stub */
};

_Static_assert(sizeof(struct loki_el3_state) == 64U,
	       "loki_el3_state must be 64 bytes");
_Static_assert(__builtin_offsetof(struct loki_el3_state, boot_stage) == 0x38U,
	       "bl31_hook.S expects boot_stage at +0x38");
_Static_assert(__builtin_offsetof(struct loki_el3_state, init_done) == 0x3CU,
	       "bl31_hook.S expects init_done at +0x3C");

#define LOKI_BOOT_STAGE_LK		0U
#define LOKI_BOOT_STAGE_UBOOT		1U
#define LOKI_BOOT_STAGE_OS_LOCKED	2U

typedef int (*bl31_mmap_dyn_fn)(u64 base_pa, u64 base_va, u64 size, u32 attr);
typedef int (*bl31_mmap_rm_fn)(u64 base_va, u64 size);
typedef void (*loki_el3_ext_fn)(u64 cmd, u64 a1, u64 a2, u64 a3, u64 *out, u64 flags);

static inline struct loki_el3_state *el3_state(void)
{
	return (struct loki_el3_state *)(u64)LOKI_EL3_BL31_STATE_ADDR;
}

static inline int is_kernel_booted(void)
{
	struct loki_el3_state *st = el3_state();
	if (st->boot_stage == LOKI_BOOT_STAGE_OS_LOCKED)
		return 1;
	if ((*(volatile u8 *)(u64)LOKI_EL3_BL31_KERNEL_BOOTED_FLAG) != 0)
		return st->boot_stage != LOKI_BOOT_STAGE_UBOOT;
	return 0;
}

static inline u64 read_cntpct(void)
{
	u64 v;
	__asm__ volatile("mrs %0, cntpct_el0" : "=r"(v));
	return v;
}

#endif /* LOKI_SEC_INTERNAL_H */
