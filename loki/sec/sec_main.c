/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/sec/sec_main.c — Stage-2 EL3 extension (`loki_sec` subpartition).
 *
 * Linked RX at LOKI_EL3_EXT_BASE (0x48300000) with RW .bss at
 * LOKI_EL3_EXT_DATA_BASE (0x48340000). Loaded by the stock-LK Stage-1 stub
 * (old-Loki way) before the hook decision and attached to the ring that
 * Stage-1 auto-init already created, without resetting early records.
 * Handles the larger command set: TRACE_CTRL, ring mapping, ring reads,
 * early freeze, FW gate, and OS lockdown.
 */
#include "sec_internal.h"

#define LOKI_EL3_OK			0
#define LOKI_EL3_ERR_UNKNOWN_CMD	(-1)
#define LOKI_EL3_ERR_BAD_ARG		(-2)
#define LOKI_EL3_ERR_UNMAPPED		(-3)
#define LOKI_EL3_ERR_DENIED		(-4)

#define LOKI_EL3_INT_FLAG_DATA_MAPPED	(1U << 16)

extern char _bss_start[];
extern char _bss_end[];

static void zero_bytes(volatile void *p, u32 len)
{
	volatile u8 *b = (volatile u8 *)p;
	for (u32 i = 0U; i < len; i++)
		b[i] = 0U;
}

static int el3_mmap_add(u64 pa, u64 sz, u32 attr)
{
	return ((bl31_mmap_dyn_fn)LOKI_EL3_BL31_MMAP_ADD_DYNAMIC_REGION)(pa, pa, sz, attr);
}

static int ensure_ext_data_mapped(struct loki_el3_state *st)
{
	if (st->flags & LOKI_EL3_INT_FLAG_DATA_MAPPED)
		return 0;

	u64 bss_len = (u64)(_bss_end - _bss_start);
	if (bss_len == 0ULL) {
		st->flags |= LOKI_EL3_INT_FLAG_DATA_MAPPED;
		return 0;
	}

	int rc = el3_mmap_add(LOKI_EL3_EXT_DATA_BASE, (u64)LOKI_EL3_EXT_DATA_SIZE,
			      LOKI_EL3_EXT_RW_MT_ATTR);
	if (rc != 0 && rc != -1)
		return rc;

	if (bss_len > (u64)LOKI_EL3_EXT_DATA_SIZE)
		bss_len = (u64)LOKI_EL3_EXT_DATA_SIZE;
	zero_bytes((volatile void *)_bss_start, (u32)bss_len);
	__asm__ volatile("dsb sy" ::: "memory");
	st->flags |= LOKI_EL3_INT_FLAG_DATA_MAPPED;
	__asm__ volatile("dmb sy" ::: "memory");
	return 0;
}

static void init_ring_hdr(volatile struct loki_smc_ring_hdr *hdr, u32 capacity)
{
	zero_bytes(hdr, LOKI_EL3_RING_HDR_SIZE);
	hdr->version = LOKI_EL3_RING_VERSION;
	hdr->capacity = capacity;
	hdr->rec_size = LOKI_EL3_RING_REC_SIZE;
	hdr->boot_cntpct = read_cntpct();
	__asm__ volatile("dmb sy" ::: "memory");
	hdr->magic = LOKI_EL3_RING_MAGIC;
}

static int loki_el3_ring_ensure_mapped(struct loki_el3_state *st, u64 ring_pa)
{
	u32 was_mapped = st->ring_mapped;
	if (!st->ring_mapped) {
		int mrc = el3_mmap_add(ring_pa, (u64)LOKI_EL3_RING_SIZE,
				       LOKI_EL3_RING_MT_ATTR);
		st->map_err = (u32)mrc;
		if (mrc == -1) {
#ifdef LOKI_EL3_ATF_LOG_MAGIC
			volatile u32 *atf_hdr = (volatile u32 *)LOKI_EL3_ATF_LOG_BASE;
			if (atf_hdr[0] != LOKI_EL3_ATF_LOG_MAGIC ||
			    atf_hdr[2] < LOKI_EL3_ATF_LOG_MIN_SIZE)
				return mrc;
			st->map_err = 0U;
#else
			return mrc;
#endif
		} else if (mrc != 0) {
			return mrc;
		}
		st->ring_mapped = 1U;
	}

	volatile struct loki_smc_ring_hdr *ehdr =
		(volatile struct loki_smc_ring_hdr *)ring_pa;
	volatile struct loki_smc_ring_hdr *chdr =
		(volatile struct loki_smc_ring_hdr *)(ring_pa + LOKI_EL3_CONT_OFF);
	if (ehdr->magic != LOKI_EL3_RING_MAGIC) {
		init_ring_hdr(ehdr, LOKI_EL3_EARLY_CAPACITY);
		init_ring_hdr(chdr, LOKI_EL3_CONT_CAPACITY);
		st->write_seq = 0ULL;
		st->early_seq = 0ULL;
		st->cont_seq = 0ULL;
		st->early_frozen = 0U;
	} else if (!was_mapped) {
		/* Stage-2 mapped a ring created by an earlier loader/boot. */
		st->write_seq = ehdr->write_seq + chdr->write_seq;
		st->early_seq = ehdr->write_seq;
		st->cont_seq = chdr->write_seq;
	}
	u32 pub_flags = st->flags & LOKI_EL3_FLAG_ALLOW_OS_CTRL;
	ehdr->filter_mask = st->filter_mask;
	chdr->filter_mask = st->filter_mask;
	ehdr->flags = pub_flags;
	chdr->flags = pub_flags;
	__asm__ volatile("dmb sy" ::: "memory");
	return 0;
}

static int allow_trace_ctrl(struct loki_el3_state *st)
{
	return !is_kernel_booted() ||
	       ((st->flags & LOKI_EL3_FLAG_ALLOW_OS_CTRL) != 0U);
}

void loki_el3_ext_dispatch(u64 cmd, u64 a1, u64 a2, u64 a3, u64 *out, u64 flags)
{
	struct loki_el3_state *const st = el3_state();
	const u64 ring_pa = LOKI_EL3_RING_PHYS;
	u32 c = (u32)cmd;
	int rc = LOKI_EL3_OK;
	(void)flags;

	rc = ensure_ext_data_mapped(st);
	if (rc != 0)
		goto out_rc;

	if (c == LOKI_EL3_CMD_PING) {
		out[0] = (u64)LOKI_EL3_MAGIC;
		out[1] = (u64)LOKI_EL3_ABI_VERSION;
		out[2] = ring_pa;
		out[3] = (u64)LOKI_EL3_RING_SIZE;
		return;
	}

	if (c == LOKI_EL3_CMD_TRACE_STATUS) {
		out[0] = (u64)(st->trace_enabled |
			       (st->ring_mapped << 1) |
			       (st->early_frozen << 2) |
			       ((u32)is_kernel_booted() << 3) |
			       LOKI_EL3_ST_EXT_LOADED);
		if (st->ring_mapped) {
			out[1] = st->write_seq;
			out[2] = st->early_seq;
			out[3] = st->cont_seq;
		} else {
			out[1] = 0ULL;
			out[2] = ring_pa;
			out[3] = ((u64)st->map_err << 32) | (u64)st->filter_mask;
		}
		return;
	}

	if (c == LOKI_EL3_CMD_TRACE_CTRL) {
		if (!allow_trace_ctrl(st)) {
			rc = LOKI_EL3_ERR_DENIED;
			goto out_rc;
		}
		u32 enable = (a1 != 0ULL);
		st->filter_mask = (u32)a2;
		st->flags = (st->flags & ~LOKI_EL3_FLAG_ALLOW_OS_CTRL) |
			    ((u32)a3 & LOKI_EL3_FLAG_ALLOW_OS_CTRL);
		if (enable) {
			if (((u32)a3 & LOKI_EL3_FLAG_RESET_RING) && st->ring_mapped) {
				volatile struct loki_smc_ring_hdr *ehdr =
					(volatile struct loki_smc_ring_hdr *)ring_pa;
				ehdr->magic = 0U;
			}
			rc = loki_el3_ring_ensure_mapped(st, ring_pa);
			if (rc != 0)
				goto out_rc;
		}
		__asm__ volatile("dmb sy" ::: "memory");
		st->trace_enabled = enable;
		out[1] = ring_pa;
		goto out_rc;
	}

	if (c == LOKI_EL3_CMD_READ_RING) {
		if (is_kernel_booted()) {
			rc = LOKI_EL3_ERR_DENIED;
			goto out_rc;
		}
		if (!st->ring_mapped) {
			rc = LOKI_EL3_ERR_UNMAPPED;
			goto out_rc;
		}
		if ((a1 & 7ULL) != 0ULL || a1 + 24ULL > (u64)LOKI_EL3_RING_SIZE) {
			rc = LOKI_EL3_ERR_BAD_ARG;
			goto out_rc;
		}
		volatile u64 *p = (volatile u64 *)(ring_pa + a1);
		out[1] = p[0];
		out[2] = p[1];
		out[3] = p[2];
		goto out_rc;
	}

	if (c == LOKI_EL3_CMD_FREEZE_EARLY) {
		if (!allow_trace_ctrl(st)) {
			rc = LOKI_EL3_ERR_DENIED;
			goto out_rc;
		}
		st->early_frozen = 1U;
		__asm__ volatile("dmb sy" ::: "memory");
		goto out_rc;
	}

	if (c == LOKI_EL3_CMD_FW_GATE) {
		if (is_kernel_booted()) {
			rc = LOKI_EL3_ERR_DENIED;
			goto out_rc;
		}
		*(volatile u32 *)(u64)LOKI_EL3_BL31_LK_PHASE_FLAG =
			(a1 != 0ULL) ? 1U : 0U;
		__asm__ volatile("dmb sy" ::: "memory");
		goto out_rc;
	}

	if (c == LOKI_EL3_CMD_LOCK_OS) {
		if (is_kernel_booted()) {
			rc = LOKI_EL3_ERR_DENIED;
			goto out_rc;
		}
		st->boot_stage = LOKI_BOOT_STAGE_OS_LOCKED;
		__asm__ volatile("dmb sy" ::: "memory");
		goto out_rc;
	}

	rc = LOKI_EL3_ERR_UNKNOWN_CMD;
out_rc:
	out[0] = (u64)(s64)rc;
}
