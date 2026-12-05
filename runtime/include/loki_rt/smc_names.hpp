// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * runtime/include/loki_rt/smc_names.hpp — SMC function ID name decoding.
 *
 * Ported from old Loki's runtime/src/mod_smc.cpp (decode_smc_name,
 * decode_psci_fid, smc_svc_name) and runtime/src/common.cpp
 * (kPsciNames). Only the name tables and the decode logic are
 * ported, not the old CLI. The tables are keyed by the low 16 bits
 * of the FID, so they match both the SMC32 (0x82xxxxxx) and SMC64
 * (0xC2xxxxxx) forms.
 *
 * decode_smc_name() always returns a name, never an empty string.
 * Unknown FIDs fall back to "SMC_0x%08X" (or a TOS generic label).
 */
#pragma once

#include <cstdint>
#include <string>

namespace loki {

// Decode an SMC function ID to a human-readable name.
// Examples: 0xC200040F -> "MTK_SIP_BL_TINYSYS_SCP_CONTROL_AARCH64"
// (the SCP firmware SMC), 0x82000410 -> "MTK_SIP_BL_LPM_CONTROL_AARCH32"
// (the SPM/LPM firmware SMC), 0xC200040B -> "MTK_SIP_LK_CCCI_CONTROL_AARCH64"
// (the modem CCCI SMC), 0xC4000001 -> "PSCI_CPU_SUSPEND".
// Unknown FIDs return "SMC_0x%08X" (or a TOS generic label).
std::string decode_smc_name(uint32_t fid);

// Short service label for a FID: "SiP", "PSCI", "ARCH", "TOS-F",
// "TOS-Y", or "OTH". Used to group records by service.
const char* smc_svc_name(uint32_t fid);

}  // namespace loki
