// SPDX-License-Identifier: GPL-2.0-only
/*
 * board/mediatek/mt6789/expdb.c — Append U-Boot diagnostics to MTK
 * expdb PL_LOG_STORE tail (last 2 MiB of the `expdb` partition).
 *
 * Stock LK's logstore_flush (0x50F5C324) writes boot text sequentially into
 * `[expdb_end - 0x200000 .. expdb_end - blksz)` and keeps a 52-byte header +
 * 16x12-byte ring descriptors in the final block of `expdb`:
 *   +0x00: magic = 0x785690EF
 *   +0x04: cur_off (byte offset inside data region)
 *   +0x08: total_sz
 *   +0x0C: rec_idx (0..15)
 *   +0x18: flag = 0x22222222
 *   +0x34: rec[16] = { u32 type, u32 start, u32 end }
 */

#include <blk.h>
#include <errno.h>
#include <linux/kernel.h>
#include <linux/string.h>
#include <malloc.h>
#include <part.h>
#include <stdarg.h>
#include <vsprintf.h>
#include "expdb.h"

#define EXPDB_LOGSTORE_WINDOW	0x200000ULL
#define EXPDB_LOGSTORE_MAGIC	0x785690EFU
#define EXPDB_LOGSTORE_FLAG	0x22222222U
#define EXPDB_MAX_RECS		16U
#define EXPDB_REC_TYPE_LOG	1U

struct expdb_log_rec {
	u32 type;
	u32 start;
	u32 end;
};

struct expdb_log_hdr {
	u32 magic;
	u32 cur_off;
	u32 total_sz;
	u32 rec_idx;
	u32 rsv0[2];
	u32 flag;
	u32 rsv1[6];
	struct expdb_log_rec rec[EXPDB_MAX_RECS];
};

_Static_assert(sizeof(struct expdb_log_hdr) == 52U + 16U * 12U,
	       "expdb_log_hdr layout mismatch");

static int expdb_rw_range(struct blk_desc *desc, const struct disk_partition *info,
			  u64 part_byte_off, const u8 *src, u32 len)
{
	u32 blksz = desc->blksz;
	u8 *blkbuf;
	u32 done = 0;

	if (!blksz)
		return -EINVAL;
	blkbuf = malloc(blksz);
	if (!blkbuf)
		return -ENOMEM;

	while (done < len) {
		u64 cur = part_byte_off + done;
		lbaint_t lba = info->start + (lbaint_t)(cur / blksz);
		u32 in_blk = (u32)(cur % blksz);
		u32 chunk = min_t(u32, len - done, blksz - in_blk);

		if (in_blk != 0 || chunk < blksz) {
			if (blk_dread(desc, lba, 1, blkbuf) != 1) {
				free(blkbuf);
				return -EIO;
			}
		}
		memcpy(blkbuf + in_blk, src + done, chunk);
		if (blk_dwrite(desc, lba, 1, blkbuf) != 1) {
			free(blkbuf);
			return -EIO;
		}
		done += chunk;
	}

	free(blkbuf);
	return 0;
}

int loki_expdb_write(const char *msg, size_t len)
{
	struct blk_desc *desc;
	struct disk_partition info;
	struct expdb_log_hdr *hdr;
	u8 *tail_blk;
	u64 part_bytes, base_off;
	u32 blksz, data_cap, cur_off, rec_idx, write_len;
	lbaint_t hdr_lba;
	int ret;

	if (!msg || !len)
		return 0;

	desc = blk_get_dev("scsi", 2);
	if (!desc)
		return -ENODEV;
	if (blk_dselect_hwpart(desc, 0))
		return -ENODEV;
	if (part_get_info_by_name(desc, "expdb", &info) < 0)
		return -ENODEV;

	blksz = desc->blksz;
	part_bytes = (u64)info.size * blksz;
	if (blksz < sizeof(*hdr) || part_bytes < EXPDB_LOGSTORE_WINDOW)
		return -ENOSPC;

	data_cap = (u32)(EXPDB_LOGSTORE_WINDOW - blksz);
	base_off = part_bytes - EXPDB_LOGSTORE_WINDOW;
	hdr_lba = info.start + info.size - 1;

	tail_blk = malloc(blksz);
	if (!tail_blk)
		return -ENOMEM;

	if (blk_dread(desc, hdr_lba, 1, tail_blk) != 1) {
		free(tail_blk);
		return -EIO;
	}

	hdr = (struct expdb_log_hdr *)tail_blk;
	if (hdr->magic != EXPDB_LOGSTORE_MAGIC) {
		memset(tail_blk, 0, blksz);
		hdr->magic = EXPDB_LOGSTORE_MAGIC;
		hdr->flag = EXPDB_LOGSTORE_FLAG;
	}

	cur_off = hdr->cur_off;
	if (cur_off >= data_cap)
		cur_off = 0U;
	rec_idx = hdr->rec_idx & (EXPDB_MAX_RECS - 1U);

	write_len = (len > data_cap) ? data_cap : (u32)len;
	if (cur_off + write_len <= data_cap) {
		ret = expdb_rw_range(desc, &info, base_off + cur_off,
				     (const u8 *)msg, write_len);
		if (ret)
			goto out_free;
		hdr->rec[rec_idx].type = EXPDB_REC_TYPE_LOG;
		hdr->rec[rec_idx].start = cur_off;
		hdr->rec[rec_idx].end = cur_off + write_len;
		cur_off += write_len;
		if (cur_off >= data_cap)
			cur_off = 0U;
	} else {
		u32 first = data_cap - cur_off;
		u32 rest = write_len - first;

		ret = expdb_rw_range(desc, &info, base_off + cur_off,
				     (const u8 *)msg, first);
		if (ret)
			goto out_free;
		ret = expdb_rw_range(desc, &info, base_off,
				     (const u8 *)msg + first, rest);
		if (ret)
			goto out_free;
		hdr->rec[rec_idx].type = EXPDB_REC_TYPE_LOG;
		hdr->rec[rec_idx].start = cur_off;
		hdr->rec[rec_idx].end = data_cap;
		rec_idx = (rec_idx + 1U) & (EXPDB_MAX_RECS - 1U);
		hdr->rec[rec_idx].type = EXPDB_REC_TYPE_LOG;
		hdr->rec[rec_idx].start = 0U;
		hdr->rec[rec_idx].end = rest;
		cur_off = rest;
	}

	hdr->cur_off = cur_off;
	hdr->rec_idx = (rec_idx + 1U) & (EXPDB_MAX_RECS - 1U);

	if (blk_dwrite(desc, hdr_lba, 1, tail_blk) != 1) {
		ret = -EIO;
		goto out_free;
	}
	ret = 0;

out_free:
	free(tail_blk);
	return ret;
}

int loki_expdb_printf(const char *fmt, ...)
{
	char buf[512];
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	if (n <= 0)
		return 0;
	if ((size_t)n >= sizeof(buf))
		n = sizeof(buf) - 1;
	return loki_expdb_write(buf, (size_t)n);
}
