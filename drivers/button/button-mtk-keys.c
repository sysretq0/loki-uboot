// SPDX-License-Identifier: GPL-2.0-only
/*
 * MediaTek keypad matrix and MT6358/MT6366 PMIC button drivers.
 *
 * - mediatek,mt6779-keypad: polls active-low matrix key bits in KPD_MEM1..5
 *   (base + 0x04 + (bit / 16) * 4) using standard linux,keymap bindings.
 * - mediatek,mt6358-keys: polls MT6358/MT6366 TOPSTATUS (0x28) via parent
 *   UCLASS_PMIC pwrap for power (bit 1) and home (bit 3) subnodes.
 */

#include <button.h>
#include <dm.h>
#include <dm/device_compat.h>
#include <dm/lists.h>
#include <malloc.h>
#include <stdio.h>
#include <string.h>
#include <asm/io.h>
#include <dt-bindings/input/linux-event-codes.h>
#include <linux/bitops.h>
#include <power/pmic.h>

#define KPD_MEM1_OFS		0x04
#define KPD_SINGLE_COLS		9
#define KPD_DOUBLE_COLS		13

#define MT6358_TOPSTATUS	0x28
#define MT6358_PWRKEY_BIT	1
#define MT6358_HOMEKEY_BIT	3

/* ---- MediaTek Keypad Matrix Driver (mediatek,mt6779-keypad) ---- */

struct mtk_kpd_btn_plat {
	u32 bit;
	u32 code;
};

struct mtk_kpd_btn_priv {
	void __iomem *base;
	u32 bit;
	u32 code;
};

static enum button_state_t mtk_kpd_btn_get_state(struct udevice *dev)
{
	struct mtk_kpd_btn_priv *priv = dev_get_priv(dev);
	u32 reg_ofs = KPD_MEM1_OFS + (priv->bit / 16) * 4;
	u16 val = readw(priv->base + reg_ofs);

	/* KPD matrix bits are active-low: 0 = pressed, 1 = released */
	return (val & BIT(priv->bit % 16)) ? BUTTON_OFF : BUTTON_ON;
}

static int mtk_kpd_btn_get_code(struct udevice *dev)
{
	struct mtk_kpd_btn_priv *priv = dev_get_priv(dev);

	return priv->code;
}

static int mtk_kpd_btn_probe(struct udevice *dev)
{
	struct mtk_kpd_btn_priv *priv = dev_get_priv(dev);
	struct mtk_kpd_btn_plat *plat = dev_get_plat(dev);
	struct button_uc_plat *uc_plat = dev_get_uclass_plat(dev);

	/* Top-level controller node carries no label */
	if (!uc_plat->label)
		return 0;

	priv->base = dev_read_addr_ptr(dev_get_parent(dev));
	if (!priv->base)
		return -EINVAL;

	priv->bit = plat->bit;
	priv->code = plat->code;

	return 0;
}

static int mtk_kpd_btn_bind(struct udevice *parent)
{
	u32 keys_per_group, *keymap;
	int size, count, i, ret = 0;

	/* Child key devices have no DT node */
	if (!ofnode_valid(dev_ofnode(parent)))
		return 0;

	size = dev_read_size(parent, "linux,keymap");
	if (size <= 0 || (size % sizeof(u32)))
		return 0;

	count = size / sizeof(u32);
	keymap = malloc(size);
	if (!keymap)
		return -ENOMEM;

	ret = dev_read_u32_array(parent, "linux,keymap", keymap, count);
	if (ret)
		goto out;

	keys_per_group = dev_read_u32_default(parent, "mediatek,keys-per-group", 1);

	for (i = 0; i < count; i++) {
		u32 row = (keymap[i] >> 24) & 0xff;
		u32 col = (keymap[i] >> 16) & 0xff;
		u32 code = keymap[i] & 0xffff;
		struct button_uc_plat *uc_plat;
		struct mtk_kpd_btn_plat *plat;
		struct udevice *dev;
		char name[24];
		char *label;

		snprintf(name, sizeof(name), "kpd-r%u-c%u", row, col);
		label = strdup(name);
		if (!label) {
			ret = -ENOMEM;
			goto out;
		}

		ret = device_bind_driver_to_node(parent, "mtk_kpd_btn",
						 label, ofnode_null(), &dev);
		if (ret) {
			free(label);
			goto out;
		}

		plat = dev_get_plat(dev);
		plat->bit = (keys_per_group == 2) ?
			    (row * KPD_DOUBLE_COLS + col * 2) :
			    (row * KPD_SINGLE_COLS + col);
		plat->code = code;

		uc_plat = dev_get_uclass_plat(dev);
		uc_plat->label = label;
	}

out:
	free(keymap);
	return ret;
}

static const struct button_ops mtk_kpd_btn_ops = {
	.get_state	= mtk_kpd_btn_get_state,
	.get_code	= mtk_kpd_btn_get_code,
};

static const struct udevice_id mtk_kpd_btn_ids[] = {
	{ .compatible = "mediatek,mt6789-keypad" },
	{ .compatible = "mediatek,mt6779-keypad" },
	{ }
};

U_BOOT_DRIVER(mtk_kpd_btn) = {
	.name		= "mtk_kpd_btn",
	.id		= UCLASS_BUTTON,
	.of_match	= mtk_kpd_btn_ids,
	.bind		= mtk_kpd_btn_bind,
	.probe		= mtk_kpd_btn_probe,
	.ops		= &mtk_kpd_btn_ops,
	.plat_auto	= sizeof(struct mtk_kpd_btn_plat),
	.priv_auto	= sizeof(struct mtk_kpd_btn_priv),
};

/* ---- MediaTek MT6358 / MT6366 PMIC Key Driver ---- */

struct mtk_pmic_btn_priv {
	struct udevice *pmic;
	u32 reg;
	u32 bit;
	u32 code;
};

static enum button_state_t mtk_pmic_btn_get_state(struct udevice *dev)
{
	struct mtk_pmic_btn_priv *priv = dev_get_priv(dev);
	int val;

	if (!priv->pmic)
		return BUTTON_OFF;

	val = pmic_reg_read(priv->pmic, priv->reg);
	if (val < 0)
		return BUTTON_OFF;

	/* MT6358/MT6366 TOPSTATUS bits are active-high when debounced pressed */
	return (val & BIT(priv->bit)) ? BUTTON_ON : BUTTON_OFF;
}

static int mtk_pmic_btn_get_code(struct udevice *dev)
{
	struct mtk_pmic_btn_priv *priv = dev_get_priv(dev);

	return priv->code;
}

static int mtk_pmic_btn_probe(struct udevice *dev)
{
	struct mtk_pmic_btn_priv *priv = dev_get_priv(dev);
	struct button_uc_plat *uc_plat = dev_get_uclass_plat(dev);
	const char *name = ofnode_get_name(dev_ofnode(dev));
	u32 default_code;

	if (!uc_plat->label)
		return 0;

	/* Key subnodes live under PMIC 'keys', whose parent is UCLASS_PMIC pwrap */
	priv->pmic = dev_get_parent(dev_get_parent(dev));
	if (!priv->pmic)
		return -ENODEV;

	priv->reg = MT6358_TOPSTATUS;
	if (!strcmp(name, "power")) {
		priv->bit = MT6358_PWRKEY_BIT;
		default_code = KEY_POWER;
	} else if (!strcmp(name, "home")) {
		priv->bit = MT6358_HOMEKEY_BIT;
		default_code = KEY_VOLUMEUP;
	} else {
		return -EINVAL;
	}

	priv->code = dev_read_u32_default(dev, "linux,keycodes", default_code);

	return 0;
}

static int mtk_pmic_btn_bind(struct udevice *parent)
{
	ofnode node;
	int ret;

	dev_for_each_subnode(node, parent) {
		struct button_uc_plat *uc_plat;
		struct udevice *dev;
		const char *name;

		if (!ofnode_is_enabled(node))
			continue;

		name = ofnode_get_name(node);
		if (strcmp(name, "power") && strcmp(name, "home"))
			continue;

		ret = device_bind_driver_to_node(parent, "mtk_pmic_btn",
						 name, node, &dev);
		if (ret)
			return ret;

		uc_plat = dev_get_uclass_plat(dev);
		uc_plat->label = name;
	}

	return 0;
}

static const struct button_ops mtk_pmic_btn_ops = {
	.get_state	= mtk_pmic_btn_get_state,
	.get_code	= mtk_pmic_btn_get_code,
};

static const struct udevice_id mtk_pmic_btn_ids[] = {
	{ .compatible = "mediatek,mt6358-keys" },
	{ .compatible = "mediatek,mt6366-keys" },
	{ }
};

U_BOOT_DRIVER(mtk_pmic_btn) = {
	.name		= "mtk_pmic_btn",
	.id		= UCLASS_BUTTON,
	.of_match	= mtk_pmic_btn_ids,
	.bind		= mtk_pmic_btn_bind,
	.probe		= mtk_pmic_btn_probe,
	.ops		= &mtk_pmic_btn_ops,
	.priv_auto	= sizeof(struct mtk_pmic_btn_priv),
};
