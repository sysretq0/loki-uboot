/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/entry.c — Loki entry point, called from the stock LK hook.
 *
 * Entry contract, from the plan:
 *   - Called at HOOK_TARGET_INIT_CALL, after platform_init(),
 *     before apps_init(). Display, backlight, PMIC up, UFS online.
 *   - Return LOKI_RETURN_TO_LK (0): stock LK continues in the
 *     same instance. Android boots.
 *   - Return LOKI_ENTER_UBOOT (1): enter U-Boot. Do not return
 *     to stock LK. U-Boot starts, and its own boot menu is the
 *     menu. There is no separate Loki menu.
 *   - Never call stock LK functions by address. No LK symbols here.
 *   - Never hang, never stop boot on a parse failure. Fail to stealth.
 *
 * Hook, v1:
 *   - Config comes from loki_config_load(). Default is stealth,
 *     Vol Down only, on Advan. A different combination is a
 *     different bitmask, not a different entry.
 *   - Key is read from hardware, by loki_key_held(). No LK
 *     detect_key call. Every key in the combination must be held.
 *   - Decision is logged on UART0, so the intercept can be
 *     tested: "loki: key held" means the hook saw the
 *     combination. "loki: stealth" means it did not.
 *   - Stealth, no key: return 0. Android boots, U-Boot never runs.
 *   - Stealth + key, or mode menu: return 1. Enter U-Boot.
 *     U-Boot shows its bootmenu, on UART and on screen.
 *     Boot Android in that menu boots the system, like og Loki.
 */
#include "entry.h"
#include "config.h"
#include "keypad.h"
#include "uart.h"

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
		loki_uart_puts("loki: menu mode, entering U-Boot\n");
		return LOKI_ENTER_UBOOT;
	}

	/* Stealth: no key, no menu. Return to stock LK. */
	if (!key_held) {
		loki_uart_puts("loki: stealth, key not held\n");
		return LOKI_RETURN_TO_LK;
	}

	loki_uart_puts("loki: key held, intercept, entering U-Boot\n");
	return LOKI_ENTER_UBOOT;
}
