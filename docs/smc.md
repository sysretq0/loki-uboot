# SMC — firmware loading

Status: docs only. Nothing implemented. This is what LK does,
and what U-Boot must reproduce, for firmware loading on the
Advan X1 (MT6789).

Source: stock LK disassembly, `lk.bin`, traced 2026-12-06.
All VAs are `0xFFFF000050F…` (LK base `0xFFFF000050F00000`).
Proven means verified in the disassembly. Unproven means
stated as such.

## What is an SMC

SMC is Secure Monitor Call. It is the instruction that
transfers control from EL1/EL2 (normal world, where U-Boot
and the kernel run) to EL3 (secure world, where BL31/ATF
runs). The caller puts a function ID (FID) in x0 and
arguments in x1-x3, executes `smc #0`, and BL31 handles it
and returns a value in x0.

LK issues SMCs to ATF to start firmware: to tell ATF to
release a processor from reset, to hand ATF a firmware
base address, or to configure a power domain. U-Boot must
issue the same SMCs, with the same FIDs and arguments,
for the firmware to start.

All SMCs in LK go through one wrapper: `0x50F1431C`
(`smc #0x0`). The wrapper is the only SMC instruction in
LK's firmware path. Everything else is setup around it.

## The firmware SMCs LK uses

### SCP — SMC `0xC200040F`

- Loader: `0x50F26FC4`, via wrapper `0x50F5DE58`.
- Partition: `scp`. Images: `tinysys-scp-RV55_A` and
  `tinysys-scp-RV55_A_dram`, 2 MB max each.
- Load: reserved DRAM mblock (`SCP-reserved`), then the
  first 8 KB of the RV55_A image are copied to SCP SRAM
  at `0xFFFF10500000`, and words at +4…+28 are overwritten
  with addresses, sizes, and flags.
- Start: SMC `0xC200040F` with sub-commands 1, 3, 4, 5,
  plus direct register writes at `0xFFFF107A5080`.
- The meaning of each SMC sub-command is **unproven**.
  ATF-side behavior is not visible in LK.
- Gating: reads DT node `mediatek,scp`, props
  `scp_sramSize` and `scpctl`. If `scpctl` is 0, SCP is
  held in reset and the loader returns -16 without loading.
- After load: reserves SCP shared RAM (SMC sub 0, size
  `0x7A0000`) and does an EMI MPU setup.
- Why it matters: normal boot path, failure aborts boot,
  and the SCP runs the sensor/audio/low-power firmware
  the kernel expects.

### SPM — SMC `0x82000410`

- Loader: `0x50F2ADB8`.
- Partition: `spmfw`. Image: `spmfw`, 64 KB max.
- Load: 64 KB mblock reserved below `0x78000000`, named
  `SPM-reserved`, mapped as `vm-SPM-reserved`. Image is
  cache-cleaned after load. Magic checked as `SPM2`/`SPM3`.
  Version string is extracted and written into the DT as
  `spmfw_version`.
- Start: SMC `0x82000410(0xDA065731, 1, base, 0x10000)` to
  ATF. No SPM SRAM address appears in LK. What ATF does
  with this SMC is **unproven**.
- Why it matters: normal boot path, failure aborts boot,
  and SPM is the system power-management firmware
  (sleep/wake).

### Modem — SMC `0xC200040B`

- Loader: `platform_load_modem` `0x50F1C724`, via
  `load_soc_modem_image_only` `0x50F1C908`,
  `load_image_by_name` `0x50F1CE18`, partition helper
  `0x50F5BAAC`.
- Partition: `md1img` (one partition, three sub-images).
  Sub-images: `md1rom`, `md1dsp`, `md1drdi`. There is no
  separate `modem` or `dsp` partition. Whether the `_a`/`_b`
  suffix is applied to `md1img` in this path is **unproven**.
- Load: no fixed immediate. Images go into a runtime-reserved
  512 MiB region named `md_mem_usage` (size `0x20000000`).
  The VA/PA are chosen at runtime by the mblock allocator
  and only appear in the boot log.
- Start: MPU region setup, then `ccci_md_power_on`
  `0x50F5E390` (SPM/MTCMOS writes at
  `0xFFFF000010006000`/`8`), then `ccci_let_md_go`
  `0x50F1EC70` (SMC `0xC200040B` with args 6, 1). That SMC
  is the actual release/start of the modem.
- Format: two layers. Partition container (DT hdr
  `0xD7B7AB1E` or mkimg hdr `0x58881688`, size at offset
  +4). Modem check-header `CHECK_HEADER` v1/v3/v6 (magic,
  header_verno, product_ver, image_type, mem_size,
  md_img_size, ap_md_smem_size, dsp/armv7/drdi offsets
  and sizes, region table, rpc_sec_mem_addr, domain_attr).
- Why it matters: normal boot path, failure is fatal, and
  without it the kernel CCCI driver has no modem firmware
  running, so there is no cellular radio and no mobile
  internet.

### DPM — no SMC, direct register poke

- Loader: `0x50F15C68`.
- Partition: `dpm`. Images: `dpmpm` and `dpmdm`, 32 KB
  max each.
- Load: 64 KB reserved DRAM (`DPM-reserved`). SRAM is
  powered up first (`wake_dpm_sram_up`: sets bit `0x10`
  in `0xFFFF100063BC`, waits for bit 4, sets bit 1,
  clears bit 0). Then `dpmpm` is copied to
  `0xFFFF10900000` and `dpmdm` to `0xFFFF10920000`.
  `0xFFFF10946004`/`+8` are cleared.
- Start: set bit 0 of `0xFFFF10940000`. Direct register
  poke, not an ATF handoff. U-Boot can reproduce it
  exactly.
- Why it matters: normal boot path, fatal on error, and
  nothing in LK suggests it is optional or debug-only.

## The shared loader helper

All real loaders use `0x50F5BAAC(partition_name,
image_name, dest, max_size)` → loaded size or negative
error. It resolves the partition, reads the first 512
bytes, checks a container magic, then extracts the named
sub-image. Container magics: DT header `0xD7B7AB1E`
(first word byte-reversed) or mkimg header `0x58881688`.
Format: a MediaTek mkimg container holding named
sub-images. The exact container layout was not fully
decoded.

U-Boot must reproduce this helper to load SCP, SPM,
DPM, and modem images from their partitions.

## What is unproven

- Exact semantics of the SCP SMC `0xC200040F`
  sub-commands 1/3/4/5 and the modem SMC `0xC200040B`.
  ATF-side behavior, not visible in LK.
- What ATF does with SPM SMC `0x82000410`. No SPM SRAM
  address appears in LK.
- Runtime addresses (modem region VA/PA, SCP/SPM/DPM
  reserved DRAM bases) are allocator-chosen. U-Boot
  must reserve equivalent regions, not hardcode addresses.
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
- Who loads MCUPM and SSPM (preloader, ATF, or kernel).
  No loader exists in LK for either.

## How Loki sec helps

Loki sec's SMC tracer (see `docs/loki-sec-plan.md`)
records every SMC that goes through BL31, with FID, args,
return, and timestamp. That is how we learn the exact SMC
semantics: by recording the SMCs that LK issues on a
working boot, and comparing them to the SMCs that U-Boot
issues. The tracer must capture the early SMCs, which is
why the new design reserves for early and continuous
tracing. Without it, the firmware loading SMCs are
invisible, and we cannot verify that U-Boot's firmware
loading worked.

## TODO

See `TODO.md`, "Firmware loading (SMC)". The work is:
1. Reproduce the shared loader helper (`0x50F5BAAC`).
2. Implement SCP load (partition `scp`, SRAM copy,
   SMC `0xC200040F` subs 1/3/4/5).
3. Implement SPM load (partition `spmfw`, SMC
   `0x82000410`).
4. Implement DPM load (partition `dpm`, SRAM power-up,
   register poke start).
5. Implement modem load (partition `md1img`, 512 MiB
   region, SMC `0xC200040B`).
6. Implement consys carveouts (reserve memory, write
   `emi-addr`, EMI MPU regions 27/18).
7. Verify each with the Loki sec SMC tracer, by
   comparing U-Boot's SMCs to LK's SMCs on a working boot.
