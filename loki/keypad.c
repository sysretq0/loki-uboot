/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/keypad.c — Hardware key reading, no LK calls.
 *
 * MediaTek keypad matrix, from advan-x1-uboot, button driver:
 *   - KPD_MEM1..5, active-low: 0 = pressed, 1 = released.
 *   - KPD_MEM1 offset 0x04, bit/16 * 4, per key bit.
 *   - Keypad base is board-specific, from loki/boards/<board>/board.json.
 *     Advan X1: KEYPAD_BASE 0x10010000.
 *
 * This file is a stub for the first test. It returns false, always.
 * The real matrix reader goes here later, with the board keypad
 * base and the Vol Up / Vol Down / Power bit positions from the
 * board file. The entry must not change when the reader lands.
 * Returning false is safe: stealth, no menu, boot continues.
 */
#include "config.h"
#include "keypad.h"

bool loki_key_held(uint32_t key_combination)
{
	(void)key_combination;

	/* TODO: read KPD_MEM1..5 at the board keypad base, active-low,
	 * and check every bit in key_combination. */
	return false;
}
