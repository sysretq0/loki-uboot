# Loki U-Boot TODO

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
