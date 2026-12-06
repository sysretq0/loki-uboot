# Firmware loading — Advan X1 (MT6789)

Status: implemented in U-Boot (2026-12-06, branch `loki`).
`board/mediatek/mt6789/firmware.c` + `firmware.h`, wired into
`boot_android_normal()` in `boot/bootmeth_android.c`, DT fixups
in `ft_board_setup()`. Built and verified (pack + verify), not
flashed, not run on hardware. See "U-Boot implementation" below.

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
MediaTek mkimg container holding named sub-images.

Container layouts, decoded from the real partition images
(slot A, `build/firmware/`, 2026-12-06). All four are mkimg,
magic `0x58881688`, align 16, cert1/cert2 after each image.
Header: magic@0, dsize@4, name@8 (32 bytes), maddr@40,
ext magic `0x58891689`@48, hdr_size@52 (512), hdr_ver@56,
img_type@60, img_list_end@64, align@68, dsize_ext@72,
maddr_ext@76. Next offset = align_up(off + 512 + dsize,
align).

- `spmfw_a.img` (1 MiB): `spmfw` dsize 10403 (0x28a3),
  maddr 0xffffffff; `cert1` 1709; `cert2` 982, list_end=1.
- `scp_a.img` (6 MiB): `tinysys-scp-RV55_A` dsize 757973
  (0xb90d5); `cert1`; `cert2`; `tinysys-scp-RV55_A_dram`
  dsize 274496 (0x43040) — matches the SMC sub 1 size arg
  exactly; `cert1`; `cert2`, list_end=1.
- `dpm_a.img` (4 MiB): `dpmpm` dsize 15788 (0x3dac);
  `cert1`; `cert2`; `dpmdm` dsize 132 (0x84); `cert1`;
  `cert2`; `dpmpt` dsize 119376 (0x1d250, the debug-only
  xfile dump, not loaded in normal boot); `cert1`;
  `cert2`, list_end=1.
- `md1img_a.img` (200 MiB partition, 60 MiB fetched — the
  container walk completes inside the fetched range, ending
  at ~52.6 MiB): `md1rom` dsize 20868176 (0x13e6c50),
  img_type 0x1000000; `cert1md` 1753; `cert2`;
  `md1drdi` dsize 501088 (0x7a560); `cert1`; `cert2`;
  `md1dsp` dsize 6832412 (0x68411c); `cert1`; `cert2`;
  `md1_filter` 10018 and six more `md1_filter_*` (9634
  each, one 10018); `md1_emfilter` 2252;
  `md1_mddbmeta` 528382; `md1_mddbmetaodb` 359951;
  `md1_mddb` 15370253 (0xea880d); `md1_mdmlayout`
  8034424 (0x7a9878); `md1_file_map` 612, list_end=1.
  Only `md1rom`, `md1dsp`, `md1drdi` are loaded in normal
  boot. The filters, mddb, mdmlayout, and file_map are not.

U-Boot must reproduce this helper to load SCP, SPM,
DPM, and modem images from their partitions.

SMC wrapper: `0x50F1431C` (`smc #0x0`). All SMCs below
go through it.

## SCP — IMPORTANT

- Loader: `0x50F26FC4`, via wrapper `0x50F5DE58`.
- Partition: `scp`. Images: `tinysys-scp-RV55_A` and
  `tinysys-scp-RV55_A_dram`, 2 MB max each.
- Load address: reserved DRAM mblock (`SCP-reserved`,
  mapped by `vmm_alloc_physical`). LK zeroes the SRAM
  first (768 KiB, `scp_sramSize` 0xC0000), loads RV55_A
  to the DRAM base and the dram image to DRAM base +
  0x200000, duplicates the dram image at dram base +
  round_up(dram size, 1024) (purpose unproven, possibly
  the second hart — LK DTB says twohart = 1), then copies
  the first 8 KB of the RV55_A image to SCP SRAM at
  `0xFFFF10500000` and writes the info words below.
- Info words, offsets from the SRAM base, from the
  disassembly (LK 0x50F2779c onwards). The reset vector
  (JAL, 0x03c0006f) at +0 is left alone. Corrected
  2026-12-06: an earlier reading had these shifted by
  one word (starting at +0, scpctl at +40). The
  disassembly (`stp w8, w21, [x25]` with x25 = SRAM + 4)
  settles it — they start at +4, and scpctl is at +44.
  - +4: DRAM base `0xBF800000`
  - +8: SRAM copy size `0x2000` (8192)
  - +12: DRAM base + 0x2000 = `0xBF802000`
  - +16: RV55_A size (757973), clamped to scp_sramSize
  - +20: dram image base `0xBFA00000`
  - +24: dram image size `0x43040`
  - +28: dram end = dram base + round_up(dram size,
    1024) = `0xBFA3400`
  - +44: scpctl, 0 (no `scpctl` prop in the LK DTB node
    `/soc/scp@10500000`; `scp_sramSize` is 0xC0000,
    `status` is "okay", `core_nums` is 1)
- Start: SMC `0xC200040F` with sub-commands 1, 3, 4, 5,
  plus direct register writes at `0xFFFF107A5080`. The
  meaning of each SMC sub-command is unproven. ATF-side
  behavior is not visible in LK. The register writes run
  between sub 3 and sub 4 (after a `dsb`): `[0] =
  0x11111011`, `[+4] = 1`, `[+8] = 0`.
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
  - Order on hardware is sub 2, sub 1, sub 3, register
    writes, sub 4, sub 5, EMIMPU pair (SEQ 67-68), sub 0,
    EMIMPU pair (SEQ 70-71). All return r=(0x0, 0x0).
    The EMIMPU calls are interleaved: two before sub 0,
    two after. Args: (0, 0x600bf80, 0x100bfe0, 0xb6db6d),
    (0, 0x600bf80, 0xbfe0, 0xb6d168), then (0, 0x7008f00,
    0x1008f7a, 0xb6db6d), (0, 0x7008f00, 0x8f7a, 0xb6d168).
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
  `SPM2`/`SPM3`: LK compares (first_u32 >> 1) against
  0x29A82699, which accepts both (they differ only in
  the low bit). The image magic is `SPM3` (first 4 bytes
  `33 4d 50 53`, LE u32 `0x53504D33`). Version string is
  extracted and written into the DT as `spmfw_version`.
  This image's version is `pcm_suspend_moet_V14`, at
  image offset 0x2874. LK's extractor (0x50F2B048) walks
  the image's 64-byte records looking for an SPM2/SPM3
  section header; U-Boot scans for the `pcm_suspend`
  prefix instead and takes the printable run, which
  yields the same string for this image.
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
  mapped as `vm-DPM-reserved`). The reservation base is
  allocator-chosen in LK (mblock_alloc, 64 KiB, 4 KiB
  align, no max) and unknowable here. LK loads `dpmpm`
  to DRAM+0 and `dpmdm` to DRAM+0x8000. SRAM is powered
  up first (`wake_dpm_sram_up` 0x50F41FCC: sets bit
  `0x10` in `0xFFFF100063BC`, waits for bit 4, sets bit
  1, clears bit 0). Then `dpmpm` is copied to
  `0xFFFF10900000` and `dpmdm` to `0xFFFF10920000`.
  `0xFFFF10946004`/`+8` are cleared.
- Size bit in `0x10940000`, from the dpmpm size (LK
  0x50F15d9c onwards): if dpmpm is over 16 KiB, no bit;
  if over 8 KiB, set bit `0x10000000`; else set bit
  `0x20000000`. This image's dpmpm is 15788 bytes, so
  bit `0x10000000`.
- Start: set bit 0 of `0xFFFF10940000`. Direct register
  poke, not an ATF handoff. U-Boot can reproduce it
  exactly.
- U-Boot difference: LK stages the images in the
  reserved DPM DRAM mblock. The DRAM copy is redundant
  after the SRAM copy (the firmware runs from SRAM), so
  U-Boot stages in a heap buffer instead and needs no
  DRAM reservation.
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
  `md1rom` (type 1), `md1dsp` (type 2), `md1drdi`
  (type 4), all from partition `md1img`. There is no
  separate `modem` or `dsp` partition. The suffix is
  applied to the partition name: U-Boot loads from the
  active slot's partition (`md1img_a` on slot A), the
  same way it loads the boot image. How LK applies the
  suffix inside `0x50F5BAAC` is unproven, but the
  partition to read is the slotted one.
- Load address: no fixed immediate. Images go into a
  runtime-reserved 512 MiB region named `md_mem_usage`
  (size `0x20000000`). The VA/PA are chosen at runtime
  by the mblock allocator and only appear in the boot log.
  The hardware trace puts the region at `0x8C000000`
  (the lowest sub 3 region address) and the AP-MD shared
  memory at `0xDC000000`.
- Image placement (U-Boot, proven 2026-12-06 by the
  stock LK boot log `pl_lk_0_dqi0.txt` and the
  disassembly of `load_soc_modem_image_only` /
  `load_image_by_name`): stock LK loads the images
  into `md_mem_usage` at `0xDC000000`. md1rom at
  `0xDC000000` (offset 0), md1drdi at `0xE1400000`
  (offset 0x05400000), md1dsp at `0xE3200000`
  (offset 0x07200000). The offsets come from the
  md1rom CHECK_HEADER region table. The final mblock
  list confirms `md_mem_usage` fragments at
  `0xDC000000` (0x13F0000), `0xDDC00000`, `0xDE800000`,
  `0xE3200000` (0xE00000). The old placement (md1rom
  `0x8E000000`, md1dsp `0x90000000`, md1drdi
  `0x92000000`) was wrong: those are the CCCI
  shared-memory regions (`ap_md_nc_smem`
  `0x8E000000`, `ap_md_c_smem` `0x8C000000`),
  registered via sub 3, not image locations.
- Hardware-proven (early ring, 2026-12-06, SEQ 73-111,
  t=6.8697-6.8726):
  - SEQ 73: sub 1, a=(0x1, 0xDC000000, 0x0, 0x0).
    Modem region base `0xDC000000`.
  - SEQ 74: sub 2, a=(0x2, 0xDC000000, 0x0, 0x0).
    Returns r=(0x761d474, 0x791e077) — a nonzero handle,
    not an error. Do not fail on it.
  - SEQ 75-86: sub 3, with region addresses
    `0x8E000000`, `0x90000000`, `0x92000000`,
    `0x94000000`, `0x96000000`, `0x98000000`,
    `0x9A000000`, `0x9C000000`, then `0x8C000000`,
    `0x8E000000`, `0x90000000`, `0x92000000` again.
    Indices 0-7, then 4-7 again. The a4 arg is the
    region index. The second group re-registers indices
    4-7 at lower addresses; whether that is a second
    domain or an overwrite is unproven. U-Boot replays
    all twelve calls exactly.
  - SEQ 87: sub 0xC, a=(0xC, 0x0, 0x8E810000, 0x0).
  - SEQ 110: sub 8, a=(0x8, 0x0, 0x0, 0x0).
  - SEQ 111: sub 6, a=(0x6, 0x1, 0x0, 0x0). The modem
    release/start. This matches the LK trace:
    `ccci_let_md_go`, SMC `0xC200040B` with args 6, 1.
  - EMIMPU `0x82000415` calls run between sub 0xC and
    sub 8 (SEQ 88-109, 22 calls, 11 regions x 2), not
    after the modem subs. Each region gets two calls:
    the first with the 0x1000000 bit set in the size arg,
    the second without, and a different permission word.
    Full arg table is in `board/mediatek/mt6789/
    firmware.c` (`md_emimpu`).
  - The late EMIMPU calls (SEQ 132-137, 6 calls) run
    after the modem sequence. U-Boot replays them at the
    end of the firmware loads; their attribution is
    unproven.
- Start: MPU region setup, then `ccci_md_power_on`
  `0x50F5E390`, then `ccci_let_md_go`
  `0x50F1EC70` (SMC `0xC200040B` with args 6, 1). That
  SMC is the actual release/start of the modem.
  `ccci_md_power_on` writes `0x0B160001` to
  `0xFFFF10006000`, then sets bit `0x200000` in
  `0xFFFF10006008`. The full SMC sequence in
  `ccci_let_md_go` is sub 1, sub 2, sub 3 (region
  table), sub 0xC, EMIMPU setup, sub 8, sub 6 — not
  just sub 6.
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
- DT props, from the LK DTB (`lk_main_dtb`, node
  `/soc/consys@18002000` and `/soc/wifi@18000000`).
  Consys: `emi-size` 0x500000 (5 MiB), `emi-alignment`
  0x1000000 (16 MiB), `emi-max-addr` 0x80000000.
  WiFi: `emi-size` 0x600000 (6 MiB), `emi-alignment`
  0x1000000, `emi-max-addr` 0xC0000000. `emi-addr` is
  0x0 in the DTB; LK writes the allocated base back.
- U-Boot carveout bases, in the free gap between the
  SPM region end (0x78000000) and the modem region
  start (0x8C000000): consys 5 MiB at `0x78000000`,
  WiFi 6 MiB at `0x79000000`. Both are 16 MiB aligned
  and below their emi-max-addr, and are validated
  against the DT props at runtime. The kernel finds
  them through `emi-addr` and the reserved-memory
  nodes, not through fixed addresses.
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

## U-Boot implementation (2026-12-06)

Code: `board/mediatek/mt6789/firmware.c` + `firmware.h`,
trampoline `board/mediatek/mt6789/fw_trampoline.S`.
DT fixups (`loki_fw_dt_setup()`) run in `ft_board_setup()`
in `board/mediatek/mt6789/mt6789.c`.

Load order (stock LK `io_task_start` order): SCP, SPM,
DPM, modem, then the late EMIMPU calls. Consys carveouts
are DT fixup and run later, in `ft_board_setup`, when the
kernel DT is prepared.

### Exception level split (2026-12-06)

U-Boot runs at EL2, but the firmware SMCs only accept
EL1h. The first implementation ran the SMCs from EL2,
so ATF rejected them and the firmware never started.
The kernel is booted at EL1, so it cannot load the
firmware either. The work is split across the EL drop:

- **EL2 phase** (`loki_fw_load_all`): partition reads
  into DRAM or heap staging, DPM SRAM power-up and start,
  modem MTCMOS. No SMCs. Runs in `do_bootm_linux`
  (`arch/arm/lib/bootm.c`), via the weak hook
  `loki_fw_boot_load`, before `boot_jump_linux()`,
  for every real Linux boot, not FAKE_GO dry runs.
  The slot comes from the `android_slot` env var, set
  by `ab_select` in `menucmd`. A missing slot env var
  skips the loads with a warning. SCP is staged here,
  not loaded: both images go to heap staging buffers,
  and the SCP DRAM, SRAM, and registers are not
  touched. Stock LK issues sub 2 on the pristine
  region, and ATF returns -1 if the region already
  holds data (see SCP sub 2 ordering, below).
- **EL1h phase** (`loki_fw_start`): the SMCs, in the
  hardware-proven order, plus the SCP copies and
  register writes, which run after sub 2. Runs from
  the EL1 trampoline after the drop, before the kernel
  entry.
  `switch_to_el1` passes `loki_fw_el1_entry` (weak,
  returns the kernel entry on other boards) as the
  entry to `armv8_switch_to_el1`. If the loads ran,
  it stashes the kernel entry in `loki_fw_kernel_ep`
  and returns the trampoline, which calls
  `loki_fw_start` and then jumps to the kernel with
  x0 = FDT, x1-x3 = 0. If the start fails, the
  trampoline hangs; there is no EL2 to return to.
  `armv8_switch_to_el1()` is `__noreturn`, so the
  firmware loading must be the last thing done
  before jumping to the kernel, in the EL1 context.

U-Boot drops to EL1 before booting the kernel
(`CONFIG_ARMV8_SWITCH_TO_EL1`), like stock U-Boot.

Runs on **both** boot paths: Android and mainline.
Both go through `do_bootm_linux`. The firmware is
hardware firmware; it needs to be running for the
hardware to work, regardless of the kernel. The
mainline kernel does not load it itself. A stealth
boot goes to stock LK, which loads the firmware
itself. A missing partition or image fails the boot
loudly, before the kernel starts without its
firmware. Nothing is silent or optional. UEFI boot
does not go through `do_bootm_linux`, so it gets no
firmware loading; that path is out of scope.

The SMC helper reuses U-Boot's `smc_call` (the same
mechanism `sec.c` uses). No new SMC caller was written.
Sec files, Kconfig, the packer, and `cmd/sec.c` were not
touched.

U-Boot memory map: the firmware DRAM windows are
deliberately unmapped in U-Boot's `mem_map`
(`arch/arm/mach-mediatek/mt6789/init.c` — the
0x70000000..0xFDFFFFFF windows are left unmapped so
speculative accesses cannot trigger bus firewall
SErrors). The MMIO window (0x0..0x20000000) is mapped,
so the SRAM and control register pokes work directly.
Before writing a firmware DRAM window at EL2, the
loader maps it with `mmu_map_region()` as Normal memory
(the same mechanism simplefb uses for the
framebuffer). The kernel builds its own page tables;
the mapping is only for the load. Windows mapped at
EL2: SPM 0x77FF0000 (64 KiB), modem 0xDC000000
(512 MiB). The SCP DRAM window (0xBF800000) is NOT
mapped at EL2: it is written at EL1h with the MMU off,
after sub 2, so no mapping is needed or wanted. The
DPM needs no DRAM mapping (heap staging, SRAM copies).
The consys carveouts need no mapping (DT reservation
only, the kernel maps them).

### SCP sub 2 ordering (2026-12-06)

Stock LK issues SMC sub 2 immediately after reserving
the SCP DRAM region, before a single byte is written
to it (reserve+sub 2 function `0x50F27984`: reserve,
then SMC, result ignored). The first U-Boot
implementation did the opposite: it loaded both images,
copied to SRAM, wrote the info words and the
`0x107A5080` registers, dropped to EL1h, and only then
issued sub 2. ATF returned -1. The EL2 SMC experiment
(issuing the SMCs from EL2) rebooted the phone
immediately, with no error. The fix, in
`firmware.c`, reproduces stock LK's order exactly:
stage the images in heap buffers at EL2, issue sub 2
first at EL1h on the pristine region, then reset-hold,
clock-register reset, zero SRAM, copy staging to DRAM
and SRAM, info words, sub 1, sub 3, register writes,
sub 4, sub 5, cache clean, EMIMPU, sub 0, EMIMPU.
The EL, the FID, and the args were never the problem;
the order was. The clock-register reset (LK
`0x50F27090` onwards) writes a descending mask
`0x7fffffff` to `0x0` to each of six `scp_clkreg`
registers, in order 0xC0, 0xC4, 0xC8, 0xCC, 0x80,
0x2C. Its purpose is unproven; the final value in
each register is 0.

What is implemented, and what it can skip, is now:
**Implemented:** items 1-6 below (SCP, SPM, DPM, modem,
consys carveouts, shared loader helper). Item 7
(`sspm_set_fdt` equivalent) is still open.
**Skipped, as before:** CCU/APU/APUSYS_RV/ADSP/GPUEB/VCP
stubs, MCUPM load, SSPM load, fastboot modem probe, AEE
crash dumps, TEE load.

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
- The second sub 3 group (indices 4-7 re-registered at
  lower addresses): second domain or overwrite, unproven.
- Whether the SPM and modem SMCs also validate region
  state the way SCP sub 2 does. Stock LK loads SPM and
  the modem images to their DRAM regions before their
  SMCs, and U-Boot does the same, so the end state
  matches. If either SMC returns an error on hardware,
  revisit the ordering for that firmware the same way
  SCP sub 2 was fixed.
- The late EMIMPU calls (SEQ 132-137): attribution
  unproven (they may belong to a later LK stage, not the
  modem load). Args are exact from the trace.
- Which DT node LK writes `spmfw_version` into is
  unproven. U-Boot tries the SPM node by compatible,
  then the root.
- Whether the kernel hard-fails without the consys
  carveouts or the `sspm_res_ram_start` property.
- Who loads MCUPM and SSPM (preloader, ATF, or kernel).
- Exact position of `io_task_start` in the boot order
  relative to the `mt_boot` app, and the identity of
  boot mode 2 (the skip condition).
- Whether the kernel overwrites the firmware regions.
  U-Boot maps them only for the load; the kernel builds
  its own page tables. The firmware regions are not yet
  in the kernel DT as reserved-memory (except the
  consys carveouts). If the kernel allocates over SCP
  DRAM, SPM, or the modem region, the firmware breaks.
  This needs a reserved-memory decision.

Resolved by the implementation (2026-12-06):
- Runtime addresses: U-Boot hardcodes the
  hardware-proven addresses (SCP DRAM `0xBF800000`,
  SPM `0x77FF0000`, modem region `0x8C000000`, AP-MD
  smem `0xDC000000`) and uses the same SMC args. The
  fixed addresses that are proven: SCP SRAM
  `0xFFFF10500000`, DPM SRAM `0xFFFF10900000` /
  `0xFFFF10920000`, DPM control `0xFFFF10940000`, DPM
  SRAM power `0xFFFF100063BC`, modem MTCMOS
  `0xFFFF000010006000`/`8`, consys `0xFFFF10007018`,
  SCP regs `0xFFFF107A5080`, SPM region below
  `0x78000000`. Note LK's `0xFFFF…` prefix is its VA
  mapping; the physical addresses are the low parts.
  U-Boot uses physical addresses.
- The `_a`/`_b` suffix: U-Boot loads from the active
  slot's partition (`scp_a`, `spmfw_a`, `dpm_a`,
  `md1img_a` on slot A), the same way it loads the boot
  image. How LK applies the suffix inside `0x50F5BAAC`
  is still unproven.
- SCP info words: corrected from the disassembly (start
  at +4, scpctl at +44). The dram image is duplicated
  at dram base + round_up(dram size, 1024); purpose
  unproven, possibly the second hart.
- DPM size bit: from the dpmpm size (15788 bytes → bit
  `0x10000000`). DPM DRAM staging is a heap buffer in
  U-Boot, not a reserved mblock.
- MTCMOS power-on values: `0x0B160001` to `0x10006000`,
  bit `0x200000` in `0x10006008`.
- Consys DT props and carveout bases: see Consys section.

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
