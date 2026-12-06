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
#include "firmware.h"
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

int loki_sec_status(u32 *status, u64 *write_seq)
{
	u64 seq = 0;
	int rc = loki_sec_smc(LOKI_EL3_CMD_TRACE_STATUS, 0, 0, 0,
			      &seq, NULL, NULL);
	if (rc < 0)
		return rc;
	if (status)
		*status = (u32)rc;
	if (write_seq)
		*write_seq = seq;
	return 0;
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

int loki_sec_is_ext_loaded(void)
{
	u32 status = 0;

	if (loki_sec_status(&status, NULL) != 0)
		return 0;
	return (status & LOKI_EL3_ST_EXT_LOADED) != 0U;
}

static int sec_resolve_lk_part(char *part_out, size_t part_sz)
{
	const char *slot = env_get("android_slot");
	u8 probe;

	if (slot && (strcmp(slot, "_b") == 0 || strcmp(slot, "b") == 0)) {
		strlcpy(part_out, "lk_b", part_sz);
		if (loki_fw_read_part(part_out, 0, 1, &probe) == 0)
			return 0;
	} else if (slot && (strcmp(slot, "_a") == 0 || strcmp(slot, "a") == 0)) {
		strlcpy(part_out, "lk_a", part_sz);
		if (loki_fw_read_part(part_out, 0, 1, &probe) == 0)
			return 0;
	} else {
		u8 bcb[32];

		if (loki_fw_read_part("misc", BCB_OFF, sizeof(bcb), bcb) == 0) {
			u32 magic = *(u32 *)(bcb + 4);
			u32 crc_stored = *(u32 *)(bcb + 28);
			u32 crc = crc32(0, bcb, 28);

			if (magic == BCB_MAGIC && bcb[8] == 1 && crc == crc_stored) {
				u16 pri_a = *(u16 *)(bcb + 12) & 0xfU;
				u16 pri_b = *(u16 *)(bcb + 14) & 0xfU;

				strlcpy(part_out, (pri_a < pri_b) ? "lk_b" : "lk_a",
					part_sz);
				if (loki_fw_read_part(part_out, 0, 1, &probe) == 0)
					return 0;
			}
		}
	}

	strlcpy(part_out, "lk", part_sz);
	if (loki_fw_read_part(part_out, 0, 1, &probe) == 0)
		return 0;
	return -ENODEV;
}

int loki_sec_load_stage2(void)
{
	struct loki_subpart_hdr loki_hdr;
	const struct loki_subpart_hdr *sec_hdr;
	u32 raw_max = (u32)sizeof(struct loki_subpart_hdr) + LOKI_SEC_EXT_MAX_SIZE;
	char part_name[16];
	u8 *raw = NULL;
	u8 *stage = NULL;
	u32 copy_sz, alloc_sz, calc_crc;
	int loaded, ret;

	if (!loki_sec_is_present())
		return -ENODEV;
	if (loki_sec_is_ext_loaded())
		return 0;

	ret = sec_resolve_lk_part(part_name, sizeof(part_name));
	if (ret != 0)
		return ret;

	ret = loki_fw_load_head(part_name, "loki", &loki_hdr, sizeof(loki_hdr));
	if (ret < (int)sizeof(loki_hdr))
		return ret < 0 ? ret : -EINVAL;
	if (loki_hdr.magic != LOKI_SUBPART_MAGIC ||
	    loki_hdr.version != LOKI_SUBPART_VERSION) {
		log_err("loki sec: bad 'loki' header in %s\n", part_name);
		return -EINVAL;
	}

	raw = malloc(raw_max);
	if (!raw)
		return -ENOMEM;

	loaded = loki_fw_load(part_name, "loki_sec", raw, raw_max);
	if (loaded < (int)sizeof(*sec_hdr)) {
		ret = loaded < 0 ? loaded : -EINVAL;
		goto out_free_raw;
	}

	sec_hdr = (const struct loki_subpart_hdr *)raw;
	if (sec_hdr->magic != LOKI_SUBPART_MAGIC ||
	    sec_hdr->version != LOKI_SUBPART_VERSION) {
		log_err("loki sec: bad 'loki_sec' header in %s\n", part_name);
		ret = -EINVAL;
		goto out_free_raw;
	}
	if (memcmp(sec_hdr->build_id, loki_hdr.build_id, 32) != 0) {
		log_err("loki sec: build_id mismatch between 'loki' and 'loki_sec'\n");
		ret = -EACCES;
		goto out_free_raw;
	}
	if (sec_hdr->payload_off < sizeof(*sec_hdr) ||
	    sec_hdr->payload_sz < 16U ||
	    sec_hdr->payload_sz > LOKI_SEC_EXT_MAX_SIZE ||
	    sec_hdr->payload_off + sec_hdr->payload_sz > (u32)loaded) {
		log_err("loki sec: invalid 'loki_sec' payload bounds\n");
		ret = -EINVAL;
		goto out_free_raw;
	}
	calc_crc = crc32(0, raw + sec_hdr->payload_off, sec_hdr->payload_sz);
	if (calc_crc != sec_hdr->crc32) {
		log_err("loki sec: 'loki_sec' CRC32 mismatch (0x%08x != 0x%08x)\n",
			calc_crc, sec_hdr->crc32);
		ret = -EILSEQ;
		goto out_free_raw;
	}

	copy_sz = ALIGN(sec_hdr->payload_sz, 4U);
	alloc_sz = ALIGN(copy_sz, 4096U);
	stage = memalign(4096, alloc_sz);
	if (!stage) {
		ret = -ENOMEM;
		goto out_free_raw;
	}
	memset(stage, 0, alloc_sz);
	memcpy(stage, raw + sec_hdr->payload_off, sec_hdr->payload_sz);
	flush_dcache_range((unsigned long)stage, (unsigned long)stage + alloc_sz);

	ret = loki_sec_smc(LOKI_EL3_CMD_STAGE_COPY, LOKI_SEC_EXT_BASE,
			   (u64)virt_to_phys(stage), copy_sz,
			   NULL, NULL, NULL);
	memset(stage, 0, alloc_sz);
	free(stage);
	if (ret != 0) {
		log_err("loki sec: STAGE_COPY failed: %d\n", ret);
		goto out_free_raw;
	}

	ret = loki_sec_smc(LOKI_EL3_CMD_EXT_LOAD, sec_hdr->payload_sz,
			   0, 0, NULL, NULL, NULL);
	if (ret != 0) {
		log_err("loki sec: EXT_LOAD failed: %d\n", ret);
		goto out_free_raw;
	}

	log_info("loki sec: loaded Stage-2 from %s (%u bytes)\n",
		 part_name, sec_hdr->payload_sz);
	ret = 0;

out_free_raw:
	free(raw);
	return ret;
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

int loki_sec_early_enable(void)
{
	struct loki_sec_cfg cfg;
	int ret;

	ret = loki_sec_cfg_read(&cfg);
	if (ret == -ENOENT)
		return 1;	/* no config, sec not enabled */
	if (ret != 0)
		return ret;
	if (!cfg.enabled)
		return 1;	/* sec not enabled */
	if (!loki_sec_is_present()) {
		log_warning("loki sec: enabled in para but hook not present\n");
		return -ENODEV;
	}
	ret = loki_sec_load_stage2();
	if (ret != 0) {
		log_warning("loki sec: Stage-2 load failed: %d\n", ret);
		return ret;
	}
	ret = loki_sec_enable(cfg.filter_mask ? cfg.filter_mask :
			      LOKI_SEC_FILTER_DEFAULT);
	if (ret != 0) {
		log_warning("loki sec: enable failed: %d\n", ret);
		return ret;
	}
	log_info("loki sec: tracing enabled (filter 0x%x)\n",
		 cfg.filter_mask ? cfg.filter_mask : LOKI_SEC_FILTER_DEFAULT);
	return 0;
}
