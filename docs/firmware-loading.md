# Firmware loading — Advan X1 (MT6789)

Status: investigation + hardware-proven SMC trace. Nothing
implemented in U-Boot yet. This is what stock LK loads,
and what U-Boot must reproduce, for firmware loading on
the Advan X1.

Source: stock LK disassembly, `lk.bin`, traced 2026-12-06.
All VAs are `0xFFFF000050F…` (LK base `0xFFFF000050F00000`).
Proven means verified in the disassembly. Unproven means
stated as such.

Hardware-proven: Loki sec SMC tracer, old Loki EL3 hook,
dumped on the phone 2026-12-06, early ring 141 records.
The SCP, SPM, and modem SMCs below are now proven on
hardware, with exact args and addresses. See
"Hardware-proven SMC trace (2026-12-06)".

See `docs/boot-sequence.md` for where firmware loading
fits in the boot sequence (`io_task_start`, stage 4).
See `docs/loki-sec-design.md` for the SMC tracer.

## Overview

LK loads firmware in `io_task_start`, ten stages, in order.
Four are real. Six are stubs (no-ops). There is no `load
sspm` and no `load mcupm` stage.

The four real loads are: SCP, SPM, DPM, modem. Failure
of any of them aborts boot. U-Boot must reproduce all four.

Consys is not a firmware load. LK loads no WiFi/BT
firmware. What LK does for consys is reserve memory and
write it into the DT, so the kernel's conninfra/WMT
driver can use it. The kernel loads the WiFi/BT firmware
later.

## Shared loader helper

All real loaders use `0x50F5BAAC(partition_name,
image_name, dest, max_size)` → loaded size or negative
error. It resolves the partition, reads the first 512
bytes, checks a container magic, then extracts the named
sub-image.

Container magics: DT header `0xD7B7AB1E` (first word
byte-reversed) or mkimg header `0x58881688`. Format: a
MediaTek mkimg container holding named sub-images. The
exact container layout was not fully decoded.

U-Boot must reproduce this helper to load SCP, SPM,
DPM, and modem images from their partitions.

SMC wrapper: `0x50F1431C` (`smc #0x0`). All SMCs below
go through it.

## SCP — IMPORTANT

- Loader: `0x50F26FC4`, via wrapper `0x50F5DE58`.
- Partition: `scp`. Images: `tinysys-scp-RV55_A` and
  `tinysys-scp-RV55_A_dram`, 2 MB max each.
- Load address: reserved DRAM mblock (`SCP-reserved`,
  mapped by `vmm_alloc_physical`). Then the first 8 KB
  of the RV55_A image are copied to SCP SRAM at
  `0xFFFF10500000`, and words at +4…+28 are overwritten
  with addresses, sizes, and flags.
- Start: SMC `0xC200040F` with sub-commands 1, 3, 4, 5,
  plus direct register writes at `0xFFFF107A5080`. The
  meaning of each SMC sub-command is unproven. ATF-side
  behavior is not visible in LK.
- Hardware-proven SMC sequence (early ring, 2026-12-06,
  times in seconds from boot):
  - SEQ 62, t=6.7526: sub 2, a=(0x2, 0xBF800000,
    0x600000, 0x0). SCP DRAM base `0xBF800000`, size
    6 MiB.
  - SEQ 63, t=6.7740: sub 1, a=(0x1, 0xBFA00000,
    0x43040, 0x0). Base `0xBFA00000`, size `0x43040`.
  - SEQ 64, t=6.7740: sub 3, a=(0x3, 0x0, 0x0, 0x0).
  - SEQ 65, t=6.7740: sub 4, a=(0x4, 0x0, 0x0, 0x0).
  - SEQ 66, t=6.7740: sub 5, a=(0x5, 0x0, 0x0, 0x0).
  - SEQ 69, t=6.7746: sub 0, a=(0x0, 0x8F000000,
    0x7A0000, 0x0). SCP shared RAM base `0x8F000000`,
    size `0x7A0000`.
  - Order on hardware is sub 2, sub 1, sub 3, sub 4,
    sub 5, then EMIMPU setup, then sub 0. All return
    r=(0x0, 0x0).
  - EMIMPU `0x82000415` calls run between the SCP subs
    and after sub 0 (SEQ 67-68, 70-71).
- Gating: reads DT node `mediatek,scp`, props
  `scp_sramSize` and `scpctl`. If `scpctl` is 0, SCP is
  held in reset (writes 1 to `0xFFFF10730004` /
  `0xFFFF10740004`) and the loader returns -16 without
  loading.
- After load: reserves SCP shared RAM (SMC sub 0, size
  `0x7A0000`) and does an EMI MPU setup.
- Why important: normal boot path, failure aborts boot,
  and the SCP runs the sensor/audio/low-power firmware
  the kernel expects.
- U-Boot must reproduce: reserve/map SCP DRAM, load both
  images from partition `scp`, copy 8 KB to
  `0xFFFF10500000`, write the info words, issue the
  `0xC200040F` SMC sequence. Exact sub-command semantics
  still need ATF-side confirmation.

## SPM — IMPORTANT

- Loader: `0x50F2ADB8`.
- Partition: `spmfw`. Image: `spmfw`, 64 KB max.
- Load address: 64 KB mblock reserved below `0x78000000`,
  named `SPM-reserved`, mapped as `vm-SPM-reserved`.
  Image is cache-cleaned after load. Magic checked as
  `SPM2`/`SPM3`. Version string is extracted and written
  into the DT as `spmfw_version`.
- Start: SMC `0x82000410(0xDA065731, 1, base, 0x10000)`
  to ATF. No SPM SRAM address appears in LK. What ATF
  does with this SMC is unproven.
- Hardware-proven (early ring, 2026-12-06): SEQ 72,
  t=6.7773: `0x82000410` a=(0xDA065731, 0x1, 0x77FF0000,
  0x10000), r=(0x0, 0x0). Base `0x77FF0000`, below
  `0x78000000`, size 64 KiB. This matches the LK
  trace exactly.
- Why important: normal boot path, failure aborts boot,
  and SPM is the system power-management firmware
  (sleep/wake).
- U-Boot must reproduce: load `spmfw` from partition
  `spmfw` into a 64 KB reserved region, issue SMC
  `0x82000410(0xDA065731, 1, base, 0x10000)`.
- Correction: `0x50F2AC40` is NOT the SPM loader. It is
  the AEE/SPM-SRAM dump callback. `0x50F2B048` is the
  spmfw version-string extractor, not a loader.

## DPM — IMPORTANT

- Loader: `0x50F15C68`.
- Partition: `dpm`. Images: `dpmpm` and `dpmdm`, 32 KB
  max each.
- Load address: 64 KB reserved DRAM (`DPM-reserved`,
  mapped as `vm-DPM-reserved`). SRAM is powered up first
  (`wake_dpm_sram_up`: sets bit `0x10` in
  `0xFFFF100063BC`, waits for bit 4, sets bit 1, clears
  bit 0). Then `dpmpm` is copied to `0xFFFF10900000`
  and `dpmdm` to `0xFFFF10920000`.
  `0xFFFF10946004`/`+8` are cleared.
- Start: set bit 0 of `0xFFFF10940000`. Direct register
  poke, not an ATF handoff. U-Boot can reproduce it
  exactly.
- Why important: normal boot path, fatal on error, and
  nothing in LK suggests it is optional or debug-only.
  The debug-only DPM code is the separate `dpmpt` xfile
  dump path. Its precise runtime role (power-management
  MCU) is unproven from LK alone.

## Modem — IMPORTANT

- Loader: `platform_load_modem` `0x50F1C724`, via
  `load_soc_modem_image_only` `0x50F1C908`,
  `load_image_by_name` `0x50F1CE18`, partition helper
  `0x50F5BAAC`.
- Partition: `md1img` (one partition, three sub-images).
  Sub-images from the `.data` table at `0x50F810F0`:
  `md1rom`, `md1dsp`, `md1drdi`. There is no separate
  `modem` or `dsp` partition. Whether the `_a`/`_b`
  suffix is applied to `md1img` in this path is unproven
  (the `md1img_a` string and `get_suffix` usage are in
  a different loader at `0x50F26E44`).
- Load address: no fixed immediate. Images go into a
  runtime-reserved 512 MiB region named `md_mem_usage`
  (size `0x20000000`). The VA/PA are chosen at runtime
  by the mblock allocator and only appear in the boot log.
- Hardware-proven (early ring, 2026-12-06, SEQ 73-111,
  t=6.8697-6.8726):
  - SEQ 73: sub 1, a=(0x1, 0xDC000000, 0x0, 0x0).
    Modem region base `0xDC000000`.
  - SEQ 74: sub 2, a=(0x2, 0xDC000000, 0x0, 0x0).
  - SEQ 75-86: sub 3, with region addresses
    `0x8E000000`, `0x90000000`, `0x92000000`,
    `0x94000000`, `0x96000000`, `0x98000000`,
    `0x9A000000`, `0x9C000000`, `0x8C000000`. These
    are the modem sub-image regions (md1rom, md1dsp,
    md1drdi, and the AP-MD shared memory).
  - SEQ 87: sub 0xC, a=(0xC, 0x0, 0x8E810000, 0x0).
  - SEQ 110: sub 8, a=(0x8, 0x0, 0x0, 0x0).
  - SEQ 111: sub 6, a=(0x6, 0x1, 0x0, 0x0). The modem
    release/start. This matches the LK trace:
    `ccci_let_md_go`, SMC `0xC200040B` with args 6, 1.
  - EMIMPU `0x82000415` calls run after the modem subs
    (SEQ 88-109), setting up the modem regions.
- Start: MPU region setup, then `ccci_md_power_on`
  `0x50F5E390` (SPM/MTCMOS writes at
  `0xFFFF000010006000`/`8`), then `ccci_let_md_go`
  `0x50F1EC70` (SMC `0xC200040B` with args 6, 1). That
  SMC is the actual release/start of the modem.
- Format: two layers. Partition container (DT hdr
  `0xD7B7AB1E` or mkimg hdr `0x58881688`, size at offset
  +4). Modem check-header `CHECK_HEADER` v1/v3/v6
  (magic, header_verno, product_ver, image_type,
  mem_size, md_img_size, ap_md_smem_size, dsp/armv7/
  drdi offsets and sizes, region table, rpc_sec_mem_addr,
  domain_attr).
- Why important: normal boot path, failure is fatal
  (assert), and without it the kernel CCCI driver has no
  modem firmware running, so there is no cellular radio
  and no mobile internet.
- Correction: `0x50F056F0` is NOT the modem loader. It
  is `fastboot_entry`. It calls
  `platform_load_modem(NULL, 99)` once, as a version
  probe to publish the `version-baseband` fastboot
  variable. It runs only when boot mode is 99 (fastboot).
  Its 64 MiB `malloc` is the fastboot download buffer,
  not a modem load address. `0x50F056F0` itself is
  irrelevant to normal cellular operation.

## Consys (WiFi/BT/GPS) — IMPORTANT as a memory/FDT handoff, NOT a firmware loader

- `consys_init` `0x50F342F8`, an FDT hook (table entry
  at `0x50F993C8`, name `consys_init`). It takes the
  kernel FDT in `x0`.
- What it does: (a) one MMIO set-bit on entry:
  `[0xFFFF10007018] |= 0x88001000`. (b) WMT part: reads
  `/soc/consys` `emi-size` / `emi-alignment` /
  `emi-max-addr` from the kernel DT, `mblock_alloc` →
  `consys_emi_reserved`, writes the base back as
  `emi-addr` under `/soc/consys`, EMI MPU protection
  region 27. (c) WiFi part: reads `/soc/wifi` (fallback
  `/wifi`) the same three props, `mblock_alloc` →
  `shared-dma-pool_wifi-reserve-memory_dma`,
  pre-allocates a phandle for the WiFi reserved-memory
  node, EMI MPU region 18. (d) Reports a `consys_size`
  value to the modem via CCCI tags
  (`ccci_get_consys_size` `0x50F19424`). That is a modem
  shared-memory size, not firmware.
- What it does NOT do (proven by absence): no firmware /
  partition load, no `consys` partition name, no WMT
  firmware filename, no writes to the WiFi/BT core. LK
  loads no consys firmware. The WiFi/BT firmware is
  loaded later by the kernel.
- Why important: the mechanism is exactly the carveout
  the kernel's conninfra/WMT driver needs. The firmware
  the kernel later loads must execute from and DMA into
  reserved EMI that the kernel must not allocate, and the
  kernel finds that memory through the `emi-addr`
  property and the reserved-memory phandle LK creates.
- Caveat: whether the kernel hard-fails, falls back, or
  merely misbehaves without it is unproven from `lk.bin`
  alone.
- Correction: there is no bare `consys` string in
  `lk.bin`. `0x50F7DACF` is the start of `consys_size`.
  Likewise `md1` is the start of `md1img`.
- Early platform init also touches the `0x10007000`
  block (wrapper `0x50F342D0`, called from `bootstrap2`
  → `0x50F0275C`).

## CCU, APU, APUSYS_RV, ADSP, GPUEB, VCP — IRRELEVANT (stubs)

All six are compiled as `mov w0, wzr; ret` in this LK
build. They return success without doing anything. LK
itself does not load them, so U-Boot does not need to
either. No partition, no load address, no start method
exists for them in this binary.

## MCUPM — IRRELEVANT as a U-Boot task

- No loader in LK. The MCUPM strings
  (`tinysys-mcupm-RV33_A`, `MCUPM vmm_alloc_physical
  failed`, `mcupm load from partition failed`,
  `vm-MCUPM-reserved`) have zero `adrp`+`add` references,
  zero 8-byte pointers, and no `0x50F5BAAC` call site
  loads any MCUPM image. The partition name `mcupmfw`
  exists only in a name table (a secure-boot partition
  list), unreferenced by code.
- The only MCUPM code in LK is the AEE coredump callback
  `0x50F190A0` (registered as `SYS_MCUPM_COREDUMP`). It
  reads a region that must already exist. It loads
  nothing and starts nothing. It runs only on crash.
- Who loads MCUPM (preloader, ATF, or kernel) is
  unproven. The coredump reader implies the firmware is
  already running by the time LK runs, which is
  consistent with an earlier-stage loader, but that is
  inference, not proof.

## SSPM — IRRELEVANT as a load; DT fixup may still matter

- No loader in LK. The SSPM loader strings
  (`tinysys-sspm`, `sspm load failed`, `sspm partition
  missing`, `sspm .cpm is oversize`) have zero references
  and zero pointers. The loader function is not in
  `lk.bin`. The strings are dead.
- What SSPM code does exist: (1) `sspm_set_fdt`
  `0x50F2B6EC`, an FDT hook that reads DT node
  `mediatek,sspm` / prop `sspm_res_ram_size`,
  reserves/mirrors an AP-shared region (`sspm_ap-shared`),
  enables EMI MPU, and writes DT prop
  `sspm_res_ram_start`. This is DT fixup for the kernel,
  not firmware loading. (2) AEE expdb dump callbacks
  (`SYS_SSPM_XFILE`, `SYS_SSPM_LAST_LOG`,
  `SYS_SSPM_DATA`, `SYS_SSPM_COREDUMP`). Crash-only.
- Who loads SSPM is unproven. If U-Boot replaces LK's
  DT handoff, the `sspm_set_fdt` reservation and
  `sspm_res_ram_start` property may need an equivalent,
  but that is a DT issue, not a firmware-load issue.

## What U-Boot must implement, and what it can skip

**Must implement (IMPORTANT):**
1. SCP load — partition `scp`, images
   `tinysys-scp-RV55_A` + `tinysys-scp-RV55_A_dram`,
   reserved DRAM, 8 KB to SRAM `0xFFFF10500000`, SMC
   `0xC200040F` subs 1/3/4/5.
2. SPM load — partition `spmfw`, image `spmfw`, 64 KB
   reserved DRAM below `0x78000000`, SMC
   `0x82000410(0xDA065731, 1, base, 0x10000)`.
3. DPM load — partition `dpm`, images `dpmpm` + `dpmdm`,
   reserved DRAM, SRAM power-up `0xFFFF100063BC`,
   copies to `0xFFFF10900000`/`0xFFFF10920000`, start
   bit 0 of `0xFFFF10940000`.
4. Modem load — partition `md1img`, sub-images
   `md1rom`/`md1dsp`/`md1drdi`, 512 MiB `md_mem_usage`
   region, MPU setup, MTCMOS power-on, SMC `0xC200040B`.
5. Consys carveouts — reserve `consys_emi_reserved` and
   `shared-dma-pool_wifi-reserve-memory_dma` from the
   kernel DT props, write `emi-addr`, EMI MPU regions
   27/18, MMIO `[0xFFFF10007018] |= 0x88001000`.
6. Shared loader helper — replicate `0x50F5BAAC`:
   partition resolve, 512-byte header, container magic
   check, named sub-image extraction.
7. Possibly `sspm_set_fdt` equivalent — shared-RAM
   reservation + `sspm_res_ram_start` DT property (DT
   issue, not a load; needs a decision).

**Can skip (IRRELEVANT):**
- CCU, APU, APUSYS_RV, ADSP, GPUEB, VCP loads — LK itself
  stubs them.
- MCUPM load and SSPM load — no loader exists in LK.
- Fastboot modem probe (`0x50F056F0`) — fastboot-only,
  version probe only.
- AEE crash-dump callbacks — crash-only.
- TEE load — BL2's job, not LK's.

## Hardware-proven SMC trace (2026-12-06)

Source: Loki sec SMC tracer, old Loki EL3 hook, dumped
on the phone. Early ring 141 records, continuous ring
5701 records. File: `smcdump_0_c8t8.txt` (user upload).

Early ring, LK stage, all NS (normal world), CPU 0,
times 6.24s to 7.24s from boot:

- SHA256 `0xC200010D/E/F`, many calls, 6.24s-6.71s.
  AVB verification of boot images.
- Root of Trust `0xC2000120`, SEQ 51-55, 6.7128s. One
  returns r=(0xFFFFFFFFFFFFFFFC, 0x0), which looks like
  an error, -4. It did not stop the boot. Android booted.
  Unexplained, worth understanding later.
- SCP `0xC200040F`, SEQ 62-66, 69. See SCP section.
- EMIMPU `0x82000415`, SEQ 67-68, 70-71, 88-109,
  132-137. EMI MPU region setup for SCP, modem, and
  other regions.
- SPM `0x82000410`, SEQ 72. See SPM section.
- Modem `0xC200040B`, SEQ 73-111. See Modem section.
- GET_RND `0xC2000110`, SEQ 112-125, 7.07s. Random
  number generation.
- UFS `0xC200040D`, SEQ 138-139, 7.2364s-7.2371s.
  Subs 0x10 and 2.
- DAPC `0x82000101`, SEQ 140, 7.2434s. DAPC init.

Continuous ring, OS stage, both NS and SEC records:
TOS (Trustonic TEE) `MC_SMC_S_DONE`, `MC_SMC_N_SIQ`,
`MC_SMC_N_YIELD`, `TOS_YIELD`, `TBASE_SMC_FASTCALL_FIQFORWARD_CONFIG`,
`MTK_SIP_TEE_STATIC_SECMEM_GET`, and UFS kernel
`0xC2000276` `MTK_SIP_KERNEL_UFS_CONTROL` sub 8.

DPM does not appear in the trace. The LK trace says
DPM loads via direct register writes, not SMCs, so it
would not appear here. That is expected, not a gap.

## Open/unproven items for the implementation phase

- Exact semantics of the SCP SMC `0xC200040F`
  sub-commands 1/3/4/5 and the modem SMC `0xC200040B` —
  ATF-side behavior, not visible in LK. The hardware
  args are now known (see above), but what ATF does
  with each sub-command is still unproven.
- What ATF does with SPM SMC `0x82000410` — no SPM SRAM
  address appears in LK.
- Runtime addresses are allocator-chosen on stock LK,
  but the hardware values are now known from the trace
  and can be used as U-Boot reservation targets: SCP
  DRAM `0xBF800000` (6 MiB), SCP SRAM `0xBFA00000`
  (`0x43040`), SCP shared RAM `0x8F000000` (`0x7A0000`),
  SPM `0x77FF0000` (64 KiB), modem region `0xDC000000`.
  U-Boot must reserve equivalent regions. Whether to
  hardcode these hardware-proven addresses or allocate
  dynamically and use the same SMC args is a decision
  for the implementation.
  The fixed addresses that are proven: SCP SRAM
  `0xFFFF10500000`, DPM SRAM `0xFFFF10900000` /
  `0xFFFF10920000`, DPM control `0xFFFF10940000`, DPM
  SRAM power `0xFFFF100063BC`, modem MTCMOS
  `0xFFFF000010006000`/`8`, consys `0xFFFF10007018`,
  SCP regs `0xFFFF107A5080`, SPM region below
  `0x78000000`. Note LK's `0xFFFF…` prefix is its VA
  mapping; the physical addresses are the low parts.
- Whether the `_a`/`_b` suffix is applied to `md1img`
  in the `platform_load_modem` path.
- Whether the kernel hard-fails without the consys
  carveouts or the `sspm_res_ram_start` property.
- Who loads MCUPM and SSPM (preloader, ATF, or kernel).
- Exact position of `io_task_start` in the boot order
  relative to the `mt_boot` app, and the identity of
  boot mode 2 (the skip condition).

## Relationship to Loki sec

Loki sec's SMC tracer (see `docs/loki-sec-design.md`)
records every SMC that goes through BL31, with FID,
args, return, and timestamp. That is how we learn the
exact SMC semantics: by recording the SMCs that LK
issues on a working boot, and comparing them to the
SMCs that U-Boot issues. The tracer must capture the
early SMCs, which is why the new design reserves for
early and continuous tracing. The first hardware dump
(2026-12-06) proved this works: the early ring captured
SCP, SPM, and modem SMCs with exact args and addresses.

## Relationship to the kernel

Stock firmware (SCP, SPM, DPM, modem) is loaded by LK
before the kernel starts, and failure aborts boot. The
kernel expects that firmware to already be running.

Separately, the kernel loads some firmware itself via
`request_firmware()` (e.g., WiFi/BT firmware, which LK
does not load). The two are not the same. Do not
conflate LK's early firmware loading with the kernel's
`request_firmware()` loading.

The Loki Firmware menu entry is for Loki sec/hyp/init,
the custom Loki layers. It is NOT for stock firmware
(SCP, SPM, modem, consys). Stock firmware loading is
the work described in this doc.
