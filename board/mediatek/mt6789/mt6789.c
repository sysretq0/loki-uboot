// SPDX-License-Identifier: GPL-2.0-only
/*
 * Board support for Advan X1 (MediaTek MT6789 / Helio G99).
 */

#include <dm.h>
#include <env.h>
#include <fastboot.h>
#include <fdt_support.h>
#include <init.h>
#include <log.h>
#include <mapmem.h>
#include <scsi.h>
#include <ufs.h>
#include <asm/arch/mt6789.h>
#include <asm/io.h>
#include <linux/libfdt.h>
#include "firmware.h"
#if IS_ENABLED(CONFIG_LOKI_SEC)
#include "sec.h"
#endif

/* MT6789 DISP_OVL0 active Layer 0 physical framebuffer address register */
#define MT6789_OVL0_L0_ADDR	0x14005f40
#define MT6789_FB_WINDOW_MIN	0xfe000000U
#define MT6789_FB_WINDOW_MAX	0xff800000U
#define MT6789_FB_PHYS_0	0xfe007000U
#define MT6789_FB_SIZE_BYTES	0x00a3a000U /* 1088 * 4 * 2464 */

/* MT6789 TOPRGU WDT_NONRST_REG2 reboot mode bits (matches Linux syscon-reboot-mode) */
#define MT6789_WDT_NONRST_REG2	0x10007024U
#define MT6789_REBOOT_MODE_MASK	0x0000000fU
#define MT6789_REBOOT_RECOVERY	0x00000002U
#define MT6789_REBOOT_BOOTLDR	0x00000003U

static u32 mt6789_active_fb(void)
{
	u32 ovl_fb = readl(MT6789_OVL0_L0_ADDR);

	if (ovl_fb >= MT6789_FB_WINDOW_MIN && ovl_fb <= MT6789_FB_WINDOW_MAX)
		return ovl_fb;

	if (mt6789_boot_fb >= MT6789_FB_WINDOW_MIN &&
	    mt6789_boot_fb <= MT6789_FB_WINDOW_MAX)
		return mt6789_boot_fb;

	return MT6789_FB_PHYS_0;
}

int board_fix_fdt(void *rw_fdt_blob)
{
	static const u32 fb_planes[3] = {
		MT6789_FB_PHYS_0,
		MT6789_FB_PHYS_0 + MT6789_FB_SIZE_BYTES,
		MT6789_FB_PHYS_0 + MT6789_FB_SIZE_BYTES * 2U,
	};
	u32 live_fb = mt6789_active_fb();
	u32 i, p;
	int node;

	/*
	 * DISP_OVL0 composites Layer 0 (simplefb) underneath any prior-stage
	 * overlay planes using per-pixel alpha (OVL_CON_AEN).
	 * - Fill the active L0 plane with opaque black (0xFF000000).
	 * - Zero secondary planes (alpha=0) so prior-stage overlay content
	 *   becomes transparent instead of occluding U-Boot's console.
	 */
	for (p = 0; p < ARRAY_SIZE(fb_planes); p++) {
		void __iomem *fb = map_physmem(fb_planes[p],
					       MT6789_FB_SIZE_BYTES,
					       MAP_NOCACHE);
		u64 fill = (fb_planes[p] == live_fb) ?
			   0xff000000ff000000ULL : 0ULL;

		for (i = 0; i < MT6789_FB_SIZE_BYTES; i += sizeof(u64))
			__raw_writeq(fill, fb + i);
		unmap_physmem(fb, MAP_NOCACHE);
	}
	dsb();

	/*
	 * Patch simple-framebuffer reg in-place to the active OVL0 scanout
	 * buffer before DM video probes.
	 */
	node = fdt_node_offset_by_compatible(rw_fdt_blob, -1,
					     "simple-framebuffer");
	if (node >= 0) {
		fdt32_t reg[4] = {
			cpu_to_fdt32(0),
			cpu_to_fdt32(live_fb),
			cpu_to_fdt32(0),
			cpu_to_fdt32(MT6789_FB_SIZE_BYTES),
		};

		fdt_setprop_inplace(rw_fdt_blob, node, "reg",
				    reg, sizeof(reg));
	}

	return 0;
}

/*
 * ft_board_setup - reserve the Loki sec SMC ring in the kernel DT.
 *
 * The 512 KiB ring (see sec.h) must not be overwritten by the kernel.
 * Add it as a no-map reserved-memory node. The ring base is provisional
 * (see loki/sec/targets/mt6789/target_config.h). If the base changes,
 * sec.h must change with it.
 *
 * Only when CONFIG_LOKI_SEC is set. Without sec there is no ring,
 * so there is nothing to reserve.
 */
const char *board_fdt_chosen_bootargs(const struct fdt_property *fdt_ba)
{
	static char merged_bootargs[2048];
	const char *env_ba = env_get("bootargs");
	const char *dtb_ba = (fdt_ba && fdt32_to_cpu(fdt_ba->len) > 0) ?
			     fdt_ba->data : NULL;

	if (!dtb_ba || !*dtb_ba)
		return env_ba;
	if (!env_ba || !*env_ba) {
		snprintf(merged_bootargs, sizeof(merged_bootargs), "%s", dtb_ba);
		return merged_bootargs;
	}
	snprintf(merged_bootargs, sizeof(merged_bootargs), "%s %s", dtb_ba,
		 env_ba);
	return merged_bootargs;
}

int ft_board_setup(void *blob, struct bd_info *bd)
{
	int ret;

	/*
	 * Loki firmware DT fixups: spmfw_version, the consys and
	 * WiFi EMI carveouts, and the consys MMIO bit. Runs on every
	 * bootm path, but is a no-op when the DT has no consys/wifi
	 * nodes and SPM was not loaded (e.g. the mainline path).
	 */
	ret = loki_fw_dt_setup(blob);
	if (ret)
		return ret;

#if IS_ENABLED(CONFIG_LOKI_SEC)
	int parent, node;
	fdt32_t reg[4];

	(void)bd;

	parent = fdt_find_or_add_subnode(blob, 0, "reserved-memory");
	if (parent < 0)
		return parent;
	fdt_setprop_u32(blob, parent, "#address-cells", 2);
	fdt_setprop_u32(blob, parent, "#size-cells", 2);
	fdt_setprop_empty(blob, parent, "ranges");

	node = fdt_add_subnode(blob, parent, "loki-sec-ring");
	if (node < 0)
		return node;
	reg[0] = cpu_to_fdt32(0);
	reg[1] = cpu_to_fdt32((u32)LOKI_SEC_RING_PHYS);
	reg[2] = cpu_to_fdt32(0);
	reg[3] = cpu_to_fdt32(LOKI_SEC_RING_SIZE);
	fdt_setprop(blob, node, "reg", reg, sizeof(reg));
	fdt_setprop_empty(blob, node, "no-map");

	return 0;
#else
	(void)blob;
	(void)bd;
	return 0;
#endif
}

int board_init(void)
{
	struct udevice *dev;
	int ret;

	if (CONFIG_IS_ENABLED(USB_GADGET)) {
		ret = uclass_get_device(UCLASS_USB_GADGET_GENERIC, 0, &dev);
		if (ret)
			log_debug("mt6789: USB gadget probe deferred: %d\n", ret);
	}

	return 0;
}

int board_late_init(void)
{
	struct udevice *vdev = NULL;
	int ret;

	if (CONFIG_IS_ENABLED(VIDEO))
		uclass_first_device_err(UCLASS_VIDEO, &vdev);

	if (CONFIG_IS_ENABLED(UFS)) {
		ret = ufs_probe_dev(0);
		if (ret)
			log_warning("mt6789: UFS probe failed: %d\n", ret);
		else if (CONFIG_IS_ENABLED(SCSI))
			scsi_scan(true);
	}

	/* Loki sec: enable tracing early if the persistent config in the
	 * `para` partition says so. This must run after storage is up
	 * (so the `para` partition can be read) and before firmware
	 * loading, so the early SMCs are captured. If sec is not
	 * enabled, this is a no-op. Only when sec was built in
	 * (CONFIG_LOKI_SEC); without the hook there is nothing to
	 * enable. */
#if IS_ENABLED(CONFIG_LOKI_SEC)
	loki_sec_early_enable();
#endif

	return 0;
}

#if IS_ENABLED(CONFIG_FASTBOOT)
int fastboot_set_reboot_flag(enum fastboot_reboot_reason reason)
{
	u32 mode;

	switch (reason) {
	case FASTBOOT_REBOOT_REASON_BOOTLOADER:
	case FASTBOOT_REBOOT_REASON_FASTBOOTD:
		mode = MT6789_REBOOT_BOOTLDR;
		break;
	case FASTBOOT_REBOOT_REASON_RECOVERY:
		mode = MT6789_REBOOT_RECOVERY;
		break;
	default:
		return -EINVAL;
	}

	clrsetbits_le32(MT6789_WDT_NONRST_REG2, MT6789_REBOOT_MODE_MASK, mode);
	return 0;
}
#endif
