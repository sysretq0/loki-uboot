# Entry hook — how it is introduced, and how to test without losing boot

## Hook site, v1 default

- `HOOK_TARGET_INIT_CALL`
- Caller VA `0xFFFF000050F04A2C`, in stock LK `bootstrap2()`
- After `platform_init()`, before `apps_init()`
- Original target `target_init` at `0xFFFF000050F46378`, an empty `ret` stub
- Display, backlight, PMIC up, UFS online at this point

The packer replaces that `bl target_init` with a branch to a loader
stub. The loader stub loads the `loki` subpartition from the same
`lk.img` container, then calls `loki_entry()`.

The hook does not decide. Loki decides. The hook only loads Loki.

## What the entry returns

- `LOKI_RETURN_TO_LK` (0): return to stock LK. Android boots.
- `LOKI_ENTER_UBOOT` (1): enter U-Boot. Do not return to LK.
  U-Boot starts, and its own boot menu is the menu.
  There is no separate Loki menu. Do not add a Loki TUI.
  U-Boot menu, in `include/configs/mt6789.h`: `bootmenu -1`,
  Boot Android, Boot Mainline, Boot UEFI, Loki Firmware,
  USB Fastboot, USB Serial Console, Reboot, Power Off.

## Alternative, earlier hook

- `HOOK_BL2_EXT_STAGING`, `app_load_bl33` at `0xFFFF000062F04EE8`
- In `bl2_ext`, EL3, before stock LK is loaded
- Still intercept, just earlier. Loki does not decide there either.
  It returns to `bl2_ext`, which continues normal staging.
- Not v1 default. Earlier hook runs with almost nothing up, no display,
  no UFS, no LK storage. A wrong hook there breaks the whole handoff
  with no running LK to fall back to.

## Test, in order, without losing boot

1. Pack Loki. Entry returns 0 when no key is held.
2. Flash, boot, no key held. Expected: Android boots, exactly as
   without Loki. If it does not, the hook or the loader is wrong.
   Do not proceed until this passes.
3. Boot, Vol Down held. Expected: U-Boot starts, and its boot
   menu appears on UART and on screen. It logs
   "loki: key held, intercept, entering U-Boot".
   Boot Android in that menu boots the system, like og Loki: active slot, boot.img, slot_suffix.
4. Boot, Vol Down held, choose Power Off in the U-Boot menu.
   Expected: phone powers off.
5. Only then, trust the hook in daily use.

At every step, a failure must fall back to stealth boot to Android.
Never stop, never brick on a bad config, a bad key read, or a missing
payload.
