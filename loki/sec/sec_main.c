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

/* ---- Stage-2 hot-path filter and coalescing table ---------------- */

#define EXT_FILTER_TABLE_SIZE	128U

struct ext_filter_entry {
	u32 fid;		/* masked fid32 key */
	u32 used;
	u64 a1;			/* key arg */
	u32 raw_fid;		/* original raw FID for synthetic record */
	u32 pad;
	u64 total;		/* total calls seen for this key */
	u64 pending;		/* suppressed calls since last summary */
};

static struct ext_filter_entry g_filter[EXT_FILTER_TABLE_SIZE];
static volatile u32 g_filter_lock;

static void ext_filter_lock(void)
{
	u32 tmp, stx;
	do {
		__asm__ volatile("ldaxr %w0, [%1]"
				 : "=&r"(tmp) : "r"(&g_filter_lock) : "memory");
		if (tmp == 0U) {
			__asm__ volatile("stlxr %w0, %w1, [%2]"
					 : "=&r"(stx) : "r"(1U),
					   "r"(&g_filter_lock) : "memory");
		} else {
			stx = 1U;
		}
	} while (stx != 0U);
}

static void ext_filter_unlock(void)
{
	__asm__ volatile("stlr %w0, [%1]"
			 :: "r"(0U), "r"(&g_filter_lock) : "memory");
}

static int ext_is_normal_world(void)
{
	u64 scr;
	__asm__ volatile("mrs %0, scr_el3" : "=r"(scr));
	return (scr & 1ULL) != 0ULL;
}

static u64 ext_atomic_inc_u64(volatile u64 *p)
{
	u64 old, newv;
	u32 stx;
	do {
		__asm__ volatile("ldaxr %0, [%1]"
				 : "=&r"(old) : "r"(p) : "memory");
		newv = old + 1ULL;
		__asm__ volatile("stlxr %w0, %w1, [%2]"
				 : "=&r"(stx) : "r"(newv), "r"(p) : "memory");
	} while (stx != 0U);
	return old;
}

static u64 ext_emit_cont(struct loki_el3_state *st, u32 fid, u64 a1, u64 a2,
			 u64 a3, u64 a4, u64 r0, u64 r1, u64 r2, u64 r3,
			 u16 flags, u64 elr, u64 spsr)
{
	if (!st->ring_mapped)
		return 0ULL;

	u64 cseq = ext_atomic_inc_u64(&st->cont_seq);
	u32 slot = (u32)(cseq % (u64)LOKI_EL3_CONT_CAPACITY);
	struct loki_smc_rec *rec = (struct loki_smc_rec *)(u64)
		((u64)LOKI_EL3_RING_PHYS + LOKI_EL3_CONT_OFF +
		 LOKI_EL3_RING_HDR_SIZE +
		 (u64)slot * LOKI_EL3_RING_REC_SIZE);
	volatile struct loki_smc_ring_hdr *chdr =
		(volatile struct loki_smc_ring_hdr *)(u64)
		((u64)LOKI_EL3_RING_PHYS + LOKI_EL3_CONT_OFF);
	u64 mpidr;
	__asm__ volatile("mrs %0, mpidr_el1" : "=r"(mpidr));
	u16 cpu = (u16)((mpidr & 0xFU) | (((mpidr >> 8) & 0xFU) << 4));

	rec->cntpct = read_cntpct();
	rec->fid = fid;
	rec->cpu = cpu;
	rec->flags = flags;
	rec->a1 = a1;
	rec->a2 = a2;
	rec->a3 = a3;
	rec->a4 = a4;
	rec->r0 = r0;
	rec->r1 = r1;
	rec->r2 = r2;
	rec->r3 = r3;
	rec->elr = elr;
	rec->spsr = spsr;
	rec->seq = cseq;
	rec->boot_id = st->boot_id;
	__asm__ volatile("" ::: "memory");
	rec->crc32 = loki_crc32_ieee(rec, LOKI_EL3_REC_CRC_LEN);
	__asm__ volatile("dmb sy" ::: "memory");
	loki_seq_max_u64(&chdr->write_seq, cseq + 1ULL);
	(void)ext_atomic_inc_u64(&st->write_seq);
	__asm__ volatile("dmb sy" ::: "memory");
	return cseq;
}

static u64 ext_emit_mark(struct loki_el3_state *st, u32 source, u32 payload)
{
	u64 elr, spsr;
	__asm__ volatile("mrs %0, elr_el3" : "=r"(elr));
	__asm__ volatile("mrs %0, spsr_el3" : "=r"(spsr));
	u16 flags = (u16)(LOKI_SMC_FLAG_VALID | LOKI_SMC_FLAG_MARKER |
			  LOKI_SMC_FLAG_CTX_VALID |
			  ((u32)(st->boot_stage & 3U) << LOKI_SMC_FLAG_STAGE_SHIFT) |
			  (ext_is_normal_world() ? LOKI_SMC_FLAG_NORMAL_WORLD : 0U));
	return ext_emit_cont(st, LOKI_EL3_FID_MARK, source, payload,
			     0ULL, 0ULL, 0ULL, 0ULL, 0ULL, 0ULL,
			     flags, elr, spsr);
}

static void ext_write_synthetic(u32 raw_fid, u64 a1, u64 pending, u64 total)
{
	struct loki_el3_state *const st = el3_state();
	if (!st->ring_mapped || !st->early_frozen || pending == 0ULL)
		return;

	u16 flags = (u16)(LOKI_SMC_FLAG_VALID | LOKI_SMC_FLAG_SYNTHETIC |
			  LOKI_SMC_FLAG_OS_STAGE |
			  LOKI_SMC_FLAG_RET_UNTOUCHED_MASK |
			  ((u32)(st->boot_stage & 3U) << LOKI_SMC_FLAG_STAGE_SHIFT) |
			  (ext_is_normal_world() ? LOKI_SMC_FLAG_NORMAL_WORLD : 0U));
	(void)ext_emit_cont(st, raw_fid, a1, pending, total, 0ULL,
			    0ULL, 0ULL, 0ULL, 0ULL, flags, 0ULL, 0ULL);
}

static void ext_filter_reset(void)
{
	ext_filter_lock();
	zero_bytes(g_filter, sizeof(g_filter));
	ext_filter_unlock();
}

static int ext_filter_is_target(u32 fid32)
{
	switch (fid32) {
	case LOKI_EL3_FID_KERNEL_UFS32:
	case LOKI_EL3_FID_VCORE32:
	case LOKI_EL3_FID_SCP_DVFS32:
	case LOKI_EL3_FID_KERNEL_CCCI32:
	case LOKI_EL3_FID_LK_RND32:
	case LOKI_EL3_FID_KERNEL_RND32:
	case LOKI_EL3_FID_BL_SCP32:
	case LOKI_EL3_FID_TINYSYS_SCP32:
	case LOKI_EL3_FID_TEE_SECMEM32:
	case LOKI_EL3_FID_IOMMU_SEC32:
	case LOKI_EL3_FID_KERNEL_0518_32:
		return 1;
	default:
		return 0;
	}
}

static int ext_filter_base_drop(u32 fid32, u32 fmask)
{
	/* Trustonic scheduler/relay traffic never carries useful new ABI. */
	if ((fid32 - 1U) <= 4U || fid32 == 0xB2000001U ||
	    fid32 == 0xB2000005U)
		return 1;
	if ((fid32 >> 16) == 0x8200U) {
		u32 lo = fid32 & 0xFFFFU;
		u32 bit = (lo == (LOKI_EL3_FID_LPM32 & 0xFFFFU)) ?
			  LOKI_TRACE_FILTER_SKIP_LPM :
			  (lo == (LOKI_EL3_FID_DCM32 & 0xFFFFU)) ?
			  LOKI_TRACE_FILTER_SKIP_DCM :
			  (lo == (LOKI_EL3_FID_WDT32 & 0xFFFFU)) ?
			  LOKI_TRACE_FILTER_SKIP_WDT : 0U;
		if (fmask & bit)
			return 1;
	}
	if ((fmask & LOKI_TRACE_FILTER_SKIP_PSCI) &&
	    ((fid32 >> 24) == 0x84U))
		return 1;
	if ((fmask & LOKI_TRACE_FILTER_ONLY_SECURE) && ext_is_normal_world())
		return 1;
	if ((fmask & LOKI_TRACE_FILTER_SKIP_TOS) && !ext_is_normal_world())
		return 1;
	if ((fmask & LOKI_TRACE_FILTER_ONLY_TOS) && ext_is_normal_world())
		return 1;
	return 0;
}

/*
 * Called by Stage-1 before writing a ring record. Returns 1 to drop the
 * record, 0 to pass it through. After the early ring freezes, target FIDs
 * are coalesced by (fid32, a1): the first call is logged normally, repeats
 * are counted, and synthetic summaries are written into the continuous
 * ring at every doubling of the call count (2, 4, 8, ...).
 */
u32 loki_el3_ext_filter(u32 fid, u64 a1, u64 a2, u64 a3, u64 a4)
{
	struct loki_el3_state *const st = el3_state();
	(void)a2;
	(void)a3;
	(void)a4;

	if (ensure_ext_data_mapped(st) != 0)
		return 0U;

	u32 fid32 = fid & 0xBFFFFFFFU;
	if (ext_filter_base_drop(fid32, st->filter_mask))
		return 1U;
	if (!st->early_frozen ||
	    (st->filter_mask & LOKI_TRACE_FILTER_NO_COALESCE))
		return 0U;

	if (!ext_filter_is_target(fid32))
		return 0U;

	ext_filter_lock();
	int idx = -1;
	for (u32 i = 0U; i < EXT_FILTER_TABLE_SIZE; i++) {
		struct ext_filter_entry *e = &g_filter[i];
		if (e->used && e->fid == fid32 && e->a1 == a1) {
			idx = (int)i;
			break;
		}
	}
	if (idx < 0) {
		for (u32 i = 0U; i < EXT_FILTER_TABLE_SIZE; i++) {
			if (!g_filter[i].used) {
				idx = (int)i;
				g_filter[i].fid = fid32;
				g_filter[i].raw_fid = fid;
				g_filter[i].a1 = a1;
				g_filter[i].total = 0ULL;
				g_filter[i].pending = 0ULL;
				g_filter[i].used = 1U;
				break;
			}
		}
		if (idx < 0) {
			ext_filter_unlock();
			return 0U;
		}
	}

	struct ext_filter_entry *e = &g_filter[idx];
	e->total++;
	if (e->total == 1ULL) {
		ext_filter_unlock();
		return 0U;	/* log first occurrence */
	}
	e->pending++;
	if ((e->total & (e->total - 1ULL)) == 0ULL) {
		ext_write_synthetic(e->raw_fid, e->a1, e->pending, e->total);
		e->pending = 0ULL;
	}
	ext_filter_unlock();
	return 1U;
}

static void init_ring_hdr(volatile struct loki_smc_ring_hdr *hdr, u32 capacity)
{
	struct loki_el3_state *st = el3_state();
	u64 bootpct = read_cntpct();
	u32 boot_id = st->boot_id;

	if (boot_id == 0U) {
		boot_id = (u32)(bootpct ^ (bootpct >> 32));
		st->boot_id = boot_id;
	}
	loki_ring_hdr_init(hdr, capacity, bootpct, boot_id);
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
		ehdr->hdr_crc = loki_crc32_ieee((const void *)(uintptr_t)ehdr,
						LOKI_EL3_HDR_CRC_LEN);
		chdr->hdr_crc = loki_crc32_ieee((const void *)(uintptr_t)chdr,
						LOKI_EL3_HDR_CRC_LEN);
		u32 attach = (((LOKI_EL3_ABI_VERSION >> 16) & 0xFFFFU)
			       << LOKI_EL3_RING_EXT_VERSION_SHIFT) |
			     LOKI_EL3_RING_EXT_ATTACHED;
		if (st->flags & LOKI_EL3_INT_FLAG_ATTACHED_NO_RESET)
			attach |= LOKI_EL3_RING_EXT_NO_RESET;
		ehdr->ext_magic = LOKI_EL3_EXT_MAGIC;
		ehdr->ext_info = attach;
		chdr->ext_magic = LOKI_EL3_EXT_MAGIC;
		chdr->ext_info = attach;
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
				       LOKI_EL3_ST_EXT_LOADED |
				       ((st->flags & LOKI_EL3_INT_FLAG_ATTACHED_NO_RESET) ?
					LOKI_EL3_ST_ATTACHED_NO_RESET : 0U));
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
			u32 reset = ((u32)a3 & LOKI_EL3_FLAG_RESET_RING) ? 1U : 0U;
			st->filter_mask = (u32)a2;
			st->flags = (st->flags & ~LOKI_EL3_FLAG_ALLOW_OS_CTRL) |
				    ((u32)a3 & LOKI_EL3_FLAG_ALLOW_OS_CTRL);
			if (enable) {
				if (reset && st->ring_mapped) {
					volatile struct loki_smc_ring_hdr *ehdr =
						(volatile struct loki_smc_ring_hdr *)ring_pa;
					ehdr->magic = 0U;
					st->flags &= ~LOKI_EL3_INT_FLAG_ATTACHED_NO_RESET;
					ext_filter_reset();
				} else if (st->ring_mapped) {
					/* Stub loads Stage-2 after Stage-1 auto-init; attach
					 * without RESET_RING must report it kept early seq. */
					st->flags |= LOKI_EL3_INT_FLAG_ATTACHED_NO_RESET;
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

	if (c == LOKI_EL3_CMD_HYP_CTRL) {
		if (st->early_frozen) {
			rc = LOKI_EL3_ERR_DENIED;
			goto out_rc;
		}
		if (a1 != 0ULL) {
			if (a2 == 0ULL || (a2 & 0xFFFULL) != 0ULL) {
				rc = LOKI_EL3_ERR_BAD_ARG;
				goto out_rc;
			}
			st->hyp_entry = a2;
			st->hyp_enabled = 1U;
		} else {
			st->hyp_entry = 0ULL;
			st->hyp_enabled = 0U;
		}
		__asm__ volatile("dmb ishst" ::: "memory");
		goto out_rc;
	}

	/* U-Boot path: U-Boot runs at EL2 and does its own final kernel
	 * jump. It asks EL3 to fill the shared handoff record, then jumps
	 * to the returned EL2 hyp entry itself (EL2->EL2). This lets hyp
	 * own RKP_NS/EL2 and drop the kernel to EL1h on both boot paths
	 * without forcing U-Boot to run at EL1 during boot. */
	if (c == LOKI_EL3_CMD_HYP_PREP) {
		if (!st->ring_mapped || !st->hyp_enabled || !st->hyp_entry) {
			rc = LOKI_EL3_ERR_UNMAPPED;
			goto out_rc;
		}
		volatile u64 *bi = (volatile u64 *)(u64)LOKI_EL3_HYP_BOOT_INFO_PA;
		volatile u32 *bi32 = (volatile u32 *)bi;
		bi32[0] = LOKI_HYP_BOOT_MAGIC;
		bi32[1] = 0U;
		bi[1] = a1;		/* real_entry */
		bi[2] = a2;		/* real_arg0 (fdt) */
		bi[3] = 0ULL;		/* real_arg1 */
		bi[4] = a3;		/* aarch64 flag */
		__asm__ volatile("dmb sy" ::: "memory");
		out[1] = st->hyp_entry;
		goto out_rc;
	}

	if (c == LOKI_EL3_CMD_MARK) {
		if (!allow_trace_ctrl(st)) {
			rc = LOKI_EL3_ERR_DENIED;
			goto out_rc;
		}
		if (!st->ring_mapped) {
			rc = LOKI_EL3_ERR_UNMAPPED;
			goto out_rc;
		}
		out[1] = ext_emit_mark(st, (u32)a1, (u32)a2);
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
		(void)ext_emit_mark(st, LOKI_MARK_SRC_FW_GATE, (u32)(a1 != 0ULL));
		goto out_rc;
	}

	if (c == LOKI_EL3_CMD_LOCK_OS) {
		if (is_kernel_booted()) {
			rc = LOKI_EL3_ERR_DENIED;
			goto out_rc;
		}
		(void)ext_emit_mark(st, LOKI_MARK_SRC_LOCK_OS,
				    (u32)(st->boot_stage & 3U));
		st->boot_stage = LOKI_BOOT_STAGE_OS_LOCKED;
		__asm__ volatile("dmb sy" ::: "memory");
		goto out_rc;
	}

	rc = LOKI_EL3_ERR_UNKNOWN_CMD;
out_rc:
	out[0] = (u64)(s64)rc;
}
