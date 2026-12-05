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

#endif
