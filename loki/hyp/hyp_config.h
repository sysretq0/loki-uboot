/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/hyp/hyp_config.h - MT6789 EL2 hyp address/layout facts.
 *
 * Kept assembler-safe (no U/ULL suffixes) and independent from the
 * EL3 target config so the EL2 image has its own contract.
 */
#ifndef LOKI_HYP_CONFIG_H
#define LOKI_HYP_CONFIG_H

#define LOKI_HYP_IMAGE_MAGIC		0x32484B4C	/* "LKH2" */
#define LOKI_HYP_IMAGE_VERSION		0x00010000

/* RKP_NS (0xD0200000..0xD0400000), kernel reserved-memory no-map. */
#define LOKI_HYP_BASE			0xD0200000
#define LOKI_HYP_CODE_BUDGET		0x00020000	/* 128 KiB */
#define LOKI_HYP_STACK_BASE		0xD0224000
#define LOKI_HYP_CPU_STATE_PA		0xD0221000
#define LOKI_HYP_PERSIST_PA		0xD03D0000	/* 192 KiB free tail */

/* EL3 handoff record and SMC ring (inside atf-log reservation). */
#define LOKI_HYP_BOOT_INFO_PA		0xBFFC0000
#define LOKI_HYP_RING_PA		0xBFF40000
#define LOKI_HYP_BOOT_MAGIC		0x50484B4C	/* "LKHP" */

/* Persistent RKP_NS header at LOKI_HYP_PERSIST_PA. */
#define LOKI_HYP_PERSIST_MAGIC		0x324B524C	/* "LRK2" */
#define LOKI_HYP_PERSIST_VERSION	1

#endif /* LOKI_HYP_CONFIG_H */
