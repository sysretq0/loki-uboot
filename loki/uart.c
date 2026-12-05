/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * loki/uart.c — Minimal UART0 output for the Loki entry hook.
 *
 * Writes directly to UART0 registers. No LK printf, no LK call.
 * At HOOK_TARGET_INIT_CALL, LK has already init UART0, so the
 * registers are usable. If the UART is gated, the bounded poll
 * times out and the write is dropped. It never hangs boot.
 *
 * Only used to log the intercept decision, so the hook can be
 * tested without a menu: Vol Down held, or not, is visible on
 * UART. After the menu exists, the menu does its own output.
 */
#include <stdint.h>

#include "uart.h"
#include "board.h"

#define UART_THR_OFS	0x00
#define UART_LSR_OFS	0x14
#define UART_LSR_THRE	0x20

static volatile uint8_t *uart_reg(unsigned int ofs)
{
	/* LK VA, not phys. See board.h: phys + LOKI_LK_VIRT_OFFSET.
	 * Without it, this faults with FAR 0x11002014, EC 0x25. */
	return (volatile uint8_t *)((uintptr_t)LOKI_BOARD_UART0_BASE +
				     (uintptr_t)LOKI_LK_VIRT_OFFSET + ofs);
}

void loki_uart_puts(const char *s)
{
	unsigned int i;

	if (!s)
		return;

	while (*s) {
		unsigned int tries = 0;

		/* Wait for THR empty, bounded. Drop the char on timeout. */
		while ((*uart_reg(UART_LSR_OFS) & UART_LSR_THRE) == 0) {
			if (++tries > 10000)
				return;
		}

		*uart_reg(UART_THR_OFS) = (uint8_t)*s;
		s++;

		/* UART output is slow. Keep the loop bounded. */
		for (i = 0; i < 100; i++)
			__asm__ volatile("nop");
	}
}
