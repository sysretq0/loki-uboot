# Kernel details, for Loki-U-Boot

Source: `advan-x1-android-mainline`, synced 2026-12-05.
Branch `main`, commit `d3b7d33`, "docs: update to Stage 6d (93 patches, sensors + audio)".
Stage 6d active. Stages 6e/6f pending, reverted 2026-12-04.

Files used:
- `dts/mt6789-advan-x1.dts`
- `dts/mt6789.dtsi`
- `patches/03b-display/0007-drm-panel-Add-Chipone-ICNL9922C-MIPI-DSI-panel-drive.patch`
- `patches/03-soc-core/0031-regulator-tps65132-Ensure-I2C-wakeup-and-sync-enable.patch`

Kernel is source of truth for display and UFS power.
Kernel is NOT source for SCP, SPM, modem, consys loading.
Stock LK is source for those, by reverse engineering, see PLAN.

## Display chain

- DSI0, MIPI TX0, panel `chipone,icnl9922c`, `panel@0` on `dsi0`
- Framebuffer `0xfe007000`, 1080x2460, stride 4352, `a8r8g8b8`
- Backlight: `pwm-backlight`, `disp_pwm0`, period 39385, default level 128
- Panel reset GPIO 85, active low
- Panel LDO GPIO 150, active high
- LCD bias: TPS65132 on I2C6, address `0x3e`, 400 kHz
  - `outp` +5.8V, enable GPIO 108, active high, `regulator-boot-on`
  - `outn` -5.8V, enable GPIO 109, active high, `regulator-boot-on`
  - Bias pins first, then panel power, then reset, then DSI.
    That order is in the kernel panel driver, port it, do not guess.

## UFS power

- `ufshci@11270000`, compatible `mediatek,mt6789-ufshci`, fallback `mediatek,mt8183-ufshci`
- `vcc-supply = <&mt6366_vemc_reg>`
- `vemc`: MT6366 PMIC regulator, 2.9V to 3.3V, ramp delay 60
- U-Boot must turn `vemc` on itself, via pwrap / MT6366, before UFS probes.
  Today the U-Boot port relies on LK having it on. That is a gap.
- UFS clocks, from `mt6789.dtsi`: `CLK_IFRAO_UFS`, `UFS_SAP_BCLK`,
  `UNIPRO_TICK`, `UNIPRO_SYSCLK`, `UFS_AES`, `CLK_TOP_AES_UFSFDE_SEL`,
  `CLK_TOP_UFS_SEL`. Resets: `MT6789_INFRA_RST1_UFS_SWRST`,
  `RST2_UFS_UNIPRO_SWRST`, `RST3_UFS_AES_SWRST`.

## Keys, PMIC, other

- Keypad `10010000`, `mediatek,mt6789-keypad`, fallback `mt6779-keypad`
- PMIC `mediatek,mt6366`, fallback `mediatek,mt6358`, pwrap `10026000`
- UART0 `11002000`, 921600
- WDT `10007000`, `WDT_NONRST_REG2` `0x10007024`

## Tools in the kernel repo

- `scripts/build.sh`, `scripts/verify_patches.sh`,
  `scripts/setup-google-clang.sh`, `scripts/toolchain-env.sh`
- Those are kernel tools, not Loki tools. Do not copy them into Loki.
  Loki tools live in `tools/`, and are the mkimg packer and hook packer only.

## What was synced

- Local `main` was behind `origin/main` by 1 commit, `6c7644e`.
- Fast-forwarded to `d3b7d33`. No new commits from remote beyond that.
- Deleted local branch `docs/update-stage-6d`, it was at `d3b7d33`,
  same as `origin/main`, and its remote branch was already gone.
