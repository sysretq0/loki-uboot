# Loki — a fork of U-Boot

Loki is a fork of U-Boot. That fork is the bootloader itself.

One repo. One build. Portable. Advan X1 is first only.

Pure upstream U-Boot, base `c1958b5f6cce`. No patch series.
Advan X1 board support is written directly in this tree, in
`arch/arm/mach-mediatek/mt6789/`, `board/mediatek/mt6789/`,
`arch/arm/dts/mt6789*.dts*`, and `configs/mt6789_advan_x1_defconfig`.
The details for that board support come from `advan-x1-uboot`,
which already covers them pretty much right. See `docs/loki-advan.md`.

The loader stub lives in a dead-code cave inside stock LK.
It calls stock LK only for what cannot be done without it:
`bio_open_by_label`, `bio_read`, `bio_close` to load the
payload, and `detect_key` to read the keys. Those addresses
live only in the board files, `loki/boards/aarch64/<board>/`,
never in generic code.

## Current state

The menu is U-Boot itself. There is no separate Loki TUI.
When Loki intercepts, it enters U-Boot, and U-Boot shows
its own boot menu, `bootmenu -1`, with Boot Android,
Boot Mainline, Boot UEFI, Loki Firmware, USB Fastboot,
USB Serial Console, Switch Slot, Reboot, and Power Off.
See `include/configs/mt6789.h`.

- `loki_sec` (EL3 SMC tracer) is implemented: the packer installs
  the hook into `bl2_ext`; U-Boot enables it from `para` and
  reads the ring. See `docs/loki-sec-design.md`.
- Stock firmware loading (SCP, SPM, DPM, modem) and consys/wifi
  DT carveouts are implemented in `board/mediatek/mt6789/firmware.c`.
  See `docs/firmware-loading.md`.
- `loki_hyp` (EL2) is implemented as a minimal passive owner on both
  boot paths: the stub loads `loki_hyp` into RKP_NS; stock LK/Android
  reaches it through the EL3 KERNEL_BOOT redirect, and U-Boot reaches it
  at its final kernel handoff via HYP_PREP. It drops the kernel to EL1h
  while keeping a persistent boot record in RKP_NS. EL2 SMC trapping is
  not implemented yet.
- `loki_init` (EL1) is not implemented yet; its menu entry is a RAM
  flag only.

## Entry hook — test without losing boot

Loki is loaded as a `loki` subpartition, by a hook in stock LK.
Default hook:
- `HOOK_TARGET_INIT_CALL`, caller VA `0xFFFF000050F04A2C`,
  in stock LK `bootstrap2()`, after `platform_init()`,
  before `apps_init()`. Display, backlight, PMIC up, UFS online.

The hook does not decide. It calls `loki_entry()`, and only
after the intercept trigger fired does it load the payload.
Loki decides, and only Loki.

`loki_entry()` in `loki/entry.c`:
1. Check the configured key combination, with LK `detect_key`,
   once. Advan X1: Vol Down only, by default. The combination
   is a bitmask, compile-time config in `board.h`. It can be
   Vol Down, Vol Down + Vol Up, Vol Down + Power, or any other
   combination of Vol Up, Vol Down, and Power. Every key in the
   mask must be held.
2. Keys are read with LK `detect_key`, one call per key. It does
   not init or debounce the keypad: stock LK has no keypad init.
   Vol Down reads KPD_MEM1 bit 0 directly; Vol Up and Power go
   through LK's pwrap/PMIC path. See `loki/keypad.c`.
3. The decision is logged on UART0. No key: "loki: stealth".
   Key held: "loki: key held, intercept".
4. No key: return 0. Stock LK continues, Android boots.
   U-Boot never runs. Key held: return 1. Enter U-Boot.
   U-Boot shows its boot menu. That is the menu.

First test, safe by construction:
- Pack Loki, hook stock LK, boot with no key held.
- Expected: Android boots, exactly as without Loki.
- If that fails, the hook or the entry is wrong, not Android.
- Then boot with Vol Down held. Expected: U-Boot starts,
  and its boot menu appears on UART and on screen.
  Boot Android in that menu boots the system, like og Loki.

That is the test that proves the intercept without losing boot.
Only after that test passes do we trust the hook in daily use.

## Modes — only two

- `stealth`: default. Boot straight to the system, no delay, no menu,
  unless the configured key combination is held.
- `menu`: always enter the menu.

No `uboot` mode. U-Boot is the bootloader itself.

Keys are hardware keys only: Vol Up, Vol Down, Power.

## Packing — subpartition only, not replace-lk

Keep stock `lk`. Add Loki as a new named subpartition, `loki`,
in the same `lk.img` container. The hook loads it.

`replace-lk` is rejected. It adds a noticeable delay: Loki runs first
as `lk`, then in stealth it has to load and run a whole second LK,
`lk_og`, before Android can boot.

## Config

Nothing active by default. Default is plain stealth boot.

Mode and key combination are compile-time, in `board.h` and
`loki/config.c`; `boot_para` does not store the key combination.
There is no generic `boot_para` parser. Sec has its own persistent
reader for the `para` partition in `board/mediatek/mt6789/sec.c`
(magic `LKE3`), enabled early from `board_late_init`. The two are
separate; do not conflate them.

`boot_linux` vfat image: the details, planned, not built.
U-Boot env stored in the image itself, parsed at boot time.
Ramdisk / CPIO compatible: should, not must. Failure is
non-fatal.

See `docs/loki-plan.md` and `docs/loki-specs.md` for the full plan
and specs, once those are added to this tree.
