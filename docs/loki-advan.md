# Advan X1 board details — what advan-x1-uboot already covers

Yes, pretty much right. `advan-x1-uboot` is a clean upstream U-Boot
patch series, base `c1958b5f6cce`, 17 patches, for Advan X1 MT6789.

It covers, in this tree, directly, not as a patch series:

- SoC: `arch/arm/mach-mediatek/mt6789/`, clocks, PMIC, serial
- Clock driver: `drivers/clk/mediatek/clk-mt6789.c`, apmixedsys,
  topckgen, infracfg_ao, synced with Linux MT6789 bindings
- PMIC: `drivers/power/pmic/mtk-pwrap.c`, MT6366/MT6358, keys child
- Serial: `drivers/serial/serial_mtk.c`, UART0 `0x11002000`, 921600
- Buttons: `drivers/button/button-mtk-keys.c`, mt6779 keypad,
  `linux,keymap`, MT6358 PMIC keys, power/home
- UFS: `drivers/ufs/ufs-mediatek.c`, UFSHCI 2.2 `0x11270000`,
  SCSI, 128-part GPT, ext4, FAT
- USB: MUSB `0x11200000`, tphy, fastboot, CDC-ACM
- Video: `drivers/video/simplefb.c`, `VIDEO_A8R8G8B8`, 1080x2460
- DTS: `arch/arm/dts/mt6789.dtsi`, `mt6789-advan-x1.dts`
- Board: `board/mediatek/mt6789/`
- Defconfig: `configs/mt6789_advan_x1_defconfig`, `CONFIG_TEXT_BASE=0x60000000`

That is the source for the board port in this tree. The files are
written directly in this tree, as normal U-Boot commits, not kept
as `.patch` files.

## What it does not cover, on its own

- UFS power-on. UFS power is `vemc` from the MT6366 PMIC. U-Boot
  must turn it on itself before its UFS driver probes. Today it
  relies on LK having it on.
- Panel power-on, DSI init, display init. Simplefb only displays
  a framebuffer that already exists, the one LK set up. U-Boot
  today boots with a black screen until the kernel inits display.
- That does not block a kernel boot. It only means booting blind,
  no U-Boot menu or splash on screen, until the kernel starts.
- Kernel is source of truth for display: DSI0, MIPI TX, ICNL9922C
  panel, reset GPIO 85, LDO GPIO 150, TPS65132 +/-5.8V on I2C6,
  backlight DISP PWM0, framebuffer `0xfe007000`, 1080x2460.
  Port the sequence, addresses, GPIOs, regulators, timings.
  Do not copy kernel driver code.

Those gaps are Phase 2, after the entry hook test passes.
