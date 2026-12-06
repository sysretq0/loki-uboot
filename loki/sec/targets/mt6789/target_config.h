/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/sec/targets/mt6789/target_config.h — MT6789 (Advan X1) EL3 hook
 * addresses and ring geometry.
 *
 * BL31 addresses are inherited from old Loki
 * payload/el3/targets/mt6789/target_config.h, hardware-verified for
 * Advan X1 v4/v5, BL31 v2.4 (0x48200000). They are NOT re-proven in
 * the new fork. The packer must verify the expected opcodes at the
 * SIP entry and SIP call site before patching (fail-closed). If the
 * opcodes do not match, the patch must not be applied.
 *
 * Ring address is PROVISIONAL. The old ring was 0xBFF40000, 384 KiB,
 * inside the atf-log-reserved region (0xBFE00000..0xC0000000, 2 MiB).
 * The new ring is 512 KiB at the same base, 0xBFF40000..0xBFFC0000.
 * It fits inside the ATF log area without overlapping the ATF log
 * itself at 0xC0000000: 0xBFF40000 + 512 KiB = 0xBFFC0000, which
 * leaves 256 KiB of headroom before 0xC0000000. A 1 MiB ring would
 * end at 0xC0040000 and overlap the ATF log. The ring must fit here
 * because SMC tracing matters most on Android, where the ATF log
 * reserved-memory exposure is how the ring is read without /dev/mem.
 * The base is a single #define so it is easy to change.
 */
#ifndef LOKI_SEC_TARGET_CONFIG_H
#define LOKI_SEC_TARGET_CONFIG_H

/* BL31 v2.4 (0x48200000) */
#define LOKI_EL3_BL31_SIP_HANDLER_RESUME	0x4820f884ULL
#define LOKI_EL3_BL31_MMAP_ADD_DYNAMIC_REGION	0x4820bba0ULL
#define LOKI_EL3_BL31_MMAP_REMOVE_DYNAMIC_REGION 0x4820c16cULL
#define LOKI_EL3_BL31_LK_PHASE_FLAG	0x482436b8ULL
#define LOKI_EL3_BL31_KERNEL_BOOTED_FLAG	0x48243e10ULL
#define LOKI_EL3_BL31_STATE_ADDR		0x48230800ULL

/* bl2_ext runtime patch offsets inside RW-mapped BL31 (0xFFFF000048200000) */
#define LOKI_EL3_BL31_OFF_SIP_ENTRY		0x0f880
#define LOKI_EL3_BL31_OFF_SIP_CALL		0x040fc
#define LOKI_EL3_BL31_OFF_HOOK_DST		0x20800
#define LOKI_EL3_BL31_OFF_STATE			0x30800
#define LOKI_EL3_BL31_HOOK_BUDGET		0x800

/* Fail-closed stock BL31 opcode expectations */
#define LOKI_EL3_BL31_EXPECT_SIP_ENTRY		0xd101c3ff	/* sub sp, sp, #0x70 */
#define LOKI_EL3_BL31_EXPECT_SIP_CALL		0xd63f01e0	/* blr x15 (smc_handler64 rt_svc dispatch) */

/* Encoded branches into BL31 RX tail vector (0x48220800 / 0x48220804):
 *   B  (0x48220800 - 0x4820f880 = +0x10f80 -> imm26=0x43e0) = 0x140043e0
 *   BL (0x48220804 - 0x482040fc = +0x1c708 -> imm26=0x71c2) = 0x940071c2
 */
#define LOKI_EL3_BL31_PATCH_SIP_ENTRY		0x140043e0
#define LOKI_EL3_BL31_PATCH_SIP_CALL		0x940071c2

/* Trace on boot: enable SMC tracing from the first SIP call,
 * before U-Boot runs. When set, the hook's init code sets
 * trace_enabled=1 in the EL3 state, and the log function maps
 * the ring lazily on the first SMC that needs logging. This
 * proves the hook works independently of U-Boot: the early
 * SMCs (from LK, from BL31, from firmware loading) are logged
 * to the ring, and U-Boot can read the ring with `sec ring`
 * without having to enable tracing first. Set to 0 to require
 * an explicit `sec trace on` (the default in old Loki).
 * Comment this out or set to 0 to disable. */
#define LOKI_EL3_TRACE_ON_BOOT		1

/* SMC trace ring: 512 KiB at 0xBFF40000. PROVISIONAL, see header comment.
 * Early ring: 64 KiB at ring base. Continuous ring: 448 KiB at base + 64 KiB.
 * Ends at 0xBFFC0000, before the ATF log at 0xC0000000. No overlap.
 */
#define LOKI_EL3_RING_PHYS			0xBFF40000ULL
#define LOKI_EL3_RING_MT_ATTR			0x19U
#define LOKI_EL3_ATF_LOG_BASE			0xBFE00000ULL
#define LOKI_EL3_ATF_LOG_MAGIC			0xDB2AB1E8U
#define LOKI_EL3_ATF_LOG_MIN_SIZE		0x00200000U

/* Noisy SoC-specific SiP FIDs filtered by LOKI_TRACE_FILTER_* */
#define LOKI_EL3_FID_LPM64			0xC2000507U
#define LOKI_EL3_FID_LPM32			0x82000507U
#define LOKI_EL3_FID_DCM64			0xC2000230U
#define LOKI_EL3_FID_DCM32			0x82000230U
#define LOKI_EL3_FID_WDT64			0xC2000200U
#define LOKI_EL3_FID_WDT32			0x82000200U

#endif /* LOKI_SEC_TARGET_CONFIG_H */
