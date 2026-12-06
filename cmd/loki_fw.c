// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * cmd/loki_fw.c — Loki Firmware submenu.
 *
 * The Loki Firmware entry (3) in the main bootmenu opens this submenu.
 * It has four toggles plus a way back:
 *
 *   1. sec   - Loki sec (EL3 SMC tracer)
 *   2. hyp   - Loki hyp (EL2, not implemented yet)
 *   3. init  - Loki init (EL1, not implemented yet)
 *   4. Select all / Clear all - one bulk toggle: if all three are on,
 *      turn all off; if any are off, turn all on.
 *   5. Back  - return to the main bootmenu.
 *
 * Session only, in memory only. The toggles change in-memory state
 * for the current U-Boot session. They never write the persistent
 * config in the `para` partition. In particular they never call
 * `sec on/off/toggle`, which write para. Persistent enable stays a
 * separate manual write (the runtime binary `loki sec config on/off`,
 * or `sec on/off` at the U-Boot prompt).
 *
 * What each toggle does:
 *   sec  - flips live tracing via the TRACE_CTRL SMC only
 *          (loki_sec_enable/loki_sec_disable). No para read, no para
 *          write. If tracing was enabled at boot by the persistent
 *          config, the submenu shows sec ON and toggling it OFF
 *          disables tracing for this session only; the next boot
 *          turns it on again, because para is untouched. The menu
 *          also keeps its own session flag (loki_fw_sec_on) for what
 *          the user toggled sec to in this session. The bulk toggle
 *          uses the session flags, not the live hook state, so it
 *          works even when the hook does not answer: the sec entry
 *          label still shows the live hook state ([ON]/[OFF]/[hook
 *          absent]), but Select all / Clear all is decided by the
 *          three session flags.
 *   hyp  - flips a RAM flag only. Hyp is not implemented yet, so the
 *          toggle has no effect. The entry says so.
 *   init - flips a RAM flag only. Init is not implemented yet, so the
 *          toggle has no effect. The entry says so.
 *
 * Navigation matches the main bootmenu: UP/DOWN to move, ENTER to
 * select, number keys 1-5 as shortcuts, ESC to go back. It uses the
 * same menu framework (menu_create/menu_get_choice) and the same key
 * loop (bootmenu_loop) as bootmenu and eficonfig, so serial and the
 * button keyboard both work.
 */
#include <ansi.h>
#include <cli.h>
#include <command.h>
#include <env.h>
#include <errno.h>
#include <linux/string.h>
#include <linux/types.h>
#include <menu.h>
#include <stdio.h>
#include <vsprintf.h>
#include "../board/mediatek/mt6789/firmware.h"

#if IS_ENABLED(CONFIG_LOKI_SEC)
#include "../board/mediatek/mt6789/sec.h"
#endif

/* Submenu entries. */
enum loki_fw_id {
	LOKI_FW_SEC = 0,
	LOKI_FW_HYP,
	LOKI_FW_INIT,
	LOKI_FW_BULK,
	LOKI_FW_BACK,
	LOKI_FW_COUNT,
};

#define LOKI_FW_KEY_SEC	"1"
#define LOKI_FW_KEY_HYP	"2"
#define LOKI_FW_KEY_INIT	"3"
#define LOKI_FW_KEY_BULK	"4"
#define LOKI_FW_KEY_BACK	"5"

struct loki_fw_menu {
	int active;
	int last_active;
	int count;
	/* Persistent sec state in para, read once at open, display
	 * only. -2 = sec not built in, -1 = no config, 0 = disabled,
	 * 1 = enabled. Never written by this menu. */
	int para_state;
};

/* hyp/init/sec session state. RAM only, kept for the U-Boot session.
 * hyp/init: nothing reads these yet, hyp and init are not implemented.
 * sec: the menu's own intent for what the user toggled sec to in this
 * session. Initialised from the live hook state when the submenu
 * opens. The bulk toggle is decided by these three flags, never by
 * the live hook state, so Select all / Clear all works even when the
 * hook does not answer PING. */
static int loki_fw_hyp_on;
static int loki_fw_init_on;
static int loki_fw_sec_on;

static struct loki_fw_menu loki_fw;

/* Live sec tracing state. 1 = on, 0 = off, -1 = sec not built in,
 * -2 = hook not present. Read from the hook, never from para. */
static int loki_fw_sec_state(void)
{
#if IS_ENABLED(CONFIG_LOKI_SEC)
	u32 status = 0;
	u64 seq = 0;

	if (!loki_sec_is_present())
		return -2;
	if (loki_sec_status(&status, &seq) != 0)
		return -2;
	return (status & 1U) ? 1 : 0;
#else
	return -1;
#endif
}

/* Enable/disable tracing for this session only. Pure SMC, no para. */
static int loki_fw_sec_set(int on)
{
#if IS_ENABLED(CONFIG_LOKI_SEC)
	if (on) {
		int ret = loki_sec_load_stage2();
		if (ret)
			return ret;
		return loki_sec_enable(LOKI_SEC_FILTER_DEFAULT);
	}
	return loki_sec_disable();
#else
	return -ENODEV;
#endif
}

static int loki_fw_all_on(void)
{
	return loki_fw_sec_on && loki_fw_hyp_on && loki_fw_init_on;
}

static void loki_fw_sec_toggle(void)
{
	int state = loki_fw_sec_state();
	int ret;

	if (state == -1) {
		printf("loki_fw: sec not built in (CONFIG_LOKI_SEC is not set)\n");
		return;
	}
	/* Flip the session flag regardless of hook presence, so the
	 * bulk toggle works from the state the user controls. Then
	 * attempt the SMC; if the hook is absent it fails and the
	 * failure is logged, but the flag stays flipped. */
	loki_fw_sec_on = !loki_fw_sec_on;
	ret = loki_fw_sec_set(loki_fw_sec_on);
	if (ret)
		printf("loki_fw: %s tracing failed: %d\n",
		       loki_fw_sec_on ? "enable" : "disable", ret);
}

static void loki_fw_bulk_toggle(void)
{
	int all_on = loki_fw_all_on();

	if (all_on) {
		/* Clear all. */
		loki_fw_sec_on = 0;
		loki_fw_hyp_on = 0;
		loki_fw_init_on = 0;
		if (loki_fw_sec_set(0) != 0)
			printf("loki_fw: disable tracing failed\n");
	} else {
		/* Select all. */
		loki_fw_sec_on = 1;
		loki_fw_hyp_on = 1;
		loki_fw_init_on = 1;
		if (loki_fw_sec_set(1) != 0)
			printf("loki_fw: enable tracing failed\n");
	}
}

static void loki_fw_action(int id)
{
	switch (id) {
	case LOKI_FW_SEC:
		loki_fw_sec_toggle();
		break;
	case LOKI_FW_HYP:
		loki_fw_hyp_on = !loki_fw_hyp_on;
		break;
	case LOKI_FW_INIT:
		loki_fw_init_on = !loki_fw_init_on;
		break;
	case LOKI_FW_BULK:
		loki_fw_bulk_toggle();
		break;
	default:
		break;
	}
	/* State changed (or was attempted). Force a reprint on the
	 * next display: need_reprint only fires when active moves. */
	loki_fw.last_active = -1;
}

/* Build the display line for one entry. */
static void loki_fw_item_line(int id, char *buf, size_t size)
{
	int sec_state;

	switch (id) {
	case LOKI_FW_SEC:
		sec_state = loki_fw_sec_state();
		if (sec_state == 1)
			snprintf(buf, size, "1. sec   [ON]");
		else if (sec_state == 0)
			snprintf(buf, size, "1. sec   [OFF]");
		else if (sec_state == -1)
			snprintf(buf, size, "1. sec   [not built in]");
		else
			snprintf(buf, size, "1. sec   [hook absent]");
		break;
	case LOKI_FW_HYP:
		snprintf(buf, size, "2. hyp   [%s] (not implemented)",
			 loki_fw_hyp_on ? "ON" : "OFF");
		break;
	case LOKI_FW_INIT:
		snprintf(buf, size, "3. init  [%s] (not implemented)",
			 loki_fw_init_on ? "ON" : "OFF");
		break;
	case LOKI_FW_BULK:
		snprintf(buf, size, "4. %s",
			 loki_fw_all_on() ? "Clear all" : "Select all");
		break;
	case LOKI_FW_BACK:
		snprintf(buf, size, "5. Back");
		break;
	default:
		snprintf(buf, size, "?");
		break;
	}
}

static void loki_fw_print_entry(void *data)
{
	int id = (int)(uintptr_t)data;
	int reverse = (loki_fw.active == id);
	char line[64];

	loki_fw_item_line(id, line, sizeof(line));

	/* Same layout as the main bootmenu: entries start at row 4. */
	printf(ANSI_CURSOR_POSITION, id + 4, 7);
	if (reverse)
		puts(ANSI_COLOR_REVERSE);
	printf("%s", line);
	if (reverse)
		puts(ANSI_COLOR_RESET);
}

static void loki_fw_display_statusline(struct menu *m)
{
	(void)m;

	printf(ANSI_CURSOR_POSITION, 1, 1);
	puts(ANSI_CLEAR_LINE);
	printf(ANSI_CURSOR_POSITION, 2, 3);
	puts("*** Loki Firmware ***");
	puts(ANSI_CLEAR_LINE_TO_END);
	printf(ANSI_CURSOR_POSITION, 3, 1);
	puts(ANSI_CLEAR_LINE);
	printf(ANSI_CURSOR_POSITION, 3, 3);
	puts("Session only: toggles do NOT write para.");
	puts(ANSI_CLEAR_LINE_TO_END);
	/* Row 4 is the first entry, so the persistent state goes on
	 * the footer rows below the entries. */
	printf(ANSI_CURSOR_POSITION, loki_fw.count + 5, 1);
	puts(ANSI_CLEAR_LINE);
	printf(ANSI_CURSOR_POSITION, loki_fw.count + 5, 3);
	if (loki_fw.para_state == -2)
		puts("Persistent (para): n/a (sec not built in)");
	else if (loki_fw.para_state == -1)
		puts("Persistent (para): none (sec off)");
	else
		printf("Persistent (para): %s (unchanged by this menu)",
		       loki_fw.para_state ? "enabled" : "disabled");
	puts(ANSI_CLEAR_LINE_TO_END);
	printf(ANSI_CURSOR_POSITION, loki_fw.count + 6, 1);
	puts(ANSI_CLEAR_LINE);
	printf(ANSI_CURSOR_POSITION, loki_fw.count + 6, 3);
	puts("Press UP/DOWN to move, ENTER to select, ESC to quit");
	puts(ANSI_CLEAR_LINE_TO_END);
	printf(ANSI_CURSOR_POSITION, loki_fw.count + 7, 1);
	puts(ANSI_CLEAR_LINE);
}

static const char *loki_fw_key(int id)
{
	switch (id) {
	case LOKI_FW_SEC:
		return LOKI_FW_KEY_SEC;
	case LOKI_FW_HYP:
		return LOKI_FW_KEY_HYP;
	case LOKI_FW_INIT:
		return LOKI_FW_KEY_INIT;
	case LOKI_FW_BULK:
		return LOKI_FW_KEY_BULK;
	case LOKI_FW_BACK:
		return LOKI_FW_KEY_BACK;
	default:
		return NULL;
	}
}

static char *loki_fw_choice_entry(void *data)
{
	struct cli_ch_state s_cch, *cch = &s_cch;
	enum bootmenu_key key = BKEY_NONE;
	struct loki_fw_menu *fw = data;

	cli_ch_init(cch);

	while (1) {
		key = bootmenu_loop((struct bootmenu_data *)fw, cch);

		switch (key) {
		case BKEY_UP:
			if (fw->active > 0)
				--fw->active;
			/* No key selected, regenerate menu. */
			return NULL;
		case BKEY_DOWN:
			if (fw->active < fw->count - 1)
				++fw->active;
			/* No key selected, regenerate menu. */
			return NULL;
		case BKEY_SHORTCUT:
			/* '1'-'9' map to 0-8, '0' maps to -1 (reserved).
			 * Out of range: regenerate menu. */
			if (cch->shortcut_key < 0 ||
			    cch->shortcut_key >= fw->count)
				return NULL;
			fw->active = cch->shortcut_key;
			fallthrough;
		case BKEY_SELECT:
			return (char *)loki_fw_key(fw->active);
		case BKEY_QUIT:
			/* Quit by choosing Back, the last entry. */
			return (char *)loki_fw_key(LOKI_FW_BACK);
		default:
			break;
		}
	}
}

static bool loki_fw_need_reprint(void *data)
{
	struct loki_fw_menu *fw = data;
	bool need_reprint;

	need_reprint = fw->last_active != fw->active;
	fw->last_active = fw->active;

	return need_reprint;
}

/* Read the persistent sec state once, display only. Never written. */
static int loki_fw_para_state(void)
{
#if IS_ENABLED(CONFIG_LOKI_SEC)
	struct loki_sec_cfg cfg;
	int ret = loki_sec_cfg_read(&cfg);

	if (ret == -ENOENT)
		return -1;
	if (ret != 0)
		return -1;
	return cfg.enabled ? 1 : 0;
#else
	return -2;
#endif
}

static int do_loki_fw(struct cmd_tbl *cmdtp, int flag, int argc,
		      char *const argv[])
{
	struct menu *menu;
	void *choice = NULL;
	int id;

	if (argc >= 2 && strcmp(argv[1], "load") == 0) {
		const char *slot = (argc >= 3) ? argv[2] : env_get("android_slot");
		int rc;

		if (!slot || !*slot)
			slot = "a";
		rc = loki_fw_bringup(slot);
		if (rc) {
			printf("loki_fw: firmware bringup failed (slot %s): %d\n",
			       slot, rc);
			return CMD_RET_FAILURE;
		}
		printf("loki_fw: firmware started (slot %s)\n", slot);
		return CMD_RET_SUCCESS;
	}

	loki_fw.active = 0;
	loki_fw.last_active = -1;
	loki_fw.count = LOKI_FW_COUNT;
	loki_fw.para_state = loki_fw_para_state();
	/* Check the live hook state first (e.g. LOKI_EL3_TRACE_ON_BOOT),
	 * falling back to the persistent para config if hook is absent. */
	{
		int live = loki_fw_sec_state();
		loki_fw_sec_on = (live >= 0) ? (live == 1)
					     : (loki_fw.para_state == 1);
	}
	loki_fw_hyp_on = 0;
	loki_fw_init_on = 0;

	menu = menu_create(NULL, -1, 1, loki_fw_display_statusline,
			   loki_fw_print_entry, loki_fw_choice_entry,
			   loki_fw_need_reprint, &loki_fw);
	if (!menu)
		return CMD_RET_FAILURE;

	if (menu_item_add(menu, LOKI_FW_KEY_SEC,
			  (void *)(uintptr_t)LOKI_FW_SEC) != 1)
		goto cleanup;
	if (menu_item_add(menu, LOKI_FW_KEY_HYP,
			  (void *)(uintptr_t)LOKI_FW_HYP) != 1)
		goto cleanup;
	if (menu_item_add(menu, LOKI_FW_KEY_INIT,
			  (void *)(uintptr_t)LOKI_FW_INIT) != 1)
		goto cleanup;
	if (menu_item_add(menu, LOKI_FW_KEY_BULK,
			  (void *)(uintptr_t)LOKI_FW_BULK) != 1)
		goto cleanup;
	if (menu_item_add(menu, LOKI_FW_KEY_BACK,
			  (void *)(uintptr_t)LOKI_FW_BACK) != 1)
		goto cleanup;

	menu_default_set(menu, LOKI_FW_KEY_SEC);

	puts(ANSI_CURSOR_HIDE);
	puts(ANSI_CLEAR_CONSOLE);
	printf(ANSI_CURSOR_POSITION, 1, 1);

	while (menu_get_choice(menu, &choice) == 1) {
		id = (int)(uintptr_t)choice;
		if (id == LOKI_FW_BACK)
			break;
		loki_fw_action(id);
	}

cleanup:
	menu_destroy(menu);
	puts(ANSI_CURSOR_SHOW);
	puts(ANSI_CLEAR_CONSOLE);
	printf(ANSI_CURSOR_POSITION, 1, 1);

	return CMD_RET_SUCCESS;
}

U_BOOT_CMD(loki_fw, 3, 1, do_loki_fw,
	"Loki Firmware submenu / manual bringup",
	"loki_fw        - open the Loki Firmware submenu\n"
	"loki_fw load [a|b]\n"
	"               - load and start stock firmware from U-Boot (EL2)\n"
	"    1. sec  - toggle sec tracing for this session only\n"
	"    2. hyp  - toggle hyp (not implemented, RAM flag only)\n"
	"    3. init - toggle init (not implemented, RAM flag only)\n"
	"    4. Select all / Clear all - bulk toggle\n"
	"    5. Back - return to the main bootmenu\n"
	"    Toggles never write the persistent config in para."
);
