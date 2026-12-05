# Loki U-Boot TODO

## Firmware loading (SMC)

LK loads firmware before the kernel starts, and failure
aborts boot. U-Boot must reproduce the important loads.
Docs: `docs/smc.md`. LK trace: 2026-12-06, stock LK
disassembly, `lk.bin`.

Must implement:
- Shared loader helper: replicate LK `0x50F5BAAC`
  (partition resolve, 512-byte header, container magic
  check, named sub-image extraction).
- SCP load: partition `scp`, images
  `tinysys-scp-RV55_A` + `tinysys-scp-RV55_A_dram`,
  reserved DRAM, 8 KB to SRAM `0xFFFF10500000`, SMC
  `0xC200040F` subs 1/3/4/5. Exact sub-command semantics
  unproven, ATF-side.
- SPM load: partition `spmfw`, image `spmfw`, 64 KB
  reserved DRAM below `0x78000000`, SMC
  `0x82000410(0xDA065731, 1, base, 0x10000)`.
- DPM load: partition `dpm`, images `dpmpm` + `dpmdm`,
  reserved DRAM, SRAM power-up `0xFFFF100063BC`,
  copies to `0xFFFF10900000`/`0xFFFF10920000`, start bit
  0 of `0xFFFF10940000`.
- Modem load: partition `md1img`, sub-images `md1rom`/
  `md1dsp`/`md1drdi`, 512 MiB `md_mem_usage` region,
  MPU setup, MTCMOS power-on, SMC `0xC200040B`.
- Consys carveouts: reserve `consys_emi_reserved` and
  WiFi DMA pool, write `emi-addr`, EMI MPU regions
  27/18, MMIO `[0xFFFF10007018] |= 0x88001000`. Not a
  firmware load; the kernel loads WiFi/BT firmware later.
  Whether the kernel hard-fails without it is unproven.

Can skip (LK itself does not do them):
- CCU, APU, APUSYS_RV, ADSP, GPUEB, VCP loads: all stubs
  in this LK build.
- MCUPM load, SSPM load: no loader exists in LK.
- Fastboot modem probe, AEE crash dumps, TEE load
  (BL2's job).

Verify each with the Loki sec SMC tracer, by comparing
U-Boot's SMCs to LK's SMCs on a working boot.

## Loki sec (EL3, sideline)

Plan: `docs/loki-sec-plan.md`. Based on old Loki and
loki-bootloader EL3 hook. Start with EL3, the most
capable level, and with SMC tracking.

- EL3 hook: patch BL31 SiP handler entry, handle Loki's
  own FID `0xC2000FF0`, resume to stock for everything else.
- SMC tracer: record every SMC through the hook, FID,
  args, return, timestamp, into a ring buffer in DRAM.
- Fix the old weakness: the old tracer missed early SMCs,
  even though those are the most important ones (SCP, SPM,
  modem). The new one reserves for early and continuous:
  ring and state are reserved and mapped at install time,
  before the first SMC that matters, and tracing is on by
  default, continuously, from install. No lazy mapping,
  no enable flag that must be set first.
- Stage-2 EL3 extension: the heavy commands (FW_MAP_DUMP,
  DEVAPC_SET, SEC_PEEK, TEE_SCAN, SPM snapshot).
- Loki sec is first because EL3 is the most capable, and
  because the SMC tracer is needed to debug firmware
  loading. Loki hyp (EL2) and Loki init come after, and
  use Loki sec's SMC interface to install themselves.
- Open: where the EL3 hook lives in the new fork (stub or
  U-Boot), ring size, how U-Boot reads the ring, and the
  reservation the kernel must not overwrite.

Note: Loki Firmware entry is for Loki sec/hyp/init, the
custom Loki layers. It is NOT for stock firmware (SCP,
SPM, modem, consys). Stock firmware is loaded by the
kernel via request_firmware, or by U-Boot in the firmware
loading work above. Do not conflate the two.

## Android boot panics (needs investigation, deferred 2026-12-06)
- Boot Android panics. The kernel panics, cause unknown.
- U-Boot log is not persistent. U-Boot logs to serial (UART) and to an
  in-memory buffer, both lost on reboot. It does not write to expdb.
  The expdb has PL/LK logs and kernel pstore, but no U-Boot log.
- DTBO overlay: dtbo_a has one entry (index 0, 53300 bytes, id 0, rev 0).
  The base DTB in vendor_boot is 46741 bytes, a single raw DTB
  (magic D00DFEED), index 0 is correct. The overlaid DTB is larger
  than the 49152-byte DTB area, so the fix lets it grow past the
  area, overwriting the vendor ramdisk table and bootconfig that
  follow (already parsed by then). Whether the overlay actually
  applied is unproven; there is no U-Boot log to confirm it.
- The phone is on slot A because slot B has no firmware loading
  yet, so no internet from B. The DTBO fix is only on lk_b.
- To debug: capture serial during Boot Android, or add persistent
  logging (write DTBO/boot status to a reserved memory region or
  to the BCB so Linux can read it after reboot).
- Do not assume the panic is DTBO-related until the U-Boot log
  or the kernel panic message is seen. It could be the DTB, the
  ramdisk, bootconfig, cmdline, or something else.
