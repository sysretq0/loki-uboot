/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/sec/bl31_hook.c — EL3 BL31 Stage-1 SiP multiplexer and SMC tracer.
 *
 * Adapted from old Loki payload/sec/bl31_hook.c. The differences:
 *
 * - Two rings, not one. Early ring (64 KiB, 1024 records) at the ring
 *   base, frozen after early boot. Continuous ring (448 KiB, 7167
 *   records) at ring base + 64 KiB, circular, always recording.
 *   The split is the point: early is frozen so firmware loading SMCs
 *   are never overwritten; continuous is circular so it always shows
 *   recent SMCs.
 * - No lazy ring mapping. The ring is mapped when TRACE_CTRL enables
 *   tracing. The log function never maps. If the ring is not mapped,
 *   the SMC is dropped. This fixes the old weakness where early SMCs
 *   were lost because the ring was not mapped yet.
 * - NS flag. Each record carries a NORMAL_WORLD flag (bit 2), 1 for
 *   normal world (EL1/EL2, U-Boot/kernel), 0 for secure world
 *   (EL3/Secure EL1, TEE). Read from SCR_EL3.NS at log time.
 * - Early ring freeze. When the kernel boot FID (0xC2000115) is seen,
 *   early boot is over and the early ring freezes. An explicit
 *   FREEZE_EARLY command also freezes it.
 * - No Stage-2, no hyp, no sec_dump, no emimpu. Those come later.
 *   This file is the Stage-1 hook and tracer only. It must stay small
 *   enough to fit the 2 KiB BL31 RX tail budget.
 */
#include <stdint.h>
#include "el3_abi.h"
#include "target_config.h"

typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int64_t  s64;

struct loki_el3_state {
	volatile u32 trace_enabled;
	volatile u32 ring_mapped;
	volatile u32 filter_mask;
	volatile u32 flags;
	volatile u32 map_err;
	volatile u32 early_frozen;
	volatile u64 write_seq;
	volatile u64 early_seq;
	volatile u64 cont_seq;
	volatile u64 reserved[2];	/* reserved[1] (+56) is the init flag, set by the assembly */
};

_Static_assert(sizeof(struct loki_el3_state) == 64U,
	       "loki_el3_state must be 64 bytes");

typedef int (*bl31_mmap_dyn_fn)(u64 base_pa, u64 base_va, u64 size, u32 attr);

extern u64 loki_atomic_inc_u64(volatile u64 *ptr);

static inline struct loki_el3_state *el3_state(void)
{
	return (struct loki_el3_state *)(u64)LOKI_EL3_BL31_STATE_ADDR;
}

static inline u64 read_cntpct(void)
{
	u64 v;
	__asm__ volatile("mrs %0, cntpct_el0" : "=r"(v));
	return v;
}

static inline int is_kernel_booted(void)
{
	return (*(volatile u8 *)(u64)LOKI_EL3_BL31_KERNEL_BOOTED_FLAG) != 0;
}

static inline int is_normal_world(void)
{
	u64 scr;
	__asm__ volatile("mrs %0, scr_el3" : "=r"(scr));
	return (scr & 1ULL) != 0ULL;	/* SCR_EL3.NS: 1 = normal, 0 = secure */
}

static __attribute__((noinline)) int el3_mmap_add(u64 pa, u64 sz, u32 attr)
{
	return ((bl31_mmap_dyn_fn)LOKI_EL3_BL31_MMAP_ADD_DYNAMIC_REGION)(pa, pa, sz, attr);
}

static void zero_64(volatile void *p)
{
	volatile u64 *z = (volatile u64 *)p;
	for (int i = 0; i < 8; i++)
		z[i] = 0ULL;
}

static void init_ring_hdr(volatile struct loki_smc_ring_hdr *hdr, u32 capacity)
{
	zero_64(hdr);
	hdr->version = LOKI_EL3_RING_VERSION;
	hdr->capacity = capacity;
	hdr->rec_size = LOKI_EL3_RING_REC_SIZE;
	hdr->boot_cntpct = read_cntpct();
	__asm__ volatile("dmb sy" ::: "memory");
	hdr->magic = LOKI_EL3_RING_MAGIC;
}

/*
 * loki_el3_ring_ensure_mapped - map the SMC ring and init its headers.
 *
 * Maps the whole 512 KiB ring into BL31 and initialises the early
 * and continuous ring headers (or restores the sequence numbers
 * from existing headers). Sets ring_mapped=1 on success.
 * Returns 0 on success, or the mmap error code on failure.
 * Used by TRACE_CTRL and by the lazy trace-on-boot path in
 * loki_el3_log_smc, so the code is shared, not duplicated.
 */
static int loki_el3_ring_ensure_mapped(struct loki_el3_state *st, u64 ring_pa)
{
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
	} else {
		st->write_seq = ehdr->write_seq + chdr->write_seq;
		st->early_seq = ehdr->write_seq;
		st->cont_seq = chdr->write_seq;
	}
	ehdr->filter_mask = st->filter_mask;
	chdr->filter_mask = st->filter_mask;
	ehdr->flags = st->flags;
	chdr->flags = st->flags;
	__asm__ volatile("dmb sy" ::: "memory");
	return 0;
}

void loki_el3_ctrl_dispatch(u64 cmd, u64 a1, u64 a2, u64 a3, u64 *out, u64 flags)
{
	struct loki_el3_state *const st = el3_state();
	const u64 ring_pa = LOKI_EL3_RING_PHYS;
	u32 c = (u32)cmd;
	int rc = 0;
	(void)flags;

	if (c == LOKI_EL3_CMD_PING) {
		out[0] = (u64)LOKI_EL3_MAGIC;
		out[1] = (u64)LOKI_EL3_ABI_VERSION;
		out[2] = ring_pa;
		out[3] = (u64)LOKI_EL3_RING_SIZE;
		return;
	}

	if (c == LOKI_EL3_CMD_TRACE_STATUS) {
		out[0] = (u64)(st->trace_enabled | (st->ring_mapped << 1) |
			       (st->early_frozen << 2) | ((u32)is_kernel_booted() << 3));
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
		u32 enable = (a1 != 0ULL);
		st->filter_mask = (u32)a2;
		st->flags = (u32)a3 & LOKI_EL3_FLAG_ALLOW_OS_CTRL;
		if (enable) {
			/* Map the whole 512 KiB ring now, not lazily.
			 * If mapping fails, tracing stays off. */
			if (((u32)a3 & LOKI_EL3_FLAG_RESET_RING) && st->ring_mapped) {
				/* Force a fresh ring: clear the magic so
				 * the ensure function re-initialises it.
				 * Only when already mapped; otherwise the
				 * write would fault on unmapped memory. */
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
		if (!st->ring_mapped)
			goto err_arg;
		if ((a1 & 7ULL) != 0ULL || a1 + 24ULL > (u64)LOKI_EL3_RING_SIZE)
			goto err_arg;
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

	if (c == LOKI_EL3_CMD_FW_GATE) {
		*(volatile u32 *)(u64)LOKI_EL3_BL31_LK_PHASE_FLAG =
			(a1 != 0ULL) ? 1U : 0U;
		__asm__ volatile("dmb sy" ::: "memory");
		goto out_rc;
	}

	rc = -1;	/* unknown command */
	goto out_rc;

err_arg:
	rc = -2;
out_rc:
	out[0] = (u64)(s64)rc;
}

/* Log one SMC. Called from the hook trampoline after the stock handler
 * returns, with the SMC args and return values.
 * fid is the SMC FID. a1..a4 are the SMC args (x1..x4). r0/r1 are the
 * return values (x0/x1 after the handler returns).
 * The NS flag is read here from SCR_EL3, so each record knows whether
 * the SMC came from normal world (1) or secure world (0).
 */
void loki_el3_log_smc(u32 fid, u64 a1, u64 a2, u64 a3, u64 a4, u64 r0, u64 r1)
{
	struct loki_el3_state *const st = el3_state();
	const u64 ring_pa = LOKI_EL3_RING_PHYS;

	if (!st->trace_enabled)
		return;

	/*
	 * Lazy ring mapping for trace-on-boot. When the hook is
	 * configured to trace from the first SIP call (before
	 * U-Boot runs), the assembly init sets trace_enabled=1
	 * but the ring is not mapped yet. Map it here, on the
	 * first SMC that needs logging. If mapping fails, drop
	 * the SMC (do not fault). This is the same mapping the
	 * TRACE_CTRL handler does when U-Boot enables tracing.
	 */
	if (!st->ring_mapped) {
		if (loki_el3_ring_ensure_mapped(st, ring_pa) != 0)
			return;
	}

	u32 fmask = st->filter_mask;
	u32 fid32 = fid & 0xBFFFFFFFU;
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

	/* Freeze the early ring when the kernel boot SMC is seen.
	 * Early boot is over. The early ring holds the firmware loading SMCs. */
	if ((fid32 == LOKI_EL3_FID_KERNEL_BOOT32) ||
	    (fid == LOKI_EL3_FID_KERNEL_BOOT64))
		st->early_frozen = 1U;

	u64 mpidr;
	__asm__ volatile("mrs %0, mpidr_el1" : "=r"(mpidr));
	u32 cpu = (u32)((mpidr & 0xFU) | (((mpidr >> 8) & 0xFU) << 4));
	u32 rfl = LOKI_SMC_FLAG_VALID | (is_kernel_booted() ? LOKI_SMC_FLAG_OS_STAGE : 0U);
	if (is_normal_world())
		rfl |= LOKI_SMC_FLAG_NORMAL_WORLD;

	const u64 rbase = LOKI_EL3_RING_PHYS;

	/* Early ring: write until frozen or full. Frozen means the
	 * firmware loading SMCs are never overwritten. */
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
	}

	/* Continuous ring: circular, always recording. */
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
