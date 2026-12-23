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
 *   - Never hang, never stop boot on a parse failure. Fail to stealth.
 *
 * Hook:
 *   - Entry config (mode/key) is compile-time. No boot_para is
 *     read here; sec is enabled separately from `para`.
 *     Default is stealth, Vol Down only, on Advan. A different
 *     combination is a different bitmask, not a different entry.
 *   - Key is read with LK detect_key, once, by loki_key_held().
 *     Every key in the combination must be held.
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

	/* Entry config: compile-time defaults. */
	cfg = loki_config_load();

	if (cfg.mode == LOKI_MODE_MENU) {
		loki_uart_puts("loki: always-enter mode, entering U-Boot\n");
		return LOKI_ENTER_UBOOT;
	}

	/* Hardware key only, with LK detect_key, once. */
	key_held = loki_key_held(cfg.key_combination);

	/* Stealth: no key, no menu. Return to stock LK. */
	if (!key_held) {
		loki_uart_puts("loki: stealth, key not held\n");
		return LOKI_RETURN_TO_LK;
	}

	loki_uart_puts("loki: key held, intercept, entering U-Boot\n");
	return LOKI_ENTER_UBOOT;
}
