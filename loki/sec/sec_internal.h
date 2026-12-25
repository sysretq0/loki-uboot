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
	volatile u32 boot_id;		/* +0x3C: per-boot 32-bit ID */
	volatile u64 hyp_entry;		/* +0x40: EL2 hyp entry PA */
	volatile u32 hyp_enabled;	/* +0x48: 1 = redirect KERNEL_BOOT to hyp */
	volatile u32 hyp_reserved;	/* +0x4C */
};

_Static_assert(sizeof(struct loki_el3_state) == 80U,
	       "loki_el3_state must be 80 bytes");
_Static_assert(__builtin_offsetof(struct loki_el3_state, boot_stage) == 0x38U,
	       "bl31_hook.S expects boot_stage at +0x38");
_Static_assert(__builtin_offsetof(struct loki_el3_state, hyp_entry) == 0x40U,
	       "bl31_hook.S expects hyp_entry at +0x40");
_Static_assert(__builtin_offsetof(struct loki_el3_state, hyp_enabled) == 0x48U,
	       "bl31_hook.S expects hyp_enabled at +0x48");


#define LOKI_BOOT_STAGE_LK		0U
#define LOKI_BOOT_STAGE_UBOOT		1U
#define LOKI_BOOT_STAGE_OS_LOCKED	2U

typedef int (*bl31_mmap_dyn_fn)(u64 base_pa, u64 base_va, u64 size, u32 attr);
typedef int (*bl31_mmap_rm_fn)(u64 base_va, u64 size);
typedef void (*loki_el3_ext_fn)(u64 cmd, u64 a1, u64 a2, u64 a3, u64 *out, u64 flags);
typedef u32 (*loki_el3_ext_filter_fn)(u32 fid, u64 a1, u64 a2, u64 a3, u64 a4);
#define LOKI_EL3_INT_FLAG_ATTACHED_NO_RESET (1U << 17)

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

/* CRC-32 (IEEE 802.3) using the ARMv8 CRC32 instructions. Matches the
 * runtime's crc32_ieee(): init 0xffffffff, final xor 0xffffffff. */
static inline u32 loki_crc32_ieee(const void *data, u32 len)
{
	const u8 *p = (const u8 *)data;
	u32 crc = 0xFFFFFFFFU;

	while (len >= 8U) {
		u64 v = *(const u64 *)(const void *)p;
		__asm__ volatile("crc32x %w0, %w0, %1"
				 : "+r"(crc) : "r"(v));
		p += 8;
		len -= 8U;
	}
	return crc ^ 0xFFFFFFFFU;
}

/* Monotonic 64-bit max: safe when several CPUs update write_seq. */
static inline void loki_seq_max_u64(volatile u64 *p, u64 v)
{
	u64 old;
	u32 stx;

	do {
		__asm__ volatile("ldxr %0, [%1]"
				 : "=&r"(old) : "r"(p) : "memory");
		if (old >= v) {
			__asm__ volatile("clrex" ::: "memory");
			return;
		}
		__asm__ volatile("stxr %w0, %1, [%2]"
				 : "=&r"(stx) : "r"(v), "r"(p) : "memory");
	} while (stx != 0U);
}

/* Initialise a ring header with an identity CRC. The caller may then set
 * filter_mask/flags/write_seq (not covered by hdr_crc). */
static __attribute__((noinline)) void loki_ring_hdr_init(
				volatile struct loki_smc_ring_hdr *h,
				u32 capacity, u64 bootpct, u32 boot_id)
{
	volatile u32 *p = (volatile u32 *)h;
	u32 i;

	for (i = 0U; i < LOKI_EL3_RING_HDR_SIZE / 4U; i++)
		p[i] = 0U;
	h->magic = LOKI_EL3_RING_MAGIC;
	h->version = LOKI_EL3_RING_VERSION;
	h->capacity = capacity;
	h->rec_size = LOKI_EL3_RING_REC_SIZE;
	h->boot_cntpct = bootpct;
	h->boot_id = boot_id;
	__asm__ volatile("dmb sy" ::: "memory");
}

#endif /* LOKI_SEC_INTERNAL_H */
