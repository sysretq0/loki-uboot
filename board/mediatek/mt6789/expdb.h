/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * board/mediatek/mt6789/expdb.h — Append U-Boot diagnostics to MTK
 * expdb PL_LOG_STORE tail so boot/firmware errors survive resets.
 */
#ifndef __MT6789_EXPDB_H
#define __MT6789_EXPDB_H

#include <linux/types.h>

/* Append a message to expdb's PL_LOG_STORE ring (last 2 MiB of expdb).
 * Best-effort: returns 0 on success or negative errno. */
int loki_expdb_write(const char *msg, size_t len);

/* Formatted convenience wrapper around loki_expdb_write(). */
int loki_expdb_printf(const char *fmt, ...)
	__attribute__((format(printf, 1, 2)));

#endif /* __MT6789_EXPDB_H */
