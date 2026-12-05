/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/config.c — compile-time config, default stealth.
 *
 * Config is compiled in, not read at runtime. No boot_para
 * is read. No boot_para parser exists.
 *
 * Default:
 *   mode: stealth
 *   key_combination: board default, Advan Vol Down only.
 *     LOKI_BOARD_DEFAULT_KEY_COMBINATION, in board.h.
 *     A different board, or a different combination, changes
 *     only that define. The entry and the keypad reader do
 *     not hardcode Vol Down.
 *   layers: all off. v1 has no sec, hyp, or init.
 *
 * This file returns the defaults, always. If a runtime config
 * source is added later, it goes here, and the entry must not
 * change. That is the point.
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

	/* No runtime config source exists yet. Defaults only. */
	return cfg;
}
