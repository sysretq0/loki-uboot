/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * board/mediatek/mt6789/firmware.h — Loki stock-firmware loading.
 *
 * Stock LK loads firmware before the kernel starts: SCP, SPM, DPM,
 * modem (see docs/firmware-loading.md). U-Boot must reproduce those
 * loads when it boots a kernel, Android or mainline, before the
 * kernel starts.
 *
 * The loads are split in two phases. The load phase
 * (loki_fw_load_all) loads the images from their partitions
 * into DRAM, copies them to SRAM, and does the register
 * pokes. The SMC phase (loki_fw_start) issues only the SMCs.
 * Both phases run from EL2, in do_bootm_linux, after the
 * loads and before the EL drop and the kernel entry. The
 * kernel is booted at EL1 (see CONFIG_ARMV8_SWITCH_TO_EL1),
 * so it cannot load the firmware either; U-Boot must do it.
 *
 * EXPERIMENT: the SMC phase used to run from an EL1
 * trampoline after the EL drop, because the SMCs were
 * believed to only accept EL1h. The user tested that and
 * SCP sub 2 returned -1, so this experiment issues the SMCs
 * from EL2 instead. If ATF accepts them from EL2, the EL
 * drop was unnecessary for firmware loading. If they fail,
 * the boot aborts in do_bootm_linux with LOKI FW: log lines,
 * and the trampoline can be restored from git history (the
 * commit that added it, 3eb3b9b0131).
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
 * loki_fw_load_scp - EL2 phase: load the SCP (tinysys) firmware.
 *
 * Loads tinysys-scp-RV55_A and tinysys-scp-RV55_A_dram from the
 * slotted `scp` partition (slot is "a" or "b"), reserves the
 * 6 MiB DRAM at 0xBF800000, copies the first 8 KiB to SCP SRAM,
 * and writes the info words and the 0x107A5080 registers. No
 * SMCs; they run in the EL1h phase. Returns 0 or a negative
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
 * partition (slot is "a" or "b") into the modem region, and
 * does the MTCMOS power-on. No SMCs; they run in the EL1h
 * phase. Returns 0 or a negative errno. Fails loudly.
 *
 * Image placement is inferred from the trace (see the comment at
 * MD_MD1ROM_ADDR), not proven from the md1rom CHECK_HEADER. If
 * the modem does not come up, the placement is the first suspect.
 */
int loki_fw_load_modem(const char *slot);

/*
 * loki_fw_load_all - EL2 phase: load all stock firmware images.
 *
 * Loads the images from their partitions into DRAM, copies them
 * to SRAM where needed, and does the register pokes. No SMCs.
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
 * loki_fw_start - SMC phase: issue all the firmware SMCs.
 *
 * EXPERIMENT: runs from EL2, in do_bootm_linux, after
 * loki_fw_load_all and before the EL drop and the kernel
 * entry. Only SMCs, in the hardware-proven order: SCP, SPM,
 * modem, late EMIMPU. The loads must have finished first, in
 * loki_fw_load_all. Returns 0 or a negative errno. Fails
 * loudly; do_bootm_linux aborts the boot on failure.
 */
int loki_fw_start(void);

/*
 * loki_fw_kernel_ep - real kernel entry, for the EL1 trampoline.
 *
 * EXPERIMENT: currently unused. The trampoline is bypassed;
 * loki_fw_el1_entry returns the kernel entry directly and the
 * SMC phase runs from EL2. Kept so the trampoline can be
 * re-wired if the experiment fails; the next commit removes it
 * along with the trampoline files.
 */
extern u64 loki_fw_kernel_ep;

/*
 * loki_fw_el1_trampoline - EL1h firmware start, then boot the
 * kernel. Assembly, in fw_trampoline.S.
 *
 * EXPERIMENT: currently unused. The trampoline is bypassed;
 * the SMC phase runs from EL2 in loki_fw_boot_start. Kept so
 * it can be re-wired if the experiment fails; the next commit
 * removes it along with fw_trampoline.S.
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
 * flag on success, so loki_fw_boot_start knows to run the SMCs.
 */
int loki_fw_boot_load(void);

/*
 * loki_fw_boot_start - bootm hook, EL2 SMC phase (EXPERIMENT).
 *
 * Called from do_bootm_linux after loki_fw_boot_load, for
 * every real Linux boot (Android and mainline), not for FAKE_GO
 * dry runs. If the loads ran, issues the firmware SMCs from
 * EL2 via loki_fw_start. If the loads did not run, does
 * nothing. Returns 0 or a negative errno; a failure aborts
 * the boot in do_bootm_linux, before the kernel starts
 * without its firmware.
 */
int loki_fw_boot_start(void);

/*
 * loki_fw_el1_entry - bootm hook, EL1 entry selection.
 *
 * Called from switch_to_el1, at EL2, before the EL drop.
 * EXPERIMENT: always returns the kernel entry directly. The
 * SMC phase now runs from EL2 in loki_fw_boot_start, so the
 * EL1 trampoline has nothing to do. Kept so the trampoline
 * can be re-wired if the experiment fails; the next commit
 * removes it along with the trampoline files.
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
