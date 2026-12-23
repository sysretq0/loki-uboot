/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/sec/bl31_hook.c — EL3 BL31 Stage-1 SiP multiplexer and fast-path
 * dual-ring SMC tracer.
 *
 * Stage-1 lives inside the 2 KiB BL31 RX tail budget. It is
 * self-contained: the tracer auto-initializes unconditionally at the first
 * MTK SiP SMC after BL31 is up (no U-Boot / para / Stage-2 dependency), and
 * maps/clears the dual ring in the ATF-log reserved region. Stage-2
 * (`loki_sec`) is legacy and no longer loaded by this hook.
 */
#include "sec_internal.h"

extern u64 loki_atomic_inc_u64(volatile u64 *ptr);

static inline int is_normal_world(void)
{
	u64 scr;
	__asm__ volatile("mrs %0, scr_el3" : "=r"(scr));
	return (scr & 1ULL) != 0ULL;	/* SCR_EL3.NS: 1 = normal, 0 = secure */
}

static int el3_mmap_add(u64 pa, u64 sz, u32 attr)
{
	return ((bl31_mmap_dyn_fn)LOKI_EL3_BL31_MMAP_ADD_DYNAMIC_REGION)(pa, pa, sz, attr);
}




#define LOKI_EL3_INT_AUTO_BUSY		(1U << 31)
#define LOKI_EL3_INT_AUTO_RETRY_MAX	8U
#define LOKI_EL3_INT_AUTO_RETRY_SHIFT	24U
#define LOKI_EL3_INT_AUTO_RETRY_MASK	(0x7FU << LOKI_EL3_INT_AUTO_RETRY_SHIFT)

/* Atomically claim the one-shot auto-init slot in state->flags. If another
 * CPU is initializing or init already finished/permanently failed, this
 * returns 0 and the caller must not touch the ring. */
static int auto_init_claim(struct loki_el3_state *st)
{
	volatile u32 *p = &st->flags;
	u32 old, newv, stx;

	do {
		__asm__ volatile("ldaxr %w0, [%1]" : "=&r"(old) : "r"(p) : "memory");
		if (old & LOKI_EL3_INT_AUTO_BUSY) {
			__asm__ volatile("clrex" ::: "memory");
			return 0;
		}
		newv = old | LOKI_EL3_INT_AUTO_BUSY;
		__asm__ volatile("stlxr %w0, %w1, [%2]"
				 : "=&r"(stx) : "r"(newv), "r"(p) : "memory");
	} while (stx != 0U);
	return 1;
}

/* Release a failed attempt. retry=0 leaves BUSY set (terminal failure: wrong
 * overlap or permanent mapping error). retry=1 clears BUSY and increments the
 * attempt counter; after RETRY_MAX the BUSY bit stays set so tracing stops
 * trying without affecting stock SMC handling. */
static void auto_init_fail(struct loki_el3_state *st, int retry)
{
	volatile u32 *p = &st->flags;
	u32 old, newv, stx, att;

	if (!retry)
		return;

	do {
		__asm__ volatile("ldaxr %w0, [%1]" : "=&r"(old) : "r"(p) : "memory");
		att = (old & LOKI_EL3_INT_AUTO_RETRY_MASK) >> LOKI_EL3_INT_AUTO_RETRY_SHIFT;
		newv = (old & ~(LOKI_EL3_INT_AUTO_BUSY | LOKI_EL3_INT_AUTO_RETRY_MASK)) |
		       ((att + 1U) << LOKI_EL3_INT_AUTO_RETRY_SHIFT);
		if (att + 1U >= LOKI_EL3_INT_AUTO_RETRY_MAX)
			newv |= LOKI_EL3_INT_AUTO_BUSY;
		__asm__ volatile("stlxr %w0, %w1, [%2]"
				 : "=&r"(stx) : "r"(newv), "r"(p) : "memory");
	} while (stx != 0U);
}

/*
 * Unconditional early tracer setup: run at the first MTK SiP SMC after
 * BL31 is up, without waiting for U-Boot or the para config. bl2_ext
 * installs the hook into the SIP entry before BL31 starts, so this is
 * the earliest point the hook itself can execute. The ring lives in the
 * ATF-log reserved region (0xBFF40000) so the runtime `loki` binary can
 * read it on mainline and on Android via atf_logs.
 *
 * The state block is zeroed by bl2_ext at BL31 load time. State->flags
 * bit 31 is the atomic init claim/finished bit and bits 24..30 hold a
 * bounded retry count, so concurrent CPUs can never initialize or zero
 * the ring at the same time.
 */
void loki_el3_auto_init(void)
{
	struct loki_el3_state *const st = el3_state();
	const u64 ring_pa = LOKI_EL3_RING_PHYS;
	volatile u64 *eh = (volatile u64 *)ring_pa;
	volatile u64 *ch = (volatile u64 *)(ring_pa + LOKI_EL3_CONT_OFF);
	u32 i;
	int rc;

	if (!auto_init_claim(st))
		return;

	rc = el3_mmap_add(ring_pa, (u64)LOKI_EL3_RING_SIZE, LOKI_EL3_RING_MT_ATTR);
	st->map_err = (u32)rc;
	if (rc == -1) {
		volatile u32 *ah = (volatile u32 *)LOKI_EL3_ATF_LOG_BASE;
		if (ah[0] != LOKI_EL3_ATF_LOG_MAGIC ||
		    ah[2] < LOKI_EL3_ATF_LOG_MIN_SIZE) {
			/* Overlap is not the ATF log reservation: never log into
			 * an unowned region. Terminal failure, tracing disabled. */
			auto_init_fail(st, 0);
			return;
		}
		st->map_err = 0U;
	} else if (rc != 0) {
		/* e.g. ENOMEM in BL31 xlat/mmap tables: bounded retry. */
		auto_init_fail(st, 1);
		return;
	}
	st->ring_mapped = 1U;

	for (i = 0U; i < LOKI_EL3_RING_HDR_SIZE / 8U; i++) {
		eh[i] = 0ULL;
		ch[i] = 0ULL;
	}
	/* magic + version, capacity + rec_size, filter_mask + flags */
	eh[1] = (u64)LOKI_EL3_EARLY_CAPACITY | ((u64)LOKI_EL3_RING_REC_SIZE << 32);
	ch[1] = (u64)LOKI_EL3_CONT_CAPACITY | ((u64)LOKI_EL3_RING_REC_SIZE << 32);
	eh[3] = (u64)LOKI_TRACE_FILTER_DEFAULT;
	ch[3] = (u64)LOKI_TRACE_FILTER_DEFAULT;
	__asm__ volatile("dmb sy" ::: "memory");
	eh[0] = (u64)LOKI_EL3_RING_MAGIC | ((u64)LOKI_EL3_RING_VERSION << 32);
	ch[0] = (u64)LOKI_EL3_RING_MAGIC | ((u64)LOKI_EL3_RING_VERSION << 32);
	st->write_seq = 0ULL;
	st->early_seq = 0ULL;
	st->cont_seq = 0ULL;
	st->early_frozen = 0U;
	st->filter_mask = LOKI_TRACE_FILTER_DEFAULT;
	__asm__ volatile("dmb sy" ::: "memory");
	st->trace_enabled = 1U;
	__asm__ volatile("dmb sy" ::: "memory");
}

void loki_el3_ctrl_dispatch(u64 cmd, u64 a1, u64 a2, u64 a3, u64 *out, u64 flags)
{
	struct loki_el3_state *const st = el3_state();
	const u64 ring_pa = LOKI_EL3_RING_PHYS;
	u32 c = (u32)cmd;
	int rc = 0;

	if (c == LOKI_EL3_CMD_PING) {
		out[0] = (u64)LOKI_EL3_MAGIC;
		out[1] = (u64)LOKI_EL3_ABI_VERSION;
		out[2] = ring_pa;
		out[3] = (u64)LOKI_EL3_RING_SIZE;
		return;
	}

	if (c == LOKI_EL3_CMD_TRACE_STATUS) {
		out[0] = (u64)(st->trace_enabled | (st->ring_mapped << 1) |
			       (st->early_frozen << 2) |
			       ((u32)is_kernel_booted() << 3) |
			       ((st->ext_entry ? 1U : 0U) << 4));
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

	/* Remaining Stage-1 commands require pre-OS privilege. */
	if (is_kernel_booted()) {
		rc = -4;	/* DENIED */
		goto out_rc;
	}

	if (c == LOKI_EL3_CMD_FW_GATE) {
		*(volatile u32 *)(u64)LOKI_EL3_BL31_LK_PHASE_FLAG =
			(a1 != 0ULL) ? 1U : 0U;
		__asm__ volatile("dmb sy" ::: "memory");
		goto out_rc;
	}

	if (c == LOKI_EL3_CMD_LOCK_OS) {
		st->boot_stage = LOKI_BOOT_STAGE_OS_LOCKED;
		__asm__ volatile("dmb sy" ::: "memory");
		goto out_rc;
	}

	if (c == LOKI_EL3_CMD_READ_RING) {
		if (!st->ring_mapped) {
			rc = -3;
			goto out_rc;
		}
		if ((a1 & 7ULL) != 0ULL || a1 + 24ULL > (u64)LOKI_EL3_RING_SIZE) {
			rc = -2;
			goto out_rc;
		}
		volatile u64 *p = (volatile u64 *)(ring_pa + a1);
		out[1] = p[0];
		out[2] = p[1];
		out[3] = p[2];
		goto out_rc;
	}

	if (c == LOKI_EL3_CMD_FREEZE_EARLY) {
		st->early_frozen = 1U;
		__asm__ volatile("dmb sy" ::: "memory");
		goto out_rc;
	}

	if (c == LOKI_EL3_CMD_TRACE_CTRL) {
		st->filter_mask = (u32)a2;
		st->flags = (st->flags & (LOKI_EL3_INT_AUTO_BUSY | LOKI_EL3_INT_AUTO_RETRY_MASK)) |
			    ((u32)a3 & LOKI_EL3_FLAG_ALLOW_OS_CTRL);
		st->trace_enabled = (a1 != 0ULL && st->ring_mapped) ? 1U : 0U;
		__asm__ volatile("dmb sy" ::: "memory");
		out[1] = ring_pa;
		goto out_rc;
	}

	rc = -1;
	goto out_rc;

out_rc:
	out[0] = (u64)(s64)rc;
}

#ifdef LOKI_EL3_UNIV_SMC_TAP
void loki_el3_log_smc_ex(u32 fid, u64 a1, u64 a2, u64 a3, u64 a4,
			 u64 r0, u64 r1, u64 caller_flags)
#else
void loki_el3_log_smc(u32 fid, u64 a1, u64 a2, u64 a3, u64 a4, u64 r0, u64 r1)
#endif
{
	struct loki_el3_state *const st = el3_state();

	if (!st->trace_enabled || !st->ring_mapped)
		return;

	u32 fmask = st->filter_mask;
	u32 fid32 = fid & 0xBFFFFFFFU;

	/* Trustonic/secure-world scheduler relay traffic: high volume and
	 * no new handler information once a few early records exist. */
	if ((fid32 - 1U) <= 4U || fid32 == 0xB2000001U || fid32 == 0xB2000005U)
		return;

	/* Kernel-side polling floods after handoff. Keep the complete boot
	 * sequence in the early ring, then suppress these in continuous. */
	if (st->early_frozen &&
	    (fid32 == LOKI_EL3_FID_KERNEL_UFS32 ||
	     fid32 == LOKI_EL3_FID_VCORE32 ||
	     fid32 == LOKI_EL3_FID_SCP_DVFS32))
		return;

	if ((fid32 >> 16) == 0x8200U) {
		u32 lo = fid32 & 0xFFFFU;
		u32 bit = (lo == (LOKI_EL3_FID_LPM32 & 0xFFFFU)) ? LOKI_TRACE_FILTER_SKIP_LPM :
			  (lo == (LOKI_EL3_FID_DCM32 & 0xFFFFU)) ? LOKI_TRACE_FILTER_SKIP_DCM :
			  (lo == (LOKI_EL3_FID_WDT32 & 0xFFFFU)) ? LOKI_TRACE_FILTER_SKIP_WDT : 0U;
		if (fmask & bit)
			return;
	}
	if ((fmask & LOKI_TRACE_FILTER_SKIP_PSCI) && ((fid32 >> 24) == 0x84U))
		return;

	u32 kboot = ((fid32 == LOKI_EL3_FID_KERNEL_BOOT32) ||
		     (fid == LOKI_EL3_FID_KERNEL_BOOT64)) ? 1U : 0U;

	u64 mpidr;
	__asm__ volatile("mrs %0, mpidr_el1" : "=r"(mpidr));
	u32 cpu = (u32)((mpidr & 0xFU) | (((mpidr >> 8) & 0xFU) << 4));
	u32 rfl = LOKI_SMC_FLAG_VALID | (is_kernel_booted() ? LOKI_SMC_FLAG_OS_STAGE : 0U);
#ifdef LOKI_EL3_UNIV_SMC_TAP
	if (caller_flags & 1U)
		rfl |= LOKI_SMC_FLAG_NORMAL_WORLD;
	if (caller_flags & 0x100U)
		rfl |= (1U << 7);	/* pre-call marker */
#else
	if (is_normal_world())
		rfl |= LOKI_SMC_FLAG_NORMAL_WORLD;
#endif

	const u64 rbase = LOKI_EL3_RING_PHYS;

	if (!st->early_frozen) {
		u64 eseq = loki_atomic_inc_u64(&st->early_seq);
		if (eseq < (u64)LOKI_EL3_EARLY_CAPACITY) {
			volatile struct loki_smc_ring_hdr *ehdr =
				(volatile struct loki_smc_ring_hdr *)rbase;
			volatile u64 *rec = (volatile u64 *)(rbase + LOKI_EL3_RING_HDR_SIZE +
							     (eseq << 6));
			rec[0] = read_cntpct();
			rec[1] = (u64)fid | ((u64)cpu << 32) | ((u64)(rfl | LOKI_SMC_FLAG_EARLY) << 48);
			rec[2] = a1;
			rec[3] = a2;
			rec[4] = a3;
			rec[5] = a4;
			rec[6] = r0;
			rec[7] = r1;
			__asm__ volatile("dmb sy" ::: "memory");
			if (eseq + 1ULL > ehdr->write_seq)
				ehdr->write_seq = eseq + 1ULL;
		}
		if (kboot)
			st->early_frozen = 1U;
	}

	{
		u64 cseq = loki_atomic_inc_u64(&st->cont_seq);
		u32 slot = (u32)(cseq % (u64)LOKI_EL3_CONT_CAPACITY);
		volatile struct loki_smc_ring_hdr *chdr =
			(volatile struct loki_smc_ring_hdr *)(rbase + LOKI_EL3_CONT_OFF);
		volatile u64 *rec = (volatile u64 *)(rbase + LOKI_EL3_CONT_OFF +
						     LOKI_EL3_RING_HDR_SIZE +
						     ((u64)slot << 6));
		rec[0] = read_cntpct();
		rec[1] = (u64)fid | ((u64)cpu << 32) | ((u64)rfl << 48);
		rec[2] = a1;
		rec[3] = a2;
		rec[4] = a3;
		rec[5] = a4;
		rec[6] = r0;
		rec[7] = r1;
		__asm__ volatile("dmb sy" ::: "memory");
		if (cseq + 1ULL > chdr->write_seq)
			chdr->write_seq = cseq + 1ULL;
	}

	(void)loki_atomic_inc_u64(&st->write_seq);
	__asm__ volatile("dmb sy" ::: "memory");
}
