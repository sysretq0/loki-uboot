/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * board/mediatek/mt6789/firmware.c — Loki stock-firmware loading.
 *
 * Stock LK loads firmware in io_task_start, before boot_linux:
 * SCP, SPM, DPM, modem. Failure of any of them aborts boot. See
 * docs/firmware-loading.md for the LK trace and the hardware-proven
 * SMC trace (2026-12-06). U-Boot reproduces those loads here, on
 * the Android boot path, before bootm starts the kernel.
 *
 * The shared loader helper mirrors stock LK's
 * 0x50F5BAAC(partition_name, image_name, dest, max_size). It
 * resolves the partition by name (same pattern as sec.c's
 * sec_para_partition: scsi 2, HW part 0), reads the first 512
 * bytes, checks the container magic, then extracts the named
 * sub-image.
 *
 * Container formats:
 * - mkimg (magic 0x58881688): a MediaTek mkimg container holding
 *   named sub-images. Layout is decoded in this repo, see
 *   scripts/loki-tools/mkimg.py and loki/stub/storage.c. The walk
 *   below is ported from the stub's loki_find_mkimg_subpart, which
 *   is proven on hardware (it loads the `loki` subpartition).
 * - DT table (magic bytes d7 b7 ab 1e): entries have id/rev, no
 *   names, so a named lookup is not possible in that format. The
 *   DT-table branch is NOT implemented yet: it fails loudly with
 *   -ENOTSUPP. TODO: decode what LK does for a DT-table container
 *   and implement it, if a firmware partition turns out to use it.
 *   The spmfw partition is expected to be mkimg (it has a named
 *   sub-image, `spmfw`); that is unproven until the first hardware
 *   run, and the failure message will say which magic was seen.
 * - Anything else: fail loudly with -EINVAL and the magic value.
 *
 * Only U-Boot loads firmware. Never the stub, never bl2_ext.
 */

#include <blk.h>
#include <errno.h>
#include <linux/kernel.h>
#include <linux/string.h>
#include <log.h>
#include <malloc.h>
#include <part.h>

#include "firmware.h"

#define MKIMG_MAGIC		0x58881688U
#define MKIMG_EXT_MAGIC		0x58891689U
#define MKIMG_HDR_SZ		512
#define MKIMG_MAX_ENTRIES	32

/* DT table magic, as stored on disk (big-endian bytes). */
static const u8 dt_table_magic[4] = { 0xd7, 0xb7, 0xab, 0x1e };

/*
 * mkimg container header, first 80 bytes. The header is 512 bytes,
 * but only these fields matter for the walk. Offsets are from
 * scripts/loki-tools/mkimg.py build_mkimg_header, and match
 * loki/stub/storage.c struct mkimg_hdr.
 */
struct mkimg_hdr {
	u32 magic;		/* 0: 0x58881688 */
	u32 dsize;		/* 4: payload bytes after the 512-byte header */
	char name[32];		/* 8: ASCII, null-terminated */
	u32 maddr;		/* 40 */
	u32 mode;		/* 44 */
	u32 hdr_ext_magic;	/* 48: 0x58891689 */
	u32 hdr_size;		/* 52: 512 */
	u32 hdr_ver;		/* 56 */
	u32 img_type;		/* 60 */
	u32 img_list_end;	/* 64: 1 on the final subpartition */
	u32 align_sz;		/* 68 */
	u32 dsize_ext;		/* 72 */
	u32 maddr_ext;		/* 76 */
};

_Static_assert(sizeof(struct mkimg_hdr) == 80,
	       "mkimg_hdr must be 80 bytes");

/* Find a partition by name on scsi 2. Same pattern as sec.c. */
static int fw_partition(const char *part_name, struct blk_desc **desc_out,
			struct disk_partition *info)
{
	struct blk_desc *desc;

	desc = blk_get_dev("scsi", 2);
	if (!desc)
		return -ENODEV;
	if (blk_dselect_hwpart(desc, 0))
		return -ENODEV;
	if (part_get_info_by_name(desc, part_name, info) < 0)
		return -ENODEV;
	*desc_out = desc;
	return 0;
}

/*
 * Read `len` bytes at byte offset `byte_off` in the partition into
 * `buf`. U-Boot block reads are whole blocks, so read the containing
 * block(s) and copy the requested range out. Same shape as the BCB
 * read fix in boot/android_ab.c: the block may be 4096 bytes while
 * the range starts mid-block.
 */
static int fw_blk_read(struct blk_desc *desc, struct disk_partition *info,
		       u64 byte_off, u32 len, void *buf)
{
	u32 blksz = desc->blksz;
	u64 part_bytes = (u64)info->size * blksz;
	u8 *dst = buf;
	u8 *blkbuf;
	u32 done = 0;

	if (byte_off + len > part_bytes)
		return -EINVAL;
	blkbuf = malloc(blksz);
	if (!blkbuf)
		return -ENOMEM;
	while (done < len) {
		u64 off = byte_off + done;
		lbaint_t blk = info->start + (lbaint_t)(off / blksz);
		u32 blk_off = (u32)(off % blksz);
		u32 chunk = blksz - blk_off;

		if (chunk > len - done)
			chunk = len - done;
		if (blk_dread(desc, blk, 1, blkbuf) != 1) {
			free(blkbuf);
			return -EIO;
		}
		memcpy(dst + done, blkbuf + blk_off, chunk);
		done += chunk;
	}
	free(blkbuf);
	return 0;
}

static int name_matches(const char *hdr_name, const char *want)
{
	size_t i = 0;

	while (i < 32 && hdr_name[i] != '\0') {
		if (hdr_name[i] != want[i])
			return 0;
		i++;
	}
	return want[i] == '\0';
}

/*
 * Walk an mkimg container in the partition, find the subpartition
 * named `image_name`, copy its payload to `dest`. Ported from
 * loki/stub/storage.c loki_find_mkimg_subpart (which loads the
 * `loki` subpartition from lk_a/lk_b). The offset is computed from
 * the headers, never assumed. Returns the payload size, or a
 * negative errno.
 */
static int fw_load_mkimg(struct blk_desc *desc, struct disk_partition *info,
			 const char *image_name, void *dest, u32 max_size)
{
	struct mkimg_hdr hdr;
	u64 part_bytes = (u64)info->size * desc->blksz;
	u64 off = 0;
	u32 idx;
	int ret;

	for (idx = 0; idx < MKIMG_MAX_ENTRIES; idx++) {
		if (fw_blk_read(desc, info, off, sizeof(hdr), &hdr) != 0)
			return -EIO;
		if (hdr.magic != MKIMG_MAGIC) {
			log_err("LOKI FW: bad mkimg magic 0x%08x at 0x%llx\n",
				hdr.magic, off);
			return -EINVAL;
		}
		if (name_matches(hdr.name, image_name)) {
			if (hdr.dsize > max_size) {
				log_err("LOKI FW: image '%s' is %u bytes, over max %u\n",
					image_name, hdr.dsize, max_size);
				return -E2BIG;
			}
			if (off + MKIMG_HDR_SZ + hdr.dsize > part_bytes) {
				log_err("LOKI FW: image '%s' truncated in partition\n",
					image_name);
				return -EINVAL;
			}
			ret = fw_blk_read(desc, info, off + MKIMG_HDR_SZ,
					  hdr.dsize, dest);
			if (ret)
				return ret;
			return (int)hdr.dsize;
		}
		if (hdr.hdr_ext_magic == MKIMG_EXT_MAGIC && hdr.img_list_end)
			break;
		off = ALIGN(off + MKIMG_HDR_SZ + hdr.dsize,
			    hdr.hdr_ext_magic == MKIMG_EXT_MAGIC &&
			    hdr.align_sz >= 16 ? hdr.align_sz : 16);
	}
	log_err("LOKI FW: image '%s' not found in mkimg container\n",
		image_name);
	return -ENOENT;
}

int loki_fw_load(const char *part_name, const char *image_name,
		 void *dest, u32 max_size)
{
	struct blk_desc *desc;
	struct disk_partition info;
	u8 hdr512[512];
	u32 magic;
	int ret;

	ret = fw_partition(part_name, &desc, &info);
	if (ret) {
		log_err("LOKI FW: partition '%s' not found: %d\n",
			part_name, ret);
		return ret;
	}
	ret = fw_blk_read(desc, &info, 0, sizeof(hdr512), hdr512);
	if (ret) {
		log_err("LOKI FW: cannot read '%s' header: %d\n",
			part_name, ret);
		return ret;
	}
	magic = *(u32 *)hdr512;
	if (magic == MKIMG_MAGIC)
		return fw_load_mkimg(desc, &info, image_name, dest, max_size);
	if (memcmp(hdr512, dt_table_magic, sizeof(dt_table_magic)) == 0) {
		/*
		 * TODO: DT-table containers have entries with id/rev,
		 * no names, so a named lookup is not possible in that
		 * format. Decode what LK does for a DT-table container
		 * and implement it, if a firmware partition turns out
		 * to use it. Fail loudly until then.
		 */
		log_err("LOKI FW: partition '%s' is a DT table, not supported yet\n",
			part_name);
		return -ENOTSUPP;
	}
	log_err("LOKI FW: partition '%s' has unknown container magic 0x%08x\n",
		part_name, magic);
	return -EINVAL;
}
