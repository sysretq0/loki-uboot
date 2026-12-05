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
 * This is essential, like bio_read. At HOOK_TARGET_INIT_CALL the
 * keypad is not init yet, so a raw KPD_MEM1 read always says
 * released, no matter how long the key is held. That is what
 * happened on the first flash: Vol Down held, stub returned
 * stealth, LK continued and entered factory mode itself.
 * detect_key is LK's own function. It inits and debounces the
 * keypad, and it reads the PMIC keys too, so Vol Up and Power
 * work as well. The old raw matrix reader is deleted.
 *
 * Combination: a bitmask of enum loki_key. Every key in the
 * mask must be held. One key, Vol Down, is the Advan default.
 * Two keys, Vol Down + Vol Up, would be a different mask.
 * The mask is configurable, in boot_para and in the board
 * default. The reader does not hardcode Vol Down.
 *
 * Debounce: read the combination twice, with a short busy loop
 * between. Both reads must agree that the combination is
 * held. A bouncing key, or a single bad read, does not
 * trigger the menu.
 */
#include <stdint.h>

#include "config.h"
#include "keypad.h"
#include "board.h"

typedef int (*lk_detect_key_fn)(uint16_t keycode);

static bool key_held_once(uint32_t key_combination)
{
	unsigned int key;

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

		if (((lk_detect_key_fn)(uintptr_t)LOKI_LK_DETECT_KEY)(code) == 0)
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
