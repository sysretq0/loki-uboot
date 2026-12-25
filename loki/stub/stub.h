/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/stub/stub.h — Loader stub, ported from original Loki
 * payload/stage1/lk_hal.c and loki-bootloader payload/loki/.
 *
 * The stub is a tiny bare-metal binary. It lives in the LK cave,
 * DEADCODE_MSDC_EMMC, at 0xFFFF000050F1F240, 27,552 bytes.
 * The cave holds ONLY the stub, not Loki itself. Loki itself
 * is U-Boot, in the `loki` subpartition, loaded by the stub.
 *
 * Addresses, Advan X1, from the board file, board.h:
 *   cave VA        0xFFFF000050F1F240, size 27,552
 *   hook caller    0xFFFF000050F04A2C, stock target 0xFFFF000050F46378
 *   subpart `loki`, found by walking the mkimg container by name
 *   chainload phys 0x60000000, PT_L1 phys 0x601F0000
 *   framebuffer    0xFE007000, 1080x2460, stride 4352
 */
#pragma once

#include <stdint.h>
#include <stddef.h>
#include "board.h"

#define LOKI_STUB_CAVE_ADDR		LOKI_BOARD_CAVE_ADDR
#define LOKI_STUB_CAVE_SIZE		LOKI_BOARD_CAVE_SIZE

#define LOKI_CHAINLOAD_PHYS_BASE	LOKI_BOARD_CHAINLOAD_PHYS_BASE
#define LOKI_PT_L1_PHYS		LOKI_BOARD_PT_L1_PHYS
/* RAM limit for the payload: PT_L1 starts at 0x601F0000. */
#define LOKI_STUB_MAX_PAYLOAD		(LOKI_PT_L1_PHYS - LOKI_CHAINLOAD_PHYS_BASE)

#define LOKI_FB_PHYS_0			LOKI_BOARD_FB_PHYS_0
#define LOKI_FB_PA_MIN			LOKI_BOARD_FB_PA_MIN
#define LOKI_FB_PA_MAX			LOKI_BOARD_FB_PA_MAX

#define LOKI_EL3_EXT_BASE			LOKI_BOARD_EL3_EXT_BASE
#define LOKI_EL3_EXT_MAX_SIZE			LOKI_BOARD_EL3_EXT_MAX_SIZE
#define LOKI_EL3_SIP_FID64		0xC2000FF0ULL
#define LOKI_EL3_CMD_PING		0U
#define LOKI_EL3_CMD_TRACE_CTRL		1U
#define LOKI_EL3_CMD_STAGE_COPY		8U
#define LOKI_EL3_CMD_EXT_LOAD		9U
#define LOKI_EL3_CMD_HYP_CTRL		12U
#define LOKI_EL3_MAGIC			0x4C4F4B49U
#define LOKI_EL3_FILTER_DEFAULT		0xFU
#define LOKI_EL3_FLAG_ALLOW_OS_CTRL	2U

#define LOKI_WDT_NONRST_REG		0x10007020U
#define LOKI_OVL0_BASE			0x14005000U
#define LOKI_OVL0_L0_ADDR_OFFSET	0xF40U
#define LOKI_SIP_KERNEL_BOOT_FID64	0xC2000115ULL


int loki_stub_main(void);
int loki_stub_load_loki(uint8_t *dst, uint32_t max_sz,
			uint32_t *out_payload_sz, uint32_t *out_crc);
int loki_stub_load_sec(uint8_t *dst, uint32_t max_sz,
		       uint32_t *out_payload_sz, uint32_t *out_crc);
int loki_stub_load_hyp_subpart(uint8_t *dst, uint32_t max_sz,
		       uint32_t *out_payload_sz, uint32_t *out_crc);
uint32_t loki_stub_read_filter_mask(void);
void loki_stub_chainload(uint32_t payload_sz);
void arch_mmu_off_jump(uint64_t entry_phys, uint64_t pgtable_phys,
		       uint64_t arg0, uint64_t arg1);
void loki_stub_uart_puts(const char *s);
