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

## Alternative, earlier hook

- `HOOK_BL2_EXT_STAGING`, `app_load_bl33` at `0xFFFF000062F04EE8`
- In `bl2_ext`, EL3, before stock LK is loaded
- Still intercept, just earlier. Loki does not decide there either.
  It returns to `bl2_ext`, which continues normal staging.
- Not v1 default. Earlier hook runs with almost nothing up, no display,
  no UFS, no LK storage. A wrong hook there breaks the whole handoff
  with no running LK to fall back to.

## Test, in order, without losing boot

1. Pack Loki with `LOKI_MENU_WIRED=0`. Entry always returns 0.
2. Flash, boot, no key held. Expected: Android boots, exactly as
   without Loki. If it does not, the hook or the loader is wrong.
   Do not proceed until this passes.
3. Boot, Vol Down held. Expected for now: still Android,
   but the entry now sees Vol Down held. Log it on UART if possible.
   It logs "loki: key held, intercept", then
   "loki: menu not wired, returning to stock LK".
4. Wire the keypad reader, repeat step 3. Expected: still Android,
   but the entry now sees Vol Down held. Log it on UART if possible.
   The keypad reader is now wired. It reads KPD_MEM1 bit 0,
   twice, and both reads must agree.
5. Wire the menu, set `LOKI_MENU_WIRED=1`. Boot, Vol Down held.
   Expected: menu on screen and on UART. Boot System returns 0,
   Android boots. Power Off powers off.
6. Only then, chainload. Menu, Boot U-Boot payload. Expected: payload
   boots, or the menu returns with an error, never a hang.

At every step, a failure must fall back to stealth boot to Android.
Never stop, never brick on a bad config, a bad key read, or a missing
payload.
