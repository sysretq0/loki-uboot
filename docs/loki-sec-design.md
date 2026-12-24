# Loki sec — EL3 design (new U-Boot fork)

Status: implemented at build/pack level; hardware behaviour is
still partly unproven (see "Open / unproven items" below). This
doc records what old Loki did, what the new design is, and what
still needs hardware confirmation.

## What Loki sec is

Loki sec is a custom EL3 layer. It runs in BL31 (ARM
Trusted Firmware), at EL3, the most capable exception
level. It does not replace BL31. It hooks into BL31 and
adds Loki's own behavior on top.

The first thing sec does is SMC tracking. Start with EL3
plus the SMC tracer only. Do not build the full Stage-2
extension yet.

Current redesign: the tracer is unconditional. On the first MTK
SiP SMC after BL31 starts, Stage-1 auto-initializes the dual ring
inside the ATF-log reservation, zeroes both headers, applies the
default filter (skip LPM/DCM/WDT/PSCI) and enables tracing. No
U-Boot or `para` step is needed. Auto-init uses an atomic
claim with bounded retry; if the region overlaps something that is
not the ATF log reservation, tracing stays off. The runtime `loki`
binary reads `/dev/mem` or falls back to `/proc/atf_log/raw_dump_all`.

Stage-2 (`loki_sec`) is an extension of that existing ring, not a
replacement. The stock-LK Stage-1 cave stub loads `loki_sec` from
the active lk slot before its key/menu decision, copies it into
secure EL3 memory with `STAGE_COPY`/`EXT_LOAD`, and sends
`TRACE_CTRL` without `RESET_RING`. Stage-2 attaches to the
auto-init ring, keeps all early records, and provides the larger
command set. This is the old-Loki deployment model and needs no
U-Boot; the U-Boot path gets Stage-2 because LK already loaded it
before chainloading.

Noise gate: Stage-1 drops Trustonic scheduler/relay SMCs
(`MC_SMC_*`, `TBASE_SMC_FASTCALL_RETURN`) and the repeated
`TBASE_SMC_FASTCALL_FIQFORWARD_CONFIG` call. Once Stage-2 is loaded it
takes over the hot-path filter; after the early ring freezes at kernel
handoff it coalesces UFS, VCORE, SCP-DVFS, kernel CCCI, RNG, SCP control,
TEE static secmem and IOMMU-secure calls by `(fid, a1)`. The first
occurrence is logged, repeats are counted, and synthetic summary records
are emitted. The early boot sequence stays complete in the early ring.

## What old Loki did (review)

Sources read: `~/workspace/projects/loki/payload/sec/`
and `~/workspace/projects/loki-bootloader/payload/sec/`.
Both private. Read only. Not modified.

### The hook

Old Loki sec is a BL31 hook, Stage-1 EL3.

- It patches BL31's SiP SMC handler entry
  (`sip_smc_handler`) to jump to Loki's hook first.
- The hook checks the SMC function ID (FID). If it is
  Loki's own private SiP FID (`0xC2000FF0` 64-bit /
  `0x82000FF0` 32-bit), it handles the command itself.
  Otherwise it resumes to the stock BL31 handler.
- Loki's own commands, via that FID, include: PING,
  TRACE_CTRL, TRACE_STATUS, READ_RING, EMIMPU_SET,
  HYP_CTRL, HYP_WRITE, SEC_DUMP, STAGE_COPY, EXT_LOAD,
  and Stage-2 commands (FW_MAP_DUMP, DEVAPC_SET,
  SEC_PEEK, TEE_SCAN, etc.).
- The hook is small. It fits in the BL31 RX tail budget,
  2 KiB (0x800).

### The SMC tracer

- The tracer records SMCs into a ring buffer in DRAM.
- Each record is 96 bytes (v3): cntpct, FID, CPU, flags,
  a1..a4, r0..r3, ELR_EL3, SPSR_EL3, plus untouched-return
  and caller-context flags. (See `el3_abi.h`, `struct loki_smc_rec`.)
- The ring is mapped via BL31's dynamic mmap
  (`mmap_add_dynamic_region`). The tracer has a filter
  mask and an enable flag, controlled via TRACE_CTRL.
- The old tracer already recorded a secure-world flag:
  `LOKI_SMC_FLAG_SECURE_WORLD` (bit 2), set from the
  universal tap's `is_sec` calculation. The new design
  keeps this, as the NS bit.
- Old ring: 384 KiB at 0xBFF40000, inside the
  atf-log-reserved region. Header 64 bytes, magic "SMCL".

### How the hook is installed (proven, and it matters)

This is the key finding. The hook is installed by
**bl2_ext**, at BL31 load time, before BL31 starts.
It is NOT installed by U-Boot or by the LK payload at
runtime.

- `bl2_ext` is a MediaTek bootloader stage that runs
  before BL31, at EL3. It loads BL31 into memory.
- Old Loki patched `bl2_ext` with a hook
  (`bl2_ext_hook.S`). That hook runs when bl2_ext loads
  BL31.
- The bl2_ext hook checks the BL31 image in memory for
  the expected opcodes at the SIP entry (offset 0x0f880,
  expect `sub sp, sp, #0x70` = 0xd101c3ff) and at the
  SIP call site (offset 0x040fc, expect `blr x15` =
  0xd63f01e0). Fail-closed: if the opcodes do not match,
  it does nothing.
- It copies the BL31 hook blob into the RX tail at
  offset 0x20800. It zeros the state at offset 0x30800.
- It patches the SIP entry with a B to the hook
  (0x140043e0). It patches the SIP call site with a BL
  to the hook's trace trampoline (0x940071c2).
- It cleans the dcache, then returns to bl2_ext's stock
  target. BL31 then starts with the hook already in place.

### BL31 addresses (MT6789, BL31 v2.4 at 0x48200000)

From old Loki `payload/el3/targets/mt6789/target_config.h`.
These are hardware-verified for Advan X1 v4/v5, BL31 v2.4.
Inherited, not re-proven in the new fork yet.

- SIP handler resume: 0x4820f884
- mmap_add_dynamic_region: 0x4820bba0
- mmap_remove_dynamic_region: 0x4820c16c
- emimpu_set: 0x4821786c
- kernel_booted_flag: 0x48243e10
- state addr: 0x48230800
- VBAR: 0x4821f800
- SIP entry offset: 0x0f880 (VA 0x4820f880)
- SIP call offset: 0x040fc (VA 0x482040fc, `blr x15`)
- Hook dst offset: 0x20800 (VA 0x48220800)
- State offset: 0x30800 (VA 0x48230800)
- Hook budget: 0x800 (2 KiB)
- Stage-2 ext base: 0x48300000 (256 KiB RX), data at
  0x48340000 (64 KiB RW). Not implemented now.

### The old weakness

The old SMC tracer missed early SMCs, even though those
are the most important ones (SCP, SPM, modem firmware
loading SMCs).

Why: the ring was mapped lazily, on first use
(`map_ring_only`, called from TRACE_CTRL or from the
first log call), and tracing was gated by an enable flag
(`trace_enabled`). SMCs that happened before the ring
was mapped, or before tracing was enabled, were lost.

## The new design

### Install path (the constraint)

U-Boot is non-secure and runs at EL2 in this fork (the stub's
`arch_mmu_off_jump` hands off to EL2h).
`CONFIG_ARMV8_SWITCH_TO_EL1` is not set in the current config,
so the kernel is booted from EL2, not EL1. BL31 runs at EL3.
BL31's code is in secure RX memory. U-Boot cannot patch it at
runtime. A non-secure write to the BL31 region is blocked by
the memory protection.

Therefore the hook install is a **pack-time** step, not
a U-Boot runtime step. The packer patches bl2_ext (as
old Loki did) so that bl2_ext installs the hook when it
loads BL31. The hook is present on every boot, but
tracing is off unless enabled. This is the only proven
way to install the hook.

What "U-Boot installs sec" means in this design:
- The packer installs the hook (via the bl2_ext patch).
- U-Boot loads the sec runtime state, enables tracing
  (if boot_para says so), reserves the ring in the DT,
  and provides the menu toggle and the ring reader.
- U-Boot does NOT patch BL31 code at runtime. It talks
  to the already-installed hook via SMCs (private FID).

This is a clarification of the task wording, not a
change to the intent. The intent is: sec is opt-in via
the menu, and early SMCs are captured when enabled.
The mechanism that makes that possible is the bl2_ext
patch plus the boot_para flag.

### Compile-time gating (CONFIG_LOKI_SEC)

Sec is gated at compile time, not at boot time. The
option is CONFIG_LOKI_SEC (loki/Kconfig, default y).

- When CONFIG_LOKI_SEC=y (the default), the EL3 hook
  is built, the packer injects it into bl2_ext, and
  U-Boot gains the sec client and the sec command.
  bl2_ext installs the hook on every boot. The hook is
  present on every boot, but tracing is off unless the
  persistent config enables it.
- When CONFIG_LOKI_SEC=n, no sec code is built at all:
  no EL3 hook, no bl2_ext patcher, no U-Boot sec
  client, no sec command, and no SMC ring reservation
  in the DT. The packed image has no Loki firmware
  running in EL3. bl2_ext is left unpatched; its hook
  site bytes are exactly stock. The phone boots exactly
  as stock, except for the stub's intercept check.

This is what preserves the intercept rule at the image
level. The stub already guarantees U-Boot never runs
without Vol Down held. Compile-time gating guarantees
no Loki firmware runs in EL3 unless the image was
built with sec. An image built without sec has nothing
in EL3 to run.

Known limitation, documented, not hidden: when sec IS
built in, bl2_ext installs the hook on every boot,
because bl2_ext runs before LK and before the stub
checks Vol Down, and it cannot check the key. The
hook is dormant when tracing is off (it checks the
FID and resumes to the stock handler), but it is
present. There is no boot_para gating in bl2_ext;
bl2_ext does not read the `para` partition. The
`para` config controls tracing, not installation.
Installation is controlled by compile-time config.

Verified both ways. Enabled build: hook installed,
verify passes. Disabled build: sec command absent,
the submenu's sec entry shows [not built in], verify says
EL3 hook not installed, and the bl2_ext hook site bytes are
exactly stock.

### Toggle by menu (session only), persistent by manual write

- Sec tracing now starts unconditionally at the first MTK SiP SMC;
  the menu/config controls can disable it or change the filter.
  The Loki Firmware entry opens a submenu (cmd/loki_fw.c) with
  session-only toggles: sec, hyp, init, plus clear/select all.
  The toggles change in-memory state for the current U-Boot
  session. They never write the persistent config.
- The sec toggle flips live tracing via the TRACE_CTRL SMC only
  (loki_sec_enable/loki_sec_disable). It never calls `sec
  on/off/toggle` and never touches para. If tracing was enabled
  at boot by the persistent config, the submenu shows sec ON;
  toggling it OFF disables tracing for this session only, and
  the next boot turns it on again, because para is untouched.
- Persistent config is still written by the runtime binary `loki
  sec config on/off` or `sec on/off` at the U-Boot prompt, but it
  is no longer required to start tracing: the hook auto-enables
  at the first MTK SiP SMC. The persistent filter/enabled values
  can be applied by U-Boot after boot. The early SMCs are always
  captured on every boot.
- hyp and init are not implemented yet. Their submenu toggles
  flip RAM flags only and have no effect. The entries say so.
- The submenu does not dump the ring. The ring is read with
  `sec ring` at the U-Boot prompt, or with the runtime binary.

### Ring layout (agreed)

Total: 512 KiB. Split into early and continuous.

- Record size: 96 bytes (v3). cntpct, FID, arguments (a1-a4),
  returns (r0-r3), untouched-return flags, caller ELR_EL3 and
  SPSR_EL3 (when `CTX_VALID`), boot-stage bits in flags (bits 12-13).
  v2 (80-byte) saved rings are not compatible with the v3 reader.
  The flags field has an NS bit: 1 for normal world
  (EL1/EL2, U-Boot/kernel), 0 for secure world (EL3/Secure EL1,
  TEE). The hook reads SCR_EL3.NS to determine the source.
  This differentiates secure vs normal world SMCs, so the
  reader can filter.
- Early ring: 64 KiB, 682 records. Written during
  early boot, then frozen. It holds the firmware loading
  SMCs (SCP, SPM, modem) and other early boot SMCs.
  It is never overwritten.
- Continuous ring: 448 KiB, 4778 records. Circular.
  Always recording. Overwrites the oldest entries when
  it fills. Holds a large window of recent SMCs.
- Total: 64 KiB + 448 KiB = 512 KiB.
- The ring lives in DRAM. The kernel DTS must reserve it as a
  reserved-memory node so the kernel does not overwrite it.
  U-Boot no longer writes this DT node.
- Ring address: provisionally 0xBFF40000, 512 KiB, ending
  at 0xBFFC0000. It fits inside the ATF log area without
  overlapping the ATF log itself at 0xC0000000, with
  256 KiB of headroom. A 1 MiB ring would end at
  0xC0040000 and overlap the ATF log. SMC tracing matters
  most on Android, where the ATF log reserved-memory
  exposure is how the ring is read without /dev/mem, so
  the ring must fit inside the ATF log area.

### What sec does, in order

1. **Pack-time:** packer patches bl2_ext to install the
   Stage-1 hook into BL31's RX tail. The hook binary is
   embedded in the bl2_ext cave patcher (via `.incbin`),
   as old Loki did. The packer also puts the Stage-2
   extension (`el3_ext.bin`) into the `loki_sec`
   subpartition of the active `lk` container. U-Boot does
   not load either one.
2. **Boot, BL31 load:** bl2_ext installs the hook and zeroes
   the EL3 state; BL31 starts with the hook in place.
3. **Boot, first MTK SiP SMC:** the hook atomically claims
   auto-init, maps the ring (512 KiB at the reserved address),
   zeroes both ring headers, sets the default filter and enables
   tracing. This is independent of U-Boot/`para`/Stage-2, so
   normal LK->Android boot gets the early trace too.
4. **Boot, stock LK Stage-1 stub (old-Loki way):** before the
   menu/key decision, the stub reads `loki_sec` from the active
   lk slot, cleans the staging buffer, sends `STAGE_COPY` and
   `EXT_LOAD`, then `TRACE_CTRL` with the default filter and
   **without** `RESET_RING`. Stage-2 attaches to the existing
   ring and early records survive. Stock Android gets Stage-2
   with no U-Boot present.
5. **Boot, firmware loading:** U-Boot (if selected) or stock
   LK loads SCP, SPM, DPM, modem. Each issues SMCs. The hook
   records them in the early ring.
6. **Boot, kernel:** the kernel DTS reserves the ring
   (reserved-memory node); U-Boot does not modify the DT.
   The kernel does not overwrite it. The hook keeps recording
   into the continuous ring.
7. **Menu:** the Loki Firmware entry opens the submenu
   (cmd/loki_fw.c). Its sec toggle flips live tracing for
   this session only (TRACE_CTRL SMC, no para write). The
   ring is read with `sec ring` at the prompt.

Stage-2 is also the hot-path filter callback (function pointer in
the extension header at +0x10). It applies the filter mask, then
after `early_frozen` coalesces the noisy target FIDs by `(fid, a1)`:
first call logged normally, repeats dropped and counted, synthetic
summary records written to the continuous ring at every doubling of
the call count (2, 4, 8, ...). Unlisted FIDs get generic coalescing
on the same key: first 8 occurrences logged verbatim, further
repeats counted and summarized at every doubling, using at most 96
of the 128 table slots so listed targets are never starved. This
was added after a 2026-12-24 raw dump (filter 0x80) showed
PSCI_CPU_SUSPEND (3733) and unknown SiP 0xC2000518 (366, constant
a1=2 a2=2, userspace caller, name still unidentified, placeholder
MTK_SIP_UNKNOWN_0518) making up 83% of 4930 records and evicting
rarer calls from the continuous ring. 0x0518 is also a listed
target. Runtime `--summary`/`--coverage` totals count a synthetic
record as its suppressed-repeat count, so per-FID totals survive
coalescing. Stage-2 writes attachment metadata into
the ring header `reserved[]` bytes so userspace can report attach /
no-reset without issuing SMCs. The stock-LK stub reads the persistent
`para` filter mask (validated LKE3 + CRC32) and passes it to
`TRACE_CTRL`, so Android `loki sec config filter <mask>` takes effect
on normal boot without U-Boot. Filter bit 7 (`NO_COALESCE`) disables
Stage-2 coalescing and keeps raw target-FID records for ABI capture.

### What is NOT implemented now

- Stage-2 extra commands beyond the current dispatcher
  (FW_MAP_DUMP, DEVAPC_SET, SEC_PEEK, SEC_DUMP,
  CRASH_HOOK_CTRL, SPM_SNAPSHOT, READ_TELEM, TEE_SCAN).
  Stage-2 is loaded and owns the base command set
  (PING, TRACE_CTRL, TRACE_STATUS, READ_RING,
  FREEZE_EARLY, FW_GATE, LOCK_OS), leaving room for
  these later.
- Hyp control commands (HYP_CTRL, HYP_WRITE). They are
  NOT defined in `el3_abi.h`: a defined command that
  returns "unknown command" is a trap. Their numbers are
  unassigned and reserved.
- Loki hyp (EL2) and Loki init (EL1). Later phases.
- The full boot_para format. Only the sec enable flag
  is needed now. The rest of boot_para is a later phase.

## Implementation status

Implemented, on branch `loki`, commits dd35935be96 through 6d484a32fe5:

- `docs/loki-sec-design.md` (this doc).
- `loki/sec/` — the EL3 hook source (el3_abi.h, bl31_hook.c,
  bl31_hook.S, bl31_hook.ld, Makefile, targets/mt6789/target_config.h).
  Hook builds at 1740 bytes, under the 2 KiB budget.
- `loki/sec/bl2_ext_hook.S`, `bl2_ext_hook.ld` — the bl2_ext cave
  patcher. Builds at 1936 bytes, inside the 5888-byte cave budget.
- `board/mediatek/mt6789/sec.c`, `sec.h` — the U-Boot client
  (SMC, PING, TRACE_CTRL, TRACE_STATUS, READ_RING), the persistent
  config in the `para` partition (magic LKE3), and early enable
  from board_late_init.
- `board/mediatek/mt6789/mt6789.c` — kernel DT fixups were
  removed; the 512 KiB ring reservation must live in the kernel DTS.
- `configs/mt6789_advan_x1_defconfig` — CONFIG_CMD_SEC=y. The
  kernel DT is no longer modified; CONFIG_OF_BOARD_SETUP was removed.
- `cmd/sec.c` — the sec command (status, on, off, toggle, ring).
  `sec ring [n] [all|secure|normal]` dumps the early ring (all
  records, the firmware loading SMCs) first, then the last n
  records from the continuous ring (default 16), filtered by
  world using the NS flag: all (default), secure only, normal
  only. Each record shows
  a decoded SMC name after r0 (see below).
- `board/mediatek/mt6789/sec_names.{c,h}` — SMC function ID name
  decoding in U-Boot, ported from old Loki's 67-entry SiP table
  and 22-entry PSCI table. Same table as the runtime binary, so
  the names match in both places.
- `runtime/` — the static C++ `loki` CLI, sec only. `loki sec
  smc dump [secure|normal|all]` prints the same name column.
  Name decoding lives in `runtime/src/smc_names.cpp`.

### SMC name decoding

Both `sec ring` (U-Boot) and `loki sec smc dump` (runtime)
decode each FID to a name, using the same tables ported from
old Loki: 67 MediaTek SiP entries, 22 PSCI entries, plus SMCCC
arch, Trustonic/Mobicore/TOS, and the LOKI mux. The firmware
SMCs are all named: SCP 0xC200040F, SPM 0x82000410, modem
0xC200040B. Unknown FIDs print as `SMC_0x%08X`. The secure /
normal filter was verified with a synthetic ring: `secure`
shows only NS=0 records, `normal` shows only NS=1 records,
default shows both, in both rings and in both tools.
- `include/configs/mt6789.h` — the Loki Firmware menu entry runs
  `loki_fw`, which opens the submenu (cmd/loki_fw.c).
- `cmd/loki_fw.c` — the Loki Firmware submenu: session-only
  toggles for sec, hyp, init, plus clear/select all, and Back.
  sec toggles live tracing via the TRACE_CTRL SMC only, never
  writes para. hyp/init flip RAM flags only (not implemented).
  Built whether or not CONFIG_LOKI_SEC is set (CMD_LOKI_FW);
  without sec, the sec entry shows [not built in].
- `scripts/loki-tools/pack.py` — --sec-cave injects the bl2_ext
  hook into bl2_ext before security patches and cert2, fail-closed
  on opcode mismatch. Verify checks the EL3 hook.
- `scripts/build.sh` — builds the sec hook and passes --sec-cave
  on every pack.
- `loki/boards/aarch64/advan_x1/board.json` — the el3 section
  (cave 0x16800, 5888 B; hook 0x66c0; stock target 0x436c4).

Verified: full build + pack + verify passes. Hook injected,
cert2 OK, EL3 hook OK. Latest packed image SHA
93837b99228a0065188bce7845f3b4da3326a32f415abda3556bad44973f70b0.
NOT flashed. The user will test.

Note on install: the hook binary is installed by the packer
(via the bl2_ext patch) on every pack, but tracing is off
unless enabled. The hook being present but dormant is not
"sec installed" in the user-facing sense. "Sec installed"
means tracing is enabled and the ring is active, which only
happens when the user enables it persistently with a manual
write (the runtime binary `loki sec config on`, or `sec on`
at the prompt) and reboots, or toggles it on in the submenu
for the current session only. Nothing is active by default.

Note on the `loki_sec` subpartition: there are two blobs.
The Stage-1 hook binary is installed by bl2_ext at BL31 load
time, before BL31 starts, because U-Boot (EL1) cannot patch
BL31's secure RX memory; it is embedded in the bl2_ext cave
patcher via `.incbin`, as old Loki did. The Stage-2 extension
(`el3_ext.bin`) is the `loki_sec` subpartition in the lk
container. The stock-LK Stage-1 stub loads it without U-Boot,
copies it with `STAGE_COPY`/`EXT_LOAD`, and attaches it to the
ring Stage-1 auto-init already created. This is the old-Loki
mechanism; U-Boot is not required to load either blob.

## Open / unproven items

1. **Ring address.** The 512 KiB ring is provisionally at
   0xBFF40000..0xBFFC0000. It fits inside the ATF log area
   without overlapping the ATF log itself at 0xC0000000,
   with 256 KiB of headroom. Whether the 512 KiB region
   itself is free DRAM must still be verified against the
   phone's memory map before use. If it is not free, the
   ring base must change. The base is a single
   #define in target_config.h and sec.h.
2. **bl2_ext cave.** The cave (0x16800, 5888 B) and hook
   point (BL at 0x66c0 -> 0x436c4) are inherited from old
   Loki. The hook point is verified exactly against stock
   lk.img. The cave is dead eMMC MSDC code. A raw scan
   found 3 apparent branches into the cave from outside
   (0x166b0, 0x167d8, 0x1809c). Those may be data words
   misdecoded as instructions, or dead code referencing
   itself. Old Loki used this exact cave successfully on
   this hardware, so it is trusted, but the 3 branches
   are not fully explained. If the hook misbehaves on
   hardware, the cave is the first suspect.
3. **Does the hook actually run on hardware?** The pack
   and verify pass, but the hook has never run on the
   phone. The user must flash the image, boot, and run
   `sec status` in U-Boot. If it says "hook present: yes",
   the hook is installed and answering. If not, the
   bl2_ext install or the BL31 addresses are wrong.
4. **Does tracing capture the early SMCs?** After the
   hook is confirmed, enable sec persistently with a manual
   write (`loki sec config on`, or `sec on` at the U-Boot
   prompt), reboot, and run `sec ring`
   in U-Boot. The early ring should show the SCP, SPM,
   and modem SMCs. If the early ring is empty, the
   enable timing or the ring mapping is wrong. (Toggling
   sec on in the submenu enables tracing for the current
   session only; it does not persist across reboot.)
5. **Does the kernel overwrite the ring?** The DT
   reserved-memory node is supposed to prevent it. This
   needs verification on hardware after implementation.
   Not proven yet.
6. **boot_para format and location.** The sec config
   lives in the `para` partition (offset 0, magic LKE3).
   The task said boot_para is in the vfat boot_linux
   image, but that image does not exist in the new fork
   yet. The `para` partition is the store for now. The
   full boot_para format and the vfat image are later
   phases.
7. **BL31 addresses.** The addresses are inherited from
   old Loki, verified for Advan X1 v4/v5, BL31 v2.4.
   They are not re-proven in the new fork. The packer
   verifies the SIP entry opcode before patching
   (fail-closed). If the opcodes do not match, the patch
   is not applied.
8. **FREEZE_EARLY replaced EMIMPU_SET at command 4.**
   Old Loki had EMIMPU_SET at cmd 4 (set an EMI MPU
   region). The new hook has FREEZE_EARLY at cmd 4
   (freeze the early ring). The numbers now differ from
   old Loki. Old Loki CLI tools that send EMIMPU_SET
   will instead freeze the early ring. That is a
   compatibility break, and it is intentional: the new
   fork needs a freeze command and does not need
   EMIMPU_SET in Stage-1. Do not use old Loki tools
   against the new hook.
