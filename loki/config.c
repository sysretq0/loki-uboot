/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/config.c — compile-time entry config, default stealth.
 *
 * Mode and key combination are compiled in. There is no generic
 * boot_para parser here. Sec has its own persistent reader for the
 * `para` partition in board/mediatek/mt6789/sec.c; this file does
 * not read it.
 *
 * Default:
 *   mode: stealth
 *   key_combination: board default, Advan Vol Down only.
 *     LOKI_BOARD_DEFAULT_KEY_COMBINATION, in board.h.
 *     A different board, or a different combination, changes
 *     only that define. The entry and the keypad reader do
 *     not hardcode Vol Down.
 *   layers: all off in this struct. Sec is enabled separately
 *     from `para`; hyp and init are not implemented yet.
 *
 * This file returns the entry defaults, always. If a runtime
 * config source is added later, it goes here, and the entry must
 * not change. That is the point.
 */
#include "config.h"
#include "board.h"

struct loki_config loki_config_load(void)
{
	struct loki_config cfg;

#ifdef LOKI_BOOT_MODE_MENU
	cfg.mode = LOKI_MODE_MENU;
#else
	cfg.mode = LOKI_MODE_STEALTH;
#endif
	cfg.key_combination = LOKI_BOARD_DEFAULT_KEY_COMBINATION;
	cfg.sec_on = false;
	cfg.hyp_on = false;
	cfg.init_on = false;

	/* Entry config only: compile-time defaults. */
	return cfg;
}
