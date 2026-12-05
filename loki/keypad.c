/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/keypad.c — Hardware key reading, via LK detect_key.
 *
 * One LK call: int detect_key(u16 keycode), non-zero is pressed.
 * Address is in board.h, LOKI_LK_DETECT_KEY, per LK version.
 * Keycodes are per device, in board.h, LOKI_KEYCODE_*.
 * Advan: Vol Down 1, Vol Up 6, Power 2. They are not
 * portable: Infinix X689B is Vol Up 0, Power 8.
 *
 * This is essential, like bio_read. For Vol Down (keycode 1),
 * detect_key reads KPD_MEM1 bit 0 directly, the same register
 * the old raw matrix reader read. It does not init or debounce
 * the keypad. There is no keypad init in stock LK at all. Vol Up
 * and Power go through LK's pwrap/PMIC path, so they work as
 * well. The old raw matrix reader is deleted.
 *
 * Combination: a bitmask of enum loki_key. Every key in the
 * mask must be held. One key, Vol Down, is the Advan default.
 * Two keys, Vol Down + Vol Up, would be a different mask.
 * The mask is compile-time config, in the board default.
 * The reader does not hardcode Vol Down.
 *
 * One call per key, once per decision. No double read, no
 * debounce loop.
 */
#include <stdint.h>

#include "config.h"
#include "keypad.h"
#include "board.h"

typedef int (*lk_detect_key_fn)(uint16_t keycode);

bool loki_key_held(uint32_t key_combination)
{
	unsigned int key;

	if (!key_combination)
		return false;

	for (key = 0; key < 3; key++) {
		uint16_t code;

		if (!(key_combination & (1U << key)))
			continue;

		switch (key) {
		case LOKI_KEY_VOL_DOWN:
			code = LOKI_KEYCODE_VOL_DOWN;
			break;
		case LOKI_KEY_VOL_UP:
			code = LOKI_KEYCODE_VOL_UP;
			break;
		case LOKI_KEY_POWER:
			code = LOKI_KEYCODE_POWER;
			break;
		default:
			return false;
		}

		/* One call per key, once. No second read. */
		if (((lk_detect_key_fn)(uintptr_t)LOKI_LK_DETECT_KEY)(code) == 0)
			return false;
	}

	return true;
}
