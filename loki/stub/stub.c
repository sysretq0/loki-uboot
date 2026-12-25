/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/stub/stub.c — Loader stub main, ported from original Loki
 * payload/stage1/lk_hal.c lk_boot_chainload() and main.c.
 *
 * Flow:
 *   0. Try to load the `loki_sec` Stage-2 EL3 extension from the active
 *      lk slot and attach it through the already-installed EL3 hook.
 *      This happens before the key decision so stock Android (no U-Boot)
 *      and U-Boot boots both get Stage-2. TRACE_CTRL is sent without
 *      RESET_RING, so Stage-1 auto-init early records are kept. On any
 *      failure this is skipped and stock LK continues.
 *   1. Call loki_entry(). It checks the key with LK detect_key,
 *      once. The U-Boot payload is never loaded without an intercept
 *      trigger. On Advan the trigger is Vol Down held at boot.
 *   2. Return 0: return to stock LK immediately. Android boots.
 *      The U-Boot `loki` subpartition is not loaded.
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
 *   No stock firmware load in v1. The stub stages `loki_hyp` into
 *   RKP_NS on both paths: stock-LK/Android reaches it through the EL3
 *   KERNEL_BOOT redirect; U-Boot reaches it through HYP_PREP at its
 *   final kernel handoff.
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

/* Loki private SiP multiplexer: x1=cmd, x2=a1, x3=a2, x4=a3. */
static long loki_sip_cmd(uint32_t cmd, uint64_t a1, uint64_t a2, uint64_t a3)
{
	register uint64_t x0 asm("x0") = LOKI_EL3_SIP_FID64;
	register uint64_t x1 asm("x1") = cmd;
	register uint64_t x2 asm("x2") = a1;
	register uint64_t x3 asm("x3") = a2;
	register uint64_t x4 asm("x4") = a3;

	__asm__ volatile("smc #0"
			 : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3), "+r"(x4)
			 :
			 : "memory");
	return (long)x0;
}

/*
 * Old-Loki deployment model: stock LK's Stage-1 cave stub loads the
 * Stage-2 EL3 extension from the active lk/<slot> container, copies it
 * into BL31-reserved secure memory through the already-installed EL3
 * hook, and attaches the extension to the auto-initialized trace ring.
 * It runs before the LK hook decision, so both stock Android and U-Boot
 * paths get the same Stage-2 extension without U-Boot loading anything.
 * TRACE_CTRL deliberately omits RESET_RING so records captured by the
 * Stage-1 auto-init remain intact.
 */
static int loki_stub_load_el3_ext(void)
{
	uint32_t sec_sz = 0, sec_crc = 0;
	uint64_t stage_va = LOKI_CHAINLOAD_PHYS_BASE + LOKI_LK_VIRT_OFFSET;

	if ((uint32_t)loki_sip_cmd(LOKI_EL3_CMD_PING, 0, 0, 0) != LOKI_EL3_MAGIC)
		return 0;

	int rc = loki_stub_load_sec((uint8_t *)(uintptr_t)stage_va,
				    LOKI_EL3_EXT_MAX_SIZE, &sec_sz, &sec_crc);
	if (rc != 0)
		return rc;

	uint32_t copy_len = (sec_sz + 3U) & ~3U;
	arch_dcache_clean_range(stage_va, copy_len);

	long r = loki_sip_cmd(LOKI_EL3_CMD_STAGE_COPY, LOKI_EL3_EXT_BASE,
			      LOKI_CHAINLOAD_PHYS_BASE, copy_len);
	if (r != 0)
		return (int)r;

	r = loki_sip_cmd(LOKI_EL3_CMD_EXT_LOAD, sec_sz, 0, 0);
	if (r != 0)
		return (int)r;

	/* Attach to the existing ring; do not reset early records.
	 * Apply the persistent `para` filter mask when present so Android
	 * settings take effect in normal stock-LK boot without U-Boot. */
	uint32_t filter_mask = loki_stub_read_filter_mask();
	r = loki_sip_cmd(LOKI_EL3_CMD_TRACE_CTRL, 1,
			 filter_mask, LOKI_EL3_FLAG_ALLOW_OS_CTRL);
	return (int)r;
}

/*
 * Load `loki_hyp` from the same lk slot, stage it into RKP_NS through
 * EL3 (destination bit31=1 selects MT_NS), then register the entry
 * with HYP_CTRL. Stock LK/Android reaches it via the EL3 KERNEL_BOOT
 * redirect; U-Boot reaches it via HYP_PREP. On any failure the native
 * boot path continues untouched.
 */
static int loki_stub_attach_hyp(void)
{
	uint32_t hyp_sz = 0, hyp_crc = 0;
	uint64_t stage_va = LOKI_CHAINLOAD_PHYS_BASE + LOKI_LK_VIRT_OFFSET;

	if ((uint32_t)loki_sip_cmd(LOKI_EL3_CMD_PING, 0, 0, 0) != LOKI_EL3_MAGIC)
		return 0;

	int rc = loki_stub_load_hyp_subpart((uint8_t *)(uintptr_t)stage_va,
					    LOKI_BOARD_HYP_MAX_SIZE, &hyp_sz, &hyp_crc);
	if (rc != 0)
		return rc;
	if (*(volatile uint32_t *)(uintptr_t)(stage_va + 4) != 0x32484B4CU)
		return -2;

	uint32_t copy_len = (hyp_sz + 3U) & ~3U;
	arch_dcache_clean_range(stage_va, copy_len);

	long r = loki_sip_cmd(LOKI_EL3_CMD_STAGE_COPY, LOKI_BOARD_HYP_LOAD_PHYS,
			      LOKI_CHAINLOAD_PHYS_BASE, copy_len);
	if (r != 0)
		return (int)r;

	r = loki_sip_cmd(LOKI_EL3_CMD_HYP_CTRL, 1, LOKI_BOARD_HYP_LOAD_PHYS, 0);
	return (int)r;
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

	/* Stock-LK Stage-1 hook: attach the Stage-2 EL3 extension before
	 * deciding whether to chainload U-Boot. This keeps early EL3 trace
	 * records and works on stock Android with U-Boot absent. */
	(void)loki_stub_load_el3_ext();

	/* Stage EL2 hyp for both paths. Stock-LK/Android reaches it through
	 * the EL3 KERNEL_BOOT redirect; U-Boot later calls HYP_PREP and
	 * jumps to the returned EL2 entry itself at final kernel handoff. */
	(void)loki_stub_attach_hyp();

	/* Intercept first. No payload load before the decision. */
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
