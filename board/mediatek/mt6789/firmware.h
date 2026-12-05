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

#endif /* __MT6789_FIRMWARE_H */
