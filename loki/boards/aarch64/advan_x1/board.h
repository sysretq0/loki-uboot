/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/boards/aarch64/advan_x1/board.h — Advan X1 board facts for Loki.
 *
 * Facts only, compiled in. No stock LK symbols, no LK calls.
 * Key map, proven where it says proven:
 *
 *   VOL_DOWN: matrix keypad, row 0 col 0, bit 0 in KPD_MEM1.
 *     Proven by kernel DTS and U-Boot DTS: 1 row, 1 column,
 *     MATRIX_KEY(0, 0, KEY_VOLUMEDOWN). KPD_MEM1 is at
 *     KEYPAD_BASE + 0x04, active-low: 0 = pressed.
 *   VOL_UP: PMIC "home" key, MT6366 TOPSTATUS bit 3.
 *     Not a matrix key on Advan. PMIC read is not implemented
 *     in Loki yet, and its polarity is unverified on hardware
 *     (see loki/keypad.c). A combination containing VOL_UP
 *     therefore never triggers, by design, until that is fixed.
 *   POWER: PMIC power key, MT6366 TOPSTATUS bit 1.
 *     Same as VOL_UP: PMIC, not implemented, never triggers.
 *
 * Other boards: copy this file, change only the facts.
 * Do not guess a bit. If a key is not proven on that board,
 * mark it PMIC / unimplemented, or leave it out.
 */
#ifndef __LOKI_BOARD_ADVAN_X1_H
#define __LOKI_BOARD_ADVAN_X1_H

/* LK runs with MMU on. Hardware registers are at physical
 * address + 0xFFFF000000000000. Accessing the physical
 * address as a VA faults: expdb showed PC in loki_uart_puts,
 * FAR 0x11002014, EC 0x25 data abort, because loki/uart.c
 * used UART0 phys 0x11002000 with no VA offset. Every
 * hardware access in the stub must add this offset.
 * The same bug was in loki/keypad.c. Fixed in both. */
#define LOKI_LK_VIRT_OFFSET		0xFFFF000000000000ULL

#define LOKI_BOARD_KEYPAD_BASE		0x10010000UL
#define LOKI_BOARD_UART0_BASE		0x11002000UL
#define LOKI_BOARD_PWRAP_BASE		0x10026000UL

/* Matrix keypad: KPD_MEM1..5, offset 0x04 + (bit / 16) * 4. */
#define LOKI_BOARD_KPD_MEM1_OFS	0x04

/* Key sources. */
#define LOKI_KEY_SRC_MATRIX		0
#define LOKI_KEY_SRC_PMIC		1

/* Per-key map: source, bit. PMIC reg is MT6366 TOPSTATUS 0x28. */
#define LOKI_KEY_VOL_DOWN_SRC		LOKI_KEY_SRC_MATRIX
#define LOKI_KEY_VOL_DOWN_BIT		0
#define LOKI_KEY_VOL_UP_SRC		LOKI_KEY_SRC_PMIC
#define LOKI_KEY_VOL_UP_BIT		3
#define LOKI_KEY_POWER_SRC		LOKI_KEY_SRC_PMIC
#define LOKI_KEY_POWER_BIT		1
#define LOKI_KEY_PMIC_TOPSTATUS_REG	0x28

/* Default intercept for Advan: Vol Down only. */
#define LOKI_BOARD_DEFAULT_KEY_COMBINATION \
	(1U << 1) /* LOKI_KEY_VOL_DOWN */

/*
 * Loader stub facts. These are Advan X1 stock LK addresses,
 * ported by reversing stock LK. They live here, in the board
 * file, and only here. Generic stub code must never hardcode
 * them. A new board copies this file and fills in its own.
 *   - bio_open_by_label / bio_read / bio_close: read the `loki`
 *     subpartition from UFS. At hook time UFS is LK's, and no
 *     own UFS driver exists yet. That is the ONLY thing the
 *     stub cannot do without stock LK. Loading only, never
 *     keys, display, or decisions. Everything else the stub
 *     does itself, in hardware: keypad, UART, framebuffer
 *     from OVL0, watchdog restart, slot from the BCB,
 *     current then plain lk, never the other slot.
 * Cave: DEADCODE_MSDC_EMMC, holds ONLY the stub, not Loki.
 * Hook: HOOK_TARGET_INIT_CALL, in bootstrap2().
 * Chainload: U-Boot at 0x60000000, PT_L1 at 0x601F0000.
 * Framebuffer: 0xFE007000, 1080x2460, stride 4352.
 */
#define LOKI_BOARD_HOOK_CALLER_VA	0xFFFF000050F04A2CULL
#define LOKI_BOARD_HOOK_STOCK_TARGET_VA	0xFFFF000050F46378ULL
#define LOKI_BOARD_CAVE_ADDR		0xFFFF000050F1F240ULL
#define LOKI_BOARD_CAVE_SIZE		27552U
#define LOKI_BOARD_CHAINLOAD_PHYS_BASE	0x60000000ULL
#define LOKI_BOARD_PT_L1_PHYS		0x601F0000ULL
#define LOKI_BOARD_FB_PHYS_0		0xFE007000U
#define LOKI_BOARD_FB_PA_MIN		0xFE000000U
#define LOKI_BOARD_FB_PA_MAX		0xFF800000U

/* EL3 Stage-2 extension (`loki_sec` subpartition) is loaded by the
 * stock-LK-side stub and copied into BL31-reserved secure memory. */
#define LOKI_BOARD_EL3_EXT_BASE		0x48300000ULL
#define LOKI_BOARD_EL3_EXT_MAX_SIZE	0x00040000U

/* Loki EL2 hyp (`loki_hyp` subpartition): stock-LK stub loads it into
 * RKP_NS (0xD0200000..0xD0400000, kernel no-map) only for the Android
 * path; EL3 redirects the KERNEL_BOOT handoff to it. */
#define LOKI_BOARD_HYP_LOAD_PHYS	0xD0200000ULL
#define LOKI_BOARD_HYP_MAX_SIZE		0x00020000U

#define LOKI_LK_BIO_OPEN_BY_LABEL	0xFFFF000050F55D7CULL
#define LOKI_LK_BIO_READ		0xFFFF000050F55E08ULL
#define LOKI_LK_BIO_CLOSE		0xFFFF000050F55D0CUL

/* Stock LK printf and logstore flush (identical across Advan X1 v4/v5). */
#define LOKI_LK_PRINTF			0xFFFF000050F58354ULL
#define LOKI_LK_LOGSTORE_FLUSH		0xFFFF000050F5C324ULL

/* LK detect_key, int detect_key(u16 keycode), non-zero is pressed.
 * Keycodes: Vol Down 1, Vol Up 6, Power 2.
 * Verified in stock lk.img: real function at 0x50F5B940, prologue
 * stp x29, x30, [sp, #-16]!, indexes a table by keycode, checks
 * keycodes 0x47, 0x6, 0x3, 0x2. Same address in original Loki and
 * loki-bootloader board files.
 * For Vol Down (keycode 1) it reads KPD_MEM1 bit 0 directly.
 * It does not init or debounce the keypad. There is no keypad
 * init in stock LK at all. Vol Up and Power go through LK's
 * pwrap/PMIC path. */
#define LOKI_LK_DETECT_KEY		0xFFFF000050F5B940UL

/* detect_key keycodes, per device, NOT portable.
 * Advan: Vol Down 1, Vol Up 6, Power 2.
 * Infinix X689B: Vol Down 1, Vol Up 0, Power 8.
 * Vol Down happens to be 1 on both, Vol Up and Power do not.
 * Original Loki generated these per profile, loki-bootloader
 * stores them per board in board.json "keycodes". */
#define LOKI_KEYCODE_VOL_DOWN		1U
#define LOKI_KEYCODE_VOL_UP		6U
#define LOKI_KEYCODE_POWER		2U

#endif
