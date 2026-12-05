/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Configuration header for MediaTek MT6789 (Advan X1).
 */

#ifndef __MT6789_H
#define __MT6789_H

#include <linux/sizes.h>

/* Early stack/GD inside clean mid-DRAM staging region */
#define CFG_SYS_INIT_RAM_ADDR		0x60000000
#define CFG_SYS_INIT_RAM_SIZE		SZ_2M

/*
 * Non-overlapping ARM64 staging coordinates inside 0x60000000..0x6D000000
 * (Fastboot buffer sits separately at 0x52000000..0x59FFFFFF; U-Boot
 * relocated heap/stack sits above ~0x6DD00000):
 *   - kernel_addr_r      : 0x61000000 (80 MiB headroom for Image + BSS)
 *   - kernel_comp_addr_r : 0x66000000 (32 MiB compressed kernel scratch)
 *   - fit_addr_r         : 0x68000000 (48 MiB FIT staging buffer)
 *   - ramdisk_addr_r     : 0x6B000000 (32 MiB loose initrd staging)
 *   - fdt_high/initrd_hi : 0x6D000000 (cleanly below relocated U-Boot)
 *
 * Boot menu, top entry: Boot Android, like og Loki.
 *
 * Og Loki booted Android by returning to stock LK, and stock
 * LK booted Android from the active slot, with firmware,
 * AVB, and slot_suffix. U-Boot cannot return to the LK
 * instance that called it, so the U-Boot-native equivalent
 * is bootmeth_android: read boot_a/boot_b, vendor_boot,
 * misc/BCB, pick the active slot, set androidboot.slot_suffix,
 * and boot the Android boot.img v4.
 *
 * Limitation, not hidden: upstream bootmeth_android only
 * works on MMC bootdevs, bootflow_iter_check_mmc(), and
 * bcb_find_partition_and_load("mmc", ...). Advan uses UFS
 * on SCSI, not MMC. Until that check is reworked for
 * SCSI/UFS, this entry will skip UFS and fall back to
 * script/extlinux. That rework, or chainloading stock LK
 * from lk_a/lk_b, is the next step. Do not claim this
 * entry boots Android until it is tested on the phone.
 *
 * Slot, in the menu: the menu shows the active slot, from the
 * misc BCB, before the menu appears. menucmd runs
 * `bcb ab_select android_slot scsi 2#misc --no-dec` first, which
 * prints "ANDROID: Booting slot: b" and sets android_slot.
 * misc is looked up by name, `2#misc`: device 2, partition
 * named "misc". The name lookup uses `#`, not `:`. `2:misc`
 * does not work. Partition 2 is misc, so `2:2` also finds
 * it, but the name is the right way to say it. The BCB read
 * failed before the block alignment fix, because the 32
 * bytes at offset 2048 are in the middle of a 4096-byte
 * block. That is fixed in boot/android_ab.c. --no-dec means
 * it does not decrement tries. "Switch Slot", above Reboot,
 * toggles _a <-> _b, like original Loki's
 * ACTION_SWITCH_SLOT:
 * `bcb ab_switch android_slot scsi 2#misc`, which writes the
 * new slot into the BCB, then shows the menu again. It does
 * not boot, it only changes the slot. The stub, in
 * loki/stub/storage.c, reads the same BCB itself, with
 * bio_read, so it loads the lk partition for the actual
 * slot, not a guess.
 */
/*
 * Android boot load addresses, verified on the phone
 * 2026-12-06 with /proc/iomem and by reading boot_a
 * and vendor_boot_a directly. The boot image is v4,
 * GKI split: boot holds kernel + boot ramdisk, vendor
 * boot holds vendor ramdisk + DTB + bootconfig. The
 * kernel is gzip, the ramdisks are LZ4. There is no
 * MTK header on the kernel or ramdisk, so U-Boot does
 * not need MTK header stripping. loadaddr holds the
 * boot image, 0x4c000000, in System RAM
 * 48402000-506fffff. vendor_boot_comp_addr_r holds
 * vendor_boot for decompression, 0x50f00000, in System
 * RAM 50f00000-6fffffff. 0x50000000 was tried first
 * but it spans a reserved gap at 50700000-50efffff,
 * so it is not safe. Both sit below U-Boot at
 * 0x60000000 and clear of the kernel at 0x40000000
 * and the DTB at 0x47c80000.
 */
/* Loki Firmware menu entry command. When sec was built in
 * (CONFIG_LOKI_SEC), the entry toggles sec and shows its status
 * and ring. When sec was not built in, there is no sec command,
 * so the entry says so and returns to the menu. This must be a
 * separate macro: #ifdef cannot appear inside the
 * CFG_EXTRA_ENV_SETTINGS string continuation below. */
#ifdef CONFIG_LOKI_SEC
#define LOKI_FIRMWARE_MENU_CMD "sec toggle; sec status; sec ring 16; "
#else
#define LOKI_FIRMWARE_MENU_CMD "echo Loki sec is not built in (CONFIG_LOKI_SEC is not set); "
#endif

#define CFG_EXTRA_ENV_SETTINGS \
	"stdin=serial,button-kbd\0" \
	"stdout=serial,vidconsole\0" \
	"stderr=serial,vidconsole\0" \
	"fdt_high=0x6d000000\0" \
	"initrd_high=0x6d000000\0" \
	"scriptaddr=0x60300000\0" \
	"pxefile_addr_r=0x60380000\0" \
	"fdt_addr_r=0x60400000\0" \
	"fdtoverlay_addr_r=0x60500000\0" \
	"kernel_addr_r=0x61000000\0" \
	"kernel_comp_addr_r=0x66000000\0" \
	"kernel_comp_size=0x02000000\0" \
	"fit_addr_r=0x68000000\0" \
	"ramdisk_addr_r=0x6b000000\0" \
	"loadaddr=0x4c000000\0" \
	"vendor_boot_comp_addr_r=0x50f00000\0" \
	"dtbo_addr_r=0x53000000\0" \
	"menucmd=bcb ab_select android_slot scsi 2#misc --no-dec; bootmenu -1\0" \
	"bootmenu_0=Boot Android=" \
		"bootmeth order android; " \
		"bootflow scan -lb; pause; run menucmd\0" \
	"bootmenu_1=Boot Mainline=" \
		"bootmeth order script extlinux; " \
		"bootflow scan -lb; pause; run menucmd\0" \
	"bootmenu_2=Boot UEFI=" \
		"bootmeth order efi efi_mgr; " \
		"bootflow scan -lb; pause; run menucmd\0" \
	"bootmenu_3=Loki Firmware=" \
		LOKI_FIRMWARE_MENU_CMD \
		"pause; run menucmd\0" \
	"bootmenu_4=USB Fastboot Mode=" \
		"echo Starting USB Fastboot (scsi 2)...; " \
		"fastboot usb 0; pause; run menucmd\0" \
	"bootmenu_5=USB Serial Console=" \
		"setenv stdin serial,button-kbd,usbacm; " \
		"setenv stdout serial,vidconsole,usbacm; " \
		"setenv stderr serial,vidconsole,usbacm; " \
		"echo USB CDC-ACM console active (run menucmd to return)\0" \
	"bootmenu_6=Switch Slot=" \
		"bcb ab_switch android_slot scsi 2#misc; pause; run menucmd\0" \
	"bootmenu_7=Reboot=reset\0" \
	"bootmenu_8=Power Off=poweroff\0" \
	"bootmenu_delay=-1\0"

#endif /* __MT6789_H */
