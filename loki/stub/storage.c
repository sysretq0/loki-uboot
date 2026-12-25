/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/stub/storage.c — Load the `loki` subpartition from UFS.
 *
 * Ported from original Loki payload/stage1/lk_hal.c,
 * lk_load_loki_subpart(), and loki-bootloader
 * payload/loki/storage.c, loki_load_verified_subpart().
 *
 * v1 only: no TUI, no sec/hyp, no stock firmware load.
 * It reads the active slot from the misc BCB, the way
 * stock LK does it: by priority, not by the suffix
 * field. Stock LK reads 32 bytes at BCB offset 2048,
 * checks the BCAB magic, and picks the slot with the
 * higher priority. The suffix field is only a label.
 * The old parser read 4096 bytes at offset 0 into a
 * 4096-byte stack buffer and read the suffix field.
 * That failed on hardware. The fixed parser reads 32
 * bytes at offset 2048 into a 32-byte buffer and
 * compares priorities, exactly like stock LK.
 * After the slot, it tries the plain `lk` partition.
 * It never tries the other slot: each slot is
 * self-contained, loading the other slot's payload would
 * boot the wrong slot's U-Boot.
 * It finds the `loki` subpartition by walking the mkimg
 * container by name, like loki-bootloader. The offset is
 * computed by the packer, it is not a board fact. A fixed
 * offset was wrong: the packer puts `loki` at 0x20b4a0,
 * not 0x210000, so a fixed-offset read got U-Boot code
 * bytes, the magic check failed, and the load always
 * failed. That is why the intercept never seemed to work.
 *
 * Storage read is the ONE place that calls stock LK by
 * address: bio_open_by_label / bio_read / bio_close,
 * in board.h. At hook time UFS is LK's, and no
 * own UFS driver exists yet. That coupling is documented
 * in board.h, and it is only for loading, never
 * for keys, display, or decisions.
 */
#include "stub.h"
#include "board.h"
#include "../include/uart.h"

#define MKIMG_MAGIC		0x58881688U
#define MKIMG_EXT_MAGIC		0x58891689U
#define MKIMG_HDR_SZ		512U
#define LOKI_SUBPART_MAGIC	0x494B4F4CUL
#define LOKI_SUBPART_VERSION	3U

typedef void *(*lk_bio_open_fn)(const char *name);
typedef long (*lk_bio_read_fn)(void *dev, void *buf, uint64_t off, uint64_t len);
typedef void (*lk_bio_close_fn)(void *dev);

struct loki_subpart_header {
	uint32_t magic;
	uint32_t version;
	uint8_t build_id[32];
	uint32_t flags;
	uint32_t payload_off;
	uint32_t payload_sz;
	uint32_t crc32;
	uint8_t reserved[8];
};

_Static_assert(sizeof(struct loki_subpart_header) == 64,
	       "loki_subpart_header must be 64 bytes");

/* mkimg container header, first 80 bytes. The header is 512
 * bytes, but only these fields matter for the walk. Offsets
 * are from scripts/loki-tools/mkimg.py build_mkimg_header. */
struct mkimg_hdr {
	uint32_t magic;		/* 0: 0x58881688 */
	uint32_t dsize;		/* 4: payload bytes after the 512-byte header */
	char name[32];		/* 8: ASCII, null-terminated */
	uint32_t maddr;		/* 40 */
	uint32_t mode;		/* 44 */
	uint32_t hdr_ext_magic;	/* 48: 0x58891689 */
	uint32_t hdr_size;	/* 52: 512 */
	uint32_t hdr_ver;	/* 56 */
	uint32_t img_type;	/* 60 */
	uint32_t img_list_end;	/* 64: 1 on the final subpartition */
	uint32_t align_sz;	/* 68 */
	uint32_t dsize_ext;	/* 72 */
	uint32_t maddr_ext;	/* 76 */
};

_Static_assert(sizeof(struct mkimg_hdr) == 80,
	       "mkimg_hdr must be 80 bytes");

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

/* Walk the mkimg container in `bdev`, find the subpartition
 * named `sub_name`, return its data offset (after the 512-byte
 * mkimg header) and its dsize. Ported from loki-bootloader
 * payload/loki/storage.c loki_find_mkimg_subpart. The offset
 * is computed from the headers, never assumed.
 *
 * noinline: this calls LK's bio_read through a function
 * pointer to a fixed address. When GCC inlines it, the
 * optimizer deletes the whole walk and the load logic
 * after it (verified: -O1/-O2 with inlining leaves the
 * load function as just bio_open calls returning -2;
 * -fno-inline keeps it). Keep it a real function. */
static int __attribute__((noinline)) loki_find_mkimg_subpart(lk_bio_read_fn fn_read, void *bdev,
				   const char *sub_name,
				   uint64_t *out_off, uint32_t *out_size)
{
	struct mkimg_hdr hdr;
	uint64_t off = 0;

	for (uint32_t idx = 0; idx < 32; idx++) {
		if (fn_read(bdev, &hdr, off, sizeof(hdr)) != (long)sizeof(hdr))
			return -1;
		if (hdr.magic != MKIMG_MAGIC)
			return -2;
		if (name_matches(hdr.name, sub_name)) {
			*out_off = off + MKIMG_HDR_SZ;
			*out_size = hdr.dsize;
			return 0;
		}
		uint32_t align = (hdr.hdr_ext_magic == MKIMG_EXT_MAGIC &&
				  hdr.align_sz >= 16) ? hdr.align_sz : 16;
		uint64_t total = ((uint64_t)MKIMG_HDR_SZ + (uint64_t)hdr.dsize +
				  (uint64_t)align - 1ULL) & ~(uint64_t)(align - 1U);
		if (hdr.hdr_ext_magic == MKIMG_EXT_MAGIC && hdr.img_list_end)
			break;
		off += total;
	}
	return -3;
}

static uint32_t stub_crc32(const uint8_t *data, uint32_t len)
{
	uint32_t crc = 0xFFFFFFFFU;
	for (uint32_t i = 0; i < len; i++) {
		crc ^= data[i];
		for (int b = 0; b < 8; b++)
			crc = (crc >> 1) ^ (0xEDB88320U & -(crc & 1U));
	}
	return ~crc;
}

/* The active slot, the way stock LK does it: by priority,
 * not by the suffix field. Stock LK reads 32 bytes at BCB
 * offset 2048, checks the BCAB magic, and picks the slot
 * with the higher priority. The expdb says it plainly:
 * "boot_ctrl magic number is match, compare priority
 * 15, 7". The suffix field at offset 2048 is only a
 * label; the priority decides. This parser matches
 * that shape exactly.
 *
 * The old parser failed because it read 4096 bytes at
 * offset 0 into a 4096-byte stack buffer, and read the
 * suffix field. Stock LK reads 32 bytes at offset
 * 2048 into a small buffer. That is the difference.
 * The old parser is in git history (64d176639eb). */
static int loki_stub_read_bcb_slot(char *suffix_out)
{
	lk_bio_open_fn fn_open = (lk_bio_open_fn)LOKI_LK_BIO_OPEN_BY_LABEL;
	lk_bio_read_fn fn_read = (lk_bio_read_fn)LOKI_LK_BIO_READ;
	lk_bio_close_fn fn_close = (lk_bio_close_fn)LOKI_LK_BIO_CLOSE;
	uint8_t buf[32];
	void *dev = fn_open("misc");
	if (!dev)
		return -1;
	if (fn_read(dev, buf, 2048, sizeof(buf)) != (long)sizeof(buf)) {
		fn_close(dev);
		return -1;
	}
	fn_close(dev);
	uint32_t magic = *(uint32_t *)(buf + 4);
	if (magic != 0x42414342U)
		return -1;
	if (buf[8] != 1)
		return -1;
	uint32_t crc_stored = *(uint32_t *)(buf + 28);
	uint32_t crc = stub_crc32(buf, 28);
	if (crc != crc_stored)
		return -1;
	/* Slot A priority is the halfword at buf+12, slot B
	 * at buf+14. Low 4 bits are the priority, next 3 are
	 * tries remaining, bit 7 is successful boot. The
	 * higher priority wins. On a tie, _a wins, the same
	 * as stock LK: it returns table[0] ("_a") unless A
	 * priority is strictly less than B priority. */
	uint16_t pri_a = *(uint16_t *)(buf + 12) & 0xf;
	uint16_t pri_b = *(uint16_t *)(buf + 14) & 0xf;
	suffix_out[0] = '_';
	suffix_out[1] = (pri_a < pri_b) ? 'b' : 'a';
	suffix_out[2] = '\0';
	return 0;
}

static int loki_stub_load_subpart(const char *sub_name, uint8_t *dst,
				  uint32_t max_sz, uint32_t *out_payload_sz,
				  uint32_t *out_crc)
{
	char suffix[3];
	const char *parts[2];
	int nparts;
	if (loki_stub_read_bcb_slot(suffix) == 0) {
		parts[0] = (suffix[1] == 'b') ? "lk_b" : "lk_a";
		parts[1] = "lk";
		nparts = 2;
	} else {
		parts[0] = "lk";
		nparts = 1;
	}
	lk_bio_open_fn fn_open = (lk_bio_open_fn)LOKI_LK_BIO_OPEN_BY_LABEL;
	lk_bio_read_fn fn_read = (lk_bio_read_fn)LOKI_LK_BIO_READ;
	lk_bio_close_fn fn_close = (lk_bio_close_fn)LOKI_LK_BIO_CLOSE;

	for (int i = 0; i < nparts; i++) {
		void *dev = fn_open(parts[i]);
		if (!dev)
			continue;
		uint64_t off = 0;
		uint32_t total_sz = 0;
		if (loki_find_mkimg_subpart(fn_read, dev, sub_name, &off, &total_sz) != 0) {
			fn_close(dev);
			continue;
		}
		if (total_sz < sizeof(struct loki_subpart_header)) {
			fn_close(dev);
			continue;
		}
		struct loki_subpart_header hdr;
		if (fn_read(dev, &hdr, off, sizeof(hdr)) != (long)sizeof(hdr)) {
			fn_close(dev);
			continue;
		}
		if (hdr.magic != LOKI_SUBPART_MAGIC || hdr.version != LOKI_SUBPART_VERSION) {
			fn_close(dev);
			continue;
		}
		if (hdr.payload_sz == 0 || hdr.payload_sz > max_sz ||
		    (uint64_t)hdr.payload_off + (uint64_t)hdr.payload_sz > (uint64_t)total_sz) {
			fn_close(dev);
			continue;
		}
		long rd = fn_read(dev, dst, off + hdr.payload_off, hdr.payload_sz);
		fn_close(dev);
		if (rd != (long)hdr.payload_sz)
			continue;
		if (hdr.crc32 != 0 && stub_crc32(dst, hdr.payload_sz) != hdr.crc32)
			continue;
		*out_payload_sz = hdr.payload_sz;
		*out_crc = hdr.crc32;
		return 0;
	}
	return -2;
}

int loki_stub_load_loki(uint8_t *dst, uint32_t max_sz,
			uint32_t *out_payload_sz, uint32_t *out_crc)
{
	return loki_stub_load_subpart("loki", dst, max_sz, out_payload_sz, out_crc);
}

int loki_stub_load_sec(uint8_t *dst, uint32_t max_sz,
		       uint32_t *out_payload_sz, uint32_t *out_crc)
{
	return loki_stub_load_subpart("loki_sec", dst, max_sz, out_payload_sz, out_crc);
}

int loki_stub_load_hyp_subpart(uint8_t *dst, uint32_t max_sz,
		       uint32_t *out_payload_sz, uint32_t *out_crc)
{
	return loki_stub_load_subpart("loki_hyp", dst, max_sz, out_payload_sz, out_crc);
}

/* Read the persistent sec filter mask from the `para` partition.
 * The 24-byte config (little-endian LKE3) lives at offset 0; CRC32
 * covers the first 20 bytes. Invalid/missing/disabled config falls
 * back to LOKI_EL3_FILTER_DEFAULT so normal boot keeps the default
 * noise filter without requiring U-Boot. */
#define LOKI_SEC_CFG_MAGIC	0x33454B4CU
#define LOKI_SEC_CFG_VERSION	1U

struct loki_sec_cfg {
	uint32_t magic;
	uint32_t version;
	uint32_t enabled;
	uint32_t filter_mask;
	uint32_t flags;
	uint32_t crc32;
};

_Static_assert(sizeof(struct loki_sec_cfg) == 24, "loki_sec_cfg must be 24 bytes");

uint32_t loki_stub_read_filter_mask(void)
{
	lk_bio_open_fn fn_open = (lk_bio_open_fn)LOKI_LK_BIO_OPEN_BY_LABEL;
	lk_bio_read_fn fn_read = (lk_bio_read_fn)LOKI_LK_BIO_READ;
	lk_bio_close_fn fn_close = (lk_bio_close_fn)LOKI_LK_BIO_CLOSE;
	struct loki_sec_cfg cfg;
	void *dev = fn_open("para");
	if (!dev)
		return LOKI_EL3_FILTER_DEFAULT;
	long rd = fn_read(dev, &cfg, 0, sizeof(cfg));
	fn_close(dev);
	if (rd != (long)sizeof(cfg))
		return LOKI_EL3_FILTER_DEFAULT;
	if (cfg.magic != LOKI_SEC_CFG_MAGIC ||
	    cfg.version != LOKI_SEC_CFG_VERSION ||
	    !cfg.enabled)
		return LOKI_EL3_FILTER_DEFAULT;
	if (stub_crc32((const uint8_t *)&cfg, 20U) != cfg.crc32)
		return LOKI_EL3_FILTER_DEFAULT;
	return cfg.filter_mask;
}

