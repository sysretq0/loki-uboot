/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Host fake-ring generator for the v4 Loki sec ABI. Uses el3_abi.h so the
 * test image is built from the same wire format the firmware and runtime use.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "el3_abi.h"

#define RING_FILE_SIZE LOKI_EL3_RING_SIZE

static uint32_t crc32_table[256];
static int crc32_ready;

static uint32_t crc32_ieee(const void *data, size_t len)
{
	const uint8_t *p = (const uint8_t *)data;
	uint32_t crc = 0xFFFFFFFFU;

	if (!crc32_ready) {
		for (uint32_t i = 0; i < 256; i++) {
			uint32_t c = i;
			for (int k = 0; k < 8; k++)
				c = (c & 1U) ? (0xEDB88320U ^ (c >> 1)) : (c >> 1);
			crc32_table[i] = c;
		}
		crc32_ready = 1;
	}
	for (size_t i = 0; i < len; i++)
		crc = crc32_table[(crc ^ p[i]) & 0xFFU] ^ (crc >> 8);
	return crc ^ 0xFFFFFFFFU;
}

static void init_header(struct loki_smc_ring_hdr *h, uint32_t capacity,
			uint32_t write_seq)
{
	memset(h, 0, sizeof(*h));
	h->magic = LOKI_EL3_RING_MAGIC;
	h->version = LOKI_EL3_RING_VERSION;
	h->capacity = capacity;
	h->rec_size = LOKI_EL3_RING_REC_SIZE;
	h->boot_cntpct = 0x00000123456789ABULL;
	h->boot_id = 0x5A5A1234U;
	h->build_hash = 0x00000000U;
	h->ext_magic = LOKI_EL3_EXT_MAGIC;
	h->ext_info = (LOKI_EL3_RING_EXT_ATTACHED |
		       (LOKI_EL3_RING_EXT_VERSION_SHIFT * 0U)) |
		      (((LOKI_EL3_ABI_VERSION >> 16) & 0xFFFFU) <<
		       LOKI_EL3_RING_EXT_VERSION_SHIFT);
	h->write_seq = write_seq;
	h->filter_mask = LOKI_TRACE_FILTER_DEFAULT;
	h->flags = 0;
	h->hdr_crc = crc32_ieee(h, LOKI_EL3_HDR_CRC_LEN);
}

static void set_record(struct loki_smc_rec *r, uint64_t seq, uint32_t fid,
		       uint16_t flags, uint64_t a1, uint64_t a2)
{
	memset(r, 0, sizeof(*r));
	r->cntpct = 0x1000000ULL + seq * 1000ULL;
	r->fid = fid;
	r->cpu = (uint16_t)(seq & 7U);
	r->flags = flags;
	r->a1 = a1;
	r->a2 = a2;
	r->a3 = 0x3333ULL;
	r->a4 = 0x4444ULL;
	r->r0 = 0x5555ULL;
	r->r1 = 0x6666ULL;
	r->r2 = 0x7777ULL;
	r->r3 = 0x8888ULL;
	r->elr = 0xFFFF000050F04A2CULL;
	r->spsr = 0x3C5ULL;
	r->seq = seq;
	r->boot_id = 0x5A5A1234U;
	__asm__ volatile("" ::: "memory");
	r->crc32 = crc32_ieee(r, LOKI_EL3_REC_CRC_LEN);
}

static struct loki_smc_rec *rec_at(uint8_t *buf, uint32_t base_off,
				   uint32_t slot)
{
	return (struct loki_smc_rec *)(buf + base_off +
		LOKI_EL3_RING_HDR_SIZE +
		(uint64_t)slot * LOKI_EL3_RING_REC_SIZE);
}

int main(int argc, char **argv)
{
	const char *mode = argc > 2 ? argv[1] : "good";
	const char *path = argc > 2 ? argv[2] : (argc > 1 ? argv[1] : "ring.bin");
	uint8_t *buf = calloc(1, RING_FILE_SIZE);
	if (!buf)
		return 1;

	struct loki_smc_ring_hdr *eh = (struct loki_smc_ring_hdr *)buf;
	struct loki_smc_ring_hdr *ch = (struct loki_smc_ring_hdr *)
		(buf + LOKI_EL3_CONT_OFF);

	init_header(eh, LOKI_EL3_EARLY_CAPACITY, 4);
	init_header(ch, LOKI_EL3_CONT_CAPACITY, 8);

	const uint16_t base = LOKI_SMC_FLAG_VALID | LOKI_SMC_FLAG_CTX_VALID;
	for (uint32_t i = 0; i < 4; i++)
		set_record(rec_at(buf, 0, i), i, 0xC200040FU,
			   base | LOKI_SMC_FLAG_EARLY | LOKI_SMC_FLAG_STAGE_LK,
			   0x1000U + i, 0x2000U + i);

	for (uint32_t i = 0; i < 8; i++) {
		uint16_t stage = i < 2 ? LOKI_SMC_FLAG_STAGE_LK :
				 i < 6 ? LOKI_SMC_FLAG_STAGE_UBOOT :
					 LOKI_SMC_FLAG_STAGE_OS;
		uint32_t fid = i == 7 ? LOKI_EL3_FID_MARK : 0x82000410U;
		uint16_t flags = base | stage |
			(i == 7 ? LOKI_SMC_FLAG_MARKER : 0);
		set_record(rec_at(buf, LOKI_EL3_CONT_OFF, i), i, fid, flags,
			   i == 7 ? 2U : 0x3000U + i,
			   i == 7 ? 0xDEADBEEFU : 0x4000U + i);
	}

	if (strcmp(mode, "badrec") == 0) {
		/* Flip a payload bit in continuous record 2. */
		struct loki_smc_rec *r = rec_at(buf, LOKI_EL3_CONT_OFF, 2);
		r->a1 ^= 1ULL;
	} else if (strcmp(mode, "badhdr") == 0) {
		/* Damage the early header identity, leave records intact. */
		eh->boot_id ^= 1U;
	} else if (strcmp(mode, "badcrc") == 0) {
		/* Flip a CRC bit only. */
		struct loki_smc_rec *r = rec_at(buf, LOKI_EL3_CONT_OFF, 3);
		r->crc32 ^= 1U;
	}

	FILE *f = fopen(path, "wb");
	if (!f || fwrite(buf, 1, RING_FILE_SIZE, f) != RING_FILE_SIZE) {
		perror("write ring");
		free(buf);
		return 1;
	}
	fclose(f);
	free(buf);
	return 0;
}
