/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * board/mediatek/mt6789/firmware.h — Loki stock-firmware loading.
 *
 * Stock LK loads firmware before the kernel starts: SCP, SPM, DPM,
 * modem (see docs/firmware-loading.md). U-Boot must reproduce those
 * loads on the Android boot path, before bootm starts the kernel.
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

/*
 * loki_fw_load_scp - load the SCP (tinysys) firmware.
 *
 * Loads tinysys-scp-RV55_A and tinysys-scp-RV55_A_dram from the
 * slotted `scp` partition (slot is "a" or "b"), reserves the
 * 6 MiB DRAM at 0xBF800000, copies the first 8 KiB to SCP SRAM,
 * writes the info words, and issues the 0xC200040F SMC sequence
 * in the hardware-proven order (sub 2, 1, 3, 4, 5, EMIMPU, sub 0,
 * EMIMPU). Returns 0 or a negative errno. Fails loudly.
 */
int loki_fw_load_scp(const char *slot);

/*
 * loki_fw_load_spm - load the SPM firmware.
 *
 * Loads spmfw from the slotted `spmfw` partition (slot is "a" or
 * "b") into the 64 KiB reserved region at 0x77FF0000, checks the
 * SPM2/SPM3 magic, cache-cleans, extracts the version string, and
 * issues SMC 0x82000410(0xDA065731, 1, 0x77FF0000, 0x10000).
 * Returns 0 or a negative errno. Fails loudly, except the version
 * string, which is informational.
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
 * loki_fw_load_modem - load the modem firmware.
 *
 * Loads md1rom, md1dsp, md1drdi from the slotted `md1img`
 * partition (slot is "a" or "b") into the modem region, does
 * the MTCMOS power-on, and issues the CCCI SMC 0xC200040B
 * sequence in the hardware-proven order: sub 1, sub 2, sub 3
 * (region table), sub 0xC, EMIMPU setup, sub 8, sub 6 (release).
 * Returns 0 or a negative errno. Fails loudly.
 *
 * Image placement is inferred from the trace (see the comment at
 * MD_MD1ROM_ADDR), not proven from the md1rom CHECK_HEADER. If
 * the modem does not come up, the placement is the first suspect.
 */
int loki_fw_load_modem(const char *slot);

/*
 * loki_fw_load_all - load all stock firmware, in stock LK order.
 *
 * SCP, SPM, DPM, modem, then the late EMIMPU calls. Slot is the
 * letter ("a" or "b"), as in bootmeth_android.c priv->slot. The
 * consys carveouts are DT fixup and run later, in ft_board_setup.
 * Returns 0 or a negative errno. Fails loudly on the first error:
 * the kernel expects this firmware running, so the boot must not
 * continue without it. Only called from the Android boot path.
 */
int loki_fw_load_all(const char *slot);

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
