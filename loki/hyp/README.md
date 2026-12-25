# Loki EL2 hyp (`loki_hyp`)

Minimal EL2 owner loaded by the stock-LK stub. It is a separate mkimg
subpartition (`loki_hyp`) in `lk.img`, not part of the LK cave.

## Boot flow (both stock-LK/Android and U-Boot paths)

1. The stock-LK stub loads `loki_sec` (EL3 Stage-2) first, as before.
2. The stub then loads `loki_hyp` from the same active `lk`/`lk_a`/`lk_b`
   container, stages it into RKP_NS at `0xD0200000` through `STAGE_COPY`,
   and registers the entry with `HYP_CTRL` (command 12, handled by
   Stage-2). This happens on **both** paths.
3. **Stock-LK/Android path**: stock LK later issues
   `MTK_SIP_KERNEL_BOOT` (0xC2000115) from EL1h. The EL3 Stage-1 hook
   saves the real kernel entry/args in the mapped ring-tail page
   (0xBFFC0000) and redirects the BL31 EL2 handoff to the hyp entry.
4. **U-Boot path**: U-Boot continues running at EL2 while it loads
   firmware and prepares the kernel/FDT. At its final `bootm` handoff it
   calls `HYP_PREP` (command 13); EL3 writes the LKHP record with the
   real kernel entry/FDT and returns the hyp entry. After cache cleanup
   U-Boot jumps to that entry at EL2 (`EL2->EL2`), and hyp drops the
   kernel to EL1h.
5. In both paths the hyp increments a persistent boot record in the
   reserved RKP_NS tail (0xD03D0000, 192 KiB), publishes
   `hyp_present`/`hyp_version`/`hyp_heartbeat` in both SMC ring headers,
   configures EL2 passthrough state, and drops the real kernel at EL1h
   with the original args.

U-Boot still runs at EL2 during boot; hyp only takes over at the final
kernel handoff. The stock-LK path reaches hyp earlier, at KERNEL_BOOT.

## What this first cut does and does not do

Implemented:

- separate `loki_hyp` subpartition with `LKH2` header, SHA/build-id and
  CRC verification by `pack.py`;
- EL3 `STAGE_COPY` to non-secure RKP_NS (destination bit31 selects
  `MT_NS`), `HYP_CTRL` registration, the KERNEL_BOOT redirect for stock
  LK, and `HYP_PREP` plus the EL2->EL2 `bootm` jump for U-Boot;
- EL2 entry, per-CPU stack, EL2 passthrough register setup, EL1 clean
  reset state, and EL1h drop with saved boot args;
- persistent RKP_NS boot record (`LRK2`, boot counter, ring boot_id,
  cntpct, last kernel entry/args, last hyp entry);
- ring header presence/heartbeat fields so `loki sec smc status` shows
  `hyp: present=1 ...`.

Not yet implemented:

- SMC trapping at EL2 (`HCR_EL2.TSC`) and forwarding; EL1 SMCs still go
  directly to EL3. This is the next step for EL2-side handling/attribution.
- PSCI CPU_ON/SUSPEND redirection to a secondary EL2 entry, needed if
  SMC trapping is enabled on secondary CPUs.
- Full previous-boot ring snapshot in RKP_NS. The persistent area and
  boot counter are in place; snapshotting the ring remains next.

## Layout

| Region | Address | Purpose |
| --- | --- | --- |
| hyp code | `0xD0200000` | `loki_hyp.bin`, max 128 KiB |
| EL2 stacks | `0xD0224000` | 8 x 4 KiB growing down |
| CPU state | `0xD0221000` | per-CPU slot advertised as `hyp_slot_pa` |
| RKP_NS tail | `0xD03D0000` | 192 KiB persistent record (`LRK2`) |
| boot record | `0xBFFC0000` | EL3->EL2 handoff (`LKHP`), mapped with ring |

The kernel DTS already reserves RKP_NS no-map, so these fields stay out
of the kernel linear map.
