/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * board/mediatek/mt6789/sec_names.h — SMC function ID name decoding.
 *
 * C port of runtime/src/smc_names.cpp (itself ported from old Loki's
 * runtime/src/mod_smc.cpp and common.cpp). Used by the `sec ring`
 * command so each record shows a decoded name, not bare hex.
 */
#ifndef LOKI_SEC_NAMES_H
#define LOKI_SEC_NAMES_H

#include <linux/types.h>

/* Decode an SMC function ID to a human-readable name, written to
 * buf (always NUL-terminated, at most len bytes). Always succeeds.
 * Examples: 0xC200040F -> "MTK_SIP_BL_TINYSYS_SCP_CONTROL_AARCH64"
 * (SCP firmware SMC), 0x82000410 -> "MTK_SIP_BL_LPM_CONTROL_AARCH32"
 * (SPM/LPM firmware SMC), 0xC200040B -> "MTK_SIP_LK_CCCI_CONTROL_AARCH64"
 * (modem CCCI SMC), 0xC4000001 -> "PSCI_CPU_SUSPEND".
 * Unknown FIDs become "SMC_0x%08X" (or a TOS generic label). */
void loki_smc_name(u32 fid, char *buf, size_t len);

#endif /* LOKI_SEC_NAMES_H */
