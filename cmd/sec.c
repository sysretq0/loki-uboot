// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * cmd/sec.c — Loki sec (EL3) command.
 *
 * Subcommands:
 *   sec status        - show hook presence, tracing state, persistent config
 *   sec on            - enable tracing now and persist enabled=1
 *   sec off           - disable tracing now and persist enabled=0
 *   sec toggle        - flip the persistent config, apply immediately
 *   sec filter <mask> - set SMC filter mask (live + persistent)
 *   sec sip <fid> [a1 a2 a3 a4]
 *                       - DEBUG: issue arbitrary SiP SMC, print r0..r3
 *   sec ring [n] [all|secure|normal]
 *                       - dump the early ring (all records, firmware
 *                         loading SMCs) then the last n records from
 *                         the continuous ring (default 16). The filter
 *                         selects which world to show: all (default),
 *                         secure only (NS flag clear), normal only
 *                         (NS flag set).
 *
 * The hook is installed by bl2_ext at BL31 load time. This command
 * only talks to it via SMCs. If the hook is not present, all
 * subcommands except status report an error.
 *
 * Compile time gating: the hook, the U-Boot sec client, and this
 * command only exist when sec was built in (CONFIG_LOKI_SEC=y).
 * Tracing now starts unconditionally in EL3 at the first MTK SiP
 * SMC after BL31 is up. sec on/off/toggle still update the
 * persistent `para` config and the live TRACE_CTRL state for the
 * current boot; the config does not install the hook.
 */
#include <command.h>
#include <errno.h>
#include <stdio.h>
#include <vsprintf.h>
#include <linux/string.h>
#include "../board/mediatek/mt6789/sec.h"
#include "../board/mediatek/mt6789/sec_names.h"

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
	u64 seq = 0, eseq = 0, cseq = 0;
	int ret;

	printf("loki sec:\n");
	printf("  hook present: %s\n", loki_sec_is_present() ? "yes" : "no");
	if (loki_sec_is_present()) {
		ret = loki_sec_status_full(&status, &seq, &eseq, &cseq);
		if (ret == 0) {
			printf("  tracing: %s\n", (status & 1U) ? "on" : "off");
			printf("  ring mapped: %s\n", (status & 2U) ? "yes" : "no");
			printf("  early frozen: %s\n", (status & 4U) ? "yes" : "no");
			printf("  stage2 loaded: %s\n", (status & 0x10U) ? "yes" : "no");
			printf("  attached without reset: %s\n",
			       (status & 0x20U) ? "yes" : "no");
			printf("  write_seq: %llu early_seq: %llu cont_seq: %llu\n",
			       (unsigned long long)seq,
			       (unsigned long long)eseq,
			       (unsigned long long)cseq);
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

static int sec_set_filter(u32 mask)
{
	struct loki_sec_cfg cfg;
	int ret = loki_sec_cfg_read(&cfg);

	if (ret == -ENOENT) {
		memset(&cfg, 0, sizeof(cfg));
		cfg.enabled = 1U;
	} else if (ret != 0) {
		printf("sec: read para config failed: %d\n", ret);
		return CMD_RET_FAILURE;
	}
	cfg.enabled = 1U;
	cfg.filter_mask = mask;
	ret = loki_sec_cfg_write(&cfg);
	if (ret) {
		printf("sec: write para config failed: %d\n", ret);
		return CMD_RET_FAILURE;
	}
	if (!loki_sec_is_present()) {
		printf("sec: filter set to 0x%x, hook not present\n", mask);
		return CMD_RET_SUCCESS;
	}
	ret = loki_sec_enable(mask);
	if (ret) {
		printf("sec: apply filter 0x%x failed: %d\n", mask, ret);
		return CMD_RET_FAILURE;
	}
	printf("sec: filter set to 0x%x (live + persistent)\n", mask);
	return CMD_RET_SUCCESS;
}

/* Read one record from the ring at byte offset off. */
static int sec_read_rec(u64 off, u64 *rec)
{
	return loki_sec_ring_read(off, rec, LOKI_SEC_RING_REC_SIZE);
}

static void sec_print_rec(u64 seq, const u64 *rec)
{
	u32 fid = (u32)rec[1];
	u32 cpu = (u32)((rec[1] >> 32) & 0xFFFFU);
	u32 flags = (u32)((rec[1] >> 48) & 0xFFFFU);
	const char *ns = (flags & (1U << 2)) ? "N" : "S";
	const char *early = (flags & (1U << 3)) ? "E" : " ";
	char name[48];

	loki_smc_name(fid, name, sizeof(name));
	if (flags & (1U << 4)) {
		printf("%5llu %12llu %08x %s%s cpu%u a1=%016llx synth repeats=%llu total=%llu %s\n",
		       (unsigned long long)seq,
		       (unsigned long long)rec[0],
		       fid, ns, early, cpu,
		       (unsigned long long)rec[2],
		       (unsigned long long)rec[3],
		       (unsigned long long)rec[4],
		       name);
		return;
	}
	printf("%5llu %12llu %08x %s%s cpu%u a1=%016llx r0=%016llx %s\n",
	       (unsigned long long)seq,
	       (unsigned long long)rec[0],
	       fid, ns, early, cpu,
	       (unsigned long long)rec[2],
	       (unsigned long long)rec[6],
	       name);
}

/* Ring dump filters. */
#define SEC_RING_ALL		0
#define SEC_RING_SECURE		1	/* NS flag clear */
#define SEC_RING_NORMAL		2	/* NS flag set */

/* Return 1 if the record's NS flag matches the filter. */
static int sec_rec_matches(const u64 *rec, int filter)
{
	u32 flags;

	if (filter == SEC_RING_ALL)
		return 1;
	flags = (u32)((rec[1] >> 48) & 0xFFFFU);
	if (filter == SEC_RING_NORMAL)
		return (flags & (1U << 2)) != 0;
	return (flags & (1U << 2)) == 0;	/* secure */
}

/* Dump one ring. base_off is the ring header offset, capacity the
 * record capacity. If n < 0, dump all matching records in order;
 * else dump the last n matching records in order. The early ring
 * is dumped with n < 0 (it is frozen and small); the continuous
 * ring with n >= 0 (it is large and circular). Returns 0 on
 * success, CMD_RET_FAILURE on error. */
static int sec_dump_ring(u64 base_off, u64 capacity, const char *name,
			 int n, int filter)
{
	u64 hdr[12];
	u64 rec[12];
	u64 write_seq, start, seq;
	int ret;

	ret = sec_read_rec(base_off, hdr);
	if (ret) {
		printf("sec: read %s header failed: %d\n", name, ret);
		return CMD_RET_FAILURE;
	}
	if ((u32)hdr[0] != 0x4C434D53U) {
		printf("sec: %s ring not initialised (magic 0x%08x)\n",
		       name, (u32)hdr[0]);
		return CMD_RET_FAILURE;
	}
	write_seq = hdr[2];	/* write_seq (hdr[1] = capacity|rec_size) */
	if (write_seq == 0) {
		printf("sec: %s ring empty\n", name);
		return CMD_RET_SUCCESS;
	}
	if (write_seq > capacity)
		start = write_seq - capacity;
	else
		start = 0;

	if (n < 0) {
		/* Dump all matching records, in order. */
		printf("sec: %s ring (%llu records):\n",
		       name, (unsigned long long)write_seq);
		printf("seq      cntpct       fid      NS  cpu  a1                 r0                 name\n");
		for (seq = start; seq < write_seq; seq++) {
			u64 slot = seq % capacity;
			u64 off = base_off + 64U + slot * LOKI_SEC_RING_REC_SIZE;
			ret = sec_read_rec(off, rec);
			if (ret) {
				printf("sec: read %s record %llu failed: %d\n",
				       name, (unsigned long long)seq, ret);
				return CMD_RET_FAILURE;
			}
			if (sec_rec_matches(rec, filter))
				sec_print_rec(seq, rec);
		}
		return CMD_RET_SUCCESS;
	}

	/* Dump the last n matching records, in order. Collect their
	 * seqs newest-first, then print oldest-first. */
	{
		u64 seqs[256];
		int count = 0;
		int i;

		for (seq = write_seq; seq > start && count < n; seq--) {
			u64 slot = (seq - 1) % capacity;
			u64 off = base_off + 64U + slot * LOKI_SEC_RING_REC_SIZE;
			ret = sec_read_rec(off, rec);
			if (ret) {
				printf("sec: read %s record %llu failed: %d\n",
				       name, (unsigned long long)(seq - 1), ret);
				return CMD_RET_FAILURE;
			}
			if (sec_rec_matches(rec, filter))
				seqs[count++] = seq - 1;
		}
		if (count == 0) {
			printf("sec: %s ring: no matching records\n", name);
			return CMD_RET_SUCCESS;
		}
		printf("sec: %s ring (last %d of %llu records):\n",
		       name, count, (unsigned long long)write_seq);
		printf("seq      cntpct       fid      NS  cpu  a1                 r0                 name\n");
		for (i = count - 1; i >= 0; i--) {
			u64 slot = seqs[i] % capacity;
			u64 off = base_off + 64U + slot * LOKI_SEC_RING_REC_SIZE;
			ret = sec_read_rec(off, rec);
			if (ret) {
				printf("sec: read %s record %llu failed: %d\n",
				       name, (unsigned long long)seqs[i], ret);
				return CMD_RET_FAILURE;
			}
			sec_print_rec(seqs[i], rec);
		}
	}
	return CMD_RET_SUCCESS;
}

static int do_sec_ring(int n, int filter)
{
	int ret;

	if (!loki_sec_is_present()) {
		printf("sec: hook not present\n");
		return CMD_RET_FAILURE;
	}
	/* Early ring first: all records, it holds the firmware
	 * loading SMCs. Then the continuous ring: last n. */
	ret = sec_dump_ring(0, LOKI_SEC_EARLY_CAPACITY, "early", -1, filter);
	if (ret)
		return ret;
	return sec_dump_ring(LOKI_SEC_CONT_OFF, LOKI_SEC_CONT_CAPACITY,
			     "continuous", n, filter);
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

	if (!strcmp(argv[1], "filter")) {
		char *end;
		u32 mask;

		if (argc < 3)
			return CMD_RET_USAGE;
		mask = (u32)simple_strtoul(argv[2], &end, 0);
		if (end == argv[2])
			return CMD_RET_USAGE;
		return sec_set_filter(mask);
	}

	if (!strcmp(argv[1], "sip")) {
		u64 args[4] = { 0, 0, 0, 0 };
		u64 out[4];
		char *end;
		u32 fid;
		int i;

		if (argc < 3 || argc > 7)
			return CMD_RET_USAGE;
		fid = (u32)simple_strtoul(argv[2], &end, 0);
		if (end == argv[2])
			return CMD_RET_USAGE;
		for (i = 0; i + 3 < argc; i++) {
			args[i] = simple_strtoull(argv[i + 3], &end, 0);
			if (end == argv[i + 3])
				return CMD_RET_USAGE;
		}
		printf("sec: DEBUG sip fid=0x%08x a1=%016llx a2=%016llx a3=%016llx a4=%016llx\n",
		       fid, (unsigned long long)args[0],
		       (unsigned long long)args[1],
		       (unsigned long long)args[2],
		       (unsigned long long)args[3]);
		loki_sec_sip_raw(fid, args[0], args[1], args[2], args[3], out);
		printf("sec: r0=%016llx r1=%016llx r2=%016llx r3=%016llx\n",
		       (unsigned long long)out[0],
		       (unsigned long long)out[1],
		       (unsigned long long)out[2],
		       (unsigned long long)out[3]);
		return CMD_RET_SUCCESS;
	}

	if (!strcmp(argv[1], "ring")) {
		int n = 16;
		int filter = SEC_RING_ALL;
		int i;

		for (i = 2; i < argc; i++) {
			if (!strcmp(argv[i], "secure"))
				filter = SEC_RING_SECURE;
			else if (!strcmp(argv[i], "normal"))
				filter = SEC_RING_NORMAL;
			else if (!strcmp(argv[i], "all"))
				filter = SEC_RING_ALL;
			else {
				char *end;
				n = simple_strtol(argv[i], &end, 0);
				if (end == argv[i])
					return CMD_RET_USAGE;
			}
		}
		if (n <= 0)
			n = 16;
		if (n > 256)
			n = 256;
		return do_sec_ring(n, filter);
	}

	return CMD_RET_USAGE;
}

U_BOOT_CMD(sec, 7, 1, do_sec,
	"Loki sec (EL3) SMC tracer control",
	"status - show hook, tracing state, persistent config\n"
	"sec on - enable tracing now and persist enabled=1\n"
	"sec off - disable tracing now and persist enabled=0\n"
	"sec toggle - flip the persistent config, apply immediately\n"
	"sec filter <mask> - set SMC filter mask (live + persistent);\n"
	"    bit3=PSCI skip, bit6=secure-world only, bit7=raw/no-coalesce\n"
	"sec sip <fid> [a1 a2 a3 a4] - DEBUG arbitrary SiP SMC, print r0..r3\n"
	"sec ring [n] [all|secure|normal] - dump early ring (all) then\n"
	"    last n continuous-ring records (default 16), filtered by\n"
	"    world: all (default), secure only, normal only"
);
