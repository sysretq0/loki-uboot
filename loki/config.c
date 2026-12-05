/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/config.c — boot_para config, default stealth, failure non-fatal.
 *
 * boot_para is the main configurable: which is active.
 * Details live in the boot_linux vfat image, not here.
 *
 * Default, until the boot_para parser lands:
 *   mode: stealth
 *   key_combination: board default, Advan Vol Down only.
 *     LOKI_BOARD_DEFAULT_KEY_COMBINATION, in board.h.
 *     A different board, or a different combination, changes
 *     only that define, or the boot_para value. The entry and
 *     the keypad reader do not hardcode Vol Down.
 *   layers: all off. v1 has no sec, hyp, or init.
 *
 * This file is a stub for the first test. It returns the default
 * config, always. The real boot_para parser goes here later, in
 * the same file, with CRC32, and the same default on any failure.
 * The entry must not change when the parser lands. That is the point.
 */
#include "config.h"
#include "board.h"

struct loki_config loki_config_load(void)
{
	struct loki_config cfg;

	cfg.mode = LOKI_MODE_STEALTH;
	cfg.key_combination = LOKI_BOARD_DEFAULT_KEY_COMBINATION;
	cfg.sec_on = false;
	cfg.hyp_on = false;
	cfg.init_on = false;

	/* TODO: parse boot_para, CRC32, fall back to this default
	 * on missing, corrupt, or bad CRC. */
	return cfg;
}
