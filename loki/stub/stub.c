/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/stub/stub.c — Loader stub main, ported from original Loki
 * payload/stage1/lk_hal.c lk_boot_chainload() and main.c.
 *
 * Flow, v1 only:
 *   1. Call loki_entry(). It checks the key with LK detect_key,
 *      once. Nothing runs before that check. No bio_read, no
 *      payload load, no other unconditional work. The payload
 *      never runs without an intercept trigger. On Advan the
 *      trigger is Vol Down held at boot.
 *   2. Return 0: return to stock LK immediately. Android boots.
 *      The subpartition is never loaded, UFS is never touched.
 *   3. Return 1: load the `loki` subpartition (U-Boot) to
 *      0x60000000. Slot is the BCB slot, then plain lk, in
 *      storage.c. The other slot is never tried. On load
 *      failure, return 0. Stock LK continues. Android boots.
 *      Never brick on a missing payload.
 *   4. Chainload U-Boot. Never return.
 *
 * Chainload, ported from lk_boot_chainload():
 *   identity PT at 0x601F0000, dcache clean, live framebuffer
 *   from OVL0, then 0xFE007000 fallback, WDT_NONRST
 *   0xCAFE0001, WDT restart in hardware, then arch_mmu_off_jump().
 *   No stock firmware load in v1. No sec/hyp.
 */
#include "stub.h"
#include "board.h"
#include "../include/entry.h"
#include "../include/uart.h"

typedef int (*lk_printf_fn)(const char *fmt, ...);
typedef int (*lk_logstore_flush_fn)(void);

static void arch_dcache_clean_range(uint64_t start, uint32_t len)
{
	for (uint64_t p = start; p < start + len; p += 64)
		__asm__ volatile ("dc cvac, %0" :: "r" (p) : "memory");
	__asm__ volatile ("dsb sy\n isb\n" ::: "memory");
}

static void arch_prepare_identity_pt(uint64_t pt_virt)
{
	volatile uint64_t *pgt = (volatile uint64_t *)pt_virt;
	for (int i = 0; i < 512; i++)
		pgt[i] = 0;
	/* Map DRAM [1 GiB..4 GiB) as WBWA, block 0 [0..1 GiB) unmapped. */
	for (int i = 1; i < 4; i++)
		pgt[i] = ((uint64_t)i * 0x40000000ULL) | 0x709ULL;
	arch_dcache_clean_range(pt_virt, 4096);
}

void loki_stub_uart_puts(const char *s)
{
	loki_uart_puts(s);
}

int loki_stub_main(void)
{
	uint32_t payload_sz = 0, crc = 0;
	int entry;

	/* Intercept first. No load before the decision. */
	entry = loki_entry();
	if (entry == LOKI_RETURN_TO_LK)
		return 0;

	/* Trigger held. Only now load the payload. */
	int rc = loki_stub_load_loki((uint8_t *)(uintptr_t)(LOKI_CHAINLOAD_PHYS_BASE + LOKI_LK_VIRT_OFFSET),
				     LOKI_STUB_MAX_PAYLOAD, &payload_sz, &crc);
	if (rc != 0) {
		loki_uart_puts("loki: stub load failed, returning to LK\n");
		((lk_printf_fn)LOKI_LK_PRINTF)("loki: stub load failed rc=%d\n", rc);
		((lk_logstore_flush_fn)LOKI_LK_LOGSTORE_FLUSH)();
		return 0;
	}

	((lk_printf_fn)LOKI_LK_PRINTF)("loki: chainload %u bytes crc=0x%x\n",
				       payload_sz, crc);
	((lk_logstore_flush_fn)LOKI_LK_LOGSTORE_FLUSH)();
	loki_stub_chainload(payload_sz);
	return 0;
}

void loki_stub_chainload(uint32_t payload_sz)
{
	uint64_t pt_virt = LOKI_PT_L1_PHYS + LOKI_LK_VIRT_OFFSET;
	uint64_t chain_virt = LOKI_CHAINLOAD_PHYS_BASE + LOKI_LK_VIRT_OFFSET;

	arch_prepare_identity_pt(pt_virt);
	arch_dcache_clean_range(chain_virt, payload_sz);

	uint32_t live_fb = *(volatile uint32_t *)(uintptr_t)(LOKI_OVL0_BASE + LOKI_OVL0_L0_ADDR_OFFSET + LOKI_LK_VIRT_OFFSET);
	if (live_fb < LOKI_FB_PA_MIN || live_fb > LOKI_FB_PA_MAX)
		live_fb = LOKI_FB_PHYS_0;

	loki_uart_puts("loki: chainload U-Boot\n");

	*(volatile uint32_t *)(uintptr_t)(LOKI_WDT_NONRST_REG + LOKI_LK_VIRT_OFFSET) = 0xCAFE0001U;

	/* WDT restart in hardware: base 0x10007000, restart 0x08, key 0x1971. */
	*(volatile uint32_t *)(uintptr_t)(0x10007000U + 0x08U + LOKI_LK_VIRT_OFFSET) = 0x1971U;

	arch_mmu_off_jump(LOKI_CHAINLOAD_PHYS_BASE, LOKI_PT_L1_PHYS, live_fb, 0);
}
