/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/sec/el3_ext.S — Stage-2 EL3 extension header ("LK3X").
 *
 * Loaded by the stock-LK Stage-1 stub from the `loki_sec` mkimg subpartition
 * to DRAM, copied into secure memory at LOKI_EL3_EXT_BASE (0x48300000) via
 * STAGE_COPY, and activated via EXT_LOAD. Runs without U-Boot.
 */
#include "el3_abi.h"
#include "target_config.h"

	.extern loki_el3_ext_dispatch
	.extern loki_el3_ext_filter

	.section .text.header, "ax"
	.global _start
_start:
	b	loki_el3_ext_dispatch		/* +0x00: C dispatcher entry */
	.word	LOKI_EL3_EXT_MAGIC		/* +0x04: "LK3X" magic */
	.word	LOKI_EL3_ABI_VERSION		/* +0x08: ABI version */
	.word	LOKI_EL3_EXT_CODE_SIZE		/* +0x0C: RX budget */
	.quad	loki_el3_ext_filter		/* +0x10: Stage-1 hot-path filter */
