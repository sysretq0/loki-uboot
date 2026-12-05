/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef __LOKI_UART_H
#define __LOKI_UART_H

/* Write a string to UART0. Bounded, never hangs. Drops on timeout. */
void loki_uart_puts(const char *s);

#endif
