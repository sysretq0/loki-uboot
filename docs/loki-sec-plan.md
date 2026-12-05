# Loki sec — EL3 plan (sideline, alongside firmware loading)

Status: plan only. Nothing implemented. Nothing committed to a
build. This is the design for Loki sec in the new U-Boot fork,
based on old Loki and loki-bootloader.

## What Loki sec is

Loki sec is a custom EL3 layer. It runs in BL31 (ARM Trusted
Firmware), at EL3, the most capable exception level. It does
not replace BL31. It hooks into BL31 and adds Loki's own
behavior on top.

The old Loki and loki-bootloader had this. The new fork
reimplements it, cleanly, from the old design.

## How the old one worked

The old Loki sec was a BL31 hook, Stage-1 EL3.

- It patched BL31's SiP SMC handler entry (`sip_smc_handler`)
  to jump to Loki's hook first.
- The hook checked the SMC function ID (FID). If it was Loki's
  own private SiP FID (`0xC2000FF0` / `0x82000FF0`), it handled
  the command itself. Otherwise it resumed to the stock BL31
  handler.
- Loki's own commands, via that FID, included: PING, TRACE_CTRL,
  TRACE_STATUS, READ_RING, EMIMPU_SET, HYP_CTRL, HYP_WRITE,
  SEC_DUMP, STAGE_COPY, EXT_LOAD, and Stage-2 commands
  (FW_MAP_DUMP, DEVAPC_SET, SEC_PEEK, TEE_SCAN, etc.).
- The SMC tracer recorded SMCs into a ring buffer in DRAM.
  The ring was mapped via BL31's dynamic mmap
  (`mmap_add_dynamic_region`). The tracer had a filter mask
  and an enable flag, controlled via TRACE_CTRL.
- Stage-2 EL3 extension was a larger payload (256 KiB RX +
  64 KiB RW) that provided the heavier commands (firmware
  map dump, DevAPC override, secure peek, TEE scan).
- The hook was installed by the stub/loader, which loaded the
  EL3 hook and patched BL31.

Files in the old repos, for reference:
- Old Loki: `payload/sec/` (bl31_hook.c, bl31_hook.S),
  `payload/el3/` (el3_main.c, el3_sec.c, el3_ext.S),
  `payload/abi/el3_abi.h`, `payload/stage1/el3_handoff.c`.
- loki-bootloader: `payload/sec/bl31_hook.c`,
  `payload/sec/bl31_hook.S`, `payload/hyp/`.

## The weakness in the old one

The old SMC tracer missed early SMCs, even though those are
the most important ones.

Why: the ring was mapped lazily, on first use, and tracing
was gated by an enable flag. SMCs that happened before the
ring was mapped, or before tracing was enabled, were lost.
The early SMCs are the firmware loading SMCs: SCP
(`0xC200040F`), SPM (`0x82000410`), modem (`0xC200040B`),
and the DPM register writes. Those happen early in boot,
before the kernel starts, and they are exactly the SMCs we
most need to see when debugging firmware loading.

## The new design: early and continuous

The new Loki sec fixes this by reserving for early and
continuous tracing.

**Early:**
- The ring buffer and the EL3 state are reserved and mapped
  at install time, before the first SMC that matters.
  No lazy mapping. No first-use allocation. When the hook
  is installed, the ring is already there.
- The hook is installed as early as possible in the boot
  flow, so the first SMC after install is captured.
  The goal is to capture the SCP, SPM, DPM, and modem
  SMCs from the first boot that uses Loki sec.

**Continuous:**
- Tracing is on by default, from install, continuously.
  There is no enable flag that must be set by the user
  before tracing starts. The ring records every SMC that
  passes through the hook, subject only to the filter mask
  (which defaults to "record all").
- The ring is a lock-free circular buffer. When it fills,
  it overwrites the oldest entries. It never stops.
  The reader (U-Boot, or the kernel, or a userspace tool)
  reads it via the READ_RING command.

**What is tracked:**
- Every SMC that goes through BL31's SiP handler: FID,
  arguments (x1-x3), return value, and a timestamp
  (`cntpct`). The tracer records the call and the result.
- The firmware loading SMCs are the priority, because
  they are the ones that prove whether U-Boot's firmware
  loading worked: SCP `0xC200040F`, SPM `0x82000410`,
  modem `0xC200040B`, and any others LK used.

## What Loki sec does, in order

1. **EL3 hook install.** Patch BL31's SiP handler entry
   to jump to Loki's hook. The hook is small (Stage-1),
   fits in the BL31 RX tail budget (2 KiB). It handles
   Loki's own FID and resumes to stock for everything else.
2. **Ring and state reservation.** Reserve the ring buffer
   in DRAM, map it via BL31's dynamic mmap, and initialize
   the EL3 state. This happens at install, not lazily.
3. **SMC tracing, continuous.** Every SMC through the hook
   is recorded in the ring, with FID, args, return, and
   timestamp. No enable flag. Always on.
4. **Stage-2 EL3 extension load.** Load the larger EL3
   extension (the heavy commands: FW_MAP_DUMP, DEVAPC_SET,
   SEC_PEEK, TEE_SCAN, SPM snapshot). This is loaded via
   the Stage-1 hook's STAGE_COPY / EXT_LOAD commands.
5. **Handoff to U-Boot.** The EL3 hook stays resident.
   U-Boot (and later the kernel) can issue Loki SMCs via
   the private FID to read the ring, control tracing, or
   run Stage-2 commands.

## Relationship to firmware loading

Firmware loading needs SMC. The LK trace showed:
- SCP: SMC `0xC200040F`, subs 1, 3, 4, 5.
- SPM: SMC `0x82000410(0xDA065731, 1, base, 0x10000)`.
- Modem: SMC `0xC200040B`, args 6, 1 (via `ccci_let_md_go`).
- DPM: direct register poke, no SMC.

The exact semantics of those SMCs are ATF-side and
unproven from LK alone. Loki sec's SMC tracer is how we
learn them: by recording the SMCs that LK issues on a
working boot, and comparing them to the SMCs that U-Boot
issues. The tracer is the tool that makes firmware loading
debuggable.

The firmware loading SMC docs are in `docs/smc.md`.
The firmware loading TODO is in `TODO.md`.

## Relationship to Loki hyp and Loki init

Loki sec is EL3. Loki hyp is EL2 (hypervisor). Loki init
is the init layer. Each runs standalone. Combinations are
additive, not dependencies, unless explicitly configured.
Nothing is active by default. Normal boot works in every
combination.

Loki sec is first because EL3 is the most capable level,
and because the SMC tracer is needed to debug firmware
loading. Loki hyp and Loki init come after, and they use
Loki sec's SMC interface (HYP_CTRL, HYP_WRITE) to install
themselves.

## Open questions

- Where does the EL3 hook live in the new U-Boot fork?
  In the old repos it was a separate payload, loaded by
  the stub. In the new fork, U-Boot itself is the payload,
  so the EL3 hook must be installed by U-Boot (or by the
  stub, before U-Boot). The install point is not decided.
- What is the ring size? The old ring was sized for the
  BL31 budget. The new one must fit the same budget, and
  must be large enough to hold the early SMCs until they
  are read.
- How does U-Boot read the ring? Via the private SiP FID
  (`0xC2000FF0`), READ_RING command. The exact U-Boot
  command or driver for this is not designed yet.
- Does Loki sec need to survive a kernel boot? Yes, it
  stays resident in BL31. The ring must not be overwritten
  by the kernel. The reservation must be in a region the
  kernel will not allocate.
