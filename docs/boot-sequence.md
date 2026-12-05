# Stock LK boot sequence — Advan X1 (MT6789)

Status: investigation only. Nothing committed to a build.
Source: stock LK disassembly, `lk.bin`, traced 2026-12-06.
All VAs are `0xFFFF000050F…` (LK base `0xFFFF000050F00000`).
Proven means verified in the disassembly. Unproven means
stated as such.

## Overview

LK boots in this order:

1. Entry, EL setup, MMU on.
2. `kmain`, memory-map setup, platform init.
3. `target_init` — empty, a single `ret`. This is the
   Loki hook point.
4. `io_task_start` — the firmware-load dispatch.
5. `mt_boot` app — slot select, boot-mode decision,
   fastboot or `boot_linux`.
6. `boot_linux` — loads the boot image, ramdisk, DTB/DTBO,
   AVB verification, bootconfig, then boots the kernel.
7. FDT hooks — fixups against the kernel DTB before the
   kernel boots.

## 1. Entry

- Entry `0x50F00000`. EL setup, MMU on.
- Calls `0x50F140C0`, `0x50F03720`, then `kmain`
  `0x50F048D8`.

## 2. `kmain` → init

- `kmain` `0x50F048D8` → init `0x50F049E4`.
- Memory-map setup (`0x50F047A4`, regions
  `0x70000`–`0xB0000`).
- Then platform init `0x50F024D0`.
- Then `target_init` `0x50F46378` — empty, a single `ret`.
  This is the Loki hook point. The stub hooks here.
- Then `0x50F04A64`.

## 3. Platform init `0x50F024D0`

- UFS init.
- DTB loader `0x50F03460` (loads `lk_main_dtb`
  subpartition and `dtbo`).
- Display init (`mt_disp_init`, `ddp_*` drivers, for
  the boot logo/menu).
- Clocks, power, PMIC.
- No firmware loading here.

## 4. `io_task_start` `0x50F0AE18` — the firmware dispatch

Source: `app/mt_boot/io_task.c`. It has no direct `bl`
caller. It is dispatched through LK's task/app table.
Its exact position relative to the `mt_boot` app is
unproven.

It runs ten stages, in order. Each is timed
(`"[PROFILE] ::: %s takes %d ms"`). Each failure aborts
boot (assert `app_load_X(fdt, b_mode) == NO_ERROR`).
If the boot-mode low byte is 2, a stage is skipped
(which mode 2 is, is unproven).

| # | Stage | Loader | Real or stub |
|---|---|---|---|
| 1 | load scp | `0x50F26FC4` via wrapper `0x50F5DE58` | Real |
| 2 | load ccu | `0x50F0362C` | **Stub** (`mov w0, wzr; ret`) |
| 3 | load spm | `0x50F2ADB8` | Real |
| 4 | load apu | `0x50F03634` | **Stub** |
| 5 | load apusys_rv | `0x50F0363C` | **Stub** |
| 6 | load dpm | `0x50F15C68` | Real |
| 7 | load modem | `platform_load_modem` `0x50F1C724` | Real |
| 8 | load adsp | `0x50F03644` | **Stub** |
| 9 | load gpueb | `0x50F0364C` | **Stub** |
| 10 | load vcp | `0x50F03654` | **Stub** |

Six of the ten loads are compiled as no-ops in this LK
build. There is no `load sspm` and no `load mcupm` stage.
After the loads, `io_task_start` does `tnve` and a
`mediatek,met_res_ram` reservation.

See `docs/firmware-loading.md` for the full detail of
each stage.

## 5. `mt_boot` app `0x50F0C3D8`

Source: `app/mt_boot/mt_boot.c`.

- Calls `get_suffix` `0x50F14690` (active slot, by BCB
  priority).
- Calls `mt_boot_init` `0x50F46698` twice (hardware init,
  misc read).
- Boot-mode decision `0x50F09D14` (calls `detect_key`
  `0x50F5B940`, `boot_menu` `0x50F0A1B8`).
- If mode is 99 (fastboot), runs `fastboot_entry`
  `0x50F056F0`.
- Reads `proinfo` and `misc` via `bio_open_by_label` /
  `bio_read`.
- Then `boot_linux` `0x50F0B824`.

## 6. `boot_linux` `0x50F0B824`

- Loads the boot image, ramdisk, DTB/DTBO, AVB
  verification, bootconfig.
- Then boots the kernel.

## 7. FDT hooks

Before the kernel boots, a hook table runs fixups
against the kernel DTB. Proven entries:

- `consys_init` `0x50F342F8` — reserves consys EMI
  and WiFi DMA memory, writes `emi-addr` into the DT.
  See `docs/firmware-loading.md`, Consys.
- `sspm_set_fdt` `0x50F2B6EC` — reserves SSPM shared
  RAM, writes `sspm_res_ram_start` into the DT. This
  is DT fixup for the kernel, not firmware loading.
- `set_fdt_firmware` — firmware-related DT fixup.
- `ccci_update_ap_md_smem_info_to_dt` — modem shared
  memory info into the DT.
- `memory_ssmr_fixup` — memory fixup.
- `set_fdt_atag_boot` — boot ATAG fixup.

The exact runner loop for this table is unproven.

## Other boot steps (not firmware loads)

- **TEE.** Loaded by BL2, not LK. LK only does sec-boot
  verification (`platform/mediatek/mt6789/sboot/sec/sec_boot.c`)
  and passes `mtee.base_addr` via FDT. U-Boot does not
  need to load TEE. It must not break the TEE reservation.
  The exact BL2 mechanism is unproven from `lk.bin`.
- **DTB/DTBO.** Loader `0x50F03460` reads `lk_main_dtb`
  and `dtbo`. U-Boot already does this.
- **Display.** `mt_disp_init` and the `ddp_*` drivers
  run in platform init for the boot logo/menu. U-Boot has
  its own display init (from the kernel details). Not a
  firmware load.
- **AVB.** `app/mt_boot/avb/load_vfy_boot.c` verifies the
  boot image. U-Boot does not verify (`CONFIG_AVB_VERIFY`
  is not set). Not a firmware load.
- **UFS.** Initialized in platform init. U-Boot already
  has UFS (works warm after LK). Not a firmware load.
- **AEE crash dumps.** Expdb callbacks
  (`SYS_SCP_DUMP.gz`, `SYS_SPM_DATA`, `SYS_SSPM_*`,
  `SYS_MCUPM_COREDUMP`, `SYS_DPM_XFILE`,
  `SYS_LAST_SPM_DATA`) run only on crash. Irrelevant
  for normal boot.

## Corrections to earlier identifications

- `0x50F056F0` is `fastboot_entry`, not the modem loader.
- `0x50F2AC40` is the AEE/SPM-SRAM dump callback, not the
  SPM loader. Real SPM loader is `0x50F2ADB8`.
- `0x50F0AD88` is `app_load_scp` (144 bytes).
  `io_task_start` starts at `0x50F0AE18`. An earlier
  "SCP loader 0xAD88, 1480 bytes, 78 calls" merged the two.
- No bare `consys` string exists in `lk.bin`.
  `0x50F7DACF` is the start of `consys_size`. Likewise
  `md1` is the start of `md1img`.

## Working files

- `/tmp/lk.bin` (667,424 bytes), `/tmp/lk.asm`
  (objdump disassembly), `/tmp/cg.pkl` (callgraph),
  `/tmp/fw_trace_notes.md` (working notes). All in
  `/tmp`, ephemeral. Regenerate `lk.bin` from
  `build/stock-lk.img` via `scripts/loki-tools/mkimg.py`
  `parse_container()` if gone.
- Ghidra project `/tmp/ghidra-lk2/stock-lk2.gpr`
  (analysis succeeded; the Python script failed because
  headless Ghidra had no PyGhidra — all analysis above
  was done with objdump + string xrefs, not Ghidra).
