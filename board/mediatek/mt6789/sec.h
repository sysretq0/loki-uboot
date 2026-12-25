/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * board/mediatek/mt6789/sec.c — Loki sec (EL3) U-Boot client.
 *
 * Talks to the Stage-1 EL3 hook via Loki's private SiP FID
 * (0xC2000FF0). The hook is installed by bl2_ext at BL31 load time
 * (see docs/loki-sec-design.md). This file does NOT install the hook.
 * It only enables tracing, reads the ring, and manages the persistent
 * sec config.
 *
 * Persistent config lives in the `para` partition (GPT partition 3,
 * 512 KiB), at offset 0. It is a 24-byte struct with magic "LKE3".
 * This is the boot_para store for sec. The full boot_para format and
 * the vfat boot_linux image are later phases. Only the sec enable
 * flag is stored here now.
 *
 * Ring addresses must match loki/sec/targets/mt6789/target_config.h.
 * If the ring base changes there, it must change here too.
 */
#ifndef LOKI_SEC_H
#define LOKI_SEC_H

#include <linux/types.h>

/* Stage-2 EL3 extension (`loki_sec` subpartition) placement & budget.
 * Must match loki/sec/targets/mt6789/target_config.h and board.json. */
#define LOKI_SEC_EXT_BASE		0x48300000ULL
#define LOKI_SEC_EXT_MAX_SIZE		0x00040000U	/* 256 KiB */

/* Ring geometry. Must match the EL3 hook. */
#define LOKI_SEC_RING_PHYS		0xBFF40000ULL
#define LOKI_SEC_RING_SIZE		0x00080000U	/* 512 KiB */
#define LOKI_SEC_RING_VERSION		4U
#define LOKI_SEC_RING_HDR_SIZE		128U
#define LOKI_SEC_RING_REC_SIZE		112U		/* seq + boot_id + crc32 */
#define LOKI_SEC_EARLY_SIZE		0x00010000U	/* 64 KiB */
#define LOKI_SEC_EARLY_CAPACITY		((LOKI_SEC_EARLY_SIZE - LOKI_SEC_RING_HDR_SIZE) / LOKI_SEC_RING_REC_SIZE)
#define LOKI_SEC_CONT_OFF		LOKI_SEC_EARLY_SIZE
#define LOKI_SEC_CONT_SIZE		(LOKI_SEC_RING_SIZE - LOKI_SEC_EARLY_SIZE)
#define LOKI_SEC_CONT_CAPACITY		((LOKI_SEC_CONT_SIZE - LOKI_SEC_RING_HDR_SIZE) / LOKI_SEC_RING_REC_SIZE)

/* Default SMC filter: skip the noisy LPM, DCM, WDT and PSCI SMCs. Single
 * source of truth: board sec.c, cmd/sec.c, and cmd/loki_fw.c all
 * use this value. */
#define LOKI_SEC_FILTER_DEFAULT		((1U << 0) | (1U << 1) | (1U << 2) | (1U << 3))

/* Persistent sec config in the `para` partition, offset 0. */
#define LOKI_SEC_CFG_MAGIC		0x33454B4CU	/* "LKE3" */
#define LOKI_SEC_CFG_VERSION		1U

struct loki_sec_cfg {
	u32 magic;
	u32 version;
	u32 enabled;
	u32 filter_mask;
	u32 flags;
	u32 crc32;	/* CRC32 over the first 20 bytes */
};

/* Issue a Loki SMC. Returns out[0] (the command return code).
 * out1..out3 get the other return values, if non-NULL. */
int loki_sec_smc(u32 cmd, u64 a1, u64 a2, u64 a3,
		 u64 *out1, u64 *out2, u64 *out3);

/* Returns 1 if the EL3 hook answers PING, 0 if not. */
int loki_sec_is_present(void);

/* Enable/disable tracing. Returns 0 on success, negative on error. */
int loki_sec_enable(u32 filter_mask);
int loki_sec_disable(void);

/* Read the trace status. Returns 0 on success. status gets the
 * status bits, write_seq gets the total write count. */
int loki_sec_status(u32 *status, u64 *write_seq);

/* Full trace status: status bits plus write/early/continuous sequences. */
int loki_sec_status_full(u32 *status, u64 *write_seq,
			 u64 *early_seq, u64 *cont_seq);

/* Read the persistent sec config from the `para` partition.
 * Returns 0 if a valid config was read, -ENOENT if none exists
 * (fresh partition), negative on error. */
int loki_sec_cfg_read(struct loki_sec_cfg *cfg);

/* Write the persistent sec config to the `para` partition.
 * Returns 0 on success, negative on error. */
int loki_sec_cfg_write(const struct loki_sec_cfg *cfg);

/* Legacy hook point called from board_late_init. Tracing is now enabled
 * unconditionally in EL3 at the first SiP SMC; this only checks hook
 * presence. Returns 0 if present, -ENODEV otherwise. */
int loki_sec_early_enable(void);

/* Read bytes from the ring via the READ_RING SMC.
 * off is a byte offset in the 512 KiB ring, len is the byte count
 * (must be a multiple of 24 and fit in the ring). */
int loki_sec_ring_read(u64 off, u64 *buf, u32 len);

/* Lock privileged EL3 commands before handing control to Linux. */
int loki_sec_lock_os(void);

/* U-Boot-path EL2 hyp handoff. prepare() fills the shared LKHP record
 * and returns the EL2 hyp entry (NULL if unavailable/not at EL2).
 * jump() never returns. */
void *loki_hyp_boot_prepare(void *fdt, void *kernel_ep);
void loki_hyp_boot_jump(void *entry) __attribute__((noreturn));

/* Open/close BL31's LK-stage firmware SMC gate (0x482436b8).
 * Returns 0 on success, negative on error. */
int loki_sec_fw_gate(int enable);

/* Append a marker record. Returns 0 on success, negative on error;
 * *seq_out receives the new continuous-ring sequence when non-NULL. */
int loki_sec_mark(u32 source, u32 payload, u64 *seq_out);

#endif /* LOKI_SEC_H */
