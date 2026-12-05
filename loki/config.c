/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/config.c — boot_para config, default stealth, failure non-fatal.
 *
 * boot_para is the main configurable: which is active.
 * Details live in the boot_linux vfat image, not here.
 *
 * This file is a stub for the first test. It returns the default
 * config, always. The real boot_para parser goes here later, in
 * the same file, with CRC32, and the same default on any failure.
 * The entry must not change when the parser lands. That is the point.
 */
#include "config.h"

struct loki_config loki_config_load(void)
{
	struct loki_config cfg;

	cfg.mode = LOKI_MODE_STEALTH;
	cfg.key_combination = 1U << LOKI_KEY_VOL_DOWN;
	cfg.sec_on = false;
	cfg.hyp_on = false;
	cfg.init_on = false;

	/* TODO: parse boot_para, CRC32, fall back to this default
	 * on missing, corrupt, or bad CRC. */
	return cfg;
}
