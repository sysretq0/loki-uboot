// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * cmd/sec.c — Loki sec (EL3) command.
 *
 * Subcommands:
 *   sec status        - show hook presence, tracing state, persistent config
 *   sec on            - enable tracing now and persist enabled=1
 *   sec off           - disable tracing now and persist enabled=0
 *   sec toggle        - flip the persistent config, apply immediately
 *   sec ring [n]      - dump the last n records from the continuous ring
 *                       (default 16), then the early ring summary
 *
 * The hook is installed by bl2_ext at BL31 load time. This command
 * only talks to it via SMCs. If the hook is not present, all
 * subcommands except status report an error.
 */
#include <command.h>
#include <errno.h>
#include <stdio.h>
#include <vsprintf.h>
#include <linux/string.h>
#include "../board/mediatek/mt6789/sec.h"

#define LOKI_SEC_FILTER_DEFAULT	((1U << 0) | (1U << 3))

static int sec_set_enabled(int enable)
{
	struct loki_sec_cfg cfg;
	int ret;

	ret = loki_sec_cfg_read(&cfg);
	if (ret == -ENOENT) {
		memset(&cfg, 0, sizeof(cfg));
		cfg.filter_mask = LOKI_SEC_FILTER_DEFAULT;
	} else if (ret != 0) {
		printf("sec: read para config failed: %d\n", ret);
		return CMD_RET_FAILURE;
	}
	cfg.enabled = enable ? 1U : 0U;
	ret = loki_sec_cfg_write(&cfg);
	if (ret) {
		printf("sec: write para config failed: %d\n", ret);
		return CMD_RET_FAILURE;
	}
	if (!loki_sec_is_present()) {
		printf("sec: config written (enabled=%d), hook not present\n",
		       enable);
		return CMD_RET_SUCCESS;
	}
	ret = enable ? loki_sec_enable(cfg.filter_mask) : loki_sec_disable();
	if (ret) {
		printf("sec: %s tracing failed: %d\n", enable ? "enable" : "disable", ret);
		return CMD_RET_FAILURE;
	}
	printf("sec: tracing %s (persistent, next boot %s)\n",
	       enable ? "enabled" : "disabled",
	       enable ? "enabled" : "disabled");
	return CMD_RET_SUCCESS;
}

static int do_sec_status(void)
{
	struct loki_sec_cfg cfg;
	u32 status = 0;
	u64 seq = 0;
	int ret;

	printf("loki sec:\n");
	printf("  hook present: %s\n", loki_sec_is_present() ? "yes" : "no");
	if (loki_sec_is_present()) {
		ret = loki_sec_status(&status, &seq);
		if (ret == 0) {
			printf("  tracing: %s\n", (status & 1U) ? "on" : "off");
			printf("  ring mapped: %s\n", (status & 2U) ? "yes" : "no");
			printf("  early frozen: %s\n", (status & 4U) ? "yes" : "no");
			printf("  write_seq: %llu\n", (unsigned long long)seq);
		} else {
			printf("  status failed: %d\n", ret);
		}
	}
	ret = loki_sec_cfg_read(&cfg);
	if (ret == -ENOENT)
		printf("  persistent config: none (sec off)\n");
	else if (ret == 0)
		printf("  persistent config: enabled=%u filter=0x%x\n",
		       cfg.enabled, cfg.filter_mask);
	else
		printf("  persistent config: read failed: %d\n", ret);
	return CMD_RET_SUCCESS;
}

/* Read one 64-byte record from the ring at byte offset off. */
static int sec_read_rec(u64 off, u64 *rec)
{
	return loki_sec_ring_read(off, rec, 64);
}

static void sec_print_rec(u64 seq, const u64 *rec)
{
	u32 fid = (u32)rec[1];
	u32 cpu = (u32)((rec[1] >> 32) & 0xFFFFU);
	u32 flags = (u32)((rec[1] >> 48) & 0xFFFFU);
	const char *ns = (flags & (1U << 2)) ? "N" : "S";
	const char *early = (flags & (1U << 3)) ? "E" : " ";

	printf("%5llu %12llu %08x %s%s cpu%u a1=%016llx r0=%016llx\n",
	       (unsigned long long)seq,
	       (unsigned long long)rec[0],
	       fid, ns, early, cpu,
	       (unsigned long long)rec[2],
	       (unsigned long long)rec[6]);
}

static int do_sec_ring(int n)
{
	u64 hdr[8];
	u64 rec[8];
	u64 cseq;
	int i, ret;

	if (!loki_sec_is_present()) {
		printf("sec: hook not present\n");
		return CMD_RET_FAILURE;
	}
	/* Continuous ring header is at ring base + 64 KiB. */
	ret = sec_read_rec(LOKI_SEC_CONT_OFF, hdr);
	if (ret) {
		printf("sec: read continuous header failed: %d\n", ret);
		return CMD_RET_FAILURE;
	}
	if ((u32)hdr[0] != 0x4C434D53U) {
		printf("sec: continuous ring not initialised (magic 0x%08x)\n",
		       (u32)hdr[0]);
		return CMD_RET_FAILURE;
	}
	cseq = hdr[4];	/* write_seq */
	if (cseq == 0) {
		printf("sec: continuous ring empty\n");
		return CMD_RET_SUCCESS;
	}
	if (n > (int)cseq)
		n = (int)cseq;
	printf("seq      cntpct       fid      NS  cpu  a1                 r0\n");
	for (i = n - 1; i >= 0; i--) {
		u64 seq = cseq - 1 - (u64)i;
		u64 slot = seq % (u64)LOKI_SEC_CONT_CAPACITY;
		u64 off = LOKI_SEC_CONT_OFF + 64U + slot * 64U;
		ret = sec_read_rec(off, rec);
		if (ret) {
			printf("sec: read record %llu failed: %d\n",
			       (unsigned long long)seq, ret);
			return CMD_RET_FAILURE;
		}
		sec_print_rec(seq, rec);
	}
	return CMD_RET_SUCCESS;
}

static int do_sec(struct cmd_tbl *cmdtp, int flag, int argc,
		  char *const argv[])
{
	if (argc < 2)
		return CMD_RET_USAGE;

	if (!strcmp(argv[1], "status"))
		return do_sec_status();

	if (!strcmp(argv[1], "on"))
		return sec_set_enabled(1);

	if (!strcmp(argv[1], "off"))
		return sec_set_enabled(0);

	if (!strcmp(argv[1], "toggle")) {
		struct loki_sec_cfg cfg;
		int ret = loki_sec_cfg_read(&cfg);
		int enable = (ret != 0) || !cfg.enabled;
		return sec_set_enabled(enable);
	}

	if (!strcmp(argv[1], "ring")) {
		int n = 16;
		if (argc >= 3)
			n = simple_strtol(argv[2], NULL, 0);
		if (n <= 0)
			n = 16;
		if (n > 256)
			n = 256;
		return do_sec_ring(n);
	}

	return CMD_RET_USAGE;
}

U_BOOT_CMD(sec, 3, 1, do_sec,
	"Loki sec (EL3) SMC tracer control",
	"status - show hook, tracing state, persistent config\n"
	"sec on - enable tracing now and persist enabled=1\n"
	"sec off - disable tracing now and persist enabled=0\n"
	"sec toggle - flip the persistent config, apply immediately\n"
	"sec ring [n] - dump the last n continuous-ring records (default 16)"
);
