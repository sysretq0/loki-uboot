/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/sec/el3_abi.h — Loki sec (EL3) wire ABI.
 *
 * This header is the ABI between Stage-1 BL31 hook, Stage-2 loki_sec
 * subpartition (el3_ext.bin), and U-Boot. Command numbers, magics, and
 * header layouts are fixed: new commands are appended, never renumbered.
 *
 * Board-specific values (addresses, sizes, hook points) live in
 * targets/<board>/target_config.h, never here.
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
#define LOKI_EL3_ABI_VERSION		0x00030000U	/* v3.0 (caller context + stage) */

/* Stage-2 EL3 extension header magic at *(u32 *)(ext_base + 4) */
#define LOKI_EL3_EXT_MAGIC		0x58334B4CU	/* "LK3X" */

/* SMC command table — the numbers are the wire ABI. */
#define LOKI_EL3_CMD_PING		0U	/* liveness */
#define LOKI_EL3_CMD_TRACE_CTRL		1U	/* x2=enable, x3=filter_mask, x4=flags */
#define LOKI_EL3_CMD_TRACE_STATUS	2U	/* read-only status + write_seq + ring_pa */
#define LOKI_EL3_CMD_READ_RING		3U	/* x2=byte_off -> r0=0, r1..r3=3x u64 */
#define LOKI_EL3_CMD_FREEZE_EARLY	4U	/* freeze the early ring (no args) */
#define LOKI_EL3_CMD_FW_GATE		5U	/* x2=1 open LK FW SMCs, x2=0 close */
#define LOKI_EL3_CMD_STAGE_COPY		8U	/* x2=dst_pa, x3=src_pa, x4=byte_len */
#define LOKI_EL3_CMD_EXT_LOAD		9U	/* x2=byte_len */
#define LOKI_EL3_CMD_LOCK_OS		10U	/* irreversible OS lockdown before Linux */

/* Stage-2 extension header: function pointer at ext_base + 0x10. */
#define LOKI_EL3_EXT_FILTER_OFF		0x10U

/* Filter mask bits (x3 in TRACE_CTRL) */
#define LOKI_TRACE_FILTER_SKIP_LPM	(1U << 0)
#define LOKI_TRACE_FILTER_SKIP_DCM	(1U << 1)
#define LOKI_TRACE_FILTER_SKIP_WDT	(1U << 2)
#define LOKI_TRACE_FILTER_SKIP_PSCI	(1U << 3)
#define LOKI_TRACE_FILTER_SKIP_TOS	(1U << 4)
#define LOKI_TRACE_FILTER_ONLY_TOS	(1U << 5)
#define LOKI_TRACE_FILTER_ONLY_SECURE	(1U << 6)
#define LOKI_TRACE_FILTER_NO_COALESCE	(1U << 7)	/* raw target FIDs, no synthetic summaries */
#define LOKI_TRACE_FILTER_DEFAULT	(LOKI_TRACE_FILTER_SKIP_LPM | \
					 LOKI_TRACE_FILTER_SKIP_DCM | \
					 LOKI_TRACE_FILTER_SKIP_WDT | \
					 LOKI_TRACE_FILTER_SKIP_PSCI)

/* Control flags (x4 in TRACE_CTRL) */
#define LOKI_EL3_FLAG_RESET_RING	(1U << 0)
#define LOKI_EL3_FLAG_ALLOW_OS_CTRL	(1U << 1)

/* TRACE_STATUS return bits */
#define LOKI_EL3_ST_TRACE_ENABLED	(1U << 0)
#define LOKI_EL3_ST_RING_MAPPED		(1U << 1)
#define LOKI_EL3_ST_EARLY_FROZEN	(1U << 2)
#define LOKI_EL3_ST_KERNEL_BOOTED	(1U << 3)
#define LOKI_EL3_ST_EXT_LOADED		(1U << 4)
#define LOKI_EL3_ST_ATTACHED_NO_RESET	(1U << 5)

/* Ring-header reserved[] metadata written by Stage-2 when it attaches. */
#define LOKI_EL3_RING_RSV_EXT_MAGIC	0U
#define LOKI_EL3_RING_RSV_EXT_INFO	1U
#define LOKI_EL3_RING_EXT_ATTACHED	(1U << 0)
#define LOKI_EL3_RING_EXT_NO_RESET	(1U << 1)
#define LOKI_EL3_RING_EXT_VERSION_SHIFT	16U

/* Per-record flags in struct loki_smc_rec.flags */
#define LOKI_SMC_FLAG_VALID		(1U << 0)
#define LOKI_SMC_FLAG_OS_STAGE		(1U << 1)
#define LOKI_SMC_FLAG_NORMAL_WORLD	(1U << 2)	/* 1 = normal world (NS), 0 = secure world */
#define LOKI_SMC_FLAG_EARLY		(1U << 3)	/* record is in the early ring */
#define LOKI_SMC_FLAG_SYNTHETIC		(1U << 4)	/* Stage-2 coalescing summary */
#define LOKI_SMC_FLAG_CTX_VALID		(1U << 5)	/* elr/spsr captured for this record */
#define LOKI_SMC_FLAG_PRE_CALL		(1U << 7)	/* logged before handler (no returns) */
#define LOKI_SMC_FLAG_R0_UNTOUCHED	(1U << 8)	/* return register still holds input */
#define LOKI_SMC_FLAG_R1_UNTOUCHED	(1U << 9)
#define LOKI_SMC_FLAG_R2_UNTOUCHED	(1U << 10)
#define LOKI_SMC_FLAG_R3_UNTOUCHED	(1U << 11)
#define LOKI_SMC_FLAG_RET_UNTOUCHED_MASK	(0xFU << 8)
#define LOKI_SMC_FLAG_STAGE_SHIFT	12U
#define LOKI_SMC_FLAG_STAGE_MASK	(0x3U << LOKI_SMC_FLAG_STAGE_SHIFT)
#define LOKI_SMC_FLAG_STAGE_LK		(0U << LOKI_SMC_FLAG_STAGE_SHIFT)
#define LOKI_SMC_FLAG_STAGE_UBOOT		(1U << LOKI_SMC_FLAG_STAGE_SHIFT)
#define LOKI_SMC_FLAG_STAGE_OS		(2U << LOKI_SMC_FLAG_STAGE_SHIFT)

/* SMC trace ring ("SMCL") */
#define LOKI_EL3_RING_MAGIC		0x4C434D53U	/* "SMCL" */
#define LOKI_EL3_RING_VERSION		3U		/* v3: 96-byte records (+ elr/spsr) */
#define LOKI_EL3_RING_HDR_SIZE		64U
#define LOKI_EL3_RING_REC_SIZE		96U

/* Ring layout: 512 KiB total (64 KiB early + 448 KiB continuous) */
#define LOKI_EL3_RING_SIZE		0x00080000U	/* 512 KiB total */
#define LOKI_EL3_EARLY_SIZE		0x00010000U	/* 64 KiB early */
#define LOKI_EL3_EARLY_CAPACITY		((LOKI_EL3_EARLY_SIZE - LOKI_EL3_RING_HDR_SIZE) / LOKI_EL3_RING_REC_SIZE)
#define LOKI_EL3_CONT_OFF		LOKI_EL3_EARLY_SIZE
#define LOKI_EL3_CONT_SIZE		(LOKI_EL3_RING_SIZE - LOKI_EL3_EARLY_SIZE)
#define LOKI_EL3_CONT_CAPACITY		((LOKI_EL3_CONT_SIZE - LOKI_EL3_RING_HDR_SIZE) / LOKI_EL3_RING_REC_SIZE)

/* FID that signals the kernel (or U-Boot) handoff */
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
	uint64_t r2;
	uint64_t r3;
	uint64_t elr;		/* ELR_EL3 at SMC entry: caller PC */
	uint64_t spsr;		/* SPSR_EL3 at SMC entry: caller EL/PSTATE */
};
_Static_assert(sizeof(struct loki_smc_rec) == LOKI_EL3_RING_REC_SIZE,
	       "loki_smc_rec must be 96 B");

#endif /* !__ASSEMBLER__ */
#endif /* LOKI_SEC_EL3_ABI_H */
