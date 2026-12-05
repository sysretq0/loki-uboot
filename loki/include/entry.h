/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef __LOKI_ENTRY_H
#define __LOKI_ENTRY_H

/*
 * Called from the stock LK hook. The hook loads Loki, which is
 * U-Boot itself, then calls loki_entry() to decide.
 *
 * Return values:
 *   LOKI_RETURN_TO_LK (0): return to stock LK in the same
 *     instance. Stock LK continues, Android boots. No delay.
 *   LOKI_ENTER_UBOOT (1): enter U-Boot. Do not return to LK.
 *     U-Boot starts, and its own boot menu is the menu.
 *     See include/configs/mt6789.h: BOOTCOMMAND="run menucmd",
 *     bootmenu -1, with Boot Android, Boot Mainline,
 *     Boot UEFI, Loki Firmware, USB Fastboot, USB Serial
 *     Console, Reboot, Power Off.
 *
 * There is no separate Loki menu. The menu is U-Boot itself.
 * Do not add a Loki TUI. If U-Boot is entered, its bootmenu
 * is what the user sees, on UART and on screen.
 */
#define LOKI_RETURN_TO_LK	0
#define LOKI_ENTER_UBOOT	1

int loki_entry(void);

#endif
