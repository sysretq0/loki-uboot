/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/sec/targets/mt6789/target_config.h — MT6789 (Advan X1) EL3 hook
 * and Stage-2 loki_sec addresses and ring geometry.
 */
#ifndef LOKI_SEC_TARGET_CONFIG_H
#define LOKI_SEC_TARGET_CONFIG_H

/* BL31 v2.4 (0x48200000) */
#define LOKI_EL3_BL31_SIP_HANDLER_RESUME	0x4820f884ULL
#define LOKI_EL3_BL31_MMAP_ADD_DYNAMIC_REGION	0x4820bba0ULL
#define LOKI_EL3_BL31_MMAP_REMOVE_DYNAMIC_REGION 0x4820c16cULL
#define LOKI_EL3_BL31_LK_PHASE_FLAG		0x482436b8ULL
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
#define LOKI_EL3_BL31_EXPECT_SIP_CALL		0xd63f01e0	/* blr x15 */

/* Encoded branch into BL31 RX tail vector (0x48220800):
 *   B (0x48220800 - 0x4820f880 = +0x10f80 -> imm26=0x43e0) = 0x140043e0
 */
#define LOKI_EL3_BL31_PATCH_SIP_ENTRY		0x140043e0
/* BL to hook vector +0x04 (0x48220804 - 0x482040fc = +0x1c708) */
#define LOKI_EL3_BL31_PATCH_SIP_CALL		0x940071c2

/* Stage-2 EL3 extension slot inside unused tail of 2 MiB BL31-reserved
 * (0x48200000..0x48400000; stock BL31 + 128 xlat tables end @ 0x482C6000;
 * zero static refs in [0x482D0000..0x48400000), EMI-MPU Secure). */
#define LOKI_EL3_EXT_BASE			0x48300000ULL
#define LOKI_EL3_EXT_CODE_SIZE			0x00040000U	/* 256 KiB RX */
#define LOKI_EL3_EXT_DATA_BASE			0x48340000ULL
#define LOKI_EL3_EXT_DATA_SIZE			0x00010000U	/* 64 KiB RW */
#define LOKI_EL3_EXT_RX_MT_ATTR			0x02U		/* MT_MEMORY|MT_RO|MT_SECURE|MT_EXECUTE */
#define LOKI_EL3_EXT_RW_MT_ATTR			0x0AU		/* MT_MEMORY|MT_RW|MT_SECURE|MT_EXECUTE_NEVER */
#define LOKI_EL3_STAGE_MAX_SIZE			0x00040000U	/* 256 KiB max single STAGE_COPY */

/* U-Boot entry PA so bl31_hook distinguishes U-Boot handoff from OS boot */
#define LOKI_EL3_UBOOT_PHYS_BASE		0x60000000ULL

/* SMC trace ring: 512 KiB at 0xBFF40000 inside atf-log-reserved.
 * Early ring: 64 KiB at ring base. Continuous ring: 448 KiB at base + 64 KiB.
 */
#define LOKI_EL3_RING_PHYS		0xBFF40000ULL
/* Ring map includes one extra page after the ring for the EL3->EL2
 * boot handoff record at 0xBFFC0000. */
#define LOKI_EL3_RING_MAP_SIZE		(LOKI_EL3_RING_SIZE + 0x00001000U)
/* TF-A v2.4: 0x19 = MT_NON_CACHEABLE | MT_RW | MT_NS. The ring is
 * non-cacheable outer-shareable normal memory; no cache maintenance
 * is needed for record visibility. */
#define LOKI_EL3_RING_MT_ATTR		0x19U
#define LOKI_EL3_ATF_LOG_BASE			0xBFE00000ULL
#define LOKI_EL3_ATF_LOG_MAGIC			0xDB2AB1E8U
#define LOKI_EL3_ATF_LOG_MIN_SIZE		0x00200000U

/* EL3->EL2 Loki hyp handoff. Hyp is loaded by the stock-LK stub into
 * RKP_NS (0xD0200000), which is reserved no-map in the kernel. The
 * boot record lives in the mapped page immediately after the SMC ring. */
#define LOKI_EL3_HYP_BOOT_INFO_PA		0xBFFC0000ULL
#define LOKI_EL3_HYP_LOAD_PHYS		0xD0200000ULL
#define LOKI_EL3_HYP_MAX_SIZE		0x00020000U	/* 128 KiB */
#define LOKI_EL3_HYP_PERSIST_PA		0xD03D0000ULL	/* RKP_NS tail */
#define LOKI_EL3_HYP_PERSIST_SIZE		0x00030000U	/* 192 KiB */
#define LOKI_HYP_BOOT_MAGIC			0x50484B4CU	/* "LKHP" */

/* Kernel/sideband noisy FIDs coalesced by Stage-2 after freeze.
 * Compare against fid32 = fid & 0xBFFFFFFF (bit 30 cleared). The first
 * call per (fid, a1) is kept; repeats are counted and summarized with
 * LOKI_SMC_FLAG_SYNTHETIC records. */
#define LOKI_EL3_FID_KERNEL_UFS32	0x82000276U
#define LOKI_EL3_FID_VCORE32		0x82000506U
#define LOKI_EL3_FID_SCP_DVFS32		0x82000232U
#define LOKI_EL3_FID_KERNEL_CCCI32	0x82000505U
#define LOKI_EL3_FID_LK_RND32		0x82000110U
#define LOKI_EL3_FID_KERNEL_RND32	0x8200026AU
#define LOKI_EL3_FID_BL_SCP32		0x8200040FU
#define LOKI_EL3_FID_TINYSYS_SCP32	0x82000528U
#define LOKI_EL3_FID_TEE_SECMEM32	0x82000045U
#define LOKI_EL3_FID_IOMMU_SEC32	0x82000514U
#define LOKI_EL3_FID_KERNEL_0518_32	0x82000518U	/* dominant unnamed kernel SMC in verified trace */

/* Noisy SoC-specific SiP FIDs filtered by LOKI_TRACE_FILTER_* */
#define LOKI_EL3_FID_LPM64			0xC2000507U
#define LOKI_EL3_FID_LPM32			0x82000507U
#define LOKI_EL3_FID_DCM64			0xC2000230U
#define LOKI_EL3_FID_DCM32			0x82000230U
#define LOKI_EL3_FID_WDT64			0xC2000200U
#define LOKI_EL3_FID_WDT32			0x82000200U

#endif /* LOKI_SEC_TARGET_CONFIG_H */
