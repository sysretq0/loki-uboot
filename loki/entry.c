/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/entry.c — Loki entry point, called from the stock LK hook.
 *
 * Entry contract, from the plan:
 *   - Called at HOOK_TARGET_INIT_CALL, after platform_init(),
 *     before apps_init(). Display, backlight, PMIC up, UFS online.
 *   - Return 0: stock LK continues in the same instance. Android boots.
 *   - Return non-zero, or enter the menu: only when the configured
 *     key combination is held, and only in menu mode or stealth+key.
 *   - Never call stock LK functions by address. No LK symbols here.
 *   - Never hang, never stop boot on a parse failure. Fail to stealth.
 *
 * First test, safe by construction:
 *   LOKI_MENU_WIRED is 0 until the menu exists. Entry reads the key,
 *   logs it if it can, then returns 0 either way. Boot is not lost.
 *   When the menu is wired, LOKI_MENU_WIRED becomes 1, and a held
 *   key enters the menu instead of returning.
 */
#include "entry.h"
#include "config.h"
#include "keypad.h"

/* 0 until the menu is wired. Do not set this to 1 early. */
#ifndef LOKI_MENU_WIRED
#define LOKI_MENU_WIRED 0
#endif

int loki_entry(void)
{
	struct loki_config cfg;
	bool key_held;

	/* Default is plain stealth. A missing or corrupt boot_para
	 * must not stop boot. loki_config_load() guarantees that. */
	cfg = loki_config_load();

	/* Hardware key only. No LK detect_key call. */
	key_held = loki_key_held(cfg.key_combination);

	if (cfg.mode == LOKI_MODE_MENU) {
#if LOKI_MENU_WIRED
		return loki_menu_run();
#else
		/* Menu mode, menu not wired yet: return, do not hang. */
		return 0;
#endif
	}

	/* Stealth: no key, no menu. Return to stock LK. */
	if (!key_held)
		return 0;

#if LOKI_MENU_WIRED
	return loki_menu_run();
#else
	/* Stealth + key, menu not wired yet: return, do not hang. */
	return 0;
#endif
}
