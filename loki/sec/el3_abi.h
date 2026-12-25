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
#define LOKI_EL3_ABI_VERSION		0x00040000U	/* v4.0 (CRC + seq record, 128 B hdr) */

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
#define LOKI_EL3_CMD_MARK		11U	/* append marker: x2=source, x3=payload */
#define LOKI_EL3_CMD_HYP_CTRL		12U	/* LK-stage: x2=enable, x3=hyp_entry_pa */
#define LOKI_EL3_CMD_HYP_PREP		13U	/* x2=kernel_ep, x3=fdt, x4=aarch64; returns entry in r1 */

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

/* Ring-header extension-attach metadata written by Stage-2. */
#define LOKI_EL3_RING_EXT_ATTACHED	(1U << 0)
#define LOKI_EL3_RING_EXT_NO_RESET	(1U << 1)
#define LOKI_EL3_RING_EXT_VERSION_SHIFT	16U

/* Ring-header flags (public) */
#define LOKI_EL3_RING_FLAG_DAMAGED	(1U << 0)

/* Marker source IDs (LOKI_EL3_CMD_MARK x2) */
#define LOKI_MARK_SRC_STAGE1		0U
#define LOKI_MARK_SRC_LK		1U
#define LOKI_MARK_SRC_UBOOT		2U
#define LOKI_MARK_SRC_KERNEL		3U
#define LOKI_MARK_SRC_FW_GATE		4U
#define LOKI_MARK_SRC_LOCK_OS		5U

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
#define LOKI_SMC_FLAG_STAGE_UBOOT	(1U << LOKI_SMC_FLAG_STAGE_SHIFT)
#define LOKI_SMC_FLAG_STAGE_OS		(2U << LOKI_SMC_FLAG_STAGE_SHIFT)
#define LOKI_SMC_FLAG_STAGE_HYP		(3U << LOKI_SMC_FLAG_STAGE_SHIFT)
#define LOKI_SMC_FLAG_HYP_FORWARDED	(1U << 6)	/* forwarded by Loki hyp (reserved) */
#define LOKI_SMC_FLAG_MARKER		(1U << 14)	/* explicit MARK record */

/* SMC trace ring ("SMCL") */
#define LOKI_EL3_RING_MAGIC		0x4C434D53U	/* "SMCL" */
#define LOKI_EL3_RING_VERSION		4U		/* v4: 112-byte records, 128 B hdr */
#define LOKI_EL3_RING_HDR_SIZE		128U
#define LOKI_EL3_RING_REC_SIZE		112U
#define LOKI_EL3_HDR_CRC_LEN		32U	/* bytes 0..31 of ring header */
#define LOKI_EL3_REC_CRC_LEN		104U	/* bytes 0..103: fields + seq */

/* Pseudo-FID used only in MARK records, never issued as an SMC. */
#define LOKI_EL3_FID_MARK		0x4C4B4D4BU	/* "LKMK" */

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
	uint32_t magic;		/* 0: "SMCL" */
	uint32_t version;	/* 4 */
	uint32_t capacity;	/* 8 */
	uint32_t rec_size;	/* 12 */
	uint64_t boot_cntpct;	/* 16: boot instance timestamp */
	uint32_t boot_id;	/* 24: low-32 mix of boot_cntpct */
	uint32_t build_hash;	/* 28: packer/build ID (0 until injected) */
	uint32_t hdr_crc;	/* 32: CRC32 over bytes 0..31 */
	uint32_t ext_magic;	/* 36: "LK3X" after Stage-2 attach */
	uint32_t ext_info;	/* 40: attach flags | version */
	uint32_t hyp_present;	/* 44: reserved for Loki hyp */
	uint32_t hyp_version;	/* 48 */
	uint32_t hyp_heartbeat;	/* 52 */
	uint64_t write_seq;	/* 56 */
	uint32_t filter_mask;	/* 64 */
	uint32_t flags;		/* 68: public flags */
	uint64_t hyp_slot_pa;	/* 72: reserved per-CPU guest context */
	uint32_t reserved[12];	/* 80..127 */
};
_Static_assert(sizeof(struct loki_smc_ring_hdr) == LOKI_EL3_RING_HDR_SIZE,
	       "loki_smc_ring_hdr must be 128 B");
_Static_assert(__builtin_offsetof(struct loki_smc_ring_hdr, hdr_crc) == 32U,
	       "hdr_crc offset");
_Static_assert(__builtin_offsetof(struct loki_smc_ring_hdr, write_seq) == 56U,
	       "write_seq offset");

struct loki_smc_rec {
	uint64_t cntpct;	/* 0 */
	uint32_t fid;		/* 8 */
	uint16_t cpu;		/* 12 */
	uint16_t flags;		/* 14 */
	uint64_t a1;		/* 16 */
	uint64_t a2;		/* 24 */
	uint64_t a3;		/* 32 */
	uint64_t a4;		/* 40 */
	uint64_t r0;		/* 48 */
	uint64_t r1;		/* 56 */
	uint64_t r2;		/* 64 */
	uint64_t r3;		/* 72 */
	uint64_t elr;		/* 80 */
	uint64_t spsr;		/* 88 */
	uint64_t seq;		/* 96: per-ring record sequence */
	uint32_t boot_id;	/* 104 */
	uint32_t crc32;		/* 108: CRC32 over bytes 0..107 */
};
_Static_assert(sizeof(struct loki_smc_rec) == LOKI_EL3_RING_REC_SIZE,
	       "loki_smc_rec must be 112 B");
_Static_assert(__builtin_offsetof(struct loki_smc_rec, crc32) == 108U,
	       "crc32 must be the last field at offset 108");

#endif /* !__ASSEMBLER__ */
#endif /* LOKI_SEC_EL3_ABI_H */
