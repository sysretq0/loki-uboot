/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * board/mediatek/mt6789/firmware.c — Loki stock-firmware loading.
 *
 * Stock LK loads firmware in io_task_start, before boot_linux:
 * SCP, SPM, DPM, modem. Failure of any of them aborts boot. See
 * docs/firmware-loading.md for the LK trace and the hardware-proven
 * SMC trace (2026-12-06). U-Boot reproduces those loads here, on
 * the Android boot path, before bootm starts the kernel.
 *
 * The shared loader helper mirrors stock LK's
 * 0x50F5BAAC(partition_name, image_name, dest, max_size). It
 * resolves the partition by name (same pattern as sec.c's
 * sec_para_partition: scsi 2, HW part 0), reads the first 512
 * bytes, checks the container magic, then extracts the named
 * sub-image.
 *
 * Container formats:
 * - mkimg (magic 0x58881688): a MediaTek mkimg container holding
 *   named sub-images. Layout is decoded in this repo, see
 *   scripts/loki-tools/mkimg.py and loki/stub/storage.c. The walk
 *   below is ported from the stub's loki_find_mkimg_subpart, which
 *   is proven on hardware (it loads the `loki` subpartition).
 * - DT table (magic bytes d7 b7 ab 1e): entries have id/rev, no
 *   names, so a named lookup is not possible in that format. The
 *   DT-table branch is NOT implemented yet: it fails loudly with
 *   -ENOTSUPP. TODO: decode what LK does for a DT-table container
 *   and implement it, if a firmware partition turns out to use it.
 *   The spmfw partition is expected to be mkimg (it has a named
 *   sub-image, `spmfw`); that is unproven until the first hardware
 *   run, and the failure message will say which magic was seen.
 * - Anything else: fail loudly with -EINVAL and the magic value.
 *
 * Only U-Boot loads firmware. Never the stub, never bl2_ext.
 */

#include <blk.h>
#include <cpu_func.h>
#include <env.h>
#include <errno.h>
#include <fdt_support.h>
#include <linux/kernel.h>
#include <linux/libfdt.h>
#include <linux/string.h>
#include <log.h>
#include <malloc.h>
#include <part.h>
#include <asm/armv8/mmu.h>
#include <asm/io.h>
#include <asm/ptrace.h>
#include <asm/system.h>

#include <stdarg.h>
#include <vsprintf.h>
#include "expdb.h"
#include "firmware.h"
#if IS_ENABLED(CONFIG_LOKI_SEC)
#include "sec.h"
#endif

static char fw_diag_buf[2048];
static size_t fw_diag_len;

static void fw_diag_append(const char *fmt, ...)
	__attribute__((format(printf, 1, 2)));

static void fw_diag_append(const char *fmt, ...)
{
	va_list ap;
	int n;

	if (fw_diag_len + 2 >= sizeof(fw_diag_buf))
		return;
	va_start(ap, fmt);
	n = vsnprintf(fw_diag_buf + fw_diag_len,
		      sizeof(fw_diag_buf) - fw_diag_len, fmt, ap);
	va_end(ap);
	if (n > 0) {
		size_t avail = sizeof(fw_diag_buf) - 1 - fw_diag_len;
		fw_diag_len += ((size_t)n > avail) ? avail : (size_t)n;
	}
}

#define fw_log_err(fmt, ...) do { \
	log_err(fmt, ##__VA_ARGS__); \
	fw_diag_append(fmt, ##__VA_ARGS__); \
} while (0)

#define fw_log_info(fmt, ...) do { \
	log_info(fmt, ##__VA_ARGS__); \
	fw_diag_append(fmt, ##__VA_ARGS__); \
} while (0)

#define MKIMG_MAGIC		0x58881688U
#define MKIMG_EXT_MAGIC		0x58891689U
#define MKIMG_HDR_SZ		512
#define MKIMG_MAX_ENTRIES	32

/* DT table magic, as stored on disk (big-endian bytes). */
static const u8 dt_table_magic[4] = { 0xd7, 0xb7, 0xab, 0x1e };

/*
 * mkimg container header, first 80 bytes. The header is 512 bytes,
 * but only these fields matter for the walk. Offsets are from
 * scripts/loki-tools/mkimg.py build_mkimg_header, and match
 * loki/stub/storage.c struct mkimg_hdr.
 */
struct mkimg_hdr {
	u32 magic;		/* 0: 0x58881688 */
	u32 dsize;		/* 4: payload bytes after the 512-byte header */
	char name[32];		/* 8: ASCII, null-terminated */
	u32 maddr;		/* 40 */
	u32 mode;		/* 44 */
	u32 hdr_ext_magic;	/* 48: 0x58891689 */
	u32 hdr_size;		/* 52: 512 */
	u32 hdr_ver;		/* 56 */
	u32 img_type;		/* 60 */
	u32 img_list_end;	/* 64: 1 on the final subpartition */
	u32 align_sz;		/* 68 */
	u32 dsize_ext;		/* 72 */
	u32 maddr_ext;		/* 76 */
};

_Static_assert(sizeof(struct mkimg_hdr) == 80,
	       "mkimg_hdr must be 80 bytes");

/* Find a partition by name on scsi 2. Same pattern as sec.c. */
static int fw_partition(const char *part_name, struct blk_desc **desc_out,
			struct disk_partition *info)
{
	struct blk_desc *desc;

	desc = blk_get_dev("scsi", 2);
	if (!desc)
		return -ENODEV;
	if (blk_dselect_hwpart(desc, 0))
		return -ENODEV;
	if (part_get_info_by_name(desc, part_name, info) < 0)
		return -ENODEV;
	*desc_out = desc;
	return 0;
}

/*
 * Read `len` bytes at byte offset `byte_off` in the partition into
 * `buf`. U-Boot block reads are whole blocks, so read the containing
 * block(s) and copy the requested range out. Same shape as the BCB
 * read fix in boot/android_ab.c: the block may be 4096 bytes while
 * the range starts mid-block.
 */
static int fw_blk_read(struct blk_desc *desc, struct disk_partition *info,
		       u64 byte_off, u32 len, void *buf)
{
	u32 blksz = desc->blksz;
	u64 part_bytes = (u64)info->size * blksz;
	u8 *dst = buf;
	u8 *blkbuf;
	u32 done = 0;

	if (byte_off + len > part_bytes)
		return -EINVAL;
	blkbuf = malloc(blksz);
	if (!blkbuf)
		return -ENOMEM;
	while (done < len) {
		u64 off = byte_off + done;
		lbaint_t blk = info->start + (lbaint_t)(off / blksz);
		u32 blk_off = (u32)(off % blksz);
		u32 chunk = blksz - blk_off;

		if (chunk > len - done)
			chunk = len - done;
		if (blk_dread(desc, blk, 1, blkbuf) != 1) {
			free(blkbuf);
			return -EIO;
		}
		memcpy(dst + done, blkbuf + blk_off, chunk);
		done += chunk;
	}
	free(blkbuf);
	return 0;
}

static int name_matches(const char *hdr_name, const char *want)
{
	size_t i = 0;

	while (i < 32 && hdr_name[i] != '\0') {
		if (hdr_name[i] != want[i])
			return 0;
		i++;
	}
	return want[i] == '\0';
}

/*
 * Walk an mkimg container in the partition, find the subpartition
 * named `image_name`, copy its payload to `dest`. Ported from
 * loki/stub/storage.c loki_find_mkimg_subpart (which loads the
 * `loki` subpartition from lk_a/lk_b). The offset is computed from
 * the headers, never assumed. Returns the payload size, or a
 * negative errno.
 */
static int fw_load_mkimg(struct blk_desc *desc, struct disk_partition *info,
			 const char *image_name, void *dest, u32 max_size)
{
	struct mkimg_hdr hdr;
	u64 part_bytes = (u64)info->size * desc->blksz;
	u64 off = 0;
	u32 idx;
	int ret;

	for (idx = 0; idx < MKIMG_MAX_ENTRIES; idx++) {
		if (fw_blk_read(desc, info, off, sizeof(hdr), &hdr) != 0)
			return -EIO;
		if (hdr.magic != MKIMG_MAGIC) {
			log_err("LOKI FW: bad mkimg magic 0x%08x at 0x%llx\n",
				hdr.magic, off);
			return -EINVAL;
		}
		if (name_matches(hdr.name, image_name)) {
			if (hdr.dsize > max_size) {
				log_err("LOKI FW: image '%s' is %u bytes, over max %u\n",
					image_name, hdr.dsize, max_size);
				return -E2BIG;
			}
			if (off + MKIMG_HDR_SZ + hdr.dsize > part_bytes) {
				log_err("LOKI FW: image '%s' truncated in partition\n",
					image_name);
				return -EINVAL;
			}
			ret = fw_blk_read(desc, info, off + MKIMG_HDR_SZ,
					  hdr.dsize, dest);
			if (ret)
				return ret;
			return (int)hdr.dsize;
		}
		if (hdr.hdr_ext_magic == MKIMG_EXT_MAGIC && hdr.img_list_end)
			break;
		off = ALIGN(off + MKIMG_HDR_SZ + hdr.dsize,
			    hdr.hdr_ext_magic == MKIMG_EXT_MAGIC &&
			    hdr.align_sz >= 16 ? hdr.align_sz : 16);
	}
	log_err("LOKI FW: image '%s' not found in mkimg container\n",
		image_name);
	return -ENOENT;
}

int loki_fw_load(const char *part_name, const char *image_name,
		 void *dest, u32 max_size)
{
	struct blk_desc *desc;
	struct disk_partition info;
	u8 hdr512[512];
	u32 magic;
	int ret;

	ret = fw_partition(part_name, &desc, &info);
	if (ret) {
		log_err("LOKI FW: partition '%s' not found: %d\n",
			part_name, ret);
		return ret;
	}
	ret = fw_blk_read(desc, &info, 0, sizeof(hdr512), hdr512);
	if (ret) {
		log_err("LOKI FW: cannot read '%s' header: %d\n",
			part_name, ret);
		return ret;
	}
	magic = *(u32 *)hdr512;
	if (magic == MKIMG_MAGIC)
		return fw_load_mkimg(desc, &info, image_name, dest, max_size);
	if (memcmp(hdr512, dt_table_magic, sizeof(dt_table_magic)) == 0) {
		/*
		 * TODO: DT-table containers have entries with id/rev,
		 * no names, so a named lookup is not possible in that
		 * format. Decode what LK does for a DT-table container
		 * and implement it, if a firmware partition turns out
		 * to use it. Fail loudly until then.
		 */
		log_err("LOKI FW: partition '%s' is a DT table, not supported yet\n",
			part_name);
		return -ENOTSUPP;
	}
	log_err("LOKI FW: partition '%s' has unknown container magic 0x%08x\n",
		part_name, magic);
	return -EINVAL;
}

/*
 * fw_smc - issue one SMC to ATF, reusing U-Boot's smc_call (the
 * same mechanism sec.c uses). FID in x0, args in x1-x4, returns in
 * x0-x1. Returns the x0 return value as a signed int. out0/out1 get
 * the raw x0/x1 returns. Do not write a new SMC caller; smc_call
 * is U-Boot's.
 */
static int fw_smc(u32 fid, u64 a0, u64 a1, u64 a2, u64 a3,
		  u64 *out0, u64 *out1)
{
	struct pt_regs regs;

	memset(&regs, 0, sizeof(regs));
	regs.regs[0] = (u64)fid;
	regs.regs[1] = a0;
	regs.regs[2] = a1;
	regs.regs[3] = a2;
	regs.regs[4] = a3;
	smc_call(&regs);
	if (out0)
		*out0 = regs.regs[0];
	if (out1)
		*out1 = regs.regs[1];
	return (int)(s32)regs.regs[0];
}

/*
 * fw_smc_check - issue one SMC and fail loudly if ATF returns
 * nonzero. The hardware trace (docs/firmware-loading.md) shows
 * r0 == 0 for the SCP, SPM, and EMIMPU SMCs. The modem sub 2 SMC
 * legitimately returns a nonzero handle, so modem code does not use
 * this helper for that call.
 */
static int fw_smc_check(u32 fid, u64 a0, u64 a1, u64 a2, u64 a3,
			const char *what)
{
	int ret = fw_smc(fid, a0, a1, a2, a3, NULL, NULL);

	if (ret) {
		fw_log_err("LOKI FW: %s SMC 0x%08x returned %d\n",
			   what, fid, ret);
		return -EIO;
	}
	return 0;
}

/* Build a slotted partition name, e.g. "scp" + "a" -> "scp_a".
 * The slot is the letter ("a" or "b"), as in bootmeth_android.c
 * priv->slot. */
static void fw_part_name(char *buf, size_t size, const char *base,
			 const char *slot)
{
	snprintf(buf, size, "%s_%s", base, slot);
}

/* EMIMPU SMC, used by the SCP and modem loads. */
#define EMIMPU_SMC_FID		0x82000415U

/*
 * SCP (tinysys), stock LK loader 0x50F26FC4, wrapper 0x50F5DE58.
 * Hardware-proven by the SMC trace, docs/firmware-loading.md,
 * and the stock LK boot log (pl_lk_0_dqi0.txt).
 *
 * Stock LK order (proven by disassembly + log + tracer, all
 * three agree): reserve SCP-reserved, sub 2 on the pristine
 * region, map it, reset-hold, clock-register reset, zero SRAM,
 * load images to staging, copy to DRAM and SRAM, info words,
 * sub 1, sub 3, register writes, sub 4, sub 5, cache clean,
 * EMIMPU, sub 0, EMIMPU.
 *
 * The split follows that order. The EL2 phase only reads the
 * partitions into heap staging buffers and flushes them. It
 * touches nothing in the SCP DRAM, SRAM, or SCP registers.
 * The EL1h phase issues sub 2 first, on the pristine region,
 * then does the copies and the rest of the sequence. Issuing
 * sub 2 after writing the region returns -1 from ATF; that is
 * what the old code did, and why SCP failed.
 */
#define SCP_DRAM_BASE		0xBF800000UL
#define SCP_DRAM_SIZE		0x600000UL	/* 6 MiB */
#define SCP_DRAM_DRAM_OFF	0x200000UL	/* dram image at base + 2 MiB */
#define SCP_SRAM_BASE		0x10500000UL
#define SCP_SRAM_SIZE		0xC0000UL	/* 768 KiB, LK DTB scp_sramSize */
#define SCP_SRAM_COPY_SIZE	0x2000UL	/* first 8 KiB of RV55_A */
#define SCP_REG_BASE		0x107A5080UL
#define SCP_CFGREG_CORE0	0x10730000UL	/* reset-hold at +4 */
#define SCP_CFGREG_CORE1	0x10740000UL	/* reset-hold at +4 */
#define SCP_CLKREG_BASE		0x10721000UL	/* scp_clkreg */
#define SCP_SHARED_BASE		0x8F000000UL
#define SCP_SHARED_SIZE		0x7A0000UL
#define SCP_SMC_FID		0xC200040FU
#define SCP_MAX_IMAGE		0x200000UL	/* 2 MiB max per image, LK */

/*
 * SCP staging, stashed by the EL2 load phase for the EL1h start
 * phase. The EL2 phase loads both images into heap staging
 * buffers and flushes them to DRAM. The EL1h phase copies
 * staging to the SCP DRAM and SRAM, after sub 2. The staging
 * pointers are heap addresses in U-Boot's identity-mapped DRAM
 * (0x51000000..0x6F000000, see mt6789_mem_map), so they are
 * usable as physical addresses at EL1h with the MMU off. They
 * are not freed; the kernel takes the memory when it boots.
 *
 * Sub 1 takes (dram_base, dram_size). The start phase runs
 * after the EL drop, so it cannot recompute them.
 */
static u8 *scp_rv55_stage;
static u32 scp_rv55_size;
static u8 *scp_dram_stage;
static u32 scp_dram_base;
static u32 scp_dram_size;

int loki_fw_load_scp(const char *slot)
{
	char part[16];
	int rv55_size, dram_size;

	fw_part_name(part, sizeof(part), "scp", slot);

	/*
	 * EL2 phase: read both images into heap staging buffers
	 * and flush them to DRAM. Nothing else. The SCP DRAM
	 * window (0xBF800000) is deliberately unmapped in
	 * U-Boot's mem_map and stays unmapped here; the SCP SRAM
	 * and SCP registers are not touched either. Stock LK
	 * issues sub 2 on the pristine region, before any byte
	 * is written to it, and ATF returns -1 if the region
	 * already holds data. The copies to DRAM and SRAM, the
	 * info words, and the register writes all run in
	 * loki_fw_start_scp, after sub 2.
	 */
	scp_rv55_stage = malloc(SCP_MAX_IMAGE);
	scp_dram_stage = malloc(SCP_MAX_IMAGE);
	if (!scp_rv55_stage || !scp_dram_stage) {
		log_err("LOKI FW: SCP staging alloc failed\n");
		return -ENOMEM;
	}

	rv55_size = loki_fw_load(part, "tinysys-scp-RV55_A",
				 scp_rv55_stage, SCP_MAX_IMAGE);
	if (rv55_size < 0)
		return rv55_size;
	dram_size = loki_fw_load(part, "tinysys-scp-RV55_A_dram",
				 scp_dram_stage, SCP_MAX_IMAGE);
	if (dram_size < 0)
		return dram_size;

	/*
	 * Flush the staging buffers to DRAM. The EL1h phase
	 * runs with the MMU off and reads the staging buffers
	 * by physical address; the data must be in DRAM, not
	 * only in the data cache, by then.
	 */
	flush_dcache_range((ulong)scp_rv55_stage,
			   (ulong)scp_rv55_stage + rv55_size);
	flush_dcache_range((ulong)scp_dram_stage,
			   (ulong)scp_dram_stage + dram_size);

	/* Stash the sizes and the dram base for the EL1h phase. */
	scp_rv55_size = rv55_size;
	scp_dram_size = dram_size;
	scp_dram_base = SCP_DRAM_BASE + SCP_DRAM_DRAM_OFF;

	log_info("LOKI FW: SCP staged (RV55_A %d bytes, dram %d bytes)\n",
		 rv55_size, dram_size);
	return 0;
}

/*
 * scp_clk_reset - reset the SCP clock registers.
 *
 * Stock LK (0x50F27090 onwards) writes a descending mask
 * sequence to each of six scp_clkreg registers, in this order:
 * 0xC0, 0xC4, 0xC8, 0xCC, 0x80, 0x2C. Each register gets the
 * values 0x7fffffff, 0x3fffffff, 0x1fffffff, ..., 0x1, 0x0:
 * each write clears one more bit, ending at 0. The compiler
 * unrolled it in LK; this loop reproduces the exact writes.
 * Purpose unproven; most plausibly an SCP clock reset. The
 * final value in each register is 0.
 */
static void scp_clk_reset(void)
{
	static const u32 offs[] = { 0xC0, 0xC4, 0xC8, 0xCC, 0x80, 0x2C };
	unsigned int i;
	u32 v;

	for (i = 0; i < ARRAY_SIZE(offs); i++) {
		v = 0x7fffffff;
		for (;;) {
			writel(v, SCP_CLKREG_BASE + offs[i]);
			if (!v)
				break;
			v >>= 1;
		}
	}
}

/*
 * loki_fw_start_scp - EL1h phase: the full SCP sequence.
 *
 * Runs at EL1h, after the EL drop, with the MMU off, from the
 * EL1 trampoline. The EL2 phase only staged the images; this
 * function does everything else, in stock LK's exact order
 * (loader 0x50F26FC4, wrapper 0x50F5DE58, reserve+sub 2
 * 0x50F27984, proven by disassembly + log + tracer):
 *
 *   sub 2 (pristine region) -> reset-hold -> clock reset ->
 *   zero SRAM -> copy staging to DRAM -> duplicate dram image
 *   -> copy 8 KiB to SRAM -> info words -> sub 1 -> sub 3 ->
 *   register writes -> sub 4 -> sub 5 -> cache clean -> EMIMPU
 *   -> sub 0 -> EMIMPU.
 *
 * All addresses here are physical. The staging pointers are
 * heap addresses in identity-mapped DRAM, so they work with
 * the MMU off. The DRAM, SRAM, and registers are physical
 * addresses, reachable directly. memcpy/memset are the generic
 * C versions (CONFIG_USE_ARCH_MEMCPY/MEMSET are not set), so
 * they use plain loads and stores, no NEON.
 */
static int loki_fw_start_scp(void)
{
	u32 dram_base = scp_dram_base;
	u32 dram_end;
	u32 off;
	int ret;

	/*
	 * Sub 2 FIRST, on the pristine region before mapping or writing
	 * 0xBF800000. ATF returns -1 if the region already holds data.
	 */
	ret = fw_smc_check(SCP_SMC_FID, 2, SCP_DRAM_BASE, SCP_DRAM_SIZE,
			   0, "SCP sub 2");
	if (ret)
		return ret;

	/* Map SCP DRAM now that sub 2 reserved the pristine region. */
	mmu_map_region(SCP_DRAM_BASE, SCP_DRAM_SIZE, false);

	/*
	 * Reset-hold: [scp_cfgreg_core0+4] = 1,
	 * [scp_cfgreg_core1+4] = 1. LK 0x50F27080/88.
	 */
	writel(1, SCP_CFGREG_CORE0 + 4);
	writel(1, SCP_CFGREG_CORE1 + 4);

	/* Clock-register reset. LK 0x50F27090 onwards. */
	scp_clk_reset();

	/* Zero SCP SRAM using 32-bit device writes (MT_DEVICE_NGNRNE). */
	for (off = 0; off < SCP_SRAM_SIZE; off += 4)
		writel(0, SCP_SRAM_BASE + off);

	/*
	 * Copy the staged images to DRAM. RV55_A at the base,
	 * dram image at base + 2 MiB.
	 */
	memcpy((void *)SCP_DRAM_BASE, scp_rv55_stage, scp_rv55_size);
	memcpy((void *)(ulong)dram_base, scp_dram_stage, scp_dram_size);

	dram_end = dram_base + ALIGN(scp_dram_size, 1024);
	memcpy((void *)(ulong)dram_end, (void *)(ulong)dram_base,
	       scp_dram_size);

	flush_dcache_range(SCP_DRAM_BASE, dram_end + scp_dram_size);

	/* Copy the first 8 KiB of RV55_A to SCP SRAM via 32-bit device writes. */
	for (off = 0; off < SCP_SRAM_COPY_SIZE; off += 4) {
		u32 w = 0;

		if (off + 4 <= scp_rv55_size)
			memcpy(&w, scp_rv55_stage + off, 4);
		else if (off < scp_rv55_size)
			memcpy(&w, scp_rv55_stage + off, scp_rv55_size - off);
		writel(w, SCP_SRAM_BASE + off);
	}

	/*
	 * Info words, offsets from the SRAM base. LK 0x50F2779c
	 * onwards writes them after the 8 KiB copy. The reset
	 * vector (JAL) at +0 is left alone. The words start at
	 * +4, not +0, and the scpctl word is at +44, not +40
	 * (disassembly: stp w8, w21, [x25] with x25 = SRAM + 4).
	 *   +4:  RV55_A DRAM base
	 *   +8:  SRAM copy size (0x2000)
	 *   +12: DRAM base + 0x2000
	 *   +16: RV55_A size, clamped to scp_sramSize
	 *   +20: dram image base
	 *   +24: dram image size
	 *   +28: dram end (dram base + round_up(dram size, 1024))
	 *   +44: scpctl, 0 (no scpctl prop in the LK DTB)
	 */
	writel(SCP_DRAM_BASE, SCP_SRAM_BASE + 4);
	writel(SCP_SRAM_COPY_SIZE, SCP_SRAM_BASE + 8);
	writel(SCP_DRAM_BASE + SCP_SRAM_COPY_SIZE, SCP_SRAM_BASE + 12);
	writel(min_t(u32, scp_rv55_size, SCP_SRAM_SIZE),
	       SCP_SRAM_BASE + 16);
	writel(dram_base, SCP_SRAM_BASE + 20);
	writel(scp_dram_size, SCP_SRAM_BASE + 24);
	writel(dram_end, SCP_SRAM_BASE + 28);
	writel(0, SCP_SRAM_BASE + 44);

	/* Sub 1: start the dram image. Trace SEQ 63. */
	ret = fw_smc_check(SCP_SMC_FID, 1, dram_base, scp_dram_size,
			   0, "SCP sub 1");
	if (ret)
		return ret;

	/* Sub 3. Trace SEQ 64. */
	ret = fw_smc_check(SCP_SMC_FID, 3, 0, 0, 0, "SCP sub 3");
	if (ret)
		return ret;

	/*
	 * Register writes at 0x107A5080, between sub 3 and sub 4.
	 * LK 0x50F2783c onwards, after a dsb.
	 */
	__asm__ volatile("dsb sy" : : : "memory");
	writel(0x11111011, SCP_REG_BASE);
	writel(1, SCP_REG_BASE + 4);
	writel(0, SCP_REG_BASE + 8);

	/* Sub 4, sub 5. Trace SEQ 65, 66. */
	ret = fw_smc_check(SCP_SMC_FID, 4, 0, 0, 0, "SCP sub 4");
	if (ret)
		return ret;
	ret = fw_smc_check(SCP_SMC_FID, 5, 0, 0, 0, "SCP sub 5");
	if (ret)
		return ret;

	/*
	 * Cache clean + invalidate, as LK does after the loader
	 * (0x50F03824). The SCP reads DRAM directly; the copies
	 * must be in DRAM, not only in the data cache.
	 */
	flush_dcache_range(SCP_DRAM_BASE, dram_end + scp_dram_size);

	/*
	 * Unmap SCP DRAM before EMIMPU locks it so Cortex-A76 cannot
	 * speculatively prefetch across the locked firewall during cache
	 * teardown or EL transition.
	 */
	mmu_change_region_attr(SCP_DRAM_BASE, SCP_DRAM_SIZE, PTE_TYPE_FAULT);

	/* EMIMPU pair 1. Trace SEQ 67, 68. */
	ret = fw_smc_check(EMIMPU_SMC_FID, 0, 0x600bf80, 0x100bfe0,
			   0xb6db6d, "SCP EMIMPU 1");
	if (ret)
		return ret;
	ret = fw_smc_check(EMIMPU_SMC_FID, 0, 0x600bf80, 0xbfe0,
			   0xb6d168, "SCP EMIMPU 2");
	if (ret)
		return ret;

	/* Sub 0: reserve the SCP shared RAM. Trace SEQ 69. */
	ret = fw_smc_check(SCP_SMC_FID, 0, SCP_SHARED_BASE,
			   SCP_SHARED_SIZE, 0, "SCP sub 0");
	if (ret)
		return ret;

	/* EMIMPU pair 2. Trace SEQ 70, 71. */
	ret = fw_smc_check(EMIMPU_SMC_FID, 0, 0x7008f00, 0x1008f7a,
			   0xb6db6d, "SCP EMIMPU 3");
	if (ret)
		return ret;
	ret = fw_smc_check(EMIMPU_SMC_FID, 0, 0x7008f00, 0x8f7a,
			   0xb6d168, "SCP EMIMPU 4");
	if (ret)
		return ret;

	log_info("LOKI FW: SCP started\n");
	return 0;
}

/*
 * SPM (system power management), stock LK loader 0x50F2ADB8.
 * Hardware-proven by the SMC trace, docs/firmware-loading.md.
 */
#define SPM_DRAM_BASE		0x77FF0000UL
#define SPM_DRAM_SIZE		0x10000UL	/* 64 KiB, below 0x78000000 */
#define SPM_SMC_FID		0x82000410U
#define SPM_SMC_ARG0		0xDA065731U

/* SPM magic, "SPM2"/"SPM3" with the low bit shifted out. LK
 * 0x50F2AE9c compares (first_u32 >> 1) against this, so both
 * SPM2 (0x53504D32) and SPM3 (0x53504D33) pass. */
#define SPM_MAGIC_SHIFTED	0x29A82699U

/* Version string from the loaded image, for the DT spmfw_version
 * property. Set by loki_fw_load_spm, read by ft_board_setup. */
static char spm_version[32];
static bool spm_version_valid;

const char *loki_fw_spm_version(void)
{
	return spm_version_valid ? spm_version : NULL;
}

/*
 * spm_extract_version - find the version string in the loaded
 * spmfw image. LK's extractor (0x50F2B048) walks the image's
 * 64-byte records looking for an SPM2/SPM3 section header and
 * reads the version at record + (halfword << 2) + 0x24. This
 * image's version is "pcm_suspend_moet_V14" at offset 0x2874.
 * The section walk is not reproduced here; instead scan for the
 * "pcm_suspend" prefix and take the printable run. Same string
 * out, simpler code. Non-fatal if not found: the version is
 * informational, the load is not.
 */
static int spm_extract_version(const void *img, u32 size, char *out,
			       size_t out_size)
{
	static const char prefix[] = "pcm_suspend";
	const u8 *p = img;
	u32 i, j;

	for (i = 0; i + sizeof(prefix) - 1 <= size; i++) {
		if (memcmp(p + i, prefix, sizeof(prefix) - 1) != 0)
			continue;
		for (j = 0; j + i < size && j + 1 < out_size; j++) {
			u8 c = p[i + j];

			if (c < 0x20 || c >= 0x7f || c == ' ')
				break;
			out[j] = c;
		}
		out[j] = '\0';
		return j ? 0 : -ENOENT;
	}
	return -ENOENT;
}

int loki_fw_load_spm(const char *slot)
{
	char part[16];
	u32 magic;
	int size;

	fw_part_name(part, sizeof(part), "spmfw", slot);

	/*
	 * The SPM window (0x77FF0000, 64 KiB) is deliberately
	 * unmapped in U-Boot's mem_map. Map it now, as Normal memory,
	 * so the image can be written.
	 */
	mmu_map_region(SPM_DRAM_BASE, SPM_DRAM_SIZE, false);

	size = loki_fw_load(part, "spmfw", (void *)SPM_DRAM_BASE,
			    SPM_DRAM_SIZE);
	if (size < 0) {
		mmu_change_region_attr(SPM_DRAM_BASE, SPM_DRAM_SIZE,
				       PTE_TYPE_FAULT);
		return size;
	}

	/* Magic check: SPM2 or SPM3. LK 0x50F2AE9c. */
	magic = readl(SPM_DRAM_BASE);
	if ((magic >> 1) != SPM_MAGIC_SHIFTED) {
		log_err("LOKI FW: spmfw bad magic 0x%08x (want SPM2/SPM3)\n",
			magic);
		mmu_change_region_attr(SPM_DRAM_BASE, SPM_DRAM_SIZE,
				       PTE_TYPE_FAULT);
		return -EINVAL;
	}

	/* Cache-clean after load, as LK does. */
	flush_dcache_range(SPM_DRAM_BASE, SPM_DRAM_BASE + size);

	/* Version string, for the DT. Non-fatal if not found. */
	if (spm_extract_version((void *)SPM_DRAM_BASE, size,
				spm_version, sizeof(spm_version)) == 0) {
		spm_version_valid = true;
		log_info("LOKI FW: spmfw version %s\n", spm_version);
	} else {
		log_warning("LOKI FW: spmfw version string not found\n");
	}

	mmu_change_region_attr(SPM_DRAM_BASE, SPM_DRAM_SIZE, PTE_TYPE_FAULT);

	/* EL2 phase ends here. The SMC only accepts EL1h, so it
	 * runs in loki_fw_start_spm, after the EL drop. */
	log_info("LOKI FW: SPM loaded (%d bytes)\n", size);
	return 0;
}

/*
 * loki_fw_start_spm - EL1h phase: the SPM SMC.
 *
 * Runs at EL1h, after the EL drop, with the MMU off. Only the
 * SMC here. LK 0x50F2AFa4 onwards:
 * SMC 0x82000410(0xDA065731, 1, base, 0x10000). Trace SEQ 72.
 * What ATF does with it is unproven; the SMC itself is
 * hardware-proven.
 */
static int loki_fw_start_spm(void)
{
	int ret;

	ret = fw_smc_check(SPM_SMC_FID, SPM_SMC_ARG0, 1, SPM_DRAM_BASE,
			   SPM_DRAM_SIZE, "SPM");
	if (ret)
		return ret;

	log_info("LOKI FW: SPM started\n");
	return 0;
}

/*
 * DPM (device power management MCU), stock LK loader 0x50F15C68.
 * Direct register pokes, not an ATF handoff. No SMCs.
 */
#define DPM_SRAM_PWR_BASE	0x100063BCUL	/* SRAM power control */
#define DPM_PM_SRAM_BASE	0x10900000UL	/* dpmpm SRAM */
#define DPM_DM_SRAM_BASE	0x10920000UL	/* dpmdm SRAM */
#define DPM_CTRL_BASE		0x10940000UL	/* control, bit 0 starts */
#define DPM_CLR_BASE		0x10946004UL	/* cleared regs (+0, +4) */
#define DPM_MAX_IMAGE		0x8000UL	/* 32 KiB max per image */
#define DPM_STAGING_SIZE	0x10000UL	/* 64 KiB staging buffer */

/*
 * dpm_sram_power_up - wake the DPM SRAM. LK 0x50F41FCC
 * (wake_dpm_sram_up): set bit 0x10 in 0x100063BC, wait for bit 4,
 * set bit 1, clear bit 0. LK spins forever on bit 4; U-Boot
 * times out instead, so a dead SRAM fails loudly rather than
 * hanging the boot.
 */
static int dpm_sram_power_up(void)
{
	u32 val;
	int i;

	val = readl(DPM_SRAM_PWR_BASE);
	writel(val | 0x10, DPM_SRAM_PWR_BASE);
	for (i = 0; i < 100000; i++) {
		if (readl(DPM_SRAM_PWR_BASE) & 0x10)
			break;
	}
	if (!(readl(DPM_SRAM_PWR_BASE) & 0x10)) {
		log_err("LOKI FW: DPM SRAM power-up timed out\n");
		return -ETIMEDOUT;
	}
	val = readl(DPM_SRAM_PWR_BASE);
	writel(val | 0x2, DPM_SRAM_PWR_BASE);
	val = readl(DPM_SRAM_PWR_BASE);
	writel(val & ~0x1U, DPM_SRAM_PWR_BASE);
	return 0;
}

int loki_fw_load_dpm(const char *slot)
{
	char part[16];
	u8 *staging;
	int pm_size, dm_size;
	u32 ctrl;
	int ret;

	fw_part_name(part, sizeof(part), "dpm", slot);

	/*
	 * LK reserves a 64 KiB DPM DRAM mblock and stages the images
	 * there (dpmpm at +0, dpmdm at +0x8000), then copies them to
	 * SRAM. The DRAM copy is redundant after the SRAM copy: the
	 * firmware runs from SRAM and does not read its DRAM staging
	 * area at runtime. U-Boot stages in a heap buffer instead, so
	 * no DRAM reservation is needed. The reservation base is
	 * allocator-chosen in LK and unknowable here.
	 */
	staging = malloc(DPM_STAGING_SIZE);
	if (!staging)
		return -ENOMEM;

	/* Power up the SRAM first, as LK does. */
	ret = dpm_sram_power_up();
	if (ret)
		goto out_free;

	pm_size = loki_fw_load(part, "dpmpm", staging, DPM_MAX_IMAGE);
	if (pm_size < 0) {
		ret = pm_size;
		goto out_free;
	}
	dm_size = loki_fw_load(part, "dpmdm", staging + DPM_MAX_IMAGE,
			       DPM_MAX_IMAGE);
	if (dm_size < 0) {
		ret = dm_size;
		goto out_free;
	}

	/*
	 * Size bit in the control register, from the dpmpm size.
	 * LK 0x50F15d9c onwards: if dpmpm is over 16 KiB, no bit;
	 * if over 8 KiB, set bit 0x10000000; else set bit
	 * 0x20000000. This image's dpmpm is 15788 bytes, so bit
	 * 0x10000000. The helper already rejects images over 32 KiB.
	 */
	if (pm_size <= 0x4000) {
		ctrl = readl(DPM_CTRL_BASE);
		if (pm_size > 0x2000)
			ctrl |= 0x10000000;
		else
			ctrl |= 0x20000000;
		writel(ctrl, DPM_CTRL_BASE);
	}

	/* Copy dpmpm to 0x10900000 and dpmdm to 0x10920000. */
	memcpy((void *)DPM_PM_SRAM_BASE, staging, pm_size);
	memcpy((void *)DPM_DM_SRAM_BASE, staging + DPM_MAX_IMAGE,
	       dm_size);

	/* Clear 0x10946004 and 0x10946008. */
	writel(0, DPM_CLR_BASE);
	writel(0, DPM_CLR_BASE + 4);

	/* Start by setting bit 0 of 0x10940000. */
	__asm__ volatile("dsb sy" : : : "memory");
	ctrl = readl(DPM_CTRL_BASE);
	writel(ctrl | 0x1, DPM_CTRL_BASE);

	log_info("LOKI FW: DPM loaded (dpmpm %d bytes, dpmdm %d bytes)\n",
		 pm_size, dm_size);
	ret = 0;

out_free:
	free(staging);
	return ret;
}

/*
 * Modem, stock LK platform_load_modem 0x50F1C724, via
 * load_soc_modem_image_only 0x50F1C908 and load_image_by_name
 * 0x50F1CE18. Hardware-proven by the SMC trace,
 * docs/firmware-loading.md.
 */
#define MD_MEM_BASE		0xDC000000UL	/* md_mem_usage images: 0xDC000000..0xE4000000 */
#define MD_MEM_SIZE		0x08000000UL
#define MD_REGION_SIZE		0x2000000UL	/* 32 MiB per region */
#define MD_SMEM_BASE		0xDC000000UL	/* AP-MD shared memory, = md_mem_usage base */
#define MD_CCCI_SMC_FID	0xC200040BU
#define MD_MTCMOS_BASE		0x10006000UL
#define MD_MTCMOS_SET_BASE	0x10006008UL

/*
 * Image placement, proven by the stock LK boot log
 * (pl_lk_0_dqi0.txt) and the disassembly of
 * load_soc_modem_image_only / load_image_by_name. Stock LK
 * loads the images into md_mem_usage at 0xDC000000:
 *   md1rom  at 0xDC000000 (offset 0x00000000), 20,868,176 B
 *   md1drdi at 0xE1400000 (offset 0x05400000), 501,088 B
 *   md1dsp  at 0xE3200000 (offset 0x07200000), 6,832,412 B
 * The offsets come from the md1rom CHECK_HEADER region table.
 * The final mblock list confirms md_mem_usage fragments at
 * 0xDC000000 (0x13F0000), 0xDDC00000, 0xDE800000, 0xE3200000
 * (0xE00000).
 *
 * The old placement (md1rom 0x8E000000, md1dsp 0x90000000,
 * md1drdi 0x92000000) was wrong. Those three addresses are
 * the CCCI shared-memory regions (ap_md_nc_smem 0x8E000000,
 * ap_md_c_smem 0x8C000000), registered via sub 3, not image
 * locations. The sub 3 region table below is unchanged: it
 * registers those shared-memory regions, and it is correct.
 */
#define MD_MD1ROM_ADDR		0xDC000000UL
#define MD_MD1DSP_ADDR		0xE3200000UL
#define MD_MD1DRDI_ADDR	0xE1400000UL

/* Sub 3 region table, exact args from the trace, SEQ 75-86. */
static const struct {
	u64 addr;
	u64 idx;
} md_regions[] = {
	{ 0x8E000000, 0 }, { 0x90000000, 1 }, { 0x92000000, 2 },
	{ 0x94000000, 3 }, { 0x96000000, 4 }, { 0x98000000, 5 },
	{ 0x9A000000, 6 }, { 0x9C000000, 7 },
	{ 0x8C000000, 4 }, { 0x8E000000, 5 }, { 0x90000000, 6 },
	{ 0x92000000, 7 },
};

/*
 * EMIMPU table for the modem regions, exact args from the trace,
 * SEQ 88-109. Two calls per region: the first has the 0x1000000
 * bit set in the size arg, the second does not, and the
 * permission word differs. The EMIMPU SMC semantics are ATF-side
 * and unproven; these args are replayed exactly.
 */
static const struct {
	u64 addr;
	u64 size;
	u64 perm;
} md_emimpu[] = {
	{ 0x0a00dc00, 0x0100dd3f, 0xb6db6d },
	{ 0x0a00dc00, 0x0000dd3f, 0x96db65 },
	{ 0x0b00e320, 0x0100e38b, 0xb6db6d },
	{ 0x0b00e320, 0x0000e38b, 0x96db65 },
	{ 0x0c00e38b, 0x0100e400, 0xb6db6d },
	{ 0x0c00e38b, 0x0000e400, 0x16db45 },
	{ 0x0d00e140, 0x0100e144, 0xb6db6d },
	{ 0x0d00e140, 0x0000e144, 0x96db45 },
	{ 0x0e00e064, 0x0100e144, 0xb6db6d },
	{ 0x0e00e064, 0x0000e144, 0x16db45 },
	{ 0x0f00de80, 0x0100e064, 0xb6db6d },
	{ 0x0f00de80, 0x0000e064, 0x96db45 },
	{ 0x1000ddc0, 0x0100de03, 0xb6db6d },
	{ 0x1000ddc0, 0x0000de03, 0x16db65 },
	{ 0x1600e320, 0x0100e400, 0xb6db6d },
	{ 0x1600e320, 0x0000e400, 0x16db45 },
	{ 0x17008d60, 0x01008d64, 0xb6db6d },
	{ 0x17008d60, 0x00008d64, 0x16da04 },
	{ 0x18008c00, 0x01008d6a, 0xb6da2d },
	{ 0x18008c00, 0x00008d6a, 0x16db40 },
	{ 0x19008e00, 0x01008ee1, 0xb6db6d },
	{ 0x19008e00, 0x00008ee1, 0x16d140 },
};

int loki_fw_load_modem(const char *slot)
{
	char part[16];
	int rom_size, dsp_size, drdi_size;

	fw_part_name(part, sizeof(part), "md1img", slot);

	/*
	 * The md_mem_usage window is deliberately unmapped in
	 * U-Boot's mem_map. Map it now, as Normal memory, so the
	 * images can be written.
	 *
	 * EL2 phase: loads and MTCMOS power-on. No SMCs here. The
	 * CCCI SMCs only accept EL1h, so they run in
	 * loki_fw_start_modem, after the EL drop. The SMC order is
	 * preserved there (sub 1, sub 2, sub 3, sub 0xC, EMIMPU,
	 * sub 8, sub 6).
	 */
	mmu_map_region(MD_MEM_BASE, MD_MEM_SIZE, false);

	/* Load the three images. LK 0x50F1C908, table 0x50F810F0:
	 * md1rom (type 1), md1dsp (type 2), md1drdi (type 4). */
	rom_size = loki_fw_load(part, "md1rom", (void *)MD_MD1ROM_ADDR,
				MD_REGION_SIZE);
	if (rom_size < 0) {
		mmu_change_region_attr(MD_MEM_BASE, MD_MEM_SIZE,
				       PTE_TYPE_FAULT);
		return rom_size;
	}
	flush_dcache_range(MD_MD1ROM_ADDR, MD_MD1ROM_ADDR + rom_size);
	dsp_size = loki_fw_load(part, "md1dsp", (void *)MD_MD1DSP_ADDR,
				MD_REGION_SIZE);
	if (dsp_size < 0) {
		mmu_change_region_attr(MD_MEM_BASE, MD_MEM_SIZE,
				       PTE_TYPE_FAULT);
		return dsp_size;
	}
	flush_dcache_range(MD_MD1DSP_ADDR, MD_MD1DSP_ADDR + dsp_size);
	drdi_size = loki_fw_load(part, "md1drdi", (void *)MD_MD1DRDI_ADDR,
				 MD_REGION_SIZE);
	if (drdi_size < 0) {
		mmu_change_region_attr(MD_MEM_BASE, MD_MEM_SIZE,
				       PTE_TYPE_FAULT);
		return drdi_size;
	}
	flush_dcache_range(MD_MD1DRDI_ADDR, MD_MD1DRDI_ADDR + drdi_size);
	mmu_change_region_attr(MD_MEM_BASE, MD_MEM_SIZE, PTE_TYPE_FAULT);

	/*
	 * MTCMOS power-on. LK ccci_md_power_on 0x50F5E390: write
	 * 0x0B160001 to 0x10006000, then set bit 0x200000 in
	 * 0x10006008. Register pokes, not SMCs, so they run here
	 * at EL2.
	 */
	writel(0x0B160001, MD_MTCMOS_BASE);
	writel(readl(MD_MTCMOS_SET_BASE) | 0x200000, MD_MTCMOS_SET_BASE);

	log_info("LOKI FW: modem loaded (md1rom %d, md1dsp %d, md1drdi %d bytes)\n",
		 rom_size, dsp_size, drdi_size);
	return 0;
}

/*
 * loki_fw_start_modem - EL1h phase: the modem CCCI SMC sequence.
 *
 * Runs at EL1h, after the EL drop, with the MMU off. Only SMCs
 * here, no partition reads, no MMU mappings. The SMCs only
 * accept EL1h; ATF rejects them from EL2. Order is the
 * hardware-proven order from the trace (SEQ 73-111): sub 1, sub 2,
 * sub 3 (region table), sub 0xC, EMIMPU setup, sub 8, sub 6
 * (release).
 */
static int loki_fw_start_modem(void)
{
	u64 out0, out1;
	unsigned int i;
	int ret;

	/* Sub 1: AP-MD shared memory base. Trace SEQ 73. */
	ret = fw_smc_check(MD_CCCI_SMC_FID, 1, MD_SMEM_BASE, 0, 0,
			   "modem sub 1");
	if (ret)
		return ret;

	/*
	 * Sub 2. Trace SEQ 74. This one legitimately returns a
	 * nonzero handle in r0 (0x761d474 on hardware), so do not
	 * fail on it. Log it.
	 */
	ret = fw_smc(MD_CCCI_SMC_FID, 2, MD_SMEM_BASE, 0, 0, &out0,
		     &out1);
	log_info("LOKI FW: modem sub 2 returned 0x%llx 0x%llx\n",
		 out0, out1);

	/* Sub 3: register the modem regions. Trace SEQ 75-86. */
	for (i = 0; i < ARRAY_SIZE(md_regions); i++) {
		ret = fw_smc_check(MD_CCCI_SMC_FID, 3, md_regions[i].addr,
				   0, md_regions[i].idx, "modem sub 3");
		if (ret)
			return ret;
	}

	/* Sub 0xC. Trace SEQ 87. */
	ret = fw_smc_check(MD_CCCI_SMC_FID, 0xC, 0, 0x8E810000, 0,
			   "modem sub 0xC");
	if (ret)
		return ret;

	/* EMIMPU region setup. Trace SEQ 88-109. */
	for (i = 0; i < ARRAY_SIZE(md_emimpu); i++) {
		ret = fw_smc_check(EMIMPU_SMC_FID, 0, md_emimpu[i].addr,
				   md_emimpu[i].size, md_emimpu[i].perm,
				   "modem EMIMPU");
		if (ret)
			return ret;
	}

	/* Sub 8. Trace SEQ 110. */
	ret = fw_smc_check(MD_CCCI_SMC_FID, 8, 0, 0, 0, "modem sub 8");
	if (ret)
		return ret;

	/*
	 * Sub 6 with args (6, 1): release/start the modem.
	 * LK ccci_let_md_go 0x50F1EC70. Trace SEQ 111.
	 */
	ret = fw_smc_check(MD_CCCI_SMC_FID, 6, 1, 0, 0, "modem sub 6");
	if (ret)
		return ret;

	log_info("LOKI FW: modem started\n");
	return 0;
}

/*
 * Late EMIMPU calls, exact args from the trace, SEQ 132-137.
 * They run after the modem sequence, at 7.1 s, interleaved with
 * other activity (GET_RND, UFS, DAPC). Their attribution is
 * unproven: they may belong to a later LK stage rather than the
 * modem load. They are replayed here, at the end of the firmware
 * loads, because the args are exact and setting the same EMI MPU
 * protections LK sets is the faithful reproduction.
 */
static const struct {
	u64 addr;
	u64 size;
	u64 perm;
} fw_late_emimpu[] = {
	{ 0x05009fd6, 0x01009fe7, 0xb6db69 },
	{ 0x05009fd6, 0x00009fe7, 0xb6db68 },
	{ 0x1b007f00, 0x01007f50, 0xb6db6d },
	{ 0x1b007f00, 0x00007f50, 0xb6d028 },
	{ 0x1200bf00, 0x0100bf60, 0xb6db6d },
	{ 0x1200bf00, 0x0000bf60, 0xb6da28 },
};

/*
 * loki_fw_load_all - EL2 phase: load all stock firmware images.
 *
 * Reads the images from their partitions into DRAM or heap
 * staging, and does the register pokes that do not touch the
 * SCP (DPM SRAM power-up and start, modem MTCMOS). No SMCs
 * here. The SMCs only accept EL1h, so they run in loki_fw_start,
 * after the EL drop.
 *
 * SCP is staged, not loaded, here: the images go to heap
 * staging buffers, and the SCP DRAM, SRAM, and registers are
 * not touched. Stock LK issues sub 2 on the pristine region,
 * and ATF returns -1 if the region already holds data. The
 * copies and the rest of the SCP sequence run in
 * loki_fw_start_scp, after sub 2. SPM and the modem are loaded
 * directly to their DRAM regions here, as stock LK does (stock
 * copies them there before their SMCs, so the images are in
 * DRAM when the SMCs run).
 *
 * Stock LK order (io_task_start): SCP, SPM, DPM, modem. The
 * consys carveouts are DT fixup and run later, in ft_board_setup,
 * when the kernel DT is prepared. Only U-Boot loads firmware.
 * Returns 0 or a negative errno. Fails loudly on the first error:
 * the kernel expects this firmware running, so the boot must not
 * continue without it.
 */
int loki_fw_load_all(const char *slot)
{
	int ret;

	if (!slot) {
		log_err("LOKI FW: no slot, cannot load firmware\n");
		return -EINVAL;
	}

	ret = loki_fw_load_scp(slot);
	if (ret)
		return ret;
	ret = loki_fw_load_spm(slot);
	if (ret)
		return ret;
	ret = loki_fw_load_dpm(slot);
	if (ret)
		return ret;
	ret = loki_fw_load_modem(slot);
	if (ret)
		return ret;

	log_info("LOKI FW: all firmware loaded (slot %s)\n", slot);
	return 0;
}

/*
 * loki_fw_start - EL1h phase: start all the firmware.
 *
 * Runs at EL1h, after the EL drop, with the MMU off, from the
 * EL1 trampoline. The SMCs only accept EL1h; ATF rejects them
 * from EL2. Order is the hardware-proven order from the trace:
 * SCP (SEQ 62-71), SPM (SEQ 72), modem (SEQ 73-111), late EMIMPU
 * (SEQ 132-137). The loads must have finished first, in
 * loki_fw_load_all, before the kernel boots.
 *
 * SCP does more than SMCs here: sub 2 runs first on the
 * pristine region, then the staged images are copied to DRAM
 * and SRAM, then the rest of the sequence (sub 1, 3, 4, 5,
 * sub 0). See loki_fw_start_scp. SPM and the modem only issue
 * SMCs here; their images are already in DRAM.
 *
 * Returns 0 or a negative errno. Fails loudly on the first
 * error. The trampoline cannot return to EL2, so on failure it
 * hangs after logging; the boot must not continue to a kernel
 * without its firmware.
 */
int loki_fw_start(void)
{
	unsigned int i;
	int ret;

	ret = loki_fw_start_scp();
	if (ret)
		return ret;
	ret = loki_fw_start_spm();
	if (ret)
		return ret;
	ret = loki_fw_start_modem();
	if (ret)
		return ret;

	/* Late EMIMPU calls. Trace SEQ 132-137. */
	for (i = 0; i < ARRAY_SIZE(fw_late_emimpu); i++) {
		ret = fw_smc_check(EMIMPU_SMC_FID, 0,
				   fw_late_emimpu[i].addr,
				   fw_late_emimpu[i].size,
				   fw_late_emimpu[i].perm,
				   "late EMIMPU");
		if (ret)
			return ret;
	}

	log_info("LOKI FW: all firmware started\n");
	return 0;
}

/*
 * Boot-hook state for the EL1 trampoline.
 *
 * loki_fw_loaded is set by loki_fw_load_all on success. The
 * trampoline only runs the EL1h SMC phase if the loads ran;
 * otherwise it jumps straight to the kernel. loki_fw_kernel_ep
 * holds the real kernel entry, stashed by loki_fw_el1_entry
 * before the EL drop, for the trampoline to jump to after the
 * SMCs. Both live in U-Boot's image and are readable at EL1h
 * with the MMU off (physical addresses).
 */
static bool loki_fw_started_ok;
u64 loki_fw_kernel_ep;

static void fw_free_scp_staging(void)
{
	free(scp_rv55_stage);
	scp_rv55_stage = NULL;
	free(scp_dram_stage);
	scp_dram_stage = NULL;
}

static void fw_spm_read_version_only(const char *slot)
{
	char part[16];
	u8 *buf;
	int size;

	if (spm_version_valid || !slot)
		return;
	buf = malloc(SPM_DRAM_SIZE);
	if (!buf)
		return;
	fw_part_name(part, sizeof(part), "spmfw", slot);
	size = loki_fw_load(part, "spmfw", buf, SPM_DRAM_SIZE);
	if (size > 0 &&
	    spm_extract_version(buf, size, spm_version,
				sizeof(spm_version)) == 0) {
		spm_version_valid = true;
		log_info("LOKI FW: spmfw version %s\n", spm_version);
	}
	free(buf);
}

int loki_fw_bringup(const char *slot)
{
	int ret;

	fw_diag_len = 0;

	if (!slot || !*slot) {
		fw_log_err("LOKI FW: no slot, cannot bring up firmware\n");
		loki_expdb_write(fw_diag_buf, fw_diag_len);
		return -EINVAL;
	}

	if (loki_fw_started_ok) {
		log_info("LOKI FW: already started in this session\n");
		return 0;
	}

	fw_log_info("LOKI FW: bringup slot %s\n", slot);
	ret = loki_fw_load_all(slot);
	if (ret) {
		fw_log_err("LOKI FW: load_all failed: %d\n", ret);
		fw_free_scp_staging();
		loki_expdb_write(fw_diag_buf, fw_diag_len);
		return ret;
	}

#if IS_ENABLED(CONFIG_LOKI_SEC)
	if (!loki_sec_is_present()) {
		fw_log_err("LOKI FW: EL3 sec hook absent; BL31 rejects FW SMCs\n");
		fw_free_scp_staging();
		loki_expdb_write(fw_diag_buf, fw_diag_len);
		return -ENODEV;
	}
	ret = loki_sec_fw_gate(1);
	if (ret) {
		fw_log_err("LOKI FW: EL3 fw_gate(1) failed: %d\n", ret);
		fw_free_scp_staging();
		loki_expdb_write(fw_diag_buf, fw_diag_len);
		return ret;
	}
#else
	fw_log_err("LOKI FW: CONFIG_LOKI_SEC=n; BL31 may reject FW SMCs\n");
#endif

	ret = loki_fw_start();
#if IS_ENABLED(CONFIG_LOKI_SEC)
	loki_sec_fw_gate(0);
#endif
	fw_free_scp_staging();

	if (ret) {
		fw_log_err("LOKI FW: start failed: %d\n", ret);
		loki_expdb_write(fw_diag_buf, fw_diag_len);
		return ret;
	}

	loki_fw_started_ok = true;
	fw_log_info("LOKI FW: all started ok (slot %s)\n", slot);
	loki_expdb_write(fw_diag_buf, fw_diag_len);
	return 0;
}

int loki_fw_boot_load(void)
{
	const char *slot;

	slot = env_get("android_slot");
	if (!slot) {
		log_warning("LOKI FW: android_slot not set, skipping firmware load\n");
		return 0;
	}

	return loki_fw_bringup(slot);
}

void *loki_fw_el1_entry(void *fdt, void *kernel_ep)
{
	(void)fdt;
	return kernel_ep;
}

/*
 * Consys carveouts and the SPM version, DT work.
 * CONSYS_EMI_BASE uses 0x7F000000 (matches EMIMPU region 27 and LK consys_emi_reserved).
 * WIFI_EMI_BASE uses 0xBF000000 (16 MiB-aligned, matching lk_main_dtb
 * emi-alignment/emi-max-addr and EMIMPU region 18).
 */
#define CONSYS_EMI_BASE		0x7F000000UL
#define WIFI_EMI_BASE		0xBF000000UL
#define CONSYS_MMIO_SET	0x10007018UL
#define CONSYS_MMIO_SET_BITS	0x88001000U

static int fw_find_resv_by_reg(void *blob, int parent, u64 base, u64 size)
{
	int sub;

	fdt_for_each_subnode(sub, blob, parent) {
		int len;
		const fdt32_t *prop = fdt_getprop(blob, sub, "reg", &len);
		u64 b, s;

		if (!prop || len < 16)
			continue;
		b = ((u64)fdt32_to_cpu(prop[0]) << 32) | fdt32_to_cpu(prop[1]);
		s = ((u64)fdt32_to_cpu(prop[2]) << 32) | fdt32_to_cpu(prop[3]);
		if (b == base && s == size)
			return sub;
	}
	return -FDT_ERR_NOTFOUND;
}

static int fw_add_resv_nomap(void *blob, int parent, const char *name,
			     u64 base, u64 size, bool is_ramoops)
{
	int node;
	fdt32_t reg[4];

	if (fw_find_resv_by_reg(blob, parent, base, size) >= 0)
		return 0;

	node = fdt_find_or_add_subnode(blob, parent, name);
	if (node < 0)
		return node;
	reg[0] = cpu_to_fdt32((u32)(base >> 32));
	reg[1] = cpu_to_fdt32((u32)base);
	reg[2] = cpu_to_fdt32((u32)(size >> 32));
	reg[3] = cpu_to_fdt32((u32)size);
	if (fdt_setprop(blob, node, "reg", reg, sizeof(reg)) < 0)
		return -ENOSPC;
	fdt_setprop_empty(blob, node, "no-map");
	if (is_ramoops) {
		fdt_setprop_string(blob, node, "compatible", "ramoops");
		fdt_setprop_u32(blob, node, "record-size", 0x1000);
		fdt_setprop_u32(blob, node, "console-size", 0x40000);
		fdt_setprop_u32(blob, node, "ftrace-size", 0x1000);
		fdt_setprop_u32(blob, node, "pmsg-size", 0x10000);
		fdt_setprop_u32(blob, node, "ecc-size", 0);
	}
	return 0;
}

/*
 * Stock Android vendor_boot_b omits /reserved-memory carveouts and ships a 1 GiB
 * /memory placeholder (relying on LK mblock fixups). Populate the missing
 * stock carveouts and expand /memory to 8 GiB when TEE (0x70000000) is absent.
 */
static int fw_fixup_stock_mem_and_resv(void *blob)
{
	static const struct {
		const char *name;
		u64 base;
		u64 size;
	} mtk_resv[] = {
		{ "memory@48080000", 0x48080000ULL, 0x10000ULL },
		{ "ramoops@48090000", 0x48090000ULL, 0xe0000ULL },
		{ "memory@48170000", 0x48170000ULL, 0x10000ULL },
		{ "memory@48200000", 0x48200000ULL, 0x200000ULL },
		{ "memory@48401000", 0x48401000ULL, 0x1000ULL },
		{ "memory@50700000", 0x50700000ULL, 0x800000ULL },
		{ "memory@70000000", 0x70000000ULL, 0x6c00000ULL },
		{ "memory@7f000000", 0x7f000000ULL, 0x500000ULL },
		{ "memory@7f600000", 0x7f600000ULL, 0x800000ULL },
		{ "memory@7feb0000", 0x7feb0000ULL, 0x100000ULL },
		{ "memory@7ffbf000", 0x7ffbf000ULL, 0x40000ULL },
		{ "memory@7ffff000", 0x7ffff000ULL, 0x1000ULL },
		{ "memory@8c000000", 0x8c000000ULL, 0x16a0000ULL },
		{ "memory@8e000000", 0x8e000000ULL, 0xe10000ULL },
		{ "memory@8f000000", 0x8f000000ULL, 0x7a0000ULL },
		{ "memory@9fd60000", 0x9fd60000ULL, 0x110000ULL },
		{ "memory@9fe70000", 0x9fe70000ULL, 0x180000ULL },
		{ "memory@bf7f0000", 0xbf7f0000ULL, 0x10000ULL },
		{ "memory@bf800000", 0xbf800000ULL, 0x600000ULL },
		{ "memory@bfe00000", 0xbfe00000ULL, 0x200000ULL },
		{ "memory@d0000000", 0xd0000000ULL, 0x200000ULL },
		{ "memory@d0200000", 0xd0200000ULL, 0x200000ULL },
		{ "memory@dc000000", 0xdc000000ULL, 0x13f0000ULL },
		{ "memory@ddc00000", 0xddc00000ULL, 0x430000ULL },
		{ "memory@de800000", 0xde800000ULL, 0x2c40000ULL },
		{ "memory@e3200000", 0xe3200000ULL, 0xe00000ULL },
		{ "memory@fd000000", 0xfd000000ULL, 0x100000ULL },
		{ "memory@fe007000", 0xfe007000ULL, 0x1ff8000ULL },
		{ "memory@13ffff000", 0x13ffff000ULL, 0x1000ULL },
		{ "memory@23ffff000", 0x23ffff000ULL, 0x1000ULL },
	};
	int parent, mem, len;
	unsigned int i;

	parent = fdt_find_or_add_subnode(blob, 0, "reserved-memory");
	if (parent < 0)
		return parent;
	if (fw_find_resv_by_reg(blob, parent, 0x70000000ULL, 0x6c00000ULL) >= 0)
		return 0;

	fdt_setprop_u32(blob, parent, "#address-cells", 2);
	fdt_setprop_u32(blob, parent, "#size-cells", 2);
	fdt_setprop_empty(blob, parent, "ranges");

	for (i = 0; i < ARRAY_SIZE(mtk_resv); i++) {
		int ret = fw_add_resv_nomap(blob, parent, mtk_resv[i].name,
					    mtk_resv[i].base, mtk_resv[i].size,
					    mtk_resv[i].base == 0x48090000ULL);
		if (ret < 0)
			return ret;
	}

	mem = fdt_node_offset_by_prop_value(blob, -1, "device_type", "memory", 7);
	if (mem >= 0) {
		const fdt32_t *reg = fdt_getprop(blob, mem, "reg", &len);

		if (reg && len == 16 && fdt32_to_cpu(reg[2]) == 0 &&
		    fdt32_to_cpu(reg[3]) <= 0x40000000U) {
			fdt32_t full_reg[4] = {
				cpu_to_fdt32(0), cpu_to_fdt32(0x40000000U),
				cpu_to_fdt32(2), cpu_to_fdt32(0),
			};

			fdt_setprop(blob, mem, "reg", full_reg, sizeof(full_reg));
		}
	}

	return 0;
}

static int fw_consys_carveout(void *blob, const char *path,
			      const char *fallback, const char *resv_name,
			      u64 base, bool is_wifi)
{
	int node, parent, resv;
	const fdt32_t *prop;
	int len;
	u32 size, align, max_addr;
	fdt32_t reg[4];
	unsigned int phandle;

	node = fdt_path_offset(blob, path);
	if (node < 0 && fallback)
		node = fdt_path_offset(blob, fallback);
	if (node < 0)
		return 0;	/* node absent (e.g. mainline DT), skip */

	prop = fdt_getprop(blob, node, "emi-size", &len);
	if (!prop || len < 4)
		return 0;	/* no carveout props, skip */
	size = fdt32_to_cpu(prop[0]);

	prop = fdt_getprop(blob, node, "emi-alignment", &len);
	align = (prop && len >= 4) ? fdt32_to_cpu(prop[0]) : 0x1000000;

	prop = fdt_getprop(blob, node, "emi-max-addr", &len);
	max_addr = (prop && len >= 4) ? fdt32_to_cpu(prop[0]) : 0xffffffff;

	if (!align || base % align || base + size > max_addr ||
	    base + size < base) {
		log_err("LOKI FW: consys %s base 0x%llx does not fit (size 0x%x, align 0x%x, max 0x%x)\n",
			path, base, size, align, max_addr);
		return -EINVAL;
	}

	/* Write the base back as emi-addr, as LK does. */
	if (fdt_setprop_u32(blob, node, "emi-addr", (u32)base) < 0)
		return -ENOSPC;

	/* Reuse an existing reserved-memory node at this base/size when present
	 * so mainline/Android DTBs do not get duplicate carveout siblings. */
	parent = fdt_find_or_add_subnode(blob, 0, "reserved-memory");
	if (parent < 0)
		return parent;
	fdt_setprop_u32(blob, parent, "#address-cells", 2);
	fdt_setprop_u32(blob, parent, "#size-cells", 2);
	fdt_setprop_empty(blob, parent, "ranges");

	resv = fw_find_resv_by_reg(blob, parent, base, size);
	if (resv < 0) {
		resv = fdt_find_or_add_subnode(blob, parent, resv_name);
		if (resv < 0)
			return resv;
		reg[0] = cpu_to_fdt32(0);
		reg[1] = cpu_to_fdt32((u32)base);
		reg[2] = cpu_to_fdt32(0);
		reg[3] = cpu_to_fdt32(size);
		if (fdt_setprop(blob, resv, "reg", reg, sizeof(reg)) < 0)
			return -ENOSPC;
		fdt_setprop_empty(blob, resv, "no-map");
	}
	if (is_wifi && !fdt_getprop(blob, resv, "compatible", NULL))
		fdt_setprop_string(blob, resv, "compatible", "shared-dma-pool");

	/*
	 * The WiFi carveout is a shared DMA pool. LK pre-allocates
	 * a phandle for the reserved-memory node; point the WiFi
	 * node's memory-region at it so the kernel DMA code finds
	 * the pool. If the phandle cannot be created, the emi-addr
	 * above is still the primary mechanism, so warn and continue.
	 */
	if (is_wifi) {
		phandle = fdt_create_phandle(blob, resv);
		if (!phandle) {
			log_warning("LOKI FW: no phandle for %s\n",
				    resv_name);
		} else if (fdt_setprop_u32(blob, node, "memory-region",
					   phandle) < 0) {
			log_warning("LOKI FW: cannot set memory-region for %s\n",
				    resv_name);
		}
	}

	log_info("LOKI FW: %s EMI carveout 0x%llx + 0x%x\n",
		 path, base, size);
	return 1;	/* one carveout done */
}

static int fw_spm_version_dt(void *blob)
{
	const char *ver = loki_fw_spm_version();
	int node;

	if (!ver)
		return 0;	/* SPM not loaded (e.g. mainline path) */

	/*
	 * Which DT node LK writes spmfw_version into is unproven
	 * (the extractor 0x50F2B048's target node was not
	 * determined). Try the SPM node by compatible, then fall
	 * back to the root. The version is informational; a missing
	 * node is a warning, not a failure.
	 */
	node = fdt_node_offset_by_compatible(blob, -1,
					     "mediatek,mt6789-spm");
	if (node < 0)
		node = fdt_node_offset_by_compatible(blob, -1,
						     "mediatek,spm");
	if (node < 0)
		node = 0;
	if (fdt_setprop_string(blob, node, "spmfw_version", ver) < 0) {
		log_warning("LOKI FW: cannot write spmfw_version\n");
		return 0;
	}
	return 0;
}

int loki_fw_dt_setup(void *blob)
{
	int ret, done = 0;

	if (!spm_version_valid)
		fw_spm_read_version_only(env_get("android_slot"));

	ret = fw_fixup_stock_mem_and_resv(blob);
	if (ret)
		return ret;

	ret = fw_spm_version_dt(blob);
	if (ret)
		return ret;

	ret = fw_consys_carveout(blob, "/soc/consys", NULL,
				 "consys_emi_reserved", CONSYS_EMI_BASE,
				 false);
	if (ret < 0)
		return ret;
	done += ret;

	ret = fw_consys_carveout(blob, "/soc/wifi", "/wifi",
				 "shared-dma-pool_wifi-reserve-memory_dma",
				 WIFI_EMI_BASE, true);
	if (ret < 0)
		return ret;
	done += ret;

	if (done)
		writel(readl(CONSYS_MMIO_SET) | CONSYS_MMIO_SET_BITS,
		       CONSYS_MMIO_SET);

	return 0;
}
