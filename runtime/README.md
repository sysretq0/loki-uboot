# Loki runtime CLI (sec only)

Static C++ binary `loki` for the Loki U-Boot fork. It inspects
Loki sec (EL3), dumps the SMC trace ring, and manages the
persistent sec config. It runs on mainline Linux (with
`/dev/mem`) and on Android (without `/dev/mem`, from a saved
ring file).

This fork has sec and a minimal EL2 `loki_hyp`. Init, pmsg, mmio,
logs, collect, dtsmap, and the rest of old Loki are retired and not
ported.

## Build

```sh
cd runtime
make                # host build -> build/bin/host/loki
make ARCH=aarch64   # needs aarch64-linux-gnu-g++ in PATH
```

The binary is static (`-static`, no dynamic dependencies), so
the same binary runs on the phone's mainline Linux and on
Android. The host build is for testing help and argument
parsing on this VM; the phone needs the aarch64 build.

## Use

```sh
loki                              # full help
loki sec                          # sec subsystem help
loki sec status                   # hook, tracing, rings, config
loki sec config show              # persistent config in `para`
loki sec config on                # enable sec persistently
loki sec config off               # disable sec persistently
loki sec smc dump                 # early ring, then last 16 continuous
loki sec smc dump secure          # only secure-world SMCs (NS flag clear)
loki sec smc dump normal          # only normal-world SMCs (NS flag set)
loki sec smc dump --tail 50       # last 50 continuous-ring records
loki sec smc dump --all           # all continuous-ring records
loki sec smc dump --verify         # validate header/record CRC32 + seq
loki sec smc dump --follow        # stream new records until Ctrl+C
loki sec smc dump --file ring.bin # dump a saved ring file
loki sec smc dump --file ring.bin --verify  # CRC/seq/boot_id verify
loki sec smc save ring.bin        # save the live ring to a file
```

Global options go before the command:

```sh
loki --dev /dev/block/by-name/para sec config show
loki --ring-phys 0xBFF40000 sec smc dump
loki --cntfrq 13000000 sec smc dump
```

Exit codes: 0 success, 1 runtime error (cannot read ring,
cannot find `para`), 2 usage error (unknown command or bad
argument).

## Ring layout

512 KiB at physical address 0xBFF40000, ends at 0xBFFC0000,
before the ATF log at 0xC0000000, no overlap.

- Early ring: 64 KiB at ring base. 584 records. Frozen after
  early boot. Holds the firmware loading SMCs (SCP, SPM,
  modem). Never overwritten.
- Continuous ring: 448 KiB at ring base + 64 KiB. 4094 records.
  Circular. Always recording. Overwrites the oldest entries.

Each record is 112 bytes (v4): cntpct (u64), fid (u32), cpu (u16),
flags (u16), a1..a4 (u64), r0..r3 (u64), elr/spsr (u64), seq (u64),
boot_id (u32), crc32 (u32). The flags field has
the NS flag at bit 2: 1 is normal world (EL1/EL2, U-Boot and
the kernel), 0 is secure world (EL3, TEE). The EARLY flag is
bit 3. Bits 8..11 mark untouched return registers r0..r3
(the handler left the caller's input value in that register).
Bit 7 marks a pre-call record with no return values. The
header is 128 bytes (v4): magic "SMCL" (0x4C434D53), version 4,
capacity, rec_size 112, boot_cntpct/boot_id, identity CRC, Stage-2
attach metadata, hyp reservation, write_seq, filter_mask, flags.
Header CRC covers bytes 0..31; each record CRC32 covers bytes 0..103.

Compact output is the default. `--full` prints one key=value
line per record (all args and returns), `--summary` groups by
fid+a1 and lists distinct args/returns with counts, and
`--coverage` lists every observed FID with known/unknown status,
count and first occurrence. Stage-2 writes synthetic coalescing
records with the `SYNTHETIC` flag; compact/full output marks them
`synth repeats=N total=M` (a2=repeats, a3=total).

Sec tracing is for timing: when SMCs happen, in what order.
That is how firmware loading is debugged. The output format
matches the U-Boot `sec ring` command, so a ring dumped here
lines up with one dumped in U-Boot.

## SMC name decoding

Each record shows a decoded name after r0, not bare hex.
The names come from old Loki's FID tables: 67 MediaTek SiP
entries, 22 PSCI entries, plus SMCCC arch, Trustonic/Mobicore/
TOS, and the LOKI mux. The firmware SMCs are all named:

```sh
0xC200040F  MTK_SIP_BL_TINYSYS_SCP_CONTROL_AARCH64   # SCP
0x82000410  MTK_SIP_BL_LPM_CONTROL_AARCH32           # SPM
0xC200040B  MTK_SIP_LK_CCCI_CONTROL_AARCH64          # modem
0xC4000001  PSCI_CPU_SUSPEND
0xC2000FF0  LOKI_EL3_SIP_MUX_AARCH64
```

Unknown FIDs print as `SMC_0x%08X`. The same decoding is
in the U-Boot `sec ring` command, so the names match in
both places.

## Secure / normal filtering

The NS flag (bit 2) tells which world issued the SMC: 1 is
normal world (U-Boot, kernel), 0 is secure world (EL3, TEE).
Filter with a word after `dump`:

```sh
loki sec smc dump            # all, both worlds (default)
loki sec smc dump secure     # only secure world (NS flag clear)
loki sec smc dump normal     # only normal world (NS flag set)
```

The same filter exists in U-Boot: `sec ring 16 secure`,
`sec ring 16 normal`, `sec ring 16 all`. The filter was
verified with a synthetic ring: `secure` shows only NS=0
records, `normal` shows only NS=1 records, default shows
both, in both the early ring and the continuous ring.

## Persistent config (`para`)

Sec config lives in the `para` partition (GPT partition 3,
512 KiB), at offset 0. 24 bytes:

| offset | field       | value                          |
|--------|-------------|--------------------------------|
| 0      | magic       | "LKE3" (0x33454B4C)            |
| 4      | version     | 1                              |
| 8      | enabled     | 0 or 1                         |
| 12     | filter_mask | default 0xF (skip LPM/DCM/WDT/PSCI) |
| 16     | flags       | 0                              |
| 20     | crc32       | IEEE CRC32 over the first 20 bytes |

`loki sec config on/off` writes this config. It is the
manual boot_para write. The U-Boot menu does not write it;
the menu toggles are in memory only. The config takes effect
on the next boot: U-Boot reads it early and enables tracing
before firmware loading, so the early SMCs are captured.

This location is temporary until the boot_para vfat image
exists. The full boot_para format is a later phase.

## Android without /dev/mem

Android has no `/dev/mem`. `read_dram_region` falls back to
`/proc/atf_log/raw_dump_all`, which exposes the atf-log-reserved
region (base `0xBFE00000`) containing the ring at `0xBFF40000`.
So `loki sec status` and `loki sec smc dump` work on stock
Android when that proc file is readable. The saved-file flow
still works too: `loki sec smc save ring.bin` on mainline, then
`loki sec smc dump --file ring.bin` on Android. `config
show/on/off` use the `para` block device.

The U-Boot `sec save` command (saving the ring from U-Boot)
does not exist yet. When it does, it will write the ring to
a file or partition U-Boot can reach, and the same `--file`
flow applies.

## What is not implemented

- Only sec is implemented in this fork's runtime. The following
  modules from the old Loki architecture are not implemented here:
  init, pmsg, mmio, logs, collect, dtsmap, fwmap, crash,
  spm, sramrom, tee_scan, Stage-2 commands.
- `loki_hyp` is a passive EL2 owner on both paths (boot record in
  RKP_NS, EL1 drop, ring presence/heartbeat). EL2 SMC trapping/forwarding
  and previous-boot ring snapshots are not implemented yet.
- `sec status` cannot tell tracing on/off directly: userspace
  cannot issue SMCs. It reads write_seq twice; if it advances,
  the hook is logging. If the ring is empty, status says so.
- The ring base 0xBFF40000 and the 512 KiB size live inside the
  ATF-log reserved region by design (old Loki placement).
- This fork's hook has not been confirmed on hardware. Whether
  the early ring captures the SCP, SPM, and modem SMCs is unproven.
