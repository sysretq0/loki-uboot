# Loki EL2 hyp (`loki_hyp`)

Minimal EL2 owner loaded by the stock-LK stub. It is a separate mkimg
subpartition (`loki_hyp`) in `lk.img`, not part of the LK cave.

## Boot flow (stock-LK/Android path)

1. The stock-LK stub loads `loki_sec` (EL3 Stage-2) first, as before.
2. If the key decision returns to stock LK (Android path), the stub loads
   `loki_hyp` from the same active `lk`/`lk_a`/`lk_b` container, stages it
   into RKP_NS at `0xD0200000` through `STAGE_COPY`, and registers the
   entry with `HYP_CTRL` (command 12, handled by Stage-2).
3. Stock LK later issues `MTK_SIP_KERNEL_BOOT` (0xC2000115) from EL1h.
   The EL3 Stage-1 hook saves the real kernel entry/args in the mapped
   ring-tail page (0xBFFC0000) and redirects the BL31 EL2 handoff to the
   hyp entry.
4. The hyp increments a persistent boot record in the reserved RKP_NS
   tail (0xD03D0000, 192 KiB), publishes `hyp_present`/`hyp_version`/
   `hyp_heartbeat` in both SMC ring headers, configures EL2 passthrough
   state, and drops the real kernel at EL1h with the original args.

The U-Boot path does not load or enable hyp. U-Boot stays at EL2 with
its existing native boot flow.

## What this first cut does and does not do

Implemented:

- separate `loki_hyp` subpartition with `LKH2` header, SHA/build-id and
  CRC verification by `pack.py`;
- EL3 `STAGE_COPY` to non-secure RKP_NS (destination bit31 selects
  `MT_NS`), `HYP_CTRL` registration, and the KERNEL_BOOT redirect;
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
