/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef __LOKI_CONFIG_H
#define __LOKI_CONFIG_H

#include <stdbool.h>
#include <stdint.h>

enum loki_mode {
	LOKI_MODE_STEALTH = 0,
	LOKI_MODE_MENU = 1,
};

/* Key combination: one or more hardware keys held at boot. */
enum loki_key {
	LOKI_KEY_VOL_UP = 0,
	LOKI_KEY_VOL_DOWN = 1,
	LOKI_KEY_POWER = 2,
};

struct loki_config {
	enum loki_mode mode;
	/* Bitmask of enum loki_key, e.g. (1U << LOKI_KEY_VOL_DOWN). */
	uint32_t key_combination;
	/* Layers: off by default here. Sec is gated separately;
	 * hyp and init are not implemented. */
	bool sec_on;
	bool hyp_on;
	bool init_on;
};

/*
 * Load entry config: compile-time defaults — stealth, board key
 * combination, all layers off in this struct. There is no generic
 * boot_para parser; sec is enabled separately from `para`.
 * Never fail. Never stop boot.
 */
struct loki_config loki_config_load(void);

#endif
