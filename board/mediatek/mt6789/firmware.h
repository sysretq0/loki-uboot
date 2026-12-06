/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * board/mediatek/mt6789/firmware.h — Loki stock-firmware loading.
 *
 * Stock LK loads firmware before the kernel starts: SCP, SPM, DPM,
 * modem (see docs/firmware-loading.md). U-Boot must reproduce those
 * loads when it boots a kernel, Android or mainline, before the
 * kernel starts.
 *
 * The loads are split in two phases because of the exception
 * level. U-Boot runs at EL2, but the firmware SMCs only accept
 * EL1h. The EL2 phase (loki_fw_load_all) reads the images from
 * their partitions into DRAM or heap staging, and does the
 * register pokes that do not touch the SCP. The EL1h phase
 * (loki_fw_start) issues the SMCs, from the EL1 trampoline,
 * after the EL drop and before the kernel entry. The kernel is
 * booted at EL1 (see CONFIG_ARMV8_SWITCH_TO_EL1), so it cannot
 * load the firmware either; U-Boot must do it, after the drop.
 *
 * SCP is split further. Stock LK issues sub 2 on the pristine
 * SCP DRAM region, before any byte is written to it, and ATF
 * returns -1 if the region already holds data. So the EL2
 * phase only stages the SCP images in heap buffers. The EL1h
 * phase issues sub 2 first, then copies staging to DRAM and
 * SRAM and runs the rest of the SCP sequence. SPM and the
 * modem are loaded directly to their DRAM regions at EL2, as
 * stock LK does (stock copies them there before their SMCs).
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
 * loki_fw_load_scp - EL2 phase: stage the SCP (tinysys) firmware.
 *
 * Loads tinysys-scp-RV55_A and tinysys-scp-RV55_A_dram from the
 * slotted `scp` partition (slot is "a" or "b") into heap staging
 * buffers and flushes them to DRAM. It touches nothing in the
 * SCP DRAM, SRAM, or SCP registers: stock LK issues sub 2 on
 * the pristine region, and ATF returns -1 if the region already
 * holds data. The copies and the rest of the SCP sequence run
 * in the EL1h phase, after sub 2. Returns 0 or a negative
 * errno. Fails loudly.
 */
int loki_fw_load_scp(const char *slot);

/*
 * loki_fw_load_spm - EL2 phase: load the SPM firmware.
 *
 * Loads spmfw from the slotted `spmfw` partition (slot is "a" or
 * "b") into the 64 KiB reserved region at 0x77FF0000, checks the
 * SPM2/SPM3 magic, cache-cleans, and extracts the version string.
 * No SMC; it runs in the EL1h phase. Returns 0 or a negative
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
 * No SMCs; they run in the EL1h phase. Returns 0 or a negative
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
 * from the bootm flow, before the EL drop, for both Android
 * and mainline boots.
 */
int loki_fw_load_all(const char *slot);

/*
 * loki_fw_start - EL1h phase: start all the firmware.
 *
 * Runs at EL1h, after the EL drop, with the MMU off, from the
 * EL1 trampoline. The SMCs only accept EL1h; ATF rejects them
 * from EL2. Order is the hardware-proven order: SCP, SPM,
 * modem, late EMIMPU. The loads must have finished first, in
 * loki_fw_load_all. SCP does more than SMCs here: sub 2 runs
 * first on the pristine region, then the staged images are
 * copied to DRAM and SRAM and the rest of the SCP sequence
 * runs. Returns 0 or a negative errno. Fails loudly. The
 * trampoline cannot return to EL2, so the boot must not
 * continue on failure.
 */
int loki_fw_start(void);

/*
 * loki_fw_kernel_ep - real kernel entry, for the EL1 trampoline.
 *
 * Set by loki_fw_el1_entry before the EL drop. The trampoline
 * jumps to it after the EL1h SMC phase, with x0 = FDT.
 */
extern u64 loki_fw_kernel_ep;

/*
 * loki_fw_el1_trampoline - EL1h firmware start, then boot the
 * kernel. Assembly, in fw_trampoline.S.
 *
 * Entered at EL1h from armv8_switch_to_el1, with x0 = FDT.
 * Calls loki_fw_start, then jumps to loki_fw_kernel_ep with
 * x0 = FDT, x1-x3 = 0. If loki_fw_start fails, hangs; there is
 * no EL2 to return to.
 */
void loki_fw_el1_trampoline(void);

/*
 * loki_fw_boot_load - bootm hook, EL2 load phase.
 *
 * Called from do_bootm_linux before boot_jump_linux, for every
 * real Linux boot (Android and mainline), not for FAKE_GO dry
 * runs. Reads the slot from the android_slot env var and runs
 * loki_fw_load_all. Returns 0 or a negative errno. A missing
 * slot env var skips the loads with a warning. Sets the loaded
 * flag on success, so the trampoline knows to run the SMCs.
 */
int loki_fw_boot_load(void);

/*
 * loki_fw_bringup - load and start all stock firmware for `slot` ("a" or "b")
 * directly from U-Boot (EL2), unlocking BL31's LK-stage SMC gate via the
 * Loki EL3 hook, then re-locking it and flushing diagnostics to expdb.
 */
int loki_fw_bringup(const char *slot);

/*
 * loki_fw_el1_entry - bootm hook, EL1 entry selection.
 *
 * Called from switch_to_el1, at EL2, before the EL drop.
 * Returns the entry point for armv8_switch_to_el1: the
 * trampoline if the loads ran, the kernel entry directly if
 * they did not. Stashes the kernel entry in loki_fw_kernel_ep
 * when returning the trampoline.
 */
void *loki_fw_el1_entry(void *fdt, void *kernel_ep);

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
