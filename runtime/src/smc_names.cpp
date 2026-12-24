// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * runtime/src/smc_names.cpp — SMC function ID name decoding.
 *
 * Ported from old Loki's runtime/src/mod_smc.cpp (the 67-entry
 * MT6789/MT6768 BL31 SiP SMC table, decode_smc_name) and
 * runtime/src/common.cpp (the 22-entry PSCI table, decode_psci_fid).
 * Only the tables and the decode logic are ported. The old CLI,
 * the MMIO tables, and the trace-mode code were not ported.
 *
 * The SiP table is keyed by the low 16 bits of the FID, so one
 * entry matches both 0x8200xxxx (SMC32) and 0xC200xxxx (SMC64).
 * The firmware SMCs from the LK trace are all here:
 *   0x040F MTK_SIP_BL_TINYSYS_SCP_CONTROL (SCP, SMC 0xC200040F)
 *   0x0410 MTK_SIP_BL_LPM_CONTROL         (SPM, SMC 0x82000410)
 *   0x040B MTK_SIP_LK_CCCI_CONTROL        (modem, SMC 0xC200040B)
 */
#include "loki_rt/smc_names.hpp"

#include <cstdio>

namespace loki {
namespace {

struct SmcNameEntry {
    uint16_t lo;
    const char* name;
};

// 67-entry MT6789/MT6768 BL31 SiP SMC function ID table, keyed by
// lower 16 bits; matches both 0x8200xxxx (SMC32) and 0xC200xxxx (SMC64).
constexpr SmcNameEntry kSipSmcNames[] = {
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
    {0x0518, "MTK_SIP_UNKNOWN_0518"}, /* unidentified, see target_config.h */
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

struct PsciNameEntry {
    uint16_t fid_lo;
    const char* name;
};

// ARM PSCI v0.2/v1.x standard 32/64-bit function IDs
// (linux/uapi/linux/psci.h).
constexpr PsciNameEntry kPsciNames[] = {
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

std::string decode_psci_fid(uint32_t fid) {
    const uint32_t hi = fid & 0xFFFF0000U;
    if (hi != 0x84000000U && hi != 0xC4000000U) return "";
    const uint16_t lo = static_cast<uint16_t>(fid & 0xFFFFU);
    for (const auto& e : kPsciNames) {
        if (e.fid_lo == lo) return e.name;
    }
    return "";
}

}  // namespace

std::string decode_smc_name(uint32_t fid) {
    const uint32_t hi = fid & 0xFFFF0000U;
    const uint16_t lo = static_cast<uint16_t>(fid & 0xFFFFU);
    if (hi == 0x82000000U || hi == 0xC2000000U) {
        for (const auto& e : kSipSmcNames) {
            if (e.lo == lo) {
                return std::string(e.name) +
                       ((hi == 0xC2000000U) ? "_AARCH64" : "_AARCH32");
            }
        }
    }
    // ARM PSCI / Standard Service (OEN=4)
    if (hi == 0x84000000U || hi == 0xC4000000U) {
        std::string psci = decode_psci_fid(fid);
        if (!psci.empty()) return "PSCI_" + psci;
        if (fid == 0x8400FF00U) return "STD_SVC_CALL_COUNT";
        if (fid == 0x8400FF01U) return "STD_SVC_UID";
        if (fid == 0x8400FF03U) return "STD_SVC_VERSION";
    }
    // ARM Architecture / SMCCC (OEN=0)
    if (hi == 0x80000000U) {
        switch (lo) {
            case 0x0000U: return "SMCCC_VERSION";
            case 0x0001U: return "SMCCC_ARCH_FEATURES";
            case 0x0002U: return "SMCCC_ARCH_SOC_ID";
            case 0x3FFFU: return "SMCCC_ARCH_WORKAROUND_3";
            case 0x7FFFU: return "SMCCC_ARCH_WORKAROUND_2";
            case 0x8000U: return "SMCCC_ARCH_WORKAROUND_1";
            default: break;
        }
    }
    // Trustonic / tbase Trusted OS fastcalls & yielding SMCs
    switch (fid) {
        case 0xB2000001U: return "TBASE_SMC_FASTCALL_RETURN";
        case 0xB2000002U: return "TBASE_SMC_FASTCALL_CONFIG_VECTORS";
        case 0xB2000003U: return "TBASE_SMC_FASTCALL_SLEEP";
        case 0xB2000004U: return "TBASE_SMC_FASTCALL_DUMP";
        case 0xB2000005U: return "TBASE_SMC_FASTCALL_FIQFORWARD_CONFIG";
        case 0xB2000006U: return "TBASE_SMC_FASTCALL_FORWARD_FIQ";
        case 0xFC000001U: return "MC_FC_INIT";
        case 0xFC000002U: return "MC_FC_INFO";
        case 0xFC000003U: return "MC_FC_POWER";
        case 0xFC000004U: return "MC_FC_DUMP";
        case 0xFC000005U: return "MC_FC_NWD_TRACE_OLD";
        case 0xFC000031U: return "MC_FC_NWD_TRACE";
        case 0xFC000032U: return "MC_FC_SWAP_CPU";
        case 0xBF00FF00U: return "TOS_CALL_COUNT";
        case 0xBF00FF01U: return "TOS_CALL_UID";
        case 0xBF00FF03U: return "TOS_CALL_REVISION";
        case 0x00000001U: return "MC_SMC_S_DONE";
        case 0x00000002U: return "MC_SMC_S_YIELD";
        case 0x00000003U: return "MC_SMC_N_YIELD";
        case 0x00000004U: return "MC_SMC_N_SIQ";
        case 0x32000000U: return "TOS_YIELD_SMC_0";
        default: break;
    }
    // Generic Trusted OS range labels (SMCCC OEN 50..63 fastcall
    // or bit31=0 yielding)
    const uint32_t oen = (fid >> 24) & 0x3FU;
    if ((fid & 0x80000000U) != 0U && oen >= 50U) {
        char buf[40];
        std::snprintf(buf, sizeof(buf), "TOS_FAST_0x%08X", fid);
        return buf;
    }
    if ((fid & 0x80000000U) == 0U) {
        char buf[40];
        std::snprintf(buf, sizeof(buf), "TOS_YIELD_0x%08X", fid);
        return buf;
    }
    char buf[32];
    std::snprintf(buf, sizeof(buf), "SMC_0x%08X", fid);
    return buf;
}

const char* smc_svc_name(uint32_t fid) {
    const uint32_t oen = (fid >> 24) & 0x3FU;
    if ((fid & 0x80000000U) == 0U) return "TOS-Y";
    if (oen >= 50U) return "TOS-F";
    if (oen == 4U) return "PSCI";
    if (oen == 0U) return "ARCH";
    if (oen == 2U) return "SiP";
    return "OTH";
}

}  // namespace loki
