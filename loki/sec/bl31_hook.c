/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/sec/bl31_hook.c — EL3 BL31 Stage-1 SiP multiplexer, Stage-2 loader,
 * and fast-path dual-ring SMC tracer.
 *
 * Stage-1 lives inside the 2 KiB BL31 RX tail budget. Ring mapping and
 * extended control commands (TRACE_CTRL, READ_RING, FREEZE_EARLY) live in
 * the Stage-2 `loki_sec` subpartition (el3_ext.bin) loaded by U-Boot via
 * STAGE_COPY + EXT_LOAD.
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

static int el3_mmap_rm(u64 va, u64 sz)
{
	return ((bl31_mmap_rm_fn)LOKI_EL3_BL31_MMAP_REMOVE_DYNAMIC_REGION)(va, sz);
}

static void copy_u32_pou(u64 dst_va, u64 src_va, u32 byte_len)
{
	volatile u32 *d = (volatile u32 *)dst_va;
	volatile u32 *s = (volatile u32 *)src_va;
	u32 words = byte_len >> 2;
	for (u32 i = 0U; i < words; i++)
		d[i] = s[i];
	for (u64 addr = dst_va & ~63ULL; addr < dst_va + (u64)byte_len; addr += 64ULL)
		__asm__ volatile("dc cvau, %0" :: "r"(addr) : "memory");
	__asm__ volatile("dsb ish" ::: "memory");
}

void loki_el3_ctrl_dispatch(u64 cmd, u64 a1, u64 a2, u64 a3, u64 *out, u64 flags)
{
	struct loki_el3_state *const st = el3_state();
	const u64 ring_pa = LOKI_EL3_RING_PHYS;
	u32 c = (u32)cmd;
	int rc = 0;

	/* Delegate to Stage-2 (el3_ext.bin) once loaded, except loader cmds. */
	if (st->ext_entry && c != LOKI_EL3_CMD_STAGE_COPY && c != LOKI_EL3_CMD_EXT_LOAD) {
		((loki_el3_ext_fn)st->ext_entry)(cmd, a1, a2, a3, out, flags);
		return;
	}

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

	if (c == LOKI_EL3_CMD_STAGE_COPY) {
		if (st->ext_entry) {
			rc = -4;
			goto out_rc;
		}
		if (a1 != LOKI_EL3_EXT_BASE || (a2 & 0xFFFULL) != 0ULL ||
		    a3 == 0ULL || (a3 & 3ULL) != 0ULL || a3 > (u64)LOKI_EL3_STAGE_MAX_SIZE)
			goto err_arg;
		u64 msz = (a3 + 0xFFFULL) & ~0xFFFULL;
		int r1 = el3_mmap_add(a2, msz, LOKI_EL3_RING_MT_ATTR);
		rc = r1;
		if (r1 == 0 || r1 == -1) {
			int r2 = el3_mmap_add(a1, msz, LOKI_EL3_EXT_RW_MT_ATTR);
			rc = r2;
			if (r2 == 0 || r2 == -1) {
				copy_u32_pou(a1, a2, (u32)a3);
				rc = 0;
			}
			if (r2 == 0)
				(void)el3_mmap_rm(a1, msz);
			if (r1 == 0)
				(void)el3_mmap_rm(a2, msz);
		}
		goto out_rc;
	}

	if (c == LOKI_EL3_CMD_EXT_LOAD) {
		volatile u32 *ext = (volatile u32 *)LOKI_EL3_EXT_BASE;
		if (a1 < 16ULL || a1 > (u64)LOKI_EL3_EXT_CODE_SIZE)
			goto err_arg;
		if (st->ext_entry) {
			out[1] = (u64)ext;
			goto out_rc;
		}
		rc = el3_mmap_add((u64)ext, (a1 + 0xFFFULL) & ~0xFFFULL,
				  LOKI_EL3_EXT_RX_MT_ATTR);
		if (rc == 0) {
			__asm__ volatile("ic ialluis\n\tdsb ish\n\tisb" ::: "memory");
			if (ext[1] == LOKI_EL3_EXT_MAGIC &&
			    ext[2] == LOKI_EL3_ABI_VERSION)
				st->ext_entry = (u64)ext;
			else
				rc = -2;
		}
		out[1] = (u64)ext;
		goto out_rc;
	}

	rc = (c <= LOKI_EL3_CMD_FREEZE_EARLY) ? -3 : -1;
	goto out_rc;

err_arg:
	rc = -2;
out_rc:
	out[0] = (u64)(s64)rc;
}

void loki_el3_log_smc(u32 fid, u64 a1, u64 a2, u64 a3, u64 a4, u64 r0, u64 r1)
{
	struct loki_el3_state *const st = el3_state();

	if (!st->trace_enabled || !st->ring_mapped)
		return;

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
