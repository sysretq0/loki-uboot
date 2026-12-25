/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * board/mediatek/mt6789/sec_names.c — SMC function ID name decoding.
 *
 * C port of runtime/src/smc_names.cpp (itself ported from old Loki's
 * runtime/src/mod_smc.cpp 67-entry SiP table and common.cpp 22-entry
 * PSCI table). Only the tables and the decode logic are ported.
 *
 * The SiP table is keyed by the low 16 bits of the FID, so one entry
 * matches both 0x8200xxxx (SMC32) and 0xC200xxxx (SMC64). The
 * firmware SMCs from the LK trace are all here:
 *   0x040F MTK_SIP_BL_TINYSYS_SCP_CONTROL (SCP, SMC 0xC200040F)
 *   0x0410 MTK_SIP_BL_LPM_CONTROL         (SPM, SMC 0x82000410)
 *   0x040B MTK_SIP_LK_CCCI_CONTROL        (modem, SMC 0xC200040B)
 */
#include <linux/kernel.h>
#include <linux/types.h>
#include <stdio.h>

#include "sec_names.h"

struct smc_name_entry {
	u16 lo;
	const char *name;
};

/* 67-entry MT6789/MT6768 BL31 SiP SMC function ID table, keyed by
 * lower 16 bits; matches both 0x8200xxxx (SMC32) and 0xC200xxxx (SMC64). */
static const struct smc_name_entry sip_smc_names[] = {
	{0x0020, "MTK_SIP_GET_ROOT_OF_TRUST"},
	{0x0031, "MTK_SIP_TEE_MPU_PERM_SET"},
	{0x0043, "MTK_SIP_TEE_HAL_APC_SET"},
	{0x0044, "MTK_SIP_TEE_HAL_MASTER_TRANS"},
	{0x0045, "MTK_SIP_TEE_STATIC_SECMEM_GET"},
	{0x0046, "MTK_SIP_TEE_DEINT_CONTROL"},
	{0x0048, "MTK_SIP_TEE_EMI_MPU_CONTROL"},
	{0x0101, "MTK_SIP_LK_DAPC_INIT"},
	{0x0102, "MTK_SIP_LK_FILL_MD_PUBK_HASH"},
	{0x010B, "MTK_SIP_LK_CRYPTO_HW_ENGINE_INIT"},
	{0x010C, "MTK_SIP_LK_CRYPTO_HW_ENGINE_DISABLE"},
	{0x010D, "MTK_SIP_LK_CRYPTO_SHA256_INIT"},
	{0x010E, "MTK_SIP_LK_CRYPTO_SHA256_PROCESS"},
	{0x010F, "MTK_SIP_LK_CRYPTO_SHA256_DONE"},
	{0x0110, "MTK_SIP_LK_GET_RND"},
	{0x0111, "MTK_SIP_LK_CRYPTO_SHA384_INIT"},
	{0x0112, "MTK_SIP_LK_CRYPTO_SHA384_PROCESS"},
	{0x0113, "MTK_SIP_LK_CRYPTO_SHA384_DONE"},
	{0x0115, "MTK_SIP_KERNEL_BOOT"},
	{0x0120, "MTK_SIP_LK_ROOT_OF_TRUST"},
	{0x0128, "MTK_SIP_BL33_MPU_PERM_SET"},
	{0x0200, "MTK_SIP_KERNEL_WDT"},
	{0x0202, "MTK_SIP_KERNEL_TIME_SYNC"},
	{0x0230, "MTK_SIP_KERNEL_DCM"},
	{0x0232, "MTK_SIP_SCP_DVFS_CONTROL"},
	{0x0264, "MTK_SIP_KERNEL_DEVMPU_VIO_GET"},
	{0x026A, "MTK_SIP_KERNEL_GET_RND"},
	{0x026B, "MTK_SIP_KERNEL_DAPC_PERM_GET"},
	{0x026C, "MTK_SIP_KERNEL_CLR_SRAMROM_VIO"},
	{0x0273, "MTK_SIP_KERNEL_MMC_CONTROL"},
	{0x0276, "MTK_SIP_KERNEL_UFS_CONTROL"},
	{0x040B, "MTK_SIP_LK_CCCI_CONTROL"},
	{0x040D, "MTK_SIP_BL_UFS_CONTROL"},
	{0x040F, "MTK_SIP_BL_TINYSYS_SCP_CONTROL"},
	{0x0410, "MTK_SIP_BL_LPM_CONTROL"},
	{0x0414, "MTK_SIP_BL_MMC_CONTROL"},
	{0x0415, "MTK_SIP_BL_EMIMPU_CONTROL"},
	{0x0416, "MTK_SIP_BL_DFD_MCU_CONTROL"},
	{0x0417, "MTK_SIP_BL_DCM_CONTROL"},
	{0x0505, "MTK_SIP_KERNEL_CCCI_CONTROL"},
	{0x0506, "MTK_SIP_VCORE_CONTROL"},
	{0x0507, "MTK_SIP_MTK_LPM_CONTROL"},
	{0x050B, "MTK_SIP_EMIDBG_CONTROL"},
	{0x0514, "MTK_IOMMU_SECURE_CONTROL"},
	{0x0517, "MTK_SIP_AUDIO_CONTROL"},
	{0x0522, "MTK_SIP_KERNEL_PTP3_CONTROL"},
	{0x0524, "MTK_SIP_KERNEL_TMEM_CONTROL"},
	{0x0526, "MTK_SIP_KERNEL_GIC_OP"},
	{0x0527, "MTK_SIP_KERNEL_USB_CONTROL"},
	{0x0528, "MTK_SIP_TINYSYS_SCP_CONTROL"},
	{0x052D, "MTK_SIP_KERNEL_DAPC_CAM_CONTROL"},
	{0x052E, "MTK_SIP_KERNEL_DAPC_MMUP_CONTROL"},
	{0x0531, "MTK_SIP_KERNEL_DAPC_MMUP_GET"},
	{0x0533, "MTK_SIP_KERNEL_CLKBUF_CONTROL"},
	{0x0803, "MTK_SIP_HYP_MPU_PERM_SET"},
	{0x0804, "MTK_SIP_HYP_DEVAPC_CTRL"},
	{0x0807, "MTK_SIP_HYP_MPU_FEAT_PERM_SET"},
	{0x0810, "MTK_SIP_HYP_GET_RND"},
	{0x0811, "MTK_SIP_HYP_STATIC_SECMEM_GET"},
	{0x0812, "MTK_SIP_HYP_SECIO_WRITE"},
	{0x0813, "MTK_SIP_HYP_SECIO_READ"},
	{0x0820, "MTK_SIP_HYP_EL3_ERET_DONE"},
	{0x0821, "MTK_SIP_HYP_SMC_TO_EL2_RET"},
	{0x0822, "MTK_SIP_HYP_SMC_TO_EL2_RKP"},
	{0x0823, "MTK_SIP_HYP_SMC_TO_EL2_TEE"},
	{0x0830, "MTK_SIP_HYP_IOMMU_GZ_CONTROL"},
	{0x0FF0, "LOKI_EL3_SIP_MUX"},
};

/* ARM PSCI v0.2/v1.x standard 32/64-bit function IDs
 * (linux/uapi/linux/psci.h). */
static const struct smc_name_entry psci_names[] = {
	{0x0000, "PSCI_VERSION"},
	{0x0001, "CPU_SUSPEND"},
	{0x0002, "CPU_OFF"},
	{0x0003, "CPU_ON"},
	{0x0004, "AFFINITY_INFO"},
	{0x0005, "MIGRATE"},
	{0x0006, "MIGRATE_INFO_TYPE"},
	{0x0007, "MIGRATE_INFO_UP_CPU"},
	{0x0008, "SYSTEM_OFF"},
	{0x0009, "SYSTEM_RESET"},
	{0x000A, "PSCI_FEATURES"},
	{0x000B, "CPU_FREEZE"},
	{0x000C, "CPU_DEFAULT_SUSPEND"},
	{0x000D, "NODE_HW_STATE"},
	{0x000E, "SYSTEM_SUSPEND"},
	{0x000F, "SET_SUSPEND_MODE"},
	{0x0010, "STAT_RESIDENCY"},
	{0x0011, "STAT_COUNT"},
	{0x0012, "SYSTEM_RESET2"},
	{0x0013, "MEM_PROTECT"},
	{0x0014, "MEM_PROTECT_CHECK_RANGE"},
	{0x0015, "SYSTEM_OFF2"},
};

static void decode_psci_fid(u32 fid, char *buf, size_t len)
{
	u32 hi = fid & 0xFFFF0000U;
	u16 lo = (u16)(fid & 0xFFFFU);
	size_t i;

	if (hi != 0x84000000U && hi != 0xC4000000U) {
		buf[0] = '\0';
		return;
	}
	for (i = 0; i < ARRAY_SIZE(psci_names); i++) {
		if (psci_names[i].lo == lo) {
			snprintf(buf, len, "PSCI_%s", psci_names[i].name);
			return;
		}
	}
	buf[0] = '\0';
}

void loki_smc_name(u32 fid, char *buf, size_t len)
{
	u32 hi = fid & 0xFFFF0000U;
	u16 lo = (u16)(fid & 0xFFFFU);
	size_t i;

	if (fid == 0x4C4B4D4BU) {	/* LOKI_EL3_FID_MARK, record-only */
		snprintf(buf, len, "LOKI_MARK");
		return;
	}
	if (hi == 0x82000000U || hi == 0xC2000000U) {
		for (i = 0; i < ARRAY_SIZE(sip_smc_names); i++) {
			if (sip_smc_names[i].lo == lo) {
				snprintf(buf, len, "%s%s", sip_smc_names[i].name,
					 hi == 0xC2000000U ? "_AARCH64" : "_AARCH32");
				return;
			}
		}
	}
	/* ARM PSCI / Standard Service (OEN=4) */
	if (hi == 0x84000000U || hi == 0xC4000000U) {
		decode_psci_fid(fid, buf, len);
		if (buf[0] != '\0')
			return;
		if (fid == 0x8400FF00U) {
			snprintf(buf, len, "STD_SVC_CALL_COUNT");
			return;
		}
		if (fid == 0x8400FF01U) {
			snprintf(buf, len, "STD_SVC_UID");
			return;
		}
		if (fid == 0x8400FF03U) {
			snprintf(buf, len, "STD_SVC_VERSION");
			return;
		}
	}
	/* ARM Architecture / SMCCC (OEN=0) */
	if (hi == 0x80000000U) {
		switch (lo) {
		case 0x0000U:
			snprintf(buf, len, "SMCCC_VERSION");
			return;
		case 0x0001U:
			snprintf(buf, len, "SMCCC_ARCH_FEATURES");
			return;
		case 0x0002U:
			snprintf(buf, len, "SMCCC_ARCH_SOC_ID");
			return;
		case 0x3FFFU:
			snprintf(buf, len, "SMCCC_ARCH_WORKAROUND_3");
			return;
		case 0x7FFFU:
			snprintf(buf, len, "SMCCC_ARCH_WORKAROUND_2");
			return;
		case 0x8000U:
			snprintf(buf, len, "SMCCC_ARCH_WORKAROUND_1");
			return;
		default:
			break;
		}
	}
	/* Trustonic / tbase Trusted OS fastcalls & yielding SMCs */
	switch (fid) {
	case 0xB2000001U:
		snprintf(buf, len, "TBASE_SMC_FASTCALL_RETURN");
		return;
	case 0xB2000002U:
		snprintf(buf, len, "TBASE_SMC_FASTCALL_CONFIG_VECTORS");
		return;
	case 0xB2000003U:
		snprintf(buf, len, "TBASE_SMC_FASTCALL_SLEEP");
		return;
	case 0xB2000004U:
		snprintf(buf, len, "TBASE_SMC_FASTCALL_DUMP");
		return;
	case 0xB2000005U:
		snprintf(buf, len, "TBASE_SMC_FASTCALL_FIQFORWARD_CONFIG");
		return;
	case 0xB2000006U:
		snprintf(buf, len, "TBASE_SMC_FASTCALL_FORWARD_FIQ");
		return;
	case 0xFC000001U:
		snprintf(buf, len, "MC_FC_INIT");
		return;
	case 0xFC000002U:
		snprintf(buf, len, "MC_FC_INFO");
		return;
	case 0xFC000003U:
		snprintf(buf, len, "MC_FC_POWER");
		return;
	case 0xFC000004U:
		snprintf(buf, len, "MC_FC_DUMP");
		return;
	case 0xFC000005U:
		snprintf(buf, len, "MC_FC_NWD_TRACE_OLD");
		return;
	case 0xFC000031U:
		snprintf(buf, len, "MC_FC_NWD_TRACE");
		return;
	case 0xFC000032U:
		snprintf(buf, len, "MC_FC_SWAP_CPU");
		return;
	case 0xBF00FF00U:
		snprintf(buf, len, "TOS_CALL_COUNT");
		return;
	case 0xBF00FF01U:
		snprintf(buf, len, "TOS_CALL_UID");
		return;
	case 0xBF00FF03U:
		snprintf(buf, len, "TOS_CALL_REVISION");
		return;
	case 0x00000001U:
		snprintf(buf, len, "MC_SMC_S_DONE");
		return;
	case 0x00000002U:
		snprintf(buf, len, "MC_SMC_S_YIELD");
		return;
	case 0x00000003U:
		snprintf(buf, len, "MC_SMC_N_YIELD");
		return;
	case 0x00000004U:
		snprintf(buf, len, "MC_SMC_N_SIQ");
		return;
	case 0x32000000U:
		snprintf(buf, len, "TOS_YIELD_SMC_0");
		return;
	default:
		break;
	}
	/* Generic Trusted OS range labels (SMCCC OEN 50..63 fastcall
	 * or bit31=0 yielding) */
	if ((fid & 0x80000000U) != 0U && ((fid >> 24) & 0x3FU) >= 50U) {
		snprintf(buf, len, "TOS_FAST_0x%08X", fid);
		return;
	}
	if ((fid & 0x80000000U) == 0U) {
		snprintf(buf, len, "TOS_YIELD_0x%08X", fid);
		return;
	}
	snprintf(buf, len, "SMC_0x%08X", fid);
}
