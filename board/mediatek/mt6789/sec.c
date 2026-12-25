/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * board/mediatek/mt6789/sec.c — Loki sec (EL3) U-Boot client.
 *
 * See sec.h. The hook is installed by bl2_ext at BL31 load time.
 * This file only talks to it via SMCs, manages the persistent config
 * in the `para` partition, and enables tracing early when configured.
 */
#include <blk.h>
#include <cpu_func.h>
#include <env.h>
#include <errno.h>
#include <log.h>
#include <malloc.h>
#include <part.h>
#include <u-boot/crc.h>
#include <asm/io.h>
#include <asm/ptrace.h>
#include <asm/system.h>
#include <linux/kernel.h>
#include <linux/string.h>
#include "sec.h"

/* Loki EL3 commands, from loki/sec/el3_abi.h. Must match. */
#define LOKI_EL3_SIP_FID64		0xC2000FF0U
#define LOKI_EL3_CMD_PING		0U
#define LOKI_EL3_CMD_TRACE_CTRL		1U
#define LOKI_EL3_CMD_TRACE_STATUS	2U
#define LOKI_EL3_CMD_READ_RING		3U
#define LOKI_EL3_CMD_FREEZE_EARLY	4U
#define LOKI_EL3_CMD_FW_GATE		5U
#define LOKI_EL3_CMD_STAGE_COPY		8U
#define LOKI_EL3_CMD_EXT_LOAD		9U
#define LOKI_EL3_CMD_LOCK_OS		10U
#define LOKI_EL3_CMD_MARK		11U
#define LOKI_EL3_CMD_HYP_PREP		13U
#define LOKI_EL3_MAGIC			0x4C4F4B49U
#define LOKI_EL3_ST_EXT_LOADED		(1U << 4)

#define LOKI_SUBPART_MAGIC		0x494B4F4CU	/* "LOKI" */
#define LOKI_SUBPART_VERSION		3U
#define BCB_OFF				2048U
#define BCB_MAGIC			0x42414342U	/* "BCAB" */

struct loki_subpart_hdr {
	u32 magic;
	u32 version;
	u8 build_id[32];
	u32 flags;
	u32 payload_off;
	u32 payload_sz;
	u32 crc32;
	u8 reserved[8];
};

_Static_assert(sizeof(struct loki_subpart_hdr) == 64U,
	       "loki_subpart_hdr must be 64 bytes");

int loki_sec_smc(u32 cmd, u64 a1, u64 a2, u64 a3,
		 u64 *out1, u64 *out2, u64 *out3)
{
	struct pt_regs regs;

	memset(&regs, 0, sizeof(regs));
	regs.regs[0] = (u64)LOKI_EL3_SIP_FID64;
	regs.regs[1] = (u64)cmd;
	regs.regs[2] = a1;
	regs.regs[3] = a2;
	regs.regs[4] = a3;
	smc_call(&regs);
	if (out1)
		*out1 = regs.regs[1];
	if (out2)
		*out2 = regs.regs[2];
	if (out3)
		*out3 = regs.regs[3];
	return (int)(s32)regs.regs[0];
}

int loki_sec_is_present(void)
{
	/* PING returns the magic in out[0], which is loki_sec_smc's
	 * return value. */
	int rc = loki_sec_smc(LOKI_EL3_CMD_PING, 0, 0, 0, NULL, NULL, NULL);
	return rc == (int)LOKI_EL3_MAGIC;
}

int loki_sec_enable(u32 filter_mask)
{
	return loki_sec_smc(LOKI_EL3_CMD_TRACE_CTRL, 1, filter_mask, 0,
			    NULL, NULL, NULL);
}

int loki_sec_disable(void)
{
	return loki_sec_smc(LOKI_EL3_CMD_TRACE_CTRL, 0, 0, 0,
			    NULL, NULL, NULL);
}

int loki_sec_fw_gate(int enable)
{
	return loki_sec_smc(LOKI_EL3_CMD_FW_GATE, enable ? 1ULL : 0ULL, 0, 0,
			    NULL, NULL, NULL);
}

int loki_sec_mark(u32 source, u32 payload, u64 *seq_out)
{
	u64 seq = 0;
	int rc = loki_sec_smc(LOKI_EL3_CMD_MARK, (u64)source, (u64)payload, 0,
			      seq_out ? &seq : NULL, NULL, NULL);
	if (seq_out)
		*seq_out = seq;
	return rc;
}

int loki_sec_status_full(u32 *status, u64 *write_seq,
			 u64 *early_seq, u64 *cont_seq)
{
	u64 seq = 0, eseq = 0, cseq = 0;
	int rc = loki_sec_smc(LOKI_EL3_CMD_TRACE_STATUS, 0, 0, 0,
			      &seq, &eseq, &cseq);
	if (rc < 0)
		return rc;
	if (status)
		*status = (u32)rc;
	if (write_seq)
		*write_seq = seq;
	if (early_seq)
		*early_seq = eseq;
	if (cont_seq)
		*cont_seq = cseq;
	return 0;
}

int loki_sec_status(u32 *status, u64 *write_seq)
{
	return loki_sec_status_full(status, write_seq, NULL, NULL);
}

int loki_sec_ring_read(u64 off, u64 *buf, u32 len)
{
	u32 i;

	if ((off & 7ULL) != 0ULL || (len & 7U) != 0U ||
	    off + len > (u64)LOKI_SEC_RING_SIZE)
		return -EINVAL;
	for (i = 0; i < len; i += 24U) {
		u64 v[3] = { 0, 0, 0 };
		u64 smc_off = off + i;
		u32 rem = (len - i) / 8U;
		u32 n = rem < 3U ? rem : 3U;
		u32 shift = 0U;
		u32 k;
		int rc;

		if (smc_off + 24ULL > (u64)LOKI_SEC_RING_SIZE) {
			u64 aligned = (u64)LOKI_SEC_RING_SIZE - 24ULL;
			shift = (u32)((smc_off - aligned) / 8ULL);
			smc_off = aligned;
		}
		rc = loki_sec_smc(LOKI_EL3_CMD_READ_RING, smc_off, 0, 0,
				  &v[0], &v[1], &v[2]);
		if (rc != 0)
			return rc;
		for (k = 0; k < n; k++)
			buf[i / 8U + k] = v[shift + k];
	}
	return 0;
}

/* Find the `para` partition on scsi 2. Returns 0 on success. */
static int sec_para_partition(struct blk_desc **desc_out,
			      struct disk_partition *info)
{
	struct blk_desc *desc;

	desc = blk_get_dev("scsi", 2);
	if (!desc)
		return -ENODEV;
	if (blk_dselect_hwpart(desc, 0))
		return -ENODEV;
	if (part_get_info_by_name(desc, "para", info) < 0)
		return -ENODEV;
	*desc_out = desc;
	return 0;
}

int loki_sec_cfg_read(struct loki_sec_cfg *cfg)
{
	struct blk_desc *desc;
	struct disk_partition info;
	u32 blksz, cnt;
	void *buf;
	int ret;

	ret = sec_para_partition(&desc, &info);
	if (ret)
		return ret;
	blksz = desc->blksz;
	buf = malloc(blksz);
	if (!buf)
		return -ENOMEM;
	cnt = 1;
	if (blk_dread(desc, info.start, cnt, buf) != cnt) {
		free(buf);
		return -EIO;
	}
	memcpy(cfg, buf, sizeof(*cfg));
	free(buf);
	if (cfg->magic != LOKI_SEC_CFG_MAGIC)
		return -ENOENT;
	if (cfg->version != LOKI_SEC_CFG_VERSION)
		return -ENOENT;
	if (cfg->crc32 != crc32(0, (const u8 *)cfg, 20))
		return -ENOENT;
	return 0;
}

int loki_sec_cfg_write(const struct loki_sec_cfg *cfg_in)
{
	struct blk_desc *desc;
	struct disk_partition info;
	struct loki_sec_cfg cfg;
	u32 blksz;
	void *buf;
	int ret;

	ret = sec_para_partition(&desc, &info);
	if (ret)
		return ret;
	blksz = desc->blksz;
	buf = malloc(blksz);
	if (!buf)
		return -ENOMEM;
	/* Read-modify-write the first block, to preserve the rest. */
	if (blk_dread(desc, info.start, 1, buf) != 1) {
		free(buf);
		return -EIO;
	}
	memcpy(&cfg, cfg_in, sizeof(cfg));
	cfg.magic = LOKI_SEC_CFG_MAGIC;
	cfg.version = LOKI_SEC_CFG_VERSION;
	cfg.crc32 = crc32(0, (const u8 *)&cfg, 20);
	memcpy(buf, &cfg, sizeof(cfg));
	if (blk_dwrite(desc, info.start, 1, buf) != 1) {
		free(buf);
		return -EIO;
	}
	free(buf);
	return 0;
}

int loki_sec_lock_os(void)
{
	if (!loki_sec_is_present())
		return -ENODEV;
	return loki_sec_smc(LOKI_EL3_CMD_LOCK_OS, 0, 0, 0, NULL, NULL, NULL);
}

void loki_sec_boot_lock(void)
{
	(void)loki_sec_lock_os();
}

/*
 * U-Boot-path EL2 hyp entry. U-Boot runs at EL2; EL3 fills the shared
 * LKHP handoff record with the final kernel entry/FDT and returns the
 * hyp entry. U-Boot then jumps to it at EL2 after cache cleanup.
 * Returns NULL if hyp is absent, the hook is missing, or U-Boot is not
 * currently at EL2, so the caller keeps the native EL2 boot path.
 */
void *loki_hyp_boot_prepare(void *fdt, void *kernel_ep)
{
	u64 el, entry = 0;
	int rc;

	__asm__ volatile("mrs %0, CurrentEL" : "=r"(el));
	if (((el >> 2) & 3U) != 2U)
		return NULL;
	if (!loki_sec_is_present())
		return NULL;
	rc = loki_sec_smc(LOKI_EL3_CMD_HYP_PREP,
			  (u64)(uintptr_t)kernel_ep, (u64)(uintptr_t)fdt, 1ULL,
			  &entry, NULL, NULL);
	if (rc != 0 || entry == 0ULL)
		return NULL;
	return (void *)(uintptr_t)entry;
}

void loki_hyp_boot_jump(void *entry)
{
	/* Enter hyp at EL2 (same EL as U-Boot). Hyp drops to the real
	 * kernel at EL1h using the LKHP record prepared above. */
	__asm__ volatile("msr daifset, #0xf\n"
			 "isb\n"
			 "br %0\n"
			 :
			 : "r"((u64)(uintptr_t)entry)
			 : "memory");
	__builtin_unreachable();
}

int loki_sec_early_enable(void)
{
	struct loki_sec_cfg cfg;

	if (!loki_sec_is_present()) {
		log_warning("loki sec: hook not present\n");
		return -ENODEV;
	}
	/* Loki sec enables the tracer unconditionally at the first MTK SiP
	 * SMC inside BL31. Apply a persisted filter mask if the user saved
	 * one (sec filter <mask>), otherwise keep the BL31 default. */
	if (loki_sec_cfg_read(&cfg) == 0 && cfg.enabled)
		(void)loki_sec_enable(cfg.filter_mask);
	return 0;
}
