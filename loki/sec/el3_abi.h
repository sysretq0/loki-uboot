/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/sec/el3_abi.h — Loki sec (EL3) wire ABI.
 *
 * This header is the ABI between sec and everything that talks to it
 * (U-Boot, hyp, the menu). Command numbers, magics, and header layouts
 * are fixed: new commands are appended, never renumbered.
 *
 * Board-specific values (addresses, sizes, hook points) live in
 * targets/<board>/target_config.h, never here.
 *
 * Adapted from old Loki payload/sec/el3_abi.h. The ring layout is new:
 * 512 KiB total, split into an early ring (64 KiB, frozen) and a
 * continuous ring (448 KiB, circular). The record format is the same
 * 64 bytes as old Loki. The NS flag (bit 2) differentiates normal
 * world (1) from secure world (0).
 */
#ifndef LOKI_SEC_EL3_ABI_H
#define LOKI_SEC_EL3_ABI_H

#ifndef __ASSEMBLER__
#include <stdint.h>
#endif

/* Private SiP multiplexer FID intercepted at BL31 sip_smc_handler entry */
#define LOKI_EL3_SIP_FID64		0xC2000FF0U
#define LOKI_EL3_SIP_FID32		0x82000FF0U

/* Magic & version returned by LOKI_EL3_CMD_PING */
#define LOKI_EL3_MAGIC			0x4C4F4B49U	/* "LOKI" */
#define LOKI_EL3_ABI_VERSION		0x00010000U	/* v1.0 */

/* SMC command table — the numbers are the wire ABI.
 * Every command defined here IS implemented in the hook.
 * Commands for hyp control and Stage-2 loading (HYP_CTRL,
 * HYP_WRITE, STAGE_COPY, EXT_LOAD) are NOT defined here:
 * hyp and Stage-2 are later phases, and a defined command
 * that returns "unknown command" is a trap. Their numbers
 * are unassigned and reserved. When hyp or Stage-2 is built,
 * the commands are added here and implemented in the hook
 * in the same commit. Old Loki had these commands; the new
 * fork drops them until they are needed. */
#define LOKI_EL3_CMD_PING		0U	/* liveness */
#define LOKI_EL3_CMD_TRACE_CTRL		1U	/* x2=enable, x3=filter_mask, x4=flags */
#define LOKI_EL3_CMD_TRACE_STATUS	2U	/* read-only status + write_seq + ring_pa */
#define LOKI_EL3_CMD_READ_RING		3U	/* x2=byte_off -> r0=0, r1..r3=3x u64 */
#define LOKI_EL3_CMD_FREEZE_EARLY	4U	/* freeze the early ring (no args) */
#define LOKI_EL3_CMD_FW_GATE		5U	/* x2=1 open LK FW SMCs, x2=0 close */

/* Filter mask bits (x3 in TRACE_CTRL) */
#define LOKI_TRACE_FILTER_SKIP_LPM	(1U << 0)
#define LOKI_TRACE_FILTER_SKIP_DCM	(1U << 1)
#define LOKI_TRACE_FILTER_SKIP_WDT	(1U << 2)
#define LOKI_TRACE_FILTER_SKIP_PSCI	(1U << 3)
#define LOKI_TRACE_FILTER_SKIP_TOS	(1U << 4)
#define LOKI_TRACE_FILTER_ONLY_TOS	(1U << 5)
#define LOKI_TRACE_FILTER_DEFAULT	(LOKI_TRACE_FILTER_SKIP_LPM | LOKI_TRACE_FILTER_SKIP_PSCI)

/* Control flags (x4 in TRACE_CTRL) */
#define LOKI_EL3_FLAG_RESET_RING	(1U << 0)
#define LOKI_EL3_FLAG_ALLOW_OS_CTRL	(1U << 1)

/* Per-record flags in struct loki_smc_rec.flags */
#define LOKI_SMC_FLAG_VALID		(1U << 0)
#define LOKI_SMC_FLAG_OS_STAGE		(1U << 1)
#define LOKI_SMC_FLAG_NORMAL_WORLD	(1U << 2)	/* 1 = normal world (NS), 0 = secure world */
#define LOKI_SMC_FLAG_EARLY		(1U << 3)	/* record is in the early ring */

/* SMC trace ring ("SMCL") */
#define LOKI_EL3_RING_MAGIC		0x4C434D53U	/* "SMCL" */
#define LOKI_EL3_RING_VERSION		1U
#define LOKI_EL3_RING_HDR_SIZE		64U
#define LOKI_EL3_RING_REC_SIZE		64U

/* Ring layout: 512 KiB total.
 *   Early ring: 64 KiB at ring base. 1024 records. Frozen after early boot.
 *   Continuous ring: 448 KiB at ring base + 64 KiB. 7167 records. Circular.
 * The split is the point: early is frozen so firmware loading SMCs are
 * never overwritten; continuous is circular so it always shows recent SMCs.
 * 512 KiB fits in the ATF log area without overlapping it: the ring
 * starts at 0xBFF40000 and ends at 0xBFFC0000, before the ATF log
 * at 0xC0000000. A 1 MiB ring would end at 0xC0040000 and overlap
 * the ATF log. SMC tracing matters most on Android, where the ATF
 * log reserved-memory exposure is how the ring is read without
 * /dev/mem, so the ring must fit inside the ATF log area.
 */
#define LOKI_EL3_RING_SIZE		0x00080000U	/* 512 KiB total */
#define LOKI_EL3_EARLY_SIZE		0x00010000U	/* 64 KiB early */
#define LOKI_EL3_EARLY_CAPACITY		((LOKI_EL3_EARLY_SIZE - LOKI_EL3_RING_HDR_SIZE) / LOKI_EL3_RING_REC_SIZE)
#define LOKI_EL3_CONT_OFF		LOKI_EL3_EARLY_SIZE	/* continuous ring offset in the 512 KiB */
#define LOKI_EL3_CONT_SIZE		(LOKI_EL3_RING_SIZE - LOKI_EL3_EARLY_SIZE)	/* 448 KiB */
#define LOKI_EL3_CONT_CAPACITY		((LOKI_EL3_CONT_SIZE - LOKI_EL3_RING_HDR_SIZE) / LOKI_EL3_RING_REC_SIZE)

/* FID that signals the kernel is booting (chainload). When the hook sees
 * this FID, early boot is over and the early ring freezes. */
#define LOKI_EL3_FID_KERNEL_BOOT64	0xC2000115U
#define LOKI_EL3_FID_KERNEL_BOOT32	0x82000115U

#ifndef __ASSEMBLER__

struct loki_smc_ring_hdr {
	uint32_t magic;		/* "SMCL" */
	uint32_t version;
	uint32_t capacity;
	uint32_t rec_size;
	uint64_t write_seq;
	uint32_t filter_mask;
	uint32_t flags;
	uint64_t boot_cntpct;
	uint32_t reserved[6];
};
_Static_assert(sizeof(struct loki_smc_ring_hdr) == LOKI_EL3_RING_HDR_SIZE,
	       "loki_smc_ring_hdr must be 64 B");

struct loki_smc_rec {
	uint64_t cntpct;
	uint32_t fid;
	uint16_t cpu;
	uint16_t flags;
	uint64_t a1;
	uint64_t a2;
	uint64_t a3;
	uint64_t a4;
	uint64_t r0;
	uint64_t r1;
};
_Static_assert(sizeof(struct loki_smc_rec) == LOKI_EL3_RING_REC_SIZE,
	       "loki_smc_rec must be 64 B");

#endif /* !__ASSEMBLER__ */
#endif /* LOKI_SEC_EL3_ABI_H */
