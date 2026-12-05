/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef __LOKI_ENTRY_H
#define __LOKI_ENTRY_H

/* Called from the stock LK hook. Return 0: stock LK continues. */
int loki_entry(void);

/* Menu, wired later. Returns 0 on Boot System, so stock LK continues. */
int loki_menu_run(void);

#endif
