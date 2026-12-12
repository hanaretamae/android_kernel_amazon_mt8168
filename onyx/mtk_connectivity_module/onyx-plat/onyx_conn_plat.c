// SPDX-License-Identifier: GPL-2.0
/*
 * onyx (MT8168) on 6.18: the MediaTek kernel services the connectivity
 * drivers (connadp, wmt_drv) called in the 4.14 kernel, on top of mainline
 * drivers.
 *
 * - PMIC: MediaTek's pmic_*_interface()/pmic_*_register_value() on the
 *   MT6357, through the regmap of the mainline MFD (PMIC wrapper). Register
 *   flags are those MT8168's connsys code uses (platform/mt8168.c), with the
 *   addresses of the 4.14 tables (mach/upmu_hw.h); other flags are refused.
 * - EMI MPU: emi_mpu_set_protection() as the 4.14 kernel's (emi/submodule/
 *   mpu_v1.c): the ATF's EMI MPU SIP call for regions the MT8168 EMI MPU
 *   has, -1 for the others. The connsys code asks for region 25, which
 *   MT8168 (16 regions) lacks, so 4.14 does not set it either.
 */
#include <linux/arm-smccc.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <upmu_common.h>

/* ---------------------------------------------------------------- PMIC */

static struct regmap *onyx_pmic_regmap(void)
{
	static struct regmap *map;
	struct device_node *np;
	struct platform_device *pdev;

	if (map)
		return map;
	np = of_find_compatible_node(NULL, NULL, "mediatek,mt6357");
	if (!np)
		return NULL;
	pdev = of_find_device_by_node(np);
	of_node_put(np);
	if (!pdev)
		return NULL;
	/* mt6397-core takes the PMIC wrapper's regmap the same way. */
	if (pdev->dev.parent)
		map = dev_get_regmap(pdev->dev.parent, NULL);
	put_device(&pdev->dev);
	if (!map)
		pr_err("onyx_conn_plat: no MT6357 regmap\n");
	return map;
}

unsigned int pmic_read_interface(unsigned int RegNum, unsigned int *val,
				 unsigned int MASK, unsigned int SHIFT)
{
	struct regmap *map = onyx_pmic_regmap();
	unsigned int v;
	int ret;

	if (!map)
		return -ENODEV;
	ret = regmap_read(map, RegNum, &v);
	if (ret)
		return ret;
	*val = (v >> SHIFT) & MASK;
	return 0;
}
EXPORT_SYMBOL(pmic_read_interface);

/*
 * Always writes (regmap_write_bits): the *_SET/*_CLR registers act on the
 * bits written, whatever they read back.
 */
unsigned int pmic_config_interface(unsigned int RegNum, unsigned int val,
				   unsigned int MASK, unsigned int SHIFT)
{
	struct regmap *map = onyx_pmic_regmap();

	if (!map)
		return -ENODEV;
	return regmap_write_bits(map, RegNum, MASK << SHIFT,
				 (val & MASK) << SHIFT);
}
EXPORT_SYMBOL(pmic_config_interface);

void upmu_set_reg_value(unsigned int reg, unsigned int reg_val)
{
	pmic_config_interface(reg, reg_val, 0xffff, 0);
}
EXPORT_SYMBOL(upmu_set_reg_value);

struct onyx_pmic_flag {
	PMU_FLAGS_LIST_ENUM flag;
	const char *name;
	unsigned int addr, mask, shift;
};

#define ONYX_FLAG(f) { f, #f, f##_ADDR, f##_MASK, f##_SHIFT }
static const struct onyx_pmic_flag onyx_pmic_flags[] = {
	ONYX_FLAG(PMIC_RG_LDO_VCN18_OP_EN_SET),
	ONYX_FLAG(PMIC_RG_LDO_VCN18_OP_EN_CLR),
	ONYX_FLAG(PMIC_RG_LDO_VCN33_OP_EN_SET),
	ONYX_FLAG(PMIC_RG_LDO_VCN33_OP_EN_CLR),
	ONYX_FLAG(PMIC_RG_LDO_VCN28_HW0_OP_EN),
	ONYX_FLAG(PMIC_RG_LDO_VCN28_HW0_OP_CFG),
	ONYX_FLAG(PMIC_RG_LDO_VCN33_HW0_OP_EN),
	ONYX_FLAG(PMIC_RG_LDO_VCN33_HW0_OP_CFG),
};

static const struct onyx_pmic_flag *onyx_pmic_flag(PMU_FLAGS_LIST_ENUM flag)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(onyx_pmic_flags); i++)
		if (onyx_pmic_flags[i].flag == flag)
			return &onyx_pmic_flags[i];
	pr_warn("onyx_conn_plat: PMIC flag %d is not in the table\n", flag);
	return NULL;
}

unsigned short pmic_set_register_value(PMU_FLAGS_LIST_ENUM flagname,
				       unsigned int val)
{
	const struct onyx_pmic_flag *f = onyx_pmic_flag(flagname);

	if (!f)
		return 1;
	pr_debug("onyx_conn_plat: %s (0x%x) = 0x%x\n", f->name, f->addr, val);
	return pmic_config_interface(f->addr, val, f->mask, f->shift) ? 1 : 0;
}
EXPORT_SYMBOL(pmic_set_register_value);

unsigned short pmic_get_register_value(PMU_FLAGS_LIST_ENUM flagname)
{
	const struct onyx_pmic_flag *f = onyx_pmic_flag(flagname);
	unsigned int val = 0;

	if (f)
		pmic_read_interface(f->addr, &val, f->mask, f->shift);
	return val;
}
EXPORT_SYMBOL(pmic_get_register_value);

/* ------------------------------------------------------------- EMI MPU */

/* 4.14: emi/mt8168/mt_emi_api.h, emi/submodule/mpu_v1.h, mtk_secure_api.h */
#define EMI_MPU_REGION_NUM	16
#define EMI_MPU_ALIGN_BITS	16
#define EMI_MPU_DOMAIN_NUM	16
#define EMI_MPU_DGROUP_NUM	(EMI_MPU_DOMAIN_NUM / 8)
#define MTK_SIP_KERNEL_EMIMPU_SET	(0x82000262 | 0x40000000)

struct emi_region_info_t {
	unsigned long long start;
	unsigned long long end;
	unsigned int region;
	unsigned int apc[EMI_MPU_DGROUP_NUM];
};

int emi_mpu_set_protection(struct emi_region_info_t *region_info);
int emi_mpu_set_protection(struct emi_region_info_t *region_info)
{
	struct arm_smccc_res res;
	unsigned int start, end;
	int i;

	if (region_info->region >= EMI_MPU_REGION_NUM) {
		pr_info("[MPU] can not support region %u\n",
			region_info->region);
		return -1;
	}
	start = (unsigned int)(region_info->start >> EMI_MPU_ALIGN_BITS) |
		(region_info->region << 24);
	for (i = EMI_MPU_DGROUP_NUM - 1; i >= 0; i--) {
		end = (unsigned int)(region_info->end >> EMI_MPU_ALIGN_BITS) |
			(i << 24);
		arm_smccc_smc(MTK_SIP_KERNEL_EMIMPU_SET, start, end,
			      region_info->apc[i], 0, 0, 0, 0, &res);
	}
	return 0;
}
EXPORT_SYMBOL(emi_mpu_set_protection);

MODULE_DESCRIPTION("onyx: MediaTek PMIC and EMI MPU services for connsys");
MODULE_LICENSE("GPL");
