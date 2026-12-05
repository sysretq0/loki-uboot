/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef __LOKI_KEYPAD_H
#define __LOKI_KEYPAD_H

#include <stdbool.h>
#include <stdint.h>

/* True if every key in the combination bitmask is held. */
bool loki_key_held(uint32_t key_combination);

#endif
