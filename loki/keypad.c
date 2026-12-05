/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/keypad.c — Hardware key reading, no LK calls.
 *
 * Reads the MediaTek keypad matrix directly, from the board
 * keypad base in loki/boards/<board>/board.h:
 *   - KPD_MEM1..5, offset 0x04 + (bit / 16) * 4, 16 bits per reg.
 *   - Active-low: 0 = pressed, 1 = released.
 *   - Same layout as drivers/button/button-mtk-keys.c.
 *
 * At HOOK_TARGET_INIT_CALL, stock LK has already run
 * platform_init(). LK uses the keypad itself to decide the
 * boot mode, so the matrix is up and readable. Loki does not
 * init the keypad, and does not touch its clock, debounce,
 * or select registers. If LK did not init it, the read is
 * still safe: a bad read returns not-held, never a hang.
 *
 * Combination: a bitmask of enum loki_key. Every key in the
 * mask must be held. One key, Vol Down, is the Advan default.
 * Two keys, Vol Down + Vol Up, would be a different mask.
 * The mask is configurable, in boot_para and in the board
 * default. The reader does not hardcode Vol Down.
 *
 * Debounce: read the matrix twice, with a short busy loop
 * between. Both reads must agree that the combination is
 * held. A bouncing key, or a single bad read, does not
 * trigger the menu.
 *
 * PMIC keys (Vol Up and Power on Advan, MT6366 TOPSTATUS):
 * not implemented yet. Reading them needs a pwrap read
 * transaction, and their polarity is unverified on hardware.
 * A combination containing a PMIC key therefore never
 * triggers. That is fail-safe: it boots stealth, instead of
 * triggering the menu on a wrong polarity read.
 * Do not enable PMIC keys until the pwrap read and the
 * polarity are verified on the phone.
 */
#include "config.h"
#include "keypad.h"
#include "board.h"

static volatile uint16_t *kpd_reg(unsigned int bit)
{
	/* LK VA, not phys. See board.h. Same fault as UART. */
	uintptr_t addr = (uintptr_t)LOKI_BOARD_KEYPAD_BASE +
			 (uintptr_t)LOKI_LK_VIRT_OFFSET +
			 LOKI_BOARD_KPD_MEM1_OFS +
			 (bit / 16) * 4;
	return (volatile uint16_t *)addr;
}

static bool matrix_key_held(unsigned int bit)
{
	uint16_t val = *kpd_reg(bit);
	return (val & (1U << (bit % 16))) == 0;
}

static bool key_held_once(uint32_t key_combination)
{
	unsigned int key;

	for (key = 0; key < 3; key++) {
		unsigned int src;
		unsigned int bit;

		if (!(key_combination & (1U << key)))
			continue;

		switch (key) {
		case LOKI_KEY_VOL_DOWN:
			src = LOKI_KEY_VOL_DOWN_SRC;
			bit = LOKI_KEY_VOL_DOWN_BIT;
			break;
		case LOKI_KEY_VOL_UP:
			src = LOKI_KEY_VOL_UP_SRC;
			bit = LOKI_KEY_VOL_UP_BIT;
			break;
		case LOKI_KEY_POWER:
			src = LOKI_KEY_POWER_SRC;
			bit = LOKI_KEY_POWER_BIT;
			break;
		default:
			return false;
		}

		if (src != LOKI_KEY_SRC_MATRIX)
			return false;

		if (!matrix_key_held(bit))
			return false;
	}

	return true;
}

bool loki_key_held(uint32_t key_combination)
{
	unsigned int i;

	if (!key_combination)
		return false;

	/* Two agreeing reads. A short busy loop between them. */
	if (!key_held_once(key_combination))
		return false;

	for (i = 0; i < 1000; i++)
		__asm__ volatile("nop");

	return key_held_once(key_combination);
}
