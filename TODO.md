# Loki U-Boot TODO

## Loki sec (EL3) — implemented, needs hardware test

Docs: `docs/loki-sec-design.md`. Implemented on branch `loki`,
commits dd35935be96 through 6d484a32fe5, plus fixes
072b496019d (512 KiB ring), 4ac8ba4428e (remove
unimplemented ABI commands), f35dd28df1c (sec ring dumps
early + continuous, NS filter), 5eae8e2cf8b and 9b3f3baf8ee
(Loki Firmware submenu, session-only toggles). Full build +
pack + verify passes. Latest packed image SHA
09fe1248aff2ef183841e5b09d55019f6387022981ee6d16e13d303744681436.
NOT flashed. The user will test.

Compile-time gating: CONFIG_LOKI_SEC (default y). When
set, sec is built and installed as above. When not set,
no sec code is built, bl2_ext is left unpatched (hook
site bytes exactly stock), the sec command is absent,
and the submenu's sec entry shows [not built in]. Verified both
ways; the disabled build packs and verifies cleanly.

To test:
- Flash the image to `lk_b` by SSH (phone in mainline, SSH works).
  Read back and verify the SHA. Do not reboot unless the user says so.
- Boot to U-Boot, run `sec status` at the prompt. If it says
  "hook present: yes", the hook is installed and answering.
  If not, the bl2_ext install or the BL31 addresses are wrong.
- Enable sec persistently with a manual write (`loki sec config
  on`, or `sec on` at the U-Boot prompt), reboot, run `sec ring`
  in U-Boot. The early ring should show the SCP, SPM, and modem
  SMCs. If the early ring is empty, the enable timing or the ring
  mapping is wrong. (Toggling sec on in the Loki Firmware submenu
  enables tracing for the current session only; it does not
  persist across reboot.)
- Verify the kernel does not overwrite the ring (the DT
  reserved-memory node). Not proven yet.

Unproven:
- Ring base 0xBFF40000, 512 KiB, ends at 0xBFFC0000, before
  the ATF log at 0xC0000000. It fits without overlapping.
  Whether the 512 KiB region itself is free DRAM must still
  be verified against the phone's memory map.
- bl2_ext cave: 3 apparent branches into the cave from outside
  (0x166b0, 0x167d8, 0x1809c). May be data misdecoded as code, or
  dead code. Old Loki used this exact cave successfully.
- BL31 addresses are inherited from old Loki, not re-proven.

Not implemented: Stage-2 EL3 extension, Loki hyp (EL2),
Loki init (EL1).

## Firmware loading

LK loads firmware before the kernel starts, and failure
aborts boot. U-Boot must reproduce the important loads.
Docs: `docs/firmware-loading.md`,
`docs/boot-sequence.md`. LK trace: 2026-12-06, stock LK
disassembly, `lk.bin`.

Implemented 2026-12-06, branch `loki`, built and verified
(pack + verify), NOT flashed, NOT run on hardware:
`board/mediatek/mt6789/firmware.c` + `firmware.h`, wired
into `boot_android_normal()`, DT fixups in
`ft_board_setup()`. Commits: shared helper, SCP, SPM,
DPM, modem, consys carveouts, wiring, docs. Image SHA
(see the wiring commit; the image changes as the code
changes — do not trust a SHA from this TODO, read it
from the build).

EL fix 2026-12-06: the first implementation ran the SMCs
from EL2, but the firmware SMCs only accept EL1h, so ATF
rejected them and the firmware never started. Fixed in 3
commits on top of the implementation. U-Boot now drops to
EL1 before booting the kernel (CONFIG_ARMV8_SWITCH_TO_EL1).
The loads are split: EL2 phase (loki_fw_load_all, partition
reads, heap staging for SCP, DPM SRAM power-up and start,
modem MTCMOS) runs in do_bootm_linux before the EL drop,
for both Android and mainline boots; EL1h phase
(loki_fw_start, the SMCs plus the SCP copies and register
writes) runs from the EL1 trampoline
(board/mediatek/mt6789/fw_trampoline.S) after the drop,
before the kernel entry. The kernel is booted at EL1, so it
cannot load the firmware either. The old
boot_android_normal call is removed. Image SHA
e3a28846d54b3957fd6c3502b22a8b31b2b4020285a999975f076a44f9f07941.

SCP sub 2 fix 2026-12-06: that EL-fix image still failed
on hardware with SCP sub 2 SMC returning -1. The EL2
experiment (issuing the SMCs from EL2, no EL drop)
rebooted the phone immediately, with no error. Reverse
engineering the stock LK sequence (disassembly + the
stock LK boot log + the tracer, all three agreeing)
showed the cause: stock LK issues sub 2 immediately
after reserving the SCP DRAM region, before a single
byte is written to it. U-Boot wrote the images, the
SRAM copy, the info words, and the register pokes
first, then issued sub 2. ATF returns -1 on a region
that already holds data. Fixed by restructuring the
split: EL2 only stages the SCP images in heap buffers;
EL1h issues sub 2 first on the pristine region, then
reset-hold, clock-register reset, zero SRAM, copy
staging to DRAM and SRAM, info words, sub 1, sub 3,
register writes, sub 4, sub 5, cache clean, EMIMPU,
sub 0, EMIMPU. The missing clock-register reset and
reset-hold writes were added at the same time. The
modem image placement was also proven wrong by the
same work and fixed: md1rom 0xDC000000, md1drdi
0xE1400000, md1dsp 0xE3200000 (was 0x8E000000 /
0x90000000 / 0x92000000, which are the CCCI shared
memory regions, not image locations). Not yet tested
on hardware.

Implemented:
- Shared loader helper: replicates LK `0x50F5BAAC`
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

Still to do (hardware test, when the user says so):
- Flash to `lk_b` by SSH, read back and verify the SHA.
  Do not reboot unless the user says so.
- Boot to U-Boot, pick Boot Android, capture serial.
  The firmware loads log `LOKI FW:` lines. If a load
  fails, the boot fails loudly there — that is the
  intended behavior, and the log line says which load
  and why.
- If the modem does not come up, the image placement
  is no longer the first suspect: it is proven from the
  stock LK boot log and the disassembly (md1rom
  0xDC000000, md1drdi 0xE1400000, md1dsp 0xE3200000).
  If the modem still fails, the next suspects are the
  CHECK_HEADER region table interpretation and the
  sub 3 / EMIMPU replay.
- `sspm_set_fdt` equivalent (shared-RAM reservation +
  `sspm_res_ram_start` DT property) is still undecided.
- Whether the kernel overwrites the firmware regions:
  the firmware regions are not yet in the kernel DT as
  reserved-memory (except the consys carveouts).

Can skip (LK itself does not do them):
- CCU, APU, APUSYS_RV, ADSP, GPUEB, VCP loads: all stubs
  in this LK build.
- MCUPM load, SSPM load: no loader exists in LK.
- Fastboot modem probe, AEE crash dumps, TEE load
  (BL2's job).

### TODO (deferred 2026-12-06): call the stock LK loaders instead of reimplementing

Calling the stock LK loaders (old Loki proven style)
was tried twice and both failed on hardware. Deferred
to focus on the EL3 hooks. Do not retry without new
evidence.

- U-Boot path (commit 350de5250ed, reverted): added
  CONFIG_LOKI_FW_STOCK_LK. U-Boot called
  platform_load_device_tree, app_load_scp, app_load_spm,
  app_load_dpm, app_load_modem, consys_init by address.
  Failed on hardware with the same fault register as
  the earlier MMU crash. Calling LK functions from
  U-Boot's EL2 context does not work.
- Stub path (commit 45ef933b5bf, reverted): moved the
  same calls into the stub (LK cave), before U-Boot
  even loads, with a flag at physical 0x40100000 so
  U-Boot skips its own loading. Failed on hardware:
  after detect_key (Vol Down pressed), the phone
  reset and BL31 restarted, then booted to a shell.
  The stub's firmware loading crashed and triggered
  a reset, before U-Boot loaded. No fault printed.
  The fault, if LK recorded it, is in the ram console
  at 0x48081000 or in expdb.
- Open question: why do the stock LK loaders crash
  when called from the stub at target_init, when old
  Loki calls the same functions from its Stage-1
  payload and it works? Possible causes: the stub
  calls them at target_init (earlier than old Loki's
  Stage-1), or the stub's calling convention / stack
  differs, or platform_load_device_tree must not be
  called twice. Needs the ram console / expdb fault
  to answer.
- The reimplementation (Loki's own firmware loading,
  firmware.c) remains the default. It fails with
  MTK_SIP_E_INVALID_PARAM (-1) on the SMCs but does
  not crash. That -1 is a separate problem.

## Android boot panics (root cause found; fix deferred 2026-12-06)
- Boot Android panics. Cause identified below: first_stage_init dies
  loading MediaTek `log_store.ko`; fix deferred.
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
- Slot B has firmware loading on both Android and mainline paths now
  (`docs/firmware-loading.md`); the old reason for staying on slot A
  is obsolete.
- First_stage_init panics on `log_store.ko` because the LK-injected DT
  properties are missing. DT hacks were reverted; Android boot is
  deferred pending a stock-LK handoff. See issues #0023/#0024.
- To debug: capture serial during Boot Android, or add persistent
  logging (write DTBO/boot status to a reserved memory region or
  to the BCB so Linux can read it after reboot).
- Do not assume the panic is DTBO-related until the U-Boot log
  or the kernel panic message is seen. It could be the DTB, the
  ramdisk, bootconfig, cmdline, or something else.
