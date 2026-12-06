/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * board/mediatek/mt6789/firmware.h — Loki stock-firmware loading.
 *
 * Stock LK loads firmware before the kernel starts: SCP, SPM, DPM,
 * modem (see docs/firmware-loading.md). U-Boot must reproduce those
 * loads when it boots a kernel, Android or mainline, before the
 * kernel starts.
 *
 * The load is split into staging and start. U-Boot runs at EL2
 * (CONFIG_ARMV8_SWITCH_TO_EL1 is not set, so the kernel boots at
 * EL2 too). `loki_fw_load_all` reads images into DRAM or heap
 * staging and does register pokes that do not touch the SCP.
 * `loki_fw_bringup` opens BL31's LK-stage SMC gate via the Loki
 * EL3 hook, then `loki_fw_start` issues the SMCs and finishes
 * the SCP sequence. The kernel cannot load this firmware itself;
 * U-Boot must do it before the kernel starts.
 *
 * SCP is split further. Stock LK issues sub 2 on the pristine
 * SCP DRAM region, before any byte is written to it, and ATF
 * returns -1 if the region already holds data. So load_all only
 * stages the SCP images in heap buffers; start_scp issues sub 2
 * first, then copies staging to DRAM and SRAM and runs the rest
 * of the sequence. SPM and modem are loaded directly to their
 * DRAM regions, as stock LK does.
 *
 * This header is the U-Boot side of that work. The shared loader
 * helper mirrors stock LK's 0x50F5BAAC(partition, image, dest,
 * max_size). Each firmware has its own load function below.
 *
 * Only U-Boot loads firmware. Never the stub, never bl2_ext.
 * Firmware loading runs only when U-Boot runs, which is only when
 * Vol Down is held (the intercept). A stealth boot (no Vol Down)
 * goes to stock LK, and stock LK loads the firmware itself.
 */

#ifndef __MT6789_FIRMWARE_H
#define __MT6789_FIRMWARE_H

/*
 * loki_fw_load - load a named image from a named partition.
 *
 * Mirrors stock LK's 0x50F5BAAC(partition_name, image_name, dest,
 * max_size). Resolves the partition by name on scsi 2, reads the
 * first 512 bytes, checks the container magic, and extracts the
 * named sub-image into dest.
 *
 * Returns the loaded size in bytes, or a negative errno. Fails
 * loudly: missing partition, bad container magic, image not
 * found, and image bigger than max_size are all errors, never
 * silent. The caller must abort the boot on error: the kernel
 * expects this firmware running.
 */
int loki_fw_load(const char *part_name, const char *image_name,
		 void *dest, u32 max_size);

/* Read up to read_size prefix bytes from a named mkimg sub-image. */
int loki_fw_load_head(const char *part_name, const char *image_name,
		      void *dest, u32 read_size);

/* Read raw bytes at byte_off from a named partition on scsi 2. */
int loki_fw_read_part(const char *part_name, u64 byte_off, u32 len, void *buf);

/*
 * loki_fw_load_scp - EL2 phase: stage the SCP (tinysys) firmware.
 *
 * Loads tinysys-scp-RV55_A and tinysys-scp-RV55_A_dram from the
 * slotted `scp` partition (slot is "a" or "b") into heap staging
 * buffers and flushes them to DRAM. It touches nothing in the
 * SCP DRAM, SRAM, or SCP registers: stock LK issues sub 2 on
 * the pristine region, and ATF returns -1 if the region already
 * holds data. The copies and the rest of the SCP sequence run
 * in loki_fw_start_scp, after sub 2. Returns 0 or a negative
 * errno. Fails loudly.
 */
int loki_fw_load_scp(const char *slot);

/*
 * loki_fw_load_spm - EL2 phase: load the SPM firmware.
 *
 * Loads spmfw from the slotted `spmfw` partition (slot is "a" or
 * "b") into the 64 KiB reserved region at 0x77FF0000, checks the
 * SPM2/SPM3 magic, cache-cleans, and extracts the version string.
 * No SMC; the SMC runs in loki_fw_start_spm. Returns 0 or a negative
 * errno. Fails loudly, except the version string, which is
 * informational.
 */
int loki_fw_load_spm(const char *slot);

/*
 * loki_fw_spm_version - version string from the loaded spmfw
 * image ("pcm_suspend_moet_V14"), or NULL if SPM was not loaded
 * or the version was not found. For ft_board_setup, which writes
 * it into the DT as spmfw_version.
 */
const char *loki_fw_spm_version(void);

/*
 * loki_fw_load_dpm - load the DPM firmware.
 *
 * Loads dpmpm and dpmdm from the slotted `dpm` partition (slot is
 * "a" or "b", 32 KiB max each), powers up the SRAM, copies
 * dpmpm to 0x10900000 and dpmdm to 0x10920000, clears
 * 0x10946004/+8, and starts the DPM by setting bit 0 of
 * 0x10940000. Direct register pokes, no SMCs. Returns 0 or a
 * negative errno. Fails loudly.
 */
int loki_fw_load_dpm(const char *slot);

/*
 * loki_fw_load_modem - EL2 phase: load the modem firmware.
 *
 * Loads md1rom, md1dsp, md1drdi from the slotted `md1img`
 * partition (slot is "a" or "b") into the modem region
 * (md_mem_usage, 0xDC000000), and does the MTCMOS power-on.
 * No SMCs; they run in loki_fw_start_modem. Returns 0 or a negative
 * errno. Fails loudly.
 *
 * Image placement is proven by the stock LK boot log and the
 * disassembly: md1rom at 0xDC000000, md1drdi at 0xE1400000,
 * md1dsp at 0xE3200000 (offsets from the md1rom CHECK_HEADER
 * region table).
 */
int loki_fw_load_modem(const char *slot);

/*
 * loki_fw_load_all - EL2 phase: load all stock firmware images.
 *
 * Reads the images from their partitions into DRAM or heap
 * staging, and does the register pokes that do not touch the
 * SCP (DPM SRAM power-up and start, modem MTCMOS). No SMCs.
 * Stock LK order: SCP, SPM, DPM, modem. The consys carveouts
 * are DT fixup and run later, in ft_board_setup. Slot is the
 * letter ("a" or "b"). Returns 0 or a negative errno. Fails
 * loudly on the first error: the kernel expects this firmware
 * running, so the boot must not continue without it. Called
 * from the bootm flow via loki_fw_boot_load, for both Android
 * and mainline boots.
 */
int loki_fw_load_all(const char *slot);

/*
 * loki_fw_start - start all the firmware at EL2.
 *
 * Called from loki_fw_bringup after loki_sec_fw_gate(1) opens
 * BL31's LK-stage SMC gate. Order is the hardware-proven order:
 * SCP, SPM, modem, late EMIMPU. The loads must have finished
 * first, in loki_fw_load_all. SCP does more than SMCs here: sub 2
 * runs first on the pristine region, then the staged images are
 * copied to DRAM and SRAM and the rest of the SCP sequence runs.
 * Returns 0 or a negative errno. Fails loudly; the boot must not
 * continue without its firmware.
 */
int loki_fw_start(void);

/*
 * loki_fw_boot_load - bootm hook, EL2 load phase.
 *
 * Called from do_bootm_linux before boot_jump_linux, for every
 * real Linux boot (Android and mainline), not for FAKE_GO dry
 * runs. Reads the slot from the android_slot env var and runs
 * loki_fw_load_all. Returns 0 or a negative errno. A missing
 * slot env var skips the loads with a warning. Starts the
 * firmware directly via loki_fw_bringup.
 */
int loki_fw_boot_load(void);

/*
 * loki_fw_bringup - load and start all stock firmware for `slot` ("a" or "b")
 * directly from U-Boot (EL2), unlocking BL31's LK-stage SMC gate via the
 * Loki EL3 hook, then re-locking it and flushing diagnostics to expdb.
 */
int loki_fw_bringup(const char *slot);

/*
 * loki_fw_dt_setup - firmware DT fixups, called from
 * ft_board_setup before the kernel boots.
 *
 * Writes spmfw_version into the DT (from the loaded spmfw image,
 * if SPM was loaded), reserves the consys and WiFi EMI carveouts
 * from the kernel DT props, writes emi-addr back, and sets the
 * consys MMIO bit. DT fixup, not a load. A DT without the
 * consys/wifi nodes (e.g. mainline) is a no-op. Returns 0 or a
 * negative errno; a carveout base that does not fit the DT props
 * fails loudly.
 */
int loki_fw_dt_setup(void *blob);

#endif /* __MT6789_FIRMWARE_H */
