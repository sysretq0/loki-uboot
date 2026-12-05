/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/stub/storage.c — Load the `loki` subpartition from UFS.
 *
 * Ported from original Loki payload/stage1/lk_hal.c,
 * lk_load_loki_subpart(), and loki-bootloader
 * payload/loki/storage.c, loki_load_verified_subpart().
 *
 * v1 only: no TUI, no sec/hyp, no stock firmware load.
 * It reads the active slot first, then the other slot,
 * then the plain `lk` partition, like the original.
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
#define MKIMG_HDR_SZ		512U
#define LOKI_SUBPART_MAGIC	0x494B4F4CUL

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

static int loki_stub_read_bcb_slot(char *suffix_out)
{
	lk_bio_open_fn fn_open = (lk_bio_open_fn)LOKI_LK_BIO_OPEN_BY_LABEL;
	lk_bio_read_fn fn_read = (lk_bio_read_fn)LOKI_LK_BIO_READ;
	lk_bio_close_fn fn_close = (lk_bio_close_fn)LOKI_LK_BIO_CLOSE;
	uint8_t buf[4096];
	void *dev = fn_open("misc");
	if (!dev)
		return -1;
	if (fn_read(dev, buf, 0, sizeof(buf)) != (long)sizeof(buf)) {
		fn_close(dev);
		return -1;
	}
	fn_close(dev);
	uint8_t *field = buf + 2048;
	uint32_t magic = *(uint32_t *)(field + 4);
	if (magic != 0x42414342U)
		return -1;
	if (field[8] != 1)
		return -1;
	if (field[0] != '_' || (field[1] != 'a' && field[1] != 'b'))
		return -1;
	uint32_t crc_stored = *(uint32_t *)(field + 28);
	uint32_t crc = 0xFFFFFFFFU;
	for (int i = 0; i < 28; i++) {
		crc ^= field[i];
		for (int b = 0; b < 8; b++)
			crc = (crc >> 1) ^ (0xEDB88320U & -(crc & 1U));
	}
	if ((~crc) != crc_stored)
		return -1;
	suffix_out[0] = '_';
	suffix_out[1] = field[1];
	suffix_out[2] = '\0';
	return 0;
}

int loki_stub_load_loki(uint8_t *dst, uint32_t max_sz,
			uint32_t *out_payload_sz, uint32_t *out_crc)
{
	char suffix[3];
	const char *parts[3];
	if (loki_stub_read_bcb_slot(suffix) == 0) {
		parts[0] = (suffix[1] == 'b') ? "lk_b" : "lk_a";
		parts[1] = (suffix[1] == 'b') ? "lk_a" : "lk_b";
		parts[2] = "lk";
	} else {
		parts[0] = "lk_a";
		parts[1] = "lk_b";
		parts[2] = "lk";
	}
	lk_bio_open_fn fn_open = (lk_bio_open_fn)LOKI_LK_BIO_OPEN_BY_LABEL;
	lk_bio_read_fn fn_read = (lk_bio_read_fn)LOKI_LK_BIO_READ;
	lk_bio_close_fn fn_close = (lk_bio_close_fn)LOKI_LK_BIO_CLOSE;

	uint8_t hdr_buf[MKIMG_HDR_SZ];
	void *bdev = NULL;

	for (int i = 0; i < 3; i++) {
		void *dev = fn_open(parts[i]);
		if (!dev)
			continue;
		if (fn_read(dev, hdr_buf, LOKI_SUBPART_OFFSET, MKIMG_HDR_SZ) == (long)MKIMG_HDR_SZ &&
		    (*(uint32_t *)hdr_buf == MKIMG_MAGIC ||
		     *(uint32_t *)hdr_buf == LOKI_SUBPART_MAGIC)) {
			bdev = dev;
			break;
		}
		fn_close(dev);
	}
	if (!bdev)
		return -2;

	uint64_t hdr_off = LOKI_SUBPART_OFFSET;
	uint32_t magic = *(uint32_t *)hdr_buf;
	if (magic == MKIMG_MAGIC) {
		hdr_off += MKIMG_HDR_SZ;
		if (fn_read(bdev, hdr_buf, hdr_off, sizeof(struct loki_subpart_header)) !=
		    (long)sizeof(struct loki_subpart_header)) {
			fn_close(bdev);
			return -4;
		}
		magic = *(uint32_t *)hdr_buf;
	}
	if (magic != LOKI_SUBPART_MAGIC) {
		fn_close(bdev);
		return -5;
	}

	struct loki_subpart_header hdr;
	for (size_t i = 0; i < sizeof(hdr) / 4; i++)
		((uint32_t *)&hdr)[i] = ((volatile uint32_t *)hdr_buf)[i];
	if (hdr.payload_sz == 0 || hdr.payload_sz > max_sz) {
		fn_close(bdev);
		return -6;
	}

	long rd = fn_read(bdev, dst, hdr_off + hdr.payload_off, hdr.payload_sz);
	fn_close(bdev);
	if (rd != (long)hdr.payload_sz)
		return -7;
	if (hdr.crc32 != 0 && stub_crc32(dst, hdr.payload_sz) != hdr.crc32)
		return -8;

	*out_payload_sz = hdr.payload_sz;
	*out_crc = hdr.crc32;
	return 0;
}

